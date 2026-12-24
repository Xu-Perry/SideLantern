package com.limelight;

import android.view.KeyEvent;

import com.limelight.ui.RadialControlHubMath;
import com.limelight.ui.RadialControlHubMath.DualRingGeometry;
import com.limelight.ui.RadialControlHubMath.Insets2F;
import com.limelight.ui.RadialControlHubMath.Point2F;
import com.limelight.ui.RadialControlHubMath.Rect2F;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

/**
 * Pure JVM unit tests for the Mobile Stream Radial Control Hub (Dual-Ring Form A) geometry
 * and app-internal gravity auto-rotation math.
 */
public class StreamRadialControlHubTest {

    // ---- Dual-Ring Clamping ----

    @Test
    public void clampCenterForDualRingKeepsBothRingsInsidePhonePortraitBounds() {
        Rect2F phonePortrait = new Rect2F(0f, 0f, 393f, 852f);
        float innerRadius = 112f;
        float outerReach = 170f;
        float margin = 14f;

        // Right-edge hub anchor near top-right corner
        Point2F clampedRight = RadialControlHubMath.clampCenterForDualRing(
                new Point2F(370f, 110f), phonePortrait, innerRadius, outerReach, margin);
        assertEquals(393f - outerReach - margin, clampedRight.x, 0.01f);
        assertEquals(outerReach + margin, clampedRight.y, 0.01f);

        // Left-edge hub anchor near bottom-left corner
        Point2F clampedLeft = RadialControlHubMath.clampCenterForDualRing(
                new Point2F(20f, 820f), phonePortrait, innerRadius, outerReach, margin);
        assertEquals(outerReach + margin, clampedLeft.x, 0.01f);
        assertEquals(852f - outerReach - margin, clampedLeft.y, 0.01f);
    }

    @Test
    public void clampCenterForDualRingCentersAxisWhenBoundsTighterThanDualRingDiameter() {
        // Compact landscape viewport height (320dp) < 2 * (170 + 14) = 368dp
        Rect2F compactLandscape = new Rect2F(0f, 0f, 760f, 320f);
        Point2F clamped = RadialControlHubMath.clampCenterForDualRing(
                new Point2F(740f, 40f), compactLandscape, 112f, 170f, 14f);

        assertEquals(760f - 170f - 14f, clamped.x, 0.01f);
        assertEquals(160f, clamped.y, 0.01f);
    }

    @Test
    public void clampCenterForDualRingPreservesUnclampedAnchorOnLargeTablet() {
        Rect2F tablet = new Rect2F(0f, 0f, 1024f, 768f);
        Point2F anchor = new Point2F(500f, 400f);
        Point2F clamped = RadialControlHubMath.clampCenterForDualRing(anchor, tablet, 112f, 170f, 14f);
        assertEquals(500f, clamped.x, 0.01f);
        assertEquals(400f, clamped.y, 0.01f);
    }

    @Test
    public void clampCenterHandlesNonFiniteAndEmptyBoundsGracefully() {
        Rect2F bounds = new Rect2F(10f, 20f, 410f, 820f);
        Point2F clamped = RadialControlHubMath.clampCenterForDualRing(
                new Point2F(Float.NaN, Float.POSITIVE_INFINITY), bounds, 112f, 170f, 14f);
        assertEquals(bounds.centerX(), clamped.x, 0.01f);
        assertEquals(bounds.centerY(), clamped.y, 0.01f);

        Point2F anchor = new Point2F(50f, 60f);
        Point2F emptyResult = RadialControlHubMath.clampCenterForDualRing(
                anchor, new Rect2F(0f, 0f, 0f, 0f), 112f, 170f, 14f);
        assertEquals(50f, emptyResult.x, 0.01f);
        assertEquals(60f, emptyResult.y, 0.01f);
    }

    // ---- Responsive Scaling ----

    @Test
    public void computeResponsiveScaleScalesCompactViewportsBetween076And100() {
        assertEquals(1.0f, RadialControlHubMath.computeResponsiveScale(1080f, 2400f, 2.5f), 0.001f);
        float compact = RadialControlHubMath.computeResponsiveScale(2400f, 900f, 3.0f); // minDimDp = 300
        assertTrue("Expected compact scale < 1.0, got " + compact, compact < 1.0f);
        assertTrue("Expected compact scale >= 0.76, got " + compact, compact >= 0.76f);
        assertEquals(0.76f, RadialControlHubMath.computeResponsiveScale(600f, 400f, 3.0f), 0.001f);
    }

    // ---- Inner 6-Slot Sector Selection ----

