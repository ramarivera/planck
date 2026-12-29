// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// One GUI thread, one focused streaming window. Time each transition on
// the same clock as the toolkit so Shift-clicks keep their event order.
#pragma once
#include <stdint.h>
#include <stddef.h>

static struct {
    uint64_t ns;
    uint32_t code;
} edges[256];
static size_t edge_head, edge_count;
static uint64_t edge_time_ns(void);
static void window_edge(uint32_t code, int down) {
    if (edge_count >= 256) { edge_count = 257; return; }
    size_t i = (edge_head + edge_count++) % 256;
    edges[i].ns = edge_time_ns();
    edges[i].code = code | (down ? 0u : 0x80000000u);
}

int32_t planck_gui_keys_read(uint64_t through, uint32_t *code) {
    if (edge_count > 256) { edge_count = 0; return -1; }
    if (!edge_count || edges[edge_head].ns > through) return 0;
    *code = edges[edge_head].code;
    edge_head = (edge_head + 1) % 256;
    --edge_count;
    return 1;
}
