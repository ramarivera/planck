/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* macOS Objective-C ARC input shim: CoreGraphics CGEvent injection and
 * AXIsProcessTrusted. */

#import "darwin_io_shim.h"

#ifdef __APPLE__

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <IOKit/IOReturn.h>
#import <stdlib.h>
#import <string.h>

static void set_err(uint8_t *err_ptr, size_t err_len, const char *msg) {
    if (!err_ptr || err_len == 0) return;
    if (!msg) {
        err_ptr[0] = 0;
        return;
    }
    size_t n = strlen(msg);
    if (n >= err_len) n = err_len - 1;
    memcpy(err_ptr, msg, n);
    err_ptr[n] = 0;
}

/* ---------- CoreGraphics CGEvent Input Injection ---------- */

typedef struct {
    CGEventSourceRef source;
} planck_cg_input_ctx_t;

int32_t planck_darwin_input_is_trusted(uint32_t *trusted_out) {
    if (trusted_out) {
        *trusted_out = AXIsProcessTrusted() ? 1u : 0u;
    }
    return PLANCK_DARWIN_OK;
}

int32_t planck_darwin_input_display_bounds(
    uint32_t display_id,
    double *x_out, double *y_out, double *w_out, double *h_out,
    uint8_t *err_ptr, size_t err_len) {
    CGRect b = CGDisplayBounds(display_id ? display_id : CGMainDisplayID());
    if (CGRectIsEmpty(b)) {
        set_err(err_ptr, err_len, "captured display unavailable");
        return PLANCK_DARWIN_ERR_INVALID;
    }
    if (x_out) *x_out = (double)b.origin.x;
    if (y_out) *y_out = (double)b.origin.y;
    if (w_out) *w_out = (double)b.size.width;
    if (h_out) *h_out = (double)b.size.height;
    return PLANCK_DARWIN_OK;
}

int32_t planck_darwin_input_main_display_pixel_mode(
    uint32_t *pixel_w_out, uint32_t *pixel_h_out,
    double *scale_out, double *refresh_hz_out,
    uint8_t *err_ptr, size_t err_len) {
    CGDirectDisplayID main_id = CGMainDisplayID();
    CGRect b = CGDisplayBounds(main_id);
    CGDisplayModeRef mode = CGDisplayCopyDisplayMode(main_id);
    uint32_t pw = 0;
    uint32_t ph = 0;
    double refresh = 0.0;
    if (mode != NULL) {
        pw = (uint32_t)CGDisplayModeGetPixelWidth(mode);
        ph = (uint32_t)CGDisplayModeGetPixelHeight(mode);
        refresh = CGDisplayModeGetRefreshRate(mode);
        CGDisplayModeRelease(mode);
    }
    if (pw == 0 || ph == 0) {
        pw = (uint32_t)CGDisplayPixelsWide(main_id);
        ph = (uint32_t)CGDisplayPixelsHigh(main_id);
    }
    if (pw == 0 || ph == 0) {
        set_err(err_ptr, err_len, "main display mode unavailable");
        return PLANCK_DARWIN_ERR_NOT_FOUND;
    }
    double scale = 1.0;
    if (b.size.width > 0.0) {
        scale = (double)pw / (double)b.size.width;
        if (scale < 1.0) scale = 1.0;
    }
    if (pixel_w_out) *pixel_w_out = pw;
    if (pixel_h_out) *pixel_h_out = ph;
    if (scale_out) *scale_out = scale;
    if (refresh_hz_out) *refresh_hz_out = refresh;
    return PLANCK_DARWIN_OK;
}

double planck_darwin_display_headroom(void) {
    @autoreleasepool {
        return NSScreen.screens.firstObject.maximumPotentialExtendedDynamicRangeColorComponentValue;
    }
}

int32_t planck_darwin_input_cursor_location(
    double *x_out, double *y_out, uint8_t *err_ptr, size_t err_len) {
    CGEventRef ev = CGEventCreate(NULL);
    if (!ev) {
        set_err(err_ptr, err_len, "CGEventCreate(NULL) failed");
        return PLANCK_DARWIN_ERR_BACKEND;
    }
    CGPoint pt = CGEventGetLocation(ev);
    CFRelease(ev);
    if (x_out) *x_out = (double)pt.x;
    if (y_out) *y_out = (double)pt.y;
    return PLANCK_DARWIN_OK;
}

void *planck_darwin_input_open(int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    if (!AXIsProcessTrusted()) {
        if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_NOT_TRUSTED;
        set_err(err_ptr, err_len, "input: grant Accessibility permission in System Settings > Privacy & Security > Accessibility");
        return NULL;
    }
    CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    if (!src) {
        if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
        set_err(err_ptr, err_len, "CGEventSourceCreate failed");
        return NULL;
    }
    planck_cg_input_ctx_t *ctx = (planck_cg_input_ctx_t *)calloc(1, sizeof(planck_cg_input_ctx_t));
    if (!ctx) {
        CFRelease(src);
        if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_NOMEM;
        return NULL;
    }
    ctx->source = src;
    return ctx;
}

