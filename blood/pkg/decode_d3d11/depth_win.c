// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <d3d11.h>
#include <stdint.h>

// HEVC Main 10, and AV1's profile 0, which has 8 and 10 bits.
static const GUID hevc_main10 = {0x107af0e0, 0xef1a, 0x4d19, {0xab, 0xa8, 0x67, 0xa1, 0x63, 0x07, 0x3d, 0x13}};
static const GUID av1_profile0 = {0xb8be4ccb, 0xcf53, 0x46ba, {0x8d, 0x59, 0xd6, 0xb8, 0xa6, 0xda, 0x5d, 0x2a}};
static const GUID video_device = {0x10ec4d5b, 0x975a, 0x4689, {0xb9, 0xe4, 0xd0, 0xaa, 0xc3, 0x0f, 0xe3, 0x33}};

// Whether the GPU itself decodes 10-bit pictures of a codec into P010.
int32_t planck_d3d11_dec_ten_bit(uint64_t device, uint32_t codec_fourcc) {
    ID3D11Device *dev = (ID3D11Device *)(uintptr_t)device;
    const GUID *profile = codec_fourcc == 0x43564548u ? &hevc_main10 : codec_fourcc == 0x31305641u ? &av1_profile0 : NULL;
    if (!dev || !profile) return 0;
    ID3D11VideoDevice *video = NULL;
    if (FAILED(ID3D11Device_QueryInterface(dev, &video_device, (void **)&video))) return 0;
    BOOL ok = FALSE;
    HRESULT hr = ID3D11VideoDevice_CheckVideoDecoderFormat(video, profile, DXGI_FORMAT_P010, &ok);
    ID3D11VideoDevice_Release(video);
    return SUCCEEDED(hr) && ok;
}
