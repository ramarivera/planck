// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import "PlanckInputView.h"
#import <GameController/GameController.h>

// Exported by the app's Blood entry package, forwarding to planck.mobile_input.encode.
extern uint32_t planck_mobile_input(uint32_t op, const float *sample, size_t count,
                                    uint8_t *out, size_t capacity);

enum { PadCount = 4, Move = 4, Scroll, LeftTap, RightTap, DragBegin, DragEnd };
enum { A, B, X, Y, Up, Down, Left, Right, LB, RB, L3, R3, Back, Start, Guide,
       LT, RT, LX, LY, RX, RY, Channels };

// Each control owns its finger until release. A stick keeps tracking outside
// its bounds, even while other fingers press buttons or use the trackpad.
@interface PlanckPadControl : UIControl
@property (nonatomic) CGPoint displacement;
@property (nonatomic) UILabel *cap;
@end

@implementation PlanckPadControl
- (void)layoutSubviews {
    [super layoutSubviews];
    self.layer.cornerRadius = self.bounds.size.height / 2;
    BOOL stick = self.tag == LX || self.tag == RX;
    CGFloat radius = self.layer.cornerRadius;
    CGFloat size = stick ? radius : 2 * radius;
    self.cap.bounds = CGRectMake(0, 0, size, size);
    self.cap.layer.cornerRadius = size / 2;
    self.cap.center = CGPointMake(radius, radius);
    if (stick) {
        CGFloat scale = radius / (2 * MAX(1, hypot(_displacement.x, _displacement.y)));
        self.cap.center = CGPointMake(radius + _displacement.x * scale, radius + _displacement.y * scale);
    }
}

- (void)update:(UITouch *)touch {
    self.highlighted = touch != nil;
    self.backgroundColor = touch ? [UIColor colorWithRed:0.1 green:0.55 blue:0.9 alpha:0.65]
                                 : [UIColor colorWithWhite:0 alpha:0.32];
    self.displacement = CGPointZero;
    if (touch && (self.tag == LX || self.tag == RX)) {
        CGPoint p = [touch locationInView:self];
        CGFloat radius = MAX(1, self.bounds.size.width / 2);
        self.displacement = CGPointMake(p.x / radius - 1, p.y / radius - 1);
    }
    [self setNeedsLayout];
    [self sendActionsForControlEvents:UIControlEventValueChanged];
}

- (BOOL)beginTracking:(UITouch *)touch withEvent:(UIEvent *)event {
    [self update:touch];
    return YES;
}
- (BOOL)continueTracking:(UITouch *)touch withEvent:(UIEvent *)event {
    if (self.tag == LX || self.tag == RX) [self update:touch];
    return YES;
}
- (void)endTracking:(UITouch *)touch withEvent:(UIEvent *)event { [self update:nil]; }
- (void)cancelTrackingWithEvent:(UIEvent *)event { [self update:nil]; }
@end

@implementation PlanckInputView {
    UIView *_surface;
    NSArray<PlanckPadControl *> *_controls;
    GCController *_players[PadCount];
    NSData *_last[PadCount];
    NSUInteger _generation[PadCount];
    CGPoint _previous;
    BOOL _started, _active, _dragging;
}

- (instancetype)initWithFrame:(CGRect)frame {
    if (!(self = [super initWithFrame:frame])) return nil;
    self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    self.multipleTouchEnabled = YES;
    self.userInteractionEnabled = NO;
    _surface = [[UIView alloc] initWithFrame:self.bounds];
    _surface.multipleTouchEnabled = YES;
    _surface.autoresizingMask = self.autoresizingMask;
    [self addSubview:_surface];
    for (NSUInteger fingers = 1; fingers <= 2; fingers++) {
        UITapGestureRecognizer *tap = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(tap:)];
        tap.numberOfTouchesRequired = fingers;
        [_surface addGestureRecognizer:tap];
        UIPanGestureRecognizer *pan = [[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(pan:)];
        pan.minimumNumberOfTouches = pan.maximumNumberOfTouches = fingers;
        [_surface addGestureRecognizer:pan];
    }
    UILongPressGestureRecognizer *drag = [[UILongPressGestureRecognizer alloc] initWithTarget:self action:@selector(drag:)];
    drag.minimumPressDuration = 0.35;
    [_surface addGestureRecognizer:drag];

    NSMutableArray *controls = [NSMutableArray array];
    NSArray *titles = @[@"A", @"B", @"X", @"Y", @"▲", @"▼", @"◀", @"▶",
                        @"LB", @"RB", @"L3", @"R3", @"−", @"+", @"⌂", @"LT", @"RT", @"L", @"R"];
    for (NSUInteger i = 0; i < titles.count; ++i) {
        PlanckPadControl *key = [PlanckPadControl new];
        key.tag = i == LX + 1 ? RX : i;
        key.cap = [UILabel new];
        key.cap.text = titles[i];
        key.cap.textAlignment = NSTextAlignmentCenter;
        key.cap.font = [UIFont systemFontOfSize:15 weight:UIFontWeightSemibold];
        key.cap.textColor = UIColor.whiteColor;
        key.cap.clipsToBounds = YES;
        if (key.tag >= LX) key.cap.backgroundColor = [UIColor colorWithWhite:1 alpha:0.28];
        key.layer.borderWidth = 1;
        key.layer.borderColor = [UIColor colorWithWhite:1 alpha:0.65].CGColor;
        [key addSubview:key.cap];
        [key update:nil];
        [key addTarget:self action:@selector(virtualChange) forControlEvents:UIControlEventValueChanged];
        key.hidden = YES;
        [self addSubview:key];
        [controls addObject:key];
    }
    _controls = controls.copy;
    return self;
}

