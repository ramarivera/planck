// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Reading what the oneVPL dispatcher says about its implementations, one or more
// for each GPU. Included once by vpl_win_shim.c, after its loader table.

#ifndef PLANCK_VPL_WIN_IMPL_H
#define PLANCK_VPL_WIN_IMPL_H

// One field of an encoder description that the dispatcher owns.
static const uint8_t *desc_ptr(const uint8_t *b, size_t off) {
    return (const uint8_t *)(uintptr_t)get64_le(b, off);
}

// What the Intel hardware's HEVC encoder is described with. The profiles say
// which formats it codes: 1 Main, 2 Main 10, 4 the range extensions.
static void read_hevc(const uint8_t *d, uint32_t *caps) {
    const uint8_t *codecs = desc_ptr(d, VPL_ID_ENC_CODECS);
    uint16_t n = get16_le(d, VPL_ID_ENC_NUM_CODECS);
    for (uint16_t c = 0; codecs && c < n; c++) {
        const uint8_t *e = codecs + (size_t)c * VPL_ENC_SIZE;
        if (get32_le(e, 0) != VPL_CODEC_HEVC) {
            continue;
        }
        caps[0] = 1u;
        const uint8_t *profiles = desc_ptr(e, VPL_ENC_PROFILES);
        for (uint16_t p = 0; profiles && p < get16_le(e, VPL_ENC_NUM_PROFILES); p++) {
            const uint8_t *pr = profiles + (size_t)p * VPL_PROF_SIZE;
            uint32_t profile = get32_le(pr, 0);
            if (profile == 2u) caps[1] = 1u;
            if (profile == 4u) caps[2] = 1u;
            const uint8_t *mems = desc_ptr(pr, VPL_PROF_MEM_DESC);
            for (uint16_t m = 0; mems && m < get16_le(pr, VPL_PROF_NUM_MEM); m++) {
                const uint8_t *md = mems + (size_t)m * VPL_MEM_SIZE;
                uint32_t w = get32_le(md, VPL_MEM_WIDTH_MAX);
                uint32_t h = get32_le(md, VPL_MEM_HEIGHT_MAX);
                if (w > caps[3]) caps[3] = w;
                if (h > caps[4]) caps[4] = h;
            }
        }
    }
}

// The GPU of an implementation. 1 with its LUID, 0 when the runtime is too old to
// say or doesn't know.
static int impl_luid(void *loader, uint32_t i, uint64_t *luid) {
    void *desc = NULL;
    if (g_vpl.enum_impl(loader, i, VPL_IMPLCAPS_DEVICE_ID_EXTENDED, &desc) != 0 || !desc) {
        return 0;
    }
    const uint8_t *d = (const uint8_t *)desc;
    int known = get32_le(d, VPL_DEV_LUID_VALID) == 1u;
    *luid = get64_le(d, VPL_DEV_LUID);
    g_vpl.release_desc(loader, desc);
    return known;
}

// The next implementation from *i on that is Intel hardware on the GPU with this
// LUID, described in caps when given. 0 when there is none. With a runtime that
// names no GPU at all, any of them will do.
static int next_impl(void *loader, uint64_t luid, uint32_t *i, uint32_t *caps) {
    int names_gpus = 0;
    for (uint32_t k = 0; !names_gpus; k++) {
        void *desc = NULL;
        uint64_t any = 0;
        if (g_vpl.enum_impl(loader, k, 1u, &desc) != 0 || !desc) break;
        g_vpl.release_desc(loader, desc);
        names_gpus = impl_luid(loader, k, &any);
    }
    for (;; (*i)++) {
        void *desc = NULL;
        if (g_vpl.enum_impl(loader, *i, 1u, &desc) != 0 || !desc) return 0;
        const uint8_t *d = (const uint8_t *)desc;
        int fits = get32_le(d, VPL_ID_VENDOR_ID) == VPL_VENDOR_INTEL && get32_le(d, VPL_ID_IMPL) == VPL_IMPL_HARDWARE;
        if (fits && names_gpus) {
            uint64_t own = 0;
            fits = impl_luid(loader, *i, &own) && own == luid;
        }
        if (fits && caps) read_hevc(d, caps);
        g_vpl.release_desc(loader, desc);
        if (fits) return 1;
    }
}

#endif
