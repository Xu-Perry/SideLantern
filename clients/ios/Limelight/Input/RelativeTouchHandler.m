//
//  RelativeTouchHandler.m
//  Moonlight
//
//  Created by Cameron Gutman on 11/1/20.
//  Copyright © 2020 Moonlight Game Streaming Project. All rights reserved.
//

#import "RelativeTouchHandler.h"
#import "TemporaryHost.h"
#if !TARGET_OS_TV
#import "SLTrackpadEngine.h"
#import <QuartzCore/QuartzCore.h>
#include <stdatomic.h>
#endif

#include <Limelight.h>
#include <unistd.h>

#if TARGET_OS_TV
static const int REFERENCE_WIDTH = 1280;
static const int REFERENCE_HEIGHT = 720;
#endif

#if !TARGET_OS_TV
@interface RelativeTouchHandler () <SLTrackpadEngineDelegate>
- (void)onInertiaDisplayLink:(CADisplayLink *)displayLink;
@end

@interface SLTrackpadDisplayLinkProxy : NSObject
@property (nonatomic, weak) RelativeTouchHandler *target;
@end

@implementation SLTrackpadDisplayLinkProxy
- (void)onDisplayLink:(CADisplayLink *)displayLink {
    RelativeTouchHandler *strongTarget = self.target;
    if (strongTarget != nil) {
        [strongTarget onInertiaDisplayLink:displayLink];
    } else {
        [displayLink invalidate];
    }
}
@end

@interface SLKeyChordCancellationToken : NSObject {
    _Atomic uint64_t _generation;
}
- (uint64_t)currentGeneration;
- (void)invalidate;
@end

@implementation SLKeyChordCancellationToken
- (instancetype)init {
    self = [super init];
    if (self) {
        atomic_init(&_generation, 0);
    }
    return self;
}

- (uint64_t)currentGeneration {
    return atomic_load_explicit(&_generation, memory_order_acquire);
}

- (void)invalidate {
    atomic_fetch_add_explicit(&_generation, 1, memory_order_acq_rel);
}
@end
#endif

@implementation RelativeTouchHandler {
    BOOL isDragging;
    NSTimer* dragTimer;
    uint8_t pendingClickButton;
    NSUInteger clickGeneration;

#if TARGET_OS_TV
    CGPoint touchLocation, originalLocation;
    BOOL touchMoved;
    NSUInteger peakTouchCount;
    UIGestureRecognizer* remotePressRecognizer;
    UIGestureRecognizer* remoteLongPressRecognizer;
#else
    SLTrackpadEngine *_engine;
    TemporaryHost *_host;
    CADisplayLink *_inertiaDisplayLink;
    CFTimeInterval _lastInertiaTimestamp;
    UIImpactFeedbackGenerator *_hapticGenerator;
    dispatch_queue_t _keyChordQueue;
    SLKeyChordCancellationToken *_keyChordToken;
#endif

    __weak StreamView* view;
}

- (id)initWithView:(StreamView*)view {
#if !TARGET_OS_TV
    return [self initWithView:view host:nil];
#else
    self = [self init];
    self->view = view;

    remotePressRecognizer = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(remoteButtonPressed:)];
    remotePressRecognizer.allowedPressTypes = @[@(UIPressTypeSelect)];

    remoteLongPressRecognizer = [[UILongPressGestureRecognizer alloc] initWithTarget:self action:@selector(remoteButtonLongPressed:)];
    remoteLongPressRecognizer.allowedPressTypes = @[@(UIPressTypeSelect)];

    [self->view addGestureRecognizer:remotePressRecognizer];
    [self->view addGestureRecognizer:remoteLongPressRecognizer];

    return self;
#endif
}

