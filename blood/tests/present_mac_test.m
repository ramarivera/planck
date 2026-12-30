// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Standalone: clang -fobjc-arc -Wall -Wextra -Werror present_mac_test.m
//   -framework AppKit -framework Metal -framework QuartzCore -framework IOSurface -framework CoreGraphics
// The default tests keep the window hidden and supply their own drawables.
// Set PLANCK_LIVE_METAL_TEST=1 on a Mac with a display to also show a small
// window and check actual presentation from the stream thread.
#import "../pkg/darwin_io/darwin_metal_shim.m"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d failed: %s\n", __LINE__, #x); exit(1); \
} } while (0)

// Longer than between two pictures of a stream, which draws the window's new size by itself.
#define PAUSE usleep(30000)

@interface TestDrawable : NSObject <CAMetalDrawable>
@property(nonatomic, strong) id<MTLTexture> texture;
@property(nonatomic, strong) CAMetalLayer *layer;
@property(nonatomic) CFTimeInterval presentedTime;
@property(nonatomic) NSUInteger drawableID;
@property(nonatomic, copy) MTLDrawablePresentedHandler seen;
@end
@implementation TestDrawable
- (void)present {}
// No header names this one. Metal's queue waits for its answer before it submits.
- (void)addPresentScheduledHandler:(void (^)(id))block { block(self); }
- (void)presentAtTime:(CFTimeInterval)t { (void)t; }
- (void)presentAfterMinimumDuration:(CFTimeInterval)d { (void)d; }
- (void)addPresentedHandler:(MTLDrawablePresentedHandler)block { _seen = block; }
@end

@interface TestLayer : CAMetalLayer
@property(nonatomic, strong) NSMutableArray<TestDrawable *> *made;
// While set, the display holds every drawable and nextDrawable waits for this.
@property(strong) dispatch_semaphore_t stuck;
@end
@implementation TestLayer
- (id<CAMetalDrawable>)nextDrawable {
    if (self.stuck) dispatch_semaphore_wait(self.stuck, DISPATCH_TIME_FOREVER);
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:self.pixelFormat
        width:(NSUInteger)self.drawableSize.width height:(NSUInteger)self.drawableSize.height mipmapped:NO];
    d.usage = MTLTextureUsageRenderTarget;
    d.storageMode = MTLStorageModeShared;
    TestDrawable *t = [TestDrawable new];
    t.texture = [self.device newTextureWithDescriptor:d];
    t.layer = self;
    [_made addObject:t];
    return t;
}
@end

@interface TestScreen : NSScreen
@end
@implementation TestScreen
- (NSRect)frame { return NSMakeRect(0, 0, 800, 500); }
- (CGFloat)backingScaleFactor { return 2; }
- (NSTimeInterval)minimumRefreshInterval { return 1.0 / 120; }
@end

@interface TestWindow : NSWindow
@property(nonatomic) BOOL away;
@property(nonatomic, strong) NSScreen *other;
@end
@implementation TestWindow
- (NSScreen *)screen { return _away ? nil : _other ?: NSScreen.mainScreen; }
- (CGFloat)backingScaleFactor { return 1; }
@end

static IOSurfaceRef nv12(size_t w, size_t h, uint8_t y, uint8_t cb, uint8_t cr) {
    IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef)@{
        (id)kIOSurfaceWidth: @(w), (id)kIOSurfaceHeight: @(h), (id)kIOSurfacePixelFormat: @((uint32_t)'420v'),
        (id)kIOSurfacePlaneInfo: @[
            @{(id)kIOSurfacePlaneWidth: @(w), (id)kIOSurfacePlaneHeight: @(h), (id)kIOSurfacePlaneBytesPerElement: @1},
            @{(id)kIOSurfacePlaneWidth: @(w / 2), (id)kIOSurfacePlaneHeight: @(h / 2), (id)kIOSurfacePlaneBytesPerElement: @2},
        ]});
    CHECK(s && IOSurfaceLock(s, 0, NULL) == 0);
    memset(IOSurfaceGetBaseAddressOfPlane(s, 0), y, IOSurfaceGetBytesPerRowOfPlane(s, 0) * h);
    uint8_t *c = IOSurfaceGetBaseAddressOfPlane(s, 1);
    for (size_t i = 0; i + 1 < IOSurfaceGetBytesPerRowOfPlane(s, 1) * h / 2; i += 2) { c[i] = cb; c[i + 1] = cr; }
    IOSurfaceUnlock(s, 0, NULL);
    return s;
}

