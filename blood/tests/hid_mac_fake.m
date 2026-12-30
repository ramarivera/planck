// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Stands in for IOKit's HID manager in blood/pkg/session/gamepad_mac_tests.blood,
// because macOS lets only entitled programs make a virtual controller. No real
// device is opened. The file $PLANCK_HID_FAKE names lists the attached devices:
//   [{"id":1,"Product":"Pad","VendorID":1356,...,"elements":[[type,page,usage,min,max,value or null],...]}]
// Output reports are appended to $PLANCK_HID_FAKE.reports as hex, "<id> <report>".
//   clang -dynamiclib -fobjc-arc -framework Foundation -framework IOKit hid_mac_fake.m -o fake.dylib
//   DYLD_INSERT_LIBRARIES=fake.dylib PLANCK_HID_FAKE=devices.json blood test --release blood/pkg/session
#import <Foundation/Foundation.h>
#import <IOKit/hid/IOHIDManager.h>

@interface FakeDevice : NSObject
@property NSDictionary *info;
@property BOOL gone;
@end
@implementation FakeDevice
@end
@interface FakeElement : NSObject
@property NSUInteger index;
@property NSArray *f;
@end
@implementation FakeElement
@end
@interface FakeManager : NSObject
@property dispatch_queue_t queue;
@property(copy) dispatch_block_t cancelled;
@end
@implementation FakeManager
@end

static NSMutableDictionary<NSNumber *, FakeDevice *> *devices;

static void reload(void) {
    NSString *path = NSProcessInfo.processInfo.environment[@"PLANCK_HID_FAKE"];
    NSData *data = path ? [NSData dataWithContentsOfFile:path] : nil;
    NSArray *list = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:NULL] : @[];
    if (!devices) devices = [NSMutableDictionary new];
    for (FakeDevice *d in devices.allValues) d.gone = YES;
    for (NSDictionary *info in list) {
        FakeDevice *d = devices[info[@"id"]] ?: [FakeDevice new];
        d.info = info;
        d.gone = NO;
        devices[info[@"id"]] = d;
    }
    for (NSNumber *id in devices.allKeys) if (devices[id].gone) [devices removeObjectForKey:id];
}

