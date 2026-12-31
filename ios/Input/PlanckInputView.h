// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Transparent stream overlay. Create and use on the main thread.
@interface PlanckInputView : UIView
/// Enqueue each 32-byte packet in order. The session thread calls
/// planck.wire.Input.parse and planck.mobile_session.Client.send_input.
/// Keep pumping Client.pump while suspended so it retries neutral reports.
@property (nonatomic, copy, nullable) void (^sendPacket)(NSData *packet);
/// Hiding the virtual controls leaves the trackpad and physical controllers live.
@property (nonatomic) BOOL gamepadVisible;
- (void)start;
/// Call before detaching the session so held inputs can be released.
- (void)stop;
@end

NS_ASSUME_NONNULL_END
