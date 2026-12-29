/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Windows C11 runtime-loaded D3D11/DXGI swapchain & DirectComposition surface */
/* hooks (`d3d11.dll`, `dxgi.dll`, `dcomp.dll`, `user32.dll`). */

#include "win_io_shim.h"

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "win_player_blit.h"
#include "win_player_feedback_map.h"

typedef struct com_obj {
    void **vtbl;
} com_obj;

typedef struct d_guid {
    uint32_t d1;
    uint16_t d2;
    uint16_t d3;
    uint8_t d4[8];
} d_guid;

static const d_guid IID_IDXGIDEVICE1 = {0x77DB970Fu, 0x6276u, 0x48BAu, {0xBAu, 0x28u, 0x07u, 0x01u, 0x43u, 0xB4u, 0x39u, 0x2Cu}};
static const d_guid IID_IDXGIFACTORY2 = {0x50C83A1Cu, 0xE072u, 0x4C48u, {0x87u, 0xB0u, 0x36u, 0x30u, 0xFAu, 0x36u, 0xA6u, 0xD0u}};
static const d_guid IID_IDXGIFACTORY5 = {0x7632E1F5u, 0xEE65u, 0x4DCAu, {0x87u, 0xFDu, 0x84u, 0xCDu, 0x75u, 0xF8u, 0x83u, 0x8Du}};
static const d_guid IID_ID3D11TEX2D = {0x6F15AAF2u, 0xD208u, 0x4E89u, {0x9Au, 0xB4u, 0x48u, 0x95u, 0x35u, 0xD3u, 0x4Fu, 0x9Cu}};
static const d_guid IID_IDCOMP_DEV = {0xC37EA93Au, 0xE7AAu, 0x450Du, {0xB1u, 0x6Fu, 0x97u, 0x46u, 0xCBu, 0x04u, 0x07u, 0xF3u}};

enum {
    VT_QI = 0,
    VT_REL = 2,
    VT_DXGI_GET_PARENT = 6,
    VT_DXGI_DEV_GET_ADAPTER = 7,
    VT_DXGI_DEV_SET_MAX_LAT = 12,
    VT_ADAPTER_GET_DESC = 8,
    VT_FAC_MAKE_WIN_ASSOC = 8,
    VT_FAC_CREATE_SC_HWND = 15,
    VT_FAC_CREATE_SC_COMP = 24,
    VT_FAC5_CHECK_FEATURE = 28,
    VT_SC_PRESENT = 8,
    VT_SC_GET_BUFFER = 9,
    VT_SC_RESIZE_BUFFERS = 13,
    VT_DCOMP_COMMIT = 3,
    VT_DCOMP_CREATE_TARGET = 6,
    VT_DCOMP_CREATE_VISUAL = 7,
    VT_DCOMP_TARGET_SET_ROOT = 3,
    VT_DCOMP_VISUAL_SET_CONTENT = 15,

    FMT_BGRA8 = 87u,
    SWAP_EFFECT_FLIP_DISCARD = 4u,
    USAGE_RENDER_TARGET = 0x20u,
    SC_FLAG_TEARING = 0x800u,
    MWA_NO_ALT_ENTER = 2u,
};

typedef struct dxgi_sc_desc1 {
    uint32_t width;
    uint32_t height;
    uint32_t format;
    int32_t stereo;
    uint32_t sample_count;
    uint32_t sample_quality;
    uint32_t buffer_usage;
    uint32_t buffer_count;
    uint32_t scaling;
    uint32_t swap_effect;
    uint32_t alpha_mode;
    uint32_t flags;
} dxgi_sc_desc1;

typedef uint32_t (WINAPI *pfn_d3d11_create)(void *, uint32_t, HMODULE, uint32_t, const uint32_t *, uint32_t, uint32_t, com_obj **, uint32_t *, com_obj **);
typedef uint32_t (WINAPI *pfn_dcomp_create)(com_obj *, const d_guid *, void **);
typedef UINT (WINAPI *pfn_get_dpi_wnd)(HWND);

