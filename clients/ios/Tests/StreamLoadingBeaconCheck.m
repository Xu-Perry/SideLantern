#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import "SLStreamLoadingOverlayView.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static void Require(BOOL condition, NSString *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message.UTF8String);
        exit(1);
    }
}

static BOOL NearlyEqual(CGFloat a, CGFloat b, CGFloat eps) {
    return fabs((double)(a - b)) <= (double)eps;
}

static void CheckConstants(void) {
    Require(NearlyEqual(kSLBeaconStageSize, 148.0, 0.001), @"stage size must be 148pt");
    Require(NearlyEqual(kSLBeaconGlowSize, 112.0, 0.001), @"glow size must be 112pt");
    Require(NearlyEqual(kSLBeaconRippleBaseSize, 66.0, 0.001), @"ripple base size must be 66pt");
    Require(NearlyEqual(kSLBeaconRippleLineWidth, 1.5, 0.001), @"ripple stroke must be 1.5pt");
    Require(NearlyEqual(kSLBeaconOuterArcDiameter, 112.0, 0.001), @"outer arc diameter must be 112pt");
    Require(NearlyEqual(kSLBeaconOuterArcRadius, 52.0, 0.001), @"outer arc radius must be 52pt");
    Require(NearlyEqual(kSLBeaconOuterPrimaryArcDegrees, 65.0, 0.001), @"primary arc must be 65 deg");
    Require(NearlyEqual(kSLBeaconOuterSecondaryArcDegrees, 65.0, 0.001), @"secondary arc must be 65 deg");
    Require(NearlyEqual(kSLBeaconOuterPrimaryLineWidth, 2.2, 0.001), @"primary line width must be 2.2pt");
    Require(NearlyEqual(kSLBeaconOuterSecondaryLineWidth, 1.6, 0.001), @"secondary line width must be 1.6pt");
    Require(NearlyEqual(kSLBeaconOuterTrackLineWidth, 1.0, 0.001), @"track line width must be 1.0pt");
    Require(NearlyEqual(kSLBeaconInnerArcDiameter, 84.0, 0.001), @"inner arc diameter must be 84pt");
    Require(NearlyEqual(kSLBeaconInnerArcRadius, 38.0, 0.001), @"inner arc radius must be 38pt");
    Require(NearlyEqual(kSLBeaconInnerArcDegrees, 60.0, 0.001), @"inner arc must be 60 deg");
    Require(NearlyEqual(kSLBeaconInnerLineWidth, 1.4, 0.001), @"inner line width must be 1.4pt");
    Require(NearlyEqual(kSLBeaconCoreDiameter, 48.0, 0.001), @"core diameter must be 48pt");
    Require(NearlyEqual(kSLBeaconWickDiameter, 9.0, 0.001), @"wick diameter must be 9pt");
    Require(NearlyEqual(kSLBeaconLanternSize, 26.0, 0.001), @"lantern size must be 26pt");
    Require(NearlyEqual(kSLBeaconLanternDesignBox, 32.0, 0.001), @"lantern design box must be 32");

    Require(NearlyEqual(kSLBeaconBreatheDuration, 2.4, 0.001), @"breathe duration must be 2.4s");
    Require(NearlyEqual(kSLBeaconRippleDuration, 2.4, 0.001), @"ripple duration must be 2.4s");
    Require(NearlyEqual(kSLBeaconRipplePhaseOffset, 1.2, 0.001), @"ripple phase offset must be 1.2s");
    Require(NearlyEqual(kSLBeaconOuterSpinDuration, 3.2, 0.001), @"outer spin must be 3.2s");
    Require(NearlyEqual(kSLBeaconInnerSpinDuration, 2.2, 0.001), @"inner spin must be 2.2s");
    Require(NearlyEqual(kSLBeaconWickPulseDuration, 1.6, 0.001), @"wick pulse must be 1.6s");
    Require(NearlyEqual(kSLBeaconRevealDuration, 0.28, 0.001), @"reveal duration must be 0.28s");
    Require(NearlyEqual(kSLBeaconRevealEndScale, 1.36, 0.001), @"reveal end scale must be 1.36");
}

