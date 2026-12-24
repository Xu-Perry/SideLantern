package com.limelight.ui;

import android.animation.AnimatorSet;
import android.animation.ObjectAnimator;
import android.animation.ValueAnimator;
import android.annotation.SuppressLint;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewParent;
import android.view.animation.DecelerateInterpolator;
import android.widget.FrameLayout;

import com.limelight.R;
import com.limelight.nvstream.mic.MicProtocol.MicMode;
import com.limelight.nvstream.mic.MicProtocol.MicUiState;
import com.limelight.nvstream.mic.MicStateMachine.StatusSnapshot;

/**
 * Sleek 44x44dp dark-glass floating stream control hub with integrated 9dp mic status badge,
 * morph-hide rule while radial wheel is presented, and 3-way zero-conflict gesture controller
 * (Tap / Immediate Edge Drag / Long-Press & Slide).
 */
public class StreamSettingsButton extends FrameLayout {
    public interface Callbacks {
        void onTapRadialMenu();
        void onBeginRadialSlide(float xInParent, float yInParent);
        void onUpdateRadialSlide(float xInParent, float yInParent);
        void onEndRadialSlide(float xInParent, float yInParent, boolean cancelled);
    }

    private static final String PREFS_NAME = "SideLanternStreamUi";
    private static final String KEY_EDGE = "SideLantern.SettingsButton.Edge";
    private static final String KEY_POSITION = "SideLantern.SettingsButton.Position";

    private static final float IDLE_ALPHA = 0.42f;
    private static final float ACTIVE_ALPHA = 1.0f;
    private static final long IDLE_DELAY_MS = 1600L;
    private static final long LONG_PRESS_DELAY_MS = 220L;
    private static final float DRAG_THRESHOLD_DP = 10f;

    private static final int COLOR_GLASS_FILL = 0xC7101614;      // rgba(16, 22, 20, 0.78)
    private static final int COLOR_GLASS_BORDER = 0x38FFFFFF;    // white 22%
    private static final int COLOR_BADGE_CUTOUT = 0xF20A0E0D;    // dark cutout ring
    private static final int COLOR_EMERALD = 0xFF34D399;
    private static final int COLOR_AMBER = 0xFFF59E0B;
    private static final int COLOR_CORAL = 0xFFF87171;

    private static final int MODE_NONE = 0;
    private static final int MODE_PENDING = 1;
    private static final int MODE_DRAGGING = 2;
    private static final int MODE_RADIAL_SLIDE = 3;

    private final SharedPreferences prefs;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final int buttonSizePx;
    private final int edgeMarginPx;
    private final float dragThresholdPx;
    private final float hubElevationPx;
    private final int badgeRingDiameterPx;
    private final int badgeDotDiameterPx;
    private final int badgeRimOffsetPx;

    private final FrameLayout glassBody;
    private final FrameLayout micBadgeRing;
    private final View micBadgePulseRing;
    private final View micBadgeDot;
    private AnimatorSet pulseAnimator;
    private boolean badgePulsing = false;
    private boolean micBadgeVisible = false;

    private final Rect movementBounds = new Rect();
    private final int[] parentLocOnScreen = new int[2];
    private boolean hasPositioned = false;
    private boolean dockedRight = true;
    private float verticalFraction = 0.14f;

    private boolean interactionActive = false;
    private boolean radialPresented = false;

    private int gestureMode = MODE_NONE;
    private int activePointerId = MotionEvent.INVALID_POINTER_ID;
    private float downRawX;
    private float downRawY;
    private float startX;
    private float startY;
    private float lastParentX;
    private float lastParentY;

    private Callbacks callbacks;
    private Runnable legacyClickListener;

    private final Runnable fadeToIdleRunnable = () -> {
        if (gestureMode == MODE_NONE && !interactionActive && !radialPresented) {
            animate().alpha(IDLE_ALPHA).setDuration(220).start();
        }
    };

    private final Runnable longPressRunnable = () -> {
        if (gestureMode != MODE_PENDING
                || activePointerId == MotionEvent.INVALID_POINTER_ID
                || getVisibility() != VISIBLE
                || !isAttachedToWindow()) {
            return;
        }
        gestureMode = MODE_RADIAL_SLIDE;
        setPressedVisual(false);
        performHapticFeedback(HapticFeedbackConstants.LONG_PRESS,
                HapticFeedbackConstants.FLAG_IGNORE_GLOBAL_SETTING);
        if (callbacks != null) {
            callbacks.onBeginRadialSlide(lastParentX, lastParentY);
        }
    };