typedef struct player_api {
    pfn_d3d11_create d3d11_create;
    pfn_dcomp_create dcomp_create;
    pfn_get_dpi_wnd get_dpi_wnd;
    BOOL (WINAPI *subclass)(HWND, SUBCLASSPROC, UINT_PTR, DWORD_PTR);
    BOOL (WINAPI *unsubclass)(HWND, SUBCLASSPROC, UINT_PTR);
    LRESULT (WINAPI *forward)(HWND, UINT, WPARAM, LPARAM);
} player_api;

static player_api g_papi;
static INIT_ONCE g_papi_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK papi_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    HMODULE d3d = LoadLibraryW(L"d3d11.dll");
    HMODULE dcomp = LoadLibraryW(L"dcomp.dll");
    HMODULE u32 = LoadLibraryW(L"user32.dll");
    HMODULE controls = LoadLibraryW(L"comctl32.dll");
    if (controls) {
        g_papi.subclass = (void *)GetProcAddress(controls, "SetWindowSubclass");
        g_papi.unsubclass = (void *)GetProcAddress(controls, "RemoveWindowSubclass");
        g_papi.forward = (void *)GetProcAddress(controls, "DefSubclassProc");
    }
    if (d3d) {
        g_papi.d3d11_create = (pfn_d3d11_create)(void *)GetProcAddress(d3d, "D3D11CreateDevice");
    }
    if (dcomp) {
        g_papi.dcomp_create = (pfn_dcomp_create)(void *)GetProcAddress(dcomp, "DCompositionCreateDevice");
    }
    if (u32) {
        g_papi.get_dpi_wnd = (pfn_get_dpi_wnd)(void *)GetProcAddress(u32, "GetDpiForWindow");
    }
    return TRUE;
}

static void ensure_papi(void) {
    (void)InitOnceExecuteOnce(&g_papi_once, papi_init_cb, NULL, NULL);
}

static int hr_is_err(uint32_t hr) {
    return (hr & 0x80000000u) != 0u;
}

static void c_rel(com_obj **o) {
    if (o && *o) {
        typedef uint32_t (WINAPI *pfn_r)(com_obj *);
        (void)((pfn_r)(*o)->vtbl[VT_REL])(*o);
        *o = NULL;
    }
}

static void p_set_hr(uint32_t *hr_out, uint8_t *err_ptr, size_t err_len, const char *op, uint32_t hr) {
    if (hr_out) {
        *hr_out = hr;
    }
    if (err_ptr && err_len > 0) {
        (void)snprintf((char *)err_ptr, err_len, "player %s: HRESULT 0x%08x", op, hr);
    }
}

typedef struct win_player_ctx {
    HWND hwnd;
    com_obj *device;
    com_obj *context;
    com_obj *swapchain;
    com_obj *dcomp_dev;
    com_obj *dcomp_target;
    com_obj *dcomp_visual;
    uint32_t width;
    uint32_t height;
    uint32_t swap_flags;
    uint32_t composite;
    BOOL follows_window;
    BOOL hooked, busy, pending, dirty, closing;
    ID3D11Texture2D *picture;
    UINT visible_width, visible_height;
    player_processor video;
    p_fb_map feedback;
} win_player_ctx;

#include "win_player_feedback_win.h"

static void read_client_wh(HWND hwnd, uint32_t *w_out, uint32_t *h_out) {
    RECT r;
    memset(&r, 0, sizeof(r));
    if (GetClientRect(hwnd, &r) && r.right > r.left && r.bottom > r.top) {
        *w_out = (uint32_t)(r.right - r.left);
        *h_out = (uint32_t)(r.bottom - r.top);
    } else {
        *w_out = 1280u;
        *h_out = 720u;
    }
}

