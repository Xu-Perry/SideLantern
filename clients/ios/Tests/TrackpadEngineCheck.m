#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <math.h>
#import <stdio.h>

#import "SLTrackpadEngine.h"

@interface SLRecordedTrackpadEvent : NSObject
@property (nonatomic, copy) NSString *kind;
@property (nonatomic) int16_t dx;
@property (nonatomic) int16_t dy;
@property (nonatomic) uint8_t button;
@property (nonatomic) BOOL pressed;
@property (nonatomic) uint16_t keyCode;
@property (nonatomic) uint8_t modifiers;
@property (nonatomic) SLTrackpadHapticType hapticType;
@property (nonatomic) NSTimeInterval timerDelay;
@property (nonatomic) BOOL inertiaActive;
@end

@implementation SLRecordedTrackpadEvent
@end

@interface SLMockTrackpadDelegate : NSObject <SLTrackpadEngineDelegate>
@property (nonatomic, strong) NSMutableArray<SLRecordedTrackpadEvent *> *events;
@property (nonatomic) BOOL longPressTimerScheduled;
@property (nonatomic) NSTimeInterval lastScheduledDelay;
@property (nonatomic) BOOL inertiaActive;
@property (nonatomic) uint8_t pendingClickButton;
@property (nonatomic) NSInteger releasePendingClickCalls;
@property (nonatomic, strong) NSMutableDictionary<NSNumber *, NSNumber *> *keyBalance;
@property (nonatomic, strong) NSMutableDictionary<NSNumber *, NSNumber *> *buttonBalance;
@end

@implementation SLMockTrackpadDelegate

- (instancetype)init {
    self = [super init];
    if (self) {
        _events = [NSMutableArray array];
        _keyBalance = [NSMutableDictionary dictionary];
        _buttonBalance = [NSMutableDictionary dictionary];
    }
    return self;
}

