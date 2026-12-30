// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.

// PyroWave decoding on Direct3D 11 compute (port of pkg/pyrowave/{d3d11,decoder}_windows.go).
// It is here because the viewer holds this package's native calls wherever it decodes.
// planck.pyrowave_d3d11 owns the kernels, the plan, the parameters and the parser.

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

enum { PYRO_OK = 0, PYRO_ERR_INVALID = -1, PYRO_ERR_D3D = -2 };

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

static void drop(void *unknown) {
    if (unknown) {
        IUnknown_Release((IUnknown *)unknown);
    }
}

static uint32_t align16(uint32_t n) { return (n + 15u) & ~15u; }

// A buffer of size bytes with a raw view over all of it, filled from init if there is any.
static HRESULT raw_buffer(
    ID3D11Device *dev, uint32_t size, const uint8_t *init, size_t init_len,
    ID3D11Buffer **buf, ID3D11UnorderedAccessView **uav
) {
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
        hr = ID3D11Device_CreateBuffer(dev, &desc, &sub, buf);
        free(data);
    } else {
        hr = ID3D11Device_CreateBuffer(dev, &desc, NULL, buf);
    }
    if (FAILED(hr)) {
        return hr;
    }
    D3D11_UNORDERED_ACCESS_VIEW_DESC view = {0};
    view.Format = DXGI_FORMAT_R32_TYPELESS;
    view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    view.Buffer.NumElements = desc.ByteWidth / 4u;
    view.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    return ID3D11Device_CreateUnorderedAccessView(dev, (ID3D11Resource *)*buf, &view, uav);
}

// The parameter buffer and the query that says when the GPU is done. Another thread may use
// the immediate context too.
static HRESULT open_context(ID3D11Device *dev, ID3D11DeviceContext **ctx, ID3D11Buffer **cb, ID3D11Query **done) {
    ID3D11Device_GetImmediateContext(dev, ctx);
    ID3D11Multithread *mt = NULL;
    if (SUCCEEDED(ID3D11Device_QueryInterface(dev, &IID_ID3D11Multithread, (void **)&mt))) {
        ID3D11Multithread_SetMultithreadProtected(mt, TRUE);
        ID3D11Multithread_Release(mt);
    }
    D3D11_BUFFER_DESC desc = {0};
    desc.ByteWidth = PARAMS_SIZE;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    HRESULT hr = ID3D11Device_CreateBuffer(dev, &desc, NULL, cb);
    D3D11_QUERY_DESC query = {D3D11_QUERY_EVENT, 0};
    return SUCCEEDED(hr) ? ID3D11Device_CreateQuery(dev, &query, done) : hr;
}

static void dispatch(
    ID3D11DeviceContext *ctx, ID3D11Buffer *cb, ID3D11ComputeShader *cs, const Params *params, uint32_t x, uint32_t y
) {
    ID3D11DeviceContext_CSSetShader(ctx, cs, NULL, 0);
    ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)cb, 0, NULL, params, 0, 0);
    ID3D11DeviceContext_Dispatch(ctx, x ? x : 1, y ? y : 1, 1);
}

// Waits for everything submitted so far.
static HRESULT wait_done(ID3D11DeviceContext *ctx, ID3D11Query *done) {
    ID3D11DeviceContext_End(ctx, (ID3D11Asynchronous *)done);
    ID3D11DeviceContext_Flush(ctx);
    BOOL ready = FALSE;
    HRESULT hr;
    while ((hr = ID3D11DeviceContext_GetData(
                ctx, (ID3D11Asynchronous *)done, &ready, sizeof(ready), D3D11_ASYNC_GETDATA_DONOTFLUSH)) == S_FALSE) {
        SwitchToThread();
    }
    return hr;
}


// Shader order shared with planck.pyrowave_d3d11.Decoder.
enum { CS_CLEAR = 0, CS_DEQUANT, CS_IDWT, CS_RGB, CS_COUNT };
// Buffer order as the kernels' registers u0 to u3. The picture is u4.
enum { BUF_COEF = 0, BUF_BANDS, BUF_RECS, BUF_UP, BUF_COUNT };
// planck.pyrowave.OUTPUT_POOL: a picture stays whole while the next two are decoded.
enum { POOL = 3 };