static void *open_player(
    uint64_t hwnd_u64, uint32_t composite, planck_winio_player_info_t *info_out,
    int32_t *err_code_out, uint32_t *hr_out, uint8_t *err_ptr, size_t err_len,
    ID3D11Device *decoder_device) {
    ensure_papi();
    if (info_out) {
        memset(info_out, 0, sizeof(*info_out));
    }
    if (hr_out) {
        *hr_out = 0;
    }
    if (!decoder_device && !g_papi.d3d11_create) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_BACKEND;
        }
        if (err_ptr && err_len > 0) {
            (void)snprintf((char *)err_ptr, err_len, "d3d11.dll unavailable");
        }
        return NULL;
    }
    win_player_ctx *p = (win_player_ctx *)calloc(1, sizeof(*p));
    if (!p) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_NOMEM;
        }
        return NULL;
    }
    p->hwnd = (HWND)(uintptr_t)hwnd_u64;
    p->composite = composite ? 1u : 0u;
    p->follows_window = decoder_device != NULL;
    read_client_wh(p->hwnd, &p->width, &p->height);

    uint32_t levels[2] = {0xb100u, 0xb000u};
    uint32_t got_level = 0;
    uint32_t hr = 0;
    if (decoder_device) {
        ID3D11DeviceContext *context = NULL;
        ID3D11Device_AddRef(decoder_device);
        ID3D11Device_GetImmediateContext(decoder_device, &context);
        p->device = (com_obj *)decoder_device;
        p->context = (com_obj *)context;
    } else {
        hr = g_papi.d3d11_create(
            NULL, 1u /* HARDWARE */, NULL, 0x20u /* BGRA_SUPPORT */,
            levels, 2u, 7u /* D3D11_SDK_VERSION */, &p->device, &got_level, &p->context);
    }
    if (hr_is_err(hr) || !p->device || !p->context) {
        p_set_hr(hr_out, err_ptr, err_len, "D3D11CreateDevice", hr);
        goto fail_open;
    }

    typedef uint32_t (WINAPI *pfn_qi)(com_obj *, const d_guid *, void **);
    typedef uint32_t (WINAPI *pfn_gp)(com_obj *, const d_guid *, void **);
    typedef uint32_t (WINAPI *pfn_ga)(com_obj *, com_obj **);
    typedef uint32_t (WINAPI *pfn_ml)(com_obj *, uint32_t);

    com_obj *dxgi_dev = NULL;
    hr = ((pfn_qi)p->device->vtbl[VT_QI])(p->device, &IID_IDXGIDEVICE1, (void **)&dxgi_dev);
    if (hr_is_err(hr) || !dxgi_dev) {
        p_set_hr(hr_out, err_ptr, err_len, "QueryInterface(IDXGIDevice1)", hr);
        goto fail_open;
    }
    if (!decoder_device) {
        (void)((pfn_ml)dxgi_dev->vtbl[VT_DXGI_DEV_SET_MAX_LAT])(dxgi_dev, 1u);
    }

    com_obj *adapter = NULL;
    com_obj *factory = NULL;
    hr = ((pfn_ga)dxgi_dev->vtbl[VT_DXGI_DEV_GET_ADAPTER])(dxgi_dev, &adapter);
    if (!hr_is_err(hr) && adapter) {
        if (info_out) {
            struct {
                wchar_t desc[128];
                uint32_t rest[16];
            } ad;
            memset(&ad, 0, sizeof(ad));
            typedef uint32_t (WINAPI *pfn_gd)(com_obj *, void *);
            if (!hr_is_err(((pfn_gd)adapter->vtbl[VT_ADAPTER_GET_DESC])(adapter, &ad))) {
                int n = WideCharToMultiByte(CP_UTF8, 0, ad.desc, -1, (char *)info_out->adapter_name, (int)(sizeof(info_out->adapter_name) - 1), NULL, NULL);
                if (n > 1) {
                    info_out->adapter_name_len = (uint32_t)(n - 1);
                }
            }
        }
        hr = ((pfn_gp)adapter->vtbl[VT_DXGI_GET_PARENT])(adapter, &IID_IDXGIFACTORY2, (void **)&factory);
    }
    c_rel(&adapter);
    if (hr_is_err(hr) || !factory) {
        c_rel(&dxgi_dev);
        p_set_hr(hr_out, err_ptr, err_len, "GetParent(IDXGIFactory2)", hr);
        goto fail_open;
    }

    uint32_t allow_tearing = 0u;
    if (!p->composite) {
        com_obj *fac5 = NULL;
        if (!hr_is_err(((pfn_qi)factory->vtbl[VT_QI])(factory, &IID_IDXGIFACTORY5, (void **)&fac5)) && fac5) {
            typedef uint32_t (WINAPI *pfn_cf)(com_obj *, uint32_t, void *, uint32_t);
            uint32_t tear = 0;
            if (!hr_is_err(((pfn_cf)fac5->vtbl[VT_FAC5_CHECK_FEATURE])(fac5, 0u, &tear, sizeof(tear))) && tear) {
                allow_tearing = 1u;
            }
            c_rel(&fac5);
        }
    }
    p->swap_flags = allow_tearing ? SC_FLAG_TEARING : 0u;

    dxgi_sc_desc1 scd;
    memset(&scd, 0, sizeof(scd));
    scd.width = p->width;
    scd.height = p->height;
    scd.format = FMT_BGRA8;
    scd.sample_count = 1u;
    scd.buffer_usage = USAGE_RENDER_TARGET;
    scd.buffer_count = 3u;
    scd.swap_effect = p->composite ? 3u /* FLIP_SEQUENTIAL */ : SWAP_EFFECT_FLIP_DISCARD;
    scd.alpha_mode = p->composite && !decoder_device ? 1u /* PREMULTIPLIED */ : 3u /* IGNORE */;
    scd.flags = p->swap_flags;

    if (p->composite) {
        if (!g_papi.dcomp_create) {
            c_rel(&factory);
            c_rel(&dxgi_dev);
            if (err_ptr && err_len > 0) {
                (void)snprintf((char *)err_ptr, err_len, "dcomp.dll!DCompositionCreateDevice unavailable");
            }
            goto fail_open;
        }
        typedef uint32_t (WINAPI *pfn_csc)(com_obj *, com_obj *, const dxgi_sc_desc1 *, void *, com_obj **);
        hr = ((pfn_csc)factory->vtbl[VT_FAC_CREATE_SC_COMP])(factory, p->device, &scd, NULL, &p->swapchain);
        if (!hr_is_err(hr) && p->swapchain) {
            hr = g_papi.dcomp_create(dxgi_dev, &IID_IDCOMP_DEV, (void **)&p->dcomp_dev);
            if (!hr_is_err(hr) && p->dcomp_dev) {
                typedef uint32_t (WINAPI *pfn_ct)(com_obj *, HWND, BOOL, com_obj **);
                typedef uint32_t (WINAPI *pfn_cv)(com_obj *, com_obj **);
                typedef uint32_t (WINAPI *pfn_sr)(com_obj *, com_obj *);
                typedef uint32_t (WINAPI *pfn_cm)(com_obj *);
                hr = ((pfn_ct)p->dcomp_dev->vtbl[VT_DCOMP_CREATE_TARGET])(p->dcomp_dev, p->hwnd, FALSE, &p->dcomp_target);
                if (!hr_is_err(hr) && p->dcomp_target) {
                    hr = ((pfn_cv)p->dcomp_dev->vtbl[VT_DCOMP_CREATE_VISUAL])(p->dcomp_dev, &p->dcomp_visual);
                }
                if (!hr_is_err(hr) && p->dcomp_visual) {
                    hr = ((pfn_sr)p->dcomp_visual->vtbl[VT_DCOMP_VISUAL_SET_CONTENT])(p->dcomp_visual, p->swapchain);
                }
                if (!hr_is_err(hr)) {
                    hr = ((pfn_sr)p->dcomp_target->vtbl[VT_DCOMP_TARGET_SET_ROOT])(p->dcomp_target, p->dcomp_visual);
                }
                if (!hr_is_err(hr)) {
                    hr = ((pfn_cm)p->dcomp_dev->vtbl[VT_DCOMP_COMMIT])(p->dcomp_dev);
                }
            }
        }
    } else {
        typedef uint32_t (WINAPI *pfn_csh)(com_obj *, com_obj *, HWND, const dxgi_sc_desc1 *, void *, void *, com_obj **);
        typedef uint32_t (WINAPI *pfn_mwa)(com_obj *, HWND, uint32_t);
        hr = ((pfn_csh)factory->vtbl[VT_FAC_CREATE_SC_HWND])(factory, p->device, p->hwnd, &scd, NULL, NULL, &p->swapchain);
        (void)((pfn_mwa)factory->vtbl[VT_FAC_MAKE_WIN_ASSOC])(factory, p->hwnd, MWA_NO_ALT_ENTER);
    }
    c_rel(&factory);
    c_rel(&dxgi_dev);
    if (hr_is_err(hr) || !p->swapchain || (p->composite && !p->dcomp_visual)) {
        p_set_hr(hr_out, err_ptr, err_len, "CreateSwapChain", hr);
        goto fail_open;
    }
    if (info_out) {
        info_out->d3d_device = (uint64_t)(uintptr_t)p->device;
        info_out->width = p->width;
        info_out->height = p->height;
        info_out->allow_tearing = allow_tearing;
        info_out->composite = p->composite;
    }
    return p;

