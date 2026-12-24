#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#if TARGET_OS_IPHONE
#import <UIKit/UIKit.h>
#endif

NS_ASSUME_NONNULL_BEGIN

/**
 * @brief Lifecycle state of the Beacon Lantern stream loading overlay.
 */
typedef NS_ENUM(NSInteger, SLStreamLoadingState) {
    SLStreamLoadingStateActive = 0,    ///< Overlay is visible and animating while waiting for the first video frame.
    SLStreamLoadingStateRevealing = 1, ///< First-frame bloom + fade reveal transition is currently running.
    SLStreamLoadingStateDismissed = 2, ///< Overlay is fully hidden, detached, and stripped of animations.
};

extern const CGFloat kSLBeaconStageSize;
extern const CGFloat kSLBeaconGlowSize;
extern const CGFloat kSLBeaconRippleBaseSize;
extern const CGFloat kSLBeaconRippleLineWidth;
extern const CGFloat kSLBeaconOuterArcDiameter;
extern const CGFloat kSLBeaconOuterArcRadius;
extern const CGFloat kSLBeaconOuterPrimaryArcDegrees;
extern const CGFloat kSLBeaconOuterSecondaryArcDegrees;
extern const CGFloat kSLBeaconOuterPrimaryLineWidth;
extern const CGFloat kSLBeaconOuterSecondaryLineWidth;
extern const CGFloat kSLBeaconOuterTrackLineWidth;
extern const CGFloat kSLBeaconInnerArcDiameter;
extern const CGFloat kSLBeaconInnerArcRadius;
extern const CGFloat kSLBeaconInnerArcDegrees;
extern const CGFloat kSLBeaconInnerLineWidth;
extern const CGFloat kSLBeaconCoreDiameter;
extern const CGFloat kSLBeaconWickDiameter;
extern const CGFloat kSLBeaconLanternSize;
extern const CGFloat kSLBeaconLanternDesignBox;

extern const NSTimeInterval kSLBeaconBreatheDuration;
extern const NSTimeInterval kSLBeaconRippleDuration;
extern const NSTimeInterval kSLBeaconRipplePhaseOffset;
extern const NSTimeInterval kSLBeaconOuterSpinDuration;
extern const NSTimeInterval kSLBeaconInnerSpinDuration;
extern const NSTimeInterval kSLBeaconWickPulseDuration;
extern const NSTimeInterval kSLBeaconRevealDuration;
extern const CGFloat kSLBeaconRevealEndScale;

/**
 * @brief Compute a safe uniform scale factor for the 148pt beacon stage inside arbitrary viewport bounds.
 *
 * @param boundsSize Host container size in points.
 * @return `1.0` whenever the container fits the stage cleanly; scaled down proportionally on ultra-tiny bounds.
 */
CGFloat SLStreamLoadingScaleForStageBounds(CGSize boundsSize);

/**
 * @brief Return whether a first-frame reveal transition may start from the given state.
 *
 * @param state Current loading overlay state.
 * @return `YES` only when `state` is `SLStreamLoadingStateActive`.
 */
BOOL SLStreamLoadingCanStartFirstFrameReveal(SLStreamLoadingState state);

/**
 * @brief Return whether repeating CoreAnimation layers should be resumed on foreground return.
 *
 * @param state Current loading overlay state.
 * @return `YES` only when `state` is `SLStreamLoadingStateActive`.
 */
BOOL SLStreamLoadingShouldResumeAnimationsOnForeground(SLStreamLoadingState state);

/**
 * @brief Unified guard controlling whether repeating beacon animations may resume automatically.
 *
 * @param state Current loading overlay state.
 * @param isHidden Whether the overlay view is currently hidden.
 * @param hasWindow Whether the overlay is attached to a window (`self.window != nil`).
 * @param isPaused Whether animations were explicitly paused (e.g. during view disappearance).
 * @return `YES` only when active, visible, attached to a window, and not explicitly paused.
 */
BOOL SLStreamLoadingShouldResumeAnimations(SLStreamLoadingState state,
                                         BOOL isHidden,
                                         BOOL hasWindow,
                                         BOOL isPaused);

/**
 * @brief Return the radial veil center alpha for opaque initial-entry vs translucent resume scrim mode.
 *
 * @param translucentScrim `YES` for Tier 2 auto-resume over the frozen video frame; `NO` for initial stream entry.
 * @return `0.50` when translucent, `1.0` when opaque.
 */