typedef struct {
    ID3D11Device *dev;
    ID3D11DeviceContext *ctx;
    ID3D11Buffer *cb;
    ID3D11Query *done;
    ID3D11Buffer *buf[BUF_COUNT];
    ID3D11UnorderedAccessView *uav[BUF_COUNT];
    ID3D11ComputeShader *cs[CS_COUNT];
    ID3D11Texture2D *out[POOL];
    ID3D11UnorderedAccessView *out_uav[POOL];
    ID3D11Texture2D *staging;
    uint32_t next, recs_size, up_size;
} PyroDec;

void planck_d3d11_dec_pyro_close(uint64_t handle) {
    PyroDec *p = (PyroDec *)(uintptr_t)handle;
    if (!p) {
        return;
    }
    for (int i = 0; i < POOL; i++) {
        drop(p->out_uav[i]);
        drop(p->out[i]);
    }
    for (int i = 0; i < BUF_COUNT; i++) {
        drop(p->uav[i]);
        drop(p->buf[i]);
    }
    for (int i = 0; i < CS_COUNT; i++) {
        drop(p->cs[i]);
    }
    drop(p->staging);
    drop(p->done);
    drop(p->cb);
    drop(p->ctx);
    drop(p->dev);
    free(p);
}

static HRESULT picture(PyroDec *p, int i, uint32_t width, uint32_t height, DXGI_FORMAT format) {
    D3D11_TEXTURE2D_DESC desc = {0};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    HRESULT hr = ID3D11Device_CreateTexture2D(p->dev, &desc, NULL, &p->out[i]);
    if (FAILED(hr)) {
        return hr;
    }
    D3D11_UNORDERED_ACCESS_VIEW_DESC view = {0};
    view.Format = format;
    view.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    return ID3D11Device_CreateUnorderedAccessView(p->dev, (ID3D11Resource *)p->out[i], &view, &p->out_uav[i]);
}

// sizes: coefficients, records and coded picture, in bytes.
int32_t planck_d3d11_dec_pyro_open(
    uint64_t device, uint32_t width, uint32_t height, uint32_t ten_bit, const uint8_t *bands, size_t bands_len,
    const uint32_t *sizes, size_t sizes_len, uint64_t *handle, uint32_t *hr_out
) {
    *handle = 0;
    *hr_out = 0;
    if (!device || !width || !height || sizes_len < 3 || bands_len == 0) {
        return PYRO_ERR_INVALID;
    }
    PyroDec *p = (PyroDec *)calloc(1, sizeof(PyroDec));
    if (!p) {
        return PYRO_ERR_INVALID;
    }
    p->dev = (ID3D11Device *)(uintptr_t)device;
    ID3D11Device_AddRef(p->dev);
    // The kernels are cs_5_0.
    if (ID3D11Device_GetFeatureLevel(p->dev) < D3D_FEATURE_LEVEL_11_0) {
        *hr_out = (uint32_t)DXGI_ERROR_UNSUPPORTED;
        planck_d3d11_dec_pyro_close((uint64_t)(uintptr_t)p);
        return PYRO_ERR_D3D;
    }
    HRESULT hr = open_context(p->dev, &p->ctx, &p->cb, &p->done);
    if (SUCCEEDED(hr)) hr = raw_buffer(p->dev, sizes[0], NULL, 0, &p->buf[BUF_COEF], &p->uav[BUF_COEF]);
    if (SUCCEEDED(hr)) hr = raw_buffer(p->dev, (uint32_t)bands_len, bands, bands_len, &p->buf[BUF_BANDS], &p->uav[BUF_BANDS]);
    if (SUCCEEDED(hr)) hr = raw_buffer(p->dev, sizes[1], NULL, 0, &p->buf[BUF_RECS], &p->uav[BUF_RECS]);
    if (SUCCEEDED(hr)) hr = raw_buffer(p->dev, sizes[2], NULL, 0, &p->buf[BUF_UP], &p->uav[BUF_UP]);
    p->recs_size = align16(sizes[1]);
    p->up_size = align16(sizes[2]);
    for (int i = 0; i < POOL && SUCCEEDED(hr); i++) {
        hr = picture(p, i, width, height, ten_bit ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM);
    }
    if (FAILED(hr)) {
        *hr_out = (uint32_t)hr;
        planck_d3d11_dec_pyro_close((uint64_t)(uintptr_t)p);
        return PYRO_ERR_D3D;
    }
    *handle = (uint64_t)(uintptr_t)p;
    return PYRO_OK;
}

