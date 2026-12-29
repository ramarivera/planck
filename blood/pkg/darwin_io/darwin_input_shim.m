/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* macOS Objective-C ARC input & gamepad shim: CoreGraphics CGEvent injection,
 * AXIsProcessTrusted, and IOHIDManager gamepad enumeration, polling, and rumble. */

#import "darwin_io_shim.h"

#ifdef __APPLE__

#import <ApplicationServices/ApplicationServices.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <IOKit/IOReturn.h>
#import <IOKit/hid/IOHIDManager.h>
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

static void sanitize_append(NSMutableString *dst, NSString *s) {
    if (!s) return;
    NSString *clean = [[s stringByReplacingOccurrencesOfString:@"\t" withString:@" "]
        stringByReplacingOccurrencesOfString:@"\n" withString:@" "];
    [dst appendString:clean];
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

/* ---------- IOHIDManager Gamepad Capture & Rumble ---------- */

typedef struct {
    IOHIDManagerRef mgr;
} planck_hid_ctx_t;

static int64_t hid_prop_int(IOHIDDeviceRef dev, CFStringRef key) {
    CFTypeRef v = IOHIDDeviceGetProperty(dev, key);
    if (!v || CFGetTypeID(v) != CFNumberGetTypeID()) return 0;
    int64_t out = 0;
    CFNumberGetValue((CFNumberRef)v, kCFNumberSInt64Type, &out);
    return out;
}

static NSString *hid_prop_str(IOHIDDeviceRef dev, CFStringRef key) {
    CFTypeRef v = IOHIDDeviceGetProperty(dev, key);
    if (!v || CFGetTypeID(v) != CFStringGetTypeID()) return @"";
    return (__bridge NSString *)v;
}

static IOHIDDeviceRef find_live_hid_device(IOHIDManagerRef mgr, uint64_t handle) {
    CFSetRef devs = IOHIDManagerCopyDevices(mgr);
    if (!devs) return NULL;
    CFIndex n = CFSetGetCount(devs);
    IOHIDDeviceRef found = NULL;
    if (n > 0) {
        const void **vals = (const void **)calloc((size_t)n, sizeof(void *));
        if (vals) {
            CFSetGetValues(devs, vals);
            for (CFIndex i = 0; i < n; i++) {
                if ((uint64_t)(uintptr_t)vals[i] == handle) {
                    found = (IOHIDDeviceRef)vals[i];
                    CFRetain(found);
                    break;
                }
            }
            free(vals);
        }
    }
    CFRelease(devs);
    return found;
}

void *planck_darwin_hid_open(int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        IOHIDManagerRef mgr = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
        if (!mgr) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
            set_err(err_ptr, err_len, "IOHIDManagerCreate failed");
            return NULL;
        }
        NSArray *match = @[
            @{
                @kIOHIDDeviceUsagePageKey: @(kHIDPage_GenericDesktop),
                @kIOHIDDeviceUsageKey: @(kHIDUsage_GD_GamePad),
            },
            @{
                @kIOHIDDeviceUsagePageKey: @(kHIDPage_GenericDesktop),
                @kIOHIDDeviceUsageKey: @(kHIDUsage_GD_Joystick),
            },
        ];
        IOHIDManagerSetDeviceMatchingMultiple(mgr, (__bridge CFArrayRef)match);
        IOReturn st = IOHIDManagerOpen(mgr, kIOHIDOptionsTypeNone);
        if (st != kIOReturnSuccess) {
            CFRelease(mgr);
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
            set_err(err_ptr, err_len, "IOHIDManagerOpen failed");
            return NULL;
        }
        planck_hid_ctx_t *ctx = (planck_hid_ctx_t *)calloc(1, sizeof(planck_hid_ctx_t));
        if (!ctx) {
            IOHIDManagerClose(mgr, kIOHIDOptionsTypeNone);
            CFRelease(mgr);
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_NOMEM;
            return NULL;
        }
        ctx->mgr = mgr;
        return ctx;
    }
}

