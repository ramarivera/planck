/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
#ifndef PLANCK_WIN_PLAYER_FEEDBACK_WIN_H
#define PLANCK_WIN_PLAYER_FEEDBACK_WIN_H

/* The swap chain is owned by win_player_ctx. The caller serializes all
 * operations, so no other Present can intervene between count reads. */
static int p_last_count(com_obj *sc, UINT *out) {
    return IDXGISwapChain_GetLastPresentCount((IDXGISwapChain *)sc, out) == S_OK;
}

typedef struct p_fb_before {
    UINT count;
    LARGE_INTEGER submitted;
    int valid;
} p_fb_before;

static p_fb_before p_feedback_begin(win_player_ctx *p, int tracked) {
    p_fb_before b = {0};
    if (!tracked) {
        if (p->feedback.have_count) {
            p_fb_invalidate(&p->feedback);
        }
        return b;
    }
    b.valid = p_last_count(p->swapchain, &b.count) &&
              QueryPerformanceCounter(&b.submitted);
    if (!b.valid) {
        p_fb_invalidate(&p->feedback);
    }
    return b;
}

static void p_feedback_end(
    win_player_ctx *p, p_fb_before b, uint32_t hr, uint64_t id) {
    if (!b.valid) {
        return;
    }
    UINT count = 0;
    /* Successful status codes such as DXGI_STATUS_OCCLUDED do not
     * establish a submitted frame. Keep the rendering result unchanged. */
    if (hr != S_OK || !p_last_count(p->swapchain, &count)) {
        p_fb_invalidate(&p->feedback);
        return;
    }
    p_fb_submit(&p->feedback, id, b.submitted.QuadPart, b.count, count);
}

int32_t planck_winio_player_poll_presentation(
    void *ctx, uint64_t *frame_id_out, int64_t *refresh_qpc_out,
    int64_t *qpc_frequency_out) {
    if (!ctx || !frame_id_out || !refresh_qpc_out || !qpc_frequency_out) {
        return PLANCK_WIN_ERR_INVALID;
    }
    *frame_id_out = 0;
    *refresh_qpc_out = 0;
    *qpc_frequency_out = 0;
    win_player_ctx *p = (win_player_ctx *)ctx;
    if (!p->feedback.len) {
        return 1;
    }

    DXGI_FRAME_STATISTICS stats = {0};
    UINT latest = 0;
    LARGE_INTEGER now, frequency;
    HRESULT hr = IDXGISwapChain_GetFrameStatistics((IDXGISwapChain *)p->swapchain, &stats);
    /* Includes DXGI_ERROR_FRAME_STATISTICS_DISJOINT, unsupported
     * statistics, device loss and all other unsuccessful reads. */
    if (hr != S_OK || !p_last_count(p->swapchain, &latest) ||
        !QueryPerformanceCounter(&now) ||
        !QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) {
        p_fb_invalidate(&p->feedback);
        return 1;
    }
    p_fb_sample sample = {
        stats.PresentCount,
        stats.PresentRefreshCount,
        stats.SyncRefreshCount,
        stats.SyncQPCTime.QuadPart
    };
    if (!p_fb_observe(&p->feedback, &sample, latest, now.QuadPart,
                      frame_id_out, refresh_qpc_out)) {
        return 1;
    }
    *qpc_frequency_out = frequency.QuadPart;
    return PLANCK_WIN_OK;
}

#endif /* PLANCK_WIN_PLAYER_FEEDBACK_WIN_H */
