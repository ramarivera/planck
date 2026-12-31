// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import "PlanckVideoView.h"
#import "PlanckVideoDecoder.h"
#import <QuartzCore/CAMetalLayer.h>
#import <stdatomic.h>

// A separate object lets the render queue wait for a drawable without
// touching UIKit or holding the view alive across disconnects.
@interface PlanckVideoSurface : NSObject
@property(nonatomic, readonly) CAMetalLayer *layer;
@property(nonatomic, readonly) uint64_t presentedFrames;
- (void)enqueue:(CIImage *)image;
@end

@implementation PlanckVideoSurface {
    id<MTLCommandQueue> _commands;
    CIContext *_context;
    dispatch_queue_t _render;
    CIImage *_pending;
    atomic_uint_fast64_t _presented;
}

- (instancetype)init {
    if ((self = [super init])) {
        atomic_init(&_presented, 0);
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        _commands = [device newCommandQueue];
        if (!_commands) return nil;
        _context = [CIContext contextWithMTLCommandQueue:_commands
            options:@{kCIContextCacheIntermediates: @NO}];
        if (!_context) return nil;
        _render = dispatch_queue_create("planck.video", dispatch_queue_attr_make_with_qos_class(
            DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
        _layer = [CAMetalLayer layer];
        _layer.device = device;
        _layer.opaque = YES;
        _layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        _layer.framebufferOnly = NO; // Core Image writes through a compute pass.
        _layer.maximumDrawableCount = 2;
    }
    return self;
}

- (uint64_t)presentedFrames {
    return atomic_load_explicit(&_presented, memory_order_relaxed);
}

- (void)enqueue:(CIImage *)image {
    @synchronized (self) {
        BOOL scheduled = _pending != nil;
        _pending = image;
        if (scheduled) return;
    }
    dispatch_async(_render, ^{
        @autoreleasepool {
            // Wait first, then take the newest decoded picture. Backpressure
            // may skip a presentation but never skips a reference in decode.
            id<CAMetalDrawable> drawable = [self.layer nextDrawable];
            CIImage *latest;
            @synchronized (self) {
                latest = self->_pending;
                self->_pending = nil;
            }
            if (!drawable || !latest) return;
            id<MTLCommandBuffer> commands = [self->_commands commandBuffer];
            if (!commands) return;
            PlanckRenderVideo(self->_context, latest, drawable.texture, commands);
#if TARGET_OS_SIMULATOR
            // Simulator SDKs omit presentation callbacks and timestamps.
            [commands addCompletedHandler:^(id<MTLCommandBuffer> finished) {
                if (finished.status == MTLCommandBufferStatusCompleted) {
                    atomic_fetch_add_explicit(&self->_presented, 1, memory_order_relaxed);
                }
            }];
#else
            [drawable addPresentedHandler:^(id<MTLDrawable> shown) {
                if (shown.presentedTime > 0) {
                    atomic_fetch_add_explicit(&self->_presented, 1, memory_order_relaxed);
                }
            }];
#endif
            [commands presentDrawable:drawable];
            [commands commit];
        }
    });
}
@end

@implementation PlanckVideoView {
    PlanckVideoDecoder *_decoder;
    PlanckVideoSurface *_surface;
}

- (instancetype)initWithFrame:(CGRect)frame {
    if ((self = [super initWithFrame:frame])) [self reset];
    return self;
}

- (instancetype)initWithCoder:(NSCoder *)coder {
    if ((self = [super initWithCoder:coder])) [self reset];
    return self;
}

- (void)reset {
    _decoder = nil;
    [_surface.layer removeFromSuperlayer];
    self.backgroundColor = UIColor.blackColor;
    PlanckVideoSurface *surface = [[PlanckVideoSurface alloc] init];
    _surface = surface;
    if (!surface) return;
    [self.layer addSublayer:surface.layer];
    [self setNeedsLayout];
    _decoder = [[PlanckVideoDecoder alloc] initWithOutput:^(CIImage *image) {
        [surface enqueue:image];
    }];
}

- (void)layoutSubviews {
    [super layoutSubviews];
    CGFloat scale = self.traitCollection.displayScale;
    CGSize size = self.bounds.size;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _surface.layer.frame = self.bounds;
    _surface.layer.contentsScale = scale;
    _surface.layer.drawableSize = CGSizeMake(MAX(1, round(size.width * scale)),
                                             MAX(1, round(size.height * scale)));
    [CATransaction commit];
}

- (uint64_t)handle {
    return (uint64_t)(uintptr_t)(__bridge void *)_decoder;
}

- (uint64_t)presentedFrames {
    return _surface.presentedFrames;
}
@end
