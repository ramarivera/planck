/*
 * Tells when a screen left the Wayland desktop. Hyprland's portal says nothing
 * then: the share stays open and never brings another picture, which looks like a
 * still screen. This reads the compositor's list of outputs and nothing else, so it
 * speaks the few messages of the protocol that takes instead of linking a library.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

enum { REGISTRY = 2, MAX_OUTPUTS = 32 };
/* A desktop redraws what is left of it well within this. */
#define SILENT_NS 1000000000ULL

typedef struct {
    int fd;
    uint32_t names[MAX_OUTPUTS];
    size_t count;
    /* When a screen left without a picture since, 0 for never. */
    uint64_t gone_ns;
    uint8_t buf[8192];
    size_t len;
} outputs_t;

static uint64_t outputs_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ULL + (uint64_t)t.tv_nsec;
}

/* NULL outside a Wayland session. */
uint8_t *planck_portal_outputs_open(void) {
    const char *name = getenv("WAYLAND_DISPLAY");
    const char *dir = getenv("XDG_RUNTIME_DIR");
    if (!name || !*name || (name[0] != '/' && (!dir || !*dir))) return NULL;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    int n = name[0] == '/' ? snprintf(a.sun_path, sizeof(a.sun_path), "%s", name)
                           : snprintf(a.sun_path, sizeof(a.sun_path), "%s/%s", dir, name);
    if (n < 0 || (size_t)n >= sizeof(a.sun_path)) return NULL;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return NULL;
    /* wl_display.get_registry: object 1, 12 bytes, opcode 1. */
    const uint32_t hello[3] = { 1u, 12u << 16 | 1u, REGISTRY };
    outputs_t *o = calloc(1, sizeof(*o));
    if (!o || connect(fd, (const struct sockaddr *)&a, sizeof(a)) != 0
        || send(fd, hello, sizeof(hello), MSG_NOSIGNAL) != (ssize_t)sizeof(hello)) {
        close(fd);
        free(o);
        return NULL;
    }
    o->fd = fd;
    return (uint8_t *)o;
}

static void output_message(outputs_t *o, const uint8_t *body, size_t len, uint32_t opcode) {
    uint32_t name, text;
    if (len < 4u) return;
    memcpy(&name, body, 4);
    if (opcode == 0u && len >= 8u) {
        memcpy(&text, body + 4, 4);
        bool output = text == sizeof("wl_output") && len >= 8u + text && !memcmp(body + 8, "wl_output", text);
        if (output && o->count < MAX_OUTPUTS) o->names[o->count++] = name;
        return;
    }
    for (size_t i = 0; opcode == 1u && i < o->count; i++) {
        if (o->names[i] != name) continue;
        o->names[i] = o->names[--o->count];
        o->gone_ns = outputs_now();
        return;
    }
}

/* Whether a screen left and no picture came for a second. Never waits. */
int32_t planck_portal_outputs_lost(uint8_t *raw) {
    outputs_t *o = (outputs_t *)raw;
    if (!o) return 0;
    while (o->fd >= 0) {
        ssize_t n = recv(o->fd, o->buf + o->len, sizeof(o->buf) - o->len, MSG_DONTWAIT);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        size_t at = 0;
        if (n > 0) o->len += (size_t)n;
        bool bad = n <= 0;
        while (!bad && o->len - at >= 8u) {
            uint32_t head[2];
            memcpy(head, o->buf + at, 8);
            size_t size = head[1] >> 16;
            bad = size < 8u || size > sizeof(o->buf);
            if (bad || size > o->len - at) break;
            if (head[0] == REGISTRY) output_message(o, o->buf + at + 8, size - 8u, head[1] & 0xffffu);
            at += size;
        }
        if (bad) {
            /* The compositor is gone or refuses this. The stream itself will tell. */
            close(o->fd);
            o->fd = -1;
            break;
        }
        memmove(o->buf, o->buf + at, o->len - at);
        o->len -= at;
    }
    return o->gone_ns != 0u && outputs_now() - o->gone_ns >= SILENT_NS;
}

/* A picture came, so the shared screen is not the one that left. */
void planck_portal_outputs_alive(uint8_t *raw) {
    if (raw) ((outputs_t *)raw)->gone_ns = 0u;
}

void planck_portal_outputs_close(uint8_t *raw) {
    outputs_t *o = (outputs_t *)raw;
    if (!o) return;
    if (o->fd >= 0) close(o->fd);
    free(o);
}
