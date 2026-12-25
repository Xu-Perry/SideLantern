package com.limelight;

import com.limelight.ui.PortraitStreamLayout;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

public class PortraitStreamLayoutTest {

    private static final float EPS = 1e-4f;

    @Test
    public void portraitPhone16By9WithCutoutTopAnchorsBelowSafeInset() {
        PortraitStreamLayout.Result r = PortraitStreamLayout.compute(
                1080, 2400, 1920, 1080, 108, false);

        assertTrue(r.topAnchored);
        assertEquals(0, r.videoFrame.left);
        assertEquals(108, r.videoFrame.top);
        assertEquals(1080, r.videoFrame.width);
        assertEquals(608, r.videoFrame.height); // round(1080 * 9 / 16) = 608
        assertEquals(716, r.videoFrame.bottom());

        assertEquals(0, r.bottomDarkArea.left);
        assertEquals(716, r.bottomDarkArea.top);
        assertEquals(1080, r.bottomDarkArea.width);
        assertEquals(1684, r.bottomDarkArea.height);
        assertEquals(2400, r.bottomDarkArea.bottom());
    }

    @Test
    public void portraitPhoneWithoutCutoutAndZeroInsetHandleGracefully() {
        PortraitStreamLayout.Result statusOnly = PortraitStreamLayout.compute(
                1080, 2400, 1920, 1080, 72, false);
        assertTrue(statusOnly.topAnchored);
        assertEquals(72, statusOnly.videoFrame.top);
        assertEquals(608, statusOnly.videoFrame.height);
        assertEquals(680, statusOnly.bottomDarkArea.top);
        assertEquals(1720, statusOnly.bottomDarkArea.height);

        PortraitStreamLayout.Result noInset = PortraitStreamLayout.compute(
                1080, 2400, 1920, 1080, 0, false);
        assertTrue(noInset.topAnchored);
        assertEquals(0, noInset.videoFrame.top);
        assertEquals(608, noInset.videoFrame.height);
        assertEquals(608, noInset.bottomDarkArea.top);
        assertEquals(1792, noInset.bottomDarkArea.height);

        // Negative insets must sanitize to 0
        PortraitStreamLayout.Result negativeInset = PortraitStreamLayout.compute(
                1080, 2400, 1920, 1080, -40, false);
        assertEquals(0, negativeInset.topSafeInset);
        assertEquals(0, negativeInset.videoFrame.top);
    }

    @Test
    public void portraitPhone21By9UltrawidePreservesExactAspect() {
        PortraitStreamLayout.Result r = PortraitStreamLayout.compute(
                1080, 2400, 2560, 1080, 96, false);

        assertTrue(r.topAnchored);
        assertEquals(96, r.videoFrame.top);
        assertEquals(1080, r.videoFrame.width);
        assertEquals(456, r.videoFrame.height); // round(1080 * 1080 / 2560) = 456
        assertEquals(552, r.bottomDarkArea.top);
        assertEquals(1848, r.bottomDarkArea.height);
    }

    @Test
    public void portraitTabletY700TopAnchorsBelowSafeInset() {
        // Lenovo Legion Y700: 1600x2560 portrait with 16:10 video
        PortraitStreamLayout.Result r16x10 = PortraitStreamLayout.compute(
                1600, 2560, 2560, 1600, 48, false);
        assertTrue(r16x10.topAnchored);
        assertEquals(0, r16x10.videoFrame.left);
        assertEquals(48, r16x10.videoFrame.top);
        assertEquals(1600, r16x10.videoFrame.width);
        assertEquals(1000, r16x10.videoFrame.height);
        assertEquals(1048, r16x10.bottomDarkArea.top);
        assertEquals(1512, r16x10.bottomDarkArea.height);

        // Y700 with 16:9 video
        PortraitStreamLayout.Result r16x9 = PortraitStreamLayout.compute(
                1600, 2560, 1920, 1080, 48, false);
        assertTrue(r16x9.topAnchored);
        assertEquals(48, r16x9.videoFrame.top);
        assertEquals(1600, r16x9.videoFrame.width);
        assertEquals(900, r16x9.videoFrame.height);
        assertEquals(948, r16x9.bottomDarkArea.top);
        assertEquals(1612, r16x9.bottomDarkArea.height);
    }