    @Test
    public void slotIndexForVectorSelectsAllSixClockwiseSlotsFromTop() {
        float r = 78f;
        float deadzone = 30f;
        float maxReach = 112f;

        // 0: Keyboard (-90 deg, top)
        assertEquals(RadialControlHubMath.SLOT_KEYBOARD,
                RadialControlHubMath.slotIndexForVector(0f, -r, deadzone, maxReach, 6));
        // 1: Gamepad (-30 deg, top-right)
        assertEquals(RadialControlHubMath.SLOT_GAMEPAD,
                RadialControlHubMath.slotIndexForVector(
                        (float) (r * Math.cos(Math.toRadians(-30))),
                        (float) (r * Math.sin(Math.toRadians(-30))),
                        deadzone, maxReach, 6));
        // 2: Display (+30 deg, bottom-right)
        assertEquals(RadialControlHubMath.SLOT_DISPLAY,
                RadialControlHubMath.slotIndexForVector(
                        (float) (r * Math.cos(Math.toRadians(30))),
                        (float) (r * Math.sin(Math.toRadians(30))),
                        deadzone, maxReach, 6));
        // 3: Disconnect (+90 deg, bottom)
        assertEquals(RadialControlHubMath.SLOT_DISCONNECT,
                RadialControlHubMath.slotIndexForVector(0f, r, deadzone, maxReach, 6));
        // 4: Controls (+150 deg, bottom-left)
        assertEquals(RadialControlHubMath.SLOT_CONTROLS,
                RadialControlHubMath.slotIndexForVector(
                        (float) (r * Math.cos(Math.toRadians(150))),
                        (float) (r * Math.sin(Math.toRadians(150))),
                        deadzone, maxReach, 6));
        // 5: Mic (-150 deg, top-left)
        assertEquals(RadialControlHubMath.SLOT_MIC,
                RadialControlHubMath.slotIndexForVector(
                        (float) (r * Math.cos(Math.toRadians(-150))),
                        (float) (r * Math.sin(Math.toRadians(-150))),
                        deadzone, maxReach, 6));
    }

    @Test
    public void slotIndexForVectorRespectsDeadzoneMaxReachAndInvalidInputs() {
        assertEquals(-1, RadialControlHubMath.slotIndexForVector(0f, 0f, 30f, 112f, 6));
        assertEquals(-1, RadialControlHubMath.slotIndexForVector(15f, -20f, 30f, 112f, 6)); // dist 25 < 30
        assertEquals(-1, RadialControlHubMath.slotIndexForVector(0f, -150f, 30f, 112f, 6)); // dist 150 > 112
        assertEquals(-1, RadialControlHubMath.slotIndexForVector(Float.NaN, -50f, 30f, 112f, 6));
        assertEquals(-1, RadialControlHubMath.slotIndexForVector(0f, -50f, 30f, 112f, 0));

        // Unlimited reach when maxReach <= 0
        assertEquals(RadialControlHubMath.SLOT_KEYBOARD,
                RadialControlHubMath.slotIndexForVector(0f, -300f, 30f, 0f, 6));
    }

    @Test
    public void innerSlotHasOuterArcMatchesDualRingFormASpec() {
        assertFalse(RadialControlHubMath.innerSlotHasOuterArc(RadialControlHubMath.SLOT_KEYBOARD));
        assertTrue(RadialControlHubMath.innerSlotHasOuterArc(RadialControlHubMath.SLOT_GAMEPAD));
        assertTrue(RadialControlHubMath.innerSlotHasOuterArc(RadialControlHubMath.SLOT_DISPLAY));
        assertFalse(RadialControlHubMath.innerSlotHasOuterArc(RadialControlHubMath.SLOT_DISCONNECT));
        assertTrue(RadialControlHubMath.innerSlotHasOuterArc(RadialControlHubMath.SLOT_CONTROLS));
        assertTrue(RadialControlHubMath.innerSlotHasOuterArc(RadialControlHubMath.SLOT_MIC));
    }

    // ---- Outer Satellite Arc Angles & Hit-Testing ----

    @Test
    public void outerSlotAnglesProducesSymmetricFanWhenRoomIsAmple() {
        float[] angles = new float[8];
        float centerAngle = RadialControlHubMath.innerSlotAngleRad(RadialControlHubMath.SLOT_DISPLAY); // +30 deg
        float spacing = (float) Math.toRadians(28.5);
        Rect2F ample = new Rect2F(0f, 0f, 800f, 800f);
        Point2F center = new Point2F(400f, 400f);

        int written = RadialControlHubMath.outerSlotAngles(
                centerAngle, 4, spacing, center, 144f, 26f, ample, 14f, angles);
        assertEquals(4, written);
        assertEquals(centerAngle - 1.5f * spacing, angles[0], 0.001f);
        assertEquals(centerAngle - 0.5f * spacing, angles[1], 0.001f);
        assertEquals(centerAngle + 0.5f * spacing, angles[2], 0.001f);
        assertEquals(centerAngle + 1.5f * spacing, angles[3], 0.001f);
    }