- (void)layoutSubviews {
    [super layoutSubviews];
    CGRect safe = UIEdgeInsetsInsetRect(self.bounds, self.safeAreaInsets);
    CGFloat w = safe.size.width, h = safe.size.height;
    if (w <= 0 || h <= 52) return;
    // Leave the top 52 points for the stream's gamepad and exit buttons.
    CGFloat available = h - 52;
    CGFloat scale = MIN(1.15, MIN(w / 318, available / 268));
    // Keep thumbs near the lower corners. Stack the center row above the
    // controls on narrow displays to avoid covering either stick.
    BOOL narrow = w < 544 * scale;
    if (narrow) scale = MIN(scale, available / 374);
    CGFloat left = 78, right = w / scale - 78, mid = w / scale / 2;
    CGFloat row = narrow ? 344 : 40;
    const CGPoint centers[Channels] = {
        [A] = {right,150}, [B] = {right+46,196}, [X] = {right-46,196}, [Y] = {right,242},
        [Up] = {left,242}, [Down] = {left,150}, [Left] = {left-46,196}, [Right] = {left+46,196},
        [LB] = {left + (narrow ? 25 : 102), narrow ? 290 : 171},
        [RB] = {right - (narrow ? 25 : 102), narrow ? 290 : 171},
        [LT] = {left + (narrow ? -25 : 102), narrow ? 290 : 221},
        [RT] = {right - (narrow ? -25 : 102), narrow ? 290 : 221},
        [L3] = {mid-96,row}, [R3] = {mid+96,row}, [Back] = {mid-48,row}, [Start] = {mid+48,row},
        [Guide] = {mid,row}, [LX] = {left,68}, [RX] = {right,68},
    };
    for (PlanckPadControl *key in _controls) {
        CGPoint p = centers[key.tag];
        CGFloat d = scale * (key.tag >= LX ? 112 : 44);
        key.bounds = CGRectMake(0, 0, d, d);
        key.center = CGPointMake(CGRectGetMinX(safe) + p.x * scale, CGRectGetMaxY(safe) - p.y * scale);
    }
}

- (void)emit:(uint32_t)op sample:(const float *)sample count:(size_t)count {
    if (!_active || !_sendPacket) return;
    uint8_t bytes[64];
    uint32_t n = planck_mobile_input(op, sample, count, bytes, sizeof(bytes));
    for (uint32_t i = 0; i < n; ++i) {
        NSData *packet = [NSData dataWithBytes:bytes + 32 * i length:32];
        if (op < PadCount) {
            if ([_last[op] isEqualToData:packet]) return;
            _last[op] = packet;
            // Match the desktop's three 16 ms resends. Never replay a stale
            // state after another edge, a disconnect, or a new session.
            NSUInteger generation = ++_generation[op];
            __weak PlanckInputView *weakSelf = self;
            for (int repeat = 1; repeat <= 3; repeat++) {
                dispatch_after(dispatch_time(DISPATCH_TIME_NOW, repeat * 16 * NSEC_PER_MSEC),
                               dispatch_get_main_queue(), ^{
                    PlanckInputView *view = weakSelf;
                    if (view && view->_generation[op] == generation && view.sendPacket)
                        view.sendPacket(packet);
                });
            }
        }
        _sendPacket(packet);
    }
}

- (void)tap:(UITapGestureRecognizer *)tap {
    [self emit:tap.numberOfTouchesRequired == 1 ? LeftTap : RightTap sample:NULL count:0];
}

- (void)moveTo:(CGPoint)p scroll:(BOOL)scroll {
    float sample[] = {p.x, p.y, _previous.x, _previous.y};
    _previous = p;
    [self emit:scroll ? Scroll : Move sample:sample count:4];
}

- (void)pan:(UIPanGestureRecognizer *)pan {
    if (pan.state == UIGestureRecognizerStateBegan) _previous = CGPointZero;
    if (pan.state == UIGestureRecognizerStateCancelled || pan.state == UIGestureRecognizerStateFailed) return;
    [self moveTo:[pan translationInView:_surface] scroll:pan.minimumNumberOfTouches == 2];
}

- (void)releaseDrag {
    if (!_dragging) return;
    _dragging = NO;
    [self emit:DragEnd sample:NULL count:0];
}