fail_open:
    planck_winio_player_close(p);
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_HRESULT;
    }
    return NULL;
}

void *planck_winio_player_open(
    uint64_t hwnd, uint32_t composite, planck_winio_player_info_t *info,
    int32_t *code, uint32_t *hr, uint8_t *err, size_t len) {
    return open_player(hwnd, composite, info, code, hr, err, len, NULL);
}

static BOOL owns_window(HWND hwnd) {
    DWORD pid = 0;
    return GetWindowThreadProcessId(hwnd, &pid) == GetCurrentThreadId()
        && pid == GetCurrentProcessId();
}

static int32_t resize_buffers(
    void *ctx, uint32_t width, uint32_t height,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    if (hr_out) {
        *hr_out = 0;
    }
    if (!ctx) {
        return PLANCK_WIN_ERR_INVALID;
    }
    win_player_ctx *p = (win_player_ctx *)ctx;
    uint32_t w = width;
    uint32_t h = height;
    if (w == 0 || h == 0) {
        read_client_wh(p->hwnd, &w, &h);
    }
    p_fb_invalidate(&p->feedback);
    player_reset_processor(&p->video);
    typedef uint32_t (WINAPI *pfn_rb)(com_obj *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    uint32_t hr = ((pfn_rb)p->swapchain->vtbl[VT_SC_RESIZE_BUFFERS])(p->swapchain, 0u, w, h, FMT_BGRA8, p->swap_flags);
    if (hr_is_err(hr)) {
        p_set_hr(hr_out, err_ptr, err_len, "ResizeBuffers", hr);
        return PLANCK_WIN_ERR_HRESULT;
    }
    p->width = w;
    p->height = h;
    return PLANCK_WIN_OK;
}

/* A decoder may immediately reuse its array slice after submit returns. Keep
 * mip zero on the same GPU, including any padding outside the visible crop.
 * Only copy a validated slice after a successful Present. */
static HRESULT save_picture(win_player_ctx *p, ID3D11Texture2D *src, UINT slice,
                            UINT width, UINT height) {
    D3D11_TEXTURE2D_DESC d, cached;
    ID3D11Texture2D_GetDesc(src, &d);
    UINT index = slice * d.MipLevels;
    if (p->picture) ID3D11Texture2D_GetDesc(p->picture, &cached);
    if (!p->picture || cached.Width != d.Width || cached.Height != d.Height ||
        cached.Format != d.Format) {
        ID3D11Texture2D *next = NULL;
        d.MipLevels = d.ArraySize = 1;
        d.BindFlags = d.MiscFlags = d.CPUAccessFlags = 0;
        HRESULT hr = ID3D11Device_CreateTexture2D((ID3D11Device *)p->device, &d, NULL, &next);
        if (FAILED(hr)) return hr;
        if (p->picture) ID3D11Texture2D_Release(p->picture);
        p->picture = next;
    }
    ID3D11DeviceContext_CopySubresourceRegion((ID3D11DeviceContext *)p->context,
        (ID3D11Resource *)p->picture, 0, 0, 0, 0, (ID3D11Resource *)src, index, NULL);
    p->visible_width = width;
    p->visible_height = height;
    return S_OK;
}

static int32_t draw_slice(
    win_player_ctx *p, uint64_t texture_ptr, uint32_t subresource_slice,
    uint32_t width, uint32_t height, uint32_t sync_interval, uint32_t present_flags,
    BOOL remember, int tracked, uint64_t frame_id,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    com_obj *back = NULL;
    typedef uint32_t (WINAPI *pfn_gb)(com_obj *, uint32_t, const d_guid *, void **);
    uint32_t hr = ((pfn_gb)p->swapchain->vtbl[VT_SC_GET_BUFFER])(p->swapchain, 0u, &IID_ID3D11TEX2D, (void **)&back);
    if (hr_is_err(hr) || !back) {
        p_set_hr(hr_out, err_ptr, err_len, "GetBuffer(0)", hr);
        return PLANCK_WIN_ERR_HRESULT;
    }
    hr = (uint32_t)player_blit(&p->video, (ID3D11Device *)p->device,
        (ID3D11DeviceContext *)p->context, (ID3D11Texture2D *)(uintptr_t)texture_ptr,
        subresource_slice, width, height, (ID3D11Texture2D *)back);
    c_rel(&back);
    if (hr_is_err(hr)) {
        p_set_hr(hr_out, err_ptr, err_len, "D3D11 frame blit", hr);
        if (hr == (uint32_t)E_INVALIDARG) return PLANCK_WIN_ERR_INVALID;
        if (hr == (uint32_t)DXGI_ERROR_UNSUPPORTED) return PLANCK_WIN_ERR_FORMAT;
        return PLANCK_WIN_ERR_HRESULT;
    }

    typedef uint32_t (WINAPI *pfn_pres)(com_obj *, uint32_t, uint32_t);
    p_fb_before before = p_feedback_begin(p, tracked);
    hr = ((pfn_pres)p->swapchain->vtbl[VT_SC_PRESENT])(p->swapchain, sync_interval, present_flags);
    p_feedback_end(p, before, hr, frame_id);
    if (hr_is_err(hr)) {
        p_set_hr(hr_out, err_ptr, err_len, "IDXGISwapChain::Present", hr);
        return PLANCK_WIN_ERR_HRESULT;
    }
    if (remember && !(present_flags & DXGI_PRESENT_TEST)) {
        HRESULT saved = save_picture(p, (ID3D11Texture2D *)(uintptr_t)texture_ptr,
                                     subresource_slice, width, height);
        if (FAILED(saved)) {
            p_set_hr(hr_out, err_ptr, err_len, "CreateTexture2D(picture)", (uint32_t)saved);
            return PLANCK_WIN_ERR_HRESULT;
        }
    }
    return PLANCK_WIN_OK;
}

/* A minimized window can still report its old client rectangle. Leave its
 * buffers alone and repaint on restore, even if the dimensions match. */
static int32_t fit_window(win_player_ctx *p, UINT w, UINT h, BOOL redraw,
                          uint32_t *hr, uint8_t *err, size_t len) {
    RECT r;
    if (!GetClientRect(p->hwnd, &r)) return PLANCK_WIN_ERR_INVALID;
    if (IsIconic(p->hwnd) || r.right <= r.left || r.bottom <= r.top) {
        p->dirty = TRUE;
        return PLANCK_WIN_OK;
    }
    if (!w || !h) {
        w = (UINT)(r.right - r.left);
        h = (UINT)(r.bottom - r.top);
    }
    if (w != p->width || h != p->height) {
        p->dirty = TRUE;
        int32_t rc = resize_buffers(p, w, h, hr, err, len);
        if (rc != PLANCK_WIN_OK) return rc;
    }
    if (!redraw) {
        p->dirty = FALSE;
    } else if (p->dirty && p->picture) {
        /* Repainting isn't a new stream submission. Invalidate associations
         * via the untracked path, preserving the last observed QPC. */
        p->dirty = FALSE;
        int32_t rc = draw_slice(p, (uintptr_t)p->picture, 0, p->visible_width,
                                p->visible_height, 0, 0, FALSE, 0, 0, hr, err, len);
        if (rc != PLANCK_WIN_OK) p->dirty = TRUE;
        return rc;
    }
    return PLANCK_WIN_OK;
}

/* DXGI can dispatch window messages while it holds a back buffer. Defer
 * nested resizes until after the submission, then read the latest size. */
static void finish_video(win_player_ctx *p) {
    while (p->pending && !p->closing && p->hwnd) {
        p->pending = FALSE;
        if (fit_window(p, 0, 0, TRUE, NULL, NULL, 0) != PLANCK_WIN_OK) break;
    }
    p->busy = FALSE;
    if (p->closing) planck_winio_player_close(p);
}

int32_t planck_winio_player_resize(
    void *ctx, uint32_t width, uint32_t height,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    win_player_ctx *p = ctx;
    if (!p || !p->follows_window)
        return resize_buffers(ctx, width, height, hr_out, err_ptr, err_len);
    if (hr_out) *hr_out = 0;
    if (!owns_window(p->hwnd) || p->busy) return PLANCK_WIN_ERR_INVALID;
    p->busy = TRUE;
    int32_t rc = fit_window(p, width, height, TRUE, hr_out, err_ptr, err_len);
    finish_video(p);
    return rc;
}

static LRESULT CALLBACK video_window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                          UINT_PTR id, DWORD_PTR data) {
    win_player_ctx *p = (win_player_ctx *)data;
    if (msg == WM_NCDESTROY) {
        g_papi.unsubclass(hwnd, video_window_proc, id);
        p->hooked = FALSE;
        p->hwnd = NULL;
    } else if (msg == WM_SIZE && wp == SIZE_MINIMIZED) {
        p->dirty = TRUE;
    } else if (msg == WM_SIZE || msg == WM_EXITSIZEMOVE) {
        if (p->busy) p->pending = TRUE;
        else if (p->picture) planck_winio_player_resize(p, 0, 0, NULL, NULL, 0);
    }
    /* The UI may close the player during forwarding. */
    return g_papi.forward(hwnd, msg, wp, lp);
}

