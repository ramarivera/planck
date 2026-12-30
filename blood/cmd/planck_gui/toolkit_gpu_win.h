// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// scripts/bundle-blood-windows.ps1 adds this to the end of the toolkit's win/d3d12_win.c.

// Makes the graphics card's device and shaders and keeps them for the windows to come. Any thread
// may call it. The lock is only held to hand them over, as every frame takes it. With `begin` 0 it
// only says that it is there.
int32_t planck_ui_warm_hardware(int32_t begin) {
    if (!begin) return 1;
    UiWinShared *s = shared_create_new(false, 0uLL);
    if (!s) return 0;
    bool hardware = !s->is_warp;
    AcquireSRWLockExclusive(&g_dev_lock);
    bool kept = hardware && !g_current[0];
    if (kept) {
        s->generation = g_next_gen[0]++;
        // The windows hold it from here on, and the last of them frees it.
        s->ref_count = 0u;
        g_current[0] = s;
    }
    ReleaseSRWLockExclusive(&g_dev_lock);
    if (!kept) shared_destroy(s);
    return hardware;
}

// Moves a window from the software renderer to the graphics card, as after a lost device. Its next
// frame draws there, and until then the last one stays on screen.
bool planck_ui_gpu_to_hardware(UiGpu *g) {
    if (!g->surf.prefer_warp) return true;
    UiWinShared *hw = shared_acquire(false), *old = g->shared;
    if (!hw) return false;
    release_gpu_objects(g, false);
    shared_release(old, true);
    g->surf.prefer_warp = false;
    g->shared = hw;
    g->dev_gen = hw->generation;
    ui_text_mark_all_dirty(g->text);
    if (create_gpu_objects(g)) return true;
    // As in ui_gpu_recover_device_removed: nothing half made stays, and a later frame tries again.
    release_gpu_objects(g, true);
    shared_release(hw, false);
    g->shared = NULL;
    g->device_lost = true;
    note_recover_failed(g);
    return false;
}

// Whether the graphics card is done with a frame for the window's swap chain.
bool planck_ui_gpu_drawn(UiGpu *g) {
    UINT frames = 0u;
    return g->swapchain && SUCCEEDED(IDXGISwapChain3_GetLastPresentCount(g->swapchain, &frames)) && frames > 0u
        && !ui_gpu_pending_fence(g, 0uLL);
}
