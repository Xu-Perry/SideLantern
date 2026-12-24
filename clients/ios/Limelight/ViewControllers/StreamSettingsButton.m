#import "StreamSettingsButton.h"
#include <math.h>

static NSString *const EdgePreference = @"SideLantern.SettingsButton.Edge";
static NSString *const PositionPreference = @"SideLantern.SettingsButton.Position";

static const CGFloat kHubDiameter = 44.0;
static const CGFloat kHubIdleAlpha = 0.42;
static const CGFloat kHubActiveAlpha = 1.0;
static const CGFloat kHubEdgeInset = 32.0; // 22pt radius + 10pt edge margin
static const CGFloat kHubDragThresholdPt = 10.0;
static const NSTimeInterval kHubLongPressDelaySec = 0.22;
static const CGFloat kBadgeDotDiameter = 9.0;
static const CGFloat kBadgeRingWidth = 1.5;

typedef NS_ENUM(NSInteger, SLFloatingHubGestureMode) {
    SLFloatingHubGestureModeNone = 0,
    SLFloatingHubGestureModePending = 1,
    SLFloatingHubGestureModeDragging = 2,
    SLFloatingHubGestureModeRadialSlide = 3,
};

static UIColor *SLEmeraldColor(void) {
    return [UIColor colorWithRed:52.0 / 255.0 green:211.0 / 255.0 blue:153.0 / 255.0 alpha:1.0]; // #34D399
}

static UIColor *SLAmberColor(void) {
    return [UIColor colorWithRed:245.0 / 255.0 green:158.0 / 255.0 blue:11.0 / 255.0 alpha:1.0]; // #F59E0B
}

static UIColor *SLCoralColor(void) {
    return [UIColor colorWithRed:248.0 / 255.0 green:113.0 / 255.0 blue:113.0 / 255.0 alpha:1.0]; // #F87171
}

@implementation StreamSettingsButton {
    UIView *_glassBody;
    UIVisualEffectView *_blurView;
    UIView *_tintOverlay;
    UIImageView *_glyphView;

    UIView *_micBadgeRing;
    UIView *_micBadgeDot;
    UIView *_micBadgePulseRing;

    NSTimer *_fadeTimer;
    dispatch_block_t _longPressBlock;
    UIImpactFeedbackGenerator *_longPressHaptic;

    UITouch *_activeTouch;
    SLFloatingHubGestureMode _gestureMode;
    CGPoint _touchDownPointInSuperview;
    CGPoint _dragStartCenter;
    CGPoint _lastTouchPointInSuperview;

    BOOL _rightEdge;
    CGFloat _verticalPosition;
    BOOL _badgePulsing;
}

