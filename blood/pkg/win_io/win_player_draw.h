/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
#ifndef PLANCK_WIN_PLAYER_DRAW_H
#define PLANCK_WIN_PLAYER_DRAW_H

#include "win_player_blit.h"
#include <d3dcompiler.h>

/* Draws a picture with a shader, as Go does: BT.709, limited range, each chroma sample in the middle of
 * its four pixels, where AMF puts it, and nothing of the padding a coded picture has on its right and below. A driver's video processor moves the chroma by up to a row,
 * differently from GPU to GPU, and needs two new views for each picture. The shader keeps its views. The
 * video processor still shows what the shader can't. */
static const char player_hlsl[] =
    "struct Out { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "cbuffer Part : register(b1) { float2 visible, lastA, lastB, unused; };\n"
    "Out vs(uint id : SV_VertexID) {\n"
    "  float2 p = float2((id << 1) & 2, id & 2); Out o;\n"
    "  o.pos = float4(p * float2(2, -2) + float2(-1, 1), 0, 1); o.uv = p * visible; return o;\n"
    "}\n"
    "Texture2DArray<float4> a : register(t0); Texture2DArray<float4> b : register(t1); SamplerState s : register(s0);\n"
    "cbuffer Range : register(b0) { float y0, ys, c0, cs; };\n"
    "float4 rgb(Out i) : SV_Target { return float4(a.Sample(s, float3(min(i.uv, lastA), 0)).rgb, 1); }\n"
    "float4 yuv(Out i) : SV_Target {\n"
    "  float l = (a.Sample(s, float3(min(i.uv, lastA), 0)).r - y0) * ys;\n"
    "  float2 c = (b.Sample(s, float3(min(i.uv, lastB), 0)).rg - c0) * cs;\n"
    "  return float4(l + 1.5748 * c.y, l - 0.1873 * c.x - 0.4681 * c.y, l + 1.8556 * c.x, 1);\n" /* BT.709 */
    "}\n";

typedef struct player_views {
    ID3D11Texture2D *texture; /* kept alive by its views */
    UINT slice, w, h;
    ID3D11ShaderResourceView *plane[2];
    ID3D11Buffer *part; /* what of it is visible, and the last luma and chroma sample of that */
} player_views;

typedef struct player_shader {
    BOOL tried;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *rgb, *yuv;
    ID3D11SamplerState *sampler;
    ID3D11Buffer *range[2]; /* NV12, P010 */
    ID3D11RenderTargetView *target;
    UINT tw, th;
    D3D11_TEXTURE2D_DESC shape; /* of the textures the views are of */
    player_views views[32];     /* more than a decoder has slices */
    UINT next;
} player_shader;

#define PLAYER_FREE(type, x) do { if (x) { type##_Release(x); (x) = NULL; } } while (0)

static void player_drop_views(player_shader *s) {
    for (UINT i = 0; i < ARRAYSIZE(s->views); ++i) {
        PLAYER_FREE(ID3D11ShaderResourceView, s->views[i].plane[0]);
        PLAYER_FREE(ID3D11ShaderResourceView, s->views[i].plane[1]);
        PLAYER_FREE(ID3D11Buffer, s->views[i].part);
        s->views[i].texture = NULL;
    }
    s->next = 0;
}

/* Lets go of the back buffer at once, for ResizeBuffers takes no other. */
static void player_drop_target(player_shader *s, ID3D11DeviceContext *ctx) {
    if (!s->target) return;
    PLAYER_FREE(ID3D11RenderTargetView, s->target);
    ID3D11DeviceContext_Flush(ctx);
}

static void player_close_shader(player_shader *s, ID3D11DeviceContext *ctx) {
    player_drop_views(s);
    player_drop_target(s, ctx);
    PLAYER_FREE(ID3D11VertexShader, s->vs);
    PLAYER_FREE(ID3D11PixelShader, s->rgb);
    PLAYER_FREE(ID3D11PixelShader, s->yuv);
    PLAYER_FREE(ID3D11SamplerState, s->sampler);
    PLAYER_FREE(ID3D11Buffer, s->range[0]);
    PLAYER_FREE(ID3D11Buffer, s->range[1]);
}

static HRESULT player_constants(ID3D11Device *dev, const float *v, UINT bytes, ID3D11Buffer **out) {
    D3D11_BUFFER_DESC d = {.ByteWidth = bytes, .Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = D3D11_BIND_CONSTANT_BUFFER};
    D3D11_SUBRESOURCE_DATA data = {.pSysMem = v};
    return ID3D11Device_CreateBuffer(dev, &d, &data, out);
}

