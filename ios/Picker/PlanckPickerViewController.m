// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import "PlanckPickerViewController.h"
#import "PlanckPickerViews.h"
#import "PlanckPinInputView.h"
#import "PlanckTheme.h"
#import "PlanckCore.h"
#include <string.h>

@interface PlanckPickerViewController (NearbyInternal)
- (void)handleNearbyData:(NSData *)hosts;
@end

@interface PlanckBrowser : NSObject
@property(atomic) BOOL cancelled;
@property(nonatomic, weak) PlanckPickerViewController *owner;
@end
@implementation PlanckBrowser
@end

int32_t planck_ios_browser_active(uint64_t context) {
    return ![(__bridge PlanckBrowser *)(void *)(uintptr_t)context cancelled];
}

void planck_ios_browser_publish(uint64_t context, const uint8_t *bytes, size_t length) {
    PlanckBrowser *browser = (__bridge PlanckBrowser *)(void *)(uintptr_t)context;
    NSData *hosts = bytes && length ? [NSData dataWithBytes:bytes length:length] : [NSData data];
    dispatch_async(dispatch_get_main_queue(), ^{
        PlanckPickerViewController *owner = browser.owner;
        if (browser.cancelled || !owner) return;
        [owner handleNearbyData:hosts];
    });
}

@interface PlanckPickerViewController () <UITextFieldDelegate, UIGestureRecognizerDelegate>
@property(nonatomic) uint64_t handle;
@property(nonatomic, strong) NSURL *snapshotURL;
@property(nonatomic, strong) PlanckBrowser *browser;
@property(nonatomic, strong) NSDictionary *state;
@property(nonatomic, weak) UIAlertController *forgetAlert;

@property(nonatomic, strong) UIScrollView *scrollView;
@property(nonatomic, strong) UIButton *headerAddButton;
@property(nonatomic, strong) UIView *addContainer;
@property(nonatomic, strong) UILabel *addTitleLabel;
@property(nonatomic, strong) UIView *addressBox;
@property(nonatomic, strong) UITextField *addressField;
@property(nonatomic, strong) PlanckPinInputView *pinInput;
@property(nonatomic, strong) UIView *errorBanner;
@property(nonatomic, strong) UILabel *errorLabel;
@property(nonatomic, strong) UIButton *backButton;
@property(nonatomic, strong) UIView *nearbyAddSection;
@property(nonatomic, strong) UIStackView *nearbyAddStack;

@property(nonatomic, strong) UIView *hostsContainer;
@property(nonatomic, strong) UIStackView *hostsListStack;
@property(nonatomic, strong) UIView *nearbyHostsSection;
@property(nonatomic, strong) UIStackView *nearbyHostsStack;

@property(nonatomic, strong) UIView *statusContainer;
@property(nonatomic, strong) UIActivityIndicatorView *spinner;
@property(nonatomic, strong) UIImageView *statusIcon;
@property(nonatomic, strong) UILabel *statusTitleLabel;
@property(nonatomic, strong) UILabel *statusDetailLabel;
@property(nonatomic, strong) UILabel *statusAddressLabel;
@property(nonatomic, strong) UIButton *statusPrimaryButton;
@property(nonatomic, strong) UIButton *statusSecondaryButton;
@property(nonatomic, strong) UIButton *statusTertiaryButton;
@property(nonatomic, strong) UIImpactFeedbackGenerator *impact;
@end

@implementation PlanckPickerViewController

- (void)dealloc {
    _browser.cancelled = YES;
    _browser = nil;
    [NSNotificationCenter.defaultCenter removeObserver:self];
    if (_handle) {
        [self persistSnapshotIfNeeded:YES];
        planck_ios_picker_close(_handle);
        _handle = 0;
    }
}

- (void)viewDidLoad {
    [super viewDidLoad];
    _impact = [[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleMedium];
    NSURL *store = [NSFileManager.defaultManager URLForDirectory:NSApplicationSupportDirectory
        inDomain:NSUserDomainMask appropriateForURL:nil create:YES error:nil];
    _snapshotURL = [store URLByAppendingPathComponent:@"picker-hosts.json"];
    NSData *saved = [NSData dataWithContentsOfURL:_snapshotURL];
    _handle = planck_ios_picker_open(saved.bytes, saved.length);

    self.view.backgroundColor = PlanckTheme.canvas;
    [self buildHierarchy];
    [self refreshFromBloodAndDrain:NO];

    [self registerForTraitChanges:@[UITraitUserInterfaceStyle.class, UITraitPreferredContentSizeCategory.class]
        withHandler:^(PlanckPickerViewController *controller, UITraitCollection *previous) {
            (void)previous;
            [controller refreshDynamicColors];
        }];
    NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
    [nc addObserver:self selector:@selector(appDidEnterBackground) name:UIApplicationDidEnterBackgroundNotification object:nil];
    [nc addObserver:self selector:@selector(appWillEnterForeground) name:UIApplicationWillEnterForegroundNotification object:nil];
}

- (void)viewDidAppear:(BOOL)animated { [super viewDidAppear:animated]; [self startBrowser]; }
- (void)viewWillDisappear:(BOOL)animated { [super viewWillDisappear:animated]; [self stopBrowser]; }
- (void)appDidEnterBackground { [self stopBrowser]; [self persistSnapshotIfNeeded:YES]; }
- (void)appWillEnterForeground { if (self.view.window) [self startBrowser]; }

- (void)startBrowser {
    if (_browser) return;
    PlanckBrowser *browser = [PlanckBrowser new];
    browser.owner = self;
    _browser = browser;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        planck_ios_browse((uintptr_t)(__bridge void *)browser);
    });
}