    @Test
    public void splitScreenNearSquareClampsTopSoBottomNeverClips() {
        // Near-square landscape split-screen container stays centered
        PortraitStreamLayout.Result landscapeSplit = PortraitStreamLayout.compute(
                1080, 650, 1920, 1080, 108, false);
        assertFalse(landscapeSplit.topAnchored);

        // Portrait near-square: 1080x1100, 16:9 video (height 608), large topInset=550 -> 550+608=1158 > 1100
        PortraitStreamLayout.Result largeInsetClamp = PortraitStreamLayout.compute(
                1080, 1100, 1920, 1080, 550, false);
        assertTrue(largeInsetClamp.topAnchored);
        assertEquals(492, largeInsetClamp.videoFrame.top); // 1100 - 608
        assertEquals(1100, largeInsetClamp.videoFrame.bottom());
        assertEquals(0, largeInsetClamp.bottomDarkArea.height);
        assertTrue(largeInsetClamp.bottomDarkArea.isEmpty());

        // Portrait near-square: 1080x1100, 4:3 video (1440x1080 -> height 810), topInset=350 -> clamped to 290
        PortraitStreamLayout.Result fourThreeClamp = PortraitStreamLayout.compute(
                1080, 1100, 1440, 1080, 350, false);
        assertTrue(fourThreeClamp.topAnchored);
        assertEquals(290, fourThreeClamp.videoFrame.top);
        assertEquals(810, fourThreeClamp.videoFrame.height);
        assertEquals(1100, fourThreeClamp.videoFrame.bottom());
        assertEquals(0, fourThreeClamp.bottomDarkArea.height);

        // Huge top inset greater than containerHeight clamps safely to top >= 0
        PortraitStreamLayout.Result hugeInset = PortraitStreamLayout.compute(
                1080, 1100, 1920, 1080, 2000, false);
        assertTrue(hugeInset.topAnchored);
        assertEquals(492, hugeInset.videoFrame.top);
        assertEquals(1100, hugeInset.videoFrame.bottom());

        // Extremely narrow ratio where renderedHeight reaches containerHeight clamps topY to 0
        PortraitStreamLayout.Result almostEqualAspect = PortraitStreamLayout.compute(
                1000, 1001, 1000, 1000, 80, false);
        assertTrue(almostEqualAspect.topAnchored);
        assertEquals(1, almostEqualAspect.videoFrame.top); // 1001 - 1000 = 1
        assertEquals(1001, almostEqualAspect.videoFrame.bottom());
    }

    @Test
    public void portraitVirtualDisplayPreservesCenteredLayout() {
        // Exact match 9:19.5 (1080x2340) on 9:19.5 phone
        PortraitStreamLayout.Result exactMatch = PortraitStreamLayout.compute(
                1080, 2340, 1080, 2340, 108, false);
        assertFalse(exactMatch.topAnchored);
        assertEquals(0, exactMatch.videoFrame.left);
        assertEquals(0, exactMatch.videoFrame.top);
        assertEquals(1080, exactMatch.videoFrame.width);
        assertEquals(2340, exactMatch.videoFrame.height);
        assertTrue(exactMatch.bottomDarkArea.isEmpty());

        // Narrower video 9:20 (1080x2400) on 9:19.5 phone (1080x2340)
        PortraitStreamLayout.Result narrowerVideo = PortraitStreamLayout.compute(
                1080, 2340, 1080, 2400, 108, false);
        assertFalse(narrowerVideo.topAnchored);
        assertEquals(2340, narrowerVideo.videoFrame.height);
        assertEquals(1053, narrowerVideo.videoFrame.width); // round(2340 * 1080 / 2400)
        assertEquals(13, narrowerVideo.videoFrame.left);    // (1080 - 1053) / 2
        assertEquals(0, narrowerVideo.videoFrame.top);
        assertTrue(narrowerVideo.bottomDarkArea.isEmpty());
    }

