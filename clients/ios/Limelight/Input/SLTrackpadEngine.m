//
//  SLTrackpadEngine.m
//  Moonlight
//
//  Pure, UIKit-independent trackpad gesture engine, preference store, and
//  host-aware touch mode resolver.
//

#import "SLTrackpadEngine.h"

#import <limits.h>
#import <math.h>

NSString * const kSideLanternTrackpadThreeFingerGestureKey = @"SideLantern.TrackpadThreeFingerGesture";
NSString * const kSideLanternTrackpadScrollDirectionKey = @"SideLantern.TrackpadScrollDirection";
NSString * const kSideLanternTrackpadPointerSpeedKey = @"SideLantern.trackpadPointerSpeed";

const CGFloat kSLTrackpadPointerSpeedMin = 0.5;
const CGFloat kSLTrackpadPointerSpeedMax = 2.5;
const CGFloat kSLTrackpadPointerSpeedStep = 0.1;
const CGFloat kSLTrackpadPointerSpeedDefault = 1.0;

const CGFloat kSLTrackpadMoveDeadzonePt = 10.0;
const NSTimeInterval kSLTrackpadLongPressDragDelay = 0.38;
const NSTimeInterval kSLTrackpadDoubleTapWindow = 0.28;
const CGFloat kSLTrackpadDoubleTapMaxDistancePt = 36.0;
const CGFloat kSLTrackpadPinchEngageDeltaPt = 14.0;
const CGFloat kSLTrackpadPinchStepPt = 28.0;
const CGFloat kSLTrackpadThreeFingerDragThresholdPt = 8.0;
const CGFloat kSLTrackpadThreeFingerTapMaxDistancePt = 16.0;
const NSTimeInterval kSLTrackpadThreeFingerTapMaxDuration = 0.32;
const CGFloat kSLTrackpadSystemSwipeThresholdPt = 45.0;

static const CGFloat kSLTrackpadScrollMultiplier = 10.0;
static const CGFloat kSLTrackpadTwoFingerScrollEngagePt = 8.0;
static const NSTimeInterval kSLTrackpadDoubleTapHoldHapticDelay = 0.12;
static const CGFloat kSLTrackpadDoubleTapDragHapticMovePt = 3.0;
static const NSTimeInterval kSLTrackpadMultiFingerLandingGrace = 0.045;
static const CGFloat kSLTrackpadPointerGraceBypassPt = 6.0;
static const CGFloat kSLTrackpadInertiaMinStartVelocity = 180.0;
static const CGFloat kSLTrackpadInertiaStopVelocity = 25.0;
static const CGFloat kSLTrackpadInertiaDecayRate = 5.0;
static const NSTimeInterval kSLTrackpadInertiaMaxDuration = 2.5;
static const NSTimeInterval kSLTrackpadInertiaFreshnessWindow = 0.10;
static const int16_t kSLTrackpadWindowsPinchWheelDelta = 120;

typedef NS_ENUM(NSInteger, SLTwoFingerMode) {
    SLTwoFingerModeUndecided = 0,
    SLTwoFingerModeScroll = 1,
    SLTwoFingerModePinch = 2,
};

typedef NS_ENUM(NSInteger, SLTrackpadSwipeDirection) {
    SLTrackpadSwipeLeft = 0,
    SLTrackpadSwipeRight = 1,
    SLTrackpadSwipeUp = 2,
    SLTrackpadSwipeDown = 3,
};

static int16_t ClampInt16(double value) {
    if (value > (double)SHRT_MAX) {
        return SHRT_MAX;
    }
    if (value < (double)SHRT_MIN) {
        return SHRT_MIN;
    }
    return (int16_t)trunc(value);
}

static CGPoint ComputeCentroid(const CGPoint *points, NSUInteger count) {
    if (points == NULL || count == 0) {
        return CGPointZero;
    }
    double sumX = 0.0;
    double sumY = 0.0;
    for (NSUInteger i = 0; i < count; i++) {
        sumX += points[i].x;
        sumY += points[i].y;
    }
    return CGPointMake((CGFloat)(sumX / (double)count), (CGFloat)(sumY / (double)count));
}

static CGFloat PointDistance(CGPoint a, CGPoint b) {
    return (CGFloat)hypot((double)(b.x - a.x), (double)(b.y - a.y));
}

static CGFloat BasePointerScaleForViewSize(CGSize viewSize) {
    double width = viewSize.width;
    double height = viewSize.height;
    if (!(width > 0.0) || !(height > 0.0) || isnan(width) || isnan(height)) {
        return 1.15;
    }
    // Isotropic reference scale based on geometric mean so portrait, landscape,
    // iPhone, and iPad feel balanced without X/Y aspect distortion.
    double span = sqrt(width * height);
    double rawScale = 720.0 / fmax(span, 320.0);
    if (rawScale < 0.95) {
        return 0.95;
    }
    if (rawScale > 1.35) {
        return 1.35;
    }
    return (CGFloat)rawScale;
}

BOOL SLTrackpadIsMacOSHostPlatform(NSString * _Nullable hostPlatform) {
    if (hostPlatform.length == 0) {
        return NO;
    }
    NSString *trimmed = [[hostPlatform stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]] lowercaseString];
    return [trimmed isEqualToString:@"macos"];
}

BOOL SLTouchModeIsNativeSupportedForHostPlatform(NSString * _Nullable hostPlatform) {
    return !SLTrackpadIsMacOSHostPlatform(hostPlatform);
}

NSInteger SLEffectiveTouchModeValueForHostPlatform(NSInteger savedTouchMode,
                                                   NSString * _Nullable hostPlatform,
                                                   BOOL * _Nullable didFallbackToTrackpad) {
    // 0 = Relative (Trackpad), 1 = Absolute (Touchscreen), 2 = Native Multi-Touch
    if (savedTouchMode == 2 && !SLTouchModeIsNativeSupportedForHostPlatform(hostPlatform)) {
        if (didFallbackToTrackpad != NULL) {
            *didFallbackToTrackpad = YES;
        }
        return 0;
    }
    if (didFallbackToTrackpad != NULL) {
        *didFallbackToTrackpad = NO;
    }
    if (savedTouchMode < 0 || savedTouchMode > 2) {
        return 0;
    }
    return savedTouchMode;
}