- (void)stopBrowser {
    _browser.cancelled = YES;
    _browser = nil;
}

- (void)handleNearbyData:(NSData *)hosts {
    if (_handle && planck_ios_picker_nearby(_handle, hosts.bytes, hosts.length)) {
        [self refreshFromBloodAndDrain:NO];
    }
}

#pragma mark - UI Construction

- (void)buildHierarchy {
    _scrollView = [UIScrollView new];
    _scrollView.translatesAutoresizingMaskIntoConstraints = NO;
    _scrollView.alwaysBounceVertical = YES;
    _scrollView.keyboardDismissMode = UIScrollViewKeyboardDismissModeInteractive;
    _scrollView.backgroundColor = PlanckTheme.canvas;
    [self.view addSubview:_scrollView];

    UITapGestureRecognizer *dismissTap = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(dismissKeyboard)];
    dismissTap.cancelsTouchesInView = NO;
    dismissTap.delegate = self;
    [_scrollView addGestureRecognizer:dismissTap];

    UIView *column = [UIView new];
    column.translatesAutoresizingMaskIntoConstraints = NO;
    [_scrollView addSubview:column];

    PlanckMarkView *mark = [PlanckMarkView new];
    mark.translatesAutoresizingMaskIntoConstraints = NO;
    [NSLayoutConstraint activateConstraints:@[
        [mark.widthAnchor constraintEqualToConstant:22],
        [mark.heightAnchor constraintEqualToConstant:26],
    ]];

    UILabel *brand = [UILabel new];
    brand.text = @"Planck";
    brand.font = PlanckTheme.headlineFont;
    brand.adjustsFontForContentSizeCategory = YES;
    brand.textColor = PlanckTheme.inkPrimary;

    UIView *spacer = [UIView new];
    [spacer setContentHuggingPriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];

    UIButtonConfiguration *addCfg = UIButtonConfiguration.filledButtonConfiguration;
    addCfg.title = @"Add";
    addCfg.image = [UIImage systemImageNamed:@"plus"
        withConfiguration:[UIImageSymbolConfiguration configurationWithPointSize:13 weight:UIImageSymbolWeightBold]];
    addCfg.imagePadding = 5;
    addCfg.baseBackgroundColor = PlanckTheme.crimsonWash;
    addCfg.baseForegroundColor = PlanckTheme.crimson;
    addCfg.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    addCfg.contentInsets = NSDirectionalEdgeInsetsMake(7, 14, 7, 14);
    addCfg.titleTextAttributesTransformer = ^NSDictionary *(NSDictionary *incoming) {
        NSMutableDictionary *attrs = incoming.mutableCopy;
        attrs[NSFontAttributeName] = PlanckTheme.sectionLabelFont;
        return attrs;
    };
    _headerAddButton = [UIButton buttonWithConfiguration:addCfg primaryAction:nil];
    _headerAddButton.accessibilityLabel = @"Add host";
    _headerAddButton.accessibilityIdentifier = @"planck.addHost";
    [_headerAddButton addTarget:self action:@selector(addHostTapped) forControlEvents:UIControlEventTouchUpInside];

    UIStackView *header = [[UIStackView alloc] initWithArrangedSubviews:@[mark, brand, spacer, _headerAddButton]];
    header.axis = UILayoutConstraintAxisHorizontal;
    header.alignment = UIStackViewAlignmentCenter;
    header.spacing = 9;

    [self buildAddSection];
    [self buildHostsSection];
    [self buildStatusSection];

    UIStackView *content = [[UIStackView alloc] initWithArrangedSubviews:@[
        header, _addContainer, _hostsContainer, _statusContainer
    ]];
    content.axis = UILayoutConstraintAxisVertical;
    content.spacing = 22;
    content.translatesAutoresizingMaskIntoConstraints = NO;
    [column addSubview:content];

    UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
    NSLayoutConstraint *fillWidth = [column.widthAnchor constraintEqualToAnchor:safe.widthAnchor constant:-36];
    fillWidth.priority = UILayoutPriorityDefaultHigh;
    [NSLayoutConstraint activateConstraints:@[
        [_scrollView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [_scrollView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [_scrollView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [_scrollView.bottomAnchor constraintEqualToAnchor:self.view.keyboardLayoutGuide.topAnchor],

        [column.topAnchor constraintEqualToAnchor:_scrollView.contentLayoutGuide.topAnchor],
        [column.bottomAnchor constraintEqualToAnchor:_scrollView.contentLayoutGuide.bottomAnchor],
        [column.centerXAnchor constraintEqualToAnchor:safe.centerXAnchor],
        [column.leadingAnchor constraintGreaterThanOrEqualToAnchor:safe.leadingAnchor constant:18],
        [column.trailingAnchor constraintLessThanOrEqualToAnchor:safe.trailingAnchor constant:-18],
        [column.widthAnchor constraintLessThanOrEqualToConstant:460],
        fillWidth,

        [content.topAnchor constraintEqualToAnchor:column.topAnchor constant:18],
        [content.leadingAnchor constraintEqualToAnchor:column.leadingAnchor],
        [content.trailingAnchor constraintEqualToAnchor:column.trailingAnchor],
        [content.bottomAnchor constraintEqualToAnchor:column.bottomAnchor constant:-28],
    ]];
}

- (void)buildAddSection {
    _addContainer = [UIView new];
    _addTitleLabel = [UILabel new];
    _addTitleLabel.text = @"Connect to a host";
    _addTitleLabel.font = PlanckTheme.titleFont;
    _addTitleLabel.adjustsFontForContentSizeCategory = YES;
    _addTitleLabel.textColor = PlanckTheme.inkPrimary;
    _addTitleLabel.numberOfLines = 0;

    UILabel *sub = [UILabel new];
    sub.text = @"Enter the address and six-digit PIN shown on your computer.";
    sub.font = PlanckTheme.bodyFont;
    sub.adjustsFontForContentSizeCategory = YES;
    sub.textColor = PlanckTheme.inkSecondary;
    sub.numberOfLines = 0;

    UIStackView *titleStack = [[UIStackView alloc] initWithArrangedSubviews:@[_addTitleLabel, sub]];
    titleStack.axis = UILayoutConstraintAxisVertical;
    titleStack.spacing = 6;

    UIView *card = [PlanckPickerViews makeCard];

    UILabel *addrTitle = [UILabel new];
    addrTitle.text = @"Host address";
    addrTitle.font = PlanckTheme.sectionLabelFont;
    addrTitle.adjustsFontForContentSizeCategory = YES;
    addrTitle.textColor = PlanckTheme.inkSecondary;

    _addressBox = [UIView new];
    _addressBox.translatesAutoresizingMaskIntoConstraints = NO;
    _addressBox.backgroundColor = PlanckTheme.canvas;
    _addressBox.layer.cornerRadius = 11;
    _addressBox.layer.cornerCurve = kCACornerCurveContinuous;
    _addressBox.layer.borderWidth = 1.0;
    _addressBox.layer.borderColor = PlanckTheme.border.CGColor;

    _addressField = [UITextField new];
    _addressField.translatesAutoresizingMaskIntoConstraints = NO;
    _addressField.font = PlanckTheme.monoBodyFont;
    _addressField.adjustsFontForContentSizeCategory = YES;
    _addressField.textColor = PlanckTheme.inkPrimary;
    _addressField.tintColor = PlanckTheme.crimson;
    _addressField.attributedPlaceholder = [[NSAttributedString alloc]
        initWithString:@"192.168.1.10 or my-pc.local"
            attributes:@{NSForegroundColorAttributeName: PlanckTheme.inkPlaceholder}];
    _addressField.keyboardType = UIKeyboardTypeURL;
    _addressField.autocapitalizationType = UITextAutocapitalizationTypeNone;
    _addressField.autocorrectionType = UITextAutocorrectionTypeNo;
    _addressField.spellCheckingType = UITextSpellCheckingTypeNo;
    _addressField.smartDashesType = UITextSmartDashesTypeNo;
    _addressField.clearButtonMode = UITextFieldViewModeWhileEditing;
    _addressField.returnKeyType = UIReturnKeyNext;
    _addressField.delegate = self;
    _addressField.accessibilityLabel = @"Host address";
    _addressField.accessibilityIdentifier = @"planck.address";
    [_addressField addTarget:self action:@selector(addressChanged) forControlEvents:UIControlEventEditingChanged];
    [_addressField addTarget:self action:@selector(refreshAddressFocus)
            forControlEvents:UIControlEventEditingDidBegin | UIControlEventEditingDidEnd];
    [_addressBox addSubview:_addressField];
    [NSLayoutConstraint activateConstraints:@[
        [_addressBox.heightAnchor constraintGreaterThanOrEqualToConstant:48],
        [_addressField.leadingAnchor constraintEqualToAnchor:_addressBox.leadingAnchor constant:13],
        [_addressField.trailingAnchor constraintEqualToAnchor:_addressBox.trailingAnchor constant:-10],
        [_addressField.topAnchor constraintEqualToAnchor:_addressBox.topAnchor constant:8],
        [_addressField.bottomAnchor constraintEqualToAnchor:_addressBox.bottomAnchor constant:-8],
    ]];

    UILabel *pinTitle = [UILabel new];
    pinTitle.text = @"Pairing PIN";
    pinTitle.font = PlanckTheme.sectionLabelFont;
    pinTitle.adjustsFontForContentSizeCategory = YES;
    pinTitle.textColor = PlanckTheme.inkSecondary;

    _pinInput = [PlanckPinInputView new];
    __weak typeof(self) weakSelf = self;
    _pinInput.onChange = ^(NSString *digits) { [weakSelf sendCommand:@"edit_pin" arg:digits]; };
    _pinInput.onSubmit = ^{ [weakSelf submitPairTapped]; };

    _errorBanner = [UIView new];
    _errorBanner.hidden = YES;
    _errorBanner.backgroundColor = PlanckTheme.crimsonWash;
    _errorBanner.layer.cornerRadius = 11;
    _errorBanner.layer.cornerCurve = kCACornerCurveContinuous;
    _errorBanner.layer.borderWidth = 1.0;
    _errorBanner.layer.borderColor = PlanckTheme.crimsonBorder.CGColor;

    UIImageView *errIcon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"exclamationmark.circle.fill"]];
    errIcon.tintColor = PlanckTheme.crimson;
    errIcon.translatesAutoresizingMaskIntoConstraints = NO;
    [NSLayoutConstraint activateConstraints:@[
        [errIcon.widthAnchor constraintEqualToConstant:18],
        [errIcon.heightAnchor constraintEqualToConstant:18],
    ]];
    _errorLabel = [UILabel new];
    _errorLabel.font = PlanckTheme.helperFont;
    _errorLabel.adjustsFontForContentSizeCategory = YES;
    _errorLabel.textColor = PlanckTheme.inkPrimary;
    _errorLabel.numberOfLines = 0;

    UIStackView *errRow = [[UIStackView alloc] initWithArrangedSubviews:@[errIcon, _errorLabel]];
    errRow.axis = UILayoutConstraintAxisHorizontal;
    errRow.alignment = UIStackViewAlignmentTop;
    errRow.spacing = 9;
    errRow.translatesAutoresizingMaskIntoConstraints = NO;
    [_errorBanner addSubview:errRow];
    [NSLayoutConstraint activateConstraints:@[
        [errRow.topAnchor constraintEqualToAnchor:_errorBanner.topAnchor constant:11],
        [errRow.bottomAnchor constraintEqualToAnchor:_errorBanner.bottomAnchor constant:-11],
        [errRow.leadingAnchor constraintEqualToAnchor:_errorBanner.leadingAnchor constant:12],
        [errRow.trailingAnchor constraintEqualToAnchor:_errorBanner.trailingAnchor constant:-12],
    ]];

    UIButton *submitBtn = [PlanckPickerViews makePrimaryButton:@"Pair and connect" target:self action:@selector(submitPairTapped)];
    submitBtn.accessibilityIdentifier = @"planck.pairSubmit";
    _backButton = [PlanckPickerViews makeGhostButton:@"Back to hosts" target:self action:@selector(backTapped)];

    UIStackView *addrGroup = [[UIStackView alloc] initWithArrangedSubviews:@[addrTitle, _addressBox]];
    addrGroup.axis = UILayoutConstraintAxisVertical;
    addrGroup.spacing = 7;
    UIStackView *pinGroup = [[UIStackView alloc] initWithArrangedSubviews:@[pinTitle, _pinInput]];
    pinGroup.axis = UILayoutConstraintAxisVertical;
    pinGroup.spacing = 7;

    UIStackView *formStack = [[UIStackView alloc] initWithArrangedSubviews:@[
        addrGroup, pinGroup, _errorBanner, submitBtn, _backButton
    ]];
    formStack.axis = UILayoutConstraintAxisVertical;
    formStack.spacing = 16;
    formStack.translatesAutoresizingMaskIntoConstraints = NO;
    [card addSubview:formStack];
    [NSLayoutConstraint activateConstraints:@[
        [formStack.topAnchor constraintEqualToAnchor:card.topAnchor constant:18],
        [formStack.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:18],
        [formStack.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-18],
        [formStack.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-18],
    ]];

    UIStackView *nearbyStack = nil;
    _nearbyAddSection = [PlanckPickerViews makeNearbySectionWithStack:&nearbyStack];
    _nearbyAddStack = nearbyStack;

    UIStackView *outer = [[UIStackView alloc] initWithArrangedSubviews:@[titleStack, card, _nearbyAddSection]];
    outer.axis = UILayoutConstraintAxisVertical;
    outer.spacing = 18;
    outer.translatesAutoresizingMaskIntoConstraints = NO;
    [_addContainer addSubview:outer];
    [NSLayoutConstraint activateConstraints:@[
        [outer.topAnchor constraintEqualToAnchor:_addContainer.topAnchor],
        [outer.leadingAnchor constraintEqualToAnchor:_addContainer.leadingAnchor],
        [outer.trailingAnchor constraintEqualToAnchor:_addContainer.trailingAnchor],
        [outer.bottomAnchor constraintEqualToAnchor:_addContainer.bottomAnchor],
    ]];
}

