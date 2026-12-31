// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <UIKit/UIKit.h>
#import "PlanckCore.h"
#import "Input/PlanckInputView.h"
#import "Picker/PlanckPickerViewController.h"
#import "Video/PlanckVideoView.h"

@interface Stream : UIViewController
@property(nonatomic, strong) PlanckVideoView *video;
@property(nonatomic, strong) PlanckInputView *input;
@property(nonatomic, strong) UIButton *padButton;
@property(nonatomic, strong) NSMutableArray<NSData *> *packets;
@property(nonatomic, weak) PlanckPickerViewController *picker;
@property(nonatomic, copy) NSString *failure;
@property(atomic) BOOL stopping;
@property(nonatomic) uint64_t dialHandle;
@end

static Stream *session(uint64_t context) { return (__bridge Stream *)(void *)context; }

int32_t planck_ios_set_dial(uint64_t context, uint64_t handle) {
    Stream *stream = session(context);
    @synchronized (stream) {
        stream.dialHandle = handle;
        return stream.stopping;
    }
}

int32_t planck_ios_stopped(uint64_t context) {
    Stream *stream = session(context);
    @synchronized (stream) { return stream.stopping && !stream.packets.count; }
}

int32_t planck_ios_next_input(uint64_t context, uint8_t *out, size_t size) {
    Stream *stream = session(context);
    @synchronized (stream) {
        NSData *packet = stream.packets.firstObject;
        if (!packet || packet.length != size) return 0;
        [packet getBytes:out length:size];
        [stream.packets removeObjectAtIndex:0];
        return 1;
    }
}

void planck_ios_audio_stats(uint64_t decoded, uint64_t returned, uint64_t errors, int32_t peak) {
    NSLog(@"Planck audio decoded=%llu returned=%llu errors=%llu peak=%d",
          (unsigned long long)decoded, (unsigned long long)returned, (unsigned long long)errors, peak);
}

static NSString *textFromBytes(const uint8_t *bytes, size_t size) {
    return [[NSString alloc] initWithBytes:bytes length:size encoding:NSUTF8StringEncoding];
}

void planck_ios_connected(uint64_t context, const uint8_t *name, size_t size,
                          const uint8_t *remote, size_t remoteSize,
                          uint16_t width, uint16_t height, uint16_t fps) {
    Stream *stream = session(context);
    NSString *peer = textFromBytes(name, size);
    NSString *endpoint = textFromBytes(remote, remoteSize);
    dispatch_async(dispatch_get_main_queue(), ^{
        if (stream.stopping) return;
        [stream.picker connectedToHost:peer endpoint:endpoint];
        [stream.picker presentViewController:stream animated:NO completion:nil];
        [stream.input start];
        UIApplication.sharedApplication.idleTimerDisabled = YES;
        NSLog(@"Planck negotiated %ux%u at %u fps", width, height, fps);
    });
}

void planck_ios_failure(uint64_t context, const uint8_t *bytes, size_t size) {
    session(context).failure = textFromBytes(bytes, size);
}

@implementation Stream
- (BOOL)prefersStatusBarHidden { return YES; }
- (BOOL)prefersHomeIndicatorAutoHidden { return YES; }
- (void)stop {
    if (self.stopping) return;
    [self.input stop];
    @synchronized (self) {
        self.stopping = YES;
        if (self.dialHandle) planck_ios_cancel(self.dialHandle);
    }
}
- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    self.packets = [NSMutableArray array];
    self.video = [[PlanckVideoView alloc] initWithFrame:self.view.bounds];
    self.video.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [self.view addSubview:self.video];
    self.input = [[PlanckInputView alloc] initWithFrame:self.view.bounds];
    self.input.autoresizingMask = self.video.autoresizingMask;
    __weak Stream *weak = self;
    self.input.sendPacket = ^(NSData *packet) {
        Stream *stream = weak;
        if (!stream || stream.stopping || packet.length != 32) return;
        @synchronized (stream) {
            if (stream.packets.count >= 256) {
                // A stalled connection mustn't replay a backlog or lose a key release.
                [stream.packets removeAllObjects];
                stream.stopping = YES;
                return;
            }
            [stream.packets addObject:packet];
        }
    };
    [self.view addSubview:self.input];
    UIStackView *controls = [UIStackView new];
    controls.spacing = 8;
    controls.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:controls];
    UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [controls.topAnchor constraintEqualToAnchor:safe.topAnchor constant:4],
        [controls.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-12]
    ]];
    for (NSString *symbol in @[@"gamecontroller", @"xmark"]) {
        BOOL pad = [symbol isEqualToString:@"gamecontroller"];
        UIButtonConfiguration *style = UIButtonConfiguration.filledButtonConfiguration;
        style.image = [UIImage systemImageNamed:symbol
            withConfiguration:[UIImageSymbolConfiguration configurationWithPointSize:15 weight:UIImageSymbolWeightSemibold]];
        style.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
        style.baseBackgroundColor = [UIColor colorWithRed:0.05 green:0.05 blue:0.07 alpha:0.62];
        style.baseForegroundColor = UIColor.whiteColor;
        style.background.strokeColor = [UIColor colorWithWhite:1.0 alpha:0.22];
        style.background.strokeWidth = 1.0;
        UIButton *button = [UIButton buttonWithConfiguration:style primaryAction:nil];
        button.accessibilityLabel = pad ? @"Toggle gamepad" : @"Disconnect";
        [button addTarget:self action:pad ? @selector(togglePad) : @selector(stop)
         forControlEvents:UIControlEventTouchUpInside];
        [button.widthAnchor constraintEqualToConstant:44].active = YES;
        [button.heightAnchor constraintEqualToConstant:44].active = YES;
        if (pad) self.padButton = button;
        [controls addArrangedSubview:button];
    }
}
- (void)togglePad {
    BOOL next = !self.input.gamepadVisible;
    self.input.gamepadVisible = next;
    UIButtonConfiguration *cfg = self.padButton.configuration;
    if (cfg) {
        cfg.baseBackgroundColor = next
            ? [UIColor colorWithRed:0.878 green:0.141 blue:0.243 alpha:0.82]
            : [UIColor colorWithRed:0.05 green:0.05 blue:0.07 alpha:0.62];
        cfg.background.strokeColor = next
            ? [UIColor colorWithRed:1.0 green:0.42 blue:0.50 alpha:0.85]
            : [UIColor colorWithWhite:1.0 alpha:0.22];
        self.padButton.configuration = cfg;
    }
}
@end

