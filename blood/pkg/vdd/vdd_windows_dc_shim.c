// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Native Windows C11 shim (DisplayConfig query/set, HDR, DPI scale, and GDI
// display mode switching) for `planck.vdd`.

#include "vdd_shim.h"

#ifdef _WIN32

#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <limits.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

enum {
    DC_INFO_GET_DPI_SCALE = 0xfffffffdu,
    DC_INFO_SET_DPI_SCALE = 0xfffffffcu,
};

typedef struct {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    int32_t min_rel;
    int32_t cur_rel;
    int32_t max_rel;
} planck_dpi_scale_get;

typedef struct {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    int32_t rel;
} planck_dpi_scale_set;

_Static_assert(sizeof(DISPLAYCONFIG_PATH_INFO) == 72, "DISPLAYCONFIG_PATH_INFO size");
_Static_assert(sizeof(DISPLAYCONFIG_MODE_INFO) == 64, "DISPLAYCONFIG_MODE_INFO size");
_Static_assert(sizeof(planck_dpi_scale_get) == 32, "dpi_scale_get size");
_Static_assert(sizeof(planck_dpi_scale_set) == 24, "dpi_scale_set size");

static LUID luid_from_u64(uint64_t v) {
    LUID l;
    l.LowPart = (DWORD)(v & 0xffffffffu);
    l.HighPart = (LONG)(int32_t)(uint32_t)(v >> 32);
    return l;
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

static size_t wide_to_utf8(const wchar_t *src, uint8_t *dst, size_t dst_cap) {
    if (!src || !dst || dst_cap == 0) {
        return 0;
    }
    int cap_i = dst_cap > (size_t)INT_MAX ? INT_MAX : (int)dst_cap;
    int n = WideCharToMultiByte(CP_UTF8, 0, src, -1, (char *)dst, cap_i, NULL, NULL);
    if (n <= 1) {
        return 0;
    }
    return (size_t)(n - 1);
}

int32_t planck_vdd_query_active(
    uint8_t *paths_out,
    size_t paths_cap,
    size_t *paths_len_out,
    uint8_t *modes_out,
    size_t modes_cap,
    size_t *modes_len_out,
    uint32_t *winerr_out
) {
    if (!paths_len_out || !modes_len_out) {
        return PLANCK_VDD_ERR_INVALID_ARG;
    }
    *paths_len_out = 0;
    *modes_len_out = 0;
    for (int attempt = 0; attempt < 4; attempt++) {
        UINT32 np = 0, nm = 0;
        LONG r = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm);
        if (r != ERROR_SUCCESS) {
            if (winerr_out) {
                *winerr_out = (uint32_t)r;
            }
            return PLANCK_VDD_ERR_OS;
        }
        DISPLAYCONFIG_PATH_INFO *paths = (DISPLAYCONFIG_PATH_INFO *)calloc(np + 1, sizeof(*paths));
        DISPLAYCONFIG_MODE_INFO *modes = (DISPLAYCONFIG_MODE_INFO *)calloc(nm + 1, sizeof(*modes));
        if (!paths || !modes) {
            free(paths);
            free(modes);
            return PLANCK_VDD_ERR_OS;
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
            if (winerr_out) {
                *winerr_out = (uint32_t)r;
            }
            return PLANCK_VDD_ERR_OS;
        }
        size_t pb = (size_t)cap_p * sizeof(DISPLAYCONFIG_PATH_INFO);
        size_t mb = (size_t)cap_m * sizeof(DISPLAYCONFIG_MODE_INFO);
        *paths_len_out = pb;
        *modes_len_out = mb;
        if ((!paths_out && pb > 0) || pb > paths_cap || (!modes_out && mb > 0) || mb > modes_cap) {
            free(paths);
            free(modes);
            return PLANCK_VDD_ERR_BUFFER_TOO_SMALL;
        }
        if (pb > 0) {
            memcpy(paths_out, paths, pb);
        }
        if (mb > 0) {
            memcpy(modes_out, modes, mb);
        }
        free(paths);
        free(modes);
        return PLANCK_VDD_OK;
    }
    return PLANCK_VDD_ERR_OS;
}

