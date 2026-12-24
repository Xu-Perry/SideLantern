package com.limelight.ui;

/**
 * Pure JVM animation math, visual constants, cubic-bezier easing, and lifecycle state machine
 * for the Scheme A "Beacon Lantern" stream loading overlay.
 *
 * <p>Kept completely free of Android framework dependencies so every timing curve, phase offset,
 * and dismissal transition can be verified directly by JVM unit tests.
 */
public final class StreamLoadingAnimationMath {
    // 1:1 visual specification (dp)
    public static final float STAGE_SIZE_DP = 148f;
    public static final float GLOW_DIAMETER_DP = 112f;
    public static final float GLOW_RADIUS_DP = GLOW_DIAMETER_DP * 0.5f;
    public static final float RIPPLE_BASE_DIAMETER_DP = 66f;
    public static final float RIPPLE_BASE_RADIUS_DP = RIPPLE_BASE_DIAMETER_DP * 0.5f;
    public static final float RIPPLE_STROKE_DP = 1.5f;
    public static final float OUTER_ARC_BOX_DP = 112f;
    public static final float OUTER_ARC_RADIUS_DP = 52f;
    public static final float OUTER_TRACK_STROKE_DP = 1.0f;
    public static final float OUTER_PRIMARY_ARC_SWEEP_DEG = 65f;
    public static final float OUTER_PRIMARY_ARC_STROKE_DP = 2.2f;
    public static final float OUTER_SECONDARY_ARC_SWEEP_DEG = 65f;
    public static final float OUTER_SECONDARY_ARC_STROKE_DP = 1.6f;
    public static final float INNER_ARC_BOX_DP = 84f;
    public static final float INNER_ARC_RADIUS_DP = 38f;
    public static final float INNER_ARC_SWEEP_DEG = 60f;
    public static final float INNER_ARC_STROKE_DP = 1.4f;
    public static final float CORE_DISC_DIAMETER_DP = 48f;
    public static final float CORE_DISC_RADIUS_DP = CORE_DISC_DIAMETER_DP * 0.5f;
    public static final float CORE_DISC_STROKE_DP = 1.0f;
    public static final float CORE_HALO_RADIUS_DP = 36f;
    public static final float WICK_DIAMETER_DP = 9f;
    public static final float WICK_RADIUS_DP = WICK_DIAMETER_DP * 0.5f;
    public static final float LANTERN_ICON_SIZE_DP = 26f;
    public static final float LANTERN_VIEWBOX_SIZE = 32f;

    // 1:1 color palette (ARGB)
    public static final int COLOR_VEIL_CENTER = 0xFF0D1613;
    public static final int COLOR_VEIL_EDGE = 0xFF070A09;
    public static final int COLOR_VEIL_SCRIM_CENTER = 0x800A100E; // rgba(10,16,14,0.50)
    public static final int COLOR_VEIL_SCRIM_EDGE = 0xB3070A09;   // rgba(7,10,9,0.70)
    public static final float VEIL_EDGE_STOP = 0.72f;