    public StreamSettingsButton(Context context) {
        super(context);
        this.prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        this.buttonSizePx = SideLanternTheme.dp(context, 44);
        this.edgeMarginPx = SideLanternTheme.dp(context, 10);
        this.dragThresholdPx = SideLanternTheme.dp(context, DRAG_THRESHOLD_DP);
        this.hubElevationPx = SideLanternTheme.dp(context, 8);
        this.badgeDotDiameterPx = SideLanternTheme.dp(context, 9);
        int ringStrokePx = Math.max(2, Math.round(context.getResources().getDisplayMetrics().density * 1.5f));
        this.badgeRingDiameterPx = badgeDotDiameterPx + ringStrokePx * 2;
        this.badgeRimOffsetPx = SideLanternTheme.dp(context, 1);

        this.dockedRight = !"left".equals(prefs.getString(KEY_EDGE, "right"));
        float savedPos = prefs.getFloat(KEY_POSITION, 0.14f);
        this.verticalFraction = Float.isFinite(savedPos) ? clamp(savedPos, 0f, 1f) : 0.14f;

        setClipChildren(false);
        setClipToPadding(false);
        setAlpha(IDLE_ALPHA);
        setClickable(true);
        setFocusable(false);
        setContentDescription(context.getString(R.string.sl_radial_hub_accessibility));

        // Circular dark-glass body (separate inner view so scaling never touches outer FrameLayout bounds)
        glassBody = new FrameLayout(context);
        int borderPx = Math.max(1, Math.round(context.getResources().getDisplayMetrics().density * 0.75f));
        glassBody.setBackground(SideLanternTheme.roundedRectBordered(
                COLOR_GLASS_FILL, COLOR_GLASS_BORDER, borderPx, buttonSizePx * 0.5f));
        glassBody.setElevation(hubElevationPx);
        glassBody.setClipToOutline(true);
        addView(glassBody, new FrameLayout.LayoutParams(buttonSizePx, buttonSizePx));

        // Crisp 4-dot hub glyph (2x2 filled circle grid matching iOS circle.grid.2x2.fill)
        View glyphView = new HubGlyphView(context);
        int glyphSize = SideLanternTheme.dp(context, 20);
        glassBody.addView(glyphView, new FrameLayout.LayoutParams(glyphSize, glyphSize, Gravity.CENTER));

        // Integrated 9dp Mic Status Corner Badge with 1.5dp dark cutout ring
        micBadgeRing = new FrameLayout(context);
        micBadgeRing.setClipChildren(false);
        micBadgeRing.setClipToPadding(false);
        micBadgeRing.setBackground(SideLanternTheme.roundedRect(COLOR_BADGE_CUTOUT, badgeRingDiameterPx * 0.5f));
        micBadgeRing.setElevation(hubElevationPx + SideLanternTheme.dp(context, 1));
        micBadgeRing.setVisibility(GONE);

        micBadgePulseRing = new View(context);
        micBadgePulseRing.setVisibility(GONE);
        micBadgeRing.addView(micBadgePulseRing, new FrameLayout.LayoutParams(
                badgeDotDiameterPx, badgeDotDiameterPx, Gravity.CENTER));

        micBadgeDot = new View(context);
        micBadgeRing.addView(micBadgeDot, new FrameLayout.LayoutParams(
                badgeDotDiameterPx, badgeDotDiameterPx, Gravity.CENTER));

        FrameLayout.LayoutParams badgeLp = new FrameLayout.LayoutParams(badgeRingDiameterPx, badgeRingDiameterPx);
        addView(micBadgeRing, badgeLp);
        updateMicBadgeCornerPosition();

        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(buttonSizePx, buttonSizePx);
        setLayoutParams(lp);
    }

    public int getButtonSizePx() {
        return buttonSizePx;
    }

    public float getCenterInParentX() {
        return getX() + buttonSizePx * 0.5f;
    }

    public float getCenterInParentY() {
        return getY() + buttonSizePx * 0.5f;
    }

    public boolean isRadialSlideActive() {
        return gestureMode == MODE_RADIAL_SLIDE;
    }

    public void setCallbacks(Callbacks callbacks) {
        this.callbacks = callbacks;
    }

    public void setOnSettingsClickListener(Runnable listener) {
        this.legacyClickListener = listener;
    }

