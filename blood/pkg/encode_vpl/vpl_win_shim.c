// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0
//
// Windows C11 runtime-loaded shim for Intel oneVPL (libvpl.dll / libmfx-gen.dll).
// Drives oneVPL 2.x dispatcher and D3D11 surface copy/encode with zero
// compile-time Intel SDK dependency (direct port of pkg/encode/vpl/*.go).

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    PLANCK_VPL_OK = 0,
    PLANCK_VPL_ERR_INVALID_ARG = -1,
    PLANCK_VPL_ERR_UNSUPPORTED = -2,
    PLANCK_VPL_ERR_NOT_AVAILABLE = -3,
    PLANCK_VPL_ERR_DROPPED = -4,
    PLANCK_VPL_ERR_CLOSED = -5,
    PLANCK_VPL_ERR_VPL = -6,
    PLANCK_VPL_ERR_UNSUPPORTED_PLATFORM = -100,
};

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

void planck_vpl_close(uint64_t handle);

enum {
    VPL_SIZE_VIDEO_PARAM = 208,
    VPL_VP_MFX = 16,
    VPL_VP_EXT_PARAM = 192,
    VPL_VP_NUM_EXT_PARAM = 200,
    VPL_MFX_BRC_MULT = 30,
    VPL_MFX_TARGET_KBPS = 126,
    VPL_MFX_MAX_KBPS = 128,

    VPL_SIZE_EXT_CO = 64,
    VPL_SIZE_EXT_CO3 = 512,
    VPL_SIZE_EXT_VSI = 20,

    VPL_SIZE_BITSTREAM = 72,
    VPL_BS_TIMESTAMP = 32,
    VPL_BS_DATA = 40,
    VPL_BS_DATA_OFFSET = 48,
    VPL_BS_DATA_LENGTH = 52,
    VPL_BS_MAX_LENGTH = 56,
    VPL_BS_FRAME_TYPE = 62,

    VPL_SURF_INTERFACE = 0,
    VPL_SURF_DATA = 88,
    VPL_FD_TIMESTAMP = 32,
    VPL_SFI_RELEASE = 24,
    VPL_SFI_NATIVE_HANDLE = 56,

    VPL_SIZE_ENCODE_CTRL = 56,
    VPL_EC_FRAME_TYPE = 32,

    VPL_HANDLE_D3D11_DEVICE = 3,
    VPL_IMPL_HARDWARE = 2,
    VPL_ACCEL_D3D11 = 768,
    VPL_VENDOR_INTEL = 0x8086,
    VPL_VARIANT_U32 = 5,
    VPL_VARIANT_VERSION = 0x0100,

    VPL_FRAME_I = 1,
    VPL_FRAME_REF = 64,
    VPL_FRAME_IDR = 128,

    VPL_ERR_MORE_DATA = -10,
    VPL_WRN_DEVICE_BUSY = 2,
    VPL_SYNC_TIMEOUT_MS = 2000,

    VPL_ID_IMPL = 4,
    VPL_ID_ACCEL = 8,
    VPL_ID_API_VERSION = 12,
    VPL_ID_IMPL_NAME = 16,
    VPL_ID_VENDOR_ID = 304,
    VPL_ID_ENC_NUM_CODECS = 520,
    VPL_ID_ENC_CODECS = 528,

    // The encoder description's codecs, their profiles and memory types.
    VPL_ENC_SIZE = 32,
    VPL_ENC_NUM_PROFILES = 22,
    VPL_ENC_PROFILES = 24,
    VPL_PROF_SIZE = 32,
    VPL_PROF_NUM_MEM = 18,
    VPL_PROF_MEM_DESC = 24,
    VPL_MEM_SIZE = 56,
    VPL_MEM_WIDTH_MAX = 8,
    VPL_MEM_HEIGHT_MAX = 20,
    VPL_CODEC_HEVC = 1129727304,
};

typedef struct com_obj {
    void **vtbl;
} com_obj;

typedef struct d3d11_box {
    uint32_t left;
    uint32_t top;
    uint32_t front;
    uint32_t right;
    uint32_t bottom;
    uint32_t back;
} d3d11_box;

typedef struct com_guid {
    uint32_t data1;
    uint16_t data2;
    uint16_t data3;
    uint8_t data4[8];
} com_guid;

static const com_guid IID_ID3D10_MULTITHREAD = {
    0x9b7e4e00u, 0x342cu, 0x4106u, {0xa1u, 0x9fu, 0x4fu, 0x27u, 0x04u, 0xf6u, 0x89u, 0xf0u}
};