    @Test
    public void outerSlotAnglesShiftsAwayFromTightTopOrBottomEdgeSoZeroSatellitesClip() {
        float[] angles = new float[8];
        // Tight height viewport where wheel center is near bottom edge and Display (+30 deg) fans downward
        Rect2F tightBottom = new Rect2F(0f, 0f, 600f, 360f);
        Point2F center = new Point2F(300f, 220f);
        float outerRadius = 144f;
        float halfExtent = 26f;
        float margin = 14f;
        float spacing = (float) Math.toRadians(28.5);
        float displayAngle = RadialControlHubMath.innerSlotAngleRad(RadialControlHubMath.SLOT_DISPLAY);

        int written = RadialControlHubMath.outerSlotAngles(
                displayAngle, 4, spacing, center, outerRadius, halfExtent, tightBottom, margin, angles);
        assertEquals(4, written);

        double maxAllowedY = tightBottom.bottom - halfExtent - margin + 0.5;
        double minAllowedY = tightBottom.top + halfExtent + margin - 0.5;
        for (int i = 0; i < written; i++) {
            double py = center.y + outerRadius * Math.sin(angles[i]);
            assertTrue("Satellite " + i + " clipped bottom: py=" + py + " > " + maxAllowedY, py <= maxAllowedY);
            assertTrue("Satellite " + i + " clipped top: py=" + py + " < " + minAllowedY, py >= minAllowedY);
        }
    }

    @Test
    public void outerSlotAnglesRejectsInvalidInputs() {
        float[] angles = new float[2];
        assertEquals(0, RadialControlHubMath.outerSlotAngles(
                0f, 3, 0.5f, new Point2F(100f, 100f), 144f, 26f, null, 14f, angles)); // buffer too small
        assertEquals(0, RadialControlHubMath.outerSlotAngles(
                0f, 0, 0.5f, new Point2F(100f, 100f), 144f, 26f, null, 14f, angles));
        assertEquals(0, RadialControlHubMath.outerSlotAngles(
                0f, 2, 0f, new Point2F(100f, 100f), 144f, 26f, null, 14f, angles));
        assertEquals(0, RadialControlHubMath.outerSlotAngles(
                Float.NaN, 2, 0.5f, new Point2F(100f, 100f), 144f, 26f, null, 14f, angles));
    }

    @Test
    public void outerSlotIndexForPointHitsCorrectSatelliteIncludingPiWrapAround() {
        // Test Controls slot (+150 deg) with 4 satellites spanning across +/-180 deg boundary!
        float[] angles = new float[8];
        Point2F center = new Point2F(400f, 400f);
        float outerRadius = 144f;
        float spacing = (float) Math.toRadians(28.5);
        float controlsAngle = RadialControlHubMath.innerSlotAngleRad(RadialControlHubMath.SLOT_CONTROLS);

        int count = RadialControlHubMath.outerSlotAngles(
                controlsAngle, 4, spacing, center, outerRadius, 26f,
                new Rect2F(0f, 0f, 800f, 800f), 14f, angles);
        assertEquals(4, count);

        for (int i = 0; i < count; i++) {
            float px = center.x + outerRadius * (float) Math.cos(angles[i]);
            float py = center.y + outerRadius * (float) Math.sin(angles[i]);
            int hit = RadialControlHubMath.outerSlotIndexForPoint(
                    new Point2F(px, py), center, angles, count, outerRadius,
                    112f, 220f, (float) Math.toRadians(24.0));
            assertEquals("Expected hit on satellite " + i, i, hit);
        }

        // Inside inner boundary (< 112) returns -1
        assertEquals(-1, RadialControlHubMath.outerSlotIndexForPoint(
                new Point2F(center.x - 80f, center.y + 40f), center, angles, count, outerRadius,
                112f, 220f, (float) Math.toRadians(24.0)));

        // Beyond max reach (> 220) returns -1
        assertEquals(-1, RadialControlHubMath.outerSlotIndexForPoint(
                new Point2F(center.x - 240f, center.y + 100f), center, angles, count, outerRadius,
                112f, 220f, (float) Math.toRadians(24.0)));

        // Opposite side of wheel (far outside angular tolerance) returns -1
        assertEquals(-1, RadialControlHubMath.outerSlotIndexForPoint(
                new Point2F(center.x + 144f, center.y), center, angles, count, outerRadius,
                112f, 220f, (float) Math.toRadians(24.0)));
    }

    // ---- Gravity Auto-Rotation Math ----

