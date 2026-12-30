// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.

// The Direct3D 11 side of the PyroWave encoder: buffers, dispatches and the one
// readback (port of pkg/pyrowave/{d3d11,encoder}_windows.go). encoder.blood owns
// the plan, the parameters and the chunks.

#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <initguid.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { PYRO_OK = 0, PYRO_ERR_INVALID = -1, PYRO_ERR_D3D = -2, PYRO_ERR_BUDGET = -3 };

// Shader order shared with encoder.blood.
enum { CS_CONVERT = 0, CS_DWT, CS_ANALYZE, CS_FINALIZE, CS_PACK, CS_COUNT };
// Buffer order as the kernels' registers u0 to u4.
enum { BUF_COEF = 0, BUF_BANDS, BUF_STATS, BUF_RC, BUF_OUT, BUF_COUNT };

// struct Params in common.hlsl.
#define PARAMS_SIZE 80
typedef struct {
    int32_t image_w, image_h, plane_w, plane_h;
    uint32_t in_off, chroma_420, total_blocks, budget_words;
    uint32_t out_off[4];
    uint32_t seq, num_bands;
    float kr, kb;
    int32_t chroma_w, chroma_h;
    uint32_t groups_x, ten_bit;
} Params;

typedef struct {
    ID3D11Device *dev;
    ID3D11DeviceContext *ctx;
    ID3D11Buffer *cb;
    ID3D11Query *done;
    ID3D11Buffer *buf[BUF_COUNT];
    ID3D11UnorderedAccessView *uav[BUF_COUNT];
    ID3D11Buffer *staging;
    ID3D11ComputeShader *cs[CS_COUNT];
    // The input, when the captured texture cannot be bound itself.
    ID3D11Texture2D *copy;
    D3D11_TEXTURE2D_DESC copy_desc;
    uint32_t out_size;
} Pyro;

static void drop(void *unknown) {
    if (unknown) {
        IUnknown_Release((IUnknown *)unknown);
    }
}

void planck_pyro_close(uint64_t handle) {
    Pyro *p = (Pyro *)(uintptr_t)handle;
    if (!p) {
        return;
    }
    for (int i = 0; i < BUF_COUNT; i++) {
        drop(p->uav[i]);
        drop(p->buf[i]);
    }
    for (int i = 0; i < CS_COUNT; i++) {
        drop(p->cs[i]);
    }
    drop(p->staging);
    drop(p->copy);
    drop(p->done);
    drop(p->cb);
    drop(p->ctx);
    drop(p->dev);
    free(p);
}

static uint32_t align16(uint32_t n) { return (n + 15u) & ~15u; }

static HRESULT raw_buffer(Pyro *p, int i, uint32_t size, const uint8_t *init, size_t init_len) {
    D3D11_BUFFER_DESC desc = {0};
    desc.ByteWidth = align16(size);
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    HRESULT hr;
    if (init_len > 0) {
        uint8_t *data = (uint8_t *)calloc(1, desc.ByteWidth);
        if (!data) {
            return E_OUTOFMEMORY;
        }
        memcpy(data, init, init_len);
        D3D11_SUBRESOURCE_DATA sub = {data, 0, 0};
        hr = ID3D11Device_CreateBuffer(p->dev, &desc, &sub, &p->buf[i]);
        free(data);
    } else {
        hr = ID3D11Device_CreateBuffer(p->dev, &desc, NULL, &p->buf[i]);
    }
    if (FAILED(hr)) {
        return hr;
    }
    D3D11_UNORDERED_ACCESS_VIEW_DESC view = {0};
    view.Format = DXGI_FORMAT_R32_TYPELESS;
    view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    view.Buffer.NumElements = desc.ByteWidth / 4u;
    view.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    return ID3D11Device_CreateUnorderedAccessView(p->dev, (ID3D11Resource *)p->buf[i], &view, &p->uav[i]);
}

