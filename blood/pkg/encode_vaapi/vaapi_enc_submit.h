// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// H.264 and HEVC picture submission. Included by vaapi_enc_shim.c.
static int add_va_buf(VaEncState *st, VABufferID *bufs, int *nbufs, VABufferType typ, const void *data, size_t size, uint8_t *err_buf, size_t err_cap) {
    if (*nbufs >= MAX_VA_BUFS) {
        set_err(err_buf, err_cap, "too many VA buffers for picture");
        return -1;
    }
    VABufferID id = VA_INVALID_ID;
    VAStatus vas = vaCreateBuffer(st->dpy, st->ctx, typ, (unsigned int)size, 1, (void *)data, &id);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaCreateBuffer", vas);
        return -1;
    }
    bufs[(*nbufs)++] = id;
    return 0;
}

static int add_misc_rc_buffers(
    VaEncState *st,
    VABufferID *bufs,
    int *nbufs,
    uint32_t bitrate_bps,
    uint32_t fps,
    bool reset_rc,
    uint8_t *err_buf,
    size_t err_cap
) {
    // Rate control
    {
        uint8_t raw[sizeof(VAEncMiscParameterBuffer) + sizeof(VAEncMiscParameterRateControl)];
        memset(raw, 0, sizeof(raw));
        VAEncMiscParameterBuffer *m = (VAEncMiscParameterBuffer *)raw;
        m->type = VAEncMiscParameterTypeRateControl;
        VAEncMiscParameterRateControl rc;
        memset(&rc, 0, sizeof(rc));
        rc.bits_per_second = bitrate_bps;
        rc.target_percentage = 100;
        rc.window_size = 1000;
        rc.rc_flags.bits.disable_frame_skip = 1;
        rc.rc_flags.bits.disable_bit_stuffing = 1;
        rc.rc_flags.bits.reset = reset_rc ? 1u : 0u;
        memcpy(m->data, &rc, sizeof(rc));
        if (add_va_buf(st, bufs, nbufs, VAEncMiscParameterBufferType, raw, sizeof(raw), err_buf, err_cap) != 0) {
            return -1;
        }
    }
    // Frame rate
    {
        uint8_t raw[sizeof(VAEncMiscParameterBuffer) + sizeof(VAEncMiscParameterFrameRate)];
        memset(raw, 0, sizeof(raw));
        VAEncMiscParameterBuffer *m = (VAEncMiscParameterBuffer *)raw;
        m->type = VAEncMiscParameterTypeFrameRate;
        VAEncMiscParameterFrameRate fr;
        memset(&fr, 0, sizeof(fr));
        fr.framerate = fps;
        memcpy(m->data, &fr, sizeof(fr));
        if (add_va_buf(st, bufs, nbufs, VAEncMiscParameterBufferType, raw, sizeof(raw), err_buf, err_cap) != 0) {
            return -1;
        }
    }
    // HRD / VBV (1 frame buffer for low-latency streaming)
    {
        uint8_t raw[sizeof(VAEncMiscParameterBuffer) + sizeof(VAEncMiscParameterHRD)];
        memset(raw, 0, sizeof(raw));
        VAEncMiscParameterBuffer *m = (VAEncMiscParameterBuffer *)raw;
        m->type = VAEncMiscParameterTypeHRD;
        VAEncMiscParameterHRD hrd;
        memset(&hrd, 0, sizeof(hrd));
        uint32_t vbv = bitrate_bps / (fps > 0 ? fps : 60u);
        if (vbv < 8192u) {
            vbv = 8192u;
        }
        hrd.initial_buffer_fullness = vbv;
        hrd.buffer_size = vbv;
        memcpy(m->data, &hrd, sizeof(hrd));
        if (add_va_buf(st, bufs, nbufs, VAEncMiscParameterBufferType, raw, sizeof(raw), err_buf, err_cap) != 0) {
            return -1;
        }
    }
    return 0;
}