    @Test
    public void gravityTargetOrientationDetectsPortraitLandscapeAndReverseLandscape() {
        // Upright portrait: Android accelerometer +Y ~ +1.0g
        assertEquals(RadialControlHubMath.ORIENTATION_PORTRAIT,
                RadialControlHubMath.targetOrientationForAcceleration(
                        0.05, 0.98, 0.12, RadialControlHubMath.ORIENTATION_LANDSCAPE));

        // 90 deg CCW (camera left -> SCREEN_ORIENTATION_LANDSCAPE): +X ~ +1.0g
        assertEquals(RadialControlHubMath.ORIENTATION_LANDSCAPE,
                RadialControlHubMath.targetOrientationForAcceleration(
                        0.96, 0.08, 0.15, RadialControlHubMath.ORIENTATION_PORTRAIT));

        // 90 deg CW (camera right -> SCREEN_ORIENTATION_REVERSE_LANDSCAPE): -X ~ -1.0g
        assertEquals(RadialControlHubMath.ORIENTATION_REVERSE_LANDSCAPE,
                RadialControlHubMath.targetOrientationForAcceleration(
                        -0.95, 0.10, -0.10, RadialControlHubMath.ORIENTATION_PORTRAIT));
    }

    @Test
    public void gravityTargetOrientationPreservesCurrentWhenFlatOnTableOrFaceDown() {
        // Flat face-up (z = +0.85 > 0.75) -> lock current orientation
        assertEquals(RadialControlHubMath.ORIENTATION_LANDSCAPE,
                RadialControlHubMath.targetOrientationForAcceleration(
                        0.70, 0.10, 0.85, RadialControlHubMath.ORIENTATION_LANDSCAPE));

        // Flat face-down (z = -0.90, |z| > 0.75) -> lock current orientation
        assertEquals(RadialControlHubMath.ORIENTATION_PORTRAIT,
                RadialControlHubMath.targetOrientationForAcceleration(
                        -0.80, 0.05, -0.90, RadialControlHubMath.ORIENTATION_PORTRAIT));
    }

    @Test
    public void gravityTargetOrientationAppliesDiagonalHysteresisAndIgnoresUpsideDownPortrait() {
        // 45 deg diagonal tilt (|x| = 0.70, |y| = 0.70 -> secondary >= 0.45) preserves current
        assertEquals(RadialControlHubMath.ORIENTATION_PORTRAIT,
                RadialControlHubMath.targetOrientationForAcceleration(
                        0.70, 0.70, 0.10, RadialControlHubMath.ORIENTATION_PORTRAIT));
        assertEquals(RadialControlHubMath.ORIENTATION_LANDSCAPE,
                RadialControlHubMath.targetOrientationForAcceleration(
                        0.70, 0.70, 0.10, RadialControlHubMath.ORIENTATION_LANDSCAPE));

        // Upside-down portrait (y = -0.98) ignored so notched phones stay upright
        assertEquals(RadialControlHubMath.ORIENTATION_LANDSCAPE,
                RadialControlHubMath.targetOrientationForAcceleration(
                        0.02, -0.98, 0.05, RadialControlHubMath.ORIENTATION_LANDSCAPE));

        // Non-finite values preserve current safely
        assertEquals(RadialControlHubMath.ORIENTATION_PORTRAIT,
                RadialControlHubMath.targetOrientationForAcceleration(
                        Double.NaN, 1.0, 0.0, RadialControlHubMath.ORIENTATION_PORTRAIT));
    }

    @Test
    public void directOuterSatelliteHitUsesStaticTargetOrbitAndIgnoresInnerWheel() {
        Point2F center = new Point2F(400f, 400f);
        float innerRadius = 78f;
        float outerRadius = 144f;
        float directHitRadius = 30f;
        float parentAngle = RadialControlHubMath.innerSlotAngleRad(RadialControlHubMath.SLOT_DISPLAY);
        float[] angles = new float[RadialControlHubMath.MAX_OUTER_SATELLITES];
        int count = RadialControlHubMath.outerSlotAngles(
                parentAngle, 4, (float) Math.toRadians(22.0), center, outerRadius, 26f,
                new Rect2F(0f, 0f, 900f, 900f), 14f, angles);
        assertEquals(4, count);

        // Exact static target centers on the outer orbit hit their corresponding satellite
        for (int i = 0; i < count; i++) {
            float sx = center.x + outerRadius * (float) Math.cos(angles[i]);
            float sy = center.y + outerRadius * (float) Math.sin(angles[i]);
            assertEquals(i, RadialControlHubMath.directOuterSatelliteIndexForPoint(
                    new Point2F(sx, sy), center, angles, count, outerRadius, directHitRadius));
        }

        // Inner slot origin (where spring-out animations start) must never trigger an outer hit
        float innerOriginX = center.x + innerRadius * (float) Math.cos(parentAngle);
        float innerOriginY = center.y + innerRadius * (float) Math.sin(parentAngle);
        assertEquals(-1, RadialControlHubMath.directOuterSatelliteIndexForPoint(
                new Point2F(innerOriginX, innerOriginY), center, angles, count, outerRadius, directHitRadius));

        // Center of wheel must never trigger an outer hit
        assertEquals(-1, RadialControlHubMath.directOuterSatelliteIndexForPoint(
                center, center, angles, count, outerRadius, directHitRadius));
    }

