// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Windows test of toolkit_gpu_win.h with the locked UI toolkit, without a window. Build it with the
// toolkit's pkg/ui, pkg/ui/win and blood/cmd/planck_gui as include directories, together with the
// toolkit's win/text_win.c, and the libraries d3d12, dxgi, dwrite, ole32, dxguid, user32 and gdi32.
// Without a graphics card it says so and passes.
#undef NDEBUG
#include <assert.h>
#include "d3d12_win.c"

static bool fail;
static bool create_or_fail(UiGpu *g) {
    if (!fail) return create_gpu_objects(g);
    // Like the real one when Windows refuses the second heap: the first is there already.
    D3D12_DESCRIPTOR_HEAP_DESC d = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = SRV_HEAP_CAP,
                                    .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    assert(SUCCEEDED(ID3D12Device_CreateDescriptorHeap(g->shared->device, &d, &IID_ID3D12DescriptorHeap, (void **)&g->srv_heap)));
    return false;
}
#define create_gpu_objects create_or_fail
#include "toolkit_gpu_win.h"

static UiGpu *soft_window(void) {
    UiWinSurface surf = {.kind = UI_WIN_SURFACE_HEADLESS, .prefer_warp = true};
    UiGpu *g = ui_gpu_create(&surf, 320u, 200u, 1.0f);
    assert(g && g->shared->is_warp);
    return g;
}
static uint64_t draw(UiGpu *g) {
    return ui_gpu_render(g, NULL, 0u, NULL, 0u, NULL, 0u, NULL, 0u, NULL, 0u, NULL, 0u, NULL, 0u, 0.0f, 0u);
}

int main(void) {
    UiGpu *a = soft_window(), *b = soft_window();
    (void)draw(a);
    if (!planck_ui_warm_hardware(1)) {
        puts("ok, without a graphics card");
        return 0;
    }
    // Only windows hold the device, however many there are.
    assert(g_current[0] && !g_current[0]->is_warp && g_current[0]->ref_count == 0u);
    assert(planck_ui_gpu_to_hardware(a) && planck_ui_gpu_to_hardware(b));
    assert(a->shared == g_current[0] && b->shared == a->shared && a->shared->ref_count == 2u && !g_current[1]);
    (void)draw(a);
    assert(!a->device_lost);
    ui_gpu_destroy(a);
    ui_gpu_destroy(b);
    assert(!g_current[0]);

    // A move that fails leaves nothing half made. Resizing before the next frame does no harm.
    a = soft_window();
    assert(planck_ui_warm_hardware(1));
    fail = true;
    assert(!planck_ui_gpu_to_hardware(a));
    assert(!a->shared && !a->srv_heap && !a->rtv_heap && a->device_lost && !g_current[0]);
    assert(!ui_gpu_resize(a, 400u, 300u, 1.0f));
    // A later frame gets the graphics card after all.
    fail = false;
    Sleep(RECOVER_BACKOFF_MIN_US / 1000u + 20u);
    (void)draw(a);
    assert(a->shared && !a->shared->is_warp && a->shared->ref_count == 1u && !a->device_lost && a->rtv_heap);
    ui_gpu_destroy(a);
    assert(!g_current[0]);
    puts("ok");
    return 0;
}
