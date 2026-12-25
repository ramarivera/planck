/*
 * Narrow C11 Linux GPU presenter shim for `planck.player`.
 *
 * Uses GBM + EGL (`EGL_PLATFORM_GBM_KHR`, falling back to
 * `EGL_PLATFORM_SURFACELESS_MESA`) + GLES2/3 with `EGL_LINUX_DMA_BUF_EXT`
 * zero-copy DMA-BUF import, CPU BGRA upload fallback, and rounded-rect + R8
 * glyph-atlas HUD overlay compositing.
 *
 * Runs completely headless (offscreen FBO) without ever opening an X11 or
 * Wayland window or stealing desktop focus.
 */

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <gbm.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#define PLANCK_PRESENT_OK           0
#define PLANCK_PRESENT_ERR_INVALID -1
#define PLANCK_PRESENT_ERR_NOMEM   -2
#define PLANCK_PRESENT_ERR_UNSUP   -3
#define PLANCK_PRESENT_ERR_EGL     -4
#define PLANCK_PRESENT_ERR_GL      -5
#define PLANCK_PRESENT_ERR_DMABUF  -6

#define MAX_OVERLAY_RECTS 64

static void write_err(uint8_t *buf, size_t cap, const char *fmt, ...) {
    if (!buf || cap == 0) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf((char *)buf, cap, fmt, ap);
    va_end(ap);
    if (n < 0) {
        buf[0] = '\0';
    } else if ((size_t)n >= cap) {
        buf[cap - 1u] = '\0';
    }
}

uint64_t planck_present_mono_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0u;
    }
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

void planck_present_sleep_ns(uint64_t ns) {
    if (ns == 0u) return;
    struct timespec req;
    req.tv_sec = (time_t)(ns / 1000000000ULL);
    req.tv_nsec = (long)(ns % 1000000000ULL);
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {
    }
}

/* C-side mirror of `pkg/capture/dmabuf_linux.go` and `gpusurface.DMABuf` so
 * `planck.player` can assert ABI field compatibility (matching
 * `pkg/player/present_linux_test.go`). */
typedef struct {
    uint32_t fourcc;
    uint32_t _pad0;
    uint64_t modifier;
    uint32_t width;
    uint32_t height;
    uint32_t planes;
    int32_t  fds[4];
    uint32_t offsets[4];
    uint32_t pitches[4];
    uint64_t cpu_ptr;
    uint8_t  memory;
    uint8_t  _pad1[7];
    uint64_t serial;
} planck_dmabuf_c_layout;

/* Returns 0 when DRM fourcc constants match Go's `capture`/`gpusurface` values
 * and fills struct size + key field offsets into `out[12]`. */
int32_t planck_present_dmabuf_abi_info(uint32_t *fourccs_out, size_t fourccs_len, uint64_t *layout_out, size_t layout_len) {
    if (!fourccs_out || fourccs_len < 6u || !layout_out || layout_len < 12u) {
        return PLANCK_PRESENT_ERR_INVALID;
    }
    fourccs_out[0] = DRM_FORMAT_NV12;
    fourccs_out[1] = DRM_FORMAT_P010;
    fourccs_out[2] = DRM_FORMAT_XRGB8888;
    fourccs_out[3] = DRM_FORMAT_ARGB8888;
    fourccs_out[4] = DRM_FORMAT_XBGR8888;
    fourccs_out[5] = DRM_FORMAT_ABGR8888;

    layout_out[0]  = (uint64_t)sizeof(planck_dmabuf_c_layout);
    layout_out[1]  = (uint64_t)offsetof(planck_dmabuf_c_layout, fourcc);
    layout_out[2]  = (uint64_t)offsetof(planck_dmabuf_c_layout, modifier);
    layout_out[3]  = (uint64_t)offsetof(planck_dmabuf_c_layout, width);
    layout_out[4]  = (uint64_t)offsetof(planck_dmabuf_c_layout, height);
    layout_out[5]  = (uint64_t)offsetof(planck_dmabuf_c_layout, planes);
    layout_out[6]  = (uint64_t)offsetof(planck_dmabuf_c_layout, fds);
    layout_out[7]  = (uint64_t)offsetof(planck_dmabuf_c_layout, offsets);
    layout_out[8]  = (uint64_t)offsetof(planck_dmabuf_c_layout, pitches);
    layout_out[9]  = (uint64_t)offsetof(planck_dmabuf_c_layout, cpu_ptr);
    layout_out[10] = (uint64_t)offsetof(planck_dmabuf_c_layout, memory);
    layout_out[11] = (uint64_t)offsetof(planck_dmabuf_c_layout, serial);
    return PLANCK_PRESENT_OK;
}

typedef struct {
    float x, y, w, h, radius;
    float color[4];
    float uv[4];
} overlay_rect_c;