static int add_packed_header(
    VaEncState *st,
    VABufferID *bufs,
    int *nbufs,
    uint32_t packed_type,
    uint32_t bit_length,
    uint8_t has_emulation_bytes,
    const uint8_t *data,
    size_t data_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    VAEncPackedHeaderParameterBuffer ph;
    memset(&ph, 0, sizeof(ph));
    ph.type = packed_type;
    ph.bit_length = bit_length;
    ph.has_emulation_bytes = has_emulation_bytes;
    if (add_va_buf(st, bufs, nbufs, VAEncPackedHeaderParameterBufferType, &ph, sizeof(ph), err_buf, err_cap) != 0) {
        return -1;
    }
    return add_va_buf(st, bufs, nbufs, VAEncPackedHeaderDataBufferType, data, data_len, err_buf, err_cap);
}

#include "vaapi_enc_readback.h"

static int finish_and_read_coded(
    VaEncState *st,
    VABufferID *bufs,
    int nbufs,
    uint8_t *dst,
    size_t dst_len,
    size_t *out_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    VAStatus vas = vaBeginPicture(st->dpy, st->ctx, st->input_surf);
    if (vas != VA_STATUS_SUCCESS) {
        for (int i = 0; i < nbufs; i++) {
            vaDestroyBuffer(st->dpy, bufs[i]);
        }
        set_va_err(err_buf, err_cap, "vaBeginPicture", vas);
        return -1;
    }
    vas = vaRenderPicture(st->dpy, st->ctx, bufs, nbufs);
    if (vas != VA_STATUS_SUCCESS) {
        vaEndPicture(st->dpy, st->ctx);
        for (int i = 0; i < nbufs; i++) {
            vaDestroyBuffer(st->dpy, bufs[i]);
        }
        set_va_err(err_buf, err_cap, "vaRenderPicture", vas);
        return -1;
    }
    vas = vaEndPicture(st->dpy, st->ctx);
    for (int i = 0; i < nbufs; i++) {
        vaDestroyBuffer(st->dpy, bufs[i]);
    }
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaEndPicture", vas);
        return -1;
    }
    vas = vaSyncSurface(st->dpy, st->input_surf);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaSyncSurface", vas);
        return -1;
    }

    return read_coded(st, dst, dst_len, out_len, err_buf, err_cap);
}

int32_t planck_va_enc_copy_coded(uint64_t handle, uint8_t *dst, size_t dst_len) {
    if (handle == 0 || !dst) {
        return -EINVAL;
    }
    VaEncState *st = (VaEncState *)(uintptr_t)handle;
    if (dst_len < st->coded_copy_len) {
        return -ENOSPC;
    }
    if (st->coded_copy_len > 0) {
        memcpy(dst, st->coded_copy, st->coded_copy_len);
    }
    return 0;
}