    public void setInteractionActive(boolean active) {
        if (this.interactionActive == active) {
            return;
        }
        this.interactionActive = active;
        if (active) {
            beginInteraction();
        } else {
            endInteraction();
        }
    }

    /**
     * Morph-hides the floating hub while the radial wheel is open WITHOUT cancelling an active
     * long-press & slide touch stream and WITHOUT mutating LayoutParams while scaled.
     */
    public void setRadialPresented(boolean presented) {
        setRadialPresented(presented, true);
    }

    public void setRadialPresented(boolean presented, boolean animated) {
        if (this.radialPresented == presented) {
            return;
        }
        this.radialPresented = presented;
        setImportantForAccessibility(presented
                ? IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS
                : IMPORTANT_FOR_ACCESSIBILITY_YES);

        if (presented) {
            handler.removeCallbacks(fadeToIdleRunnable);
        }

        glassBody.animate().cancel();
        micBadgeRing.animate().cancel();

        float targetScale = presented ? 0.68f : 1.0f;
        float targetAlpha = presented ? 0.0f : 1.0f;
        long duration = presented ? 120L : 180L;

        if (animated) {
            glassBody.animate()
                    .alpha(targetAlpha)
                    .scaleX(targetScale)
                    .scaleY(targetScale)
                    .setDuration(duration)
                    .setInterpolator(new DecelerateInterpolator())
                    .start();
            micBadgeRing.animate()
                    .alpha(targetAlpha)
                    .setDuration(duration)
                    .start();
        } else {
            glassBody.setAlpha(targetAlpha);
            glassBody.setScaleX(targetScale);
            glassBody.setScaleY(targetScale);
            micBadgeRing.setAlpha(targetAlpha);
        }
        glassBody.setElevation(presented ? 0f : hubElevationPx);
        micBadgeRing.setElevation(presented ? 0f : (hubElevationPx + SideLanternTheme.dp(getContext(), 1)));

        if (!presented) {
            if (interactionActive || gestureMode != MODE_NONE) {
                beginInteraction();
            } else {
                endInteraction();
            }
        }
    }

    /**
     * Updates the integrated 9dp corner microphone status badge from the latest snapshot.
     * Checks MUTED before IDLE so a muted standby mic still displays the warm amber indicator.
     */
    public void updateMicStatusSnapshot(StatusSnapshot snapshot) {
        boolean unavailable = snapshot == null
                || !snapshot.supported
                || !snapshot.hostEnabled
                || snapshot.mode == MicMode.OFF
                || snapshot.uiState == MicUiState.UNAVAILABLE
                || snapshot.uiState == MicUiState.DISABLED;

        if (unavailable) {
            hideMicBadge();
            return;
        }

        int dotColor;
        boolean shouldPulse = false;
        MicUiState state = snapshot.uiState;

        if (state == MicUiState.ERROR
                || state == MicUiState.DRIVER_UNAVAILABLE
                || state == MicUiState.PERMISSION_REQUIRED) {
            dotColor = COLOR_CORAL;
        } else if (snapshot.muted || state == MicUiState.MUTED) {
            dotColor = COLOR_AMBER;
        } else if (state == MicUiState.IDLE) {
            hideMicBadge();
            return;
        } else if (snapshot.capturing
                || state == MicUiState.DEMANDED_ACTIVE
                || state == MicUiState.MANUAL_ACTIVE) {
            dotColor = COLOR_EMERALD;
            shouldPulse = true;
        } else {
            hideMicBadge();
            return;
        }

        micBadgeVisible = true;
        micBadgeDot.setBackground(SideLanternTheme.roundedRect(dotColor, badgeDotDiameterPx * 0.5f));
        micBadgeRing.setVisibility(VISIBLE);
        micBadgeRing.setAlpha(radialPresented ? 0f : 1f);
        setBadgePulsing(shouldPulse, dotColor);
    }

    private void hideMicBadge() {
        micBadgeVisible = false;
        setBadgePulsing(false, 0);
        micBadgeRing.setVisibility(GONE);
    }

