// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Native Windows C11 shim for `planck.win`.
// Implements Win32, COM, DXGI, D3D11, D3DCompile, DisplayConfig SDR white,
// desktop/DPI thread switching, MMCSS/EcoQoS, non-activating animator window,
// and Windows Service Manager / ACL helpers under `#ifdef _WIN32`.

#include "win_shim.h"

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <avrt.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dwmapi.h>
#include <dxgi.h>
#include <dxgi1_2.h>
#include <dxgi1_5.h>
#include <dxgi1_6.h>
#include <sddl.h>
#include <aclapi.h>
#include <shlobj.h>
#include <wtsapi32.h>
#include <stdlib.h>
#include <string.h>

static int utf8_to_wide(const uint8_t *src, size_t src_len, wchar_t *dst, int dst_cap) {
    if (!dst || dst_cap <= 0) return -1;
    if (!src || src_len == 0) {
        dst[0] = L'\0';
        return 0;
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)src, (int)src_len, dst, dst_cap - 1);
    if (n <= 0) return -1;
    dst[n] = L'\0';
    return n;
}

static size_t wide_to_utf8(const wchar_t *src, uint8_t *dst, size_t dst_cap) {
    if (!src || !dst || dst_cap == 0) return 0;
    int n = WideCharToMultiByte(CP_UTF8, 0, src, -1, (char *)dst, (int)dst_cap, NULL, NULL);
    if (n <= 1) return 0;
    return (size_t)(n - 1);
}

static int32_t map_hr(HRESULT hr, uint32_t *hr_out) {
    if (hr_out) *hr_out = (uint32_t)hr;
    if (SUCCEEDED(hr)) return PLANCK_WIN_OK;
    switch ((uint32_t)hr) {
    case 0x887a0002u: return PLANCK_WIN_ERR_NOT_FOUND;
    case 0x887a0027u: return PLANCK_WIN_ERR_TIMEOUT;
    case 0x887a0026u: return PLANCK_WIN_ERR_ACCESS_LOST;
    case 0x887a0004u: return PLANCK_WIN_ERR_UNSUPPORTED_OP;
    case 0x80070005u: return PLANCK_WIN_ERR_ACCESS_DENIED;
    default: return PLANCK_WIN_ERR_OS;
    }
}

int32_t planck_win_is_windows(void) {
    return 1;
}

int32_t planck_win_com_add_ref(uint64_t obj) {
    if (obj == 0) return PLANCK_WIN_ERR_INVALID_ARG;
    IUnknown *u = (IUnknown *)(uintptr_t)obj;
    IUnknown_AddRef(u);
    return PLANCK_WIN_OK;
}

int32_t planck_win_com_release(uint64_t obj) {
    if (obj == 0) return PLANCK_WIN_OK;
    IUnknown *u = (IUnknown *)(uintptr_t)obj;
    IUnknown_Release(u);
    return PLANCK_WIN_OK;
}

int32_t planck_win_dxgi_create_factory(uint64_t *factory_out, uint32_t *hr_out) {
    if (!factory_out) return PLANCK_WIN_ERR_INVALID_ARG;
    IDXGIFactory1 *f = NULL;
    HRESULT hr = CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&f);
    *factory_out = (uint64_t)(uintptr_t)f;
    return map_hr(hr, hr_out);
}

int32_t planck_win_dxgi_enum_adapters1(uint64_t factory, uint32_t idx, uint64_t *adapter_out, uint32_t *hr_out) {
    if (factory == 0 || !adapter_out) return PLANCK_WIN_ERR_INVALID_ARG;
    IDXGIFactory1 *f = (IDXGIFactory1 *)(uintptr_t)factory;
    IDXGIAdapter1 *a = NULL;
    HRESULT hr = IDXGIFactory1_EnumAdapters1(f, idx, &a);
    *adapter_out = (uint64_t)(uintptr_t)a;
    return map_hr(hr, hr_out);
}

int32_t planck_win_dxgi_adapter_info(
    uint64_t adapter,
    uint64_t *luid_out,
    uint32_t *vendor_id_out,
    uint32_t *device_id_out,
    uint64_t *vram_bytes_out,
    uint32_t *flags_out,
    uint8_t *name_out,
    size_t name_cap,
    size_t *name_len_out,
    uint32_t *hr_out
) {
    if (adapter == 0) return PLANCK_WIN_ERR_INVALID_ARG;
    IDXGIAdapter1 *a = (IDXGIAdapter1 *)(uintptr_t)adapter;
    DXGI_ADAPTER_DESC1 desc;
    memset(&desc, 0, sizeof(desc));
    HRESULT hr = IDXGIAdapter1_GetDesc1(a, &desc);
    if (FAILED(hr)) return map_hr(hr, hr_out);
    if (luid_out) {
        *luid_out = ((uint64_t)(uint32_t)desc.AdapterLuid.HighPart << 32) | (uint64_t)desc.AdapterLuid.LowPart;
    }
    if (vendor_id_out) *vendor_id_out = desc.VendorId;
    if (device_id_out) *device_id_out = desc.DeviceId;
    if (vram_bytes_out) *vram_bytes_out = (uint64_t)desc.DedicatedVideoMemory;
    if (flags_out) *flags_out = desc.Flags;
    size_t n = wide_to_utf8(desc.Description, name_out, name_cap);
    if (name_len_out) *name_len_out = n;
    return map_hr(hr, hr_out);
}

