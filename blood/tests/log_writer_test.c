/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* cc -Wall -Wextra -fsanitize=thread -o log_writer_test log_writer_test.c -lutil && ./log_writer_test
 * clang -Wall -Wextra -o log_writer_test.exe log_writer_test.c
 * With an argument it ends while nobody reads its log, and must not hang. */
#ifndef _WIN32
#define _DEFAULT_SOURCE
#endif
#include "../cmd/planck_gui/log_writer.c"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); fflush(stdout); _Exit(1); } } while (0)

#ifdef _WIN32
#include <io.h>
typedef HANDLE End;
static void new_pipe(End *r, End *w) { CHECK(CreatePipe(r, w, NULL, 4096)); }
static void as_stderr(End w) { SetStdHandle(STD_ERROR_HANDLE, w); }
static size_t get(End r, char *p, size_t n) { DWORD d = 0; return ReadFile(r, p, (DWORD)n, &d, NULL) ? d : 0; }
static void shut(End e) { CloseHandle(e); }
static FILE *opened(const char *name, const char *mode) { FILE *f = NULL; return fopen_s(&f, name, mode) ? NULL : f; }
#else
#include <pty.h>
#include <termios.h>
typedef int End;
static void new_pipe(End *r, End *w) { int p[2]; CHECK(pipe(p) == 0); *r = p[0]; *w = p[1]; }
static void as_stderr(End w) { CHECK(dup2(w, 2) == 2); }
static size_t get(End r, char *p, size_t n) { ssize_t d = read(r, p, n); return d > 0 ? (size_t)d : 0; }
static void shut(End e) { close(e); }
static FILE *opened(const char *name, const char *mode) { return fopen(name, mode); }
#endif

/* The next whole line, without its break. */
static size_t next_line(End r, char *line) {
    size_t n = 0;
    while (get(r, line + n, 1) == 1 && line[n] != '\n') CHECK(++n < WIDTH);
    line[n] = 0;
    return n;
}

static int put(const char *s) { return planck_gui_log_line((const uint8_t *)s, strlen(s)); }

int main(int argc, char **argv) {
    (void)argv;
    static char big[5000], line[WIDTH + 1], want[64];
    End r, w;
    new_pipe(&r, &w);
    as_stderr(w);

    /* Nobody reads. Handing over lines stays quick, and the end waits no longer than it was told. */
    memset(big, 'x', 900);
    int sent = 3000, taken = 0;
    uint64_t start = now_ms();
    for (int i = 0; i < sent; i++) {
        snprintf(want, sizeof want, "%06d", i);
        memcpy(big, want, 6);
        taken += planck_gui_log_line((const uint8_t *)big, 900);
    }
    CHECK(now_ms() - start < 500);
    CHECK(taken >= LINES && taken < sent);
    start = now_ms();
    CHECK(!planck_gui_log_finish(150));
    CHECK(now_ms() - start >= 140 && now_ms() - start < 1000);
    if (argc > 1) return 0;

    /* Someone reads again: what was taken comes whole and in order, then how many are missing. */
    int last = -1;
    for (int i = 0; i < taken; i++) {
        CHECK(next_line(r, line) == 900);
        CHECK(atoi(line) > last && line[899] == 'x');
        last = atoi(line);
    }
    snprintf(want, sizeof want, "planck-client: %d lines are missing", sent - taken);
    CHECK(next_line(r, line) > 0 && !strncmp(line, want, strlen(want)));
    CHECK(planck_gui_log_finish(1000));

    /* A line longer than its place is cut, between two characters. */
    for (size_t i = 0; i < sizeof big; i += 2) memcpy(big + i, "\xC3\xA9", 2);
    CHECK(planck_gui_log_line((const uint8_t *)big, sizeof big));
    CHECK(next_line(r, line) == WIDTH - 2 && !memcmp(line + WIDTH - 4, "\xC3\xA9", 2));
    CHECK(put("") && next_line(r, line) == 0);

#ifndef _WIN32
    /* A terminal stopped with Ctrl+S or by selecting text, and one that goes on. */
    End host, term;
    CHECK(openpty(&host, &term, NULL, NULL, NULL) == 0);
    CHECK(planck_gui_log_finish(1000));
    as_stderr(term);
    CHECK(tcflow(term, TCOOFF) == 0 && put("stopped") && !planck_gui_log_finish(100));
    CHECK(tcflow(term, TCOON) == 0 && planck_gui_log_finish(1000));
    CHECK(get(host, line, WIDTH) >= 8 && !strncmp(line, "stopped", 7));
    as_stderr(w);
#else
    /* A console, in a buffer of its own that is never shown. It takes characters, not bytes. */
    HANDLE console = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE, 0, NULL, CONSOLE_TEXTMODE_BUFFER, NULL);
    if (console != INVALID_HANDLE_VALUE) {
        WCHAR seen[4] = {0};
        DWORD got = 0;
        COORD top = {0, 0};
        CHECK(planck_gui_log_finish(1000));
        as_stderr(console);
        CHECK(put("caf\xC3\xA9") && planck_gui_log_finish(1000));
        CHECK(ReadConsoleOutputCharacterW(console, seen, 4, top, &got) && got == 4 && !memcmp(seen, L"caf\u00E9", sizeof seen));
        as_stderr(w);
        CloseHandle(console);
        puts("console: ok");
    } else printf("console: none here, error %lu\n", GetLastError());
#endif
    /* Its reader has gone. Lines are lost, the program goes on. */
    CHECK(planck_gui_log_finish(1000));
    shut(r);
    CHECK(put("nobody") && put("there") && planck_gui_log_finish(1000));

    FILE *f = opened("log_writer_test.txt", "wb");
    CHECK(f);
#ifdef _WIN32
    as_stderr((HANDLE)_get_osfhandle(_fileno(f)));
#else
    as_stderr(fileno(f));
#endif
    CHECK(put("caf\xC3\xA9") && planck_gui_log_finish(1000));
    fclose(f);
    CHECK((f = opened("log_writer_test.txt", "rb")) && fread(line, 1, WIDTH, f) == 6 && !memcmp(line, "caf\xC3\xA9\n", 6));
    fclose(f);
    remove("log_writer_test.txt");
    puts("log_writer_test: ok");
    return 0;
}
