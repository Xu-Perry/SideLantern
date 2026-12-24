package com.limelight;

import com.limelight.ui.StreamLoadingAnimationMath;
import com.limelight.ui.StreamLoadingAnimationMath.FrameState;
import com.limelight.ui.StreamLoadingAnimationMath.RevealStateMachine;
import com.limelight.ui.StreamLoadingAnimationMath.RevealStateMachine.Action;
import com.limelight.ui.StreamLoadingAnimationMath.RevealStateMachine.State;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

/**
 * Pure JVM unit tests for Scheme A "Beacon Lantern" animation math, cubic-bezier curves,
 * responsive stage fitting, and the first-frame reveal / dismissal state machine.
 */
public class StreamLoadingAnimationMathTest {

    @Test
    public void constantsMatchCrossPlatformVisualSpec() {
        assertEquals(148f, StreamLoadingAnimationMath.STAGE_SIZE_DP, 0.001f);
        assertEquals(0xFF0D1613, StreamLoadingAnimationMath.COLOR_VEIL_CENTER);
        assertEquals(0xFF070A09, StreamLoadingAnimationMath.COLOR_VEIL_EDGE);
        assertEquals(0x800A100E, StreamLoadingAnimationMath.COLOR_VEIL_SCRIM_CENTER);
        assertEquals(0xB3070A09, StreamLoadingAnimationMath.COLOR_VEIL_SCRIM_EDGE);
        assertEquals(0.72f, StreamLoadingAnimationMath.VEIL_EDGE_STOP, 0.001f);
        assertEquals(0xFFEBFAE9, StreamLoadingAnimationMath.COLOR_LANTERN_GLYPH);
        assertEquals(2400L, StreamLoadingAnimationMath.BREATH_PERIOD_MS);
        assertEquals(2400L, StreamLoadingAnimationMath.RIPPLE_PERIOD_MS);
        assertEquals(1200L, StreamLoadingAnimationMath.RIPPLE_PHASE_OFFSET_MS);
        assertEquals(3200L, StreamLoadingAnimationMath.OUTER_ROTATION_PERIOD_MS);
        assertEquals(2200L, StreamLoadingAnimationMath.INNER_ROTATION_PERIOD_MS);
        assertEquals(1600L, StreamLoadingAnimationMath.WICK_PULSE_PERIOD_MS);
        assertEquals(280L, StreamLoadingAnimationMath.REVEAL_DURATION_MS);
        assertEquals(1200L, StreamLoadingAnimationMath.FIRST_FRAME_TIMEOUT_MS);
    }

    @Test
    public void veilColorsAndAnimatorDisabledPolicyMatchSpec() {
        assertEquals(0xFF0D1613, StreamLoadingAnimationMath.veilCenterColor(false));
        assertEquals(0xFF070A09, StreamLoadingAnimationMath.veilEdgeColor(false));
        assertEquals(0x800A100E, StreamLoadingAnimationMath.veilCenterColor(true));
        assertEquals(0xB3070A09, StreamLoadingAnimationMath.veilEdgeColor(true));

        assertTrue(StreamLoadingAnimationMath.shouldCompleteRevealImmediately(false));
        assertFalse(StreamLoadingAnimationMath.shouldCompleteRevealImmediately(true));
    }

    @Test
    public void sineWaveAndCycleFractionCoverFullPeriodCleanly() {
        assertEquals(0f, StreamLoadingAnimationMath.sineWave01(0L, 2400L), 0.0001f);
        assertEquals(0.5f, StreamLoadingAnimationMath.sineWave01(600L, 2400L), 0.0001f);
        assertEquals(1f, StreamLoadingAnimationMath.sineWave01(1200L, 2400L), 0.0001f);
        assertEquals(0.5f, StreamLoadingAnimationMath.sineWave01(1800L, 2400L), 0.0001f);
        assertEquals(0f, StreamLoadingAnimationMath.sineWave01(2400L, 2400L), 0.0001f);
        assertEquals(0f, StreamLoadingAnimationMath.sineWave01(-500L, 2400L), 0.0001f);
        assertEquals(0f, StreamLoadingAnimationMath.sineWave01(500L, 0L), 0.0001f);

        assertEquals(0.5f, StreamLoadingAnimationMath.cycleFraction(0L, 2400L, 1200L), 0.0001f);
        assertEquals(0f, StreamLoadingAnimationMath.cycleFraction(1200L, 2400L, 1200L), 0.0001f);
    }

