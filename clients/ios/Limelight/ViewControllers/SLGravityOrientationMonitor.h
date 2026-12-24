#import <Foundation/Foundation.h>
#if TARGET_OS_IPHONE && !TARGET_OS_TV
#import <UIKit/UIKit.h>
#else
#ifndef SL_GRAVITY_INTERFACE_ORIENTATION_DEFINED
#define SL_GRAVITY_INTERFACE_ORIENTATION_DEFINED 1
typedef NS_ENUM(NSInteger, UIInterfaceOrientation) {
    UIInterfaceOrientationUnknown            = 0,
    UIInterfaceOrientationPortrait           = 1,
    UIInterfaceOrientationPortraitUpsideDown = 2,
    UIInterfaceOrientationLandscapeRight     = 3,
    UIInterfaceOrientationLandscapeLeft      = 4,
};
#endif
#endif

NS_ASSUME_NONNULL_BEGIN

/// NSUserDefaults key storing the app-internal gravity auto-rotation boolean preference (defaults to YES).
FOUNDATION_EXPORT NSString * const kSLGravityAutoRotateDefaultsKey;

/// Flat-on-table / lying-face-up deadzone threshold on |z| (in g-units).
FOUNDATION_EXPORT const double kSLGravityFlatZDeadzone;

/// Minimum steady hold duration before emitting an orientation change (seconds).
FOUNDATION_EXPORT const NSTimeInterval kSLGravityOrientationDebounceSeconds;

/**
 * @brief Load the persisted gravity auto-rotation preference from `NSUserDefaults` (defaults to YES).
 *
 * @param defaults Optional `NSUserDefaults` suite; pass nil for `standardUserDefaults`.
 * @return YES if gravity auto-rotation is enabled, NO otherwise.
 */
FOUNDATION_EXPORT BOOL SLGravityAutoRotateLoadPreference(NSUserDefaults * _Nullable defaults);

/**
 * @brief Persist the gravity auto-rotation preference to `NSUserDefaults`.
 *
 * @param enabled Whether app-internal gravity auto-rotation should be active during streaming.
 * @param defaults Optional `NSUserDefaults` suite; pass nil for `standardUserDefaults`.
 */
FOUNDATION_EXPORT void SLGravityAutoRotateSavePreference(BOOL enabled, NSUserDefaults * _Nullable defaults);

/**
 * @brief Compute the target interface orientation from a CoreMotion accelerometer gravity vector.
 *
 * Applies a flat-on-table deadzone (`fabs(z) > 0.75`) and axis hysteresis (`dominant > 0.65`,
 * `secondary < 0.45`) to eliminate jitter and accidental flips when lying down. Upside-down portrait
 * is ignored so notched iPhones stay upright.
 *
 * @param x Device X-axis acceleration in g-units (+X right in upright portrait).
 * @param y Device Y-axis acceleration in g-units (+Y up in upright portrait; upright gravity is y ~ -1).
 * @param z Device Z-axis acceleration in g-units (+Z out of screen; flat table/bed is |z| ~ 1).
 * @param current Currently active interface orientation returned unchanged inside deadzones.
 * @return Resolved target `UIInterfaceOrientation`, or `current` when flat / ambiguous / upside-down.
 */
FOUNDATION_EXPORT UIInterfaceOrientation SLGravityTargetOrientationForAcceleration(double x,
                                                                                   double y,
                                                                                   double z,
                                                                                   UIInterfaceOrientation current);

#if TARGET_OS_IPHONE && !TARGET_OS_TV

/**
 * @brief Self-contained CoreMotion gravity monitor enabling in-stream auto-rotation
 *        even when the iOS system Control Center orientation lock is enabled.
 */
@interface SLGravityOrientationMonitor : NSObject

@property (nonatomic, readonly, getter=isMonitoring) BOOL monitoring;

/**
 * @brief Invoked on the main thread when a new physical orientation holds steady past the debounce window.
 */
@property (nonatomic, copy, nullable) void (^onDetectedOrientationChanged)(UIInterfaceOrientation orientation,
                                                                           UIInterfaceOrientationMask orientationMask);

/**
 * @brief Start 10Hz CoreMotion accelerometer monitoring synced to the current interface orientation.
 *        Gracefully no-ops when accelerometer hardware is unavailable (e.g. Simulator).
 *
 * @param currentOrientation Current interface orientation of the streaming scene.
 */
- (void)startWithCurrentOrientation:(UIInterfaceOrientation)currentOrientation;

/**
 * @brief Stop CoreMotion accelerometer updates immediately.
 */
- (void)stop;

/**
 * @brief Sync the monitor after a user-initiated manual screen rotation so gravity does not
 *        immediately snap the screen back until the device physically rotates to another orientation.
 *
 * @param manualOrientation Orientation that the user manually rotated into.
 */
- (void)notifyManualOrientationApplied:(UIInterfaceOrientation)manualOrientation;

@end

#endif

NS_ASSUME_NONNULL_END
