/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* A CAMetalLayer's next drawable, asked for on a thread of its own. nextDrawable can block for a
 * second, as while the display changes Spaces, and the window's thread serves every window.
 * Included by darwin_metal_shim.m alone. */
#pragma once
#import <QuartzCore/QuartzCore.h>
#import <pthread.h>

// A free drawable comes in far less. One the display still holds is for the caller's next try.
static int64_t drawable_wait_ns = 2000000;

@interface PlanckDrawables : NSObject
@end
@implementation PlanckDrawables {
    dispatch_queue_t _queue;
    pthread_mutex_t _lock;
    pthread_cond_t _answered;
    id<CAMetalDrawable> _ready;
    BOOL _asking;
    // What the layer was when it was last asked.
    CAMetalLayer *_layer;
    CGSize _size;
    MTLPixelFormat _format;
}

- (instancetype)init {
    if ((self = [super init])) {
        _queue = dispatch_queue_create("planck.drawable",
            dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
        pthread_mutex_init(&_lock, NULL);
        pthread_cond_init(&_answered, NULL);
    }
    return self;
}

- (void)dealloc {
    pthread_cond_destroy(&_answered);
    pthread_mutex_destroy(&_lock);
}

// Asks for the next one, unless that is under way. The lock is held.
- (void)ask:(CAMetalLayer *)layer {
    if (_asking) return;
    _asking = YES;
    _layer = layer;
    _size = layer.drawableSize;
    _format = layer.pixelFormat;
    dispatch_async(_queue, ^{
        @autoreleasepool {
            id<CAMetalDrawable> came = [layer nextDrawable];
            pthread_mutex_lock(&self->_lock);
            self->_ready = came;
            self->_asking = NO;
            pthread_cond_broadcast(&self->_answered);
            pthread_mutex_unlock(&self->_lock);
        }
    });
}

// The drawable that came, or nil after a brief wait. Once a picture is on its way in one, `ahead`
// has the next one ready before it is needed: waking the other thread takes a third of a millisecond.
- (id<CAMetalDrawable>)next:(CAMetalLayer *)layer {
    pthread_mutex_lock(&_lock);
    // One of another size or format is no use.
    if (_layer != layer || !CGSizeEqualToSize(_size, layer.drawableSize) || _format != layer.pixelFormat) _ready = nil;
    if (!_ready && !_asking) {
        [self ask:layer];
        struct timespec limit = { drawable_wait_ns / 1000000000, drawable_wait_ns % 1000000000 };
        while (_asking && pthread_cond_timedwait_relative_np(&_answered, &_lock, &limit) == 0) {}
    }
    id<CAMetalDrawable> got = _ready;
    _ready = nil;
    pthread_mutex_unlock(&_lock);
    return got;
}

- (void)ahead:(CAMetalLayer *)layer {
    pthread_mutex_lock(&_lock);
    if (!_ready) [self ask:layer];
    pthread_mutex_unlock(&_lock);
}
@end