- (void)drag:(UILongPressGestureRecognizer *)drag {
    if (drag.state == UIGestureRecognizerStateBegan) {
        _previous = [drag locationInView:_surface];
        _dragging = YES;
        [self emit:DragBegin sample:NULL count:0];
    } else if (drag.state == UIGestureRecognizerStateChanged && _dragging) {
        [self moveTo:[drag locationInView:_surface] scroll:NO];
    } else {
        [self releaseDrag];
    }
}

- (void)setGamepadVisible:(BOOL)visible {
    if (_gamepadVisible == visible) return;
    _gamepadVisible = visible;
    for (PlanckPadControl *key in _controls) {
        if (!visible && key.highlighted) [key cancelTrackingWithEvent:nil];
        key.hidden = !visible;
    }
}

- (void)virtualChange { [self snapshot:0]; }

- (void)snapshot:(uint32_t)slot {
    GCExtendedGamepad *pad = _players[slot].extendedGamepad;
    float sample[2 * Channels] = {
        [A] = pad.buttonA.pressed, [B] = pad.buttonB.pressed,
        [X] = pad.buttonX.pressed, [Y] = pad.buttonY.pressed,
        [Up] = pad.dpad.up.pressed, [Down] = pad.dpad.down.pressed,
        [Left] = pad.dpad.left.pressed, [Right] = pad.dpad.right.pressed,
        [LB] = pad.leftShoulder.pressed, [RB] = pad.rightShoulder.pressed,
        [L3] = pad.leftThumbstickButton.pressed, [R3] = pad.rightThumbstickButton.pressed,
        [Back] = pad.buttonOptions.pressed, [Start] = pad.buttonMenu.pressed,
        [Guide] = pad.buttonHome.pressed,
        [LT] = pad.leftTrigger.value, [RT] = pad.rightTrigger.value,
        [LX] = pad.leftThumbstick.xAxis.value, [LY] = pad.leftThumbstick.yAxis.value,
        [RX] = pad.rightThumbstick.xAxis.value, [RY] = pad.rightThumbstick.yAxis.value,
    };
    if (slot == 0 && _gamepadVisible) {
        for (PlanckPadControl *key in _controls) {
            if (!key.highlighted) continue;
            if (key.tag >= LX) {
                sample[Channels + key.tag] = key.displacement.x;
                sample[Channels + key.tag + 1] = key.displacement.y;
            } else {
                sample[Channels + key.tag] = 1;
            }
        }
    }
    [self emit:slot sample:sample count:2 * Channels];
}

- (void)controllersChanged:(NSNotification *)note {
    if (!_active) return;
    NSArray<GCController *> *attached = GCController.controllers;
    for (uint32_t slot = 0; slot < PadCount; slot++) {
        if (!_players[slot] || [attached containsObject:_players[slot]]) continue;
        _players[slot].extendedGamepad.valueChangedHandler = nil;
        _players[slot] = nil;
        [self snapshot:slot];
    }
    for (GCController *controller in attached) {
        GCExtendedGamepad *pad = controller.extendedGamepad;
        if (!pad) continue;
        uint32_t freeSlot = PadCount;
        for (uint32_t i = 0; i < PadCount; i++) {
            if (_players[i] == controller) { freeSlot = PadCount; break; }
            if (!_players[i] && freeSlot == PadCount) freeSlot = i;
        }
        if (freeSlot == PadCount) continue;
        _players[freeSlot] = controller;
        __weak PlanckInputView *weakSelf = self;
        controller.handlerQueue = dispatch_get_main_queue();
        pad.valueChangedHandler = ^(GCExtendedGamepad *source, GCControllerElement *element) {
            (void)element;
            PlanckInputView *view = weakSelf;
            if (view && view->_players[freeSlot].extendedGamepad == source) [view snapshot:freeSlot];
        };
        [self snapshot:freeSlot];
    }
}

- (void)resume:(NSNotification *)note {
    if (!_started || _active) return;
    _active = YES;
    self.userInteractionEnabled = YES;
    [self controllersChanged:nil];
}

- (void)suspend:(NSNotification *)note {
    if (!_active) return;
    self.userInteractionEnabled = NO;
    [self releaseDrag];
    for (PlanckPadControl *key in _controls) {
        if (key.highlighted) [key cancelTrackingWithEvent:nil];
    }
    for (uint32_t i = 0; i < PadCount; ++i) {
        _players[i].extendedGamepad.valueChangedHandler = nil;
        _players[i] = nil;
        if (_last[i]) [self snapshot:i];
        _last[i] = nil;
        _generation[i]++;
    }
    _active = NO;
}

- (void)start {
    if (_started) return;
    _started = YES;
    NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
    [center addObserver:self selector:@selector(controllersChanged:) name:GCControllerDidConnectNotification object:nil];
    [center addObserver:self selector:@selector(controllersChanged:) name:GCControllerDidDisconnectNotification object:nil];
    [center addObserver:self selector:@selector(suspend:) name:UIApplicationWillResignActiveNotification object:nil];
    [center addObserver:self selector:@selector(resume:) name:UIApplicationDidBecomeActiveNotification object:nil];
    if (UIApplication.sharedApplication.applicationState == UIApplicationStateActive) [self resume:nil];
}

- (void)stop {
    _started = NO;
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [self suspend:nil];
}
@end
