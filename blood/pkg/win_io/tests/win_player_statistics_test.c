/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Windows SDK test. Inject swap-chain statistics without a desktop session. */
#include <assert.h>
#include "../win_player_shim.c"

static UINT last_count;
static DXGI_FRAME_STATISTICS stats;
static HRESULT stats_result;
static HRESULT count_result;

static HRESULT WINAPI get_count(IDXGISwapChain *sc, UINT *count) {
    (void)sc;
    *count = last_count;
    return count_result;
}

static HRESULT WINAPI get_stats(IDXGISwapChain *sc, DXGI_FRAME_STATISTICS *out) {
    (void)sc;
    *out = stats;
    return stats_result;
}

static void submit(win_player_ctx *p, uint64_t id, HRESULT hr) {
    p_fb_before before = p_feedback_begin(p, 1);
    if (hr == S_OK) ++last_count;
    p_feedback_end(p, before, hr, id);
}

static void unknown(win_player_ctx *p) {
    uint64_t id = 1;
    int64_t ticks = 1, freq = 1;
    assert(planck_winio_player_poll_presentation(p, &id, &ticks, &freq) > 0);
    assert(id == 0 && ticks == 0 && freq == 0);
}

int main(void) {
    IDXGISwapChainVtbl methods = {0};
    methods.GetFrameStatistics = get_stats;
    methods.GetLastPresentCount = get_count;
    IDXGISwapChain sc = {&methods};
    win_player_ctx player = {0};
    player.swapchain = (com_obj *)&sc;

    submit(&player, 71, S_OK);
    submit(&player, 72, S_OK);
    stats.PresentCount = 1;
    stats.PresentRefreshCount = stats.SyncRefreshCount = 42;
    LARGE_INTEGER hz;
    assert(QueryPerformanceFrequency(&hz));
    assert(QueryPerformanceCounter(&stats.SyncQPCTime));
    uint64_t id;
    int64_t ticks, freq;
    assert(planck_winio_player_poll_presentation(&player, &id, &ticks, &freq) == PLANCK_WIN_OK);
    assert(id == 71 && ticks == stats.SyncQPCTime.QuadPart && freq == hz.QuadPart);
    unknown(&player);

    HRESULT errors[] = {DXGI_ERROR_FRAME_STATISTICS_DISJOINT, DXGI_ERROR_DEVICE_REMOVED,
                        DXGI_ERROR_DEVICE_RESET, DXGI_ERROR_UNSUPPORTED};
    for (size_t i = 0; i < sizeof(errors) / sizeof(*errors); ++i) {
        submit(&player, 80 + i, S_OK);
        stats_result = errors[i];
        unknown(&player);
        assert(!player.feedback.len);
        stats_result = S_OK;
    }
    submit(&player, 90, S_OK);
    submit(&player, 91, DXGI_STATUS_OCCLUDED);
    assert(!player.feedback.len);
    submit(&player, 92, S_OK);
    submit(&player, 93, DXGI_ERROR_DEVICE_REMOVED);
    assert(!player.feedback.len);
    submit(&player, 94, S_OK);
    count_result = DXGI_ERROR_DEVICE_RESET;
    unknown(&player);
    assert(!player.feedback.len);
    return 0;
}
