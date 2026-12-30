// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0
//
// Windows C11 runtime-loaded shim for AMD Advanced Media Framework (amfrt64.dll).
// Drives AMF's C vtables directly via LoadLibraryW / GetProcAddress with zero
// compile-time AMF SDK dependency (direct port of pkg/encode/amf/amf_windows.go).

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    PLANCK_AMF_OK = 0,
    PLANCK_AMF_ERR_INVALID_ARG = -1,
    PLANCK_AMF_ERR_UNSUPPORTED = -2,
    PLANCK_AMF_ERR_NOT_AVAILABLE = -3,
    PLANCK_AMF_ERR_NO_OUTPUT = -4,
    PLANCK_AMF_ERR_CLOSED = -5,
    PLANCK_AMF_ERR_AMF = -6,
    PLANCK_AMF_ERR_UNSUPPORTED_PLATFORM = -100,
};

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

// Vtable slots from amf/public/include (AMF 1.5.3).
enum {
    VT_FACTORY_CREATE_CONTEXT = 0,
    VT_FACTORY_CREATE_COMPONENT = 1,

    VT_IF_RELEASE = 1,
    VT_IF_QUERY_INTERFACE = 2,
    VT_PS_SET_PROPERTY = 3,
    VT_PS_GET_PROPERTY = 4,

    VT_CTX_TERMINATE = 13,
    VT_CTX_INIT_DX11 = 18,
    VT_CTX_CREATE_SURFACE_FROM_DX11 = 49,

    VT_COMP_INIT = 17,
    VT_COMP_TERMINATE = 19,
    VT_COMP_SUBMIT_INPUT = 22,
    VT_COMP_QUERY_OUTPUT = 23,
    VT_COMP_GET_CAPS = 26,

    VT_CAPS_GET_ACCEL = 13,
    VT_CAPS_GET_INPUT_CAPS = 14,
    VT_IO_GET_WIDTH_RANGE = 3,
    VT_IO_GET_HEIGHT_RANGE = 4,
    VT_IO_GET_NUM_FORMATS = 6,
    VT_IO_GET_FORMAT_AT = 7,

    VT_DATA_SET_PTS = 19,
    VT_DATA_GET_PTS = 20,

    VT_BUF_GET_SIZE = 24,
    VT_BUF_GET_NATIVE = 25,
};

enum {
    AMF_OK = 0,
    AMF_DX11_0 = 110,

    AMF_VARIANT_BOOL = 1,
    AMF_VARIANT_INT64 = 2,
    AMF_VARIANT_SIZE = 5,
    AMF_VARIANT_RATE = 7,

};

typedef struct amf_iface {
    void **vtbl;
} amf_iface;

typedef struct amf_variant {
    int32_t kind;
    int32_t pad;
    union {
        uint8_t bool_val;
        int64_t int64_val;
        struct {
            uint32_t a;
            uint32_t b;
        } pair_val;
        uint8_t raw[16];
    } value;
} amf_variant;

// What each codec calls the properties set after Init, by codec_id.
typedef struct amf_codec_names {
    const wchar_t *component;
    const wchar_t *target_bitrate;
    const wchar_t *peak_bitrate;
    const wchar_t *vbv_size;
    const wchar_t *force_type;
    int64_t force_key;
    // Set with a forced keyframe, where the picture type alone brings no
    // parameter sets.
    const wchar_t *insert_headers[2];
    const wchar_t *output_type;
} amf_codec_names;

static const amf_codec_names CODEC_NAMES[4] = {
    {0},
    {L"AMFVideoEncoderVCE_AVC", L"TargetBitrate", L"PeakBitrate", L"VBVBufferSize",
     L"ForcePictureType", 2, {L"InsertSPS", L"InsertPPS"}, L"OutputDataType"},
    {L"AMFVideoEncoderHW_HEVC", L"HevcTargetBitrate", L"HevcPeakBitrate", L"HevcVBVBufferSize",
     L"HevcForcePictureType", 2, {NULL, NULL}, L"HevcOutputDataType"},
    {L"AMFVideoEncoderHW_AV1", L"Av1TargetBitrate", L"Av1PeakBitrate", L"Av1VBVBufferSize",
     L"Av1ForceFrameType", 1, {L"Av1ForceInsertSequenceHeader", NULL}, L"Av1OutputFrameType"},
};

