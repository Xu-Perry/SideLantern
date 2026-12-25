//
//  SLStreamLayoutGeometry.m
//  Moonlight
//
//  Copyright © 2026 Moonlight Game Streaming Project. All rights reserved.
//

#import "SLStreamLayoutGeometry.h"

#include <math.h>

static const CGFloat kSLStreamAspectEpsilon = 1e-5;

SLStreamLayoutResult SLComputeStreamLayoutGeometry(CGSize containerSize,
                                                     CGFloat topSafeAreaInset,
                                                     CGFloat videoAspectRatio,
                                                     BOOL isTVOS) {
    SLStreamLayoutResult result = { CGRectZero, CGRectZero, NO };

    if (!isfinite(containerSize.width) || !isfinite(containerSize.height) ||
        !isfinite(videoAspectRatio) ||
        containerSize.width <= 0.0 || containerSize.height <= 0.0 ||
        videoAspectRatio <= 0.0) {
        return result;
    }

    CGFloat safeTop = (isfinite(topSafeAreaInset) && topSafeAreaInset > 0.0) ? topSafeAreaInset : 0.0;
    CGFloat containerAspect = containerSize.width / containerSize.height;
    BOOL isPortrait = (containerSize.height > containerSize.width);
    BOOL isVideoWiderThanContainer = (videoAspectRatio > containerAspect + kSLStreamAspectEpsilon);

    if (!isTVOS && isPortrait && isVideoWiderThanContainer) {
        CGFloat renderedWidth = containerSize.width;
        CGFloat renderedHeight = containerSize.width / videoAspectRatio;
        if (renderedHeight > containerSize.height) {
            renderedHeight = containerSize.height;
        }
        CGFloat topY = safeTop;
        if (topY + renderedHeight > containerSize.height) {
            topY = MAX(0.0, containerSize.height - renderedHeight);
        }

        CGRect videoFrame = CGRectMake(0.0, topY, renderedWidth, renderedHeight);
        CGFloat bottomStart = CGRectGetMaxY(videoFrame);
        CGFloat bottomHeight = MAX(0.0, containerSize.height - bottomStart);
        CGRect bottomDarkArea = (bottomHeight > 0.0)
            ? CGRectMake(0.0, bottomStart, containerSize.width, bottomHeight)
            : CGRectZero;

        result.videoFrame = videoFrame;
        result.bottomDarkArea = bottomDarkArea;
        result.isTopAnchored = YES;
        return result;
    }

    CGSize videoSize;
    if (containerSize.width > containerSize.height * videoAspectRatio) {
        videoSize = CGSizeMake(containerSize.height * videoAspectRatio, containerSize.height);
    } else {
        videoSize = CGSizeMake(containerSize.width, containerSize.width / videoAspectRatio);
    }
    CGFloat originX = (containerSize.width - videoSize.width) * 0.5;
    CGFloat originY = (containerSize.height - videoSize.height) * 0.5;

    result.videoFrame = CGRectMake(originX, originY, videoSize.width, videoSize.height);
    result.bottomDarkArea = CGRectZero;
    result.isTopAnchored = NO;
    return result;
}

SLStreamLayoutResult SLComputeStreamLayoutGeometryForVideoSize(CGSize containerSize,
                                                                 CGFloat topSafeAreaInset,
                                                                 CGFloat videoWidth,
                                                                 CGFloat videoHeight,
                                                                 BOOL isTVOS) {
    if (!isfinite(videoWidth) || !isfinite(videoHeight) || videoWidth <= 0.0 || videoHeight <= 0.0) {
        SLStreamLayoutResult empty = { CGRectZero, CGRectZero, NO };
        return empty;
    }
    return SLComputeStreamLayoutGeometry(containerSize,
                                         topSafeAreaInset,
                                         videoWidth / videoHeight,
                                         isTVOS);
}

BOOL SLPointIsInsideVideoFrame(CGPoint containerPoint, CGRect videoFrame) {
    if (CGRectIsEmpty(videoFrame) || CGRectIsNull(videoFrame) ||
        !isfinite(containerPoint.x) || !isfinite(containerPoint.y)) {
        return NO;
    }
    return containerPoint.x >= CGRectGetMinX(videoFrame) &&
           containerPoint.x <= CGRectGetMaxX(videoFrame) &&
           containerPoint.y >= CGRectGetMinY(videoFrame) &&
           containerPoint.y <= CGRectGetMaxY(videoFrame);
}

