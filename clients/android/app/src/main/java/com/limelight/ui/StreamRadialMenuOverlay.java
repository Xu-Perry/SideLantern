package com.limelight.ui;

import android.animation.ValueAnimator;
import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.animation.AccelerateInterpolator;
import android.view.animation.DecelerateInterpolator;
import android.view.animation.Interpolator;
import android.view.animation.PathInterpolator;
import android.widget.FrameLayout;
import android.widget.TextView;

import com.limelight.R;
import com.limelight.nvstream.mic.MicProtocol.MicUiState;
import com.limelight.nvstream.mic.MicStateMachine.StatusSnapshot;
import com.limelight.ui.RadialControlHubMath.Point2F;
import com.limelight.ui.RadialControlHubMath.Rect2F;

import java.util.ArrayList;
import java.util.List;

/**
 * Dual-Ring Form A translucent dark-glass 360-degree radial control wheel overlay for
 * Android phones & tablets (1:1 parity with iOS SLStreamRadialMenuView).
 */
public class StreamRadialMenuOverlay extends FrameLayout {

    public enum Action {
        TOGGLE_KEYBOARD,
        DISCONNECT,

        GAMEPAD_TOGGLE,
        GAMEPAD_PRESETS,
        GAMEPAD_LAYOUT,

        DISPLAY_QUALITY,
        DISPLAY_STATS_TOGGLE,
        DISPLAY_ROTATE_SCREEN,
        DISPLAY_AUTO_ROTATE,

        CONTROLS_SHORTCUTS,
        CONTROLS_TOUCH,
        CONTROLS_SHOW_DESKTOP,
        CONTROLS_CLIPBOARD,

        MIC_TOGGLE,
        MIC_SETTINGS
    }

    public interface Callbacks {
        void onSelectAction(Action action);
        void onDismiss();
        void onDismissAnimationCompleted();
    }

    private enum IconKind {
        CLOSE_X,
        KEYBOARD,
        GAMEPAD,
        DISPLAY,
        POWER,
        COMMAND,
        MIC,
        MIC_SLASH,
        ALERT,
        EYE,
        EYE_SLASH,
        GRID,
        EDIT,
        SLIDERS,
        STATS,
        ROTATE,
        AUTO_ROTATE,
        TOUCH,
        DESKTOP,
        CLIPBOARD
    }

    private static final int COLOR_EMERALD = 0xFF34D399;
    private static final int COLOR_AMBER = 0xFFF59E0B;
    private static final int COLOR_CORAL = 0xFFF87171;
    private static final int COLOR_DISC_FILL = 0xDB0E1412;         // dark frosted glass
    private static final int COLOR_DISC_BORDER = 0x2EFFFFFF;       // white 18%
    private static final int COLOR_INNER_RING = 0x1AFFFFFF;        // white 10%
    private static final int COLOR_CENTER_FILL = 0xDC141C19;
    private static final int COLOR_CENTER_HOVER_FILL = 0xEB202A26;
    private static final int COLOR_SAT_FILL = 0xE00E1513;
    private static final int COLOR_SAT_ACTIVE_FILL = 0xEB12241E;

    private static final float SLIDE_ENGAGE_DISTANCE_DP = 12f;
    private static final float TAP_DRAG_THRESHOLD_DP = 10f;
    private static final Interpolator SMOOTH_OUT_INTERPOLATOR = new PathInterpolator(0.22f, 1f, 0.36f, 1f);
    private static final Interpolator SMOOTH_IN_INTERPOLATOR = new PathInterpolator(0.4f, 0f, 1f, 1f);

    private final float density;
    private final float slideEngageDistPx;
    private final float tapDragThresholdPx;
    private final float deadzoneRadiusPx;
    private final float defaultMarginPx;

    private final View scrimView;
    private final FrameLayout wheelContainer;
    private final WheelDiscView wheelDiscView;
    private final FrameLayout outerArcHost;
    private final FrameLayout centerHub;
    private final RadialIconView centerCloseIcon;
    private final List<SlotItemView> slotViews = new ArrayList<>(RadialControlHubMath.SLOT_COUNT);

    private final List<OuterSatelliteView> outerSatelliteViews = new ArrayList<>();
    private List<OuterSpec> outerSpecs = new ArrayList<>();
    private final float[] outerAngles = new float[RadialControlHubMath.MAX_OUTER_SATELLITES];
    private int outerCount = 0;
    private int outerGeneration = 0;

    private Callbacks callbacks;

    private boolean presented = false;
    private boolean pendingDismissCompletion = false;
    private boolean slideMode = false;
    private boolean slideEngaged = false;
    private float slideStartX;
    private float slideStartY;
    private float anchorX;
    private float anchorY;
    private float resolvedCenterX;
    private float resolvedCenterY;
    private Rect2F safeBounds = new Rect2F(0f, 0f, 400f, 800f);

    // Dynamic scaled pixel metrics
    private float outerDiameterPx;
    private float innerOrbitRadiusPx;
    private float outerOrbitRadiusPx;
    private float outerSatelliteHalfExtentPx;
    private float innerOuterBoundaryRadiusPx;
    private float outerMaxReachRadiusPx;

    // Live state reflected in slots & satellites
    private boolean keyboardActive = false;
    private boolean gamepadActive = false;
    private boolean statsOverlayActive = false;
    private boolean gravityAutoRotateActive = true;
    private StatusSnapshot micStatusSnapshot = null;

    // Hover & expansion state
    private int hoveredInnerSlot = -1;
    private int expandedInnerSlot = -1;
    private int hoveredOuterIndex = -1;
    private boolean hoveringCenter = false;
    private boolean hasArcAngle = false;
    private float currentArcAngleDeg = 0f;
    private ValueAnimator arcAnimator;

    // Persistent tap/drag mode state
    private int tapPointerId = MotionEvent.INVALID_POINTER_ID;
    private float tapDownX;
    private float tapDownY;
    private boolean tapStartedOnInteractive = false;
    private int expandedSlotAtTouchDown = -1;
    private int initialInnerSlotAtTouchDown = -1;
    private boolean touchMovedToOuter = false;

    private static final class OuterSpec {
        final Action action;
        final String title;
        final IconKind icon;
        final boolean active;
        final int accentColor;

        OuterSpec(Action action, String title, IconKind icon, boolean active, int accentColor) {
            this.action = action;
            this.title = title;
            this.icon = icon;
            this.active = active;
            this.accentColor = accentColor;
        }
    }

    public StreamRadialMenuOverlay(Context context) {
        super(context);
        this.density = context.getResources().getDisplayMetrics().density;
        this.slideEngageDistPx = dpF(SLIDE_ENGAGE_DISTANCE_DP);
        this.tapDragThresholdPx = dpF(TAP_DRAG_THRESHOLD_DP);
        this.deadzoneRadiusPx = dpF(RadialControlHubMath.DEADZONE_RADIUS_DP);
        this.defaultMarginPx = dpF(RadialControlHubMath.DEFAULT_MARGIN_DP);

        setVisibility(GONE);
        setClipChildren(false);
        setClipToPadding(false);
        setClickable(true);
        setFocusable(false);

        // 1. Subtle dark scrim
        scrimView = new View(context);
        scrimView.setBackgroundColor(0x42000000); // alpha 0.26
        scrimView.setAlpha(0f);
        addView(scrimView, new FrameLayout.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));

        // 2. Wheel container (unclipped so outer satellites fan freely outside inner disc)
        wheelContainer = new FrameLayout(context);
        wheelContainer.setClipChildren(false);
        wheelContainer.setClipToPadding(false);
        addView(wheelContainer, new FrameLayout.LayoutParams(dp(224), dp(224)));

