/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Windows C11 WASAPI audio capture (process/endpoint loopback + mic) and */
/* float32 audio render sink (background thread + bounded ring buffer). */

#include "win_io_shim.h"

#ifdef _WIN32

#include "win_audio_com_win.h"
#include <math.h>

typedef struct act_handler {
    void **vtbl;
    HANDLE ev;
    LONG refs;
} act_handler;

static uint32_t WINAPI act_qi(act_handler *self, const w_guid *riid, void **ppv) {
    if (!riid || !ppv) {
        return W_E_NOINTERFACE;
    }
    if (memcmp(riid, &IID_IUNKNOWN, sizeof(w_guid)) == 0 ||
        memcmp(riid, &IID_IAGILE, sizeof(w_guid)) == 0 ||
        memcmp(riid, &IID_ACTIVATE_HANDLER, sizeof(w_guid)) == 0) {
        InterlockedIncrement(&self->refs);
        *ppv = self;
        return 0;
    }
    *ppv = NULL;
    return W_E_NOINTERFACE;
}

static uint32_t WINAPI act_addref(act_handler *self) {
    return (uint32_t)InterlockedIncrement(&self->refs);
}

static uint32_t WINAPI act_release(act_handler *self) {
    LONG n = InterlockedDecrement(&self->refs);
    if (n == 0) {
        if (self->ev) {
            CloseHandle(self->ev);
        }
        free(self);
    }
    return (uint32_t)n;
}

static uint32_t WINAPI act_completed(act_handler *self, void *op) {
    (void)op;
    if (self && self->ev) {
        SetEvent(self->ev);
    }
    return 0;
}

static void *g_act_vtbl[4] = {
    (void *)act_qi,
    (void *)act_addref,
    (void *)act_release,
    (void *)act_completed,
};

static com_obj *activate_process_loopback(uint32_t pid) {
    if (!g_aapi.act_async) {
        return NULL;
    }
    act_handler *h = (act_handler *)calloc(1, sizeof(*h));
    if (!h) {
        return NULL;
    }
    h->vtbl = g_act_vtbl;
    h->refs = 1;
    h->ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!h->ev) {
        free(h);
        return NULL;
    }
    w_activation_params params;
    params.activation_type = 1u;
    params.target_pid = pid;
    params.loopback_mode = 1u;
    w_propvariant pv;
    memset(&pv, 0, sizeof(pv));
    pv.vt = W_VT_BLOB;
    pv.val = sizeof(params);
    pv.ptr = &params;

    com_obj *op = NULL;
    uint32_t hr = g_aapi.act_async(L"VAD\\Process_Loopback", &IID_AUDIO_CLIENT, &pv, h, &op);
    if (hr_bad(hr) || !op) {
        (void)act_release(h);
        return NULL;
    }
    DWORD w = WaitForSingleObject(h->ev, 5000u);
    (void)act_release(h);
    if (w != WAIT_OBJECT_0) {
        com_rel(&op);
        return NULL;
    }
    uint32_t act_hr = 0;
    com_obj *client = NULL;
    typedef uint32_t (WINAPI *pfn_res)(com_obj *, uint32_t *, com_obj **);
    hr = ((pfn_res)op->vtbl[VT_ACT_GET_RESULT])(op, &act_hr, &client);
    com_rel(&op);
    if (hr_bad(hr) || hr_bad(act_hr) || !client) {
        com_rel(&client);
        return NULL;
    }
    return client;
}

typedef struct win_capture_ctx {
    com_obj *client;
    com_obj *capture;
    HANDLE event;
    HANDLE mmcss;
    uint32_t channels;
    uint32_t mode;
    int need_uninit;
    volatile LONG stopped;
    int64_t last_data_ns;
} win_capture_ctx;