int32_t planck_win_dxgi_enum_outputs(uint64_t adapter, uint32_t idx, uint64_t *output_out, uint32_t *hr_out) {
    if (adapter == 0 || !output_out) return PLANCK_WIN_ERR_INVALID_ARG;
    IDXGIAdapter1 *a = (IDXGIAdapter1 *)(uintptr_t)adapter;
    IDXGIOutput *o = NULL;
    HRESULT hr = IDXGIAdapter1_EnumOutputs(a, idx, &o);
    *output_out = (uint64_t)(uintptr_t)o;
    return map_hr(hr, hr_out);
}

int32_t planck_win_dxgi_output_desc(
    uint64_t output,
    int32_t *left_out,
    int32_t *top_out,
    int32_t *right_out,
    int32_t *bottom_out,
    int32_t *attached_out,
    uint32_t *rotation_out,
    uint64_t *monitor_out,
    uint8_t *name_out,
    size_t name_cap,
    size_t *name_len_out,
    uint32_t *hr_out
) {
    if (output == 0) return PLANCK_WIN_ERR_INVALID_ARG;
    IDXGIOutput *o = (IDXGIOutput *)(uintptr_t)output;
    DXGI_OUTPUT_DESC desc;
    memset(&desc, 0, sizeof(desc));
    HRESULT hr = IDXGIOutput_GetDesc(o, &desc);
    if (FAILED(hr)) return map_hr(hr, hr_out);
    if (left_out) *left_out = (int32_t)desc.DesktopCoordinates.left;
    if (top_out) *top_out = (int32_t)desc.DesktopCoordinates.top;
    if (right_out) *right_out = (int32_t)desc.DesktopCoordinates.right;
    if (bottom_out) *bottom_out = (int32_t)desc.DesktopCoordinates.bottom;
    if (attached_out) *attached_out = desc.AttachedToDesktop ? 1 : 0;
    if (rotation_out) *rotation_out = (uint32_t)desc.Rotation;
    if (monitor_out) *monitor_out = (uint64_t)(uintptr_t)desc.Monitor;
    size_t n = wide_to_utf8(desc.DeviceName, name_out, name_cap);
    if (name_len_out) *name_len_out = n;
    return map_hr(hr, hr_out);
}

int32_t planck_win_dxgi_output_desc1(
    uint64_t output,
    uint32_t *bits_per_color_out,
    uint32_t *color_space_out,
    float *min_lum_out,
    float *max_lum_out,
    float *max_ff_lum_out,
    uint32_t *hr_out
) {
    if (output == 0) return PLANCK_WIN_ERR_INVALID_ARG;
    IDXGIOutput *o = (IDXGIOutput *)(uintptr_t)output;
    IDXGIOutput6 *o6 = NULL;
    HRESULT hr = IDXGIOutput_QueryInterface(o, &IID_IDXGIOutput6, (void **)&o6);
    if (FAILED(hr)) return map_hr(hr, hr_out);
    DXGI_OUTPUT_DESC1 desc;
    memset(&desc, 0, sizeof(desc));
    hr = IDXGIOutput6_GetDesc1(o6, &desc);
    IDXGIOutput6_Release(o6);
    if (FAILED(hr)) return map_hr(hr, hr_out);
    if (bits_per_color_out) *bits_per_color_out = desc.BitsPerColor;
    if (color_space_out) *color_space_out = (uint32_t)desc.ColorSpace;
    if (min_lum_out) *min_lum_out = desc.MinLuminance;
    if (max_lum_out) *max_lum_out = desc.MaxLuminance;
    if (max_ff_lum_out) *max_ff_lum_out = desc.MaxFullFrameLuminance;
    return map_hr(hr, hr_out);
}

int32_t planck_win_dxgi_output_duplicate(
    uint64_t output,
    uint64_t device,
    const uint32_t *formats,
    size_t formats_len,
    uint64_t *dup_out,
    uint32_t *hr_out
) {
    if (output == 0 || device == 0 || !dup_out) return PLANCK_WIN_ERR_INVALID_ARG;
    IDXGIOutput *o = (IDXGIOutput *)(uintptr_t)output;
    IUnknown *dev = (IUnknown *)(uintptr_t)device;
    IDXGIOutputDuplication *dup = NULL;
    if (formats && formats_len > 0) {
        IDXGIOutput5 *o5 = NULL;
        if (SUCCEEDED(IDXGIOutput_QueryInterface(o, &IID_IDXGIOutput5, (void **)&o5))) {
            HRESULT hr = IDXGIOutput5_DuplicateOutput1(
                o5, dev, 0, (UINT)formats_len, (const DXGI_FORMAT *)formats, &dup
            );
            IDXGIOutput5_Release(o5);
            *dup_out = (uint64_t)(uintptr_t)dup;
            return map_hr(hr, hr_out);
        }
    }
    IDXGIOutput1 *o1 = NULL;
    HRESULT hr = IDXGIOutput_QueryInterface(o, &IID_IDXGIOutput1, (void **)&o1);
    if (FAILED(hr)) return map_hr(hr, hr_out);
    hr = IDXGIOutput1_DuplicateOutput(o1, dev, &dup);
    IDXGIOutput1_Release(o1);
    *dup_out = (uint64_t)(uintptr_t)dup;
    return map_hr(hr, hr_out);
}

