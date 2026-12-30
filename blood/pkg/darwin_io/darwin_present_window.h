/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* The presenter's half that belongs to the window: its place there, its size, and direct mode.
 * Sessions draw on threads of their own, while AppKit is for the window's alone.
 * Included by darwin_metal_shim.m alone. */
#pragma once

static int32_t present_textures(
    PlanckPresentCtx *ctx, id<MTLTexture> a, id<MTLTexture> b, BOOL ten, IOSurfaceRef surf, int64_t tag,
    int64_t *submitted_ns_out, int64_t *encoded_ns_out, uint8_t *err_ptr, size_t err_len);

// Everything of the window belongs to its own thread, which runs this between two events, and also
// while the user holds the window. On that thread it runs at once.
static void on_window_thread(dispatch_block_t work) {
    if (NSThread.isMainThread) work();
    else dispatch_async(dispatch_get_main_queue(), work);
}

#define WORK(ctx) \
    __attribute__((cleanup(work_done))) PlanckPresentCtx *held_ = (ctx); \
    pthread_mutex_lock(&held_->work)
static void work_done(PlanckPresentCtx *__strong *ctx) { pthread_mutex_unlock(&(*ctx)->work); }

// The presenter that shows in each window. The window's thread alone looks here.
static NSMapTable<NSWindow *, PlanckPresentCtx *> *shown_in(void) {
    static NSMapTable *t;
    if (!t) t = [NSMapTable weakToWeakObjectsMapTable];
    return t;
}

// Draws the held picture again. With both drawables out it stays to be done,
// for present_follow or the next picture.
static BOOL redraw_last(PlanckPresentCtx *ctx) {
    ctx.redraw = ctx.lastA && present_textures(ctx, ctx.lastA, ctx.lastB, ctx.lastTen, ctx->lastSurface, 0, NULL, NULL, NULL, 0) != PLANCK_DARWIN_OK;
    return ctx.lastA && !ctx.redraw;
}

// Draws it at the window's new size, unless pictures come by themselves: a window that is dragged
// larger changes with every step, and drawing between the pictures would take their drawables.
static BOOL redraw_if_still(PlanckPresentCtx *ctx) {
    return ctx.redraw && mach_now_ns_internal() - ctx->lastPresent > 25000000 && redraw_last(ctx);
}

static CGSize screen_pixels(NSScreen *screen) {
    CGFloat scale = screen.backingScaleFactor;
    return CGSizeMake(round(screen.frame.size.width * scale), round(screen.frame.size.height * scale));
}

// Takes in the window's size and display, and draws the held picture again when they changed.
static BOOL follow_window(PlanckPresentCtx *ctx) {
    WORK(ctx);
    if (!ctx.host || !ctx.window || ctx.closed) return NO;
    CGFloat scale = ctx.window.backingScaleFactor > 0 ? ctx.window.backingScaleFactor : 1;
    uint32_t w = (uint32_t)lround(ctx.host.bounds.size.width * scale), h = (uint32_t)lround(ctx.host.bounds.size.height * scale);
    if (w && h && (w != ctx.width || h != ctx.height)) {
        ctx.width = w;
        ctx.height = h;
        ctx.layer.contentsScale = scale;
        // Direct mode keeps the screen's size, and takes this one when it ends.
        if (!ctx.direct) {
            ctx.layer.drawableSize = CGSizeMake(w, h);
            ctx.redraw = YES;
        }
    }
    NSScreen *screen = ctx.window.screen;
    if (screen) {
        CGSize size = screen_pixels(screen);
        ctx->screenW = (uint32_t)size.width;
        ctx->screenH = (uint32_t)size.height;
        if (screen.minimumRefreshInterval > 0) ctx->refreshNs = (int64_t)(screen.minimumRefreshInterval * 1e9);
        if (ctx.direct && !CGSizeEqualToSize(size, ctx.layer.drawableSize)) {
            // Its resolution changed, or the window went to another one.
            ctx.layer.drawableSize = size;
            ctx.redraw = YES;
        }
    }
    return redraw_if_still(ctx);
}

// Puts the layer into the window.
static void place(PlanckPresentCtx *ctx) {
    WORK(ctx);
    NSWindow *win = ctx.window;
    NSView *content = win.contentView;
    if (ctx.closed || !content) return;
    CAMetalLayer *layer = ctx.layer;
    CGFloat scale = win.backingScaleFactor > 0.0 ? win.backingScaleFactor : 1.0;
    NSRect bounds = content.bounds;
    layer.contentsScale = scale;
    layer.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
    layer.frame = CGRectMake(0, 0, bounds.size.width, bounds.size.height);
    layer.drawableSize = CGSizeMake(bounds.size.width * scale, bounds.size.height * scale);
    ctx.width = (uint32_t)layer.drawableSize.width;
    ctx.height = (uint32_t)layer.drawableSize.height;
    // A view of its own under the UI's, hosting the layer itself:
    // direct mode needs it to be the only thing composited.
    NSView *host = [[NSView alloc] initWithFrame:bounds];
    host.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    host.layer = layer;
    host.wantsLayer = YES;
    // Right under the view the UI draws in, above the window's opaque
    // backing. The UI shows the picture where it paints nothing.
    NSView *ui = nil;
    for (NSView *view in content.subviews) {
        if ([view.layer isKindOfClass:[CAMetalLayer class]]) { ui = view; break; }
    }
    [content addSubview:host positioned:NSWindowBelow relativeTo:ui];
    [CATransaction flush];
    ctx.host = host;
    ctx.placed = YES;
    [shown_in() setObject:ctx forKey:win];
    // The window can change while its thread is held, as at a corner.
    host.postsFrameChangedNotifications = YES;
    NSNotificationCenter *c = NSNotificationCenter.defaultCenter;
    __weak PlanckPresentCtx *weak = ctx;
    void (^changed)(NSNotification *) = ^(NSNotification *n) { (void)n; if (weak) (void)follow_window(weak); };
    ctx.watching = @[
        [c addObserverForName:NSViewFrameDidChangeNotification object:host queue:nil usingBlock:changed],
        [c addObserverForName:NSWindowDidChangeScreenNotification object:win queue:nil usingBlock:changed],
        [c addObserverForName:NSWindowDidChangeBackingPropertiesNotification object:win queue:nil usingBlock:changed],
        [c addObserverForName:NSApplicationDidChangeScreenParametersNotification object:nil queue:nil usingBlock:changed],
    ];
    (void)follow_window(ctx);
}

