// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Windows NVENC: nvEncodeAPI64.dll on a D3D11 device. Pictures are textures
// of that device, registered once and encoded in place (port of
// pkg/encode/nvenc/nvenc_windows.go).

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "nvenc_open.h"
#include "nvenc_picture.h"
#include "nvenc_no_cuda.h"

static uint64_t now_ns(void) {
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
    }
    QueryPerformanceCounter(&now);
    uint64_t f = (uint64_t)freq.QuadPart;
    uint64_t t = (uint64_t)now.QuadPart;
    return t / f * 1000000000ULL + t % f * 1000000000ULL / f;
}

static void yield_thread(void) { SwitchToThread(); }

static int32_t wait_picture(void *event) {
    return WaitForSingleObject((HANDLE)event, 2000) == WAIT_OBJECT_0 ? SHIM_OK : SHIM_ERR;
}

static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static int32_t g_status = SHIM_NOT_AVAILABLE;
static char g_err[256];

static BOOL CALLBACK load_once(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    // The driver installs it in System32. Search nowhere else, so that a file
    // of that name beside the program is never loaded.
    HMODULE dll = LoadLibraryExW(L"nvEncodeAPI64.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) {
        snprintf(g_err, sizeof(g_err), "nvenc: no NVIDIA driver (nvEncodeAPI64.dll: error %lu)", GetLastError());
        return TRUE;
    }
    FARPROC get_max_proc = GetProcAddress(dll, "NvEncodeAPIGetMaxSupportedVersion");
    FARPROC create_proc = GetProcAddress(dll, "NvEncodeAPICreateInstance");
    fn_NvEncodeAPIGetMaxSupportedVersion get_max = NULL;
    fn_NvEncodeAPICreateInstance create = NULL;
    memcpy(&get_max, &get_max_proc, sizeof(get_max));
    memcpy(&create, &create_proc, sizeof(create));
    if (!get_max || !create) {
        snprintf(g_err, sizeof(g_err), "nvenc: nvEncodeAPI64.dll lacks its entry points");
        return TRUE;
    }
    g_status = nv_load_table(get_max, create, g_err, sizeof(g_err));
    return TRUE;
}

static int32_t ensure_loaded(uint8_t *err_buf, size_t err_cap) {
    InitOnceExecuteOnce(&g_once, load_once, NULL, NULL);
    if (g_status != SHIM_OK) {
        write_err(err_buf, err_cap, "%s", g_err);
    }
    return g_status;
}

// Duplication and the HDR converter each cycle through a few textures.
#define TEXTURE_CAP 32

typedef struct {
    NvSession nv;
    HANDLE done;
    struct {
        uint64_t texture;
        void *registered;
    } textures[TEXTURE_CAP];
    uint32_t texture_count;
} D3dSession;

int32_t planck_nvenc_d3d11_probe(uint64_t device, uint32_t *caps, size_t caps_len, uint8_t *err_buf, size_t err_cap) {
    int32_t rc = ensure_loaded(err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }
    return nv_probe(DEVICE_TYPE_DIRECTX, (void *)(uintptr_t)device, caps, caps_len, err_buf, err_cap);
}

static void forget_textures(D3dSession *s) {
    nv_release(&s->nv, true);
    for (uint32_t i = 0; i < s->texture_count; i++) {
        nv_unregister(&s->nv, s->textures[i].registered);
    }
    s->texture_count = 0;
}

void planck_nvenc_close(uint64_t handle) {
    D3dSession *s = (D3dSession *)(uintptr_t)handle;
    if (!s) {
        return;
    }
    forget_textures(s);
    nv_stop(&s->nv);
    if (s->done) {
        CloseHandle(s->done);
    }
    free(s);
}

int32_t planck_nvenc_d3d11_open(
    uint64_t device,
    const uint32_t *cfg, size_t cfg_len,
    uint32_t *out_caps, size_t out_caps_len,
    uint64_t *out_handle,
    uint8_t *err_buf, size_t err_cap
) {
    *out_handle = 0;
    int32_t rc = ensure_loaded(err_buf, err_cap);
    if (rc != SHIM_OK) {
        return rc;
    }
    D3dSession *s = (D3dSession *)calloc(1, sizeof(D3dSession));
    if (!s) {
        write_err(err_buf, err_cap, "nvenc: out of memory");
        return SHIM_ERR;
    }
    s->done = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!s->done) {
        write_err(err_buf, err_cap, "nvenc: CreateEvent: error %lu", GetLastError());
        free(s);
        return SHIM_ERR;
    }
    rc = nv_start(&s->nv, DEVICE_TYPE_DIRECTX, (void *)(uintptr_t)device, s->done,
                  cfg, cfg_len, out_caps, out_caps_len, err_buf, err_cap);
    if (rc != SHIM_OK) {
        planck_nvenc_close((uint64_t)(uintptr_t)s);
        return rc;
    }
    *out_handle = (uint64_t)(uintptr_t)s;
    return SHIM_OK;
}

int32_t planck_nvenc_submit_d3d11(
    uint64_t handle, uint64_t texture, uint32_t format,
    uint32_t w, uint32_t h, uint32_t force_key,
    uint8_t *err_buf, size_t err_cap
) {
    D3dSession *s = (D3dSession *)session_of(handle, err_buf, err_cap);
    if (!s) {
        return SHIM_ERR;
    }
    void *registered = NULL;
    for (uint32_t i = 0; i < s->texture_count; i++) {
        if (s->textures[i].texture == texture) {
            registered = s->textures[i].registered;
        }
    }
    if (!registered) {
        if (s->texture_count == TEXTURE_CAP) {
            forget_textures(s);
        }
        int32_t rc = nv_register(&s->nv, RESOURCE_DIRECTX, texture, w, h, 0, format, &registered, err_buf, err_cap);
        if (rc != SHIM_OK) {
            return rc;
        }
        s->textures[s->texture_count].texture = texture;
        s->textures[s->texture_count].registered = registered;
        s->texture_count++;
    }
    return nv_submit(&s->nv, registered, w, h, w, force_key != 0, err_buf, err_cap);
}
