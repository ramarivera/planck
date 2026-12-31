// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import "PlanckPickerViews.h"
#import "PlanckTheme.h"

@implementation PlanckHostRowView {
    UIView *_card;
}

- (instancetype)initWithTitle:(NSString *)title
                     subtitle:(NSString *)subtitle
                    badgeText:(nullable NSString *)badgeText
                   showForget:(BOOL)showForget
                    hostIndex:(NSUInteger)index {
    if ((self = [super initWithFrame:CGRectZero])) {
        self.translatesAutoresizingMaskIntoConstraints = NO;
        _card = [UIView new];
        _card.translatesAutoresizingMaskIntoConstraints = NO;
        _card.userInteractionEnabled = NO;
        _card.backgroundColor = PlanckTheme.surface;
        _card.layer.cornerRadius = 14;
        _card.layer.cornerCurve = kCACornerCurveContinuous;
        _card.layer.borderWidth = 1.0;
        _card.layer.borderColor = PlanckTheme.border.CGColor;
        [self addSubview:_card];

        UIView *iconWrap = [UIView new];
        iconWrap.translatesAutoresizingMaskIntoConstraints = NO;
        iconWrap.backgroundColor = PlanckTheme.crimsonWash;
        iconWrap.layer.cornerRadius = 10;
        iconWrap.layer.cornerCurve = kCACornerCurveContinuous;
        iconWrap.userInteractionEnabled = NO;

        UIImageSymbolConfiguration *symCfg =
            [UIImageSymbolConfiguration configurationWithPointSize:16 weight:UIImageSymbolWeightSemibold];
        UIImageView *icon = [[UIImageView alloc]
            initWithImage:[UIImage systemImageNamed:@"desktopcomputer" withConfiguration:symCfg]];
        icon.translatesAutoresizingMaskIntoConstraints = NO;
        icon.tintColor = PlanckTheme.crimson;
        icon.contentMode = UIViewContentModeScaleAspectFit;
        [iconWrap addSubview:icon];

        UILabel *nameLabel = [UILabel new];
        nameLabel.text = title;
        nameLabel.font = PlanckTheme.headlineFont;
        nameLabel.adjustsFontForContentSizeCategory = YES;
        nameLabel.textColor = PlanckTheme.inkPrimary;
        nameLabel.numberOfLines = 1;
        nameLabel.lineBreakMode = NSLineBreakByTruncatingTail;

        UILabel *addrLabel = [UILabel new];
        addrLabel.text = subtitle;
        addrLabel.font = PlanckTheme.monoSubheadlineFont;
        addrLabel.adjustsFontForContentSizeCategory = YES;
        addrLabel.textColor = PlanckTheme.inkSecondary;
        addrLabel.numberOfLines = 1;
        addrLabel.lineBreakMode = NSLineBreakByTruncatingMiddle;

        UIStackView *textStack = [[UIStackView alloc] initWithArrangedSubviews:@[nameLabel, addrLabel]];
        textStack.axis = UILayoutConstraintAxisVertical;
        textStack.spacing = 2;
        textStack.userInteractionEnabled = NO;

        UIStackView *row = [[UIStackView alloc] initWithArrangedSubviews:@[iconWrap, textStack]];
        row.axis = UILayoutConstraintAxisHorizontal;
        row.alignment = UIStackViewAlignmentCenter;
        row.spacing = 12;
        row.translatesAutoresizingMaskIntoConstraints = NO;
        row.userInteractionEnabled = NO;
        [_card addSubview:row];

        if (badgeText.length) {
            UILabel *badge = [UILabel new];
            badge.text = badgeText;
            badge.font = PlanckTheme.sectionLabelFont;
            badge.adjustsFontForContentSizeCategory = YES;
            badge.textColor = PlanckTheme.crimson;
            [badge setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
            [row addArrangedSubview:badge];
        }

        CGFloat trailingInset = showForget ? -54.0 : -14.0;
        [NSLayoutConstraint activateConstraints:@[
            [_card.topAnchor constraintEqualToAnchor:self.topAnchor],
            [_card.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
            [_card.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
            [_card.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
            [self.heightAnchor constraintGreaterThanOrEqualToConstant:66],

            [iconWrap.widthAnchor constraintEqualToConstant:38],
            [iconWrap.heightAnchor constraintEqualToConstant:38],
            [icon.centerXAnchor constraintEqualToAnchor:iconWrap.centerXAnchor],
            [icon.centerYAnchor constraintEqualToAnchor:iconWrap.centerYAnchor],

            [row.topAnchor constraintEqualToAnchor:_card.topAnchor constant:12],
            [row.bottomAnchor constraintEqualToAnchor:_card.bottomAnchor constant:-12],
            [row.leadingAnchor constraintEqualToAnchor:_card.leadingAnchor constant:14],
            [row.trailingAnchor constraintEqualToAnchor:_card.trailingAnchor constant:trailingInset],
        ]];

        if (showForget) {
            UIButtonConfiguration *cfg = UIButtonConfiguration.plainButtonConfiguration;
            cfg.image = [UIImage systemImageNamed:@"trash"
                withConfiguration:[UIImageSymbolConfiguration configurationWithPointSize:15 weight:UIImageSymbolWeightMedium]];
            cfg.baseForegroundColor = PlanckTheme.inkSecondary;
            UIButton *forget = [UIButton buttonWithConfiguration:cfg primaryAction:nil];
            forget.translatesAutoresizingMaskIntoConstraints = NO;
            forget.accessibilityLabel = @"Forget host";
            forget.accessibilityIdentifier = [NSString stringWithFormat:@"planck.forget.%lu", (unsigned long)index];
            [forget addTarget:self action:@selector(forgetPressed) forControlEvents:UIControlEventTouchUpInside];
            [self addSubview:forget];
            [NSLayoutConstraint activateConstraints:@[
                [forget.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-6],
                [forget.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
                [forget.widthAnchor constraintEqualToConstant:44],
                [forget.heightAnchor constraintEqualToConstant:44],
            ]];
        }

        self.isAccessibilityElement = NO;
        UIButton *hitArea = [UIButton buttonWithType:UIButtonTypeCustom];
        hitArea.translatesAutoresizingMaskIntoConstraints = NO;
        hitArea.backgroundColor = UIColor.clearColor;
        hitArea.accessibilityLabel = title.length ? [NSString stringWithFormat:@"%@, %@", title, subtitle] : subtitle;
        hitArea.accessibilityHint = badgeText.length ? @"Fills this host address to pair." : @"Connects to this saved host.";
        [hitArea addTarget:self action:@selector(rowDown) forControlEvents:UIControlEventTouchDown];
        [hitArea addTarget:self action:@selector(rowUp) forControlEvents:UIControlEventTouchUpOutside | UIControlEventTouchCancel];
        [hitArea addTarget:self action:@selector(rowTapped) forControlEvents:UIControlEventTouchUpInside];
        [self insertSubview:hitArea aboveSubview:_card];
        [NSLayoutConstraint activateConstraints:@[
            [hitArea.topAnchor constraintEqualToAnchor:self.topAnchor],
            [hitArea.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
            [hitArea.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
            [hitArea.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:showForget ? -50.0 : 0.0],
        ]];
    }
    return self;
}

- (void)rowDown { _card.backgroundColor = PlanckTheme.surfaceElevated; }
- (void)rowUp { _card.backgroundColor = PlanckTheme.surface; }
- (void)rowTapped {
    _card.backgroundColor = PlanckTheme.surface;
    if (self.onTap) self.onTap();
}
- (void)forgetPressed {
    if (self.onForget) self.onForget();
}
@end

@implementation PlanckPickerViews

+ (UIView *)makeCard {
    UIView *card = [UIView new];
    card.translatesAutoresizingMaskIntoConstraints = NO;
    card.backgroundColor = PlanckTheme.surface;
    card.layer.cornerRadius = 18;
    card.layer.cornerCurve = kCACornerCurveContinuous;
    card.layer.borderWidth = 1.0;
    card.layer.borderColor = PlanckTheme.border.CGColor;
    return card;
}

+ (UIButton *)makePrimaryButton:(NSString *)title target:(id)target action:(SEL)action {
    UIButtonConfiguration *cfg = UIButtonConfiguration.filledButtonConfiguration;
    cfg.title = title;
    cfg.baseBackgroundColor = PlanckTheme.crimson;
    cfg.baseForegroundColor = UIColor.whiteColor;
    cfg.cornerStyle = UIButtonConfigurationCornerStyleFixed;
    cfg.background.cornerRadius = 13;
    cfg.titleTextAttributesTransformer = ^NSDictionary *(NSDictionary *incoming) {
        NSMutableDictionary *attrs = incoming.mutableCopy;
        attrs[NSFontAttributeName] = PlanckTheme.headlineFont;
        return attrs;
    };
    UIButton *btn = [UIButton buttonWithConfiguration:cfg primaryAction:nil];
    btn.translatesAutoresizingMaskIntoConstraints = NO;
    [btn.heightAnchor constraintGreaterThanOrEqualToConstant:52].active = YES;
    [btn addTarget:target action:action forControlEvents:UIControlEventTouchUpInside];
    return btn;
}

+ (UIButton *)makeSecondaryButton:(NSString *)title target:(id)target action:(SEL)action {
    UIButtonConfiguration *cfg = UIButtonConfiguration.filledButtonConfiguration;
    cfg.title = title;
    cfg.baseBackgroundColor = PlanckTheme.surfaceElevated;
    cfg.baseForegroundColor = PlanckTheme.inkPrimary;
    cfg.cornerStyle = UIButtonConfigurationCornerStyleFixed;
    cfg.background.cornerRadius = 12;
    cfg.titleTextAttributesTransformer = ^NSDictionary *(NSDictionary *incoming) {
        NSMutableDictionary *attrs = incoming.mutableCopy;
        attrs[NSFontAttributeName] = PlanckTheme.headlineFont;
        return attrs;
    };
    UIButton *btn = [UIButton buttonWithConfiguration:cfg primaryAction:nil];
    btn.translatesAutoresizingMaskIntoConstraints = NO;
    [btn.heightAnchor constraintGreaterThanOrEqualToConstant:48].active = YES;
    [btn addTarget:target action:action forControlEvents:UIControlEventTouchUpInside];
    return btn;
}

+ (UIButton *)makeGhostButton:(NSString *)title target:(id)target action:(SEL)action {
    UIButtonConfiguration *cfg = UIButtonConfiguration.plainButtonConfiguration;
    cfg.title = title;
    cfg.baseForegroundColor = PlanckTheme.inkSecondary;
    cfg.titleTextAttributesTransformer = ^NSDictionary *(NSDictionary *incoming) {
        NSMutableDictionary *attrs = incoming.mutableCopy;
        attrs[NSFontAttributeName] = PlanckTheme.sectionLabelFont;
        return attrs;
    };
    UIButton *btn = [UIButton buttonWithConfiguration:cfg primaryAction:nil];
    btn.translatesAutoresizingMaskIntoConstraints = NO;
    [btn.heightAnchor constraintGreaterThanOrEqualToConstant:44].active = YES;
    [btn addTarget:target action:action forControlEvents:UIControlEventTouchUpInside];
    return btn;
}

+ (UIView *)makeNearbySectionWithStack:(UIStackView * __strong *)outStack {
    UIView *wrap = [UIView new];
    wrap.translatesAutoresizingMaskIntoConstraints = NO;
    wrap.hidden = YES;

    UILabel *hdr = [UILabel new];
    hdr.text = @"Nearby on this network";
    hdr.font = PlanckTheme.sectionLabelFont;
    hdr.adjustsFontForContentSizeCategory = YES;
    hdr.textColor = PlanckTheme.inkSecondary;

    UIStackView *list = [UIStackView new];
    list.axis = UILayoutConstraintAxisVertical;
    list.spacing = 10;

    UIStackView *col = [[UIStackView alloc] initWithArrangedSubviews:@[hdr, list]];
    col.axis = UILayoutConstraintAxisVertical;
    col.spacing = 10;
    col.translatesAutoresizingMaskIntoConstraints = NO;
    [wrap addSubview:col];
    [NSLayoutConstraint activateConstraints:@[
        [col.topAnchor constraintEqualToAnchor:wrap.topAnchor],
        [col.leadingAnchor constraintEqualToAnchor:wrap.leadingAnchor],
        [col.trailingAnchor constraintEqualToAnchor:wrap.trailingAnchor],
        [col.bottomAnchor constraintEqualToAnchor:wrap.bottomAnchor],
    ]];
    *outStack = list;
    return wrap;
}

+ (void)setButton:(UIButton *)button title:(NSString *)title {
    UIButtonConfiguration *cfg = button.configuration;
    if (!cfg) return;
    cfg.title = title;
    button.configuration = cfg;
    button.accessibilityLabel = title;
}

@end