typedef struct {
    int drm_fd;
    struct gbm_device *gbm;
    EGLDisplay dpy;
    EGLContext ctx;
    EGLSurface surf;
    int has_dmabuf_import;
    int has_dmabuf_modifiers;
    int has_oes_image;
    int has_ext_oes;
    int using_gbm;

    PFNEGLCREATEIMAGEKHRPROC eglCreateImageKHR;
    PFNEGLDESTROYIMAGEKHRPROC eglDestroyImageKHR;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC glEGLImageTargetTexture2DOES;

    uint32_t width;
    uint32_t height;
    double scale;

    GLuint fbo;
    GLuint color_tex;
    GLuint cpu_tex;
    GLuint dmabuf_tex;
    GLuint atlas_tex;
    int atlas_w;
    int atlas_h;

    GLuint prog_rgba;
    GLuint prog_oes;
    GLuint prog_overlay;

    GLint rgba_pos_loc;
    GLint rgba_tex_loc;
    GLint rgba_swizzle_loc;

    GLint oes_pos_loc;
    GLint oes_tex_loc;

    GLint ov_pos_loc;
    GLint ov_viewport_loc;
    GLint ov_rect_loc;
    GLint ov_radius_loc;
    GLint ov_color_loc;
    GLint ov_uv_loc;
    GLint ov_use_atlas_loc;
    GLint ov_atlas_loc;

    overlay_rect_c rects[MAX_OVERLAY_RECTS];
    size_t rect_count;

    uint64_t presents;
    int64_t last_pts;
    uint64_t last_presented_ns;
} planck_presenter;

static int has_ext(const char *exts, const char *needle) {
    if (!exts || !needle) return 0;
    size_t nlen = strlen(needle);
    const char *p = exts;
    while ((p = strstr(p, needle)) != NULL) {
        int start_ok = (p == exts || p[-1] == ' ');
        int end_ok = (p[nlen] == '\0' || p[nlen] == ' ');
        if (start_ok && end_ok) return 1;
        p += nlen;
    }
    return 0;
}

