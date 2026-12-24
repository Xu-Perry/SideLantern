package com.limelight.ui;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.os.Build;
import android.text.TextUtils;
import android.util.StateSet;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.animation.AccelerateInterpolator;
import android.view.animation.DecelerateInterpolator;
import android.view.animation.OvershootInterpolator;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.limelight.R;

/**
 * Centered dark emerald glass confirmation micro-card shown before disconnecting an active
 * stream session. Visually matches {@link StreamPopoverCardOverlay} and
 * {@link StreamRadialMenuOverlay} while avoiding stock {@code AlertDialog} windows and
 * {@code WindowLeaked} risks across rotation, backgrounding, and TV focus transitions.
 */
public class StreamDisconnectConfirmOverlay extends FrameLayout {

    /**
     * Callbacks invoked when the user confirms or cancels stream disconnection.
     */
    public interface Callbacks {
        /**
         * Called once when the user confirms disconnection.
         */
        void onConfirmDisconnect();

        /**
         * Called once when the user cancels via button, scrim tap, or back key.
         */
        void onCancel();
    }

    /**
     * Key routing decision while the disconnect confirmation card is visible.
     */
    public enum OverlayKeyAction {
        /** Pass the key event through to normal stream input (overlay not visible). */
        PASSTHROUGH_TO_STREAM,
        /** Pass the key event through to Android UI focus/navigation handling. */
        PASSTHROUGH_TO_UI,
        /** Cancel and smoothly dismiss the confirmation card. */
        DISMISS_CANCEL,
        /** Consume the key event without forwarding to the stream or UI. */
        CONSUME_NOOP
    }

    /**
     * Pure JVM-testable lifecycle and idempotency state machine for the confirmation card.
     */
    public static final class ConfirmCardState {
        /** Visibility state of the confirmation card overlay. */
        public enum State {
            HIDDEN,
            VISIBLE,
            DISMISSING
        }

        private State state = State.HIDDEN;
        private long generation = 0L;

        /**
         * Transitions to {@link State#VISIBLE} if not already visible.
         *
         * @return {@code true} if the card transitioned into {@link State#VISIBLE}.
         */
        public boolean show() {
            if (state == State.VISIBLE) {
                return false;
            }
            generation++;
            state = State.VISIBLE;
            return true;
        }

        /**
         * Requests a cancel dismissal if the card is currently visible.
         *
         * @return {@code true} exactly once per presentation when cancellation should run.
         */
        public boolean requestCancel() {
            if (state != State.VISIBLE) {
                return false;
            }
            state = State.DISMISSING;
            return true;
        }

        /**
         * Requests confirmation if the card is currently visible.
         *
         * @return {@code true} exactly once per presentation when disconnect should execute.
         */
        public boolean requestConfirm() {
            if (state != State.VISIBLE) {
                return false;
            }
            state = State.DISMISSING;
            return true;
        }

        /**
         * Completes an animated dismissal only if the generation still matches the active cycle.
         *
         * @param expectedGeneration Generation captured when the exit animation started.
         * @return {@code true} if the state moved to {@link State#HIDDEN}.
         */
        public boolean onDismissAnimationEnd(long expectedGeneration) {
            if (state != State.DISMISSING || generation != expectedGeneration) {
                return false;
            }
            state = State.HIDDEN;
            return true;
        }

        /**
         * Immediately resets the state machine to {@link State#HIDDEN} without invoking callbacks.
         *
         * @return {@code true} if the card was visible or animating out before reset.
         */
        public boolean dismissImmediately() {
            if (state == State.HIDDEN) {
                return false;
            }
            generation++;
            state = State.HIDDEN;
            return true;
        }

        /**
         * Returns the current internal state.
         */
        public State getState() {
            return state;
        }

        /**
         * Returns {@code true} while the card is actively visible and accepting input.
         */
        public boolean isVisible() {
            return state == State.VISIBLE;
        }

        /**
         * Returns {@code true} while the card is visible or playing its exit animation.
         */
        public boolean isShowingOrAnimating() {
            return state != State.HIDDEN;
        }