static BOOL follow_window(win_player_ctx *p) {
    if (!g_papi.subclass || !g_papi.unsubclass || !g_papi.forward) return FALSE;
    p->hooked = g_papi.subclass(p->hwnd, video_window_proc, (UINT_PTR)p, (DWORD_PTR)p);
    return p->hooked;
}

void *planck_winio_player_open_video(uint64_t hwnd, uint64_t device,
                                    planck_winio_player_info_t *info) {
    HWND window = (HWND)(uintptr_t)hwnd;
    if (!device || !owns_window(window)) return NULL;
    win_player_ctx *p = open_player(hwnd, 1, info, NULL, NULL, NULL, 0,
                                    (ID3D11Device *)(uintptr_t)device);
    if (p && !follow_window(p)) {
        planck_winio_player_close(p);
        if (info) memset(info, 0, sizeof(*info));
        return NULL;
    }
    return p;
}

static int32_t p_present_slice(
    void *ctx, uint64_t texture_ptr, uint32_t subresource_slice,
    uint32_t width, uint32_t height, uint32_t sync_interval, uint32_t present_flags,
    int tracked, uint64_t frame_id,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    if (hr_out) {
        *hr_out = 0;
    }
    if (!ctx || texture_ptr == 0 || width == 0 || height == 0) {
        return PLANCK_WIN_ERR_INVALID;
    }
    win_player_ctx *p = (win_player_ctx *)ctx;
    if (!p->follows_window)
        return draw_slice(p, texture_ptr, subresource_slice, width, height, sync_interval,
                          present_flags, FALSE, tracked, frame_id, hr_out, err_ptr, err_len);
    if (p->busy || !owns_window(p->hwnd)) return PLANCK_WIN_ERR_INVALID;
    p->busy = TRUE;
    int32_t rc = fit_window(p, 0, 0, FALSE, hr_out, err_ptr, err_len);
    if (rc == PLANCK_WIN_OK) {
        rc = draw_slice(p, texture_ptr, subresource_slice, width, height, sync_interval,
                        present_flags, TRUE, tracked && !p->dirty, frame_id,
                        hr_out, err_ptr, err_len);
        if (rc != PLANCK_WIN_OK) p->dirty = TRUE;
    }
    finish_video(p);
    return rc;
}