static GLuint compile_shader(GLenum type, const char *src, uint8_t *err, size_t err_cap) {
    GLuint sh = glCreateShader(type);
    if (!sh) return 0;
    glShaderSource(sh, 1, &src, NULL);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[256];
        GLsizei len = 0;
        glGetShaderInfoLog(sh, (GLsizei)sizeof(log) - 1, &len, log);
        log[len] = '\0';
        write_err(err, err_cap, "gl shader compile failed: %s", log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static GLuint link_program(const char *vsrc, const char *fsrc, uint8_t *err, size_t err_cap) {
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vsrc, err, err_cap);
    if (!vs) return 0;
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fsrc, err, err_cap);
    if (!fs) {
        glDeleteShader(vs);
        return 0;
    }
    GLuint prog = glCreateProgram();
    if (!prog) {
        glDeleteShader(vs);
        glDeleteShader(fs);
        return 0;
    }
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[256];
        GLsizei len = 0;
        glGetProgramInfoLog(prog, (GLsizei)sizeof(log) - 1, &len, log);
        log[len] = '\0';
        write_err(err, err_cap, "gl program link failed: %s", log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

static const char *kQuadVert =
    "attribute vec2 a_pos;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "    v_uv = a_pos * 0.5 + 0.5;\n"
    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";

static const char *kRgbaFrag =
    "precision mediump float;\n"
    "uniform sampler2D u_tex;\n"
    "uniform float u_swizzle_bgra;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "    vec4 c = texture2D(u_tex, v_uv);\n"
    "    if (u_swizzle_bgra > 0.5) {\n"
    "        c = vec4(c.b, c.g, c.r, 1.0);\n"
    "    }\n"
    "    gl_FragColor = vec4(c.rgb, 1.0);\n"
    "}\n";

static const char *kOesFrag =
    "#extension GL_OES_EGL_image_external : require\n"
    "precision mediump float;\n"
    "uniform samplerExternalOES u_tex;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "    vec4 c = texture2D(u_tex, v_uv);\n"
    "    gl_FragColor = vec4(c.rgb, 1.0);\n"
    "}\n";

static const char *kOverlayVert =
    "attribute vec2 a_pos;\n"
    "uniform vec2 u_viewport;\n"
    "uniform vec4 u_rect;\n"
    "uniform vec4 u_uv;\n"
    "varying vec2 v_local;\n"
    "varying vec2 v_half_sz;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "    vec2 unit = a_pos * 0.5 + 0.5;\n"
    "    vec2 px = u_rect.xy + unit * u_rect.zw;\n"
    "    v_local = unit * u_rect.zw;\n"
    "    v_half_sz = u_rect.zw * 0.5;\n"
    "    v_uv = mix(u_uv.xy, u_uv.zw, unit);\n"
    "    vec2 ndc = (px / u_viewport) * 2.0 - 1.0;\n"
    "    gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0);\n"
    "}\n";

static const char *kOverlayFrag =
    "precision mediump float;\n"
    "uniform float u_radius;\n"
    "uniform vec4 u_color;\n"
    "uniform float u_use_atlas;\n"
    "uniform sampler2D u_atlas;\n"
    "varying vec2 v_local;\n"
    "varying vec2 v_half_sz;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "    float a = u_color.a;\n"
    "    if (u_use_atlas > 0.5) {\n"
    "        a *= texture2D(u_atlas, v_uv).r;\n"
    "    } else if (u_radius > 0.0) {\n"
    "        float r = min(u_radius, min(v_half_sz.x, v_half_sz.y));\n"
    "        vec2 q = abs(v_local - v_half_sz) - (v_half_sz - vec2(r));\n"
    "        float dist = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;\n"
    "        a *= clamp(0.5 - dist, 0.0, 1.0);\n"
    "    }\n"
    "    if (a <= 0.001) discard;\n"
    "    gl_FragColor = vec4(u_color.rgb, a);\n"
    "}\n";

static int alloc_fbo(planck_presenter *p, uint32_t w, uint32_t h, uint8_t *err, size_t err_cap) {
    if (w == 0 || h == 0) {
        write_err(err, err_cap, "presenter: zero dimensions");
        return PLANCK_PRESENT_ERR_INVALID;
    }
    if (!p->fbo) glGenFramebuffers(1, &p->fbo);
    if (!p->color_tex) glGenTextures(1, &p->color_tex);

    glBindTexture(GL_TEXTURE_2D, p->color_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);

    glBindFramebuffer(GL_FRAMEBUFFER, p->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, p->color_tex, 0);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        write_err(err, err_cap, "presenter: FBO incomplete (0x%x)", (unsigned)st);
        return PLANCK_PRESENT_ERR_GL;
    }
    p->width = w;
    p->height = h;
    return PLANCK_PRESENT_OK;
}

static void draw_overlays(planck_presenter *p) {
    if (p->rect_count == 0 || !p->prog_overlay) return;
    static const GLfloat quad[8] = {
        -1.0f, -1.0f,
         1.0f, -1.0f,
        -1.0f,  1.0f,
         1.0f,  1.0f,
    };
    glUseProgram(p->prog_overlay);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUniform2f(p->ov_viewport_loc, (GLfloat)p->width, (GLfloat)p->height);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, p->atlas_tex);
    glUniform1i(p->ov_atlas_loc, 0);

    glEnableVertexAttribArray((GLuint)p->ov_pos_loc);
    glVertexAttribPointer((GLuint)p->ov_pos_loc, 2, GL_FLOAT, GL_FALSE, 0, quad);

    for (size_t i = 0; i < p->rect_count; i++) {
        const overlay_rect_c *r = &p->rects[i];
        int use_atlas = (r->uv[2] > r->uv[0] && r->uv[3] > r->uv[1] && p->atlas_tex != 0) ? 1 : 0;
        glUniform4f(p->ov_rect_loc, r->x, r->y, r->w, r->h);
        glUniform1f(p->ov_radius_loc, r->radius);
        glUniform4f(p->ov_color_loc, r->color[0], r->color[1], r->color[2], r->color[3]);
        glUniform4f(p->ov_uv_loc, r->uv[0], r->uv[1], r->uv[2], r->uv[3]);
        glUniform1f(p->ov_use_atlas_loc, use_atlas ? 1.0f : 0.0f);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    glDisableVertexAttribArray((GLuint)p->ov_pos_loc);
    glDisable(GL_BLEND);
}

void planck_present_close(uint8_t *raw);

uint8_t *planck_present_open(
    const uint8_t *render_node,
    size_t render_node_len,
    uint32_t width,
    uint32_t height,
    double scale,
    uint32_t *caps_out,
    uint8_t *err_out,
    size_t err_cap
) {
    if (width == 0 || height == 0) {
        write_err(err_out, err_cap, "presenter: invalid dimensions");
        return NULL;
    }
    planck_presenter *p = (planck_presenter *)calloc(1, sizeof(*p));
    if (!p) {
        write_err(err_out, err_cap, "presenter: out of memory");
        return NULL;
    }
    p->drm_fd = -1;
    p->dpy = EGL_NO_DISPLAY;
    p->ctx = EGL_NO_CONTEXT;
    p->surf = EGL_NO_SURFACE;
    p->scale = scale > 0.0 ? scale : 1.0;

    PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_display =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");

    /* 1. Try GBM on the requested (or default) DRM render node. */
    char node_path[128];
    if (render_node && render_node_len > 0 && render_node_len < sizeof(node_path)) {
        memcpy(node_path, render_node, render_node_len);
        node_path[render_node_len] = '\0';
    } else {
        snprintf(node_path, sizeof(node_path), "/dev/dri/renderD128");
    }

    int fd = open(node_path, O_RDWR | O_CLOEXEC);
    if (fd >= 0) {
        struct gbm_device *gbm = gbm_create_device(fd);
        if (gbm) {
            EGLDisplay dpy = EGL_NO_DISPLAY;
            if (get_platform_display) {
                dpy = get_platform_display(EGL_PLATFORM_GBM_KHR, gbm, NULL);
            } else {
                dpy = eglGetDisplay((EGLNativeDisplayType)gbm);
            }
            if (dpy != EGL_NO_DISPLAY && eglInitialize(dpy, NULL, NULL)) {
                p->drm_fd = fd;
                p->gbm = gbm;
                p->dpy = dpy;
                p->using_gbm = 1;
            } else {
                gbm_device_destroy(gbm);
                close(fd);
            }
        } else {
            close(fd);
        }
    }

    /* 2. Fallback to headless surfaceless Mesa display (never opens a window). */
    if (p->dpy == EGL_NO_DISPLAY && get_platform_display) {
        EGLDisplay dpy = get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
        if (dpy != EGL_NO_DISPLAY && eglInitialize(dpy, NULL, NULL)) {
            p->dpy = dpy;
        }
    }

    if (p->dpy == EGL_NO_DISPLAY) {
        write_err(err_out, err_cap, "presenter: no headless GBM or surfaceless EGL display available");
        planck_present_close((uint8_t *)p);
        return NULL;
    }

    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        write_err(err_out, err_cap, "presenter: eglBindAPI(GLES) failed (0x%x)", (unsigned)eglGetError());
        planck_present_close((uint8_t *)p);
        return NULL;
    }

    const EGLint cfg_attrs[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLConfig cfg = NULL;
    EGLint ncfg = 0;
    if (!eglChooseConfig(p->dpy, cfg_attrs, &cfg, 1, &ncfg) || ncfg == 0) {
        /* Surfaceless EGL often prefers EGL_CONFIG_ID-free / surfaceless configs. */
        const EGLint surfaceless_attrs[] = {
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
            EGL_NONE
        };
        if (!eglChooseConfig(p->dpy, surfaceless_attrs, &cfg, 1, &ncfg) || ncfg == 0) {
            cfg = NULL;
        }
    }

    const EGLint ctx_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    p->ctx = eglCreateContext(p->dpy, cfg, EGL_NO_CONTEXT, ctx_attrs);
    if (p->ctx == EGL_NO_CONTEXT) {
        write_err(err_out, err_cap, "presenter: eglCreateContext failed (0x%x)", (unsigned)eglGetError());
        planck_present_close((uint8_t *)p);
        return NULL;
    }

    const char *egl_exts = eglQueryString(p->dpy, EGL_EXTENSIONS);
    int surfaceless_ctx = has_ext(egl_exts, "EGL_KHR_surfaceless_context");
    if (!surfaceless_ctx && cfg != NULL) {
        const EGLint pb_attrs[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
        p->surf = eglCreatePbufferSurface(p->dpy, cfg, pb_attrs);
    }

    if (!eglMakeCurrent(p->dpy, p->surf, p->surf, p->ctx)) {
        write_err(err_out, err_cap, "presenter: eglMakeCurrent failed (0x%x)", (unsigned)eglGetError());
        planck_present_close((uint8_t *)p);
        return NULL;
    }

    const char *gl_exts = (const char *)glGetString(GL_EXTENSIONS);
    p->has_dmabuf_import = has_ext(egl_exts, "EGL_EXT_image_dma_buf_import");
    p->has_dmabuf_modifiers = has_ext(egl_exts, "EGL_EXT_image_dma_buf_import_modifiers");
    p->has_oes_image = has_ext(gl_exts, "GL_OES_EGL_image");
    p->has_ext_oes = has_ext(gl_exts, "GL_OES_EGL_image_external");

    p->eglCreateImageKHR = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    p->eglDestroyImageKHR = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    p->glEGLImageTargetTexture2DOES = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");

    p->prog_rgba = link_program(kQuadVert, kRgbaFrag, err_out, err_cap);
    if (!p->prog_rgba) {
        planck_present_close((uint8_t *)p);
        return NULL;
    }
    p->rgba_pos_loc = glGetAttribLocation(p->prog_rgba, "a_pos");
    p->rgba_tex_loc = glGetUniformLocation(p->prog_rgba, "u_tex");
    p->rgba_swizzle_loc = glGetUniformLocation(p->prog_rgba, "u_swizzle_bgra");

    if (p->has_ext_oes) {
        p->prog_oes = link_program(kQuadVert, kOesFrag, err_out, err_cap);
        if (p->prog_oes) {
            p->oes_pos_loc = glGetAttribLocation(p->prog_oes, "a_pos");
            p->oes_tex_loc = glGetUniformLocation(p->prog_oes, "u_tex");
        }
    }

    p->prog_overlay = link_program(kOverlayVert, kOverlayFrag, err_out, err_cap);
    if (!p->prog_overlay) {
        planck_present_close((uint8_t *)p);
        return NULL;
    }
    p->ov_pos_loc = glGetAttribLocation(p->prog_overlay, "a_pos");
    p->ov_viewport_loc = glGetUniformLocation(p->prog_overlay, "u_viewport");
    p->ov_rect_loc = glGetUniformLocation(p->prog_overlay, "u_rect");
    p->ov_radius_loc = glGetUniformLocation(p->prog_overlay, "u_radius");
    p->ov_color_loc = glGetUniformLocation(p->prog_overlay, "u_color");
    p->ov_uv_loc = glGetUniformLocation(p->prog_overlay, "u_uv");
    p->ov_use_atlas_loc = glGetUniformLocation(p->prog_overlay, "u_use_atlas");
    p->ov_atlas_loc = glGetUniformLocation(p->prog_overlay, "u_atlas");

    glGenTextures(1, &p->cpu_tex);
    glGenTextures(1, &p->dmabuf_tex);

    if (alloc_fbo(p, width, height, err_out, err_cap) != PLANCK_PRESENT_OK) {
        planck_present_close((uint8_t *)p);
        return NULL;
    }

    if (caps_out) {
        uint32_t caps = 0;
        if (p->using_gbm) caps |= 1u;
        if (p->has_dmabuf_import && p->eglCreateImageKHR && p->glEGLImageTargetTexture2DOES) caps |= 2u;
        if (p->has_dmabuf_modifiers) caps |= 4u;
        if (p->has_ext_oes && p->prog_oes) caps |= 8u;
        *caps_out = caps;
    }
    return (uint8_t *)p;
}

static int ensure_current(planck_presenter *p, uint8_t *err, size_t err_cap) {
    if (!eglMakeCurrent(p->dpy, p->surf, p->surf, p->ctx)) {
        write_err(err, err_cap, "presenter: eglMakeCurrent failed (0x%x)", (unsigned)eglGetError());
        return PLANCK_PRESENT_ERR_EGL;
    }
    return PLANCK_PRESENT_OK;
}

int32_t planck_present_resize(uint8_t *raw, uint32_t width, uint32_t height, uint8_t *err_out, size_t err_cap) {
    if (!raw) return PLANCK_PRESENT_ERR_INVALID;
    planck_presenter *p = (planck_presenter *)raw;
    int rc = ensure_current(p, err_out, err_cap);
    if (rc != PLANCK_PRESENT_OK) return rc;
    return alloc_fbo(p, width, height, err_out, err_cap);
}

int32_t planck_present_set_overlay_atlas(
    uint8_t *raw,
    const uint8_t *pix,
    size_t pix_len,
    uint32_t w,
    uint32_t h,
    uint8_t *err_out,
    size_t err_cap
) {
    if (!raw || !pix || w == 0 || h == 0 || pix_len < (size_t)w * (size_t)h) {
        write_err(err_out, err_cap, "presenter: invalid overlay atlas");
        return PLANCK_PRESENT_ERR_INVALID;
    }
    planck_presenter *p = (planck_presenter *)raw;
    int rc = ensure_current(p, err_out, err_cap);
    if (rc != PLANCK_PRESENT_OK) return rc;

    if (!p->atlas_tex) glGenTextures(1, &p->atlas_tex);
    glBindTexture(GL_TEXTURE_2D, p->atlas_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    /* GL_LUMINANCE maps single-channel alpha coverage cleanly to .r in GLES2. */
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, (GLsizei)w, (GLsizei)h, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, pix);
    p->atlas_w = (int)w;
    p->atlas_h = (int)h;
    return PLANCK_PRESENT_OK;
}

/* packed_rects: count * 13 floats = {x, y, w, h, radius, r, g, b, a, u0, v0, u1, v1} */
int32_t planck_present_set_overlay(uint8_t *raw, const float *packed_rects, size_t float_len, uint32_t count) {
    if (!raw) return PLANCK_PRESENT_ERR_INVALID;
    planck_presenter *p = (planck_presenter *)raw;
    if (count > MAX_OVERLAY_RECTS) count = MAX_OVERLAY_RECTS;
    if (count > 0 && (!packed_rects || float_len < (size_t)count * 13u)) {
        return PLANCK_PRESENT_ERR_INVALID;
    }
    for (uint32_t i = 0; i < count; i++) {
        const float *f = packed_rects + (size_t)i * 13u;
        overlay_rect_c *r = &p->rects[i];
        r->x = f[0];
        r->y = f[1];
        r->w = f[2];
        r->h = f[3];
        r->radius = f[4];
        r->color[0] = f[5];
        r->color[1] = f[6];
        r->color[2] = f[7];
        r->color[3] = f[8];
        r->uv[0] = f[9];
        r->uv[1] = f[10];
        r->uv[2] = f[11];
        r->uv[3] = f[12];
    }
    p->rect_count = count;
    return PLANCK_PRESENT_OK;
}

static void render_quad_2d(planck_presenter *p, GLuint tex, float swizzle_bgra) {
    static const GLfloat quad[8] = {
        -1.0f, -1.0f,
         1.0f, -1.0f,
        -1.0f,  1.0f,
         1.0f,  1.0f,
    };
    glBindFramebuffer(GL_FRAMEBUFFER, p->fbo);
    glViewport(0, 0, (GLsizei)p->width, (GLsizei)p->height);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    glUseProgram(p->prog_rgba);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform1i(p->rgba_tex_loc, 0);
    glUniform1f(p->rgba_swizzle_loc, swizzle_bgra);
    glEnableVertexAttribArray((GLuint)p->rgba_pos_loc);
    glVertexAttribPointer((GLuint)p->rgba_pos_loc, 2, GL_FLOAT, GL_FALSE, 0, quad);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray((GLuint)p->rgba_pos_loc);

    draw_overlays(p);
    glFinish();
}

static void render_quad_oes(planck_presenter *p, GLuint tex) {
    static const GLfloat quad[8] = {
        -1.0f, -1.0f,
         1.0f, -1.0f,
        -1.0f,  1.0f,
         1.0f,  1.0f,
    };
    glBindFramebuffer(GL_FRAMEBUFFER, p->fbo);
    glViewport(0, 0, (GLsizei)p->width, (GLsizei)p->height);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    glUseProgram(p->prog_oes);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, tex);
    glUniform1i(p->oes_tex_loc, 0);
    glEnableVertexAttribArray((GLuint)p->oes_pos_loc);
    glVertexAttribPointer((GLuint)p->oes_pos_loc, 2, GL_FLOAT, GL_FALSE, 0, quad);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray((GLuint)p->oes_pos_loc);

    draw_overlays(p);
    glFinish();
}

int32_t planck_present_bgra(
    uint8_t *raw,
    const uint8_t *pixels,
    size_t pixels_len,
    uint32_t width,
    uint32_t height,
    uint32_t stride,
    int64_t pts,
    uint64_t *presented_ns_out,
    uint8_t *err_out,
    size_t err_cap
) {
    if (!raw || !pixels || width == 0 || height == 0) {
        write_err(err_out, err_cap, "presenter: invalid BGRA frame");
        return PLANCK_PRESENT_ERR_INVALID;
    }
    uint32_t min_stride = width * 4u;
    if (stride == 0) stride = min_stride;
    if (stride < min_stride || pixels_len < (size_t)stride * (size_t)height) {
        write_err(err_out, err_cap, "presenter: BGRA buffer too small");
        return PLANCK_PRESENT_ERR_INVALID;
    }
    planck_presenter *p = (planck_presenter *)raw;
    int rc = ensure_current(p, err_out, err_cap);
    if (rc != PLANCK_PRESENT_OK) return rc;

    glBindTexture(GL_TEXTURE_2D, p->cpu_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

    if (stride == min_stride) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)width, (GLsizei)height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    } else {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)width, (GLsizei)height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        for (uint32_t row = 0; row < height; row++) {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, (GLint)row, (GLsizei)width, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                            pixels + (size_t)row * (size_t)stride);
        }
    }

    render_quad_2d(p, p->cpu_tex, 1.0f);

    uint64_t done_ns = planck_present_mono_ns();
    p->presents++;
    p->last_pts = pts;
    p->last_presented_ns = done_ns;
    if (presented_ns_out) *presented_ns_out = done_ns;
    return PLANCK_PRESENT_OK;
}