    @Test
    public void landscapePhoneAndTabletPreserveCenteredLayout() {
        PortraitStreamLayout.Result phoneLand = PortraitStreamLayout.compute(
                2400, 1080, 1920, 1080, 0, false);
        assertFalse(phoneLand.topAnchored);
        assertEquals(1920, phoneLand.videoFrame.width);
        assertEquals(1080, phoneLand.videoFrame.height);
        assertEquals(240, phoneLand.videoFrame.left);
        assertEquals(0, phoneLand.videoFrame.top);
        assertTrue(phoneLand.bottomDarkArea.isEmpty());

        PortraitStreamLayout.Result tabletLand = PortraitStreamLayout.compute(
                2560, 1600, 1920, 1080, 48, false);
        assertFalse(tabletLand.topAnchored);
        assertEquals(2560, tabletLand.videoFrame.width);
        assertEquals(1440, tabletLand.videoFrame.height);
        assertEquals(0, tabletLand.videoFrame.left);
        assertEquals(80, tabletLand.videoFrame.top);
        assertTrue(tabletLand.bottomDarkArea.isEmpty());
    }

    @Test
    public void androidTvAlwaysPreservesCenteredLayout() {
        PortraitStreamLayout.Result tvPortrait = PortraitStreamLayout.compute(
                1080, 1920, 1920, 1080, 48, true);
        assertFalse(tvPortrait.topAnchored);
        assertEquals(1080, tvPortrait.videoFrame.width);
        assertEquals(608, tvPortrait.videoFrame.height);
        assertEquals(0, tvPortrait.videoFrame.left);
        assertEquals((1920 - 608) / 2, tvPortrait.videoFrame.top);
        assertTrue(tvPortrait.bottomDarkArea.isEmpty());

        PortraitStreamLayout.Result tvLandscape = PortraitStreamLayout.compute(
                1920, 1080, 1920, 1080, 0, true);
        assertFalse(tvLandscape.topAnchored);
        assertEquals(0, tvLandscape.videoFrame.left);
        assertEquals(0, tvLandscape.videoFrame.top);
    }

    @Test
    public void squareAndInvalidInputsReturnSafeNonTopAnchoredResults() {
        PortraitStreamLayout.Result square = PortraitStreamLayout.compute(
                1080, 1080, 1920, 1080, 48, false);
        assertFalse(square.topAnchored);
        assertEquals(1080, square.videoFrame.width);
        assertEquals(608, square.videoFrame.height);
        assertEquals((1080 - 608) / 2, square.videoFrame.top);

        assertEquals(PortraitStreamLayout.Result.EMPTY,
                PortraitStreamLayout.compute(0, 2400, 1920, 1080, 108, false));
        assertEquals(PortraitStreamLayout.Result.EMPTY,
                PortraitStreamLayout.compute(1080, 0, 1920, 1080, 108, false));
        assertEquals(PortraitStreamLayout.Result.EMPTY,
                PortraitStreamLayout.compute(1080, 2400, 0, 1080, 108, false));
        assertEquals(PortraitStreamLayout.Result.EMPTY,
                PortraitStreamLayout.compute(1080, 2400, 1920, -1080, 108, false));
    }