- (void)buildHostsSection {
    _hostsContainer = [UIView new];
    UILabel *title = [UILabel new];
    title.text = @"Your hosts";
    title.font = PlanckTheme.titleFont;
    title.adjustsFontForContentSizeCategory = YES;
    title.textColor = PlanckTheme.inkPrimary;

    _hostsListStack = [UIStackView new];
    _hostsListStack.axis = UILayoutConstraintAxisVertical;
    _hostsListStack.spacing = 10;

    UIStackView *nearbyStack = nil;
    _nearbyHostsSection = [PlanckPickerViews makeNearbySectionWithStack:&nearbyStack];
    _nearbyHostsStack = nearbyStack;

    UIStackView *outer = [[UIStackView alloc] initWithArrangedSubviews:@[title, _hostsListStack, _nearbyHostsSection]];
    outer.axis = UILayoutConstraintAxisVertical;
    outer.spacing = 16;
    outer.translatesAutoresizingMaskIntoConstraints = NO;
    [_hostsContainer addSubview:outer];
    [NSLayoutConstraint activateConstraints:@[
        [outer.topAnchor constraintEqualToAnchor:_hostsContainer.topAnchor],
        [outer.leadingAnchor constraintEqualToAnchor:_hostsContainer.leadingAnchor],
        [outer.trailingAnchor constraintEqualToAnchor:_hostsContainer.trailingAnchor],
        [outer.bottomAnchor constraintEqualToAnchor:_hostsContainer.bottomAnchor],
    ]];
}