void *planck_winio_audio_capture_open(
    uint32_t is_mic, uint32_t endpoint_only, const uint8_t *id_ptr, size_t id_len,
    uint32_t *mode_out, uint32_t *channels_out, int32_t *err_code_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    if (!ensure_audio_api(err_ptr, err_len)) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_BACKEND;
        }
        return NULL;
    }
    win_capture_ctx *c = (win_capture_ctx *)calloc(1, sizeof(*c));
    if (!c) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_NOMEM;
        }
        return NULL;
    }
    if (!com_begin(&c->need_uninit, hr_out, err_ptr, err_len)) {
        free(c);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_HRESULT;
        }
        return NULL;
    }

    int loopback = 0;
    if (is_mic) {
        com_obj *dev = open_mm_device(W_E_CAPTURE, id_ptr, id_len, hr_out, err_ptr, err_len);
        if (dev) {
            c->client = activate_iface(dev, &IID_AUDIO_CLIENT, hr_out, err_ptr, err_len);
            com_rel(&dev);
        }
        c->mode = PLANCK_WIN_CAP_MODE_MICROPHONE;
        c->channels = 1u;
    } else {
        loopback = 1;
        c->channels = 2u;
        if (!endpoint_only && (!id_ptr || id_len == 0)) {
            c->client = activate_process_loopback(GetCurrentProcessId());
            if (c->client) {
                c->mode = PLANCK_WIN_CAP_MODE_PROCESS_LOOPBACK;
            }
        }
        if (!c->client) {
            com_obj *dev = open_mm_device(W_E_RENDER, id_ptr, id_len, hr_out, err_ptr, err_len);
            if (dev) {
                c->client = activate_iface(dev, &IID_AUDIO_CLIENT, hr_out, err_ptr, err_len);
                com_rel(&dev);
            }
            c->mode = PLANCK_WIN_CAP_MODE_ENDPOINT_LOOPBACK;
        }
    }
    if (!c->client) {
        com_end(c->need_uninit);
        free(c);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_HRESULT;
        }
        return NULL;
    }

    w_waveformatex fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.format_tag = 1u;
    fmt.channels = (uint16_t)c->channels;
    fmt.samples_per_sec = W_SAMPLE_RATE;
    fmt.block_align = (uint16_t)(c->channels * 2u);
    fmt.avg_bytes_per_sec = W_SAMPLE_RATE * c->channels * 2u;
    fmt.bits_per_sample = 16u;

    uint32_t flags = W_SF_EVENT | W_SF_AUTOCONV | W_SF_SRC_DEF | (loopback ? W_SF_LOOPBACK : 0u);
    typedef uint32_t (WINAPI *pfn_init)(com_obj *, uint32_t, uint32_t, int64_t, int64_t, const w_waveformatex *, const w_guid *);
    uint32_t hr = ((pfn_init)c->client->vtbl[VT_CLIENT_INIT])(c->client, W_SHAREMODE_SHARED, flags, (int64_t)W_BUF_DUR_100NS, 0, &fmt, NULL);
    if (hr_bad(hr)) {
        set_hr_err(hr_out, err_ptr, err_len, "IAudioClient::Initialize", hr);
        goto fail_cap;
    }
    c->event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!c->event) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        goto fail_cap;
    }
    typedef uint32_t (WINAPI *pfn_se)(com_obj *, HANDLE);
    hr = ((pfn_se)c->client->vtbl[VT_CLIENT_SET_EVENT])(c->client, c->event);
    if (hr_bad(hr)) {
        set_hr_err(hr_out, err_ptr, err_len, "SetEventHandle", hr);
        goto fail_cap;
    }
    typedef uint32_t (WINAPI *pfn_gs)(com_obj *, const w_guid *, void **);
    hr = ((pfn_gs)c->client->vtbl[VT_CLIENT_GET_SVC])(c->client, &IID_AUDIO_CAPTURE, (void **)&c->capture);
    if (hr_bad(hr) || !c->capture) {
        set_hr_err(hr_out, err_ptr, err_len, "GetService(IAudioCaptureClient)", hr);
        goto fail_cap;
    }
    if (g_aapi.av_set_mm) {
        DWORD task = 0;
        c->mmcss = g_aapi.av_set_mm(L"Pro Audio", &task);
    }
    typedef uint32_t (WINAPI *pfn_start)(com_obj *);
    hr = ((pfn_start)c->client->vtbl[VT_CLIENT_START])(c->client);
    if (hr_bad(hr)) {
        set_hr_err(hr_out, err_ptr, err_len, "Start", hr);
        goto fail_cap;
    }
    c->last_data_ns = audio_qpc_now_ns();
    if (mode_out) {
        *mode_out = c->mode;
    }
    if (channels_out) {
        *channels_out = c->channels;
    }
    return c;

