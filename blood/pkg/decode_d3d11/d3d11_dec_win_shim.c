// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0
//
// Windows C11 runtime-loaded shim for Media Foundation / Direct3D 11 (DXVA)
// hardware HEVC & AV1 decoding via LoadLibraryW / GetProcAddress against
// mfplat.dll, ole32.dll, d3d11.dll, and dxgi.dll (zero compile-time SDK lib).
// Direct port of pkg/decode/d3d11/mf_windows.go and d3d11_windows.go.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    PLANCK_D3D11_DEC_OK = 0,
    PLANCK_D3D11_DEC_ERR_INVALID_ARG = -1,
    PLANCK_D3D11_DEC_ERR_UNSUPPORTED = -2,
    PLANCK_D3D11_DEC_ERR_NO_FRAME = -3,
    PLANCK_D3D11_DEC_ERR_NOT_ACCEPTING = -4,
    PLANCK_D3D11_DEC_ERR_CLOSED = -5,
    PLANCK_D3D11_DEC_ERR_MF = -6,
    PLANCK_D3D11_DEC_ERR_UNSUPPORTED_PLATFORM = -100,
};

#ifdef _WIN32

#include "d3d11_dec_mf_win.h"

typedef struct d3d11_dec_state {
    com_obj *mft;
    com_obj *manager;
    uint32_t format_fourcc;
    uint32_t width;
    uint32_t height;
    uint32_t max_wait_ms;
} d3d11_dec_state;

void planck_d3d11_dec_close(uint64_t handle);

static int32_t dec_read_size(d3d11_dec_state *d, uint32_t *hr_out, uint8_t *err_buf, size_t err_len) {
    com_obj *mt = NULL;
    typedef uint32_t (WINAPI *pfn_get_cur)(com_obj *, uint32_t, com_obj **);
    uint32_t hr = ((pfn_get_cur)d->mft->vtbl[VT_MFT_GET_OUTPUT_CUR_TYPE])(d->mft, 0u, &mt);
    if (hr_failed(hr) || !mt) {
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "GetOutputCurrentType", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }

    uint64_t fs = 0;
    typedef uint32_t (WINAPI *pfn_get_u64)(com_obj *, const mf_guid *, uint64_t *);
    if (!hr_failed(((pfn_get_u64)mt->vtbl[VT_ATTR_GET_UINT64])(mt, &GUID_MT_FRAME_SIZE, &fs))) {
        d->width = (uint32_t)(fs >> 32);
        d->height = (uint32_t)(fs & 0xffffffffu);
    }

    int32_t area[4] = {0, 0, 0, 0};
    uint32_t blob_len = 0;
    typedef uint32_t (WINAPI *pfn_get_blob)(com_obj *, const mf_guid *, uint8_t *, uint32_t, uint32_t *);
    if (!hr_failed(((pfn_get_blob)mt->vtbl[VT_ATTR_GET_BLOB])(
            mt, &GUID_MT_MIN_APERTURE, (uint8_t *)area, 16u, &blob_len)) &&
        blob_len == 16u && area[2] > 0 && area[3] > 0) {
        d->width = (uint32_t)area[2];
        d->height = (uint32_t)area[3];
    }

    com_release(&mt);
    return PLANCK_D3D11_DEC_OK;
}

