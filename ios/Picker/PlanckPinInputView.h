// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Tactile 3+3 segmented six-digit PIN input backed by a native UITextField
/// so paste, one-time-code autofill, VoiceOver, and number-pad editing all work natively.
@interface PlanckPinInputView : UIView
@property(nonatomic, copy) NSString *pinText;
@property(nonatomic, copy, nullable) void (^onChange)(NSString *digits);
@property(nonatomic, copy, nullable) void (^onSubmit)(void);
@property(nonatomic, readonly) UITextField *textField;

- (void)focus;
- (void)refreshAppearance;
@end

NS_ASSUME_NONNULL_END
