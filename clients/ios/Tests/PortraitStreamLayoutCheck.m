//
//  PortraitStreamLayoutCheck.m
//  Moonlight
//
//  Copyright © 2026 Moonlight Game Streaming Project. All rights reserved.
//

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <math.h>
#import <stdio.h>

#import "SLStreamLayoutGeometry.h"

static void Require(BOOL condition, NSString *message) {
    if (!condition) {
        @throw [NSException exceptionWithName:@"PortraitStreamLayoutCheckFailed"
                                       reason:message
                                     userInfo:nil];
    }
}

static BOOL NearlyEqual(CGFloat a, CGFloat b, CGFloat eps) {
    return fabs(a - b) <= eps;
}

static void TestPortraitIPhoneTopAnchor(void) {
    CGSize container = CGSizeMake(393.0, 852.0);
    CGFloat topSafe = 59.0;
    SLStreamLayoutResult layout = SLComputeStreamLayoutGeometryForVideoSize(container, topSafe, 1920.0, 1080.0, NO);
    CGFloat expectedHeight = 393.0 * (1080.0 / 1920.0);

    Require(layout.isTopAnchored, @"Portrait iPhone 16:9 must activate top-anchor mode");
    Require(NearlyEqual(layout.videoFrame.origin.x, 0.0, 0.001), @"videoFrame.x must be 0");
    Require(NearlyEqual(layout.videoFrame.origin.y, topSafe, 0.001), @"videoFrame.y must match Dynamic Island safe area");
    Require(NearlyEqual(layout.videoFrame.size.width, 393.0, 0.001), @"videoFrame.width must fill container width");
    Require(NearlyEqual(layout.videoFrame.size.height, expectedHeight, 0.001), @"videoFrame.height must preserve exact 16:9 aspect ratio");
    Require(NearlyEqual(CGRectGetMinY(layout.bottomDarkArea), CGRectGetMaxY(layout.videoFrame), 0.001),
            @"bottomDarkArea must start directly below videoFrame with zero gap");
    Require(NearlyEqual(CGRectGetMaxY(layout.bottomDarkArea), container.height, 0.001),
            @"bottomDarkArea must extend to bottom of container");
    Require(NearlyEqual(layout.bottomDarkArea.size.width, container.width, 0.001),
            @"bottomDarkArea must span full container width");

    // 21:9 ultrawide desktop on portrait iPhone
    SLStreamLayoutResult ultraWide = SLComputeStreamLayoutGeometryForVideoSize(container, topSafe, 3440.0, 1440.0, NO);
    Require(ultraWide.isTopAnchored, @"Portrait iPhone 21:9 must activate top-anchor mode");
    Require(NearlyEqual(ultraWide.videoFrame.origin.y, topSafe, 0.001), @"21:9 video must anchor below safe area");
    Require(NearlyEqual(ultraWide.videoFrame.size.height, 393.0 * (1440.0 / 3440.0), 0.001),
            @"21:9 height must preserve exact aspect ratio");

    // 16:10 laptop on portrait iPhone with notch safe area (47pt)
    SLStreamLayoutResult sixteenTen = SLComputeStreamLayoutGeometryForVideoSize(CGSizeMake(390.0, 844.0), 47.0, 2560.0, 1600.0, NO);
    Require(sixteenTen.isTopAnchored, @"Portrait iPhone 16:10 must activate top-anchor mode");
    Require(NearlyEqual(sixteenTen.videoFrame.origin.y, 47.0, 0.001), @"16:10 video must anchor below notch safe area");
    Require(NearlyEqual(sixteenTen.videoFrame.size.height, 390.0 * (1600.0 / 2560.0), 0.001),
            @"16:10 height must preserve exact aspect ratio");
}

static void TestPortraitIPadTopAnchor(void) {
    CGSize container = CGSizeMake(768.0, 1024.0);
    CGFloat topSafe = 24.0;
    SLStreamLayoutResult layout = SLComputeStreamLayoutGeometryForVideoSize(container, topSafe, 1920.0, 1080.0, NO);

    Require(layout.isTopAnchored, @"Portrait iPad 16:9 must activate top-anchor mode");
    Require(NearlyEqual(layout.videoFrame.origin.y, topSafe, 0.001), @"Portrait iPad video must anchor at status bar inset");
    Require(NearlyEqual(layout.videoFrame.size.width, 768.0, 0.001), @"Portrait iPad video must fill width");
    Require(NearlyEqual(layout.videoFrame.size.height, 432.0, 0.001), @"Portrait iPad 16:9 height must be 432pt");
    Require(NearlyEqual(layout.bottomDarkArea.origin.y, 456.0, 0.001), @"Portrait iPad dark area must start at y=456");
    Require(NearlyEqual(layout.bottomDarkArea.size.height, 568.0, 0.001), @"Portrait iPad dark area height must be 568pt");
}

