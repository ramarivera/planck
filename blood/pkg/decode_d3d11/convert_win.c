// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// The GUI takes tightly packed RGBA8. Match readback_win.c's limited-range
// BT.709 integer transform, including the high byte of MSB-aligned P010.
// R32_UINT stores one little-endian RGBA pixel without UNORM rounding.
static const char convert[] =
    "Texture2D<uint> Y : register(t0);\n"
    "Texture2D<uint2> UV : register(t1);\n"
    "RWTexture2D<uint> dst : register(u0);\n"
    "[numthreads(16, 16, 1)]\n"
    "void main(uint3 pos : SV_DispatchThreadID) {\n"
    "  uint w,h; dst.GetDimensions(w,h);\n"
    "  if (pos.x >= w || pos.y >= h) return;\n"
    "  int y = int(Y[pos.xy] >> SHIFT);\n"
    "  int2 uv = int2(UV[pos.xy / 2] >> SHIFT) - 128;\n"
    "  int c = 298 * (y - 16) + 128;\n"
    "  int3 rgb = c + int3(459*uv.y, -55*uv.x - 136*uv.y, 541*uv.x);\n"
    "  uint3 p = uint3(clamp(rgb >> 8, 0, 255));\n"
    "  dst[pos.xy] = p.r | (p.g << 8) | (p.b << 16) | 0xff000000u;\n"
    "}\n";

typedef struct {
    ID3D11Device *device;
    ID3D11ComputeShader *shader;
    ID3D11Texture2D *planes, *rgba, *staging;
    ID3D11ShaderResourceView *views[2];
    ID3D11UnorderedAccessView *output;
    DXGI_FORMAT format;
    UINT width, height, visible_w, visible_h;
} converter;

static void release_resources(converter *c) {
    if (c->output) ID3D11UnorderedAccessView_Release(c->output);
    for (int i = 0; i < 2; i++)
        if (c->views[i]) ID3D11ShaderResourceView_Release(c->views[i]);
    if (c->staging) ID3D11Texture2D_Release(c->staging);
    if (c->rgba) ID3D11Texture2D_Release(c->rgba);
    if (c->planes) ID3D11Texture2D_Release(c->planes);
    if (c->shader) ID3D11ComputeShader_Release(c->shader);
}

void planck_d3d11_dec_free_converter(uint64_t handle) {
    converter *c = (converter *)(uintptr_t)handle;
    if (!c) return;
    if (c->staging) release_resources(c);
    ID3D11Device_Release(c->device);
    free(c);
}

static HRESULT prepare(converter *c) {
    ID3D11Device *dev = c->device;
    const int ten = c->format == DXGI_FORMAT_P010;
    D3D_SHADER_MACRO macros[] = {{"SHIFT", ten ? "8" : "0"}, {NULL, NULL}};
    ID3DBlob *code = NULL;
    HRESULT hr = D3DCompile(convert, sizeof(convert) - 1, "planck-yuv", macros, NULL,
        "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, NULL);
    if (FAILED(hr)) return hr;
    hr = ID3D11Device_CreateComputeShader(dev, ID3D10Blob_GetBufferPointer(code),
        ID3D10Blob_GetBufferSize(code), NULL, &c->shader);
    ID3D10Blob_Release(code);
    if (FAILED(hr)) return hr;

    // Decoder array slices aren't necessarily shader-readable. Keep one
    // private copy at the padded size and sample only the visible aperture.
    D3D11_TEXTURE2D_DESC desc = {
        .Width = c->width, .Height = c->height, .MipLevels = 1, .ArraySize = 1,
        .Format = c->format, .SampleDesc.Count = 1, .BindFlags = D3D11_BIND_SHADER_RESOURCE
    };
    hr = ID3D11Device_CreateTexture2D(dev, &desc, NULL, &c->planes);
    if (FAILED(hr)) return hr;
    D3D11_SHADER_RESOURCE_VIEW_DESC view = {
        .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, .Texture2D.MipLevels = 1
    };
    view.Format = ten ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R8_UINT;
    hr = ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)c->planes, &view, &c->views[0]);
    if (FAILED(hr)) return hr;
    view.Format = ten ? DXGI_FORMAT_R16G16_UINT : DXGI_FORMAT_R8G8_UINT;
    hr = ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)c->planes, &view, &c->views[1]);
    if (FAILED(hr)) return hr;

    desc.Width = c->visible_w;
    desc.Height = c->visible_h;
    desc.Format = DXGI_FORMAT_R32_UINT;
    desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    hr = ID3D11Device_CreateTexture2D(dev, &desc, NULL, &c->rgba);
    if (FAILED(hr)) return hr;
    hr = ID3D11Device_CreateUnorderedAccessView(dev, (ID3D11Resource *)c->rgba, NULL, &c->output);
    if (FAILED(hr)) return hr;
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    return ID3D11Device_CreateTexture2D(dev, &desc, NULL, &c->staging);
}