- (void)buildStatusSection {
    _statusContainer = [UIView new];
    UIView *card = [PlanckPickerViews makeCard];

    _spinner = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleLarge];
    _spinner.color = PlanckTheme.crimson;
    _spinner.hidesWhenStopped = YES;

    _statusIcon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"exclamationmark.triangle.fill"
        withConfiguration:[UIImageSymbolConfiguration configurationWithPointSize:34 weight:UIImageSymbolWeightSemibold]]];
    _statusIcon.tintColor = PlanckTheme.crimson;
    _statusIcon.contentMode = UIViewContentModeScaleAspectFit;

    _statusTitleLabel = [UILabel new];
    _statusTitleLabel.font = PlanckTheme.headlineFont;
    _statusTitleLabel.adjustsFontForContentSizeCategory = YES;
    _statusTitleLabel.textColor = PlanckTheme.inkPrimary;
    _statusTitleLabel.textAlignment = NSTextAlignmentCenter;
    _statusTitleLabel.numberOfLines = 0;

    _statusDetailLabel = [UILabel new];
    _statusDetailLabel.font = PlanckTheme.bodyFont;
    _statusDetailLabel.adjustsFontForContentSizeCategory = YES;
    _statusDetailLabel.textColor = PlanckTheme.inkSecondary;
    _statusDetailLabel.textAlignment = NSTextAlignmentCenter;
    _statusDetailLabel.numberOfLines = 0;

    _statusAddressLabel = [UILabel new];
    _statusAddressLabel.font = PlanckTheme.monoSubheadlineFont;
    _statusAddressLabel.adjustsFontForContentSizeCategory = YES;
    _statusAddressLabel.textColor = PlanckTheme.inkSecondary;
    _statusAddressLabel.textAlignment = NSTextAlignmentCenter;
    _statusAddressLabel.lineBreakMode = NSLineBreakByTruncatingMiddle;

    _statusPrimaryButton = [PlanckPickerViews makePrimaryButton:@"Try again" target:self action:@selector(statusPrimaryTapped)];
    _statusSecondaryButton = [PlanckPickerViews makeSecondaryButton:@"Pair with PIN" target:self action:@selector(statusSecondaryTapped)];
    _statusTertiaryButton = [PlanckPickerViews makeGhostButton:@"Back to hosts" target:self action:@selector(backTapped)];

    UIStackView *stack = [[UIStackView alloc] initWithArrangedSubviews:@[
        _spinner, _statusIcon, _statusTitleLabel, _statusDetailLabel, _statusAddressLabel,
        _statusPrimaryButton, _statusSecondaryButton, _statusTertiaryButton
    ]];
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 12;
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    [card addSubview:stack];
    [_statusContainer addSubview:card];

    [NSLayoutConstraint activateConstraints:@[
        [card.topAnchor constraintEqualToAnchor:_statusContainer.topAnchor constant:24],
        [card.leadingAnchor constraintEqualToAnchor:_statusContainer.leadingAnchor],
        [card.trailingAnchor constraintEqualToAnchor:_statusContainer.trailingAnchor],
        [card.bottomAnchor constraintEqualToAnchor:_statusContainer.bottomAnchor],
        [stack.topAnchor constraintEqualToAnchor:card.topAnchor constant:28],
        [stack.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:20],
        [stack.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-20],
        [stack.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-22],
    ]];
}

