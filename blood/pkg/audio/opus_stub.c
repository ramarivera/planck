// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Windows fallback stub for `libopus` symbols in `planck.audio` until a
// bundled Windows libopus static/import library is linked.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PLANCK_OPUS_UNIMPL (-5)

void *planck_opus_encoder_create(
    int32_t sample_rate, int32_t channels, int32_t app_code, int32_t bitrate,
    int32_t inband_fec, int32_t packet_loss_perc, int32_t dtx, int32_t *err_out
) {
    (void)sample_rate; (void)channels; (void)app_code; (void)bitrate;
    (void)inband_fec; (void)packet_loss_perc; (void)dtx;
    if (err_out) *err_out = PLANCK_OPUS_UNIMPL;
    return NULL;
}

void planck_opus_encoder_destroy(void *enc) { (void)enc; }
int32_t planck_opus_encoder_set_bitrate(void *enc, int32_t bitrate) { (void)enc; (void)bitrate; return PLANCK_OPUS_UNIMPL; }
int32_t planck_opus_encoder_set_inband_fec(void *enc, int32_t enable) { (void)enc; (void)enable; return PLANCK_OPUS_UNIMPL; }
int32_t planck_opus_encoder_set_packet_loss_perc(void *enc, int32_t perc) { (void)enc; (void)perc; return PLANCK_OPUS_UNIMPL; }
int32_t planck_opus_encoder_set_dtx(void *enc, int32_t enable) { (void)enc; (void)enable; return PLANCK_OPUS_UNIMPL; }
int32_t planck_opus_encoder_get_lookahead(void *enc, int32_t *out) { (void)enc; if (out) *out = 0; return PLANCK_OPUS_UNIMPL; }

int32_t planck_opus_encode(void *enc, const int16_t *pcm, size_t pcm_len, int32_t frame_size, int32_t channels, uint8_t *out, size_t out_len) {
    (void)enc; (void)pcm; (void)pcm_len; (void)frame_size; (void)channels; (void)out; (void)out_len;
    return PLANCK_OPUS_UNIMPL;
}

int32_t planck_opus_encode_float(void *enc, const float *pcm, size_t pcm_len, int32_t frame_size, int32_t channels, uint8_t *out, size_t out_len) {
    (void)enc; (void)pcm; (void)pcm_len; (void)frame_size; (void)channels; (void)out; (void)out_len;
    return PLANCK_OPUS_UNIMPL;
}

void *planck_opus_decoder_create(int32_t sample_rate, int32_t channels, int32_t *err_out) {
    (void)sample_rate; (void)channels;
    if (err_out) *err_out = PLANCK_OPUS_UNIMPL;
    return NULL;
}

void planck_opus_decoder_destroy(void *dec) { (void)dec; }

int32_t planck_opus_decode(void *dec, const uint8_t *pkt, size_t pkt_len, int16_t *pcm, size_t pcm_len, int32_t frame_size, int32_t channels, int32_t decode_fec) {
    (void)dec; (void)pkt; (void)pkt_len; (void)pcm; (void)pcm_len; (void)frame_size; (void)channels; (void)decode_fec;
    return PLANCK_OPUS_UNIMPL;
}

int32_t planck_opus_conceal(void *dec, int16_t *pcm, size_t pcm_len, int32_t frame_size, int32_t channels) {
    (void)dec; (void)pcm; (void)pcm_len; (void)frame_size; (void)channels;
    return PLANCK_OPUS_UNIMPL;
}

int32_t planck_opus_decode_float(void *dec, const uint8_t *pkt, size_t pkt_len, float *pcm, size_t pcm_len, int32_t frame_size, int32_t channels, int32_t decode_fec) {
    (void)dec; (void)pkt; (void)pkt_len; (void)pcm; (void)pcm_len; (void)frame_size; (void)channels; (void)decode_fec;
    return PLANCK_OPUS_UNIMPL;
}

size_t planck_opus_strerror(int32_t err, uint8_t *buf, size_t cap) {
    (void)err;
    const char *msg = "opus library not linked on this target";
    if (!buf || cap == 0) return 0u;
    size_t n = strlen(msg);
    if (n > cap) n = cap;
    memcpy(buf, msg, n);
    return n;
}