SLTrackpadThreeFingerGestureMode SLTrackpadLoadThreeFingerGesturePreference(NSUserDefaults * _Nullable defaults) {
    NSUserDefaults *store = defaults ?: NSUserDefaults.standardUserDefaults;
    id raw = [store objectForKey:kSideLanternTrackpadThreeFingerGestureKey];
    if ([raw isKindOfClass:[NSNumber class]]) {
        NSInteger value = [(NSNumber *)raw integerValue];
        if (value >= SLTrackpadThreeFingerGestureFollowHost && value <= SLTrackpadThreeFingerGestureSystemGestures) {
            return (SLTrackpadThreeFingerGestureMode)value;
        }
    }
    return SLTrackpadThreeFingerGestureFollowHost;
}

void SLTrackpadSaveThreeFingerGesturePreference(SLTrackpadThreeFingerGestureMode mode,
                                                NSUserDefaults * _Nullable defaults) {
    NSUserDefaults *store = defaults ?: NSUserDefaults.standardUserDefaults;
    NSInteger clamped = mode;
    if (clamped < SLTrackpadThreeFingerGestureFollowHost || clamped > SLTrackpadThreeFingerGestureSystemGestures) {
        clamped = SLTrackpadThreeFingerGestureFollowHost;
    }
    [store setInteger:clamped forKey:kSideLanternTrackpadThreeFingerGestureKey];
}

SLTrackpadScrollDirectionMode SLTrackpadLoadScrollDirectionPreference(NSUserDefaults * _Nullable defaults) {
    NSUserDefaults *store = defaults ?: NSUserDefaults.standardUserDefaults;
    id raw = [store objectForKey:kSideLanternTrackpadScrollDirectionKey];
    if ([raw isKindOfClass:[NSNumber class]]) {
        NSInteger value = [(NSNumber *)raw integerValue];
        if (value >= SLTrackpadScrollDirectionFollowHost && value <= SLTrackpadScrollDirectionTraditional) {
            return (SLTrackpadScrollDirectionMode)value;
        }
    }
    return SLTrackpadScrollDirectionFollowHost;
}

void SLTrackpadSaveScrollDirectionPreference(SLTrackpadScrollDirectionMode mode,
                                             NSUserDefaults * _Nullable defaults) {
    NSUserDefaults *store = defaults ?: NSUserDefaults.standardUserDefaults;
    NSInteger clamped = mode;
    if (clamped < SLTrackpadScrollDirectionFollowHost || clamped > SLTrackpadScrollDirectionTraditional) {
        clamped = SLTrackpadScrollDirectionFollowHost;
    }
    [store setInteger:clamped forKey:kSideLanternTrackpadScrollDirectionKey];
}

CGFloat SLTrackpadClampPointerSpeed(CGFloat speed) {
    double value = (double)speed;
    if (isnan(value) || isinf(value)) {
        return kSLTrackpadPointerSpeedDefault;
    }
    if (value < (double)kSLTrackpadPointerSpeedMin) {
        return kSLTrackpadPointerSpeedMin;
    }
    if (value > (double)kSLTrackpadPointerSpeedMax) {
        return kSLTrackpadPointerSpeedMax;
    }
    return (CGFloat)value;
}

CGFloat SLTrackpadQuantizePointerSpeed(CGFloat speed) {
    double clamped = (double)SLTrackpadClampPointerSpeed(speed);
    double steps = round(clamped / (double)kSLTrackpadPointerSpeedStep);
    return SLTrackpadClampPointerSpeed((CGFloat)(steps * (double)kSLTrackpadPointerSpeedStep));
}

CGFloat SLTrackpadLoadPointerSpeedPreference(NSUserDefaults * _Nullable defaults) {
    NSUserDefaults *store = defaults ?: NSUserDefaults.standardUserDefaults;
    id raw = [store objectForKey:kSideLanternTrackpadPointerSpeedKey];
    if ([raw isKindOfClass:[NSNumber class]]) {
        return SLTrackpadClampPointerSpeed((CGFloat)[(NSNumber *)raw doubleValue]);
    }
    return kSLTrackpadPointerSpeedDefault;
}

void SLTrackpadSavePointerSpeedPreference(CGFloat speed,
                                          NSUserDefaults * _Nullable defaults) {
    NSUserDefaults *store = defaults ?: NSUserDefaults.standardUserDefaults;
    CGFloat clamped = SLTrackpadClampPointerSpeed(speed);
    [store setDouble:(double)clamped forKey:kSideLanternTrackpadPointerSpeedKey];
}

NSNumber * _Nullable SLTrackpadParseOptionalBoolTag(NSString * _Nullable rawValue) {
    if (rawValue == nil) {
        return nil;
    }
    NSString *trimmed = [[rawValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]] lowercaseString];
    if (trimmed.length == 0) {
        return nil;
    }
    if ([trimmed isEqualToString:@"1"] || [trimmed isEqualToString:@"true"] || [trimmed isEqualToString:@"yes"]) {
        return @YES;
    }
    if ([trimmed isEqualToString:@"0"] || [trimmed isEqualToString:@"false"] || [trimmed isEqualToString:@"no"]) {
        return @NO;
    }
    return nil;
}

@implementation SLTrackpadConfiguration

- (instancetype)init {
    self = [super init];
    if (self) {
        _pointerSpeed = kSLTrackpadPointerSpeedDefault;
    }
    return self;
}

- (void)setPointerSpeed:(CGFloat)pointerSpeed {
    _pointerSpeed = SLTrackpadClampPointerSpeed(pointerSpeed);
}

+ (instancetype)configurationWithHostPlatform:(nullable NSString *)hostPlatform
                          hostThreeFingerDrag:(nullable NSNumber *)hostThreeFingerDrag
                            hostNaturalScroll:(nullable NSNumber *)hostNaturalScroll
                                     defaults:(nullable NSUserDefaults *)defaults {
    SLTrackpadConfiguration *config = [[SLTrackpadConfiguration alloc] init];
    config.isMacOSHost = SLTrackpadIsMacOSHostPlatform(hostPlatform);
    config.hostTrackpadThreeFingerDrag = hostThreeFingerDrag;
    config.hostNaturalScroll = hostNaturalScroll;
    config.threeFingerGesturePreference = SLTrackpadLoadThreeFingerGesturePreference(defaults);
    config.scrollDirectionPreference = SLTrackpadLoadScrollDirectionPreference(defaults);
    config.pointerSpeed = SLTrackpadLoadPointerSpeedPreference(defaults);
    return config;
}

- (id)copyWithZone:(NSZone *)zone {
    SLTrackpadConfiguration *copy = [[[self class] allocWithZone:zone] init];
    copy.isMacOSHost = self.isMacOSHost;
    copy.hostTrackpadThreeFingerDrag = self.hostTrackpadThreeFingerDrag;
    copy.hostNaturalScroll = self.hostNaturalScroll;
    copy.threeFingerGesturePreference = self.threeFingerGesturePreference;
    copy.scrollDirectionPreference = self.scrollDirectionPreference;
    copy.pointerSpeed = self.pointerSpeed;
    return copy;
}