int32_t planck_win_dxgi_dup_desc(
    uint64_t dup,
    uint32_t *width_out,
    uint32_t *height_out,
    uint32_t *refresh_num_out,
    uint32_t *refresh_den_out,
    uint32_t *format_out,
    uint32_t *rotation_out,
    int32_t *in_sysmem_out
) {
    if (dup == 0) return PLANCK_WIN_ERR_INVALID_ARG;
    IDXGIOutputDuplication *d = (IDXGIOutputDuplication *)(uintptr_t)dup;
    DXGI_OUTDUPL_DESC desc;
    memset(&desc, 0, sizeof(desc));
    IDXGIOutputDuplication_GetDesc(d, &desc);
    if (width_out) *width_out = desc.ModeDesc.Width;
    if (height_out) *height_out = desc.ModeDesc.Height;
    if (refresh_num_out) *refresh_num_out = desc.ModeDesc.RefreshRate.Numerator;
    if (refresh_den_out) *refresh_den_out = desc.ModeDesc.RefreshRate.Denominator;
    if (format_out) *format_out = (uint32_t)desc.ModeDesc.Format;
    if (rotation_out) *rotation_out = (uint32_t)desc.Rotation;
    if (in_sysmem_out) *in_sysmem_out = desc.DesktopImageInSystemMemory ? 1 : 0;
    return PLANCK_WIN_OK;
}

int32_t planck_win_dxgi_dup_acquire_next_frame(
    uint64_t dup,
    uint32_t timeout_ms,
    int64_t *last_present_out,
    uint32_t *accum_frames_out,
    uint64_t *res_out,
    uint32_t *hr_out
) {
    if (dup == 0 || !res_out) return PLANCK_WIN_ERR_INVALID_ARG;
    IDXGIOutputDuplication *d = (IDXGIOutputDuplication *)(uintptr_t)dup;
    DXGI_OUTDUPL_FRAME_INFO info;
    memset(&info, 0, sizeof(info));
    IDXGIResource *res = NULL;
    HRESULT hr = IDXGIOutputDuplication_AcquireNextFrame(d, timeout_ms, &info, &res);
    if (last_present_out) *last_present_out = info.LastPresentTime.QuadPart;
    if (accum_frames_out) *accum_frames_out = info.AccumulatedFrames;
    *res_out = (uint64_t)(uintptr_t)res;
    return map_hr(hr, hr_out);
}

int32_t planck_win_dxgi_dup_release_frame(uint64_t dup, uint32_t *hr_out) {
    if (dup == 0) return PLANCK_WIN_ERR_INVALID_ARG;
    IDXGIOutputDuplication *d = (IDXGIOutputDuplication *)(uintptr_t)dup;
    HRESULT hr = IDXGIOutputDuplication_ReleaseFrame(d);
    return map_hr(hr, hr_out);
}

int32_t planck_win_d3d11_create_device(
    uint64_t adapter,
    uint64_t *device_out,
    uint64_t *context_out,
    uint32_t *hr_out
) {
    if (adapter == 0 || !device_out || !context_out) return PLANCK_WIN_ERR_INVALID_ARG;
    static const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
    };
    ID3D11Device *dev = NULL;
    ID3D11DeviceContext *ctx = NULL;
    D3D_FEATURE_LEVEL got = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(
        (IDXGIAdapter *)(uintptr_t)adapter,
        D3D_DRIVER_TYPE_UNKNOWN,
        NULL,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
        levels,
        (UINT)(sizeof(levels) / sizeof(levels[0])),
        D3D11_SDK_VERSION,
        &dev,
        &got,
        &ctx
    );
    *device_out = (uint64_t)(uintptr_t)dev;
    *context_out = (uint64_t)(uintptr_t)ctx;
    return map_hr(hr, hr_out);
}

int32_t planck_win_d3d11_immediate_context(uint64_t device, uint64_t *context_out) {
    if (device == 0 || !context_out) return PLANCK_WIN_ERR_INVALID_ARG;
    ID3D11Device *dev = (ID3D11Device *)(uintptr_t)device;
    ID3D11DeviceContext *ctx = NULL;
    ID3D11Device_GetImmediateContext(dev, &ctx);
    *context_out = (uint64_t)(uintptr_t)ctx;
    return PLANCK_WIN_OK;
}

int32_t planck_win_d3d11_raise_gpu_priority(uint64_t device, int32_t *priority_out) {
    if (device == 0 || !priority_out) return PLANCK_WIN_ERR_INVALID_ARG;
    *priority_out = 0;
    ID3D11Device *dev = (ID3D11Device *)(uintptr_t)device;
    IDXGIDevice *dx = NULL;
    if (FAILED(ID3D11Device_QueryInterface(dev, &IID_IDXGIDevice, (void **)&dx))) {
        return PLANCK_WIN_OK;
    }
    IDXGIDevice_SetGPUThreadPriority(dx, 7);
    INT prio = 0;
    if (SUCCEEDED(IDXGIDevice_GetGPUThreadPriority(dx, &prio))) {
        *priority_out = (int32_t)prio;
    }
    IDXGIDevice_Release(dx);
    return PLANCK_WIN_OK;
}

