// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Included in the pinned Linux window shell on the GUI thread.
int32_t planck_gui_present_now(uint64_t host, int32_t now) {
    BORROW_SHELL(s, host);
    return s && s->gpu && ui_gpu_present_now(s->gpu, now != 0);
}