static void CheckStageScaling(void) {
    Require(NearlyEqual(SLStreamLoadingScaleForStageBounds(CGSizeZero), 1.0, 0.001), @"zero bounds defaults to 1.0");
    Require(NearlyEqual(SLStreamLoadingScaleForStageBounds(CGSizeMake(390, 844)), 1.0, 0.001), @"iPhone portrait uses 1.0");
    Require(NearlyEqual(SLStreamLoadingScaleForStageBounds(CGSizeMake(844, 390)), 1.0, 0.001), @"iPhone landscape uses 1.0");
    Require(NearlyEqual(SLStreamLoadingScaleForStageBounds(CGSizeMake(1920, 1080)), 1.0, 0.001), @"tvOS uses 1.0");
    Require(NearlyEqual(SLStreamLoadingScaleForStageBounds(CGSizeMake(120, 300)), 120.0 / 164.0, 0.001), @"narrow split scales proportionally");
    Require(NearlyEqual(SLStreamLoadingScaleForStageBounds(CGSizeMake(40, 40)), 0.5, 0.001), @"tiny bounds clamps to 0.5");
}

static void CheckStateMachine(void) {
    Require(SLStreamLoadingCanStartFirstFrameReveal(SLStreamLoadingStateActive), @"active may reveal");
    Require(!SLStreamLoadingCanStartFirstFrameReveal(SLStreamLoadingStateRevealing), @"revealing must be idempotent");
    Require(!SLStreamLoadingCanStartFirstFrameReveal(SLStreamLoadingStateDismissed), @"dismissed must not reveal");

    Require(SLStreamLoadingShouldResumeAnimationsOnForeground(SLStreamLoadingStateActive), @"active resumes on foreground");
    Require(!SLStreamLoadingShouldResumeAnimationsOnForeground(SLStreamLoadingStateRevealing), @"revealing must not restart loop");
    Require(!SLStreamLoadingShouldResumeAnimationsOnForeground(SLStreamLoadingStateDismissed), @"dismissed must not restart loop");

    // Unified foreground resume guard (P2-2).
    Require(SLStreamLoadingShouldResumeAnimations(SLStreamLoadingStateActive, NO, YES, NO), @"active visible windowed unpaused resumes");
    Require(!SLStreamLoadingShouldResumeAnimations(SLStreamLoadingStateActive, YES, YES, NO), @"hidden overlay must not resume");
    Require(!SLStreamLoadingShouldResumeAnimations(SLStreamLoadingStateActive, NO, NO, NO), @"windowless overlay must not resume");
    Require(!SLStreamLoadingShouldResumeAnimations(SLStreamLoadingStateActive, NO, YES, YES), @"paused overlay must not resume");
    Require(!SLStreamLoadingShouldResumeAnimations(SLStreamLoadingStateRevealing, NO, YES, NO), @"revealing must not resume");
    Require(!SLStreamLoadingShouldResumeAnimations(SLStreamLoadingStateDismissed, NO, YES, NO), @"dismissed must not resume");

    Require(NearlyEqual(SLStreamLoadingVeilCenterAlpha(NO), 1.0, 0.001), @"opaque veil center alpha must be 1.0");
    Require(NearlyEqual(SLStreamLoadingVeilOuterAlpha(NO), 1.0, 0.001), @"opaque veil outer alpha must be 1.0");
    Require(NearlyEqual(SLStreamLoadingVeilCenterAlpha(YES), 0.50, 0.001), @"translucent scrim center alpha must be 0.50");
    Require(NearlyEqual(SLStreamLoadingVeilOuterAlpha(YES), 0.70, 0.001), @"translucent scrim outer alpha must be 0.70");
}