#if !TARGET_OS_TV
- (id)initWithView:(StreamView*)view host:(nullable TemporaryHost *)host {
    self = [self init];
    if (self) {
        self->view = view;
        _host = host;
        _keyChordQueue = dispatch_queue_create("com.sidelantern.trackpad-shortcuts", DISPATCH_QUEUE_SERIAL);
        _keyChordToken = [[SLKeyChordCancellationToken alloc] init];
        _hapticGenerator = [[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleLight];
        SLTrackpadConfiguration *config = [SLTrackpadConfiguration configurationWithHostPlatform:host.hostPlatform
                                                                           hostThreeFingerDrag:host.hostTrackpadThreeFingerDrag
                                                                             hostNaturalScroll:host.hostNaturalScroll
                                                                                      defaults:nil];
        _engine = [[SLTrackpadEngine alloc] initWithConfiguration:config];
        _engine.delegate = self;
    }
    return self;
}

- (void)dealloc {
    [_keyChordToken invalidate];
    [_inertiaDisplayLink invalidate];
    _inertiaDisplayLink = nil;
    [dragTimer invalidate];
    dragTimer = nil;
    if (isDragging) {
        isDragging = NO;
        LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT);
    }
    if (pendingClickButton != 0) {
        uint8_t button = pendingClickButton;
        pendingClickButton = 0;
        LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, button);
    }
}

- (void)configureWithHost:(nullable TemporaryHost *)host {
    _host = host;
    [self refreshTrackpadConfiguration];
}

- (void)refreshTrackpadConfiguration {
    _engine.configuration = [SLTrackpadConfiguration configurationWithHostPlatform:_host.hostPlatform
                                                               hostThreeFingerDrag:_host.hostTrackpadThreeFingerDrag
                                                                 hostNaturalScroll:_host.hostNaturalScroll
                                                                          defaults:nil];
}
#endif

- (void)releasePendingClick {
    clickGeneration++;
    if (pendingClickButton) {
        LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, pendingClickButton);
    }
    pendingClickButton = 0;
}

- (void)sendClick:(uint8_t)button {
    [self releasePendingClick];
    pendingClickButton = button;
    NSUInteger generation = clickGeneration;
    LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, button);
    __weak typeof(self) weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        RelativeTouchHandler *strongSelf = weakSelf;
        if (strongSelf != nil && generation == strongSelf->clickGeneration) {
            [strongSelf releasePendingClick];
        }
    });
}

#if !TARGET_OS_TV

- (void)onDragStart:(NSTimer*)timer {
    if (timer != dragTimer) {
        return;
    }
    dragTimer = nil;
    [_engine handleLongPressDragTimerFiredAtTimestamp:NSProcessInfo.processInfo.systemUptime];
}

- (void)stopInertiaDisplayLink {
    [_inertiaDisplayLink invalidate];
    _inertiaDisplayLink = nil;
    _lastInertiaTimestamp = 0.0;
}

- (void)onInertiaDisplayLink:(CADisplayLink *)displayLink {
    CFTimeInterval now = displayLink.timestamp;
    if (_lastInertiaTimestamp <= 0.0) {
        _lastInertiaTimestamp = now;
        return;
    }
    NSTimeInterval dt = now - _lastInertiaTimestamp;
    _lastInertiaTimestamp = now;
    if (![_engine tickInertiaWithDeltaTime:dt]) {
        [self stopInertiaDisplayLink];
    }
}

- (void)cancelTouches {
    [_keyChordToken invalidate];
    [self stopInertiaDisplayLink];
    [dragTimer invalidate];
    dragTimer = nil;
    [_engine cancelAllInput];
    isDragging = _engine.isLeftButtonDragging;
}

- (NSSet<UITouch *> *)activeStreamTouchesForEvent:(UIEvent *)event {
    if ([view respondsToSelector:@selector(nonControlTouchesFromEvent:)]) {
        return [view nonControlTouchesFromEvent:event];
    }
    return [event allTouches];
}

- (NSSet<UITouch *> *)filteredStreamTouches:(NSSet<UITouch *> *)touches {
    if ([view respondsToSelector:@selector(nonControlTouchesFromSet:)]) {
        return [view nonControlTouchesFromSet:touches];
    }
    return touches;
}

- (NSTimeInterval)timestampForTouches:(NSSet<UITouch *> *)touches {
    UITouch *sample = [touches anyObject];
    if (sample != nil && [sample respondsToSelector:@selector(timestamp)]) {
        NSTimeInterval ts = sample.timestamp;
        if (ts > 0.0) {
            return ts;
        }
    }
    return NSProcessInfo.processInfo.systemUptime;
}