int32_t planck_win_d3d11_check_format_support(uint64_t device, uint32_t format, uint32_t *support_out) {
    if (device == 0 || !support_out) return PLANCK_WIN_ERR_INVALID_ARG;
    ID3D11Device *dev = (ID3D11Device *)(uintptr_t)device;
    UINT support = 0;
    if (FAILED(ID3D11Device_CheckFormatSupport(dev, (DXGI_FORMAT)format, &support))) {
        *support_out = 0;
    } else {
        *support_out = support;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_d3d11_create_texture2d(
    uint64_t device,
    uint32_t width,
    uint32_t height,
    uint32_t format,
    uint32_t usage,
    uint32_t bind_flags,
    uint32_t cpu_access,
    uint32_t misc_flags,
    uint64_t *tex_out,
    uint32_t *hr_out
) {
    if (device == 0 || !tex_out) return PLANCK_WIN_ERR_INVALID_ARG;
    ID3D11Device *dev = (ID3D11Device *)(uintptr_t)device;
    D3D11_TEXTURE2D_DESC desc;
    memset(&desc, 0, sizeof(desc));
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = (DXGI_FORMAT)format;
    desc.SampleDesc.Count = 1;
    desc.Usage = (D3D11_USAGE)usage;
    desc.BindFlags = bind_flags;
    desc.CPUAccessFlags = cpu_access;
    desc.MiscFlags = misc_flags;
    ID3D11Texture2D *tex = NULL;
    HRESULT hr = ID3D11Device_CreateTexture2D(dev, &desc, NULL, &tex);
    *tex_out = (uint64_t)(uintptr_t)tex;
    return map_hr(hr, hr_out);
}

int32_t planck_win_d3d11_create_compute_shader(
    uint64_t device,
    const uint8_t *code,
    size_t code_len,
    uint64_t *cs_out,
    uint32_t *hr_out
) {
    if (device == 0 || !code || code_len == 0 || !cs_out) return PLANCK_WIN_ERR_INVALID_ARG;
    ID3D11Device *dev = (ID3D11Device *)(uintptr_t)device;
    ID3D11ComputeShader *cs = NULL;
    HRESULT hr = ID3D11Device_CreateComputeShader(dev, code, code_len, NULL, &cs);
    *cs_out = (uint64_t)(uintptr_t)cs;
    return map_hr(hr, hr_out);
}

int32_t planck_win_d3d11_create_constant_buffer(
    uint64_t device,
    uint32_t byte_width,
    uint64_t *buf_out,
    uint32_t *hr_out
) {
    if (device == 0 || !buf_out) return PLANCK_WIN_ERR_INVALID_ARG;
    ID3D11Device *dev = (ID3D11Device *)(uintptr_t)device;
    D3D11_BUFFER_DESC desc;
    memset(&desc, 0, sizeof(desc));
    desc.ByteWidth = byte_width;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Buffer *buf = NULL;
    HRESULT hr = ID3D11Device_CreateBuffer(dev, &desc, NULL, &buf);
    *buf_out = (uint64_t)(uintptr_t)buf;
    return map_hr(hr, hr_out);
}

int32_t planck_win_d3d11_create_srv(
    uint64_t device,
    uint64_t tex,
    uint32_t format,
    uint64_t *srv_out,
    uint32_t *hr_out
) {
    if (device == 0 || tex == 0 || !srv_out) return PLANCK_WIN_ERR_INVALID_ARG;
    ID3D11Device *dev = (ID3D11Device *)(uintptr_t)device;
    D3D11_SHADER_RESOURCE_VIEW_DESC desc;
    memset(&desc, 0, sizeof(desc));
    desc.Format = (DXGI_FORMAT)format;
    desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    desc.Texture2D.MipLevels = 1;
    ID3D11ShaderResourceView *srv = NULL;
    HRESULT hr = ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)(uintptr_t)tex, &desc, &srv);
    *srv_out = (uint64_t)(uintptr_t)srv;
    return map_hr(hr, hr_out);
}

int32_t planck_win_d3d11_create_uav(
    uint64_t device,
    uint64_t tex,
    uint32_t format,
    uint64_t *uav_out,
    uint32_t *hr_out
) {
    if (device == 0 || tex == 0 || !uav_out) return PLANCK_WIN_ERR_INVALID_ARG;
    ID3D11Device *dev = (ID3D11Device *)(uintptr_t)device;
    D3D11_UNORDERED_ACCESS_VIEW_DESC desc;
    memset(&desc, 0, sizeof(desc));
    desc.Format = (DXGI_FORMAT)format;
    desc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    ID3D11UnorderedAccessView *uav = NULL;
    HRESULT hr = ID3D11Device_CreateUnorderedAccessView(dev, (ID3D11Resource *)(uintptr_t)tex, &desc, &uav);
    *uav_out = (uint64_t)(uintptr_t)uav;
    return map_hr(hr, hr_out);
}