typedef void * (WINAPI *pfn_mfx_load)(void);
typedef void (WINAPI *pfn_mfx_unload)(void *loader);
typedef int32_t (WINAPI *pfn_mfx_enum)(void *loader, uint32_t i, uint32_t fmt, void **desc);
typedef int32_t (WINAPI *pfn_mfx_release_desc)(void *loader, void *desc);
typedef void * (WINAPI *pfn_mfx_create_cfg)(void *loader);
typedef int32_t (WINAPI *pfn_mfx_set_filter)(void *cfg, const uint8_t *name, const void *variant);
typedef int32_t (WINAPI *pfn_mfx_create_session)(void *loader, uint32_t i, void **session);
typedef int32_t (WINAPI *pfn_mfx_close)(void *session);
typedef int32_t (WINAPI *pfn_mfx_query_ver)(void *session, uint32_t *ver);
typedef int32_t (WINAPI *pfn_mfx_query_impl)(void *session, int32_t *impl);
typedef int32_t (WINAPI *pfn_mfx_set_handle)(void *session, int32_t type, void *hdl);
typedef int32_t (WINAPI *pfn_mfx_sync)(void *session, void *syncp, uint32_t wait);
typedef int32_t (WINAPI *pfn_mfx_enc_init)(void *session, void *par);
typedef int32_t (WINAPI *pfn_mfx_enc_reset)(void *session, void *par);
typedef int32_t (WINAPI *pfn_mfx_enc_close)(void *session);
typedef int32_t (WINAPI *pfn_mfx_enc_get_param)(void *session, void *par);
typedef int32_t (WINAPI *pfn_mfx_enc_frame_async)(void *session, void *ctrl, void *surf, void *bs, void **syncp);
typedef int32_t (WINAPI *pfn_mfx_get_surf)(void *session, void **surf);

typedef struct vpl_api {
    HMODULE dll;
    pfn_mfx_load load;
    pfn_mfx_unload unload;
    pfn_mfx_enum enum_impl;
    pfn_mfx_release_desc release_desc;
    pfn_mfx_create_cfg create_cfg;
    pfn_mfx_set_filter set_filter;
    pfn_mfx_create_session create_session;
    pfn_mfx_close close;
    pfn_mfx_query_ver query_ver;
    pfn_mfx_query_impl query_impl;
    pfn_mfx_set_handle set_handle;
    pfn_mfx_sync sync_op;
    pfn_mfx_enc_init enc_init;
    pfn_mfx_enc_reset enc_reset;
    pfn_mfx_enc_close enc_close;
    pfn_mfx_enc_get_param enc_get_param;
    pfn_mfx_enc_frame_async enc_frame_async;
    pfn_mfx_get_surf get_surf;
} vpl_api;

static vpl_api g_vpl;
static INIT_ONCE g_vpl_once = INIT_ONCE_STATIC_INIT;

static void write_err(uint8_t *buf, size_t cap, const char *msg) {
    if (!buf || cap == 0 || !msg) return;
    size_t n = strlen(msg);
    if (n >= cap) n = cap - 1;
    memcpy(buf, msg, n);
    buf[n] = '\0';
}

static void write_mfx_err(uint8_t *buf, size_t cap, const char *call, int32_t st) {
    if (!buf || cap == 0) return;
    (void)snprintf((char *)buf, cap, "vpl: %s: mfxStatus %d", call, st);
}

static void put16_le(uint8_t *b, size_t off, uint16_t v) {
    b[off] = (uint8_t)(v & 0xffu);
    b[off + 1] = (uint8_t)((v >> 8) & 0xffu);
}

static void put32_le(uint8_t *b, size_t off, uint32_t v) {
    b[off] = (uint8_t)(v & 0xffu);
    b[off + 1] = (uint8_t)((v >> 8) & 0xffu);
    b[off + 2] = (uint8_t)((v >> 16) & 0xffu);
    b[off + 3] = (uint8_t)((v >> 24) & 0xffu);
}

static void put64_le(uint8_t *b, size_t off, uint64_t v) {
    for (size_t i = 0; i < 8; i++) {
        b[off + i] = (uint8_t)((v >> (8 * i)) & 0xffu);
    }
}

static uint16_t get16_le(const uint8_t *b, size_t off) {
    return (uint16_t)((uint16_t)b[off] | ((uint16_t)b[off + 1] << 8));
}

static uint32_t get32_le(const uint8_t *b, size_t off) {
    return (uint32_t)b[off]
        | ((uint32_t)b[off + 1] << 8)
        | ((uint32_t)b[off + 2] << 16)
        | ((uint32_t)b[off + 3] << 24);
}

