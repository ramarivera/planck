/*
 * Narrow C11 shim bridging `planck.audio` to system `libopus`.
 *
 * All functions are stateless across handles (each OpusEncoder / OpusDecoder is
 * owned exclusively by a linear Blood struct). Zero global mutable state.
 */

#include <limits.h>
#include <opus.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PLANCK_OPUS_APP_LOWDELAY 0
#define PLANCK_OPUS_APP_VOIP     1
#define PLANCK_OPUS_APP_AUDIO    2

void *planck_opus_encoder_create(
    int32_t sample_rate,
    int32_t channels,
    int32_t app_code,
    int32_t bitrate,
    int32_t inband_fec,
    int32_t packet_loss_perc,
    int32_t dtx,
    int32_t *err_out
) {
    int app = OPUS_APPLICATION_RESTRICTED_LOWDELAY;
    if (app_code == PLANCK_OPUS_APP_LOWDELAY) {
        app = OPUS_APPLICATION_RESTRICTED_LOWDELAY;
    } else if (app_code == PLANCK_OPUS_APP_VOIP) {
        app = OPUS_APPLICATION_VOIP;
    } else if (app_code == PLANCK_OPUS_APP_AUDIO) {
        app = OPUS_APPLICATION_AUDIO;
    } else {
        if (err_out) *err_out = OPUS_BAD_ARG;
        return NULL;
    }

    int err = OPUS_OK;
    OpusEncoder *enc = opus_encoder_create((opus_int32)sample_rate, (int)channels, app, &err);
    if (!enc || err != OPUS_OK) {
        if (enc) opus_encoder_destroy(enc);
        if (err_out) *err_out = (err != OPUS_OK) ? err : OPUS_ALLOC_FAIL;
        return NULL;
    }

    if (bitrate > 0) {
        err = opus_encoder_ctl(enc, OPUS_SET_BITRATE((opus_int32)bitrate));
        if (err != OPUS_OK) {
            opus_encoder_destroy(enc);
            if (err_out) *err_out = err;
            return NULL;
        }
    }

    if (inband_fec != 0) {
        err = opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(1));
        if (err != OPUS_OK) {
            opus_encoder_destroy(enc);
            if (err_out) *err_out = err;
            return NULL;
        }
    }

    if (packet_loss_perc > 0) {
        err = opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC((int)packet_loss_perc));
        if (err != OPUS_OK) {
            opus_encoder_destroy(enc);
            if (err_out) *err_out = err;
            return NULL;
        }
    }

    if (dtx != 0) {
        err = opus_encoder_ctl(enc, OPUS_SET_DTX(1));
        if (err != OPUS_OK) {
            opus_encoder_destroy(enc);
            if (err_out) *err_out = err;
            return NULL;
        }
    }

    if (err_out) *err_out = OPUS_OK;
    return (void *)enc;
}

void planck_opus_encoder_destroy(void *enc) {
    if (enc) {
        opus_encoder_destroy((OpusEncoder *)enc);
    }
}

int32_t planck_opus_encoder_set_bitrate(void *enc, int32_t bitrate) {
    if (!enc) return OPUS_BAD_ARG;
    return (int32_t)opus_encoder_ctl((OpusEncoder *)enc, OPUS_SET_BITRATE((opus_int32)bitrate));
}

int32_t planck_opus_encoder_set_inband_fec(void *enc, int32_t enable) {
    if (!enc) return OPUS_BAD_ARG;
    return (int32_t)opus_encoder_ctl((OpusEncoder *)enc, OPUS_SET_INBAND_FEC(enable ? 1 : 0));
}

int32_t planck_opus_encoder_set_packet_loss_perc(void *enc, int32_t perc) {
    if (!enc) return OPUS_BAD_ARG;
    return (int32_t)opus_encoder_ctl((OpusEncoder *)enc, OPUS_SET_PACKET_LOSS_PERC((int)perc));
}

int32_t planck_opus_encoder_set_dtx(void *enc, int32_t enable) {
    if (!enc) return OPUS_BAD_ARG;
    return (int32_t)opus_encoder_ctl((OpusEncoder *)enc, OPUS_SET_DTX(enable ? 1 : 0));
}

int32_t planck_opus_encoder_get_lookahead(void *enc, int32_t *out) {
    if (!enc || !out) return OPUS_BAD_ARG;
    opus_int32 lookahead = 0;
    int err = opus_encoder_ctl((OpusEncoder *)enc, OPUS_GET_LOOKAHEAD(&lookahead));
    if (err == OPUS_OK) {
        *out = (int32_t)lookahead;
    }
    return (int32_t)err;
}