int32_t planck_win_d3d11_update_subresource(
    uint64_t ctx,
    uint64_t dst,
    const uint8_t *src,
    size_t src_len
) {
    if (ctx == 0 || dst == 0 || !src || src_len == 0) return PLANCK_WIN_ERR_INVALID_ARG;
    ID3D11DeviceContext *c = (ID3D11DeviceContext *)(uintptr_t)ctx;
    ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)(uintptr_t)dst, 0, NULL, src, 0, 0);
    return PLANCK_WIN_OK;
}

int32_t planck_win_d3d11_dispatch_cs(
    uint64_t ctx,
    uint64_t shader,
    uint64_t cb,
    uint64_t srv,
    uint64_t uav,
    uint32_t groups_x,
    uint32_t groups_y
) {
    if (ctx == 0 || shader == 0) return PLANCK_WIN_ERR_INVALID_ARG;
    ID3D11DeviceContext *c = (ID3D11DeviceContext *)(uintptr_t)ctx;
    ID3D11Buffer *cbs[1] = { (ID3D11Buffer *)(uintptr_t)cb };
    ID3D11ShaderResourceView *srvs[1] = { (ID3D11ShaderResourceView *)(uintptr_t)srv };
    ID3D11UnorderedAccessView *uavs[1] = { (ID3D11UnorderedAccessView *)(uintptr_t)uav };
    ID3D11ShaderResourceView *null_srv[1] = { NULL };
    ID3D11UnorderedAccessView *null_uav[1] = { NULL };
    UINT counts[1] = { 0 };
    ID3D11DeviceContext_CSSetShader(c, (ID3D11ComputeShader *)(uintptr_t)shader, NULL, 0);
    ID3D11DeviceContext_CSSetConstantBuffers(c, 0, 1, cbs);
    ID3D11DeviceContext_CSSetShaderResources(c, 0, 1, srvs);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(c, 0, 1, uavs, counts);
    ID3D11DeviceContext_Dispatch(c, groups_x ? groups_x : 1, groups_y ? groups_y : 1, 1);
    ID3D11DeviceContext_CSSetShaderResources(c, 0, 1, null_srv);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(c, 0, 1, null_uav, counts);
    return PLANCK_WIN_OK;
}

int32_t planck_win_d3d11_flush(uint64_t ctx) {
    if (ctx == 0) return PLANCK_WIN_ERR_INVALID_ARG;
    ID3D11DeviceContext *c = (ID3D11DeviceContext *)(uintptr_t)ctx;
    ID3D11DeviceContext_Flush(c);
    return PLANCK_WIN_OK;
}

int32_t planck_win_compile_hlsl(
    const uint8_t *name,
    size_t name_len,
    const uint8_t *src,
    size_t src_len,
    const uint8_t *entry,
    size_t entry_len,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint32_t *hr_out
) {
    if (!src || src_len == 0 || !entry || entry_len == 0 || !out_len) return PLANCK_WIN_ERR_INVALID_ARG;
    char name_z[256];
    char entry_z[128];
    size_t nl = name_len < sizeof(name_z) - 1 ? name_len : sizeof(name_z) - 1;
    size_t el = entry_len < sizeof(entry_z) - 1 ? entry_len : sizeof(entry_z) - 1;
    if (name && nl > 0) memcpy(name_z, name, nl);
    name_z[nl] = '\0';
    memcpy(entry_z, entry, el);
    entry_z[el] = '\0';

    ID3DBlob *code = NULL;
    ID3DBlob *errs = NULL;
    HRESULT hr = D3DCompile(
        src, src_len, name_z, NULL, NULL, entry_z, "cs_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errs
    );
    if (errs) ID3D10Blob_Release(errs);
    if (FAILED(hr) || !code) {
        if (code) ID3D10Blob_Release(code);
        *out_len = 0;
        return map_hr(hr, hr_out);
    }
    size_t sz = ID3D10Blob_GetBufferSize(code);
    *out_len = sz;
    if (out_buf && sz <= out_cap) {
        memcpy(out_buf, ID3D10Blob_GetBufferPointer(code), sz);
        ID3D10Blob_Release(code);
        return map_hr(S_OK, hr_out);
    }
    ID3D10Blob_Release(code);
    return PLANCK_WIN_ERR_INVALID_ARG;
}