int32_t planck_present_dmabuf(
    uint8_t *raw,
    uint32_t fourcc,
    uint64_t modifier,
    uint32_t width,
    uint32_t height,
    uint32_t planes,
    const int32_t *fds,
    size_t fds_len,
    const uint32_t *offsets,
    size_t offsets_len,
    const uint32_t *pitches,
    size_t pitches_len,
    int64_t pts,
    uint64_t *presented_ns_out,
    uint8_t *err_out,
    size_t err_cap
) {
    if (!raw || !fds || !offsets || !pitches || fds_len < 4u || offsets_len < 4u || pitches_len < 4u) {
        write_err(err_out, err_cap, "presenter: invalid dmabuf args");
        return PLANCK_PRESENT_ERR_INVALID;
    }
    if (width == 0 || height == 0 || planes == 0 || planes > 4u || fds[0] < 0) {
        write_err(err_out, err_cap, "presenter: empty dmabuf");
        return PLANCK_PRESENT_ERR_INVALID;
    }
    planck_presenter *p = (planck_presenter *)raw;
    if (!p->has_dmabuf_import || !p->eglCreateImageKHR || !p->eglDestroyImageKHR || !p->glEGLImageTargetTexture2DOES) {
        write_err(err_out, err_cap, "presenter: EGL_EXT_image_dma_buf_import unavailable");
        return PLANCK_PRESENT_ERR_UNSUP;
    }
    int rc = ensure_current(p, err_out, err_cap);
    if (rc != PLANCK_PRESENT_OK) return rc;

    static const EGLint fd_keys[4] = {
        EGL_DMA_BUF_PLANE0_FD_EXT,
        EGL_DMA_BUF_PLANE1_FD_EXT,
        EGL_DMA_BUF_PLANE2_FD_EXT,
        EGL_DMA_BUF_PLANE3_FD_EXT,
    };
    static const EGLint off_keys[4] = {
        EGL_DMA_BUF_PLANE0_OFFSET_EXT,
        EGL_DMA_BUF_PLANE1_OFFSET_EXT,
        EGL_DMA_BUF_PLANE2_OFFSET_EXT,
        EGL_DMA_BUF_PLANE3_OFFSET_EXT,
    };
    static const EGLint pitch_keys[4] = {
        EGL_DMA_BUF_PLANE0_PITCH_EXT,
        EGL_DMA_BUF_PLANE1_PITCH_EXT,
        EGL_DMA_BUF_PLANE2_PITCH_EXT,
        EGL_DMA_BUF_PLANE3_PITCH_EXT,
    };
    static const EGLint mod_lo_keys[4] = {
        EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
        EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT,
        EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT,
        EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT,
    };
    static const EGLint mod_hi_keys[4] = {
        EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT,
        EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT,
        EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT,
        EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT,
    };

    EGLint attrs[64];
    int k = 0;
    attrs[k++] = EGL_WIDTH;
    attrs[k++] = (EGLint)width;
    attrs[k++] = EGL_HEIGHT;
    attrs[k++] = (EGLint)height;
    attrs[k++] = EGL_LINUX_DRM_FOURCC_EXT;
    attrs[k++] = (EGLint)fourcc;

    int pass_mod = (p->has_dmabuf_modifiers && modifier != DRM_FORMAT_MOD_INVALID) ? 1 : 0;
    for (uint32_t i = 0; i < planes; i++) {
        if (fds[i] < 0) {
            write_err(err_out, err_cap, "presenter: missing fd for plane %u", (unsigned)i);
            return PLANCK_PRESENT_ERR_INVALID;
        }
        attrs[k++] = fd_keys[i];
        attrs[k++] = (EGLint)fds[i];
        attrs[k++] = off_keys[i];
        attrs[k++] = (EGLint)offsets[i];
        attrs[k++] = pitch_keys[i];
        attrs[k++] = (EGLint)pitches[i];
        if (pass_mod) {
            attrs[k++] = mod_lo_keys[i];
            attrs[k++] = (EGLint)(modifier & 0xffffffffu);
            attrs[k++] = mod_hi_keys[i];
            attrs[k++] = (EGLint)((modifier >> 32u) & 0xffffffffu);
        }
    }
    if (fourcc == DRM_FORMAT_NV12 || fourcc == DRM_FORMAT_P010) {
        attrs[k++] = EGL_YUV_COLOR_SPACE_HINT_EXT;
        attrs[k++] = EGL_ITU_REC709_EXT;
        attrs[k++] = EGL_SAMPLE_RANGE_HINT_EXT;
        attrs[k++] = EGL_YUV_NARROW_RANGE_EXT;
    }
    attrs[k++] = EGL_NONE;

    EGLImageKHR img = p->eglCreateImageKHR(p->dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, attrs);
    if (img == EGL_NO_IMAGE_KHR) {
        write_err(err_out, err_cap, "presenter: eglCreateImageKHR(dmabuf fourcc=0x%x) failed (0x%x)",
                  (unsigned)fourcc, (unsigned)eglGetError());
        return PLANCK_PRESENT_ERR_DMABUF;
    }

    int is_yuv = (fourcc == DRM_FORMAT_NV12 || fourcc == DRM_FORMAT_P010);
    if (is_yuv && p->has_ext_oes && p->prog_oes) {
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, p->dmabuf_tex);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        p->glEGLImageTargetTexture2DOES(GL_TEXTURE_EXTERNAL_OES, (GLeglImageOES)img);
        render_quad_oes(p, p->dmabuf_tex);
    } else if (p->has_oes_image) {
        glBindTexture(GL_TEXTURE_2D, p->dmabuf_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        p->glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, (GLeglImageOES)img);
        render_quad_2d(p, p->dmabuf_tex, 0.0f);
    } else if (p->has_ext_oes && p->prog_oes) {
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, p->dmabuf_tex);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        p->glEGLImageTargetTexture2DOES(GL_TEXTURE_EXTERNAL_OES, (GLeglImageOES)img);
        render_quad_oes(p, p->dmabuf_tex);
    } else {
        p->eglDestroyImageKHR(p->dpy, img);
        write_err(err_out, err_cap, "presenter: neither GL_OES_EGL_image nor GL_OES_EGL_image_external available");
        return PLANCK_PRESENT_ERR_UNSUP;
    }

    p->eglDestroyImageKHR(p->dpy, img);

    uint64_t done_ns = planck_present_mono_ns();
    p->presents++;
    p->last_pts = pts;
    p->last_presented_ns = done_ns;
    if (presented_ns_out) *presented_ns_out = done_ns;
    return PLANCK_PRESENT_OK;
}

