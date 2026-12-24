package com.limelight;

import android.view.KeyEvent;

import com.limelight.ui.RadialControlHubMath;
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
}