- (void)reset {
    [_events removeAllObjects];
    [_keyBalance removeAllObjects];
    [_buttonBalance removeAllObjects];
    _longPressTimerScheduled = NO;
    _lastScheduledDelay = 0.0;
    _inertiaActive = NO;
    _pendingClickButton = 0;
    _releasePendingClickCalls = 0;
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine sendMouseMoveDeltaX:(int16_t)deltaX deltaY:(int16_t)deltaY {
    (void)engine;
    SLRecordedTrackpadEvent *e = [SLRecordedTrackpadEvent new];
    e.kind = @"move";
    e.dx = deltaX;
    e.dy = deltaY;
    [_events addObject:e];
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine sendMouseButton:(SLTrackpadMouseButton)button pressed:(BOOL)pressed {
    (void)engine;
    SLRecordedTrackpadEvent *e = [SLRecordedTrackpadEvent new];
    e.kind = @"button";
    e.button = button;
    e.pressed = pressed;
    [_events addObject:e];
    NSInteger current = [_buttonBalance[@(button)] integerValue];
    _buttonBalance[@(button)] = @(current + (pressed ? 1 : -1));
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine sendClickButton:(SLTrackpadMouseButton)button {
    (void)engine;
    SLRecordedTrackpadEvent *e = [SLRecordedTrackpadEvent new];
    e.kind = @"click";
    e.button = button;
    [_events addObject:e];
    _pendingClickButton = button;
}

- (void)trackpadEngineReleasePendingClick:(SLTrackpadEngine *)engine {
    (void)engine;
    _releasePendingClickCalls++;
    _pendingClickButton = 0;
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine sendHighResVerticalScroll:(int16_t)scrollAmount {
    (void)engine;
    SLRecordedTrackpadEvent *e = [SLRecordedTrackpadEvent new];
    e.kind = @"vscroll";
    e.dy = scrollAmount;
    [_events addObject:e];
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine sendHighResHorizontalScroll:(int16_t)scrollAmount {
    (void)engine;
    SLRecordedTrackpadEvent *e = [SLRecordedTrackpadEvent new];
    e.kind = @"hscroll";
    e.dx = scrollAmount;
    [_events addObject:e];
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine sendKeyCode:(uint16_t)virtualKeyCode down:(BOOL)down modifiers:(uint8_t)modifiers {
    (void)engine;
    SLRecordedTrackpadEvent *e = [SLRecordedTrackpadEvent new];
    e.kind = @"key";
    e.keyCode = virtualKeyCode;
    e.pressed = down;
    e.modifiers = modifiers;
    [_events addObject:e];
    NSInteger current = [_keyBalance[@(virtualKeyCode)] integerValue];
    _keyBalance[@(virtualKeyCode)] = @(current + (down ? 1 : -1));
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine triggerHapticFeedback:(SLTrackpadHapticType)type {
    (void)engine;
    SLRecordedTrackpadEvent *e = [SLRecordedTrackpadEvent new];
    e.kind = @"haptic";
    e.hapticType = type;
    [_events addObject:e];
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine scheduleLongPressDragAfter:(NSTimeInterval)delay {
    (void)engine;
    _longPressTimerScheduled = YES;
    _lastScheduledDelay = delay;
}

- (void)trackpadEngineCancelLongPressDragTimer:(SLTrackpadEngine *)engine {
    (void)engine;
    _longPressTimerScheduled = NO;
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine setInertiaActive:(BOOL)active {
    (void)engine;
    _inertiaActive = active;
    SLRecordedTrackpadEvent *e = [SLRecordedTrackpadEvent new];
    e.kind = @"inertia";
    e.inertiaActive = active;
    [_events addObject:e];
}

- (BOOL)allKeysBalanced {
    for (NSNumber *val in _keyBalance.allValues) {
        if (val.integerValue != 0) {
            return NO;
        }
    }
    return YES;
}

- (BOOL)allButtonsBalanced {
    for (NSNumber *val in _buttonBalance.allValues) {
        if (val.integerValue != 0) {
            return NO;
        }
    }
    return YES;
}

@end

static void Require(BOOL condition, NSString *message) {
    if (!condition) {
        @throw [NSException exceptionWithName:@"TrackpadEngineCheckFailed" reason:message userInfo:nil];
    }
}

static NSArray<SLRecordedTrackpadEvent *> *EventsOfKind(SLMockTrackpadDelegate *delegate, NSString *kind) {
    NSMutableArray<SLRecordedTrackpadEvent *> *filtered = [NSMutableArray array];
    for (SLRecordedTrackpadEvent *e in delegate.events) {
        if ([e.kind isEqualToString:kind]) {
            [filtered addObject:e];
        }
    }
    return filtered;
}

static void TestPointerAccelerationAndFractionalAccumulator(void) {
    CGFloat g0 = [SLTrackpadEngine pointerAccelerationGainForSpeed:0.0];
    CGFloat gSlow = [SLTrackpadEngine pointerAccelerationGainForSpeed:30.0];
    CGFloat gMed = [SLTrackpadEngine pointerAccelerationGainForSpeed:300.0];
    CGFloat gFast = [SLTrackpadEngine pointerAccelerationGainForSpeed:1100.0];
    CGFloat gVeryFast = [SLTrackpadEngine pointerAccelerationGainForSpeed:2200.0];

    Require(g0 > 0.5 && g0 < 1.0, @"Zero-speed gain should be precise (< 1.0)");
    Require(g0 < gSlow && gSlow < gMed && gMed < gFast && gFast < gVeryFast,
            @"Pointer acceleration curve must be strictly monotonic with speed");
    Require(gVeryFast <= 4.25, @"Pointer acceleration gain must remain bounded");

    // Verify sub-pixel fractional accumulator never drops slow micro-moves to 0.
    SLMockTrackpadDelegate *delegate = [SLMockTrackpadDelegate new];
    SLTrackpadEngine *engine = [[SLTrackpadEngine alloc] initWithConfiguration:nil];
    engine.delegate = delegate;
    CGSize viewSize = CGSizeMake(844.0, 390.0);

    CGPoint p = CGPointMake(200.0, 200.0);
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:1.0];
    for (int i = 1; i <= 10; i++) {
        p.x += 0.3;
        [engine handleTouchesMovedWithActivePoints:&p count:1 viewSize:viewSize timestamp:1.0 + i * 0.05];
    }
    NSArray<SLRecordedTrackpadEvent *> *slowMoves = EventsOfKind(delegate, @"move");
    NSInteger slowTotalX = 0;
    for (SLRecordedTrackpadEvent *e in slowMoves) {
        slowTotalX += e.dx;
    }
    Require(slowTotalX >= 2, @"Sub-pixel slow deltas must accumulate and emit non-zero pointer movement");
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:1.6];

    // Compare total cursor travel for same 60pt physical swipe at slow vs fast speed.
    [delegate reset];
    p = CGPointMake(100.0, 200.0);
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:2.0];
    for (int i = 1; i <= 20; i++) {
        p.x += 3.0;
        [engine handleTouchesMovedWithActivePoints:&p count:1 viewSize:viewSize timestamp:2.0 + i * 0.06]; // 50 pt/s
    }
    NSInteger slowSwipeTotal = 0;
    for (SLRecordedTrackpadEvent *e in EventsOfKind(delegate, @"move")) {
        slowSwipeTotal += e.dx;
    }
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:3.3];

    [delegate reset];
    p = CGPointMake(100.0, 200.0);
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:4.0];
    for (int i = 1; i <= 4; i++) {
        p.x += 15.0;
        [engine handleTouchesMovedWithActivePoints:&p count:1 viewSize:viewSize timestamp:4.0 + i * 0.012]; // 1250 pt/s
    }
    NSInteger fastSwipeTotal = 0;
    for (SLRecordedTrackpadEvent *e in EventsOfKind(delegate, @"move")) {
        fastSwipeTotal += e.dx;
    }
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:4.1];

    Require(fastSwipeTotal > slowSwipeTotal * 3,
            [NSString stringWithFormat:@"Fast swipe (%ld) must travel significantly farther than slow swipe (%ld) for same distance",
             (long)fastSwipeTotal, (long)slowSwipeTotal]);
}

static void TestLongPressDragDeadzoneAndDoubleTapHoldDrag(void) {
    SLMockTrackpadDelegate *delegate = [SLMockTrackpadDelegate new];
    SLTrackpadEngine *engine = [[SLTrackpadEngine alloc] initWithConfiguration:nil];
    engine.delegate = delegate;
    CGSize viewSize = CGSizeMake(844.0, 390.0);

    // 1. Relaxed 10pt deadzone + 380ms long-press drag with haptic + clean lift release.
    CGPoint p = CGPointMake(300.0, 200.0);
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:10.0];
    Require(delegate.longPressTimerScheduled, @"1-finger touch down must schedule long-press drag timer");
    Require(fabs(delegate.lastScheduledDelay - 0.38) < 0.001, @"Long-press drag delay should be 380ms");

    // 8pt wobble stays inside 10pt deadzone -> timer stays armed!
    p = CGPointMake(308.0, 200.0);
    [engine handleTouchesMovedWithActivePoints:&p count:1 viewSize:viewSize timestamp:10.1];
    Require(delegate.longPressTimerScheduled, @"8pt movement must remain inside 10pt deadzone");

    // Long-press fires -> BUTTON_LEFT press + haptic.
    [engine handleLongPressDragTimerFiredAtTimestamp:10.38];
    Require(engine.isLeftButtonDragging, @"Long-press timer must engage left-button drag");
    NSArray<SLRecordedTrackpadEvent *> *buttons = EventsOfKind(delegate, @"button");
    Require(buttons.count == 1 && buttons[0].button == SLTrackpadMouseButtonLeft && buttons[0].pressed,
            @"Long-press drag must emit BUTTON_LEFT press");
    NSArray<SLRecordedTrackpadEvent *> *haptics = EventsOfKind(delegate, @"haptic");
    Require(haptics.count == 1 && haptics[0].hapticType == SLTrackpadHapticDragEngage,
            @"Long-press drag engage must trigger haptic feedback");

    // Lift releases BUTTON_LEFT.
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:10.6];
    Require(!engine.isLeftButtonDragging && [delegate allButtonsBalanced], @"Long-press drag lift must cleanly release BUTTON_LEFT");

    // 2. Movement >= 10pt cancels long-press timer and suppresses tap click.
    [delegate reset];
    p = CGPointMake(300.0, 200.0);
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:11.0];
    p = CGPointMake(312.0, 200.0);
    [engine handleTouchesMovedWithActivePoints:&p count:1 viewSize:viewSize timestamp:11.05];
    Require(!delegate.longPressTimerScheduled, @"Moving >= 10pt must cancel long-press timer");
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:11.1];
    Require(EventsOfKind(delegate, @"click").count == 0, @"Confirmed move must not emit tap click on lift");

    // 3. Double-tap-and-hold drag within 280ms defers haptic until movement or hold threshold and releases on lift.
    [delegate reset];
    p = CGPointMake(250.0, 180.0);
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:12.0];
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:12.06];
    Require(EventsOfKind(delegate, @"click").count == 1 && EventsOfKind(delegate, @"click")[0].button == SLTrackpadMouseButtonLeft,
            @"First tap must send left click");

    // Second tap down 150ms later within 36pt -> drag button engaged, haptic deferred until move/hold!
    CGPoint p2 = CGPointMake(256.0, 184.0);
    [engine handleTouchesBeganWithActivePoints:&p2 count:1 viewSize:viewSize timestamp:12.21];
    Require(engine.isLeftButtonDragging, @"Second tap within 280ms must immediately engage double-tap-and-hold drag");
    Require(delegate.releasePendingClickCalls >= 1 && delegate.pendingClickButton == 0,
            @"Double-tap drag engage must release pending first-tap click first");
    Require(EventsOfKind(delegate, @"haptic").count == 0,
            @"Double-tap down must defer drag haptic so normal double-clicks do not buzz");
    Require(delegate.longPressTimerScheduled, @"Double-tap down must arm deferred hold-haptic timer");

    p2 = CGPointMake(310.0, 220.0);
    [engine handleTouchesMovedWithActivePoints:&p2 count:1 viewSize:viewSize timestamp:12.26];
    Require(EventsOfKind(delegate, @"move").count >= 1, @"Double-tap drag must send cursor motion while button is held");
    Require(EventsOfKind(delegate, @"haptic").count == 1, @"Double-tap drag motion must trigger haptic feedback once");

    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:12.40];
    Require(!engine.isLeftButtonDragging && [delegate allButtonsBalanced],
            @"Double-tap drag lift must cleanly release BUTTON_LEFT");

    // 3b. Quick normal double-click must NOT buzz with drag haptics.
    [delegate reset];
    p = CGPointMake(250.0, 180.0);
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:12.60];
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:12.65];
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:12.75];
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:12.80];
    Require(EventsOfKind(delegate, @"haptic").count == 0, @"Normal double-click must emit zero drag haptics");
    Require([delegate allButtonsBalanced], @"Normal double-click must leave buttons balanced");

    // 3c. Double-tap stationary hold past hold threshold triggers deferred drag haptic once.
    [delegate reset];
    p = CGPointMake(250.0, 180.0);
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:12.90];
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:12.94];
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:13.05];
    Require(EventsOfKind(delegate, @"haptic").count == 0, @"No haptic before hold threshold");
    [engine handleLongPressDragTimerFiredAtTimestamp:13.17];
    Require(EventsOfKind(delegate, @"haptic").count == 1, @"Stationary double-tap hold must trigger deferred drag haptic");
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:13.25];
    Require([delegate allButtonsBalanced], @"Double-tap hold lift must leave buttons balanced");

    // 4. Clean cancel mid-double-tap-drag releases BUTTON_LEFT without leaving stuck button.
    [delegate reset];
    p = CGPointMake(200.0, 200.0);
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:14.0];
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:14.05];
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:14.20];
    Require(engine.isLeftButtonDragging, @"Expected drag engaged before cancel");
    [engine cancelAllInput];
    Require(!engine.isLeftButtonDragging && [delegate allButtonsBalanced],
            @"cancelAllInput mid-drag must cleanly release BUTTON_LEFT");

    // 5. Second tap outside 280ms window does NOT engage double-tap drag.
    [delegate reset];
    p = CGPointMake(200.0, 200.0);
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:15.0];
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:15.05];
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:15.40];
    Require(!engine.isLeftButtonDragging && delegate.longPressTimerScheduled,
            @"Second tap after 280ms must not engage double-tap drag");
    [engine cancelAllInput];
}