/* Allocates a real GBM buffer object on the open render node, writes a solid
 * XRGB8888 colour into it, exports its Linux DMA-BUF fd, and presents it
 * through `planck_present_dmabuf` (proving zero-copy DMA-BUF import end-to-end
 * on headless `/dev/dri/renderD128`). */
int32_t planck_present_test_gbm_dmabuf(
    uint8_t *raw,
    uint32_t width,
    uint32_t height,
    uint8_t r,
    uint8_t g,
    uint8_t b,
    int64_t pts,
    uint64_t *presented_ns_out,
    uint8_t *err_out,
    size_t err_cap
) {
    if (!raw || width == 0 || height == 0) {
        return PLANCK_PRESENT_ERR_INVALID;
    }
    planck_presenter *p = (planck_presenter *)raw;
    if (!p->gbm) {
        write_err(err_out, err_cap, "presenter: GBM device not open");
        return PLANCK_PRESENT_ERR_UNSUP;
    }
    struct gbm_bo *bo = gbm_bo_create(
        p->gbm, width, height, GBM_FORMAT_XRGB8888, GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR
    );
    if (!bo) {
        bo = gbm_bo_create(p->gbm, width, height, GBM_FORMAT_XRGB8888, GBM_BO_USE_LINEAR);
    }
    if (!bo) {
        write_err(err_out, err_cap, "presenter: gbm_bo_create failed");
        return PLANCK_PRESENT_ERR_DMABUF;
    }

    uint32_t stride = 0;
    void *map_data = NULL;
    void *mapped = gbm_bo_map(bo, 0, 0, width, height, GBM_BO_TRANSFER_WRITE, &stride, &map_data);
    if (!mapped) {
        gbm_bo_destroy(bo);
        write_err(err_out, err_cap, "presenter: gbm_bo_map failed");
        return PLANCK_PRESENT_ERR_DMABUF;
    }
    /* XRGB8888 in little-endian memory is [B, G, R, X]. */
    for (uint32_t y = 0; y < height; y++) {
        uint8_t *row = (uint8_t *)mapped + (size_t)y * (size_t)stride;
        for (uint32_t x = 0; x < width; x++) {
            row[x * 4u + 0u] = b;
            row[x * 4u + 1u] = g;
            row[x * 4u + 2u] = r;
            row[x * 4u + 3u] = 0xffu;
        }
    }
    gbm_bo_unmap(bo, map_data);

    int fd = gbm_bo_get_fd(bo);
    if (fd < 0) {
        gbm_bo_destroy(bo);
        write_err(err_out, err_cap, "presenter: gbm_bo_get_fd failed");
        return PLANCK_PRESENT_ERR_DMABUF;
    }
    uint32_t bo_stride = gbm_bo_get_stride(bo);
    uint64_t bo_mod = gbm_bo_get_modifier(bo);

    int32_t fds[4] = { fd, -1, -1, -1 };
    uint32_t offsets[4] = { 0u, 0u, 0u, 0u };
    uint32_t pitches[4] = { bo_stride, 0u, 0u, 0u };
    int32_t rc = planck_present_dmabuf(
        raw,
        DRM_FORMAT_XRGB8888,
        bo_mod,
        width,
        height,
        1u,
        fds, 4u,
        offsets, 4u,
        pitches, 4u,
        pts,
        presented_ns_out,
        err_out,
        err_cap
    );

    close(fd);
    gbm_bo_destroy(bo);
    return rc;
}