    @Test
    public void radialOrPopoverKeyActionDismissesOnBackEscapeButtonBAndBlocksStreamLeakage() {
        int[] dismissKeys = new int[]{
                KeyEvent.KEYCODE_BACK,
                KeyEvent.KEYCODE_ESCAPE,
                KeyEvent.KEYCODE_BUTTON_B
        };
        for (int key : dismissKeys) {
            assertEquals(Game.RadialPopoverKeyAction.DISMISS_OVERLAY,
                    Game.resolveRadialOrPopoverKeyAction(true, key, KeyEvent.ACTION_DOWN, 0));
            assertEquals(Game.RadialPopoverKeyAction.CONSUME_NOOP,
                    Game.resolveRadialOrPopoverKeyAction(true, key, KeyEvent.ACTION_DOWN, 1));
            assertEquals(Game.RadialPopoverKeyAction.CONSUME_NOOP,
                    Game.resolveRadialOrPopoverKeyAction(true, key, KeyEvent.ACTION_UP, 0));
            assertEquals(Game.RadialPopoverKeyAction.PASSTHROUGH_TO_STREAM,
                    Game.resolveRadialOrPopoverKeyAction(false, key, KeyEvent.ACTION_DOWN, 0));
        }

        // Hardware keyboard & gamepad buttons route to UI (not stream) while overlay is visible
        assertEquals(Game.RadialPopoverKeyAction.PASSTHROUGH_TO_UI,
                Game.resolveRadialOrPopoverKeyAction(true, KeyEvent.KEYCODE_A, KeyEvent.ACTION_DOWN, 0));
        assertEquals(Game.RadialPopoverKeyAction.PASSTHROUGH_TO_UI,
                Game.resolveRadialOrPopoverKeyAction(true, KeyEvent.KEYCODE_SPACE, KeyEvent.ACTION_UP, 0));
        assertEquals(Game.RadialPopoverKeyAction.PASSTHROUGH_TO_UI,
                Game.resolveRadialOrPopoverKeyAction(true, KeyEvent.KEYCODE_BUTTON_A, KeyEvent.ACTION_DOWN, 0));

        // Normal stream pass-through resumes when neither overlay is visible
        assertEquals(Game.RadialPopoverKeyAction.PASSTHROUGH_TO_STREAM,
                Game.resolveRadialOrPopoverKeyAction(false, KeyEvent.KEYCODE_A, KeyEvent.ACTION_DOWN, 0));
    }

    @Test
    public void computeSafeBoundsDeductsOnlyRealInsetsAndKeyboardWithoutDoubleMargin() {
        float density = 2.625f; // 420dpi Medium_Phone
        float w = 1080f;
        float h = 2400f;
        float statusPx = 24f * density;
        float navPx = 24f * density;

        Rect2F safe = RadialControlHubMath.computeSafeBounds(
                w, h, density, new Insets2F(0f, statusPx, 0f, navPx), 0f, 0f);
        assertEquals(0f, safe.left, 0.01f);
        assertEquals(statusPx, safe.top, 0.01f);
        assertEquals(w, safe.right, 0.01f);
        assertEquals(h - navPx, safe.bottom, 0.01f);

        // Landscape with side cutout + system bars
        Rect2F landSafe = RadialControlHubMath.computeSafeBounds(
                h, w, density, new Insets2F(48f * density, statusPx, 0f, navPx), 0f, 0f);
        assertEquals(48f * density, landSafe.left, 0.01f);
        assertEquals(statusPx, landSafe.top, 0.01f);
        assertEquals(h, landSafe.right, 0.01f);
        assertEquals(w - navPx, landSafe.bottom, 0.01f);

        // Huge IME + dock reserve keeps top-anchored MIN_USABLE_RADIAL_HEIGHT_DP inside safe bounds
        Rect2F kbSafe = RadialControlHubMath.computeSafeBounds(
                w, h, density, new Insets2F(0f, statusPx, 0f, navPx), 750f * density, 108f * density);
        assertEquals(statusPx, kbSafe.top, 0.01f);
        assertEquals(statusPx + RadialControlHubMath.MIN_USABLE_RADIAL_HEIGHT_DP * density, kbSafe.bottom, 0.5f);

        // Non-finite and oversized insets never invert or return NaN
        Rect2F hugeInsets = RadialControlHubMath.computeSafeBounds(
                200f, 300f, density, new Insets2F(150f, 200f, 150f, 200f), Float.NaN, -10f);
        assertTrue(Float.isFinite(hugeInsets.left) && Float.isFinite(hugeInsets.right));
        assertTrue(hugeInsets.left <= hugeInsets.right);
        assertTrue(hugeInsets.top <= hugeInsets.bottom);
    }