static ID3DBlob *player_compile(pD3DCompile compile, const char *entry, const char *target) {
    ID3DBlob *code = NULL, *errors = NULL;
    HRESULT hr = compile(player_hlsl, sizeof(player_hlsl) - 1, NULL, NULL, NULL, entry, target, 0, 0, &code, &errors);
    PLAYER_FREE(ID3D10Blob, errors);
    if (FAILED(hr)) PLAYER_FREE(ID3D10Blob, code);
    return code;
}

/* Tried once for a player. Without it the video processor shows everything. */
static BOOL player_open_shader(player_shader *s, ID3D11Device *dev, ID3D11DeviceContext *ctx) {
    if (s->tried) return s->yuv != NULL;
    s->tried = TRUE;
    HMODULE lib = LoadLibraryExW(L"d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    pD3DCompile compile = lib ? (pD3DCompile)(void *)GetProcAddress(lib, "D3DCompile") : NULL;
    if (!compile) return FALSE;
    ID3DBlob *vs = player_compile(compile, "vs", "vs_4_0"), *rgb = player_compile(compile, "rgb", "ps_4_0");
    ID3DBlob *yuv = player_compile(compile, "yuv", "ps_4_0");
    static const float nv12[4] = {16.0f / 255, 255.0f / 219, 128.0f / 255, 255.0f / 224};
    static const float p010[4] = {64 * 64 / 65535.0f, 65535.0f / (876 * 64), 512 * 64 / 65535.0f, 65535.0f / (896 * 64)};
    D3D11_SAMPLER_DESC d = {.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, .AddressU = D3D11_TEXTURE_ADDRESS_CLAMP,
        .AddressV = D3D11_TEXTURE_ADDRESS_CLAMP, .AddressW = D3D11_TEXTURE_ADDRESS_CLAMP, .MaxLOD = D3D11_FLOAT32_MAX};
    BOOL ok = vs && rgb && yuv &&
        SUCCEEDED(ID3D11Device_CreateVertexShader(dev, ID3D10Blob_GetBufferPointer(vs), ID3D10Blob_GetBufferSize(vs), NULL, &s->vs)) &&
        SUCCEEDED(ID3D11Device_CreatePixelShader(dev, ID3D10Blob_GetBufferPointer(rgb), ID3D10Blob_GetBufferSize(rgb), NULL, &s->rgb)) &&
        SUCCEEDED(ID3D11Device_CreateSamplerState(dev, &d, &s->sampler)) &&
        SUCCEEDED(player_constants(dev, nv12, sizeof(nv12), &s->range[0])) && SUCCEEDED(player_constants(dev, p010, sizeof(p010), &s->range[1])) &&
        SUCCEEDED(ID3D11Device_CreatePixelShader(dev, ID3D10Blob_GetBufferPointer(yuv), ID3D10Blob_GetBufferSize(yuv), NULL, &s->yuv));
    PLAYER_FREE(ID3D10Blob, vs);
    PLAYER_FREE(ID3D10Blob, rgb);
    PLAYER_FREE(ID3D10Blob, yuv);
    FreeLibrary(lib);
    if (!ok) player_close_shader(s, ctx);
    return ok;
}

/* The views of one picture, made the first time it comes. A decoder that opens anew brings other
 * textures, and the last one's must not stay in memory for their views. */
static player_views *player_view(player_shader *s, ID3D11Device *dev, ID3D11Texture2D *src, UINT slice, UINT w, UINT h) {
    for (UINT i = 0; i < ARRAYSIZE(s->views); ++i) {
        player_views *v = &s->views[i];
        if (v->texture == src && v->slice == slice && v->w == w && v->h == h) return v;
    }
    if (!player_owns(dev, src)) return NULL;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(src, &d);
    if (slice >= d.ArraySize || w > d.Width || h > d.Height || d.SampleDesc.Count != 1 ||
        !(d.BindFlags & D3D11_BIND_SHADER_RESOURCE)) return NULL;
    DXGI_FORMAT first, second = DXGI_FORMAT_UNKNOWN;
    switch (d.Format) {
    case DXGI_FORMAT_B8G8R8A8_UNORM: first = d.Format; break;
    case DXGI_FORMAT_NV12: first = DXGI_FORMAT_R8_UNORM; second = DXGI_FORMAT_R8G8_UNORM; break;
    case DXGI_FORMAT_P010: first = DXGI_FORMAT_R16_UNORM; second = DXGI_FORMAT_R16G16_UNORM; break;
    default: return NULL;
    }
    if (d.Width != s->shape.Width || d.Height != s->shape.Height || d.Format != s->shape.Format ||
        d.ArraySize != s->shape.ArraySize || (d.ArraySize > 1 && s->views[0].texture != src)) player_drop_views(s);
    s->shape = d;
    player_views *v = &s->views[s->next];
    s->next = (s->next + 1) % ARRAYSIZE(s->views);
    PLAYER_FREE(ID3D11ShaderResourceView, v->plane[0]);
    PLAYER_FREE(ID3D11ShaderResourceView, v->plane[1]);
    PLAYER_FREE(ID3D11Buffer, v->part);
    *v = (player_views){.slice = slice, .w = w, .h = h};
    /* An array of one, also of a single texture, for that is what the shader declares. */
    D3D11_SHADER_RESOURCE_VIEW_DESC view = {.Format = first, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY};
    view.Texture2DArray.MipLevels = view.Texture2DArray.ArraySize = 1;
    view.Texture2DArray.FirstArraySlice = slice;
    /* An odd visible size has half a chroma sample more. */
    const float tw = (float)d.Width, th = (float)d.Height;
    const float part[8] = {(float)w / tw, (float)h / th, ((float)w - 0.5f) / tw, ((float)h - 0.5f) / th,
                           ((float)((w + 1) / 2) - 0.5f) * 2 / tw, ((float)((h + 1) / 2) - 0.5f) * 2 / th, 0, 0};
    HRESULT hr = ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)src, &view, &v->plane[0]);
    view.Format = second;
    if (SUCCEEDED(hr) && second != DXGI_FORMAT_UNKNOWN)
        hr = ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)src, &view, &v->plane[1]);
    if (SUCCEEDED(hr)) hr = player_constants(dev, part, sizeof(part), &v->part);
    if (FAILED(hr)) return NULL;
    v->texture = src;
    return v;
}

