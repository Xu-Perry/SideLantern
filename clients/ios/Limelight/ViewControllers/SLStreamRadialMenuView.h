#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#if TARGET_OS_IPHONE && !TARGET_OS_TV
#import <UIKit/UIKit.h>
#import "SLMicProtocol.h"
#endif

NS_ASSUME_NONNULL_BEGIN

/**
 * @brief Six radial wheel slots arranged clockwise starting at top (-90 degrees).
 */
typedef NS_ENUM(NSInteger, SLStreamRadialSlot) {
    SLStreamRadialSlotKeyboard   = 0, ///< -90 deg (Top): Toggle soft keyboard + compose bar
    SLStreamRadialSlotGamepad    = 1, ///< -30 deg (Top-Right): Virtual Gamepad mini card
    SLStreamRadialSlotSettings   = 2, ///< +30 deg (Bottom-Right): Stream Settings card
    SLStreamRadialSlotDisconnect = 3, ///< +90 deg (Bottom): Disconnect confirmation
    SLStreamRadialSlotShortcuts  = 4, ///< +150 deg (Bottom-Left): Shortcuts & Clipboard card
    SLStreamRadialSlotMic        = 5, ///< -150 deg (Top-Left): Immediate mic mute/manual toggle
    SLStreamRadialSlotCount      = 6,
};

extern const CGFloat kSLRadialMenuDefaultOuterDiameter;
extern const CGFloat kSLRadialMenuMinOuterDiameter;
extern const CGFloat kSLRadialMenuDefaultMargin;
extern const CGFloat kSLRadialMenuDeadzoneRadius;
extern const CGFloat kSLRadialMenuMaxReachRadius;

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

#if TARGET_OS_IPHONE && !TARGET_OS_TV

/**
 * @brief 6-slot translucent dark-glass 360-degree radial control wheel overlay for iOS streaming.
 */
@interface SLStreamRadialMenuView : UIView

@property (nonatomic, readonly, getter=isPresented) BOOL presented;
@property (nonatomic) BOOL keyboardActive;
@property (nonatomic) BOOL gamepadActive;
@property (nonatomic, strong, nullable) SLMicStatusSnapshot *micStatusSnapshot;

@property (nonatomic, copy, nullable) void (^onSelectSlot)(SLStreamRadialSlot slot);
@property (nonatomic, copy, nullable) void (^onDismiss)(void);

/**
 * @brief Spring-glide the radial wheel open from `anchorCenter` to a clamped center within `safeBounds`.
 *
 * @param anchorCenter Center of the floating hub in this view's coordinate space.
 * @param safeBounds Clamped safe area bounds for the wheel (fullscreen or hinged operations region).
 * @param slideMode YES when driven by a long-press & slide gesture from the floating hub; NO for persistent tap mode.
 */
- (void)presentFromAnchor:(CGPoint)anchorCenter inSafeBounds:(CGRect)safeBounds slideMode:(BOOL)slideMode;

/**
 * @brief Spring-glide the radial wheel open from `anchorCenter` to a clamped center within `safeBounds`,
 *        anchoring the long-press slide-engage guard to the exact initial touch point.
 *
 * @param anchorCenter Center of the floating hub in this view's coordinate space.
 * @param initialTouchPoint Exact initial touch location in this view's coordinate space when entering slide mode.
 * @param safeBounds Clamped safe area bounds for the wheel (fullscreen or hinged operations region).
 * @param slideMode YES when driven by a long-press & slide gesture from the floating hub; NO for persistent tap mode.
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
