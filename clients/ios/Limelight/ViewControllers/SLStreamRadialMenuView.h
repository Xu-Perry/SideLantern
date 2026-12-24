#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#if TARGET_OS_IPHONE && !TARGET_OS_TV
#import <UIKit/UIKit.h>
#import "SLMicProtocol.h"
#endif

NS_ASSUME_NONNULL_BEGIN

/**
 * @brief Six inner radial wheel slots arranged clockwise starting at top (-90 degrees) in Dual-Ring Form A.
 */
typedef NS_ENUM(NSInteger, SLStreamRadialSlot) {
    SLStreamRadialSlotKeyboard   = 0, ///< -90 deg (Top): Pure instant soft-keyboard toggle (no outer arc)
    SLStreamRadialSlotGamepad    = 1, ///< -30 deg (Top-Right): Gamepad + 3 outer satellites (Show/Hide, Presets, Layout)
    SLStreamRadialSlotDisplay    = 2, ///< +30 deg (Bottom-Right): Display + 4 outer satellites (Quality, Stats, Rotate, Auto)
    SLStreamRadialSlotDisconnect = 3, ///< +90 deg (Bottom): Pure disconnect confirmation in coral (no outer arc)
    SLStreamRadialSlotControls   = 4, ///< +150 deg (Bottom-Left): Controls + 4 outer satellites (Shortcuts, Touch, Desktop, Clipboard)
    SLStreamRadialSlotMic        = 5, ///< -150 deg (Top-Left): Mic + 2 outer satellites (Mute/Unmute, Mic Setup)
    SLStreamRadialSlotCount      = 6,
};

/**
 * @brief Concrete actions triggered by releasing or tapping an inner slot or outer satellite button.
 */
typedef NS_ENUM(NSInteger, SLStreamRadialAction) {
    SLStreamRadialActionToggleKeyboard      = 0,
    SLStreamRadialActionDisconnect          = 1,

    SLStreamRadialActionGamepadToggle       = 10,
    SLStreamRadialActionGamepadPresets      = 11,
    SLStreamRadialActionGamepadLayout       = 12,

    SLStreamRadialActionDisplayQuality      = 20,
    SLStreamRadialActionDisplayStatsToggle  = 21,
    SLStreamRadialActionDisplayRotateScreen = 22,
    SLStreamRadialActionDisplayAutoRotate   = 23,

    SLStreamRadialActionControlsShortcuts   = 30,
    SLStreamRadialActionControlsTouch       = 31,
    SLStreamRadialActionControlsShowDesktop = 32,
    SLStreamRadialActionControlsClipboard   = 33,

    SLStreamRadialActionMicToggle           = 40,
    SLStreamRadialActionMicSettings         = 41,
};

extern const CGFloat kSLRadialMenuDefaultOuterDiameter;
extern const CGFloat kSLRadialMenuMinOuterDiameter;
extern const CGFloat kSLRadialMenuDefaultMargin;
extern const CGFloat kSLRadialMenuDeadzoneRadius;
extern const CGFloat kSLRadialMenuMaxReachRadius;
extern const CGFloat kSLRadialMenuOuterOrbitRadius;
extern const CGFloat kSLRadialMenuOuterSatelliteHalfExtent;
extern const CGFloat kSLRadialMenuInnerOuterBoundaryRadius;

/**
 * @brief Clamp a radial wheel's center inward inside safe bounds so no slot ever clips off-screen.
 *
 * @param anchor Preferred anchor center (e.g. the floating edge-snapped hub center).
 * @param bounds Available safe container bounds.
 * @param wheelRadius Outer radius of the radial wheel disc.
 * @param margin Minimum clearance margin from every edge of `bounds`.
 * @return Clamped center point guaranteed to keep the wheel within `bounds` (centered when bounds are tighter than diameter).
 */
CGPoint SLRadialMenuClampCenter(CGPoint anchor, CGRect bounds, CGFloat wheelRadius, CGFloat margin);

/**
 * @brief Clamp a dual-ring radial wheel's center inside `bounds` so BOTH the inner disc
 *        and any expanded outer satellite arc remain completely inside `bounds`.
 *
 * @param anchor Preferred anchor center (e.g. the floating edge-snapped hub center).
 * @param bounds Available safe container bounds.
 * @param innerWheelRadius Outer radius of the inner radial wheel disc.
 * @param outerArcReach Maximum radial reach when an outer satellite arc is expanded (`outerOrbit + satelliteHalfExtent`).
 * @param margin Minimum clearance margin from every edge of `bounds`.
 * @return Clamped center point keeping both rings within `bounds`.
 */
CGPoint SLRadialMenuClampCenterForDualRing(CGPoint anchor,
                                           CGRect bounds,
                                           CGFloat innerWheelRadius,
                                           CGFloat outerArcReach,
                                           CGFloat margin);

/**
 * @brief Map a displacement vector from the wheel center to one of `slotCount` clockwise sectors starting at top (-90 deg).
 *
 * @param delta Vector `(point.x - center.x, point.y - center.y)` in UIKit screen coordinates (+x right, +y down).
 * @param deadzoneRadius Inner cancel radius around center; vectors with magnitude < deadzoneRadius return -1.
 * @param maxReachRadius Outer reach limit; when > 0, vectors with magnitude > maxReachRadius return -1.
 * @param slotCount Number of equal angular sectors (6 for the stream control wheel).
 * @return Zero-based slot index in `[0, slotCount - 1]`, or `-1` when inside deadzone / beyond max reach / invalid.
 */
