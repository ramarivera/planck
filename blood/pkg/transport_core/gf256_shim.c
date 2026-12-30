// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// The inner loop of planck.fec for x86-64, which picks AVX2 or SSSE3 when the program
// runs. Blood 0.0.22 can only choose when it compiles, and without a byte shuffle the
// loop is about fifteen times slower.
#include <stddef.h>
#include <stdint.h>

#if defined(__x86_64__) || defined(_M_X64)
#include <cpuid.h>
#include <immintrin.h>

enum { GF_UNKNOWN, GF_NONE, GF_SSSE3, GF_AVX2 };

static int gf_level(void) {
    static int known;
    int level = __atomic_load_n(&known, __ATOMIC_RELAXED);
    if (level != GF_UNKNOWN) return level;
    level = GF_NONE;
    unsigned a, b, c, d;
    if (__get_cpuid(1, &a, &b, &c, &d)) {
        if (c & (1u << 9)) level = GF_SSSE3;
        // AVX2 also needs a system that saves the wide registers: OSXSAVE and AVX.
        if ((c & (3u << 27)) == (3u << 27)) {
            uint32_t lo, hi;
            __asm__("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
            (void)hi;
            if ((lo & 6u) == 6u && __get_cpuid_count(7, 0, &a, &b, &c, &d) && (b & (1u << 5))) level = GF_AVX2;
        }
    }
    __atomic_store_n(&known, level, __ATOMIC_RELAXED);
    return level;
}

typedef struct {
    const uint8_t *src;
    uint8_t *out[4];
    // The products of each coefficient with a low and with a high half byte, twice over.
    const uint8_t *lo[4], *hi[4];
    size_t len;
    int add;
} gf_job;

__attribute__((target("avx2"), always_inline)) static inline size_t gf_avx2_n(const gf_job *j, const int n) {
    const __m256i mask = _mm256_set1_epi8(0x0f);
    __m256i lo[4], hi[4];
    for (int k = 0; k < n; k++) {
        lo[k] = _mm256_loadu_si256((const __m256i *)j->lo[k]);
        hi[k] = _mm256_loadu_si256((const __m256i *)j->hi[k]);
    }
    size_t i = 0;
    for (; i + 32 <= j->len; i += 32) {
        const __m256i v = _mm256_loadu_si256((const __m256i *)(j->src + i));
        const __m256i l = _mm256_and_si256(v, mask), h = _mm256_and_si256(_mm256_srli_epi64(v, 4), mask);
        for (int k = 0; k < n; k++) {
            __m256i r = _mm256_xor_si256(_mm256_shuffle_epi8(lo[k], l), _mm256_shuffle_epi8(hi[k], h));
            __m256i *out = (__m256i *)(j->out[k] + i);
            if (j->add) r = _mm256_xor_si256(r, _mm256_loadu_si256(out));
            _mm256_storeu_si256(out, r);
        }
    }
    return i;
}

__attribute__((target("avx2"))) static size_t gf_avx2(const gf_job *j, int n) {
    return n == 4 ? gf_avx2_n(j, 4) : n == 2 ? gf_avx2_n(j, 2) : gf_avx2_n(j, 1);
}

__attribute__((target("ssse3"))) static size_t gf_ssse3(const gf_job *j, int n, size_t i) {
    const __m128i mask = _mm_set1_epi8(0x0f);
    for (; i + 16 <= j->len; i += 16) {
        const __m128i v = _mm_loadu_si128((const __m128i *)(j->src + i));
        const __m128i l = _mm_and_si128(v, mask), h = _mm_and_si128(_mm_srli_epi64(v, 4), mask);
        for (int k = 0; k < n; k++) {
            __m128i r = _mm_xor_si128(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)j->lo[k]), l),
                                      _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)j->hi[k]), h));
            __m128i *out = (__m128i *)(j->out[k] + i);
            if (j->add) r = _mm_xor_si128(r, _mm_loadu_si128(out));
            _mm_storeu_si128(out, r);
        }
    }
    return i;
}

static int32_t gf_run(const gf_job *j, int n, int level) {
    if (level < GF_SSSE3) return 0;
    size_t i = level == GF_AVX2 ? gf_avx2(j, n) : 0;
    i = gf_ssse3(j, n, i);
    for (; i < j->len; i++) {
        const uint8_t b = j->src[i];
        for (int k = 0; k < n; k++) {
            const uint8_t r = (uint8_t)(j->lo[k][b & 15] ^ j->hi[k][b >> 4]);
            j->out[k][i] = j->add ? (uint8_t)(j->out[k][i] ^ r) : r;
        }
    }
    return 1;
}
#endif

/* Multiplies `src` by each coefficient in GF(2^8), into `dst` at each offset of `outs`, or
 * adds it to what is there. `lo` and `hi` hold 32 bytes for each of the 256 coefficients.
 * 0 when this CPU has nothing faster than the caller's own loop, which must then run. */
int32_t planck_gf256_mul(
    const uint8_t *src, size_t len, uint8_t *dst, size_t dst_len, const uint64_t *outs, size_t n,
    const uint8_t *coeffs, size_t n_coeffs, const uint8_t *lo, size_t lo_len, const uint8_t *hi, size_t hi_len, int32_t add
) {
#if defined(__x86_64__) || defined(_M_X64)
    if ((n != 1 && n != 2 && n != 4) || n_coeffs != n || lo_len != 8192 || hi_len != 8192 || len > dst_len) return 0;
    gf_job j = { .src = src, .len = len, .add = add };
    for (size_t k = 0; k < n; k++) {
        if (outs[k] > dst_len - len) return 0;
        j.out[k] = dst + outs[k];
        j.lo[k] = lo + (size_t)coeffs[k] * 32;
        j.hi[k] = hi + (size_t)coeffs[k] * 32;
    }
    return gf_run(&j, (int)n, gf_level());
#else
    (void)src; (void)len; (void)dst; (void)dst_len; (void)outs; (void)n; (void)coeffs; (void)n_coeffs;
    (void)lo; (void)lo_len; (void)hi; (void)hi_len; (void)add;
    return 0;
#endif
}