static uint64_t get64_le(const uint8_t *b, size_t off) {
    uint64_t v = 0;
    for (size_t i = 0; i < 8; i++) {
        v |= ((uint64_t)b[off + i]) << (8 * i);
    }
    return v;
}

typedef struct vpl_load_ctx {
    uint8_t *err_buf;
    size_t err_len;
} vpl_load_ctx;

static BOOL CALLBACK vpl_load_once_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)ctx;
    vpl_load_ctx *lc = (vpl_load_ctx *)param;
    HMODULE dll = LoadLibraryW(L"libvpl.dll");
    if (!dll) {
        dll = LoadLibraryW(L"libmfx-gen.dll");
    }
    if (!dll) {
        write_err(lc->err_buf, lc->err_len, "vpl: failed to load libvpl.dll or libmfx-gen.dll");
        return FALSE;
    }
    vpl_api tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.dll = dll;
    tmp.load = (pfn_mfx_load)(void *)GetProcAddress(dll, "MFXLoad");
    tmp.unload = (pfn_mfx_unload)(void *)GetProcAddress(dll, "MFXUnload");
    tmp.enum_impl = (pfn_mfx_enum)(void *)GetProcAddress(dll, "MFXEnumImplementations");
    tmp.release_desc = (pfn_mfx_release_desc)(void *)GetProcAddress(dll, "MFXDispReleaseImplDescription");
    tmp.create_cfg = (pfn_mfx_create_cfg)(void *)GetProcAddress(dll, "MFXCreateConfig");
    tmp.set_filter = (pfn_mfx_set_filter)(void *)GetProcAddress(dll, "MFXSetConfigFilterProperty");
    tmp.create_session = (pfn_mfx_create_session)(void *)GetProcAddress(dll, "MFXCreateSession");
    tmp.close = (pfn_mfx_close)(void *)GetProcAddress(dll, "MFXClose");
    tmp.query_ver = (pfn_mfx_query_ver)(void *)GetProcAddress(dll, "MFXQueryVersion");
    tmp.query_impl = (pfn_mfx_query_impl)(void *)GetProcAddress(dll, "MFXQueryIMPL");
    tmp.set_handle = (pfn_mfx_set_handle)(void *)GetProcAddress(dll, "MFXVideoCORE_SetHandle");
    tmp.sync_op = (pfn_mfx_sync)(void *)GetProcAddress(dll, "MFXVideoCORE_SyncOperation");
    tmp.enc_init = (pfn_mfx_enc_init)(void *)GetProcAddress(dll, "MFXVideoENCODE_Init");
    tmp.enc_reset = (pfn_mfx_enc_reset)(void *)GetProcAddress(dll, "MFXVideoENCODE_Reset");
    tmp.enc_close = (pfn_mfx_enc_close)(void *)GetProcAddress(dll, "MFXVideoENCODE_Close");
    tmp.enc_get_param = (pfn_mfx_enc_get_param)(void *)GetProcAddress(dll, "MFXVideoENCODE_GetVideoParam");
    tmp.enc_frame_async = (pfn_mfx_enc_frame_async)(void *)GetProcAddress(dll, "MFXVideoENCODE_EncodeFrameAsync");
    tmp.get_surf = (pfn_mfx_get_surf)(void *)GetProcAddress(dll, "MFXMemory_GetSurfaceForEncode");

    if (!tmp.load || !tmp.unload || !tmp.create_cfg || !tmp.set_filter ||
        !tmp.create_session || !tmp.close || !tmp.set_handle || !tmp.sync_op ||
        !tmp.enc_init || !tmp.enc_reset || !tmp.enc_close || !tmp.enc_get_param ||
        !tmp.enc_frame_async || !tmp.get_surf) {
        write_err(lc->err_buf, lc->err_len, "vpl: oneVPL DLL missing required MFX* entry points");
        return FALSE;
    }
    g_vpl = tmp;
    return TRUE;
}

static int32_t ensure_vpl_loaded(uint8_t *err_buf, size_t err_len) {
    vpl_load_ctx lc = {err_buf, err_len};
    if (!InitOnceExecuteOnce(&g_vpl_once, vpl_load_once_cb, &lc, NULL)) {
        return PLANCK_VPL_ERR_NOT_AVAILABLE;
    }
    return PLANCK_VPL_OK;
}

