//
//  SLStreamLayoutGeometry.h
//  Moonlight
//
//  Copyright © 2026 Moonlight Game Streaming Project. All rights reserved.
//

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/**
 * Computed video placement and dark-area geometry inside a stream container.
 */
typedef struct {
    CGRect videoFrame;       ///< Rendered video frame in container coordinates.
    CGRect bottomDarkArea;   ///< Dark trackpad area below the video frame (CGRectZero when none).
    BOOL isTopAnchored;      ///< YES when top-anchor portrait mode is active.
} SLStreamLayoutResult;

/**
 * Computes video frame placement inside a stream container.
 *
 * Top-Anchor Portrait Mode triggers only when:
 * - Not tvOS (!isTVOS)
 * - Container is portrait (containerSize.height > containerSize.width)
 * - Video aspect ratio is strictly wider than container aspect ratio
 *   ((videoWidth / videoHeight) > (containerWidth / containerHeight))
 *
 * In Top-Anchor Portrait Mode:
 * - Video fills the full container width while preserving its exact aspect ratio.
 * - Video anchors directly below topSafeAreaInset (notch / Dynamic Island / status bar).
 * - If topY + renderedHeight exceeds containerHeight (e.g. near-square split view),
 *   topY is clamped to MAX(0, containerHeight - renderedHeight) so the bottom is never clipped.
 * - bottomDarkArea spans [CGRectGetMaxY(videoFrame) .. containerHeight].
 *
 * All other cases (tvOS, landscape, portrait virtual display with videoAspect <= containerAspect,
 * or invalid inputs) preserve centered aspect-fit behavior with zero regression.
 */
FOUNDATION_EXPORT SLStreamLayoutResult SLComputeStreamLayoutGeometry(CGSize containerSize,
                                                                     CGFloat topSafeAreaInset,
                                                                     CGFloat videoAspectRatio,
                                                                     BOOL isTVOS);

/**
 * Convenience wrapper computing videoAspectRatio from explicit video dimensions.
 */
FOUNDATION_EXPORT SLStreamLayoutResult SLComputeStreamLayoutGeometryForVideoSize(CGSize containerSize,
                                                                                 CGFloat topSafeAreaInset,
                                                                                 CGFloat videoWidth,
                                                                                 CGFloat videoHeight,
                                                                                 BOOL isTVOS);

/**
 * Returns YES when containerPoint lies within a non-empty videoFrame.
 */
FOUNDATION_EXPORT BOOL SLPointIsInsideVideoFrame(CGPoint containerPoint, CGRect videoFrame);

/**
 * Maps a point in container coordinates to video-local coordinates in
 * [0..videoFrame.size.width, 0..videoFrame.size.height].
 *
 * Returns YES and writes *outVideoPoint when containerPoint lies inside videoFrame.
 * Returns NO (and sets *outVideoPoint to CGPointZero when non-NULL) for points
 * outside videoFrame (such as the top safe-area inset or bottom dark area).
 */
FOUNDATION_EXPORT BOOL SLMapPointToVideoFrame(CGPoint containerPoint,
                                              CGRect videoFrame,
                                              BOOL applyEdgeNudge,
                                              CGPoint * _Nullable outVideoPoint);

/**
 * Maps a point in container coordinates to video-local coordinates clamped to videoFrame.
 * When applyEdgeNudge is YES, applies the +/- 1pt edge-snap nudge around the video midpoint
 * (not the container midpoint) so edge gestures such as Aero Snap remain reachable even when
 * the video is top-anchored.
 */
FOUNDATION_EXPORT CGPoint SLClampPointToVideoFrame(CGPoint containerPoint,
                                                   CGRect videoFrame,
                                                   CGSize containerSize,
                                                   BOOL applyEdgeNudge);

/**
 * Returns YES if a touch at containerPoint should be accepted in relative/trackpad mode.
 * Trackpad mode accepts touches across the full container, including the bottom dark area.
 */
FOUNDATION_EXPORT BOOL SLRelativeTouchAcceptsPoint(CGPoint containerPoint, CGSize containerSize);

/**
 * Computes safe-area-aware bounds for the performance HUD overlay inside containerBounds.
 */
FOUNDATION_EXPORT CGRect SLStreamHudContainerBounds(CGRect containerBounds,
                                                    CGFloat topSafeAreaInset,
                                                    CGFloat leftSafeAreaInset,
                                                    CGFloat rightSafeAreaInset,
                                                    CGFloat bottomSafeAreaInset);

NS_ASSUME_NONNULL_END
