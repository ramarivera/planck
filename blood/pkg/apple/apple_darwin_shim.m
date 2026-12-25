// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Native macOS ARC shim for `planck.apple`.
// Provides Mach monotonic clock, Darwin QoS (`pthread_set_qos_class_self_np`),
// GCD main-queue sync helper, borderless accessory AppKit animator window,
// CoreFoundation dictionary/ref helpers, and IOSurface metadata queries.

#import <AppKit/AppKit.h>
#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <dispatch/dispatch.h>
#import <mach/mach_time.h>
#import <pthread.h>
#import <pthread/qos.h>
#import <stdatomic.h>
#import <stdbool.h>
#import <stddef.h>
#import <stdint.h>

#if !__has_feature(objc_arc)
#error "apple_darwin_shim.m must be compiled with -fobjc-arc"
#endif

enum {
    PLANCK_APPLE_OK = 0,
    PLANCK_APPLE_ERR_INVALID_ARG = -1,
    PLANCK_APPLE_ERR_NOT_MAIN_THREAD = -2,
    PLANCK_APPLE_ERR_OS = -3,
    PLANCK_APPLE_ERR_CF = -4,
};

static mach_timebase_info_data_t g_timebase = {0, 0};
static dispatch_once_t g_timebase_once;

static void ensure_timebase(void) {
    dispatch_once(&g_timebase_once, ^{
        mach_timebase_info(&g_timebase);
        if (g_timebase.denom == 0) {
            g_timebase.numer = 1;
            g_timebase.denom = 1;
        }
    });
}

int32_t planck_apple_is_darwin(void) {
    return 1;
}

int32_t planck_apple_is_main_thread(void) {
    return pthread_main_np() != 0 ? 1 : 0;
}