int32_t planck_vdd_set_display_config(
    const uint8_t *paths_bytes,
    size_t paths_len,
    const uint8_t *modes_bytes,
    size_t modes_len,
    uint32_t flags,
    uint32_t *winerr_out
) {
    if ((paths_len % sizeof(DISPLAYCONFIG_PATH_INFO)) != 0 ||
        (modes_len % sizeof(DISPLAYCONFIG_MODE_INFO)) != 0) {
        return PLANCK_VDD_ERR_INVALID_ARG;
    }
    size_t np_sz = paths_len / sizeof(DISPLAYCONFIG_PATH_INFO);
    size_t nm_sz = modes_len / sizeof(DISPLAYCONFIG_MODE_INFO);
    if (np_sz > (size_t)UINT_MAX || nm_sz > (size_t)UINT_MAX) {
        return PLANCK_VDD_ERR_INVALID_ARG;
    }
    UINT32 np = (UINT32)np_sz;
    UINT32 nm = (UINT32)nm_sz;
    DISPLAYCONFIG_PATH_INFO *paths = NULL;
    DISPLAYCONFIG_MODE_INFO *modes = NULL;
    if (np > 0) {
        if (!paths_bytes) {
            return PLANCK_VDD_ERR_INVALID_ARG;
        }
        paths = (DISPLAYCONFIG_PATH_INFO *)malloc(paths_len);
        if (!paths) {
            return PLANCK_VDD_ERR_OS;
        }
        memcpy(paths, paths_bytes, paths_len);
    }
    if (nm > 0) {
        if (!modes_bytes) {
            free(paths);
            return PLANCK_VDD_ERR_INVALID_ARG;
        }
        modes = (DISPLAYCONFIG_MODE_INFO *)malloc(modes_len);
        if (!modes) {
            free(paths);
            return PLANCK_VDD_ERR_OS;
        }
        memcpy(modes, modes_bytes, modes_len);
    }
    LONG r = SetDisplayConfig(np, paths, nm, modes, flags);
    free(paths);
    free(modes);
    if (r != ERROR_SUCCESS) {
        if (winerr_out) {
            *winerr_out = (uint32_t)r;
        }
        return PLANCK_VDD_ERR_OS;
    }
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_get_source_gdi_name(
    uint64_t adapter_luid,
    uint32_t source_id,
    uint8_t *name_out,
    size_t name_cap,
    size_t *name_len_out,
    uint32_t *winerr_out
) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME sn;
    memset(&sn, 0, sizeof(sn));
    sn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    sn.header.size = sizeof(sn);
    sn.header.adapterId = luid_from_u64(adapter_luid);
    sn.header.id = source_id;
    LONG r = DisplayConfigGetDeviceInfo(&sn.header);
    if (r != ERROR_SUCCESS) {
        if (winerr_out) {
            *winerr_out = (uint32_t)r;
        }
        return PLANCK_VDD_ERR_OS;
    }
    size_t n = wide_to_utf8(sn.viewGdiDeviceName, name_out, name_cap);
    if (name_len_out) {
        *name_len_out = n;
    }
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_get_target_friendly_name(
    uint64_t adapter_luid,
    uint32_t target_id,
    uint8_t *name_out,
    size_t name_cap,
    size_t *name_len_out,
    uint32_t *winerr_out
) {
    DISPLAYCONFIG_TARGET_DEVICE_NAME tn;
    memset(&tn, 0, sizeof(tn));
    tn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
    tn.header.size = sizeof(tn);
    tn.header.adapterId = luid_from_u64(adapter_luid);
    tn.header.id = target_id;
    LONG r = DisplayConfigGetDeviceInfo(&tn.header);
    if (r != ERROR_SUCCESS) {
        if (winerr_out) {
            *winerr_out = (uint32_t)r;
        }
        return PLANCK_VDD_ERR_OS;
    }
    size_t n = wide_to_utf8(tn.monitorFriendlyDeviceName, name_out, name_cap);
    if (name_len_out) {
        *name_len_out = n;
    }
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_get_adapter_device_path(
    uint64_t adapter_luid,
    uint8_t *path_out,
    size_t path_cap,
    size_t *path_len_out,
    uint32_t *winerr_out
) {
    DISPLAYCONFIG_ADAPTER_NAME an;
    memset(&an, 0, sizeof(an));
    an.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME;
    an.header.size = sizeof(an);
    an.header.adapterId = luid_from_u64(adapter_luid);
    LONG r = DisplayConfigGetDeviceInfo(&an.header);
    if (r != ERROR_SUCCESS) {
        if (winerr_out) {
            *winerr_out = (uint32_t)r;
        }
        return PLANCK_VDD_ERR_OS;
    }
    size_t n = wide_to_utf8(an.adapterDevicePath, path_out, path_cap);
    if (path_len_out) {
        *path_len_out = n;
    }
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_get_hdr(
    uint64_t adapter_luid,
    uint32_t target_id,
    int32_t *supported_out,
    int32_t *enabled_out,
    uint32_t *winerr_out
) {
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO info;
    memset(&info, 0, sizeof(info));
    info.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
    info.header.size = sizeof(info);
    info.header.adapterId = luid_from_u64(adapter_luid);
    info.header.id = target_id;
    LONG r = DisplayConfigGetDeviceInfo(&info.header);
    if (r != ERROR_SUCCESS) {
        if (winerr_out) {
            *winerr_out = (uint32_t)r;
        }
        return PLANCK_VDD_ERR_OS;
    }
    if (supported_out) {
        *supported_out = (info.value & 1u) != 0 ? 1 : 0;
    }
    if (enabled_out) {
        *enabled_out = (info.value & 2u) != 0 ? 1 : 0;
    }
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_set_hdr(
    uint64_t adapter_luid,
    uint32_t target_id,
    int32_t enable,
    uint32_t *winerr_out
) {
    DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE st;
    memset(&st, 0, sizeof(st));
    st.header.type = DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE;
    st.header.size = sizeof(st);
    st.header.adapterId = luid_from_u64(adapter_luid);
    st.header.id = target_id;
    st.enableAdvancedColor = enable ? 1u : 0u;
    LONG r = DisplayConfigSetDeviceInfo(&st.header);
    if (r != ERROR_SUCCESS) {
        if (winerr_out) {
            *winerr_out = (uint32_t)r;
        }
        return PLANCK_VDD_ERR_OS;
    }
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_get_dpi_scale(
    uint64_t adapter_luid,
    uint32_t source_id,
    int32_t *min_rel_out,
    int32_t *cur_rel_out,
    int32_t *max_rel_out,
    uint32_t *winerr_out
) {
    planck_dpi_scale_get g;
    memset(&g, 0, sizeof(g));
    g.header.type = (DISPLAYCONFIG_DEVICE_INFO_TYPE)DC_INFO_GET_DPI_SCALE;
    g.header.size = sizeof(g);
    g.header.adapterId = luid_from_u64(adapter_luid);
    g.header.id = source_id;
    LONG r = DisplayConfigGetDeviceInfo(&g.header);
    if (r != ERROR_SUCCESS) {
        if (winerr_out) {
            *winerr_out = (uint32_t)r;
        }
        return PLANCK_VDD_ERR_OS;
    }
    if (min_rel_out) {
        *min_rel_out = g.min_rel;
    }
    if (cur_rel_out) {
        *cur_rel_out = g.cur_rel;
    }
    if (max_rel_out) {
        *max_rel_out = g.max_rel;
    }
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_set_dpi_scale(
    uint64_t adapter_luid,
    uint32_t source_id,
    int32_t rel,
    uint32_t *winerr_out
) {
    planck_dpi_scale_set s;
    memset(&s, 0, sizeof(s));
    s.header.type = (DISPLAYCONFIG_DEVICE_INFO_TYPE)DC_INFO_SET_DPI_SCALE;
    s.header.size = sizeof(s);
    s.header.adapterId = luid_from_u64(adapter_luid);
    s.header.id = source_id;
    s.rel = rel;
    LONG r = DisplayConfigSetDeviceInfo(&s.header);
    if (r != ERROR_SUCCESS) {
        if (winerr_out) {
            *winerr_out = (uint32_t)r;
        }
        return PLANCK_VDD_ERR_OS;
    }
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_set_gdi_mode(
    const uint8_t *gdi_name,
    size_t gdi_len,
    uint32_t width,
    uint32_t height,
    uint32_t refresh_mhz,
    uint32_t *winerr_out
) {
    if (!gdi_name || gdi_len == 0) {
        return PLANCK_VDD_ERR_INVALID_ARG;
    }
    wchar_t wname[64];
    if (utf8_to_wide(gdi_name, gdi_len, wname, 64) < 0) {
        return PLANCK_VDD_ERR_INVALID_ARG;
    }
    DEVMODEW dm;
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(wname, ENUM_CURRENT_SETTINGS, &dm)) {
        if (winerr_out) {
            *winerr_out = GetLastError();
        }
        return PLANCK_VDD_ERR_OS;
    }
    uint32_t hz = (refresh_mhz + 500u) / 1000u;
    int64_t cur_mhz = (int64_t)dm.dmDisplayFrequency * 1000;
    int64_t want_mhz = (int64_t)refresh_mhz;
    if (dm.dmPelsWidth == width && dm.dmPelsHeight == height &&
        cur_mhz > want_mhz - 1000 && cur_mhz < want_mhz + 1000) {
        return PLANCK_VDD_OK;
    }
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
    dm.dmPelsWidth = width;
    dm.dmPelsHeight = height;
    dm.dmDisplayFrequency = hz;
    LONG r = ChangeDisplaySettingsExW(wname, &dm, NULL, CDS_UPDATEREGISTRY, NULL);
    if (r != DISP_CHANGE_SUCCESSFUL) {
        if (winerr_out) {
            *winerr_out = (uint32_t)r;
        }
        return PLANCK_VDD_ERR_OS;
    }
    return PLANCK_VDD_OK;
}

#else

typedef int planck_vdd_dc_shim_nonempty_tu;

#endif