// sizes: coefficients, band statistics, rate control and output, in bytes. The
// band table is bands itself.
int32_t planck_pyro_open(
    uint64_t device, const uint8_t *bands, size_t bands_len, const uint32_t *sizes, size_t sizes_len,
    uint64_t *handle, uint32_t *hr_out
) {
    *handle = 0;
    *hr_out = 0;
    if (!device || sizes_len < 4 || bands_len == 0) {
        return PYRO_ERR_INVALID;
    }
    Pyro *p = (Pyro *)calloc(1, sizeof(Pyro));
    if (!p) {
        return PYRO_ERR_INVALID;
    }
    p->dev = (ID3D11Device *)(uintptr_t)device;
    ID3D11Device_AddRef(p->dev);
    ID3D11Device_GetImmediateContext(p->dev, &p->ctx);
    ID3D11Multithread *mt = NULL;
    if (SUCCEEDED(ID3D11Device_QueryInterface(p->dev, &IID_ID3D11Multithread, (void **)&mt))) {
        ID3D11Multithread_SetMultithreadProtected(mt, TRUE);
        ID3D11Multithread_Release(mt);
    }
    D3D11_BUFFER_DESC cb = {0};
    cb.ByteWidth = PARAMS_SIZE;
    cb.Usage = D3D11_USAGE_DEFAULT;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    HRESULT hr = ID3D11Device_CreateBuffer(p->dev, &cb, NULL, &p->cb);
    D3D11_QUERY_DESC query = {D3D11_QUERY_EVENT, 0};
    if (SUCCEEDED(hr)) hr = ID3D11Device_CreateQuery(p->dev, &query, &p->done);
    if (SUCCEEDED(hr)) hr = raw_buffer(p, BUF_COEF, sizes[0], NULL, 0);
    if (SUCCEEDED(hr)) hr = raw_buffer(p, BUF_BANDS, (uint32_t)bands_len, bands, bands_len);
    if (SUCCEEDED(hr)) hr = raw_buffer(p, BUF_STATS, sizes[1], NULL, 0);
    if (SUCCEEDED(hr)) hr = raw_buffer(p, BUF_RC, sizes[2], NULL, 0);
    if (SUCCEEDED(hr)) hr = raw_buffer(p, BUF_OUT, sizes[3], NULL, 0);
    p->out_size = align16(sizes[3]);
    D3D11_BUFFER_DESC staging = {0};
    staging.ByteWidth = p->out_size;
    staging.Usage = D3D11_USAGE_STAGING;
    staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (SUCCEEDED(hr)) hr = ID3D11Device_CreateBuffer(p->dev, &staging, NULL, &p->staging);
    if (FAILED(hr)) {
        *hr_out = (uint32_t)hr;
        planck_pyro_close((uint64_t)(uintptr_t)p);
        return PYRO_ERR_D3D;
    }
    *handle = (uint64_t)(uintptr_t)p;
    return PYRO_OK;
}

int32_t planck_pyro_shader(uint64_t handle, uint32_t which, const uint8_t *code, size_t code_len, uint32_t *hr_out) {
    Pyro *p = (Pyro *)(uintptr_t)handle;
    if (!p || which >= CS_COUNT || p->cs[which]) {
        return PYRO_ERR_INVALID;
    }
    HRESULT hr = ID3D11Device_CreateComputeShader(p->dev, code, code_len, NULL, &p->cs[which]);
    *hr_out = (uint32_t)hr;
    return SUCCEEDED(hr) ? PYRO_OK : PYRO_ERR_D3D;
}