int32_t planck_apple_mach_timebase(uint32_t *numer_out, uint32_t *denom_out) {
    if (!numer_out || !denom_out) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    ensure_timebase();
    *numer_out = g_timebase.numer;
    *denom_out = g_timebase.denom;
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_mach_absolute_time(uint64_t *ticks_out) {
    if (!ticks_out) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    *ticks_out = mach_absolute_time();
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_mach_now_ns(int64_t *ns_out) {
    if (!ns_out) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    ensure_timebase();
    uint64_t ticks = mach_absolute_time();
    uint64_t n = (uint64_t)g_timebase.numer;
    uint64_t d = (uint64_t)g_timebase.denom;
    if (n == d) {
        *ns_out = (int64_t)ticks;
    } else {
        uint64_t q = ticks / d;
        uint64_t r = ticks % d;
        *ns_out = (int64_t)(q * n + (r * n) / d);
    }
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_set_thread_qos(uint32_t qos_class, int32_t rel_priority, int32_t *err_code_out) {
    if (err_code_out) {
        *err_code_out = 0;
    }
    int rc = pthread_set_qos_class_self_np((qos_class_t)qos_class, (int)rel_priority);
    if (rc != 0) {
        if (err_code_out) {
            *err_code_out = (int32_t)rc;
        }
        return PLANCK_APPLE_ERR_OS;
    }
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_current_thread_qos(uint32_t *qos_class_out) {
    if (!qos_class_out) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    *qos_class_out = (uint32_t)qos_class_self();
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_dispatch_main_sync_noop(void) {
    if (pthread_main_np() != 0) {
        return PLANCK_APPLE_OK;
    }
    dispatch_sync(dispatch_get_main_queue(), ^{
        // Synchronizes with the Darwin main dispatch queue.
    });
    return PLANCK_APPLE_OK;
}

@interface PlanckAppleAnimatorState : NSObject
@property(nonatomic, strong) NSWindow *window;
@property(nonatomic, strong) NSTimer *timer;
@property(nonatomic, assign) uint64_t tick;
@property(nonatomic, assign) BOOL stopped;
@end

@implementation PlanckAppleAnimatorState
@end

static void animator_stop_on_main(PlanckAppleAnimatorState *state) {
    if (state.stopped) {
        return;
    }
    state.stopped = YES;
    if (state.timer != nil) {
        [state.timer invalidate];
        state.timer = nil;
    }
    if (state.window != nil) {
        [state.window orderOut:nil];
        state.window = nil;
    }
    NSApplication *app = [NSApplication sharedApplication];
    [app stop:nil];
    // stop: takes effect after the next event; post one so [app run] returns.
    NSEvent *ev = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                     location:NSZeroPoint
                                modifierFlags:0
                                    timestamp:0.0
                                 windowNumber:0
                                      context:nil
                                      subtype:0
                                        data1:0
                                        data2:0];
    if (ev != nil) {
        [app postEvent:ev atStart:YES];
    }
}

int32_t planck_apple_animator_start(
    double x,
    double y,
    double size,
    double hz,
    uint64_t *handle_out
) {
    if (!handle_out || size <= 0.0 || hz <= 0.0) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    *handle_out = 0;
    if (pthread_main_np() == 0) {
        return PLANCK_APPLE_ERR_NOT_MAIN_THREAD;
    }
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        NSRect rect = NSMakeRect((CGFloat)x, (CGFloat)y, (CGFloat)size, (CGFloat)size);
        NSWindow *win = [[NSWindow alloc] initWithContentRect:rect
                                                    styleMask:NSWindowStyleMaskBorderless
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        [win setLevel:(NSWindowLevel)25];
        [win setIgnoresMouseEvents:YES];
        [win setOpaque:YES];
        [win orderFrontRegardless];

        PlanckAppleAnimatorState *state = [[PlanckAppleAnimatorState alloc] init];
        state.window = win;
        state.tick = 0;
        state.stopped = NO;

        __weak PlanckAppleAnimatorState *weakState = state;
        NSTimeInterval interval = 1.0 / hz;
        state.timer = [NSTimer scheduledTimerWithTimeInterval:interval
                                                      repeats:YES
                                                        block:^(NSTimer * _Nonnull t) {
            (void)t;
            PlanckAppleAnimatorState *strongState = weakState;
            if (strongState == nil || strongState.stopped || strongState.window == nil) {
                return;
            }
            strongState.tick += 1;
            uint64_t i = strongState.tick;
            CGFloat r = (CGFloat)((i * 37ULL) % 256ULL) / 255.0;
            CGFloat g = (CGFloat)((i * 91ULL) % 256ULL) / 255.0;
            CGFloat b = (CGFloat)((i * 13ULL) % 256ULL) / 255.0;
            NSColor *c = [NSColor colorWithSRGBRed:r green:g blue:b alpha:1.0];
            [strongState.window setBackgroundColor:c];
        }];

        void *retained = (__bridge_retained void *)state;
        *handle_out = (uint64_t)(uintptr_t)retained;
    }
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_animator_run_loop(uint64_t handle) {
    if (handle == 0) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    if (pthread_main_np() == 0) {
        return PLANCK_APPLE_ERR_NOT_MAIN_THREAD;
    }
    @autoreleasepool {
        [[NSApplication sharedApplication] run];
    }
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_animator_stop(uint64_t handle) {
    if (handle == 0) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    PlanckAppleAnimatorState *state = (__bridge PlanckAppleAnimatorState *)(void *)(uintptr_t)handle;
    if (pthread_main_np() != 0) {
        @autoreleasepool {
            animator_stop_on_main(state);
        }
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            @autoreleasepool {
                animator_stop_on_main(state);
            }
        });
    }
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_animator_destroy(uint64_t handle) {
    if (handle == 0) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    PlanckAppleAnimatorState *state = (__bridge_transfer PlanckAppleAnimatorState *)(void *)(uintptr_t)handle;
    if (pthread_main_np() != 0) {
        @autoreleasepool {
            animator_stop_on_main(state);
        }
    } else {
        dispatch_sync(dispatch_get_main_queue(), ^{
            @autoreleasepool {
                animator_stop_on_main(state);
            }
        });
    }
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_cf_retain(uint64_t cf_ref, uint64_t *retained_out) {
    if (cf_ref == 0 || !retained_out) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    CFTypeRef ref = (CFTypeRef)(uintptr_t)cf_ref;
    CFTypeRef out = CFRetain(ref);
    *retained_out = (uint64_t)(uintptr_t)out;
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_cf_release(uint64_t cf_ref) {
    if (cf_ref == 0) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    CFRelease((CFTypeRef)(uintptr_t)cf_ref);
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_cf_retain_count(uint64_t cf_ref, int64_t *count_out) {
    if (cf_ref == 0 || !count_out) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    *count_out = (int64_t)CFGetRetainCount((CFTypeRef)(uintptr_t)cf_ref);
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_cf_dict_create(uint64_t *dict_out) {
    if (!dict_out) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    CFMutableDictionaryRef dict = CFDictionaryCreateMutable(
        kCFAllocatorDefault,
        0,
        &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks
    );
    if (!dict) {
        return PLANCK_APPLE_ERR_CF;
    }
    *dict_out = (uint64_t)(uintptr_t)dict;
    return PLANCK_APPLE_OK;
}

static CFStringRef make_cf_string(const uint8_t *bytes, size_t len) {
    if (len > 0 && !bytes) {
        return NULL;
    }
    return CFStringCreateWithBytes(
        kCFAllocatorDefault,
        bytes ? bytes : (const UInt8 *)"",
        (CFIndex)len,
        kCFStringEncodingUTF8,
        false
    );
}

int32_t planck_apple_cf_dict_set_int64(uint64_t dict_raw, const uint8_t *key, size_t key_len, int64_t value) {
    if (dict_raw == 0 || (key_len > 0 && !key)) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    CFMutableDictionaryRef dict = (CFMutableDictionaryRef)(uintptr_t)dict_raw;
    CFStringRef k = make_cf_string(key, key_len);
    if (!k) {
        return PLANCK_APPLE_ERR_CF;
    }
    CFNumberRef n = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &value);
    if (!n) {
        CFRelease(k);
        return PLANCK_APPLE_ERR_CF;
    }
    CFDictionarySetValue(dict, k, n);
    CFRelease(n);
    CFRelease(k);
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_cf_dict_get_int64(
    uint64_t dict_raw,
    const uint8_t *key,
    size_t key_len,
    int32_t *found_out,
    int64_t *value_out
) {
    if (dict_raw == 0 || !found_out || !value_out || (key_len > 0 && !key)) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    *found_out = 0;
    *value_out = 0;
    CFDictionaryRef dict = (CFDictionaryRef)(uintptr_t)dict_raw;
    CFStringRef k = make_cf_string(key, key_len);
    if (!k) {
        return PLANCK_APPLE_ERR_CF;
    }
    const void *v = CFDictionaryGetValue(dict, k);
    CFRelease(k);
    if (!v || CFGetTypeID(v) != CFNumberGetTypeID()) {
        return PLANCK_APPLE_OK;
    }
    int64_t out = 0;
    if (CFNumberGetValue((CFNumberRef)v, kCFNumberSInt64Type, &out)) {
        *found_out = 1;
        *value_out = out;
    }
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_cf_dict_set_bool(uint64_t dict_raw, const uint8_t *key, size_t key_len, int32_t value) {
    if (dict_raw == 0 || (key_len > 0 && !key)) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    CFMutableDictionaryRef dict = (CFMutableDictionaryRef)(uintptr_t)dict_raw;
    CFStringRef k = make_cf_string(key, key_len);
    if (!k) {
        return PLANCK_APPLE_ERR_CF;
    }
    CFDictionarySetValue(dict, k, value != 0 ? kCFBooleanTrue : kCFBooleanFalse);
    CFRelease(k);
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_cf_dict_set_string(
    uint64_t dict_raw,
    const uint8_t *key,
    size_t key_len,
    const uint8_t *val,
    size_t val_len
) {
    if (dict_raw == 0 || (key_len > 0 && !key) || (val_len > 0 && !val)) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    CFMutableDictionaryRef dict = (CFMutableDictionaryRef)(uintptr_t)dict_raw;
    CFStringRef k = make_cf_string(key, key_len);
    if (!k) {
        return PLANCK_APPLE_ERR_CF;
    }
    CFStringRef v = make_cf_string(val, val_len);
    if (!v) {
        CFRelease(k);
        return PLANCK_APPLE_ERR_CF;
    }
    CFDictionarySetValue(dict, k, v);
    CFRelease(v);
    CFRelease(k);
    return PLANCK_APPLE_OK;
}

int32_t planck_apple_iosurface_info(
    uint64_t surface_raw,
    uint32_t *id_out,
    uint32_t *width_out,
    uint32_t *height_out,
    uint32_t *pixel_format_out
) {
    if (surface_raw == 0 || !id_out || !width_out || !height_out || !pixel_format_out) {
        return PLANCK_APPLE_ERR_INVALID_ARG;
    }
    IOSurfaceRef surf = (IOSurfaceRef)(uintptr_t)surface_raw;
    *id_out = (uint32_t)IOSurfaceGetID(surf);
    *width_out = (uint32_t)IOSurfaceGetWidth(surf);
    *height_out = (uint32_t)IOSurfaceGetHeight(surf);
    *pixel_format_out = (uint32_t)IOSurfaceGetPixelFormat(surf);
    return PLANCK_APPLE_OK;
}