static void CheckLanternGeometry(void) {
    CGPathRef designPath = SLBeaconCreateLanternPath(CGSizeMake(32.0, 32.0));
    Require(designPath != NULL, @"design path must be non-null");
    CGRect designBox = CGPathGetBoundingBox(designPath);
    Require(NearlyEqual(designBox.origin.x, 9.0, 0.001), @"design minX must be 9");
    Require(NearlyEqual(designBox.origin.y, 7.0, 0.001), @"design minY must be 7");
    Require(NearlyEqual(designBox.size.width, 14.0, 0.001), @"design width must be 14");
    Require(NearlyEqual(designBox.size.height, 18.0, 0.001), @"design height must be 18");
    Require(NearlyEqual(CGRectGetMidX(designBox), 16.0, 0.001), @"design center X must be 16");
    Require(NearlyEqual(CGRectGetMidY(designBox), 16.0, 0.001), @"design center Y must be 16");

    // Verify even-odd hollow cutout.
    Require(!CGPathContainsPoint(designPath, NULL, CGPointMake(16.0, 16.0), true), @"center window must be hollow");
    Require(CGPathContainsPoint(designPath, NULL, CGPointMake(16.0, 9.0), true), @"top cap must be filled");
    Require(CGPathContainsPoint(designPath, NULL, CGPointMake(11.5, 16.0), true), @"left body wall must be filled");
    Require(CGPathContainsPoint(designPath, NULL, CGPointMake(20.5, 16.0), true), @"right body wall must be filled");
    Require(CGPathContainsPoint(designPath, NULL, CGPointMake(16.0, 23.5), true), @"base must be filled");
    Require(!CGPathContainsPoint(designPath, NULL, CGPointMake(16.0, 21.5), true), @"gap above base must be open");
    CGPathRelease(designPath);

    CGPathRef scaledPath = SLBeaconCreateLanternPath(CGSizeMake(26.0, 26.0));
    CGRect scaledBox = CGPathGetBoundingBox(scaledPath);
    CGFloat s = 26.0 / 32.0;
    Require(NearlyEqual(scaledBox.origin.x, 9.0 * s, 0.001), @"scaled minX matches");
    Require(NearlyEqual(scaledBox.origin.y, 7.0 * s, 0.001), @"scaled minY matches");
    Require(NearlyEqual(scaledBox.size.width, 14.0 * s, 0.001), @"scaled width matches");
    Require(NearlyEqual(scaledBox.size.height, 18.0 * s, 0.001), @"scaled height matches");
    Require(NearlyEqual(CGRectGetMidX(scaledBox), 13.0, 0.001), @"scaled center X is 13");
    Require(NearlyEqual(CGRectGetMidY(scaledBox), 13.0, 0.001), @"scaled center Y is 13");
    CGPathRelease(scaledPath);

    CGPathRef zeroPath = SLBeaconCreateLanternPath(CGSizeZero);
    Require(zeroPath != NULL, @"zero path creation must not crash");
    CGRect zeroBox = CGPathGetBoundingBox(zeroPath);
    Require(NearlyEqual(zeroBox.size.width, 0.0, 0.001) && NearlyEqual(zeroBox.size.height, 0.0, 0.001),
            @"zero path must collapse cleanly");
    CGPathRelease(zeroPath);
}

static NSString *ReadText(NSString *path) {
    NSError *err = nil;
    NSString *text = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:&err];
    Require(text != nil && err == nil, [NSString stringWithFormat:@"failed to read %@", path]);
    return text;
}

