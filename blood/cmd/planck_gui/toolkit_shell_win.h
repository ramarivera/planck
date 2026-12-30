// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// scripts/bundle-blood-windows.ps1 adds this to the end of the toolkit's win/shell_win.c.

bool planck_ui_gpu_to_hardware(UiGpu *g);
bool planck_ui_gpu_drawn(UiGpu *g);

// Moves a window to the graphics card. One on screen goes on showing its last frame until
// planck_ui_show_moved: the toolkit would show the new swap chain once its first frame is handed over,
// and the window is empty until the card has drawn that.
int32_t planck_ui_to_hardware(uint64_t host) {
    BORROW_SHELL(s, host);
    if (!s || !s->gpu || !planck_ui_gpu_to_hardware(s->gpu)) return 0;
    if (!s->hidden) s->uses_dcomp = false;
    return 1;
}

// Shows what the graphics card drew once the window's first frame there is done, or with `now` in any
// case. Returns whether there is nothing left to show.
int32_t planck_ui_show_moved(uint64_t host, int32_t now) {
    BORROW_SHELL(s, host);
    if (!s || !s->gpu || !s->dcomp_visual || s->uses_dcomp) return 1;
    if (!now && !planck_ui_gpu_drawn(s->gpu)) return 0;
    s->uses_dcomp = true;
    (void)sync_dcomp_swapchain(s);
    return 1;
}