static void TestTwoFingerScrollInertiaAndPinch(void) {
    CGSize viewSize = CGSizeMake(844.0, 390.0);

    // 1. Natural scroll (macOS default): drag down (+dy) -> +V, drag right (+dx) -> -H.
    SLTrackpadConfiguration *macConfig = [SLTrackpadConfiguration configurationWithHostPlatform:@"macos"
                                                                            hostThreeFingerDrag:nil
                                                                              hostNaturalScroll:nil
                                                                                       defaults:nil];
    macConfig.scrollDirectionPreference = SLTrackpadScrollDirectionFollowHost;
    Require(macConfig.effectiveNaturalScroll == YES, @"macOS default natural scroll should be YES");

    SLMockTrackpadDelegate *delegate = [SLMockTrackpadDelegate new];
    SLTrackpadEngine *engine = [[SLTrackpadEngine alloc] initWithConfiguration:macConfig];
    engine.delegate = delegate;

    CGPoint pts[2] = { CGPointMake(200, 200), CGPointMake(260, 200) };
    [engine handleTouchesBeganWithActivePoints:pts count:2 viewSize:viewSize timestamp:20.0];
    for (int i = 1; i <= 5; i++) {
        pts[0].x += 5.0; pts[1].x += 5.0;
        pts[0].y += 8.0; pts[1].y += 8.0;
        [engine handleTouchesMovedWithActivePoints:pts count:2 viewSize:viewSize timestamp:20.0 + i * 0.016];
    }
    NSArray<SLRecordedTrackpadEvent *> *vEvents = EventsOfKind(delegate, @"vscroll");
    NSArray<SLRecordedTrackpadEvent *> *hEvents = EventsOfKind(delegate, @"hscroll");
    Require(vEvents.count > 0 && hEvents.count > 0, @"2-finger diagonal scroll must emit both V and H high-res scroll events");
    Require(vEvents[0].dy > 0, @"Natural scroll drag down must emit positive vertical scroll");
    Require(hEvents[0].dx < 0, @"Natural scroll drag right must emit negative horizontal scroll");

    // Lift fast -> inertia activates!
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:2 viewSize:viewSize timestamp:20.09];
    Require(engine.isInertiaActive && delegate.inertiaActive, @"Fast 2-finger scroll lift must activate inertia");

    NSUInteger preInertiaCount = EventsOfKind(delegate, @"vscroll").count;
    int ticks = 0;
    while ([engine tickInertiaWithDeltaTime:0.016] && ticks < 300) {
        ticks++;
    }
    Require(!engine.isInertiaActive && !delegate.inertiaActive, @"Inertia must decay and stop cleanly");
    Require(EventsOfKind(delegate, @"vscroll").count > preInertiaCount, @"Inertia ticks must emit decaying scroll events");
    Require(ticks > 3 && ticks < 200, @"Inertia should decay within a realistic bounded number of frames");

    // Verify next touch down immediately cancels active inertia.
    [delegate reset];
    pts[0] = CGPointMake(200, 200); pts[1] = CGPointMake(260, 200);
    [engine handleTouchesBeganWithActivePoints:pts count:2 viewSize:viewSize timestamp:25.0];
    for (int i = 1; i <= 4; i++) {
        pts[0].y -= 12.0; pts[1].y -= 12.0;
        [engine handleTouchesMovedWithActivePoints:pts count:2 viewSize:viewSize timestamp:25.0 + i * 0.016];
    }
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:2 viewSize:viewSize timestamp:25.07];
    Require(engine.isInertiaActive, @"Expected inertia active before interrupting touch");
    CGPoint interruptPt = CGPointMake(100, 100);
    [engine handleTouchesBeganWithActivePoints:&interruptPt count:1 viewSize:viewSize timestamp:25.10];
    Require(!engine.isInertiaActive && !delegate.inertiaActive, @"Next touch down must immediately cancel inertia");
    [engine cancelAllInput];

    // 2. Traditional scroll (Windows default): flips both V and H signs.
    SLTrackpadConfiguration *winConfig = [SLTrackpadConfiguration configurationWithHostPlatform:@"windows"
                                                                            hostThreeFingerDrag:nil
                                                                              hostNaturalScroll:nil
                                                                                       defaults:nil];
    winConfig.scrollDirectionPreference = SLTrackpadScrollDirectionFollowHost;
    Require(winConfig.effectiveNaturalScroll == NO, @"Windows default natural scroll should be NO");
    engine.configuration = winConfig;
    [delegate reset];

    pts[0] = CGPointMake(200, 200); pts[1] = CGPointMake(260, 200);
    [engine handleTouchesBeganWithActivePoints:pts count:2 viewSize:viewSize timestamp:30.0];
    for (int i = 1; i <= 4; i++) {
        pts[0].x += 5.0; pts[1].x += 5.0;
        pts[0].y += 8.0; pts[1].y += 8.0;
        [engine handleTouchesMovedWithActivePoints:pts count:2 viewSize:viewSize timestamp:30.0 + i * 0.016];
    }
    vEvents = EventsOfKind(delegate, @"vscroll");
    hEvents = EventsOfKind(delegate, @"hscroll");
    Require(vEvents.count > 0 && vEvents[0].dy < 0, @"Traditional scroll drag down must emit negative vertical scroll");
    Require(hEvents.count > 0 && hEvents[0].dx > 0, @"Traditional scroll drag right must emit positive horizontal scroll");
    [engine cancelAllInput];

    // 3. 2-finger tap (staggered lift 2->1->0) -> single right-click, no left click!
    [delegate reset];
    pts[0] = CGPointMake(200, 200); pts[1] = CGPointMake(260, 200);
    [engine handleTouchesBeganWithActivePoints:pts count:2 viewSize:viewSize timestamp:31.0];
    [engine handleTouchesEndedWithRemainingPoints:&pts[1] count:1 liftedCount:1 viewSize:viewSize timestamp:31.05];
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:31.07];
    NSArray<SLRecordedTrackpadEvent *> *clicks = EventsOfKind(delegate, @"click");
    Require(clicks.count == 1 && clicks[0].button == SLTrackpadMouseButtonRight,
            @"2-finger tap with staggered lift must emit exactly one BUTTON_RIGHT click");

    // 4. Pinch-to-zoom on macOS: spreads symmetrically -> Cmd + = (zero scroll events!), pinch in -> Cmd + -.
    engine.configuration = macConfig;
    [delegate reset];
    pts[0] = CGPointMake(300, 200); pts[1] = CGPointMake(360, 200); // dist = 60
    [engine handleTouchesBeganWithActivePoints:pts count:2 viewSize:viewSize timestamp:32.0];
    // Spread by +34pt total (dist = 94, centroid unchanged at (330, 200)) -> 1 zoom-in step (28pt step)
    pts[0] = CGPointMake(283, 200); pts[1] = CGPointMake(377, 200);
    [engine handleTouchesMovedWithActivePoints:pts count:2 viewSize:viewSize timestamp:32.05];
    Require(EventsOfKind(delegate, @"vscroll").count == 0 && EventsOfKind(delegate, @"hscroll").count == 0,
            @"Pinch-to-zoom must not leak 2-finger scroll events");
    NSArray<SLRecordedTrackpadEvent *> *macPinchKeys = EventsOfKind(delegate, @"key");
    Require(macPinchKeys.count == 4, @"macOS pinch-out step must emit Meta DOWN, '=' DOWN, '=' UP, Meta UP");
    Require(macPinchKeys[0].keyCode == SLTrackpadVKLeftWin && macPinchKeys[0].pressed, @"Expected Meta DOWN");
    Require(macPinchKeys[1].keyCode == SLTrackpadVKEqual && macPinchKeys[1].pressed && (macPinchKeys[1].modifiers & SLTrackpadModifierMeta),
            @"Expected Cmd+= DOWN");
    Require(macPinchKeys[2].keyCode == SLTrackpadVKEqual && !macPinchKeys[2].pressed, @"Expected Cmd+= UP");
    Require(macPinchKeys[3].keyCode == SLTrackpadVKLeftWin && !macPinchKeys[3].pressed, @"Expected Meta UP");
    Require([delegate allKeysBalanced] && engine.heldModifierCount == 0, @"macOS pinch-out must leave zero stuck modifiers");

    // Pinch inward by -40pt -> Cmd + -
    [delegate reset];
    pts[0] = CGPointMake(303, 200); pts[1] = CGPointMake(357, 200);
    [engine handleTouchesMovedWithActivePoints:pts count:2 viewSize:viewSize timestamp:32.10];
    macPinchKeys = EventsOfKind(delegate, @"key");
    Require(macPinchKeys.count == 4 && macPinchKeys[1].keyCode == SLTrackpadVKMinus,
            @"macOS pinch-in step must emit Cmd+-");
    Require([delegate allKeysBalanced] && engine.heldModifierCount == 0, @"macOS pinch-in must leave zero stuck modifiers");
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:2 viewSize:viewSize timestamp:32.15];

    // 5. Pinch-to-zoom on Windows: Ctrl + high-res vertical scroll (+/-120) with balanced Ctrl!
    engine.configuration = winConfig;
    [delegate reset];
    pts[0] = CGPointMake(300, 200); pts[1] = CGPointMake(360, 200);
    [engine handleTouchesBeganWithActivePoints:pts count:2 viewSize:viewSize timestamp:33.0];
    pts[0] = CGPointMake(283, 200); pts[1] = CGPointMake(377, 200); // +34pt -> 1 zoom-in step
    [engine handleTouchesMovedWithActivePoints:pts count:2 viewSize:viewSize timestamp:33.05];
    NSArray<SLRecordedTrackpadEvent *> *winZoomScrolls = EventsOfKind(delegate, @"vscroll");
    NSArray<SLRecordedTrackpadEvent *> *winZoomKeys = EventsOfKind(delegate, @"key");
    Require(winZoomScrolls.count == 1 && winZoomScrolls[0].dy > 0, @"Windows pinch-out must send positive Ctrl+scroll");
    Require(winZoomKeys.count == 2 && winZoomKeys[0].keyCode == SLTrackpadVKLeftControl && winZoomKeys[0].pressed && !winZoomKeys[1].pressed,
            @"Windows pinch-out must bracket scroll with Ctrl DOWN / Ctrl UP");
    Require([delegate allKeysBalanced] && engine.heldModifierCount == 0, @"Windows pinch must leave zero stuck modifiers");
    [engine cancelAllInput];
}