int32_t planck_present_read_pixel(
    uint8_t *raw,
    uint32_t x,
    uint32_t y,
    uint8_t *rgba_out,
    size_t rgba_len,
    uint8_t *err_out,
    size_t err_cap
) {
    if (!raw || !rgba_out || rgba_len < 4u) return PLANCK_PRESENT_ERR_INVALID;
    planck_presenter *p = (planck_presenter *)raw;
    if (x >= p->width || y >= p->height) return PLANCK_PRESENT_ERR_INVALID;
    int rc = ensure_current(p, err_out, err_cap);
    if (rc != PLANCK_PRESENT_OK) return rc;

    glBindFramebuffer(GL_FRAMEBUFFER, p->fbo);
    /* Top-down y -> OpenGL bottom-up y: gl_y = height - 1 - y. */
    GLint gl_y = (GLint)(p->height - 1u - y);
    glReadPixels((GLint)x, gl_y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba_out);
    return PLANCK_PRESENT_OK;
}

void planck_present_close(uint8_t *raw) {
    if (!raw) return;
    planck_presenter *p = (planck_presenter *)raw;
    if (p->dpy != EGL_NO_DISPLAY) {
        if (p->ctx != EGL_NO_CONTEXT) {
            eglMakeCurrent(p->dpy, p->surf, p->surf, p->ctx);
            if (p->fbo) glDeleteFramebuffers(1, &p->fbo);
            if (p->color_tex) glDeleteTextures(1, &p->color_tex);
            if (p->cpu_tex) glDeleteTextures(1, &p->cpu_tex);
            if (p->dmabuf_tex) glDeleteTextures(1, &p->dmabuf_tex);
            if (p->atlas_tex) glDeleteTextures(1, &p->atlas_tex);
            if (p->prog_rgba) glDeleteProgram(p->prog_rgba);
            if (p->prog_oes) glDeleteProgram(p->prog_oes);
            if (p->prog_overlay) glDeleteProgram(p->prog_overlay);
            eglMakeCurrent(p->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroyContext(p->dpy, p->ctx);
        }
        if (p->surf != EGL_NO_SURFACE) {
            eglDestroySurface(p->dpy, p->surf);
        }
        eglTerminate(p->dpy);
    }
    if (p->gbm) {
        gbm_device_destroy(p->gbm);
    }
    if (p->drm_fd >= 0) {
        close(p->drm_fd);
    }
    free(p);
}