- (BOOL)effectiveNaturalScroll {
    switch (self.scrollDirectionPreference) {
        case SLTrackpadScrollDirectionNatural:
            return YES;
        case SLTrackpadScrollDirectionTraditional:
            return NO;
        case SLTrackpadScrollDirectionFollowHost:
        default:
            if (self.hostNaturalScroll != nil) {
                return self.hostNaturalScroll.boolValue;
            }
            // OS defaults when connecting to older hosts that do not advertise <HostNaturalScroll>:
            // macOS defaults to Natural Scroll ON; Windows defaults to Natural Scroll OFF.
            return self.isMacOSHost;
    }
}

- (SLTrackpadEffectiveThreeFingerMode)effectiveThreeFingerMode {
    switch (self.threeFingerGesturePreference) {
        case SLTrackpadThreeFingerGestureDrag:
            return SLTrackpadEffectiveThreeFingerDrag;
        case SLTrackpadThreeFingerGestureSystemGestures:
            return SLTrackpadEffectiveThreeFingerSystemGestures;
        case SLTrackpadThreeFingerGestureFollowHost:
        default:
            if (self.hostTrackpadThreeFingerDrag != nil) {
                return self.hostTrackpadThreeFingerDrag.boolValue
                    ? SLTrackpadEffectiveThreeFingerDrag
                    : SLTrackpadEffectiveThreeFingerSystemGestures;
            }
            // Both macOS and Windows default to three-finger drag OFF (system gestures).
            return SLTrackpadEffectiveThreeFingerSystemGestures;
    }
}

@end

@implementation SLTrackpadEngine {
    CGPoint _originalLocation;
    CGPoint _lastLocation;
    NSTimeInterval _lastMoveTimestamp;
    NSTimeInterval _singleFingerDownTimestamp;
    BOOL _pointerEngaged;
    BOOL _touchMoved;
    BOOL _suppressUntilAllUp;

    BOOL _isLeftButtonDragging;
    BOOL _isThreeFingerDragging;
    NSUInteger _peakTouchCount;

    // Fractional accumulators for sub-pixel pointer and scroll precision
    double _pointerAccumX;
    double _pointerAccumY;
    double _scrollAccumV;
    double _scrollAccumH;

    // Double-tap-and-hold drag tracking
    BOOL _hasLastSingleTap;
    NSTimeInterval _lastSingleTapTimestamp;
    CGPoint _lastSingleTapLocation;
    BOOL _pendingDoubleTapDragHaptic;

    // Two-finger scroll & pinch disambiguation
    SLTwoFingerMode _twoFingerMode;
    BOOL _twoFingerInitialized;
    CGPoint _twoFingerStartCentroid;
    CGPoint _twoFingerLastCentroid;
    CGFloat _twoFingerStartDistance;
    CGFloat _twoFingerLastDistance;
    CGFloat _pinchAccumulator;

    // Momentum / inertia scrolling
    BOOL _isInertiaActive;
    double _scrollVelocityV;
    double _scrollVelocityH;
    NSTimeInterval _lastScrollMoveTimestamp;
    NSTimeInterval _inertiaElapsed;

    // Three- and four-finger tracking
    NSUInteger _multiFingerActiveCount;
    CGPoint _multiFingerStartCentroid;
    CGPoint _multiFingerLastCentroid;
    NSTimeInterval _multiFingerStartTimestamp;
    BOOL _systemGestureFired;

    // Held modifier tracking for guaranteed zero-stuck-key release
    SLTrackpadModifierFlags _heldModifiers;
}

@synthesize isLeftButtonDragging = _isLeftButtonDragging;
@synthesize isThreeFingerDragging = _isThreeFingerDragging;
@synthesize isInertiaActive = _isInertiaActive;
@synthesize peakTouchCount = _peakTouchCount;

+ (CGFloat)pointerAccelerationGainForSpeed:(CGFloat)pointsPerSecond {
    double speed = pointsPerSecond;
    if (!(speed > 0.0) || isnan(speed)) {
        return 0.75;
    }
    // Smooth, strictly monotonic velocity-adaptive curve:
    //   slow   (0..50 pt/s):    0.75 .. 0.83 (pixel-accurate aiming)
    //   medium (~300 pt/s):     ~1.40
    //   fast   (>= 1200 pt/s):  3.80 .. 4.20 (smooth sweep across 4K screens)
    double normalized = speed / 1200.0;
    if (normalized <= 1.0) {
        return (CGFloat)(0.75 + 3.05 * pow(normalized, 1.15));
    }
    // Gentle logarithmic tail above 1200 pt/s capped at 4.20
    double extra = 0.40 * log1p(normalized - 1.0);
    double gain = 3.80 + fmin(extra, 0.40);
    return (CGFloat)gain;
}

- (instancetype)init {
    return [self initWithConfiguration:nil];
}

- (instancetype)initWithConfiguration:(nullable SLTrackpadConfiguration *)configuration {
    self = [super init];
    if (self) {
        _configuration = configuration ? [configuration copy] : [[SLTrackpadConfiguration alloc] init];
    }
    return self;
}

- (NSUInteger)heldModifierCount {
    NSUInteger count = 0;
    uint8_t mask = _heldModifiers;
    while (mask != 0) {
        count += (mask & 1u);
        mask >>= 1u;
    }
    return count;
}

#pragma mark - Internal Helpers

- (void)stopInertia {
    if (_isInertiaActive) {
        _isInertiaActive = NO;
        _scrollVelocityV = 0.0;
        _scrollVelocityH = 0.0;
        _inertiaElapsed = 0.0;
        [self.delegate trackpadEngine:self setInertiaActive:NO];
    } else {
        _scrollVelocityV = 0.0;
        _scrollVelocityH = 0.0;
        _inertiaElapsed = 0.0;
    }
}

- (void)resetAccumulators {
    _pointerAccumX = 0.0;
    _pointerAccumY = 0.0;
    _scrollAccumV = 0.0;
    _scrollAccumH = 0.0;
}

- (void)releaseLeftDragIfNeeded {
    _pendingDoubleTapDragHaptic = NO;
    if (_isLeftButtonDragging) {
        _isLeftButtonDragging = NO;
        _isThreeFingerDragging = NO;
        [self.delegate trackpadEngine:self sendMouseButton:SLTrackpadMouseButtonLeft pressed:NO];
    } else {
        _isThreeFingerDragging = NO;
    }
}

