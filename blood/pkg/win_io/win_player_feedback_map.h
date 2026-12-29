/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
#ifndef PLANCK_WIN_PLAYER_FEEDBACK_MAP_H
#define PLANCK_WIN_PLAYER_FEEDBACK_MAP_H

#include <stdint.h>
#include <string.h>

/* Pure C11 state machine. No COM, clock, window or allocation dependency.
 * Unsigned deltas below half the counter range are forward progress.
 * The bounded pending window is much smaller than that range. */
enum { P_FB_CAPACITY = 64 };

typedef struct p_fb_entry {
    uint64_t id;
    int64_t submitted;
    uint32_t count;
} p_fb_entry;

typedef struct p_fb_map {
    p_fb_entry pending[P_FB_CAPACITY];
    uint32_t head;
    uint32_t len;
    uint32_t last_count;
    int have_count;
    int64_t last_qpc;
} p_fb_map;

static inline void p_fb_invalidate(p_fb_map *m) {
    /* Preserve the monotonic output watermark across counter epochs. */
    int64_t watermark = m->last_qpc;
    memset(m, 0, sizeof(*m));
    m->last_qpc = watermark;
}

static inline void p_fb_pop(p_fb_map *m) {
    m->head = (m->head + 1u) % P_FB_CAPACITY;
    --m->len;
}

/* Accept only a single confirmed counter increment across Present.
 * Missing observations of earlier submissions do not establish an ID. */
static inline void p_fb_submit(
    p_fb_map *m, uint64_t id, int64_t submitted,
    uint32_t before, uint32_t after) {
    if (submitted <= 0 || after - before != 1u) {
        p_fb_invalidate(m);
        return;
    }
    if (m->have_count && before != m->last_count) {
        p_fb_invalidate(m);
    }
    if (m->len == P_FB_CAPACITY) {
        p_fb_pop(m);
    }
    uint32_t i = (m->head + m->len) % P_FB_CAPACITY;
    m->pending[i].id = id;
    m->pending[i].submitted = submitted;
    m->pending[i].count = after;
    ++m->len;
    m->last_count = after;
    m->have_count = 1;
}

typedef struct p_fb_sample {
    uint32_t present_count;
    uint32_t present_refresh;
    uint32_t sync_refresh;
    int64_t sync_qpc;
} p_fb_sample;

/* A sync timestamp describes SyncRefreshCount. It can only be used
 * directly when that is the refresh identified by PresentRefreshCount.
 * No nominal-period extrapolation and no Present-return timestamp. */
static inline int p_fb_observe(
    p_fb_map *m, const p_fb_sample *s, uint32_t latest,
    int64_t now, uint64_t *id, int64_t *qpc) {
    if (!m->have_count || !m->len) {
        return 0;
    }
    if (latest != m->last_count) {
        p_fb_invalidate(m);
        return 0;
    }
    uint32_t age = latest - s->present_count;
    if (age >= UINT32_C(0x80000000)) {
        /* Statistics ahead of the submitted sequence are ambiguous. */
        p_fb_invalidate(m);
        return 0;
    }
    if (age >= m->len) {
        /* Already consumed, evicted, or from before tracking began. */
        return 0;
    }

    /* Entries form a contiguous suffix of the submission sequence.
     * Older entries may have been dropped or merely missed by polling.
     * Neither case permits producing an observation for those IDs. */
    while (m->len > age + 1u) {
        p_fb_pop(m);
    }
    p_fb_entry entry = m->pending[m->head];
    if (entry.count != s->present_count) {
        p_fb_invalidate(m);
        return 0;
    }
    if (!s->present_refresh || s->present_refresh != s->sync_refresh) {
        /* A later poll may still supply a matching refresh. */
        return 0;
    }
    if (s->sync_qpc <= entry.submitted ||
        s->sync_qpc <= m->last_qpc ||
        s->sync_qpc > now) {
        /* Stale, non-monotonic or otherwise inconsistent timing. */
        return 0;
    }
    p_fb_pop(m);
    m->last_qpc = s->sync_qpc;
    *id = entry.id;
    *qpc = s->sync_qpc;
    return 1;
}

#endif /* PLANCK_WIN_PLAYER_FEEDBACK_MAP_H */
