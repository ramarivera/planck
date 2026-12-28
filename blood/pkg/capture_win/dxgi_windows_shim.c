// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Native Windows C11 shim for `planck.capture_win`: exact integer QPC clock,
// GDI DEVMODEW lookup, DXGI Desktop Duplication acquire/dirty-rects/release,
// and D3D11 staging readback under `#ifdef _WIN32`.

#include "dxgi_shim.h"

#ifdef _WIN32

#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <dxgi1_2.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static INIT_ONCE g_qpc_once = INIT_ONCE_STATIC_INIT;
static int64_t g_qpc_freq = 0;

static BOOL CALLBACK init_qpc_freq_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    LARGE_INTEGER f;
    f.QuadPart = 0;
    if (QueryPerformanceFrequency(&f) && f.QuadPart > 0) {
        g_qpc_freq = f.QuadPart;
    }
    return TRUE;
}

static int64_t get_qpc_freq(void) {
    InitOnceExecuteOnce(&g_qpc_once, init_qpc_freq_cb, NULL, NULL);
    return g_qpc_freq;
}

// Exact integer conversion from QPC ticks to nanoseconds without float
// precision loss or 64-bit multiplication overflow.
static uint64_t ticks_to_ns_exact(int64_t ticks, int64_t freq) {
    if (ticks <= 0 || freq <= 0) {
        return 0;
    }
    uint64_t t = (uint64_t)ticks;
    uint64_t f = (uint64_t)freq;
    uint64_t sec = t / f;
    uint64_t rem = t % f;
    const uint64_t NS_PER_SEC = 1000000000ull;
    // Compute (rem * 1_000_000_000) / f safely even if rem * 1e9 could exceed 2^64.
    uint64_t frac_ns = 0;
    if (rem <= UINT64_MAX / NS_PER_SEC) {
        frac_ns = (rem * NS_PER_SEC) / f;
    } else {
        // Long-division split in 10^6 and 10^3 steps.
        uint64_t q1 = (rem * 1000ull) / f;
        uint64_t r1 = (rem * 1000ull) % f;
        uint64_t q2 = (r1 * 1000ull) / f;
        uint64_t r2 = (r1 * 1000ull) % f;
        uint64_t q3 = (r2 * 1000ull) / f;
        frac_ns = q1 * 1000000ull + q2 * 1000ull + q3;
    }
    return sec * NS_PER_SEC + frac_ns;
}

static int utf8_to_wide(const uint8_t *src, size_t src_len, wchar_t *dst, int dst_cap) {
    if (!dst || dst_cap <= 0 || src_len > (size_t)INT_MAX) {
        return -1;
    }
    if (!src || src_len == 0) {
        dst[0] = L'\0';
        return 0;
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)src, (int)src_len, dst, dst_cap - 1);
    if (n <= 0) {
        return -1;
    }
    dst[n] = L'\0';
    return n;
}

static int32_t map_dxgi_hr(HRESULT hr, uint32_t *hr_out) {
    if (hr_out) {
        *hr_out = (uint32_t)hr;
    }
    if (SUCCEEDED(hr)) {
        return PLANCK_DXGI_OK;
    }
    switch ((uint32_t)hr) {
    case 0x887a0027u: return PLANCK_DXGI_ERR_TIMEOUT;
    case 0x887a0026u:
    case 0x887a0001u:
        return PLANCK_DXGI_ERR_ACCESS_LOST;
    default:
        return PLANCK_DXGI_ERR_OS;
    }
}

int32_t planck_dxgi_is_windows(void) {
    return 1;
}

int32_t planck_dxgi_qpc_freq(int64_t *freq_out) {
    if (!freq_out) {
        return PLANCK_DXGI_ERR_INVALID_ARG;
    }
    int64_t f = get_qpc_freq();
    *freq_out = f;
    return f > 0 ? PLANCK_DXGI_OK : PLANCK_DXGI_ERR_OS;
}

int32_t planck_dxgi_qpc_now_ns(uint64_t *ns_out) {
    if (!ns_out) {
        return PLANCK_DXGI_ERR_INVALID_ARG;
    }
    int64_t f = get_qpc_freq();
    LARGE_INTEGER now;
    now.QuadPart = 0;
    if (f <= 0 || !QueryPerformanceCounter(&now)) {
        *ns_out = 0;
        return PLANCK_DXGI_ERR_OS;
    }
    *ns_out = ticks_to_ns_exact(now.QuadPart, f);
    return PLANCK_DXGI_OK;
}

int32_t planck_dxgi_qpc_ticks_to_ns(int64_t ticks, uint64_t *ns_out) {
    if (!ns_out) {
        return PLANCK_DXGI_ERR_INVALID_ARG;
    }
    int64_t f = get_qpc_freq();
    if (f <= 0) {
        *ns_out = 0;
        return PLANCK_DXGI_ERR_OS;
    }
    *ns_out = ticks_to_ns_exact(ticks, f);
    return PLANCK_DXGI_OK;
}