    @Test
    public void cubicBezierCurvesAreMonotonicEaseOutWithExactEndpoints() {
        assertEquals(0f, StreamLoadingAnimationMath.easeRipple(-0.2f), 0.0001f);
        assertEquals(0f, StreamLoadingAnimationMath.easeRipple(0f), 0.0001f);
        assertEquals(1f, StreamLoadingAnimationMath.easeRipple(1f), 0.0001f);
        assertEquals(1f, StreamLoadingAnimationMath.easeRipple(1.5f), 0.0001f);

        assertEquals(0f, StreamLoadingAnimationMath.easeReveal(0f), 0.0001f);
        assertEquals(1f, StreamLoadingAnimationMath.easeReveal(1f), 0.0001f);

        // Both curves are aggressive ease-out curves: well above linear at t=0.25.
        assertTrue(StreamLoadingAnimationMath.easeRipple(0.25f) > 0.50f);
        assertTrue(StreamLoadingAnimationMath.easeReveal(0.25f) > 0.55f);

        float prevRipple = 0f;
        float prevReveal = 0f;
        for (int i = 1; i <= 20; i++) {
            float t = i / 20f;
            float r = StreamLoadingAnimationMath.easeRipple(t);
            float v = StreamLoadingAnimationMath.easeReveal(t);
            assertTrue("ripple curve must be non-decreasing at t=" + t, r >= prevRipple - 1e-5f);
            assertTrue("reveal curve must be non-decreasing at t=" + t, v >= prevReveal - 1e-5f);
            prevRipple = r;
            prevReveal = v;
        }
    }

    @Test
    public void sampleFrameBreathingRipplesRotationsAndWickMatchRanges() {
        FrameState state = new FrameState();

        // t = 0ms
        StreamLoadingAnimationMath.sampleFrame(0L, 0f, state);
        assertEquals(0.92f, state.glowScale, 0.001f);
        assertEquals(0.70f, state.glowAlpha, 0.001f);
        assertEquals(0.75f, state.ripple0Scale, 0.001f);
        assertEquals(0.78f, state.ripple0Alpha, 0.001f);
        assertTrue(state.ripple1Scale > state.ripple0Scale);
        assertTrue(state.ripple1Alpha < state.ripple0Alpha);
        assertEquals(0f, state.outerAngleDeg, 0.001f);
        assertEquals(0f, state.innerAngleDeg, 0.001f);
        assertEquals(0.98f, state.coreScale, 0.001f);
        assertEquals(0.85f, state.wickScale, 0.001f);
        assertEquals(0.75f, state.wickAlpha, 0.001f);
        assertEquals(1f, state.stageScale, 0.001f);
        assertEquals(1f, state.stageAlpha, 0.001f);
        assertEquals(1f, state.veilAlpha, 0.001f);

        // t = 1200ms (breath peak, ripple1 resets to match ripple0 at t=0)
        StreamLoadingAnimationMath.sampleFrame(1200L, 0f, state);
        assertEquals(1.16f, state.glowScale, 0.001f);
        assertEquals(1.00f, state.glowAlpha, 0.001f);
        assertEquals(0.75f, state.ripple1Scale, 0.001f);
        assertEquals(0.78f, state.ripple1Alpha, 0.001f);
        assertEquals(1.04f, state.coreScale, 0.001f);

        // Outer rotation clockwise 3200ms/rev
        StreamLoadingAnimationMath.sampleFrame(800L, 0f, state);
        assertEquals(90f, state.outerAngleDeg, 0.01f);
        // Wick peak at half of 1600ms
        assertEquals(1.25f, state.wickScale, 0.001f);
        assertEquals(1.00f, state.wickAlpha, 0.001f);

        // Inner rotation counter-clockwise 2200ms/rev
        StreamLoadingAnimationMath.sampleFrame(550L, 0f, state);
        assertEquals(-90f, state.innerAngleDeg, 0.01f);
    }