int32_t planck_winio_player_present_slice(
    void *ctx, uint64_t texture_ptr, uint32_t subresource_slice,
    uint32_t width, uint32_t height, uint32_t sync_interval, uint32_t present_flags,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    return p_present_slice(ctx, texture_ptr, subresource_slice, width, height,
                           sync_interval, present_flags, 0, 0,
                           hr_out, err_ptr, err_len);
}

int32_t planck_winio_player_present_tracked(
    void *ctx, uint64_t texture_ptr, uint32_t subresource_slice,
    uint32_t width, uint32_t height, uint32_t sync_interval, uint32_t present_flags,
    uint64_t frame_id, uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    return p_present_slice(ctx, texture_ptr, subresource_slice, width, height,
                           sync_interval, present_flags, 1, frame_id,
                           hr_out, err_ptr, err_len);
}

int32_t planck_winio_player_window_dpi(uint64_t hwnd_u64, uint32_t *dpi_out) {
    ensure_papi();
    UINT dpi = 96u;
    if (g_papi.get_dpi_wnd && hwnd_u64 != 0) {
        UINT got = g_papi.get_dpi_wnd((HWND)(uintptr_t)hwnd_u64);
        if (got != 0u) {
            dpi = got;
        }
    }
    if (dpi_out) {
        *dpi_out = (uint32_t)dpi;
    }
    return PLANCK_WIN_OK;
}