- (void)releaseAllHeldModifiers {
    if (_heldModifiers == SLTrackpadModifierNone) {
        return;
    }
    static const struct {
        SLTrackpadModifierFlags flag;
        uint16_t vk;
    } kModifierTable[] = {
        { SLTrackpadModifierMeta, SLTrackpadVKLeftWin },
        { SLTrackpadModifierShift, 0xA0 },
        { SLTrackpadModifierAlt, 0xA4 },
        { SLTrackpadModifierCtrl, SLTrackpadVKLeftControl },
    };
    for (size_t i = 0; i < sizeof(kModifierTable) / sizeof(kModifierTable[0]); i++) {
        if (_heldModifiers & kModifierTable[i].flag) {
            _heldModifiers &= ~kModifierTable[i].flag;
            [self.delegate trackpadEngine:self
                              sendKeyCode:kModifierTable[i].vk
                                     down:NO
                                modifiers:_heldModifiers];
        }
    }
    _heldModifiers = SLTrackpadModifierNone;
}

- (void)emitPointerDeltaX:(CGFloat)dx deltaY:(CGFloat)dy dt:(NSTimeInterval)dt viewSize:(CGSize)viewSize {
    if (dx == 0.0 && dy == 0.0) {
        return;
    }
    double clampedDt = dt;
    if (!(clampedDt > 0.0) || isnan(clampedDt)) {
        clampedDt = 0.016;
    } else if (clampedDt < 0.004) {
        clampedDt = 0.004;
    } else if (clampedDt > 0.080) {
        clampedDt = 0.080;
    }

    double dist = hypot((double)dx, (double)dy);
    CGFloat speed = (CGFloat)(dist / clampedDt);
    CGFloat gain = [SLTrackpadEngine pointerAccelerationGainForSpeed:speed];
    CGFloat baseScale = BasePointerScaleForViewSize(viewSize);
    CGFloat pointerSpeed = SLTrackpadClampPointerSpeed(self.configuration ? self.configuration.pointerSpeed : kSLTrackpadPointerSpeedDefault);

    _pointerAccumX += (double)dx * (double)baseScale * (double)gain * (double)pointerSpeed;
    _pointerAccumY += (double)dy * (double)baseScale * (double)gain * (double)pointerSpeed;

    int16_t emitX = ClampInt16(_pointerAccumX);
    int16_t emitY = ClampInt16(_pointerAccumY);
    if (emitX != 0 || emitY != 0) {
        _pointerAccumX -= (double)emitX;
        _pointerAccumY -= (double)emitY;
        [self.delegate trackpadEngine:self sendMouseMoveDeltaX:emitX deltaY:emitY];
    }
}

- (void)emitScrollDeltaX:(CGFloat)dx deltaY:(CGFloat)dy dt:(NSTimeInterval)dt timestamp:(NSTimeInterval)timestamp {
    double sign = self.configuration.effectiveNaturalScroll ? 1.0 : -1.0;
    double rawV = sign * (double)dy * (double)kSLTrackpadScrollMultiplier;
    double rawH = -sign * (double)dx * (double)kSLTrackpadScrollMultiplier;

    _scrollAccumV += rawV;
    _scrollAccumH += rawH;

    int16_t emitV = ClampInt16(_scrollAccumV);
    int16_t emitH = ClampInt16(_scrollAccumH);
    if (emitV != 0) {
        _scrollAccumV -= (double)emitV;
        [self.delegate trackpadEngine:self sendHighResVerticalScroll:emitV];
    }
    if (emitH != 0) {
        _scrollAccumH -= (double)emitH;
        [self.delegate trackpadEngine:self sendHighResHorizontalScroll:emitH];
    }

    double clampedDt = dt;
    if (!(clampedDt > 0.0) || isnan(clampedDt)) {
        clampedDt = 0.016;
    } else if (clampedDt < 0.004) {
        clampedDt = 0.004;
    } else if (clampedDt > 0.080) {
        clampedDt = 0.080;
    }
    double instVelV = rawV / clampedDt;
    double instVelH = rawH / clampedDt;
    _scrollVelocityV = 0.65 * instVelV + 0.35 * _scrollVelocityV;
    _scrollVelocityH = 0.65 * instVelH + 0.35 * _scrollVelocityH;
    _lastScrollMoveTimestamp = timestamp;
}