fail_cap:
    if (c->mmcss && g_aapi.av_rev_mm) {
        (void)g_aapi.av_rev_mm(c->mmcss);
    }
    com_rel(&c->capture);
    if (c->event) {
        CloseHandle(c->event);
    }
    com_rel(&c->client);
    com_end(c->need_uninit);
    free(c);
    if (err_code_out && *err_code_out == 0) {
        *err_code_out = PLANCK_WIN_ERR_HRESULT;
    }
    return NULL;
}

int32_t planck_winio_audio_capture_read(
    void *ctx, int16_t *pcm_ptr, size_t pcm_len, int64_t *pts_ns_out,
    uint32_t timeout_ms, uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    if (!ctx || !pcm_ptr || pcm_len == 0) {
        return PLANCK_WIN_ERR_INVALID;
    }
    win_capture_ctx *c = (win_capture_ctx *)ctx;
    if (InterlockedCompareExchange(&c->stopped, 0, 0) != 0) {
        return PLANCK_WIN_ERR_CLOSED;
    }
    DWORD wait_ms = (timeout_ms > 0u) ? timeout_ms : 10u;
    (void)WaitForSingleObject(c->event, wait_ms);
    if (InterlockedCompareExchange(&c->stopped, 0, 0) != 0) {
        return PLANCK_WIN_ERR_CLOSED;
    }
    uint32_t pkt = 0;
    typedef uint32_t (WINAPI *pfn_np)(com_obj *, uint32_t *);
    uint32_t hr = ((pfn_np)c->capture->vtbl[VT_CAP_NEXT_PKT])(c->capture, &pkt);
    if (hr_bad(hr)) {
        set_hr_err(hr_out, err_ptr, err_len, "GetNextPacketSize", hr);
        return PLANCK_WIN_ERR_HRESULT;
    }
    if (pkt == 0) {
        int64_t now = audio_qpc_now_ns();
        if (c->last_data_ns + 20000000LL <= now) {
            size_t sil = (size_t)W_FRAME_SAMPLES_10MS * c->channels;
            if (sil > pcm_len) {
                sil = pcm_len;
            }
            memset(pcm_ptr, 0, sil * sizeof(int16_t));
            c->last_data_ns += 10000000LL;
            if (pts_ns_out) {
                *pts_ns_out = c->last_data_ns;
            }
            return (int32_t)sil;
        }
        return 0;
    }
    uint8_t *data = NULL;
    uint32_t frames = 0;
    uint32_t flags = 0;
    uint64_t dev_pos = 0;
    uint64_t qpc_pos = 0;
    typedef uint32_t (WINAPI *pfn_gb)(com_obj *, uint8_t **, uint32_t *, uint32_t *, uint64_t *, uint64_t *);
    typedef uint32_t (WINAPI *pfn_rb)(com_obj *, uint32_t);
    hr = ((pfn_gb)c->capture->vtbl[VT_CAP_GET_BUF])(c->capture, &data, &frames, &flags, &dev_pos, &qpc_pos);
    if (hr_bad(hr)) {
        set_hr_err(hr_out, err_ptr, err_len, "GetBuffer", hr);
        return PLANCK_WIN_ERR_HRESULT;
    }
    size_t samples = (size_t)frames * c->channels;
    size_t copy_n = (samples <= pcm_len) ? samples : pcm_len;
    if ((flags & W_BF_SILENT) != 0 || !data) {
        memset(pcm_ptr, 0, copy_n * sizeof(int16_t));
    } else {
        memcpy(pcm_ptr, data, copy_n * sizeof(int16_t));
    }
    (void)((pfn_rb)c->capture->vtbl[VT_CAP_REL_BUF])(c->capture, frames);
    int64_t now = audio_qpc_now_ns();
    c->last_data_ns = now;
    if (pts_ns_out) {
        *pts_ns_out = (qpc_pos != 0) ? (int64_t)(qpc_pos * 100ULL) : now;
    }
    if (copy_n > (size_t)INT32_MAX) {
        copy_n = (size_t)INT32_MAX;
    }
    return (int32_t)copy_n;
}