static int32_t dec_choose_output(d3d11_dec_state *d, uint32_t *hr_out, uint8_t *err_buf, size_t err_len) {
    mf_guid g_nv12 = video_fmt_guid(FOURCC_NV12);
    mf_guid g_p010 = video_fmt_guid(FOURCC_P010);
    typedef uint32_t (WINAPI *pfn_get_avail)(com_obj *, uint32_t, uint32_t, com_obj **);
    typedef uint32_t (WINAPI *pfn_get_guid)(com_obj *, const mf_guid *, mf_guid *);
    typedef uint32_t (WINAPI *pfn_set_out)(com_obj *, uint32_t, com_obj *, uint32_t);
    typedef uint32_t (WINAPI *pfn_get_info)(com_obj *, uint32_t, uint32_t *);

    for (uint32_t i = 0;; i++) {
        com_obj *t = NULL;
        uint32_t hr = ((pfn_get_avail)d->mft->vtbl[VT_MFT_GET_OUTPUT_AVAIL_TYPE])(d->mft, 0u, i, &t);
        if (hr == HR_NO_MORE_TYPES) {
            if (hr_out) *hr_out = hr;
            write_err(err_buf, err_len, "d3d11: no NV12 or P010 output");
            return PLANCK_D3D11_DEC_ERR_UNSUPPORTED;
        }
        if (hr_failed(hr) || !t) {
            if (hr_out) *hr_out = hr;
            write_hr_err(err_buf, err_len, "GetOutputAvailableType", hr);
            return PLANCK_D3D11_DEC_ERR_MF;
        }

        mf_guid sub;
        memset(&sub, 0, sizeof(sub));
        (void)((pfn_get_guid)t->vtbl[VT_ATTR_GET_GUID])(t, &GUID_MT_SUBTYPE, &sub);
        if (!guid_eq(&sub, &g_nv12) && !guid_eq(&sub, &g_p010)) {
            com_release(&t);
            continue;
        }

        hr = ((pfn_set_out)d->mft->vtbl[VT_MFT_SET_OUTPUT_TYPE])(d->mft, 0u, t, 0u);
        com_release(&t);
        if (hr_failed(hr)) {
            if (hr_out) *hr_out = hr;
            write_hr_err(err_buf, err_len, "SetOutputType", hr);
            return PLANCK_D3D11_DEC_ERR_MF;
        }

        uint32_t info[3] = {0, 0, 0};
        (void)((pfn_get_info)d->mft->vtbl[VT_MFT_GET_OUTPUT_STREAM_INFO])(d->mft, 0u, info);
        if ((info[0] & STREAM_PROVIDES_SAMPLES) == 0u) {
            write_err(err_buf, err_len, "d3d11: transform does not provide GPU output samples");
            return PLANCK_D3D11_DEC_ERR_UNSUPPORTED;
        }

        d->format_fourcc = guid_eq(&sub, &g_p010) ? FOURCC_P010 : FOURCC_NV12;
        return dec_read_size(d, hr_out, err_buf, err_len);
    }
}

int32_t planck_d3d11_dec_is_windows(void) {
    return 1;
}

int32_t planck_d3d11_dec_list_decoders(
    uint32_t codec_fourcc,
    uint8_t *names_buf,
    size_t names_cap,
    size_t *names_len_out,
    uint32_t *count_out,
    uint32_t *hr_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (names_len_out) *names_len_out = 0;
    if (count_out) *count_out = 0;
    if (hr_out) *hr_out = 0;

    int32_t rc = ensure_mf_started(hr_out, err_buf, err_len);
    if (rc != PLANCK_D3D11_DEC_OK) return rc;

    mf_guid in_type[2];
    in_type[0] = GUID_MT_VIDEO;
    in_type[1] = video_fmt_guid(codec_fourcc);

    com_obj **acts = NULL;
    uint32_t n = 0;
    uint32_t hr = g_mf.mft_enum_ex(
        &GUID_CAT_VIDEO_DEC, MFT_ENUM_SYNC_MFT | MFT_ENUM_SORT_FILTER, in_type, NULL, &acts, &n);
    if (hr_failed(hr)) {
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "MFTEnumEx", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }

    size_t pos = 0;
    for (uint32_t i = 0; i < n; i++) {
        char name[256];
        attr_get_utf8(acts[i], &GUID_ATTR_FRIENDLY_NAME, name, sizeof(name));
        if (names_buf && pos < names_cap) {
            int wrote = snprintf((char *)names_buf + pos, names_cap - pos, "%s\n", name);
            if (wrote > 0) {
                size_t add = (size_t)wrote;
                pos += (pos + add < names_cap) ? add : (names_cap - pos - 1);
            }
        }
        com_release(&acts[i]);
    }
    if (acts) g_mf.co_task_mem_free(acts);
    if (names_len_out) *names_len_out = pos;
    if (count_out) *count_out = n;
    return PLANCK_D3D11_DEC_OK;
}