- (instancetype)initWithFrame:(CGRect)frame {
    if ((self = [super initWithFrame:CGRectMake(frame.origin.x, frame.origin.y, kHubDiameter, kHubDiameter)])) {
        NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
        _rightEdge = ![[defaults stringForKey:EdgePreference] isEqualToString:@"left"];
        _verticalPosition = [defaults objectForKey:PositionPreference] ? [defaults doubleForKey:PositionPreference] : 0.14;
        if (!isfinite(_verticalPosition)) _verticalPosition = 0.14;
        _verticalPosition = MIN(1.0, MAX(0.0, _verticalPosition));

        self.backgroundColor = UIColor.clearColor;
        self.clipsToBounds = NO;
        self.exclusiveTouch = YES;
        self.multipleTouchEnabled = NO;
        self.alpha = kHubIdleAlpha;

        // Subtle ambient drop shadow on outer container
        self.layer.shadowColor = UIColor.blackColor.CGColor;
        self.layer.shadowOpacity = 0.36;
        self.layer.shadowRadius = 8.0;
        self.layer.shadowOffset = CGSizeMake(0.0, 3.0);

        // Clipped circular frosted dark-glass body
        _glassBody = [[UIView alloc] initWithFrame:self.bounds];
        _glassBody.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        _glassBody.userInteractionEnabled = NO;
        _glassBody.layer.cornerRadius = kHubDiameter * 0.5;
        _glassBody.clipsToBounds = YES;
        _glassBody.layer.borderWidth = 0.75;
        _glassBody.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.22].CGColor;
        [self addSubview:_glassBody];

        _blurView = [[UIVisualEffectView alloc] initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemUltraThinMaterialDark]];
        _blurView.frame = _glassBody.bounds;
        _blurView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        _blurView.userInteractionEnabled = NO;
        [_glassBody addSubview:_blurView];

        _tintOverlay = [[UIView alloc] initWithFrame:_glassBody.bounds];
        _tintOverlay.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        _tintOverlay.userInteractionEnabled = NO;
        _tintOverlay.backgroundColor = [UIColor colorWithRed:16.0 / 255.0 green:22.0 / 255.0 blue:20.0 / 255.0 alpha:0.62];
        [_glassBody addSubview:_tintOverlay];

        UIImageSymbolConfiguration *symbolConfig = [UIImageSymbolConfiguration configurationWithPointSize:18.0 weight:UIImageSymbolWeightMedium];
        _glyphView = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"circle.grid.2x2.fill" withConfiguration:symbolConfig]];
        _glyphView.tintColor = [UIColor colorWithWhite:1.0 alpha:0.92];
        _glyphView.contentMode = UIViewContentModeScaleAspectFit;
        _glyphView.userInteractionEnabled = NO;
        [_glassBody addSubview:_glyphView];

        // Integrated 9pt Mic Status Corner Badge with 1.5pt dark cutout ring
        CGFloat ringDiameter = kBadgeDotDiameter + kBadgeRingWidth * 2.0; // 12pt
        _micBadgeRing = [[UIView alloc] initWithFrame:CGRectMake(0.0, 0.0, ringDiameter, ringDiameter)];
        _micBadgeRing.backgroundColor = [UIColor colorWithRed:10.0 / 255.0 green:14.0 / 255.0 blue:13.0 / 255.0 alpha:0.95];
        _micBadgeRing.layer.cornerRadius = ringDiameter * 0.5;
        _micBadgeRing.userInteractionEnabled = NO;
        _micBadgeRing.hidden = YES;
        _micBadgeRing.accessibilityIdentifier = @"stream-hub-mic-badge";
        [self addSubview:_micBadgeRing];

        _micBadgePulseRing = [[UIView alloc] initWithFrame:CGRectMake(kBadgeRingWidth, kBadgeRingWidth, kBadgeDotDiameter, kBadgeDotDiameter)];
        _micBadgePulseRing.layer.cornerRadius = kBadgeDotDiameter * 0.5;
        _micBadgePulseRing.userInteractionEnabled = NO;
        _micBadgePulseRing.hidden = YES;
        [_micBadgeRing addSubview:_micBadgePulseRing];

        _micBadgeDot = [[UIView alloc] initWithFrame:CGRectMake(kBadgeRingWidth, kBadgeRingWidth, kBadgeDotDiameter, kBadgeDotDiameter)];
        _micBadgeDot.layer.cornerRadius = kBadgeDotDiameter * 0.5;
        _micBadgeDot.userInteractionEnabled = NO;
        [_micBadgeRing addSubview:_micBadgeDot];

        _longPressHaptic = [[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleMedium];

        self.accessibilityLabel = NSLocalizedStringFromTable(@"radial.hub.accessibility", @"StreamTarget", nil);
        self.accessibilityIdentifier = @"stream-settings-button";
        self.accessibilityTraits = UIAccessibilityTraitButton;

        [[NSNotificationCenter defaultCenter] addObserver:self
                                                 selector:@selector(handleApplicationWillResignActive:)
                                                     name:UIApplicationWillResignActiveNotification
                                                   object:nil];

        [self layoutInternalSubviews];
    }
    return self;
}

- (void)setHidden:(BOOL)hidden {
    [super setHidden:hidden];
    if (hidden) {
        [self cancelActiveGesture];
    }
}

- (void)willMoveToWindow:(UIWindow *)newWindow {
    [super willMoveToWindow:newWindow];
    if (newWindow == nil) {
        [self cancelActiveGesture];
    }
}

- (void)handleApplicationWillResignActive:(NSNotification *)notification {
    (void)notification;
    [self cancelActiveGesture];
}

- (BOOL)isRadialSlideActive {
    return _gestureMode == SLFloatingHubGestureModeRadialSlide;
}