    @Test
    public void computeDualRingGeometryPreservesFullIosScaleOnNormalPhonesAndScalesHarmonically() {
        float density = 2.625f;
        float margin = RadialControlHubMath.DEFAULT_MARGIN_DP * density;

        // Medium_Phone portrait (411.4 x 914.3dp with 24dp top + 24dp bottom): exact scale == 1.0
        Rect2F mediumPortrait = RadialControlHubMath.computeSafeBounds(
                1080f, 2400f, density, new Insets2F(0f, 24f * density, 0f, 24f * density), 0f, 0f);
        DualRingGeometry gMed = RadialControlHubMath.computeDualRingGeometry(mediumPortrait, density, margin);
        assertEquals(1.0f, gMed.scale, 0.001f);
        assertEquals(238f * density, gMed.outerDiameterPx, 1f);
        assertEquals(151f * density, gMed.outerOrbitRadiusPx, 1f);
        assertEquals(75f * density, gMed.innerOrbitRadiusPx, 1f);

        // Tablet portrait: exact scale == 1.0 (no over-shrinking!)
        Rect2F tabletPortrait = RadialControlHubMath.computeSafeBounds(
                600f * 2f, 960f * 2f, 2f, new Insets2F(0f, 24f * 2f, 0f, 24f * 2f), 0f, 0f);
        DualRingGeometry gTab = RadialControlHubMath.computeDualRingGeometry(tabletPortrait, 2f, 14f * 2f);
        assertEquals(1.0f, gTab.scale, 0.001f);

        // Medium_Phone landscape (914.3 x 363.4dp safe height): gentle harmonic scale (~0.916)
        Rect2F mediumLandscape = RadialControlHubMath.computeSafeBounds(
                2400f, 1080f, density, new Insets2F(0f, 24f * density, 0f, 24f * density), 0f, 0f);
        DualRingGeometry gLand = RadialControlHubMath.computeDualRingGeometry(mediumLandscape, density, margin);
        assertTrue("Expected landscape scale in [0.90, 0.94], got " + gLand.scale,
                gLand.scale >= 0.90f && gLand.scale <= 0.94f);
        float innerToOuterRatio = gLand.outerDiameterPx * 0.5f / gLand.outerOrbitRadiusPx;
        assertEquals("Inner/outer ratio must stay harmonic", 119f / 151f, innerToOuterRatio, 0.02f);

        // Ultra-compact viewport hits 0.76 floor with positive rim gap
        Rect2F tiny = RadialControlHubMath.computeSafeBounds(
                700f * 2f, 260f * 2f, 2f, Insets2F.NONE, 0f, 0f);
        DualRingGeometry gTiny = RadialControlHubMath.computeDualRingGeometry(tiny, 2f, 14f * 2f);
        assertEquals(0.76f, gTiny.scale, 0.001f);
        assertTrue("Outer orbit must remain outside inner disc rim",
                gTiny.outerOrbitRadiusPx > gTiny.innerRadiusPx + 20f * 2f);
    }