#pragma mark - Blood State Bridge

- (NSData *)readBytesFrom:(uint64_t (*)(uint64_t, uint8_t *, size_t))fn {
    if (!_handle) return nil;
    uint8_t stackBuf[4096];
    uint64_t len = fn(_handle, stackBuf, sizeof stackBuf);
    if (!len) return nil;
    if (len <= sizeof stackBuf) return [NSData dataWithBytes:stackBuf length:(NSUInteger)len];
    NSMutableData *buf = [NSMutableData dataWithLength:(NSUInteger)len];
    uint64_t again = fn(_handle, buf.mutableBytes, buf.length);
    return again <= buf.length ? [buf subdataWithRange:NSMakeRange(0, (NSUInteger)again)] : nil;
}

- (NSDictionary *)readBloodState {
    NSData *json = [self readBytesFrom:planck_ios_picker_state];
    if (!json.length) return @{};
    id obj = [NSJSONSerialization JSONObjectWithData:json options:0 error:nil];
    return [obj isKindOfClass:NSDictionary.class] ? obj : @{};
}

- (void)persistSnapshotIfNeeded:(BOOL)force {
    if (!_handle || !_snapshotURL) return;
    if (!force && ![_state[@"dirty"] boolValue]) return;
    NSData *data = [self readBytesFrom:planck_ios_picker_snapshot];
    if (data.length) [data writeToURL:_snapshotURL atomically:YES];
}