@interface PlanckScene : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow *window;
@property(nonatomic, strong) Stream *stream;
@end

@implementation PlanckScene
- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session
      options:(UISceneConnectionOptions *)options {
    self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene *)scene];
    PlanckPickerViewController *picker = [PlanckPickerViewController new];
    __weak PlanckScene *weak = self;
    picker.connectHost = ^(NSString *address, NSString *pin) { [weak connect:address pin:pin]; };
    picker.cancelConnection = ^{ [weak.stream stop]; };
    self.window.rootViewController = picker;
    [self.window makeKeyAndVisible];
}
- (void)sceneDidDisconnect:(UIScene *)scene { [self.stream stop]; }
- (void)sceneDidEnterBackground:(UIScene *)scene { [self.stream stop]; }
- (void)connect:(NSString *)address pin:(NSString *)pin {
    if (self.stream) return;
    PlanckPickerViewController *picker = (id)self.window.rootViewController;
    NSError *error = nil;
    NSURL *store = [NSFileManager.defaultManager URLForDirectory:NSApplicationSupportDirectory
        inDomain:NSUserDomainMask appropriateForURL:nil create:YES error:&error];
    if (!store) { [picker connectionEnded:error.localizedDescription]; return; }
    Stream *stream = [Stream new];
    self.stream = stream;
    stream.picker = picker;
    stream.modalPresentationStyle = UIModalPresentationFullScreen;
    [stream loadViewIfNeeded];
    uint64_t video = stream.video.handle;
    if (!video) {
        self.stream = nil;
        [picker connectionEnded:@"Metal is unavailable on this device."];
        return;
    }
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        NSData *target = [address dataUsingEncoding:NSUTF8StringEncoding];
        NSData *code = [pin dataUsingEncoding:NSUTF8StringEncoding];
        NSData *path = [store.path dataUsingEncoding:NSUTF8StringEncoding];
        int32_t result = planck_ios_run((uintptr_t)(__bridge void *)stream, video, target.bytes,
            target.length, code.bytes, code.length, path.bytes, path.length);
        if (blood_last_trap_code() || result <= 0) {
            if (!stream.failure.length) stream.failure = @"Couldn’t open the stream.";
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            BOOL cancelled = stream.stopping;
            [stream stop];
            NSLog(@"Planck video frames=%llu", (unsigned long long)stream.video.presentedFrames);
            [stream.video reset];
            UIApplication.sharedApplication.idleTimerDisabled = NO;
            if (picker.presentedViewController == stream) [picker dismissViewControllerAnimated:NO completion:nil];
            self.stream = nil;
            [picker connectionEnded:cancelled ? nil : stream.failure];
        });
    });
}
@end

@interface PlanckApp : UIResponder <UIApplicationDelegate>
@end
@implementation PlanckApp
- (UISceneConfiguration *)application:(UIApplication *)application
    configurationForConnectingSceneSession:(UISceneSession *)session
    options:(UISceneConnectionOptions *)options {
    UISceneConfiguration *config = [[UISceneConfiguration alloc] initWithName:nil sessionRole:session.role];
    config.delegateClass = PlanckScene.class;
    return config;
}
@end

int main(int argc, char **argv) {
    @autoreleasepool { return UIApplicationMain(argc, argv, nil, NSStringFromClass(PlanckApp.class)); }
}
