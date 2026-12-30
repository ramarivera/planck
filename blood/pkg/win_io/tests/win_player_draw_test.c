/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Windows SDK test. Link d3d11 and dxgi. Draws pictures with the player's shader on each GPU and
 * compares them with exact values. A driver's video processor is no reference: they differ in where
 * they take the chroma from. No window and no swap chain, so it runs over SSH, too. */
#define COBJMACROS
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../win_player_draw.h"
#include <d3d11sdklayers.h>

/* A coded picture, what of it is visible, and what it is shown on. The rest is padding, in another
 * colour that must not be seen. */
typedef struct layout { int w, h, shown_w, shown_h, out_w, out_h, slices; } layout;
static layout at;
static uint8_t *seen;
static int wrong;
static ID3D11Device *device;
static ID3D11DeviceContext *context;

static ID3D11Texture2D *texture(DXGI_FORMAT format, UINT w, UINT h, UINT slices, UINT bind) {
    D3D11_TEXTURE2D_DESC d = {.Width = w, .Height = h, .MipLevels = 1, .ArraySize = slices, .Format = format, .SampleDesc = {1, 0}, .BindFlags = bind};
    ID3D11Texture2D *t = NULL;
    return SUCCEEDED(ID3D11Device_CreateTexture2D(device, &d, NULL, &t)) ? t : NULL;
}

/* BT.709, limited range, `k` codes for each one of 8 bits. */
static void exact(double k, double y, double u, double v, double rgb[3]) {
    y = (y / k - 16) / 219;
    u = (u / k - 128) / 224;
    v = (v / k - 128) / 224;
    double c[3] = {y + 1.5748 * v, y - 0.18732427 * u - 0.46812427 * v, y + 1.8556 * u};
    for (int i = 0; i < 3; ++i) rgb[i] = 255 * fmin(1, fmax(0, c[i]));
}

/* The chroma sample at `x`, `y` of its plane: one colour, or another right of or below the middle. */
typedef struct picture { int y, u[2], v[2]; char edge; } picture;
static int side(const picture *p, int x, int y) { return p->edge == 'x' ? x >= at.shown_w / 4 : p->edge == 'y' ? y >= at.shown_h / 4 : 0; }

/* Through a staging texture. UpdateSubresource on an array of decoder textures writes wrong pictures and
 * breaks the heap in AMD's driver 32.0.32031.5009. The player never fills a texture itself. */
static void fill(ID3D11Texture2D *t, UINT slice, BOOL ten, const picture *p) {
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(t, &d);
    d.ArraySize = 1;
    d.BindFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ID3D11Texture2D *from = NULL;
    assert(SUCCEEDED(ID3D11Device_CreateTexture2D(device, &d, NULL, &from)));
    D3D11_MAPPED_SUBRESOURCE m;
    assert(SUCCEEDED(ID3D11DeviceContext_Map(context, (ID3D11Resource *)from, 0, D3D11_MAP_WRITE, 0, &m)));
    int k = ten ? 4 : 1;
    for (int y = 0; y < at.h * 3 / 2; ++y) for (int x = 0; x < at.w; ++x) {
        /* The padding is green, whatever the picture is. */
        int code = y < at.shown_h && x < at.shown_w ? p->y : 200 * k;
        if (y >= at.h) code = y - at.h >= (at.shown_h + 1) / 2 || x / 2 >= (at.shown_w + 1) / 2 ? 30 * k : (x & 1 ? p->v : p->u)[side(p, x / 2, y - at.h)];
        uint8_t *row = (uint8_t *)m.pData + (size_t)y * m.RowPitch;
        if (ten) ((uint16_t *)(void *)row)[x] = (uint16_t)(code << 6); else row[x] = (uint8_t)code;
    }
    ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)from, 0);
    ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource *)t, slice, 0, 0, 0, (ID3D11Resource *)from, 0, NULL);
    ID3D11Texture2D_Release(from);
}