- (NSUInteger)extractPoints:(CGPoint *)buffer maxCount:(NSUInteger)maxCount fromTouches:(NSSet<UITouch *> *)touches {
    NSUInteger count = 0;
    for (UITouch *touch in touches) {
        if (count >= maxCount) {
            break;
        }
        buffer[count++] = [touch locationInView:view];
    }
    return count;
}

- (void)touchesBegan:(NSSet *)touches withEvent:(UIEvent *)event {
    NSSet<UITouch *> *streamTouches = [self filteredStreamTouches:touches];
    if (streamTouches.count == 0) {
        return;
    }
    NSSet<UITouch *> *allTouches = [self activeStreamTouchesForEvent:event];
    if (allTouches.count == 0) {
        allTouches = streamTouches;
    }

    NSMutableSet<UITouch *> *activeSet = [NSMutableSet setWithSet:allTouches];
    for (UITouch *touch in allTouches) {
        if ([touch respondsToSelector:@selector(phase)]) {
            UITouchPhase phase = touch.phase;
            if (phase == UITouchPhaseEnded || phase == UITouchPhaseCancelled) {
                [activeSet removeObject:touch];
            }
        }
    }
    if (activeSet.count == 0) {
        [activeSet unionSet:streamTouches];
    }

    CGPoint points[10];
    NSUInteger count = [self extractPoints:points maxCount:10 fromTouches:activeSet];
    [_hapticGenerator prepare];
    [_engine handleTouchesBeganWithActivePoints:points
                                          count:count
                                       viewSize:view.bounds.size
                                      timestamp:[self timestampForTouches:streamTouches]];
    isDragging = _engine.isLeftButtonDragging;
}

- (void)touchesMoved:(NSSet *)touches withEvent:(UIEvent *)event {
    if (_engine.peakTouchCount == 0) {
        return;
    }
    NSSet<UITouch *> *streamTouches = [self filteredStreamTouches:touches];
    if (streamTouches.count == 0) {
        return;
    }
    NSSet<UITouch *> *allTouches = [self activeStreamTouchesForEvent:event];
    if (allTouches.count == 0) {
        allTouches = streamTouches;
    }

    NSMutableSet<UITouch *> *activeSet = [NSMutableSet setWithSet:allTouches];
    for (UITouch *touch in allTouches) {
        if ([touch respondsToSelector:@selector(phase)]) {
            UITouchPhase phase = touch.phase;
            if (phase == UITouchPhaseEnded || phase == UITouchPhaseCancelled) {
                [activeSet removeObject:touch];
            }
        }
    }
    if (activeSet.count == 0) {
        return;
    }

    CGPoint points[10];
    NSUInteger count = [self extractPoints:points maxCount:10 fromTouches:activeSet];
    [_engine handleTouchesMovedWithActivePoints:points
                                          count:count
                                       viewSize:view.bounds.size
                                      timestamp:[self timestampForTouches:streamTouches]];
    isDragging = _engine.isLeftButtonDragging;
}

- (void)touchesEnded:(NSSet *)touches withEvent:(UIEvent *)event {
    if (_engine.peakTouchCount == 0) {
        return;
    }
    NSSet<UITouch *> *streamTouches = [self filteredStreamTouches:touches];
    if (streamTouches.count == 0) {
        return;
    }
    NSSet<UITouch *> *allTouches = [self activeStreamTouchesForEvent:event];
    NSMutableSet<UITouch *> *remainingSet = [NSMutableSet setWithSet:allTouches];
    [remainingSet minusSet:streamTouches];
    for (UITouch *touch in [remainingSet copy]) {
        if ([touch respondsToSelector:@selector(phase)]) {
            UITouchPhase phase = touch.phase;
            if (phase == UITouchPhaseEnded || phase == UITouchPhaseCancelled) {
                [remainingSet removeObject:touch];
            }
        }
    }

    CGPoint remainingPoints[10];
    NSUInteger remainingCount = [self extractPoints:remainingPoints maxCount:10 fromTouches:remainingSet];
    [_engine handleTouchesEndedWithRemainingPoints:remainingPoints
                                             count:remainingCount
                                       liftedCount:streamTouches.count
                                          viewSize:view.bounds.size
                                         timestamp:[self timestampForTouches:streamTouches]];
    isDragging = _engine.isLeftButtonDragging;
}