        wheelDiscView = new WheelDiscView(context);
        wheelContainer.addView(wheelDiscView, new FrameLayout.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));

        // Outer satellite arc host
        outerArcHost = new FrameLayout(context);
        outerArcHost.setClipChildren(false);
        outerArcHost.setClipToPadding(false);
        wheelContainer.addView(outerArcHost, new FrameLayout.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));

        // Minimalist center hub (44x44dp, ONLY crisp '×' glyph, NO center text label)
        int hubSize = dp(44);
        centerHub = new FrameLayout(context);
        centerHub.setContentDescription(context.getString(R.string.sl_radial_close_accessibility));
        centerHub.setBackground(makeCircleDrawable(COLOR_CENTER_FILL, 0x33FFFFFF, dpF(0.75f)));
        centerCloseIcon = new RadialIconView(context, IconKind.CLOSE_X);
        centerCloseIcon.setTint(0xE0FFFFFF);
        int closeSize = dp(18);
        centerHub.addView(centerCloseIcon, new FrameLayout.LayoutParams(closeSize, closeSize, Gravity.CENTER));
        wheelContainer.addView(centerHub, new FrameLayout.LayoutParams(hubSize, hubSize));

        // 6 inner slots clockwise from top (-90 deg)
        String[] titles = new String[]{
                context.getString(R.string.sl_radial_slot_keyboard),
                context.getString(R.string.sl_radial_slot_gamepad),
                context.getString(R.string.sl_radial_slot_display),
                context.getString(R.string.sl_radial_slot_disconnect),
                context.getString(R.string.sl_radial_slot_controls),
                context.getString(R.string.sl_radial_slot_mic)
        };
        for (int i = 0; i < RadialControlHubMath.SLOT_COUNT; i++) {
            SlotItemView item = new SlotItemView(context, i, titles[i]);
            slotViews.add(item);
            wheelContainer.addView(item);
        }

        rebuildWheelGeometry(new Rect2F(0f, 0f, dpF(400), dpF(800)));
        refreshAllAppearances(false);
    }

    public void setCallbacks(Callbacks callbacks) {
        this.callbacks = callbacks;
    }

    public boolean isPresented() {
        return presented;
    }

    public void setKeyboardActive(boolean active) {
        if (this.keyboardActive == active) return;
        this.keyboardActive = active;
        refreshAllAppearances(false);
    }

    public void setGamepadActive(boolean active) {
        if (this.gamepadActive == active) return;
        this.gamepadActive = active;
        refreshOuterSpecsIfExpanded();
        refreshAllAppearances(false);
    }

    public void setStatsOverlayActive(boolean active) {
        if (this.statsOverlayActive == active) return;
        this.statsOverlayActive = active;
        refreshOuterSpecsIfExpanded();
        refreshAllAppearances(false);
    }

    public void setGravityAutoRotateActive(boolean active) {
        if (this.gravityAutoRotateActive == active) return;
        this.gravityAutoRotateActive = active;
        refreshOuterSpecsIfExpanded();
        refreshAllAppearances(false);
    }

    public void updateMicStatusSnapshot(StatusSnapshot snapshot) {
        this.micStatusSnapshot = snapshot;
        refreshOuterSpecsIfExpanded();
        refreshAllAppearances(false);
    }

    // ---- Presentation & Layout ----

    public void presentFromAnchor(float anchorX,
                                  float anchorY,
                                  float initialTouchX,
                                  float initialTouchY,
                                  Rect2F safeBounds,
                                  boolean slideMode) {
        collapseOuterArc(false);

        this.anchorX = anchorX;
        this.anchorY = anchorY;
        this.safeBounds = safeBounds != null ? safeBounds : new Rect2F(0f, 0f, getWidth(), getHeight());
        this.slideMode = slideMode;
        this.slideEngaged = false;
        this.slideStartX = Float.isFinite(initialTouchX) ? initialTouchX : anchorX;
        this.slideStartY = Float.isFinite(initialTouchY) ? initialTouchY : anchorY;
        this.presented = true;
        this.pendingDismissCompletion = false;
        this.hoveredInnerSlot = -1;
        this.expandedInnerSlot = -1;
        this.hoveredOuterIndex = -1;
        this.hoveringCenter = false;
        this.hasArcAngle = false;
        this.currentArcAngleDeg = 0f;
        this.tapPointerId = MotionEvent.INVALID_POINTER_ID;
        this.tapStartedOnInteractive = false;
        this.expandedSlotAtTouchDown = -1;
        this.initialInnerSlotAtTouchDown = -1;
        this.touchMovedToOuter = false;

        rebuildWheelGeometry(this.safeBounds);
        Point2F clamped = RadialControlHubMath.clampCenterForDualRing(
                new Point2F(anchorX, anchorY),
                this.safeBounds,
                outerDiameterPx * 0.5f,
                dualRingOuterReachPx(),
                defaultMarginPx);
        this.resolvedCenterX = clamped.x;
        this.resolvedCenterY = clamped.y;

        setVisibility(VISIBLE);
        bringToFront();
        refreshAllAppearances(false);

        wheelContainer.animate().cancel();
        scrimView.animate().cancel();

        float halfD = outerDiameterPx * 0.5f;
        wheelContainer.setX(anchorX - halfD);
        wheelContainer.setY(anchorY - halfD);
        wheelContainer.setScaleX(0.32f);
        wheelContainer.setScaleY(0.32f);
        wheelContainer.setAlpha(0f);
        scrimView.setAlpha(0f);

        wheelContainer.animate()
                .x(resolvedCenterX - halfD)
                .y(resolvedCenterY - halfD)
                .scaleX(1f)
                .scaleY(1f)
                .alpha(1f)
                .setDuration(210L)
                .setInterpolator(SMOOTH_OUT_INTERPOLATOR)
                .withLayer()
                .start();

        scrimView.animate()
                .alpha(1f)
                .setDuration(200L)
                .setInterpolator(new DecelerateInterpolator())
                .start();
    }

    public void updateLayoutInSafeBounds(Rect2F newSafeBounds, float newAnchorX, float newAnchorY) {
        if (!presented || newSafeBounds == null || newSafeBounds.isEmpty()) {
            return;
        }
        this.safeBounds = newSafeBounds;
        this.anchorX = newAnchorX;
        this.anchorY = newAnchorY;
        rebuildWheelGeometry(newSafeBounds);
        Point2F clamped = RadialControlHubMath.clampCenterForDualRing(
                new Point2F(newAnchorX, newAnchorY),
                newSafeBounds,
                outerDiameterPx * 0.5f,
                dualRingOuterReachPx(),
                defaultMarginPx);
        this.resolvedCenterX = clamped.x;
        this.resolvedCenterY = clamped.y;
        float halfD = outerDiameterPx * 0.5f;
        wheelContainer.setX(resolvedCenterX - halfD);
        wheelContainer.setY(resolvedCenterY - halfD);
        repositionExpandedOuterSatellites(false);
    }

    public void dismissAnimated(boolean animated) {
        boolean wasPresented = this.presented;
        if (!wasPresented && getVisibility() == GONE) {
            return;
        }
        this.presented = false;
        this.slideMode = false;
        this.slideEngaged = false;
        this.tapPointerId = MotionEvent.INVALID_POINTER_ID;
        this.tapStartedOnInteractive = false;
        this.hoveredInnerSlot = -1;
        this.hoveredOuterIndex = -1;
        this.hoveringCenter = false;

        if (arcAnimator != null) {
            arcAnimator.cancel();
            arcAnimator = null;
        }
        collapseOuterArc(animated);

        if (!animated) {
            boolean shouldNotifyComplete = wasPresented || pendingDismissCompletion;
            pendingDismissCompletion = false;
            wheelContainer.animate().cancel();
            scrimView.animate().cancel();
            wheelContainer.setScaleX(1f);
            wheelContainer.setScaleY(1f);
            wheelContainer.setAlpha(0f);
            scrimView.setAlpha(0f);
            setVisibility(GONE);
            if (wasPresented && callbacks != null) {
                callbacks.onDismiss();
            }
            if (shouldNotifyComplete && callbacks != null) {
                callbacks.onDismissAnimationCompleted();
            }
            return;
        }

        if (wasPresented) {
            pendingDismissCompletion = true;
        }

        float halfD = outerDiameterPx * 0.5f;
        wheelContainer.animate().cancel();
        scrimView.animate().cancel();
        wheelContainer.animate()
                .x(anchorX - halfD)
                .y(anchorY - halfD)
                .scaleX(0.38f)
                .scaleY(0.38f)
                .alpha(0f)
                .setDuration(160L)
                .setInterpolator(new AccelerateInterpolator())
                .withEndAction(() -> {
                    if (!presented) {
                        setVisibility(GONE);
                        wheelContainer.setScaleX(1f);
                        wheelContainer.setScaleY(1f);
                        if (pendingDismissCompletion) {
                            pendingDismissCompletion = false;
                            if (callbacks != null) {
                                callbacks.onDismissAnimationCompleted();
                            }
                        }
                    }
                })
                .start();
        scrimView.animate()
                .alpha(0f)
                .setDuration(150L)
                .start();

        if (wasPresented && callbacks != null) {
            callbacks.onDismiss();
        }
    }

    public void dismissImmediately() {
        dismissAnimated(false);
    }

    // ---- Dual-Ring Geometry ----

    private void rebuildWheelGeometry(Rect2F bounds) {
        float scale = RadialControlHubMath.computeResponsiveScale(bounds.width(), bounds.height(), density);
        float defaultDiameterPx = dpF(RadialControlHubMath.DEFAULT_OUTER_DIAMETER_DP);
        float minDiameterPx = dpF(RadialControlHubMath.MIN_OUTER_DIAMETER_DP);

        outerDiameterPx = Math.min(defaultDiameterPx,
                Math.max(minDiameterPx, Math.round(defaultDiameterPx * scale)));
        float innerRadiusPx = outerDiameterPx * 0.5f;
        innerOrbitRadiusPx = Math.round(dpF(78f) * (outerDiameterPx / defaultDiameterPx));
        outerSatelliteHalfExtentPx = Math.round(dpF(RadialControlHubMath.OUTER_SATELLITE_HALF_EXTENT_DP) * scale);
        outerOrbitRadiusPx = Math.max(innerRadiusPx + dpF(26f),
                Math.round(dpF(RadialControlHubMath.OUTER_ORBIT_RADIUS_DP) * scale));
        innerOuterBoundaryRadiusPx = innerRadiusPx;
        outerMaxReachRadiusPx = Math.max(outerOrbitRadiusPx + dpF(56f),
                Math.round(dpF(RadialControlHubMath.MAX_REACH_RADIUS_DP) * scale));

        int dInt = Math.round(outerDiameterPx);
        FrameLayout.LayoutParams wheelLp = (FrameLayout.LayoutParams) wheelContainer.getLayoutParams();
        if (wheelLp.width != dInt || wheelLp.height != dInt) {
            wheelLp.width = dInt;
            wheelLp.height = dInt;
            wheelContainer.setLayoutParams(wheelLp);
        }

        float mid = innerRadiusPx;
        int hubSize = dp(44);
        centerHub.setX(mid - hubSize * 0.5f);
        centerHub.setY(mid - hubSize * 0.5f);

        for (int i = 0; i < slotViews.size(); i++) {
            SlotItemView item = slotViews.get(i);
            float angle = RadialControlHubMath.innerSlotAngleRad(i);
            float cx = mid + innerOrbitRadiusPx * (float) Math.cos(angle);
            float cy = mid + innerOrbitRadiusPx * (float) Math.sin(angle);
            item.setX(cx - item.itemWidthPx * 0.5f);
            item.setY(cy - item.itemHeightPx * 0.5f);
        }
        wheelDiscView.invalidate();
    }

    private float dualRingOuterReachPx() {
        return outerOrbitRadiusPx + outerSatelliteHalfExtentPx;
    }

    // ---- Outer Satellite Specs & Lifecycle ----

    private static Action primaryActionForInnerSlot(int slot) {
        switch (slot) {
            case RadialControlHubMath.SLOT_KEYBOARD:   return Action.TOGGLE_KEYBOARD;
            case RadialControlHubMath.SLOT_GAMEPAD:    return Action.GAMEPAD_TOGGLE;
            case RadialControlHubMath.SLOT_DISPLAY:    return Action.DISPLAY_QUALITY;
            case RadialControlHubMath.SLOT_DISCONNECT: return Action.DISCONNECT;
            case RadialControlHubMath.SLOT_CONTROLS:   return Action.CONTROLS_SHORTCUTS;
            case RadialControlHubMath.SLOT_MIC:        return Action.MIC_TOGGLE;
            default:                                   return Action.TOGGLE_KEYBOARD;
        }
    }

    private List<OuterSpec> buildOuterSpecsForSlot(int slot) {
        List<OuterSpec> specs = new ArrayList<>();
        Context ctx = getContext();
        switch (slot) {
            case RadialControlHubMath.SLOT_GAMEPAD:
                specs.add(new OuterSpec(
                        Action.GAMEPAD_TOGGLE,
                        ctx.getString(R.string.sl_radial_outer_gamepad_toggle),
                        gamepadActive ? IconKind.EYE : IconKind.EYE_SLASH,
                        gamepadActive,
                        COLOR_EMERALD));
                specs.add(new OuterSpec(
                        Action.GAMEPAD_PRESETS,
                        ctx.getString(R.string.sl_radial_outer_gamepad_presets),
                        IconKind.GRID,
                        false,
                        COLOR_EMERALD));
                specs.add(new OuterSpec(
                        Action.GAMEPAD_LAYOUT,
                        ctx.getString(R.string.sl_radial_outer_gamepad_layout),
                        IconKind.EDIT,
                        false,
                        COLOR_EMERALD));
                break;

            case RadialControlHubMath.SLOT_DISPLAY:
                specs.add(new OuterSpec(
                        Action.DISPLAY_QUALITY,
                        ctx.getString(R.string.sl_radial_outer_display_quality),
                        IconKind.SLIDERS,
                        false,
                        COLOR_EMERALD));
                specs.add(new OuterSpec(
                        Action.DISPLAY_STATS_TOGGLE,
                        ctx.getString(R.string.sl_radial_outer_display_stats),
                        IconKind.STATS,
                        statsOverlayActive,
                        COLOR_EMERALD));
                specs.add(new OuterSpec(
                        Action.DISPLAY_ROTATE_SCREEN,
                        ctx.getString(R.string.sl_radial_outer_display_rotate),
                        IconKind.ROTATE,
                        false,
                        COLOR_EMERALD));
                specs.add(new OuterSpec(
                        Action.DISPLAY_AUTO_ROTATE,
                        ctx.getString(R.string.sl_radial_outer_display_autorotate),
                        IconKind.AUTO_ROTATE,
                        gravityAutoRotateActive,
                        COLOR_EMERALD));
                break;

            case RadialControlHubMath.SLOT_CONTROLS:
                specs.add(new OuterSpec(
                        Action.CONTROLS_SHORTCUTS,
                        ctx.getString(R.string.sl_radial_outer_controls_shortcuts),
                        IconKind.COMMAND,
                        false,
                        COLOR_EMERALD));
                specs.add(new OuterSpec(
                        Action.CONTROLS_TOUCH,
                        ctx.getString(R.string.sl_radial_outer_controls_touch),
                        IconKind.TOUCH,
                        false,
                        COLOR_EMERALD));
                specs.add(new OuterSpec(
                        Action.CONTROLS_SHOW_DESKTOP,
                        ctx.getString(R.string.sl_radial_outer_controls_desktop),
                        IconKind.DESKTOP,
                        false,
                        COLOR_EMERALD));
                specs.add(new OuterSpec(
                        Action.CONTROLS_CLIPBOARD,
                        ctx.getString(R.string.sl_radial_outer_controls_clipboard),
                        IconKind.CLIPBOARD,
                        false,
                        COLOR_EMERALD));
                break;

            case RadialControlHubMath.SLOT_MIC: {
                StatusSnapshot snap = micStatusSnapshot;
                boolean isCapturing = snap != null && (snap.capturing
                        || snap.uiState == MicUiState.DEMANDED_ACTIVE
                        || snap.uiState == MicUiState.MANUAL_ACTIVE);
                boolean isMuted = snap != null && (snap.muted || snap.uiState == MicUiState.MUTED);
                boolean isError = snap != null && (snap.uiState == MicUiState.ERROR
                        || snap.uiState == MicUiState.DRIVER_UNAVAILABLE
                        || snap.uiState == MicUiState.PERMISSION_REQUIRED);
                String micTitle = isCapturing
                        ? ctx.getString(R.string.sl_radial_outer_mic_mute)
                        : ctx.getString(R.string.sl_radial_outer_mic_unmute);
                IconKind micIcon = isCapturing ? IconKind.MIC_SLASH : IconKind.MIC;
                int micAccent = isError ? COLOR_CORAL : (isMuted ? COLOR_AMBER : COLOR_EMERALD);
                specs.add(new OuterSpec(
                        Action.MIC_TOGGLE,
                        micTitle,
                        micIcon,
                        isCapturing || isMuted,
                        micAccent));
                specs.add(new OuterSpec(
                        Action.MIC_SETTINGS,
                        ctx.getString(R.string.sl_radial_outer_mic_settings),
                        IconKind.SLIDERS,
                        false,
                        COLOR_EMERALD));
                break;
            }

            default:
                break;
        }
        return specs;
    }

    private static float outerSpacingRadForCount(int count) {
        if (count >= 4) {
            return (float) (28.5 * Math.PI / 180.0);
        }
        if (count == 3) {
            return (float) (30.0 * Math.PI / 180.0);
        }
        return (float) (32.0 * Math.PI / 180.0);
    }

    private void collapseOuterArc(boolean animated) {
        outerGeneration++;
        final List<OuterSatelliteView> oldViews = new ArrayList<>(outerSatelliteViews);
        final float[] oldAngles = outerAngles.clone();
        final int oldCount = outerCount;
        expandedInnerSlot = -1;
        hoveredOuterIndex = -1;
        outerSatelliteViews.clear();
        outerSpecs = new ArrayList<>();
        outerCount = 0;

        if (oldViews.isEmpty()) {
            return;
        }

        if (!animated) {
            for (OuterSatelliteView v : oldViews) {
                v.entering = false;
                v.animate().cancel();
                outerArcHost.removeView(v);
            }
            return;
        }

        // Retract gently back toward the outer rim (16% radial travel) instead of dragging across inner slots.
        float retractDist = outerOrbitRadiusPx * 0.16f;
        for (int i = 0; i < oldViews.size(); i++) {
            final OuterSatelliteView v = oldViews.get(i);
            v.entering = false;
            v.animate().cancel();
            float angle = (i < oldCount) ? oldAngles[i] : 0f;
            float dx = -retractDist * (float) Math.cos(angle);
            float dy = -retractDist * (float) Math.sin(angle);
            v.animate()
                    .translationX(dx)
                    .translationY(dy)
                    .scaleX(0.72f)
                    .scaleY(0.72f)
                    .alpha(0f)
                    .setDuration(105L)
                    .setInterpolator(SMOOTH_IN_INTERPOLATOR)
                    .withLayer()
                    .withEndAction(() -> outerArcHost.removeView(v))
                    .start();
        }
    }

    private void expandOuterArcForSlot(int slot, boolean animated) {
        if (!RadialControlHubMath.innerSlotHasOuterArc(slot)) {
            collapseOuterArc(animated);
            return;
        }
        if (expandedInnerSlot == slot && !outerSatelliteViews.isEmpty()) {
            repositionExpandedOuterSatellites(animated);
            return;
        }

        collapseOuterArc(animated);

        List<OuterSpec> specs = buildOuterSpecsForSlot(slot);
        if (specs.isEmpty()) {
            return;
        }

        expandedInnerSlot = slot;
        hoveredOuterIndex = -1;
        outerSpecs = specs;
        outerGeneration++;
        final int generation = outerGeneration;

        float parentAngle = RadialControlHubMath.innerSlotAngleRad(slot);
        float spacingRad = outerSpacingRadForCount(specs.size());
        outerCount = RadialControlHubMath.outerSlotAngles(
                parentAngle,
                specs.size(),
                spacingRad,
                new Point2F(resolvedCenterX, resolvedCenterY),
                outerOrbitRadiusPx,
                outerSatelliteHalfExtentPx,
                safeBounds,
                defaultMarginPx,
                outerAngles);

        float mid = outerDiameterPx * 0.5f;
        // Bloom subtly outward from just behind the wheel rim (20% radial travel) so satellites
        // emerge crisply along the outer arc without visibly flying across the inner slot icons.
        float bloomOffset = outerOrbitRadiusPx * 0.20f;

        for (int i = 0; i < outerCount; i++) {
            OuterSpec spec = specs.get(i);
            final OuterSatelliteView sat = new OuterSatelliteView(getContext(), spec);
            float cosA = (float) Math.cos(outerAngles[i]);
            float sinA = (float) Math.sin(outerAngles[i]);
            float targetCx = mid + outerOrbitRadiusPx * cosA;
            float targetCy = mid + outerOrbitRadiusPx * sinA;
            int targetLeft = Math.round(targetCx - sat.itemWidthPx * 0.5f);
            int targetTop = Math.round(targetCy - sat.itemHeightPx * 0.5f);

            FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(sat.itemWidthPx, sat.itemHeightPx);
            lp.leftMargin = targetLeft;
            lp.topMargin = targetTop;
            outerArcHost.addView(sat, lp);
            outerSatelliteViews.add(sat);

            // Apply initial colors/borders BEFORE configuring entry alpha/scale so nothing clobbers the fade-in.
            applyOuterSatelliteStyle(sat, spec, false);

            if (animated) {
                sat.entering = true;
                sat.setTranslationX(-bloomOffset * cosA);
                sat.setTranslationY(-bloomOffset * sinA);
                sat.setScaleX(0.70f);
                sat.setScaleY(0.70f);
                sat.setAlpha(0f);
                sat.animate()
                        .translationX(0f)
                        .translationY(0f)
                        .scaleX(1f)
                        .scaleY(1f)
                        .alpha(1f)
                        .setStartDelay(12L * i)
                        .setDuration(190L)
                        .setInterpolator(SMOOTH_OUT_INTERPOLATOR)
                        .withLayer()
                        .withStartAction(() -> {
                            if (outerGeneration != generation) {
                                sat.entering = false;
                                sat.animate().cancel();
                            }
                        })
                        .withEndAction(() -> sat.entering = false)
                        .start();
            } else {
                sat.entering = false;
                sat.setTranslationX(0f);
                sat.setTranslationY(0f);
                sat.setScaleX(1f);
                sat.setScaleY(1f);
                sat.setAlpha(1f);
            }
        }
    }

    private void repositionExpandedOuterSatellites(boolean animated) {
        if (expandedInnerSlot < 0 || outerSatelliteViews.isEmpty()) {
            return;
        }
        float parentAngle = RadialControlHubMath.innerSlotAngleRad(expandedInnerSlot);
        float spacingRad = outerSpacingRadForCount(outerSatelliteViews.size());
        outerCount = RadialControlHubMath.outerSlotAngles(
                parentAngle,
                outerSatelliteViews.size(),
                spacingRad,
                new Point2F(resolvedCenterX, resolvedCenterY),
                outerOrbitRadiusPx,
                outerSatelliteHalfExtentPx,
                safeBounds,
                defaultMarginPx,
                outerAngles);
        float mid = outerDiameterPx * 0.5f;
        for (int i = 0; i < outerCount && i < outerSatelliteViews.size(); i++) {
            OuterSatelliteView sat = outerSatelliteViews.get(i);
            int targetLeft = Math.round(mid + outerOrbitRadiusPx * (float) Math.cos(outerAngles[i]) - sat.itemWidthPx * 0.5f);
            int targetTop = Math.round(mid + outerOrbitRadiusPx * (float) Math.sin(outerAngles[i]) - sat.itemHeightPx * 0.5f);
            FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) sat.getLayoutParams();
            if (lp != null) {
                float deltaX = (lp.leftMargin + sat.getTranslationX()) - targetLeft;
                float deltaY = (lp.topMargin + sat.getTranslationY()) - targetTop;
                lp.leftMargin = targetLeft;
                lp.topMargin = targetTop;
                sat.setLayoutParams(lp);
                if (animated && (Math.abs(deltaX) > 0.5f || Math.abs(deltaY) > 0.5f)) {
                    sat.setTranslationX(deltaX);
                    sat.setTranslationY(deltaY);
                    sat.animate()
                            .translationX(0f)
                            .translationY(0f)
                            .setDuration(150L)
                            .setInterpolator(SMOOTH_OUT_INTERPOLATOR)
                            .start();
                } else if (!sat.entering) {
                    sat.setTranslationX(0f);
                    sat.setTranslationY(0f);
                }
            }
        }
    }

    private void refreshOuterSpecsIfExpanded() {
        if (expandedInnerSlot >= 0 && expandedInnerSlot < RadialControlHubMath.SLOT_COUNT
                && !outerSatelliteViews.isEmpty()) {
            outerSpecs = buildOuterSpecsForSlot(expandedInnerSlot);
            for (int i = 0; i < outerSatelliteViews.size() && i < outerSpecs.size(); i++) {
                OuterSatelliteView sat = outerSatelliteViews.get(i);
                OuterSpec spec = outerSpecs.get(i);
                sat.titleLabel.setText(spec.title);
                sat.iconView.setKind(spec.icon);
            }
        }
    }

    // ---- Styling & Active Arc ----

    private int accentColorForSlot(int slot) {
        if (slot == RadialControlHubMath.SLOT_DISCONNECT) {
            return COLOR_CORAL;
        }
        if (slot == RadialControlHubMath.SLOT_MIC && micStatusSnapshot != null) {
            MicUiState st = micStatusSnapshot.uiState;
            if (st == MicUiState.ERROR || st == MicUiState.DRIVER_UNAVAILABLE || st == MicUiState.PERMISSION_REQUIRED) {
                return COLOR_CORAL;
            }
            if (micStatusSnapshot.muted || st == MicUiState.MUTED) {
                return COLOR_AMBER;
            }
        }
        return COLOR_EMERALD;
    }

    private void applyOuterSatelliteStyle(OuterSatelliteView sat, OuterSpec spec, boolean isHovered) {
        int accent = spec.accentColor;
        sat.iconView.setKind(spec.icon);
        if (isHovered) {
            sat.iconView.setTint(Color.WHITE);
            sat.pillCircle.setBackground(makeCircleDrawable(
                    SideLanternTheme.withAlpha(accent, 0x6B), accent, dpF(1.6f)));
            sat.titleLabel.setTextColor(Color.WHITE);
        } else if (spec.active) {
            sat.iconView.setTint(accent);
            sat.pillCircle.setBackground(makeCircleDrawable(
                    COLOR_SAT_ACTIVE_FILL, SideLanternTheme.withAlpha(accent, 0xB8), dpF(1.1f)));
            sat.titleLabel.setTextColor(accent);
        } else {
            sat.iconView.setTint(0xEBFFFFFF);
            sat.pillCircle.setBackground(makeCircleDrawable(
                    COLOR_SAT_FILL, 0x3DFFFFFF, dpF(0.75f)));
            sat.titleLabel.setTextColor(0xE6FFFFFF);
        }
    }

    private void refreshOuterSatelliteAppearances(boolean animated) {
        if (outerSatelliteViews.isEmpty()) {
            return;
        }
        boolean hasOuterHover = hoveredOuterIndex >= 0 && hoveredOuterIndex < outerSatelliteViews.size();
        for (int i = 0; i < outerSatelliteViews.size() && i < outerSpecs.size(); i++) {
            OuterSatelliteView sat = outerSatelliteViews.get(i);
            OuterSpec spec = outerSpecs.get(i);
            boolean isHovered = (hoveredOuterIndex == i);

            applyOuterSatelliteStyle(sat, spec, isHovered);

            // Preserve the staggered bloom-in entry animation unless the user actively hovers an outer satellite.
            if (sat.entering && !hasOuterHover) {
                continue;
            }
            if (sat.entering && hasOuterHover) {
                sat.entering = false;
                sat.animate().cancel();
                sat.setTranslationX(0f);
                sat.setTranslationY(0f);
            }

            float targetScale = isHovered ? 1.15f : 1.0f;
            float targetAlpha = isHovered ? 1.0f : (spec.active ? (hasOuterHover ? 0.64f : 1.0f) : (hasOuterHover ? 0.60f : 1.0f));

            if (animated) {
                sat.animate().scaleX(targetScale).scaleY(targetScale).alpha(targetAlpha)
                        .setDuration(130L)
                        .setInterpolator(SMOOTH_OUT_INTERPOLATOR)
                        .start();
            } else {
                sat.setScaleX(targetScale);
                sat.setScaleY(targetScale);
                sat.setAlpha(targetAlpha);
            }
        }
    }

    private void refreshAllAppearances(boolean animated) {
        int activeArcSlot = (hoveredInnerSlot >= 0) ? hoveredInnerSlot : expandedInnerSlot;
        boolean hasFocus = (hoveredInnerSlot >= 0 || expandedInnerSlot >= 0);
        boolean hoveringOuter = (hoveredOuterIndex >= 0);

        for (int i = 0; i < slotViews.size(); i++) {
            SlotItemView item = slotViews.get(i);
            boolean isHoveredInner = (hoveredInnerSlot == i && !hoveringOuter);
            boolean isExpandedParent = (expandedInnerSlot == i);

            IconKind iconKind = IconKind.COMMAND;
            int baseTint = 0xEBFFFFFF;
            int baseFill = 0x14FFFFFF;
            int baseBorder = 0x29FFFFFF;
            int labelColor = 0xDBFFFFFF;

            switch (i) {
                case RadialControlHubMath.SLOT_KEYBOARD:
                    iconKind = IconKind.KEYBOARD;
                    if (keyboardActive) {
                        baseTint = COLOR_EMERALD;
                        baseFill = SideLanternTheme.withAlpha(COLOR_EMERALD, 0x33);
                        baseBorder = SideLanternTheme.withAlpha(COLOR_EMERALD, 0x8C);
                        labelColor = COLOR_EMERALD;
                    }
                    break;
                case RadialControlHubMath.SLOT_GAMEPAD:
                    iconKind = IconKind.GAMEPAD;
                    if (gamepadActive) {
                        baseTint = COLOR_EMERALD;
                        baseFill = SideLanternTheme.withAlpha(COLOR_EMERALD, 0x33);
                        baseBorder = SideLanternTheme.withAlpha(COLOR_EMERALD, 0x8C);
                        labelColor = COLOR_EMERALD;
                    }
                    break;
                case RadialControlHubMath.SLOT_DISPLAY:
                    iconKind = IconKind.DISPLAY;
                    break;
                case RadialControlHubMath.SLOT_DISCONNECT:
                    iconKind = IconKind.POWER;
                    baseTint = COLOR_CORAL;
                    baseFill = SideLanternTheme.withAlpha(COLOR_CORAL, 0x24);
                    baseBorder = SideLanternTheme.withAlpha(COLOR_CORAL, 0x61);
                    labelColor = SideLanternTheme.withAlpha(COLOR_CORAL, 0xF2);
                    break;
                case RadialControlHubMath.SLOT_CONTROLS:
                    iconKind = IconKind.COMMAND;
                    break;
                case RadialControlHubMath.SLOT_MIC: {
                    StatusSnapshot snap = micStatusSnapshot;
                    MicUiState st = snap != null ? snap.uiState : null;
                    if (snap != null && (st == MicUiState.ERROR
                            || st == MicUiState.DRIVER_UNAVAILABLE
                            || st == MicUiState.PERMISSION_REQUIRED)) {
                        iconKind = IconKind.ALERT;
                        baseTint = COLOR_CORAL;
                        baseFill = SideLanternTheme.withAlpha(COLOR_CORAL, 0x2E);
                        baseBorder = SideLanternTheme.withAlpha(COLOR_CORAL, 0x80);
                        labelColor = COLOR_CORAL;
                    } else if (snap != null && (snap.muted || st == MicUiState.MUTED)) {
                        iconKind = IconKind.MIC_SLASH;
                        baseTint = COLOR_AMBER;
                        baseFill = SideLanternTheme.withAlpha(COLOR_AMBER, 0x2E);
                        baseBorder = SideLanternTheme.withAlpha(COLOR_AMBER, 0x85);
                        labelColor = COLOR_AMBER;
                    } else if (snap != null && (snap.capturing
                            || st == MicUiState.DEMANDED_ACTIVE
                            || st == MicUiState.MANUAL_ACTIVE)) {
                        iconKind = IconKind.MIC;
                        baseTint = COLOR_EMERALD;
                        baseFill = SideLanternTheme.withAlpha(COLOR_EMERALD, 0x38);
                        baseBorder = SideLanternTheme.withAlpha(COLOR_EMERALD, 0x99);
                        labelColor = COLOR_EMERALD;
                    } else {
                        iconKind = IconKind.MIC;
                        baseTint = 0xADFFFFFF;
                        labelColor = 0xB3FFFFFF;
                    }
                    break;
                }
            }

            item.iconView.setKind(iconKind);
            int accent = accentColorForSlot(i);
            float targetScale;
            float targetAlpha;

            if (isHoveredInner) {
                item.iconView.setTint(i == RadialControlHubMath.SLOT_DISCONNECT ? COLOR_CORAL : Color.WHITE);
                item.iconCircle.setBackground(makeCircleDrawable(
                        SideLanternTheme.withAlpha(accent, 0x57), accent, dpF(1.5f)));
                item.titleLabel.setTextColor(Color.WHITE);
                item.outerArcDot.setBackground(SideLanternTheme.roundedRect(accent, dpF(3f)));
                targetScale = 1.15f;
                targetAlpha = 1.0f;
            } else if (isExpandedParent) {
                item.iconView.setTint(accent);
                item.iconCircle.setBackground(makeCircleDrawable(
                        SideLanternTheme.withAlpha(accent, 0x3D), accent, dpF(1.25f)));
                item.titleLabel.setTextColor(accent);
                item.outerArcDot.setBackground(SideLanternTheme.roundedRect(accent, dpF(3f)));
                targetScale = 1.06f;
                targetAlpha = hoveringOuter ? 0.88f : 1.0f;
            } else {
                item.iconView.setTint(baseTint);
                item.iconCircle.setBackground(makeCircleDrawable(baseFill, baseBorder, dpF(0.75f)));
                item.titleLabel.setTextColor(labelColor);
                item.outerArcDot.setBackground(SideLanternTheme.roundedRect(0x80FFFFFF, dpF(3f)));
                targetScale = 1.0f;
                targetAlpha = hasFocus ? 0.58f : 1.0f;
            }

            if (animated) {
                item.animate().scaleX(targetScale).scaleY(targetScale).alpha(targetAlpha)
                        .setDuration(150L).start();
            } else {
                item.setScaleX(targetScale);
                item.setScaleY(targetScale);
                item.setAlpha(targetAlpha);
            }
        }

        // Center hub highlight when hovering inside center cancel deadzone
        float centerScale = hoveringCenter ? 1.07f : 1.0f;
        centerHub.setBackground(makeCircleDrawable(
                hoveringCenter ? COLOR_CENTER_HOVER_FILL : COLOR_CENTER_FILL,
                hoveringCenter ? 0x75FFFFFF : 0x33FFFFFF,
                dpF(0.75f)));
        centerCloseIcon.setTint(hoveringCenter ? Color.WHITE : 0xE0FFFFFF);
        if (animated) {
            centerHub.animate().scaleX(centerScale).scaleY(centerScale).setDuration(140L).start();
        } else {
            centerHub.setScaleX(centerScale);
            centerHub.setScaleY(centerScale);
        }

        refreshOuterSatelliteAppearances(animated);
        updateActiveArcForSlot(activeArcSlot, animated);
    }

    private void updateActiveArcForSlot(int slot, boolean animated) {
        if (arcAnimator != null) {
            arcAnimator.cancel();
            arcAnimator = null;
        }
        if (slot < 0 || slot >= RadialControlHubMath.SLOT_COUNT) {
            wheelDiscView.setArcVisible(false);
            return;
        }

        int arcColor = (slot == RadialControlHubMath.SLOT_DISCONNECT) ? COLOR_CORAL : COLOR_EMERALD;
        float targetAngleDeg = slot * (360f / RadialControlHubMath.SLOT_COUNT);
        float startAngleDeg = currentArcAngleDeg;

        float resolvedAngleDeg = targetAngleDeg;
        if (hasArcAngle) {
            double diffRad = RadialControlHubMath.wrapAngleToPi(Math.toRadians(targetAngleDeg - currentArcAngleDeg));
            resolvedAngleDeg = currentArcAngleDeg + (float) Math.toDegrees(diffRad);
        }
        hasArcAngle = true;
        wheelDiscView.setArcColor(arcColor);
        wheelDiscView.setArcVisible(true);

        if (!animated || Math.abs(resolvedAngleDeg - startAngleDeg) < 0.5f) {
            currentArcAngleDeg = resolvedAngleDeg;
            wheelDiscView.setArcRotationDeg(resolvedAngleDeg);
            return;
        }

        final float fromDeg = startAngleDeg;
        final float toDeg = resolvedAngleDeg;
        arcAnimator = ValueAnimator.ofFloat(fromDeg, toDeg);
        arcAnimator.setDuration(150L);
        arcAnimator.setInterpolator(new DecelerateInterpolator());
        arcAnimator.addUpdateListener(animation -> {
            currentArcAngleDeg = (float) animation.getAnimatedValue();
            wheelDiscView.setArcRotationDeg(currentArcAngleDeg);
        });
        arcAnimator.start();
    }

    private void triggerActionAndDismiss(Action action) {
        Callbacks cb = this.callbacks;
        dismissAnimated(true);
        if (cb != null) {
            cb.onSelectAction(action);
        }
    }

    private void fireSelectionTick() {
        performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK,
                HapticFeedbackConstants.FLAG_IGNORE_GLOBAL_SETTING);
    }

    // ---- Unified Dual-Ring Pointer Evaluation ----

    private void evaluatePointerAt(float localX, float localY, boolean allowExpand) {
        float dx = localX - resolvedCenterX;
        float dy = localY - resolvedCenterY;
        float dist = (float) Math.hypot(dx, dy);

        int prevInner = hoveredInnerSlot;
        int prevOuter = hoveredOuterIndex;
        boolean prevCenter = hoveringCenter;

        if (dist < deadzoneRadiusPx) {
            hoveredInnerSlot = -1;
            hoveredOuterIndex = -1;
            hoveringCenter = true;
            if (slideMode && expandedInnerSlot >= 0) {
                collapseOuterArc(true);
            }
        } else if (dist <= innerOuterBoundaryRadiusPx) {
            hoveringCenter = false;
            hoveredOuterIndex = -1;
            int slot = RadialControlHubMath.slotIndexForVector(
                    dx, dy, deadzoneRadiusPx, innerOuterBoundaryRadiusPx + 1f, RadialControlHubMath.SLOT_COUNT);
            hoveredInnerSlot = slot;
            if (allowExpand && slot >= 0) {
                if (RadialControlHubMath.innerSlotHasOuterArc(slot)) {
                    expandOuterArcForSlot(slot, true);
                } else if (slideMode) {
                    collapseOuterArc(true);
                }
            }
        } else if (dist <= outerMaxReachRadiusPx) {
            hoveringCenter = false;
            int outerHit = -1;
            if (expandedInnerSlot >= 0 && outerCount > 0) {
                outerHit = RadialControlHubMath.outerSlotIndexForPoint(
                        new Point2F(localX, localY),
                        new Point2F(resolvedCenterX, resolvedCenterY),
                        outerAngles,
                        outerCount,
                        outerOrbitRadiusPx,
                        innerOuterBoundaryRadiusPx,
                        outerMaxReachRadiusPx,
                        (float) Math.toRadians(26.0));
            }
            if (outerHit >= 0) {
                hoveredInnerSlot = expandedInnerSlot;
                hoveredOuterIndex = outerHit;
            } else {
                // Swept outside currently expanded arc's angular span: switch to inner sector at this angle
                int sectorSlot = RadialControlHubMath.slotIndexForVector(
                        dx, dy, deadzoneRadiusPx, outerMaxReachRadiusPx, RadialControlHubMath.SLOT_COUNT);
                if (allowExpand && sectorSlot >= 0) {
                    if (RadialControlHubMath.innerSlotHasOuterArc(sectorSlot)) {
                        expandOuterArcForSlot(sectorSlot, true);
                        outerHit = RadialControlHubMath.outerSlotIndexForPoint(
                                new Point2F(localX, localY),
                                new Point2F(resolvedCenterX, resolvedCenterY),
                                outerAngles,
                                outerCount,
                                outerOrbitRadiusPx,
                                innerOuterBoundaryRadiusPx,
                                outerMaxReachRadiusPx,
                                (float) Math.toRadians(26.0));
                        hoveredInnerSlot = sectorSlot;
                        hoveredOuterIndex = outerHit;
                    } else {
                        if (slideMode) {
                            collapseOuterArc(true);
                        }
                        hoveredInnerSlot = sectorSlot;
                        hoveredOuterIndex = -1;
                    }
                } else {
                    hoveredInnerSlot = -1;
                    hoveredOuterIndex = -1;
                }
            }
        } else {
            hoveringCenter = false;
            hoveredInnerSlot = -1;
            hoveredOuterIndex = -1;
        }

        boolean innerChanged = (hoveredInnerSlot != prevInner);
        boolean outerChanged = (hoveredOuterIndex != prevOuter);
        boolean centerChanged = (hoveringCenter != prevCenter);

        if ((outerChanged && hoveredOuterIndex >= 0)
                || (innerChanged && hoveredInnerSlot >= 0 && hoveredOuterIndex < 0)) {
            fireSelectionTick();
        }

        if (innerChanged || outerChanged || centerChanged) {
            refreshAllAppearances(true);
        }
    }

    // ---- Long-Press & Slide Mode (Driven by StreamSettingsButton) ----

    public void updateSlidePoint(float xInParent, float yInParent) {
        if (!presented || !slideMode) {
            return;
        }
        if (!slideEngaged) {
            float moved = (float) Math.hypot(xInParent - slideStartX, yInParent - slideStartY);
            if (moved < slideEngageDistPx) {
                return;
            }
            slideEngaged = true;
        }
        evaluatePointerAt(xInParent, yInParent, true);
    }

    public void endSlideAtPoint(float xInParent, float yInParent, boolean cancelled) {
        if (!presented) {
            return;
        }
        if (!cancelled && slideEngaged) {
            updateSlidePoint(xInParent, yInParent);
        }

        Action selectedAction = null;
        if (!cancelled && slideEngaged) {
            if (hoveredOuterIndex >= 0 && hoveredOuterIndex < outerSpecs.size()) {
                selectedAction = outerSpecs.get(hoveredOuterIndex).action;
            } else if (hoveredInnerSlot >= 0 && hoveredInnerSlot < RadialControlHubMath.SLOT_COUNT) {
                selectedAction = primaryActionForInnerSlot(hoveredInnerSlot);
            }
        }

        if (selectedAction != null) {
            triggerActionAndDismiss(selectedAction);
        } else {
            dismissAnimated(true);
        }
    }

    // ---- Persistent Tap / Drag Mode Touch Handling ----

    private int directOuterSatelliteHitAt(float px, float py) {
        if (expandedInnerSlot < 0 || outerCount <= 0 || outerSatelliteViews.isEmpty()) {
            return -1;
        }
        int activeCount = Math.min(outerCount, outerSatelliteViews.size());
        Point2F point = new Point2F(px, py);
        Point2F center = new Point2F(resolvedCenterX, resolvedCenterY);
        // Hit-test the static mathematical target positions on the outer orbit, never animated
        // sat.getX()/getY() which sweep through the inner wheel during the spring-out animation.
        int closest = RadialControlHubMath.directOuterSatelliteIndexForPoint(
                point,
                center,
                outerAngles,
                activeCount,
                outerOrbitRadiusPx,
                dpF(30f));
        if (closest >= 0) {
            return closest;
        }
        return RadialControlHubMath.outerSlotIndexForPoint(
                point,
                center,
                outerAngles,
                activeCount,
                outerOrbitRadiusPx,
                innerOuterBoundaryRadiusPx,
                outerMaxReachRadiusPx,
                (float) Math.toRadians(24.0));
    }

    @SuppressLint("ClickableViewAccessibility")
    @Override
    public boolean onTouchEvent(MotionEvent event) {
        if (!presented) {
            return false;
        }
        if (slideMode) {
            // While driven by StreamSettingsButton's long-press slide, consume stray touches cleanly
            return true;
        }

        int action = event.getActionMasked();
        switch (action) {
            case MotionEvent.ACTION_DOWN: {
                if (tapPointerId != MotionEvent.INVALID_POINTER_ID) {
                    return true;
                }
                tapPointerId = event.getPointerId(0);
                float px = event.getX();
                float py = event.getY();
                tapDownX = px;
                tapDownY = py;
                expandedSlotAtTouchDown = expandedInnerSlot;
                initialInnerSlotAtTouchDown = -1;
                touchMovedToOuter = false;

                // 1. Check direct hit on an already-open outer satellite
                int directOuter = directOuterSatelliteHitAt(px, py);
                if (directOuter >= 0) {
                    tapStartedOnInteractive = true;
                    touchMovedToOuter = true;
                    hoveredInnerSlot = expandedInnerSlot;
                    hoveredOuterIndex = directOuter;
                    hoveringCenter = false;
                    fireSelectionTick();
                    refreshAllAppearances(true);
                    return true;
                }

                // 2. Check inner wheel disc
                float dist = (float) Math.hypot(px - resolvedCenterX, py - resolvedCenterY);
                if (dist <= innerOuterBoundaryRadiusPx + dpF(16f)) {
                    tapStartedOnInteractive = true;
                    if (dist < deadzoneRadiusPx) {
                        hoveredInnerSlot = -1;
                        hoveredOuterIndex = -1;
                        hoveringCenter = true;
                        refreshAllAppearances(true);
                    } else {
                        int slot = RadialControlHubMath.slotIndexForVector(
                                px - resolvedCenterX,
                                py - resolvedCenterY,
                                deadzoneRadiusPx,
                                innerOuterBoundaryRadiusPx + dpF(16f),
                                RadialControlHubMath.SLOT_COUNT);
                        initialInnerSlotAtTouchDown = slot;
                        hoveredInnerSlot = slot;
                        hoveredOuterIndex = -1;
                        hoveringCenter = false;
                        if (slot >= 0) {
                            fireSelectionTick();
                            if (RadialControlHubMath.innerSlotHasOuterArc(slot)) {
                                expandOuterArcForSlot(slot, true);
                            } else {
                                collapseOuterArc(true);
                            }
                        }
                        refreshAllAppearances(true);
                    }
                } else {
                    tapStartedOnInteractive = false;
                }
                return true;
            }

            case MotionEvent.ACTION_MOVE: {
                if (tapPointerId == MotionEvent.INVALID_POINTER_ID || !tapStartedOnInteractive) {
                    return true;
                }
                int idx = event.findPointerIndex(tapPointerId);
                if (idx < 0) {
                    return true;
                }
                float px = event.getX(idx);
                float py = event.getY(idx);
                boolean canHitOuter = touchMovedToOuter
                        || (expandedSlotAtTouchDown >= 0 && expandedSlotAtTouchDown == expandedInnerSlot)
                        || (Math.hypot(px - tapDownX, py - tapDownY) >= tapDragThresholdPx);

                if (canHitOuter) {
                    int directOuter = directOuterSatelliteHitAt(px, py);
                    if (directOuter >= 0) {
                        touchMovedToOuter = true;
                        if (hoveredOuterIndex != directOuter) {
                            hoveredInnerSlot = expandedInnerSlot;
                            hoveredOuterIndex = directOuter;
                            hoveringCenter = false;
                            fireSelectionTick();
                            refreshAllAppearances(true);
                        }
                        return true;
                    }
                    evaluatePointerAt(px, py, true);
                    if (hoveredOuterIndex >= 0) {
                        touchMovedToOuter = true;
                    }
                }
                return true;
            }

            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP: {
                if (action == MotionEvent.ACTION_POINTER_UP) {
                    int actionIdx = event.getActionIndex();
                    if (event.getPointerId(actionIdx) != tapPointerId) {
                        return true;
                    }
                }
                if (tapPointerId == MotionEvent.INVALID_POINTER_ID) {
                    return true;
                }
                int idx = event.findPointerIndex(tapPointerId);
                float px = idx >= 0 ? event.getX(idx) : tapDownX;
                float py = idx >= 0 ? event.getY(idx) : tapDownY;

                boolean startedInteractive = tapStartedOnInteractive;
                int expandedAtDown = expandedSlotAtTouchDown;
                int initialSlotAtDown = initialInnerSlotAtTouchDown;
                int hoveredOuter = hoveredOuterIndex;
                int hoveredInner = hoveredInnerSlot;
                boolean movedToOuter = touchMovedToOuter;

                tapPointerId = MotionEvent.INVALID_POINTER_ID;
                tapStartedOnInteractive = false;
                expandedSlotAtTouchDown = -1;
                initialInnerSlotAtTouchDown = -1;
                touchMovedToOuter = false;

                if (!startedInteractive) {
                    // Scrim tap dismisses cleanly
                    dismissAnimated(true);
                    return true;
                }

                // 1. Released on an outer satellite -> execute & close
                // Guard: NEVER misfire an outer satellite on a stationary first tap that just expanded this slot!
                boolean allowOuterRelease = movedToOuter
                        || (expandedAtDown >= 0 && expandedAtDown == expandedInnerSlot);
                int finalOuter = allowOuterRelease ? directOuterSatelliteHitAt(px, py) : -1;
                if (allowOuterRelease && finalOuter < 0 && hoveredOuter >= 0) {
                    float dist = (float) Math.hypot(px - resolvedCenterX, py - resolvedCenterY);
                    if (dist >= innerOuterBoundaryRadiusPx && dist <= outerMaxReachRadiusPx) {
                        finalOuter = hoveredOuter;
                    }
                }
                if (finalOuter >= 0 && finalOuter < outerSpecs.size()) {
                    triggerActionAndDismiss(outerSpecs.get(finalOuter).action);
                    return true;
                }

                // 2. Released inside center deadzone -> close wheel
                float dist = (float) Math.hypot(px - resolvedCenterX, py - resolvedCenterY);
                if (dist < deadzoneRadiusPx) {
                    dismissAnimated(true);
                    return true;
                }

                // 3. Released on an inner slot
                if (hoveredInner >= 0 && hoveredInner < RadialControlHubMath.SLOT_COUNT) {
                    if (!RadialControlHubMath.innerSlotHasOuterArc(hoveredInner)) {
                        // Pure action inner slot (Keyboard, Disconnect) -> execute & close immediately
                        triggerActionAndDismiss(primaryActionForInnerSlot(hoveredInner));
                        return true;
                    }
                    // Expandable inner slot:
                    // - 2nd tap on already-expanded inner slot executes primary action & closes
                    // - 1st tap keeps outer arc fanned out!
                    if (expandedAtDown == hoveredInner && initialSlotAtDown == hoveredInner && !movedToOuter) {
                        triggerActionAndDismiss(primaryActionForInnerSlot(hoveredInner));
                    } else {
                        hoveredInnerSlot = -1;
                        hoveredOuterIndex = -1;
                        expandOuterArcForSlot(hoveredInner, true);
                        refreshAllAppearances(true);
                    }
                    return true;
                }

                // Released outside max reach
                if (expandedInnerSlot >= 0) {
                    hoveredInnerSlot = -1;
                    hoveredOuterIndex = -1;
                    refreshAllAppearances(true);
                } else {
                    dismissAnimated(true);
                }
                return true;
            }

            case MotionEvent.ACTION_CANCEL: {
                tapPointerId = MotionEvent.INVALID_POINTER_ID;
                tapStartedOnInteractive = false;
                hoveredInnerSlot = -1;
                hoveredOuterIndex = -1;
                hoveringCenter = false;
                refreshAllAppearances(true);
                return true;
            }
        }
        return true;
    }

    @Override
    protected void onDetachedFromWindow() {
        super.onDetachedFromWindow();
        if (arcAnimator != null) {
            arcAnimator.cancel();
            arcAnimator = null;
        }
    }

    // ---- Internal Helper Views ----

    private int dp(float v) {
        return Math.round(v * density);
    }

    private float dpF(float v) {
        return v * density;
    }

    private GradientDrawable makeCircleDrawable(int fillColor, int strokeColor, float strokePx) {
        GradientDrawable d = new GradientDrawable();
        d.setShape(GradientDrawable.OVAL);
        d.setColor(fillColor);
        d.setStroke(Math.max(1, Math.round(strokePx)), strokeColor);
        return d;
    }

    /**
     * Draws the translucent dark-glass circular wheel disc, subtle inner separator ring,
     * and dynamic 54-deg glowing active arc.
     */
    private final class WheelDiscView extends View {
        private final Paint discFillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint discBorderPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint innerRingPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint activeArcGlowPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint activeArcPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF arcRect = new RectF();

        private boolean arcVisible = false;
        private float arcRotationDeg = 0f;

        WheelDiscView(Context context) {
            super(context);
            discFillPaint.setStyle(Paint.Style.FILL);
            discFillPaint.setColor(COLOR_DISC_FILL);

            discBorderPaint.setStyle(Paint.Style.STROKE);
            discBorderPaint.setStrokeWidth(Math.max(1f, dpF(0.85f)));
            discBorderPaint.setColor(COLOR_DISC_BORDER);

            innerRingPaint.setStyle(Paint.Style.STROKE);
            innerRingPaint.setStrokeWidth(Math.max(1f, dpF(0.75f)));
            innerRingPaint.setColor(COLOR_INNER_RING);

            activeArcGlowPaint.setStyle(Paint.Style.STROKE);
            activeArcGlowPaint.setStrokeCap(Paint.Cap.ROUND);
            activeArcGlowPaint.setStrokeWidth(dpF(7f));
            activeArcGlowPaint.setColor(SideLanternTheme.withAlpha(COLOR_EMERALD, 0x45));

            activeArcPaint.setStyle(Paint.Style.STROKE);
            activeArcPaint.setStrokeCap(Paint.Cap.ROUND);
            activeArcPaint.setStrokeWidth(dpF(3f));
            activeArcPaint.setColor(COLOR_EMERALD);

            // Keep Z-elevation at 0 so WheelDiscView stays strictly behind sibling inner slots
            // and the center '×' hub in wheelContainer's draw order.
            setElevation(0f);
        }

        void setArcVisible(boolean visible) {
            if (this.arcVisible != visible) {
                this.arcVisible = visible;
                invalidate();
            }
        }

        void setArcColor(int color) {
            activeArcPaint.setColor(color);
            activeArcGlowPaint.setColor(SideLanternTheme.withAlpha(color, 0x48));
            invalidate();
        }

        void setArcRotationDeg(float deg) {
            this.arcRotationDeg = deg;
            invalidate();
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float w = getWidth();
            float h = getHeight();
            if (w <= 0f || h <= 0f) return;
            float cx = w * 0.5f;
            float cy = h * 0.5f;
            float radius = Math.min(w, h) * 0.5f;

            canvas.drawCircle(cx, cy, radius - dpF(0.5f), discFillPaint);
            canvas.drawCircle(cx, cy, radius - dpF(0.75f), discBorderPaint);
            canvas.drawCircle(cx, cy, radius * 0.34f, innerRingPaint);

            if (arcVisible) {
                float arcR = radius - dpF(2.2f);
                arcRect.set(cx - arcR, cy - arcR, cx + arcR, cy + arcR);
                float startDeg = -90f + arcRotationDeg - 27f;
                float sweepDeg = 54f;
                canvas.drawArc(arcRect, startDeg, sweepDeg, false, activeArcGlowPaint);
                canvas.drawArc(arcRect, startDeg, sweepDeg, false, activeArcPaint);
            }
        }
    }

    private final class SlotItemView extends FrameLayout {
        final int itemWidthPx;
        final int itemHeightPx;
        final FrameLayout iconCircle;
        final RadialIconView iconView;
        final TextView titleLabel;
        final View outerArcDot;

        SlotItemView(Context context, int slot, String title) {
            super(context);
            this.itemWidthPx = dp(62);
            this.itemHeightPx = dp(58);
            setClipChildren(false);
            setClipToPadding(false);
            setLayoutParams(new FrameLayout.LayoutParams(itemWidthPx, itemHeightPx));

            int circleSize = dp(42);
            iconCircle = new FrameLayout(context);
            iconCircle.setBackground(makeCircleDrawable(0x14FFFFFF, 0x29FFFFFF, dpF(0.75f)));
            FrameLayout.LayoutParams circleLp = new FrameLayout.LayoutParams(circleSize, circleSize);
            circleLp.leftMargin = (itemWidthPx - circleSize) / 2;
            circleLp.topMargin = 0;
            addView(iconCircle, circleLp);

            iconView = new RadialIconView(context, IconKind.COMMAND);
            int iconSize = dp(22);
            iconCircle.addView(iconView, new FrameLayout.LayoutParams(iconSize, iconSize, Gravity.CENTER));

            titleLabel = new TextView(context);
            titleLabel.setText(title);
            titleLabel.setTextSize(10.5f);
            titleLabel.setTypeface(null, Typeface.BOLD);
            titleLabel.setTextColor(0xE0FFFFFF);
            titleLabel.setGravity(Gravity.CENTER);
            titleLabel.setMaxLines(1);
            titleLabel.setEllipsize(TextUtils.TruncateAt.END);
            titleLabel.setIncludeFontPadding(false);
            FrameLayout.LayoutParams titleLp = new FrameLayout.LayoutParams(itemWidthPx, dp(14));
            titleLp.topMargin = dp(44);
            addView(titleLabel, titleLp);

            // Subtle 4.5dp rim dot signaling expandable outer satellite arc
            int dotSize = Math.max(4, Math.round(dpF(4.5f)));
            outerArcDot = new View(context);
            outerArcDot.setBackground(SideLanternTheme.roundedRect(0x8CFFFFFF, dotSize * 0.5f));
            outerArcDot.setVisibility(RadialControlHubMath.innerSlotHasOuterArc(slot) ? VISIBLE : GONE);
            float angle = RadialControlHubMath.innerSlotAngleRad(slot);
            float circleCx = itemWidthPx * 0.5f;
            float circleCy = circleSize * 0.5f;
            float dotCx = circleCx + dpF(25f) * (float) Math.cos(angle);
            float dotCy = circleCy + dpF(25f) * (float) Math.sin(angle);
            outerArcDot.setX(dotCx - dotSize * 0.5f);
            outerArcDot.setY(dotCy - dotSize * 0.5f);
            addView(outerArcDot, new FrameLayout.LayoutParams(dotSize, dotSize));
        }
    }

    private final class OuterSatelliteView extends FrameLayout {
        final int itemWidthPx;
        final int itemHeightPx;
        final FrameLayout pillCircle;
        final RadialIconView iconView;
        boolean entering = false;
        final TextView titleLabel;

        OuterSatelliteView(Context context, OuterSpec spec) {
            super(context);
            this.itemWidthPx = dp(60);
            this.itemHeightPx = dp(55);
            setClipChildren(false);
            setClipToPadding(false);
            setLayoutParams(new FrameLayout.LayoutParams(itemWidthPx, itemHeightPx));

            int pillSize = dp(40);
            pillCircle = new FrameLayout(context);
            pillCircle.setBackground(makeCircleDrawable(COLOR_SAT_FILL, 0x3DFFFFFF, dpF(0.75f)));
            pillCircle.setElevation(dpF(10f));
            FrameLayout.LayoutParams pillLp = new FrameLayout.LayoutParams(pillSize, pillSize);
            pillLp.leftMargin = (itemWidthPx - pillSize) / 2;
            pillLp.topMargin = 0;
            addView(pillCircle, pillLp);

            iconView = new RadialIconView(context, spec.icon);
            int iconSize = dp(20);
            pillCircle.addView(iconView, new FrameLayout.LayoutParams(iconSize, iconSize, Gravity.CENTER));

            titleLabel = new TextView(context);
            titleLabel.setText(spec.title);
            titleLabel.setTextSize(10f);
            titleLabel.setTypeface(null, Typeface.BOLD);
            titleLabel.setTextColor(0xF0FFFFFF);
            titleLabel.setGravity(Gravity.CENTER);
            titleLabel.setMaxLines(1);
            titleLabel.setEllipsize(TextUtils.TruncateAt.END);
            titleLabel.setIncludeFontPadding(false);
            titleLabel.setShadowLayer(dpF(3f), 0f, dpF(1f), 0xD9000000);
            FrameLayout.LayoutParams titleLp = new FrameLayout.LayoutParams(itemWidthPx, dp(14));
            titleLp.topMargin = dp(41);
            addView(titleLabel, titleLp);
        }
    }

    /**
     * Crisp anti-aliased custom vector icon renderer matching iOS SF Symbols cleanly at any DPI.
     */
    private static final class RadialIconView extends View {
        private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path path = new Path();
        private final RectF rect = new RectF();
        private IconKind kind;

        RadialIconView(Context context, IconKind kind) {
            super(context);
            this.kind = kind;
            strokePaint.setStyle(Paint.Style.STROKE);
            strokePaint.setStrokeCap(Paint.Cap.ROUND);
            strokePaint.setStrokeJoin(Paint.Join.ROUND);
            fillPaint.setStyle(Paint.Style.FILL);
            setTint(Color.WHITE);
        }

        void setKind(IconKind kind) {
            if (this.kind != kind) {
                this.kind = kind;
                invalidate();
            }
        }

        void setTint(int color) {
            strokePaint.setColor(color);
            fillPaint.setColor(color);
            invalidate();
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float w = getWidth();
            float h = getHeight();
            if (w <= 0f || h <= 0f) return;
            float s = Math.min(w, h);
            float cx = w * 0.5f;
            float cy = h * 0.5f;
            float sw = Math.max(1.5f, s * 0.095f);
            strokePaint.setStrokeWidth(sw);

            switch (kind) {
                case CLOSE_X: {
                    float d = s * 0.28f;
                    strokePaint.setStrokeWidth(Math.max(1.8f, s * 0.115f));
                    canvas.drawLine(cx - d, cy - d, cx + d, cy + d, strokePaint);
                    canvas.drawLine(cx + d, cy - d, cx - d, cy + d, strokePaint);
                    break;
                }
                case KEYBOARD: {
                    rect.set(cx - s * 0.42f, cy - s * 0.26f, cx + s * 0.42f, cy + s * 0.26f);
                    canvas.drawRoundRect(rect, s * 0.09f, s * 0.09f, strokePaint);
                    float dotR = s * 0.042f;
                    for (int row = 0; row < 2; row++) {
                        float ry = cy - s * 0.09f + row * s * 0.12f;
                        for (int col = -2; col <= 2; col++) {
                            canvas.drawCircle(cx + col * s * 0.13f, ry, dotR, fillPaint);
                        }
                    }
                    canvas.drawLine(cx - s * 0.18f, cy + s * 0.15f, cx + s * 0.18f, cy + s * 0.15f, strokePaint);
                    break;
                }
                case GAMEPAD: {
                    rect.set(cx - s * 0.42f, cy - s * 0.24f, cx + s * 0.42f, cy + s * 0.24f);
                    canvas.drawRoundRect(rect, s * 0.22f, s * 0.22f, strokePaint);
                    // D-pad left
                    float lx = cx - s * 0.20f;
                    float d = s * 0.09f;
                    canvas.drawLine(lx - d, cy, lx + d, cy, strokePaint);
                    canvas.drawLine(lx, cy - d, lx, cy + d, strokePaint);
                    // ABXY right
                    float rx = cx + s * 0.20f;
                    float r = s * 0.042f;
                    canvas.drawCircle(rx, cy - s * 0.08f, r, fillPaint);
                    canvas.drawCircle(rx, cy + s * 0.08f, r, fillPaint);
                    canvas.drawCircle(rx - s * 0.08f, cy, r, fillPaint);
                    canvas.drawCircle(rx + s * 0.08f, cy, r, fillPaint);
                    break;
                }
                case DISPLAY: {
                    rect.set(cx - s * 0.40f, cy - s * 0.30f, cx + s * 0.40f, cy + s * 0.18f);
                    canvas.drawRoundRect(rect, s * 0.07f, s * 0.07f, strokePaint);
                    canvas.drawLine(cx, cy + s * 0.18f, cx, cy + s * 0.32f, strokePaint);
                    canvas.drawLine(cx - s * 0.18f, cy + s * 0.32f, cx + s * 0.18f, cy + s * 0.32f, strokePaint);
                    break;
                }
                case POWER: {
                    float r = s * 0.31f;
                    rect.set(cx - r, cy - r, cx + r, cy + r);
                    canvas.drawArc(rect, -55f, 290f, false, strokePaint);
                    canvas.drawLine(cx, cy - s * 0.38f, cx, cy - s * 0.04f, strokePaint);
                    break;
                }
                case COMMAND: {
                    float u = s * 0.14f;
                    float r = s * 0.11f;
                    // Center square + 4 corner loops (⌘)
                    canvas.drawRect(cx - u, cy - u, cx + u, cy + u, strokePaint);
                    canvas.drawCircle(cx - u - r * 0.9f, cy - u - r * 0.9f, r, strokePaint);
                    canvas.drawCircle(cx + u + r * 0.9f, cy - u - r * 0.9f, r, strokePaint);
                    canvas.drawCircle(cx - u - r * 0.9f, cy + u + r * 0.9f, r, strokePaint);
                    canvas.drawCircle(cx + u + r * 0.9f, cy + u + r * 0.9f, r, strokePaint);
                    break;
                }
                case MIC:
                case MIC_SLASH: {
                    rect.set(cx - s * 0.14f, cy - s * 0.36f, cx + s * 0.14f, cy + s * 0.06f);
                    canvas.drawRoundRect(rect, s * 0.14f, s * 0.14f, strokePaint);
                    rect.set(cx - s * 0.27f, cy - s * 0.14f, cx + s * 0.27f, cy + s * 0.20f);
                    canvas.drawArc(rect, 0f, 180f, false, strokePaint);
                    canvas.drawLine(cx, cy + s * 0.20f, cx, cy + s * 0.36f, strokePaint);
                    canvas.drawLine(cx - s * 0.15f, cy + s * 0.36f, cx + s * 0.15f, cy + s * 0.36f, strokePaint);
                    if (kind == IconKind.MIC_SLASH) {
                        canvas.drawLine(cx - s * 0.34f, cy - s * 0.32f, cx + s * 0.34f, cy + s * 0.34f, strokePaint);
                    }
                    break;
                }
                case ALERT: {
                    path.reset();
                    path.moveTo(cx, cy - s * 0.34f);
                    path.lineTo(cx + s * 0.36f, cy + s * 0.30f);
                    path.lineTo(cx - s * 0.36f, cy + s * 0.30f);
                    path.close();
                    canvas.drawPath(path, strokePaint);
                    canvas.drawLine(cx, cy - s * 0.10f, cx, cy + s * 0.08f, strokePaint);
                    canvas.drawCircle(cx, cy + s * 0.19f, s * 0.045f, fillPaint);
                    break;
                }
                case EYE:
                case EYE_SLASH: {
                    path.reset();
                    path.moveTo(cx - s * 0.38f, cy);
                    path.quadTo(cx, cy - s * 0.34f, cx + s * 0.38f, cy);
                    path.quadTo(cx, cy + s * 0.34f, cx - s * 0.38f, cy);
                    canvas.drawPath(path, strokePaint);
                    canvas.drawCircle(cx, cy, s * 0.11f, fillPaint);
                    if (kind == IconKind.EYE_SLASH) {
                        canvas.drawLine(cx - s * 0.34f, cy - s * 0.30f, cx + s * 0.34f, cy + s * 0.30f, strokePaint);
                    }
                    break;
                }
                case GRID: {
                    float box = s * 0.24f;
                    float gap = s * 0.07f;
                    float r = s * 0.06f;
                    rect.set(cx - gap - box, cy - gap - box, cx - gap, cy - gap);
                    canvas.drawRoundRect(rect, r, r, strokePaint);
                    rect.set(cx + gap, cy - gap - box, cx + gap + box, cy - gap);
                    canvas.drawRoundRect(rect, r, r, strokePaint);
                    rect.set(cx - gap - box, cy + gap, cx - gap, cy + gap + box);
                    canvas.drawRoundRect(rect, r, r, strokePaint);
                    rect.set(cx + gap, cy + gap, cx + gap + box, cy + gap + box);
                    canvas.drawRoundRect(rect, r, r, strokePaint);
                    break;
                }
                case EDIT: {
                    canvas.drawLine(cx - s * 0.26f, cy + s * 0.26f, cx + s * 0.22f, cy - s * 0.22f, strokePaint);
                    canvas.drawLine(cx - s * 0.28f, cy + s * 0.28f, cx - s * 0.12f, cy + s * 0.28f, strokePaint);
                    canvas.drawLine(cx + s * 0.12f, cy - s * 0.30f, cx + s * 0.30f, cy - s * 0.12f, strokePaint);
                    break;
                }
                case SLIDERS: {
                    float[] ys = new float[]{cy - s * 0.22f, cy, cy + s * 0.22f};
                    float[] kx = new float[]{cx - s * 0.12f, cx + s * 0.14f, cx - s * 0.04f};
                    for (int i = 0; i < 3; i++) {
                        canvas.drawLine(cx - s * 0.34f, ys[i], cx + s * 0.34f, ys[i], strokePaint);
                        canvas.drawCircle(kx[i], ys[i], s * 0.085f, fillPaint);
                    }
                    break;
                }
                case STATS: {
                    float r = s * 0.34f;
                    rect.set(cx - r, cy - r * 0.7f, cx + r, cy + r * 1.3f);
                    canvas.drawArc(rect, 195f, 150f, false, strokePaint);
                    canvas.drawLine(cx, cy + s * 0.18f, cx + s * 0.20f, cy - s * 0.10f, strokePaint);
                    canvas.drawCircle(cx, cy + s * 0.18f, s * 0.06f, fillPaint);
                    break;
                }
                case ROTATE: {
                    float r = s * 0.28f;
                    rect.set(cx - r, cy - r, cx + r, cy + r);
                    canvas.drawArc(rect, -60f, 280f, false, strokePaint);
                    // Arrowhead at top-right
                    float ax = cx + r * (float) Math.cos(Math.toRadians(-60.0));
                    float ay = cy + r * (float) Math.sin(Math.toRadians(-60.0));
                    canvas.drawLine(ax, ay, ax - s * 0.14f, ay - s * 0.02f, strokePaint);
                    canvas.drawLine(ax, ay, ax + s * 0.02f, ay - s * 0.14f, strokePaint);
                    break;
                }
                case AUTO_ROTATE: {
                    float r = s * 0.29f;
                    rect.set(cx - r, cy - r, cx + r, cy + r);
                    canvas.drawArc(rect, -150f, 130f, false, strokePaint);
                    canvas.drawArc(rect, 30f, 130f, false, strokePaint);
                    // Two arrowheads
                    canvas.drawLine(cx + r * 0.94f, cy - r * 0.34f, cx + r * 0.65f, cy - r * 0.50f, strokePaint);
                    canvas.drawLine(cx - r * 0.94f, cy + r * 0.34f, cx - r * 0.65f, cy + r * 0.50f, strokePaint);
                    break;
                }
                case TOUCH: {
                    canvas.drawCircle(cx, cy - s * 0.14f, s * 0.18f, strokePaint);
                    canvas.drawLine(cx, cy - s * 0.14f, cx, cy + s * 0.34f, strokePaint);
                    canvas.drawCircle(cx, cy - s * 0.14f, s * 0.055f, fillPaint);
                    break;
                }
                case DESKTOP: {
                    rect.set(cx - s * 0.36f, cy - s * 0.28f, cx + s * 0.36f, cy + s * 0.28f);
                    canvas.drawRoundRect(rect, s * 0.08f, s * 0.08f, strokePaint);
                    canvas.drawLine(cx - s * 0.36f, cy - s * 0.08f, cx + s * 0.36f, cy - s * 0.08f, strokePaint);
                    break;
                }
                case CLIPBOARD: {
                    rect.set(cx - s * 0.28f, cy - s * 0.26f, cx + s * 0.28f, cy + s * 0.34f);
                    canvas.drawRoundRect(rect, s * 0.08f, s * 0.08f, strokePaint);
                    rect.set(cx - s * 0.14f, cy - s * 0.36f, cx + s * 0.14f, cy - s * 0.18f);
                    canvas.drawRoundRect(rect, s * 0.05f, s * 0.05f, strokePaint);
                    break;
                }
            }
        }
    }
}