typedef struct amf_guid {
    uint32_t data1;
    uint16_t data2;
    uint16_t data3;
    uint8_t data4[8];
} amf_guid;

static const amf_guid IID_AMF_BUFFER = {
    0xb04b7248u, 0xb6f0u, 0x4321u, {0xb6u, 0x91u, 0xbau, 0xa4u, 0x74u, 0x0fu, 0x9fu, 0xcbu}
};

typedef int32_t (WINAPI *pfn_amf_init)(uint64_t version, amf_iface **factory);
typedef int32_t (WINAPI *pfn_amf_query_version)(uint64_t *version);

static HMODULE g_amf_dll = NULL;
static pfn_amf_init g_amf_init = NULL;
static pfn_amf_query_version g_amf_query_version = NULL;
static INIT_ONCE g_amf_once = INIT_ONCE_STATIC_INIT;

// Held while AMF opens or closes an encoder, and by a thread that makes a window meanwhile. AMD's
// driver (amfrtdrv64.dll) hooks the making of a swap chain, and calls address 0 if one is made
// while AMF opens.
static SRWLOCK g_amf_opening = SRWLOCK_INIT;

static void write_err(uint8_t *buf, size_t cap, const char *msg) {
    if (!buf || cap == 0 || !msg) return;
    size_t n = strlen(msg);
    if (n >= cap) n = cap - 1;
    memcpy(buf, msg, n);
    buf[n] = '\0';
}

static void write_amf_err(uint8_t *buf, size_t cap, const char *what, int32_t r) {
    if (!buf || cap == 0) return;
    (void)snprintf((char *)buf, cap, "amf: %s: AMF_RESULT %d", what, r);
}

typedef struct amf_load_ctx {
    uint8_t *err_buf;
    size_t err_len;
} amf_load_ctx;

static BOOL CALLBACK amf_load_once_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)ctx;
    amf_load_ctx *lc = (amf_load_ctx *)param;
    HMODULE dll = LoadLibraryW(L"amfrt64.dll");
    if (!dll) {
        write_err(lc->err_buf, lc->err_len, "amf: failed to load amfrt64.dll");
        return FALSE;
    }
    pfn_amf_init fn_init = (pfn_amf_init)(void *)GetProcAddress(dll, "AMFInit");
    pfn_amf_query_version fn_ver = (pfn_amf_query_version)(void *)GetProcAddress(dll, "AMFQueryVersion");
    if (!fn_init || !fn_ver) {
        write_err(lc->err_buf, lc->err_len, "amf: amfrt64.dll missing AMFInit or AMFQueryVersion");
        return FALSE;
    }
    g_amf_dll = dll;
    g_amf_init = fn_init;
    g_amf_query_version = fn_ver;
    return TRUE;
}

static int32_t ensure_amf_loaded(uint8_t *err_buf, size_t err_len) {
    amf_load_ctx lc = {err_buf, err_len};
    if (!InitOnceExecuteOnce(&g_amf_once, amf_load_once_cb, &lc, NULL)) {
        return PLANCK_AMF_ERR_NOT_AVAILABLE;
    }
    return PLANCK_AMF_OK;
}

static void amf_release(amf_iface *o) {
    if (!o) return;
    typedef int64_t (WINAPI *pfn_rel)(amf_iface *);
    ((pfn_rel)o->vtbl[VT_IF_RELEASE])(o);
}

static int32_t amf_set_prop(amf_iface *o, const wchar_t *name, const amf_variant *v) {
    typedef int32_t (WINAPI *pfn_set)(amf_iface *, const wchar_t *, const amf_variant *);
    return ((pfn_set)o->vtbl[VT_PS_SET_PROPERTY])(o, name, v);
}

static int32_t amf_get_int(amf_iface *o, const wchar_t *name, int64_t *out) {
    typedef int32_t (WINAPI *pfn_get)(amf_iface *, const wchar_t *, amf_variant *);
    amf_variant v;
    memset(&v, 0, sizeof(v));
    if (((pfn_get)o->vtbl[VT_PS_GET_PROPERTY])(o, name, &v) != AMF_OK) {
        return 0;
    }
    if (v.kind == AMF_VARIANT_INT64) {
        *out = v.value.int64_val;
        return 1;
    }
    if (v.kind == AMF_VARIANT_BOOL) {
        *out = (int64_t)v.value.bool_val;
        return 1;
    }
    return 0;
}