    @Test
    public void sampleFrameRevealTransitionScalesAndFadesStageAndVeil() {
        FrameState state = new FrameState();

        StreamLoadingAnimationMath.sampleFrame(400L, 0f, state);
        assertEquals(1.00f, state.stageScale, 0.001f);
        assertEquals(1.00f, state.stageAlpha, 0.001f);
        assertEquals(1.00f, state.veilAlpha, 0.001f);

        StreamLoadingAnimationMath.sampleFrame(400L, 0.5f, state);
        assertTrue(state.stageScale > 1.00f && state.stageScale < 1.36f);
        assertTrue(state.stageAlpha > 0f && state.stageAlpha < 1f);
        assertEquals(state.stageAlpha, state.veilAlpha, 0.0001f);

        StreamLoadingAnimationMath.sampleFrame(400L, 1.0f, state);
        assertEquals(1.36f, state.stageScale, 0.001f);
        assertEquals(0.00f, state.stageAlpha, 0.001f);
        assertEquals(0.00f, state.veilAlpha, 0.001f);

        // Out-of-bounds progress clamps safely.
        StreamLoadingAnimationMath.sampleFrame(400L, Float.NaN, state);
        assertEquals(1.00f, state.stageScale, 0.001f);
        assertEquals(1.00f, state.veilAlpha, 0.001f);
        StreamLoadingAnimationMath.sampleFrame(400L, 2.5f, state);
        assertEquals(1.36f, state.stageScale, 0.001f);
        assertEquals(0.00f, state.veilAlpha, 0.001f);
    }

    @Test
    public void stageFitScaleIsOneOnStandardDisplaysAndShrinksOnTinyViewports() {
        // Phone portrait (1080x2400 @ 2.75x)
        assertEquals(1f, StreamLoadingAnimationMath.computeStageFitScale(1080, 2400, 2.75f), 0.001f);
        // Phone landscape (2400x1080 @ 2.75x)
        assertEquals(1f, StreamLoadingAnimationMath.computeStageFitScale(2400, 1080, 2.75f), 0.001f);
        // Android TV 1080p (1920x1080 @ 2.0x)
        assertEquals(1f, StreamLoadingAnimationMath.computeStageFitScale(1920, 1080, 2.0f), 0.001f);
        // Tiny constrained viewport (140dp tall)
        float small = StreamLoadingAnimationMath.computeStageFitScale(400, 140, 1.0f);
        assertTrue(small < 1f && small >= 0.5f);
        assertEquals(1f, StreamLoadingAnimationMath.computeStageFitScale(0, 0, 2f), 0.001f);
    }

    @Test
    public void multiplyAlphaScalesOnlyAlphaChannel() {
        assertEquals(0x8034D399, StreamLoadingAnimationMath.multiplyAlpha(0xFF34D399, 0.5f));
        assertEquals(0x0034D399, StreamLoadingAnimationMath.multiplyAlpha(0xFF34D399, -1f));
        assertEquals(0xFF34D399, StreamLoadingAnimationMath.multiplyAlpha(0xFF34D399, 2f));
    }

    @Test
    public void revealStateMachineNormalFlowWaitsForFirstFrameThenCompletes() {
        RevealStateMachine sm = new RevealStateMachine();
        assertEquals(State.SHOWING, sm.getState());
        assertTrue(sm.isLoadingActive());
        assertTrue(sm.isVisible());

        // Timeout before connection start is ignored.
        assertEquals(Action.NONE, sm.onRevealTimeout());
        assertEquals(State.SHOWING, sm.getState());

        // Connection starts without first frame -> schedules safety timeout.
        assertEquals(Action.SCHEDULE_TIMEOUT, sm.onConnectionStarted());
        assertTrue(sm.isTimeoutScheduled());
        assertEquals(State.SHOWING, sm.getState());
        assertEquals(Action.NONE, sm.onConnectionStarted());

        // First frame arrives -> immediately begins reveal.
        assertEquals(Action.START_REVEAL, sm.onFirstFrameRendered());
        assertEquals(State.REVEALING, sm.getState());
        assertFalse(sm.isLoadingActive());
        assertTrue(sm.isVisible());
        assertFalse(sm.isTimeoutScheduled());

        // Duplicate triggers during reveal are idempotent.
        assertEquals(Action.NONE, sm.onFirstFrameRendered());
        assertEquals(Action.NONE, sm.onRevealTimeout());
        assertEquals(Action.NONE, sm.requestReveal());

        // Animation completes -> dismissed.
        assertEquals(Action.HIDE_IMMEDIATELY, sm.onRevealAnimationComplete());
        assertEquals(State.DISMISSED, sm.getState());
        assertFalse(sm.isLoadingActive());
        assertFalse(sm.isVisible());
        assertEquals(Action.NONE, sm.onRevealAnimationComplete());
        assertEquals(Action.NONE, sm.dismissImmediately());
    }