void planck_winio_player_close(void *ctx) {
    if (!ctx) {
        return;
    }
    win_player_ctx *p = (win_player_ctx *)ctx;
    if (p->hooked) {
        g_papi.unsubclass(p->hwnd, video_window_proc, (UINT_PTR)p);
        p->hooked = FALSE;
    }
    if (p->busy) {
        p->closing = TRUE;
        return;
    }
    if (p->picture) ID3D11Texture2D_Release(p->picture);
    player_reset_processor(&p->video);
    if (p->dcomp_target && p->dcomp_dev) {
        typedef uint32_t (WINAPI *pfn_sr)(com_obj *, com_obj *);
        typedef uint32_t (WINAPI *pfn_cm)(com_obj *);
        (void)((pfn_sr)p->dcomp_target->vtbl[VT_DCOMP_TARGET_SET_ROOT])(p->dcomp_target, NULL);
        (void)((pfn_cm)p->dcomp_dev->vtbl[VT_DCOMP_COMMIT])(p->dcomp_dev);
    }
    c_rel(&p->dcomp_visual);
    c_rel(&p->dcomp_target);
    c_rel(&p->dcomp_dev);
    c_rel(&p->swapchain);
    c_rel(&p->context);
    c_rel(&p->device);
    free(p);
}

#else /* !_WIN32 */
typedef int planck_winio_player_non_windows_tu;
#endif /* _WIN32 */