static amf_variant var_i64(int64_t val) {
    amf_variant v;
    memset(&v, 0, sizeof(v));
    v.kind = AMF_VARIANT_INT64;
    v.value.int64_val = val;
    return v;
}

static amf_variant var_bool(int val) {
    amf_variant v;
    memset(&v, 0, sizeof(v));
    v.kind = AMF_VARIANT_BOOL;
    v.value.bool_val = val ? 1u : 0u;
    return v;
}

static amf_variant var_pair(int32_t kind, uint32_t a, uint32_t b) {
    amf_variant v;
    memset(&v, 0, sizeof(v));
    v.kind = kind;
    v.value.pair_val.a = a;
    v.value.pair_val.b = b;
    return v;
}

static int64_t qpc_now_ns(void) {
    LARGE_INTEGER freq, cnt;
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return 0;
    QueryPerformanceCounter(&cnt);
    uint64_t c = (uint64_t)cnt.QuadPart;
    uint64_t f = (uint64_t)freq.QuadPart;
    return (int64_t)((c / f) * 1000000000ULL + ((c % f) * 1000000000ULL) / f);
}

typedef struct amf_encoder_state {
    amf_iface *factory;
    amf_iface *ctx;
    amf_iface *comp;
    const amf_codec_names *names;
    uint8_t *last_coded;
    size_t last_coded_len;
    size_t last_coded_cap;
} amf_encoder_state;

static int32_t open_amf_context(
    uint64_t d3d11_device,
    amf_iface **factory_out,
    amf_iface **ctx_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    int32_t rc = ensure_amf_loaded(err_buf, err_len);
    if (rc != PLANCK_AMF_OK) return rc;

    uint64_t ver = 0;
    (void)g_amf_query_version(&ver);

    amf_iface *factory = NULL;
    int32_t r = g_amf_init(ver, &factory);
    if (r != AMF_OK || !factory) {
        if (status_out) *status_out = r;
        write_amf_err(err_buf, err_len, "AMFInit", r);
        return PLANCK_AMF_ERR_AMF;
    }

    amf_iface *ctx = NULL;
    typedef int32_t (WINAPI *pfn_create_ctx)(amf_iface *, amf_iface **);
    r = ((pfn_create_ctx)factory->vtbl[VT_FACTORY_CREATE_CONTEXT])(factory, &ctx);
    if (r != AMF_OK || !ctx) {
        if (status_out) *status_out = r;
        write_amf_err(err_buf, err_len, "CreateContext", r);
        return PLANCK_AMF_ERR_AMF;
    }

    typedef int32_t (WINAPI *pfn_init_dx11)(amf_iface *, void *, int32_t);
    r = ((pfn_init_dx11)ctx->vtbl[VT_CTX_INIT_DX11])(ctx, (void *)(uintptr_t)d3d11_device, AMF_DX11_0);
    if (r != AMF_OK) {
        amf_release(ctx);
        if (status_out) *status_out = r;
        write_amf_err(err_buf, err_len, "InitDX11", r);
        return PLANCK_AMF_ERR_AMF;
    }

    *factory_out = factory;
    *ctx_out = ctx;
    return PLANCK_AMF_OK;
}

static void close_amf_context(amf_iface *ctx) {
    if (!ctx) return;
    typedef int32_t (WINAPI *pfn_term)(amf_iface *);
    (void)((pfn_term)ctx->vtbl[VT_CTX_TERMINATE])(ctx);
    amf_release(ctx);
}

int32_t planck_amf_is_windows(void) {
    return 1;
}

int32_t planck_amf_query_version(
    uint64_t *version_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (version_out) *version_out = 0;
    if (status_out) *status_out = 0;
    int32_t rc = ensure_amf_loaded(err_buf, err_len);
    if (rc != PLANCK_AMF_OK) return rc;

    uint64_t ver = 0;
    int32_t r = g_amf_query_version(&ver);
    if (r != AMF_OK) {
        if (status_out) *status_out = r;
        write_amf_err(err_buf, err_len, "AMFQueryVersion", r);
        return PLANCK_AMF_ERR_AMF;
    }
    if (version_out) *version_out = ver;
    return PLANCK_AMF_OK;
}

