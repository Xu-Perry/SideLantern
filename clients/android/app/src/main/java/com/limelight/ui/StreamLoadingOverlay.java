package com.limelight.ui;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.SweepGradient;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.Settings;
import android.util.AttributeSet;
import android.view.View;
import android.view.animation.LinearInterpolator;

/**
 * Fullscreen opaque Scheme A "Beacon Lantern" stream loading overlay.
 *
 * <p>Pure visual, zero text, hardware-accelerated Canvas driven by a single animation clock with
 * zero per-frame object allocations. Supports API 21+ (minSdk 21), portrait/landscape rotation,
 * and Android TV screens seamlessly.
 */
public class StreamLoadingOverlay extends View {
    /**
     * Listener invoked once when the overlay transitions out of view (either after the
     * first-frame reveal animation finishes or via {@link #dismissImmediately()}).
     */
    public interface Listener {
        void onOverlayDismissed(boolean revealed);
    }

    private final float density;
    private final StreamLoadingAnimationMath.RevealStateMachine stateMachine =
            new StreamLoadingAnimationMath.RevealStateMachine();
    private final StreamLoadingAnimationMath.FrameState frameState =
            new StreamLoadingAnimationMath.FrameState();
    private final Handler mainHandler = new Handler(Looper.getMainLooper());