int32_t planck_win_sdr_white_nits(const uint8_t *gdi_name, size_t gdi_len, double *nits_out, uint32_t *winerr_out) {
    if (nits_out) *nits_out = 80.0;
    if (!gdi_name || gdi_len == 0) return PLANCK_WIN_ERR_INVALID_ARG;
    wchar_t want[64];
    if (utf8_to_wide(gdi_name, gdi_len, want, 64) < 0) return PLANCK_WIN_ERR_INVALID_ARG;

    for (int attempt = 0; attempt < 4; attempt++) {
        UINT32 np = 0, nm = 0;
        LONG r = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm);
        if (r != ERROR_SUCCESS) {
            if (winerr_out) *winerr_out = (uint32_t)r;
            return PLANCK_WIN_ERR_OS;
        }
        DISPLAYCONFIG_PATH_INFO *paths = (DISPLAYCONFIG_PATH_INFO *)calloc(np + 1, sizeof(*paths));
        DISPLAYCONFIG_MODE_INFO *modes = (DISPLAYCONFIG_MODE_INFO *)calloc(nm + 1, sizeof(*modes));
        if (!paths || !modes) {
            free(paths);
            free(modes);
            return PLANCK_WIN_ERR_OS;
        }
        UINT32 cap_p = np + 1, cap_m = nm + 1;
        r = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &cap_p, paths, &cap_m, modes, NULL);
        if (r == ERROR_INSUFFICIENT_BUFFER) {
            free(paths);
            free(modes);
            continue;
        }
        if (r != ERROR_SUCCESS) {
            free(paths);
            free(modes);
            if (winerr_out) *winerr_out = (uint32_t)r;
            return PLANCK_WIN_ERR_OS;
        }
        for (UINT32 i = 0; i < cap_p; i++) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME sn;
            memset(&sn, 0, sizeof(sn));
            sn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            sn.header.size = sizeof(sn);
            sn.header.adapterId = paths[i].sourceInfo.adapterId;
            sn.header.id = paths[i].sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&sn.header) != ERROR_SUCCESS) continue;
            if (wcscmp(sn.viewGdiDeviceName, want) != 0) continue;
            DISPLAYCONFIG_SDR_WHITE_LEVEL wl;
            memset(&wl, 0, sizeof(wl));
            wl.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
            wl.header.size = sizeof(wl);
            wl.header.adapterId = paths[i].targetInfo.adapterId;
            wl.header.id = paths[i].targetInfo.id;
            r = DisplayConfigGetDeviceInfo(&wl.header);
            free(paths);
            free(modes);
            if (r != ERROR_SUCCESS) {
                if (winerr_out) *winerr_out = (uint32_t)r;
                return PLANCK_WIN_ERR_OS;
            }
            if (nits_out) {
                *nits_out = wl.SDRWhiteLevel == 0 ? 80.0 : ((double)wl.SDRWhiteLevel / 1000.0) * 80.0;
            }
            return PLANCK_WIN_OK;
        }
        free(paths);
        free(modes);
        return PLANCK_WIN_ERR_NOT_FOUND;
    }
    return PLANCK_WIN_ERR_OS;
}