BOOL SLMapPointToVideoFrame(CGPoint containerPoint,
                            CGRect videoFrame,
                            BOOL applyEdgeNudge,
                            CGPoint * _Nullable outVideoPoint) {
    if (!SLPointIsInsideVideoFrame(containerPoint, videoFrame)) {
        if (outVideoPoint != NULL) {
            *outVideoPoint = CGPointZero;
        }
        return NO;
    }

    CGFloat x = containerPoint.x;
    CGFloat y = containerPoint.y;
    if (applyEdgeNudge) {
        x += (x < CGRectGetMidX(videoFrame)) ? -1.0 : 1.0;
        y += (y < CGRectGetMidY(videoFrame)) ? -1.0 : 1.0;
    }

    CGFloat clampedX = MIN(MAX(x, CGRectGetMinX(videoFrame)), CGRectGetMaxX(videoFrame));
    CGFloat clampedY = MIN(MAX(y, CGRectGetMinY(videoFrame)), CGRectGetMaxY(videoFrame));

    if (outVideoPoint != NULL) {
        *outVideoPoint = CGPointMake(clampedX - CGRectGetMinX(videoFrame),
                                     clampedY - CGRectGetMinY(videoFrame));
    }
    return YES;
}

CGPoint SLClampPointToVideoFrame(CGPoint containerPoint,
                                 CGRect videoFrame,
                                 CGSize containerSize,
                                 BOOL applyEdgeNudge) {
    (void)containerSize;
    if (CGRectIsEmpty(videoFrame) || CGRectIsNull(videoFrame) ||
        !isfinite(containerPoint.x) || !isfinite(containerPoint.y)) {
        return CGPointZero;
    }

    CGFloat x = containerPoint.x;
    CGFloat y = containerPoint.y;
    if (applyEdgeNudge) {
        // Nudge relative to the video frame center rather than the container center
        // so edge activation (e.g. Aero Snap) stays reachable when top-anchored.
        x += (x < CGRectGetMidX(videoFrame)) ? -1.0 : 1.0;
        y += (y < CGRectGetMidY(videoFrame)) ? -1.0 : 1.0;
    }

    CGFloat clampedX = MIN(MAX(x, CGRectGetMinX(videoFrame)), CGRectGetMaxX(videoFrame));
    CGFloat clampedY = MIN(MAX(y, CGRectGetMinY(videoFrame)), CGRectGetMaxY(videoFrame));
    return CGPointMake(clampedX - CGRectGetMinX(videoFrame),
                       clampedY - CGRectGetMinY(videoFrame));
}

BOOL SLRelativeTouchAcceptsPoint(CGPoint containerPoint, CGSize containerSize) {
    if (!isfinite(containerPoint.x) || !isfinite(containerPoint.y) ||
        !isfinite(containerSize.width) || !isfinite(containerSize.height) ||
        containerSize.width <= 0.0 || containerSize.height <= 0.0) {
        return NO;
    }
    return containerPoint.x >= 0.0 && containerPoint.x <= containerSize.width &&
           containerPoint.y >= 0.0 && containerPoint.y <= containerSize.height;
}

CGRect SLStreamHudContainerBounds(CGRect containerBounds,
                                  CGFloat topSafeAreaInset,
                                  CGFloat leftSafeAreaInset,
                                  CGFloat rightSafeAreaInset,
                                  CGFloat bottomSafeAreaInset) {
    if (CGRectIsEmpty(containerBounds) || CGRectIsNull(containerBounds)) {
        return CGRectZero;
    }

    CGFloat top = (isfinite(topSafeAreaInset) && topSafeAreaInset > 0.0) ? topSafeAreaInset : 0.0;
    CGFloat left = (isfinite(leftSafeAreaInset) && leftSafeAreaInset > 0.0) ? leftSafeAreaInset : 0.0;
    CGFloat right = (isfinite(rightSafeAreaInset) && rightSafeAreaInset > 0.0) ? rightSafeAreaInset : 0.0;
    CGFloat bottom = (isfinite(bottomSafeAreaInset) && bottomSafeAreaInset > 0.0) ? bottomSafeAreaInset : 0.0;

    CGFloat x = CGRectGetMinX(containerBounds) + left;
    CGFloat y = CGRectGetMinY(containerBounds) + top;
    CGFloat width = MAX(0.0, CGRectGetWidth(containerBounds) - left - right);
    CGFloat height = MAX(0.0, CGRectGetHeight(containerBounds) - top - bottom);
    if (width <= 0.0 || height <= 0.0) {
        return containerBounds;
    }
    return CGRectMake(x, y, width, height);
}