- (BOOL)pointInside:(CGPoint)point withEvent:(UIEvent *)event {
    if (_radialPresented) {
        return NO;
    }
    CGRect expanded = CGRectInset(self.bounds, -4.0, -4.0);
    return CGRectContainsPoint(expanded, point) || [super pointInside:point withEvent:event];
}

- (void)layoutSubviews {
    [super layoutSubviews];
    [self layoutInternalSubviews];
}

- (void)layoutInternalSubviews {
    CGRect b = self.bounds;
    // Update bounds + center (never .frame) because _glassBody carries a scale transform when radialPresented=YES.
    _glassBody.bounds = b;
    _glassBody.center = CGPointMake(CGRectGetMidX(b), CGRectGetMidY(b));
    _glassBody.layer.cornerRadius = MIN(b.size.width, b.size.height) * 0.5;
    self.layer.shadowPath = [UIBezierPath bezierPathWithOvalInRect:b].CGPath;

    CGFloat iconSize = 20.0;
    _glyphView.frame = CGRectMake(round((b.size.width - iconSize) * 0.5),
                                  round((b.size.height - iconSize) * 0.5),
                                  iconSize,
                                  iconSize);

    // Position the 9pt mic badge on the upper-inner rim so it never clips off left/right screen edges
    CGFloat ringDiameter = kBadgeDotDiameter + kBadgeRingWidth * 2.0;
    CGFloat badgeX = _rightEdge ? -1.0 : (b.size.width - ringDiameter + 1.0);
    CGFloat badgeY = -1.0;
    _micBadgeRing.frame = CGRectMake(badgeX, badgeY, ringDiameter, ringDiameter);
}

#pragma mark - Integrated Mic Status Badge

- (void)updateMicStatusSnapshot:(SLMicStatusSnapshot *)snapshot {
    BOOL unavailable = (snapshot == nil ||
                        !snapshot.supported ||
                        !snapshot.hostEnabled ||
                        snapshot.mode == SLMicModeOff ||
                        snapshot.uiState == SLMicUiStateUnavailable ||
                        snapshot.uiState == SLMicUiStateDisabled);

    if (unavailable) {
        _micBadgeRing.hidden = YES;
        [self setBadgePulsing:NO color:nil];
        return;
    }

    UIColor *dotColor = nil;
    BOOL shouldPulse = NO;

    if (snapshot.uiState == SLMicUiStateError || snapshot.uiState == SLMicUiStateDriverMissing) {
        dotColor = SLCoralColor();
    } else if (snapshot.muted || snapshot.uiState == SLMicUiStateMuted) {
        dotColor = SLAmberColor();
    } else if (snapshot.uiState == SLMicUiStateIdle) {
        _micBadgeRing.hidden = YES;
        [self setBadgePulsing:NO color:nil];
        return;
    } else if (snapshot.capturing) {
        dotColor = SLEmeraldColor();
        shouldPulse = YES;
    } else {
        _micBadgeRing.hidden = YES;
        [self setBadgePulsing:NO color:nil];
        return;
    }

    _micBadgeRing.hidden = NO;
    _micBadgeDot.backgroundColor = dotColor;
    [self setBadgePulsing:shouldPulse color:dotColor];
}

- (void)setBadgePulsing:(BOOL)pulsing color:(UIColor *)color {
    if (!pulsing) {
        _badgePulsing = NO;
        [_micBadgePulseRing.layer removeAllAnimations];
        _micBadgePulseRing.hidden = YES;
        return;
    }
    _micBadgePulseRing.backgroundColor = [color colorWithAlphaComponent:0.55];
    _micBadgePulseRing.hidden = NO;
    if (_badgePulsing && [_micBadgePulseRing.layer animationForKey:@"sl.mic.pulse"] != nil) {
        return;
    }
    _badgePulsing = YES;
    [_micBadgePulseRing.layer removeAllAnimations];

    CABasicAnimation *scale = [CABasicAnimation animationWithKeyPath:@"transform.scale"];
    scale.fromValue = @(1.0);
    scale.toValue = @(2.05);

    CABasicAnimation *opacity = [CABasicAnimation animationWithKeyPath:@"opacity"];
    opacity.fromValue = @(0.75);
    opacity.toValue = @(0.0);

    CAAnimationGroup *group = [CAAnimationGroup animation];
    group.animations = @[scale, opacity];
    group.duration = 1.45;
    group.repeatCount = HUGE_VALF;
    group.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
    group.removedOnCompletion = NO;
    [_micBadgePulseRing.layer addAnimation:group forKey:@"sl.mic.pulse"];
}

