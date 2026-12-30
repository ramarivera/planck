/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Windows SDK test. Link user32 and d3d11. Exercise a real HWND, GPU copy and
 * video processor with an offscreen swap-chain substitute. The player lives on
 * a thread of its own, as a stream does, while the window's thread waits here
 * and handles no message, as while the user holds the window. Run it in a signed-in
 * session: one without a desktop, as over SSH, makes no swap chain on any thread. */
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

/* Runs one step on the player's thread, which must never need this one. */
static HANDLE go, done;
static void (*step)(void);
static DWORD WINAPI player_thread(LPVOID unused) {
    (void)unused;
    while (WaitForSingleObject(go, INFINITE) == WAIT_OBJECT_0 && step) {
        step();
        SetEvent(done);
    }
    return 0;
}
static void on_player_thread(void (*what)(void)) {
    step = what;
    SetEvent(go);
    assert(WaitForSingleObject(done, 10000) == WAIT_OBJECT_0);
}

static win_player_ctx *p;
static ID3D11Texture2D *src;
static uint32_t pixels[320 * 192];
static int32_t rc;
static void paint(uint32_t colour) {
    for (size_t j = 0; j < 320 * 192; ++j) pixels[j] = colour;
    ID3D11DeviceContext_UpdateSubresource(context, (ID3D11Resource *)src, 1, NULL, pixels, 320 * 4, 0);
}
/* Stands in for a decoder's sample: while it is held, the decoder leaves the slice alone. */
static LONG holders = 1;
static HRESULT WINAPI sample_query(IUnknown *u, REFIID iid, void **out) { (void)u; (void)iid; *out = NULL; return E_NOINTERFACE; }
static ULONG WINAPI sample_hold(IUnknown *u) { (void)u; return (ULONG)InterlockedIncrement(&holders); }
static ULONG WINAPI sample_release(IUnknown *u) { (void)u; return (ULONG)InterlockedDecrement(&holders); }
static IUnknownVtbl sample_methods = {sample_query, sample_hold, sample_release};
static IUnknown sample = {&sample_methods};
static void show_sample(void) {
    paint(0xffff0000);
    rc = planck_winio_player_present_slice(p, (uintptr_t)src, 1, (uintptr_t)&sample, 320, 180, 0, 0, NULL, NULL, 0);
}
static void show_tracked(void) {
    paint(0xffff0000);
    rc = planck_winio_player_present_tracked(p, (uintptr_t)src, 1, 0, 320, 180, 0, 0, 71, NULL, NULL, 0);
    paint(0xff0000ff);
}
static void show(void) { rc = planck_winio_player_present_slice(p, (uintptr_t)src, 1, 0, 320, 180, 0, 0, NULL, NULL, 0); }
static void follow(void) { rc = planck_winio_player_resize(p, 0, 0, NULL, NULL, 0); }
/* The real thing: a composition layer on another thread's window. */
static void open_and_close(void) {
    planck_winio_player_info_t info;
    void *real = planck_winio_player_open_video((uintptr_t)window, (uintptr_t)device, &info);
    assert(real && info.width == 320 && info.height == 180);
    planck_winio_player_close(real);
    assert(!planck_winio_player_open_video((uintptr_t)GetDesktopWindow(), (uintptr_t)device, &info));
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
    go = CreateEventW(NULL, FALSE, FALSE, NULL);
    done = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE thread = CreateThread(NULL, 0, player_thread, NULL, 0, NULL);
    assert(go && done && thread);
    on_player_thread(open_and_close);

    p = calloc(1, sizeof(*p));
    p->hwnd = window;
    p->device = (com_obj *)device;
    p->context = (com_obj *)context;
    p->swapchain = (com_obj *)&chain;
    p->follows_window = TRUE;
    read_client_wh(window, &p->width, &p->height);
    output = texture(p->width, p->height, 1);
    src = texture(320, 192, 2);
    p->feedback.last_qpc = 123;
    on_player_thread(show_tracked);
    assert(!rc && presents == 1 && p->feedback.len == 1 && p->feedback.pending[0].id == 71);
    /* Nothing changed, so nothing is drawn. */
    on_player_thread(follow);
    assert(!rc && presents == 1 && !resizes && p->feedback.len == 1);
    /* The held picture takes the new size, not what the decoder drew over it since. */
    set_size(400, 400);
    on_player_thread(follow);
    check_picture(400, 400, 200, 30, 2);
    assert(!rc && presents == 2 && resizes == 1 && !p->feedback.len && p->feedback.last_qpc == 123);
    on_player_thread(follow);
    assert(presents == 2 && resizes == 1);
    /* Back from being minimized, at the same size. */
    p->dirty = TRUE;
    on_player_thread(follow);
    assert(!rc && presents == 3 && resizes == 1 && !p->feedback.len);
    check_picture(400, 400, 200, 30, 2);
    /* A new picture brings the new size along. */
    set_size(300, 300);
    on_player_thread(show);
    assert(!rc && presents == 4 && resizes == 2);
    check_picture(300, 300, 150, 30, 0);
    /* A picture in a decoder's sample is held rather than copied, and drawn again from there. */
    on_player_thread(show_sample);
    assert(!rc && presents == 5 && holders == 2 && p->picture == src && p->picture_slice == 1);
    on_player_thread(show_sample);
    assert(!rc && presents == 6 && holders == 2);
    set_size(400, 400);
    on_player_thread(follow);
    assert(!rc && presents == 7 && resizes == 3 && holders == 2);
    check_picture(400, 400, 200, 30, 2);
    /* The next one without a sample gives it back. */
    paint(0xff0000ff);
    on_player_thread(show);
    assert(!rc && presents == 8 && holders == 1 && p->picture != src && !p->picture_slice);
    set_size(300, 300);
    on_player_thread(follow);
    assert(!rc && presents == 9 && resizes == 4);
    check_picture(300, 300, 150, 30, 0);
    ID3D11Texture2D_Release(src);
    fail_resize = TRUE;
    set_size(640, 180);
    on_player_thread(follow);
    assert(rc && p->dirty && presents == 9 && p->width == 300 && p->height == 300);
    fail_resize = FALSE;
    on_player_thread(follow);
    check_picture(640, 180, 80, 90, 0);
    assert(!rc && presents == 10 && resizes == 6 && !p->feedback.len);
    /* While AMD's encoder opens, the surface keeps its size and goes on showing pictures. */
    UINT shown = presents, sized = resizes;
    src = texture(320, 192, 2);
    assert(WaitForSingleObject(swap_chain_gate(), 0) == WAIT_OBJECT_0);
    set_size(400, 400);
    on_player_thread(follow);
    assert(!rc && resizes == sized && presents == shown && p->dirty && p->width == 640);
    on_player_thread(show);
    assert(!rc && resizes == sized && presents == shown + 1 && p->width == 640);
    assert(ReleaseSemaphore(swap_chain_gate(), 1, NULL));
    on_player_thread(show);
    assert(!rc && resizes == sized + 1 && presents == shown + 2 && p->width == 400);
    ID3D11Texture2D_Release(src);
    shown = presents;
    assert(DestroyWindow(window));
    on_player_thread(follow);
    assert(rc == PLANCK_WIN_ERR_INVALID && presents == shown);
    step = NULL;
    SetEvent(go);
    assert(WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0);
    planck_winio_player_close(p);
    assert(!output);
    puts("ok");
    return 0;
}