static int32_t set_filter_u32(void *loader, const char *name, uint32_t val, int32_t *st_out, uint8_t *err_buf, size_t err_len) {
    void *cfg = g_vpl.create_cfg(loader);
    if (!cfg) {
        write_err(err_buf, err_len, "vpl: MFXCreateConfig failed");
        return PLANCK_VPL_ERR_VPL;
    }
    uint8_t vr[16];
    memset(vr, 0, sizeof(vr));
    put16_le(vr, 0, VPL_VARIANT_VERSION);
    put32_le(vr, 4, VPL_VARIANT_U32);
    put32_le(vr, 8, val);
    int32_t st = g_vpl.set_filter(cfg, (const uint8_t *)name, vr);
    if (st < 0) {
        if (st_out) *st_out = st;
        write_mfx_err(err_buf, err_len, "MFXSetConfigFilterProperty", st);
        return PLANCK_VPL_ERR_VPL;
    }
    return PLANCK_VPL_OK;
}

typedef struct vpl_encoder_state {
    void *loader;
    void *session;
    com_obj *ctx;
    int enc_inited;
    uint8_t par[VPL_SIZE_VIDEO_PARAM];
    uint8_t co[VPL_SIZE_EXT_CO];
    uint8_t co3[VPL_SIZE_EXT_CO3];
    uint8_t vsi[VPL_SIZE_EXT_VSI];
    void *ext_list[3];
    uint8_t bs[VPL_SIZE_BITSTREAM];
    uint8_t ctrl[VPL_SIZE_ENCODE_CTRL];
    uint8_t *bs_data;
    size_t bs_cap;
    size_t last_off;
    size_t last_len;
    d3d11_box box;
} vpl_encoder_state;

int32_t planck_vpl_is_windows(void) {
    return 1;
}

int32_t planck_vpl_runtime_available(void) {
    uint8_t err[64];
    return ensure_vpl_loaded(err, sizeof(err)) == PLANCK_VPL_OK ? 1 : 0;
}

int32_t planck_vpl_probe_summary(
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (out_len) *out_len = 0;
    if (status_out) *status_out = 0;
    int32_t rc = ensure_vpl_loaded(err_buf, err_len);
    if (rc != PLANCK_VPL_OK) return rc;

    void *loader = g_vpl.load();
    if (!loader) {
        write_err(err_buf, err_len, "vpl: MFXLoad returned no loader");
        return PLANCK_VPL_ERR_VPL;
    }

    size_t pos = 0;
    for (uint32_t i = 0; g_vpl.enum_impl && g_vpl.release_desc; i++) {
        void *desc = NULL;
        if (g_vpl.enum_impl(loader, i, 1u, &desc) != 0 || !desc) {
            break;
        }
        const uint8_t *d = (const uint8_t *)desc;
        uint32_t impl_id = get32_le(d, VPL_ID_IMPL);
        uint32_t accel = get32_le(d, VPL_ID_ACCEL);
        uint16_t minor = get16_le(d, VPL_ID_API_VERSION);
        uint16_t major = get16_le(d, VPL_ID_API_VERSION + 2);
        uint32_t vendor = get32_le(d, VPL_ID_VENDOR_ID);
        char name[33];
        memcpy(name, d + VPL_ID_IMPL_NAME, 32);
        name[32] = '\0';
        g_vpl.release_desc(loader, desc);

        if (out_buf && pos < out_cap) {
            int n = snprintf(
                (char *)out_buf + pos,
                out_cap - pos,
                "%s impl=%u accel=%u api=%u.%u vendor=0x%04x\n",
                name, impl_id, accel, major, minor, vendor);
            if (n > 0) {
                size_t add = (size_t)n;
                pos += (pos + add < out_cap) ? add : (out_cap - pos - 1);
            }
        }
    }
    g_vpl.unload(loader);
    if (out_len) *out_len = pos;
    return PLANCK_VPL_OK;
}

// One field of an encoder description that the dispatcher owns.
static const uint8_t *desc_ptr(const uint8_t *b, size_t off) {
    return (const uint8_t *)(uintptr_t)get64_le(b, off);
}