static IOHIDManagerRef Create(CFAllocatorRef a, IOOptionBits o) { return (IOHIDManagerRef)CFBridgingRetain([FakeManager new]); }
static void Match(IOHIDManagerRef m, CFArrayRef a) {}
static void SetQueue(IOHIDManagerRef m, dispatch_queue_t q) { ((__bridge FakeManager *)m).queue = q; }
static void SetCancel(IOHIDManagerRef m, dispatch_block_t b) { ((__bridge FakeManager *)m).cancelled = b; }
static IOReturn Open(IOHIDManagerRef m, IOOptionBits o) { return kIOReturnSuccess; }
static void Activate(IOHIDManagerRef m) {}
static void Cancel(IOHIDManagerRef m) { FakeManager *f = (__bridge FakeManager *)m; dispatch_async(f.queue, f.cancelled); }
static IOReturn Close(IOHIDManagerRef m, IOOptionBits o) { return kIOReturnSuccess; }
static CFSetRef CopyDevices(IOHIDManagerRef m) {
    reload();
    return devices.count ? CFBridgingRetain([NSSet setWithArray:devices.allValues]) : NULL;
}
static CFTypeRef GetProperty(IOHIDDeviceRef d, CFStringRef k) {
    return (__bridge CFTypeRef)((__bridge FakeDevice *)d).info[(__bridge NSString *)k];
}
static CFArrayRef CopyElements(IOHIDDeviceRef d, CFDictionaryRef q, IOOptionBits o) {
    NSMutableArray *out = [NSMutableArray new];
    for (NSArray *f in ((__bridge FakeDevice *)d).info[@"elements"]) {
        FakeElement *e = [FakeElement new];
        e.index = out.count;
        e.f = f;
        [out addObject:e];
    }
    return CFBridgingRetain(out);
}
static IOReturn GetValue(IOHIDDeviceRef d, IOHIDElementRef e, IOHIDValueRef *v) {
    static NSNumber *last;
    reload();
    FakeDevice *dev = (__bridge FakeDevice *)d;
    if (dev.gone) return kIOReturnNoDevice;
    id value = dev.info[@"elements"][((__bridge FakeElement *)e).index][5];
    if (value == NSNull.null) return kIOReturnError;
    last = value;
    *v = (__bridge IOHIDValueRef)last;
    return kIOReturnSuccess;
}
static CFIndex ValueInt(IOHIDValueRef v) { return ((__bridge NSNumber *)v).longValue; }
static IOReturn SetReport(IOHIDDeviceRef d, IOHIDReportType t, CFIndex id, const uint8_t *b, CFIndex n) {
    reload();
    FakeDevice *dev = (__bridge FakeDevice *)d;
    if (dev.gone) return kIOReturnNoDevice;
    if (t != kIOHIDReportTypeOutput || b[0] != id) return kIOReturnBadArgument;
    NSString *path = [NSProcessInfo.processInfo.environment[@"PLANCK_HID_FAKE"] stringByAppendingString:@".reports"];
    FILE *f = fopen(path.fileSystemRepresentation, "a");
    if (!f) return kIOReturnError;
    fprintf(f, "%d ", [dev.info[@"id"] intValue]);
    for (CFIndex i = 0; i < n; i++) fprintf(f, "%02x", b[i]);
    fputc('\n', f);
    fclose(f);
    return kIOReturnSuccess;
}
static NSArray *fields(IOHIDElementRef e) { return ((__bridge FakeElement *)e).f; }
static IOHIDElementType Type(IOHIDElementRef e) { return [fields(e)[0] intValue]; }
static uint32_t Page(IOHIDElementRef e) { return [fields(e)[1] unsignedIntValue]; }
static uint32_t Usage(IOHIDElementRef e) { return [fields(e)[2] unsignedIntValue]; }
static CFIndex Min(IOHIDElementRef e) { return [fields(e)[3] longValue]; }
static CFIndex Max(IOHIDElementRef e) { return [fields(e)[4] longValue]; }
static IOHIDElementCookie Cookie(IOHIDElementRef e) { return (IOHIDElementCookie)((__bridge FakeElement *)e).index + 1; }

#define REPLACE(mine, real) \
    __attribute__((used, section("__DATA,__interpose"))) static struct { const void *a, *b; } swap_##real = {(const void *)mine, (const void *)real}
REPLACE(Create, IOHIDManagerCreate);
REPLACE(Match, IOHIDManagerSetDeviceMatchingMultiple);
REPLACE(SetQueue, IOHIDManagerSetDispatchQueue);
REPLACE(SetCancel, IOHIDManagerSetCancelHandler);
REPLACE(Open, IOHIDManagerOpen);
REPLACE(Activate, IOHIDManagerActivate);
REPLACE(Cancel, IOHIDManagerCancel);
REPLACE(Close, IOHIDManagerClose);
REPLACE(CopyDevices, IOHIDManagerCopyDevices);
REPLACE(GetProperty, IOHIDDeviceGetProperty);
REPLACE(CopyElements, IOHIDDeviceCopyMatchingElements);
REPLACE(GetValue, IOHIDDeviceGetValue);
REPLACE(SetReport, IOHIDDeviceSetReport);
REPLACE(ValueInt, IOHIDValueGetIntegerValue);
REPLACE(Type, IOHIDElementGetType);
REPLACE(Page, IOHIDElementGetUsagePage);
REPLACE(Usage, IOHIDElementGetUsage);
REPLACE(Min, IOHIDElementGetLogicalMin);
REPLACE(Max, IOHIDElementGetLogicalMax);
REPLACE(Cookie, IOHIDElementGetCookie);