static void AssertSingleChord(SLMockTrackpadDelegate *delegate,
                              SLTrackpadEngine *engine,
                              uint16_t expectedMainKey,
                              SLTrackpadModifierFlags expectedModifiers,
                              NSString *label) {
    NSArray<SLRecordedTrackpadEvent *> *keys = EventsOfKind(delegate, @"key");
    BOOL sawMainDown = NO;
    BOOL sawMainUp = NO;
    for (SLRecordedTrackpadEvent *e in keys) {
        if (e.keyCode == expectedMainKey) {
            if (e.pressed && e.modifiers == expectedModifiers) {
                sawMainDown = YES;
            } else if (!e.pressed) {
                sawMainUp = YES;
            }
        }
    }
    Require(sawMainDown && sawMainUp, [NSString stringWithFormat:@"%@ did not emit expected key chord (vk=0x%X mod=0x%X)",
                                       label, expectedMainKey, expectedModifiers]);
    Require([delegate allKeysBalanced] && engine.heldModifierCount == 0,
            [NSString stringWithFormat:@"%@ left stuck modifier keys", label]);
    Require(EventsOfKind(delegate, @"haptic").count == 1,
            [NSString stringWithFormat:@"%@ must emit single haptic pulse", label]);
}

static void RunSwipeTest(SLTrackpadEngine *engine,
                         SLMockTrackpadDelegate *delegate,
                         NSUInteger fingerCount,
                         CGFloat dx,
                         CGFloat dy,
                         uint16_t expectedMainKey,
                         SLTrackpadModifierFlags expectedModifiers,
                         NSString *label) {
    [delegate reset];
    CGSize viewSize = CGSizeMake(844.0, 390.0);
    CGPoint pts[4];
    for (NSUInteger i = 0; i < fingerCount; i++) {
        pts[i] = CGPointMake(200.0 + i * 35.0, 200.0);
    }
    [engine handleTouchesBeganWithActivePoints:pts count:fingerCount viewSize:viewSize timestamp:50.0];
    // Move past 45pt threshold
    for (NSUInteger i = 0; i < fingerCount; i++) {
        pts[i].x += dx;
        pts[i].y += dy;
    }
    [engine handleTouchesMovedWithActivePoints:pts count:fingerCount viewSize:viewSize timestamp:50.08];
    // Additional movement must NOT double-fire
    for (NSUInteger i = 0; i < fingerCount; i++) {
        pts[i].x += dx;
        pts[i].y += dy;
    }
    [engine handleTouchesMovedWithActivePoints:pts count:fingerCount viewSize:viewSize timestamp:50.14];
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:fingerCount viewSize:viewSize timestamp:50.20];

    AssertSingleChord(delegate, engine, expectedMainKey, expectedModifiers, label);
}

static void TestThreeAndFourFingerGestures(void) {
    CGSize viewSize = CGSizeMake(844.0, 390.0);
    SLMockTrackpadDelegate *delegate = [SLMockTrackpadDelegate new];

    // 1. 3-finger tap -> middle click in system_gestures mode (staggered lift 3->2->1->0)
    SLTrackpadConfiguration *macSystemConfig = [SLTrackpadConfiguration configurationWithHostPlatform:@"macos"
                                                                                  hostThreeFingerDrag:@NO
                                                                                    hostNaturalScroll:@YES
                                                                                             defaults:nil];
    macSystemConfig.threeFingerGesturePreference = SLTrackpadThreeFingerGestureFollowHost;
    SLTrackpadEngine *engine = [[SLTrackpadEngine alloc] initWithConfiguration:macSystemConfig];
    engine.delegate = delegate;

    CGPoint pts[3] = { CGPointMake(200, 200), CGPointMake(240, 200), CGPointMake(280, 200) };
    [engine handleTouchesBeganWithActivePoints:pts count:3 viewSize:viewSize timestamp:40.0];
    [engine handleTouchesEndedWithRemainingPoints:&pts[1] count:2 liftedCount:1 viewSize:viewSize timestamp:40.08];
    [engine handleTouchesEndedWithRemainingPoints:&pts[2] count:1 liftedCount:1 viewSize:viewSize timestamp:40.09];
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:40.10];
    NSArray<SLRecordedTrackpadEvent *> *clicks = EventsOfKind(delegate, @"click");
    Require(clicks.count == 1 && clicks[0].button == SLTrackpadMouseButtonMiddle,
            @"3-finger tap must emit exactly one BUTTON_MIDDLE click");

    // 2. macOS 3-finger system gestures: Left->Ctrl+Right, Right->Ctrl+Left, Up->Ctrl+Up, Down->Ctrl+Down.
    RunSwipeTest(engine, delegate, 3, -60, 0, SLTrackpadVKRightArrow, SLTrackpadModifierCtrl, @"macOS 3-finger swipe left");
    RunSwipeTest(engine, delegate, 3, +60, 0, SLTrackpadVKLeftArrow, SLTrackpadModifierCtrl, @"macOS 3-finger swipe right");
    RunSwipeTest(engine, delegate, 3, 0, -60, SLTrackpadVKUpArrow, SLTrackpadModifierCtrl, @"macOS 3-finger swipe up");
    RunSwipeTest(engine, delegate, 3, 0, +60, SLTrackpadVKDownArrow, SLTrackpadModifierCtrl, @"macOS 3-finger swipe down");

    // 3. Windows 3-finger system gestures: Left->Ctrl+Win+Right, Right->Ctrl+Win+Left, Up->Win+Tab, Down->Win+D.
    SLTrackpadConfiguration *winSystemConfig = [SLTrackpadConfiguration configurationWithHostPlatform:@"windows"
                                                                                  hostThreeFingerDrag:@NO
                                                                                    hostNaturalScroll:@NO
                                                                                             defaults:nil];
    winSystemConfig.threeFingerGesturePreference = SLTrackpadThreeFingerGestureFollowHost;
    engine.configuration = winSystemConfig;

    RunSwipeTest(engine, delegate, 3, -60, 0, SLTrackpadVKRightArrow, SLTrackpadModifierCtrl | SLTrackpadModifierMeta, @"Windows 3-finger swipe left");
    RunSwipeTest(engine, delegate, 3, +60, 0, SLTrackpadVKLeftArrow, SLTrackpadModifierCtrl | SLTrackpadModifierMeta, @"Windows 3-finger swipe right");
    RunSwipeTest(engine, delegate, 3, 0, -60, SLTrackpadVKTab, SLTrackpadModifierMeta, @"Windows 3-finger swipe up");
    RunSwipeTest(engine, delegate, 3, 0, +60, SLTrackpadVKKeyD, SLTrackpadModifierMeta, @"Windows 3-finger swipe down");

    // 4. Effective three_finger_drag mode: 3-finger tap STILL middle-clicks, 3-finger move drags, 4-finger swipes trigger system gestures!
    SLTrackpadConfiguration *macDragConfig = [SLTrackpadConfiguration configurationWithHostPlatform:@"macos"
                                                                                hostThreeFingerDrag:@YES
                                                                                  hostNaturalScroll:@YES
                                                                                           defaults:nil];
    macDragConfig.threeFingerGesturePreference = SLTrackpadThreeFingerGestureFollowHost;
    Require(macDragConfig.effectiveThreeFingerMode == SLTrackpadEffectiveThreeFingerDrag,
            @"HostThreeFingerDrag=YES with follow_host must enable three-finger drag");
    engine.configuration = macDragConfig;

    // 3-finger tap still middle-clicks in drag mode
    [delegate reset];
    [engine handleTouchesBeganWithActivePoints:pts count:3 viewSize:viewSize timestamp:60.0];
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:3 viewSize:viewSize timestamp:60.08];
    clicks = EventsOfKind(delegate, @"click");
    Require(clicks.count == 1 && clicks[0].button == SLTrackpadMouseButtonMiddle,
            @"3-finger tap must still middle-click in three-finger drag mode");

    // 3-finger move engages BUTTON_LEFT drag + cursor movement + clean release on staggered lift!
    [delegate reset];
    CGPoint dragPts[3] = { CGPointMake(200, 200), CGPointMake(240, 200), CGPointMake(280, 200) };
    [engine handleTouchesBeganWithActivePoints:dragPts count:3 viewSize:viewSize timestamp:61.0];
    for (int i = 0; i < 3; i++) {
        dragPts[i].x += 18.0;
        dragPts[i].y += 10.0;
    }
    [engine handleTouchesMovedWithActivePoints:dragPts count:3 viewSize:viewSize timestamp:61.04];
    Require(engine.isThreeFingerDragging && engine.isLeftButtonDragging, @"3-finger move past threshold must engage 3-finger drag");
    Require(EventsOfKind(delegate, @"move").count >= 1, @"3-finger drag must emit mouse movement");
    Require(EventsOfKind(delegate, @"haptic").count == 1, @"3-finger drag engage must trigger haptic feedback");

    // Staggered lift 3->2->1->0 releases BUTTON_LEFT cleanly with zero extra clicks
    [engine handleTouchesEndedWithRemainingPoints:&dragPts[1] count:2 liftedCount:1 viewSize:viewSize timestamp:61.10];
    Require(!engine.isLeftButtonDragging && !engine.isThreeFingerDragging && [delegate allButtonsBalanced],
            @"Dropping below 3 fingers must cleanly release 3-finger drag");
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:2 viewSize:viewSize timestamp:61.12];
    Require(EventsOfKind(delegate, @"click").count == 0, @"Releasing 3-finger drag must not emit spurious clicks");

    // Cancel mid-3-finger-drag releases BUTTON_LEFT cleanly
    [delegate reset];
    [engine handleTouchesBeganWithActivePoints:dragPts count:3 viewSize:viewSize timestamp:62.0];
    for (int i = 0; i < 3; i++) { dragPts[i].x += 15.0; }
    [engine handleTouchesMovedWithActivePoints:dragPts count:3 viewSize:viewSize timestamp:62.04];
    Require(engine.isThreeFingerDragging, @"Expected 3-finger drag before cancel");
    [engine cancelAllInput];
    Require(!engine.isThreeFingerDragging && !engine.isLeftButtonDragging && [delegate allButtonsBalanced],
            @"cancelAllInput mid-3-finger-drag must cleanly release BUTTON_LEFT");

    // 4-finger swipe triggers macOS system gestures while in 3-finger drag mode!
    RunSwipeTest(engine, delegate, 4, -60, 0, SLTrackpadVKRightArrow, SLTrackpadModifierCtrl, @"macOS 4-finger swipe left in drag mode");
    RunSwipeTest(engine, delegate, 4, 0, -60, SLTrackpadVKUpArrow, SLTrackpadModifierCtrl, @"macOS 4-finger swipe up in drag mode");

    // And 4-finger swipe on Windows in drag mode!
    SLTrackpadConfiguration *winDragConfig = [SLTrackpadConfiguration configurationWithHostPlatform:@"windows"
                                                                                hostThreeFingerDrag:nil
                                                                                  hostNaturalScroll:nil
                                                                                           defaults:nil];
    winDragConfig.threeFingerGesturePreference = SLTrackpadThreeFingerGestureDrag;
    engine.configuration = winDragConfig;
    RunSwipeTest(engine, delegate, 4, 0, +60, SLTrackpadVKKeyD, SLTrackpadModifierMeta, @"Windows 4-finger swipe down in drag mode");
}