    // Pre-allocated paints (zero DrawAllocation in onDraw)
    private final Paint veilPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.DITHER_FLAG);
    private final Paint glowPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.DITHER_FLAG);
    private final Paint ripplePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint outerTrackPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint outerPrimaryArcPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint outerSecondaryArcPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint innerArcPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint coreHaloPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.DITHER_FLAG);
    private final Paint coreGlassPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.DITHER_FLAG);
    private final Paint coreBorderPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint wickPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.DITHER_FLAG);
    private final Paint lanternPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

    // Pre-allocated geometry & reusable bounds
    private final RectF outerArcRect = new RectF();
    private final RectF innerArcRect = new RectF();
    private final Path lanternPath = new Path();

    // Cached pixel metrics (computed once from density)
    private float glowRadiusPx;
    private float rippleBaseRadiusPx;
    private float outerArcRadiusPx;
    private float innerArcRadiusPx;
    private float coreHaloRadiusPx;
    private float coreDiscRadiusPx;
    private float wickRadiusPx;
    private float stageLayerHalfExtentPx;
    private float stageFitScale = 1f;

    // Animation clock
    private ValueAnimator clockAnimator;
    private long startTimeMs;
    private long revealStartTimeMs;
    private boolean translucentScrim = false;
    private Listener listener;

    private final Runnable timeoutRunnable = new Runnable() {
        @Override
        public void run() {
            handleAction(stateMachine.onRevealTimeout());
        }
    };

    private final Runnable revealFallbackRunnable = new Runnable() {
        @Override
        public void run() {
            handleAction(stateMachine.onRevealAnimationComplete());
        }
    };

    public StreamLoadingOverlay(Context context) {
        this(context, null);
    }

    public StreamLoadingOverlay(Context context, AttributeSet attrs) {
        this(context, attrs, 0);
    }

    public StreamLoadingOverlay(Context context, AttributeSet attrs, int defStyleAttr) {
        super(context, attrs, defStyleAttr);
        density = context.getResources().getDisplayMetrics().density;

        setClickable(true);
        setFocusable(true);
        setFocusableInTouchMode(true);
        setWillNotDraw(false);
        setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        // Keep the opaque loading veil above elevated sibling overlays (e.g. hub button, toast).
        setElevation(dp(100f));
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            setDefaultFocusHighlightEnabled(false);
        }

        initPaintsAndGeometry();
        // Start immediately so frame 0 renders the Beacon Lantern with zero flicker.
        show();
    }

    private void initPaintsAndGeometry() {
        glowRadiusPx = dp(StreamLoadingAnimationMath.GLOW_RADIUS_DP);
        rippleBaseRadiusPx = dp(StreamLoadingAnimationMath.RIPPLE_BASE_RADIUS_DP);
        outerArcRadiusPx = dp(StreamLoadingAnimationMath.OUTER_ARC_RADIUS_DP);
        innerArcRadiusPx = dp(StreamLoadingAnimationMath.INNER_ARC_RADIUS_DP);
        coreHaloRadiusPx = dp(StreamLoadingAnimationMath.CORE_HALO_RADIUS_DP);
        coreDiscRadiusPx = dp(StreamLoadingAnimationMath.CORE_DISC_RADIUS_DP);
        wickRadiusPx = dp(StreamLoadingAnimationMath.WICK_RADIUS_DP);
        stageLayerHalfExtentPx = dp(StreamLoadingAnimationMath.STAGE_SIZE_DP * 0.85f);

        outerArcRect.set(-outerArcRadiusPx, -outerArcRadiusPx, outerArcRadiusPx, outerArcRadiusPx);
        innerArcRect.set(-innerArcRadiusPx, -innerArcRadiusPx, innerArcRadiusPx, innerArcRadiusPx);

        // Layer 1: Center breathing glow
        glowPaint.setStyle(Paint.Style.FILL);
        glowPaint.setShader(new RadialGradient(
                0f, 0f, glowRadiusPx,
                new int[]{
                        StreamLoadingAnimationMath.COLOR_GLOW_CENTER,
                        StreamLoadingAnimationMath.COLOR_GLOW_MID,
                        StreamLoadingAnimationMath.COLOR_GLOW_EDGE,
                        StreamLoadingAnimationMath.COLOR_GLOW_EDGE
                },
                new float[]{0f, 0.38f, 0.70f, 1f},
                Shader.TileMode.CLAMP));

        // Layer 2: Dual optical ripple rings
        ripplePaint.setStyle(Paint.Style.STROKE);
        ripplePaint.setStrokeWidth(dp(StreamLoadingAnimationMath.RIPPLE_STROKE_DP));
        ripplePaint.setColor(StreamLoadingAnimationMath.COLOR_RIPPLE);

        // Layer 3: Outer sweeping dual light arcs + base track
        outerTrackPaint.setStyle(Paint.Style.STROKE);
        outerTrackPaint.setStrokeWidth(dp(StreamLoadingAnimationMath.OUTER_TRACK_STROKE_DP));
        outerTrackPaint.setColor(StreamLoadingAnimationMath.COLOR_OUTER_TRACK);

        // Extend bright color slightly past 65 deg so Paint.Cap.ROUND at the leading head stays luminous.
        float[] arcStops = new float[]{0f, 65f / 360f, 70f / 360f, 72f / 360f, 1f};
        outerPrimaryArcPaint.setStyle(Paint.Style.STROKE);
        outerPrimaryArcPaint.setStrokeWidth(dp(StreamLoadingAnimationMath.OUTER_PRIMARY_ARC_STROKE_DP));
        outerPrimaryArcPaint.setStrokeCap(Paint.Cap.ROUND);
        outerPrimaryArcPaint.setShader(new SweepGradient(
                0f, 0f,
                new int[]{
                        0x0034D399,
                        StreamLoadingAnimationMath.COLOR_OUTER_PRIMARY_HEAD,
                        StreamLoadingAnimationMath.COLOR_OUTER_PRIMARY_HEAD,
                        0x0034D399,
                        0x0034D399
                },
                arcStops));

        outerSecondaryArcPaint.setStyle(Paint.Style.STROKE);
        outerSecondaryArcPaint.setStrokeWidth(dp(StreamLoadingAnimationMath.OUTER_SECONDARY_ARC_STROKE_DP));
        outerSecondaryArcPaint.setStrokeCap(Paint.Cap.ROUND);
        outerSecondaryArcPaint.setShader(new SweepGradient(
                0f, 0f,
                new int[]{
                        0x0034D399,
                        StreamLoadingAnimationMath.COLOR_OUTER_SECONDARY_HEAD,
                        StreamLoadingAnimationMath.COLOR_OUTER_SECONDARY_HEAD,
                        0x0034D399,
                        0x0034D399
                },
                arcStops));

        // Layer 4: Inner counter-rotating micro arc
        innerArcPaint.setStyle(Paint.Style.STROKE);
        innerArcPaint.setStrokeWidth(dp(StreamLoadingAnimationMath.INNER_ARC_STROKE_DP));
        innerArcPaint.setStrokeCap(Paint.Cap.ROUND);
        innerArcPaint.setColor(StreamLoadingAnimationMath.COLOR_INNER_ARC);

        // Layer 5: Core outer halo (API 21 compatible alternative to shadowLayer)
        coreHaloPaint.setStyle(Paint.Style.FILL);
        coreHaloPaint.setShader(new RadialGradient(
                0f, 0f, coreHaloRadiusPx,
                new int[]{
                        StreamLoadingAnimationMath.COLOR_CORE_HALO_INNER,
                        StreamLoadingAnimationMath.COLOR_CORE_HALO_INNER,
                        0x0034D399
                },
                new float[]{0f, coreDiscRadiusPx / coreHaloRadiusPx, 1f},
                Shader.TileMode.CLAMP));

        // Layer 5: Glass disc centered slightly above midpoint (50%, 44%)
        float glassCenterY = (0.44f - 0.50f) * dp(StreamLoadingAnimationMath.CORE_DISC_DIAMETER_DP);
        float glassGradientRadius = dp(StreamLoadingAnimationMath.CORE_DISC_DIAMETER_DP) * 0.60f;
        coreGlassPaint.setStyle(Paint.Style.FILL);
        coreGlassPaint.setShader(new RadialGradient(
                0f, glassCenterY, glassGradientRadius,
                new int[]{
                        StreamLoadingAnimationMath.COLOR_CORE_GLASS_TOP,
                        StreamLoadingAnimationMath.COLOR_CORE_GLASS_BOTTOM
                },
                new float[]{0f, 1f},
                Shader.TileMode.CLAMP));

        coreBorderPaint.setStyle(Paint.Style.STROKE);
        coreBorderPaint.setStrokeWidth(dp(StreamLoadingAnimationMath.CORE_DISC_STROKE_DP));
        coreBorderPaint.setColor(StreamLoadingAnimationMath.COLOR_CORE_BORDER);

        // Layer 5: Warm gold wick pulsing inside the hollow lantern window
        wickPaint.setStyle(Paint.Style.FILL);
        wickPaint.setShader(new RadialGradient(
                0f, 0f, wickRadiusPx,
                new int[]{
                        StreamLoadingAnimationMath.COLOR_WICK_CENTER,
                        StreamLoadingAnimationMath.COLOR_WICK_MID,
                        StreamLoadingAnimationMath.COLOR_WICK_EDGE
                },
                new float[]{0f, 0.68f, 1f},
                Shader.TileMode.CLAMP));

        // Layer 5: Minimalist SideLantern glyph (26dp in 32x32 viewbox, EVEN_ODD fill)
        lanternPaint.setStyle(Paint.Style.FILL);
        lanternPaint.setColor(StreamLoadingAnimationMath.COLOR_LANTERN_GLYPH);
        buildLanternPath();

        // Background veil initialized with a placeholder; exact bounds shader built in onSizeChanged.
        veilPaint.setStyle(Paint.Style.FILL);
        veilPaint.setColor(StreamLoadingAnimationMath.COLOR_VEIL_EDGE);
    }

    private void buildLanternPath() {
        float iconSizePx = dp(StreamLoadingAnimationMath.LANTERN_ICON_SIZE_DP);
        float scale = iconSizePx / StreamLoadingAnimationMath.LANTERN_VIEWBOX_SIZE;
        float half = iconSizePx * 0.5f;

        lanternPath.reset();
        lanternPath.setFillType(Path.FillType.EVEN_ODD);

        // Top cap: M13,7 L19,7 L19,11 L13,11 Z
        addScaledRect(lanternPath, 13f, 7f, 19f, 11f, scale, half);
        // Hollow body outer: M10,11 L22,11 L22,21 L10,21 Z
        addScaledRect(lanternPath, 10f, 11f, 22f, 21f, scale, half);
        // Hollow body cutout: M13,13 L19,13 L19,19 L13,19 Z
        addScaledRect(lanternPath, 13f, 13f, 19f, 19f, scale, half);
        // Base: M9,22 L23,22 L23,25 L9,25 Z
        addScaledRect(lanternPath, 9f, 22f, 23f, 25f, scale, half);
    }

    private static void addScaledRect(Path path, float left, float top, float right, float bottom,
                                      float scale, float half) {
        path.moveTo(left * scale - half, top * scale - half);
        path.lineTo(right * scale - half, top * scale - half);
        path.lineTo(right * scale - half, bottom * scale - half);
        path.lineTo(left * scale - half, bottom * scale - half);
        path.close();
    }

    public void setListener(Listener listener) {
        this.listener = listener;
    }

    /**
     * Shows the overlay with the opaque forest radial veil and starts the single animation clock.
     */
    public void show() {
        show(false);
    }

    /**
     * Shows the overlay and starts the single hardware-accelerated animation clock.
     *
     * @param translucentScrim {@code true} for Tier 2 auto-resume over the frozen stream frame;
     *                         {@code false} for the opaque initial stream loading veil.
     */
    public void show(boolean translucentScrim) {
        cancelTimeout();
        cancelRevealFallback();
        stopClock();
        this.translucentScrim = translucentScrim;
        stateMachine.resetForShow(translucentScrim);
        startTimeMs = SystemClock.uptimeMillis();
        revealStartTimeMs = 0L;

        veilPaint.setColor(StreamLoadingAnimationMath.veilEdgeColor(translucentScrim));
        rebuildVeilShader(getWidth(), getHeight());

        setClickable(true);
        setFocusable(true);
        setFocusableInTouchMode(true);
        setVisibility(View.VISIBLE);
        StreamLoadingAnimationMath.sampleFrame(0L, 0f, frameState);
        startClock();
        invalidate();
    }

    /**
     * Returns {@code true} when currently configured for the translucent auto-resume scrim.
     */
    public boolean isTranslucentScrim() {
        return translucentScrim;
    }

    /**
     * Notifies that the stream connection has started establishing media.
     * Triggers immediate reveal if the first frame already arrived, otherwise starts
     * the {@link StreamLoadingAnimationMath#FIRST_FRAME_TIMEOUT_MS} safety timer.
     */
    public void onConnectionStarted() {
        handleAction(stateMachine.onConnectionStarted());
    }

    /**
     * Notifies that the first decoded video frame has been rendered to the surface.
     */
    public void onFirstFrameRendered() {
        handleAction(stateMachine.onFirstFrameRendered());
    }

    /**
     * Triggers the 280ms bloom-and-fade reveal transition (idempotent).
     */
    public void dismissWithFirstFrameReveal() {
        handleAction(stateMachine.requestReveal());
    }

    /**
     * Immediately stops all animations and hides the overlay (idempotent).
     */
    public void dismissImmediately() {
        handleAction(stateMachine.dismissImmediately());
    }

    /**
     * Returns {@code true} while actively loading (before reveal starts or dismissal completes).
     */
    public boolean isLoadingActive() {
        return stateMachine.isLoadingActive() && getVisibility() == View.VISIBLE;
    }

    private void handleAction(StreamLoadingAnimationMath.RevealStateMachine.Action action) {
        switch (action) {
            case SCHEDULE_TIMEOUT:
                cancelTimeout();
                mainHandler.postDelayed(timeoutRunnable, StreamLoadingAnimationMath.FIRST_FRAME_TIMEOUT_MS);
                break;
            case START_REVEAL:
                cancelTimeout();
                revealStartTimeMs = SystemClock.uptimeMillis();
                // Allow fast users to interact with the emerging stream during the 280ms fade.
                setClickable(false);
                setFocusable(false);
                setFocusableInTouchMode(false);
                if (StreamLoadingAnimationMath.shouldCompleteRevealImmediately(areAnimatorsEnabled())) {
                    handleAction(stateMachine.onRevealAnimationComplete());
                    break;
                }
                cancelRevealFallback();
                mainHandler.postDelayed(revealFallbackRunnable,
                        StreamLoadingAnimationMath.REVEAL_DURATION_MS + 100L);
                if (clockAnimator == null || !clockAnimator.isRunning()) {
                    startClock();
                }
                invalidate();
                break;
            case HIDE_IMMEDIATELY:
                boolean revealed = revealStartTimeMs > 0L;
                cancelTimeout();
                cancelRevealFallback();
                stopClock();
                setClickable(false);
                setFocusable(false);
                setFocusableInTouchMode(false);
                setVisibility(View.GONE);
                revealStartTimeMs = 0L;
                Listener l = this.listener;
                if (l != null) {
                    l.onOverlayDismissed(revealed);
                }
                break;
            case NONE:
            default:
                break;
        }
    }

    private void startClock() {
        if (clockAnimator != null) {
            clockAnimator.cancel();
        }
        clockAnimator = ValueAnimator.ofFloat(0f, 1f);
        clockAnimator.setDuration(1000L);
        clockAnimator.setRepeatCount(ValueAnimator.INFINITE);
        clockAnimator.setInterpolator(new LinearInterpolator());
        clockAnimator.addUpdateListener(animator -> onAnimationTick());
        clockAnimator.start();
    }

    private void stopClock() {
        if (clockAnimator != null) {
            clockAnimator.removeAllUpdateListeners();
            clockAnimator.cancel();
            clockAnimator = null;
        }
    }

    private void cancelTimeout() {
        mainHandler.removeCallbacks(timeoutRunnable);
    }

    private void cancelRevealFallback() {
        mainHandler.removeCallbacks(revealFallbackRunnable);
    }

    private boolean areAnimatorsEnabled() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            return ValueAnimator.areAnimatorsEnabled();
        }
        return Settings.Global.getFloat(
                getContext().getContentResolver(),
                Settings.Global.ANIMATOR_DURATION_SCALE, 1f) > 0f;
    }

    private void onAnimationTick() {
        if (!stateMachine.isVisible()) {
            stopClock();
            return;
        }
        long now = SystemClock.uptimeMillis();
        long elapsed = Math.max(0L, now - startTimeMs);
        float revealProgress = 0f;
        if (stateMachine.getState() == StreamLoadingAnimationMath.RevealStateMachine.State.REVEALING) {
            long revealElapsed = Math.max(0L, now - revealStartTimeMs);
            revealProgress = Math.min(1f,
                    (float) revealElapsed / (float) StreamLoadingAnimationMath.REVEAL_DURATION_MS);
            StreamLoadingAnimationMath.sampleFrame(elapsed, revealProgress, frameState);
            invalidate();
            if (revealElapsed >= StreamLoadingAnimationMath.REVEAL_DURATION_MS) {
                handleAction(stateMachine.onRevealAnimationComplete());
            }
            return;
        }
        StreamLoadingAnimationMath.sampleFrame(elapsed, 0f, frameState);
        invalidate();
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        if (w <= 0 || h <= 0) {
            return;
        }
        rebuildVeilShader(w, h);
        stageFitScale = StreamLoadingAnimationMath.computeStageFitScale(w, h, density);
    }

    private void rebuildVeilShader(int w, int h) {
        if (w <= 0 || h <= 0) {
            return;
        }
        float cx = w * 0.5f;
        float cy = h * 0.5f;
        float maxRadius = (float) Math.hypot(cx, cy);
        int centerColor = StreamLoadingAnimationMath.veilCenterColor(translucentScrim);
        int edgeColor = StreamLoadingAnimationMath.veilEdgeColor(translucentScrim);
        veilPaint.setShader(new RadialGradient(
                cx, cy, Math.max(1f, maxRadius),
                new int[]{centerColor, edgeColor, edgeColor},
                new float[]{0f, StreamLoadingAnimationMath.VEIL_EDGE_STOP, 1f},
                Shader.TileMode.CLAMP));
    }

    @Override
    protected void onDraw(Canvas canvas) {
        int w = getWidth();
        int h = getHeight();
        if (w <= 0 || h <= 0 || !stateMachine.isVisible()) {
            return;
        }

        // Fullscreen opaque radial veil (#0D1613 center -> #070A09 at 72% radius)
        int veilAlpha = Math.round(255f * frameState.veilAlpha);
        if (veilAlpha > 0) {
            veilPaint.setAlpha(veilAlpha);
            canvas.drawRect(0f, 0f, w, h, veilPaint);
        }

        float cx = w * 0.5f;
        float cy = h * 0.5f;
        float combinedStageScale = stageFitScale * frameState.stageScale;
        int stageAlpha255 = Math.round(255f * frameState.stageAlpha);
        if (stageAlpha255 <= 0) {
            return;
        }

        canvas.save();
        canvas.translate(cx, cy);
        canvas.scale(combinedStageScale, combinedStageScale);

        int layerSaveCount = -1;
        if (stageAlpha255 < 255) {
            // Only allocate an offscreen layer during the 280ms reveal fade-out for exact group opacity.
            layerSaveCount = canvas.saveLayerAlpha(
                    -stageLayerHalfExtentPx, -stageLayerHalfExtentPx,
                    stageLayerHalfExtentPx, stageLayerHalfExtentPx,
                    stageAlpha255);
        }

        drawOpticalStage(canvas);

        if (layerSaveCount >= 0) {
            canvas.restoreToCount(layerSaveCount);
        }
        canvas.restore();
    }

    private void drawOpticalStage(Canvas canvas) {
        // 1. Center breathing glow (112dp)
        glowPaint.setAlpha(Math.round(255f * frameState.glowAlpha));
        canvas.save();
        canvas.scale(frameState.glowScale, frameState.glowScale);
        canvas.drawCircle(0f, 0f, glowRadiusPx, glowPaint);
        canvas.restore();

        // 2. Dual staggered optical ripple rings (base 66dp, stroke 1.5dp)
        drawRippleRing(canvas, frameState.ripple0Scale, frameState.ripple0Alpha);
        drawRippleRing(canvas, frameState.ripple1Scale, frameState.ripple1Alpha);

        // 3. Outer sweeping dual light arcs (r = 52dp, clockwise 3200ms/rev)
        canvas.drawCircle(0f, 0f, outerArcRadiusPx, outerTrackPaint);
        canvas.save();
        canvas.rotate(frameState.outerAngleDeg);
        canvas.drawArc(outerArcRect, 0f, StreamLoadingAnimationMath.OUTER_PRIMARY_ARC_SWEEP_DEG,
                false, outerPrimaryArcPaint);
        canvas.rotate(180f);
        canvas.drawArc(outerArcRect, 0f, StreamLoadingAnimationMath.OUTER_SECONDARY_ARC_SWEEP_DEG,
                false, outerSecondaryArcPaint);
        canvas.restore();

        // 4. Inner counter-rotating micro arc (r = 38dp, CCW 2200ms/rev)
        canvas.save();
        canvas.rotate(frameState.innerAngleDeg);
        canvas.drawArc(innerArcRect, 0f, StreamLoadingAnimationMath.INNER_ARC_SWEEP_DEG,
                false, innerArcPaint);
        canvas.restore();

        // 5. Center lantern core (48dp glass disc + halo + warm gold wick + vector lantern)
        canvas.save();
        canvas.scale(frameState.coreScale, frameState.coreScale);
        canvas.drawCircle(0f, 0f, coreHaloRadiusPx, coreHaloPaint);
        canvas.drawCircle(0f, 0f, coreDiscRadiusPx, coreGlassPaint);
        canvas.drawCircle(0f, 0f, coreDiscRadiusPx, coreBorderPaint);

        // Warm gold wick pulsing behind the hollow lantern window
        wickPaint.setAlpha(Math.round(255f * frameState.wickAlpha));
        canvas.save();
        canvas.scale(frameState.wickScale, frameState.wickScale);
        canvas.drawCircle(0f, 0f, wickRadiusPx, wickPaint);
        canvas.restore();

        // Minimalist SideLantern glyph (#EBFAE9, EVEN_ODD)
        canvas.drawPath(lanternPath, lanternPaint);
        canvas.restore();
    }

    private void drawRippleRing(Canvas canvas, float scale, float alpha) {
        if (alpha <= 0.002f) {
            return;
        }
        int baseAlpha = (StreamLoadingAnimationMath.COLOR_RIPPLE >>> 24) & 0xFF;
        ripplePaint.setAlpha(Math.round(baseAlpha * alpha));
        canvas.drawCircle(0f, 0f, rippleBaseRadiusPx * scale, ripplePaint);
    }

    @Override
    protected void onDetachedFromWindow() {
        cancelTimeout();
        cancelRevealFallback();
        stopClock();
        super.onDetachedFromWindow();
    }

    private float dp(float value) {
        return value * density;
    }
}