    private void setBadgePulsing(boolean pulsing, int color) {
        if (!pulsing) {
            badgePulsing = false;
            if (pulseAnimator != null) {
                pulseAnimator.cancel();
                pulseAnimator = null;
            }
            micBadgePulseRing.setVisibility(GONE);
            micBadgePulseRing.setScaleX(1f);
            micBadgePulseRing.setScaleY(1f);
            micBadgePulseRing.setAlpha(0f);
            return;
        }

        micBadgePulseRing.setBackground(SideLanternTheme.roundedRect(
                SideLanternTheme.withAlpha(color, 0x8C), badgeDotDiameterPx * 0.5f));
        micBadgePulseRing.setVisibility(VISIBLE);

        if (badgePulsing && pulseAnimator != null && pulseAnimator.isRunning()) {
            return;
        }
        badgePulsing = true;
        if (pulseAnimator != null) {
            pulseAnimator.cancel();
        }

        ObjectAnimator scaleX = ObjectAnimator.ofFloat(micBadgePulseRing, View.SCALE_X, 1.0f, 2.05f);
        ObjectAnimator scaleY = ObjectAnimator.ofFloat(micBadgePulseRing, View.SCALE_Y, 1.0f, 2.05f);
        ObjectAnimator alpha = ObjectAnimator.ofFloat(micBadgePulseRing, View.ALPHA, 0.75f, 0.0f);
        scaleX.setRepeatCount(ValueAnimator.INFINITE);
        scaleY.setRepeatCount(ValueAnimator.INFINITE);
        alpha.setRepeatCount(ValueAnimator.INFINITE);

        AnimatorSet set = new AnimatorSet();
        set.playTogether(scaleX, scaleY, alpha);
        set.setDuration(1450L);
        set.setInterpolator(new DecelerateInterpolator());
        set.start();
        pulseAnimator = set;
    }

    private void updateMicBadgeCornerPosition() {
        float badgeX = dockedRight
                ? -badgeRimOffsetPx
                : (buttonSizePx - badgeRingDiameterPx + badgeRimOffsetPx);
        float badgeY = -badgeRimOffsetPx;
        micBadgeRing.setTranslationX(badgeX);
        micBadgeRing.setTranslationY(badgeY);
    }

    public void updateMovementBounds(Rect bounds) {
        if (bounds == null || bounds.width() <= 0 || bounds.height() <= 0) {
            return;
        }
        movementBounds.set(bounds);
        if (gestureMode == MODE_DRAGGING) {
            float minX = movementBounds.left;
            float maxX = Math.max(minX, movementBounds.right - buttonSizePx);
            float minY = movementBounds.top;
            float maxY = Math.max(minY, movementBounds.bottom - buttonSizePx);
            setX(clamp(getX(), minX, maxX));
            setY(clamp(getY(), minY, maxY));
            startX = getX();
            startY = getY();
        } else {
            applyDockedPosition(false);
        }
    }

    public void ensurePositionedForParent(int parentWidth, int parentHeight) {
        if (parentWidth <= 0 || parentHeight <= 0) {
            return;
        }
        if (movementBounds.isEmpty()
                || movementBounds.right > parentWidth
                || movementBounds.bottom > parentHeight) {
            movementBounds.set(edgeMarginPx, edgeMarginPx,
                    Math.max(edgeMarginPx + buttonSizePx, parentWidth - edgeMarginPx),
                    Math.max(edgeMarginPx + buttonSizePx, parentHeight - edgeMarginPx));
        }
        applyDockedPosition(false);
    }

    private void applyDockedPosition(boolean animateSnap) {
        if (movementBounds.isEmpty()) {
            return;
        }
        float minX = movementBounds.left;
        float maxX = Math.max(minX, movementBounds.right - buttonSizePx);
        float minY = movementBounds.top;
        float maxY = Math.max(minY, movementBounds.bottom - buttonSizePx);

        float targetX = dockedRight ? maxX : minX;
        float targetY = clamp(minY + verticalFraction * (maxY - minY), minY, maxY);
        updateMicBadgeCornerPosition();

        if (animateSnap && hasPositioned) {
            animate()
                    .x(targetX)
                    .y(targetY)
                    .setDuration(220)
                    .setInterpolator(new DecelerateInterpolator())
                    .start();
        } else {
            animate().cancel();
            setX(targetX);
            setY(targetY);
        }
        hasPositioned = true;
    }

    private void beginInteraction() {
        handler.removeCallbacks(fadeToIdleRunnable);
        animate().alpha(ACTIVE_ALPHA).setDuration(120).start();
    }

    private void endInteraction() {
        if (gestureMode != MODE_NONE || interactionActive || radialPresented) {
            return;
        }
        handler.removeCallbacks(fadeToIdleRunnable);
        handler.postDelayed(fadeToIdleRunnable, IDLE_DELAY_MS);
    }