static void *ctx;
static TestLayer *layer;
static uint8_t why[256];

static int32_t show(IOSurfaceRef s, int64_t tag) {
    int64_t submitted = 0, encoded = 0;
    return planck_darwin_present_iosurface(ctx, (uint64_t)(uintptr_t)s, tag, &submitted, &encoded, why, sizeof(why));
}

// Waits for the GPU, then says the newest drawable reached the screen.
static TestDrawable *land(double at) {
    TestDrawable *t = layer.made.lastObject;
    CHECK(t.seen);
    id<MTLCommandBuffer> after = [((__bridge PlanckPresentCtx *)ctx).queue commandBuffer];
    [after commit];
    [after waitUntilCompleted];
    t.presentedTime = at;
    t.seen(t);
    t.seen = nil;
    return t;
}

static BOOL is(TestDrawable *t, NSUInteger x, NSUInteger y, int r, int g, int b) {
    uint8_t p[4];
    [t.texture getBytes:p bytesPerRow:4 fromRegion:MTLRegionMake2D(x, y, 1, 1) mipmapLevel:0];
    BOOL ok = abs(p[2] - r) <= 2 && abs(p[1] - g) <= 2 && abs(p[0] - b) <= 2;
    if (!ok) fprintf(stderr, "(%lu,%lu) is %d %d %d, not %d %d %d\n", (unsigned long)x, (unsigned long)y, p[2], p[1], p[0], r, g, b);
    return ok;
}

static BOOL is10(TestDrawable *t, NSUInteger x, NSUInteger y, int r, int g, int b) {
    uint32_t p;
    [t.texture getBytes:&p bytesPerRow:4 fromRegion:MTLRegionMake2D(x, y, 1, 1) mipmapLevel:0];
    int pr = p >> 20 & 1023, pg = p >> 10 & 1023, pb = p & 1023;
    BOOL ok = abs(pr - r) <= 2 && abs(pg - g) <= 2 && abs(pb - b) <= 2;
    if (!ok) fprintf(stderr, "(%lu,%lu) is %d %d %d of 1023, not %d %d %d\n", (unsigned long)x, (unsigned long)y, pr, pg, pb, r, g, b);
    return ok;
}