    @Test
    public void revealStateMachineEarlyFirstFrameRevealsOnConnectionStarted() {
        RevealStateMachine sm = new RevealStateMachine();
        assertEquals(Action.NONE, sm.onFirstFrameRendered());
        assertTrue(sm.hasFirstFrameArrived());
        assertEquals(State.SHOWING, sm.getState());

        assertEquals(Action.START_REVEAL, sm.onConnectionStarted());
        assertEquals(State.REVEALING, sm.getState());
        assertFalse(sm.isTimeoutScheduled());
    }

    @Test
    public void revealStateMachineSafetyTimeoutTriggersRevealWhenNoFirstFrame() {
        RevealStateMachine sm = new RevealStateMachine();
        assertEquals(Action.SCHEDULE_TIMEOUT, sm.onConnectionStarted());
        assertEquals(Action.START_REVEAL, sm.onRevealTimeout());
        assertEquals(State.REVEALING, sm.getState());
        assertEquals(Action.HIDE_IMMEDIATELY, sm.onRevealAnimationComplete());
        assertEquals(State.DISMISSED, sm.getState());
    }

    @Test
    public void revealStateMachineDismissImmediatelyAndResetForShowWorkIdempotently() {
        RevealStateMachine sm = new RevealStateMachine();
        assertEquals(Action.SCHEDULE_TIMEOUT, sm.onConnectionStarted());
        assertEquals(Action.HIDE_IMMEDIATELY, sm.dismissImmediately());
        assertEquals(State.DISMISSED, sm.getState());
        assertFalse(sm.isTimeoutScheduled());
        assertEquals(Action.NONE, sm.dismissImmediately());

        // Can also abort mid-reveal without double-firing.
        sm.resetForShow();
        assertEquals(State.SHOWING, sm.getState());
        assertFalse(sm.hasConnectionStarted());
        assertFalse(sm.hasFirstFrameArrived());
        assertEquals(Action.START_REVEAL, sm.requestReveal());
        assertEquals(Action.HIDE_IMMEDIATELY, sm.dismissImmediately());
        assertEquals(State.DISMISSED, sm.getState());
        assertEquals(Action.NONE, sm.onRevealAnimationComplete());
    }

    @Test
    public void revealStateMachineSupportsTier2TranslucentReconnectResetAndRetry() {
        RevealStateMachine sm = new RevealStateMachine();
        assertFalse(sm.isTranslucentScrim());

        // Initial opaque stream entry finishes revealing.
        assertEquals(Action.SCHEDULE_TIMEOUT, sm.onConnectionStarted());
        assertEquals(Action.START_REVEAL, sm.onFirstFrameRendered());
        assertEquals(Action.HIDE_IMMEDIATELY, sm.onRevealAnimationComplete());
        assertEquals(State.DISMISSED, sm.getState());

        // Tier 2 auto-resume reuses overlay in translucent scrim mode and resets all wait flags.
        sm.resetForShow(true);
        assertTrue(sm.isTranslucentScrim());
        assertEquals(State.SHOWING, sm.getState());
        assertTrue(sm.isLoadingActive());
        assertFalse(sm.hasConnectionStarted());
        assertFalse(sm.hasFirstFrameArrived());
        assertFalse(sm.isTimeoutScheduled());

        // First reconnect attempt fails -> immediate dismiss to reveal error recovery card.
        assertEquals(Action.SCHEDULE_TIMEOUT, sm.onConnectionStarted());
        assertTrue(sm.isTimeoutScheduled());
        assertEquals(Action.HIDE_IMMEDIATELY, sm.dismissImmediately());
        assertFalse(sm.isTimeoutScheduled());
        assertEquals(State.DISMISSED, sm.getState());

        // User taps Retry -> resets cleanly and reveals on first frame.
        sm.resetForShow(true);
        assertTrue(sm.isTranslucentScrim());
        assertEquals(Action.SCHEDULE_TIMEOUT, sm.onConnectionStarted());
        assertEquals(Action.START_REVEAL, sm.onFirstFrameRendered());
        assertEquals(Action.HIDE_IMMEDIATELY, sm.onRevealAnimationComplete());
        assertEquals(State.DISMISSED, sm.getState());

        // Next fresh opaque launch flips scrim flag back to false.
        sm.resetForShow();
        assertFalse(sm.isTranslucentScrim());
        assertEquals(State.SHOWING, sm.getState());
    }
}
