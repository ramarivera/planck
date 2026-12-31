// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Elevated host card row used for both saved hosts (with trailing Forget button)
/// and nearby LAN hosts (with trailing "Pair" badge).
@interface PlanckHostRowView : UIView
@property(nonatomic, copy, nullable) void (^onTap)(void);
@property(nonatomic, copy, nullable) void (^onForget)(void);

- (instancetype)initWithTitle:(NSString *)title
                     subtitle:(NSString *)subtitle
                    badgeText:(nullable NSString *)badgeText
                   showForget:(BOOL)showForget
                    hostIndex:(NSUInteger)index;
@end

/// Shared Blood-Planck picker component factories.
@interface PlanckPickerViews : NSObject
+ (UIView *)makeCard;
+ (UIButton *)makePrimaryButton:(NSString *)title target:(id)target action:(SEL)action;
+ (UIButton *)makeSecondaryButton:(NSString *)title target:(id)target action:(SEL)action;
+ (UIButton *)makeGhostButton:(NSString *)title target:(id)target action:(SEL)action;
+ (UIView *)makeNearbySectionWithStack:(UIStackView * __strong _Nonnull * _Nonnull)outStack;
+ (void)setButton:(UIButton *)button title:(NSString *)title;
@end

NS_ASSUME_NONNULL_END
