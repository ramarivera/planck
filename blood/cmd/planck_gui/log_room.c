/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
#include <stdint.h>
#ifndef _WIN32
#include <poll.h>
#endif

/* Whether the terminal, pipe or file behind fd takes a line within wait_ms. A terminal takes none
 * while someone selects text or has stopped it, and a pipe none while nobody reads. */
int32_t planck_gui_log_room(int32_t fd, int32_t wait_ms) {
#ifdef _WIN32
    /* The app has no console there. */
    (void)fd;
    (void)wait_ms;
    return 1;
#else
    struct pollfd p = {.fd = fd, .events = POLLOUT};
    return poll(&p, 1, wait_ms) != 0;
#endif
}
