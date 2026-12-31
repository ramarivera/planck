// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import "PlanckPinInputView.h"
#import "PlanckTheme.h"

static const NSUInteger PlanckPinLength = 6;

@interface PlanckPinInputView () <UITextFieldDelegate>
@property(nonatomic, strong) UITextField *textField;
@property(nonatomic, strong) NSArray<UIView *> *cells;
@property(nonatomic, strong) NSArray<UILabel *> *labels;
@property(nonatomic, strong) UISelectionFeedbackGenerator *haptics;
@end

@implementation PlanckPinInputView

- (instancetype)initWithFrame:(CGRect)frame {
    if ((self = [super initWithFrame:frame])) {
        _haptics = [UISelectionFeedbackGenerator new];

        UIStackView *leftGroup = [UIStackView new];
        leftGroup.axis = UILayoutConstraintAxisHorizontal;
        leftGroup.distribution = UIStackViewDistributionFillEqually;
        leftGroup.spacing = 7;

        UIStackView *rightGroup = [UIStackView new];
        rightGroup.axis = UILayoutConstraintAxisHorizontal;
        rightGroup.distribution = UIStackViewDistributionFillEqually;
        rightGroup.spacing = 7;

        NSMutableArray<UIView *> *cells = [NSMutableArray arrayWithCapacity:PlanckPinLength];
        NSMutableArray<UILabel *> *labels = [NSMutableArray arrayWithCapacity:PlanckPinLength];
        for (NSUInteger i = 0; i < PlanckPinLength; ++i) {
            UIView *cell = [UIView new];
            cell.userInteractionEnabled = NO;
            cell.layer.cornerRadius = 11;
            cell.layer.cornerCurve = kCACornerCurveContinuous;
            cell.layer.borderWidth = 1.0;

            UILabel *digit = [UILabel new];
            digit.translatesAutoresizingMaskIntoConstraints = NO;
            digit.textAlignment = NSTextAlignmentCenter;
            digit.font = PlanckTheme.pinDigitFont;
            digit.adjustsFontForContentSizeCategory = YES;
            digit.textColor = PlanckTheme.inkPrimary;
            [cell addSubview:digit];
            [NSLayoutConstraint activateConstraints:@[
                [digit.centerXAnchor constraintEqualToAnchor:cell.centerXAnchor],
                [digit.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
                [digit.leadingAnchor constraintGreaterThanOrEqualToAnchor:cell.leadingAnchor constant:2],
                [digit.trailingAnchor constraintLessThanOrEqualToAnchor:cell.trailingAnchor constant:-2],
            ]];

            [cells addObject:cell];
            [labels addObject:digit];
            [(i < 3 ? leftGroup : rightGroup) addArrangedSubview:cell];
        }
        _cells = cells.copy;
        _labels = labels.copy;

        UIStackView *row = [[UIStackView alloc] initWithArrangedSubviews:@[leftGroup, rightGroup]];
        row.axis = UILayoutConstraintAxisHorizontal;
        row.distribution = UIStackViewDistributionFillEqually;
        row.spacing = 14;
        row.userInteractionEnabled = NO;
        row.translatesAutoresizingMaskIntoConstraints = NO;
        [self addSubview:row];

        _textField = [UITextField new];
        _textField.translatesAutoresizingMaskIntoConstraints = NO;
        _textField.keyboardType = UIKeyboardTypeASCIICapableNumberPad;
        _textField.textContentType = UITextContentTypeOneTimeCode;
        _textField.autocorrectionType = UITextAutocorrectionTypeNo;
        _textField.spellCheckingType = UITextSpellCheckingTypeNo;
        _textField.textColor = UIColor.clearColor;
        _textField.tintColor = UIColor.clearColor;
        _textField.backgroundColor = UIColor.clearColor;
        _textField.delegate = self;
        _textField.accessibilityLabel = @"Pairing PIN";
        _textField.accessibilityIdentifier = @"planck.pin";
        _textField.accessibilityHint = @"Enter the six-digit pairing PIN shown on the host.";
        [_textField addTarget:self action:@selector(editingChanged) forControlEvents:UIControlEventEditingChanged];
        [_textField addTarget:self action:@selector(refreshAppearance) forControlEvents:UIControlEventEditingDidBegin];
        [_textField addTarget:self action:@selector(refreshAppearance) forControlEvents:UIControlEventEditingDidEnd];

        UIToolbar *bar = [[UIToolbar alloc] initWithFrame:CGRectMake(0, 0, 320, 44)];
        [bar sizeToFit];
        UIBarButtonItem *pair = [[UIBarButtonItem alloc] initWithTitle:@"Pair and connect"
                                                                 style:UIBarButtonItemStyleDone
                                                                target:self
                                                                action:@selector(submitTapped)];
        pair.tintColor = PlanckTheme.crimson;
        bar.items = @[[UIBarButtonItem flexibleSpaceItem], pair];
        _textField.inputAccessoryView = bar;
        [self addSubview:_textField];

        [NSLayoutConstraint activateConstraints:@[
            [row.topAnchor constraintEqualToAnchor:self.topAnchor],
            [row.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
            [row.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
            [row.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
            [self.heightAnchor constraintEqualToConstant:56],

            [_textField.topAnchor constraintEqualToAnchor:self.topAnchor],
            [_textField.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
            [_textField.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
            [_textField.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
        ]];

        [self refreshAppearance];
    }
    return self;
}

- (NSString *)pinText {
    return _textField.text ?: @"";
}

- (void)setPinText:(NSString *)pinText {
    NSString *filtered = [self digitsOnly:pinText ?: @""];
    if (![_textField.text isEqualToString:filtered]) {
        _textField.text = filtered;
    }
    [self refreshAppearance];
}

- (void)focus {
    [_haptics prepare];
    [_textField becomeFirstResponder];
    [self refreshAppearance];
}

- (NSString *)digitsOnly:(NSString *)input {
    NSMutableString *out = [NSMutableString stringWithCapacity:PlanckPinLength];
    for (NSUInteger i = 0; i < input.length && out.length < PlanckPinLength; ++i) {
        unichar c = [input characterAtIndex:i];
        if (c >= '0' && c <= '9') [out appendFormat:@"%C", c];
    }
    return out;
}

- (void)editingChanged {
    NSString *digits = [self digitsOnly:_textField.text ?: @""];
    if (![_textField.text isEqualToString:digits]) {
        _textField.text = digits;
    }
    [_haptics selectionChanged];
    [self refreshAppearance];
    if (self.onChange) self.onChange(digits);
}

- (void)submitTapped {
    if (self.onSubmit) self.onSubmit();
}

- (BOOL)textField:(UITextField *)textField shouldChangeCharactersInRange:(NSRange)range
replacementString:(NSString *)string {
    NSString *current = textField.text ?: @"";
    if (range.location + range.length > current.length) return NO;
    NSString *candidate = [current stringByReplacingCharactersInRange:range withString:string];
    NSString *digits = [self digitsOnly:candidate];
    if (digits.length > PlanckPinLength) return NO;
    // Allow deletion or numeric entry/paste cleanly.
    if (string.length > 0 && digits.length == current.length && range.length == 0) {
        // Non-digit typed: still let Blood report helpful feedback if user pasted invalid chars,
        // or reject non-digits silently on number pad.
        return NO;
    }
    return YES;
}

- (BOOL)textFieldShouldReturn:(UITextField *)textField {
    (void)textField;
    [self submitTapped];
    return YES;
}

- (void)refreshAppearance {
    NSString *digits = self.pinText;
    BOOL focused = _textField.isFirstResponder;
    NSUInteger activeIndex = MIN(digits.length, PlanckPinLength - 1);
    for (NSUInteger i = 0; i < PlanckPinLength; ++i) {
        UIView *cell = _cells[i];
        UILabel *label = _labels[i];
        BOOL filled = i < digits.length;
        BOOL active = focused && (i == activeIndex) && (digits.length < PlanckPinLength || i == PlanckPinLength - 1);
        label.text = filled ? [digits substringWithRange:NSMakeRange(i, 1)] : @"";
        label.textColor = PlanckTheme.inkPrimary;
        if (active) {
            cell.backgroundColor = PlanckTheme.crimsonWash;
            cell.layer.borderColor = PlanckTheme.crimson.CGColor;
            cell.layer.borderWidth = 1.5;
        } else if (filled) {
            cell.backgroundColor = PlanckTheme.surface;
            cell.layer.borderColor = [PlanckTheme.inkPrimary colorWithAlphaComponent:0.22].CGColor;
            cell.layer.borderWidth = 1.0;
        } else {
            cell.backgroundColor = PlanckTheme.surface;
            cell.layer.borderColor = PlanckTheme.border.CGColor;
            cell.layer.borderWidth = 1.0;
        }
    }
}

@end