        /**
         * Returns the monotonically increasing presentation generation.
         */
        public long getGeneration() {
            return generation;
        }
    }

    private static final int COLOR_SCRIM = 0x6B000000;
    private static final int COLOR_CARD_BG = 0xF20E1513;
    private static final int COLOR_CARD_BORDER = 0x29FFFFFF;       // rgba(255,255,255,0.16)
    private static final int COLOR_BADGE_BG = 0x24F87171;          // rgba(248,113,113,0.14)
    private static final int COLOR_BADGE_BORDER = 0x52F87171;      // rgba(248,113,113,0.32)
    private static final int COLOR_CORAL = 0xFFF87171;
    private static final int COLOR_TITLE = 0xFFEBF2EC;
    private static final int COLOR_SUBTITLE = 0xFF9EB0A3;

    private static final int COLOR_CANCEL_BG = 0x14FFFFFF;         // rgba(255,255,255,0.08)
    private static final int COLOR_CANCEL_BG_PRESSED = 0x26FFFFFF; // rgba(255,255,255,0.15)
    private static final int COLOR_CANCEL_BORDER = 0x24FFFFFF;     // rgba(255,255,255,0.14)
    private static final int COLOR_CANCEL_BORDER_PRESSED = 0x3DFFFFFF;

    private static final int COLOR_CONFIRM_BG = 0x38F87171;        // rgba(248,113,113,0.22)
    private static final int COLOR_CONFIRM_BG_PRESSED = 0x54F87171;// rgba(248,113,113,0.33)
    private static final int COLOR_CONFIRM_BORDER = 0x73F87171;    // rgba(248,113,113,0.45)
    private static final int COLOR_CONFIRM_BORDER_PRESSED = 0xA6F87171;
    private static final int COLOR_CONFIRM_TEXT = 0xFFFFE4E4;

    private static final long SCRIM_ENTER_MS = 200L;
    private static final long CARD_ENTER_MS = 220L;
    private static final long EXIT_ANIM_MS = 140L;

    private static final float MAX_CARD_WIDTH_DP = 320f;
    private static final float HORIZONTAL_MARGIN_DP = 24f;

    private final ConfirmCardState state = new ConfirmCardState();
    private final View scrimView;
    private final LinearLayout cardContainer;
    private final TextView cancelButton;
    private final TextView confirmButton;

    private Callbacks callbacks;
    private int statusBarTopInset = 0;
    private int bottomInset = 0;

    /**
     * Constructs a new dark emerald glass disconnect confirmation overlay.
     *
     * @param context Hosting activity context.
     */
    public StreamDisconnectConfirmOverlay(Context context) {
        super(context);
        setVisibility(GONE);
        setClickable(true);
        setFocusable(false);

        // 1. Fullscreen dark scrim (tap outside cancels smoothly)
        scrimView = new View(context);
        scrimView.setBackgroundColor(COLOR_SCRIM);
        scrimView.setClickable(true);
        scrimView.setFocusable(false);
        scrimView.setContentDescription(context.getString(R.string.sl_cancel));
        scrimView.setOnClickListener(v -> cancelAnimated());
        addView(scrimView, new FrameLayout.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));

        // 2. Centered dark emerald glass micro-card
        cardContainer = new LinearLayout(context);
        cardContainer.setOrientation(LinearLayout.VERTICAL);
        cardContainer.setGravity(Gravity.CENTER_HORIZONTAL);
        cardContainer.setClickable(true);
        cardContainer.setFocusable(false);
        cardContainer.setPadding(dp(22), dp(24), dp(22), dp(20));
        cardContainer.setBackground(SideLanternTheme.roundedRectBordered(
                COLOR_CARD_BG, COLOR_CARD_BORDER, Math.max(1, dp(1)), dp(22)));
        cardContainer.setElevation(dp(20));
        cardContainer.setClipToOutline(true);
        cardContainer.setClipChildren(false);
        cardContainer.setClipToPadding(false);
        addView(cardContainer, new FrameLayout.LayoutParams(
                dp(MAX_CARD_WIDTH_DP), LayoutParams.WRAP_CONTENT, Gravity.CENTER));

