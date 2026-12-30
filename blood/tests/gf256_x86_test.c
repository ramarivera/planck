// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Each level of the error-correction loop against plain arithmetic. From the repository root:
//   cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -o "$OUT" blood/tests/gf256_x86_test.c && "$OUT"
#include "../pkg/transport_core/gf256_shim.c"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t mul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (; b; b >>= 1) {
        if (b & 1) r ^= a;
        a = (uint8_t)((a << 1) ^ (a & 0x80 ? 0x1d : 0));
    }
    return r;
}

int main(void) {
    static uint8_t lo[8192], hi[8192], src[200], at[4 * 256], want[4 * 256];
    for (int c = 0; c < 256; c++)
        for (int x = 0; x < 32; x++) {
            lo[c * 32 + x] = mul((uint8_t)c, (uint8_t)(x & 15));
            hi[c * 32 + x] = mul((uint8_t)c, (uint8_t)((x & 15) << 4));
        }
    for (size_t i = 0; i < sizeof src; i++) src[i] = (uint8_t)(i * 167 + 13);
    const int best = gf_level(), counts[] = { 1, 2, 4 };
    printf("this CPU: level %d\n", best);
    for (int level = GF_SSSE3; level <= best; level++)
        for (int c = 0; c < 256; c++)
            for (int m = 0; m < 3; m++)
                for (size_t len = 0; len <= 131; len += c % 16 ? 67 : 1)
                    for (int add = 0; add < 2; add++) {
                        const int n = counts[m];
                        // Exactly as long as it may read, so the sanitizer sees a byte too many.
                        uint8_t *in = malloc(len ? len : 1);
                        memcpy(in, src + 3, len);
                        for (size_t i = 0; i < sizeof at; i++) at[i] = want[i] = (uint8_t)(i * 31 + 7);
                        gf_job j = { .src = in, .len = len, .add = add };
                        for (int k = 0; k < n; k++) {
                            const uint8_t co = (uint8_t)(c * (k + 1) + k);
                            j.out[k] = at + k * 256 + 5;
                            j.lo[k] = lo + co * 32;
                            j.hi[k] = hi + co * 32;
                            for (size_t i = 0; i < len; i++) {
                                uint8_t *w = &want[(size_t)k * 256 + 5 + i];
                                *w = (uint8_t)((add ? *w : 0) ^ mul(co, in[i]));
                            }
                        }
                        assert(gf_run(&j, n, level) == 1);
                        assert(!memcmp(at, want, sizeof at));
                        free(in);
                    }
    // Nothing is written past the end, and an old CPU is left to the caller.
    const uint64_t past = sizeof at - 9;
    const uint8_t one = 1;
    assert(!planck_gf256_mul(src, 10, at, sizeof at, &past, 1, &one, 1, lo, 8192, hi, 8192, 0));
    gf_job j = { .src = src, .len = 16 };
    assert(gf_run(&j, 1, GF_NONE) == 0);
    puts("ok: every coefficient at every level");
    return 0;
}