// What the Intel hardware's HEVC encoder is described with. The profiles say
// which formats it codes: 1 Main, 2 Main 10, 4 the range extensions.
static void read_hevc(const uint8_t *d, uint32_t *caps) {
    const uint8_t *codecs = desc_ptr(d, VPL_ID_ENC_CODECS);
    uint16_t n = get16_le(d, VPL_ID_ENC_NUM_CODECS);
    for (uint16_t c = 0; codecs && c < n; c++) {
        const uint8_t *e = codecs + (size_t)c * VPL_ENC_SIZE;
        if (get32_le(e, 0) != VPL_CODEC_HEVC) {
            continue;
        }
        caps[0] = 1u;
        const uint8_t *profiles = desc_ptr(e, VPL_ENC_PROFILES);
        for (uint16_t p = 0; profiles && p < get16_le(e, VPL_ENC_NUM_PROFILES); p++) {
            const uint8_t *pr = profiles + (size_t)p * VPL_PROF_SIZE;
            uint32_t profile = get32_le(pr, 0);
            if (profile == 2u) caps[1] = 1u;
            if (profile == 4u) caps[2] = 1u;
            const uint8_t *mems = desc_ptr(pr, VPL_PROF_MEM_DESC);
            for (uint16_t m = 0; mems && m < get16_le(pr, VPL_PROF_NUM_MEM); m++) {
                const uint8_t *md = mems + (size_t)m * VPL_MEM_SIZE;
                uint32_t w = get32_le(md, VPL_MEM_WIDTH_MAX);
                uint32_t h = get32_le(md, VPL_MEM_HEIGHT_MAX);
                if (w > caps[3]) caps[3] = w;
                if (h > caps[4]) caps[4] = h;
            }
        }
    }
}

// caps: found, 10-bit, 4:4:4, max width, max height. Found only when a session
// opens too, which proves that the runtime behind the description loads.
int32_t planck_vpl_probe_hevc(
    uint32_t *caps,
    size_t caps_len,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (status_out) *status_out = 0;
    if (!caps || caps_len < 5) {
        return PLANCK_VPL_ERR_INVALID_ARG;
    }
    memset(caps, 0, sizeof(uint32_t) * 5);
    int32_t rc = ensure_vpl_loaded(err_buf, err_len);
    if (rc != PLANCK_VPL_OK) return rc;
    void *loader = g_vpl.load();
    if (!loader || !g_vpl.enum_impl || !g_vpl.release_desc) {
        if (loader) g_vpl.unload(loader);
        write_err(err_buf, err_len, "vpl: the dispatcher lists no implementations");
        return PLANCK_VPL_ERR_VPL;
    }
    for (uint32_t i = 0; !caps[0]; i++) {
        void *desc = NULL;
        if (g_vpl.enum_impl(loader, i, 1u, &desc) != 0 || !desc) {
            break;
        }
        const uint8_t *d = (const uint8_t *)desc;
        if (get32_le(d, VPL_ID_VENDOR_ID) == VPL_VENDOR_INTEL && get32_le(d, VPL_ID_IMPL) == VPL_IMPL_HARDWARE) {
            read_hevc(d, caps);
        }
        g_vpl.release_desc(loader, desc);
        if (caps[0]) {
            void *session = NULL;
            int32_t st = g_vpl.create_session(loader, i, &session);
            if (st < 0 || !session) {
                if (status_out) *status_out = st;
                memset(caps, 0, sizeof(uint32_t) * 5);
                continue;
            }
            (void)g_vpl.close(session);
        }
    }
    g_vpl.unload(loader);
    return PLANCK_VPL_OK;
}