        // 3. Top coral-red glowing power icon circular badge
        FrameLayout badgeContainer = new FrameLayout(context);
        badgeContainer.setBackground(createBadgeDrawable());
        PowerIconView powerIcon = new PowerIconView(context, COLOR_CORAL);
        FrameLayout.LayoutParams iconLp = new FrameLayout.LayoutParams(dp(22), dp(22), Gravity.CENTER);
        badgeContainer.addView(powerIcon, iconLp);

        LinearLayout.LayoutParams badgeLp = new LinearLayout.LayoutParams(dp(46), dp(46));
        badgeLp.bottomMargin = dp(14);
        cardContainer.addView(badgeContainer, badgeLp);

        // 4. Centered title
        TextView titleView = new TextView(context);
        titleView.setText(R.string.sl_radial_disconnect_title);
        titleView.setTextColor(COLOR_TITLE);
        titleView.setTextSize(16.5f);
        titleView.setTypeface(Typeface.create("sans-serif-medium", Typeface.BOLD));
        titleView.setGravity(Gravity.CENTER);
        titleView.setLineSpacing(0f, 1.15f);
        LinearLayout.LayoutParams titleLp = new LinearLayout.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
        titleLp.bottomMargin = dp(8);
        cardContainer.addView(titleView, titleLp);

        // 5. Centered subtitle
        TextView subtitleView = new TextView(context);
        subtitleView.setText(R.string.sl_radial_disconnect_message);
        subtitleView.setTextColor(COLOR_SUBTITLE);
        subtitleView.setTextSize(13f);
        subtitleView.setGravity(Gravity.CENTER);
        subtitleView.setLineSpacing(0f, 1.3f);
        LinearLayout.LayoutParams subtitleLp = new LinearLayout.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
        subtitleLp.bottomMargin = dp(22);
        cardContainer.addView(subtitleView, subtitleLp);

        // 6. Side-by-side equal-width pill buttons
        LinearLayout buttonRow = new LinearLayout(context);
        buttonRow.setOrientation(LinearLayout.HORIZONTAL);
        buttonRow.setGravity(Gravity.CENTER_VERTICAL);
        TvFocusHelper.allowChildFocusOverflow(buttonRow);

        int cancelId = View.generateViewId();
        int confirmId = View.generateViewId();

        cancelButton = buildActionButton(
                context,
                R.string.sl_cancel,
                COLOR_TITLE,
                Typeface.create("sans-serif-medium", Typeface.NORMAL),
                createPillBackground(
                        COLOR_CANCEL_BG,
                        COLOR_CANCEL_BG_PRESSED,
                        COLOR_CANCEL_BORDER,
                        COLOR_CANCEL_BORDER_PRESSED));
        cancelButton.setId(cancelId);
        cancelButton.setOnClickListener(v -> cancelAnimated());

        confirmButton = buildActionButton(
                context,
                R.string.sl_radial_disconnect_confirm,
                COLOR_CONFIRM_TEXT,
                Typeface.create("sans-serif-medium", Typeface.BOLD),
                createPillBackground(
                        COLOR_CONFIRM_BG,
                        COLOR_CONFIRM_BG_PRESSED,
                        COLOR_CONFIRM_BORDER,
                        COLOR_CONFIRM_BORDER_PRESSED));
        confirmButton.setId(confirmId);
        confirmButton.setOnClickListener(v -> confirmAndDisconnect());

        // Trap D-pad navigation cleanly between the two actions
        cancelButton.setNextFocusLeftId(cancelId);
        cancelButton.setNextFocusRightId(confirmId);
        cancelButton.setNextFocusUpId(cancelId);
        cancelButton.setNextFocusDownId(cancelId);

        confirmButton.setNextFocusLeftId(cancelId);
        confirmButton.setNextFocusRightId(confirmId);
        confirmButton.setNextFocusUpId(confirmId);
        confirmButton.setNextFocusDownId(confirmId);

        TvFocusHelper.applyFocusRing(cancelButton, 13f);
        TvFocusHelper.applyFocusRing(confirmButton, 13f);