int32_t planck_opus_encode(
    void *enc,
    const int16_t *pcm,
    size_t pcm_len,
    int32_t frame_size,
    int32_t channels,
    uint8_t *out,
    size_t out_len
) {
    if (!enc || !pcm || !out || frame_size <= 0 || channels <= 0 || out_len == 0) {
        return OPUS_BAD_ARG;
    }
    size_t expected = (size_t)frame_size * (size_t)channels;
    if (pcm_len != expected) {
        return OPUS_BAD_ARG;
    }
    opus_int32 max_bytes = (out_len > (size_t)INT32_MAX) ? INT32_MAX : (opus_int32)out_len;
    return (int32_t)opus_encode((OpusEncoder *)enc, (const opus_int16 *)pcm, (int)frame_size, out, max_bytes);
}

int32_t planck_opus_encode_float(
    void *enc,
    const float *pcm,
    size_t pcm_len,
    int32_t frame_size,
    int32_t channels,
    uint8_t *out,
    size_t out_len
) {
    if (!enc || !pcm || !out || frame_size <= 0 || channels <= 0 || out_len == 0) {
        return OPUS_BAD_ARG;
    }
    size_t expected = (size_t)frame_size * (size_t)channels;
    if (pcm_len != expected) {
        return OPUS_BAD_ARG;
    }
    opus_int32 max_bytes = (out_len > (size_t)INT32_MAX) ? INT32_MAX : (opus_int32)out_len;
    return (int32_t)opus_encode_float((OpusEncoder *)enc, pcm, (int)frame_size, out, max_bytes);
}

void *planck_opus_decoder_create(int32_t sample_rate, int32_t channels, int32_t *err_out) {
    int err = OPUS_OK;
    OpusDecoder *dec = opus_decoder_create((opus_int32)sample_rate, (int)channels, &err);
    if (!dec || err != OPUS_OK) {
        if (dec) opus_decoder_destroy(dec);
        if (err_out) *err_out = (err != OPUS_OK) ? err : OPUS_ALLOC_FAIL;
        return NULL;
    }
    if (err_out) *err_out = OPUS_OK;
    return (void *)dec;
}

void planck_opus_decoder_destroy(void *dec) {
    if (dec) {
        opus_decoder_destroy((OpusDecoder *)dec);
    }
}

int32_t planck_opus_decode(
    void *dec,
    const uint8_t *pkt,
    size_t pkt_len,
    int16_t *pcm,
    size_t pcm_len,
    int32_t frame_size,
    int32_t channels,
    int32_t decode_fec
) {
    if (!dec || !pkt || pkt_len == 0 || !pcm || frame_size <= 0 || channels <= 0) {
        return OPUS_BAD_ARG;
    }
    size_t needed = (size_t)frame_size * (size_t)channels;
    if (pcm_len < needed || pkt_len > (size_t)INT32_MAX) {
        return OPUS_BAD_ARG;
    }
    return (int32_t)opus_decode(
        (OpusDecoder *)dec,
        pkt,
        (opus_int32)pkt_len,
        (opus_int16 *)pcm,
        (int)frame_size,
        decode_fec ? 1 : 0
    );
}

int32_t planck_opus_conceal(
    void *dec,
    int16_t *pcm,
    size_t pcm_len,
    int32_t frame_size,
    int32_t channels
) {
    if (!dec || !pcm || frame_size <= 0 || channels <= 0) {
        return OPUS_BAD_ARG;
    }
    size_t needed = (size_t)frame_size * (size_t)channels;
    if (pcm_len < needed) {
        return OPUS_BAD_ARG;
    }
    return (int32_t)opus_decode(
        (OpusDecoder *)dec,
        NULL,
        0,
        (opus_int16 *)pcm,
        (int)frame_size,
        0
    );
}

int32_t planck_opus_decode_float(
    void *dec,
    const uint8_t *pkt,
    size_t pkt_len,
    float *pcm,
    size_t pcm_len,
    int32_t frame_size,
    int32_t channels,
    int32_t decode_fec
) {
    if (!dec || !pkt || pkt_len == 0 || !pcm || frame_size <= 0 || channels <= 0) {
        return OPUS_BAD_ARG;
    }
    size_t needed = (size_t)frame_size * (size_t)channels;
    if (pcm_len < needed || pkt_len > (size_t)INT32_MAX) {
        return OPUS_BAD_ARG;
    }
    return (int32_t)opus_decode_float(
        (OpusDecoder *)dec,
        pkt,
        (opus_int32)pkt_len,
        pcm,
        (int)frame_size,
        decode_fec ? 1 : 0
    );
}

size_t planck_opus_strerror(int32_t err, uint8_t *buf, size_t buf_len) {
    const char *msg = opus_strerror((int)err);
    if (!msg || !buf || buf_len == 0) {
        return 0;
    }
    size_t n = strlen(msg);
    if (n > buf_len) {
        n = buf_len;
    }
    memcpy(buf, msg, n);
    return n;
}