- (void)emitKeyChord:(uint16_t)virtualKeyCode modifiers:(SLTrackpadModifierFlags)modifiers {
    id<SLTrackpadEngineDelegate> delegate = self.delegate;
    if ([delegate respondsToSelector:@selector(trackpadEngine:sendKeyChordWithKeyCode:modifiers:)]) {
        [delegate trackpadEngine:self sendKeyChordWithKeyCode:virtualKeyCode modifiers:modifiers];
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

    for (size_t i = 0; i < sizeof(kPressOrder) / sizeof(kPressOrder[0]); i++) {
        if (modifiers & kPressOrder[i].flag) {
            _heldModifiers |= kPressOrder[i].flag;
            [delegate trackpadEngine:self sendKeyCode:kPressOrder[i].vk down:YES modifiers:_heldModifiers];
        }
    }

    [delegate trackpadEngine:self sendKeyCode:virtualKeyCode down:YES modifiers:_heldModifiers];
    [delegate trackpadEngine:self sendKeyCode:virtualKeyCode down:NO modifiers:_heldModifiers];

    for (NSInteger i = (NSInteger)(sizeof(kPressOrder) / sizeof(kPressOrder[0])) - 1; i >= 0; i--) {
        if (modifiers & kPressOrder[i].flag) {
            _heldModifiers &= ~kPressOrder[i].flag;
            [delegate trackpadEngine:self sendKeyCode:kPressOrder[i].vk down:NO modifiers:_heldModifiers];
        }
    }
}

- (void)emitPinchStepZoomIn:(BOOL)zoomIn {
    if (self.configuration.isMacOSHost) {
        uint16_t keyCode = zoomIn ? SLTrackpadVKEqual : SLTrackpadVKMinus;
        [self emitKeyChord:keyCode modifiers:SLTrackpadModifierMeta];
        return;
    }

    int16_t wheelDelta = zoomIn ? kSLTrackpadWindowsPinchWheelDelta : (int16_t)(-kSLTrackpadWindowsPinchWheelDelta);
    id<SLTrackpadEngineDelegate> delegate = self.delegate;
    if ([delegate respondsToSelector:@selector(trackpadEngine:sendCtrlHighResVerticalScroll:)]) {
        [delegate trackpadEngine:self sendCtrlHighResVerticalScroll:wheelDelta];
        return;
    }

    _heldModifiers |= SLTrackpadModifierCtrl;
    [delegate trackpadEngine:self sendKeyCode:SLTrackpadVKLeftControl down:YES modifiers:_heldModifiers];
    [delegate trackpadEngine:self sendHighResVerticalScroll:wheelDelta];
    _heldModifiers &= ~SLTrackpadModifierCtrl;
    [delegate trackpadEngine:self sendKeyCode:SLTrackpadVKLeftControl down:NO modifiers:_heldModifiers];
}

- (void)emitSystemGestureForDirection:(SLTrackpadSwipeDirection)direction {
    _systemGestureFired = YES;
    _touchMoved = YES;
    _suppressUntilAllUp = YES;
    [self.delegate trackpadEngine:self triggerHapticFeedback:SLTrackpadHapticSystemGesture];

    if (self.configuration.isMacOSHost) {
        switch (direction) {
            case SLTrackpadSwipeLeft:
                [self emitKeyChord:SLTrackpadVKRightArrow modifiers:SLTrackpadModifierCtrl];
                break;
            case SLTrackpadSwipeRight:
                [self emitKeyChord:SLTrackpadVKLeftArrow modifiers:SLTrackpadModifierCtrl];
                break;
            case SLTrackpadSwipeUp:
                [self emitKeyChord:SLTrackpadVKUpArrow modifiers:SLTrackpadModifierCtrl];
                break;
            case SLTrackpadSwipeDown:
                [self emitKeyChord:SLTrackpadVKDownArrow modifiers:SLTrackpadModifierCtrl];
                break;
        }
        return;
    }

    switch (direction) {
        case SLTrackpadSwipeLeft:
            [self emitKeyChord:SLTrackpadVKRightArrow modifiers:(SLTrackpadModifierCtrl | SLTrackpadModifierMeta)];
            break;
        case SLTrackpadSwipeRight:
            [self emitKeyChord:SLTrackpadVKLeftArrow modifiers:(SLTrackpadModifierCtrl | SLTrackpadModifierMeta)];
            break;
        case SLTrackpadSwipeUp:
            [self emitKeyChord:SLTrackpadVKTab modifiers:SLTrackpadModifierMeta];
            break;
        case SLTrackpadSwipeDown:
            [self emitKeyChord:SLTrackpadVKKeyD modifiers:SLTrackpadModifierMeta];
            break;
    }
}

#pragma mark - Touch Lifecycle

- (void)handleTouchesBeganWithActivePoints:(const CGPoint *)points
                                     count:(NSUInteger)count
                                  viewSize:(CGSize)viewSize
                                 timestamp:(NSTimeInterval)timestamp {
    (void)viewSize;
    if (points == NULL || count == 0) {
        return;
    }

    // Any new finger down immediately halts scroll momentum.
    [self stopInertia];
    [self.delegate trackpadEngineCancelLongPressDragTimer:self];

    if (count > _peakTouchCount) {
        _peakTouchCount = count;
    }

    if (count == 1) {
        if (_peakTouchCount >= 2) {
            // Still inside an unfinished multi-finger gesture; never revert to 1-finger cursor motion.
            _suppressUntilAllUp = YES;
            return;
        }
        _suppressUntilAllUp = NO;
        _pointerEngaged = NO;
        _singleFingerDownTimestamp = timestamp;
        _touchMoved = NO;
        _systemGestureFired = NO;
        _multiFingerActiveCount = 0;
        _twoFingerMode = SLTwoFingerModeUndecided;
        _twoFingerInitialized = NO;
        _pinchAccumulator = 0.0;
        _lastScrollMoveTimestamp = 0.0;
        _pendingDoubleTapDragHaptic = NO;
        [self resetAccumulators];

        CGPoint p = points[0];
        _originalLocation = p;
        _lastLocation = p;
        _lastMoveTimestamp = timestamp;

        // Check double-tap-and-hold drag window.
        BOOL withinWindow = _hasLastSingleTap &&
            (timestamp >= _lastSingleTapTimestamp) &&
            ((timestamp - _lastSingleTapTimestamp) <= kSLTrackpadDoubleTapWindow) &&
            (PointDistance(p, _lastSingleTapLocation) <= kSLTrackpadDoubleTapMaxDistancePt);
        _hasLastSingleTap = NO;

        if (withinWindow && !_isLeftButtonDragging) {
            [self.delegate trackpadEngineReleasePendingClick:self];
            _isLeftButtonDragging = YES;
            _isThreeFingerDragging = NO;
            _pointerEngaged = YES;
            _pendingDoubleTapDragHaptic = YES;
            [self.delegate trackpadEngine:self sendMouseButton:SLTrackpadMouseButtonLeft pressed:YES];
            [self.delegate trackpadEngine:self scheduleLongPressDragAfter:kSLTrackpadDoubleTapHoldHapticDelay];
        } else if (!_isLeftButtonDragging) {
            [self.delegate trackpadEngine:self scheduleLongPressDragAfter:kSLTrackpadLongPressDragDelay];
        }
        return;
    }

    // Multi-touch landing cancels double-tap-drag chaining and any active 1-finger drag only if not yet dragging.
    _hasLastSingleTap = NO;

    if (count == 2) {
        if (_isLeftButtonDragging && !_isThreeFingerDragging) {
            // Keep existing 1-finger drag undisturbed if a second finger accidentally brushed the screen?
            // Safer: cancel cleanly when promoting to 2-finger gesture if user hasn't moved far, otherwise ignore.
            return;
        }
        _twoFingerMode = SLTwoFingerModeUndecided;
        _twoFingerInitialized = YES;
        _pinchAccumulator = 0.0;
        _scrollAccumV = 0.0;
        _scrollAccumH = 0.0;
        _scrollVelocityV = 0.0;
        _scrollVelocityH = 0.0;
        _lastScrollMoveTimestamp = 0.0;
        _pendingDoubleTapDragHaptic = NO;
        _twoFingerStartCentroid = ComputeCentroid(points, 2);
        _twoFingerLastCentroid = _twoFingerStartCentroid;
        _twoFingerStartDistance = PointDistance(points[0], points[1]);
        _twoFingerLastDistance = _twoFingerStartDistance;
        _originalLocation = _twoFingerStartCentroid;
        _lastLocation = _twoFingerStartCentroid;
        _lastMoveTimestamp = timestamp;
        _touchMoved = NO;
        return;
    }

    if (count == 3 || count >= 4) {
        if (_isThreeFingerDragging && count >= 4) {
            // Already actively 3-finger dragging; keep drag clean until lift/cancel.
            return;
        }
        if (_isLeftButtonDragging && !_isThreeFingerDragging) {
            [self releaseLeftDragIfNeeded];
        }
        BOOL wasTwoFingerCommitted = (_twoFingerMode != SLTwoFingerModeUndecided);
        _twoFingerMode = SLTwoFingerModeUndecided;
        _twoFingerInitialized = NO;
        _pinchAccumulator = 0.0;
        _scrollVelocityV = 0.0;
        _scrollVelocityH = 0.0;
        _lastScrollMoveTimestamp = 0.0;
        _pendingDoubleTapDragHaptic = NO;
        _multiFingerActiveCount = count;
        _multiFingerStartCentroid = ComputeCentroid(points, count);
        _multiFingerLastCentroid = _multiFingerStartCentroid;
        _multiFingerStartTimestamp = timestamp;
        _lastMoveTimestamp = timestamp;
        _systemGestureFired = NO;
        _touchMoved = wasTwoFingerCommitted;
        [self resetAccumulators];
    }
}

- (void)handleTouchesMovedWithActivePoints:(const CGPoint *)points
                                     count:(NSUInteger)count
                                  viewSize:(CGSize)viewSize
                                 timestamp:(NSTimeInterval)timestamp {
    if (points == NULL || count == 0 || _peakTouchCount == 0) {
        return;
    }
    if (_suppressUntilAllUp) {
        return;
    }

    // Never allow staggered lifts observed inside touchesMoved: (e.g. UIKit marking one touch
    // Ended before touchesEnded: fires) to fall back into lower-finger cursor/scroll handling.
    // Returning without mutating state lets the immediately following touchesEnded: finalize
    // 2-/3-finger taps, scroll inertia, drag release, and remaining-finger suppression cleanly.
    if (_peakTouchCount >= 2 && count < _peakTouchCount) {
        return;
    }

    NSTimeInterval dt = timestamp - _lastMoveTimestamp;

    if (count == 1) {
        if (_peakTouchCount != 1) {
            _suppressUntilAllUp = YES;
            return;
        }
        CGPoint current = points[0];
        if (!_pointerEngaged && !_isLeftButtonDragging) {
            NSTimeInterval sinceDown = timestamp - _singleFingerDownTimestamp;
            CGFloat distFromOrigin = PointDistance(current, _originalLocation);
            if (sinceDown < kSLTrackpadMultiFingerLandingGrace && distFromOrigin < kSLTrackpadPointerGraceBypassPt) {
                _lastLocation = current;
                _lastMoveTimestamp = timestamp;
                return;
            }
            _pointerEngaged = YES;
        }

        CGFloat dx = current.x - _lastLocation.x;
        CGFloat dy = current.y - _lastLocation.y;
        _lastLocation = current;
        _lastMoveTimestamp = timestamp;

        [self emitPointerDeltaX:dx deltaY:dy dt:dt viewSize:viewSize];

        if (_pendingDoubleTapDragHaptic && _isLeftButtonDragging && !_isThreeFingerDragging &&
            PointDistance(current, _originalLocation) >= kSLTrackpadDoubleTapDragHapticMovePt) {
            _pendingDoubleTapDragHaptic = NO;
            [self.delegate trackpadEngineCancelLongPressDragTimer:self];
            [self.delegate trackpadEngine:self triggerHapticFeedback:SLTrackpadHapticDragEngage];
        }

        if (!_touchMoved && PointDistance(current, _originalLocation) >= kSLTrackpadMoveDeadzonePt) {
            _touchMoved = YES;
            if (!_isLeftButtonDragging) {
                [self.delegate trackpadEngineCancelLongPressDragTimer:self];
            }
        }
        return;
    }

    if (count == 2) {
        if (_isLeftButtonDragging && !_isThreeFingerDragging) {
            return;
        }
        CGPoint centroid = ComputeCentroid(points, 2);
        CGFloat distance = PointDistance(points[0], points[1]);
        if (!_twoFingerInitialized) {
            _twoFingerInitialized = YES;
            _twoFingerMode = SLTwoFingerModeUndecided;
            _pinchAccumulator = 0.0;
            _twoFingerStartCentroid = centroid;
            _twoFingerLastCentroid = centroid;
            _twoFingerStartDistance = distance;
            _twoFingerLastDistance = distance;
            _lastLocation = centroid;
            _lastMoveTimestamp = timestamp;
            return;
        }

        CGFloat dCentroidX = centroid.x - _twoFingerLastCentroid.x;
        CGFloat dCentroidY = centroid.y - _twoFingerLastCentroid.y;
        CGFloat dDistance = distance - _twoFingerLastDistance;

        _twoFingerLastCentroid = centroid;
        _twoFingerLastDistance = distance;
        _lastLocation = centroid;
        _lastMoveTimestamp = timestamp;

        CGFloat totalCentroidDist = PointDistance(centroid, _twoFingerStartCentroid);
        CGFloat totalPinchDelta = (CGFloat)fabs((double)(distance - _twoFingerStartDistance));

        BOOL justEnteredPinch = NO;
        if (_twoFingerMode == SLTwoFingerModeUndecided) {
            if (totalPinchDelta >= kSLTrackpadPinchEngageDeltaPt &&
                totalPinchDelta > totalCentroidDist * 1.25) {
                _twoFingerMode = SLTwoFingerModePinch;
                _touchMoved = YES;
                _pinchAccumulator = distance - _twoFingerStartDistance;
                justEnteredPinch = YES;
            } else if (totalCentroidDist >= kSLTrackpadTwoFingerScrollEngagePt &&
                       totalCentroidDist >= totalPinchDelta) {
                _twoFingerMode = SLTwoFingerModeScroll;
                _touchMoved = YES;
                // Emit initial scroll displacement from start centroid cleanly.
                [self emitScrollDeltaX:(centroid.x - _twoFingerStartCentroid.x)
                                deltaY:(centroid.y - _twoFingerStartCentroid.y)
                                    dt:dt
                             timestamp:timestamp];
                return;
            } else if (totalCentroidDist >= kSLTrackpadMoveDeadzonePt || totalPinchDelta >= kSLTrackpadMoveDeadzonePt) {
                _touchMoved = YES;
            }
        }

        if (_twoFingerMode == SLTwoFingerModeScroll) {
            [self emitScrollDeltaX:dCentroidX deltaY:dCentroidY dt:dt timestamp:timestamp];
        } else if (_twoFingerMode == SLTwoFingerModePinch) {
            if (!justEnteredPinch) {
                _pinchAccumulator += dDistance;
            }
            while (fabs((double)_pinchAccumulator) >= (double)kSLTrackpadPinchStepPt) {
                BOOL zoomIn = (_pinchAccumulator > 0.0);
                _pinchAccumulator -= zoomIn ? kSLTrackpadPinchStepPt : -kSLTrackpadPinchStepPt;
                [self emitPinchStepZoomIn:zoomIn];
            }
        }
        return;
    }

    if (count == 3) {
        CGPoint centroid = ComputeCentroid(points, 3);
        if (_multiFingerActiveCount != 3) {
            _twoFingerMode = SLTwoFingerModeUndecided;
            _twoFingerInitialized = NO;
            _pinchAccumulator = 0.0;
            _scrollVelocityV = 0.0;
            _scrollVelocityH = 0.0;
            _lastScrollMoveTimestamp = 0.0;
            _multiFingerActiveCount = 3;
            _multiFingerStartCentroid = centroid;
            _multiFingerLastCentroid = centroid;
            _multiFingerStartTimestamp = timestamp;
            _lastMoveTimestamp = timestamp;
            return;
        }

        CGFloat dx = centroid.x - _multiFingerLastCentroid.x;
        CGFloat dy = centroid.y - _multiFingerLastCentroid.y;
        _multiFingerLastCentroid = centroid;
        _lastMoveTimestamp = timestamp;

        CGFloat totalDx = centroid.x - _multiFingerStartCentroid.x;
        CGFloat totalDy = centroid.y - _multiFingerStartCentroid.y;
        CGFloat totalDist = (CGFloat)hypot((double)totalDx, (double)totalDy);

        if (totalDist >= kSLTrackpadThreeFingerTapMaxDistancePt) {
            _touchMoved = YES;
        }

        if (self.configuration.effectiveThreeFingerMode == SLTrackpadEffectiveThreeFingerDrag) {
            if (!_isThreeFingerDragging && totalDist >= kSLTrackpadThreeFingerDragThresholdPt) {
                _isThreeFingerDragging = YES;
                _isLeftButtonDragging = YES;
                _touchMoved = YES;
                [self.delegate trackpadEngineReleasePendingClick:self];
                [self.delegate trackpadEngine:self sendMouseButton:SLTrackpadMouseButtonLeft pressed:YES];
                [self.delegate trackpadEngine:self triggerHapticFeedback:SLTrackpadHapticDragEngage];
                [self emitPointerDeltaX:totalDx deltaY:totalDy dt:dt viewSize:viewSize];
                return;
            }
            if (_isThreeFingerDragging) {
                [self emitPointerDeltaX:dx deltaY:dy dt:dt viewSize:viewSize];
            }
        } else {
            // Effective system gestures mode: 3-finger swipe triggers host OS shortcuts.
            [self evaluateSystemSwipeWithTotalDx:totalDx totalDy:totalDy];
        }
        return;
    }

    if (count >= 4) {
        if (_isThreeFingerDragging) {
            return;
        }
        CGPoint centroid = ComputeCentroid(points, count);
        if (_multiFingerActiveCount != count) {
            _twoFingerMode = SLTwoFingerModeUndecided;
            _twoFingerInitialized = NO;
            _pinchAccumulator = 0.0;
            _scrollVelocityV = 0.0;
            _scrollVelocityH = 0.0;
            _lastScrollMoveTimestamp = 0.0;
            _multiFingerActiveCount = count;
            _multiFingerStartCentroid = centroid;
            _multiFingerLastCentroid = centroid;
            _multiFingerStartTimestamp = timestamp;
            _lastMoveTimestamp = timestamp;
            return;
        }
        _multiFingerLastCentroid = centroid;
        _lastMoveTimestamp = timestamp;

        CGFloat totalDx = centroid.x - _multiFingerStartCentroid.x;
        CGFloat totalDy = centroid.y - _multiFingerStartCentroid.y;
        if (hypot((double)totalDx, (double)totalDy) >= kSLTrackpadMoveDeadzonePt) {
            _touchMoved = YES;
        }
        [self evaluateSystemSwipeWithTotalDx:totalDx totalDy:totalDy];
    }
}

- (void)evaluateSystemSwipeWithTotalDx:(CGFloat)totalDx totalDy:(CGFloat)totalDy {
    if (_systemGestureFired) {
        return;
    }
    double absX = fabs((double)totalDx);
    double absY = fabs((double)totalDy);
    if (absX >= (double)kSLTrackpadSystemSwipeThresholdPt && absX >= absY * 1.2) {
        [self emitSystemGestureForDirection:(totalDx < 0.0 ? SLTrackpadSwipeLeft : SLTrackpadSwipeRight)];
    } else if (absY >= (double)kSLTrackpadSystemSwipeThresholdPt && absY >= absX * 1.2) {
        [self emitSystemGestureForDirection:(totalDy < 0.0 ? SLTrackpadSwipeUp : SLTrackpadSwipeDown)];
    }
}

- (void)handleTouchesEndedWithRemainingPoints:(const CGPoint * _Nullable)points
                                        count:(NSUInteger)remainingCount
                                  liftedCount:(NSUInteger)liftedCount
                                     viewSize:(CGSize)viewSize
                                    timestamp:(NSTimeInterval)timestamp {
    (void)viewSize;
    if (_peakTouchCount == 0 || liftedCount == 0) {
        return;
    }

    [self.delegate trackpadEngineCancelLongPressDragTimer:self];

    // If 3-finger drag was active and fingers dropped below 3, release drag cleanly
    // and suppress remaining staggered finger lifts from causing jumps or clicks.
    if (_isThreeFingerDragging && remainingCount < 3) {
        _twoFingerMode = SLTwoFingerModeUndecided;
        _twoFingerInitialized = NO;
        _pinchAccumulator = 0.0;
        [self releaseLeftDragIfNeeded];
        _suppressUntilAllUp = (remainingCount > 0);
        if (remainingCount == 0) {
            [self resetGestureStateOnAllUp];
        }
        return;
    }

    if (!_suppressUntilAllUp) {
        if (_isLeftButtonDragging) {
            if (remainingCount == 0) {
                [self releaseLeftDragIfNeeded];
            }
        } else if (!_touchMoved && !_systemGestureFired) {
            if (_peakTouchCount == 3) {
                NSTimeInterval elapsed = timestamp - _multiFingerStartTimestamp;
                if (elapsed >= 0.0 && elapsed <= kSLTrackpadThreeFingerTapMaxDuration) {
                    [self.delegate trackpadEngine:self sendClickButton:SLTrackpadMouseButtonMiddle];
                }
                _touchMoved = YES;
                _twoFingerInitialized = NO;
                _suppressUntilAllUp = (remainingCount > 0);
            } else if (_peakTouchCount == 2) {
                [self.delegate trackpadEngine:self sendClickButton:SLTrackpadMouseButtonRight];
                _touchMoved = YES;
                _twoFingerInitialized = NO;
                _suppressUntilAllUp = (remainingCount > 0);
            } else if (_peakTouchCount == 1 && remainingCount == 0) {
                _hasLastSingleTap = YES;
                _lastSingleTapTimestamp = timestamp;
                _lastSingleTapLocation = _lastLocation;
                [self.delegate trackpadEngine:self sendClickButton:SLTrackpadMouseButtonLeft];
            } else if (_peakTouchCount >= 4) {
                _touchMoved = YES;
                _twoFingerInitialized = NO;
                _suppressUntilAllUp = (remainingCount > 0);
            }
        } else if (_twoFingerMode == SLTwoFingerModeScroll && remainingCount < 2) {
            // Engage scroll inertia if fingers lifted while moving fast enough.
            BOOL recentMove = (timestamp >= _lastScrollMoveTimestamp) &&
                ((timestamp - _lastScrollMoveTimestamp) <= kSLTrackpadInertiaFreshnessWindow);
            double speed = hypot(_scrollVelocityV, _scrollVelocityH);
            if (recentMove && speed >= (double)kSLTrackpadInertiaMinStartVelocity) {
                _isInertiaActive = YES;
                _inertiaElapsed = 0.0;
                [self.delegate trackpadEngine:self setInertiaActive:YES];
            }
            _twoFingerMode = SLTwoFingerModeUndecided;
            _twoFingerInitialized = NO;
            _suppressUntilAllUp = (remainingCount > 0);
        } else if (_twoFingerMode == SLTwoFingerModePinch && remainingCount < 2) {
            _twoFingerMode = SLTwoFingerModeUndecided;
            _twoFingerInitialized = NO;
            _pinchAccumulator = 0.0;
            _suppressUntilAllUp = (remainingCount > 0);
        } else if ((_peakTouchCount >= 3 && remainingCount < _peakTouchCount) ||
                   (_peakTouchCount == 2 && remainingCount < 2)) {
            _twoFingerMode = SLTwoFingerModeUndecided;
            _twoFingerInitialized = NO;
            _pinchAccumulator = 0.0;
            _suppressUntilAllUp = (remainingCount > 0);
        }
    }

    if (remainingCount == 1 && points != NULL) {
        // Synchronize active finger so there is no cursor jump if the remaining finger moves.
        _lastLocation = points[0];
        _lastMoveTimestamp = timestamp;
        _touchMoved = YES;
    } else if (remainingCount == 0) {
        [self resetGestureStateOnAllUp];
    }
}

- (void)resetGestureStateOnAllUp {
    _peakTouchCount = 0;
    _pointerEngaged = NO;
    _singleFingerDownTimestamp = 0.0;
    _touchMoved = NO;
    _suppressUntilAllUp = NO;
    _systemGestureFired = NO;
    _multiFingerActiveCount = 0;
    _twoFingerMode = SLTwoFingerModeUndecided;
    _twoFingerInitialized = NO;
    _pinchAccumulator = 0.0;
    _pendingDoubleTapDragHaptic = NO;
    _pointerAccumX = 0.0;
    _pointerAccumY = 0.0;
    if (!_isInertiaActive) {
        _scrollAccumV = 0.0;
        _scrollAccumH = 0.0;
        _lastScrollMoveTimestamp = 0.0;
    }
}

- (void)handleLongPressDragTimerFiredAtTimestamp:(NSTimeInterval)timestamp {
    (void)timestamp;
    if (_pendingDoubleTapDragHaptic && _isLeftButtonDragging && !_isThreeFingerDragging && !_suppressUntilAllUp) {
        _pendingDoubleTapDragHaptic = NO;
        [self.delegate trackpadEngine:self triggerHapticFeedback:SLTrackpadHapticDragEngage];
        return;
    }
    if (_peakTouchCount == 1 && !_touchMoved && !_isLeftButtonDragging && !_suppressUntilAllUp) {
        [self.delegate trackpadEngineReleasePendingClick:self];
        _isLeftButtonDragging = YES;
        _isThreeFingerDragging = NO;
        [self.delegate trackpadEngine:self sendMouseButton:SLTrackpadMouseButtonLeft pressed:YES];
        [self.delegate trackpadEngine:self triggerHapticFeedback:SLTrackpadHapticDragEngage];
    }
}

- (BOOL)tickInertiaWithDeltaTime:(NSTimeInterval)dt {
    if (!_isInertiaActive) {
        return NO;
    }
    if (!(dt > 0.0) || isnan(dt)) {
        return YES;
    }
    double clampedDt = fmin(dt, 0.050);
    _inertiaElapsed += clampedDt;

    double decay = exp(-(double)kSLTrackpadInertiaDecayRate * clampedDt);
    double stepV = _scrollVelocityV * clampedDt;
    double stepH = _scrollVelocityH * clampedDt;

    _scrollAccumV += stepV;
    _scrollAccumH += stepH;

    int16_t emitV = ClampInt16(_scrollAccumV);
    int16_t emitH = ClampInt16(_scrollAccumH);
    if (emitV != 0) {
        _scrollAccumV -= (double)emitV;
        [self.delegate trackpadEngine:self sendHighResVerticalScroll:emitV];
    }
    if (emitH != 0) {
        _scrollAccumH -= (double)emitH;
        [self.delegate trackpadEngine:self sendHighResHorizontalScroll:emitH];
    }

    _scrollVelocityV *= decay;
    _scrollVelocityH *= decay;

    double remainingSpeed = hypot(_scrollVelocityV, _scrollVelocityH);
    if (remainingSpeed < (double)kSLTrackpadInertiaStopVelocity || _inertiaElapsed >= kSLTrackpadInertiaMaxDuration) {
        [self stopInertia];
        _scrollAccumV = 0.0;
        _scrollAccumH = 0.0;
        return NO;
    }
    return YES;
}

- (void)cancelAllInput {
    [self.delegate trackpadEngineCancelLongPressDragTimer:self];
    [self stopInertia];
    [self releaseLeftDragIfNeeded];
    [self.delegate trackpadEngineReleasePendingClick:self];
    [self releaseAllHeldModifiers];
    [self resetAccumulators];
    _hasLastSingleTap = NO;
    _pendingDoubleTapDragHaptic = NO;
    _peakTouchCount = 0;
    _touchMoved = YES;
    _suppressUntilAllUp = NO;
    _systemGestureFired = NO;
    _multiFingerActiveCount = 0;
    _twoFingerMode = SLTwoFingerModeUndecided;
    _twoFingerInitialized = NO;
    _pinchAccumulator = 0.0;
    _lastScrollMoveTimestamp = 0.0;
}

@end