int32_t planck_vpl_open(
    uint64_t d3d11_device,
    const uint8_t *video_param,
    size_t video_param_len,
    const uint8_t *ext_co,
    size_t ext_co_len,
    const uint8_t *ext_co3,
    size_t ext_co3_len,
    const uint8_t *ext_vsi,
    size_t ext_vsi_len,
    uint32_t width,
    uint32_t height,
    uint32_t *brc_mult_out,
    uint64_t *handle_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (handle_out) *handle_out = 0;
    if (status_out) *status_out = 0;
    if (d3d11_device == 0 || width == 0 || height == 0 ||
        (uint64_t)width * (uint64_t)height > (uint64_t)(UINT32_MAX / 4u) ||
        video_param_len != VPL_SIZE_VIDEO_PARAM ||
        ext_co_len != VPL_SIZE_EXT_CO || ext_co3_len != VPL_SIZE_EXT_CO3 ||
        (ext_vsi_len != 0 && ext_vsi_len != VPL_SIZE_EXT_VSI)) {
        write_err(err_buf, err_len, "vpl: invalid parameter buffer sizes or frame dimensions");
        return PLANCK_VPL_ERR_INVALID_ARG;
    }

    int32_t rc = ensure_vpl_loaded(err_buf, err_len);
    if (rc != PLANCK_VPL_OK) return rc;

    void *loader = g_vpl.load();
    if (!loader) {
        write_err(err_buf, err_len, "vpl: MFXLoad returned no loader");
        return PLANCK_VPL_ERR_VPL;
    }

    if ((rc = set_filter_u32(loader, "mfxImplDescription.Impl", VPL_IMPL_HARDWARE, status_out, err_buf, err_len)) != PLANCK_VPL_OK ||
        (rc = set_filter_u32(loader, "mfxImplDescription.AccelerationMode", VPL_ACCEL_D3D11, status_out, err_buf, err_len)) != PLANCK_VPL_OK ||
        (rc = set_filter_u32(loader, "mfxImplDescription.VendorID", VPL_VENDOR_INTEL, status_out, err_buf, err_len)) != PLANCK_VPL_OK) {
        g_vpl.unload(loader);
        return rc;
    }

    void *session = NULL;
    int32_t st = g_vpl.create_session(loader, 0u, &session);
    if (st < 0 || !session) {
        g_vpl.unload(loader);
        if (status_out) *status_out = st;
        write_mfx_err(err_buf, err_len, "MFXCreateSession", st);
        return PLANCK_VPL_ERR_VPL;
    }

    // Enable D3D11 multithread protection so oneVPL worker threads can share the device.
    com_obj *dev = (com_obj *)(uintptr_t)d3d11_device;
    com_obj *mt = NULL;
    typedef int32_t (WINAPI *pfn_qi)(com_obj *, const com_guid *, void **);
    typedef int32_t (WINAPI *pfn_set_mt)(com_obj *, int32_t);
    typedef uint32_t (WINAPI *pfn_rel)(com_obj *);
    if (((pfn_qi)dev->vtbl[0])(dev, &IID_ID3D10_MULTITHREAD, (void **)&mt) >= 0 && mt) {
        (void)((pfn_set_mt)mt->vtbl[5])(mt, 1);
        (void)((pfn_rel)mt->vtbl[2])(mt);
    }

    st = g_vpl.set_handle(session, VPL_HANDLE_D3D11_DEVICE, (void *)dev);
    if (st < 0) {
        g_vpl.close(session);
        g_vpl.unload(loader);
        if (status_out) *status_out = st;
        write_mfx_err(err_buf, err_len, "MFXVideoCORE_SetHandle", st);
        return PLANCK_VPL_ERR_VPL;
    }

    com_obj *ctx = NULL;
    typedef void (WINAPI *pfn_get_ctx)(com_obj *, com_obj **);
    ((pfn_get_ctx)dev->vtbl[40])(dev, &ctx);

    vpl_encoder_state *enc = (vpl_encoder_state *)calloc(1, sizeof(vpl_encoder_state));
    if (!enc) {
        if (ctx) (void)((pfn_rel)ctx->vtbl[2])(ctx);
        g_vpl.close(session);
        g_vpl.unload(loader);
        write_err(err_buf, err_len, "vpl: out of memory");
        return PLANCK_VPL_ERR_VPL;
    }

    enc->loader = loader;
    enc->session = session;
    enc->ctx = ctx;
    memcpy(enc->par, video_param, VPL_SIZE_VIDEO_PARAM);
    memcpy(enc->co, ext_co, VPL_SIZE_EXT_CO);
    memcpy(enc->co3, ext_co3, VPL_SIZE_EXT_CO3);

    uint16_t num_ext = 2;
    enc->ext_list[0] = enc->co3;
    enc->ext_list[1] = enc->co;
    if (ext_vsi_len == VPL_SIZE_EXT_VSI && ext_vsi) {
        memcpy(enc->vsi, ext_vsi, VPL_SIZE_EXT_VSI);
        enc->ext_list[2] = enc->vsi;
        num_ext = 3;
    }
    put64_le(enc->par, VPL_VP_EXT_PARAM, (uint64_t)(uintptr_t)enc->ext_list);
    put16_le(enc->par, VPL_VP_NUM_EXT_PARAM, num_ext);

    st = g_vpl.enc_init(session, enc->par);
    if (st < 0) {
        if (status_out) *status_out = st;
        write_mfx_err(err_buf, err_len, "MFXVideoENCODE_Init", st);
        planck_vpl_close((uint64_t)(uintptr_t)enc);
        return PLANCK_VPL_ERR_VPL;
    }
    enc->enc_inited = 1;

    st = g_vpl.enc_get_param(session, enc->par);
    if (st < 0) {
        if (status_out) *status_out = st;
        write_mfx_err(err_buf, err_len, "MFXVideoENCODE_GetVideoParam", st);
        planck_vpl_close((uint64_t)(uintptr_t)enc);
        return PLANCK_VPL_ERR_VPL;
    }

    size_t bs_cap = (size_t)width * (size_t)height * 4u;
    if (bs_cap < (1u << 20)) bs_cap = (1u << 20);
    enc->bs_data = (uint8_t *)malloc(bs_cap);
    if (!enc->bs_data) {
        planck_vpl_close((uint64_t)(uintptr_t)enc);
        write_err(err_buf, err_len, "vpl: out of memory allocating bitstream buffer");
        return PLANCK_VPL_ERR_VPL;
    }
    enc->bs_cap = bs_cap;
    put64_le(enc->bs, VPL_BS_DATA, (uint64_t)(uintptr_t)enc->bs_data);
    put32_le(enc->bs, VPL_BS_MAX_LENGTH, (uint32_t)bs_cap);
    put16_le(enc->ctrl, VPL_EC_FRAME_TYPE, (uint16_t)(VPL_FRAME_I | VPL_FRAME_IDR | VPL_FRAME_REF));
    enc->box.right = width;
    enc->box.bottom = height;
    enc->box.back = 1u;

    if (brc_mult_out) {
        *brc_mult_out = (uint32_t)get16_le(enc->par, VPL_VP_MFX + VPL_MFX_BRC_MULT);
    }
    if (handle_out) *handle_out = (uint64_t)(uintptr_t)enc;
    return PLANCK_VPL_OK;
}