static void TestNearSquareSplitViewClamp(void) {
    // Container is slightly portrait (500 x 510), video is 10:9 (height = 450).
    // With topSafe = 80, topY + height = 530 > 510 -> clamp topY to 60.
    CGSize container = CGSizeMake(500.0, 510.0);
    SLStreamLayoutResult layout = SLComputeStreamLayoutGeometryForVideoSize(container, 80.0, 1000.0, 900.0, NO);

    Require(layout.isTopAnchored, @"Near-square portrait split view with wider video must still top-anchor");
    Require(NearlyEqual(layout.videoFrame.size.height, 450.0, 0.001), @"Video height must remain exact");
    Require(NearlyEqual(layout.videoFrame.origin.y, 60.0, 0.001), @"topY must clamp so video bottom stays inside container");
    Require(NearlyEqual(CGRectGetMaxY(layout.videoFrame), container.height, 0.001),
            @"Clamped video bottom must align flush with container bottom");
    Require(CGRectEqualToRect(layout.bottomDarkArea, CGRectZero),
            @"No bottom dark area when video is clamped flush to container bottom");
}

static void TestPortraitVirtualDisplayStaysCentered(void) {
    // Exact 9:19.5 container with 9:19.5 video (equal aspect) must stay centered.
    CGSize container = CGSizeMake(390.0, 845.0);
    SLStreamLayoutResult exact = SLComputeStreamLayoutGeometryForVideoSize(container, 59.0, 1170.0, 2535.0, NO);
    Require(!exact.isTopAnchored, @"Matching portrait virtual display must NOT top-anchor");
    Require(NearlyEqual(exact.videoFrame.origin.y, 0.0, 0.001), @"Matching portrait display must remain vertically centered at 0");
    Require(NearlyEqual(exact.videoFrame.size.height, container.height, 0.001), @"Matching portrait display must fill height");
    Require(CGRectEqualToRect(exact.bottomDarkArea, CGRectZero), @"Centered mode must have empty bottomDarkArea");

    // Narrower portrait virtual display (9:20) on 9:19.5 container -> videoAspect < containerAspect -> centered horizontally.
    SLStreamLayoutResult narrower = SLComputeStreamLayoutGeometryForVideoSize(container, 59.0, 1080.0, 2400.0, NO);
    Require(!narrower.isTopAnchored, @"Narrower portrait virtual display must NOT top-anchor");
    CGFloat expectedW = 845.0 * (1080.0 / 2400.0);
    Require(NearlyEqual(narrower.videoFrame.size.width, expectedW, 0.001), @"Narrower portrait video must aspect-fit by height");
    Require(NearlyEqual(narrower.videoFrame.origin.x, (390.0 - expectedW) * 0.5, 0.001), @"Narrower portrait video must center horizontally");
    Require(NearlyEqual(narrower.videoFrame.origin.y, 0.0, 0.001), @"Narrower portrait video must stay at y=0");
}