static int32_t amf_probe_codec_unlocked(
    uint64_t d3d11_device,
    uint32_t codec_id,
    int32_t *accel_out,
    int64_t *max_bitrate_out,
    int64_t *max_profile_out,
    int64_t *streams_out,
    int64_t *hw_instances_out,
    int64_t *max_throughput_out,
    uint32_t *slice_output_out,
    int32_t *min_w_out,
    int32_t *max_w_out,
    int32_t *min_h_out,
    int32_t *max_h_out,
    int32_t *formats_out,
    size_t formats_cap,
    uint32_t *formats_len_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (d3d11_device == 0) {
        write_err(err_buf, err_len, "amf: null ID3D11Device");
        return PLANCK_AMF_ERR_INVALID_ARG;
    }
    const wchar_t *comp_name = codec_id >= 1u && codec_id <= 3u ? CODEC_NAMES[codec_id].component : NULL;
    if (!comp_name) {
        write_err(err_buf, err_len, "amf: unsupported codec id");
        return PLANCK_AMF_ERR_UNSUPPORTED;
    }

    amf_iface *factory = NULL;
    amf_iface *ctx = NULL;
    int32_t rc = open_amf_context(d3d11_device, &factory, &ctx, status_out, err_buf, err_len);
    if (rc != PLANCK_AMF_OK) return rc;

    amf_iface *comp = NULL;
    typedef int32_t (WINAPI *pfn_create_comp)(amf_iface *, amf_iface *, const wchar_t *, amf_iface **);
    int32_t r = ((pfn_create_comp)factory->vtbl[VT_FACTORY_CREATE_COMPONENT])(factory, ctx, comp_name, &comp);
    if (r != AMF_OK || !comp) {
        close_amf_context(ctx);
        if (status_out) *status_out = r;
        write_amf_err(err_buf, err_len, "CreateComponent", r);
        return PLANCK_AMF_ERR_AMF;
    }

    amf_iface *caps = NULL;
    typedef int32_t (WINAPI *pfn_get_caps)(amf_iface *, amf_iface **);
    r = ((pfn_get_caps)comp->vtbl[VT_COMP_GET_CAPS])(comp, &caps);
    if (r != AMF_OK || !caps) {
        amf_release(comp);
        close_amf_context(ctx);
        if (status_out) *status_out = r;
        write_amf_err(err_buf, err_len, "GetCaps", r);
        return PLANCK_AMF_ERR_AMF;
    }

    typedef int32_t (WINAPI *pfn_get_accel)(amf_iface *);
    if (accel_out) *accel_out = ((pfn_get_accel)caps->vtbl[VT_CAPS_GET_ACCEL])(caps);

    int64_t val = 0;
    if (codec_id == 2u) {
        if (max_bitrate_out && amf_get_int(caps, L"HevcMaxBitrate", &val)) *max_bitrate_out = val;
        if (max_profile_out && amf_get_int(caps, L"HevcMaxProfile", &val)) *max_profile_out = val;
        if (streams_out && amf_get_int(caps, L"HevcNumOfStreams", &val)) *streams_out = val;
        if (hw_instances_out && amf_get_int(caps, L"HevcNumOfHwInstances", &val)) *hw_instances_out = val;
        if (max_throughput_out && amf_get_int(caps, L"HevcMaxThroughput", &val)) *max_throughput_out = val;
        if (slice_output_out && amf_get_int(caps, L"HevcSupportSliceOutput", &val)) *slice_output_out = val != 0 ? 1u : 0u;
    } else if (codec_id == 3u) {
        if (max_bitrate_out && amf_get_int(caps, L"Av1MaxBitrate", &val)) *max_bitrate_out = val;
        if (max_profile_out && amf_get_int(caps, L"Av1MaxProfile", &val)) *max_profile_out = val;
        if (streams_out && amf_get_int(caps, L"Av1NumOfStreams", &val)) *streams_out = val;
        if (hw_instances_out && amf_get_int(caps, L"Av1CapNumOfHwInstances", &val)) *hw_instances_out = val;
        if (max_throughput_out && amf_get_int(caps, L"Av1CapMaxThroughput", &val)) *max_throughput_out = val;
        if (slice_output_out && amf_get_int(caps, L"Av1SupportSliceOutput", &val)) *slice_output_out = val != 0 ? 1u : 0u;
    }

    amf_iface *io = NULL;
    typedef int32_t (WINAPI *pfn_get_io)(amf_iface *, amf_iface **);
    if (((pfn_get_io)caps->vtbl[VT_CAPS_GET_INPUT_CAPS])(caps, &io) == AMF_OK && io) {
        typedef void (WINAPI *pfn_range)(amf_iface *, int32_t *, int32_t *);
        typedef int32_t (WINAPI *pfn_num_fmt)(amf_iface *);
        typedef int32_t (WINAPI *pfn_fmt_at)(amf_iface *, int32_t, int32_t *, uint8_t *);
        int32_t lo = 0, hi = 0;
        ((pfn_range)io->vtbl[VT_IO_GET_WIDTH_RANGE])(io, &lo, &hi);
        if (min_w_out) *min_w_out = lo;
        if (max_w_out) *max_w_out = hi;
        lo = 0; hi = 0;
        ((pfn_range)io->vtbl[VT_IO_GET_HEIGHT_RANGE])(io, &lo, &hi);
        if (min_h_out) *min_h_out = lo;
        if (max_h_out) *max_h_out = hi;

        int32_t n = ((pfn_num_fmt)io->vtbl[VT_IO_GET_NUM_FORMATS])(io);
        uint32_t written = 0;
        for (int32_t i = 0; i < n && (size_t)written < formats_cap; i++) {
            int32_t fmt = 0;
            uint8_t native = 0;
            if (((pfn_fmt_at)io->vtbl[VT_IO_GET_FORMAT_AT])(io, i, &fmt, &native) == AMF_OK) {
                if (formats_out) formats_out[written] = fmt;
                written++;
            }
        }
        if (formats_len_out) *formats_len_out = written;
        amf_release(io);
    }

    amf_release(caps);
    amf_release(comp);
    close_amf_context(ctx);
    return PLANCK_AMF_OK;
}