int32_t planck_d3d11_dec_open(
    uint64_t d3d11_device,
    uint32_t codec_fourcc,
    uint32_t hint_width,
    uint32_t hint_height,
    uint32_t fps,
    uint32_t max_wait_ms,
    uint64_t *handle_out,
    uint8_t *name_buf,
    size_t name_cap,
    uint32_t *out_format_out,
    uint32_t *out_width_out,
    uint32_t *out_height_out,
    uint32_t *hr_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (handle_out) *handle_out = 0;
    if (hr_out) *hr_out = 0;
    if (d3d11_device == 0) {
        write_err(err_buf, err_len, "d3d11: no device");
        return PLANCK_D3D11_DEC_ERR_INVALID_ARG;
    }

    int32_t rc = ensure_mf_started(hr_out, err_buf, err_len);
    if (rc != PLANCK_D3D11_DEC_OK) return rc;

    mf_guid sub = video_fmt_guid(codec_fourcc);
    mf_guid in_type[2] = {GUID_MT_VIDEO, sub};

    com_obj **acts = NULL;
    uint32_t n = 0;
    uint32_t hr = g_mf.mft_enum_ex(
        &GUID_CAT_VIDEO_DEC, MFT_ENUM_SYNC_MFT | MFT_ENUM_SORT_FILTER, in_type, NULL, &acts, &n);
    if (hr_failed(hr)) {
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "MFTEnumEx", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }
    if (n == 0 || !acts) {
        if (acts) g_mf.co_task_mem_free(acts);
        write_err(err_buf, err_len, "d3d11: no decoder transform is installed");
        return PLANCK_D3D11_DEC_ERR_UNSUPPORTED;
    }

    typedef uint32_t (WINAPI *pfn_activate)(com_obj *, const mf_guid *, void **);
    typedef uint32_t (WINAPI *pfn_get_attrs)(com_obj *, com_obj **);
    typedef uint32_t (WINAPI *pfn_get_u32)(com_obj *, const mf_guid *, uint32_t *);
    typedef uint32_t (WINAPI *pfn_set_u32)(com_obj *, const mf_guid *, uint32_t);
    typedef uint32_t (WINAPI *pfn_set_u64)(com_obj *, const mf_guid *, uint64_t);
    typedef uint32_t (WINAPI *pfn_set_guid)(com_obj *, const mf_guid *, const mf_guid *);
    typedef uint32_t (WINAPI *pfn_qi)(com_obj *, const mf_guid *, void **);
    typedef int32_t (WINAPI *pfn_set_mt)(com_obj *, int32_t);
    typedef uint32_t (WINAPI *pfn_reset_dev)(com_obj *, void *, uint32_t);
    typedef uint32_t (WINAPI *pfn_proc_msg)(com_obj *, uint32_t, uintptr_t);
    typedef uint32_t (WINAPI *pfn_get_out_attrs)(com_obj *, uint32_t, com_obj **);
    typedef uint32_t (WINAPI *pfn_set_in_type)(com_obj *, uint32_t, com_obj *, uint32_t);

    d3d11_dec_state *opened = NULL;
    char chosen_name[256] = {0};

    for (uint32_t i = 0; i < n && !opened; i++) {
        char fname[256];
        attr_get_utf8(acts[i], &GUID_ATTR_FRIENDLY_NAME, fname, sizeof(fname));

        com_obj *mft = NULL;
        hr = ((pfn_activate)acts[i]->vtbl[VT_ACTIVATE_OBJECT])(acts[i], &GUID_IID_TRANSFORM, (void **)&mft);
        if (hr_failed(hr) || !mft) continue;

        com_obj *attrs = NULL;
        hr = ((pfn_get_attrs)mft->vtbl[VT_MFT_GET_ATTRIBUTES])(mft, &attrs);
        if (hr_failed(hr) || !attrs) {
            com_release(&mft);
            continue;
        }
        uint32_t aware = 0;
        (void)((pfn_get_u32)attrs->vtbl[VT_ATTR_GET_UINT32])(attrs, &GUID_ATTR_D3D11_AWARE, &aware);
        (void)((pfn_set_u32)attrs->vtbl[VT_ATTR_SET_UINT32])(attrs, &GUID_ATTR_LOW_LATENCY, 1u);
        com_release(&attrs);
        if (!aware) {
            com_release(&mft);
            continue;
        }

        com_obj *dev = (com_obj *)(uintptr_t)d3d11_device;
        com_obj *mt_iface = NULL;
        if (!hr_failed(((pfn_qi)dev->vtbl[VT_QI])(dev, &GUID_IID_MULTITHREAD, (void **)&mt_iface)) && mt_iface) {
            (void)((pfn_set_mt)mt_iface->vtbl[VT_MT_SET_PROTECTED])(mt_iface, 1);
            com_release(&mt_iface);
        }

        uint32_t token = 0;
        com_obj *mgr = NULL;
        hr = g_mf.mf_create_dxgi_mgr(&token, &mgr);
        if (hr_failed(hr) || !mgr) {
            com_release(&mft);
            continue;
        }
        hr = ((pfn_reset_dev)mgr->vtbl[VT_MGR_RESET_DEVICE])(mgr, (void *)dev, token);
        if (hr_failed(hr)) {
            com_release(&mgr);
            com_release(&mft);
            continue;
        }
        hr = ((pfn_proc_msg)mft->vtbl[VT_MFT_PROCESS_MESSAGE])(mft, MSG_SET_D3D_MANAGER, (uintptr_t)mgr);
        if (hr_failed(hr)) {
            com_release(&mgr);
            com_release(&mft);
            continue;
        }

        com_obj *out_attrs = NULL;
        if (!hr_failed(((pfn_get_out_attrs)mft->vtbl[VT_MFT_GET_OUTPUT_STREAM_ATTRS])(mft, 0u, &out_attrs)) && out_attrs) {
            (void)((pfn_set_u32)out_attrs->vtbl[VT_ATTR_SET_UINT32])(out_attrs, &GUID_ATTR_BIND_FLAGS, D3D11_BIND_DECODER_SRV);
            com_release(&out_attrs);
        }

        com_obj *in_mt = NULL;
        hr = g_mf.mf_create_media_type(&in_mt);
        if (hr_failed(hr) || !in_mt) {
            com_release(&mgr);
            com_release(&mft);
            continue;
        }
        (void)((pfn_set_guid)in_mt->vtbl[VT_ATTR_SET_GUID])(in_mt, &GUID_MT_MAJOR_TYPE, &GUID_MT_VIDEO);
        (void)((pfn_set_guid)in_mt->vtbl[VT_ATTR_SET_GUID])(in_mt, &GUID_MT_SUBTYPE, &sub);
        (void)((pfn_set_u32)in_mt->vtbl[VT_ATTR_SET_UINT32])(in_mt, &GUID_MT_INTERLACE, INTERLACE_PROGRESSIVE);
        uint32_t fw = (hint_width > 0 && hint_height > 0) ? hint_width : 1920u;
        uint32_t fh = (hint_width > 0 && hint_height > 0) ? hint_height : 1080u;
        (void)((pfn_set_u64)in_mt->vtbl[VT_ATTR_SET_UINT64])(in_mt, &GUID_MT_FRAME_SIZE, ((uint64_t)fw << 32) | (uint64_t)fh);
        if (fps > 0) {
            (void)((pfn_set_u64)in_mt->vtbl[VT_ATTR_SET_UINT64])(in_mt, &GUID_MT_FRAME_RATE, ((uint64_t)fps << 32) | 1ULL);
        }
        hr = ((pfn_set_in_type)mft->vtbl[VT_MFT_SET_INPUT_TYPE])(mft, 0u, in_mt, 0u);
        com_release(&in_mt);
        if (hr_failed(hr)) {
            com_release(&mgr);
            com_release(&mft);
            continue;
        }

        d3d11_dec_state *st = (d3d11_dec_state *)calloc(1, sizeof(d3d11_dec_state));
        if (!st) {
            com_release(&mgr);
            com_release(&mft);
            continue;
        }
        st->mft = mft;
        st->manager = mgr;
        st->max_wait_ms = max_wait_ms > 0 ? max_wait_ms : 50u;
        if (dec_choose_output(st, hr_out, err_buf, err_len) != PLANCK_D3D11_DEC_OK) {
            planck_d3d11_dec_close((uint64_t)(uintptr_t)st);
            continue;
        }
        (void)((pfn_proc_msg)mft->vtbl[VT_MFT_PROCESS_MESSAGE])(mft, MSG_BEGIN_STREAMING, 0u);
        (void)((pfn_proc_msg)mft->vtbl[VT_MFT_PROCESS_MESSAGE])(mft, MSG_START_OF_STREAM, 0u);

        opened = st;
        memcpy(chosen_name, fname, sizeof(chosen_name));
    }

    for (uint32_t i = 0; i < n; i++) com_release(&acts[i]);
    g_mf.co_task_mem_free(acts);

    if (!opened) {
        if (err_buf && err_len > 0 && err_buf[0] == '\0') {
            write_err(err_buf, err_len, "d3d11: no D3D11-aware decoder transform could be opened");
        }
        return PLANCK_D3D11_DEC_ERR_UNSUPPORTED;
    }

    if (hr_out) *hr_out = 0;
    if (err_buf && err_len > 0) err_buf[0] = '\0';
    if (name_buf && name_cap > 0) write_err(name_buf, name_cap, chosen_name);
    if (out_format_out) *out_format_out = opened->format_fourcc;
    if (out_width_out) *out_width_out = opened->width;
    if (out_height_out) *out_height_out = opened->height;
    if (handle_out) *handle_out = (uint64_t)(uintptr_t)opened;
    return PLANCK_D3D11_DEC_OK;
}