int32_t planck_darwin_input_post_key(
    void *raw_ctx, uint16_t mac_keycode, uint32_t down, uint64_t cg_flags,
    uint32_t is_repeat, int64_t marker, uint8_t *err_ptr, size_t err_len) {
    planck_cg_input_ctx_t *ctx = (planck_cg_input_ctx_t *)raw_ctx;
    if (!ctx || !ctx->source) {
        set_err(err_ptr, err_len, "input context closed");
        return PLANCK_DARWIN_ERR_CLOSED;
    }
    CGEventRef ev = CGEventCreateKeyboardEvent(ctx->source, (CGKeyCode)mac_keycode, down != 0);
    if (!ev) {
        set_err(err_ptr, err_len, "CGEventCreateKeyboardEvent failed");
        return PLANCK_DARWIN_ERR_BACKEND;
    }
    CGEventSetFlags(ev, (CGEventFlags)cg_flags);
    if (is_repeat) {
        CGEventSetIntegerValueField(ev, kCGKeyboardEventAutorepeat, 1);
    }
    CGEventSetIntegerValueField(ev, kCGEventSourceUserData, marker);
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    return PLANCK_DARWIN_OK;
}

int32_t planck_darwin_input_post_mouse(
    void *raw_ctx, uint32_t cg_event_type, double x, double y, uint32_t button,
    int64_t click_state, int64_t dx, int64_t dy, int64_t marker,
    uint8_t *err_ptr, size_t err_len) {
    planck_cg_input_ctx_t *ctx = (planck_cg_input_ctx_t *)raw_ctx;
    if (!ctx || !ctx->source) {
        set_err(err_ptr, err_len, "input context closed");
        return PLANCK_DARWIN_ERR_CLOSED;
    }
    CGPoint pt = CGPointMake((CGFloat)x, (CGFloat)y);
    CGEventRef ev = CGEventCreateMouseEvent(
        ctx->source, (CGEventType)cg_event_type, pt, (CGMouseButton)button);
    if (!ev) {
        set_err(err_ptr, err_len, "CGEventCreateMouseEvent failed");
        return PLANCK_DARWIN_ERR_BACKEND;
    }
    if (cg_event_type == kCGEventLeftMouseDown || cg_event_type == kCGEventLeftMouseUp ||
        cg_event_type == kCGEventRightMouseDown || cg_event_type == kCGEventRightMouseUp ||
        cg_event_type == kCGEventOtherMouseDown || cg_event_type == kCGEventOtherMouseUp) {
        CGEventSetIntegerValueField(ev, kCGMouseEventButtonNumber, (int64_t)button);
    }
    if (click_state > 0) {
        CGEventSetIntegerValueField(ev, kCGMouseEventClickState, click_state);
    }
    if (dx != 0 || dy != 0) {
        CGEventSetIntegerValueField(ev, kCGMouseEventDeltaX, dx);
        CGEventSetIntegerValueField(ev, kCGMouseEventDeltaY, dy);
    }
    CGEventSetIntegerValueField(ev, kCGEventSourceUserData, marker);
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    return PLANCK_DARWIN_OK;
}

int32_t planck_darwin_input_post_scroll(
    void *raw_ctx, int32_t wheel1_y, int32_t wheel2_x, int64_t marker,
    uint8_t *err_ptr, size_t err_len) {
    planck_cg_input_ctx_t *ctx = (planck_cg_input_ctx_t *)raw_ctx;
    if (!ctx || !ctx->source) {
        set_err(err_ptr, err_len, "input context closed");
        return PLANCK_DARWIN_ERR_CLOSED;
    }
    CGEventRef ev = CGEventCreateScrollWheelEvent(
        ctx->source, kCGScrollEventUnitLine, 2, wheel1_y, wheel2_x);
    if (!ev) {
        set_err(err_ptr, err_len, "CGEventCreateScrollWheelEvent failed");
        return PLANCK_DARWIN_ERR_BACKEND;
    }
    CGEventSetIntegerValueField(ev, kCGEventSourceUserData, marker);
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    return PLANCK_DARWIN_OK;
}

void planck_darwin_input_close(void *raw_ctx) {
    planck_cg_input_ctx_t *ctx = (planck_cg_input_ctx_t *)raw_ctx;
    if (!ctx) return;
    if (ctx->source) CFRelease(ctx->source);
    free(ctx);
}

#endif /* __APPLE__ */
