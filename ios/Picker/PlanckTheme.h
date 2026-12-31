// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Semantic Blood-Planck visual tokens supporting both Dark and Light appearances
/// and Dynamic Type scaling across iPhone, iPhone Duo, and iPad.
@interface PlanckTheme : NSObject
@property(class, nonatomic, readonly) UIColor *canvas;
@property(class, nonatomic, readonly) UIColor *surface;
@property(class, nonatomic, readonly) UIColor *surfaceElevated;
@property(class, nonatomic, readonly) UIColor *border;
@property(class, nonatomic, readonly) UIColor *inkPrimary;
@property(class, nonatomic, readonly) UIColor *inkSecondary;
@property(class, nonatomic, readonly) UIColor *inkPlaceholder;
@property(class, nonatomic, readonly) UIColor *crimson;
@property(class, nonatomic, readonly) UIColor *crimsonPressed;
@property(class, nonatomic, readonly) UIColor *crimsonWash;
@property(class, nonatomic, readonly) UIColor *crimsonBorder;
@property(class, nonatomic, readonly) UIColor *destructiveText;

+ (UIFont *)titleFont;
+ (UIFont *)sectionLabelFont;
+ (UIFont *)headlineFont;
+ (UIFont *)bodyFont;
+ (UIFont *)helperFont;
+ (UIFont *)monoBodyFont;
+ (UIFont *)monoSubheadlineFont;
+ (UIFont *)pinDigitFont;
@end

/// Precision vector mark matching the Blood-styled Planck icon geometry.
@interface PlanckMarkView : UIView
@end

NS_ASSUME_NONNULL_END