static void TestLandscapeAndTVOSStayCentered(void) {
    // Landscape iPhone with 16:9 video
    CGSize landscapePhone = CGSizeMake(852.0, 393.0);
    SLStreamLayoutResult phoneLayout = SLComputeStreamLayoutGeometryForVideoSize(landscapePhone, 0.0, 1920.0, 1080.0, NO);
    Require(!phoneLayout.isTopAnchored, @"Landscape phone must preserve centered behavior");
    CGFloat expectedW = 393.0 * (16.0 / 9.0);
    Require(NearlyEqual(phoneLayout.videoFrame.size.width, expectedW, 0.001), @"Landscape phone width must aspect-fit");
    Require(NearlyEqual(phoneLayout.videoFrame.origin.x, (852.0 - expectedW) * 0.5, 0.001), @"Landscape phone must center horizontally");
    Require(NearlyEqual(phoneLayout.videoFrame.origin.y, 0.0, 0.001), @"Landscape phone must sit at y=0");

    // Landscape iPad with 16:9 video (letterboxed vertically)
    CGSize landscapePad = CGSizeMake(1024.0, 768.0);
    SLStreamLayoutResult padLayout = SLComputeStreamLayoutGeometryForVideoSize(landscapePad, 24.0, 1920.0, 1080.0, NO);
    Require(!padLayout.isTopAnchored, @"Landscape iPad must preserve centered behavior");
    Require(NearlyEqual(padLayout.videoFrame.size.height, 576.0, 0.001), @"Landscape iPad height must be 576pt");
    Require(NearlyEqual(padLayout.videoFrame.origin.y, (768.0 - 576.0) * 0.5, 0.001), @"Landscape iPad must center vertically");

    // tvOS with portrait container (synthetic guard test) must NEVER top-anchor
    SLStreamLayoutResult tvLayout = SLComputeStreamLayoutGeometryForVideoSize(CGSizeMake(393.0, 852.0), 59.0, 1920.0, 1080.0, YES);
    Require(!tvLayout.isTopAnchored, @"tvOS must never activate top-anchor portrait mode");
    CGFloat tvHeight = 393.0 * (9.0 / 16.0);
    Require(NearlyEqual(tvLayout.videoFrame.origin.y, (852.0 - tvHeight) * 0.5, 0.001), @"tvOS must stay vertically centered");
    Require(CGRectEqualToRect(tvLayout.bottomDarkArea, CGRectZero), @"tvOS must have empty bottomDarkArea");
}

static void TestCoordinateMappingAndBoundaryRejection(void) {
    CGSize container = CGSizeMake(393.0, 852.0);
    SLStreamLayoutResult layout = SLComputeStreamLayoutGeometryForVideoSize(container, 59.0, 1920.0, 1080.0, NO);
    CGRect vf = layout.videoFrame;
    CGPoint mapped = CGPointZero;

    // Top / center / bottom edges map accurately to 0.0 / 0.5 / 1.0
    Require(SLMapPointToVideoFrame(CGPointMake(CGRectGetMinX(vf), CGRectGetMinY(vf)), vf, NO, &mapped),
            @"Top-left corner of video must be accepted");
    Require(NearlyEqual(mapped.x / vf.size.width, 0.0, 1e-6) && NearlyEqual(mapped.y / vf.size.height, 0.0, 1e-6),
            @"Top-left must map to (0.0, 0.0)");

    Require(SLMapPointToVideoFrame(CGPointMake(CGRectGetMidX(vf), CGRectGetMidY(vf)), vf, NO, &mapped),
            @"Center of video must be accepted");
    Require(NearlyEqual(mapped.x / vf.size.width, 0.5, 1e-6) && NearlyEqual(mapped.y / vf.size.height, 0.5, 1e-6),
            @"Center must map to (0.5, 0.5)");

    Require(SLMapPointToVideoFrame(CGPointMake(CGRectGetMaxX(vf), CGRectGetMaxY(vf)), vf, NO, &mapped),
            @"Bottom-right corner of video must be accepted");
    Require(NearlyEqual(mapped.x / vf.size.width, 1.0, 1e-6) && NearlyEqual(mapped.y / vf.size.height, 1.0, 1e-6),
            @"Bottom-right must map to (1.0, 1.0)");

    // Top safe-area inset must be rejected
    Require(!SLMapPointToVideoFrame(CGPointMake(200.0, 20.0), vf, NO, &mapped),
            @"Touch inside top safe-area inset must be rejected");
    Require(CGPointEqualToPoint(mapped, CGPointZero), @"Rejected point must reset outVideoPoint to zero");

    // Bottom dark area must be rejected (no phantom taskbar click!)
    CGFloat darkY = CGRectGetMidY(layout.bottomDarkArea);
    Require(!SLMapPointToVideoFrame(CGPointMake(200.0, darkY), vf, NO, &mapped),
            @"Touch inside bottom dark area must be rejected in absolute/native modes");
    Require(!SLPointIsInsideVideoFrame(CGPointMake(200.0, CGRectGetMaxY(vf) + 1.0), vf),
            @"1pt below video bottom must be outside video frame");

    // Clamp with edge nudge must use video midpoint (not container midpoint!)
    CGPoint nearBottom = CGPointMake(CGRectGetMidX(vf), CGRectGetMaxY(vf) - 0.5);
    CGPoint nudged = SLClampPointToVideoFrame(nearBottom, vf, container, YES);
    Require(NearlyEqual(nudged.y, vf.size.height, 1e-6),
            @"Edge nudge near bottom of top-anchored video must snap to bottom edge (not nudge upward toward container midY)");

    CGPoint nearTop = CGPointMake(CGRectGetMidX(vf), CGRectGetMinY(vf) + 0.5);
    CGPoint nudgedTop = SLClampPointToVideoFrame(nearTop, vf, container, YES);
    Require(NearlyEqual(nudgedTop.y, 0.0, 1e-6),
            @"Edge nudge near top of top-anchored video must snap to top edge");
}

