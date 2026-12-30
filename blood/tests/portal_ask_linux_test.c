// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// The background screen-share request against a stand-in portal. No dialog and no D-Bus. From the
// repository root: cc -std=c11 -Wall -Wextra -Werror -fsanitize=thread -pthread
//   -o "$OUT" blood/tests/portal_ask_linux_test.c && "$OUT"
#include "../pkg/capture_linux/portal_ask_shim.c"
#include <assert.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>

static atomic_int asked, closed, answering, grant = 1, tokens = 1;
static uint8_t share;

static void nap(long ms) { nanosleep(&(struct timespec){ ms / 1000, ms % 1000 * 1000000L }, NULL); }

// A dialog that stays open until the test answers it.
uint8_t *planck_portal_screencast_start(
    const uint8_t *tok, size_t tok_len, uint32_t timeout_ms, uint32_t *node, int32_t *fd, int32_t *geom, size_t geom_len,
    uint8_t *new_tok, size_t cap, size_t *new_len, uint8_t *err, size_t err_cap
) {
    assert(atomic_load(&tokens) ? tok_len == 3 && !memcmp(tok, "old", 3) : tok_len == 0);
    assert(timeout_ms == 9u && geom_len == 4u && cap >= 3u);
    atomic_fetch_add(&asked, 1);
    while (!atomic_load(&answering)) nap(1);
    if (!atomic_load(&grant)) {
        snprintf((char *)err, err_cap, "the user declined");
        return NULL;
    }
    *node = 42u;
    *fd = open("/dev/null", O_RDONLY);
    geom[2] = 1920;
    memcpy(new_tok, "new", 3);
    *new_len = 3u;
    return &share;
}
void planck_portal_screencast_close(uint8_t *raw) { assert(raw == &share); atomic_fetch_add(&closed, 1); }

static int32_t ask(void) { return planck_portal_ask((const uint8_t *)"old", 3u, 9u); }
static void settle(void) { while (ask()) nap(1); }

int main(void) {
    uint32_t node; int32_t fd, was, geom[4]; uint8_t tok[512], err[64]; size_t len;
#define ANSWER() planck_portal_answer(&was, &node, &fd, geom, 4u, tok, sizeof(tok), &len, err, sizeof(err))
    // Nothing was asked: the caller asks by itself.
    assert(!ANSWER() && was == 0 && atomic_load(&asked) == 0);
    // Asking returns at once and asks once, however often the stream looks.
    for (int i = 0; i < 50; i++) { assert(ask() == 1); nap(1); }
    assert(atomic_load(&asked) == 1);
    atomic_store(&answering, 1);
    settle();
    assert(ANSWER() == &share && was == 1 && node == 42u && geom[2] == 1920 && len == 3u && !memcmp(tok, "new", 3));
    assert(fcntl(fd, F_GETFD) >= 0 && close(fd) == 0 && atomic_load(&closed) == 0);
    // A refusal is an answer too, and is told once.
    atomic_store(&grant, 0);
    settle();
    assert(!ANSWER() && was == 1 && !strcmp((char *)err, "the user declined"));
    assert(!ANSWER() && was == 0);
    // The stream ends while the dialog is open: the share granted later is given back.
    atomic_store(&grant, 1);
    atomic_store(&answering, 0);
    assert(ask() == 1);
    planck_portal_drop();
    atomic_store(&answering, 1);
    while (atomic_load(&closed) < 1) nap(1);
    assert(!ANSWER() && was == 0);
    // And one that was granted but never taken.
    settle();
    planck_portal_drop();
    assert(atomic_load(&closed) == 2 && !ANSWER() && was == 0);
    // A new stream takes over the dialog the last one left open.
    atomic_store(&answering, 0);
    int before = atomic_load(&asked);
    assert(ask() == 1);
    planck_portal_drop();
    assert(ask() == 1);
    atomic_store(&answering, 1);
    assert(ANSWER() == &share && was == 1 && close(fd) == 0);
    assert(atomic_load(&asked) == before + 1 && atomic_load(&closed) == 2);
    // After the desktop ended a share the user is asked once, without the old choice.
    planck_portal_ask_anew();
    atomic_store(&tokens, 0);
    settle();
    assert(ANSWER() == &share && close(fd) == 0);
    atomic_store(&tokens, 1);
    settle();
    assert(ANSWER() == &share && close(fd) == 0);
    puts("portal ask: ok");
}
