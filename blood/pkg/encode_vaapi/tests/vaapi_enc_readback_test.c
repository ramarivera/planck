// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Standalone C11 test. No VA headers or device required.
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef int VAStatus;
enum { VA_STATUS_SUCCESS = 0 };
typedef struct {
    unsigned size;
    void *buf, *next;
} VACodedBufferSegment;
typedef struct {
    int dpy, coded_buf;
    uint8_t *coded_copy;
    size_t coded_copy_cap, coded_copy_len;
} VaEncState;

static VACodedBufferSegment *head;
static int maps, unmaps, map_error, unmap_error, oom;

static int vaMapBuffer(int dpy, int id, void **out) {
    assert(dpy == 1 && id == 2);
    ++maps;
    *out = head;
    return map_error;
}

static int vaUnmapBuffer(int dpy, int id) {
    assert(dpy == 1 && id == 2);
    ++unmaps;
    return unmap_error;
}

static void set_err(uint8_t *buf, size_t cap, const char *msg) {
    (void)buf;
    (void)cap;
    assert(msg);
}

#define set_va_err(b, c, m, v) set_err(b, c, m)
#define realloc(p, n) (oom ? NULL : realloc(p, n))
#include "../vaapi_enc_readback.h"
#undef realloc

int main(void) {
    VaEncState st = { .dpy = 1, .coded_buf = 2 };
    VACodedBufferSegment tail = { 2, "cd", NULL };
    VACodedBufferSegment empty = { 0, "x", &tail };
    VACodedBufferSegment skip = { 9, NULL, &empty };
    VACodedBufferSegment first = { 2, "ab", &skip };
    head = &first;
    uint8_t out[5] = "----";
    size_t n = 99;

    oom = 1;
    assert(read_coded(&st, out, 4, &n, NULL, 0) == 0);
    assert(n == 4 && !memcmp(out, "abcd", 5) && !st.coded_copy);
    memset(out, '-', 5);
    assert(read_coded(&st, out, 3, &n, NULL, 0) == -1);
    assert(!n && maps == 2 && unmaps == 2 && !st.coded_copy);
    oom = 0;
    assert(read_coded(&st, out, 3, &n, NULL, 0) == 0);
    assert(n == 4 && st.coded_copy_len == n && !memcmp(out, "-----", 5));
    assert(!memcmp(st.coded_copy, "abcd", 4));

    first.buf = "12";
    assert(read_coded(&st, out, 5, &n, NULL, 0) == 0);
    assert(n == 4 && !memcmp(out, "12cd-", 5) && !st.coded_copy_len);
    assert(!memcmp(st.coded_copy, "abcd", 4));
    unmap_error = 1;
    assert(read_coded(&st, NULL, 0, &n, NULL, 0) == -1);
    assert(!n && !st.coded_copy_len && maps == 5 && unmaps == 5);
    unmap_error = 0;
    head = NULL;
    assert(read_coded(&st, NULL, 0, &n, NULL, 0) == 0 && !n);
    map_error = 1;
    assert(read_coded(&st, out, 4, &n, NULL, 0) == -1);
    assert(maps == 7 && unmaps == 6);
    free(st.coded_copy);
    return 0;
}