- (void)touchesCancelled:(NSSet *)touches withEvent:(UIEvent *)event {
    (void)touches;
    (void)event;
    [self cancelTouches];
}

#pragma mark - SLTrackpadEngineDelegate

- (void)trackpadEngine:(SLTrackpadEngine *)engine sendMouseMoveDeltaX:(int16_t)deltaX deltaY:(int16_t)deltaY {
    (void)engine;
    LiSendMouseMoveEvent(deltaX, deltaY);
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine sendMouseButton:(SLTrackpadMouseButton)button pressed:(BOOL)pressed {
    (void)engine;
    if (button == SLTrackpadMouseButtonLeft) {
        isDragging = pressed;
    }
    LiSendMouseButtonEvent(pressed ? BUTTON_ACTION_PRESS : BUTTON_ACTION_RELEASE, button);
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine sendClickButton:(SLTrackpadMouseButton)button {
    (void)engine;
    [self sendClick:button];
}

- (void)trackpadEngineReleasePendingClick:(SLTrackpadEngine *)engine {
    (void)engine;
    [self releasePendingClick];
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine sendHighResVerticalScroll:(int16_t)scrollAmount {
    (void)engine;
    LiSendHighResScrollEvent(scrollAmount);
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine sendHighResHorizontalScroll:(int16_t)scrollAmount {
    (void)engine;
    LiSendHighResHScrollEvent(scrollAmount);
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine sendKeyCode:(uint16_t)virtualKeyCode down:(BOOL)down modifiers:(uint8_t)modifiers {
    (void)engine;
    LiSendKeyboardEvent((short)(0x8000 | virtualKeyCode), down ? KEY_ACTION_DOWN : KEY_ACTION_UP, (char)modifiers);
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine
  sendKeyChordWithKeyCode:(uint16_t)virtualKeyCode
                modifiers:(SLTrackpadModifierFlags)modifiers {
    (void)engine;
    SLKeyChordCancellationToken *token = _keyChordToken;
    uint64_t expectedGeneration = [token currentGeneration];
    dispatch_async(_keyChordQueue, ^{
        if ([token currentGeneration] != expectedGeneration) {
            return;
        }
        static const struct {
            SLTrackpadModifierFlags flag;
            uint16_t vk;
        } kPressOrder[] = {
            { SLTrackpadModifierCtrl, SLTrackpadVKLeftControl },
            { SLTrackpadModifierAlt, 0xA4 },
            { SLTrackpadModifierShift, 0xA0 },
            { SLTrackpadModifierMeta, SLTrackpadVKLeftWin },
        };

        uint8_t held = 0;
        for (size_t i = 0; i < sizeof(kPressOrder) / sizeof(kPressOrder[0]); i++) {
            if (modifiers & kPressOrder[i].flag) {
                held |= kPressOrder[i].flag;
                LiSendKeyboardEvent((short)(0x8000 | kPressOrder[i].vk), KEY_ACTION_DOWN, (char)held);
            }
        }
        LiSendKeyboardEvent((short)(0x8000 | virtualKeyCode), KEY_ACTION_DOWN, (char)held);
        usleep(35 * 1000);
        LiSendKeyboardEvent((short)(0x8000 | virtualKeyCode), KEY_ACTION_UP, (char)held);
        for (NSInteger i = (NSInteger)(sizeof(kPressOrder) / sizeof(kPressOrder[0])) - 1; i >= 0; i--) {
            if (modifiers & kPressOrder[i].flag) {
                held &= ~kPressOrder[i].flag;
                LiSendKeyboardEvent((short)(0x8000 | kPressOrder[i].vk), KEY_ACTION_UP, (char)held);
            }
        }
    });
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine sendCtrlHighResVerticalScroll:(int16_t)scrollAmount {
    (void)engine;
    SLKeyChordCancellationToken *token = _keyChordToken;
    uint64_t expectedGeneration = [token currentGeneration];
    dispatch_async(_keyChordQueue, ^{
        if ([token currentGeneration] != expectedGeneration) {
            return;
        }
        LiSendKeyboardEvent((short)(0x8000 | SLTrackpadVKLeftControl), KEY_ACTION_DOWN, (char)SLTrackpadModifierCtrl);
        LiSendHighResScrollEvent(scrollAmount);
        usleep(20 * 1000);
        LiSendKeyboardEvent((short)(0x8000 | SLTrackpadVKLeftControl), KEY_ACTION_UP, 0);
    });
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine triggerHapticFeedback:(SLTrackpadHapticType)type {
    (void)engine;
    (void)type;
    [_hapticGenerator impactOccurred];
    [_hapticGenerator prepare];
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine scheduleLongPressDragAfter:(NSTimeInterval)delay {
    (void)engine;
    [dragTimer invalidate];
    __weak typeof(self) weakSelf = self;
    dragTimer = [NSTimer scheduledTimerWithTimeInterval:delay
                                                repeats:NO
                                                  block:^(NSTimer * _Nonnull timer) {
        RelativeTouchHandler *strongSelf = weakSelf;
        if (strongSelf != nil) {
            [strongSelf onDragStart:timer];
        }
    }];
}

- (void)trackpadEngineCancelLongPressDragTimer:(SLTrackpadEngine *)engine {
    (void)engine;
    [dragTimer invalidate];
    dragTimer = nil;
}

- (void)trackpadEngine:(SLTrackpadEngine *)engine setInertiaActive:(BOOL)active {
    (void)engine;
    if (!active) {
        [self stopInertiaDisplayLink];
        return;
    }
    if (_inertiaDisplayLink == nil) {
        _lastInertiaTimestamp = 0.0;
        SLTrackpadDisplayLinkProxy *proxy = [[SLTrackpadDisplayLinkProxy alloc] init];
        proxy.target = self;
        _inertiaDisplayLink = [CADisplayLink displayLinkWithTarget:proxy selector:@selector(onDisplayLink:)];
        [_inertiaDisplayLink addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    }
}

#else

#pragma mark - tvOS Siri Remote Handling

- (void)dealloc {
    [dragTimer invalidate];
    dragTimer = nil;
    if (isDragging) {
        isDragging = NO;
        LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT);
    }
    if (pendingClickButton != 0) {
        uint8_t button = pendingClickButton;
        pendingClickButton = 0;
        LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, button);
    }
}

- (BOOL)isConfirmedMove:(CGPoint)currentPoint from:(CGPoint)originalPoint {
    return hypotf(originalPoint.x - currentPoint.x, originalPoint.y - currentPoint.y) >= 5;
}

- (void)onDragStart:(NSTimer*)timer {
    if (timer != dragTimer) return;
    dragTimer = nil;
    if (!touchMoved && !isDragging) {
        [self releasePendingClick];
        isDragging = true;
        LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_LEFT);
    }
}

- (void)cancelTouches {
    [dragTimer invalidate];
    dragTimer = nil;
    if (isDragging) LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT);
    isDragging = NO;
    [self releasePendingClick];
    touchMoved = YES;
    peakTouchCount = 0;
}

- (void)touchesBegan:(NSSet *)touches withEvent:(UIEvent *)event {
    if (touches.count == 0) {
        return;
    }
    NSSet<UITouch *> *allTouches = [event allTouches];
    if (allTouches.count == 0) {
        allTouches = touches;
    }

    [dragTimer invalidate];
    dragTimer = nil;
    touchMoved = false;
    peakTouchCount = [allTouches count];
    if (peakTouchCount == 1) {
        UITouch *touch = [allTouches anyObject];
        originalLocation = touchLocation = [touch locationInView:view];
        if (!isDragging) {
            __weak typeof(self) weakSelf = self;
            dragTimer = [NSTimer scheduledTimerWithTimeInterval:0.650
                                                        repeats:NO
                                                          block:^(NSTimer * _Nonnull timer) {
                RelativeTouchHandler *strongSelf = weakSelf;
                if (strongSelf != nil) {
                    [strongSelf onDragStart:timer];
                }
            }];
        }
    }
    else if (peakTouchCount == 2) {
        NSArray<UITouch *> *touchList = [allTouches allObjects];
        CGPoint firstLocation = [touchList[0] locationInView:view];
        CGPoint secondLocation = [touchList[1] locationInView:view];

        originalLocation = touchLocation = CGPointMake((firstLocation.x + secondLocation.x) / 2, (firstLocation.y + secondLocation.y) / 2);
    }
}

- (void)touchesMoved:(NSSet *)touches withEvent:(UIEvent *)event {
    if (peakTouchCount == 0 || touches.count == 0) return;
    NSSet<UITouch *> *allTouches = [event allTouches];
    if (allTouches.count == 0) {
        allTouches = touches;
    }

    if ([allTouches count] == 1) {
        UITouch *touch = [allTouches anyObject];
        CGPoint currentLocation = [touch locationInView:view];

        if (touchLocation.x != currentLocation.x ||
            touchLocation.y != currentLocation.y)
        {
            int deltaX = (currentLocation.x - touchLocation.x) * (REFERENCE_WIDTH / view.bounds.size.width);
            int deltaY = (currentLocation.y - touchLocation.y) * (REFERENCE_HEIGHT / view.bounds.size.height);

            if (deltaX != 0 || deltaY != 0) {
                LiSendMouseMoveEvent(deltaX, deltaY);
                touchLocation = currentLocation;

                if ([self isConfirmedMove:touchLocation from:originalLocation]) {
                    touchMoved = true;
                }
            }
        }
    } else if ([allTouches count] == 2) {
        NSArray<UITouch *> *touchList = [allTouches allObjects];
        CGPoint firstLocation = [touchList[0] locationInView:view];
        CGPoint secondLocation = [touchList[1] locationInView:view];

        CGPoint avgLocation = CGPointMake((firstLocation.x + secondLocation.x) / 2, (firstLocation.y + secondLocation.y) / 2);
        if (touchLocation.y != avgLocation.y) {
            LiSendHighResScrollEvent((avgLocation.y - touchLocation.y) * 10);
        }

        if ([self isConfirmedMove:firstLocation from:originalLocation]) {
            touchMoved = true;
        }

        touchLocation = avgLocation;
    }
}

- (void)touchesEnded:(NSSet *)touches withEvent:(UIEvent *)event {
    if (peakTouchCount == 0 || touches.count == 0) return;
    NSSet<UITouch *> *allTouches = [event allTouches];

    [dragTimer invalidate];
    dragTimer = nil;
    if (isDragging) {
        isDragging = false;
        LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT);
    } else if (!touchMoved) {
        if (peakTouchCount == 2) {
            [self sendClick:BUTTON_RIGHT];
        } else if (peakTouchCount == 1) {
            [self sendClick:BUTTON_LEFT];
        }
    }

    NSMutableSet *activeSet = [NSMutableSet setWithSet:allTouches];
    [activeSet minusSet:touches];
    if ([activeSet count] == 1) {
        touchLocation = [[activeSet anyObject] locationInView:view];
        touchMoved = true;
    }
    else if ([activeSet count] == 0) {
        peakTouchCount = 0;
    }
}

- (void)touchesCancelled:(NSSet *)touches withEvent:(UIEvent *)event {
    (void)touches;
    (void)event;
    [self cancelTouches];
}

- (void)remoteButtonPressed:(id)sender {
    (void)sender;
    touchMoved = YES;
    [self sendClick:BUTTON_LEFT];
}

- (void)remoteButtonLongPressed:(id)sender {
    (void)sender;
    Log(LOG_D, @"Holding left mouse button");
    [self releasePendingClick];
    isDragging = true;
    LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_LEFT);
}

#endif

@end