    @Test
    public void absoluteTouchMapsTopCenterBottomAndRejectsOutsideAreas() {
        PortraitStreamLayout.Result r = PortraitStreamLayout.compute(
                1080, 2400, 1920, 1080, 108, false);
        // videoFrame = (0, 108, 1080, 608), bottom = 716

        float[] top = r.mapTouchToNormalizedVideo(540f, 108f);
        assertNotNull(top);
        assertEquals(0.5f, top[0], EPS);
        assertEquals(0.0f, top[1], EPS);

        float[] center = r.mapTouchToNormalizedVideo(540f, 412f);
        assertNotNull(center);
        assertEquals(0.5f, center[0], EPS);
        assertEquals(0.5f, center[1], EPS);

        float[] bottom = r.mapTouchToNormalizedVideo(540f, 716f);
        assertNotNull(bottom);
        assertEquals(0.5f, bottom[0], EPS);
        assertEquals(1.0f, bottom[1], EPS);

        float[] topLeft = r.mapTouchToNormalizedVideo(0f, 108f);
        assertNotNull(topLeft);
        assertEquals(0.0f, topLeft[0], EPS);
        assertEquals(0.0f, topLeft[1], EPS);

        float[] bottomRight = r.mapTouchToNormalizedVideo(1080f, 716f);
        assertNotNull(bottomRight);
        assertEquals(1.0f, bottomRight[0], EPS);
        assertEquals(1.0f, bottomRight[1], EPS);

        // Reject top safe-area inset
        assertNull(r.mapTouchToNormalizedVideo(540f, 0f));
        assertNull(r.mapTouchToNormalizedVideo(540f, 107.5f));

        // Reject bottom dark area (never clamp into taskbar y=1.0)
        assertNull(r.mapTouchToNormalizedVideo(540f, 716.5f));
        assertNull(r.mapTouchToNormalizedVideo(540f, 1500f));
        assertNull(r.mapTouchToNormalizedVideo(540f, 2399f));

        // Reject horizontal out-of-bounds and non-finite coordinates
        assertNull(r.mapTouchToNormalizedVideo(-1f, 412f));
        assertNull(r.mapTouchToNormalizedVideo(1081f, 412f));
        assertNull(r.mapTouchToNormalizedVideo(Float.NaN, 412f));
        assertNull(r.mapTouchToNormalizedVideo(540f, Float.POSITIVE_INFINITY));
    }

    @Test
    public void trackpadHitTestingAcceptsVideoAndBottomDarkArea() {
        PortraitStreamLayout.Result topAnchored = PortraitStreamLayout.compute(
                1080, 2400, 1920, 1080, 108, false);

        // Video area accepted
        assertTrue(topAnchored.isPointInVideoFrame(540f, 400f));
        assertTrue(topAnchored.isPointInTrackpadArea(540f, 108f));
        assertTrue(topAnchored.isPointInTrackpadArea(540f, 400f));
        assertTrue(topAnchored.isPointInTrackpadArea(540f, 716f));

        // Bottom dark area accepted seamlessly (and NOT considered video frame)
        assertFalse(topAnchored.isPointInVideoFrame(540f, 1400f));
        assertTrue(topAnchored.isPointInBottomDarkArea(540f, 717f));
        assertTrue(topAnchored.isPointInBottomDarkArea(540f, 1400f));
        assertTrue(topAnchored.isPointInBottomDarkArea(540f, 2400f));
        assertTrue(topAnchored.isPointInTrackpadArea(540f, 717f));
        assertTrue(topAnchored.isPointInTrackpadArea(540f, 1400f));
        assertTrue(topAnchored.isPointInTrackpadArea(540f, 2400f));

        // Top safe inset excluded
        assertFalse(topAnchored.isPointInTrackpadArea(540f, 0f));
        assertFalse(topAnchored.isPointInTrackpadArea(540f, 107f));
        assertFalse(topAnchored.isPointInBottomDarkArea(540f, 50f));

        // Centered landscape mode accepts full container
        PortraitStreamLayout.Result landscape = PortraitStreamLayout.compute(
                2400, 1080, 1920, 1080, 0, false);
        assertTrue(landscape.isPointInTrackpadArea(10f, 540f));   // left letterbox
        assertTrue(landscape.isPointInTrackpadArea(1200f, 540f)); // video
        assertTrue(landscape.isPointInTrackpadArea(2390f, 540f)); // right letterbox
        assertFalse(landscape.isPointInBottomDarkArea(1200f, 1000f));
        assertFalse(landscape.isPointInTrackpadArea(-1f, 540f));
    }