    public static final int COLOR_EMERALD_RGB = 0x34D399;
    public static final int COLOR_GLOW_CENTER = 0x5734D399;      // rgba(52,211,153,0.34)
    public static final int COLOR_GLOW_MID = 0x1AFFE29E;         // rgba(255,226,158,0.10)
    public static final int COLOR_GLOW_EDGE = 0x0034D399;        // rgba(52,211,153,0)
    public static final int COLOR_RIPPLE = 0xA634D399;           // rgba(52,211,153,0.65)
    public static final int COLOR_OUTER_TRACK = 0x0FFFFFFF;      // rgba(255,255,255,0.06)
    public static final int COLOR_OUTER_PRIMARY_HEAD = 0xF234D399;   // rgba(52,211,153,0.95)
    public static final int COLOR_OUTER_SECONDARY_HEAD = 0x8534D399; // rgba(52,211,153,0.52)
    public static final int COLOR_INNER_ARC = 0x80EBFAE9;        // rgba(235,250,233,0.50)
    public static final int COLOR_CORE_HALO_INNER = 0x4234D399;  // soft emerald halo
    public static final int COLOR_CORE_GLASS_TOP = 0xB8245742;   // rgba(36,87,66,0.72)
    public static final int COLOR_CORE_GLASS_BOTTOM = 0xEB0E1613;// rgba(14,22,19,0.92)
    public static final int COLOR_CORE_BORDER = 0x5C34D399;      // rgba(52,211,153,0.36)
    public static final int COLOR_WICK_CENTER = 0xFFFFF7D6;      // #FFF7D6
    public static final int COLOR_WICK_MID = 0xFF34D399;         // #34D399 @ 68%
    public static final int COLOR_WICK_EDGE = 0x0034D399;        // transparent
    public static final int COLOR_LANTERN_GLYPH = 0xFFEBFAE9;    // #EBFAE9

    // Animation periods & timing (ms)
    public static final long BREATH_PERIOD_MS = 2400L;
    public static final long RIPPLE_PERIOD_MS = 2400L;
    public static final long RIPPLE_PHASE_OFFSET_MS = 1200L;
    public static final long OUTER_ROTATION_PERIOD_MS = 3200L;
    public static final long INNER_ROTATION_PERIOD_MS = 2200L;
    public static final long WICK_PULSE_PERIOD_MS = 1600L;
    public static final long REVEAL_DURATION_MS = 280L;
    public static final long FIRST_FRAME_TIMEOUT_MS = 1200L;

    // Value ranges
    public static final float GLOW_SCALE_MIN = 0.92f;
    public static final float GLOW_SCALE_MAX = 1.16f;
    public static final float GLOW_ALPHA_MIN = 0.70f;
    public static final float GLOW_ALPHA_MAX = 1.00f;

    public static final float RIPPLE_SCALE_MIN = 0.75f;
    public static final float RIPPLE_SCALE_MAX = 2.05f;
    public static final float RIPPLE_ALPHA_MAX = 0.78f;

    public static final float CORE_SCALE_MIN = 0.98f;
    public static final float CORE_SCALE_MAX = 1.04f;

    public static final float WICK_SCALE_MIN = 0.85f;
    public static final float WICK_SCALE_MAX = 1.25f;
    public static final float WICK_ALPHA_MIN = 0.75f;
    public static final float WICK_ALPHA_MAX = 1.00f;

    public static final float REVEAL_SCALE_END = 1.36f;

    // Cubic-bezier curves matching iOS/CSS spec
    private static final float RIPPLE_P1X = 0.18f;
    private static final float RIPPLE_P1Y = 0.85f;
    private static final float RIPPLE_P2X = 0.32f;
    private static final float RIPPLE_P2Y = 1.00f;

    private static final float REVEAL_P1X = 0.22f;
    private static final float REVEAL_P1Y = 1.00f;
    private static final float REVEAL_P2X = 0.36f;
    private static final float REVEAL_P2Y = 1.00f;

    private StreamLoadingAnimationMath() {}

    /**
     * Reusable snapshot of all animated layer properties for a single frame.
     * Mutated in place by {@link #sampleFrame(long, float, FrameState)} to avoid per-frame allocations.
     */
    public static final class FrameState {
        public float glowScale;
        public float glowAlpha;
        public float ripple0Scale;
        public float ripple0Alpha;
        public float ripple1Scale;
        public float ripple1Alpha;
        public float outerAngleDeg;
        public float innerAngleDeg;
        public float coreScale;
        public float wickScale;
        public float wickAlpha;
        public float stageScale;
        public float stageAlpha;
        public float veilAlpha;
    }