static int32_t set_direct(PlanckPresentCtx *ctx, BOOL on, uint8_t *err_ptr, size_t err_len) {
    WORK(ctx);
    if (on == ctx.direct) return PLANCK_DARWIN_OK;
    if (on) {
        NSScreen *screen = ctx.window.screen;
        if (!ctx.host || !screen || ctx.closed) {
            set_err(err_ptr, err_len, "the window is on no screen");
            return PLANCK_DARWIN_ERR_BACKEND;
        }
        // AppKit sets a new view's layer.hidden on its first commit.
        [CATransaction flush];
        for (NSView *view in ctx.window.contentView.subviews) {
            CALayer *l = view.layer;
            if (view == ctx.host || !l) continue;
            [ctx.hidden addObject:@[l, @(l.hidden)]];
            l.hidden = YES;
        }
        ctx.layer.drawableSize = screen_pixels(screen);
    } else {
        for (NSArray *was in ctx.hidden) ((CALayer *)was[0]).hidden = [was[1] boolValue];
        [ctx.hidden removeAllObjects];
        ctx.layer.drawableSize = CGSizeMake(ctx.width, ctx.height);
        // The window shows its own button.
        ctx.overlayBuf = nil;
        ctx.overlayCount = 0;
    }
    ctx.direct = on;
    redraw_last(ctx);
    [CATransaction flush];
    return PLANCK_DARWIN_OK;
}

// From a session's thread this asks, and `info` says when it is done.
int32_t planck_darwin_present_set_direct(
    void *raw_ctx, uint32_t direct, uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        if (!raw_ctx) {
            set_err(err_ptr, err_len, "presenter closed");
            return PLANCK_DARWIN_ERR_CLOSED;
        }
        PlanckPresentCtx *ctx = (__bridge PlanckPresentCtx *)raw_ctx;
        if (NSThread.isMainThread) return set_direct(ctx, direct != 0, err_ptr, err_len);
        dispatch_async(dispatch_get_main_queue(), ^{ (void)set_direct(ctx, direct != 0, NULL, 0); });
        return PLANCK_DARWIN_OK;
    }
}

// The window's thread reaches a presenter through the window it shows in.
static PlanckPresentCtx *presenter_of(uint64_t ns_window) {
    NSWindow *w = (__bridge NSWindow *)(void *)(uintptr_t)ns_window;
    return w ? [shown_in() objectForKey:w] : nil;
}

int32_t planck_darwin_window_set_direct(uint64_t ns_window, uint32_t direct) {
    @autoreleasepool {
        PlanckPresentCtx *ctx = presenter_of(ns_window);
        return ctx ? set_direct(ctx, direct != 0, NULL, 0) : PLANCK_DARWIN_ERR_CLOSED;
    }
}

int32_t planck_darwin_window_direct_size(uint64_t ns_window, uint32_t *w_out, uint32_t *h_out) {
    @autoreleasepool {
        PlanckPresentCtx *ctx = presenter_of(ns_window);
        if (!ctx || !ctx.direct) return 0;
        *w_out = ctx->screenW;
        *h_out = ctx->screenH;
        return 1;
    }
}

int32_t planck_darwin_window_set_rest(
    uint64_t ns_window, const uint8_t *pix_ptr, size_t pix_len, uint32_t w, uint32_t h,
    const planck_darwin_overlay_rect_t *rects_ptr, size_t rects_len) {
    @autoreleasepool {
        PlanckPresentCtx *ctx = presenter_of(ns_window);
        if (!ctx) return PLANCK_DARWIN_ERR_CLOSED;
        // Both at once, or a picture between them would take the new shapes from the old atlas.
        WORK(ctx);
        void *raw = (__bridge void *)ctx;
        int32_t rc = planck_darwin_present_set_overlay_atlas(raw, pix_ptr, pix_len, w, h, NULL, 0);
        return rc == PLANCK_DARWIN_OK ? planck_darwin_present_set_overlay(raw, rects_ptr, rects_len, NULL, 0) : rc;
    }
}

// Follows the window and draws the held picture again. 1 when it did. A session's thread only draws
// what the window's thread, which hears of every change, left to be done.
int32_t planck_darwin_present_follow(void *raw_ctx) {
    @autoreleasepool {
        if (!raw_ctx) return 0;
        PlanckPresentCtx *ctx = (__bridge PlanckPresentCtx *)raw_ctx;
        if (NSThread.isMainThread) return follow_window(ctx);
        WORK(ctx);
        return redraw_if_still(ctx);
    }
}