// HDR10 stays in PQ and BT.2020 all the way, in a layer that says so.
static void test_hdr10(void) {
    @autoreleasepool {
        int32_t code = 0;
        CHECK(!planck_darwin_present_open(0, 1, 0, 1, &code, why, sizeof(why)) && code == PLANCK_DARWIN_ERR_HDR_10BIT);
        ctx = planck_darwin_present_open(0, 1, 1, 1, &code, why, sizeof(why));
        CHECK(ctx);
        PlanckPresentCtx *c = (__bridge PlanckPresentCtx *)ctx;
        CGColorSpaceRef pq = CGColorSpaceCreateWithName(kCGColorSpaceITUR_2100_PQ);
        CHECK(c.layer.wantsExtendedDynamicRangeContent && CFEqual(c.layer.colorspace, pq) && !c.layer.EDRMetadata);
        CGColorSpaceRelease(pq);
        layer = [TestLayer layer];
        layer.device = c.device;
        layer.pixelFormat = c.layer.pixelFormat;
        layer.drawableSize = CGSizeMake(64, 64);
        layer.made = [NSMutableArray array];
        c.layer = layer;
        IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef)@{
            (id)kIOSurfaceWidth: @64, (id)kIOSurfaceHeight: @64, (id)kIOSurfacePixelFormat: @((uint32_t)'x420'),
            (id)kIOSurfacePlaneInfo: @[
                @{(id)kIOSurfacePlaneWidth: @64, (id)kIOSurfacePlaneHeight: @64, (id)kIOSurfacePlaneBytesPerElement: @2},
                @{(id)kIOSurfacePlaneWidth: @32, (id)kIOSurfacePlaneHeight: @32, (id)kIOSurfacePlaneBytesPerElement: @4},
            ]});
        CHECK(s && IOSurfaceLock(s, 0, NULL) == 0);
        // Luma 502, Cb 400 and Cr 600 of 1023, in the high bits.
        uint16_t *y = IOSurfaceGetBaseAddressOfPlane(s, 0), *cc = IOSurfaceGetBaseAddressOfPlane(s, 1);
        for (size_t i = 0; i < IOSurfaceGetBytesPerRowOfPlane(s, 0) / 2 * 64; i++) y[i] = 502 << 6;
        for (size_t i = 0; i + 1 < IOSurfaceGetBytesPerRowOfPlane(s, 1) / 2 * 32; i += 2) { cc[i] = 400 << 6; cc[i + 1] = 600 << 6; }
        IOSurfaceUnlock(s, 0, NULL);
        // White at 203 nits is code 594, as bright as text is among HDR pictures.
        const planck_darwin_overlay_rect_t box = {.x = 0, .y = 0, .w = 16, .h = 16, .r = 1, .g = 1, .b = 1, .a = 1};
        CHECK(planck_darwin_present_set_overlay(ctx, &box, 1, why, sizeof(why)) == PLANCK_DARWIN_OK);
        CHECK(show(s, 1) == PLANCK_DARWIN_OK);
        TestDrawable *t = land(1);
        double l = (502 - 64) / 876.0, cb = (400 - 512) / 896.0, cr = (600 - 512) / 896.0;
        CHECK(is10(t, 40, 40, (int)lround((l + 1.4746 * cr) * 1023), (int)lround((l - 0.16455 * cb - 0.57135 * cr) * 1023), (int)lround((l + 1.8814 * cb) * 1023)));
        CHECK(is10(t, 8, 8, 594, 594, 594));
        // Out of HDR10 and back: the shapes change their colours with the layer.
        CHECK(planck_darwin_present_set_hdr10(ctx, 0, 0, 0, 0, 0, why, sizeof(why)) == PLANCK_DARWIN_OK);
        CHECK(show(s, 2) == PLANCK_DARWIN_OK && is10(land(2), 8, 8, 1023, 1023, 1023));
        CHECK(planck_darwin_present_set_hdr10(ctx, 1, 0, 0, 0, 0, why, sizeof(why)) == PLANCK_DARWIN_OK);
        CHECK(show(s, 3) == PLANCK_DARWIN_OK && is10(land(3), 8, 8, 594, 594, 594));
        CFRelease(s);
        c = nil;
        [layer.made removeAllObjects];
        planck_darwin_present_close(ctx);
    }
}

static size_t events(planck_darwin_present_event_t *out) {
    size_t n = 0;
    CHECK(planck_darwin_present_drain_events(ctx, out, 8, &n) == PLANCK_DARWIN_OK);
    return n;
}

static void elsewhere(dispatch_block_t work) {
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ work(); dispatch_semaphore_signal(done); });
    CHECK(dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 5000000000)) == 0);
}