int32_t planck_d3d11_dec_pyro_shader(uint64_t handle, uint32_t which, const uint8_t *code, size_t code_len, uint32_t *hr_out) {
    PyroDec *p = (PyroDec *)(uintptr_t)handle;
    if (!p || which >= CS_COUNT || p->cs[which]) {
        return PYRO_ERR_INVALID;
    }
    HRESULT hr = ID3D11Device_CreateComputeShader(p->dev, code, code_len, NULL, &p->cs[which]);
    *hr_out = (uint32_t)hr;
    return SUCCEEDED(hr) ? PYRO_OK : PYRO_ERR_D3D;
}

static void upload(PyroDec *p, int which, const uint8_t *data, uint32_t len) {
    D3D11_BOX box = {0, 0, 0, len, 1, 1};
    ID3D11DeviceContext_UpdateSubresource(p->ctx, (ID3D11Resource *)p->buf[which], 0, &box, data, 0, 0);
}

// data is the coded picture's records back to back, and recs says where each is. Both are empty
// when nothing of it arrived. params is a whole Params block. passes holds 7 words for each
// inverse transform, coarsest first: output offset, width, height and four input offsets.
// Returns before the GPU is done: whatever uses the texture on this context comes after it.
int32_t planck_d3d11_dec_pyro_decode(
    uint64_t handle, const uint8_t *data, size_t data_len, const uint8_t *recs, size_t recs_len,
    const uint8_t *params, size_t params_len, uint32_t coded, const uint32_t *passes, size_t passes_len,
    uint64_t *texture
) {
    PyroDec *p = (PyroDec *)(uintptr_t)handle;
    *texture = 0;
    if (!p || params_len != sizeof(Params) || passes_len % 7 != 0 || data_len > p->up_size || recs_len > p->recs_size ||
        data_len % 4 != 0 || recs_len % 16 != 0 || (data_len == 0) != (recs_len == 0)) {
        return PYRO_ERR_INVALID;
    }
    for (int i = 0; i < CS_COUNT; i++) {
        if (!p->cs[i]) {
            return PYRO_ERR_INVALID;
        }
    }
    if (data_len > 0) {
        upload(p, BUF_UP, data, (uint32_t)data_len);
        upload(p, BUF_RECS, recs, (uint32_t)recs_len);
    }
    uint32_t slot = p->next;
    p->next = (slot + 1) % POOL;
    ID3D11UnorderedAccessView *uavs[BUF_COUNT + 1];
    memcpy(uavs, p->uav, sizeof(p->uav));
    uavs[BUF_COUNT] = p->out_uav[slot];
    ID3D11ShaderResourceView *no_srv = NULL;
    ID3D11DeviceContext_CSSetShaderResources(p->ctx, 0, 1, &no_srv);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(p->ctx, 0, BUF_COUNT + 1, uavs, NULL);
    ID3D11DeviceContext_CSSetConstantBuffers(p->ctx, 0, 1, &p->cb);

    Params base, v;
    memcpy(&base, params, sizeof(base));
    v = base;
    // Lost records stay zero, so clear every coded coefficient first.
    uint32_t groups = ((coded + 3u) / 4u + 255u) / 256u;
    v.groups_x = groups > 256u ? 256u : groups;
    v.out_off[0] = coded;
    dispatch(p->ctx, p->cb, p->cs[CS_CLEAR], &v, v.groups_x, groups > 256u ? (groups + 255u) / 256u : 1u);
    if (recs_len > 0) {
        groups = (uint32_t)(recs_len / 16);
        v.groups_x = groups > 256u ? 256u : groups;
        v.total_blocks = groups;
        dispatch(p->ctx, p->cb, p->cs[CS_DEQUANT], &v, v.groups_x, groups > 256u ? (groups + 255u) / 256u : 1u);
    }
    for (size_t i = 0; i < passes_len; i += 7) {
        v.in_off = passes[i];
        v.plane_w = (int32_t)passes[i + 1];
        v.plane_h = (int32_t)passes[i + 2];
        memcpy(v.out_off, passes + i + 3, sizeof(v.out_off));
        dispatch(p->ctx, p->cb, p->cs[CS_IDWT], &v, (passes[i + 1] + 31u) / 32u, (passes[i + 2] + 31u) / 32u);
    }
    dispatch(p->ctx, p->cb, p->cs[CS_RGB], &base, ((uint32_t)base.image_w + 15u) / 16u, ((uint32_t)base.image_h + 15u) / 16u);

    ID3D11UnorderedAccessView *no_uav[BUF_COUNT + 1] = {0};
    ID3D11DeviceContext_CSSetUnorderedAccessViews(p->ctx, 0, BUF_COUNT + 1, no_uav, NULL);
    ID3D11DeviceContext_Flush(p->ctx);
    *texture = (uint64_t)(uintptr_t)p->out[slot];
    return PYRO_OK;
}