int32_t planck_dxgi_gdi_mode(
    const uint8_t *gdi_name,
    size_t gdi_len,
    int32_t *x_out,
    int32_t *y_out,
    uint32_t *w_out,
    uint32_t *h_out,
    uint32_t *hz_out,
    uint32_t *winerr_out
) {
    if (!gdi_name || gdi_len == 0) {
        return PLANCK_DXGI_ERR_INVALID_ARG;
    }
    wchar_t wname[64];
    if (utf8_to_wide(gdi_name, gdi_len, wname, 64) < 0) {
        return PLANCK_DXGI_ERR_INVALID_ARG;
    }
    DEVMODEW dm;
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(wname, ENUM_CURRENT_SETTINGS, &dm)) {
        if (winerr_out) {
            *winerr_out = GetLastError();
        }
        return PLANCK_DXGI_ERR_OS;
    }
    if (dm.dmPelsWidth == 0 || dm.dmPelsHeight == 0) {
        return PLANCK_DXGI_ERR_OS;
    }
    if (x_out) {
        *x_out = (int32_t)dm.dmPosition.x;
    }
    if (y_out) {
        *y_out = (int32_t)dm.dmPosition.y;
    }
    if (w_out) {
        *w_out = (uint32_t)dm.dmPelsWidth;
    }
    if (h_out) {
        *h_out = (uint32_t)dm.dmPelsHeight;
    }
    if (hz_out) {
        *hz_out = (uint32_t)dm.dmDisplayFrequency;
    }
    return PLANCK_DXGI_OK;
}

int32_t planck_dxgi_acquire_frame(
    uint64_t dup,
    uint32_t timeout_ms,
    int64_t *last_present_qpc_out,
    int64_t *last_mouse_qpc_out,
    uint32_t *accum_frames_out,
    int32_t *ptr_visible_out,
    int32_t *ptr_x_out,
    int32_t *ptr_y_out,
    uint64_t *res_out,
    uint64_t *tex_out,
    int32_t *dirty_xywh_out,
    size_t dirty_xywh_cap,
    size_t *dirty_rects_out,
    uint32_t *hr_out
) {
    if (dup == 0 || !res_out || !tex_out) {
        return PLANCK_DXGI_ERR_INVALID_ARG;
    }
    *res_out = 0;
    *tex_out = 0;
    if (dirty_rects_out) {
        *dirty_rects_out = 0;
    }
    IDXGIOutputDuplication *d = (IDXGIOutputDuplication *)(uintptr_t)dup;
    DXGI_OUTDUPL_FRAME_INFO info;
    memset(&info, 0, sizeof(info));
    IDXGIResource *res = NULL;
    HRESULT hr = IDXGIOutputDuplication_AcquireNextFrame(d, timeout_ms, &info, &res);
    if (FAILED(hr)) {
        if (res) {
            IDXGIResource_Release(res);
        }
        return map_dxgi_hr(hr, hr_out);
    }
    if (last_present_qpc_out) {
        *last_present_qpc_out = info.LastPresentTime.QuadPart;
    }
    if (last_mouse_qpc_out) {
        *last_mouse_qpc_out = info.LastMouseUpdateTime.QuadPart;
    }
    if (accum_frames_out) {
        *accum_frames_out = info.AccumulatedFrames;
    }
    if (ptr_visible_out) {
        *ptr_visible_out = info.PointerPosition.Visible ? 1 : 0;
    }
    if (ptr_x_out) {
        *ptr_x_out = (int32_t)info.PointerPosition.Position.x;
    }
    if (ptr_y_out) {
        *ptr_y_out = (int32_t)info.PointerPosition.Position.y;
    }
    *res_out = (uint64_t)(uintptr_t)res;

    // Only query texture and dirty rects when the compositor presented an image.
    if (info.LastPresentTime.QuadPart != 0 && res != NULL) {
        ID3D11Texture2D *tex = NULL;
        hr = IDXGIResource_QueryInterface(res, &IID_ID3D11Texture2D, (void **)&tex);
        if (FAILED(hr) || !tex) {
            IDXGIResource_Release(res);
            *res_out = 0;
            IDXGIOutputDuplication_ReleaseFrame(d);
            return map_dxgi_hr(hr, hr_out);
        }
        *tex_out = (uint64_t)(uintptr_t)tex;

        if (dirty_xywh_out && dirty_xywh_cap >= 4 && dirty_rects_out && info.TotalMetadataBufferSize > 0) {
            size_t max_rects = dirty_xywh_cap / 4;
            if (max_rects > (size_t)(UINT_MAX / sizeof(RECT))) {
                max_rects = (size_t)(UINT_MAX / sizeof(RECT));
            }
            RECT *rects = (RECT *)malloc(max_rects * sizeof(RECT));
            if (rects) {
                UINT req_bytes = 0;
                HRESULT dhr = IDXGIOutputDuplication_GetFrameDirtyRects(
                    d, (UINT)(max_rects * sizeof(RECT)), rects, &req_bytes
                );
                if (SUCCEEDED(dhr)) {
                    size_t n = (size_t)(req_bytes / sizeof(RECT));
                    if (n > max_rects) {
                        n = max_rects;
                    }
                    for (size_t i = 0; i < n; i++) {
                        dirty_xywh_out[i * 4 + 0] = (int32_t)rects[i].left;
                        dirty_xywh_out[i * 4 + 1] = (int32_t)rects[i].top;
                        dirty_xywh_out[i * 4 + 2] = (int32_t)(rects[i].right - rects[i].left);
                        dirty_xywh_out[i * 4 + 3] = (int32_t)(rects[i].bottom - rects[i].top);
                    }
                    *dirty_rects_out = n;
                }
                free(rects);
            }
        }
    }
    return map_dxgi_hr(S_OK, hr_out);
}

