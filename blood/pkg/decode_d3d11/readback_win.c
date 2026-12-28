// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <d3d11.h>
#include <stdint.h>

static uint8_t clamp_channel(int c) {
    return (uint8_t)(c < 0 ? 0 : c > 255 ? 255 : c);
}

static int sample8(const uint8_t *row, size_t index, int ten_bit) {
    return ten_bit ? ((const uint16_t *)row)[index] >> 8 : row[index];
}

// Media Foundation can return a slice of a padded texture array. Copy just
// that slice while the sample is held and use the visible dimensions for RGB.
int32_t planck_d3d11_dec_copy_rgba(uint64_t handle, uint32_t slice, uint32_t w,
                                  uint32_t h, uint8_t *out, size_t cap) {
    if (!handle || !out || !w || !h || w > cap / 4 / h) return -1;
    ID3D11Texture2D *src = (ID3D11Texture2D *)(uintptr_t)handle;
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D_GetDesc(src, &desc);
    const int ten = desc.Format == DXGI_FORMAT_P010;
    if ((!ten && desc.Format != DXGI_FORMAT_NV12) || w > desc.Width ||
        h > desc.Height || slice >= desc.ArraySize || desc.MipLevels != 1) return -1;
    ID3D11Device *device = NULL;
    ID3D11Texture2D_GetDevice(src, &device);
    desc.ArraySize = 1;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *copy = NULL;
    ID3D11DeviceContext *ctx = NULL;
    HRESULT hr = ID3D11Device_CreateTexture2D(device, &desc, NULL, &copy);
    if (FAILED(hr)) goto done;
    ID3D11Device_GetImmediateContext(device, &ctx);
    ID3D11DeviceContext_CopySubresourceRegion(ctx, (ID3D11Resource *)copy, 0,
        0, 0, 0, (ID3D11Resource *)src, slice, NULL);
    D3D11_MAPPED_SUBRESOURCE map;
    hr = ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)copy, 0, D3D11_MAP_READ, 0, &map);
    if (FAILED(hr)) goto done;
    const uint8_t *base = map.pData;
    size_t stride = map.RowPitch;
    for (size_t y = 0; y < h; ++y) {
        const uint8_t *luma = base + stride * y;
        const uint8_t *uv = base + stride * (desc.Height + y / 2);
        for (size_t x = 0; x < w; ++x) {
            int c = 298 * (sample8(luma, x, ten) - 16) + 128;
            int u = sample8(uv, x & ~(size_t)1, ten) - 128;
            int v = sample8(uv, x | 1, ten) - 128;
            *out++ = clamp_channel((c + 459 * v) >> 8);
            *out++ = clamp_channel((c - 55 * u - 136 * v) >> 8);
            *out++ = clamp_channel((c + 541 * u) >> 8);
            *out++ = 255;
        }
    }
    ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)copy, 0);
done:
    if (ctx) ID3D11DeviceContext_Release(ctx);
    if (copy) ID3D11Texture2D_Release(copy);
    ID3D11Device_Release(device);
    return FAILED(hr) ? -1 : 0;
}