void planck_winio_audio_capture_stop(void *ctx) {
    if (!ctx) {
        return;
    }
    win_capture_ctx *c = (win_capture_ctx *)ctx;
    InterlockedExchange(&c->stopped, 1);
    if (c->event) {
        SetEvent(c->event);
    }
}

void planck_winio_audio_capture_close(void *ctx) {
    if (!ctx) {
        return;
    }
    win_capture_ctx *c = (win_capture_ctx *)ctx;
    planck_winio_audio_capture_stop(c);
    if (c->client) {
        typedef uint32_t (WINAPI *pfn_stop)(com_obj *);
        (void)((pfn_stop)c->client->vtbl[VT_CLIENT_STOP])(c->client);
    }
    if (c->mmcss && g_aapi.av_rev_mm) {
        (void)g_aapi.av_rev_mm(c->mmcss);
    }
    com_rel(&c->capture);
    if (c->event) {
        CloseHandle(c->event);
    }
    com_rel(&c->client);
    com_end(c->need_uninit);
    free(c);
}

typedef struct win_sink_ctx {
    CRITICAL_SECTION cs;
    int16_t *ring;
    size_t ring_cap;
    size_t ring_head;
    size_t ring_count;
    uint64_t dropped;
    uint32_t channels;
    uint32_t is_mic;
    float input_gain_db;
    char device_id[256];
    HANDLE ready_ev;
    HANDLE stop_ev;
    HANDLE thread;
    int ready_ok;
    int32_t open_rc;
    uint32_t open_hr;
    char open_err[256];
    volatile LONG stopped;
} win_sink_ctx;

