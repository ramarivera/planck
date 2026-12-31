// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// A desktop process can decode the stream but has no iOS audio session.
#include <stdint.h>
#include <stddef.h>

void *planck_mobile_audio_open(void) { return NULL; }
uint32_t planck_mobile_audio_available(void *output) { (void)output; return 0; }
int32_t planck_mobile_audio_write(void *output, const int16_t *pcm, size_t count) {
    (void)output; (void)pcm; (void)count;
    return -1;
}
void planck_mobile_audio_close(void *output) { (void)output; }
