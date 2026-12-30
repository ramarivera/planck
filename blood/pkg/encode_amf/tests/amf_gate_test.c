// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0
//
// Windows test. Link user32. Needs no AMD GPU, no window and no signed-in session.
// Something else has the gate's name, so it can't be made: nothing may reach the driver then. Once the
// name is free, everything works again. The driver is a stand-in that counts its calls.
#undef NDEBUG
#include <assert.h>
#include "../amf_win_shim.c"

static int calls;
static int64_t WINAPI count(amf_iface *self) { (void)self; ++calls; return 0; }
static void *methods[64];
static amf_iface fake = {methods};

static uint64_t encoder(void) {
    amf_encoder_state *st = calloc(1, sizeof(*st));
    assert(st);
    st->comp = st->ctx = &fake;
    return (uint64_t)(uintptr_t)st;
}
static int32_t open_one(uint64_t *handle, char *err, size_t len) {
    return planck_amf_open(0x1000, 2, 0, 1920, 1080, NULL, 0, NULL, 0, NULL, 0, handle, NULL, (uint8_t *)err, len);
}
static int32_t probe_one(char *err, size_t len) {
    return planck_amf_probe_codec(0x1000, 2, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                                  NULL, 0, NULL, NULL, (uint8_t *)err, len);
}

int main(void) {
    for (int i = 0; i < 64; i++) methods[i] = (void *)count;
    wchar_t name[48];
    swprintf(name, 48, L"Local\\PlanckSwapChain-%lu", GetCurrentProcessId());
    HANDLE squatter = CreateEventW(NULL, FALSE, FALSE, name);
    assert(squatter && !amf_gate());

    char err[256] = "";
    uint64_t handle = 7;
    assert(open_one(&handle, err, sizeof(err)) == PLANCK_AMF_ERR_NOT_AVAILABLE);
    assert(!handle && !strcmp(err, AMF_NO_GATE));
    err[0] = 0;
    assert(probe_one(err, sizeof(err)) == PLANCK_AMF_ERR_NOT_AVAILABLE && !strcmp(err, AMF_NO_GATE));
    // Not even loaded, let alone called.
    assert(!g_amf_dll && !GetModuleHandleW(L"amfrt64.dll"));
    planck_amf_close(encoder());
    assert(!calls);
    // A window isn't made either.
    assert(!planck_amf_pause_opening());

    CloseHandle(squatter);
    assert(planck_amf_pause_opening() && !planck_amf_pause_opening());
    planck_amf_resume_opening();
    planck_amf_close(encoder());
    assert(calls > 0);
    // Closing gave the gate back.
    assert(planck_amf_pause_opening());
    planck_amf_resume_opening();
    puts("ok");
    return 0;
}
