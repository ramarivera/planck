// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// scripts/bundle-blood-windows.ps1 adds this to the end of the toolkit's win/shell_win.c.

bool planck_ui_gpu_to_hardware(UiGpu *g);

int32_t planck_ui_to_hardware(uint64_t host) {
    BORROW_SHELL(s, host);
    return s && s->gpu && planck_ui_gpu_to_hardware(s->gpu);
}

// Whether the display has yet to show the window's last frame. Handing over another one waits for it.
int32_t planck_ui_frame_waits(uint64_t host) {
    BORROW_SHELL(s, host);
    HANDLE shown = s && s->gpu ? (HANDLE)ui_gpu_frame_latency_handle(s->gpu) : NULL;
    if (!shown) return 0;
    if (WaitForSingleObject(shown, 0) != WAIT_OBJECT_0) return 1;
    ui_gpu_note_frame_latency_ready(s->gpu);
    return 0;
}