NSInteger SLRadialMenuSlotIndexForVector(CGVector delta,
                                         CGFloat deadzoneRadius,
                                         CGFloat maxReachRadius,
                                         NSInteger slotCount);

/**
 * @brief Compute angles (radians, UIKit coordinates: 0 = right, -pi/2 = top, +pi/2 = bottom) for `count`
 *        outer satellite buttons fanned around `centerAngleRad`, shifting angularly away from edges of
 *        `safeBounds` when needed so no satellite clips off-screen.
 *
 * @param centerAngleRad Nominal parent inner slot angle in radians.
 * @param count Number of outer satellites (`0..8`).
 * @param spacingRad Angular spacing between adjacent satellites in radians.
 * @param wheelCenter Resolved wheel center in the same coordinate space as `safeBounds`.
 * @param outerRadius Orbit radius of the outer satellite centers.
 * @param satelliteHalfExtent Visual half-extent (circle radius + label clearance) of each satellite item.
 * @param safeBounds Safe bounds to stay inside, or `CGRectNull` / `CGRectZero` for an unconstrained symmetric fan.
 * @param margin Minimum clearance from edges of `safeBounds`.
 * @param outAngles Caller-allocated buffer of at least `count` `CGFloat` entries.
 * @return Number of angles written (0 if invalid input).
 */
NSInteger SLRadialMenuOuterSlotAngles(CGFloat centerAngleRad,
                                      NSInteger count,
                                      CGFloat spacingRad,
                                      CGPoint wheelCenter,
                                      CGFloat outerRadius,
                                      CGFloat satelliteHalfExtent,
                                      CGRect safeBounds,
                                      CGFloat margin,
                                      CGFloat * _Nullable outAngles);

/**
 * @brief Hit-test a pointer location against an active outer satellite arc.
 *
 * @param point Pointer location in the same coordinate space as `wheelCenter`.
 * @param wheelCenter Resolved wheel center.
 * @param outerAngles Array of `count` satellite angles in radians.
 * @param count Number of satellites in the active outer arc.
 * @param outerRadius Orbit radius of the outer satellite centers.
 * @param innerBoundaryRadius Minimum distance from `wheelCenter` required to enter the outer ring.
 * @param maxReachRadius Maximum distance from `wheelCenter` (`<= 0` disables outer reach cap).
 * @param maxAngularDistanceRad Maximum angular distance from the closest satellite to match (in radians).
 * @return Zero-based satellite index in `[0, count - 1]`, or `-1` when outside the outer arc.
 */
NSInteger SLRadialMenuOuterSlotIndexForPoint(CGPoint point,
                                             CGPoint wheelCenter,
                                             const CGFloat * _Nullable outerAngles,
                                             NSInteger count,
                                             CGFloat outerRadius,
                                             CGFloat innerBoundaryRadius,
                                             CGFloat maxReachRadius,
                                             CGFloat maxAngularDistanceRad);

#if TARGET_OS_IPHONE && !TARGET_OS_TV

/**
 * @brief Dual-Ring Form A translucent dark-glass 360-degree radial control wheel overlay for iOS streaming.
 */
@interface SLStreamRadialMenuView : UIView

@property (nonatomic, readonly, getter=isPresented) BOOL presented;
@property (nonatomic) BOOL keyboardActive;
@property (nonatomic) BOOL gamepadActive;
@property (nonatomic) BOOL statsOverlayActive;
@property (nonatomic) BOOL gravityAutoRotateActive;
@property (nonatomic, strong, nullable) SLMicStatusSnapshot *micStatusSnapshot;

@property (nonatomic, copy, nullable) void (^onSelectAction)(SLStreamRadialAction action);
@property (nonatomic, copy, nullable) void (^onDismiss)(void);
@property (nonatomic, copy, nullable) void (^onDismissAnimationCompleted)(void);

/**
 * @brief Spring-glide the radial wheel open from `anchorCenter` to a clamped center within `safeBounds`.
 */
- (void)presentFromAnchor:(CGPoint)anchorCenter inSafeBounds:(CGRect)safeBounds slideMode:(BOOL)slideMode;

/**
 * @brief Spring-glide the radial wheel open from `anchorCenter` to a clamped center within `safeBounds`,
 *        anchoring the long-press slide-engage guard to the exact initial touch point.
 */
- (void)presentFromAnchor:(CGPoint)anchorCenter
        initialTouchPoint:(CGPoint)initialTouchPoint
             inSafeBounds:(CGRect)safeBounds
                slideMode:(BOOL)slideMode;

/**
 * @brief Update wheel geometry smoothly if layout bounds or orientation change while presented.
 */
- (void)updateLayoutInSafeBounds:(CGRect)safeBounds anchor:(CGPoint)anchorCenter;

/**
 * @brief Forward continuous finger movement during long-press & slide mode.
 */
- (void)updateSlidePoint:(CGPoint)pointInSuperview;

/**
 * @brief Complete or cancel long-press & slide mode on finger lift/cancel.
 */
- (void)endSlideAtPoint:(CGPoint)pointInSuperview cancelled:(BOOL)cancelled;

/**
 * @brief Dismiss the radial wheel smoothly back toward its anchor.
 */
- (void)dismissAnimated:(BOOL)animated;

/**
 * @brief Dismiss the radial wheel immediately without animation.
 */
- (void)dismissImmediately;

@end
#endif

NS_ASSUME_NONNULL_END