static void TestHostPreferenceResolutionAndMacOSNativeFallback(void) {
    // 1. Optional XML bool parsing
    Require([SLTrackpadParseOptionalBoolTag(@"1") isEqualToNumber:@YES], @"'1' must parse to @YES");
    Require([SLTrackpadParseOptionalBoolTag(@" 0 ") isEqualToNumber:@NO], @"' 0 ' must parse to @NO");
    Require([SLTrackpadParseOptionalBoolTag(@"true") isEqualToNumber:@YES], @"'true' must parse to @YES");
    Require([SLTrackpadParseOptionalBoolTag(@"false") isEqualToNumber:@NO], @"'false' must parse to @NO");
    Require(SLTrackpadParseOptionalBoolTag(@"") == nil, @"Empty string must parse to nil");
    Require(SLTrackpadParseOptionalBoolTag(nil) == nil, @"nil must parse to nil");
    Require(SLTrackpadParseOptionalBoolTag(@"unknown") == nil, @"Invalid value must parse to nil");

    // 2. NSUserDefaults persistence in an isolated suite
    NSString *suiteName = [NSString stringWithFormat:@"com.sidelantern.trackpad.test.%@", NSUUID.UUID.UUIDString];
    NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:suiteName];
    @try {
        Require(SLTrackpadLoadThreeFingerGesturePreference(defaults) == SLTrackpadThreeFingerGestureFollowHost,
                @"Default 3-finger gesture pref must be follow_host");
        Require(SLTrackpadLoadScrollDirectionPreference(defaults) == SLTrackpadScrollDirectionFollowHost,
                @"Default scroll direction pref must be follow_host");

        // Follow host with older hosts (nil advertised values) -> OS defaults
        SLTrackpadConfiguration *oldMac = [SLTrackpadConfiguration configurationWithHostPlatform:@"macOS"
                                                                             hostThreeFingerDrag:nil
                                                                               hostNaturalScroll:nil
                                                                                        defaults:defaults];
        Require(oldMac.effectiveNaturalScroll == YES, @"Older macOS host must default to natural scroll YES");
        Require(oldMac.effectiveThreeFingerMode == SLTrackpadEffectiveThreeFingerSystemGestures,
                @"Older macOS host must default to three-finger drag OFF");

        SLTrackpadConfiguration *oldWin = [SLTrackpadConfiguration configurationWithHostPlatform:@"windows"
                                                                             hostThreeFingerDrag:nil
                                                                               hostNaturalScroll:nil
                                                                                        defaults:defaults];
        Require(oldWin.effectiveNaturalScroll == NO, @"Older Windows host must default to natural scroll NO");
        Require(oldWin.effectiveThreeFingerMode == SLTrackpadEffectiveThreeFingerSystemGestures,
                @"Older Windows host must default to three-finger drag OFF");

        // Follow host with advertised host metadata
        SLTrackpadConfiguration *advertisedMac = [SLTrackpadConfiguration configurationWithHostPlatform:@"macos"
                                                                                    hostThreeFingerDrag:@YES
                                                                                      hostNaturalScroll:@NO
                                                                                               defaults:defaults];
        Require(advertisedMac.effectiveNaturalScroll == NO, @"follow_host must honor HostNaturalScroll=0 on macOS");
        Require(advertisedMac.effectiveThreeFingerMode == SLTrackpadEffectiveThreeFingerDrag,
                @"follow_host must honor HostTrackpadThreeFingerDrag=1 on macOS");

        // Manual overrides beat host metadata
        SLTrackpadSaveThreeFingerGesturePreference(SLTrackpadThreeFingerGestureSystemGestures, defaults);
        SLTrackpadSaveScrollDirectionPreference(SLTrackpadScrollDirectionNatural, defaults);
        SLTrackpadConfiguration *overridden = [SLTrackpadConfiguration configurationWithHostPlatform:@"windows"
                                                                                 hostThreeFingerDrag:@YES
                                                                                   hostNaturalScroll:@NO
                                                                                            defaults:defaults];
        Require(overridden.effectiveThreeFingerMode == SLTrackpadEffectiveThreeFingerSystemGestures,
                @"Manual SystemGestures override must beat host advertised drag=1");
        Require(overridden.effectiveNaturalScroll == YES,
                @"Manual Natural override must beat host advertised naturalScroll=0");

        // 3. macOS Native Multi-Touch hiding & session fallback without mutating saved global pref
        Require(!SLTouchModeIsNativeSupportedForHostPlatform(@"macos"), @"macOS must hide Native Multi-Touch");
        Require(!SLTouchModeIsNativeSupportedForHostPlatform(@"MacOS"), @"Case-insensitive macOS must hide Native Multi-Touch");
        Require(SLTouchModeIsNativeSupportedForHostPlatform(@"windows"), @"Windows must allow Native Multi-Touch");
        Require(SLTouchModeIsNativeSupportedForHostPlatform(nil), @"Unknown/nil host must allow Native Multi-Touch");

        [defaults setInteger:2 forKey:@"SideLantern.TouchMode"];
        BOOL didFallback = NO;
        NSInteger macEffective = SLEffectiveTouchModeValueForHostPlatform([defaults integerForKey:@"SideLantern.TouchMode"],
                                                                          @"macos",
                                                                          &didFallback);
        Require(macEffective == 0 && didFallback, @"Saved Native Multi-Touch on macOS must fall back to Trackpad (0)");
        Require([defaults integerForKey:@"SideLantern.TouchMode"] == 2,
                @"Session fallback on macOS MUST NOT overwrite saved global TouchModeNative preference");

        // Connecting back to Windows still gets Native Multi-Touch (2)!
        BOOL winFallback = YES;
        NSInteger winEffective = SLEffectiveTouchModeValueForHostPlatform([defaults integerForKey:@"SideLantern.TouchMode"],
                                                                          @"windows",
                                                                          &winFallback);
        Require(winEffective == 2 && !winFallback,
                @"Connecting back to Windows must preserve saved Native Multi-Touch (2)");

        // Touchscreen (1) on macOS remains Touchscreen (1) without fallback
        BOOL absFallback = YES;
        NSInteger macAbs = SLEffectiveTouchModeValueForHostPlatform(1, @"macos", &absFallback);
        Require(macAbs == 1 && !absFallback, @"Touchscreen mode on macOS must not fall back");
    } @finally {
        [defaults removePersistentDomainForName:suiteName];
    }
}