static HRESULT dispatch(converter *c, ID3D11DeviceContext *ctx, ID3D11Texture2D *src,
                        UINT slice, uint8_t *dst) {
    ID3D11ShaderResourceView *empty[2] = {NULL, NULL};
    ID3D11UnorderedAccessView *none = NULL;
    ID3D11DeviceContext_CopySubresourceRegion(ctx, (ID3D11Resource *)c->planes, 0,
        0, 0, 0, (ID3D11Resource *)src, slice, NULL);
    ID3D11DeviceContext_CSSetShader(ctx, c->shader, NULL, 0);
    ID3D11DeviceContext_CSSetShaderResources(ctx, 0, 2, c->views);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx, 0, 1, &c->output, NULL);
    ID3D11DeviceContext_Dispatch(ctx, (c->visible_w + 15) / 16, (c->visible_h + 15) / 16, 1);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx, 0, 1, &none, NULL);
    ID3D11DeviceContext_CSSetShaderResources(ctx, 0, 2, empty);
    ID3D11DeviceContext_CSSetShader(ctx, NULL, NULL, 0);

    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)c->staging, (ID3D11Resource *)c->rgba);
    D3D11_MAPPED_SUBRESOURCE map;
    HRESULT hr = ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)c->staging, 0, D3D11_MAP_READ, 0, &map);
    if (FAILED(hr)) return hr;
    size_t row = c->visible_w * 4;
    for (size_t y = 0; y < c->visible_h; ++y)
        memcpy(dst + y * row, (uint8_t *)map.pData + y * map.RowPitch, row);
    ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)c->staging, 0);
    return S_OK;
}

int32_t planck_d3d11_dec_convert_rgba(uint64_t *cache, uint64_t texture, uint32_t slice,
                                     uint32_t w, uint32_t h, uint8_t *dst, size_t cap) {
    if (!cache || !texture || !dst || !w || !h || w > cap / 4 / h) return -1;
    ID3D11Texture2D *src = (ID3D11Texture2D *)(uintptr_t)texture;
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D_GetDesc(src, &desc);
    if ((desc.Format != DXGI_FORMAT_NV12 && desc.Format != DXGI_FORMAT_P010) ||
        w > desc.Width || h > desc.Height || slice >= desc.ArraySize ||
        desc.MipLevels != 1 || desc.SampleDesc.Count != 1) return -1;
    ID3D11Device *dev = NULL;
    ID3D11Texture2D_GetDevice(src, &dev);
    converter *c = (converter *)(uintptr_t)*cache;
    if (!c || c->device != dev || c->format != desc.Format ||
        c->width != desc.Width || c->height != desc.Height || c->visible_w != w || c->visible_h != h) {
        planck_d3d11_dec_free_converter(*cache);
        c = calloc(1, sizeof(*c));
        *cache = (uint64_t)(uintptr_t)c;
        if (!c) {
            ID3D11Device_Release(dev);
            return -1;
        }
        c->device = dev;
        c->format = desc.Format;
        c->width = desc.Width;
        c->height = desc.Height;
        c->visible_w = w;
        c->visible_h = h;
        // Remember unsupported formats until the next mode change.
        if (FAILED(prepare(c))) {
            release_resources(c);
            c->staging = NULL;
            return -1;
        }
    } else {
        ID3D11Device_Release(dev);
    }
    if (!c->staging) return -1;
    ID3D11DeviceContext *ctx = NULL;
    ID3D11Device_GetImmediateContext(c->device, &ctx);
    HRESULT hr = dispatch(c, ctx, src, slice, dst);
    ID3D11DeviceContext_Release(ctx);
    return FAILED(hr) ? -1 : 0;
}