    @Test
    public void localVideoBoundsAndDynamicResolutionHotSwitch() {
        assertTrue(PortraitStreamLayout.isPointInLocalVideoBounds(0f, 0f, 1080f, 608f));
        assertTrue(PortraitStreamLayout.isPointInLocalVideoBounds(540f, 304f, 1080f, 608f));
        assertTrue(PortraitStreamLayout.isPointInLocalVideoBounds(1080f, 608f, 1080f, 608f));
        assertFalse(PortraitStreamLayout.isPointInLocalVideoBounds(540f, -0.1f, 1080f, 608f));
        assertFalse(PortraitStreamLayout.isPointInLocalVideoBounds(540f, 608.1f, 1080f, 608f));
        assertFalse(PortraitStreamLayout.isPointInLocalVideoBounds(540f, 304f, 0f, 608f));

        // Simulate hot-switching 16:9 desktop -> 9:19.5 portrait virtual display -> 16:9 desktop
        PortraitStreamLayout.Result desktop = PortraitStreamLayout.compute(
                1080, 2340, 1920, 1080, 108, false);
        assertTrue(desktop.topAnchored);
        assertEquals(108, desktop.videoFrame.top);

        PortraitStreamLayout.Result portraitVd = PortraitStreamLayout.compute(
                1080, 2340, 1080, 2340, 108, false);
        assertFalse(portraitVd.topAnchored);
        assertEquals(0, portraitVd.videoFrame.top);
        assertEquals(2340, portraitVd.videoFrame.height);

        PortraitStreamLayout.Result desktopAgain = PortraitStreamLayout.compute(
                1080, 2340, 1920, 1080, 108, false);
        assertEquals(desktop, desktopAgain);
    }

    @Test
    public void overflowSafeClampHandlesMaxIntTopSafeInset() {
        PortraitStreamLayout.Result maxInt = PortraitStreamLayout.compute(
                1080, 1100, 1920, 1080, Integer.MAX_VALUE, false);
        assertTrue(maxInt.topAnchored);
        assertEquals(608, maxInt.videoFrame.height);
        assertEquals(492, maxInt.videoFrame.top); // 1100 - 608, no int overflow wrap
        assertEquals(1100, maxInt.videoFrame.bottom());
        assertTrue(maxInt.bottomDarkArea.isEmpty());

        PortraitStreamLayout.Result nearMaxInt = PortraitStreamLayout.compute(
                1080, 1100, 1920, 1080, Integer.MAX_VALUE - 10, false);
        assertTrue(nearMaxInt.topAnchored);
        assertEquals(492, nearMaxInt.videoFrame.top);
        assertEquals(1100, nearMaxInt.videoFrame.bottom());
    }

    @Test
    public void activePointerTrackerFiltersOutOfVideoPenAndStylusEvents() {
        PortraitStreamLayout.ActivePointerTracker tracker = new PortraitStreamLayout.ActivePointerTracker();

        // Out-of-video DOWN is rejected and leaves no tracked pointer
        assertFalse(tracker.onDown(0, false));
        assertFalse(tracker.isTracked(0));
        assertFalse(tracker.onUp(0));
        assertFalse(tracker.onCancel());
        assertTrue(tracker.isEmpty());

        // In-video DOWN is tracked; stays tracked until UP even if pointer drags outside
        assertTrue(tracker.onDown(1, true));
        assertTrue(tracker.isTracked(1));
        // Simultaneous out-of-video secondary pointer does not disturb pointer 1
        assertFalse(tracker.onDown(2, false));
        assertTrue(tracker.isTracked(1));
        assertFalse(tracker.isTracked(2));

        // Unpaired UP for pointer 2 ignored; UP for pointer 1 accepted and clears tracking
        assertFalse(tracker.onUp(2));
        assertTrue(tracker.onUp(1));
        assertFalse(tracker.isTracked(1));
        assertFalse(tracker.onUp(1));
        assertTrue(tracker.isEmpty());

        // CANCEL clears active tracking and reports whether anything was active
        assertTrue(tracker.onDown(3, true));
        assertTrue(tracker.onCancel());
        assertTrue(tracker.isEmpty());
        assertFalse(tracker.onCancel());
    }