    private void setPressedVisual(boolean pressed) {
        if (radialPresented) {
            return;
        }
        float target = pressed ? 0.92f : 1.0f;
        glassBody.animate()
                .scaleX(target)
                .scaleY(target)
                .setDuration(110)
                .start();
    }

    /**
     * Cancels any in-flight tap, edge-drag, pending long-press timer, or radial-slide gesture cleanly.
     */
    public void cancelActiveGesture() {
        handler.removeCallbacks(longPressRunnable);
        int prevMode = gestureMode;
        float endX = lastParentX;
        float endY = lastParentY;
        boolean hadActive = (prevMode != MODE_NONE || activePointerId != MotionEvent.INVALID_POINTER_ID);

        activePointerId = MotionEvent.INVALID_POINTER_ID;
        gestureMode = MODE_NONE;
        if (!hadActive) {
            return;
        }

        setPressedVisual(false);
        if (prevMode == MODE_DRAGGING) {
            applyDockedPosition(getVisibility() == VISIBLE && isAttachedToWindow());
        } else if (prevMode == MODE_RADIAL_SLIDE && callbacks != null) {
            callbacks.onEndRadialSlide(endX, endY, true);
        }
        endInteraction();
    }

    private void updateParentPoint(MotionEvent event, int pointerIdx) {
        int safeIdx = (pointerIdx >= 0 && pointerIdx < event.getPointerCount()) ? pointerIdx : 0;
        float rawX = event.getRawX() + (event.getX(safeIdx) - event.getX(0));
        float rawY = event.getRawY() + (event.getY(safeIdx) - event.getY(0));
        ViewParent parent = getParent();
        if (parent instanceof View) {
            ((View) parent).getLocationOnScreen(parentLocOnScreen);
            lastParentX = rawX - parentLocOnScreen[0];
            lastParentY = rawY - parentLocOnScreen[1];
        } else {
            lastParentX = getX() + event.getX(safeIdx);
            lastParentY = getY() + event.getY(safeIdx);
        }
    }

    @SuppressLint("ClickableViewAccessibility")
    @Override
    public boolean onTouchEvent(MotionEvent event) {
        int action = event.getActionMasked();
        switch (action) {
            case MotionEvent.ACTION_DOWN: {
                if (radialPresented || getVisibility() != VISIBLE || !isAttachedToWindow()) {
                    return false;
                }
                animate().cancel();
                beginInteraction();
                setPressedVisual(true);

                activePointerId = event.getPointerId(0);
                gestureMode = MODE_PENDING;
                downRawX = event.getRawX();
                downRawY = event.getRawY();
                startX = getX();
                startY = getY();
                updateParentPoint(event, 0);

                handler.removeCallbacks(longPressRunnable);
                handler.postDelayed(longPressRunnable, LONG_PRESS_DELAY_MS);
                return true;
            }

            case MotionEvent.ACTION_MOVE: {
                if (activePointerId == MotionEvent.INVALID_POINTER_ID || gestureMode == MODE_NONE) {
                    return false;
                }
                int pointerIdx = event.findPointerIndex(activePointerId);
                if (pointerIdx < 0) {
                    return true;
                }
                updateParentPoint(event, pointerIdx);
                float curRawX = event.getRawX() + (event.getX(pointerIdx) - event.getX(0));
                float curRawY = event.getRawY() + (event.getY(pointerIdx) - event.getY(0));
                float dx = curRawX - downRawX;
                float dy = curRawY - downRawY;
                float dist = (float) Math.hypot(dx, dy);

                if (gestureMode == MODE_PENDING) {
                    if (dist >= dragThresholdPx) {
                        // Immediate edge drag before 220ms: cancel long-press, zero radial popup
                        handler.removeCallbacks(longPressRunnable);
                        gestureMode = MODE_DRAGGING;
                        setPressedVisual(false);
                        moveToClampedPosition(startX + dx, startY + dy);
                    }
                } else if (gestureMode == MODE_DRAGGING) {
                    moveToClampedPosition(startX + dx, startY + dy);
                } else if (gestureMode == MODE_RADIAL_SLIDE) {
                    if (callbacks != null) {
                        callbacks.onUpdateRadialSlide(lastParentX, lastParentY);
                    }
                }
                return true;
            }

            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP: {
                if (action == MotionEvent.ACTION_POINTER_UP) {
                    int idx = event.getActionIndex();
                    if (event.getPointerId(idx) != activePointerId) {
                        return true;
                    }
                }
                if (activePointerId == MotionEvent.INVALID_POINTER_ID) {
                    return false;
                }
                updateParentPoint(event, event.findPointerIndex(activePointerId));
                finishTouch(false);
                return true;
            }

            case MotionEvent.ACTION_CANCEL: {
                if (activePointerId == MotionEvent.INVALID_POINTER_ID) {
                    return false;
                }
                updateParentPoint(event, event.findPointerIndex(activePointerId));
                finishTouch(true);
                return true;
            }
        }
        return super.onTouchEvent(event);
    }

