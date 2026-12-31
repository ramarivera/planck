// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import "PlanckPickerViewController.h"
// The pinned adapter declares its BloodSurface class in the implementation file.
// Compile it here once so the picker can specialize the keyboard and drain actions.
#import "../../.blood/pkgs/ba006ec0627757f1e1b53ea642fc2f28ef4b506ee068c5f06714096e9d806da4/ios/BloodViewController.m"

// One worker per visible picker. The worker holds its token, never the scene.
@interface PlanckBrowser : NSObject
@property(atomic) BOOL cancelled;
@property(nonatomic, weak) BloodSurface *surface;
@end
@implementation PlanckBrowser
@end

int32_t planck_ios_browser_active(uint64_t context) {
    return ![(__bridge PlanckBrowser *)(void *)context cancelled];
}

void planck_ios_browser_publish(uint64_t context, const uint8_t *bytes, size_t length) {
    PlanckBrowser *browser = (__bridge PlanckBrowser *)(void *)context;
    NSData *hosts = [NSData dataWithBytes:bytes length:length];
    dispatch_async(dispatch_get_main_queue(), ^{
        BloodSurface *surface = browser.surface;
        if (browser.cancelled || !surface) return;
        if (planck_ios_picker_nearby(surface.handle, hosts.bytes, hosts.length))
            [surface send:Tick mods:0 a:0 b:0 text:nil];
    });
}

@interface PlanckPickerSurface : BloodSurface
@property(nonatomic, strong) PlanckBrowser *browser;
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

- (void)suspend:(NSNotification *)notification {
    self.browser.cancelled = YES;
    self.browser = nil;
    [super suspend:notification];
}

- (void)startBrowser {
    PlanckBrowser *browser = [PlanckBrowser new];
    browser.surface = self;
    self.browser = browser;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        planck_ios_browse((uintptr_t)(__bridge void *)browser);
    });
}

- (void)forget:(NSData *)endpoint {
    NSData *path = [self.snapshotURL.URLByDeletingLastPathComponent.path dataUsingEncoding:NSUTF8StringEncoding];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        BOOL removed = planck_ios_forget(path.bytes, path.length, endpoint.bytes, endpoint.length);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (planck_ios_picker_forgotten(self.handle, removed))
                [self send:Tick mods:0 a:0 b:0 text:nil];
        });
    });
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
    if (kind == Resize && !self.browser) [self startBrowser];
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
    if (split == bytes) {
        [self forget:[NSData dataWithBytes:bytes + 1 length:n - 1]];
        return YES;
    }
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

- (void)report:(NSString *)message endpoint:(NSString *)endpoint {
    NSData *value = [message dataUsingEncoding:NSUTF8StringEncoding];
    NSData *remote = [endpoint dataUsingEncoding:NSUTF8StringEncoding];
    if (!planck_ios_picker_status(_picker.handle, value.bytes, value.length, remote.bytes, remote.length)) return;
    [_picker send:Tick mods:0 a:0 b:0 text:nil];
    if (message.length && !endpoint) UIAccessibilityPostNotification(UIAccessibilityAnnouncementNotification, message);
}

- (void)connectedToHost:(NSString *)peerName endpoint:(NSString *)endpoint {
    [self report:peerName endpoint:endpoint];
}

- (void)connectionEnded:(NSString *)errorMessage {
    [self report:errorMessage ?: @"" endpoint:nil];
}
@end