    @Test
    public void fingerPointerFilterKeepsDarkAreaThumbOutOfGestureStateMachine() {
        PortraitStreamLayout.FingerPointerFilter filter = new PortraitStreamLayout.FingerPointerFilter();
        int down = PortraitStreamLayout.FingerPointerFilter.ACTION_DOWN;
        int up = PortraitStreamLayout.FingerPointerFilter.ACTION_UP;
        int move = PortraitStreamLayout.FingerPointerFilter.ACTION_MOVE;
        int cancel = PortraitStreamLayout.FingerPointerFilter.ACTION_CANCEL;
        int pDown = PortraitStreamLayout.FingerPointerFilter.ACTION_POINTER_DOWN;
        int pUp = PortraitStreamLayout.FingerPointerFilter.ACTION_POINTER_UP;

        // 1. Thumb rests in bottom dark area (pid=0) -> dropped
        PortraitStreamLayout.FingerEventDecision d0 = filter.onEvent(down, 0, false, 1, 0);
        assertTrue(d0.consume);
        assertTrue(filter.isIgnored(0));

        // 2. Index finger taps inside video (pid=1) -> rewritten to single ACTION_DOWN (count=1)
        PortraitStreamLayout.FingerEventDecision d1 = filter.onEvent(pDown, 1, true, 2, 1);
        assertFalse(d1.consume);
        assertEquals(down, d1.actionMasked);
        assertEquals(1, d1.activePointerCount);

        // 3. Move while thumb rests -> activePointerCount stays 1
        PortraitStreamLayout.FingerEventDecision m1 = filter.onEvent(move, 1, true, 2, 1);
        assertFalse(m1.consume);
        assertEquals(move, m1.actionMasked);
        assertEquals(1, m1.activePointerCount);

        // 4. Index finger lifts after dragging into bottom dark area -> STILL completes as ACTION_UP
        PortraitStreamLayout.FingerEventDecision u1 = filter.onEvent(pUp, 1, false, 2, 1);
        assertFalse(u1.consume);
        assertEquals(up, u1.actionMasked);
        assertEquals(1, u1.activePointerCount);

        // 5. Resting thumb lifts -> dropped and clears ignored set
        PortraitStreamLayout.FingerEventDecision u0 = filter.onEvent(up, 0, false, 1, 1);
        assertTrue(u0.consume);
        assertFalse(filter.hasIgnored());

        // 6. Thumb rests (pid=0) while two fingers pinch inside video (pid=1, pid=2)
        assertTrue(filter.onEvent(down, 0, false, 1, 0).consume);
        PortraitStreamLayout.FingerEventDecision p1 = filter.onEvent(pDown, 1, true, 2, 1);
        assertEquals(down, p1.actionMasked);
        assertEquals(1, p1.activePointerCount);
        PortraitStreamLayout.FingerEventDecision p2 = filter.onEvent(pDown, 2, true, 3, 1);
        assertEquals(pDown, p2.actionMasked);
        assertEquals(2, p2.activePointerCount);

        PortraitStreamLayout.FingerEventDecision liftP2 = filter.onEvent(pUp, 2, true, 3, 1);
        assertEquals(pUp, liftP2.actionMasked);
        assertEquals(2, liftP2.activePointerCount);

        PortraitStreamLayout.FingerEventDecision liftP1 = filter.onEvent(pUp, 1, true, 2, 1);
        assertEquals(up, liftP1.actionMasked);
        assertEquals(1, liftP1.activePointerCount);

        // 7. ACTION_CANCEL resets ignored pointers and passes through
        PortraitStreamLayout.FingerEventDecision c = filter.onEvent(cancel, 0, false, 1, 1);
        assertFalse(c.consume);
        assertEquals(cancel, c.actionMasked);
        assertFalse(filter.hasIgnored());

        // 8. Move with only ignored pointers is dropped
        assertTrue(filter.onEvent(down, 5, false, 1, 0).consume);
        assertTrue(filter.onEvent(move, 5, false, 1, 1).consume);
        filter.clear();
        assertFalse(filter.hasIgnored());

        // 9. Stale ignored pointer ID re-entering in bounds recovers cleanly
        assertTrue(filter.onEvent(down, 7, false, 1, 0).consume);
        PortraitStreamLayout.FingerEventDecision recovered = filter.onEvent(down, 7, true, 1, 1);
        assertFalse(recovered.consume);
        assertEquals(down, recovered.actionMasked);
        assertEquals(1, recovered.activePointerCount);
        assertFalse(filter.isIgnored(7));
    }