int32_t planck_d3d11_dec_pyro_wait(uint64_t handle) {
    PyroDec *p = (PyroDec *)(uintptr_t)handle;
    if (!p) {
        return PYRO_ERR_INVALID;
    }
    return SUCCEEDED(wait_done(p->ctx, p->done)) ? PYRO_OK : PYRO_ERR_D3D;
}

// Copies a decoded picture out as opaque RGBA, 8 bits each.
int32_t planck_d3d11_dec_pyro_read(uint64_t handle, uint64_t texture, uint8_t *out, size_t cap, uint32_t *hr_out) {
    PyroDec *p = (PyroDec *)(uintptr_t)handle;
    *hr_out = 0;
    int slot = 0;
    while (p && slot < POOL && (uint64_t)(uintptr_t)p->out[slot] != texture) {
        slot++;
    }
    if (!p || slot == POOL) {
        return PYRO_ERR_INVALID;
    }
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D_GetDesc(p->out[slot], &desc);
    if (cap / 4u / desc.Height < desc.Width) {
        return PYRO_ERR_INVALID;
    }
    HRESULT hr = S_OK;
    if (!p->staging) {
        D3D11_TEXTURE2D_DESC own = desc;
        own.Usage = D3D11_USAGE_STAGING;
        own.BindFlags = 0;
        own.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        hr = ID3D11Device_CreateTexture2D(p->dev, &own, NULL, &p->staging);
    }
    D3D11_MAPPED_SUBRESOURCE map = {0};
    if (SUCCEEDED(hr)) {
        ID3D11DeviceContext_CopyResource(p->ctx, (ID3D11Resource *)p->staging, (ID3D11Resource *)p->out[slot]);
        hr = ID3D11DeviceContext_Map(p->ctx, (ID3D11Resource *)p->staging, 0, D3D11_MAP_READ, 0, &map);
    }
    if (FAILED(hr)) {
        *hr_out = (uint32_t)hr;
        return PYRO_ERR_D3D;
    }
    int ten = desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM;
    for (uint32_t y = 0; y < desc.Height; y++) {
        const uint32_t *row = (const uint32_t *)(const void *)((const uint8_t *)map.pData + (size_t)map.RowPitch * y);
        for (uint32_t x = 0; x < desc.Width; x++, out += 4) {
            uint32_t v = row[x];
            for (int c = 0; c < 3; c++) {
                out[c] = ten ? (uint8_t)(((v >> (10 * c) & 1023u) * 255u + 511u) / 1023u) : (uint8_t)(v >> (16 - 8 * c));
            }
            out[3] = 255;
        }
    }
    ID3D11DeviceContext_Unmap(p->ctx, (ID3D11Resource *)p->staging, 0);
    return PYRO_OK;
}