static void TestStaggeredLiftSuppressionAndTwoFingerReset(void) {
    CGSize viewSize = CGSizeMake(844.0, 390.0);
    SLMockTrackpadDelegate *delegate = [SLMockTrackpadDelegate new];

    // 1. Simultaneous 3-finger landing -> 25pt aborted swipe -> staggered 3->2->1->0 lift:
    //    must produce zero scroll jump, zero inertia, zero click, and zero cursor move.
    SLTrackpadConfiguration *macSystemConfig = [SLTrackpadConfiguration configurationWithHostPlatform:@"macos"
                                                                                  hostThreeFingerDrag:@NO
                                                                                    hostNaturalScroll:@YES
                                                                                             defaults:nil];
    macSystemConfig.threeFingerGesturePreference = SLTrackpadThreeFingerGestureFollowHost;
    SLTrackpadEngine *engine = [[SLTrackpadEngine alloc] initWithConfiguration:macSystemConfig];
    engine.delegate = delegate;

    CGPoint pts3[3] = { CGPointMake(300, 200), CGPointMake(340, 200), CGPointMake(380, 200) };
    [engine handleTouchesBeganWithActivePoints:pts3 count:3 viewSize:viewSize timestamp:100.0];
    for (int i = 0; i < 3; i++) {
        pts3[i].x += 25.0; // > 16pt tap slop, < 45pt swipe threshold (aborted swipe)
    }
    [engine handleTouchesMovedWithActivePoints:pts3 count:3 viewSize:viewSize timestamp:100.04];

    // Lift 1st finger (3 -> 2), then wiggle remaining 2 fingers.
    [engine handleTouchesEndedWithRemainingPoints:&pts3[1] count:2 liftedCount:1 viewSize:viewSize timestamp:100.06];
    CGPoint rem2[2] = { CGPointMake(pts3[1].x + 20.0, pts3[1].y + 20.0), CGPointMake(pts3[2].x + 20.0, pts3[2].y + 20.0) };
    [engine handleTouchesMovedWithActivePoints:rem2 count:2 viewSize:viewSize timestamp:100.08];

    // Lift 2nd finger (2 -> 1), then wiggle remaining 1 finger, then lift last finger (1 -> 0).
    [engine handleTouchesEndedWithRemainingPoints:&rem2[1] count:1 liftedCount:1 viewSize:viewSize timestamp:100.10];
    CGPoint rem1 = CGPointMake(rem2[1].x + 25.0, rem2[1].y + 15.0);
    [engine handleTouchesMovedWithActivePoints:&rem1 count:1 viewSize:viewSize timestamp:100.12];
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:100.14];

    Require(EventsOfKind(delegate, @"vscroll").count == 0 && EventsOfKind(delegate, @"hscroll").count == 0,
            @"Aborted 3-finger swipe staggered 3->2->1 lift must emit zero scroll events");
    Require(!engine.isInertiaActive && !delegate.inertiaActive,
            @"Aborted 3-finger swipe staggered lift must never start inertia");
    Require(EventsOfKind(delegate, @"click").count == 0,
            @"Aborted 3-finger swipe staggered lift must emit zero clicks");
    Require(EventsOfKind(delegate, @"move").count == 0,
            @"Aborted 3-finger swipe staggered lift must emit zero cursor moves");

    // 2. Simultaneous 4-finger landing -> staggered 4->3->2->1->0 lift in 3-finger drag mode:
    //    must never trigger spurious 3-finger drag, scroll, cursor move, or click.
    SLTrackpadConfiguration *macDragConfig = [SLTrackpadConfiguration configurationWithHostPlatform:@"macos"
                                                                                hostThreeFingerDrag:@YES
                                                                                  hostNaturalScroll:@YES
                                                                                           defaults:nil];
    macDragConfig.threeFingerGesturePreference = SLTrackpadThreeFingerGestureFollowHost;
    engine.configuration = macDragConfig;
    [delegate reset];

    CGPoint pts4[4] = {
        CGPointMake(200, 200), CGPointMake(240, 200),
        CGPointMake(280, 200), CGPointMake(320, 200)
    };
    [engine handleTouchesBeganWithActivePoints:pts4 count:4 viewSize:viewSize timestamp:110.0];
    // Lift 4 -> 3, move remaining 3 fingers past 3-finger drag threshold
    [engine handleTouchesEndedWithRemainingPoints:&pts4[1] count:3 liftedCount:1 viewSize:viewSize timestamp:110.03];
    CGPoint rem3[3] = {
        CGPointMake(pts4[1].x + 25.0, pts4[1].y + 15.0),
        CGPointMake(pts4[2].x + 25.0, pts4[2].y + 15.0),
        CGPointMake(pts4[3].x + 25.0, pts4[3].y + 15.0)
    };
    [engine handleTouchesMovedWithActivePoints:rem3 count:3 viewSize:viewSize timestamp:110.05];
    // Lift 3 -> 2, move remaining 2 fingers
    [engine handleTouchesEndedWithRemainingPoints:&rem3[1] count:2 liftedCount:1 viewSize:viewSize timestamp:110.07];
    CGPoint rem4_2[2] = {
        CGPointMake(rem3[1].x + 20.0, rem3[1].y + 20.0),
        CGPointMake(rem3[2].x + 20.0, rem3[2].y + 20.0)
    };
    [engine handleTouchesMovedWithActivePoints:rem4_2 count:2 viewSize:viewSize timestamp:110.09];
    // Lift 2 -> 1 -> 0
    [engine handleTouchesEndedWithRemainingPoints:&rem4_2[1] count:1 liftedCount:1 viewSize:viewSize timestamp:110.11];
    CGPoint rem4_1 = CGPointMake(rem4_2[1].x + 20.0, rem4_2[1].y + 10.0);
    [engine handleTouchesMovedWithActivePoints:&rem4_1 count:1 viewSize:viewSize timestamp:110.13];
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:110.15];

    Require(!engine.isThreeFingerDragging && !engine.isLeftButtonDragging,
            @"4->3->2->1 staggered lift must never engage 3-finger drag");
    Require(EventsOfKind(delegate, @"button").count == 0,
            @"4->3->2->1 staggered lift must emit zero button events");
    Require(EventsOfKind(delegate, @"vscroll").count == 0 && EventsOfKind(delegate, @"hscroll").count == 0,
            @"4->3->2->1 staggered lift must emit zero scroll events");
    Require(EventsOfKind(delegate, @"move").count == 0 && EventsOfKind(delegate, @"click").count == 0,
            @"4->3->2->1 staggered lift must emit zero cursor moves or clicks");

    // 3. 2-finger pinch -> staggered 2->1->0 lift:
    //    must never emit spurious 1-finger cursor move or click.
    [delegate reset];
    CGPoint pinchPts[2] = { CGPointMake(300, 200), CGPointMake(360, 200) };
    [engine handleTouchesBeganWithActivePoints:pinchPts count:2 viewSize:viewSize timestamp:120.0];
    pinchPts[0] = CGPointMake(280, 200);
    pinchPts[1] = CGPointMake(380, 200);
    [engine handleTouchesMovedWithActivePoints:pinchPts count:2 viewSize:viewSize timestamp:120.04];
    Require(EventsOfKind(delegate, @"key").count >= 4, @"Pinch should emit zoom shortcut");

    [engine handleTouchesEndedWithRemainingPoints:&pinchPts[1] count:1 liftedCount:1 viewSize:viewSize timestamp:120.06];
    CGPoint afterPinch1 = CGPointMake(pinchPts[1].x + 35.0, pinchPts[1].y + 20.0);
    [engine handleTouchesMovedWithActivePoints:&afterPinch1 count:1 viewSize:viewSize timestamp:120.08];
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:120.10];

    Require(EventsOfKind(delegate, @"move").count == 0,
            @"2-finger pinch staggered 2->1->0 lift must emit zero 1-finger cursor moves");
    Require(EventsOfKind(delegate, @"click").count == 0,
            @"2-finger pinch staggered 2->1->0 lift must emit zero clicks");
    Require(!engine.isInertiaActive && [delegate allKeysBalanced],
            @"2-finger pinch staggered lift must leave zero inertia and balanced keys");

    // 4. 2-finger scroll -> 3rd finger lands -> lift within 100ms:
    //    must reset 2-finger velocity/state and produce zero inertia and zero spurious clicks.
    [delegate reset];
    CGPoint scrollPts[2] = { CGPointMake(200, 200), CGPointMake(260, 200) };
    [engine handleTouchesBeganWithActivePoints:scrollPts count:2 viewSize:viewSize timestamp:130.0];
    for (int i = 1; i <= 4; i++) {
        scrollPts[0].y += 14.0;
        scrollPts[1].y += 14.0;
        [engine handleTouchesMovedWithActivePoints:scrollPts count:2 viewSize:viewSize timestamp:130.0 + i * 0.016];
    }
    Require(EventsOfKind(delegate, @"vscroll").count > 0, @"Expected active 2-finger scroll before 3rd finger lands");

    // 3rd finger lands 16ms later, then all fingers lift within 50ms (< 100ms freshness window).
    CGPoint threePts[3] = { scrollPts[0], scrollPts[1], CGPointMake(320, scrollPts[0].y) };
    [engine handleTouchesBeganWithActivePoints:threePts count:3 viewSize:viewSize timestamp:130.08];
    [engine handleTouchesEndedWithRemainingPoints:&threePts[1] count:2 liftedCount:1 viewSize:viewSize timestamp:130.10];
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:2 viewSize:viewSize timestamp:130.12];

    Require(!engine.isInertiaActive && !delegate.inertiaActive,
            @"2-finger scroll -> 3rd finger down -> lift within 100ms must NOT start inertia");
    Require(EventsOfKind(delegate, @"click").count == 0,
            @"2-finger scroll interrupted by 3rd finger must NOT emit spurious tap click");

    // 5. Uninitialized 2-finger moved event (without prior 2-finger began) must anchor cleanly with zero jump.
    [delegate reset];
    CGPoint singlePt = CGPointMake(400, 250);
    [engine handleTouchesBeganWithActivePoints:&singlePt count:1 viewSize:viewSize timestamp:140.0];
    CGPoint directTwoPts[2] = { CGPointMake(400, 250), CGPointMake(460, 250) };
    [engine handleTouchesMovedWithActivePoints:directTwoPts count:2 viewSize:viewSize timestamp:140.02];
    Require(EventsOfKind(delegate, @"vscroll").count == 0 && EventsOfKind(delegate, @"hscroll").count == 0,
            @"First uninitialized 2-finger move must anchor without emitting a jump scroll from (0,0)");
    [engine cancelAllInput];

    // 6. Staggered 1->2 finger landing: small jitter (<6pt) within 45ms landing grace must emit ZERO mouse moves.
    [delegate reset];
    CGPoint f1 = CGPointMake(200, 200);
    [engine handleTouchesBeganWithActivePoints:&f1 count:1 viewSize:viewSize timestamp:150.000];
    f1 = CGPointMake(203, 202);
    [engine handleTouchesMovedWithActivePoints:&f1 count:1 viewSize:viewSize timestamp:150.016];
    f1 = CGPointMake(204, 203);
    [engine handleTouchesMovedWithActivePoints:&f1 count:1 viewSize:viewSize timestamp:150.032];
    CGPoint twoLand[2] = { f1, CGPointMake(340, 203) };
    [engine handleTouchesBeganWithActivePoints:twoLand count:2 viewSize:viewSize timestamp:150.036];
    Require(EventsOfKind(delegate, @"move").count == 0,
            @"Staggered multi-finger landing within 45ms grace must emit zero cursor moves");

    // 7. UIKit touchesMoved(count=1) arriving BEFORE touchesEnded during 2-finger scroll
    //    must emit ZERO cursor teleport AND still preserve scroll inertia when touchesEnded arrives.
    for (int i = 1; i <= 4; i++) {
        twoLand[0].y += 16.0;
        twoLand[1].y += 16.0;
        [engine handleTouchesMovedWithActivePoints:twoLand count:2 viewSize:viewSize timestamp:150.036 + i * 0.016];
    }
    Require(EventsOfKind(delegate, @"vscroll").count > 0, @"Expected active 2-finger scroll");
    // Simulate UIKit stripping ended finger #2 during touchesMoved before touchesEnded fires:
    // finger #1 is 70pt away from the 2-finger centroid!
    [engine handleTouchesMovedWithActivePoints:&twoLand[0] count:1 viewSize:viewSize timestamp:150.108];
    Require(EventsOfKind(delegate, @"move").count == 0,
            @"touchesMoved(count=1) before touchesEnded during multi-finger gesture must NEVER teleport cursor");
    [engine handleTouchesEndedWithRemainingPoints:&twoLand[0] count:1 liftedCount:1 viewSize:viewSize timestamp:150.110];
    Require(engine.isInertiaActive && delegate.inertiaActive,
            @"Scroll inertia must still engage cleanly when touchesEnded immediately follows");
    // Subsequent 1-finger move before lifting remaining finger must stay suppressed.
    CGPoint rem = CGPointMake(twoLand[0].x + 50.0, twoLand[0].y + 50.0);
    [engine handleTouchesMovedWithActivePoints:&rem count:1 viewSize:viewSize timestamp:150.125];
    Require(EventsOfKind(delegate, @"move").count == 0,
            @"Remaining finger after multi-finger lift must emit zero cursor moves");
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:150.140];
    [engine cancelAllInput];
}

