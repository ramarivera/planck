/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* macOS Objective-C ARC game controller shim: IOHIDManager enumeration, polling
 * and output reports. Every IOKit call runs on one serial queue the manager is
 * scheduled on, so it sees controllers come and go. */

#import "darwin_io_shim.h"

#ifdef __APPLE__

#import <Foundation/Foundation.h>
#import <IOKit/IOReturn.h>
#import <IOKit/hid/IOHIDManager.h>

static void hid_err(uint8_t *err_ptr, size_t err_len, const char *msg) {
    if (err_ptr && err_len) strlcpy((char *)err_ptr, msg, err_len);
}

/* An attached controller. It keeps its ID and elements until it leaves. */
@interface PlanckHidPad : NSObject {
@public
    uint64_t handle;
    IOHIDDeviceRef dev;
    NSArray *elements;
}
@end
@implementation PlanckHidPad
- (void)dealloc { CFRelease(dev); }
@end

@interface PlanckHid : NSObject {
@public
    dispatch_queue_t queue;
    dispatch_semaphore_t cancelled;
    IOHIDManagerRef mgr;
    NSMutableArray<PlanckHidPad *> *pads;
    uint64_t last;
}
@end
@implementation PlanckHid
- (PlanckHidPad *)pad:(uint64_t)handle {
    for (PlanckHidPad *p in pads) if (p->handle == handle) return p;
    return nil;
}
@end

static int64_t hid_prop_int(IOHIDDeviceRef dev, CFStringRef key, int64_t missing) {
    id v = (__bridge id)IOHIDDeviceGetProperty(dev, key);
    return [v isKindOfClass:NSNumber.class] ? [v longLongValue] : missing;
}

static NSString *hid_prop_str(IOHIDDeviceRef dev, CFStringRef key) {
    id v = (__bridge id)IOHIDDeviceGetProperty(dev, key);
    if (![v isKindOfClass:NSString.class]) return @"";
    return [[v componentsSeparatedByCharactersInSet:NSCharacterSet.controlCharacterSet] componentsJoinedByString:@" "];
}

/* Drops the controllers that left and appends the new ones. */
static void hid_refresh(PlanckHid *h) {
    NSSet *devs = CFBridgingRelease(IOHIDManagerCopyDevices(h->mgr));
    for (NSUInteger i = h->pads.count; i-- > 0;) {
        if (![devs containsObject:(__bridge id)h->pads[i]->dev]) [h->pads removeObjectAtIndex:i];
    }
    for (id d in devs) {
        IOHIDDeviceRef dev = (__bridge IOHIDDeviceRef)d;
        BOOL known = NO;
        for (PlanckHidPad *p in h->pads) known |= CFEqual(p->dev, dev);
        if (known) continue;
        PlanckHidPad *p = [PlanckHidPad new];
        p->handle = ++h->last;
        p->dev = (IOHIDDeviceRef)CFRetain(dev);
        p->elements = CFBridgingRelease(IOHIDDeviceCopyMatchingElements(dev, NULL, kIOHIDOptionsTypeNone)) ?: @[];
        [h->pads addObject:p];
    }
}

void *planck_darwin_hid_open(int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        PlanckHid *h = [PlanckHid new];
        h->mgr = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
        if (!h->mgr) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
            hid_err(err_ptr, err_len, "IOHIDManagerCreate failed");
            return NULL;
        }
        h->queue = dispatch_queue_create("gg.planck.gamepads", DISPATCH_QUEUE_SERIAL);
        h->cancelled = dispatch_semaphore_create(0);
        h->pads = [NSMutableArray new];
        NSArray *match = @[
            @{@kIOHIDDeviceUsagePageKey: @(kHIDPage_GenericDesktop), @kIOHIDDeviceUsageKey: @(kHIDUsage_GD_GamePad)},
            @{@kIOHIDDeviceUsagePageKey: @(kHIDPage_GenericDesktop), @kIOHIDDeviceUsageKey: @(kHIDUsage_GD_Joystick)},
        ];
        IOHIDManagerSetDeviceMatchingMultiple(h->mgr, (__bridge CFArrayRef)match);
        IOHIDManagerSetDispatchQueue(h->mgr, h->queue);
        dispatch_semaphore_t cancelled = h->cancelled;
        IOHIDManagerSetCancelHandler(h->mgr, ^{ dispatch_semaphore_signal(cancelled); });
        /* A device that will not open, such as one another process seized, only
         * fails its own reads. */
        (void)IOHIDManagerOpen(h->mgr, kIOHIDOptionsTypeNone);
        IOHIDManagerActivate(h->mgr);
        return (void *)CFBridgingRetain(h);
    }
}

int32_t planck_darwin_hid_list_devices(
    void *ctx, uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        PlanckHid *h = (__bridge PlanckHid *)ctx;
        NSMutableString *lines = [NSMutableString string];
        dispatch_sync(h->queue, ^{
            hid_refresh(h);
            for (PlanckHidPad *p in h->pads) {
                [lines appendFormat:@"%llu\t%lld\t%lld\t%lld\t%@\t%@\t%lld\n", p->handle,
                    hid_prop_int(p->dev, CFSTR(kIOHIDVendorIDKey), 0), hid_prop_int(p->dev, CFSTR(kIOHIDProductIDKey), 0),
                    hid_prop_int(p->dev, CFSTR(kIOHIDVersionNumberKey), 0), hid_prop_str(p->dev, CFSTR(kIOHIDTransportKey)),
                    hid_prop_str(p->dev, CFSTR(kIOHIDProductKey)), hid_prop_int(p->dev, CFSTR("BatteryPercent"), -1)];
            }
        });
        NSData *utf8 = [lines dataUsingEncoding:NSUTF8StringEncoding];
        *needed_out = utf8.length;
        memcpy(out_ptr, utf8.bytes, MIN(utf8.length, out_len));
        return PLANCK_DARWIN_OK;
    }
}

