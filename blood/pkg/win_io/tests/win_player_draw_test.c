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

enum { W = 64, H = 48, SHOWN = 40, OUT_W = 96, OUT_H = 40 };
static ID3D11Device *device;
static ID3D11DeviceContext *context;
static uint8_t seen[OUT_W * OUT_H * 4];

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
static int side(const picture *p, int x, int y) { return p->edge == 'x' ? x >= W / 4 : p->edge == 'y' ? y >= SHOWN / 4 : 0; }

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
    for (int y = 0; y < H * 3 / 2; ++y) for (int x = 0; x < W; ++x) {
        int code = y < SHOWN ? p->y : 235 << (ten ? 2 : 0);
        if (y >= H) code = y - H >= SHOWN / 2 ? 240 << (ten ? 2 : 0) : (x & 1 ? p->v : p->u)[side(p, x / 2, y - H)];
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
    for (UINT y = 0; y < OUT_H; ++y) memcpy(seen + y * OUT_W * 4, (uint8_t *)m.pData + y * m.RowPitch, OUT_W * 4);
    ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)copy, 0);
    ID3D11Texture2D_Release(copy);
}

/* How far the picture on screen is from the exact one, each chroma sample lying in the middle of its
 * four pixels and blending linearly with the next. It fills the height, with a black bar on each side. */
static double furthest(const picture *p, double k) {
    double most = 0;
    for (int y = 0; y < OUT_H; ++y) for (int x = 0; x < OUT_W; ++x) {
        const uint8_t *c = seen + (y * OUT_W + x) * 4;
        int px = x - (OUT_W - W) / 2;
        double rgb[3] = {0, 0, 0};
        if (px >= 0 && px < W) {
            double at = (p->edge == 'x' ? px : y) / 2.0 - 0.25;
            int n = (int)floor(at), a = n < 0 ? 0 : n;
            int s = side(p, a, a), t = side(p, n + 1, n + 1);
            exact(k, p->y, p->u[s] + (p->u[t] - p->u[s]) * (at - n), p->v[s] + (p->v[t] - p->v[s]) * (at - n), rgb);
            /* The last row blends with what lies below the visible part. */
            if (y == OUT_H - 1) continue;
        }
        for (int i = 0; i < 3; ++i) most = fmax(most, fabs(c[2 - i] - rgb[i]));
    }
    return most;
}

static void check(player_shader *s, BOOL ten) {
    ID3D11Texture2D *src = texture(ten ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12, W, H, 3, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DECODER);
    ID3D11Texture2D *out = texture(DXGI_FORMAT_B8G8R8A8_UNORM, OUT_W, OUT_H, 1, D3D11_BIND_RENDER_TARGET);
    if (!src) { printf("  no decoder textures with %d bits\n", ten ? 10 : 8); ID3D11Texture2D_Release(out); return; }
    player_drop_target(s, context);
    assert(player_target(s, device, out));
    player_views *v = player_view(s, device, src, 1, W, SHOWN);
    /* The same picture again makes nothing new, and another slice has views of its own. */
    assert(v && player_view(s, device, src, 2, W, SHOWN) != v && player_view(s, device, src, 1, W, SHOWN) == v);
    assert(!player_view(s, device, src, 3, W, SHOWN) && !player_view(s, device, src, 0, W + 1, SHOWN));
    double k = ten ? 4 : 1, flat = 0, edge = 0;
    static const double levels[5] = {0, 64, 128, 192, 255};
    for (int i = 0; i < 125; ++i) {
        double r = levels[i / 25] / 255, g = levels[i / 5 % 5] / 255, b = levels[i % 5] / 255, y = 0.2126 * r + 0.7152 * g + 0.0722 * b;
        picture p = {.y = (int)lrint((16 + 219 * y) * k)};
        p.u[0] = p.u[1] = (int)lrint((128 + 224 * (b - y) / 1.8556) * k);
        p.v[0] = p.v[1] = (int)lrint((128 + 224 * (r - y) / 1.5748) * k);
        fill(src, 1, ten, &p);
        player_draw(s, context, v, W, SHOWN);
        read_back(out);
        flat = fmax(flat, furthest(&p, k));
    }
    for (const char *way = "xy"; *way; ++way) {
        picture p = {(int)(126 * k), {(int)(90 * k), (int)(170 * k)}, {(int)(170 * k), (int)(90 * k)}, *way};
        fill(src, 1, ten, &p);
        player_draw(s, context, v, W, SHOWN);
        read_back(out);
        edge = fmax(edge, furthest(&p, k));
    }
    printf("  %d bits: flat colours %.2f steps off at most, edges %.2f\n", ten ? 10 : 8, flat, edge);
    assert(flat < 1 && edge < 1);
    /* Another decoder's pictures take the place of these, which then go. */
    ID3D11Texture2D *other = texture(DXGI_FORMAT_B8G8R8A8_UNORM, 64, 64, 1, D3D11_BIND_SHADER_RESOURCE);
    assert(player_view(s, device, other, 0, 64, 64));
    ID3D11Texture2D_Release(other);
    ID3D11DeviceContext_ClearState(context);
    ID3D11DeviceContext_Flush(context);
    ULONG left = ID3D11Texture2D_Release(src);
    assert(!left);
    ID3D11Texture2D_Release(out);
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
        if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && SUCCEEDED(D3D11CreateDevice((IDXGIAdapter *)gpu, D3D_DRIVER_TYPE_UNKNOWN, NULL,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &device, NULL, &context))) {
            printf("%ls\n", d.Description);
            player_shader s = {0};
            assert(player_open_shader(&s, device, context) && s.yuv);
            check(&s, FALSE);
            check(&s, TRUE);
            player_close_shader(&s, context);
            ID3D11DeviceContext_Release(context);
            ID3D11Device_Release(device);
            ++tested;
        }
        IDXGIAdapter1_Release(gpu);
    }
    IDXGIFactory1_Release(factory);
    assert(tested);
    puts("ok");
    return 0;
}
