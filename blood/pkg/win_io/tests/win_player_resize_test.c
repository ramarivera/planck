/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Windows SDK test. Link user32 and d3d11. Exercise the real HWND messages,
 * GPU copy and video processor with an offscreen swap-chain substitute. */
#include <assert.h>
#include "../win_player_shim.c"

static ID3D11Device *device;
static ID3D11DeviceContext *context;
static ID3D11Texture2D *output;
static UINT presents, resizes;
static BOOL fail_resize;
static HWND window;

static ID3D11Texture2D *texture(UINT w, UINT h, UINT slices) {
    D3D11_TEXTURE2D_DESC d = {0};
    d.Width = w;
    d.Height = h;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.MipLevels = d.SampleDesc.Count = 1;
    d.ArraySize = slices;
    d.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D *t = NULL;
    assert(SUCCEEDED(ID3D11Device_CreateTexture2D(device, &d, NULL, &t)));
    return t;
}

static HRESULT WINAPI get_buffer(IDXGISwapChain *sc, UINT index, REFIID iid, void **out) {
    (void)sc;
    (void)iid;
    assert(!index && output);
    ID3D11Texture2D_AddRef(output);
    *out = output;
    return S_OK;
}

static HRESULT WINAPI resize(IDXGISwapChain *sc, UINT n, UINT w, UINT h,
                             DXGI_FORMAT format, UINT flags) {
    (void)sc;
    assert(!n && w && h && format == FMT_BGRA8 && !flags);
    ++resizes;
    if (fail_resize) return E_FAIL;
    ID3D11Texture2D_Release(output);
    output = texture(w, h, 1);
    return S_OK;
}

static HRESULT WINAPI count(IDXGISwapChain *sc, UINT *out) {
    (void)sc;
    *out = presents;
    return S_OK;
}

static HRESULT WINAPI present(IDXGISwapChain *sc, UINT sync, UINT flags) {
    (void)sc;
    assert(!sync && !flags);
    ++presents;
    /* A nested size notification must not recurse or present twice. */
    SendMessageW(window, WM_SIZE, SIZE_RESTORED, 0);
    return S_OK;
}

static ULONG WINAPI release_chain(IDXGISwapChain *sc) {
    (void)sc;
    ID3D11Texture2D_Release(output);
    output = NULL;
    return 0;
}

static void set_size(int w, int h) {
    assert(SetWindowPos(window, NULL, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
    assert(!IsWindowVisible(window));
}

/* Read only the test's own output. The player never maps a texture. */
static void check_picture(UINT w, UINT h, UINT bar_x, UINT bar_y, UINT channel) {
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(output, &d);
    assert(d.Width == w && d.Height == h);
    d.BindFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *staging = NULL;
    assert(SUCCEEDED(ID3D11Device_CreateTexture2D(device, &d, NULL, &staging)));
    ID3D11DeviceContext_CopyResource(context, (ID3D11Resource *)staging, (ID3D11Resource *)output);
    D3D11_MAPPED_SUBRESOURCE map;
    assert(SUCCEEDED(ID3D11DeviceContext_Map(context, (ID3D11Resource *)staging, 0,
                                            D3D11_MAP_READ, 0, &map)));
    const uint8_t *pixels = map.pData;
    const uint8_t *center = pixels + (h / 2) * map.RowPitch + (w / 2) * 4;
    const uint8_t *bar = pixels + bar_y * map.RowPitch + bar_x * 4;
    assert(center[channel] > 220 && center[2 - channel] < 30);
    assert(bar[0] < 15 && bar[1] < 15 && bar[2] < 15);
    ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)staging, 0);
    ID3D11Texture2D_Release(staging);
}

int main(void) {
    ensure_papi();
    window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP,
                             -32000, -32000, 320, 180, NULL, NULL, GetModuleHandleW(NULL), NULL);
    assert(window && !IsWindowVisible(window));
    assert(SUCCEEDED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &device, NULL, &context)));
    IDXGISwapChainVtbl methods = {0};
    methods.GetBuffer = get_buffer;
    methods.ResizeBuffers = resize;
    methods.Present = present;
    methods.GetLastPresentCount = count;
    methods.Release = release_chain;
    IDXGISwapChain chain = {&methods};
    win_player_ctx *p = calloc(1, sizeof(*p));
    p->hwnd = window;
    p->device = (com_obj *)device;
    p->context = (com_obj *)context;
    p->swapchain = (com_obj *)&chain;
    p->follows_window = TRUE;
    assert(follow_window(p));
    read_client_wh(window, &p->width, &p->height);
    output = texture(p->width, p->height, 1);
    ID3D11Texture2D *src = texture(320, 192, 2);
    static uint32_t pixels[320 * 192];
    for (size_t j = 0; j < 320 * 192; ++j) pixels[j] = 0xffff0000;
    ID3D11DeviceContext_UpdateSubresource(context, (ID3D11Resource *)src, 1, NULL, pixels, 320 * 4, 0);
    p->feedback.last_qpc = 123;
    assert(!planck_winio_player_present_tracked(p, (uintptr_t)src, 1, 320, 180, 0, 0,
                                                71, NULL, NULL, 0));
    assert(presents == 1 && p->feedback.len == 1 && p->feedback.pending[0].id == 71);
    for (size_t j = 0; j < 320 * 192; ++j) pixels[j] = 0xff0000ff;
    ID3D11DeviceContext_UpdateSubresource(context, (ID3D11Resource *)src, 1, NULL, pixels, 320 * 4, 0);
    set_size(400, 400);
    check_picture(400, 400, 200, 30, 2);
    assert(presents == 2 && resizes == 1 && !p->feedback.len && p->feedback.last_qpc == 123);
    SendMessageW(window, WM_EXITSIZEMOVE, 0, 0);
    SendMessageW(window, WM_SIZE, SIZE_MINIMIZED, 0);
    assert(presents == 2 && resizes == 1);
    SendMessageW(window, WM_SIZE, SIZE_RESTORED, 0);
    assert(presents == 3 && resizes == 1 && !p->feedback.len);
    check_picture(400, 400, 200, 30, 2);
    assert(!planck_winio_player_present_slice(p, (uintptr_t)src, 1, 320, 180, 0, 0, NULL, NULL, 0));
    ID3D11Texture2D_Release(src);
    fail_resize = TRUE;
    set_size(640, 180);
    assert(p->dirty && presents == 4 && p->width == 400 && p->height == 400);
    fail_resize = FALSE;
    SendMessageW(window, WM_EXITSIZEMOVE, 0, 0);
    check_picture(640, 180, 80, 90, 0);
    assert(presents == 5 && resizes == 3 && !p->feedback.len);
    assert(DestroyWindow(window));
    assert(!p->hooked && !p->hwnd);
    planck_winio_player_close(p);
    assert(!output);
    return 0;
}