static void read_back(ID3D11Texture2D *t) {
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(t, &d);
    d.BindFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *copy = NULL;
    assert(SUCCEEDED(ID3D11Device_CreateTexture2D(device, &d, NULL, &copy)));
    ID3D11DeviceContext_CopyResource(context, (ID3D11Resource *)copy, (ID3D11Resource *)t);
    D3D11_MAPPED_SUBRESOURCE m;
    assert(SUCCEEDED(ID3D11DeviceContext_Map(context, (ID3D11Resource *)copy, 0, D3D11_MAP_READ, 0, &m)));
    for (int y = 0; y < at.out_h; ++y) memcpy(seen + y * at.out_w * 4, (uint8_t *)m.pData + (size_t)y * m.RowPitch, (size_t)at.out_w * 4);
    ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)copy, 0);
    ID3D11Texture2D_Release(copy);
}

/* How far the picture on screen is from the exact one, each chroma sample lying in the middle of its
 * four pixels and blending linearly with the next, and the last ones going on to the edge. */
static double furthest(const picture *p, double k) {
    double most = 0;
    RECT fit = player_fit((UINT)at.shown_w, (UINT)at.shown_h, (UINT)at.out_w, (UINT)at.out_h);
    for (int y = 0; y < at.out_h; ++y) for (int x = 0; x < at.out_w; ++x) {
        const uint8_t *c = seen + (y * at.out_w + x) * 4;
        double rgb[3] = {0, 0, 0};
        if (x >= fit.left && x < fit.right && y >= fit.top && y < fit.bottom) {
            BOOL down = p->edge == 'y';
            double scale = down ? (double)at.shown_h / (fit.bottom - fit.top) : (double)at.shown_w / (fit.right - fit.left);
            double pos = ((down ? y - fit.top : x - fit.left) + 0.5) * scale / 2 - 0.5;
            int last = ((down ? at.shown_h : at.shown_w) + 1) / 2 - 1;
            pos = fmin(last, fmax(0, pos));
            int n = (int)floor(pos), a = side(p, n, n), b = side(p, n < last ? n + 1 : n, n < last ? n + 1 : n);
            exact(k, p->y, p->u[a] + (p->u[b] - p->u[a]) * (pos - n), p->v[a] + (p->v[b] - p->v[a]) * (pos - n), rgb);
        }
        for (int i = 0; i < 3; ++i) most = fmax(most, fabs(c[2 - i] - rgb[i]));
    }
    return most;
}

/* Opens the messages of Direct3D's debug layer, where the machine has it. By itself it may keep none. */
static ID3D11InfoQueue *queue;
static void hear(void) {
    static const GUID iid = {0x6543dbb6, 0x1b48, 0x42f5, {0xab, 0x82, 0xe9, 0x7e, 0xc7, 0x43, 0x26, 0xf6}};
    if (FAILED(ID3D11Device_QueryInterface(device, &iid, (void **)&queue))) { queue = NULL; return; }
    assert(SUCCEEDED(ID3D11InfoQueue_PushEmptyStorageFilter(queue)) && SUCCEEDED(ID3D11InfoQueue_SetMessageCountLimit(queue, (UINT64)-1)));
    /* It answers, so silence later means something. */
    ID3D11InfoQueue_AddApplicationMessage(queue, D3D11_MESSAGE_SEVERITY_ERROR, "heard");
    assert(ID3D11InfoQueue_GetNumStoredMessages(queue) > 0);
    ID3D11InfoQueue_ClearStoredMessages(queue);
}

/* What it objects to since the last time. */
static int objections(void) {
    if (!queue) return 0;
    int bad = 0;
    for (UINT64 i = 0, n = ID3D11InfoQueue_GetNumStoredMessages(queue); i < n; ++i) {
        SIZE_T bytes = 0;
        if (FAILED(ID3D11InfoQueue_GetMessage(queue, i, NULL, &bytes))) continue;
        D3D11_MESSAGE *m = malloc(bytes);
        if (SUCCEEDED(ID3D11InfoQueue_GetMessage(queue, i, m, &bytes)) && m->Severity <= D3D11_MESSAGE_SEVERITY_WARNING && ++bad <= 4)
            printf("  the debug layer says: %s\n", m->pDescription);
        free(m);
    }
    ID3D11InfoQueue_ClearStoredMessages(queue);
    return bad;
}