static DWORD WINAPI sink_render_thread(LPVOID param) {
    win_sink_ctx *s = (win_sink_ctx *)param;
    int need_uninit = 0;
    if (!com_begin(&need_uninit, &s->open_hr, (uint8_t *)s->open_err, sizeof(s->open_err))) {
        s->open_rc = PLANCK_WIN_ERR_HRESULT;
        SetEvent(s->ready_ev);
        return 0;
    }
    int unmuted = 0;
    size_t idl = strlen(s->device_id);
    if (s->is_mic && idl > 0) {
        planck_winio_endpoint_state_t st;
        if (read_endpoint_locked((const uint8_t *)s->device_id, idl, &st, NULL, NULL, 0) == PLANCK_WIN_OK && st.muted) {
            if (set_mute_locked((const uint8_t *)s->device_id, idl, 0u, NULL, NULL, 0) == PLANCK_WIN_OK) {
                unmuted = 1;
            }
        }
    }
    float gain = (s->is_mic && s->input_gain_db > 0.0f) ? (float)pow(10.0, -(double)s->input_gain_db / 20.0) : 1.0f;
    com_obj *dev = open_mm_device(W_E_RENDER, (const uint8_t *)s->device_id, idl, &s->open_hr, (uint8_t *)s->open_err, sizeof(s->open_err));
    com_obj *client = dev ? activate_iface(dev, &IID_AUDIO_CLIENT, &s->open_hr, (uint8_t *)s->open_err, sizeof(s->open_err)) : NULL;
    com_rel(&dev);
    if (!client) {
        s->open_rc = PLANCK_WIN_ERR_HRESULT;
        goto sink_exit;
    }

    w_waveformatex fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.format_tag = 3u;
    fmt.channels = (uint16_t)s->channels;
    fmt.samples_per_sec = W_SAMPLE_RATE;
    fmt.block_align = (uint16_t)(s->channels * 4u);
    fmt.avg_bytes_per_sec = W_SAMPLE_RATE * s->channels * 4u;
    fmt.bits_per_sample = 32u;

    typedef uint32_t (WINAPI *pfn_init)(com_obj *, uint32_t, uint32_t, int64_t, int64_t, const w_waveformatex *, const w_guid *);
    uint32_t hr = ((pfn_init)client->vtbl[VT_CLIENT_INIT])(client, W_SHAREMODE_SHARED, W_SF_EVENT | W_SF_AUTOCONV | W_SF_SRC_DEF, (int64_t)W_BUF_DUR_100NS, 0, &fmt, NULL);
    if (hr_bad(hr)) {
        set_hr_err(&s->open_hr, (uint8_t *)s->open_err, sizeof(s->open_err), "Initialize", hr);
        s->open_rc = PLANCK_WIN_ERR_HRESULT;
        goto sink_exit;
    }
    uint32_t buf_frames = 0;
    typedef uint32_t (WINAPI *pfn_u32)(com_obj *, uint32_t *);
    hr = ((pfn_u32)client->vtbl[VT_CLIENT_BUF_SIZE])(client, &buf_frames);
    if (hr_bad(hr) || buf_frames == 0) {
        set_hr_err(&s->open_hr, (uint8_t *)s->open_err, sizeof(s->open_err), "GetBufferSize", hr);
        s->open_rc = PLANCK_WIN_ERR_HRESULT;
        goto sink_exit;
    }
    HANDLE ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!ev) {
        s->open_rc = PLANCK_WIN_ERR_WIN32;
        goto sink_exit;
    }
    typedef uint32_t (WINAPI *pfn_se)(com_obj *, HANDLE);
    hr = ((pfn_se)client->vtbl[VT_CLIENT_SET_EVENT])(client, ev);
    com_obj *render = NULL;
    typedef uint32_t (WINAPI *pfn_gs)(com_obj *, const w_guid *, void **);
    if (!hr_bad(hr)) {
        hr = ((pfn_gs)client->vtbl[VT_CLIENT_GET_SVC])(client, &IID_AUDIO_RENDER, (void **)&render);
    }
    if (hr_bad(hr) || !render) {
        set_hr_err(&s->open_hr, (uint8_t *)s->open_err, sizeof(s->open_err), "GetService(IAudioRenderClient)", hr);
        com_rel(&render);
        CloseHandle(ev);
        s->open_rc = PLANCK_WIN_ERR_HRESULT;
        goto sink_exit;
    }
    HANDLE mmcss = NULL;
    if (g_aapi.av_set_mm) {
        DWORD task = 0;
        mmcss = g_aapi.av_set_mm(L"Pro Audio", &task);
    }
    typedef uint32_t (WINAPI *pfn_void)(com_obj *);
    hr = ((pfn_void)client->vtbl[VT_CLIENT_START])(client);
    if (hr_bad(hr)) {
        set_hr_err(&s->open_hr, (uint8_t *)s->open_err, sizeof(s->open_err), "Start", hr);
        if (mmcss && g_aapi.av_rev_mm) {
            (void)g_aapi.av_rev_mm(mmcss);
        }
        com_rel(&render);
        CloseHandle(ev);
        s->open_rc = PLANCK_WIN_ERR_HRESULT;
        goto sink_exit;
    }
    s->ready_ok = 1;
    SetEvent(s->ready_ev);

    HANDLE waits[2] = {s->stop_ev, ev};
    while (WaitForMultipleObjects(2, waits, FALSE, 10u) != WAIT_OBJECT_0) {
        uint32_t padding = 0;
        if (hr_bad(((pfn_u32)client->vtbl[VT_CLIENT_CUR_PAD])(client, &padding))) {
            break;
        }
        EnterCriticalSection(&s->cs);
        uint32_t queued_frames = (uint32_t)(s->ring_count / s->channels);
        uint32_t avail = (buf_frames > padding) ? (buf_frames - padding) : 0u;
        uint32_t frames = (avail < queued_frames) ? avail : queued_frames;
        LeaveCriticalSection(&s->cs);
        if (frames == 0) {
            continue;
        }
        float *out_f = NULL;
        typedef uint32_t (WINAPI *pfn_rgb)(com_obj *, uint32_t, uint8_t **);
        typedef uint32_t (WINAPI *pfn_rrb)(com_obj *, uint32_t, uint32_t);
        if (hr_bad(((pfn_rgb)render->vtbl[VT_REN_GET_BUF])(render, frames, (uint8_t **)&out_f)) || !out_f) {
            break;
        }
        size_t need = (size_t)frames * s->channels;
        EnterCriticalSection(&s->cs);
        size_t take = (need < s->ring_count) ? need : s->ring_count;
        for (size_t i = 0; i < take; i++) {
            int16_t v = s->ring[s->ring_head];
            s->ring_head = (s->ring_head + 1u) % s->ring_cap;
            out_f[i] = ((float)v / 32768.0f) * gain;
        }
        s->ring_count -= take;
        LeaveCriticalSection(&s->cs);
        for (size_t i = take; i < need; i++) {
            out_f[i] = 0.0f;
        }
        if (hr_bad(((pfn_rrb)render->vtbl[VT_REN_REL_BUF])(render, frames, 0u))) {
            break;
        }
    }
    (void)((pfn_void)client->vtbl[VT_CLIENT_STOP])(client);
    if (mmcss && g_aapi.av_rev_mm) {
        (void)g_aapi.av_rev_mm(mmcss);
    }
    com_rel(&render);
    CloseHandle(ev);