// A stream opens, draws and closes on a thread of its own, and never waits for the window's.
static void test_two_threads(void) {
    @autoreleasepool {
        TestWindow *win = [[TestWindow alloc] initWithContentRect:NSMakeRect(0, 0, 320, 180)
            styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:YES];
        win.releasedWhenClosed = NO;
        NSView *ui = [[NSView alloc] initWithFrame:win.contentView.bounds];
        ui.layer = [CAMetalLayer layer];
        ui.wantsLayer = YES;
        [win.contentView addSubview:ui];
        uint64_t handle = (uint64_t)(uintptr_t)(__bridge void *)win;
        IOSurfaceRef red = nv12(320, 180, 63, 102, 240);
        uint32_t w = 0, h = 0;
        // The window's thread is held here, as at a corner: nothing is in the window yet, and a picture is turned away at once.
        elsewhere(^{
            int32_t code = 0;
            ctx = planck_darwin_present_open(handle, 1, 0, 0, &code, why, sizeof(why));
            CHECK(ctx && show(red, 1) == PLANCK_DARWIN_ERR_BUSY && planck_darwin_present_follow(ctx) == 0);
        });
        CHECK(win.contentView.subviews.count == 1 && planck_darwin_window_set_direct(handle, 1) == PLANCK_DARWIN_ERR_CLOSED);
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, .05, false);
        CHECK(win.contentView.subviews.count == 2 && planck_darwin_window_direct_size(handle, &w, &h) == 0);

        PlanckPresentCtx *c = (__bridge PlanckPresentCtx *)ctx;
        layer = [TestLayer layer];
        layer.device = c.device;
        layer.pixelFormat = c.layer.pixelFormat;
        layer.drawableSize = c.layer.drawableSize;
        layer.made = [NSMutableArray array];
        c.layer = layer;
        elsewhere(^{ CHECK(show(red, 2) == PLANCK_DARWIN_OK); });
        land(1);
        // The window changes, and its thread alone hears of it. The held picture is drawn anew at once.
        PAUSE;
        [win setContentSize:NSMakeSize(400, 200)];
        CHECK(layer.drawableSize.width == 400);
        TestDrawable *t = land(2);
        CHECK(t.texture.width == 400 && is(t, 200, 100, 255, 0, 0));
        elsewhere(^{ CHECK(planck_darwin_present_follow(ctx) == 0 && show(red, 3) == PLANCK_DARWIN_OK); });
        land(3);

        // Direct mode is the window's to begin. The stream hears of it, and can ask to end it.
        const uint8_t ink[4] = {0, 0, 0, 255};
        const planck_darwin_overlay_rect_t box = {.x = 20, .y = 10, .w = 40, .h = 40, .r = 1, .g = 1, .b = 1, .a = 1};
        CHECK(planck_darwin_window_set_direct(handle, 1) == PLANCK_DARWIN_OK && ui.layer.hidden);
        land(4);
        CHECK(planck_darwin_window_direct_size(handle, &w, &h) == 1 && w == (uint32_t)layer.drawableSize.width);
        CHECK(planck_darwin_window_set_rest(handle, ink, 4, 1, 1, &box, 1) == PLANCK_DARWIN_OK);
        elsewhere(^{
            uint32_t sw, sh, direct = 0, hdr;
            int64_t refresh = 0;
            CHECK(planck_darwin_present_info(ctx, &sw, &sh, &refresh, &direct, &hdr) == PLANCK_DARWIN_OK && direct && refresh > 0);
            CHECK(show(red, 5) == PLANCK_DARWIN_OK);
            CHECK(planck_darwin_present_set_direct(ctx, 0, NULL, 0) == PLANCK_DARWIN_OK);
        });
        CHECK(is(land(5), 30, 20, 255, 255, 255) && ui.layer.hidden);
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, .05, false);
        CHECK(!ui.layer.hidden && planck_darwin_window_direct_size(handle, &w, &h) == 0);
        t = land(6);
        CHECK(t.texture.width == 400 && is(t, 30, 20, 255, 0, 0) && is(t, 10, 20, 0, 0, 0));

        // Closed while direct, and another stream opens before the window's thread comes round.
        CHECK(planck_darwin_window_set_direct(handle, 1) == PLANCK_DARWIN_OK);
        land(7);
        c = nil;
        __block void *next = NULL;
        elsewhere(^{
            int32_t code = 0;
            planck_darwin_present_close(ctx);
            next = planck_darwin_present_open(handle, 1, 0, 0, &code, why, sizeof(why));
        });
        CHECK(next && ui.layer.hidden);
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, .05, false);
        CHECK(!ui.layer.hidden && win.contentView.subviews.count == 2);
        CHECK(planck_darwin_window_set_direct(handle, 1) == PLANCK_DARWIN_OK && ui.layer.hidden);
        planck_darwin_present_close(next);
        CHECK(!ui.layer.hidden && win.contentView.subviews.count == 1);
        ctx = NULL;
        CFRelease(red);
    }
}

static void test_live_window(void) {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    [NSApp finishLaunching];
    NSWindow *win = [[NSWindow alloc] initWithContentRect:NSMakeRect(32, 32, 160, 90)
        styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
    win.ignoresMouseEvents = YES;
    [win orderFrontRegardless];
    uint64_t handle = (uint64_t)(uintptr_t)(__bridge void *)win;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    // Keep the worker alive without a run loop, just like a streaming session.
    // Returning to a dispatch queue between frames can commit the transaction.
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        @autoreleasepool {
            int32_t code = 0;
            ctx = planck_darwin_present_open(handle, 1, 0, 0, &code, why, sizeof(why));
            CHECK(ctx);
            IOSurfaceRef frame = nv12(160, 90, 85, 145, 110);
            int presented = 0;
            for (int i = 1; i <= 80 && presented < 3; i++) {
                int32_t rc = show(frame, i);
                CHECK(rc == PLANCK_DARWIN_OK || rc == PLANCK_DARWIN_ERR_BUSY);
                PAUSE;
                planck_darwin_present_event_t out[8];
                size_t n = events(out);
                for (size_t j = 0; j < n; j++) {
                    if (out[j].presented_ns > out[j].submitted_ns) presented++;
                }
            }
            CFRelease(frame);
            planck_darwin_present_close(ctx);
            CHECK(presented >= 3);
            dispatch_semaphore_signal(done);
        }
    });
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:10];
    while (dispatch_semaphore_wait(done, DISPATCH_TIME_NOW)) {
        CHECK(deadline.timeIntervalSinceNow > 0);
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, .01, false);
    }
    [win orderOut:nil];
    puts("live Metal presentation ok");
}

