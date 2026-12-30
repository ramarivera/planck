// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// The watcher for screens that leave, against a stand-in compositor on a private socket. From the
// repository root: cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined
//   -o "$OUT" blood/tests/wayland_outputs_linux_test.c && XDG_RUNTIME_DIR=$(mktemp -d) "$OUT"
#include "../pkg/capture_linux/wayland_outputs_shim.c"
#include <assert.h>
#include <sys/stat.h>

static int peer;

static void event(uint32_t opcode, uint32_t name, const char *interface, size_t cut) {
    uint8_t m[128] = { 0 };
    uint32_t size = 12u, text = interface ? (uint32_t)strlen(interface) + 1u : 0u;
    if (interface) {
        memcpy(m + 12, &text, 4);
        memcpy(m + 16, interface, text);
        size = 16u + (text + 3u) / 4u * 4u + 4u;
    }
    uint32_t head[3] = { REGISTRY, size << 16 | opcode, name };
    memcpy(m, head, 12);
    // A message can arrive in two reads.
    assert(send(peer, m, cut ? cut : size, 0) == (ssize_t)(cut ? cut : size));
    if (cut) {
        assert(!planck_portal_outputs_lost(NULL));
        nanosleep(&(struct timespec){ 0, 1000000 }, NULL);
        assert(send(peer, m + cut, size - cut, 0) == (ssize_t)(size - cut));
    }
}

int main(void) {
    char path[108];
    unsetenv("WAYLAND_DISPLAY");
    assert(!planck_portal_outputs_open());
    snprintf(path, sizeof(path), "%s/planck-outputs-test", getenv("XDG_RUNTIME_DIR"));
    setenv("WAYLAND_DISPLAY", "planck-outputs-test", 1);
    assert(!planck_portal_outputs_open());
    int l = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    memcpy(a.sun_path, path, strlen(path) + 1);
    unlink(path);
    assert(!bind(l, (struct sockaddr *)&a, sizeof(a)) && !listen(l, 1));
    uint8_t *o = planck_portal_outputs_open();
    assert(o && (peer = accept(l, NULL, NULL)) >= 0);
    uint32_t hello[3];
    assert(recv(peer, hello, sizeof(hello), MSG_WAITALL) == 12 && hello[0] == 1u && hello[1] == (12u << 16 | 1u));
    outputs_t *s = (outputs_t *)o;

    event(0u, 7u, "wl_compositor", 0);
    event(0u, 8u, "wl_output", 0);
    event(0u, 9u, "wl_output", 0);
    assert(!planck_portal_outputs_lost(o) && s->count == 2);
    // Something else left.
    event(1u, 7u, NULL, 0);
    assert(!planck_portal_outputs_lost(o) && s->gone_ns == 0);
    // A screen left, but pictures go on: another one is shared.
    event(1u, 8u, NULL, 5);
    assert(!planck_portal_outputs_lost(o) && s->gone_ns != 0 && s->count == 1);
    planck_portal_outputs_alive(o);
    s->gone_ns = s->gone_ns ? s->gone_ns - SILENT_NS : 0;
    assert(!planck_portal_outputs_lost(o));
    // The shared one left: nothing comes for a second.
    event(1u, 9u, NULL, 0);
    assert(!planck_portal_outputs_lost(o) && s->gone_ns != 0);
    s->gone_ns -= SILENT_NS;
    assert(planck_portal_outputs_lost(o));
    planck_portal_outputs_alive(o);
    // Nonsense or a compositor that goes away ends the watch, not the capture.
    uint32_t bad[2] = { REGISTRY, 4u << 16 };
    assert(send(peer, bad, sizeof(bad), 0) == 8);
    assert(!planck_portal_outputs_lost(o) && s->fd == -1 && !planck_portal_outputs_lost(o));
    planck_portal_outputs_close(o);
    close(peer);
    close(l);
    unlink(path);
    puts("wayland outputs: ok");
}