// params[0..20] for HEVC submit:
//  0: key (0/1), 1: send_rc (0/1), 2: have_ref (0/1), 3: cur_idx (0/1),
//  4: poc, 5: fps, 6: bitrate_bps, 7: profile_idc, 8: level_idc,
//  9: bit_depth_minus8, 10: log2_min_cb_minus3, 11: log2_diff_max_min_cb,
//  12: log2_min_tb_minus2, 13: log2_diff_max_min_tb, 14: max_th_inter,
//  15: max_th_intra, 16: init_qp_minus26 (bitcast i32), 17: five_minus_max_merge_cand,
//  18: feature_flags (bit0: strong_intra, bit1: amp, bit2: sao, bit3: temporal_mvp,
//                     bit4: sign_hiding, bit5: cip, bit6: tskip, bit7: cu_qp_delta,
//                     bit8: loop_filter_across_slices),
//  19: coding_type (1=I,2=P,3=B), 20: slice_type (2=I,1=P,0=B)
int32_t planck_va_enc_submit_hevc(
    uint64_t handle,
    const uint32_t *params,
    size_t params_len,
    const uint32_t *slice_starts,
    size_t slice_starts_len,
    const uint8_t *packed_ps,
    size_t packed_ps_len,
    const uint8_t *packed_slices,
    size_t packed_slices_len,
    const uint32_t *packed_slice_offsets,
    size_t packed_slice_offsets_len,
    const uint32_t *packed_slice_lens,
    size_t packed_slice_lens_len,
    uint8_t *dst,
    size_t dst_len,
    size_t *out_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (handle == 0 || !params || params_len < 21 || !slice_starts || slice_starts_len < 2) {
        set_err(err_buf, err_cap, "invalid HEVC submit arguments");
        return -1;
    }
    VaEncState *st = (VaEncState *)(uintptr_t)handle;
    bool key = params[0] != 0;
    bool send_rc = params[1] != 0;
    bool have_ref = params[2] != 0;
    uint32_t cur_idx = params[3] & 1u;
    uint32_t poc = params[4];
    uint32_t fps = params[5];
    uint32_t bitrate_bps = params[6];
    uint32_t profile_idc = params[7];
    uint32_t level_idc = params[8];
    uint32_t depth = params[9];
    uint32_t min_cb_m3 = params[10];
    uint32_t diff_cb = params[11];
    uint32_t min_tb_m2 = params[12];
    uint32_t diff_tb = params[13];
    uint32_t th_inter = params[14];
    uint32_t th_intra = params[15];
    int32_t init_qp_m26 = (int32_t)params[16];
    uint32_t five_minus_merge = params[17];
    uint32_t ff = params[18];
    uint32_t coding_type = params[19];
    uint32_t slice_type = params[20];

    bool strong_intra = (ff & (1u << 0)) != 0;
    bool amp = (ff & (1u << 1)) != 0;
    bool sao = (ff & (1u << 2)) != 0;
    bool temporal_mvp = (ff & (1u << 3)) != 0;
    bool sign_hiding = (ff & (1u << 4)) != 0;
    bool cip = (ff & (1u << 5)) != 0;
    bool tskip = (ff & (1u << 6)) != 0;
    bool cu_qp_delta = (ff & (1u << 7)) != 0;
    bool loop_filter = (ff & (1u << 8)) != 0;

    VABufferID bufs[MAX_VA_BUFS];
    int nbufs = 0;

    if (key) {
        VAEncSequenceParameterBufferHEVC seq;
        memset(&seq, 0, sizeof(seq));
        seq.general_profile_idc = (uint8_t)profile_idc;
        seq.general_level_idc = (uint8_t)level_idc;
        seq.general_tier_flag = 0;
        seq.intra_period = fps * 10u;
        seq.intra_idr_period = fps * 10u;
        seq.ip_period = 1;
        seq.bits_per_second = bitrate_bps;
        seq.pic_width_in_luma_samples = (uint16_t)st->coded_w;
        seq.pic_height_in_luma_samples = (uint16_t)st->coded_h;
        seq.seq_fields.bits.chroma_format_idc = 1;
        seq.seq_fields.bits.bit_depth_luma_minus8 = depth;
        seq.seq_fields.bits.bit_depth_chroma_minus8 = depth;
        seq.seq_fields.bits.strong_intra_smoothing_enabled_flag = strong_intra ? 1u : 0u;
        seq.seq_fields.bits.amp_enabled_flag = amp ? 1u : 0u;
        seq.seq_fields.bits.sample_adaptive_offset_enabled_flag = sao ? 1u : 0u;
        seq.seq_fields.bits.sps_temporal_mvp_enabled_flag = temporal_mvp ? 1u : 0u;
        seq.seq_fields.bits.low_delay_seq = 1;
        seq.log2_min_luma_coding_block_size_minus3 = (uint8_t)min_cb_m3;
        seq.log2_diff_max_min_luma_coding_block_size = (uint8_t)diff_cb;
        seq.log2_min_transform_block_size_minus2 = (uint8_t)min_tb_m2;
        seq.log2_diff_max_min_transform_block_size = (uint8_t)diff_tb;
        seq.max_transform_hierarchy_depth_inter = (uint8_t)th_inter;
        seq.max_transform_hierarchy_depth_intra = (uint8_t)th_intra;
        if (add_va_buf(st, bufs, &nbufs, VAEncSequenceParameterBufferType, &seq, sizeof(seq), err_buf, err_cap) != 0) {
            goto fail;
        }
    }

    if (key || send_rc) {
        if (add_misc_rc_buffers(st, bufs, &nbufs, bitrate_bps, fps, send_rc && have_ref, err_buf, err_cap) != 0) {
            goto fail;
        }
    }

    VASurfaceID cur_surf = st->recon_surf[cur_idx];
    VASurfaceID ref_surf = st->recon_surf[1u - cur_idx];

    VAEncPictureParameterBufferHEVC pic;
    memset(&pic, 0, sizeof(pic));
    pic.decoded_curr_pic.picture_id = cur_surf;
    pic.decoded_curr_pic.pic_order_cnt = (int32_t)poc;
    pic.decoded_curr_pic.flags = 0;
    for (int i = 0; i < 15; i++) {
        pic.reference_frames[i].picture_id = VA_INVALID_SURFACE;
        pic.reference_frames[i].pic_order_cnt = 0;
        pic.reference_frames[i].flags = VA_PICTURE_HEVC_INVALID;
    }
    if (!key) {
        pic.reference_frames[0].picture_id = ref_surf;
        pic.reference_frames[0].pic_order_cnt = (int32_t)(poc - 1u);
        pic.reference_frames[0].flags = 0;
    }
    pic.coded_buf = st->coded_buf;
    pic.collocated_ref_pic_index = (temporal_mvp && !key) ? 0u : 0xffu;
    pic.pic_init_qp = (uint8_t)(26 + init_qp_m26);
    pic.num_ref_idx_l0_default_active_minus1 = 0;
    pic.nal_unit_type = key ? 19u /* IDR_W_RADL */ : 1u /* TRAIL_R */;
    pic.pic_fields.bits.idr_pic_flag = key ? 1u : 0u;
    pic.pic_fields.bits.coding_type = coding_type;
    pic.pic_fields.bits.reference_pic_flag = 1;
    pic.pic_fields.bits.sign_data_hiding_enabled_flag = sign_hiding ? 1u : 0u;
    pic.pic_fields.bits.constrained_intra_pred_flag = cip ? 1u : 0u;
    pic.pic_fields.bits.transform_skip_enabled_flag = tskip ? 1u : 0u;
    pic.pic_fields.bits.cu_qp_delta_enabled_flag = cu_qp_delta ? 1u : 0u;
    pic.pic_fields.bits.pps_loop_filter_across_slices_enabled_flag = loop_filter ? 1u : 0u;
    if (add_va_buf(st, bufs, &nbufs, VAEncPictureParameterBufferType, &pic, sizeof(pic), err_buf, err_cap) != 0) {
        goto fail;
    }

    if (st->packed && key && packed_ps && packed_ps_len > 0) {
        if (add_packed_header(st, bufs, &nbufs, VAEncPackedHeaderSequence, (uint32_t)(packed_ps_len * 8u), 1, packed_ps, packed_ps_len, err_buf, err_cap) != 0) {
            goto fail;
        }
    }

    size_t num_slices = slice_starts_len - 1u;
    for (size_t i = 0; i < num_slices; i++) {
        if (st->packed && packed_slices && i < packed_slice_offsets_len && i < packed_slice_lens_len) {
            uint32_t off = packed_slice_offsets[i];
            uint32_t len = packed_slice_lens[i];
            if ((size_t)off + (size_t)len <= packed_slices_len && len > 0) {
                if (add_packed_header(st, bufs, &nbufs, VAEncPackedHeaderSlice, len * 8u, 1, packed_slices + off, len, err_buf, err_cap) != 0) {
                    goto fail;
                }
            }
        }
        VAEncSliceParameterBufferHEVC sl;
        memset(&sl, 0, sizeof(sl));
        sl.slice_segment_address = slice_starts[i];
        sl.num_ctu_in_slice = slice_starts[i + 1u] - slice_starts[i];
        sl.slice_type = (uint8_t)slice_type;
        for (int k = 0; k < 15; k++) {
            sl.ref_pic_list0[k].picture_id = VA_INVALID_SURFACE;
            sl.ref_pic_list0[k].flags = VA_PICTURE_HEVC_INVALID;
            sl.ref_pic_list1[k].picture_id = VA_INVALID_SURFACE;
            sl.ref_pic_list1[k].flags = VA_PICTURE_HEVC_INVALID;
        }
        if (!key) {
            sl.ref_pic_list0[0].picture_id = ref_surf;
            sl.ref_pic_list0[0].pic_order_cnt = (int32_t)(poc - 1u);
            sl.ref_pic_list0[0].flags = 0;
            if (st->low_delay_b) {
                sl.ref_pic_list1[0].picture_id = ref_surf;
                sl.ref_pic_list1[0].pic_order_cnt = (int32_t)(poc - 1u);
                sl.ref_pic_list1[0].flags = 0;
            }
        }
        sl.max_num_merge_cand = (uint8_t)(5u - five_minus_merge);
        sl.slice_fields.bits.last_slice_of_pic_flag = (i == num_slices - 1u) ? 1u : 0u;
        sl.slice_fields.bits.slice_temporal_mvp_enabled_flag = (temporal_mvp && !key) ? 1u : 0u;
        sl.slice_fields.bits.slice_sao_luma_flag = sao ? 1u : 0u;
        sl.slice_fields.bits.slice_sao_chroma_flag = sao ? 1u : 0u;
        sl.slice_fields.bits.slice_loop_filter_across_slices_enabled_flag = loop_filter ? 1u : 0u;
        sl.slice_fields.bits.collocated_from_l0_flag = (st->low_delay_b && !key) ? 1u : 0u;
        if (add_va_buf(st, bufs, &nbufs, VAEncSliceParameterBufferType, &sl, sizeof(sl), err_buf, err_cap) != 0) {
            goto fail;
        }
    }

    return finish_and_read_coded(st, bufs, nbufs, dst, dst_len, out_len, err_buf, err_cap);

fail:
    for (int i = 0; i < nbufs; i++) {
        vaDestroyBuffer(st->dpy, bufs[i]);
    }
    return -1;
}