int32_t planck_d3d11_dec_decode(
    uint64_t handle,
    const uint8_t *au,
    size_t au_len,
    int64_t pts,
    uint64_t *texture_out,
    uint32_t *slice_out,
    uint64_t *sample_ref_out,
    uint32_t *format_out,
    uint32_t *width_out,
    uint32_t *height_out,
    int64_t *pts_out,
    uint64_t *latency_ns_out,
    uint32_t *dropped_delta_out,
    uint32_t *hr_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (dropped_delta_out) *dropped_delta_out = 0;
    if (hr_out) *hr_out = 0;
    d3d11_dec_state *d = (d3d11_dec_state *)(uintptr_t)handle;
    if (!d || !d->mft) {
        write_err(err_buf, err_len, "d3d11: decoder is closed");
        return PLANCK_D3D11_DEC_ERR_CLOSED;
    }
    if (!au || au_len == 0 || au_len > (size_t)UINT32_MAX) {
        write_err(err_buf, err_len, "d3d11: invalid access unit length");
        return PLANCK_D3D11_DEC_ERR_INVALID_ARG;
    }

    uint64_t start_ns = qpc_now_ns();

    com_obj *mbuf = NULL;
    uint32_t hr = g_mf.mf_create_mem_buf((uint32_t)au_len, &mbuf);
    if (hr_failed(hr) || !mbuf) {
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "MFCreateMemoryBuffer", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }
    uint8_t *locked = NULL;
    typedef uint32_t (WINAPI *pfn_lock)(com_obj *, uint8_t **, uint32_t *, uint32_t *);
    typedef uint32_t (WINAPI *pfn_unlock)(com_obj *);
    typedef uint32_t (WINAPI *pfn_set_len)(com_obj *, uint32_t);
    hr = ((pfn_lock)mbuf->vtbl[VT_BUF_LOCK])(mbuf, &locked, NULL, NULL);
    if (hr_failed(hr) || !locked) {
        com_release(&mbuf);
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "IMFMediaBuffer::Lock", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }
    memcpy(locked, au, au_len);
    (void)((pfn_unlock)mbuf->vtbl[VT_BUF_UNLOCK])(mbuf);
    (void)((pfn_set_len)mbuf->vtbl[VT_BUF_SET_CURRENT_LEN])(mbuf, (uint32_t)au_len);

    com_obj *in_sample = NULL;
    hr = g_mf.mf_create_sample(&in_sample);
    if (hr_failed(hr) || !in_sample) {
        com_release(&mbuf);
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "MFCreateSample", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }
    typedef uint32_t (WINAPI *pfn_add_buf)(com_obj *, com_obj *);
    typedef uint32_t (WINAPI *pfn_set_time)(com_obj *, int64_t);
    typedef uint32_t (WINAPI *pfn_proc_in)(com_obj *, uint32_t, com_obj *, uint32_t);
    (void)((pfn_add_buf)in_sample->vtbl[VT_SAMPLE_ADD_BUFFER])(in_sample, mbuf);
    (void)((pfn_set_time)in_sample->vtbl[VT_SAMPLE_SET_TIME])(in_sample, pts);
    com_release(&mbuf);

    hr = ((pfn_proc_in)d->mft->vtbl[VT_MFT_PROCESS_INPUT])(d->mft, 0u, in_sample, 0u);
    com_release(&in_sample);
    if (hr == HR_NOT_ACCEPTING) {
        if (hr_out) *hr_out = hr;
        write_err(err_buf, err_len, "d3d11: decoder holds an undelivered picture; release frames before decoding more");
        return PLANCK_D3D11_DEC_ERR_NOT_ACCEPTING;
    }
    if (hr_failed(hr)) {
        if (hr_out) *hr_out = hr;
        write_hr_err(err_buf, err_len, "ProcessInput", hr);
        return PLANCK_D3D11_DEC_ERR_MF;
    }

    typedef uint32_t (WINAPI *pfn_proc_out)(com_obj *, uint32_t, uint32_t, mft_output_data_buffer *, uint32_t *);
    typedef uint32_t (WINAPI *pfn_proc_msg)(com_obj *, uint32_t, uintptr_t);
    typedef uint32_t (WINAPI *pfn_get_buf_idx)(com_obj *, uint32_t, com_obj **);
    typedef uint32_t (WINAPI *pfn_qi)(com_obj *, const mf_guid *, void **);
    typedef uint32_t (WINAPI *pfn_get_subres)(com_obj *, uint32_t *);
    typedef uint32_t (WINAPI *pfn_get_res)(com_obj *, const mf_guid *, void **);
    typedef uint32_t (WINAPI *pfn_get_time)(com_obj *, int64_t *);

    int have = 0;
    int drained = 0;
    uint32_t dropped = 0;
    com_obj *best_sample = NULL;
    uint64_t best_tex = 0;
    uint32_t best_slice = 0;
    int64_t best_pts = 0;
    uint64_t max_wait_ns = (uint64_t)d->max_wait_ms * 1000000ULL;

    for (;;) {
        mft_output_data_buffer out_buf;
        memset(&out_buf, 0, sizeof(out_buf));
        uint32_t out_status = 0;
        hr = ((pfn_proc_out)d->mft->vtbl[VT_MFT_PROCESS_OUTPUT])(d->mft, 0u, 1u, &out_buf, &out_status);
        if (out_buf.events) com_release(&out_buf.events);

        if (hr == HR_STREAM_CHANGE || hr == HR_TYPE_NOT_SET) {
            int32_t crc = dec_choose_output(d, hr_out, err_buf, err_len);
            if (crc != PLANCK_D3D11_DEC_OK) {
                com_release(&best_sample);
                if (dropped_delta_out) *dropped_delta_out = dropped;
                return crc;
            }
            continue;
        }
        if (hr == HR_NEED_MORE_INPUT || (!hr_failed(hr) && !out_buf.sample)) {
            if (have) {
                break;
            }
            if (!drained) {
                (void)((pfn_proc_msg)d->mft->vtbl[VT_MFT_PROCESS_MESSAGE])(d->mft, MSG_COMMAND_DRAIN, 0u);
                drained = 1;
                continue;
            }
            if (qpc_now_ns() - start_ns > max_wait_ns) {
                if (dropped_delta_out) *dropped_delta_out = dropped;
                return PLANCK_D3D11_DEC_ERR_NO_FRAME;
            }
            SwitchToThread();
            continue;
        }
        if (hr_failed(hr)) {
            com_release(&best_sample);
            if (dropped_delta_out) *dropped_delta_out = dropped;
            if (hr_out) *hr_out = hr;
            write_hr_err(err_buf, err_len, "ProcessOutput", hr);
            return PLANCK_D3D11_DEC_ERR_MF;
        }

        com_obj *sample = out_buf.sample;
        com_obj *sbuf = NULL;
        hr = ((pfn_get_buf_idx)sample->vtbl[VT_SAMPLE_GET_BUFFER_BY_INDEX])(sample, 0u, &sbuf);
        if (hr_failed(hr) || !sbuf) {
            com_release(&sample);
            com_release(&best_sample);
            if (dropped_delta_out) *dropped_delta_out = dropped;
            if (hr_out) *hr_out = hr;
            write_hr_err(err_buf, err_len, "GetBufferByIndex", hr);
            return PLANCK_D3D11_DEC_ERR_MF;
        }
        com_obj *dxgi_buf = NULL;
        hr = ((pfn_qi)sbuf->vtbl[VT_QI])(sbuf, &GUID_IID_DXGI_BUFFER, (void **)&dxgi_buf);
        com_release(&sbuf);
        if (hr_failed(hr) || !dxgi_buf) {
            com_release(&sample);
            com_release(&best_sample);
            if (dropped_delta_out) *dropped_delta_out = dropped;
            if (hr_out) *hr_out = hr;
            write_hr_err(err_buf, err_len, "QueryInterface IMFDXGIBuffer", hr);
            return PLANCK_D3D11_DEC_ERR_MF;
        }

        uint32_t subres = 0;
        (void)((pfn_get_subres)dxgi_buf->vtbl[VT_DXGIBUF_GET_SUBRESOURCE_IDX])(dxgi_buf, &subres);
        com_obj *tex = NULL;
        hr = ((pfn_get_res)dxgi_buf->vtbl[VT_DXGIBUF_GET_RESOURCE])(dxgi_buf, &GUID_IID_ID3D11_TEX2D, (void **)&tex);
        com_release(&dxgi_buf);
        if (hr_failed(hr) || !tex) {
            com_release(&sample);
            com_release(&best_sample);
            if (dropped_delta_out) *dropped_delta_out = dropped;
            if (hr_out) *hr_out = hr;
            write_hr_err(err_buf, err_len, "IMFDXGIBuffer::GetResource", hr);
            return PLANCK_D3D11_DEC_ERR_MF;
        }
        uint64_t tex_addr = (uint64_t)(uintptr_t)tex;
        com_release(&tex);

        int64_t sample_pts = 0;
        (void)((pfn_get_time)sample->vtbl[VT_SAMPLE_GET_TIME])(sample, &sample_pts);

        if (have) {
            com_release(&best_sample);
            dropped++;
        }
        best_sample = sample;
        best_tex = tex_addr;
        best_slice = subres;
        best_pts = sample_pts;
        have = 1;
    }

    if (texture_out) *texture_out = best_tex;
    if (slice_out) *slice_out = best_slice;
    if (sample_ref_out) *sample_ref_out = (uint64_t)(uintptr_t)best_sample;
    if (format_out) *format_out = d->format_fourcc;
    if (width_out) *width_out = d->width;
    if (height_out) *height_out = d->height;
    if (pts_out) *pts_out = best_pts;
    if (latency_ns_out) *latency_ns_out = qpc_now_ns() - start_ns;
    if (dropped_delta_out) *dropped_delta_out = dropped;
    return PLANCK_D3D11_DEC_OK;
}

