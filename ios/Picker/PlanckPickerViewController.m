// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import "PlanckPickerViewController.h"
// The pinned adapter declares its BloodSurface class in the implementation file.
// Compile it here once so the picker can specialize the keyboard and drain actions.
#import "../../.blood/pkgs/ba006ec0627757f1e1b53ea642fc2f28ef4b506ee068c5f06714096e9d806da4/ios/BloodViewController.m"

@interface PlanckPickerSurface : BloodSurface
@property(nonatomic, weak) PlanckPickerViewController *owner;
@property(nonatomic, strong) UIToolbar *pinBar;
@property(nonatomic, strong) NSNumber *addressID;
@property(nonatomic, strong) NSNumber *pinID;
@end

@implementation PlanckPickerSurface
- (instancetype)initWithFrame:(CGRect)frame {
    if ((self = [super initWithFrame:frame])) {
        _addressID = @(planck_ios_picker_field_id(false));
        _pinID = @(planck_ios_picker_field_id(true));
        _pinBar = [UIToolbar new];
        [_pinBar sizeToFit];
        _pinBar.items = @[
            [UIBarButtonItem flexibleSpaceItem],
            [[UIBarButtonItem alloc] initWithTitle:@"Pair and connect" style:UIBarButtonItemStyleDone
                                            target:self action:@selector(submitPIN)]
        ];
    }
    return self;
}

- (void)submitPIN {
    [self send:Key mods:0 a:UI_KEY_ENTER b:0 text:nil];
}

- (void)syncKeyboard:(BOOL)edited {
    if (self.wantsKeyboard) {
        BOOL pin = self.editorBytes == 6;
        UIKeyboardType type = pin ? UIKeyboardTypeASCIICapableNumberPad : UIKeyboardTypeURL;
        BOOL changed = self.input.keyboardType != type;
        self.input.inputAccessoryView = pin ? self.pinBar : nil;
        self.input.keyboardType = type;
        self.input.autocapitalizationType = UITextAutocapitalizationTypeNone;
        self.input.spellCheckingType = UITextSpellCheckingTypeNo;
        self.input.smartDashesType = UITextSmartDashesTypeNo;
        self.input.textContentType = pin ? UITextContentTypeOneTimeCode : nil;
        self.input.returnKeyType = pin ? UIReturnKeyGo : UIReturnKeyNext;
        if (changed && self.input.isFirstResponder) [self.input reloadInputViews];
    }
    [super syncKeyboard:edited];
}

- (BOOL)send:(uint32_t)kind mods:(uint32_t)mods a:(int32_t)a b:(int32_t)b text:(NSData *)text {
    if (kind == Resize) {
        CGFloat body = [UIFont preferredFontForTextStyle:UIFontTextStyleBody
                          compatibleWithTraitCollection:self.traitCollection].pointSize;
        mods = ((uint32_t)lrint(body * 100 / 17) << 1) |
            (self.traitCollection.userInterfaceStyle == UIUserInterfaceStyleLight);
    }
    if (![super send:kind mods:mods a:a b:b text:text]) return NO;
    for (NSNumber *field in @[self.addressID, self.pinID]) {
        UIAccessibilityElement *element = self.elements[field];
        element.accessibilityTraits = UIAccessibilityTraitButton;
        element.accessibilityHint = @"Double-tap to edit.";
    }
    // The Blood call has released the scene. The coordinator can now report even
    // synchronous failures without reentering an active frame.
    uint8_t bytes[272];
    uint64_t n = planck_ios_picker_action(self.handle, bytes, sizeof bytes);
    if (!n) return YES;
    PlanckPickerViewController *picker = self.owner;
    if (n == 1) {
        if (picker.cancelConnection) picker.cancelConnection();
        else [picker connectionEnded:nil];
        return YES;
    }
    const uint8_t *split = n <= sizeof bytes ? memchr(bytes, '\n', n) : NULL;
    if (!split || !picker.connectHost) {
        [picker connectionEnded:@"Couldn't start the connection."];
        return NO;
    }
    NSString *address = [[NSString alloc] initWithBytes:bytes length:split - bytes encoding:NSUTF8StringEncoding];
    NSString *pin = [[NSString alloc] initWithBytes:split + 1 length:n - (split - bytes) - 1
                                          encoding:NSUTF8StringEncoding];
    picker.connectHost(address, pin);
    return YES;
}
@end

@implementation PlanckPickerViewController {
    PlanckPickerSurface *_picker;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    NSURL *store = [NSFileManager.defaultManager URLForDirectory:NSApplicationSupportDirectory
        inDomain:NSUserDomainMask appropriateForURL:nil create:YES error:nil];
    _picker = [[PlanckPickerSurface alloc] initWithFrame:CGRectZero];
    _picker.snapshotURL = [store URLByAppendingPathComponent:@"picker-hosts.json"];
    _picker.owner = self;
    _picker.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:_picker];
    UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [_picker.topAnchor constraintEqualToAnchor:safe.topAnchor],
        [_picker.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
        [_picker.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
        [_picker.bottomAnchor constraintEqualToAnchor:self.view.keyboardLayoutGuide.topAnchor]
    ]];
    [self registerForTraitChanges:@[UITraitUserInterfaceStyle.class, UITraitPreferredContentSizeCategory.class]
        withHandler:^(PlanckPickerViewController *controller, UITraitCollection *previous) {
            (void)previous;
            controller->_picker.size = CGSizeZero;
            [controller->_picker setNeedsLayout];
        }];
}

- (void)report:(NSString *)message connected:(BOOL)connected {
    NSData *value = [message dataUsingEncoding:NSUTF8StringEncoding];
    if (!planck_ios_picker_status(_picker.handle, connected, value.bytes, value.length)) return;
    [_picker send:Tick mods:0 a:0 b:0 text:nil];
    if (message.length && !connected) UIAccessibilityPostNotification(UIAccessibilityAnnouncementNotification, message);
}

- (void)connectedToHost:(NSString *)peerName {
    [self report:peerName connected:YES];
}

- (void)connectionEnded:(NSString *)errorMessage {
    [self report:errorMessage ?: @"" connected:NO];
}
@end