int32_t planck_amf_probe_codec(
    uint64_t d3d11_device,
    uint32_t codec_id,
    int32_t *accel_out,
    int64_t *max_bitrate_out,
    int64_t *max_profile_out,
    int64_t *streams_out,
    int64_t *hw_instances_out,
    int64_t *max_throughput_out,
    uint32_t *slice_output_out,
    int32_t *min_w_out,
    int32_t *max_w_out,
    int32_t *min_h_out,
    int32_t *max_h_out,
    int32_t *formats_out,
    size_t formats_cap,
    uint32_t *formats_len_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    AcquireSRWLockExclusive(&g_amf_opening);
    int32_t rc = amf_probe_codec_unlocked(
        d3d11_device, codec_id, accel_out, max_bitrate_out, max_profile_out, streams_out, hw_instances_out,
        max_throughput_out, slice_output_out, min_w_out, max_w_out, min_h_out, max_h_out, formats_out,
        formats_cap, formats_len_out, status_out, err_buf, err_len
    );
    ReleaseSRWLockExclusive(&g_amf_opening);
    return rc;
}

// Sets the plan's properties: '\n' between names, and for each its variant kind
// and value (a pair holds its second half in the high word).
static int32_t set_plan(
    amf_iface *comp, const char *names, size_t names_len, const uint32_t *kinds, const int64_t *values, size_t count,
    int32_t *status_out, uint8_t *err_buf, size_t err_len
) {
    size_t at = 0;
    for (size_t i = 0; i < count; i++) {
        char name[64];
        wchar_t wide[64];
        size_t n = 0;
        while (at < names_len && names[at] != '\n' && n + 1 < sizeof(name)) {
            name[n] = names[at];
            wide[n++] = (wchar_t)(unsigned char)names[at++];
        }
        name[n] = 0;
        wide[n] = 0;
        at++;
        amf_variant v = var_i64(values[i]);
        if (kinds[i] == AMF_VARIANT_BOOL) {
            v = var_bool(values[i] != 0);
        } else if (kinds[i] != AMF_VARIANT_INT64) {
            v = var_pair((int32_t)kinds[i], (uint32_t)values[i], (uint32_t)((uint64_t)values[i] >> 32));
        }
        int32_t r = amf_set_prop(comp, wide, &v);
        if (r != AMF_OK) {
            char what[96];
            (void)snprintf(what, sizeof(what), "SetProperty %s", name);
            if (status_out) *status_out = r;
            write_amf_err(err_buf, err_len, what, r);
            return PLANCK_AMF_ERR_AMF;
        }
    }
    return PLANCK_AMF_OK;
}