#pragma mark - Movement Bounds & Edge Snapping

- (CGRect)centerBounds {
    CGRect bounds = CGRectInset(self.movementBounds, kHubEdgeInset, kHubEdgeInset);
    if (bounds.size.width < 0.0) {
        bounds.origin.x = CGRectGetMidX(self.movementBounds);
        bounds.size.width = 0.0;
    }
    if (bounds.size.height < 0.0) {
        bounds.origin.y = CGRectGetMidY(self.movementBounds);
        bounds.size.height = 0.0;
    }
    return bounds;
}

- (CGPoint)clampedCenter:(CGPoint)center {
    CGRect bounds = [self centerBounds];
    return CGPointMake(MIN(CGRectGetMaxX(bounds), MAX(CGRectGetMinX(bounds), center.x)),
                       MIN(CGRectGetMaxY(bounds), MAX(CGRectGetMinY(bounds), center.y)));
}

- (void)setMovementBounds:(CGRect)movementBounds {
    if (CGRectEqualToRect(_movementBounds, movementBounds)) return;
    _movementBounds = movementBounds;
    if (CGRectIsEmpty(movementBounds) || CGRectIsNull(movementBounds)) return;
    if (_gestureMode == SLFloatingHubGestureModeDragging) {
        self.center = [self clampedCenter:self.center];
        _dragStartCenter = self.center;
        _touchDownPointInSuperview = _lastTouchPointInSuperview;
    } else {
        [self snapToEdgeAnimated:NO];
    }
}

- (void)snapToEdgeAnimated:(BOOL)animated {
    CGRect bounds = [self centerBounds];
    CGPoint center = CGPointMake(_rightEdge ? CGRectGetMaxX(bounds) : CGRectGetMinX(bounds),
                                 CGRectGetMinY(bounds) + bounds.size.height * _verticalPosition);
    if (animated) {
        [UIView animateWithDuration:0.24
                              delay:0.0
             usingSpringWithDamping:0.84
              initialSpringVelocity:0.35
                            options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionAllowUserInteraction
                         animations:^{
            self.center = center;
            [self layoutInternalSubviews];
        } completion:nil];
    } else {
        self.center = center;
        [self layoutInternalSubviews];
    }
}

#pragma mark - Opacity & Active State

- (void)beginInteraction {
    [_fadeTimer invalidate];
    _fadeTimer = nil;
    [UIView animateWithDuration:0.12
                          delay:0.0
                        options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionAllowUserInteraction
                     animations:^{
        self.alpha = kHubActiveAlpha;
    } completion:nil];
}

- (void)endInteraction {
    if (_gestureMode != SLFloatingHubGestureModeNone || self.interactionActive || _radialPresented) return;
    [_fadeTimer invalidate];
    __weak typeof(self) weakSelf = self;
    _fadeTimer = [NSTimer scheduledTimerWithTimeInterval:1.6 repeats:NO block:^(NSTimer *timer) {
        (void)timer;
        StreamSettingsButton *button = weakSelf;
        if (button && button->_gestureMode == SLFloatingHubGestureModeNone && !button.interactionActive && !button->_radialPresented) {
            [UIView animateWithDuration:0.22
                                  delay:0.0
                                options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionAllowUserInteraction
                             animations:^{
                button.alpha = kHubIdleAlpha;
            } completion:nil];
        }
    }];
}

- (void)setInteractionActive:(BOOL)interactionActive {
    if (_interactionActive == interactionActive) return;
    _interactionActive = interactionActive;
    if (interactionActive) {
        [self beginInteraction];
    } else {
        [self endInteraction];
    }
}

- (void)setRadialPresented:(BOOL)radialPresented {
    [self setRadialPresented:radialPresented animated:YES];
}