int32_t planck_darwin_hid_device_elements(
    void *ctx, uint64_t dev_handle, planck_darwin_hid_elem_t *elems_ptr,
    size_t elems_len, size_t *count_out, uint8_t *err_ptr, size_t err_len) {
    PlanckHid *h = (__bridge PlanckHid *)ctx;
    __block int32_t rc = PLANCK_DARWIN_OK;
    __block size_t n = 0;
    dispatch_sync(h->queue, ^{
        PlanckHidPad *p = [h pad:dev_handle];
        if (!p) { rc = PLANCK_DARWIN_ERR_NOT_CONN; return; }
        for (NSUInteger i = 0; i < p->elements.count; i++) {
            IOHIDElementRef el = (__bridge IOHIDElementRef)p->elements[i];
            IOHIDElementType t = IOHIDElementGetType(el);
            if (t != kIOHIDElementTypeInput_Misc && t != kIOHIDElementTypeInput_Button && t != kIOHIDElementTypeInput_Axis) continue;
            if (n < elems_len) {
                elems_ptr[n] = (planck_darwin_hid_elem_t){
                    .page = IOHIDElementGetUsagePage(el), .usage = IOHIDElementGetUsage(el),
                    .cookie = (uint32_t)IOHIDElementGetCookie(el),
                    .logical_min = (int32_t)IOHIDElementGetLogicalMin(el),
                    .logical_max = (int32_t)IOHIDElementGetLogicalMax(el), .elem_handle = i,
                };
            }
            n++;
        }
    });
    if (rc != PLANCK_DARWIN_OK) hid_err(err_ptr, err_len, "hid device not connected");
    *count_out = n;
    return rc;
}

int32_t planck_darwin_hid_poll_values(
    void *ctx, uint64_t dev_handle, const uint64_t *elem_handles_ptr,
    size_t elem_handles_len, int32_t *values_ptr, size_t values_len,
    uint8_t *err_ptr, size_t err_len) {
    PlanckHid *h = (__bridge PlanckHid *)ctx;
    if (values_len < elem_handles_len) {
        hid_err(err_ptr, err_len, "values buffer too small");
        return PLANCK_DARWIN_ERR_INVALID;
    }
    __block int32_t rc = PLANCK_DARWIN_OK;
    dispatch_sync(h->queue, ^{
        PlanckHidPad *p = [h pad:dev_handle];
        if (!p) { rc = PLANCK_DARWIN_ERR_NOT_CONN; return; }
        for (size_t i = 0; i < elem_handles_len; i++) {
            values_ptr[i] = PLANCK_DARWIN_HID_NO_VALUE;
            if (elem_handles_ptr[i] >= p->elements.count) continue;
            IOHIDValueRef v = NULL;
            IOReturn st = IOHIDDeviceGetValue(p->dev, (__bridge IOHIDElementRef)p->elements[elem_handles_ptr[i]], &v);
            if (st == kIOReturnNoDevice || st == kIOReturnNotAttached) { rc = PLANCK_DARWIN_ERR_NOT_CONN; return; }
            if (st == kIOReturnSuccess && v) values_ptr[i] = (int32_t)IOHIDValueGetIntegerValue(v);
        }
    });
    if (rc != PLANCK_DARWIN_OK) hid_err(err_ptr, err_len, "hid device not connected");
    return rc;
}

int32_t planck_darwin_hid_set_report(
    void *ctx, uint64_t dev_handle, uint8_t report_id,
    const uint8_t *report_ptr, size_t report_len,
    uint8_t *err_ptr, size_t err_len) {
    PlanckHid *h = (__bridge PlanckHid *)ctx;
    __block IOReturn st = kIOReturnNoDevice;
    dispatch_sync(h->queue, ^{
        PlanckHidPad *p = [h pad:dev_handle];
        if (p) st = IOHIDDeviceSetReport(p->dev, kIOHIDReportTypeOutput, report_id, report_ptr, (CFIndex)report_len);
    });
    if (st == kIOReturnSuccess) return PLANCK_DARWIN_OK;
    if (st == kIOReturnNotAttached || st == kIOReturnNoDevice) {
        hid_err(err_ptr, err_len, "hid device not connected");
        return PLANCK_DARWIN_ERR_NOT_CONN;
    }
    hid_err(err_ptr, err_len, "IOHIDDeviceSetReport failed");
    return PLANCK_DARWIN_ERR_BACKEND;
}

void planck_darwin_hid_close(void *ctx) {
    @autoreleasepool {
        PlanckHid *h = CFBridgingRelease(ctx);
        if (!h) return;
        dispatch_sync(h->queue, ^{ [h->pads removeAllObjects]; });
        IOHIDManagerCancel(h->mgr);
        dispatch_semaphore_wait(h->cancelled, DISPATCH_TIME_FOREVER);
        IOHIDManagerClose(h->mgr, kIOHIDOptionsTypeNone);
        CFRelease(h->mgr);
    }
}

#endif /* __APPLE__ */