static int32_t amf_open_unlocked(
    uint64_t d3d11_device,
    uint32_t codec_id,
    int32_t surface_format,
    uint32_t width,
    uint32_t height,
    const uint8_t *names, size_t names_len,
    const uint32_t *kinds, size_t kinds_len,
    const int64_t *values, size_t values_len,
    uint64_t *handle_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (handle_out) *handle_out = 0;
    if (status_out) *status_out = 0;
    if (d3d11_device == 0 || codec_id < 1u || codec_id > 3u || width == 0 || height == 0 || kinds_len != values_len) {
        write_err(err_buf, err_len, "amf: invalid encoder open argument");
        return PLANCK_AMF_ERR_INVALID_ARG;
    }

    amf_iface *factory = NULL;
    amf_iface *ctx = NULL;
    int32_t rc = open_amf_context(d3d11_device, &factory, &ctx, status_out, err_buf, err_len);
    if (rc != PLANCK_AMF_OK) return rc;

    const amf_codec_names *codec = &CODEC_NAMES[codec_id];
    amf_iface *comp = NULL;
    typedef int32_t (WINAPI *pfn_create_comp)(amf_iface *, amf_iface *, const wchar_t *, amf_iface **);
    int32_t r = ((pfn_create_comp)factory->vtbl[VT_FACTORY_CREATE_COMPONENT])(factory, ctx, codec->component, &comp);
    if (r != AMF_OK || !comp) {
        close_amf_context(ctx);
        if (status_out) *status_out = r;
        write_amf_err(err_buf, err_len, "CreateComponent", r);
        return PLANCK_AMF_ERR_AMF;
    }
    rc = set_plan(comp, (const char *)names, names_len, kinds, values, kinds_len, status_out, err_buf, err_len);
    if (rc != PLANCK_AMF_OK) {
        amf_release(comp);
        close_amf_context(ctx);
        return rc;
    }

    typedef int32_t (WINAPI *pfn_comp_init)(amf_iface *, int32_t, int32_t, int32_t);
    r = ((pfn_comp_init)comp->vtbl[VT_COMP_INIT])(comp, surface_format, (int32_t)width, (int32_t)height);
    if (r != AMF_OK) {
        amf_release(comp);
        close_amf_context(ctx);
        if (status_out) *status_out = r;
        write_amf_err(err_buf, err_len, "Init", r);
        return PLANCK_AMF_ERR_AMF;
    }

    amf_encoder_state *st = (amf_encoder_state *)calloc(1, sizeof(amf_encoder_state));
    if (!st) {
        typedef int32_t (WINAPI *pfn_term)(amf_iface *);
        (void)((pfn_term)comp->vtbl[VT_COMP_TERMINATE])(comp);
        amf_release(comp);
        close_amf_context(ctx);
        write_err(err_buf, err_len, "amf: out of memory");
        return PLANCK_AMF_ERR_AMF;
    }
    st->factory = factory;
    st->ctx = ctx;
    st->comp = comp;
    st->names = codec;
    if (handle_out) *handle_out = (uint64_t)(uintptr_t)st;
    return PLANCK_AMF_OK;
}

int32_t planck_amf_open(
    uint64_t d3d11_device,
    uint32_t codec_id,
    int32_t surface_format,
    uint32_t width,
    uint32_t height,
    const uint8_t *names, size_t names_len,
    const uint32_t *kinds, size_t kinds_len,
    const int64_t *values, size_t values_len,
    uint64_t *handle_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    AcquireSRWLockExclusive(&g_amf_opening);
    int32_t rc = amf_open_unlocked(
        d3d11_device, codec_id, surface_format, width, height, names, names_len, kinds, kinds_len, values,
        values_len, handle_out, status_out, err_buf, err_len
    );
    ReleaseSRWLockExclusive(&g_amf_opening);
    return rc;
}

