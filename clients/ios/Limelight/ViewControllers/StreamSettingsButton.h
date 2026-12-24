#import <UIKit/UIKit.h>
#import "SLMicProtocol.h"

NS_ASSUME_NONNULL_BEGIN

/**
 * @brief Sleek 44x44pt dark-glass floating stream control hub with integrated mic badge
 *        and 3-way zero-conflict gesture controller (Tap / Immediate Edge Drag / Long-Press & Slide).
 */
@interface StreamSettingsButton : UIButton

@property (nonatomic) CGRect movementBounds;
@property (nonatomic) BOOL interactionActive;
@property (nonatomic, readonly, getter=isRadialSlideActive) BOOL radialSlideActive;

@property (nonatomic, copy, nullable) void (^onTapRadialMenu)(void);
@property (nonatomic, copy, nullable) void (^onBeginRadialSlide)(CGPoint pointInSuperview);
@property (nonatomic, copy, nullable) void (^onUpdateRadialSlide)(CGPoint pointInSuperview);
@property (nonatomic, copy, nullable) void (^onEndRadialSlide)(CGPoint pointInSuperview, BOOL cancelled);

/**
 * @brief Update the integrated 9pt corner microphone status badge from the latest snapshot.
 *
 * @param snapshot Current microphone forwarding status snapshot, or nil when inactive.
 */
- (void)updateMicStatusSnapshot:(nullable SLMicStatusSnapshot *)snapshot;

/**
 * @brief Cancel any in-flight tap, edge-drag, pending long-press, or radial-slide gesture cleanly.
 */
- (void)cancelActiveGesture;

@end

NS_ASSUME_NONNULL_END
