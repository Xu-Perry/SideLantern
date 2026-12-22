//
//  SLTrackpadEngine.h
//  Moonlight
//
//  Pure, UIKit-independent trackpad gesture engine, preference store, and
//  host-aware touch mode resolver.
//

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/**
 * @brief User preference for three-finger trackpad gestures.
 */
typedef NS_ENUM(NSInteger, SLTrackpadThreeFingerGestureMode) {
    SLTrackpadThreeFingerGestureFollowHost = 0,     ///< Follow host's advertised setting (fallback to OS default).
    SLTrackpadThreeFingerGestureDrag = 1,           ///< Three-finger drag; four-finger swipes trigger system gestures.
    SLTrackpadThreeFingerGestureSystemGestures = 2, ///< Three-finger (and four-finger) swipes trigger system gestures.
};

/**
 * @brief User preference for two-finger trackpad scroll direction.
 */
typedef NS_ENUM(NSInteger, SLTrackpadScrollDirectionMode) {
    SLTrackpadScrollDirectionFollowHost = 0,  ///< Follow host's advertised natural scroll setting (fallback to OS default).
    SLTrackpadScrollDirectionNatural = 1,     ///< Content follows finger motion.
    SLTrackpadScrollDirectionTraditional = 2, ///< Traditional mouse-wheel direction.
};

/**
 * @brief Resolved three-finger gesture behavior after combining user preference and host metadata.
 */
typedef NS_ENUM(NSInteger, SLTrackpadEffectiveThreeFingerMode) {
    SLTrackpadEffectiveThreeFingerDrag = 0,           ///< Three-finger drag enabled; four-finger swipes trigger system gestures.
    SLTrackpadEffectiveThreeFingerSystemGestures = 1, ///< Three-finger swipes trigger system gestures.
};

/**
 * @brief Mouse button codes matching Limelight protocol constants.
 */
typedef NS_ENUM(uint8_t, SLTrackpadMouseButton) {
    SLTrackpadMouseButtonLeft = 0x01,
    SLTrackpadMouseButtonMiddle = 0x02,
    SLTrackpadMouseButtonRight = 0x03,
};

/**
 * @brief Modifier bitmask matching Limelight protocol constants.
 */
typedef NS_OPTIONS(uint8_t, SLTrackpadModifierFlags) {
    SLTrackpadModifierNone = 0x00,
    SLTrackpadModifierShift = 0x01,
    SLTrackpadModifierCtrl = 0x02,
    SLTrackpadModifierAlt = 0x04,
    SLTrackpadModifierMeta = 0x08,
};

/**
 * @brief Win32 Virtual-Key codes used by trackpad pinch and system gestures.
 */
typedef NS_ENUM(uint16_t, SLTrackpadVirtualKey) {
    SLTrackpadVKTab = 0x09,
    SLTrackpadVKLeftArrow = 0x25,
    SLTrackpadVKUpArrow = 0x26,
    SLTrackpadVKRightArrow = 0x27,
    SLTrackpadVKDownArrow = 0x28,
    SLTrackpadVKKeyD = 0x44,
    SLTrackpadVKLeftWin = 0x5B,
    SLTrackpadVKLeftControl = 0xA2,
    SLTrackpadVKEqual = 0xBB,
    SLTrackpadVKMinus = 0xBD,
};

/**
 * @brief Haptic feedback events emitted by the trackpad engine.
 */
typedef NS_ENUM(NSInteger, SLTrackpadHapticType) {
    SLTrackpadHapticDragEngage = 0,
    SLTrackpadHapticSystemGesture = 1,
};

/// NSUserDefaults key storing SLTrackpadThreeFingerGestureMode.
FOUNDATION_EXPORT NSString * const kSideLanternTrackpadThreeFingerGestureKey;
/// NSUserDefaults key storing SLTrackpadScrollDirectionMode.
FOUNDATION_EXPORT NSString * const kSideLanternTrackpadScrollDirectionKey;
/// NSUserDefaults key storing trackpad pointer speed multiplier (CGFloat in [0.5, 2.5]).
FOUNDATION_EXPORT NSString * const kSideLanternTrackpadPointerSpeedKey;

