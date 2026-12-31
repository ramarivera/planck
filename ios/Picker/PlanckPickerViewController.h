// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Main thread only. The coordinator presents the stream and owns one session at a time.
@interface PlanckPickerViewController : UIViewController
/// Address includes a port. A saved host sends an empty PIN.
@property(nonatomic, copy, nullable) void (^connectHost)(NSString *address, NSString *pin);
@property(nonatomic, copy, nullable) void (^cancelConnection)(void);
/// Call after authentication, before presenting the stream.
- (void)connectedToHost:(NSString *)peerName endpoint:(NSString *)endpoint;
/// Call after the session stops, including cancellation. Pass nil for a normal disconnect.
- (void)connectionEnded:(nullable NSString *)errorMessage;
@end

NS_ASSUME_NONNULL_END