static NSInteger MeasureSingleFingerSwipeTravelX(SLTrackpadEngine *engine,
                                                 SLMockTrackpadDelegate *delegate,
                                                 CGSize viewSize,
                                                 NSTimeInterval baseTime) {
    [delegate reset];
    CGPoint p = CGPointMake(100.0, 200.0);
    [engine handleTouchesBeganWithActivePoints:&p count:1 viewSize:viewSize timestamp:baseTime];
    // Move past landing grace first, then sweep 10 steps of +8pt at 500 pt/s.
    for (int i = 1; i <= 10; i++) {
        p.x += 8.0;
        [engine handleTouchesMovedWithActivePoints:&p count:1 viewSize:viewSize timestamp:baseTime + i * 0.016];
    }
    NSInteger totalX = 0;
    for (SLRecordedTrackpadEvent *e in EventsOfKind(delegate, @"move")) {
        totalX += e.dx;
    }
    [engine handleTouchesEndedWithRemainingPoints:NULL count:0 liftedCount:1 viewSize:viewSize timestamp:baseTime + 0.25];
    return totalX;
}

static NSInteger MeasureTwoFingerScrollTotalV(SLTrackpadEngine *engine,
                                              SLMockTrackpadDelegate *delegate,
                                              CGSize viewSize,
                                              NSTimeInterval baseTime) {
    [delegate reset];
    CGPoint pts[2] = { CGPointMake(200.0, 200.0), CGPointMake(260.0, 200.0) };
    [engine handleTouchesBeganWithActivePoints:pts count:2 viewSize:viewSize timestamp:baseTime];
    for (int i = 1; i <= 5; i++) {
        pts[0].y += 10.0;
        pts[1].y += 10.0;
        [engine handleTouchesMovedWithActivePoints:pts count:2 viewSize:viewSize timestamp:baseTime + i * 0.016];
    }
    NSInteger totalV = 0;
    for (SLRecordedTrackpadEvent *e in EventsOfKind(delegate, @"vscroll")) {
        totalV += e.dy;
    }
    [engine cancelAllInput];
    return totalV;
}