- (void)setRadialPresented:(BOOL)radialPresented animated:(BOOL)animated {
    if (_radialPresented == radialPresented) return;
    _radialPresented = radialPresented;
    self.accessibilityElementsHidden = radialPresented;

    if (radialPresented) {
        [_fadeTimer invalidate];
        _fadeTimer = nil;
    }

    void (^applyVisual)(void) = ^{
        if (self->_radialPresented) {
            self->_glassBody.alpha = 0.0;
            self->_glassBody.transform = CGAffineTransformMakeScale(0.68, 0.68);
            self->_micBadgeRing.alpha = 0.0;
            self.layer.shadowOpacity = 0.0;
        } else {
            self->_glassBody.alpha = 1.0;
            self->_glassBody.transform = CGAffineTransformIdentity;
            self->_micBadgeRing.alpha = 1.0;
            self.layer.shadowOpacity = 0.36;
        }
    };

    if (animated) {
        NSTimeInterval duration = radialPresented ? 0.12 : 0.18;
        [UIView animateWithDuration:duration
                              delay:0.0
                            options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionAllowUserInteraction
                         animations:applyVisual
                         completion:nil];
    } else {
        applyVisual();
    }

    if (!radialPresented) {
        if (self.interactionActive || _gestureMode != SLFloatingHubGestureModeNone) {
            [self beginInteraction];
        } else {
            [self endInteraction];
        }
    }
}

#pragma mark - 3-Way Zero-Conflict Touch Controller

- (void)cancelPendingLongPress {
    if (_longPressBlock != nil) {
        dispatch_block_cancel(_longPressBlock);
        _longPressBlock = nil;
    }
}

- (void)cancelActiveGesture {
    BOOL hadPending = (_longPressBlock != nil);
    BOOL hadTouch = (_activeTouch != nil);
    SLFloatingHubGestureMode mode = _gestureMode;
    CGPoint lastPoint = _lastTouchPointInSuperview;

    if (!hadPending && !hadTouch && mode == SLFloatingHubGestureModeNone) {
        return;
    }

    [self cancelPendingLongPress];
    [self setPressedVisual:NO];
    _activeTouch = nil;
    _gestureMode = SLFloatingHubGestureModeNone;

    if (mode == SLFloatingHubGestureModeDragging) {
        [self snapToEdgeAnimated:(!self.hidden && self.window != nil)];
    } else if (mode == SLFloatingHubGestureModeRadialSlide) {
        if (self.onEndRadialSlide) {
            self.onEndRadialSlide(lastPoint, YES);
        }
    }

    [self endInteraction];
}

