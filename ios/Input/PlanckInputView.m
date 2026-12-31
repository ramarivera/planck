// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import "PlanckInputView.h"
#import <GameController/GameController.h>

// Exported by the app's Blood entry package, forwarding to planck.mobile_input.encode.
extern uint32_t planck_mobile_input(uint32_t op, const float *sample, size_t count,
                                    uint8_t *out, size_t capacity);

enum { PadCount = 4, Move = 4, Scroll, LeftTap, RightTap, DragBegin, DragEnd };
enum { A, B, X, Y, Up, Down, Left, Right, LB, RB, L3, R3, Back, Start, Guide,
       LT, RT, LX, LY, RX, RY, Channels };

static BOOL PlanckIsCapsuleControl(NSInteger tag) {
    return tag == LB || tag == RB || tag == LT || tag == RT || tag == L3 || tag == R3
        || tag == Back || tag == Start || tag == Guide;
}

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
    if (stick) {
        CGFloat radius = self.bounds.size.height / 2;
        CGFloat nub = round(radius * 0.88);
        self.cap.bounds = CGRectMake(0, 0, nub, nub);
        self.cap.layer.cornerRadius = nub / 2;
        CGFloat travel = radius * 0.48 / MAX(1.0, hypot(_displacement.x, _displacement.y));
        self.cap.center = CGPointMake(radius + _displacement.x * travel, radius + _displacement.y * travel);
    } else {
        self.cap.frame = self.bounds;
        self.cap.layer.cornerRadius = self.layer.cornerRadius;
    }
}