    private void moveToClampedPosition(float targetX, float targetY) {
        if (movementBounds.isEmpty()) {
            return;
        }
        float minX = movementBounds.left;
        float maxX = Math.max(minX, movementBounds.right - buttonSizePx);
        float minY = movementBounds.top;
        float maxY = Math.max(minY, movementBounds.bottom - buttonSizePx);
        setX(clamp(targetX, minX, maxX));
        setY(clamp(targetY, minY, maxY));
    }

    private void finishTouch(boolean cancelled) {
        int mode = gestureMode;
        float endX = lastParentX;
        float endY = lastParentY;

        handler.removeCallbacks(longPressRunnable);
        setPressedVisual(false);
        activePointerId = MotionEvent.INVALID_POINTER_ID;
        gestureMode = MODE_NONE;

        if (mode == MODE_PENDING) {
            if (!cancelled) {
                performClick();
                if (callbacks != null) {
                    callbacks.onTapRadialMenu();
                } else if (legacyClickListener != null) {
                    legacyClickListener.run();
                }
            }
        } else if (mode == MODE_DRAGGING) {
            snapToNearestEdgeAndSave();
        } else if (mode == MODE_RADIAL_SLIDE) {
            if (callbacks != null) {
                callbacks.onEndRadialSlide(endX, endY, cancelled);
            }
        }
        endInteraction();
    }

    private void snapToNearestEdgeAndSave() {
        if (movementBounds.isEmpty()) {
            return;
        }
        float centerX = getX() + buttonSizePx * 0.5f;
        float boundsMidX = (movementBounds.left + movementBounds.right) * 0.5f;
        dockedRight = centerX >= boundsMidX;

        float minY = movementBounds.top;
        float maxY = Math.max(minY, movementBounds.bottom - buttonSizePx);
        verticalFraction = (maxY > minY) ? clamp((getY() - minY) / (maxY - minY), 0f, 1f) : 0.14f;

        prefs.edit()
                .putString(KEY_EDGE, dockedRight ? "right" : "left")
                .putFloat(KEY_POSITION, verticalFraction)
                .apply();

        applyDockedPosition(true);
    }

    @Override
    protected void onVisibilityChanged(View changedView, int visibility) {
        super.onVisibilityChanged(changedView, visibility);
        if (visibility != VISIBLE) {
            cancelActiveGesture();
            if (pulseAnimator != null) {
                pulseAnimator.cancel();
                pulseAnimator = null;
                badgePulsing = false;
            }
        } else if (micBadgeVisible && micBadgePulseRing.getVisibility() == VISIBLE && !badgePulsing) {
            setBadgePulsing(true, COLOR_EMERALD);
        }
    }

    @Override
    protected void onDetachedFromWindow() {
        super.onDetachedFromWindow();
        handler.removeCallbacks(fadeToIdleRunnable);
        cancelActiveGesture();
        if (pulseAnimator != null) {
            pulseAnimator.cancel();
            pulseAnimator = null;
            badgePulsing = false;
        }
    }

    private static float clamp(float v, float min, float max) {
        return Math.max(min, Math.min(max, v));
    }

    /**
     * Razor-sharp anti-aliased 2x2 dot hub glyph matching iOS circle.grid.2x2.fill.
     */
    private static final class HubGlyphView extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

        HubGlyphView(Context context) {
            super(context);
            paint.setColor(0xEBFFFFFF); // white 92%
            paint.setStyle(Paint.Style.FILL);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float w = getWidth();
            float h = getHeight();
            float cx = w * 0.5f;
            float cy = h * 0.5f;
            float offset = Math.min(w, h) * 0.22f;
            float radius = Math.min(w, h) * 0.145f;
            canvas.drawCircle(cx - offset, cy - offset, radius, paint);
            canvas.drawCircle(cx + offset, cy - offset, radius, paint);
            canvas.drawCircle(cx - offset, cy + offset, radius, paint);
            canvas.drawCircle(cx + offset, cy + offset, radius, paint);
        }
    }
}
