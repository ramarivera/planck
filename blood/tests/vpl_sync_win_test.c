// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Standalone: clang -std=c11 -Wall -Wextra -Werror -Wno-unused-function blood/tests/vpl_sync_win_test.c -o vpl-sync-test.exe
// Encodes a picture with a oneVPL and a D3D11 context made up here. No GPU, driver or runtime is used.
#include "../pkg/encode_vpl/vpl_win_shim.c"

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d failed: %s\n", __LINE__, #x); exit(1); \
} } while (0)

static int32_t answer;
static int copies, releases, syncs;
static uint8_t surface[256], interface_table[64], coded[64];
static vpl_encoder_state enc;

static void WINAPI copy_subresource(com_obj *ctx, void *dst, uint32_t dst_sub, uint32_t x, uint32_t y, uint32_t z,
                                    void *src, uint32_t src_sub, const d3d11_box *box) {
    CHECK(ctx == enc.ctx && dst == (void *)0x77 && src == (void *)0x55 && box == &enc.box);
    CHECK(!dst_sub && !x && !y && !z && !src_sub);
    copies++;
}

static int32_t WINAPI release_surface(void *s) { CHECK(s == surface); releases++; return 0; }
static int32_t WINAPI native_handle(void *s, void **texture, uint32_t *type) {
    CHECK(s == surface);
    *texture = (void *)0x77;
    *type = 0;
    return 0;
}

static int32_t WINAPI get_surface(void *session, void **s) { CHECK(session == enc.session); *s = surface; return 0; }
static int32_t WINAPI encode_async(void *session, void *ctrl, void *s, void *bs, void **sync) {
    CHECK(session == enc.session && !ctrl && s == surface && bs == enc.bs);
    *sync = (void *)0x33;
    return 0;
}

// The runtime fills the bitstream in only when the picture is done.
static int32_t WINAPI sync_operation(void *session, void *sync, uint32_t wait_ms) {
    CHECK(session == enc.session && sync == (void *)0x33 && wait_ms == 2000u);
    syncs++;
    if (answer == 0) {
        memcpy(coded, "coded", 5);
        put32_le(enc.bs, VPL_BS_DATA_LENGTH, 5u);
        put16_le(enc.bs, VPL_BS_FRAME_TYPE, VPL_FRAME_IDR);
        put64_le(enc.bs, VPL_BS_TIMESTAMP, 9u);
    }
    return answer;
}

static int32_t encode(int32_t sync_answer, size_t *len, int32_t *status, uint32_t *key, int64_t *pts, char err[128]) {
    answer = sync_answer;
    copies = releases = syncs = 0;
    *len = 0;
    *status = 0;
    memset(err, 0, 128);
    int32_t rc = planck_vpl_encode_surface((uint64_t)(uintptr_t)&enc, 0x55, 9, 0, key, pts, len, status, (uint8_t *)err, 128);
    CHECK(copies == 1 && releases == 1 && syncs == 1);
    return rc;
}

int main(void) {
    static void *context_table[47];
    static com_obj context = {context_table};
    context_table[46] = (void *)copy_subresource;
    put64_le(interface_table, VPL_SFI_RELEASE, (uint64_t)(uintptr_t)release_surface);
    put64_le(interface_table, VPL_SFI_NATIVE_HANDLE, (uint64_t)(uintptr_t)native_handle);
    put64_le(surface, VPL_SURF_INTERFACE, (uint64_t)(uintptr_t)interface_table);
    g_vpl.get_surf = get_surface;
    g_vpl.enc_frame_async = encode_async;
    g_vpl.sync_op = sync_operation;
    enc.session = (void *)0x11;
    enc.ctx = &context;
    enc.bs_data = coded;
    enc.bs_cap = sizeof(coded);

    size_t len;
    int32_t status;
    uint32_t key = 0;
    int64_t pts = 0;
    char err[128];

    // MFX_ERR_NONE: the picture is done.
    CHECK(encode(0, &len, &status, &key, &pts, err) == PLANCK_VPL_OK && len == 5 && key == 1 && pts == 9 && !status);
    uint8_t out[5];
    CHECK(planck_vpl_copy_output((uint64_t)(uintptr_t)&enc, out, sizeof(out)) == PLANCK_VPL_OK && !memcmp(out, "coded", 5));

    // MFX_WRN_IN_EXECUTION: the GPU still writes to the buffer after two seconds.
    CHECK(encode(1, &len, &status, &key, &pts, err) == PLANCK_VPL_ERR_VPL && !len && status == 1);
    CHECK(!strcmp(err, "vpl: MFXVideoCORE_SyncOperation: mfxStatus 1"));

    // MFX_ERR_DEVICE_FAILED
    CHECK(encode(-17, &len, &status, &key, &pts, err) == PLANCK_VPL_ERR_VPL && !len && status == -17);
    CHECK(!strcmp(err, "vpl: MFXVideoCORE_SyncOperation: mfxStatus -17"));
    puts("vpl sync: passed");
    return 0;
}