int32_t planck_vpl_encode_surface(
    uint64_t handle,
    uint64_t d3d11_texture,
    int64_t pts,
    uint32_t force_key,
    uint32_t *keyframe_out,
    int64_t *out_pts_out,
    size_t *coded_len_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    vpl_encoder_state *enc = (vpl_encoder_state *)(uintptr_t)handle;
    if (!enc || !enc->session || !enc->ctx) {
        write_err(err_buf, err_len, "vpl: encoder is closed");
        return PLANCK_VPL_ERR_CLOSED;
    }
    if (d3d11_texture == 0) {
        write_err(err_buf, err_len, "vpl: null D3D11 texture");
        return PLANCK_VPL_ERR_INVALID_ARG;
    }

    void *surf = NULL;
    int32_t st = g_vpl.get_surf(enc->session, &surf);
    if (st < 0 || !surf) {
        if (status_out) *status_out = st;
        write_mfx_err(err_buf, err_len, "MFXMemory_GetSurfaceForEncode", st);
        return PLANCK_VPL_ERR_VPL;
    }

    uint8_t *surf_bytes = (uint8_t *)surf;
    uint8_t *sfi = (uint8_t *)(uintptr_t)get64_le(surf_bytes, VPL_SURF_INTERFACE);
    if (!sfi) {
        write_err(err_buf, err_len, "vpl: surface missing FrameInterface");
        return PLANCK_VPL_ERR_VPL;
    }
    typedef int32_t (WINAPI *pfn_sfi_release)(void *);
    typedef int32_t (WINAPI *pfn_sfi_native)(void *, void **, uint32_t *);
    pfn_sfi_release sfi_release = (pfn_sfi_release)(uintptr_t)get64_le(sfi, VPL_SFI_RELEASE);
    pfn_sfi_native sfi_native = (pfn_sfi_native)(uintptr_t)get64_le(sfi, VPL_SFI_NATIVE_HANDLE);
    if (!sfi_release || !sfi_native) {
        if (sfi_release) (void)sfi_release(surf);
        write_err(err_buf, err_len, "vpl: surface FrameInterface missing callbacks");
        return PLANCK_VPL_ERR_VPL;
    }

    void *native_tex = NULL;
    uint32_t res_type = 0;
    st = sfi_native(surf, &native_tex, &res_type);
    if (st < 0 || !native_tex) {
        (void)sfi_release(surf);
        if (status_out) *status_out = st;
        write_mfx_err(err_buf, err_len, "GetNativeHandle", st);
        return PLANCK_VPL_ERR_VPL;
    }

    typedef void (WINAPI *pfn_copy_subres)(com_obj *, void *, uint32_t, uint32_t, uint32_t, uint32_t, void *, uint32_t, const d3d11_box *);
    ((pfn_copy_subres)enc->ctx->vtbl[46])(
        enc->ctx, native_tex, 0u, 0u, 0u, 0u, (void *)(uintptr_t)d3d11_texture, 0u, &enc->box);

    put64_le(surf_bytes, VPL_SURF_DATA + VPL_FD_TIMESTAMP, (uint64_t)pts);
    put32_le(enc->bs, VPL_BS_DATA_OFFSET, 0u);
    put32_le(enc->bs, VPL_BS_DATA_LENGTH, 0u);

    void *ctrl_ptr = force_key ? (void *)enc->ctrl : NULL;
    void *syncp = NULL;
    do {
        st = g_vpl.enc_frame_async(enc->session, ctrl_ptr, surf, enc->bs, &syncp);
    } while (st == VPL_WRN_DEVICE_BUSY);

    (void)sfi_release(surf);

    if (st == VPL_ERR_MORE_DATA) {
        return PLANCK_VPL_ERR_DROPPED;
    }
    if (st < 0) {
        if (status_out) *status_out = st;
        write_mfx_err(err_buf, err_len, "MFXVideoENCODE_EncodeFrameAsync", st);
        return PLANCK_VPL_ERR_VPL;
    }
    if (!syncp) {
        return PLANCK_VPL_ERR_DROPPED;
    }

    st = g_vpl.sync_op(enc->session, syncp, VPL_SYNC_TIMEOUT_MS);
    if (st < 0) {
        if (status_out) *status_out = st;
        write_mfx_err(err_buf, err_len, "MFXVideoCORE_SyncOperation", st);
        return PLANCK_VPL_ERR_VPL;
    }

    uint32_t off = get32_le(enc->bs, VPL_BS_DATA_OFFSET);
    uint32_t len = get32_le(enc->bs, VPL_BS_DATA_LENGTH);
    if ((uint64_t)off + (uint64_t)len > (uint64_t)enc->bs_cap) {
        write_err(err_buf, err_len, "vpl: bitstream output exceeds buffer capacity");
        return PLANCK_VPL_ERR_VPL;
    }
    uint16_t ft = get16_le(enc->bs, VPL_BS_FRAME_TYPE);
    int64_t out_pts = (int64_t)get64_le(enc->bs, VPL_BS_TIMESTAMP);

    enc->last_off = (size_t)off;
    enc->last_len = (size_t)len;
    if (keyframe_out) *keyframe_out = ((ft & (VPL_FRAME_I | VPL_FRAME_IDR)) != 0u) ? 1u : 0u;
    if (out_pts_out) *out_pts_out = out_pts;
    if (coded_len_out) *coded_len_out = (size_t)len;
    return PLANCK_VPL_OK;
}