static void CheckSourceAndStoryboards(NSString *iosRoot) {
    NSString *repoRoot = [iosRoot stringByDeletingLastPathComponent];
    repoRoot = [repoRoot stringByDeletingLastPathComponent];

    NSString *vcSrc = ReadText([iosRoot stringByAppendingPathComponent:@"Limelight/ViewControllers/StreamFrameViewController.m"]);
    Require(![vcSrc containsString:@"_stageLabel"], @"_stageLabel must be removed from StreamFrameViewController.m");
    Require(![vcSrc containsString:@"_tipLabel"], @"_tipLabel must be removed from StreamFrameViewController.m");
    Require(![vcSrc containsString:@"_spinner"], @"_spinner must be removed from StreamFrameViewController.m");
    Require(![vcSrc containsString:@"stream.exit_tip"], @"stream.exit_tip must be removed from StreamFrameViewController.m");
    Require(![vcSrc containsString:@"Starting %@..."], @"hardcoded Starting text must be removed");
    Require(![vcSrc containsString:@"in progress..."], @"hardcoded stage progress text must be removed");
    Require([vcSrc containsString:@"SLStreamLoadingOverlayView"], @"overlay class must be integrated");
    Require([vcSrc containsString:@"forestBaseBackgroundColor"], @"forest background must be set in viewDidLoad");
    Require([vcSrc containsString:@"dismissWithFirstFrameRevealCompletion:"], @"first-frame reveal must be invoked");
    Require([vcSrc containsString:@"dismissImmediately"], @"immediate dismissal must be wired");
    Require([vcSrc containsString:@"resumeAnimationsIfActive"], @"foreground resume must be wired");

    // Confirm videoContentShownForGeneration dispatches to main queue and refreshes layout/gravity monitor on reveal completion (P1).
    NSRange videoShown = [vcSrc rangeOfString:@"- (void)videoContentShownForGeneration:(NSUInteger)generation"];
    Require(videoShown.location != NSNotFound, @"videoContentShownForGeneration: missing");
    NSString *videoShownSnippet = [vcSrc substringWithRange:NSMakeRange(videoShown.location, MIN(950, vcSrc.length - videoShown.location))];
    Require([videoShownSnippet containsString:@"dispatch_async(dispatch_get_main_queue(),"],
            @"videoContentShownForGeneration: must dispatch to main queue");
    Require([videoShownSnippet containsString:@"[strongSelf.view setNeedsLayout];"],
            @"reveal completion must call setNeedsLayout so _settingsFloatButton reappears (P1)");
    Require([videoShownSnippet containsString:@"[strongSelf syncGravityOrientationMonitorState];"],
            @"reveal completion must sync gravity orientation monitor (P1/P2-1)");

    // Confirm hideResumeOverlay syncs gravity monitor and layout even when _resumeOverlayView is nil (P2-1).
    NSRange hideResume = [vcSrc rangeOfString:@"- (void)hideResumeOverlay {"];
    Require(hideResume.location != NSNotFound, @"hideResumeOverlay missing");
    NSString *hideResumeSnippet = [vcSrc substringWithRange:NSMakeRange(hideResume.location, MIN(280, vcSrc.length - hideResume.location))];
    Require(![hideResumeSnippet containsString:@"if (_resumeOverlayView == nil) {\n        return;\n    }"],
            @"hideResumeOverlay must not early-return when _resumeOverlayView is nil (P2-1)");
    Require([hideResumeSnippet containsString:@"[self syncGravityOrientationMonitorState];"],
            @"hideResumeOverlay must always sync gravity orientation monitor (P2-1)");

    // Confirm BackgroundStopping/Suspended/Exiting dismiss the beacon on HideResumeOverlay (P2-4).
    NSRange hideAction = [vcSrc rangeOfString:@"if (actions & SLStreamBackgroundActionHideResumeOverlay) {"];
    Require(hideAction.location != NSNotFound, @"SLStreamBackgroundActionHideResumeOverlay handling missing");
    NSString *hideActionSnippet = [vcSrc substringWithRange:NSMakeRange(hideAction.location, MIN(340, vcSrc.length - hideAction.location))];
    Require([hideActionSnippet containsString:@"SLStreamBackgroundStateBackgroundStopping"] &&
            [hideActionSnippet containsString:@"[_loadingOverlayView dismissImmediately];"],
            @"HideResumeOverlay must dismiss beacon when entering BackgroundStopping (P2-4)");

    // Confirm Tier 2 auto-resume reuses the full 148pt beacon with translucent scrim and hides legacy card.
    NSRange resumeLoading = [vcSrc rangeOfString:@"- (void)showResumeOverlayLoading {"];
    Require(resumeLoading.location != NSNotFound, @"showResumeOverlayLoading missing");
    NSString *resumeLoadingSnippet = [vcSrc substringWithRange:NSMakeRange(resumeLoading.location, MIN(750, vcSrc.length - resumeLoading.location))];
    Require([resumeLoadingSnippet containsString:@"showInView:self.view translucentScrim:YES"],
            @"showResumeOverlayLoading must reuse beacon with translucentScrim:YES");
    Require(![resumeLoadingSnippet containsString:@"stream.resume.reconnecting"],
            @"showResumeOverlayLoading must not show legacy reconnecting text");

    // Confirm error recovery card dismisses the beacon first.
    NSRange resumeError = [vcSrc rangeOfString:@"- (void)showResumeOverlayErrorWithMessage:(NSString *)message {"];
    Require(resumeError.location != NSNotFound, @"showResumeOverlayErrorWithMessage: missing");
    NSString *resumeErrorSnippet = [vcSrc substringWithRange:NSMakeRange(resumeError.location, MIN(220, vcSrc.length - resumeError.location))];
    Require([resumeErrorSnippet containsString:@"[_loadingOverlayView dismissImmediately];"],
            @"showResumeOverlayErrorWithMessage: must dismiss beacon immediately");

    // Confirm ML_ERROR_GRACEFUL_TERMINATION dismisses the beacon before showing error overlay.
    NSRange graceful = [vcSrc rangeOfString:@"case ML_ERROR_GRACEFUL_TERMINATION:"];
    Require(graceful.location != NSNotFound, @"ML_ERROR_GRACEFUL_TERMINATION missing");
    NSString *gracefulSnippet = [vcSrc substringWithRange:NSMakeRange(graceful.location, MIN(380, vcSrc.length - graceful.location))];
    Require([gracefulSnippet containsString:@"dismissImmediately"],
            @"ML_ERROR_GRACEFUL_TERMINATION must dismiss beacon before showing error overlay");

    // Confirm updateOverlayText keeps the beacon above the stats/HUD overlay.
    NSRange updateOverlay = [vcSrc rangeOfString:@"- (void)updateOverlayText:(NSString*)text {"];
    Require(updateOverlay.location != NSNotFound, @"updateOverlayText: missing");
    NSString *updateOverlaySnippet = [vcSrc substringWithRange:NSMakeRange(updateOverlay.location, MIN(2400, vcSrc.length - updateOverlay.location))];
    Require([updateOverlaySnippet containsString:@"bringSubviewToFront:_loadingOverlayView"],
            @"updateOverlayText: must keep _loadingOverlayView above _overlayView");

    NSString *overlaySrc = ReadText([iosRoot stringByAppendingPathComponent:@"Limelight/ViewControllers/SLStreamLoadingOverlayView.m"]);
    Require([overlaySrc containsString:@"self.userInteractionEnabled = NO;"], @"overlay must not swallow gestures");
    Require([overlaySrc containsString:@"removedOnCompletion = NO;"], @"CAAnimations must survive backgrounding");
    Require([overlaySrc containsString:@"kCAFillRuleEvenOdd"], @"lantern must use even-odd fill rule");
    Require([overlaySrc containsString:@"UIApplicationWillEnterForegroundNotification"], @"overlay must observe foreground return");
    Require([overlaySrc containsString:@"SLStreamLoadingShouldResumeAnimations(_loadingState,"] &&
            [overlaySrc containsString:@"self.window != nil"] &&
            [overlaySrc containsString:@"_animationsPaused"],
            @"foreground resume paths must share unified window/paused guard (P2-2)");
    Require([overlaySrc containsString:@"showInView:(UIView *)container translucentScrim:(BOOL)translucentScrim"],
            @"overlay must expose showInView:translucentScrim:");
    Require([overlaySrc containsString:@"[self activateWithTranslucentScrim:translucentScrim];"],
            @"showInView: and showWithTranslucentScrim: must share activateWithTranslucentScrim: reset (P2-3)");
    Require([overlaySrc containsString:@"[parent setNeedsLayout];"],
            @"finalizeDismissal must notify parent layout after detachment (P1)");

    NSArray<NSString *> *storyboards = @[
        @"iPhone.storyboard",
        @"iPad.storyboard",
        @"Moonlight TV/Base.lproj/Main.storyboard",
    ];
    for (NSString *rel in storyboards) {
        NSString *sb = ReadText([iosRoot stringByAppendingPathComponent:rel]);
        NSRange sf = [sb rangeOfString:@"customClass=\"StreamFrameViewController\""];
        Require(sf.location != NSNotFound, [NSString stringWithFormat:@"streamFrame missing in %@", rel]);
        NSString *scene = [sb substringWithRange:NSMakeRange(sf.location, MIN(700, sb.length - sf.location))];
        Require(![scene containsString:@"0.3333357871"], [NSString stringWithFormat:@"gray #555555 still present in %@", rel]);
        Require([scene containsString:@"0.027450980392156862"], [NSString stringWithFormat:@"forest #070A09 missing in %@", rel]);
    }

    NSString *pbx = ReadText([iosRoot stringByAppendingPathComponent:@"Moonlight.xcodeproj/project.pbxproj"]);
    Require([pbx containsString:@"IPHONEOS_DEPLOYMENT_TARGET = 15.0;"], @"iOS 15.0 deployment target must be preserved");
    NSUInteger buildFileCount = 0;
    NSRange searchRange = NSMakeRange(0, pbx.length);
    while (YES) {
        NSRange hit = [pbx rangeOfString:@"SLStreamLoadingOverlayView.m in Sources */ = {isa = PBXBuildFile;" options:0 range:searchRange];
        if (hit.location == NSNotFound) break;
        buildFileCount++;
        NSUInteger next = NSMaxRange(hit);
        searchRange = NSMakeRange(next, pbx.length - next);
    }
    Require(buildFileCount == 2, @"SLStreamLoadingOverlayView.m must be added to both iOS and tvOS targets");

    NSString *spec = ReadText([repoRoot stringByAppendingPathComponent:@"docs/superpowers/specs/2026-12-24-mobile-stream-loading-beacon.md"]);
    Require([spec containsString:@"Beacon Lantern"], @"spec doc must describe Beacon Lantern");
    Require([spec containsString:@"#070A09"], @"spec doc must specify #070A09");
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        if (argc < 2) {
            fprintf(stderr, "Usage: %s <ios_root>\n", argv[0]);
            return 2;
        }
        NSString *iosRoot = [NSString stringWithUTF8String:argv[1]];
        CheckConstants();
        CheckStageScaling();
        CheckStateMachine();
        CheckLanternGeometry();
        CheckSourceAndStoryboards(iosRoot);
        printf("Stream loading beacon checks passed: constants, scaling, state machine, hollow lantern path, StreamFrameViewController, storyboards, pbxproj, and spec.\n");
    }
    return 0;
}