static void TestPointerSpeedPersistenceClampingAndScaling(void) {
    // 1. Clamping & quantization checks
    Require(fabs((double)(SLTrackpadClampPointerSpeed(0.1) - 0.5)) < 1e-6, @"0.1 must clamp to 0.5");
    Require(fabs((double)(SLTrackpadClampPointerSpeed(-2.0) - 0.5)) < 1e-6, @"Negative speed must clamp to 0.5");
    Require(fabs((double)(SLTrackpadClampPointerSpeed(5.0) - 2.5)) < 1e-6, @"5.0 must clamp to 2.5");
    Require(fabs((double)(SLTrackpadClampPointerSpeed(NAN) - 1.0)) < 1e-6, @"NaN must fall back to 1.0");
    Require(fabs((double)(SLTrackpadClampPointerSpeed(INFINITY) - 1.0)) < 1e-6, @"Infinity must fall back to 1.0");
    Require(fabs((double)(SLTrackpadQuantizePointerSpeed(1.24) - 1.2)) < 1e-6, @"1.24 must quantize to 1.2");
    Require(fabs((double)(SLTrackpadQuantizePointerSpeed(1.26) - 1.3)) < 1e-6, @"1.26 must quantize to 1.3");
    Require(fabs((double)(SLTrackpadQuantizePointerSpeed(0.1) - 0.5)) < 1e-6, @"Quantized 0.1 must clamp to 0.5");
    Require(fabs((double)(SLTrackpadQuantizePointerSpeed(5.0) - 2.5)) < 1e-6, @"Quantized 5.0 must clamp to 2.5");

    // 2. Persistence in isolated NSUserDefaults suite
    NSString *suiteName = [NSString stringWithFormat:@"com.sidelantern.trackpad.speed.test.%@", NSUUID.UUID.UUIDString];
    NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:suiteName];
    @try {
        Require(fabs((double)(SLTrackpadLoadPointerSpeedPreference(defaults) - 1.0)) < 1e-6,
                @"Unset pointer speed preference must default to 1.0");

        SLTrackpadSavePointerSpeedPreference(0.1, defaults);
        Require(fabs((double)(SLTrackpadLoadPointerSpeedPreference(defaults) - 0.5)) < 1e-6,
                @"Saving 0.1 must persist clamped 0.5");

        SLTrackpadSavePointerSpeedPreference(5.0, defaults);
        Require(fabs((double)(SLTrackpadLoadPointerSpeedPreference(defaults) - 2.5)) < 1e-6,
                @"Saving 5.0 must persist clamped 2.5");

        SLTrackpadSavePointerSpeedPreference(1.7, defaults);
        Require(fabs((double)(SLTrackpadLoadPointerSpeedPreference(defaults) - 1.7)) < 1e-6,
                @"Saving 1.7 must round-trip cleanly");

        // Verify raw out-of-range NSUserDefaults value is clamped on load.
        [defaults setDouble:9.9 forKey:kSideLanternTrackpadPointerSpeedKey];
        Require(fabs((double)(SLTrackpadLoadPointerSpeedPreference(defaults) - 2.5)) < 1e-6,
                @"Out-of-range stored double 9.9 must clamp to 2.5 on load");
        [defaults setDouble:0.05 forKey:kSideLanternTrackpadPointerSpeedKey];
        Require(fabs((double)(SLTrackpadLoadPointerSpeedPreference(defaults) - 0.5)) < 1e-6,
                @"Out-of-range stored double 0.05 must clamp to 0.5 on load");

        [defaults setDouble:1.8 forKey:kSideLanternTrackpadPointerSpeedKey];
        SLTrackpadConfiguration *loaded = [SLTrackpadConfiguration configurationWithHostPlatform:@"macos"
                                                                             hostThreeFingerDrag:@YES
                                                                               hostNaturalScroll:@YES
                                                                                        defaults:defaults];
        Require(fabs((double)(loaded.pointerSpeed - 1.8)) < 1e-6,
                @"SLTrackpadConfiguration must load saved pointerSpeed from defaults");
        SLTrackpadConfiguration *copied = [loaded copy];
        Require(fabs((double)(copied.pointerSpeed - 1.8)) < 1e-6,
                @"SLTrackpadConfiguration copy must preserve pointerSpeed");
    } @finally {
        [defaults removePersistentDomainForName:suiteName];
    }

    // 3. Scaling verification: 2.0x produces ~2x travel and 0.5x produces ~0.5x travel,
    //    3-finger drag scales identically, and 2-finger scroll remains completely unaffected.
    CGSize viewSize = CGSizeMake(844.0, 390.0);
    SLMockTrackpadDelegate *delegate = [SLMockTrackpadDelegate new];
    SLTrackpadConfiguration *cfg = [SLTrackpadConfiguration configurationWithHostPlatform:@"macos"
                                                                      hostThreeFingerDrag:@YES
                                                                        hostNaturalScroll:@YES
                                                                                 defaults:nil];
    cfg.threeFingerGesturePreference = SLTrackpadThreeFingerGestureDrag;
    cfg.scrollDirectionPreference = SLTrackpadScrollDirectionNatural;
    cfg.pointerSpeed = 1.0;

    SLTrackpadEngine *engine = [[SLTrackpadEngine alloc] initWithConfiguration:cfg];
    engine.delegate = delegate;

    NSInteger travel1x = MeasureSingleFingerSwipeTravelX(engine, delegate, viewSize, 200.0);
    NSInteger scroll1x = MeasureTwoFingerScrollTotalV(engine, delegate, viewSize, 205.0);

    cfg.pointerSpeed = 2.0;
    engine.configuration = [cfg copy];
    NSInteger travel2x = MeasureSingleFingerSwipeTravelX(engine, delegate, viewSize, 210.0);
    NSInteger scroll2x = MeasureTwoFingerScrollTotalV(engine, delegate, viewSize, 215.0);

    cfg.pointerSpeed = 0.5;
    engine.configuration = [cfg copy];
    NSInteger travelHalf = MeasureSingleFingerSwipeTravelX(engine, delegate, viewSize, 220.0);
    NSInteger scrollHalf = MeasureTwoFingerScrollTotalV(engine, delegate, viewSize, 225.0);

    Require(travel1x > 50, @"1.0x swipe should produce substantial pointer travel");
    double ratio2x = (double)travel2x / (double)travel1x;
    double ratioHalf = (double)travelHalf / (double)travel1x;
    Require(fabs(ratio2x - 2.0) < 0.08,
            [NSString stringWithFormat:@"2.0x pointer speed must produce ~2x travel (got %ld vs %ld, ratio=%.3f)",
             (long)travel2x, (long)travel1x, ratio2x]);
    Require(fabs(ratioHalf - 0.5) < 0.08,
            [NSString stringWithFormat:@"0.5x pointer speed must produce ~0.5x travel (got %ld vs %ld, ratio=%.3f)",
             (long)travelHalf, (long)travel1x, ratioHalf]);
    Require(scroll2x == scroll1x && scrollHalf == scroll1x,
            [NSString stringWithFormat:@"Pointer speed must NOT affect 2-finger scroll (1x=%ld, 2x=%ld, 0.5x=%ld)",
             (long)scroll1x, (long)scroll2x, (long)scrollHalf]);

    // Verify 3-finger drag movement also scales with pointerSpeed.
    cfg.pointerSpeed = 1.0;
    engine.configuration = [cfg copy];
    [delegate reset];
    CGPoint drag1[3] = { CGPointMake(200, 200), CGPointMake(240, 200), CGPointMake(280, 200) };
    [engine handleTouchesBeganWithActivePoints:drag1 count:3 viewSize:viewSize timestamp:230.0];
    for (int i = 1; i <= 5; i++) {
        for (int f = 0; f < 3; f++) { drag1[f].x += 12.0; }
        [engine handleTouchesMovedWithActivePoints:drag1 count:3 viewSize:viewSize timestamp:230.0 + i * 0.016];
    }
    NSInteger dragTravel1x = 0;
    for (SLRecordedTrackpadEvent *e in EventsOfKind(delegate, @"move")) { dragTravel1x += e.dx; }
    [engine cancelAllInput];

    cfg.pointerSpeed = 2.0;
    engine.configuration = [cfg copy];
    [delegate reset];
    CGPoint drag2[3] = { CGPointMake(200, 200), CGPointMake(240, 200), CGPointMake(280, 200) };
    [engine handleTouchesBeganWithActivePoints:drag2 count:3 viewSize:viewSize timestamp:235.0];
    for (int i = 1; i <= 5; i++) {
        for (int f = 0; f < 3; f++) { drag2[f].x += 12.0; }
        [engine handleTouchesMovedWithActivePoints:drag2 count:3 viewSize:viewSize timestamp:235.0 + i * 0.016];
    }
    NSInteger dragTravel2x = 0;
    for (SLRecordedTrackpadEvent *e in EventsOfKind(delegate, @"move")) { dragTravel2x += e.dx; }
    [engine cancelAllInput];

    double dragRatio2x = (double)dragTravel2x / (double)dragTravel1x;
    Require(dragTravel1x > 30 && fabs(dragRatio2x - 2.0) < 0.08,
            [NSString stringWithFormat:@"3-finger drag at 2.0x must produce ~2x travel (got %ld vs %ld, ratio=%.3f)",
             (long)dragTravel2x, (long)dragTravel1x, dragRatio2x]);
}

int main(void) {
    @autoreleasepool {
        @try {
            TestPointerAccelerationAndFractionalAccumulator();
            TestLongPressDragDeadzoneAndDoubleTapHoldDrag();
            TestTwoFingerScrollInertiaAndPinch();
            TestThreeAndFourFingerGestures();
            TestHostPreferenceResolutionAndMacOSNativeFallback();
            TestStaggeredLiftSuppressionAndTwoFingerReset();
            TestPointerSpeedPersistenceClampingAndScaling();
            puts("Trackpad engine checks passed: acceleration, pointer speed scaling/clamping/persistence, fractional accumulator, deadzone, long-press & double-tap drag, 2-finger H+V scroll/inertia/pinch, 3-finger tap/drag/swipes, 4-finger swipes, staggered lift suppression, 2->3 inertia reset, host preference resolution, and macOS Native Multi-Touch fallback.");
            return 0;
        } @catch (NSException *exception) {
            fprintf(stderr, "TrackpadEngineCheck failed: %s\n", exception.reason.UTF8String);
            return 1;
        }
    }
}