static HRESULT input_view(Pyro *p, ID3D11Texture2D *tex, ID3D11ShaderResourceView **srv) {
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D_GetDesc(tex, &desc);
    if (!(desc.BindFlags & D3D11_BIND_SHADER_RESOURCE)) {
        if (!p->copy || p->copy_desc.Width != desc.Width || p->copy_desc.Height != desc.Height ||
            p->copy_desc.Format != desc.Format) {
            drop(p->copy);
            p->copy = NULL;
            D3D11_TEXTURE2D_DESC own = desc;
            own.MipLevels = 1;
            own.ArraySize = 1;
            own.SampleDesc.Count = 1;
            own.SampleDesc.Quality = 0;
            own.Usage = D3D11_USAGE_DEFAULT;
            own.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            own.CPUAccessFlags = 0;
            own.MiscFlags = 0;
            HRESULT hr = ID3D11Device_CreateTexture2D(p->dev, &own, NULL, &p->copy);
            if (FAILED(hr)) {
                return hr;
            }
            p->copy_desc = own;
        }
        ID3D11DeviceContext_CopyResource(p->ctx, (ID3D11Resource *)p->copy, (ID3D11Resource *)tex);
        tex = p->copy;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC view = {0};
    view.Format = desc.Format;
    view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    view.Texture2D.MipLevels = 1;
    return ID3D11Device_CreateShaderResourceView(p->dev, (ID3D11Resource *)tex, &view, srv);
}

static void dispatch(Pyro *p, int which, const Params *params, uint32_t x, uint32_t y) {
    ID3D11DeviceContext_CSSetShader(p->ctx, p->cs[which], NULL, 0);
    ID3D11DeviceContext_UpdateSubresource(p->ctx, (ID3D11Resource *)p->cb, 0, NULL, params, 0, 0);
    ID3D11DeviceContext_Dispatch(p->ctx, x ? x : 1, y ? y : 1, 1);
}

// params is a whole Params block for the convert pass. passes holds 7 words for
// each transform pass: input offset, width, height and four output offsets.
// payload gets the coded records, words says how many 32-bit words they are.
int32_t planck_pyro_encode(
    uint64_t handle, uint64_t texture, const uint8_t *params, size_t params_len,
    const uint32_t *passes, size_t passes_len, uint32_t groups_x, uint32_t groups_y, uint32_t header_bytes,
    uint8_t *payload, size_t payload_cap, uint32_t *words, uint32_t *hr_out
) {
    Pyro *p = (Pyro *)(uintptr_t)handle;
    *words = 0;
    *hr_out = 0;
    if (!p || !texture || params_len != sizeof(Params) || sizeof(Params) != PARAMS_SIZE || passes_len % 7 != 0) {
        return PYRO_ERR_INVALID;
    }
    for (int i = 0; i < CS_COUNT; i++) {
        if (!p->cs[i]) {
            return PYRO_ERR_INVALID;
        }
    }
    Params v;
    memcpy(&v, params, sizeof(v));
    ID3D11ShaderResourceView *srv = NULL;
    HRESULT hr = input_view(p, (ID3D11Texture2D *)(uintptr_t)texture, &srv);
    if (FAILED(hr)) {
        *hr_out = (uint32_t)hr;
        return PYRO_ERR_D3D;
    }
    const UINT zero[4] = {0, 0, 0, 0};
    ID3D11DeviceContext_ClearUnorderedAccessViewUint(p->ctx, p->uav[BUF_RC], zero);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(p->ctx, 0, BUF_COUNT, p->uav, NULL);
    ID3D11DeviceContext_CSSetShaderResources(p->ctx, 0, 1, &srv);
    ID3D11DeviceContext_CSSetConstantBuffers(p->ctx, 0, 1, &p->cb);

    dispatch(p, CS_CONVERT, &v, ((uint32_t)v.chroma_w + 15u) / 16u, ((uint32_t)v.chroma_h + 15u) / 16u);
    for (size_t i = 0; i < passes_len; i += 7) {
        v.in_off = passes[i];
        v.plane_w = (int32_t)passes[i + 1];
        v.plane_h = (int32_t)passes[i + 2];
        memcpy(v.out_off, passes + i + 3, sizeof(v.out_off));
        dispatch(p, CS_DWT, &v, (passes[i + 1] + 31u) / 32u, (passes[i + 2] + 31u) / 32u);
    }
    v.groups_x = groups_x;
    dispatch(p, CS_ANALYZE, &v, groups_x, groups_y);
    dispatch(p, CS_FINALIZE, &v, 1, 1);
    dispatch(p, CS_PACK, &v, groups_x, groups_y);

    ID3D11UnorderedAccessView *no_uav[BUF_COUNT] = {0};
    ID3D11ShaderResourceView *no_srv = NULL;
    ID3D11DeviceContext_CSSetUnorderedAccessViews(p->ctx, 0, BUF_COUNT, no_uav, NULL);
    ID3D11DeviceContext_CSSetShaderResources(p->ctx, 0, 1, &no_srv);
    drop(srv);

    uint32_t copied = header_bytes + 4u * v.budget_words + 64u;
    if (copied > p->out_size) {
        copied = p->out_size;
    }
    D3D11_BOX box = {0, 0, 0, copied, 1, 1};
    ID3D11DeviceContext_CopySubresourceRegion(
        p->ctx, (ID3D11Resource *)p->staging, 0, 0, 0, 0, (ID3D11Resource *)p->buf[BUF_OUT], 0, &box);
    ID3D11DeviceContext_End(p->ctx, (ID3D11Asynchronous *)p->done);
    ID3D11DeviceContext_Flush(p->ctx);
    BOOL done = FALSE;
    while ((hr = ID3D11DeviceContext_GetData(
                p->ctx, (ID3D11Asynchronous *)p->done, &done, sizeof(done), D3D11_ASYNC_GETDATA_DONOTFLUSH)) == S_FALSE) {
        SwitchToThread();
    }
    D3D11_MAPPED_SUBRESOURCE map = {0};
    if (SUCCEEDED(hr)) {
        hr = ID3D11DeviceContext_Map(p->ctx, (ID3D11Resource *)p->staging, 0, D3D11_MAP_READ, 0, &map);
    }
    if (FAILED(hr)) {
        *hr_out = (uint32_t)hr;
        return PYRO_ERR_D3D;
    }
    int32_t rc = PYRO_OK;
    memcpy(words, map.pData, sizeof(*words));
    uint64_t bytes = (uint64_t)*words * 4u;
    if (header_bytes + bytes > copied || bytes > payload_cap) {
        rc = PYRO_ERR_BUDGET;
    } else {
        memcpy(payload, (const uint8_t *)map.pData + header_bytes, (size_t)bytes);
    }
    ID3D11DeviceContext_Unmap(p->ctx, (ID3D11Resource *)p->staging, 0);
    return rc;
}