int32_t planck_win_sync_thread_desktop(uint32_t *winerr_out) {
    HDESK h = OpenInputDesktop(DF_ALLOWOTHERACCOUNTHOOK, FALSE, GENERIC_ALL);
    if (!h) {
        if (winerr_out) *winerr_out = GetLastError();
        return PLANCK_WIN_ERR_ACCESS_DENIED;
    }
    HDESK cur = GetThreadDesktop(GetCurrentThreadId());
    if (cur) {
        wchar_t n1[256] = {0}, n2[256] = {0};
        DWORD need = 0;
        if (GetUserObjectInformationW(h, UOI_NAME, n1, sizeof(n1), &need) &&
            GetUserObjectInformationW(cur, UOI_NAME, n2, sizeof(n2), &need) &&
            n1[0] != L'\0' && wcscmp(n1, n2) == 0) {
            CloseDesktop(h);
            return PLANCK_WIN_OK;
        }
    }
    if (!SetThreadDesktop(h)) {
        DWORD err = GetLastError();
        CloseDesktop(h);
        if (winerr_out) *winerr_out = err;
        return PLANCK_WIN_ERR_OS;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_per_monitor_dpi(uint64_t *prev_ctx_out, uint32_t *winerr_out) {
    if (!prev_ctx_out) return PLANCK_WIN_ERR_INVALID_ARG;
    DPI_AWARENESS_CONTEXT prev = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!prev) {
        if (winerr_out) *winerr_out = GetLastError();
        return PLANCK_WIN_ERR_OS;
    }
    *prev_ctx_out = (uint64_t)(uintptr_t)prev;
    return PLANCK_WIN_OK;
}

int32_t planck_win_restore_dpi(uint64_t prev_ctx) {
    if (prev_ctx != 0) {
        SetThreadDpiAwarenessContext((DPI_AWARENESS_CONTEXT)(uintptr_t)prev_ctx);
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_boost_thread(
    const uint8_t *task,
    size_t task_len,
    uint64_t *handle_out,
    int32_t *prev_prio_out,
    int32_t *used_mmcss_out,
    uint32_t *winerr_out
) {
    if (!handle_out || !prev_prio_out || !used_mmcss_out) return PLANCK_WIN_ERR_INVALID_ARG;
    wchar_t wtask[128];
    if (utf8_to_wide(task, task_len, wtask, 128) < 0) return PLANCK_WIN_ERR_INVALID_ARG;
    DWORD task_idx = 0;
    HANDLE h = AvSetMmThreadCharacteristicsW(wtask, &task_idx);
    if (h != NULL) {
        *handle_out = (uint64_t)(uintptr_t)h;
        *prev_prio_out = 0;
        *used_mmcss_out = 1;
        return PLANCK_WIN_OK;
    }
    HANDLE thr = GetCurrentThread();
    int old = GetThreadPriority(thr);
    if (!SetThreadPriority(thr, THREAD_PRIORITY_HIGHEST)) {
        if (winerr_out) *winerr_out = GetLastError();
        return PLANCK_WIN_ERR_OS;
    }
    *handle_out = 0;
    *prev_prio_out = old;
    *used_mmcss_out = 0;
    return PLANCK_WIN_OK;
}

int32_t planck_win_revert_thread_boost(uint64_t handle, int32_t prev_prio, int32_t used_mmcss) {
    if (used_mmcss && handle != 0) {
        AvRevertMmThreadCharacteristics((HANDLE)(uintptr_t)handle);
    } else if (!used_mmcss) {
        SetThreadPriority(GetCurrentThread(), prev_prio);
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_disable_power_throttling(uint32_t *winerr_out) {
    PROCESS_POWER_THROTTLING_STATE st;
    memset(&st, 0, sizeof(st));
    st.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    st.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    st.StateMask = 0;
    if (!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &st, sizeof(st))) {
        if (winerr_out) *winerr_out = GetLastError();
        return PLANCK_WIN_ERR_OS;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_power_throttled(uint32_t *control_out, uint32_t *state_out, uint32_t *winerr_out) {
    PROCESS_POWER_THROTTLING_STATE st;
    memset(&st, 0, sizeof(st));
    st.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    if (!GetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &st, sizeof(st))) {
        if (winerr_out) *winerr_out = GetLastError();
        return PLANCK_WIN_ERR_OS;
    }
    if (control_out) *control_out = st.ControlMask;
    if (state_out) *state_out = st.StateMask;
    return PLANCK_WIN_OK;
}

typedef struct {
    int32_t x, y, size;
    volatile LONG stop_flag;
    HANDLE thread;
} planck_animator_ctx;

static DWORD WINAPI animator_thread_proc(LPVOID arg) {
    planck_animator_ctx *ctx = (planck_animator_ctx *)arg;
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"PlanckSpikeAnimator";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"PlanckSpikeAnimator", NULL, WS_POPUP,
        ctx->x, ctx->y, ctx->size, ctx->size, NULL, NULL, NULL, NULL
    );
    if (!hwnd) return 1;
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    RECT rect = { 0, 0, ctx->size, ctx->size };
    MSG msg;
    for (int i = 0; InterlockedCompareExchange(&ctx->stop_flag, 0, 0) == 0; i++) {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            DispatchMessageW(&msg);
        }
        HDC dc = GetDC(hwnd);
        COLORREF color = RGB((i * 37) % 256, (i * 91) % 256, (i * 13) % 256);
        HBRUSH br = CreateSolidBrush(color);
        FillRect(dc, &rect, br);
        DeleteObject(br);
        ReleaseDC(hwnd, dc);
        GdiFlush();
        DwmFlush();
    }
    DestroyWindow(hwnd);
    return 0;
}

int32_t planck_win_animator_start(int32_t x, int32_t y, int32_t size, uint64_t *handle_out, uint32_t *winerr_out) {
    if (!handle_out || size <= 0) return PLANCK_WIN_ERR_INVALID_ARG;
    planck_animator_ctx *ctx = (planck_animator_ctx *)calloc(1, sizeof(*ctx));
    if (!ctx) return PLANCK_WIN_ERR_OS;
    ctx->x = x;
    ctx->y = y;
    ctx->size = size;
    ctx->thread = CreateThread(NULL, 0, animator_thread_proc, ctx, 0, NULL);
    if (!ctx->thread) {
        if (winerr_out) *winerr_out = GetLastError();
        free(ctx);
        return PLANCK_WIN_ERR_OS;
    }
    *handle_out = (uint64_t)(uintptr_t)ctx;
    return PLANCK_WIN_OK;
}

int32_t planck_win_animator_stop(uint64_t handle) {
    if (handle == 0) return PLANCK_WIN_OK;
    planck_animator_ctx *ctx = (planck_animator_ctx *)(uintptr_t)handle;
    InterlockedExchange(&ctx->stop_flag, 1);
    WaitForSingleObject(ctx->thread, 5000);
    CloseHandle(ctx->thread);
    free(ctx);
    return PLANCK_WIN_OK;
}

int32_t planck_win_svc_lock_dir_sddl(
    const uint8_t *dir,
    size_t dir_len,
    const uint8_t *sddl,
    size_t sddl_len,
    uint32_t *winerr_out
) {
    wchar_t wdir[512], wsddl[256];
    if (utf8_to_wide(dir, dir_len, wdir, 512) < 0 || utf8_to_wide(sddl, sddl_len, wsddl, 256) < 0) {
        return PLANCK_WIN_ERR_INVALID_ARG;
    }
    PSECURITY_DESCRIPTOR sd = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(wsddl, SDDL_REVISION_1, &sd, NULL)) {
        if (winerr_out) *winerr_out = GetLastError();
        return PLANCK_WIN_ERR_OS;
    }
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = NULL;
    if (!GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted)) {
        DWORD err = GetLastError();
        LocalFree(sd);
        if (winerr_out) *winerr_out = err;
        return PLANCK_WIN_ERR_OS;
    }
    DWORD res = SetNamedSecurityInfoW(
        wdir, SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
        NULL, NULL, dacl, NULL
    );
    LocalFree(sd);
    if (res != ERROR_SUCCESS) {
        if (winerr_out) *winerr_out = res;
        return PLANCK_WIN_ERR_OS;
    }
    return PLANCK_WIN_OK;
}

int32_t planck_win_svc_prepare_programdata(
    const uint8_t *sddl,
    size_t sddl_len,
    uint8_t *dir_out,
    size_t dir_cap,
    size_t *dir_len_out,
    uint32_t *winerr_out
) {
    wchar_t wsddl[256];
    if (utf8_to_wide(sddl, sddl_len, wsddl, 256) < 0) return PLANCK_WIN_ERR_INVALID_ARG;
    PWSTR base = NULL;
    HRESULT hr = SHGetKnownFolderPath(&FOLDERID_ProgramData, 0, NULL, &base);
    if (FAILED(hr) || !base) {
        if (winerr_out) *winerr_out = (uint32_t)hr;
        return PLANCK_WIN_ERR_OS;
    }
    PSECURITY_DESCRIPTOR sd = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(wsddl, SDDL_REVISION_1, &sd, NULL)) {
        DWORD err = GetLastError();
        CoTaskMemFree(base);
        if (winerr_out) *winerr_out = err;
        return PLANCK_WIN_ERR_OS;
    }
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;

    wchar_t cur[512];
    wcsncpy(cur, base, 511);
    cur[511] = L'\0';
    CoTaskMemFree(base);

    const wchar_t *parts[2] = { L"\\Planck", L"\\host" };
    for (int i = 0; i < 2; i++) {
        wcsncat(cur, parts[i], 511 - wcslen(cur));
        if (!CreateDirectoryW(cur, &sa)) {
            DWORD err = GetLastError();
            if (err != ERROR_ALREADY_EXISTS) {
                LocalFree(sd);
                if (winerr_out) *winerr_out = err;
                return PLANCK_WIN_ERR_OS;
            }
            DWORD attr = GetFileAttributesW(cur);
            if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT) || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
                LocalFree(sd);
                return PLANCK_WIN_ERR_ACCESS_DENIED;
            }
            PSID owner = NULL;
            PSECURITY_DESCRIPTOR owner_sd = NULL;
            DWORD r = GetNamedSecurityInfoW(cur, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, NULL, NULL, NULL, &owner_sd);
            if (r != ERROR_SUCCESS || !owner ||
                (!IsWellKnownSid(owner, WinLocalSystemSid) && !IsWellKnownSid(owner, WinBuiltinAdministratorsSid))) {
                if (owner_sd) LocalFree(owner_sd);
                LocalFree(sd);
                return PLANCK_WIN_ERR_ACCESS_DENIED;
            }
            LocalFree(owner_sd);
        }
    }
    LocalFree(sd);
    size_t n = wide_to_utf8(cur, dir_out, dir_cap);
    if (dir_len_out) *dir_len_out = n;
    return PLANCK_WIN_OK;
}