sink_exit:
    InterlockedExchange(&s->stopped, 1);
    com_rel(&client);
    if (unmuted) {
        (void)set_mute_locked((const uint8_t *)s->device_id, idl, 1u, NULL, NULL, 0);
    }
    com_end(need_uninit);
    if (!s->ready_ok) {
        SetEvent(s->ready_ev);
    }
    return 0;
}

void *planck_winio_audio_sink_open(
    const uint8_t *id_ptr, size_t id_len, uint32_t channels, uint32_t is_mic,
    float input_gain_db, uint32_t max_queue_ms, int32_t *err_code_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    if (channels == 0 || channels > 8u) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_INVALID;
        }
        return NULL;
    }
    if (!ensure_audio_api(err_ptr, err_len)) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_BACKEND;
        }
        return NULL;
    }
    win_sink_ctx *s = (win_sink_ctx *)calloc(1, sizeof(*s));
    if (!s) {
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_NOMEM;
        }
        return NULL;
    }
    uint32_t q_ms = (max_queue_ms > 0u) ? max_queue_ms : 60u;
    if (q_ms > 5000u) {
        q_ms = 5000u;
    }
    s->ring_cap = (size_t)((W_SAMPLE_RATE / 1000u) * q_ms) * channels;
    s->ring = (int16_t *)calloc(s->ring_cap, sizeof(int16_t));
    if (!s->ring) {
        free(s);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_NOMEM;
        }
        return NULL;
    }
    InitializeCriticalSection(&s->cs);
    s->channels = channels;
    s->is_mic = is_mic;
    s->input_gain_db = input_gain_db;
    if (id_ptr && id_len > 0) {
        size_t cp = (id_len < sizeof(s->device_id) - 1) ? id_len : (sizeof(s->device_id) - 1);
        memcpy(s->device_id, id_ptr, cp);
        s->device_id[cp] = '\0';
    }
    s->ready_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    s->stop_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!s->ready_ev || !s->stop_ev) {
        if (s->ready_ev) {
            CloseHandle(s->ready_ev);
        }
        if (s->stop_ev) {
            CloseHandle(s->stop_ev);
        }
        DeleteCriticalSection(&s->cs);
        free(s->ring);
        free(s);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        return NULL;
    }
    s->thread = CreateThread(NULL, 0, sink_render_thread, s, 0, NULL);
    if (!s->thread) {
        CloseHandle(s->ready_ev);
        CloseHandle(s->stop_ev);
        DeleteCriticalSection(&s->cs);
        free(s->ring);
        free(s);
        if (err_code_out) {
            *err_code_out = PLANCK_WIN_ERR_WIN32;
        }
        return NULL;
    }
    (void)WaitForSingleObject(s->ready_ev, INFINITE);
    if (!s->ready_ok) {
        if (err_code_out) {
            *err_code_out = s->open_rc ? s->open_rc : PLANCK_WIN_ERR_BACKEND;
        }
        if (hr_out) {
            *hr_out = s->open_hr;
        }
        if (err_ptr && err_len > 0) {
            size_t el = strlen(s->open_err);
            if (el >= err_len) {
                el = err_len - 1;
            }
            memcpy(err_ptr, s->open_err, el);
            err_ptr[el] = 0;
        }
        planck_winio_audio_sink_close(s);
        return NULL;
    }
    return s;
}

