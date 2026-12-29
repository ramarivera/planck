/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
#ifndef PLANCK_WIN_PLAYER_BLIT_H
#define PLANCK_WIN_PLAYER_BLIT_H

#include "win_io_shim.h"
#include <d3d11.h>

/* Keep the runtime-loaded shim independent of dxguid.lib. */
static const GUID player_video_device = {
    0x10ec4d5b, 0x975a, 0x4689, {0xb9,0xe4,0xd0,0xaa,0xc3,0x0f,0xe3,0x33}
};
static const GUID player_video_context = {
    0x61f21c45, 0x3c0e, 0x4a74, {0x9c,0xea,0x67,0x10,0x0d,0x9a,0xd5,0xe4}
};

typedef struct player_processor {
    ID3D11VideoProcessorEnumerator *enumerator;
    ID3D11VideoProcessor *processor;
    UINT iw, ih, ow, oh;
    DXGI_FORMAT format;
} player_processor;

static void player_reset_processor(player_processor *s) {
    if (s->processor) ID3D11VideoProcessor_Release(s->processor);
    if (s->enumerator) ID3D11VideoProcessorEnumerator_Release(s->enumerator);
    *s = (player_processor){0};
}

static HRESULT player_prepare(player_processor *s, ID3D11VideoDevice *vd,
                              D3D11_TEXTURE2D_DESC a, D3D11_TEXTURE2D_DESC b) {
    if (s->processor && s->iw == a.Width && s->ih == a.Height &&
        s->ow == b.Width && s->oh == b.Height && s->format == a.Format)
        return S_OK;
    player_reset_processor(s);
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC d = {0};
    d.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    d.InputFrameRate = d.OutputFrameRate = (DXGI_RATIONAL){60, 1};
    d.InputWidth = s->iw = a.Width;
    d.InputHeight = s->ih = a.Height;
    d.OutputWidth = s->ow = b.Width;
    d.OutputHeight = s->oh = b.Height;
    d.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
    s->format = a.Format;
    HRESULT hr = ID3D11VideoDevice_CreateVideoProcessorEnumerator(vd, &d, &s->enumerator);
    if (FAILED(hr)) return hr;
    UINT in = 0, out = 0;
    hr = ID3D11VideoProcessorEnumerator_CheckVideoProcessorFormat(s->enumerator, a.Format, &in);
    if (FAILED(hr)) return hr;
    hr = ID3D11VideoProcessorEnumerator_CheckVideoProcessorFormat(s->enumerator, b.Format, &out);
    if (FAILED(hr)) return hr;
    if (!(in & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT) ||
        !(out & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT))
        return DXGI_ERROR_UNSUPPORTED;
    return ID3D11VideoDevice_CreateVideoProcessor(vd, s->enumerator, 0, &s->processor);
}

static RECT player_fit(UINT w, UINT h, UINT ow, UINT oh) {
    UINT x = ow, y = oh;
    if ((uint64_t)w * oh > (uint64_t)h * ow)
        y = (UINT)(((uint64_t)h * ow + w / 2) / w);
    else
        x = (UINT)(((uint64_t)w * oh + h / 2) / h);
    if (!x) x = 1;
    if (!y) y = 1;
    LONG left = (LONG)((ow - x) / 2), top = (LONG)((oh - y) / 2);
    return (RECT){left, top, left + (LONG)x, top + (LONG)y};
}

static int player_owns(ID3D11Device *dev, ID3D11Texture2D *tex) {
    ID3D11Device *owner = NULL;
    ID3D11Texture2D_GetDevice(tex, &owner);
    int same = owner == dev;
    if (owner) ID3D11Device_Release(owner);
    return same;
}