static void TestRelativeTrackpadAcceptsBottomDarkArea(void) {
    CGSize container = CGSizeMake(393.0, 852.0);
    SLStreamLayoutResult layout = SLComputeStreamLayoutGeometryForVideoSize(container, 59.0, 1920.0, 1080.0, NO);
    Require(layout.isTopAnchored, @"Expected top-anchored layout");

    CGPoint insideVideo = CGPointMake(CGRectGetMidX(layout.videoFrame), CGRectGetMidY(layout.videoFrame));
    CGPoint topOfDarkArea = CGPointMake(100.0, CGRectGetMinY(layout.bottomDarkArea) + 2.0);
    CGPoint midDarkArea = CGPointMake(CGRectGetMidX(layout.bottomDarkArea), CGRectGetMidY(layout.bottomDarkArea));
    CGPoint nearBottomDarkArea = CGPointMake(300.0, CGRectGetMaxY(layout.bottomDarkArea) - 10.0);

    Require(SLRelativeTouchAcceptsPoint(insideVideo, container), @"Trackpad must accept touches inside video area");
    Require(SLRelativeTouchAcceptsPoint(topOfDarkArea, container), @"Trackpad must accept touches just below video");
    Require(SLRelativeTouchAcceptsPoint(midDarkArea, container), @"Trackpad must accept touches in center of dark area");
    Require(SLRelativeTouchAcceptsPoint(nearBottomDarkArea, container), @"Trackpad must accept touches near bottom of dark area");
    Require(!SLRelativeTouchAcceptsPoint(CGPointMake(200.0, 900.0), container), @"Trackpad must reject points outside container");
}

static void TestHudContainerBoundsAndDynamicSwitching(void) {
    CGRect bounds = CGRectMake(0.0, 0.0, 393.0, 852.0);
    CGRect hudBounds = SLStreamHudContainerBounds(bounds, 59.0, 0.0, 0.0, 34.0);
    Require(NearlyEqual(hudBounds.origin.y, 59.0, 0.001), @"HUD bounds must clear top safe-area inset");
    Require(NearlyEqual(CGRectGetMaxY(hudBounds), 818.0, 0.001), @"HUD bounds must clear bottom safe-area inset");

    // Hot-switching from 16:9 desktop to 9:19.5 portrait virtual display and back
    SLStreamLayoutResult desktop = SLComputeStreamLayoutGeometryForVideoSize(bounds.size, 59.0, 1920.0, 1080.0, NO);
    SLStreamLayoutResult portraitVD = SLComputeStreamLayoutGeometryForVideoSize(bounds.size, 59.0, 1179.0, 2556.0, NO);
    SLStreamLayoutResult desktopAgain = SLComputeStreamLayoutGeometryForVideoSize(bounds.size, 59.0, 1920.0, 1080.0, NO);
    Require(desktop.isTopAnchored && !portraitVD.isTopAnchored && desktopAgain.isTopAnchored,
            @"Dynamic aspect switches must toggle top-anchor cleanly");
    Require(CGRectEqualToRect(desktop.videoFrame, desktopAgain.videoFrame),
            @"Switching back to 16:9 must restore identical videoFrame");
}