void planck_d3d11_dec_release_sample(uint64_t sample_ref) {
    com_obj *s = (com_obj *)(uintptr_t)sample_ref;
    com_release(&s);
}

void planck_d3d11_dec_close(uint64_t handle) {
    d3d11_dec_state *d = (d3d11_dec_state *)(uintptr_t)handle;
    if (!d) return;
    if (d->mft) {
        typedef uint32_t (WINAPI *pfn_proc_msg)(com_obj *, uint32_t, uintptr_t);
        (void)((pfn_proc_msg)d->mft->vtbl[VT_MFT_PROCESS_MESSAGE])(d->mft, MSG_COMMAND_FLUSH, 0u);
        com_release(&d->mft);
    }
    com_release(&d->manager);
    free(d);
}

#else

int32_t planck_d3d11_dec_is_windows(void) { return 0; }
int32_t planck_d3d11_dec_list_decoders(uint32_t c, uint8_t *nb, size_t nc, size_t *nl, uint32_t *cnt, uint32_t *hr, uint8_t *e, size_t el) {
    (void)c; (void)nb; (void)nc;
    if (nl) { *nl = 0; }
    if (cnt) { *cnt = 0; }
    if (hr) { *hr = 0; }
    if (e && el > 0) { e[0] = 0; }
    return PLANCK_D3D11_DEC_ERR_UNSUPPORTED_PLATFORM;
}
int32_t planck_d3d11_dec_open(
    uint64_t d, uint32_t c, uint32_t w, uint32_t h, uint32_t fps, uint32_t mw,
    uint64_t *ho, uint8_t *nb, size_t nc, uint32_t *of, uint32_t *ow, uint32_t *oh,
    uint32_t *hr, uint8_t *e, size_t el
) {
    (void)d; (void)c; (void)w; (void)h; (void)fps; (void)mw;
    if (ho) { *ho = 0; }
    if (nb && nc > 0) { nb[0] = 0; }
    if (of) { *of = 0; }
    if (ow) { *ow = 0; }
    if (oh) { *oh = 0; }
    if (hr) { *hr = 0; }
    if (e && el > 0) { e[0] = 0; }
    return PLANCK_D3D11_DEC_ERR_UNSUPPORTED_PLATFORM;
}
int32_t planck_d3d11_dec_decode(
    uint64_t h, const uint8_t *au, size_t al, int64_t pts,
    uint64_t *t, uint32_t *sl, uint64_t *sr, uint32_t *f, uint32_t *w, uint32_t *ht,
    int64_t *op, uint64_t *lat, uint32_t *dd, uint32_t *hr, uint8_t *e, size_t el
) {
    (void)h; (void)au; (void)al; (void)pts;
    if (t) { *t = 0; }
    if (sl) { *sl = 0; }
    if (sr) { *sr = 0; }
    if (f) { *f = 0; }
    if (w) { *w = 0; }
    if (ht) { *ht = 0; }
    if (op) { *op = 0; }
    if (lat) { *lat = 0; }
    if (dd) { *dd = 0; }
    if (hr) { *hr = 0; }
    if (e && el > 0) { e[0] = 0; }
    return PLANCK_D3D11_DEC_ERR_UNSUPPORTED_PLATFORM;
}
void planck_d3d11_dec_release_sample(uint64_t sr) { (void)sr; }
void planck_d3d11_dec_close(uint64_t h) { (void)h; }

#endif
