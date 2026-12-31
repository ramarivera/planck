// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import "PlanckTheme.h"

static UIColor *PlanckDynamicColor(UIColor *dark, UIColor *light) {
    return [UIColor colorWithDynamicProvider:^UIColor *(UITraitCollection *traits) {
        return traits.userInterfaceStyle == UIUserInterfaceStyleLight ? light : dark;
    }];
}

static UIColor *PlanckHex(uint32_t hex, CGFloat alpha) {
    CGFloat r = ((hex >> 16) & 0xFF) / 255.0;
    CGFloat g = ((hex >> 8) & 0xFF) / 255.0;
    CGFloat b = (hex & 0xFF) / 255.0;
    return [UIColor colorWithRed:r green:g blue:b alpha:alpha];
}

@implementation PlanckTheme

+ (UIColor *)canvas {
    return PlanckDynamicColor(PlanckHex(0x09090C, 1.0), PlanckHex(0xF5F5F7, 1.0));
}

+ (UIColor *)surface {
    return PlanckDynamicColor(PlanckHex(0x13141A, 1.0), PlanckHex(0xFFFFFF, 1.0));
}

+ (UIColor *)surfaceElevated {
    return PlanckDynamicColor(PlanckHex(0x1C1E26, 1.0), PlanckHex(0xECEEF2, 1.0));
}

+ (UIColor *)border {
    return PlanckDynamicColor([UIColor colorWithWhite:1.0 alpha:0.11],
                              [UIColor colorWithWhite:0.0 alpha:0.11]);
}

+ (UIColor *)inkPrimary {
    return PlanckDynamicColor(PlanckHex(0xF5F5F7, 1.0), PlanckHex(0x111216, 1.0));
}

+ (UIColor *)inkSecondary {
    return PlanckDynamicColor(PlanckHex(0x9095A4, 1.0), PlanckHex(0x5A6070, 1.0));
}

+ (UIColor *)inkPlaceholder {
    return PlanckDynamicColor(PlanckHex(0x636878, 1.0), PlanckHex(0x8C92A0, 1.0));
}

+ (UIColor *)crimson {
    return PlanckDynamicColor(PlanckHex(0xE0243E, 1.0), PlanckHex(0xC81A33, 1.0));
}

+ (UIColor *)crimsonPressed {
    return PlanckDynamicColor(PlanckHex(0xB91C32, 1.0), PlanckHex(0xA21428, 1.0));
}

+ (UIColor *)crimsonWash {
    return PlanckDynamicColor(PlanckHex(0xE0243E, 0.14), PlanckHex(0xC81A33, 0.10));
}

+ (UIColor *)crimsonBorder {
    return PlanckDynamicColor(PlanckHex(0xE0243E, 0.42), PlanckHex(0xC81A33, 0.34));
}

+ (UIColor *)destructiveText {
    return PlanckDynamicColor(PlanckHex(0xFF5A6E, 1.0), PlanckHex(0xC81A33, 1.0));
}

+ (UIFont *)scaledFont:(UIFont *)base style:(UIFontTextStyle)style maxSize:(CGFloat)maxSize {
    UIFontMetrics *metrics = [UIFontMetrics metricsForTextStyle:style];
    return [metrics scaledFontForFont:base maximumPointSize:maxSize];
}

+ (UIFont *)titleFont {
    return [self scaledFont:[UIFont systemFontOfSize:31 weight:UIFontWeightBold]
                      style:UIFontTextStyleLargeTitle
                    maxSize:44];
}

+ (UIFont *)sectionLabelFont {
    return [self scaledFont:[UIFont systemFontOfSize:14 weight:UIFontWeightSemibold]
                      style:UIFontTextStyleSubheadline
                    maxSize:22];
}

+ (UIFont *)headlineFont {
    return [self scaledFont:[UIFont systemFontOfSize:17 weight:UIFontWeightSemibold]
                      style:UIFontTextStyleHeadline
                    maxSize:26];
}

+ (UIFont *)bodyFont {
    return [self scaledFont:[UIFont systemFontOfSize:17 weight:UIFontWeightRegular]
                      style:UIFontTextStyleBody
                    maxSize:26];
}

+ (UIFont *)helperFont {
    return [self scaledFont:[UIFont systemFontOfSize:13 weight:UIFontWeightRegular]
                      style:UIFontTextStyleFootnote
                    maxSize:20];
}

+ (UIFont *)monoBodyFont {
    return [self scaledFont:[UIFont monospacedSystemFontOfSize:16 weight:UIFontWeightMedium]
                      style:UIFontTextStyleBody
                    maxSize:24];
}

+ (UIFont *)monoSubheadlineFont {
    return [self scaledFont:[UIFont monospacedSystemFontOfSize:13.5 weight:UIFontWeightRegular]
                      style:UIFontTextStyleSubheadline
                    maxSize:21];
}

+ (UIFont *)pinDigitFont {
    return [self scaledFont:[UIFont monospacedDigitSystemFontOfSize:24 weight:UIFontWeightBold]
                      style:UIFontTextStyleTitle2
                    maxSize:32];
}

@end

@implementation PlanckMarkView

- (instancetype)initWithFrame:(CGRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.opaque = NO;
        self.backgroundColor = UIColor.clearColor;
        self.isAccessibilityElement = NO;
        self.contentMode = UIViewContentModeRedraw;
    }
    return self;
}

- (CGSize)intrinsicContentSize {
    return CGSizeMake(24, 28);
}

- (void)drawRect:(CGRect)rect {
    CGContextRef ctx = UIGraphicsGetCurrentContext();
    if (!ctx) return;

    // Fit 26x32 logical geometry cleanly into bounds.
    CGFloat scale = MIN(CGRectGetWidth(rect) / 26.0, CGRectGetHeight(rect) / 32.0);
    CGFloat ox = CGRectGetMidX(rect) - 13.0 * scale;
    CGFloat oy = CGRectGetMidY(rect) - 16.0 * scale;
    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, ox, oy);
    CGContextScaleCTM(ctx, scale, scale);
    CGContextSetLineWidth(ctx, 5.2);
    CGContextSetLineCap(ctx, kCGLineCapButt);

    [PlanckTheme.inkPrimary setStroke];
    CGContextMoveToPoint(ctx, 4.0, 1.5);
    CGContextAddLineToPoint(ctx, 4.0, 30.5);
    CGContextMoveToPoint(ctx, 4.0, 4.0);
    CGContextAddLineToPoint(ctx, 14.0, 4.0);
    CGContextMoveToPoint(ctx, 4.0, 16.8);
    CGContextAddLineToPoint(ctx, 14.0, 16.8);
    CGContextStrokePath(ctx);

    CGPoint center = CGPointMake(14.0, 10.4);
    CGContextAddArc(ctx, center.x, center.y, 6.4, -1.58, -0.52, 0);
    CGContextStrokePath(ctx);
    CGContextAddArc(ctx, center.x, center.y, 6.4, 0.52, 1.58, 0);
    CGContextStrokePath(ctx);

    [PlanckTheme.crimson setStroke];
    CGContextAddArc(ctx, center.x, center.y, 6.4, -0.34, 0.34, 0);
    CGContextStrokePath(ctx);

    CGContextRestoreGState(ctx);
}

@end