    @Test
    public void penEventRouterPreservesStylusFallbackOnUnsupportedHost() {
        PortraitStreamLayout.PenEventRouter penRouter = new PortraitStreamLayout.PenEventRouter();
        PortraitStreamLayout.ActivePointerTracker fallback = new PortraitStreamLayout.ActivePointerTracker();

        // 1. Host returns LI_ERR_UNSUPPORTED: DOWN -> MOVE -> UP must all reach stylus fallback
        assertEquals(PortraitStreamLayout.PenRoute.SEND_PEN, penRouter.routeDown(10, true));
        penRouter.onDownSendResult(10, false);
        assertFalse(penRouter.hasActivePen());
        assertFalse(penRouter.isIgnored(10));
        assertTrue(fallback.onDown(10, true));

        assertEquals(PortraitStreamLayout.PenRoute.FALLBACK, penRouter.routeMove(10));
        assertTrue(fallback.isTracked(10));

        assertEquals(PortraitStreamLayout.PenRoute.FALLBACK, penRouter.routeUp(10));
        assertTrue(fallback.onUp(10));
        assertTrue(fallback.isEmpty());

        // 2. Host returns LI_ERR_UNSUPPORTED: DOWN -> MOVE -> CANCEL in top-anchor mode releases button
        assertEquals(PortraitStreamLayout.PenRoute.SEND_PEN, penRouter.routeDown(11, true));
        penRouter.onDownSendResult(11, false);
        assertTrue(fallback.onDown(11, true));

        assertEquals(PortraitStreamLayout.PenRoute.FALLBACK, penRouter.routeMove(11));
        assertEquals(PortraitStreamLayout.PenRoute.FALLBACK,
                penRouter.routeCancel(true, !fallback.isEmpty()));
        assertTrue(fallback.onCancel());
        assertTrue(fallback.isEmpty());

        // 3. Out-of-video pen press is explicitly SWALLOWED (never falls back to stylus click)
        assertEquals(PortraitStreamLayout.PenRoute.SWALLOW, penRouter.routeDown(12, false));
        assertTrue(penRouter.isIgnored(12));
        assertEquals(PortraitStreamLayout.PenRoute.SWALLOW, penRouter.routeMove(12));
        assertEquals(PortraitStreamLayout.PenRoute.SWALLOW, penRouter.routeUp(12));
        assertFalse(penRouter.isIgnored(12));

        // 4. Subsequent in-bounds stroke with same pointerId on unsupported host falls back cleanly
        assertEquals(PortraitStreamLayout.PenRoute.SEND_PEN, penRouter.routeDown(12, true));
        penRouter.onDownSendResult(12, false);
        assertEquals(PortraitStreamLayout.PenRoute.FALLBACK, penRouter.routeMove(12));
        assertEquals(PortraitStreamLayout.PenRoute.FALLBACK, penRouter.routeUp(12));

        // 5. Supported pen host routes full lifecycle and CANCEL to SEND_PEN
        assertEquals(PortraitStreamLayout.PenRoute.SEND_PEN, penRouter.routeDown(13, true));
        penRouter.onDownSendResult(13, true);
        assertTrue(penRouter.hasActivePen());
        assertEquals(PortraitStreamLayout.PenRoute.SEND_PEN, penRouter.routeMove(13));
        assertEquals(PortraitStreamLayout.PenRoute.SEND_PEN, penRouter.routeUp(13));
        assertFalse(penRouter.hasActivePen());

        assertEquals(PortraitStreamLayout.PenRoute.SEND_PEN, penRouter.routeDown(14, true));
        penRouter.onDownSendResult(14, true);
        assertEquals(PortraitStreamLayout.PenRoute.SEND_PEN,
                penRouter.routeCancel(true, false));
        assertFalse(penRouter.hasActivePen());

        // 6. Empty CANCEL swallows when topAnchored and forwards when centered; HOVER filters strictly
        assertEquals(PortraitStreamLayout.PenRoute.SWALLOW,
                penRouter.routeCancel(true, false));
        assertEquals(PortraitStreamLayout.PenRoute.SEND_PEN,
                penRouter.routeCancel(false, false));
        assertEquals(PortraitStreamLayout.PenRoute.SWALLOW, penRouter.routeHover(false));
        assertEquals(PortraitStreamLayout.PenRoute.SEND_PEN, penRouter.routeHover(true));
    }
}