- (void)update:(UITouch *)touch {
    self.highlighted = touch != nil;
    self.backgroundColor = touch
        ? [UIColor colorWithRed:0.878 green:0.141 blue:0.243 alpha:0.74]
        : [UIColor colorWithRed:0.05 green:0.05 blue:0.07 alpha:0.38];
    self.layer.borderColor = touch
        ? [UIColor colorWithRed:1.0 green:0.42 blue:0.50 alpha:0.85].CGColor
        : [UIColor colorWithWhite:1.0 alpha:0.28].CGColor;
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
    NSArray *a11y = @[@"A", @"B", @"X", @"Y", @"Up", @"Down", @"Left", @"Right",
                      @"LB", @"RB", @"L3", @"R3", @"Back", @"Start", @"Guide", @"LT", @"RT",
                      @"Left stick", @"Right stick"];
    for (NSUInteger i = 0; i < titles.count; ++i) {
        PlanckPadControl *key = [PlanckPadControl new];
        key.tag = i == LX + 1 ? RX : i;
        key.accessibilityLabel = a11y[i];
        key.cap = [UILabel new];
        key.cap.text = titles[i];
        key.cap.textAlignment = NSTextAlignmentCenter;
        key.cap.font = [UIFont systemFontOfSize:PlanckIsCapsuleControl(key.tag) ? 12 : 14 weight:UIFontWeightSemibold];
        key.cap.textColor = [UIColor colorWithWhite:1.0 alpha:0.92];
        key.cap.clipsToBounds = YES;
        if (key.tag >= LX) key.cap.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.18];
        key.layer.borderWidth = 1.0;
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
    if (w <= 0 || h <= 60) return;

    BOOL portrait = h > w;
    if (portrait) {
        // Pack all controls neatly into the lower letterbox zone below the centered 16:9 desktop
        // with explicit non-overlapping gaps between shoulders, face buttons, and thumbsticks.
        CGFloat padW = MIN(w - 16, 420);
        CGFloat leftEdge = CGRectGetMidX(safe) - padW / 2;
        CGFloat rightEdge = CGRectGetMidX(safe) + padW / 2;
        CGFloat midX = CGRectGetMidX(safe);
        CGFloat maxPadH = MIN(252, MAX(176, h * 0.37));
        CGFloat s = MIN(1.0, MIN(padW / 340.0, maxPadH / 236.0));
        CGFloat baseY = CGRectGetMaxY(safe) - 8;

        CGFloat btnD = round(34 * s);
        CGFloat stickD = round(74 * s);
        CGFloat capW = round(44 * s);
        CGFloat capH = round(24 * s);
        CGFloat dpadStep = round(32 * s);
        CGFloat gap = MAX(10.0, round(12 * s));

        CGFloat lx = leftEdge + stickD * 0.54;
        CGFloat rx = rightEdge - stickD * 0.54;
        CGFloat stickY = baseY - stickD * 0.5 - 2;
        CGFloat downY = stickY - stickD * 0.5 - gap - btnD * 0.5;
        CGFloat midClusterY = downY - dpadStep;
        CGFloat topRowY = midClusterY - dpadStep - btnD * 0.5 - gap - capH * 0.5;
        CGFloat menuY = baseY - capH * 0.5 - 2;

        const CGPoint centers[Channels] = {
            [LT] = {leftEdge + capW * 0.52, topRowY},
            [LB] = {leftEdge + capW * 1.66, topRowY},
            [RB] = {rightEdge - capW * 1.66, topRowY},
            [RT] = {rightEdge - capW * 0.52, topRowY},
            [Up] = {lx, midClusterY - dpadStep},
            [Down] = {lx, downY},
            [Left] = {lx - dpadStep, midClusterY},
            [Right] = {lx + dpadStep, midClusterY},
            [Y] = {rx, midClusterY - dpadStep},
            [A] = {rx, downY},
            [X] = {rx - dpadStep, midClusterY},
            [B] = {rx + dpadStep, midClusterY},
            [LX] = {lx, stickY},
            [RX] = {rx, stickY},
            [L3] = {midX - round(25 * s), stickY - round(18 * s)},
            [R3] = {midX + round(25 * s), stickY - round(18 * s)},
            [Back] = {midX - round(46 * s), menuY},
            [Guide] = {midX, menuY},
            [Start] = {midX + round(46 * s), menuY},
        };
        for (PlanckPadControl *key in _controls) {
            CGSize sz = key.tag >= LX ? CGSizeMake(stickD, stickD)
                : (PlanckIsCapsuleControl(key.tag) ? CGSizeMake(capW, capH) : CGSizeMake(btnD, btnD));
            key.bounds = CGRectMake(0, 0, sz.width, sz.height);
            key.center = centers[key.tag];
        }
        return;
    }

    // Landscape: hug the left and right edges tightly so the center desktop stays wide open.
    CGFloat availableH = h - 52;
    CGFloat s = MIN(1.05, MIN(w / 620.0, availableH / 260.0));
    CGFloat btnD = round(38 * s);
    CGFloat stickD = round(84 * s);
    CGFloat capW = round(48 * s);
    CGFloat capH = round(28 * s);
    CGFloat step = round(36 * s);

    CGFloat leftX = CGRectGetMinX(safe) + round(62 * s);
    CGFloat rightX = CGRectGetMaxX(safe) - round(62 * s);
    CGFloat midX = CGRectGetMidX(safe);
    CGFloat shoulderY = CGRectGetMinY(safe) + round(24 * s);
    CGFloat upperY = CGRectGetMaxY(safe) - round(166 * s);
    CGFloat stickY = CGRectGetMaxY(safe) - round(54 * s);
    CGFloat bottomMenuY = CGRectGetMaxY(safe) - round(20 * s);

    const CGPoint centers[Channels] = {
        [LT] = {CGRectGetMinX(safe) + capW * 0.60, shoulderY},
        [LB] = {CGRectGetMinX(safe) + capW * 1.76, shoulderY},
        [RB] = {CGRectGetMaxX(safe) - 118 - capW * 1.66, shoulderY},
        [RT] = {CGRectGetMaxX(safe) - 118 - capW * 0.50, shoulderY},
        [Up] = {leftX, upperY - step},
        [Down] = {leftX, upperY + step},
        [Left] = {leftX - step, upperY},
        [Right] = {leftX + step, upperY},
        [Y] = {rightX, upperY - step},
        [A] = {rightX, upperY + step},
        [X] = {rightX - step, upperY},
        [B] = {rightX + step, upperY},
        [LX] = {leftX, stickY},
        [RX] = {rightX, stickY},
        [L3] = {leftX + round(76 * s), bottomMenuY},
        [R3] = {rightX - round(76 * s), bottomMenuY},
        [Back] = {midX - round(52 * s), bottomMenuY},
        [Guide] = {midX, bottomMenuY},
        [Start] = {midX + round(52 * s), bottomMenuY},
    };
    for (PlanckPadControl *key in _controls) {
        CGSize sz = key.tag >= LX ? CGSizeMake(stickD, stickD)
            : (PlanckIsCapsuleControl(key.tag) ? CGSizeMake(capW, capH) : CGSizeMake(btnD, btnD));
        key.bounds = CGRectMake(0, 0, sz.width, sz.height);
        key.center = centers[key.tag];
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
            // The Blood session retries the latest report three times, even
            // when the app resigns active and this overlay stops sampling.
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