int32_t planck_winio_audio_sink_write(
    void *ctx, const int16_t *pcm_ptr, size_t pcm_len,
    uint8_t *err_ptr, size_t err_len) {
    if (!ctx) {
        return PLANCK_WIN_ERR_INVALID;
    }
    win_sink_ctx *s = (win_sink_ctx *)ctx;
    if (InterlockedCompareExchange(&s->stopped, 0, 0) != 0) {
        if (err_ptr && err_len > 0) {
            (void)snprintf((char *)err_ptr, err_len, "wasapi renderer stopped");
        }
        return PLANCK_WIN_ERR_CLOSED;
    }
    if (!pcm_ptr || pcm_len == 0) {
        return PLANCK_WIN_OK;
    }
    size_t ch = (size_t)s->channels;
    size_t aligned = (pcm_len / ch) * ch;
    if (aligned == 0) {
        return PLANCK_WIN_OK;
    }
    EnterCriticalSection(&s->cs);
    for (size_t i = 0; i < aligned; i += ch) {
        if (s->ring_count + ch > s->ring_cap) {
            size_t drop = (s->ring_count >= ch) ? ch : s->ring_count;
            s->ring_head = (s->ring_head + drop) % s->ring_cap;
            s->ring_count -= drop;
            s->dropped += (uint64_t)drop;
        }
        for (size_t c = 0; c < ch; c++) {
            size_t tail = (s->ring_head + s->ring_count) % s->ring_cap;
            s->ring[tail] = pcm_ptr[i + c];
            s->ring_count++;
        }
    }
    LeaveCriticalSection(&s->cs);
    return PLANCK_WIN_OK;
}

int32_t planck_winio_audio_sink_stats(
    void *ctx, uint64_t *queued_samples_out, uint64_t *dropped_samples_out,
    uint32_t *stopped_out) {
    if (!ctx) {
        return PLANCK_WIN_ERR_INVALID;
    }
    win_sink_ctx *s = (win_sink_ctx *)ctx;
    EnterCriticalSection(&s->cs);
    if (queued_samples_out) {
        *queued_samples_out = (uint64_t)s->ring_count;
    }
    if (dropped_samples_out) {
        *dropped_samples_out = s->dropped;
    }
    LeaveCriticalSection(&s->cs);
    if (stopped_out) {
        *stopped_out = (InterlockedCompareExchange(&s->stopped, 0, 0) != 0) ? 1u : 0u;
    }
    return PLANCK_WIN_OK;
}

void planck_winio_audio_sink_close(void *ctx) {
    if (!ctx) {
        return;
    }
    win_sink_ctx *s = (win_sink_ctx *)ctx;
    if (s->stop_ev) {
        SetEvent(s->stop_ev);
    }
    if (s->thread) {
        (void)WaitForSingleObject(s->thread, INFINITE);
        CloseHandle(s->thread);
        s->thread = NULL;
    }
    if (s->ready_ev) {
        CloseHandle(s->ready_ev);
    }
    if (s->stop_ev) {
        CloseHandle(s->stop_ev);
    }
    DeleteCriticalSection(&s->cs);
    free(s->ring);
    free(s);
}

#else /* !_WIN32 */
typedef int planck_winio_audio_stream_non_windows_tu;
#endif /* _WIN32 */
