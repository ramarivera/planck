// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Included after VaEncState and the error helpers. Only staging survives return.
static int read_coded(VaEncState *st, uint8_t *dst, size_t dst_len,
                      size_t *out_len, uint8_t *err_buf, size_t err_cap) {
    st->coded_copy_len = 0;
    if (!out_len || (dst_len && !dst)) {
        set_err(err_buf, err_cap, "invalid coded output");
        return -1;
    }
    *out_len = 0;
    void *mapped = NULL;
    VAStatus vas = vaMapBuffer(st->dpy, st->coded_buf, &mapped);
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaMapBuffer (coded)", vas);
        return -1;
    }

    size_t total = 0;
    int rc = -1;
    for (VACodedBufferSegment *s = mapped; s; s = s->next) {
        if (!s->buf) continue;
        if (s->size > SIZE_MAX - total) {
            set_err(err_buf, err_cap, "coded output length overflow");
            goto unmap;
        }
        total += s->size;
    }

    if (total > dst_len) {
        if (total > st->coded_copy_cap) {
            size_t cap = total;
            if (total / 4u <= SIZE_MAX - total) cap += total / 4u;
            if (cap < 65536u) cap = 65536u;
            uint8_t *p = realloc(st->coded_copy, cap);
            if (!p) {
                set_err(err_buf, err_cap, "out of memory growing coded output buffer");
                goto unmap;
            }
            st->coded_copy = p;
            st->coded_copy_cap = cap;
        }
        dst = st->coded_copy;
    }

    size_t pos = 0;
    for (VACodedBufferSegment *s = mapped; s; s = s->next) {
        if (!s->buf || !s->size) continue;
        if (s->size > total - pos) {
            set_err(err_buf, err_cap, "coded segment length changed");
            goto unmap;
        }
        memcpy(dst + pos, s->buf, s->size);
        pos += s->size;
    }
    if (pos != total) {
        set_err(err_buf, err_cap, "coded output length changed");
        goto unmap;
    }
    rc = 0;

unmap:
    vas = vaUnmapBuffer(st->dpy, st->coded_buf);
    if (rc != 0) return rc;
    if (vas != VA_STATUS_SUCCESS) {
        set_va_err(err_buf, err_cap, "vaUnmapBuffer (coded)", vas);
        return -1;
    }
    if (total > dst_len) st->coded_copy_len = total;
    *out_len = total;
    return 0;
}
