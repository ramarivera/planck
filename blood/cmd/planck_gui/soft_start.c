// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// A window needs a graphics device before it shows. A driver takes long to make one (AMD's 140 ms,
// NVIDIA's 200), and Windows' software renderer 20. So on Windows the first windows start on that
// one, and move to the graphics card once it is ready.
#include <stdint.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define PREFER_SOFTWARE L"BLOOD_UI_PREFER_WARP"

extern int32_t planck_gui_window_wake(uint64_t host);
// In toolkit_gpu_win.h and toolkit_shell_win.h, which only scripts/bundle-blood-windows.ps1 adds to
// the toolkit. Any other build links the ones here instead and starts on the graphics card.
extern int32_t planck_ui_warm_hardware(int32_t begin);
extern int32_t planck_ui_to_hardware(uint64_t host);
extern int32_t planck_ui_frame_waits(uint64_t host);
int32_t planck_gui_warm_missing(int32_t begin) { (void)begin; return 0; }
int32_t planck_gui_move_missing(uint64_t host) { (void)host; return 0; }
#pragma comment(linker, "/alternatename:planck_ui_warm_hardware=planck_gui_warm_missing")
#pragma comment(linker, "/alternatename:planck_ui_to_hardware=planck_gui_move_missing")
#pragma comment(linker, "/alternatename:planck_ui_frame_waits=planck_gui_move_missing")

// Only the windows' own thread looks at it.
static int32_t soft;
static HANDLE warmer;
static volatile LONG ready;

// Whether windows opened from now on start on the software renderer. With 0, no longer.
int32_t planck_gui_soft_start(int32_t on) {
    if (!on) return SetEnvironmentVariableW(PREFER_SOFTWARE, NULL) != 0;
    // Someone who set either wants it for good.
    if (GetEnvironmentVariableW(PREFER_SOFTWARE, NULL, 0) || GetEnvironmentVariableW(L"BLOOD_UI_FORCE_WARP", NULL, 0)) return 0;
    soft = planck_ui_warm_hardware(0) && SetEnvironmentVariableW(PREFER_SOFTWARE, L"1");
    return soft;
}

static DWORD WINAPI warm(void *host) {
    InterlockedExchange(&ready, planck_ui_warm_hardware(1) ? 1 : -1);
    planck_gui_window_wake((uint64_t)(uintptr_t)host);
    return 0;
}

// Readies the graphics card on a thread of its own, which wakes the window at the end.
int32_t planck_gui_warm_graphics(uint64_t host) {
    if (!warmer) warmer = CreateThread(NULL, 0, warm, (void *)(uintptr_t)host, 0, NULL);
    return warmer != NULL;
}

// 0 while it isn't, 1 once it is, -1 if there is none. With `wait` it doesn't return 0.
int32_t planck_gui_graphics_ready(int32_t wait) {
    if (!warmer) return -1;
    if (wait) WaitForSingleObject(warmer, INFINITE);
    return InterlockedCompareExchange(&ready, 0, 0);
}

// The launcher moves first, and only it is asked for its last frame.
int32_t planck_gui_to_hardware(uint64_t host) {
    soft = 0;
    return planck_ui_to_hardware(host);
}

// Whether another frame would hold up the window's thread until the last one shows. The software
// renderer's first takes 60 ms, as it compiles its shaders.
int32_t planck_gui_soft_drawing(uint64_t host) { return soft && planck_ui_frame_waits(host); }
#else
int32_t planck_gui_soft_start(int32_t on) { (void)on; return 0; }
int32_t planck_gui_warm_graphics(uint64_t host) { (void)host; return 0; }
int32_t planck_gui_graphics_ready(int32_t wait) { (void)wait; return -1; }
int32_t planck_gui_to_hardware(uint64_t host) { (void)host; return 0; }
#endif