        LinearLayout.LayoutParams cancelLp = new LinearLayout.LayoutParams(0, dp(44), 1f);
        cancelLp.rightMargin = dp(5);
        buttonRow.addView(cancelButton, cancelLp);

        LinearLayout.LayoutParams confirmLp = new LinearLayout.LayoutParams(0, dp(44), 1f);
        confirmLp.leftMargin = dp(5);
        buttonRow.addView(confirmButton, confirmLp);

        cardContainer.addView(buttonRow, new LinearLayout.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));
    }

    /**
     * Pure JVM-testable width computation keeping the card compact and centered across phone,
     * narrow portrait, landscape, and tablet viewports.
     *
     * @param parentWidthPx Current container width in pixels.
     * @param maxWidthPx Maximum preferred card width in pixels.
     * @param horizontalMarginPx Minimum margin reserved on each side in pixels.
     * @return Clamped card width in pixels.
     */
    public static int computeCardWidthPx(int parentWidthPx,
                                         int maxWidthPx,
                                         int horizontalMarginPx) {
        int available = Math.max(0, parentWidthPx - Math.max(0, horizontalMarginPx) * 2);
        return Math.min(Math.max(0, maxWidthPx), available);
    }

    /**
     * Pure JVM-testable key routing policy while the disconnect confirmation card is visible.
     *
     * @param cardVisible Whether the confirmation card is currently visible.
     * @param keyCode Android {@link KeyEvent} key code.
     * @param action Android {@link KeyEvent} action ({@code ACTION_DOWN} / {@code ACTION_UP}).
     * @param repeatCount Key repeat count.
     * @return Routing decision for the event.
     */
    public static OverlayKeyAction resolveKeyAction(boolean cardVisible,
                                                    int keyCode,
                                                    int action,
                                                    int repeatCount) {
        if (!cardVisible) {
            return OverlayKeyAction.PASSTHROUGH_TO_STREAM;
        }
        if (keyCode == KeyEvent.KEYCODE_BACK
                || keyCode == KeyEvent.KEYCODE_ESCAPE
                || keyCode == KeyEvent.KEYCODE_BUTTON_B) {
            if (action == KeyEvent.ACTION_DOWN) {
                return repeatCount == 0
                        ? OverlayKeyAction.DISMISS_CANCEL
                        : OverlayKeyAction.CONSUME_NOOP;
            }
            return OverlayKeyAction.CONSUME_NOOP;
        }
        switch (keyCode) {
            case KeyEvent.KEYCODE_DPAD_LEFT:
            case KeyEvent.KEYCODE_DPAD_RIGHT:
            case KeyEvent.KEYCODE_DPAD_UP:
            case KeyEvent.KEYCODE_DPAD_DOWN:
            case KeyEvent.KEYCODE_DPAD_CENTER:
            case KeyEvent.KEYCODE_ENTER:
            case KeyEvent.KEYCODE_NUMPAD_ENTER:
            case KeyEvent.KEYCODE_TAB:
            case KeyEvent.KEYCODE_VOLUME_UP:
            case KeyEvent.KEYCODE_VOLUME_DOWN:
            case KeyEvent.KEYCODE_VOLUME_MUTE:
                return OverlayKeyAction.PASSTHROUGH_TO_UI;
            default:
                return OverlayKeyAction.CONSUME_NOOP;
        }
    }

    /**
     * Installs callbacks for confirm and cancel events.
     *
     * @param callbacks Callback receiver, or {@code null} to clear.
     */
    public void setCallbacks(Callbacks callbacks) {
        this.callbacks = callbacks;
    }

    /**
     * Returns {@code true} when the confirmation card is actively visible.
     */
    public boolean isOpen() {
        return state.isVisible() && getVisibility() == VISIBLE;
    }

    /**
     * Presents the confirmation card with a damped scale-and-fade entrance animation.
     * Repeated calls while already visible are ignored idempotently.
     */
    public void show() {
        if (!state.show()) {
            return;
        }
        updateCardLayout();
        setVisibility(VISIBLE);
        bringToFront();

        scrimView.animate().cancel();
        cardContainer.animate().cancel();
        scrimView.setAlpha(0f);
        cardContainer.setAlpha(0f);
        cardContainer.setScaleX(0.90f);
        cardContainer.setScaleY(0.90f);

        scrimView.animate()
                .alpha(1f)
                .setDuration(SCRIM_ENTER_MS)
                .setInterpolator(new DecelerateInterpolator())
                .start();
        cardContainer.animate()
                .alpha(1f)
                .scaleX(1f)
                .scaleY(1f)
                .setDuration(CARD_ENTER_MS)
                .setInterpolator(new OvershootInterpolator(0.75f))
                .start();

        // Default D-pad/TV focus to Cancel so accidental presses never drop an active stream.
        post(() -> {
            if (isOpen()) {
                TvFocusHelper.requestInitialTvFocus(cardContainer, cancelButton);
            }
        });
    }

    /**
     * Smoothly cancels and hides the confirmation card, invoking {@link Callbacks#onCancel()} once.
     */
    public void cancelAnimated() {
        if (!state.requestCancel()) {
            return;
        }
        clearButtonFocus();
        startExitAnimation(state.getGeneration());
        if (callbacks != null) {
            callbacks.onCancel();
        }
    }

    /**
     * Immediately closes the card and invokes {@link Callbacks#onConfirmDisconnect()} once.
     */
    public void confirmAndDisconnect() {
        if (!state.requestConfirm()) {
            return;
        }
        clearButtonFocus();
        scrimView.animate().cancel();
        cardContainer.animate().cancel();
        state.dismissImmediately();
        setVisibility(GONE);
        resetCardTransforms();
        if (callbacks != null) {
            callbacks.onConfirmDisconnect();
        }
    }

    /**
     * Immediately hides the card without invoking callbacks (used during teardown/relaunch).
     */
    public void dismissImmediately() {
        scrimView.animate().cancel();
        cardContainer.animate().cancel();
        clearButtonFocus();
        state.dismissImmediately();
        setVisibility(GONE);
        resetCardTransforms();
    }

    /**
     * Recomputes the centered card width and safe-area vertical offset.
     */
    public void updateCardLayout() {
        int parentW = getWidth();
        int parentH = getHeight();
        if (parentW <= 0 || parentH <= 0) {
            parentW = getResources().getDisplayMetrics().widthPixels;
            parentH = getResources().getDisplayMetrics().heightPixels;
        }
        int cardW = computeCardWidthPx(
                parentW,
                dp(MAX_CARD_WIDTH_DP),
                dp(HORIZONTAL_MARGIN_DP));
        FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) cardContainer.getLayoutParams();
        lp.width = cardW;
        lp.height = LayoutParams.WRAP_CONTENT;
        lp.gravity = Gravity.CENTER;
        lp.topMargin = statusBarTopInset / 2;
        lp.bottomMargin = bottomInset / 2;
        cardContainer.setLayoutParams(lp);
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        if (w > 0 && h > 0 && state.isShowingOrAnimating()) {
            post(this::updateCardLayout);
        }
    }

    @Override
    public WindowInsets onApplyWindowInsets(WindowInsets insets) {
        int top = 0;
        int bottom = 0;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            top = insets.getInsets(WindowInsets.Type.statusBars() | WindowInsets.Type.displayCutout()).top;
            bottom = insets.getInsets(WindowInsets.Type.navigationBars()).bottom;
        } else {
            top = insets.getStableInsetTop();
            bottom = insets.getStableInsetBottom();
        }
        if (top != statusBarTopInset || bottom != bottomInset) {
            statusBarTopInset = top;
            bottomInset = bottom;
            if (state.isShowingOrAnimating()) {
                updateCardLayout();
            }
        }
        return super.onApplyWindowInsets(insets);
    }

    @SuppressLint("ClickableViewAccessibility")
    @Override
    public boolean onTouchEvent(MotionEvent event) {
        // Consume stray touches while visible or fading out so nothing hits the stream beneath.
        return state.isShowingOrAnimating() || super.onTouchEvent(event);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (!state.isShowingOrAnimating()) {
            return super.dispatchKeyEvent(event);
        }
        if (event.getAction() == KeyEvent.ACTION_DOWN
                && (event.getKeyCode() == KeyEvent.KEYCODE_DPAD_LEFT
                || event.getKeyCode() == KeyEvent.KEYCODE_DPAD_RIGHT)
                && cardContainer.findFocus() == null) {
            cancelButton.requestFocus();
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    private void startExitAnimation(final long generation) {
        scrimView.animate().cancel();
        cardContainer.animate().cancel();
        scrimView.animate()
                .alpha(0f)
                .setDuration(EXIT_ANIM_MS)
                .setInterpolator(new AccelerateInterpolator())
                .start();
        cardContainer.animate()
                .alpha(0f)
                .scaleX(0.94f)
                .scaleY(0.94f)
                .setDuration(EXIT_ANIM_MS)
                .setInterpolator(new AccelerateInterpolator())
                .withEndAction(() -> {
                    if (state.onDismissAnimationEnd(generation)) {
                        setVisibility(GONE);
                        resetCardTransforms();
                    }
                })
                .start();
    }

    private void resetCardTransforms() {
        scrimView.setAlpha(1f);
        cardContainer.setAlpha(1f);
        cardContainer.setScaleX(1f);
        cardContainer.setScaleY(1f);
    }

    private void clearButtonFocus() {
        View focused = findFocus();
        if (focused != null) {
            focused.clearFocus();
        }
        clearFocus();
    }

    private TextView buildActionButton(Context context,
                                       int textResId,
                                       int textColor,
                                       Typeface typeface,
                                       StateListDrawable background) {
        TextView btn = new TextView(context);
        btn.setText(textResId);
        btn.setTextColor(textColor);
        btn.setTextSize(14f);
        btn.setTypeface(typeface);
        btn.setGravity(Gravity.CENTER);
        btn.setSingleLine(true);
        btn.setEllipsize(TextUtils.TruncateAt.END);
        btn.setPadding(dp(12), 0, dp(12), 0);
        btn.setClickable(true);
        btn.setBackground(background);
        return btn;
    }

    private GradientDrawable createBadgeDrawable() {
        GradientDrawable badge = new GradientDrawable();
        badge.setShape(GradientDrawable.OVAL);
        badge.setColor(COLOR_BADGE_BG);
        badge.setStroke(Math.max(1, dp(1)), COLOR_BADGE_BORDER);
        return badge;
    }

    private StateListDrawable createPillBackground(int normalFill,
                                                   int pressedFill,
                                                   int normalStroke,
                                                   int pressedStroke) {
        int strokePx = Math.max(1, dp(1));
        float radiusPx = dp(13);
        StateListDrawable states = new StateListDrawable();
        states.addState(
                new int[]{android.R.attr.state_pressed},
                SideLanternTheme.roundedRectBordered(pressedFill, pressedStroke, strokePx, radiusPx));
        states.addState(
                StateSet.WILD_CARD,
                SideLanternTheme.roundedRectBordered(normalFill, normalStroke, strokePx, radiusPx));
        return states;
    }

    private int dp(float value) {
        return SideLanternTheme.dp(getContext(), value);
    }

    /**
     * Crisp vector power glyph matching {@link StreamRadialMenuOverlay}'s power icon geometry.
     */
    private static final class PowerIconView extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF arcBounds = new RectF();

        PowerIconView(Context context, int color) {
            super(context);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeCap(Paint.Cap.ROUND);
            paint.setStrokeJoin(Paint.Join.ROUND);
            paint.setColor(color);
            paint.setStrokeWidth(Math.max(2f, SideLanternTheme.dp(context, 2f)));
        }

        @Override
        protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            float w = getWidth();
            float h = getHeight();
            float s = Math.min(w, h);
            float cx = w * 0.5f;
            float cy = h * 0.5f;
            float r = s * 0.34f;
            arcBounds.set(cx - r, cy - r, cx + r, cy + r);
            canvas.drawArc(arcBounds, -55f, 290f, false, paint);
            canvas.drawLine(cx, cy - s * 0.42f, cx, cy - s * 0.05f, paint);
        }
    }
}