/* The cache belongs to one player/device. Never retain either texture view. */
static HRESULT player_blit(player_processor *s, ID3D11Device *dev, ID3D11DeviceContext *ctx,
                           ID3D11Texture2D *src, UINT slice, UINT w, UINT h,
                           ID3D11Texture2D *dst) {
    if (!src || !dst || src == dst || !w || !h ||
        !player_owns(dev, src) || !player_owns(dev, dst)) return E_INVALIDARG;
    D3D11_TEXTURE2D_DESC a, b;
    ID3D11Texture2D_GetDesc(src, &a);
    ID3D11Texture2D_GetDesc(dst, &b);
    if (slice >= a.ArraySize || w > a.Width || h > a.Height) return E_INVALIDARG;
    BOOL rgb = a.Format == DXGI_FORMAT_B8G8R8A8_UNORM;
    if ((!rgb && a.Format != DXGI_FORMAT_NV12 && a.Format != DXGI_FORMAT_P010) ||
        b.Format != DXGI_FORMAT_B8G8R8A8_UNORM || b.ArraySize != 1 ||
        a.SampleDesc.Count != 1 || b.SampleDesc.Count != 1 ||
        a.Usage != D3D11_USAGE_DEFAULT || b.Usage != D3D11_USAGE_DEFAULT)
        return DXGI_ERROR_UNSUPPORTED;
    if (rgb && w == b.Width && h == b.Height) {
        D3D11_BOX box = {0, 0, 0, w, h, 1};
        ID3D11DeviceContext_CopySubresourceRegion(ctx, (ID3D11Resource *)dst, 0, 0, 0, 0,
            (ID3D11Resource *)src, slice * a.MipLevels, &box);
        return S_OK;
    }

    ID3D11VideoDevice *vd = NULL;
    ID3D11VideoContext *vc = NULL;
    ID3D11VideoProcessorInputView *iv = NULL;
    ID3D11VideoProcessorOutputView *ov = NULL;
    HRESULT hr = ID3D11Device_QueryInterface(dev, &player_video_device, (void **)&vd);
    if (FAILED(hr)) goto done;
    hr = ID3D11DeviceContext_QueryInterface(ctx, &player_video_context, (void **)&vc);
    if (FAILED(hr)) goto done;
    hr = player_prepare(s, vd, a, b);
    if (FAILED(hr)) goto done;

    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC i = {0};
    i.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    i.Texture2D.ArraySlice = slice;
    hr = ID3D11VideoDevice_CreateVideoProcessorInputView(vd, (ID3D11Resource *)src,
        s->enumerator, &i, &iv);
    if (FAILED(hr)) goto done;
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC o = {0};
    o.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    hr = ID3D11VideoDevice_CreateVideoProcessorOutputView(vd, (ID3D11Resource *)dst,
        s->enumerator, &o, &ov);
    if (FAILED(hr)) goto done;

    ID3D11VideoProcessor *vp = s->processor;
    RECT crop = {0, 0, (LONG)w, (LONG)h};
    RECT fit = player_fit(w, h, b.Width, b.Height);
    RECT full = {0, 0, (LONG)b.Width, (LONG)b.Height};
    D3D11_VIDEO_COLOR black = {0};
    black.RGBA.A = 1.0f;
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE input = {0}, output = {0};
    input.YCbCr_Matrix = 1; /* BT.709 */
    input.Nominal_Range = rgb ? D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255
                              : D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
    output.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
    ID3D11VideoContext_VideoProcessorSetStreamAutoProcessingMode(vc, vp, 0, FALSE);
    ID3D11VideoContext_VideoProcessorSetStreamFrameFormat(vc, vp, 0,
        D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
    ID3D11VideoContext_VideoProcessorSetStreamColorSpace(vc, vp, 0, &input);
    ID3D11VideoContext_VideoProcessorSetOutputColorSpace(vc, vp, &output);
    ID3D11VideoContext_VideoProcessorSetOutputBackgroundColor(vc, vp, FALSE, &black);
    ID3D11VideoContext_VideoProcessorSetOutputTargetRect(vc, vp, TRUE, &full);
    ID3D11VideoContext_VideoProcessorSetStreamSourceRect(vc, vp, 0, TRUE, &crop);
    ID3D11VideoContext_VideoProcessorSetStreamDestRect(vc, vp, 0, TRUE, &fit);
    D3D11_VIDEO_PROCESSOR_STREAM stream = {0};
    stream.Enable = TRUE;
    stream.pInputSurface = iv;
    hr = ID3D11VideoContext_VideoProcessorBlt(vc, vp, ov, 0, 1, &stream);
done:
    if (ov) ID3D11VideoProcessorOutputView_Release(ov);
    if (iv) ID3D11VideoProcessorInputView_Release(iv);
    if (FAILED(hr)) player_reset_processor(s);
    if (vc) ID3D11VideoContext_Release(vc);
    if (vd) ID3D11VideoDevice_Release(vd);
    return hr;
}

#endif