int32_t planck_amf_encode_surface(
    uint64_t handle,
    uint64_t d3d11_texture,
    int64_t pts,
    uint32_t force_key,
    int64_t *output_type_out,
    int64_t *out_pts_out,
    int64_t *submit_ns_out,
    int64_t *query_ns_out,
    uint32_t *tries_out,
    size_t *coded_len_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    amf_encoder_state *st = (amf_encoder_state *)(uintptr_t)handle;
    if (!st || !st->comp || !st->ctx) {
        write_err(err_buf, err_len, "amf: encoder is closed");
        return PLANCK_AMF_ERR_CLOSED;
    }
    if (d3d11_texture == 0) {
        write_err(err_buf, err_len, "amf: null D3D11 texture");
        return PLANCK_AMF_ERR_INVALID_ARG;
    }

    int64_t t0 = qpc_now_ns();
    amf_iface *surface = NULL;
    typedef int32_t (WINAPI *pfn_wrap)(amf_iface *, void *, amf_iface **, void *);
    int32_t r = ((pfn_wrap)st->ctx->vtbl[VT_CTX_CREATE_SURFACE_FROM_DX11])(
        st->ctx, (void *)(uintptr_t)d3d11_texture, &surface, NULL);
    if (r != AMF_OK || !surface) {
        if (status_out) *status_out = r;
        write_amf_err(err_buf, err_len, "CreateSurfaceFromDX11Native", r);
        return PLANCK_AMF_ERR_AMF;
    }

    typedef void (WINAPI *pfn_set_pts)(amf_iface *, int64_t);
    ((pfn_set_pts)surface->vtbl[VT_DATA_SET_PTS])(surface, pts);

    if (force_key) {
        amf_variant key = var_i64(st->names->force_key);
        amf_variant yes = var_bool(1);
        r = amf_set_prop(surface, st->names->force_type, &key);
        for (int i = 0; i < 2 && r == AMF_OK && st->names->insert_headers[i]; i++) {
            r = amf_set_prop(surface, st->names->insert_headers[i], &yes);
        }
        if (r != AMF_OK) {
            amf_release(surface);
            if (status_out) *status_out = r;
            write_amf_err(err_buf, err_len, "force a keyframe", r);
            return PLANCK_AMF_ERR_AMF;
        }
    }

    typedef int32_t (WINAPI *pfn_submit)(amf_iface *, amf_iface *);
    r = ((pfn_submit)st->comp->vtbl[VT_COMP_SUBMIT_INPUT])(st->comp, surface);
    int64_t t1 = qpc_now_ns();
    amf_release(surface);
    if (submit_ns_out) *submit_ns_out = t1 - t0;
    if (r != AMF_OK) {
        if (status_out) *status_out = r;
        write_amf_err(err_buf, err_len, "SubmitInput", r);
        return PLANCK_AMF_ERR_AMF;
    }

    amf_iface *data = NULL;
    typedef int32_t (WINAPI *pfn_query)(amf_iface *, amf_iface **);
    uint32_t tries = 0;
    for (;; tries++) {
        (void)((pfn_query)st->comp->vtbl[VT_COMP_QUERY_OUTPUT])(st->comp, &data);
        if (data) {
            if (query_ns_out) *query_ns_out = qpc_now_ns() - t1;
            if (tries_out) *tries_out = tries + 1u;
            break;
        }
        if (tries > 40u) {
            write_err(err_buf, err_len, "amf: no output within the query timeout");
            return PLANCK_AMF_ERR_NO_OUTPUT;
        }
    }

    amf_iface *buffer = NULL;
    typedef int32_t (WINAPI *pfn_qi)(amf_iface *, const amf_guid *, void **);
    r = ((pfn_qi)data->vtbl[VT_IF_QUERY_INTERFACE])(data, &IID_AMF_BUFFER, (void **)&buffer);
    if (r != AMF_OK || !buffer) {
        amf_release(data);
        if (status_out) *status_out = r;
        write_amf_err(err_buf, err_len, "QueryInterface AMFBuffer", r);
        return PLANCK_AMF_ERR_AMF;
    }

    typedef size_t (WINAPI *pfn_get_size)(amf_iface *);
    typedef void * (WINAPI *pfn_get_native)(amf_iface *);
    typedef int64_t (WINAPI *pfn_get_pts)(amf_iface *);

    size_t sz = ((pfn_get_size)buffer->vtbl[VT_BUF_GET_SIZE])(buffer);
    void *ptr = ((pfn_get_native)buffer->vtbl[VT_BUF_GET_NATIVE])(buffer);
    if (sz > 0 && !ptr) {
        amf_release(buffer);
        amf_release(data);
        write_err(err_buf, err_len, "amf: AMFBuffer::GetNative returned NULL for non-empty buffer");
        return PLANCK_AMF_ERR_AMF;
    }
    if (sz > st->last_coded_cap) {
        uint8_t *nbuf = (uint8_t *)realloc(st->last_coded, sz);
        if (!nbuf) {
            amf_release(buffer);
            amf_release(data);
            write_err(err_buf, err_len, "amf: out of memory");
            return PLANCK_AMF_ERR_AMF;
        }
        st->last_coded = nbuf;
        st->last_coded_cap = sz;
    }
    if (sz > 0) {
        memcpy(st->last_coded, ptr, sz);
    }
    st->last_coded_len = sz;
    if (coded_len_out) *coded_len_out = sz;
    if (out_pts_out) *out_pts_out = ((pfn_get_pts)data->vtbl[VT_DATA_GET_PTS])(data);

    int64_t out_type = -1;
    (void)amf_get_int(data, st->names->output_type, &out_type);
    if (output_type_out) *output_type_out = out_type;

    amf_release(buffer);
    amf_release(data);
    return PLANCK_AMF_OK;
}

