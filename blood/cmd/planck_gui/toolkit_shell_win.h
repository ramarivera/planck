// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// scripts/bundle-blood-windows.ps1 adds this to the end of the toolkit's win/shell_win.c.

bool planck_ui_gpu_to_hardware(UiGpu *g);

int32_t planck_ui_to_hardware(uint64_t host) {
    BORROW_SHELL(s, host);
    return s && s->gpu && planck_ui_gpu_to_hardware(s->gpu);
}