int32_t planck_win_svc_query(
    const uint8_t *name,
    size_t name_len,
    int32_t *installed_out,
    int32_t *running_out,
    uint32_t *winerr_out
) {
    if (installed_out) *installed_out = 0;
    if (running_out) *running_out = 0;
    wchar_t wname[256];
    if (utf8_to_wide(name, name_len, wname, 256) < 0) return PLANCK_WIN_ERR_INVALID_ARG;
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) {
        if (winerr_out) *winerr_out = GetLastError();
        return PLANCK_WIN_ERR_OS;
    }
    SC_HANDLE svc = OpenServiceW(scm, wname, SERVICE_QUERY_STATUS);
    if (!svc) {
        DWORD err = GetLastError();
        CloseServiceHandle(scm);
        if (err == ERROR_SERVICE_DOES_NOT_EXIST) return PLANCK_WIN_OK;
        if (winerr_out) *winerr_out = err;
        return PLANCK_WIN_ERR_OS;
    }
    if (installed_out) *installed_out = 1;
    SERVICE_STATUS st;
    memset(&st, 0, sizeof(st));
    BOOL ok = QueryServiceStatus(svc, &st);
    DWORD err = ok ? 0 : GetLastError();
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    if (!ok) {
        if (winerr_out) *winerr_out = err;
        return PLANCK_WIN_ERR_OS;
    }
    if (running_out) *running_out = (st.dwCurrentState != SERVICE_STOPPED) ? 1 : 0;
    return PLANCK_WIN_OK;
}

int32_t planck_win_svc_is_service(int32_t *is_svc_out, uint32_t *winerr_out) {
    if (!is_svc_out) return PLANCK_WIN_ERR_INVALID_ARG;
    DWORD sid = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &sid)) {
        if (winerr_out) *winerr_out = GetLastError();
        return PLANCK_WIN_ERR_OS;
    }
    *is_svc_out = (sid == 0) ? 1 : 0;
    return PLANCK_WIN_OK;
}

int32_t planck_win_svc_console_session(uint32_t *session_out, int32_t *has_session_out) {
    DWORD sid = WTSGetActiveConsoleSessionId();
    if (session_out) *session_out = sid;
    if (has_session_out) *has_session_out = (sid != 0xffffffffu) ? 1 : 0;
    return PLANCK_WIN_OK;
}

#else

#include "win_stub.c"

#endif