int32_t planck_amf_copy_output(
    uint64_t handle,
    uint8_t *dst,
    size_t dst_len
) {
    amf_encoder_state *st = (amf_encoder_state *)(uintptr_t)handle;
    if (!st) return PLANCK_AMF_ERR_CLOSED;
    if (st->last_coded_len > dst_len) return PLANCK_AMF_ERR_INVALID_ARG;
    if (st->last_coded_len > 0 && dst && st->last_coded) {
        memcpy(dst, st->last_coded, st->last_coded_len);
    }
    return PLANCK_AMF_OK;
}

int32_t planck_amf_set_bitrate(
    uint64_t handle,
    uint32_t bitrate_kbps,
    uint32_t fps,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    amf_encoder_state *st = (amf_encoder_state *)(uintptr_t)handle;
    if (!st || !st->comp) {
        write_err(err_buf, err_len, "amf: encoder is closed");
        return PLANCK_AMF_ERR_CLOSED;
    }
    if (bitrate_kbps == 0 || fps == 0) {
        write_err(err_buf, err_len, "amf: bitrate and fps must be positive");
        return PLANCK_AMF_ERR_INVALID_ARG;
    }
    int64_t b = (int64_t)bitrate_kbps * 1000LL;
    int64_t vbv = b / (int64_t)fps;
    if (vbv <= 0) vbv = 1;

    amf_variant v_b = var_i64(b);
    amf_variant v_vbv = var_i64(vbv);
    int32_t r = amf_set_prop(st->comp, st->names->target_bitrate, &v_b);
    if (r == AMF_OK) r = amf_set_prop(st->comp, st->names->peak_bitrate, &v_b);
    if (r == AMF_OK) r = amf_set_prop(st->comp, st->names->vbv_size, &v_vbv);
    if (r != AMF_OK) {
        if (status_out) *status_out = r;
        write_amf_err(err_buf, err_len, "SetBitrate", r);
        return PLANCK_AMF_ERR_AMF;
    }
    return PLANCK_AMF_OK;
}

void planck_amf_close(uint64_t handle) {
    amf_encoder_state *st = (amf_encoder_state *)(uintptr_t)handle;
    if (!st) return;
    AcquireSRWLockExclusive(&g_amf_opening);
    if (st->comp) {
        typedef int32_t (WINAPI *pfn_term)(amf_iface *);
        (void)((pfn_term)st->comp->vtbl[VT_COMP_TERMINATE])(st->comp);
        amf_release(st->comp);
        st->comp = NULL;
    }
    if (st->ctx) {
        close_amf_context(st->ctx);
        st->ctx = NULL;
    }
    ReleaseSRWLockExclusive(&g_amf_opening);
    free(st->last_coded);
    free(st);
}

int32_t planck_amf_pause_opening(void) {
    return TryAcquireSRWLockExclusive(&g_amf_opening) ? 1 : 0;
}

void planck_amf_resume_opening(void) {
    ReleaseSRWLockExclusive(&g_amf_opening);
}