    /**
     * Computes all optical layer transforms and opacities for the given animation clock.
     *
     * @param elapsedMs      non-negative elapsed milliseconds since loading started.
     * @param revealProgress clamped reveal transition progress in {@code [0, 1]}.
     * @param out            target snapshot mutated in place.
     */
    public static void sampleFrame(long elapsedMs, float revealProgress, FrameState out) {
        long safeElapsed = Math.max(0L, elapsedMs);
        float breathWave = sineWave01(safeElapsed, BREATH_PERIOD_MS);

        out.glowScale = lerp(GLOW_SCALE_MIN, GLOW_SCALE_MAX, breathWave);
        out.glowAlpha = lerp(GLOW_ALPHA_MIN, GLOW_ALPHA_MAX, breathWave);

        float ripple0T = cycleFraction(safeElapsed, RIPPLE_PERIOD_MS, 0L);
        float ripple0Eased = easeRipple(ripple0T);
        out.ripple0Scale = lerp(RIPPLE_SCALE_MIN, RIPPLE_SCALE_MAX, ripple0Eased);
        out.ripple0Alpha = RIPPLE_ALPHA_MAX * (1f - ripple0Eased);

        float ripple1T = cycleFraction(safeElapsed, RIPPLE_PERIOD_MS, RIPPLE_PHASE_OFFSET_MS);
        float ripple1Eased = easeRipple(ripple1T);
        out.ripple1Scale = lerp(RIPPLE_SCALE_MIN, RIPPLE_SCALE_MAX, ripple1Eased);
        out.ripple1Alpha = RIPPLE_ALPHA_MAX * (1f - ripple1Eased);

        // Outer arcs rotate clockwise; inner arc rotates counter-clockwise.
        out.outerAngleDeg = cycleFraction(safeElapsed, OUTER_ROTATION_PERIOD_MS, 0L) * 360f;
        out.innerAngleDeg = -cycleFraction(safeElapsed, INNER_ROTATION_PERIOD_MS, 0L) * 360f;

        out.coreScale = lerp(CORE_SCALE_MIN, CORE_SCALE_MAX, breathWave);

        float wickWave = sineWave01(safeElapsed, WICK_PULSE_PERIOD_MS);
        out.wickScale = lerp(WICK_SCALE_MIN, WICK_SCALE_MAX, wickWave);
        out.wickAlpha = lerp(WICK_ALPHA_MIN, WICK_ALPHA_MAX, wickWave);

        float clampedReveal = clamp01(revealProgress);
        float revealEased = easeReveal(clampedReveal);
        out.stageScale = lerp(1f, REVEAL_SCALE_END, revealEased);
        out.stageAlpha = 1f - revealEased;
        out.veilAlpha = 1f - revealEased;
    }

    /**
     * Smooth sinusoidal wave in {@code [0, 1]} starting at 0, peaking at 1 at half period.
     */
    public static float sineWave01(long elapsedMs, long periodMs) {
        if (periodMs <= 0L) {
            return 0f;
        }
        float phase = cycleFraction(elapsedMs, periodMs, 0L);
        return (float) (0.5 - 0.5 * Math.cos(phase * Math.PI * 2.0));
    }

    /**
     * Normalized cycle fraction in {@code [0, 1)}.
     */
    public static float cycleFraction(long elapsedMs, long periodMs, long phaseOffsetMs) {
        if (periodMs <= 0L) {
            return 0f;
        }
        long shifted = Math.max(0L, elapsedMs) + phaseOffsetMs;
        long mod = shifted % periodMs;
        if (mod < 0L) {
            mod += periodMs;
        }
        return (float) mod / (float) periodMs;
    }

    /**
     * Ripple ring easing: {@code cubic-bezier(0.18, 0.85, 0.32, 1.0)}.
     */
    public static float easeRipple(float t) {
        return cubicBezier(t, RIPPLE_P1X, RIPPLE_P1Y, RIPPLE_P2X, RIPPLE_P2Y);
    }

