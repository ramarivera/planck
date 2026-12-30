/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* cc -Wall -Wextra -fsanitize=address,undefined -o log_room_test log_room_test.c -lutil && ./log_room_test */
#include "../cmd/planck_gui/log_room.c"
#include <assert.h>
#include <fcntl.h>
#include <pty.h>
#include <signal.h>
#include <stdio.h>
#include <termios.h>
#include <unistd.h>

int main(void) {
    static char block[4096];
    signal(SIGPIPE, SIG_IGN);
    int ends[2], blocks = 0;
    assert(pipe(ends) == 0);
    while (blocks < 1024 && planck_gui_log_room(ends[1], 0)) {
        assert(write(ends[1], block, sizeof block) == sizeof block);
        blocks++;
    }
    assert(blocks > 0 && blocks < 1024 && !planck_gui_log_room(ends[1], 5));
    assert(read(ends[0], block, sizeof block) == sizeof block && planck_gui_log_room(ends[1], 0));
    /* Nobody will read again. A write fails then, but doesn't wait. */
    close(ends[0]);
    assert(planck_gui_log_room(ends[1], 0) && write(ends[1], block, 1) == -1);
    close(ends[1]);

    /* A terminal that was stopped, as with Ctrl+S or by selecting text. */
    int host, term;
    assert(openpty(&host, &term, NULL, NULL, NULL) == 0);
    assert(planck_gui_log_room(term, 0));
    assert(tcflow(term, TCOOFF) == 0 && !planck_gui_log_room(term, 5));
    assert(tcflow(term, TCOON) == 0 && planck_gui_log_room(term, 0));
    close(term);
    close(host);

    int file = open("/dev/null", O_WRONLY);
    assert(planck_gui_log_room(file, 0));
    close(file);
    puts("log_room_test: ok");
}
