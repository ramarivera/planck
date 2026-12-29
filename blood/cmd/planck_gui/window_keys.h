// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Physical keys, and the mouse buttons the toolkit doesn't report. One GUI
// thread, one streaming window. Time each transition on the same clock as the
// toolkit so Shift-clicks keep their event order.
#pragma once
#include <stdint.h>
#include <stddef.h>

#define EDGE_UP 0x80000000u
#define EDGE_BUTTON 0x40000000u
// The low bits are a HID usage the system-key hook took, not a native key.
#define EDGE_SYSTEM 0x20000000u
// With EDGE_SYSTEM, the low bits number a hosting shortcut instead.
#define EDGE_HOTKEY 0x10000000u

// The system-key hook adds edges from a thread of its own.
#ifndef EDGE_LOCK
#define EDGE_LOCK() ((void)0)
#define EDGE_UNLOCK() ((void)0)
#endif

// Buttons are numbered as planck.input.Button. Button 0 is the pointer moving
// with one of them held, for a toolkit that only reports left drags. a and b
// are the pointer's place in the toolkit's unit, sixteenths of a point.
static struct {
    uint64_t ns;
    uint32_t code;
    int32_t a, b;
} edge_queue[256];
static size_t edge_head, edge_count;
// What planck_gui_keys_enable asked for: 0 is nothing, 1 keys and buttons, and
// 2 buttons alone, for the click that brings the window to the front.
static int32_t edge_mode;
static uint64_t edge_time_ns(void);

static void push_edge(uint32_t code, int32_t a, int32_t b) {
    if (edge_count >= 256) { edge_count = 257; return; }
    size_t i = (edge_head + edge_count++) % 256;
    edge_queue[i].ns = edge_time_ns();
    edge_queue[i].code = code;
    edge_queue[i].a = a;
    edge_queue[i].b = b;
}

static inline void window_edge(uint32_t code, int down) {
    EDGE_LOCK();
    push_edge(code | (down ? 0u : EDGE_UP), 0, 0);
    EDGE_UNLOCK();
}

static inline void drop_edges(void) {
    EDGE_LOCK();
    edge_count = 0;
    EDGE_UNLOCK();
}

static inline void button_edge(uint32_t button, int down, int32_t a, int32_t b) {
    EDGE_LOCK();
    size_t last = (edge_head + edge_count + 255) % 256;
    // Fold a drag only once the GUI has fallen far behind. The new place counts
    // from now, or it would overtake a scroll the toolkit queued in between.
    if (!button && edge_count >= 128 && edge_count <= 256 && edge_queue[last].code == EDGE_BUTTON) {
        edge_queue[last].ns = edge_time_ns();
        edge_queue[last].a = a;
        edge_queue[last].b = b;
    } else {
        push_edge(EDGE_BUTTON | button | (down ? 0u : EDGE_UP), a, b);
    }
    EDGE_UNLOCK();
}

int32_t planck_gui_keys_read(uint64_t through, uint32_t *code, int32_t *a, int32_t *b) {
    int32_t read = 0;
    EDGE_LOCK();
    if (edge_count > 256) {
        edge_count = 0;
        read = -1;
    } else if (edge_count && edge_queue[edge_head].ns <= through) {
        *code = edge_queue[edge_head].code;
        *a = edge_queue[edge_head].a;
        *b = edge_queue[edge_head].b;
        edge_head = (edge_head + 1) % 256;
        --edge_count;
        read = 1;
    }
    EDGE_UNLOCK();
    return read;
}
