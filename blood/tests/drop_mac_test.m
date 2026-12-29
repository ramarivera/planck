// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Standalone ARC test translation unit. No system pasteboard or filesystem.
#import "../cmd/planck_gui/drop_mac.h"
#include <assert.h>

static __weak NSWindow *viewer;
void *blood_mac_nswindow(uint64_t host) {
    return host == 1 ? (__bridge void *)viewer : NULL;
}

@interface SyntheticDrag : NSObject
@property(nonatomic, strong) NSWindow *draggingDestinationWindow;
@property(nonatomic) NSDragOperation draggingSourceOperationMask;
@property(nonatomic, copy) NSString *url;
@end

@implementation SyntheticDrag
- (NSPoint)draggingLocation { return NSMakePoint(20, 20); }
- (id)draggingPasteboard { return self; }
- (NSArray *)pasteboardItems { return @[self, self]; }
- (NSString *)stringForType:(NSString *)type {
    return [type isEqual:NSPasteboardTypeFileURL] ? _url : nil;
}
@end

@interface OriginalDelegate : NSObject <NSWindowDelegate>
@end
@implementation OriginalDelegate
- (BOOL)windowShouldClose:(id)sender { return NO; }
@end

int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        NSWindow *w = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 100, 100)
            styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
        __attribute__((objc_precise_lifetime)) OriginalDelegate *original = [OriginalDelegate new];
        w.delegate = original;
        viewer = w;
        uint8_t buf[64];
        assert(planck_gui_drop(2, 1, buf, sizeof buf) == -2);
        assert(planck_gui_drop(1, 1, buf, sizeof buf) == 0);
        PlanckFileDestination *d = (PlanckFileDestination *)w.delegate;
        assert([d isKindOfClass:PlanckFileDestination.class]);
        assert([w.delegate respondsToSelector:@selector(windowShouldClose:)]);
        assert(![w.delegate windowShouldClose:w]);
        SyntheticDrag *fake = [SyntheticDrag new];
        fake.draggingDestinationWindow = w;
        fake.draggingSourceOperationMask = NSDragOperationCopy;
        id<NSDraggingInfo> drag = (id)fake;
        for (NSString *bad in @[@"https://example.invalid/", @"file://remote/a",
                                @"file:/a%00b", @"file:relative", @""]) {
            fake.url = bad;
            assert([d draggingEntered:drag] == NSDragOperationNone);
            assert(![d performDragOperation:drag]);
        }
        fake.url = @"file:///synthetic/a%20b/";
        assert([d draggingEntered:drag] == NSDragOperationCopy);
        assert(planck_gui_drop(1, 1, buf, sizeof buf) == PlanckEnter);
        [d draggingExited:drag];
        assert(planck_gui_drop(1, 1, buf, sizeof buf) == PlanckLeave);
        assert([d draggingEntered:drag] == NSDragOperationCopy);
        assert([d performDragOperation:drag]);
        [d draggingEnded:drag];
        assert(![d performDragOperation:drag]);
        const char expected[] = "/synthetic/a b\0/synthetic/a b";
        assert(planck_gui_drop(1, 1, buf, sizeof buf) == sizeof expected);
        assert(!memcmp(buf, expected, sizeof expected));
        assert(planck_gui_drop(1, 1, buf, sizeof buf) == 0);
        assert([d performDragOperation:drag]);
        assert(planck_gui_drop(1, 1, buf, 1) == -1);
        assert([d performDragOperation:drag]);
        assert(planck_gui_drop(1, 0, NULL, 0) == 0 && w.delegate == original);
        assert(planck_gui_drop(1, 1, buf, sizeof buf) == 0);
        assert(planck_gui_drop(1, 0, NULL, 0) == 0 && w.delegate == original);
    }
    return 0;
}