/// Trackpad pointer speed bounds and quantization step.
FOUNDATION_EXPORT const CGFloat kSLTrackpadPointerSpeedMin;
FOUNDATION_EXPORT const CGFloat kSLTrackpadPointerSpeedMax;
FOUNDATION_EXPORT const CGFloat kSLTrackpadPointerSpeedStep;
FOUNDATION_EXPORT const CGFloat kSLTrackpadPointerSpeedDefault;

/// Tunable gesture thresholds exposed for tests.
FOUNDATION_EXPORT const CGFloat kSLTrackpadMoveDeadzonePt;
FOUNDATION_EXPORT const NSTimeInterval kSLTrackpadLongPressDragDelay;
FOUNDATION_EXPORT const NSTimeInterval kSLTrackpadDoubleTapWindow;
FOUNDATION_EXPORT const CGFloat kSLTrackpadDoubleTapMaxDistancePt;
FOUNDATION_EXPORT const CGFloat kSLTrackpadPinchEngageDeltaPt;
FOUNDATION_EXPORT const CGFloat kSLTrackpadPinchStepPt;
FOUNDATION_EXPORT const CGFloat kSLTrackpadThreeFingerDragThresholdPt;
FOUNDATION_EXPORT const CGFloat kSLTrackpadThreeFingerTapMaxDistancePt;
FOUNDATION_EXPORT const NSTimeInterval kSLTrackpadThreeFingerTapMaxDuration;
FOUNDATION_EXPORT const CGFloat kSLTrackpadSystemSwipeThresholdPt;

/**
 * @brief Return YES when the host platform string identifies a macOS host.
 */
FOUNDATION_EXPORT BOOL SLTrackpadIsMacOSHostPlatform(NSString * _Nullable hostPlatform);

/**
 * @brief Return YES when Native Multi-Touch (LiSendTouchEvent) is supported on the given host platform.
 */
FOUNDATION_EXPORT BOOL SLTouchModeIsNativeSupportedForHostPlatform(NSString * _Nullable hostPlatform);

/**
 * @brief Resolve the effective touch mode for a session without mutating the user's saved global preference.
 *
 * @param savedTouchMode The saved global TouchMode raw value (0=Relative, 1=Absolute, 2=Native).
 * @param hostPlatform The connected host's platform string (e.g., @"macos", @"windows", or nil).
 * @param didFallbackToTrackpad Optional out-parameter set to YES when Native Multi-Touch fell back to Trackpad.
 * @return Effective TouchMode raw value for the active session.
 */
FOUNDATION_EXPORT NSInteger SLEffectiveTouchModeValueForHostPlatform(NSInteger savedTouchMode,
                                                                     NSString * _Nullable hostPlatform,
                                                                     BOOL * _Nullable didFallbackToTrackpad);

/**
 * @brief Load the user's saved three-finger gesture preference from NSUserDefaults.
 */
FOUNDATION_EXPORT SLTrackpadThreeFingerGestureMode SLTrackpadLoadThreeFingerGesturePreference(NSUserDefaults * _Nullable defaults);

/**
 * @brief Save the user's three-finger gesture preference to NSUserDefaults.
 */
FOUNDATION_EXPORT void SLTrackpadSaveThreeFingerGesturePreference(SLTrackpadThreeFingerGestureMode mode,
                                                                  NSUserDefaults * _Nullable defaults);

/**
 * @brief Load the user's saved scroll direction preference from NSUserDefaults.
 */
FOUNDATION_EXPORT SLTrackpadScrollDirectionMode SLTrackpadLoadScrollDirectionPreference(NSUserDefaults * _Nullable defaults);

