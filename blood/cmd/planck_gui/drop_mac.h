// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <AppKit/AppKit.h>
#include <string.h>

// Use the pinned shell's accessor. Only the live viewer receives drops.
extern void *blood_mac_nswindow(uint64_t host);
enum { PlanckIdle = 0, PlanckEnter = -3, PlanckLeave = -4 };
enum { PlanckMaxBytes = 1048576, PlanckMaxItems = 500 };

static NSData *planckPaths(id<NSDraggingInfo> drag) {
    if (!(drag.draggingSourceOperationMask & NSDragOperationCopy)) return nil;
    NSArray *items = drag.draggingPasteboard.pasteboardItems;
    if (!items.count || items.count > PlanckMaxItems) return nil;
    NSMutableData *batch = [NSMutableData data];
    for (NSPasteboardItem *item in items) {
        NSString *s = [item stringForType:NSPasteboardTypeFileURL];
        if (!s.length || s.length > PlanckMaxBytes ||
            ![s.lowercaseString hasPrefix:@"file:/"]) return nil;
        NSURLComponents *url = [NSURLComponents componentsWithString:s];
        NSString *host = url.percentEncodedHost;
        // macOS 27 leaves %00 in a decoded path, so look for it before that.
        NSString *raw = url.percentEncodedPath.lowercaseString;
        if (!url.URL.isFileURL || url.user || url.password || url.port ||
            url.query || url.fragment || [raw containsString:@"%2f"] || [raw containsString:@"%00"] ||
            (host.length && ![host.lowercaseString isEqual:@"localhost"])) return nil;
        NSString *path = url.path;
        if (![path hasPrefix:@"/"] || [path hasPrefix:@"//"]) return nil;
        // Finder's directory URLs commonly include a trailing slash.
        if ([path hasSuffix:@"/"]) path = [path substringToIndex:path.length - 1];
        if (!path.length || [path hasSuffix:@"/"]) return nil;
        NSData *bytes = [path dataUsingEncoding:NSUTF8StringEncoding];
        if (!bytes.length || bytes.length >= PlanckMaxBytes - batch.length ||
            memchr(bytes.bytes, 0, bytes.length)) return nil;
        [batch appendData:bytes];
        [batch appendBytes:"" length:1];
    }
    return batch;
}

@interface PlanckFileDestination : NSObject <NSWindowDelegate, NSDraggingDestination>
@property(nonatomic, weak) NSWindow *window;
@property(nonatomic, weak) id<NSWindowDelegate> previous;
@property(nonatomic, strong) NSData *pending;
@property(nonatomic) BOOL hovering;
@property(nonatomic) int32_t event;
@end

@implementation PlanckFileDestination
- (BOOL)respondsToSelector:(SEL)sel {
    return [super respondsToSelector:sel] || [_previous respondsToSelector:sel];
}

- (id)forwardingTargetForSelector:(SEL)sel {
    return [_previous respondsToSelector:sel] ? _previous : [super forwardingTargetForSelector:sel];
}

- (void)detach {
    NSWindow *w = _window;
    if (w && w.delegate == self) {
        [w unregisterDraggedTypes];
        w.delegate = _previous;
    }
    _window = nil;
    _previous = nil;
    _pending = nil;
    _hovering = NO;
    _event = PlanckIdle;
}

- (BOOL)attach:(NSWindow *)w {
    if (!w.contentView || [w.delegate respondsToSelector:@selector(draggingEntered:)])
        return NO;
    _window = w;
    _previous = w.delegate;
    w.delegate = self;
    [w registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    return YES;
}

- (void)draggingExited:(id<NSDraggingInfo>)drag {
    if (_hovering) _event = PlanckLeave;
    _hovering = NO;
}

- (void)draggingEnded:(id<NSDraggingInfo>)drag {
    [self draggingExited:drag];
}

- (NSData *)accepted:(id<NSDraggingInfo>)drag {
    NSView *view = _window.contentView;
    if (!view || _window.delegate != self || _pending ||
        drag.draggingDestinationWindow != _window) return nil;
    NSPoint p = [view convertPoint:drag.draggingLocation fromView:nil];
    if (![view mouse:p inRect:view.visibleRect]) return nil;
    for (NSView *v = [view hitTest:[view convertPoint:p toView:view.superview]];
         v && v != view; v = v.superview) {
        if ([v isKindOfClass:NSControl.class] || [v isKindOfClass:NSText.class]) return nil;
    }
    return planckPaths(drag);
}

- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)drag {
    if (![self accepted:drag]) {
        [self draggingExited:drag];
        return NSDragOperationNone;
    }
    if (!_hovering) _event = PlanckEnter;
    _hovering = YES;
    return NSDragOperationCopy;
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)drag {
    return [self draggingUpdated:drag];
}

- (BOOL)prepareForDragOperation:(id<NSDraggingInfo>)drag {
    return [self draggingUpdated:drag] == NSDragOperationCopy;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)drag {
    NSData *paths = [self accepted:drag];
    [self draggingExited:drag];
    if (!paths) return NO;
    _pending = paths;
    return YES;
}

- (int32_t)poll:(uint8_t *)out capacity:(size_t)capacity {
    int32_t result = _event;
    _event = PlanckIdle;
    if (!_pending) return result;
    NSData *paths = _pending;
    _pending = nil;
    if (!out || paths.length > capacity) return -1;
    memcpy(out, paths.bytes, paths.length);
    return (int32_t)paths.length;
}
@end

// The viewer has one live session. Remove the delegate on the same thread
// before closing the window or connecting to a different host.
int32_t planck_gui_drop(uint64_t host, int32_t enable, uint8_t *out, size_t cap) {
    static PlanckFileDestination *target;
    static uint64_t active;
    if (![NSThread isMainThread]) return -2;
    if (!enable && active != host) return 0;
    NSWindow *w = enable && host ? (__bridge NSWindow *)blood_mac_nswindow(host) : nil;
    if (target && (!enable || active != host || target.window != w || w.delegate != target)) {
        [target detach];
        target = nil;
        active = 0;
    }
    if (!enable) return 0;
    if (!target) {
        PlanckFileDestination *dest = [PlanckFileDestination new];
        if (![dest attach:w]) return -2;
        target = dest;
        active = host;
    }
    return [target poll:out capacity:cap];
}