/* On a target full of another colour, as a back buffer may be. */
static void draw(player_shader *s, const player_views *v, UINT w, UINT h) {
    static const float before[4] = {1, 0, 1, 1};
    ID3D11DeviceContext_ClearRenderTargetView(context, s->target, before);
    player_draw(s, context, v, w, h);
}

static void check(player_shader *s, BOOL ten, layout l) {
    at = l;
    const UINT W = (UINT)l.w, H = (UINT)l.h, SHOWN_W = (UINT)l.shown_w, SHOWN = (UINT)l.shown_h;
    seen = malloc((size_t)l.out_w * (size_t)l.out_h * 4);
    ID3D11Texture2D *src = texture(ten ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12, W, H, (UINT)l.slices, D3D11_BIND_SHADER_RESOURCE | (l.slices > 1 ? D3D11_BIND_DECODER : 0));
    ID3D11Texture2D *out = texture(DXGI_FORMAT_B8G8R8A8_UNORM, (UINT)l.out_w, (UINT)l.out_h, 1, D3D11_BIND_RENDER_TARGET);
    if (!src) { printf("  no decoder textures with %d bits\n", ten ? 10 : 8); ID3D11Texture2D_Release(out); free(seen); return; }
    player_drop_target(s, context);
    assert(player_target(s, device, out));
    const UINT one = l.slices > 1;
    player_views *v = player_view(s, device, src, one, SHOWN_W, SHOWN);
    /* The same picture again makes nothing new, and another slice has views of its own. */
    assert(v && (!one || player_view(s, device, src, 2, SHOWN_W, SHOWN) != v) && player_view(s, device, src, one, SHOWN_W, SHOWN) == v);
    assert(!player_view(s, device, src, (UINT)l.slices, SHOWN_W, SHOWN) && !player_view(s, device, src, 0, W + 1, SHOWN));
    double k = ten ? 4 : 1, flat = 0, edge = 0;
    static const double levels[5] = {0, 64, 128, 192, 255};
    /* The large ones take only some of the colours. */
    for (int i = 0; i < 125; i += W > 1000 ? 31 : 1) {
        double r = levels[i / 25] / 255, g = levels[i / 5 % 5] / 255, b = levels[i % 5] / 255, y = 0.2126 * r + 0.7152 * g + 0.0722 * b;
        picture p = {.y = (int)lrint((16 + 219 * y) * k)};
        p.u[0] = p.u[1] = (int)lrint((128 + 224 * (b - y) / 1.8556) * k);
        p.v[0] = p.v[1] = (int)lrint((128 + 224 * (r - y) / 1.5748) * k);
        fill(src, one, ten, &p);
        draw(s, v, SHOWN_W, SHOWN);
        read_back(out);
        flat = fmax(flat, furthest(&p, k));
    }
    for (const char *way = "xy"; *way; ++way) {
        picture p = {(int)(126 * k), {(int)(90 * k), (int)(170 * k)}, {(int)(170 * k), (int)(90 * k)}, *way};
        fill(src, one, ten, &p);
        draw(s, v, SHOWN_W, SHOWN);
        read_back(out);
        edge = fmax(edge, furthest(&p, k));
    }
    printf("  %d bits, %dx%d of %dx%d on %dx%d, %d slices: flat colours %.2f steps off at most, edges %.2f\n", ten ? 10 : 8, l.shown_w, l.shown_h, l.w, l.h, l.out_w, l.out_h, l.slices, flat, edge);
    if (flat >= 1 || edge >= 1) ++wrong;
    if (objections()) ++wrong;
    /* Another decoder's pictures take the place of these, which then go. */
    ID3D11Texture2D *other = texture(DXGI_FORMAT_B8G8R8A8_UNORM, 64, 64, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
    ID3D11RenderTargetView *fresh = NULL;
    assert(SUCCEEDED(ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)other, NULL, &fresh)));
    static const float orange[4] = {1, 128 / 255.0f, 0, 1};
    ID3D11DeviceContext_ClearRenderTargetView(context, fresh, orange);
    ID3D11RenderTargetView_Release(fresh);
    v = player_view(s, device, other, 0, 64, 64);
    assert(v);
    draw(s, v, 64, 64);
    read_back(out);
    const uint8_t *mid = seen + (l.out_h / 2 * l.out_w + l.out_w / 2) * 4;
    if (mid[0] || mid[1] != 128 || mid[2] != 255 || objections()) { printf("  RGB came out as %d %d %d\n", mid[2], mid[1], mid[0]); ++wrong; }
    ID3D11Texture2D_Release(other);
    ID3D11DeviceContext_ClearState(context);
    ID3D11DeviceContext_Flush(context);
    ULONG left = ID3D11Texture2D_Release(src);
    assert(!left);
    ID3D11Texture2D_Release(out);
    free(seen);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    IDXGIFactory1 *factory = NULL;
    static const GUID iid = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}};
    assert(SUCCEEDED(CreateDXGIFactory1(&iid, (void **)&factory)));
    IDXGIAdapter1 *gpu = NULL;
    UINT tested = 0;
    for (UINT i = 0; SUCCEEDED(IDXGIFactory1_EnumAdapters1(factory, i, &gpu)); ++i) {
        DXGI_ADAPTER_DESC1 d;
        IDXGIAdapter1_GetDesc1(gpu, &d);
        HRESULT hr = E_FAIL;
        const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
        BOOL debug = TRUE;
        if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            hr = D3D11CreateDevice((IDXGIAdapter *)gpu, D3D_DRIVER_TYPE_UNKNOWN, NULL, flags | D3D11_CREATE_DEVICE_DEBUG, NULL, 0, D3D11_SDK_VERSION, &device, NULL, &context);
            debug = SUCCEEDED(hr);
            if (!debug) hr = D3D11CreateDevice((IDXGIAdapter *)gpu, D3D_DRIVER_TYPE_UNKNOWN, NULL, flags, NULL, 0, D3D11_SDK_VERSION, &device, NULL, &context);
        }
        if (SUCCEEDED(hr)) {
            printf("%ls, %s\n", d.Description, debug ? "with the debug layer" : "no debug layer on this machine");
            hear();
            player_shader s = {0};
            assert(player_open_shader(&s, device, context) && s.yuv);
            /* As it is with bars, larger, an odd size, a single texture, 1080 lines in the 1088 that a
             * codec makes of them, and one column or row to spare. */
            static const layout all[] = {
                {64, 48, 60, 40, 96, 40, 3}, {64, 48, 60, 40, 180, 120, 3}, {64, 48, 60, 40, 200, 90, 3}, {64, 48, 51, 37, 51, 37, 3},
                {64, 48, 51, 37, 153, 111, 3}, {64, 48, 60, 40, 180, 120, 1}, {1920, 1088, 1920, 1080, 1920, 1080, 3}, {1920, 1088, 1920, 1080, 2560, 1440, 3},
                {1920, 1088, 1920, 1080, 1921, 1080, 3}, {1920, 1088, 1920, 1080, 1920, 1081, 3}};
            for (UINT l = 0; l < ARRAYSIZE(all); ++l) for (int ten = 0; ten < 2; ++ten) check(&s, ten, all[l]);
            player_close_shader(&s, context);
            if (queue) ID3D11InfoQueue_Release(queue);
            queue = NULL;
            ID3D11DeviceContext_Release(context);
            ID3D11Device_Release(device);
            ++tested;
        }
        IDXGIAdapter1_Release(gpu);
    }
    IDXGIFactory1_Release(factory);
    assert(tested);
    if (wrong) printf("%d of them are a step or more off\n", wrong); else puts("ok");
    return wrong != 0;
}