/**
 * @brief Save the user's scroll direction preference to NSUserDefaults.
 */
FOUNDATION_EXPORT void SLTrackpadSaveScrollDirectionPreference(SLTrackpadScrollDirectionMode mode,
                                                               NSUserDefaults * _Nullable defaults);

/**
 * @brief Clamp a pointer speed multiplier into [kSLTrackpadPointerSpeedMin, kSLTrackpadPointerSpeedMax].
 *
 * @param speed Raw speed multiplier; NaN/infinite values fall back to kSLTrackpadPointerSpeedDefault.
 * @return Clamped speed multiplier in [0.5, 2.5].
 */
FOUNDATION_EXPORT CGFloat SLTrackpadClampPointerSpeed(CGFloat speed);

/**
 * @brief Clamp and quantize a pointer speed multiplier to the nearest 0.1x step.
 *
 * @param speed Raw speed multiplier.
 * @return Quantized speed multiplier in [0.5, 2.5] on a 0.1 grid.
 */
FOUNDATION_EXPORT CGFloat SLTrackpadQuantizePointerSpeed(CGFloat speed);

/**
 * @brief Load the user's saved trackpad pointer speed multiplier from NSUserDefaults.
 *
 * @param defaults Optional NSUserDefaults suite; nil uses standardUserDefaults.
 * @return Clamped pointer speed multiplier in [0.5, 2.5] (defaults to 1.0 when unset).
 */
FOUNDATION_EXPORT CGFloat SLTrackpadLoadPointerSpeedPreference(NSUserDefaults * _Nullable defaults);

/**
 * @brief Save the user's trackpad pointer speed multiplier to NSUserDefaults.
 *
 * @param speed Pointer speed multiplier (clamped into [0.5, 2.5] before saving).
 * @param defaults Optional NSUserDefaults suite; nil uses standardUserDefaults.
 */
FOUNDATION_EXPORT void SLTrackpadSavePointerSpeedPreference(CGFloat speed,
                                                            NSUserDefaults * _Nullable defaults);

/**
 * @brief Parse an optional XML boolean string tag ("1"/"0"/"true"/"false") into a nullable NSNumber.
 */
FOUNDATION_EXPORT NSNumber * _Nullable SLTrackpadParseOptionalBoolTag(NSString * _Nullable rawValue);

/**
 * @brief Resolved trackpad configuration combining host metadata and user preferences.
 */
@interface SLTrackpadConfiguration : NSObject <NSCopying>

@property (nonatomic) BOOL isMacOSHost;
@property (nonatomic, strong, nullable) NSNumber *hostTrackpadThreeFingerDrag;
@property (nonatomic, strong, nullable) NSNumber *hostNaturalScroll;
@property (nonatomic) SLTrackpadThreeFingerGestureMode threeFingerGesturePreference;
@property (nonatomic) SLTrackpadScrollDirectionMode scrollDirectionPreference;
@property (nonatomic) CGFloat pointerSpeed; ///< Pointer delta multiplier clamped to [0.5, 2.5] (default 1.0).

@property (nonatomic, readonly) BOOL effectiveNaturalScroll;
@property (nonatomic, readonly) SLTrackpadEffectiveThreeFingerMode effectiveThreeFingerMode;

+ (instancetype)configurationWithHostPlatform:(nullable NSString *)hostPlatform
                          hostThreeFingerDrag:(nullable NSNumber *)hostThreeFingerDrag
                            hostNaturalScroll:(nullable NSNumber *)hostNaturalScroll
                                     defaults:(nullable NSUserDefaults *)defaults;

@end

@class SLTrackpadEngine;

/**
 * @brief Output and timer sink for SLTrackpadEngine.
 */
@protocol SLTrackpadEngineDelegate <NSObject>