int32_t planck_vpl_copy_output(
    uint64_t handle,
    uint8_t *dst,
    size_t dst_len
) {
    vpl_encoder_state *enc = (vpl_encoder_state *)(uintptr_t)handle;
    if (!enc) return PLANCK_VPL_ERR_CLOSED;
    if (enc->last_len > dst_len || enc->last_off + enc->last_len > enc->bs_cap) {
        return PLANCK_VPL_ERR_INVALID_ARG;
    }
    if (enc->last_len > 0 && dst && enc->bs_data) {
        memcpy(dst, enc->bs_data + enc->last_off, enc->last_len);
    }
    return PLANCK_VPL_OK;
}

int32_t planck_vpl_set_bitrate(
    uint64_t handle,
    uint32_t target_kbps_scaled,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    vpl_encoder_state *enc = (vpl_encoder_state *)(uintptr_t)handle;
    if (!enc || !enc->session) {
        write_err(err_buf, err_len, "vpl: encoder is closed");
        return PLANCK_VPL_ERR_CLOSED;
    }
    if (target_kbps_scaled == 0 || target_kbps_scaled > 0xffffu) {
        write_err(err_buf, err_len, "vpl: scaled bitrate out of range");
        return PLANCK_VPL_ERR_INVALID_ARG;
    }
    put16_le(enc->par, VPL_VP_MFX + VPL_MFX_TARGET_KBPS, (uint16_t)target_kbps_scaled);
    put16_le(enc->par, VPL_VP_MFX + VPL_MFX_MAX_KBPS, (uint16_t)target_kbps_scaled);
    int32_t st = g_vpl.enc_reset(enc->session, enc->par);
    if (st < 0) {
        if (status_out) *status_out = st;
        write_mfx_err(err_buf, err_len, "MFXVideoENCODE_Reset", st);
        return PLANCK_VPL_ERR_VPL;
    }
    return PLANCK_VPL_OK;
}

void planck_vpl_close(uint64_t handle) {
    vpl_encoder_state *enc = (vpl_encoder_state *)(uintptr_t)handle;
    if (!enc) return;
    if (enc->session) {
        if (enc->enc_inited && g_vpl.enc_close) (void)g_vpl.enc_close(enc->session);
        if (g_vpl.close) (void)g_vpl.close(enc->session);
        enc->session = NULL;
        enc->enc_inited = 0;
    }
    if (enc->ctx) {
        typedef uint32_t (WINAPI *pfn_rel)(com_obj *);
        (void)((pfn_rel)enc->ctx->vtbl[2])(enc->ctx);
        enc->ctx = NULL;
    }
    if (enc->loader) {
        if (g_vpl.unload) g_vpl.unload(enc->loader);
        enc->loader = NULL;
    }
    free(enc->bs_data);
    free(enc);
}
