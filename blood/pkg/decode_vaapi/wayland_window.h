// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// What the window's owner lends the picture under it. scripts/build-blood-gui-linux.sh
// copies this next to the toolkit's shell, which fills it in (video_linux.h).
#ifndef PLANCK_WAYLAND_WINDOW_H
#define PLANCK_WAYLAND_WINDOW_H
#include <stdbool.h>
#include <stdint.h>

struct wl_display;
struct wl_surface;

typedef struct PlanckWaylandWindow {
    struct wl_display *display;
    struct wl_surface *surface;
    void *shell;
    // The content's size in surface units. False once the window is gone. Any thread may ask.
    bool (*size)(void *shell, int32_t *width, int32_t *height);
    // Lets what lies under the window show where the UI paints nothing. The window's thread
    // does it with its next frame, which also puts the picture's surfaces in their place.
    // False when the window cannot. Any thread may ask.
    bool (*see_through)(void *shell, bool on);
} PlanckWaylandWindow;
#endif