- (void)trackpadEngine:(SLTrackpadEngine *)engine sendMouseMoveDeltaX:(int16_t)deltaX deltaY:(int16_t)deltaY;
- (void)trackpadEngine:(SLTrackpadEngine *)engine sendMouseButton:(SLTrackpadMouseButton)button pressed:(BOOL)pressed;
- (void)trackpadEngine:(SLTrackpadEngine *)engine sendClickButton:(SLTrackpadMouseButton)button;
- (void)trackpadEngineReleasePendingClick:(SLTrackpadEngine *)engine;
- (void)trackpadEngine:(SLTrackpadEngine *)engine sendHighResVerticalScroll:(int16_t)scrollAmount;
- (void)trackpadEngine:(SLTrackpadEngine *)engine sendHighResHorizontalScroll:(int16_t)scrollAmount;
- (void)trackpadEngine:(SLTrackpadEngine *)engine sendKeyCode:(uint16_t)virtualKeyCode down:(BOOL)down modifiers:(uint8_t)modifiers;
- (void)trackpadEngine:(SLTrackpadEngine *)engine triggerHapticFeedback:(SLTrackpadHapticType)type;
- (void)trackpadEngine:(SLTrackpadEngine *)engine scheduleLongPressDragAfter:(NSTimeInterval)delay;
- (void)trackpadEngineCancelLongPressDragTimer:(SLTrackpadEngine *)engine;
- (void)trackpadEngine:(SLTrackpadEngine *)engine setInertiaActive:(BOOL)active;

@optional
- (void)trackpadEngine:(SLTrackpadEngine *)engine
  sendKeyChordWithKeyCode:(uint16_t)virtualKeyCode
                modifiers:(SLTrackpadModifierFlags)modifiers;
- (void)trackpadEngine:(SLTrackpadEngine *)engine sendCtrlHighResVerticalScroll:(int16_t)scrollAmount;

@end

/**
 * @brief Pure testable trackpad gesture state machine.
 */
@interface SLTrackpadEngine : NSObject

@property (nonatomic, strong) SLTrackpadConfiguration *configuration;
@property (nonatomic, weak, nullable) id<SLTrackpadEngineDelegate> delegate;

@property (nonatomic, readonly) BOOL isLeftButtonDragging;
@property (nonatomic, readonly) BOOL isThreeFingerDragging;
@property (nonatomic, readonly) BOOL isInertiaActive;
@property (nonatomic, readonly) NSUInteger peakTouchCount;
@property (nonatomic, readonly) NSUInteger heldModifierCount;

/**
 * @brief Compute the velocity-adaptive pointer acceleration multiplier for a given speed in points/sec.
 */
+ (CGFloat)pointerAccelerationGainForSpeed:(CGFloat)pointsPerSecond;

- (instancetype)initWithConfiguration:(nullable SLTrackpadConfiguration *)configuration;

- (void)handleTouchesBeganWithActivePoints:(const CGPoint *)points
                                     count:(NSUInteger)count
                                  viewSize:(CGSize)viewSize
                                 timestamp:(NSTimeInterval)timestamp;

- (void)handleTouchesMovedWithActivePoints:(const CGPoint *)points
                                     count:(NSUInteger)count
                                  viewSize:(CGSize)viewSize
                                 timestamp:(NSTimeInterval)timestamp;

- (void)handleTouchesEndedWithRemainingPoints:(const CGPoint * _Nullable)points
                                        count:(NSUInteger)count
                                  liftedCount:(NSUInteger)liftedCount
                                     viewSize:(CGSize)viewSize
                                    timestamp:(NSTimeInterval)timestamp;

- (void)handleLongPressDragTimerFiredAtTimestamp:(NSTimeInterval)timestamp;

/**
 * @brief Advance scroll inertia by dt seconds. Returns YES while inertia remains active.
 */
- (BOOL)tickInertiaWithDeltaTime:(NSTimeInterval)dt;

/**
 * @brief Cancel all active touches, stop inertia, and release every held mouse button and modifier key.
 */
- (void)cancelAllInput;

@end

NS_ASSUME_NONNULL_END
