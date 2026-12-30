// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0
//
// What AMD's encoder offers for one codec. Part of amf_win_shim.c, which includes it once, after
// the helpers it uses.

static int32_t amf_probe_codec_unlocked(
    uint64_t d3d11_device,
    uint32_t codec_id,
    int32_t *accel_out,
    int64_t *max_bitrate_out,
    int64_t *max_profile_out,
    int64_t *streams_out,
    int64_t *hw_instances_out,
    int64_t *max_throughput_out,
    uint32_t *slice_output_out,
    int32_t *min_w_out,
    int32_t *max_w_out,
    int32_t *min_h_out,
    int32_t *max_h_out,
    int32_t *formats_out,
    size_t formats_cap,
    uint32_t *formats_len_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (d3d11_device == 0) {
        write_err(err_buf, err_len, "amf: null ID3D11Device");
        return PLANCK_AMF_ERR_INVALID_ARG;
    }
    const wchar_t *comp_name = codec_id >= 1u && codec_id <= 3u ? CODEC_NAMES[codec_id].component : NULL;
    if (!comp_name) {
        write_err(err_buf, err_len, "amf: unsupported codec id");
        return PLANCK_AMF_ERR_UNSUPPORTED;
    }

    amf_iface *factory = NULL;
    amf_iface *ctx = NULL;
    int32_t rc = open_amf_context(d3d11_device, &factory, &ctx, status_out, err_buf, err_len);
    if (rc != PLANCK_AMF_OK) return rc;

    amf_iface *comp = NULL;
    typedef int32_t (WINAPI *pfn_create_comp)(amf_iface *, amf_iface *, const wchar_t *, amf_iface **);
    int32_t r = ((pfn_create_comp)factory->vtbl[VT_FACTORY_CREATE_COMPONENT])(factory, ctx, comp_name, &comp);
    if (r != AMF_OK || !comp) {
        close_amf_context(ctx);
        if (status_out) *status_out = r;
        write_amf_err(err_buf, err_len, "CreateComponent", r);
        return PLANCK_AMF_ERR_AMF;
    }

    amf_iface *caps = NULL;
    typedef int32_t (WINAPI *pfn_get_caps)(amf_iface *, amf_iface **);
    r = ((pfn_get_caps)comp->vtbl[VT_COMP_GET_CAPS])(comp, &caps);
    if (r != AMF_OK || !caps) {
        amf_release(comp);
        close_amf_context(ctx);
        if (status_out) *status_out = r;
        write_amf_err(err_buf, err_len, "GetCaps", r);
        return PLANCK_AMF_ERR_AMF;
    }

    typedef int32_t (WINAPI *pfn_get_accel)(amf_iface *);
    if (accel_out) *accel_out = ((pfn_get_accel)caps->vtbl[VT_CAPS_GET_ACCEL])(caps);

    int64_t val = 0;
    if (codec_id == 2u) {
        if (max_bitrate_out && amf_get_int(caps, L"HevcMaxBitrate", &val)) *max_bitrate_out = val;
        if (max_profile_out && amf_get_int(caps, L"HevcMaxProfile", &val)) *max_profile_out = val;
        if (streams_out && amf_get_int(caps, L"HevcNumOfStreams", &val)) *streams_out = val;
        if (hw_instances_out && amf_get_int(caps, L"HevcNumOfHwInstances", &val)) *hw_instances_out = val;
        if (max_throughput_out && amf_get_int(caps, L"HevcMaxThroughput", &val)) *max_throughput_out = val;
        if (slice_output_out && amf_get_int(caps, L"HevcSupportSliceOutput", &val)) *slice_output_out = val != 0 ? 1u : 0u;
    } else if (codec_id == 3u) {
        if (max_bitrate_out && amf_get_int(caps, L"Av1MaxBitrate", &val)) *max_bitrate_out = val;
        if (max_profile_out && amf_get_int(caps, L"Av1MaxProfile", &val)) *max_profile_out = val;
        if (streams_out && amf_get_int(caps, L"Av1NumOfStreams", &val)) *streams_out = val;
        if (hw_instances_out && amf_get_int(caps, L"Av1CapNumOfHwInstances", &val)) *hw_instances_out = val;
        if (max_throughput_out && amf_get_int(caps, L"Av1CapMaxThroughput", &val)) *max_throughput_out = val;
        if (slice_output_out && amf_get_int(caps, L"Av1SupportSliceOutput", &val)) *slice_output_out = val != 0 ? 1u : 0u;
    }

    amf_iface *io = NULL;
    typedef int32_t (WINAPI *pfn_get_io)(amf_iface *, amf_iface **);
    if (((pfn_get_io)caps->vtbl[VT_CAPS_GET_INPUT_CAPS])(caps, &io) == AMF_OK && io) {
        typedef void (WINAPI *pfn_range)(amf_iface *, int32_t *, int32_t *);
        typedef int32_t (WINAPI *pfn_num_fmt)(amf_iface *);
        typedef int32_t (WINAPI *pfn_fmt_at)(amf_iface *, int32_t, int32_t *, uint8_t *);
        int32_t lo = 0, hi = 0;
        ((pfn_range)io->vtbl[VT_IO_GET_WIDTH_RANGE])(io, &lo, &hi);
        if (min_w_out) *min_w_out = lo;
        if (max_w_out) *max_w_out = hi;
        lo = 0; hi = 0;
        ((pfn_range)io->vtbl[VT_IO_GET_HEIGHT_RANGE])(io, &lo, &hi);
        if (min_h_out) *min_h_out = lo;
        if (max_h_out) *max_h_out = hi;

        int32_t n = ((pfn_num_fmt)io->vtbl[VT_IO_GET_NUM_FORMATS])(io);
        uint32_t written = 0;
        for (int32_t i = 0; i < n && (size_t)written < formats_cap; i++) {
            int32_t fmt = 0;
            uint8_t native = 0;
            if (((pfn_fmt_at)io->vtbl[VT_IO_GET_FORMAT_AT])(io, i, &fmt, &native) == AMF_OK) {
                if (formats_out) formats_out[written] = fmt;
                written++;
            }
        }
        if (formats_len_out) *formats_len_out = written;
        amf_release(io);
    }

    amf_release(caps);
    amf_release(comp);
    close_amf_context(ctx);
    return PLANCK_AMF_OK;
}

int32_t planck_amf_probe_codec(
    uint64_t d3d11_device,
    uint32_t codec_id,
    int32_t *accel_out,
    int64_t *max_bitrate_out,
    int64_t *max_profile_out,
    int64_t *streams_out,
    int64_t *hw_instances_out,
    int64_t *max_throughput_out,
    uint32_t *slice_output_out,
    int32_t *min_w_out,
    int32_t *max_w_out,
    int32_t *min_h_out,
    int32_t *max_h_out,
    int32_t *formats_out,
    size_t formats_cap,
    uint32_t *formats_len_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (!amf_gate_take()) {
        if (status_out) *status_out = 0;
        write_err(err_buf, err_len, AMF_NO_GATE);
        return PLANCK_AMF_ERR_NOT_AVAILABLE;
    }
    int32_t rc = amf_probe_codec_unlocked(
        d3d11_device, codec_id, accel_out, max_bitrate_out, max_profile_out, streams_out, hw_instances_out,
        max_throughput_out, slice_output_out, min_w_out, max_w_out, min_h_out, max_h_out, formats_out,
        formats_cap, formats_len_out, status_out, err_buf, err_len
    );
    amf_gate_leave();
    return rc;
}