int32_t planck_darwin_hid_list_devices(
    void *raw_ctx, uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        planck_hid_ctx_t *ctx = (planck_hid_ctx_t *)raw_ctx;
        if (!ctx || !ctx->mgr) {
            set_err(err_ptr, err_len, "hid manager closed");
            return PLANCK_DARWIN_ERR_CLOSED;
        }
        CFSetRef devs = IOHIDManagerCopyDevices(ctx->mgr);
        NSMutableString *lines = [NSMutableString string];
        if (devs) {
            CFIndex n = CFSetGetCount(devs);
            if (n > 0) {
                const void **vals = (const void **)calloc((size_t)n, sizeof(void *));
                if (vals) {
                    CFSetGetValues(devs, vals);
                    for (CFIndex i = 0; i < n; i++) {
                        IOHIDDeviceRef dev = (IOHIDDeviceRef)vals[i];
                        uint64_t handle = (uint64_t)(uintptr_t)dev;
                        int64_t vid = hid_prop_int(dev, CFSTR(kIOHIDVendorIDKey));
                        int64_t pid = hid_prop_int(dev, CFSTR(kIOHIDProductIDKey));
                        int64_t ver = hid_prop_int(dev, CFSTR(kIOHIDVersionNumberKey));
                        NSString *transport = hid_prop_str(dev, CFSTR(kIOHIDTransportKey));
                        NSString *product = hid_prop_str(dev, CFSTR(kIOHIDProductKey));
                        [lines appendFormat:@"%llu\t%lld\t%lld\t%lld\t",
                            (unsigned long long)handle, (long long)vid, (long long)pid, (long long)ver];
                        sanitize_append(lines, transport);
                        [lines appendString:@"\t"];
                        sanitize_append(lines, product);
                        [lines appendString:@"\n"];
                    }
                    free(vals);
                }
            }
            CFRelease(devs);
        }
        NSData *utf8 = [lines dataUsingEncoding:NSUTF8StringEncoding];
        size_t n = utf8 ? utf8.length : 0;
        if (needed_out) *needed_out = n;
        if (out_ptr && out_len > 0 && n > 0) {
            size_t copy_n = n < out_len ? n : out_len;
            memcpy(out_ptr, utf8.bytes, copy_n);
        }
        return PLANCK_DARWIN_OK;
    }
}

int32_t planck_darwin_hid_device_elements(
    void *raw_ctx, uint64_t dev_handle, planck_darwin_hid_elem_t *elems_ptr,
    size_t elems_len, size_t *count_out, uint8_t *err_ptr, size_t err_len) {
    planck_hid_ctx_t *ctx = (planck_hid_ctx_t *)raw_ctx;
    if (!ctx || !ctx->mgr) {
        set_err(err_ptr, err_len, "hid manager closed");
        return PLANCK_DARWIN_ERR_CLOSED;
    }
    IOHIDDeviceRef dev = find_live_hid_device(ctx->mgr, dev_handle);
    if (!dev) {
        set_err(err_ptr, err_len, "hid device not connected");
        return PLANCK_DARWIN_ERR_NOT_CONN;
    }
    CFArrayRef arr = IOHIDDeviceCopyMatchingElements(dev, NULL, kIOHIDOptionsTypeNone);
    size_t out_n = 0;
    if (arr) {
        CFIndex n = CFArrayGetCount(arr);
        for (CFIndex i = 0; i < n; i++) {
            IOHIDElementRef el = (IOHIDElementRef)CFArrayGetValueAtIndex(arr, i);
            IOHIDElementType et = IOHIDElementGetType(el);
            if (et != kIOHIDElementTypeInput_Misc &&
                et != kIOHIDElementTypeInput_Button &&
                et != kIOHIDElementTypeInput_Axis) {
                continue;
            }
            if (elems_ptr && out_n < elems_len) {
                elems_ptr[out_n].page = (uint32_t)IOHIDElementGetUsagePage(el);
                elems_ptr[out_n].usage = (uint32_t)IOHIDElementGetUsage(el);
                elems_ptr[out_n].cookie = (uint32_t)IOHIDElementGetCookie(el);
                elems_ptr[out_n].logical_min = (int32_t)IOHIDElementGetLogicalMin(el);
                elems_ptr[out_n].logical_max = (int32_t)IOHIDElementGetLogicalMax(el);
                elems_ptr[out_n].pad0 = 0;
                elems_ptr[out_n].elem_handle = (uint64_t)IOHIDElementGetCookie(el);
            }
            out_n++;
        }
        CFRelease(arr);
    }
    CFRelease(dev);
    if (count_out) *count_out = out_n;
    return PLANCK_DARWIN_OK;
}