- (void)drainBloodAction {
    if (!_handle) return;
    uint8_t bytes[272];
    uint64_t n = planck_ios_picker_action(_handle, bytes, sizeof bytes);
    if (!n) return;
    if (n == 1) {
        if (self.cancelConnection) self.cancelConnection();
        else [self connectionEnded:nil];
        return;
    }
    const uint8_t *split = n <= sizeof bytes ? memchr(bytes, '\n', (size_t)n) : NULL;
    if (split == bytes) {
        [self runForget:[NSData dataWithBytes:bytes + 1 length:(NSUInteger)(n - 1)]];
        return;
    }
    if (!split || !self.connectHost) {
        [self connectionEnded:@"Couldn’t start the connection."];
        return;
    }
    NSString *address = [[NSString alloc] initWithBytes:bytes length:(NSUInteger)(split - bytes) encoding:NSUTF8StringEncoding];
    NSString *pin = [[NSString alloc] initWithBytes:split + 1 length:(NSUInteger)(n - (uint64_t)(split - bytes) - 1)
                                          encoding:NSUTF8StringEncoding];
    self.connectHost(address ?: @"", pin ?: @"");
}

- (void)runForget:(NSData *)endpoint {
    NSData *dir = [_snapshotURL.URLByDeletingLastPathComponent.path dataUsingEncoding:NSUTF8StringEncoding];
    __weak typeof(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        BOOL removed = planck_ios_forget(dir.bytes, dir.length, endpoint.bytes, endpoint.length);
        dispatch_async(dispatch_get_main_queue(), ^{
            PlanckPickerViewController *selfRef = weakSelf;
            if (selfRef && selfRef.handle && planck_ios_picker_forgotten(selfRef.handle, removed)) {
                [selfRef refreshFromBloodAndDrain:YES];
            }
        });
    });
}

- (void)sendCommand:(NSString *)cmd arg:(NSString *)arg {
    if (!_handle) return;
    NSData *c = [cmd dataUsingEncoding:NSUTF8StringEncoding];
    NSData *a = [(arg ?: @"") dataUsingEncoding:NSUTF8StringEncoding];
    planck_ios_picker_cmd(_handle, c.bytes, c.length, a.bytes, a.length);
    [self refreshFromBloodAndDrain:YES];
}

- (void)refreshFromBloodAndDrain:(BOOL)drain {
    _state = [self readBloodState];
    [self persistSnapshotIfNeeded:NO];
    [self applyState];
    if (drain) [self drainBloodAction];
}

#pragma mark - Rendering

