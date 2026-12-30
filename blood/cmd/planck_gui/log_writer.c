/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* The app's log on stderr. A terminal takes nothing while it is stopped or someone selects text in
 * it, and a pipe nothing while nobody reads, on Windows and elsewhere, and no system can say for
 * how long a write will wait. So a thread of its own writes, nobody ever waits for it, and it ends
 * with the program. What it has no room for is counted and left out. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static SRWLOCK lock = SRWLOCK_INIT;
static CONDITION_VARIABLE changed = CONDITION_VARIABLE_INIT;
static void take(void) { AcquireSRWLockExclusive(&lock); }
static void give(void) { ReleaseSRWLockExclusive(&lock); }
static void wake(void) { WakeAllConditionVariable(&changed); }
static void await(uint32_t ms) { SleepConditionVariableSRW(&changed, &lock, ms, 0); }
static uint64_t now_ms(void) { return GetTickCount64(); }
#else
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static void take(void) { pthread_mutex_lock(&lock); }
static void give(void) { pthread_mutex_unlock(&lock); }
static void wake(void) { pthread_cond_broadcast(&changed); }
static void await(uint32_t ms) {
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += ms / 1000;
    until.tv_nsec += (long)(ms % 1000) * 1000000;
    if (until.tv_nsec >= 1000000000) { until.tv_sec++; until.tv_nsec -= 1000000000; }
    pthread_cond_timedwait(&changed, &lock, &until);
}
static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}
#endif

enum { LINES = 64, WIDTH = 1024, NAP_MS = 60000 };

static struct {
    char text[LINES][WIDTH];
    size_t len[LINES];
    size_t head, count; /* The line at head stays until it is written. */
    uint64_t lost;
    int started;
} q;

static void write_all(const char *p, size_t n) {
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
    /* The installed app has no console. Its stderr is there only when it was redirected. */
    if (!h || h == INVALID_HANDLE_VALUE) return;
    DWORD mode, done;
    if (GetConsoleMode(h, &mode)) {
        WCHAR wide[WIDTH];
        int len = MultiByteToWideChar(CP_UTF8, 0, p, (int)n, wide, WIDTH);
        if (len > 0) WriteConsoleW(h, wide, (DWORD)len, &done, NULL);
        return;
    }
    while (n && WriteFile(h, p, (DWORD)n, &done, NULL) && done) { p += done; n -= done; }
#else
    while (n) {
        ssize_t done = write(STDERR_FILENO, p, n);
        if (done < 0 && errno == EINTR) continue;
        if (done <= 0) return;
        p += done;
        n -= (size_t)done;
    }
#endif
}

static void run(void) {
    static char line[WIDTH];
    take();
    for (;;) {
        while (!q.count) await(NAP_MS);
        size_t n = q.len[q.head];
        memcpy(line, q.text[q.head], n);
        give();
        write_all(line, n);
        take();
        q.head = (q.head + 1) % LINES;
        q.count--;
        uint64_t lost = q.lost;
        if (!q.count && lost) {
            q.lost = 0;
            int m = snprintf(line, sizeof line, "planck-client: %llu lines are missing here, as nothing took them\n", (unsigned long long)lost);
            memcpy(q.text[q.head], line, (size_t)m);
            q.len[q.head] = (size_t)m;
            q.count = 1;
        }
        wake();
    }
}

#ifdef _WIN32
static DWORD WINAPI writer(void *unused) { (void)unused; run(); return 0; }
static int start(void) {
    HANDLE t = CreateThread(NULL, 0, writer, NULL, 0, NULL);
    if (t) CloseHandle(t);
    return t != NULL;
}
#else
static void *writer(void *unused) {
    /* A pipe whose reader has gone is no reason to end the app. */
    sigset_t s;
    sigfillset(&s);
    pthread_sigmask(SIG_BLOCK, &s, NULL);
    run();
    return unused;
}
static int start(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, writer, NULL)) return 0;
    pthread_detach(t);
    return 1;
}
#endif

/* Takes one line without its line break, and never waits for it to be written. 0 when it was left out. */
int32_t planck_gui_log_line(const uint8_t *text, size_t n) {
    take();
    if (!q.started) q.started = start();
    int ok = q.started && q.count < LINES;
    if (ok) {
        size_t at = (q.head + q.count) % LINES;
        /* A cut line must not end within a character. */
        if (n > WIDTH - 1) for (n = WIDTH - 1; n && (text[n] & 0xC0) == 0x80; n--) {}
        memcpy(q.text[at], text, n);
        q.text[at][n] = '\n';
        q.len[at] = n + 1;
        q.count++;
        wake();
    } else {
        q.lost++;
    }
    give();
    return ok;
}

/* Gives the last lines up to wait_ms to get out before the program ends. 1 when all did. */
int32_t planck_gui_log_finish(uint32_t wait_ms) {
    uint64_t end = now_ms() + wait_ms, now;
    take();
    while (q.count && (now = now_ms()) < end) await((uint32_t)(end - now));
    int done = !q.count;
    give();
    return done;
}