int32_t planck_dxgi_release_frame(
    uint64_t dup,
    uint64_t tex,
    uint64_t res,
    uint32_t *hr_out
) {
    if (tex != 0) {
        IUnknown_Release((IUnknown *)(uintptr_t)tex);
    }
    if (res != 0) {
        IUnknown_Release((IUnknown *)(uintptr_t)res);
    }
    if (dup == 0) {
        if (hr_out) {
            *hr_out = 0;
        }
        return PLANCK_DXGI_OK;
    }
    IDXGIOutputDuplication *d = (IDXGIOutputDuplication *)(uintptr_t)dup;
    HRESULT hr = IDXGIOutputDuplication_ReleaseFrame(d);
    if ((uint32_t)hr == 0x887a0001u) {
        // DXGI_ERROR_INVALID_CALL on a lost duplication: no frame to release.
        return map_dxgi_hr(S_OK, hr_out);
    }
    return map_dxgi_hr(hr, hr_out);
}

int32_t planck_dxgi_copy_staging(
    uint64_t ctx,
    uint64_t dst_staging,
    uint64_t src_tex,
    uint32_t width_bytes,
    uint32_t height,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint32_t *hr_out
) {
    if (ctx == 0 || dst_staging == 0 || src_tex == 0 || !out_buf || !out_len) {
        return PLANCK_DXGI_ERR_INVALID_ARG;
    }
    *out_len = 0;
    uint64_t total = (uint64_t)width_bytes * (uint64_t)height;
    if (total > out_cap) {
        return PLANCK_DXGI_ERR_INVALID_ARG;
    }
    ID3D11DeviceContext *c = (ID3D11DeviceContext *)(uintptr_t)ctx;
    ID3D11Resource *dst = (ID3D11Resource *)(uintptr_t)dst_staging;
    ID3D11Resource *src = (ID3D11Resource *)(uintptr_t)src_tex;
    ID3D11DeviceContext_CopyResource(c, dst, src);
    D3D11_MAPPED_SUBRESOURCE mapped;
    memset(&mapped, 0, sizeof(mapped));
    HRESULT hr = ID3D11DeviceContext_Map(c, dst, 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) {
        return map_dxgi_hr(hr, hr_out);
    }
    if (!mapped.pData || mapped.RowPitch < width_bytes) {
        ID3D11DeviceContext_Unmap(c, dst, 0);
        return PLANCK_DXGI_ERR_OS;
    }
    const uint8_t *src_bytes = (const uint8_t *)mapped.pData;
    for (uint32_t y = 0; y < height; y++) {
        memcpy(out_buf + (size_t)y * (size_t)width_bytes, src_bytes + (size_t)y * (size_t)mapped.RowPitch, width_bytes);
    }
    ID3D11DeviceContext_Unmap(c, dst, 0);
    *out_len = (size_t)total;
    return map_dxgi_hr(S_OK, hr_out);
}

int32_t planck_dxgi_save_frame(uint64_t source, uint64_t *saved) {
    if (!source || !saved) return PLANCK_DXGI_ERR_INVALID_ARG;
    ID3D11Texture2D *src = (ID3D11Texture2D *)(uintptr_t)source;
    ID3D11Texture2D *dst = (ID3D11Texture2D *)(uintptr_t)*saved;
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D_GetDesc(src, &desc);
    ID3D11Device *device = NULL;
    ID3D11Texture2D_GetDevice(src, &device);
    if (dst) {
        D3D11_TEXTURE2D_DESC old;
        ID3D11Texture2D_GetDesc(dst, &old);
        if (old.Width != desc.Width || old.Height != desc.Height || old.Format != desc.Format) {
            ID3D11Texture2D_Release(dst);
            *saved = 0;
            dst = NULL;
        }
    }
    if (!dst) {
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.CPUAccessFlags = 0;
        desc.MiscFlags = 0;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        HRESULT hr = ID3D11Device_CreateTexture2D(device, &desc, NULL, &dst);
        if (FAILED(hr)) {
            ID3D11Device_Release(device);
            return (int32_t)hr;
        }
        *saved = (uint64_t)(uintptr_t)dst;
    }
    ID3D11DeviceContext *ctx = NULL;
    ID3D11Device_GetImmediateContext(device, &ctx);
    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)dst, (ID3D11Resource *)src);
    ID3D11DeviceContext_Release(ctx);
    ID3D11Device_Release(device);
    return 0;
}

#else

#include "dxgi_stub.c"

#endif