int main(void) {
    @autoreleasepool {
        const char *live = getenv("PLANCK_LIVE_METAL_TEST");
        if (live && !strcmp(live, "1")) test_live_window();
        // Only the test of a display that holds them all is about how long this takes.
        drawable_wait_ns = 1000000000;
        TestWindow *win = [[TestWindow alloc] initWithContentRect:NSMakeRect(0, 0, 320, 180)
            styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:YES];
        win.releasedWhenClosed = NO;
        NSView *back = [[NSView alloc] initWithFrame:win.contentView.bounds], *ui = [[NSView alloc] initWithFrame:win.contentView.bounds];
        back.wantsLayer = YES;
        ui.layer = [CAMetalLayer layer];
        ui.wantsLayer = YES;
        NSView *gone = [[NSView alloc] initWithFrame:win.contentView.bounds];
        gone.wantsLayer = YES;
        for (NSView *v in @[back, ui, gone]) [win.contentView addSubview:v];
        [CATransaction flush];
        gone.layer.hidden = YES;

        int32_t code = 0;
        ctx = planck_darwin_present_open((uint64_t)(uintptr_t)(__bridge void *)win, 1, 0, 0, &code, why, sizeof(why));
        CHECK(ctx);
        // The picture lies over the window's backing and under what the UI draws.
        NSArray<NSView *> *views = win.contentView.subviews;
        CHECK(views.count == 4 && views[0] == back && views[2] == ui);

        PlanckPresentCtx *c = (__bridge PlanckPresentCtx *)ctx;
        layer = [TestLayer layer];
        layer.device = c.device;
        layer.pixelFormat = c.layer.pixelFormat;
        layer.drawableSize = c.layer.drawableSize;
        layer.made = [NSMutableArray array];
        c.layer = layer;
        CHECK(layer.drawableSize.width == 320 && layer.drawableSize.height == 180);

        // Video-range BT.709 red, and a black picture that fills the window.
        IOSurfaceRef red = nv12(320, 180, 63, 102, 240), black = nv12(320, 180, 16, 128, 128), tall = nv12(80, 160, 63, 102, 240);
        CHECK(show(red, 7) == PLANCK_DARWIN_OK);
        CHECK(IOSurfaceIsInUse(red));
        // A second may wait for the screen. A third would block this thread.
        CHECK(show(black, 8) == PLANCK_DARWIN_OK);
        CHECK(show(red, 9) == PLANCK_DARWIN_ERR_BUSY && layer.made.count == 2);
        TestDrawable *first = layer.made[0];
        TestDrawable *second = land(2.5);
        first.presentedTime = 2.0;
        first.seen(first);
        first.seen = nil;
        CHECK(is(first, 0, 0, 255, 0, 0) && is(first, 319, 179, 255, 0, 0) && is(second, 160, 90, 0, 0, 0));
        planck_darwin_present_event_t ev[8];
        CHECK(events(ev) == 2);
        CHECK(ev[0].tag == 8 && ev[0].presented_ns == 2500000000 && ev[1].tag == 7 && ev[1].presented_ns == 2000000000);

        // One of another shape shows whole, between black bars.
        CHECK(show(tall, 10) == PLANCK_DARWIN_OK);
        TestDrawable *t = land(3);
        CHECK(is(t, 114, 90, 0, 0, 0) && is(t, 116, 90, 255, 0, 0) && is(t, 203, 90, 255, 0, 0) && is(t, 206, 90, 0, 0, 0));
        CHECK(events(ev) == 1);

        // The window grows while no picture comes: the held one is drawn anew and reports nothing.
        CHECK(planck_darwin_present_follow(ctx) == 0);
        PAUSE;
        [win setContentSize:NSMakeSize(400, 200)];
        CHECK(atomic_load(&c->flying) == 1 && planck_darwin_present_follow(ctx) == 0);
        t = land(4);
        CHECK(t.texture.width == 400 && t.texture.height == 200 && is(t, 151, 100, 255, 0, 0) && is(t, 148, 100, 0, 0, 0));
        CHECK(events(ev) == 0 && planck_darwin_present_follow(ctx) == 0);

        // Both drawables out while it changes again: the held picture waits its turn, and is not forgotten.
        CHECK(show(red, 0) == PLANCK_DARWIN_OK && show(red, 0) == PLANCK_DARWIN_OK);
        [win setContentSize:NSMakeSize(320, 180)];
        PAUSE;
        CHECK(planck_darwin_present_follow(ctx) == 0 && planck_darwin_present_follow(ctx) == 0);
        for (NSUInteger i = layer.made.count - 2; i < layer.made.count; i++) layer.made[i].seen(layer.made[i]);
        CHECK(planck_darwin_present_follow(ctx) == 1);
        t = land(4.5);
        CHECK(t.texture.width == 320 && is(t, 0, 0, 255, 0, 0) && planck_darwin_present_follow(ctx) == 0);
        PAUSE;
        [win setContentSize:NSMakeSize(400, 200)];
        CHECK(atomic_load(&c->flying) == 1 && planck_darwin_present_follow(ctx) == 0);
        land(4.6);

        // While pictures come, the next one takes the new size, and the held one is not drawn between them.
        CHECK(show(red, 0) == PLANCK_DARWIN_OK);
        land(4.7);
        [win setContentSize:NSMakeSize(320, 180)];
        CHECK(planck_darwin_present_follow(ctx) == 0 && atomic_load(&c->flying) == 0);
        CHECK(show(red, 0) == PLANCK_DARWIN_OK && land(4.8).texture.width == 320);
        PAUSE;
        CHECK(planck_darwin_present_follow(ctx) == 0);
        PAUSE;
        [win setContentSize:NSMakeSize(400, 200)];
        land(4.9);

        // Another decoder's picture is a texture of this device.
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:2 height:1 mipmapped:NO];
        id<MTLTexture> tex = [c.device newTextureWithDescriptor:d];
        const uint8_t blue[8] = {255, 0, 0, 255, 255, 0, 0, 255};
        [tex replaceRegion:MTLRegionMake2D(0, 0, 2, 1) mipmapLevel:0 withBytes:blue bytesPerRow:8];
        CHECK(planck_darwin_present_texture(ctx, (uint64_t)(uintptr_t)(__bridge void *)tex, 11, NULL, NULL, why, sizeof(why)) == PLANCK_DARWIN_OK);
        CHECK(is(land(5), 200, 100, 0, 0, 255) && events(ev) == 1 && ev[0].tag == 11);
        CHECK(planck_darwin_present_texture(ctx, 0, 12, NULL, NULL, why, sizeof(why)) == PLANCK_DARWIN_ERR_INVALID);

        // Direct to display: the picture is alone, as large as the screen, and carries the button.
        win.away = YES;
        CHECK(planck_darwin_present_set_direct(ctx, 1, why, sizeof(why)) == PLANCK_DARWIN_ERR_BACKEND && !ui.layer.hidden);
        win.away = NO;
        const uint8_t ink[4] = {0, 0, 0, 255};
        CHECK(planck_darwin_present_set_overlay_atlas(ctx, ink, 4, 1, 1, why, sizeof(why)) == PLANCK_DARWIN_OK);
        const planck_darwin_overlay_rect_t box[2] = {
            {.x = 20, .y = 10, .w = 40, .h = 40, .radius = 12, .r = 1, .g = 1, .b = 1, .a = 1},
            {.x = 30, .y = 20, .w = 8, .h = 8, .r = 0, .g = 1, .b = 0, .a = 1, .u1 = 1, .v1 = 1},
        };
        CHECK(planck_darwin_present_set_overlay(ctx, box, 2, why, sizeof(why)) == PLANCK_DARWIN_OK);
        CHECK(planck_darwin_present_set_direct(ctx, 1, why, sizeof(why)) == PLANCK_DARWIN_OK);
        CHECK(back.layer.hidden && ui.layer.hidden && gone.layer.hidden && !c.host.layer.hidden);
        t = land(6);
        NSScreen *screen = NSScreen.mainScreen;
        CHECK(t.texture.width == (NSUInteger)(screen.frame.size.width * screen.backingScaleFactor));
        // The box's corner is round, over the bar above a picture this wide.
        CHECK(is(t, 50, 40, 255, 255, 255) && is(t, 33, 23, 0, 255, 0) && is(t, 20, 10, 0, 0, 0) && is(t, 100, 100, 0, 0, 255));
        // The display changes its resolution: a direct picture takes the new one at once.
        CHECK(planck_darwin_present_follow(ctx) == 0);
        PAUSE;
        win.other = [TestScreen new];
        CHECK(planck_darwin_present_follow(ctx) == 1);
        t = land(6.5);
        CHECK(t.texture.width == 1600 && t.texture.height == 1000 && is(t, 50, 40, 255, 255, 255) && is(t, 800, 500, 0, 0, 255));
        CHECK(planck_darwin_present_follow(ctx) == 0);
        PAUSE;
        win.other = nil;
        CHECK(planck_darwin_present_follow(ctx) == 1);
        land(6.6);
        CHECK(planck_darwin_present_set_overlay(ctx, NULL, 0, why, sizeof(why)) == PLANCK_DARWIN_OK);
        CHECK(planck_darwin_present_set_direct(ctx, 0, why, sizeof(why)) == PLANCK_DARWIN_OK);
        CHECK(!back.layer.hidden && !ui.layer.hidden && gone.layer.hidden);
        t = land(7);
        CHECK(t.texture.width == 400 && is(t, 50, 40, 0, 0, 255));

        // Two pictures nobody tells of, as when the window is out of sight, hold up the next for a second at most.
        CHECK(show(red, 20) == PLANCK_DARWIN_OK && show(red, 21) == PLANCK_DARWIN_OK && show(red, 22) == PLANCK_DARWIN_ERR_BUSY);
        TestDrawable *late = layer.made.lastObject;
        usleep(1010000);
        CHECK(show(red, 23) == PLANCK_DARWIN_OK && show(red, 24) == PLANCK_DARWIN_OK && show(red, 25) == PLANCK_DARWIN_ERR_BUSY);
        // Word of an old one that comes after all makes no room.
        late.seen(late);
        CHECK(show(red, 26) == PLANCK_DARWIN_ERR_BUSY);
        for (NSUInteger i = layer.made.count - 2; i < layer.made.count; i++) layer.made[i].seen(layer.made[i]);
        CHECK(show(red, 27) == PLANCK_DARWIN_OK);
        land(7.5);

        // The display holds every drawable: the window's thread hardly waits, and only one is asked for.
        drawable_wait_ns = 2000000;
        dispatch_semaphore_t held = layer.stuck = dispatch_semaphore_create(0);
        NSUInteger made = layer.made.count;
        int64_t before = mach_now_ns_internal();
        for (int i = 0; i < 20; i++) CHECK(show(red, 28) == PLANCK_DARWIN_ERR_BUSY);
        CHECK(mach_now_ns_internal() - before < 200000000 && layer.made.count == made);
        // It comes after all, but the window has another size by then, so another one is drawn into.
        drawable_wait_ns = 1000000000;
        layer.stuck = nil;
        dispatch_semaphore_signal(held);
        usleep(100000);
        CHECK(layer.made.count == made + 1);
        PAUSE;
        [win setContentSize:NSMakeSize(320, 180)];
        CHECK(planck_darwin_present_follow(ctx) == 0 && layer.made.count == made + 2);
        t = land(7.8);
        CHECK(t.texture.width == 320 && is(t, 160, 90, 255, 0, 0));
        // One that comes in time is used, without asking again.
        drawable_wait_ns = 2000000;
        held = layer.stuck = dispatch_semaphore_create(0);
        CHECK(show(red, 29) == PLANCK_DARWIN_ERR_BUSY);
        layer.stuck = nil;
        dispatch_semaphore_signal(held);
        usleep(100000);
        drawable_wait_ns = 1000000000;
        CHECK(show(red, 29) == PLANCK_DARWIN_OK && layer.made.count == made + 3);
        land(7.9);

        // Closing in direct mode leaves the window as it was, and nothing in use.
        CHECK(planck_darwin_present_set_direct(ctx, 1, why, sizeof(why)) == PLANCK_DARWIN_OK);
        land(8);
        CHECK(show(red, 13) == PLANCK_DARWIN_OK);
        land(9);
        c = nil;
        [layer.made removeAllObjects];
        planck_darwin_present_close(ctx);
        CHECK(win.contentView.subviews.count == 3 && !back.layer.hidden && !ui.layer.hidden && gone.layer.hidden);
    }
    test_hdr10();
    test_two_threads();
    printf("ok\n");
    return 0;
}