- (void)populateHostList:(UIStackView *)stack hosts:(NSArray<NSDictionary *> *)hosts nearby:(BOOL)isNearby {
    for (UIView *sub in stack.arrangedSubviews.copy) {
        [stack removeArrangedSubview:sub];
        [sub removeFromSuperview];
    }
    __weak typeof(self) weakSelf = self;
    [hosts enumerateObjectsUsingBlock:^(NSDictionary *item, NSUInteger idx, BOOL *stop) {
        (void)stop;
        NSString *name = [item[@"name"] isKindOfClass:NSString.class] ? item[@"name"] : @"";
        NSString *addr = [item[@"address"] isKindOfClass:NSString.class] ? item[@"address"] : @"";
        PlanckHostRowView *row = [[PlanckHostRowView alloc] initWithTitle:name.length ? name : addr
                                                                 subtitle:addr
                                                                badgeText:isNearby ? @"Pair" : nil
                                                               showForget:!isNearby
                                                                hostIndex:idx];
        row.onTap = ^{
            [weakSelf.impact impactOccurred];
            if (isNearby) [weakSelf sendCommand:@"nearby" arg:addr];
            else [weakSelf sendCommand:@"connect" arg:[NSString stringWithFormat:@"%lu", (unsigned long)idx]];
        };
        if (!isNearby) {
            row.onForget = ^{
                [weakSelf.impact impactOccurred];
                [weakSelf sendCommand:@"forget" arg:[NSString stringWithFormat:@"%lu", (unsigned long)idx]];
            };
        }
        [stack addArrangedSubview:row];
    }];
}

- (void)applyState {
    NSString *phase = _state[@"phase"] ?: @"add";
    NSString *address = _state[@"address"] ?: @"";
    NSString *pin = _state[@"pin"] ?: @"";
    NSString *error = _state[@"error"] ?: @"";
    BOOL pairing = [_state[@"pairing"] boolValue];
    NSArray<NSDictionary *> *hosts = [_state[@"hosts"] isKindOfClass:NSArray.class] ? _state[@"hosts"] : @[];
    NSArray<NSDictionary *> *nearby = [_state[@"nearby"] isKindOfClass:NSArray.class] ? _state[@"nearby"] : @[];

    BOOL showAdd = [phase isEqualToString:@"add"];
    BOOL showHosts = [phase isEqualToString:@"hosts"] || [phase isEqualToString:@"confirm_forget"] || [phase isEqualToString:@"forgetting"];
    BOOL showStatus = [phase isEqualToString:@"connecting"] || [phase isEqualToString:@"cancelling"] || [phase isEqualToString:@"failed"];

    _headerAddButton.hidden = ![phase isEqualToString:@"hosts"];
    _addContainer.hidden = !showAdd;
    _hostsContainer.hidden = !showHosts;
    _statusContainer.hidden = !showStatus;
    if (!showAdd) [self.view endEditing:YES];

    if (showAdd) {
        _addTitleLabel.text = hosts.count ? @"Add host" : @"Connect to a host";
        if (![_addressField.text isEqualToString:address]) _addressField.text = address;
        if (![_pinInput.pinText isEqualToString:pin]) _pinInput.pinText = pin;
        _errorBanner.hidden = error.length == 0;
        _errorLabel.text = error;
        _backButton.hidden = hosts.count == 0;
        _nearbyAddSection.hidden = nearby.count == 0;
        if (nearby.count) [self populateHostList:_nearbyAddStack hosts:nearby nearby:YES];
    } else if (showHosts) {
        [self populateHostList:_hostsListStack hosts:hosts nearby:NO];
        _nearbyHostsSection.hidden = nearby.count == 0;
        if (nearby.count) [self populateHostList:_nearbyHostsStack hosts:nearby nearby:YES];
    } else if (showStatus) {
        BOOL failed = [phase isEqualToString:@"failed"];
        BOOL cancelling = [phase isEqualToString:@"cancelling"];
        _statusIcon.hidden = !failed;
        _statusAddressLabel.text = address;
        _statusAddressLabel.hidden = address.length == 0;
        if (failed) {
            [_spinner stopAnimating];
            _statusTitleLabel.text = @"Connection failed";
            _statusDetailLabel.text = error.length ? error : @"Couldn’t connect to the host.";
            _statusDetailLabel.hidden = NO;
            [PlanckPickerViews setButton:_statusPrimaryButton title:@"Try again"];
            _statusPrimaryButton.hidden = NO;
            _statusPrimaryButton.enabled = YES;
            [PlanckPickerViews setButton:_statusSecondaryButton title:@"Pair with PIN"];
            _statusSecondaryButton.hidden = NO;
            _statusSecondaryButton.enabled = YES;
            _statusTertiaryButton.hidden = hosts.count == 0;
        } else {
            [_spinner startAnimating];
            _statusTitleLabel.text = cancelling ? @"Cancelling…" : (pairing ? @"Pairing with host…" : @"Connecting…");
            _statusDetailLabel.hidden = YES;
            _statusPrimaryButton.hidden = YES;
            [PlanckPickerViews setButton:_statusSecondaryButton title:@"Cancel"];
            _statusSecondaryButton.hidden = NO;
            _statusSecondaryButton.enabled = !cancelling;
            _statusTertiaryButton.hidden = YES;
        }
    }

    if ([phase isEqualToString:@"confirm_forget"]) {
        if (!_forgetAlert && !self.presentedViewController) {
            [self presentForgetConfirmationForAddress:address hosts:hosts error:error];
        }
    } else if (_forgetAlert) {
        UIAlertController *alert = _forgetAlert;
        _forgetAlert = nil;
        [alert dismissViewControllerAnimated:YES completion:nil];
    }
}