CGFloat SLStreamLoadingVeilCenterAlpha(BOOL translucentScrim);

/**
 * @brief Return the radial veil outer alpha (72% radius and beyond) for opaque vs translucent scrim mode.
 *
 * @param translucentScrim `YES` for Tier 2 auto-resume over the frozen video frame; `NO` for initial stream entry.
 * @return `0.70` when translucent, `1.0` when opaque.
 */
CGFloat SLStreamLoadingVeilOuterAlpha(BOOL translucentScrim);

/**
 * @brief Create the SideLantern minimalist hollow lantern glyph path scaled into `targetSize`.
 *
 * Coordinates come from the canonical `32x32` design grid and are intended to be filled with
 * `kCAFillRuleEvenOdd` so the inner lantern window remains hollow.
 *
 * @param targetSize Desired output box size in points.
 * @return Retained `CGPathRef` owned by the caller.
 */
CGPathRef SLBeaconCreateLanternPath(CGSize targetSize) CF_RETURNS_RETAINED;

#if TARGET_OS_IPHONE

/**
 * @brief Full-screen, zero-text GPU-composited "Beacon Lantern" stream entry loading overlay.
 *
 * Uses CoreAnimation (`CAGradientLayer`, `CAShapeLayer`, `CAAnimation`) exclusively for 60/120 Hz
 * playback on iPhone, iPad, and Apple TV with `userInteractionEnabled = NO` so edge-swipe and
 * remote exit gestures remain unobstructed.
 */
@interface SLStreamLoadingOverlayView : UIView

@property (nonatomic, readonly) SLStreamLoadingState loadingState; ///< Current lifecycle state.
@property (nonatomic, readonly, getter=isTranslucentScrim) BOOL translucentScrim; ///< `YES` when using the semi-transparent Tier 2 resume scrim.

/**
 * @brief Present or re-present the full 148pt beacon stage inside `container`.
 *
 * Re-attaches the view if previously dismissed, resets reveal transforms/alphas, restores foreground
 * observation, and applies either the opaque initial-entry veil (`#0D1613 -> #070A09`) or the
 * semi-transparent resume scrim (`rgba(10,16,14,0.50) -> rgba(7,10,9,0.70)`).
 *
 * @param container Parent view that will host the full-bounds overlay.
 * @param translucentScrim `YES` for Tier 2 auto-resume; `NO` for opaque initial entry.
 */
- (void)showInView:(UIView *)container translucentScrim:(BOOL)translucentScrim;

/**
 * @brief Update the scrim mode and ensure the beacon overlay is active in its current superview.
 *
 * @param translucentScrim `YES` for Tier 2 auto-resume; `NO` for opaque initial entry.
 */
- (void)showWithTranslucentScrim:(BOOL)translucentScrim;

/**
 * @brief Resume repeating animations on foreground events if active, visible, windowed, and unpaused.
 *
 * Shares the exact same guard as `UIApplicationWillEnterForegroundNotification`.
 */
- (void)resumeAnimationsIfActive;

/**
 * @brief Resume repeating animations when the host view controller re-appears on screen.
 *
 * Clears an appearance-driven pause set by `pauseAnimationsIfActive` when the overlay is still active.
 */
- (void)resumeAnimationsAfterAppearance;

/**
 * @brief Pause repeating layer animations without dismissing the overlay.
 */
- (void)pauseAnimationsIfActive;

/**
 * @brief Play the 0.28s bloom-and-fade first-frame reveal transition, then clean up completely.
 *
 * Idempotent: calling again while revealing or after dismissal is a safe no-op.
 *
 * @param completion Optional main-thread callback invoked after cleanup finishes.
 */
- (void)dismissWithFirstFrameRevealCompletion:(nullable dispatch_block_t)completion;

/**
 * @brief Immediately stop all animations, cancel any in-flight reveal, hide, and detach the overlay.
 *
 * Idempotent and safe to call from error paths, teardown, or `dealloc`.
 */
- (void)dismissImmediately;

/**
 * @brief Return the canonical `#070A09` dark-forest background color shared with storyboards.
 */
+ (UIColor *)forestBaseBackgroundColor;

@end

#endif

NS_ASSUME_NONNULL_END