    @Test
    public void outerSatellitesStayInsideSafeBoundsAtAllFourCornersInPortraitAndLandscape() {
        float density = 2.625f;
        float margin = RadialControlHubMath.DEFAULT_MARGIN_DP * density;
        Rect2F[] viewports = new Rect2F[]{
                RadialControlHubMath.computeSafeBounds(
                        1080f, 2400f, density, new Insets2F(0f, 24f * density, 0f, 24f * density), 0f, 0f),
                RadialControlHubMath.computeSafeBounds(
                        2400f, 1080f, density, new Insets2F(40f * density, 24f * density, 0f, 24f * density), 0f, 0f),
                RadialControlHubMath.computeSafeBounds(
                        360f * density, 780f * density, density, new Insets2F(0f, 24f * density, 0f, 16f * density), 0f, 0f)
        };
        int[] expandableSlots = new int[]{
                RadialControlHubMath.SLOT_GAMEPAD,
                RadialControlHubMath.SLOT_DISPLAY,
                RadialControlHubMath.SLOT_CONTROLS,
                RadialControlHubMath.SLOT_MIC
        };
        float[] angles = new float[RadialControlHubMath.MAX_OUTER_SATELLITES];

        for (Rect2F safe : viewports) {
            DualRingGeometry g = RadialControlHubMath.computeDualRingGeometry(safe, density, margin);
            float satHalfW = RadialControlHubMath.OUTER_SATELLITE_WIDTH_DP * 0.5f * density * g.scale;
            float satHalfH = RadialControlHubMath.OUTER_SATELLITE_HEIGHT_DP * 0.5f * density * g.scale;
            Point2F[] corners = new Point2F[]{
                    new Point2F(safe.left, safe.top),
                    new Point2F(safe.right, safe.top),
                    new Point2F(safe.left, safe.bottom),
                    new Point2F(safe.right, safe.bottom)
            };

            for (Point2F corner : corners) {
                Point2F center = RadialControlHubMath.clampCenterForDualRing(
                        corner, safe, g.innerRadiusPx, g.outerReachRadiusPx, g.marginPx);
                for (int slot : expandableSlots) {
                    int count = RadialControlHubMath.outerSatelliteCountForSlot(slot);
                    float spacing = RadialControlHubMath.outerSpacingRadForCount(count);
                    int written = RadialControlHubMath.outerSlotAngles(
                            RadialControlHubMath.innerSlotAngleRad(slot), count, spacing,
                            center, g.outerOrbitRadiusPx, g.outerSatelliteHalfExtentPx,
                            safe, g.marginPx, angles);
                    assertEquals(count, written);
                    for (int i = 0; i < written; i++) {
                        float sx = center.x + g.outerOrbitRadiusPx * (float) Math.cos(angles[i]);
                        float sy = center.y + g.outerOrbitRadiusPx * (float) Math.sin(angles[i]);
                        assertTrue("Satellite left clipped: " + (sx - satHalfW) + " < " + safe.left,
                                sx - satHalfW >= safe.left + g.marginPx - 1f);
                        assertTrue("Satellite right clipped: " + (sx + satHalfW) + " > " + safe.right,
                                sx + satHalfW <= safe.right - g.marginPx + 1f);
                        assertTrue("Satellite top clipped: " + (sy - satHalfH) + " < " + safe.top,
                                sy - satHalfH >= safe.top + g.marginPx - 1f);
                        assertTrue("Satellite bottom clipped: " + (sy + satHalfH) + " > " + safe.bottom,
                                sy + satHalfH <= safe.bottom - g.marginPx + 1f);
                    }
                }
            }
        }
    }

    @Test
    public void resolveOuterSatelliteHitNeverStealsInnerDiscAndMatchesSlideHit() {
        float density = 2.625f;
        Rect2F safe = RadialControlHubMath.computeSafeBounds(
                2400f, 1080f, density, new Insets2F(0f, 24f * density, 0f, 24f * density), 0f, 0f);
        DualRingGeometry g = RadialControlHubMath.computeDualRingGeometry(
                safe, density, RadialControlHubMath.DEFAULT_MARGIN_DP * density);
        Point2F center = RadialControlHubMath.clampCenterForDualRing(
                new Point2F(safe.right, safe.top), safe, g.innerRadiusPx, g.outerReachRadiusPx, g.marginPx);
        int count = RadialControlHubMath.outerSatelliteCountForSlot(RadialControlHubMath.SLOT_DISPLAY);
        float[] angles = new float[RadialControlHubMath.MAX_OUTER_SATELLITES];
        int written = RadialControlHubMath.outerSlotAngles(
                RadialControlHubMath.innerSlotAngleRad(RadialControlHubMath.SLOT_DISPLAY),
                count, RadialControlHubMath.outerSpacingRadForCount(count),
                center, g.outerOrbitRadiusPx, g.outerSatelliteHalfExtentPx, safe, g.marginPx, angles);
        assertEquals(count, written);
        float maxAngular = (float) Math.toRadians(RadialControlHubMath.OUTER_HIT_MAX_ANGULAR_DEG);

        // No point inside the inner disc may ever hit an outer satellite.
        for (int deg = 0; deg < 360; deg += 15) {
            double rad = Math.toRadians(deg);
            Point2F inside = new Point2F(
                    center.x + g.innerRadiusPx * 0.99f * (float) Math.cos(rad),
                    center.y + g.innerRadiusPx * 0.99f * (float) Math.sin(rad));
            assertEquals("Outer hit stole inner disc at angle " + deg, -1,
                    RadialControlHubMath.resolveOuterSatelliteHit(
                            inside, center, angles, written,
                            g.outerOrbitRadiusPx, g.outerDirectHitRadiusPx,
                            g.innerRadiusPx, g.outerMaxReachRadiusPx, maxAngular));
        }

        // Every outer satellite target center hits itself cleanly.
        for (int i = 0; i < written; i++) {
            Point2F sat = new Point2F(
                    center.x + g.outerOrbitRadiusPx * (float) Math.cos(angles[i]),
                    center.y + g.outerOrbitRadiusPx * (float) Math.sin(angles[i]));
            assertEquals(i, RadialControlHubMath.resolveOuterSatelliteHit(
                    sat, center, angles, written,
                    g.outerOrbitRadiusPx, g.outerDirectHitRadiusPx,
                    g.innerRadiusPx, g.outerMaxReachRadiusPx, maxAngular));
        }
    }

