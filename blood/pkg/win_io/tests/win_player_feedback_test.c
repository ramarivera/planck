/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Standalone deterministic C11 regression source. No Windows SDK required. */
#include <assert.h>
#include "../win_player_feedback_map.h"

static int observe(p_fb_map *m, uint32_t count, uint32_t refresh,
                   uint32_t sync, int64_t ticks, uint32_t latest,
                   uint64_t *id, int64_t *qpc) {
    p_fb_sample sample = {count, refresh, sync, ticks};
    return p_fb_observe(m, &sample, latest, 100000, id, qpc);
}

static void delayed_and_skipped(void) {
    p_fb_map m = {0};
    uint64_t id = 99;
    int64_t qpc = -1;
    p_fb_submit(&m, 0, 100, 40, 41);
    p_fb_submit(&m, 700, 110, 41, 42);
    p_fb_submit(&m, 900, 120, 42, 43);
    assert(!observe(&m, 40, 1, 1, 130, 43, &id, &qpc));
    assert(id == 99 && qpc == -1);
    assert(observe(&m, 41, 2, 2, 140, 43, &id, &qpc));
    assert(id == 0 && qpc == 140);
    assert(!observe(&m, 41, 2, 2, 140, 43, &id, &qpc));
    assert(observe(&m, 43, 4, 4, 180, 43, &id, &qpc));
    assert(id == 900 && qpc == 180);
    assert(m.len == 0);
    assert(!observe(&m, 42, 3, 3, 160, 43, &id, &qpc));
    assert(!observe(&m, 43, 4, 4, 190, 43, &id, &qpc));
}

static void invalid_times(void) {
    p_fb_map m = {0};
    uint64_t id = 11;
    int64_t qpc = 12;
    p_fb_submit(&m, 55, 500, 7, 8);
    assert(!observe(&m, 8, 0, 0, 550, 8, &id, &qpc));
    assert(!observe(&m, 8, 4, 5, 550, 8, &id, &qpc));
    assert(!observe(&m, 8, 4, 4, 0, 8, &id, &qpc));
    assert(!observe(&m, 8, 4, 4, 499, 8, &id, &qpc));
    assert(!observe(&m, 8, 4, 4, 500, 8, &id, &qpc));
    assert(!observe(&m, 8, 4, 4, 100001, 8, &id, &qpc));
    assert(id == 11 && qpc == 12);
    assert(observe(&m, 8, 4, 4, 600, 8, &id, &qpc));
    assert(id == 55 && qpc == 600);
    p_fb_submit(&m, 56, 550, 8, 9);
    assert(!observe(&m, 9, 5, 5, 599, 9, &id, &qpc));
    assert(!observe(&m, 9, 5, 5, 600, 9, &id, &qpc));
    assert(observe(&m, 9, 5, 5, 650, 9, &id, &qpc));
    assert(id == 56 && qpc == 650);
}

static void invalidation_and_reuse(void) {
    p_fb_map m = {0};
    uint64_t id = 0;
    int64_t qpc = 0;
    p_fb_submit(&m, 10, 100, 0, 1);
    assert(observe(&m, 1, 1, 1, 200, 1, &id, &qpc));
    p_fb_submit(&m, 11, 210, 1, 2);
    /* Resize, statistics disjoint and unavailable reads share this reset. */
    p_fb_invalidate(&m);
    assert(!m.have_count && !m.len && m.last_qpc == 200);
    assert(!observe(&m, 2, 2, 2, 220, 2, &id, &qpc));
    p_fb_submit(&m, 12, 300, 1, 2);
    assert(!observe(&m, 2, 2, 2, 220, 2, &id, &qpc));
    assert(observe(&m, 2, 3, 3, 320, 2, &id, &qpc));
    assert(id == 12 && qpc == 320);
    p_fb_submit(&m, 13, 330, 2, 3);
    assert(!observe(&m, 3, 4, 4, 350, 4, &id, &qpc));
    assert(!m.len && !m.have_count);
    p_fb_submit(&m, 14, 360, 4, 5);
    assert(!observe(&m, 6, 5, 5, 380, 5, &id, &qpc));
    assert(!m.len && !m.have_count);
}

static void counter_anomalies(void) {
    p_fb_map m = {0};
    uint64_t id = 0;
    int64_t qpc = 0;
    p_fb_submit(&m, 1, 100, 20, 21);
    p_fb_submit(&m, 2, 110, 21, 21);
    assert(!m.len);
    p_fb_submit(&m, 3, 120, 21, 24);
    assert(!m.len);
    p_fb_submit(&m, 4, 130, 24, 1);
    assert(!m.len);
    p_fb_submit(&m, 5, 0, 1, 2);
    assert(!m.len);
    p_fb_submit(&m, 6, 140, 2, 3);
    p_fb_submit(&m, 7, 150, 8, 9);
    assert(m.len == 1);
    assert(!observe(&m, 3, 1, 1, 160, 9, &id, &qpc));
    assert(observe(&m, 9, 2, 2, 170, 9, &id, &qpc));
    assert(id == 7);
}

static void wrap_and_capacity(void) {
    p_fb_map m = {0};
    uint64_t id = 0;
    int64_t qpc = 0;
    p_fb_submit(&m, 88, 100, UINT32_MAX - 1u, UINT32_MAX);
    p_fb_submit(&m, 89, 110, UINT32_MAX, 0);
    assert(observe(&m, UINT32_MAX, 9, 9, 120, 0, &id, &qpc));
    assert(id == 88);
    assert(observe(&m, 0, 10, 10, 130, 0, &id, &qpc));
    assert(id == 89);
    for (uint32_t i = 0; i < P_FB_CAPACITY + 4u; ++i) {
        p_fb_submit(&m, 1000u + i, 200 + i, i, i + 1u);
    }
    assert(m.len == P_FB_CAPACITY);
    uint32_t last = P_FB_CAPACITY + 4u;
    assert(!observe(&m, 4, 11, 11, 400, last, &id, &qpc));
    assert(observe(&m, 5, 12, 12, 410, last, &id, &qpc));
    assert(id == 1004);
    assert(observe(&m, last, 13, 13, 420, last, &id, &qpc));
    assert(id == 1000u + last - 1u && !m.len);
}

int main(void) {
    delayed_and_skipped();
    invalid_times();
    invalidation_and_reuse();
    counter_anomalies();
    wrap_and_capacity();
    return 0;
}