/* Whether the shader can draw on `s->target`, which takes the swap chain's back buffer once for each size. */
static BOOL player_target(player_shader *s, ID3D11Device *dev, ID3D11Texture2D *back) {
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(back, &d);
    s->tw = d.Width;
    s->th = d.Height;
    return SUCCEEDED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)back, NULL, &s->target));
}

/* Draws the visible `w` by `h` of the picture whole into the target, with black bars. */
static void player_draw(player_shader *s, ID3D11DeviceContext *ctx, const player_views *v, UINT w, UINT h) {
    RECT fit = player_fit(w, h, s->tw, s->th);
    /* A single spare column or row is on the right or below, and the back buffer holds anything. */
    if (fit.left || fit.top || (UINT)fit.right != s->tw || (UINT)fit.bottom != s->th) {
        static const float black[4] = {0, 0, 0, 1};
        ID3D11DeviceContext_ClearRenderTargetView(ctx, s->target, black);
    }
    D3D11_VIEWPORT port = {(float)fit.left, (float)fit.top, (float)(fit.right - fit.left), (float)(fit.bottom - fit.top), 0, 1};
    ID3D11ShaderResourceView *none[2] = {NULL, NULL};
    ID3D11DeviceContext_OMSetRenderTargets(ctx, 1, &s->target, NULL);
    ID3D11DeviceContext_RSSetViewports(ctx, 1, &port);
    ID3D11DeviceContext_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_IASetInputLayout(ctx, NULL);
    ID3D11DeviceContext_VSSetShader(ctx, s->vs, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(ctx, 1, 1, &v->part);
    ID3D11DeviceContext_PSSetConstantBuffers(ctx, 1, 1, &v->part);
    ID3D11DeviceContext_PSSetShader(ctx, v->plane[1] ? s->yuv : s->rgb, NULL, 0);
    if (v->plane[1]) ID3D11DeviceContext_PSSetConstantBuffers(ctx, 0, 1, &s->range[s->shape.Format == DXGI_FORMAT_P010]);
    ID3D11DeviceContext_PSSetShaderResources(ctx, 0, 2, v->plane);
    ID3D11DeviceContext_PSSetSamplers(ctx, 0, 1, &s->sampler);
    ID3D11DeviceContext_Draw(ctx, 3, 0);
    /* The decoder may write to the one next, and a resize takes the other. */
    ID3D11DeviceContext_PSSetShaderResources(ctx, 0, 2, none);
    ID3D11DeviceContext_OMSetRenderTargets(ctx, 0, NULL, NULL);
}

#endif