// params[0..11] for H.264 submit:
//  0: key (0/1), 1: send_rc (0/1), 2: have_ref (0/1), 3: cur_idx (0/1),
//  4: frame_num, 5: ref_frame_num, 6: poc, 7: ref_poc, 8: idr_pic_id,
//  9: fps, 10: bitrate_bps, 11: level_idc
int32_t planck_va_enc_submit_h264(
    uint64_t handle,
    const uint32_t *params,
    size_t params_len,
    const uint32_t *slice_starts,
    size_t slice_starts_len,
    const uint8_t *packed_sps,
    size_t packed_sps_len,
    const uint8_t *packed_pps,
    size_t packed_pps_len,
    const uint8_t *packed_slices,
    size_t packed_slices_len,
    const uint32_t *packed_slice_offsets,
    size_t packed_slice_offsets_len,
    const uint32_t *packed_slice_byte_lens,
    size_t packed_slice_byte_lens_len,
    const uint32_t *packed_slice_bit_lens,
    size_t packed_slice_bit_lens_len,
    uint8_t *dst,
    size_t dst_len,
    size_t *out_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    if (handle == 0 || !params || params_len < 12 || !slice_starts || slice_starts_len < 2) {
        set_err(err_buf, err_cap, "invalid H.264 submit arguments");
        return -1;
    }
    VaEncState *st = (VaEncState *)(uintptr_t)handle;
    bool key = params[0] != 0;
    bool send_rc = params[1] != 0;
    bool have_ref = params[2] != 0;
    uint32_t cur_idx = params[3] & 1u;
    uint32_t frame_num = params[4];
    uint32_t ref_frame_num = params[5];
    uint32_t poc = params[6];
    uint32_t ref_poc = params[7];
    uint32_t idr_pic_id = params[8];
    uint32_t fps = params[9];
    uint32_t bitrate_bps = params[10];
    uint32_t level_idc = params[11];

    VABufferID bufs[MAX_VA_BUFS];
    int nbufs = 0;

    if (key) {
        VAEncSequenceParameterBufferH264 seq;
        memset(&seq, 0, sizeof(seq));
        seq.seq_parameter_set_id = 0;
        seq.level_idc = (uint8_t)level_idc;
        seq.intra_period = fps * 10u;
        seq.intra_idr_period = fps * 10u;
        seq.ip_period = 1;
        seq.bits_per_second = bitrate_bps;
        seq.max_num_ref_frames = 1;
        seq.picture_width_in_mbs = (uint16_t)(st->coded_w / 16u);
        seq.picture_height_in_mbs = (uint16_t)(st->coded_h / 16u);
        seq.seq_fields.bits.chroma_format_idc = 1;
        seq.seq_fields.bits.frame_mbs_only_flag = 1;
        seq.seq_fields.bits.direct_8x8_inference_flag = 1;
        seq.seq_fields.bits.log2_max_frame_num_minus4 = 4;
        seq.seq_fields.bits.pic_order_cnt_type = 0;
        seq.seq_fields.bits.log2_max_pic_order_cnt_lsb_minus4 = 4;
        if (st->coded_w != st->vis_w || st->coded_h != st->vis_h) {
            seq.frame_cropping_flag = 1;
            seq.frame_crop_left_offset = 0;
            seq.frame_crop_right_offset = (st->coded_w - st->vis_w) / 2u;
            seq.frame_crop_top_offset = 0;
            seq.frame_crop_bottom_offset = (st->coded_h - st->vis_h) / 2u;
        }
        seq.vui_parameters_present_flag = 1;
        seq.vui_fields.bits.timing_info_present_flag = 1;
        seq.vui_fields.bits.fixed_frame_rate_flag = 1;
        seq.vui_fields.bits.bitstream_restriction_flag = 1;
        seq.vui_fields.bits.motion_vectors_over_pic_boundaries_flag = 1;
        seq.vui_fields.bits.log2_max_mv_length_horizontal = 15;
        seq.vui_fields.bits.log2_max_mv_length_vertical = 15;
        seq.num_units_in_tick = 1;
        seq.time_scale = fps * 2u;
        if (add_va_buf(st, bufs, &nbufs, VAEncSequenceParameterBufferType, &seq, sizeof(seq), err_buf, err_cap) != 0) {
            goto fail;
        }
    }

    if (key || send_rc) {
        if (add_misc_rc_buffers(st, bufs, &nbufs, bitrate_bps, fps, send_rc && have_ref, err_buf, err_cap) != 0) {
            goto fail;
        }
    }

    VASurfaceID cur_surf = st->recon_surf[cur_idx];
    VASurfaceID ref_surf = st->recon_surf[1u - cur_idx];

    VAEncPictureParameterBufferH264 pic;
    memset(&pic, 0, sizeof(pic));
    pic.CurrPic.picture_id = cur_surf;
    pic.CurrPic.frame_idx = frame_num;
    pic.CurrPic.flags = 0;
    pic.CurrPic.TopFieldOrderCnt = (int32_t)(poc * 2u);
    pic.CurrPic.BottomFieldOrderCnt = (int32_t)(poc * 2u);
    for (int i = 0; i < 16; i++) {
        pic.ReferenceFrames[i].picture_id = VA_INVALID_SURFACE;
        pic.ReferenceFrames[i].flags = VA_PICTURE_H264_INVALID;
    }
    if (!key) {
        pic.ReferenceFrames[0].picture_id = ref_surf;
        pic.ReferenceFrames[0].frame_idx = ref_frame_num;
        pic.ReferenceFrames[0].flags = VA_PICTURE_H264_SHORT_TERM_REFERENCE;
        pic.ReferenceFrames[0].TopFieldOrderCnt = (int32_t)(ref_poc * 2u);
        pic.ReferenceFrames[0].BottomFieldOrderCnt = (int32_t)(ref_poc * 2u);
    }
    pic.coded_buf = st->coded_buf;
    pic.pic_parameter_set_id = 0;
    pic.seq_parameter_set_id = 0;
    pic.frame_num = (uint16_t)frame_num;
    pic.pic_init_qp = 26;
    pic.num_ref_idx_l0_active_minus1 = 0;
    pic.num_ref_idx_l1_active_minus1 = 0;
    pic.pic_fields.bits.idr_pic_flag = key ? 1u : 0u;
    pic.pic_fields.bits.reference_pic_flag = 1;
    pic.pic_fields.bits.entropy_coding_mode_flag = (st->h264_profile_idc >= 77u) ? 1u : 0u;
    pic.pic_fields.bits.transform_8x8_mode_flag = (st->h264_profile_idc == 100u) ? 1u : 0u;
    pic.pic_fields.bits.deblocking_filter_control_present_flag = 1;
    if (add_va_buf(st, bufs, &nbufs, VAEncPictureParameterBufferType, &pic, sizeof(pic), err_buf, err_cap) != 0) {
        goto fail;
    }

    if (st->packed && key) {
        if (packed_sps && packed_sps_len > 0) {
            if (add_packed_header(st, bufs, &nbufs, VAEncPackedHeaderH264_SPS, (uint32_t)(packed_sps_len * 8u), 1, packed_sps, packed_sps_len, err_buf, err_cap) != 0) {
                goto fail;
            }
        }
        if (packed_pps && packed_pps_len > 0) {
            if (add_packed_header(st, bufs, &nbufs, VAEncPackedHeaderH264_PPS, (uint32_t)(packed_pps_len * 8u), 1, packed_pps, packed_pps_len, err_buf, err_cap) != 0) {
                goto fail;
            }
        }
    }

    size_t num_slices = slice_starts_len - 1u;
    for (size_t i = 0; i < num_slices; i++) {
        if (st->packed && packed_slices &&
            i < packed_slice_offsets_len && i < packed_slice_byte_lens_len && i < packed_slice_bit_lens_len) {
            uint32_t off = packed_slice_offsets[i];
            uint32_t blen = packed_slice_byte_lens[i];
            uint32_t bitlen = packed_slice_bit_lens[i];
            if ((size_t)off + (size_t)blen <= packed_slices_len && blen > 0 && bitlen > 0) {
                if (add_packed_header(st, bufs, &nbufs, VAEncPackedHeaderH264_Slice, bitlen, 0, packed_slices + off, blen, err_buf, err_cap) != 0) {
                    goto fail;
                }
            }
        }
        VAEncSliceParameterBufferH264 sl;
        memset(&sl, 0, sizeof(sl));
        sl.macroblock_address = slice_starts[i];
        sl.num_macroblocks = slice_starts[i + 1u] - slice_starts[i];
        sl.macroblock_info = VA_INVALID_ID;
        sl.slice_type = key ? 2u : 0u; // 2=I, 0=P
        sl.pic_parameter_set_id = 0;
        sl.idr_pic_id = (uint16_t)idr_pic_id;
        sl.pic_order_cnt_lsb = (uint16_t)((poc * 2u) & 0xffu);
        sl.num_ref_idx_active_override_flag = 0;
        sl.num_ref_idx_l0_active_minus1 = 0;
        sl.num_ref_idx_l1_active_minus1 = 0;
        for (int k = 0; k < 32; k++) {
            sl.RefPicList0[k].picture_id = VA_INVALID_SURFACE;
            sl.RefPicList0[k].flags = VA_PICTURE_H264_INVALID;
            sl.RefPicList1[k].picture_id = VA_INVALID_SURFACE;
            sl.RefPicList1[k].flags = VA_PICTURE_H264_INVALID;
        }
        if (!key) {
            sl.RefPicList0[0] = pic.ReferenceFrames[0];
        }
        sl.cabac_init_idc = 0;
        sl.slice_qp_delta = 0;
        sl.disable_deblocking_filter_idc = 0;
        if (add_va_buf(st, bufs, &nbufs, VAEncSliceParameterBufferType, &sl, sizeof(sl), err_buf, err_cap) != 0) {
            goto fail;
        }
    }

    return finish_and_read_coded(st, bufs, nbufs, dst, dst_len, out_len, err_buf, err_cap);

fail:
    for (int i = 0; i < nbufs; i++) {
        vaDestroyBuffer(st->dpy, bufs[i]);
    }
    return -1;
}