    /**
     * First-frame reveal easing: {@code cubic-bezier(0.22, 1.0, 0.36, 1.0)}.
     */
    public static float easeReveal(float t) {
        return cubicBezier(t, REVEAL_P1X, REVEAL_P1Y, REVEAL_P2X, REVEAL_P2Y);
    }

    /**
     * Evaluates a CSS-compatible 1D cubic-bezier timing function with control points
     * {@code (0, 0), (p1x, p1y), (p2x, p2y), (1, 1)}.
     */
    public static float cubicBezier(float x, float p1x, float p1y, float p2x, float p2y) {
        float targetX = clamp01(x);
        if (targetX <= 0f) {
            return 0f;
        }
        if (targetX >= 1f) {
            return 1f;
        }

        // Solve B_x(u) = targetX using Newton-Raphson with bounded bisection fallback.
        float lo = 0f;
        float hi = 1f;
        float u = targetX;
        for (int i = 0; i < 8; i++) {
            float bx = bezierCoord(u, p1x, p2x) - targetX;
            if (Math.abs(bx) < 1e-5f) {
                break;
            }
            if (bx < 0f) {
                lo = u;
            } else {
                hi = u;
            }
            float dx = bezierDeriv(u, p1x, p2x);
            if (Math.abs(dx) < 1e-6f) {
                u = (lo + hi) * 0.5f;
            } else {
                float next = u - bx / dx;
                if (next <= lo || next >= hi) {
                    u = (lo + hi) * 0.5f;
                } else {
                    u = next;
                }
            }
        }
        return clamp01(bezierCoord(u, p1y, p2y));
    }

    /**
     * Computes a responsive stage scale factor so the {@code 148dp} stage fits even on
     * unusually small viewports while remaining 1:1 on phones, tablets, and Android TV.
     */
    public static float computeStageFitScale(int widthPx, int heightPx, float density) {
        if (widthPx <= 0 || heightPx <= 0 || density <= 0f) {
            return 1f;
        }
        float minDimPx = Math.min(widthPx, heightPx);
        float maxStagePx = minDimPx * 0.85f;
        float targetStagePx = STAGE_SIZE_DP * density;
        if (targetStagePx <= maxStagePx) {
            return 1f;
        }
        return Math.max(0.5f, maxStagePx / targetStagePx);
    }

    /**
     * Resolves the radial veil center color for opaque initial loading vs translucent resume scrim.
     */
    public static int veilCenterColor(boolean translucentScrim) {
        return translucentScrim ? COLOR_VEIL_SCRIM_CENTER : COLOR_VEIL_CENTER;
    }

    /**
     * Resolves the radial veil edge color for opaque initial loading vs translucent resume scrim.
     */
    public static int veilEdgeColor(boolean translucentScrim) {
        return translucentScrim ? COLOR_VEIL_SCRIM_EDGE : COLOR_VEIL_EDGE;
    }

    /**
     * Returns {@code true} when system animators are disabled (duration scale 0) so reveal
     * transitions must dismiss immediately instead of waiting on animator ticks.
     */
    public static boolean shouldCompleteRevealImmediately(boolean animatorsEnabled) {
        return !animatorsEnabled;
    }

    /**
     * Multiplies an ARGB color's alpha channel by a factor in {@code [0, 1]}.
     */
    public static int multiplyAlpha(int color, float factor) {
        float clamped = clamp01(factor);
        int baseAlpha = (color >>> 24) & 0xFF;
        int alpha = Math.round(baseAlpha * clamped);
        return (alpha << 24) | (color & 0x00FFFFFF);
    }

    public static float clamp01(float value) {
        if (Float.isNaN(value) || value <= 0f) {
            return 0f;
        }
        if (value >= 1f) {
            return 1f;
        }
        return value;
    }

    public static float lerp(float a, float b, float t) {
        return a + (b - a) * t;
    }

    private static float bezierCoord(float u, float p1, float p2) {
        float inv = 1f - u;
        return 3f * inv * inv * u * p1
                + 3f * inv * u * u * p2
                + u * u * u;
    }