int32_t planck_darwin_hid_poll_values(
    void *raw_ctx, uint64_t dev_handle, const uint64_t *elem_handles_ptr,
    size_t elem_handles_len, int32_t *values_ptr, size_t values_len,
    uint8_t *err_ptr, size_t err_len) {
    planck_hid_ctx_t *ctx = (planck_hid_ctx_t *)raw_ctx;
    if (!ctx || !ctx->mgr) {
        set_err(err_ptr, err_len, "hid manager closed");
        return PLANCK_DARWIN_ERR_CLOSED;
    }
    if (values_len < elem_handles_len) {
        set_err(err_ptr, err_len, "values buffer too small");
        return PLANCK_DARWIN_ERR_INVALID;
    }
    IOHIDDeviceRef dev = find_live_hid_device(ctx->mgr, dev_handle);
    if (!dev) {
        set_err(err_ptr, err_len, "hid device not connected");
        return PLANCK_DARWIN_ERR_NOT_CONN;
    }
    CFArrayRef arr = IOHIDDeviceCopyMatchingElements(dev, NULL, kIOHIDOptionsTypeNone);
    for (size_t i = 0; i < elem_handles_len; i++) {
        values_ptr[i] = 0;
    }
    if (arr) {
        CFIndex n = CFArrayGetCount(arr);
        for (CFIndex i = 0; i < n; i++) {
            IOHIDElementRef el = (IOHIDElementRef)CFArrayGetValueAtIndex(arr, i);
            uint64_t cookie = (uint64_t)IOHIDElementGetCookie(el);
            for (size_t j = 0; j < elem_handles_len; j++) {
                if (elem_handles_ptr[j] == cookie) {
                    IOHIDValueRef val = NULL;
                    if (IOHIDDeviceGetValue(dev, el, &val) == kIOReturnSuccess && val) {
                        values_ptr[j] = (int32_t)IOHIDValueGetIntegerValue(val);
                    }
                    break;
                }
            }
        }
        CFRelease(arr);
    }
    CFRelease(dev);
    return PLANCK_DARWIN_OK;
}

int32_t planck_darwin_hid_set_report(
    void *raw_ctx, uint64_t dev_handle, uint8_t report_id,
    const uint8_t *report_ptr, size_t report_len,
    uint8_t *err_ptr, size_t err_len) {
    planck_hid_ctx_t *ctx = (planck_hid_ctx_t *)raw_ctx;
    if (!ctx || !ctx->mgr) {
        set_err(err_ptr, err_len, "hid manager closed");
        return PLANCK_DARWIN_ERR_CLOSED;
    }
    if (!report_ptr || report_len == 0) {
        set_err(err_ptr, err_len, "empty HID report");
        return PLANCK_DARWIN_ERR_INVALID;
    }
    IOHIDDeviceRef dev = find_live_hid_device(ctx->mgr, dev_handle);
    if (!dev) {
        set_err(err_ptr, err_len, "hid device not connected");
        return PLANCK_DARWIN_ERR_NOT_CONN;
    }
    IOReturn st = IOHIDDeviceSetReport(
        dev, kIOHIDReportTypeOutput, (CFIndex)report_id, report_ptr, (CFIndex)report_len);
    CFRelease(dev);
    if (st == kIOReturnNotAttached || st == kIOReturnNoDevice) {
        set_err(err_ptr, err_len, "hid device disconnected");
        return PLANCK_DARWIN_ERR_NOT_CONN;
    }
    if (st != kIOReturnSuccess) {
        set_err(err_ptr, err_len, "IOHIDDeviceSetReport failed");
        return PLANCK_DARWIN_ERR_BACKEND;
    }
    return PLANCK_DARWIN_OK;
}

void planck_darwin_hid_close(void *raw_ctx) {
    planck_hid_ctx_t *ctx = (planck_hid_ctx_t *)raw_ctx;
    if (!ctx) return;
    if (ctx->mgr) {
        IOHIDManagerClose(ctx->mgr, kIOHIDOptionsTypeNone);
        CFRelease(ctx->mgr);
    }
    free(ctx);
}

#endif /* __APPLE__ */