- (void)setPressedVisual:(BOOL)pressed {
    if (_radialPresented) return;
    CGAffineTransform target = pressed ? CGAffineTransformMakeScale(0.92, 0.92) : CGAffineTransformIdentity;
    [UIView animateWithDuration:0.12
                          delay:0.0
                        options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionAllowUserInteraction
                     animations:^{
        self->_glassBody.transform = target;
    } completion:nil];
}

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_activeTouch != nil || self.hidden || _radialPresented || self.window == nil) return;
    UITouch *touch = touches.anyObject;
    if (touch == nil || self.superview == nil) return;

    _activeTouch = touch;
    _gestureMode = SLFloatingHubGestureModePending;
    _touchDownPointInSuperview = [touch locationInView:self.superview];
    _lastTouchPointInSuperview = _touchDownPointInSuperview;
    _dragStartCenter = self.layer.presentationLayer ? self.layer.presentationLayer.position : self.center;

    [self beginInteraction];
    [self setPressedVisual:YES];
    [_longPressHaptic prepare];

    [self cancelPendingLongPress];
    __weak typeof(self) weakSelf = self;
    dispatch_block_t block = dispatch_block_create(0, ^{
        StreamSettingsButton *strongSelf = weakSelf;
        if (strongSelf == nil) {
            return;
        }
        strongSelf->_longPressBlock = nil;
        if (strongSelf->_gestureMode != SLFloatingHubGestureModePending ||
            strongSelf.hidden ||
            strongSelf.window == nil ||
            strongSelf->_activeTouch == nil) {
            return;
        }
        strongSelf->_gestureMode = SLFloatingHubGestureModeRadialSlide;
        [strongSelf setPressedVisual:NO];
        [strongSelf->_longPressHaptic impactOccurred];
        if (strongSelf.onBeginRadialSlide) {
            strongSelf.onBeginRadialSlide(strongSelf->_lastTouchPointInSuperview);
        }
    });
    _longPressBlock = block;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(kHubLongPressDelaySec * NSEC_PER_SEC)),
                   dispatch_get_main_queue(),
                   block);
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_activeTouch == nil || ![touches containsObject:_activeTouch] || self.superview == nil) return;
    if (self.hidden || self.window == nil) {
        [self cancelActiveGesture];
        return;
    }

    CGPoint point = [_activeTouch locationInView:self.superview];
    _lastTouchPointInSuperview = point;
    CGFloat dx = point.x - _touchDownPointInSuperview.x;
    CGFloat dy = point.y - _touchDownPointInSuperview.y;
    CGFloat distance = hypot(dx, dy);

    if (_gestureMode == SLFloatingHubGestureModePending) {
        if (distance >= kHubDragThresholdPt) {
            // Immediate edge drag before 220ms: cancel long-press, zero radial popup
            [self cancelPendingLongPress];
            _gestureMode = SLFloatingHubGestureModeDragging;
            [self setPressedVisual:NO];
            self.center = [self clampedCenter:CGPointMake(_dragStartCenter.x + dx, _dragStartCenter.y + dy)];
        }
    } else if (_gestureMode == SLFloatingHubGestureModeDragging) {
        self.center = [self clampedCenter:CGPointMake(_dragStartCenter.x + dx, _dragStartCenter.y + dy)];
    } else if (_gestureMode == SLFloatingHubGestureModeRadialSlide) {
        if (self.onUpdateRadialSlide) {
            self.onUpdateRadialSlide(point);
        }
    }
}

- (void)finishTouch:(UITouch *)touch cancelled:(BOOL)cancelled {
    if (_activeTouch == nil || touch != _activeTouch) return;
    CGPoint endPoint = self.superview ? [touch locationInView:self.superview] : _lastTouchPointInSuperview;
    SLFloatingHubGestureMode mode = _gestureMode;

    [self cancelPendingLongPress];
    [self setPressedVisual:NO];
    _activeTouch = nil;
    _gestureMode = SLFloatingHubGestureModeNone;

    if (mode == SLFloatingHubGestureModePending) {
        if (!cancelled) {
            if (self.onTapRadialMenu) {
                self.onTapRadialMenu();
            } else {
                [self sendActionsForControlEvents:UIControlEventTouchUpInside];
            }
        }
    } else if (mode == SLFloatingHubGestureModeDragging) {
        CGRect bounds = [self centerBounds];
        _rightEdge = self.center.x >= CGRectGetMidX(self.movementBounds);
        _verticalPosition = bounds.size.height > 0.0
            ? MIN(1.0, MAX(0.0, (self.center.y - CGRectGetMinY(bounds)) / bounds.size.height))
            : 0.5;
        [NSUserDefaults.standardUserDefaults setObject:_rightEdge ? @"right" : @"left" forKey:EdgePreference];
        [NSUserDefaults.standardUserDefaults setDouble:_verticalPosition forKey:PositionPreference];
        [self snapToEdgeAnimated:YES];
    } else if (mode == SLFloatingHubGestureModeRadialSlide) {
        if (self.onEndRadialSlide) {
            self.onEndRadialSlide(endPoint, cancelled);
        }
    }

    [self endInteraction];
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_activeTouch != nil && [touches containsObject:_activeTouch]) {
        [self finishTouch:_activeTouch cancelled:NO];
    }
}

- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_activeTouch != nil && [touches containsObject:_activeTouch]) {
        [self finishTouch:_activeTouch cancelled:YES];
    }
}

- (BOOL)accessibilityActivate {
    if (self.hidden || _radialPresented || self.window == nil) return NO;
    if (self.onTapRadialMenu) {
        self.onTapRadialMenu();
        return YES;
    }
    [self sendActionsForControlEvents:UIControlEventTouchUpInside];
    return YES;
}

- (void)dealloc {
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    [_fadeTimer invalidate];
    [self cancelPendingLongPress];
}

@end