    private static float bezierDeriv(float u, float p1, float p2) {
        float inv = 1f - u;
        return 3f * inv * inv * p1
                + 6f * inv * u * (p2 - p1)
                + 3f * u * u * (1f - p2);
    }

    /**
     * Pure state machine coordinating connection start, first-frame arrival, safety timeout,
     * reveal fade-out, and idempotent immediate dismissal.
     */
    public static final class RevealStateMachine {
        public enum State {
            SHOWING,
            REVEALING,
            DISMISSED
        }

        public enum Action {
            NONE,
            SCHEDULE_TIMEOUT,
            START_REVEAL,
            HIDE_IMMEDIATELY
        }

        private State state = State.SHOWING;
        private boolean connectionStarted = false;
        private boolean firstFrameArrived = false;
        private boolean timeoutScheduled = false;
        private boolean translucentScrim = false;

        public State getState() {
            return state;
        }

        public boolean isLoadingActive() {
            return state == State.SHOWING;
        }

        public boolean isVisible() {
            return state != State.DISMISSED;
        }

        public boolean hasConnectionStarted() {
            return connectionStarted;
        }

        public boolean hasFirstFrameArrived() {
            return firstFrameArrived;
        }

        public boolean isTimeoutScheduled() {
            return timeoutScheduled;
        }

        public boolean isTranslucentScrim() {
            return translucentScrim;
        }

        /**
         * Resets state for a fresh opaque loading presentation.
         */
        public void resetForShow() {
            resetForShow(false);
        }

        /**
         * Resets state for a fresh loading or translucent auto-resume presentation.
         */
        public void resetForShow(boolean translucentScrim) {
            state = State.SHOWING;
            connectionStarted = false;
            firstFrameArrived = false;
            timeoutScheduled = false;
            this.translucentScrim = translucentScrim;
        }

        /**
         * Records that the stream connection has been established.
         */
        public Action onConnectionStarted() {
            if (state != State.SHOWING) {
                return Action.NONE;
            }
            connectionStarted = true;
            if (firstFrameArrived) {
                state = State.REVEALING;
                timeoutScheduled = false;
                return Action.START_REVEAL;
            }
            if (!timeoutScheduled) {
                timeoutScheduled = true;
                return Action.SCHEDULE_TIMEOUT;
            }
            return Action.NONE;
        }

        /**
         * Records that the first decoded video frame has been rendered.
         */
        public Action onFirstFrameRendered() {
            firstFrameArrived = true;
            if (state == State.SHOWING && connectionStarted) {
                state = State.REVEALING;
                timeoutScheduled = false;
                return Action.START_REVEAL;
            }
            return Action.NONE;
        }

        /**
         * Explicitly requests the first-frame reveal transition (idempotent).
         */
        public Action requestReveal() {
            if (state != State.SHOWING) {
                return Action.NONE;
            }
            state = State.REVEALING;
            timeoutScheduled = false;
            return Action.START_REVEAL;
        }

        /**
         * Handles the post-connection safety timeout when no first-frame callback arrives.
         */
        public Action onRevealTimeout() {
            if (state != State.SHOWING || !connectionStarted) {
                return Action.NONE;
            }
            state = State.REVEALING;
            timeoutScheduled = false;
            return Action.START_REVEAL;
        }

        /**
         * Completes the reveal animation and hides the overlay (idempotent).
         */
        public Action onRevealAnimationComplete() {
            if (state != State.REVEALING) {
                return Action.NONE;
            }
            state = State.DISMISSED;
            timeoutScheduled = false;
            return Action.HIDE_IMMEDIATELY;
        }

        /**
         * Immediately dismisses the overlay without reveal animation (idempotent).
         */
        public Action dismissImmediately() {
            if (state == State.DISMISSED) {
                return Action.NONE;
            }
            state = State.DISMISSED;
            timeoutScheduled = false;
            return Action.HIDE_IMMEDIATELY;
        }
    }
}