    @Test
    public void isLayoutUnchangedFiltersRedundantInsetCallbacksWithinEpsilon() {
        Rect2F base = new Rect2F(0f, 63f, 1080f, 2337f);
        assertTrue(RadialControlHubMath.isLayoutUnchanged(
                base, 1020f, 1200f, new Rect2F(0f, 63.3f, 1080f, 2336.8f), 1020.2f, 1199.9f, 0.5f));
        assertFalse(RadialControlHubMath.isLayoutUnchanged(
                base, 1020f, 1200f, new Rect2F(0f, 64f, 1080f, 2337f), 1020f, 1200f, 0.5f));
        assertFalse(RadialControlHubMath.isLayoutUnchanged(
                base, 1020f, 1200f, base, 1021f, 1200f, 0.5f));
        assertFalse(RadialControlHubMath.isLayoutUnchanged(null, 0f, 0f, base, 0f, 0f, 0.5f));
        assertFalse(RadialControlHubMath.isLayoutUnchanged(base, Float.NaN, 0f, base, 0f, 0f, 0.5f));
    }

    @Test
    public void innerSlotEnglishLabelsFitComfortablyInsideInnerDiscAndActiveArc() {
        float discR = RadialControlHubMath.DEFAULT_OUTER_DIAMETER_DP * 0.5f; // 119dp
        float arcR = discR - 2.2f; // 116.8dp
        float orbit = RadialControlHubMath.INNER_ORBIT_RADIUS_DP; // 75dp
        float haloR = discR * RadialControlHubMath.INNER_HALO_RING_RATIO; // ~32.73dp
        float slotH = RadialControlHubMath.INNER_SLOT_HEIGHT_DP; // 57dp
        float labelTop = 43f - slotH * 0.5f;
        float labelBottom = slotH - slotH * 0.5f;
        float circleR = 21f;
        float circleCenterOffsetY = -slotH * 0.5f + circleR;

        // Measured/upper-bound English label widths at 10.5dp bold (fontScale ~1.0)
        int[] slots = new int[]{
                RadialControlHubMath.SLOT_KEYBOARD,
                RadialControlHubMath.SLOT_GAMEPAD,
                RadialControlHubMath.SLOT_DISPLAY,
                RadialControlHubMath.SLOT_DISCONNECT,
                RadialControlHubMath.SLOT_CONTROLS,
                RadialControlHubMath.SLOT_MIC
        };
        float[] labelWidthsDp = new float[]{50f, 49f, 40f, 58f, 47f, 24f};
        float[] scales = new float[]{1.0f, 1.06f, 1.15f};
        float[] minArcClearances = new float[]{6.0f, 4.0f, 0.8f};

        for (int sIdx = 0; sIdx < scales.length; sIdx++) {
            float s = scales[sIdx];
            for (int i = 0; i < slots.length; i++) {
                float angle = RadialControlHubMath.innerSlotAngleRad(slots[i]);
                float cx = orbit * (float) Math.cos(angle);
                float cy = orbit * (float) Math.sin(angle);
                float halfW = labelWidthsDp[i] * 0.5f * s;
                float ly0 = labelTop * s;
                float ly1 = labelBottom * s;
                float[][] corners = new float[][]{
                        {cx - halfW, cy + ly0},
                        {cx + halfW, cy + ly0},
                        {cx - halfW, cy + ly1},
                        {cx + halfW, cy + ly1}
                };
                for (float[] corner : corners) {
                    float dist = (float) Math.hypot(corner[0], corner[1]);
                    assertTrue("Slot " + i + " at scale " + s + " too close to active arc: dist=" + dist
                                    + " arcR=" + arcR,
                            dist <= arcR - minArcClearances[sIdx]);
                }

                // Verify generous clearance from the inner center halo ring at rest.
                if (sIdx == 0) {
                    float iconEdgeDist = (float) Math.hypot(cx, cy + circleCenterOffsetY) - circleR;
                    assertTrue("Slot " + i + " icon too close to inner halo: gap=" + (iconEdgeDist - haloR),
                            iconEdgeDist - haloR >= 12.0f);
                    float lblMinDist = Math.min(
                            (float) Math.hypot(cx, cy + ly0),
                            (float) Math.hypot(cx, cy + ly1));
                    assertTrue("Slot " + i + " label too close to inner halo: gap=" + (lblMinDist - haloR),
                            lblMinDist - haloR >= 12.0f);
                }
            }
        }

        // Outer satellite pill inner edge stays outside the enlarged inner disc rim even at 90 deg.
        float outerInnerEdge = RadialControlHubMath.OUTER_ORBIT_RADIUS_DP
                - RadialControlHubMath.OUTER_SATELLITE_HEIGHT_DP * 0.5f;
        assertTrue("Outer satellites must stay outside inner disc rim: " + outerInnerEdge + " <= " + discR,
                outerInnerEdge > discR);
    }
}