- (void)presentForgetConfirmationForAddress:(NSString *)address
                                      hosts:(NSArray<NSDictionary *> *)hosts
                                      error:(NSString *)error {
    NSString *display = address;
    for (NSDictionary *h in hosts) {
        if ([h[@"address"] isEqualToString:address]) {
            NSString *name = h[@"name"];
            if (name.length) display = name;
            break;
        }
    }
    NSString *message = error.length
        ? error
        : [NSString stringWithFormat:@"You’ll need a new pairing PIN the next time you connect to %@.", address];
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:[NSString stringWithFormat:@"Forget %@?", display]
                                                                   message:message
                                                            preferredStyle:UIAlertControllerStyleAlert];
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:^(UIAlertAction *a) {
        (void)a;
        weakSelf.forgetAlert = nil;
        [weakSelf sendCommand:@"back" arg:@""];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Forget host" style:UIAlertActionStyleDestructive handler:^(UIAlertAction *a) {
        (void)a;
        weakSelf.forgetAlert = nil;
        [weakSelf sendCommand:@"confirm" arg:@""];
    }]];
    _forgetAlert = alert;
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)refreshDynamicColors {
    self.view.backgroundColor = PlanckTheme.canvas;
    _scrollView.backgroundColor = PlanckTheme.canvas;
    [self refreshAddressFocus];
    [_pinInput refreshAppearance];
    _errorBanner.layer.borderColor = PlanckTheme.crimsonBorder.CGColor;
    [self applyState];
}

- (void)refreshAddressFocus {
    BOOL focused = _addressField.isFirstResponder;
    _addressBox.layer.borderColor = (focused ? PlanckTheme.crimson : PlanckTheme.border).CGColor;
    _addressBox.layer.borderWidth = focused ? 1.5 : 1.0;
}

#pragma mark - Actions & Coordinator Callbacks

- (BOOL)gestureRecognizer:(UIGestureRecognizer *)gestureRecognizer shouldReceiveTouch:(UITouch *)touch {
    (void)gestureRecognizer;
    UIView *v = touch.view;
    if (!v) return YES;
    if ([v isKindOfClass:UIControl.class]) return NO;
    if (_addressBox && [v isDescendantOfView:_addressBox]) return NO;
    if (_pinInput && [v isDescendantOfView:_pinInput]) return NO;
    return YES;
}

- (void)dismissKeyboard { [self.view endEditing:YES]; }
- (void)addressChanged { [self sendCommand:@"edit_address" arg:_addressField.text ?: @""]; }
- (BOOL)textFieldShouldReturn:(UITextField *)textField {
    if (textField == _addressField) { [_pinInput focus]; return NO; }
    return YES;
}
- (void)submitPairTapped { [_impact impactOccurred]; [self.view endEditing:YES]; [self sendCommand:@"submit" arg:@""]; }
- (void)addHostTapped { [_impact impactOccurred]; [self sendCommand:@"add" arg:@""]; }
- (void)backTapped { [self.view endEditing:YES]; [self sendCommand:@"back" arg:@""]; }
- (void)statusPrimaryTapped { [_impact impactOccurred]; [self sendCommand:@"retry" arg:@""]; }
- (void)statusSecondaryTapped {
    NSString *phase = _state[@"phase"] ?: @"";
    [self sendCommand:[phase isEqualToString:@"failed"] ? @"pair_again" : @"cancel" arg:@""];
}

- (void)report:(NSString *)message endpoint:(nullable NSString *)endpoint {
    if (!_handle) return;
    NSData *value = [(message ?: @"") dataUsingEncoding:NSUTF8StringEncoding];
    NSData *remote = [(endpoint ?: @"") dataUsingEncoding:NSUTF8StringEncoding];
    if (!planck_ios_picker_status(_handle, value.bytes, value.length, remote.bytes, remote.length)) return;
    [self refreshFromBloodAndDrain:NO];
    NSString *shownError = _state[@"error"];
    if (shownError.length && !endpoint) {
        UIAccessibilityPostNotification(UIAccessibilityAnnouncementNotification, shownError);
    }
}

- (void)connectedToHost:(NSString *)peerName endpoint:(NSString *)endpoint { [self report:peerName endpoint:endpoint]; }
- (void)connectionEnded:(nullable NSString *)errorMessage { [self report:errorMessage ?: @"" endpoint:nil]; }

@end