static void TestInvalidInputsAndSourceContracts(NSString *iosRoot) {
    SLStreamLayoutResult zeroContainer = SLComputeStreamLayoutGeometry(CGSizeZero, 59.0, 16.0 / 9.0, NO);
    Require(CGRectEqualToRect(zeroContainer.videoFrame, CGRectZero) && !zeroContainer.isTopAnchored,
            @"Zero container must return empty layout");

    SLStreamLayoutResult nanAspect = SLComputeStreamLayoutGeometry(CGSizeMake(393.0, 852.0), NAN, NAN, NO);
    Require(CGRectEqualToRect(nanAspect.videoFrame, CGRectZero) && !nanAspect.isTopAnchored,
            @"NaN inputs must return empty layout");

    if (iosRoot.length == 0) {
        return;
    }

    NSString *streamVC = [NSString stringWithContentsOfFile:[iosRoot stringByAppendingPathComponent:@"Limelight/ViewControllers/StreamFrameViewController.m"]
                                                   encoding:NSUTF8StringEncoding
                                                      error:nil];
    Require(streamVC != nil, @"Could not read StreamFrameViewController.m");
    Require(![streamVC containsString:@"keyboardLayoutGuide"],
            @"StreamFrameViewController must never use UIView.keyboardLayoutGuide");
    Require([streamVC containsString:@"SLStreamHudContainerBounds"],
            @"StreamFrameViewController must position HUD overlay using SLStreamHudContainerBounds");
    Require([streamVC containsString:@"topAnchoredAlreadyClear"],
            @"StreamFrameViewController must keep top-anchored video fixed when soft keyboard opens");

    NSString *renderer = [NSString stringWithContentsOfFile:[iosRoot stringByAppendingPathComponent:@"Limelight/Stream/VideoDecoderRenderer.m"]
                                                   encoding:NSUTF8StringEncoding
                                                      error:nil];
    Require(renderer != nil && [renderer containsString:@"SLComputeStreamLayoutGeometry"],
            @"VideoDecoderRenderer must use SLComputeStreamLayoutGeometry");

    NSString *streamView = [NSString stringWithContentsOfFile:[iosRoot stringByAppendingPathComponent:@"Limelight/Input/StreamView.m"]
                                                     encoding:NSUTF8StringEncoding
                                                        error:nil];
    Require(streamView != nil && [streamView containsString:@"SLComputeStreamLayoutGeometry"] &&
            [streamView containsString:@"SLClampPointToVideoFrame"],
            @"StreamView must use shared SLStreamLayoutGeometry helpers");

    NSString *absHandler = [NSString stringWithContentsOfFile:[iosRoot stringByAppendingPathComponent:@"Limelight/Input/AbsoluteTouchHandler.m"]
                                                     encoding:NSUTF8StringEncoding
                                                        error:nil];
    Require(absHandler != nil && [absHandler containsString:@"SLPointIsInsideVideoFrame"],
            @"AbsoluteTouchHandler must ignore touches beginning outside videoFrame");

    NSString *nativeHandler = [NSString stringWithContentsOfFile:[iosRoot stringByAppendingPathComponent:@"Limelight/Input/NativeTouchHandler.m"]
                                                        encoding:NSUTF8StringEncoding
                                                           error:nil];
    Require(nativeHandler != nil && [nativeHandler containsString:@"SLPointIsInsideVideoFrame"] &&
            [nativeHandler containsString:@"SLMapPointToVideoFrame"],
            @"NativeTouchHandler must filter outside touches and map against videoFrame");
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        @try {
            NSString *iosRoot = argc > 1 ? [NSString stringWithUTF8String:argv[1]] : @"";
            TestPortraitIPhoneTopAnchor();
            TestPortraitIPadTopAnchor();
            TestNearSquareSplitViewClamp();
            TestPortraitVirtualDisplayStaysCentered();
            TestLandscapeAndTVOSStayCentered();
            TestCoordinateMappingAndBoundaryRejection();
            TestRelativeTrackpadAcceptsBottomDarkArea();
            TestHudContainerBoundsAndDynamicSwitching();
            TestInvalidInputsAndSourceContracts(iosRoot);
            puts("Portrait stream layout checks passed: iPhone/iPad top-anchor, split-view clamp, virtual display/landscape/tvOS centered regression guards, coordinate mapping & outside-touch rejection, bottom dark-area trackpad acceptance, HUD safe-area bounds, dynamic switching, and source contracts.");
        } @catch (NSException *exception) {
            fprintf(stderr, "Portrait stream layout check failed: %s\n", exception.description.UTF8String);
            return 1;
        }
    }
    return 0;
}
