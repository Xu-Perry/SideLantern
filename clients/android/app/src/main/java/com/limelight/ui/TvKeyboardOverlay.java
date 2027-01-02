package com.limelight.ui;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.limelight.R;
import com.limelight.binding.input.KeyboardShortcut;
import com.limelight.nvstream.input.ControllerPacket;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Lightweight half-screen on-screen keyboard overlay built for Android TV.
 *
 * <p>Occupies only the lower half of the display so the host game / Windows sign-in field stays
 * fully visible above it. Navigates natively via TV remote D-pad, Bluetooth/USB gamepads (D-pad
 * or left analog stick), or USB mouse clicks, and provides a one-click fallback to the system IME
 * when CJK/voice input is needed.
 */
public class TvKeyboardOverlay extends FrameLayout {

    public interface Callbacks {
        void onSendText(String text);
        void onSendVirtualKey(int vk, int modifiers);
        void onSwitchToSystemIme();
        void onDismissed();
    }

    private static final float STICK_DEADZONE = 0.55f;
    private static final float LT_PRESS_THRESHOLD = 0.35f;
    private static final long REPEAT_INITIAL_DELAY_MS = 320L;
    private static final long REPEAT_INTERVAL_MS = 105L;
    private static final long PRESS_FLASH_MS = 90L;

    private static final String[] CANDIDATE_KEY_BADGES = new String[]{"A", "X", "B", "Y"};

    private static final int DIR_NONE = 0;
    private static final int DIR_UP = 1;
    private static final int DIR_DOWN = 2;
    private static final int DIR_LEFT = 3;
    private static final int DIR_RIGHT = 4;

    private final TvKeyboardModel model = new TvKeyboardModel(false);
    private final TvKeyboardSoundPlayer soundPlayer;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final ExecutorService pinyinLoaderExecutor;
    private final LinearLayout cardContainer;
    private final TextView titleView;
    private final TextView shiftBadgeView;
    private final TextView hintView;
    private final LinearLayout candidateBarRow;
    private final TextView pinyinCompositionView;
    private final TextView pinyinEmptyHintView;
    private final LinearLayout candidateSlotsRow;
    private final LinearLayout[] candidateSlotContainers = new LinearLayout[TvPinyinEngine.PAGE_SIZE];
    private final TextView[] candidateBadgeViews = new TextView[TvPinyinEngine.PAGE_SIZE];
    private final TextView[] candidateWordViews = new TextView[TvPinyinEngine.PAGE_SIZE];
    private final LinearLayout candidatePagerGroup;
    private final TextView candidatePrevBtn;
    private final TextView candidatePageIndicator;
    private final TextView candidateNextBtn;
    private final LinearLayout rowsContainer;
    private final List<List<TextView>> keyViews = new ArrayList<>();

    private volatile TvPinyinEngine pinyinEngine;
    private final StringBuilder pinyinBuffer = new StringBuilder();
    private List<TvPinyinEngine.Candidate> pinyinCandidates = Collections.emptyList();
    private int pinyinPageIndex = 0;
    private boolean leftTriggerHeld = false;
    private boolean leftTriggerAxisHeld = false;
    private boolean leftTriggerKeyHeld = false;

    private Callbacks callbacks;
    private boolean flipFaceButtons = false;
    private long openedAtUptimeMs = 0L;
    private boolean selectHeldAfterOpen = false;
    private TvKeyboardModel.Page renderedPage = TvKeyboardModel.Page.ALPHA;

    // Analog stick / USB gamepad repeat state
    private int activeStickDir = DIR_NONE;
    private int lastUsbButtons = 0;
    private boolean usbReadyForButtons = false;

    // Transient press flash highlight
    private int flashRow = -1;
    private int flashCol = -1;
    private final Runnable clearFlashRunnable = () -> {
        flashRow = -1;
        flashCol = -1;
        refreshKeyStyles();
    };

    private final Runnable stickRepeatRunnable = new Runnable() {
        @Override
        public void run() {
            if (!isOpen() || activeStickDir == DIR_NONE) {
                return;
            }
            stepDirection(activeStickDir);
            mainHandler.postDelayed(this, REPEAT_INTERVAL_MS);
        }
    };

    public TvKeyboardOverlay(Context context) {
        super(context);
        this.soundPlayer = new TvKeyboardSoundPlayer(context);
        this.pinyinLoaderExecutor = Executors.newSingleThreadExecutor(r -> {
            Thread t = new Thread(r, "SideLantern-TvPinyinDict");
            t.setDaemon(true);
            return t;
        });
        final Context appCtx = context.getApplicationContext();
        this.pinyinLoaderExecutor.execute(() -> {
            TvPinyinEngine loaded = TvPinyinEngine.loadFromAssets(appCtx);
            pinyinEngine = loaded;
            mainHandler.post(() -> {
                if (pinyinBuffer.length() > 0) {
                    refreshPinyinCandidates();
                }
            });
        });
        setVisibility(GONE);
        setClickable(true);
        setFocusable(false);
        setFocusableInTouchMode(false);

        // Upper dismiss mask so mouse users can tap outside the keyboard card
        View dismissMask = new View(context);
        dismissMask.setBackgroundColor(0x01000000);
        dismissMask.setClickable(true);
        dismissMask.setFocusable(false);
        dismissMask.setFocusableInTouchMode(false);
        dismissMask.setOnClickListener(v -> dismiss());
        addView(dismissMask, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // Bottom-anchored glass keyboard card
        cardContainer = new LinearLayout(context);
        cardContainer.setOrientation(LinearLayout.VERTICAL);
        cardContainer.setClickable(true);
        cardContainer.setFocusable(false);
        cardContainer.setFocusableInTouchMode(false);
        cardContainer.setPadding(dp(14), dp(10), dp(14), dp(12));
        cardContainer.setBackground(SideLanternTheme.roundedRectBordered(
                0xEC101613, 0xFF283A32, dp(1), dp(16)));
        cardContainer.setElevation(dp(12));
        TvFocusHelper.allowChildFocusOverflow(cardContainer);

        FrameLayout.LayoutParams cardLp = new FrameLayout.LayoutParams(
                dp(880), ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        cardLp.bottomMargin = dp(18);
        addView(cardContainer, cardLp);

        // Compact header strip: title + shift status badge + gamepad hints
        LinearLayout headerRow = new LinearLayout(context);
        headerRow.setOrientation(LinearLayout.HORIZONTAL);
        headerRow.setGravity(Gravity.CENTER_VERTICAL);
        headerRow.setPadding(dp(4), 0, dp(4), dp(8));

        titleView = new TextView(context);
        titleView.setText(R.string.sl_tv_kb_title);
        titleView.setTextColor(0xFFEAF2EE);
        titleView.setTextSize(13);
        titleView.setTypeface(null, Typeface.BOLD);
        headerRow.addView(titleView, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        shiftBadgeView = new TextView(context);
        shiftBadgeView.setTextSize(11);
        shiftBadgeView.setTypeface(null, Typeface.BOLD);
        shiftBadgeView.setPadding(dp(7), dp(2), dp(7), dp(2));
        shiftBadgeView.setVisibility(GONE);
        LinearLayout.LayoutParams badgeLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        badgeLp.leftMargin = dp(8);
        headerRow.addView(shiftBadgeView, badgeLp);

        hintView = new TextView(context);
        hintView.setText(R.string.sl_tv_kb_gamepad_hints);
        hintView.setTextColor(0xFF9EB0A6);
        hintView.setTextSize(11);
        hintView.setGravity(Gravity.END);
        hintView.setMaxLines(1);
        hintView.setEllipsize(TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams hintLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        hintLp.leftMargin = dp(12);
        headerRow.addView(hintView, hintLp);

        cardContainer.addView(headerRow, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // Inline Pinyin candidate strip (4 slots: LT+A/X/B/Y pick, LT+L1/R1 page)
        candidateBarRow = new LinearLayout(context);
        candidateBarRow.setOrientation(LinearLayout.HORIZONTAL);
        candidateBarRow.setGravity(Gravity.CENTER_VERTICAL);
        candidateBarRow.setPadding(dp(8), dp(5), dp(8), dp(5));
        candidateBarRow.setBackground(SideLanternTheme.roundedRectBordered(
                0xFF141E19, 0xFF283A32, dp(1), dp(10)));
        candidateBarRow.setVisibility(GONE);

        pinyinCompositionView = new TextView(context);
        pinyinCompositionView.setTextColor(SideLanternTheme.ACCENT_PINE_DARK);
        pinyinCompositionView.setTextSize(14);
        pinyinCompositionView.setTypeface(null, Typeface.BOLD);
        pinyinCompositionView.setSingleLine(true);
        pinyinCompositionView.setEllipsize(TextUtils.TruncateAt.START);
        pinyinCompositionView.setPadding(dp(6), dp(2), dp(10), dp(2));
        pinyinCompositionView.setMinWidth(dp(72));
        candidateBarRow.addView(pinyinCompositionView, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        pinyinEmptyHintView = new TextView(context);
        pinyinEmptyHintView.setText(R.string.sl_tv_kb_pinyin_empty_hint);
        pinyinEmptyHintView.setTextColor(0xFF9EB0A6);
        pinyinEmptyHintView.setTextSize(12);
        pinyinEmptyHintView.setSingleLine(true);
        pinyinEmptyHintView.setEllipsize(TextUtils.TruncateAt.END);
        candidateBarRow.addView(pinyinEmptyHintView, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        candidateSlotsRow = new LinearLayout(context);
        candidateSlotsRow.setOrientation(LinearLayout.HORIZONTAL);
        candidateSlotsRow.setGravity(Gravity.CENTER_VERTICAL);
        candidateSlotsRow.setVisibility(GONE);
        for (int i = 0; i < TvPinyinEngine.PAGE_SIZE; i++) {
            final int slotIdx = i;
            LinearLayout slot = new LinearLayout(context);
            slot.setOrientation(LinearLayout.HORIZONTAL);
            slot.setGravity(Gravity.CENTER_VERTICAL);
            slot.setPadding(dp(8), dp(4), dp(8), dp(4));
            slot.setClickable(true);
            slot.setFocusable(false);
            slot.setFocusableInTouchMode(false);
            slot.setOnClickListener(v -> selectPinyinCandidate(slotIdx));

            TextView badge = new TextView(context);
            badge.setText(CANDIDATE_KEY_BADGES[i]);
            badge.setTextSize(11);
            badge.setTypeface(null, Typeface.BOLD);
            badge.setGravity(Gravity.CENTER);
            badge.setMinWidth(dp(20));
            badge.setPadding(dp(5), dp(1), dp(5), dp(1));
            slot.addView(badge, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

            TextView word = new TextView(context);
            word.setTextSize(15);
            word.setTypeface(null, Typeface.BOLD);
            word.setSingleLine(true);
            word.setEllipsize(TextUtils.TruncateAt.END);
            LinearLayout.LayoutParams wordLp = new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            wordLp.leftMargin = dp(7);
            slot.addView(word, wordLp);

            LinearLayout.LayoutParams slotLp = new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            if (i > 0) {
                slotLp.leftMargin = dp(6);
            }
            candidateSlotsRow.addView(slot, slotLp);
            candidateSlotContainers[i] = slot;
            candidateBadgeViews[i] = badge;
            candidateWordViews[i] = word;
        }
        candidateBarRow.addView(candidateSlotsRow, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        candidatePagerGroup = new LinearLayout(context);
        candidatePagerGroup.setOrientation(LinearLayout.HORIZONTAL);
        candidatePagerGroup.setGravity(Gravity.CENTER_VERTICAL);
        candidatePagerGroup.setVisibility(GONE);

        candidatePrevBtn = makePagerButton("◀", () -> stepPinyinPage(-1));
        candidatePageIndicator = new TextView(context);
        candidatePageIndicator.setTextColor(0xFF9EB0A6);
        candidatePageIndicator.setTextSize(11);
        candidatePageIndicator.setPadding(dp(6), 0, dp(6), 0);
        candidateNextBtn = makePagerButton("▶", () -> stepPinyinPage(1));

        candidatePagerGroup.addView(candidatePrevBtn);
        candidatePagerGroup.addView(candidatePageIndicator);
        candidatePagerGroup.addView(candidateNextBtn);
        LinearLayout.LayoutParams pagerLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        pagerLp.leftMargin = dp(8);
        candidateBarRow.addView(candidatePagerGroup, pagerLp);

        LinearLayout.LayoutParams candBarLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        candBarLp.bottomMargin = dp(7);
        cardContainer.addView(candidateBarRow, candBarLp);

        rowsContainer = new LinearLayout(context);
        rowsContainer.setOrientation(LinearLayout.VERTICAL);
        TvFocusHelper.allowChildFocusOverflow(rowsContainer);
        cardContainer.addView(rowsContainer, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        rebuildRows();
    }

    public void setCallbacks(Callbacks callbacks) {
        this.callbacks = callbacks;
    }

    public void setHostPlatform(String hostPlatform) {
        boolean macOs = KeyboardShortcut.isMacOsHost(hostPlatform);
        if (model.isMacOsHost() != macOs) {
            model.setMacOsHost(macOs);
            rebuildRows();
        }
    }

    public void setFlipFaceButtons(boolean flipFaceButtons) {
        this.flipFaceButtons = flipFaceButtons;
    }

    public void setDockPosition(TvKeyboardModel.DockPosition position) {
        if (position != null && model.getDockPosition() != position) {
            model.setDockPosition(position);
            updateCardSize();
            refreshKeyLabelsAndStyles();
        }
    }

    public boolean isOpen() {
        return getVisibility() == VISIBLE;
    }

    public void open() {
        stopStickRepeat();
        mainHandler.removeCallbacks(clearFlashRunnable);
        flashRow = -1;
        flashCol = -1;
        openedAtUptimeMs = SystemClock.uptimeMillis();
        selectHeldAfterOpen = false;
        leftTriggerHeld = false;
        leftTriggerAxisHeld = false;
        leftTriggerKeyHeld = false;
        lastUsbButtons = 0;
        usbReadyForButtons = false;
        clearPinyinBuffer();

        model.resetForOpen();
        updateCardSize();
        rebuildRows();
        refreshCandidateBar();
        setVisibility(VISIBLE);
        bringToFront();
        soundPlayer.play(TvKeyboardSoundPlayer.Cue.OPEN);
    }

    public void dismiss() {
        dismissInternal(true);
    }

    /**
     * Dismisses the overlay without firing {@link Callbacks#onDismissed()} when transitioning
     * straight into the system IME fallback.
     */
    public void dismissSilently() {
        dismissInternal(false);
    }

    private void dismissInternal(boolean notify) {
        stopStickRepeat();
        mainHandler.removeCallbacks(clearFlashRunnable);
        flashRow = -1;
        flashCol = -1;
        selectHeldAfterOpen = false;
        leftTriggerHeld = false;
        leftTriggerAxisHeld = false;
        leftTriggerKeyHeld = false;
        lastUsbButtons = 0;
        usbReadyForButtons = false;
        clearPinyinBuffer();
        if (getVisibility() != GONE) {
            setVisibility(GONE);
            if (notify) {
                soundPlayer.play(TvKeyboardSoundPlayer.Cue.CLOSE);
                if (callbacks != null) {
                    callbacks.onDismissed();
                }
            }
        }
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        if (w > 0 && h > 0) {
            post(this::updateCardSize);
        }
    }

    @Override
    protected void onDetachedFromWindow() {
        super.onDetachedFromWindow();
        stopStickRepeat();
        mainHandler.removeCallbacks(clearFlashRunnable);
        soundPlayer.release();
        pinyinLoaderExecutor.shutdownNow();
    }

    private void updateCardSize() {
        int parentW = getWidth();
        int parentH = getHeight();
        int targetW = dp(880);
        int edgeMargin = dp(18);
        if (parentW > 0 && parentH > 0) {
            targetW = Math.min(dp(920), Math.max(dp(560), (int) (parentW * 0.90f)));
            if (targetW > parentW - dp(24)) {
                targetW = Math.max(dp(320), parentW - dp(24));
            }
            edgeMargin = Math.max(dp(12), Math.min(dp(24), (int) (parentH * 0.03f)));
        }
        boolean dockTop = model.getDockPosition() == TvKeyboardModel.DockPosition.TOP;
        int targetGravity = (dockTop ? Gravity.TOP : Gravity.BOTTOM) | Gravity.CENTER_HORIZONTAL;
        int topMargin = dockTop ? edgeMargin : 0;
        int bottomMargin = dockTop ? 0 : edgeMargin;

        FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) cardContainer.getLayoutParams();
        if (lp.width != targetW
                || lp.gravity != targetGravity
                || lp.topMargin != topMargin
                || lp.bottomMargin != bottomMargin) {
            lp.width = targetW;
            lp.gravity = targetGravity;
            lp.topMargin = topMargin;
            lp.bottomMargin = bottomMargin;
            cardContainer.setLayoutParams(lp);
        }
    }

    /**
     * Handles KeyEvents while the TV keyboard overlay is open. Always consumes non-volume keys
     * so no remote or gamepad input leaks to the streamed PC.
     */
    public boolean handleKeyEvent(KeyEvent event) {
        if (!isOpen() || event == null) {
            return false;
        }
        int rawKeyCode = event.getKeyCode();
        if (rawKeyCode == KeyEvent.KEYCODE_VOLUME_UP
                || rawKeyCode == KeyEvent.KEYCODE_VOLUME_DOWN
                || rawKeyCode == KeyEvent.KEYCODE_VOLUME_MUTE) {
            return false;
        }

        boolean fromGamepad = isGamepadKeyEvent(event);
        int keyCode = normalizeGamepadKeyCode(rawKeyCode, fromGamepad);
        int action = event.getAction();

        // Ignore stale presses that started before the overlay opened (e.g., Select+X hold to open).
        if (TvKeyboardModel.shouldIgnoreStalePress(event.getDownTime(), openedAtUptimeMs)) {
            if (action == KeyEvent.ACTION_UP
                    && (keyCode == KeyEvent.KEYCODE_BUTTON_SELECT || keyCode == KeyEvent.KEYCODE_BACK)) {
                selectHeldAfterOpen = false;
            }
            return true;
        }

        if (action == KeyEvent.ACTION_UP) {
            if (keyCode == KeyEvent.KEYCODE_BUTTON_SELECT) {
                selectHeldAfterOpen = false;
            } else if (keyCode == KeyEvent.KEYCODE_BUTTON_L2) {
                leftTriggerKeyHeld = false;
                updateLeftTriggerState();
            }
            return true;
        }
        if (action != KeyEvent.ACTION_DOWN) {
            return true;
        }

        int repeat = event.getRepeatCount();

        if (keyCode == KeyEvent.KEYCODE_BUTTON_L2) {
            if (repeat == 0) {
                leftTriggerKeyHeld = true;
                updateLeftTriggerState();
            }
            return true;
        }

        // LT chord shortcuts for Pinyin candidate picking (LT + A/X/B/Y) and paging (LT + L1/R1)
        if (leftTriggerHeld && hasActivePinyinCandidates()) {
            switch (keyCode) {
                case KeyEvent.KEYCODE_BUTTON_A:
                    if (repeat == 0) selectPinyinCandidate(0);
                    return true;
                case KeyEvent.KEYCODE_BUTTON_X:
                    if (repeat == 0) selectPinyinCandidate(1);
                    return true;
                case KeyEvent.KEYCODE_BUTTON_B:
                    if (repeat == 0) selectPinyinCandidate(2);
                    return true;
                case KeyEvent.KEYCODE_BUTTON_Y:
                    if (repeat == 0) selectPinyinCandidate(3);
                    return true;
                case KeyEvent.KEYCODE_BUTTON_L1:
                    if (repeat == 0) stepPinyinPage(-1);
                    return true;
                case KeyEvent.KEYCODE_BUTTON_R1:
                    if (repeat == 0) stepPinyinPage(1);
                    return true;
                default:
                    break;
            }
        }

        switch (keyCode) {
            case KeyEvent.KEYCODE_DPAD_LEFT:
                stepDirection(DIR_LEFT);
                return true;
            case KeyEvent.KEYCODE_DPAD_RIGHT:
                stepDirection(DIR_RIGHT);
                return true;
            case KeyEvent.KEYCODE_DPAD_UP:
                stepDirection(DIR_UP);
                return true;
            case KeyEvent.KEYCODE_DPAD_DOWN:
                stepDirection(DIR_DOWN);
                return true;
            case KeyEvent.KEYCODE_DPAD_CENTER:
            case KeyEvent.KEYCODE_ENTER:
            case KeyEvent.KEYCODE_NUMPAD_ENTER:
            case KeyEvent.KEYCODE_BUTTON_A:
                if (repeat == 0) {
                    activateFocusedWithFeedback();
                }
                return true;
            case KeyEvent.KEYCODE_BUTTON_SELECT:
                if (repeat == 0) {
                    selectHeldAfterOpen = true;
                }
                return true;
            case KeyEvent.KEYCODE_BUTTON_X:
                if (selectHeldAfterOpen) {
                    if (repeat == 0) {
                        dismiss();
                    }
                } else if (hasPinyinBuffer()) {
                    backspacePinyinBuffer();
                } else {
                    soundPlayer.play(TvKeyboardSoundPlayer.Cue.BACKSPACE);
                    dispatchVirtualKey(TvKeyboardModel.VK_BACK, 0);
                }
                return true;
            case KeyEvent.KEYCODE_BUTTON_Y:
                if (repeat == 0) {
                    if (hasPinyinBuffer()) {
                        commitFirstCandidateOrRawPinyin();
                    } else {
                        soundPlayer.play(TvKeyboardSoundPlayer.Cue.TYPE);
                        dispatchVirtualKey(TvKeyboardModel.VK_SPACE, 0);
                    }
                }
                return true;
            case KeyEvent.KEYCODE_BUTTON_L1:
                if (repeat == 0) {
                    soundPlayer.play(TvKeyboardSoundPlayer.Cue.ACTION);
                    model.cycleShift();
                    refreshKeyLabelsAndStyles();
                }
                return true;
            case KeyEvent.KEYCODE_BUTTON_R1:
                if (repeat == 0) {
                    soundPlayer.play(TvKeyboardSoundPlayer.Cue.ACTION);
                    clearPinyinBuffer();
                    model.togglePage();
                    rebuildRows();
                    refreshCandidateBar();
                }
                return true;
            case KeyEvent.KEYCODE_BUTTON_START:
                if (repeat == 0) {
                    if (hasPinyinBuffer()) {
                        commitRawPinyinBuffer();
                    } else {
                        soundPlayer.play(TvKeyboardSoundPlayer.Cue.ACTION);
                        dispatchVirtualKey(TvKeyboardModel.VK_RETURN, 0);
                    }
                }
                return true;
            case KeyEvent.KEYCODE_BUTTON_B:
            case KeyEvent.KEYCODE_BACK:
            case KeyEvent.KEYCODE_ESCAPE:
            case KeyEvent.KEYCODE_MENU:
                if (repeat == 0) {
                    if (hasPinyinBuffer()) {
                        soundPlayer.play(TvKeyboardSoundPlayer.Cue.BACKSPACE);
                        clearPinyinBuffer();
                        refreshCandidateBar();
                    } else {
                        dismiss();
                    }
                }
                return true;
            default:
                // Consume all other keys while keyboard is open so nothing leaks to the host.
                return true;
        }
    }

    /**
     * Handles analog stick, LT trigger, and D-pad HAT MotionEvents from Bluetooth/system gamepads.
     */
    public boolean handleGenericMotionEvent(MotionEvent event) {
        if (!isOpen() || event == null) {
            return false;
        }
        int source = event.getSource();
        boolean isJoystick = (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD;
        if (!isJoystick) {
            return false;
        }
        if (event.getActionMasked() != MotionEvent.ACTION_MOVE) {
            return true;
        }

        float lt = Math.max(
                event.getAxisValue(MotionEvent.AXIS_LTRIGGER),
                event.getAxisValue(MotionEvent.AXIS_BRAKE));
        boolean nextAxisLt = lt >= LT_PRESS_THRESHOLD;
        if (nextAxisLt != leftTriggerAxisHeld) {
            leftTriggerAxisHeld = nextAxisLt;
            updateLeftTriggerState();
        }

        float hatX = event.getAxisValue(MotionEvent.AXIS_HAT_X);
        float hatY = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
        float stickX = event.getAxisValue(MotionEvent.AXIS_X);
        float stickY = event.getAxisValue(MotionEvent.AXIS_Y);

        float x = Math.abs(hatX) >= STICK_DEADZONE ? hatX : stickX;
        float y = Math.abs(hatY) >= STICK_DEADZONE ? hatY : stickY;
        updateStickDirection(resolveDirectionFromAxes(x, y));
        return true;
    }

    /**
     * Handles raw controller packets from the SideLantern USB gamepad driver while open.
     * Must be called on the main thread.
     */
    public void handleUsbGamepadState(int buttonFlags, float leftStickX, float leftStickY, float leftTrigger) {
        if (!isOpen()) {
            return;
        }

        // Wait until Select+X (used to open the keyboard) is released before accepting USB buttons.
        if (!usbReadyForButtons) {
            if ((buttonFlags & (ControllerPacket.BACK_FLAG | ControllerPacket.X_FLAG)) == 0) {
                usbReadyForButtons = true;
                lastUsbButtons = buttonFlags;
            }
            return;
        }

        boolean nextLt = leftTrigger >= LT_PRESS_THRESHOLD;
        if (nextLt != leftTriggerAxisHeld) {
            leftTriggerAxisHeld = nextLt;
            updateLeftTriggerState();
        }

        int pressed = buttonFlags & ~lastUsbButtons;
        lastUsbButtons = buttonFlags;

        boolean selectDown = (buttonFlags & ControllerPacket.BACK_FLAG) != 0;
        if (selectDown && (pressed & ControllerPacket.X_FLAG) != 0) {
            dismiss();
            return;
        }

        if (leftTriggerHeld && hasActivePinyinCandidates()) {
            if ((pressed & ControllerPacket.A_FLAG) != 0) {
                selectPinyinCandidate(0);
                return;
            }
            if ((pressed & ControllerPacket.X_FLAG) != 0) {
                selectPinyinCandidate(1);
                return;
            }
            if ((pressed & ControllerPacket.B_FLAG) != 0) {
                selectPinyinCandidate(2);
                return;
            }
            if ((pressed & ControllerPacket.Y_FLAG) != 0) {
                selectPinyinCandidate(3);
                return;
            }
            if ((pressed & ControllerPacket.LB_FLAG) != 0) {
                stepPinyinPage(-1);
                return;
            }
            if ((pressed & ControllerPacket.RB_FLAG) != 0) {
                stepPinyinPage(1);
                return;
            }
        }

        if ((pressed & ControllerPacket.B_FLAG) != 0) {
            if (hasPinyinBuffer()) {
                soundPlayer.play(TvKeyboardSoundPlayer.Cue.BACKSPACE);
                clearPinyinBuffer();
                refreshCandidateBar();
            } else {
                dismiss();
            }
            return;
        }
        if ((pressed & ControllerPacket.A_FLAG) != 0) {
            activateFocusedWithFeedback();
        }
        if ((pressed & ControllerPacket.X_FLAG) != 0) {
            if (hasPinyinBuffer()) {
                backspacePinyinBuffer();
            } else {
                soundPlayer.play(TvKeyboardSoundPlayer.Cue.BACKSPACE);
                dispatchVirtualKey(TvKeyboardModel.VK_BACK, 0);
            }
        }
        if ((pressed & ControllerPacket.Y_FLAG) != 0) {
            if (hasPinyinBuffer()) {
                commitFirstCandidateOrRawPinyin();
            } else {
                soundPlayer.play(TvKeyboardSoundPlayer.Cue.TYPE);
                dispatchVirtualKey(TvKeyboardModel.VK_SPACE, 0);
            }
        }
        if ((pressed & ControllerPacket.LB_FLAG) != 0) {
            soundPlayer.play(TvKeyboardSoundPlayer.Cue.ACTION);
            model.cycleShift();
            refreshKeyLabelsAndStyles();
        }
        if ((pressed & ControllerPacket.RB_FLAG) != 0) {
            soundPlayer.play(TvKeyboardSoundPlayer.Cue.ACTION);
            clearPinyinBuffer();
            model.togglePage();
            rebuildRows();
            refreshCandidateBar();
        }
        if ((pressed & ControllerPacket.PLAY_FLAG) != 0) {
            if (hasPinyinBuffer()) {
                commitRawPinyinBuffer();
            } else {
                soundPlayer.play(TvKeyboardSoundPlayer.Cue.ACTION);
                dispatchVirtualKey(TvKeyboardModel.VK_RETURN, 0);
            }
        }

        // D-pad or left stick navigation
        int dir = DIR_NONE;
        if ((buttonFlags & ControllerPacket.LEFT_FLAG) != 0) {
            dir = DIR_LEFT;
        } else if ((buttonFlags & ControllerPacket.RIGHT_FLAG) != 0) {
            dir = DIR_RIGHT;
        } else if ((buttonFlags & ControllerPacket.UP_FLAG) != 0) {
            dir = DIR_UP;
        } else if ((buttonFlags & ControllerPacket.DOWN_FLAG) != 0) {
            dir = DIR_DOWN;
        } else {
            dir = resolveDirectionFromAxes(leftStickX, leftStickY);
        }
        updateStickDirection(dir);
    }

    private int resolveDirectionFromAxes(float x, float y) {
        float absX = Math.abs(x);
        float absY = Math.abs(y);
        if (absX < STICK_DEADZONE && absY < STICK_DEADZONE) {
            return DIR_NONE;
        }
        if (absX >= absY) {
            return x < 0f ? DIR_LEFT : DIR_RIGHT;
        }
        return y < 0f ? DIR_UP : DIR_DOWN;
    }

    private void updateStickDirection(int nextDir) {
        if (nextDir == activeStickDir) {
            return;
        }
        stopStickRepeat();
        activeStickDir = nextDir;
        if (nextDir != DIR_NONE) {
            stepDirection(nextDir);
            mainHandler.postDelayed(stickRepeatRunnable, REPEAT_INITIAL_DELAY_MS);
        }
    }

    private void stopStickRepeat() {
        activeStickDir = DIR_NONE;
        mainHandler.removeCallbacks(stickRepeatRunnable);
    }

    private void stepDirection(int dir) {
        switch (dir) {
            case DIR_LEFT:
                model.moveLeft();
                break;
            case DIR_RIGHT:
                model.moveRight();
                break;
            case DIR_UP:
                model.moveUp();
                break;
            case DIR_DOWN:
                model.moveDown();
                break;
            default:
                return;
        }
        soundPlayer.play(TvKeyboardSoundPlayer.Cue.MOVE);
        refreshKeyStyles();
    }

    private void activateFocusedWithFeedback() {
        int r = model.getFocusRow();
        int c = model.getFocusCol();
        triggerPressFlash(r, c);
        TvKeyboardModel.KeySpec key = model.getFocusedKey();
        if (tryHandleKeyInPinyinMode(key)) {
            return;
        }
        handleActivationResult(model.activateFocusedKey());
    }

    private void activateKeyAt(int row, int col) {
        model.setFocus(row, col);
        triggerPressFlash(row, col);
        TvKeyboardModel.KeySpec key = model.getFocusedKey();
        if (tryHandleKeyInPinyinMode(key)) {
            return;
        }
        handleActivationResult(model.activateFocusedKey());
    }

    private boolean tryHandleKeyInPinyinMode(TvKeyboardModel.KeySpec key) {
        if (key == null || !model.isPinyinMode() || model.getCurrentPage() != TvKeyboardModel.Page.ALPHA) {
            return false;
        }
        // Lowercase letter in Pinyin mode appends to composition buffer
        if (key.type == TvKeyboardModel.KeyType.CHAR
                && key.vk >= 'A' && key.vk <= 'Z'
                && model.getShiftState() == TvKeyboardModel.ShiftState.OFF
                && key.text != null && key.text.length() == 1) {
            if (pinyinBuffer.length() < 24) {
                pinyinBuffer.append(key.text.toLowerCase(Locale.ROOT));
                pinyinPageIndex = 0;
                refreshPinyinCandidates();
            }
            soundPlayer.play(TvKeyboardSoundPlayer.Cue.TYPE);
            return true;
        }
        if (!hasPinyinBuffer()) {
            return false;
        }
        // While composing pinyin, remote/D-pad users can also pick candidates with 1-4, page with -,
        // commit 1st with Space, commit raw letters with Enter, or backspace/clear with Backspace/Esc.
        if (key.type == TvKeyboardModel.KeyType.CHAR && key.vk >= '1' && key.vk <= '4') {
            selectPinyinCandidate(key.vk - '1');
            return true;
        }
        if ("vk:backspace".equals(key.id)) {
            backspacePinyinBuffer();
            return true;
        }
        if ("vk:space".equals(key.id)) {
            commitFirstCandidateOrRawPinyin();
            return true;
        }
        if ("vk:enter".equals(key.id)) {
            commitRawPinyinBuffer();
            return true;
        }
        if ("vk:esc".equals(key.id)) {
            soundPlayer.play(TvKeyboardSoundPlayer.Cue.BACKSPACE);
            clearPinyinBuffer();
            refreshCandidateBar();
            return true;
        }
        if (key.vk == TvKeyboardModel.VK_OEM_MINUS) {
            stepPinyinPage(-1);
            return true;
        }
        return false;
    }

    private boolean hasPinyinBuffer() {
        return pinyinBuffer.length() > 0;
    }

    private boolean hasActivePinyinCandidates() {
        return model.isPinyinMode() && !pinyinCandidates.isEmpty();
    }

    private void clearPinyinBuffer() {
        pinyinBuffer.setLength(0);
        pinyinCandidates = Collections.emptyList();
        pinyinPageIndex = 0;
    }

    private void backspacePinyinBuffer() {
        if (pinyinBuffer.length() > 0) {
            pinyinBuffer.deleteCharAt(pinyinBuffer.length() - 1);
            pinyinPageIndex = 0;
            refreshPinyinCandidates();
            soundPlayer.play(TvKeyboardSoundPlayer.Cue.BACKSPACE);
        }
    }

    private void refreshPinyinCandidates() {
        TvPinyinEngine engine = pinyinEngine;
        if (engine != null && pinyinBuffer.length() > 0) {
            pinyinCandidates = engine.lookup(pinyinBuffer.toString());
        } else {
            pinyinCandidates = Collections.emptyList();
        }
        int pages = TvPinyinEngine.pageCount(pinyinCandidates.size());
        if (pages == 0) {
            pinyinPageIndex = 0;
        } else if (pinyinPageIndex >= pages) {
            pinyinPageIndex = pages - 1;
        }
        refreshCandidateBar();
    }

    private void stepPinyinPage(int delta) {
        int pages = TvPinyinEngine.pageCount(pinyinCandidates.size());
        if (pages <= 1) {
            return;
        }
        pinyinPageIndex = (pinyinPageIndex + delta + pages) % pages;
        soundPlayer.play(TvKeyboardSoundPlayer.Cue.MOVE);
        refreshCandidateBar();
    }

    private void selectPinyinCandidate(int slotIndex) {
        List<TvPinyinEngine.Candidate> page = TvPinyinEngine.pageSlice(pinyinCandidates, pinyinPageIndex);
        if (slotIndex < 0 || slotIndex >= page.size()) {
            return;
        }
        TvPinyinEngine.Candidate chosen = page.get(slotIndex);
        soundPlayer.play(TvKeyboardSoundPlayer.Cue.ACTION);
        if (callbacks != null && chosen.text != null && !chosen.text.isEmpty()) {
            callbacks.onSendText(chosen.text);
        }
        int consume = Math.max(1, Math.min(chosen.consumedLength, pinyinBuffer.length()));
        pinyinBuffer.delete(0, consume);
        pinyinPageIndex = 0;
        refreshPinyinCandidates();
    }

    private void commitFirstCandidateOrRawPinyin() {
        if (!pinyinCandidates.isEmpty()) {
            selectPinyinCandidate(0);
        } else {
            commitRawPinyinBuffer();
        }
    }

    private void commitRawPinyinBuffer() {
        if (pinyinBuffer.length() == 0) {
            return;
        }
        String raw = pinyinBuffer.toString();
        clearPinyinBuffer();
        refreshCandidateBar();
        soundPlayer.play(TvKeyboardSoundPlayer.Cue.ACTION);
        if (callbacks != null) {
            callbacks.onSendText(raw);
        }
    }

    private void updateLeftTriggerState() {
        boolean next = leftTriggerAxisHeld || leftTriggerKeyHeld;
        if (next != leftTriggerHeld) {
            leftTriggerHeld = next;
            if (model.isPinyinMode()) {
                refreshCandidateBar();
            }
        }
    }

    /**
     * Helper used by debug preview tooling to showcase the Pinyin candidate bar & LT active state.
     */
    public void setPinyinPreviewState(String pinyin, boolean ltHeld) {
        model.setPinyinMode(true);
        leftTriggerAxisHeld = ltHeld;
        leftTriggerHeld = ltHeld;
        pinyinBuffer.setLength(0);
        if (pinyin != null) {
            pinyinBuffer.append(pinyin);
        }
        pinyinPageIndex = 0;
        if (pinyinEngine == null) {
            pinyinEngine = TvPinyinEngine.loadFromAssets(getContext());
        }
        refreshPinyinCandidates();
        refreshKeyLabelsAndStyles();
    }

    private TextView makePagerButton(String glyph, Runnable onClick) {
        TextView btn = new TextView(getContext());
        btn.setText(glyph);
        btn.setTextColor(0xFFD4E2DA);
        btn.setTextSize(12);
        btn.setGravity(Gravity.CENTER);
        btn.setPadding(dp(7), dp(3), dp(7), dp(3));
        btn.setBackground(SideLanternTheme.roundedRectBordered(
                0xFF202C26, 0xFF33443C, dp(1), dp(6)));
        btn.setClickable(true);
        btn.setFocusable(false);
        btn.setFocusableInTouchMode(false);
        btn.setOnClickListener(v -> onClick.run());
        return btn;
    }

    private void refreshCandidateBar() {
        boolean showBar = model.isPinyinMode() && model.getCurrentPage() == TvKeyboardModel.Page.ALPHA;
        candidateBarRow.setVisibility(showBar ? VISIBLE : GONE);
        if (!showBar) {
            return;
        }
        int pine = SideLanternTheme.ACCENT_PINE_DARK;
        boolean hasBuf = pinyinBuffer.length() > 0;
        pinyinCompositionView.setText(hasBuf ? pinyinBuffer.toString() : getContext().getString(R.string.sl_tv_kb_pinyin_badge));

        if (!hasBuf) {
            pinyinEmptyHintView.setVisibility(VISIBLE);
            candidateSlotsRow.setVisibility(GONE);
            candidatePagerGroup.setVisibility(GONE);
            return;
        }

        pinyinEmptyHintView.setVisibility(GONE);
        candidateSlotsRow.setVisibility(VISIBLE);

        List<TvPinyinEngine.Candidate> page = TvPinyinEngine.pageSlice(pinyinCandidates, pinyinPageIndex);
        int totalPages = TvPinyinEngine.pageCount(pinyinCandidates.size());
        boolean ltGlow = leftTriggerHeld && !page.isEmpty();

        for (int i = 0; i < TvPinyinEngine.PAGE_SIZE; i++) {
            LinearLayout slot = candidateSlotContainers[i];
            TextView badge = candidateBadgeViews[i];
            TextView word = candidateWordViews[i];
            if (i < page.size()) {
                slot.setVisibility(VISIBLE);
                slot.setEnabled(true);
                word.setText(page.get(i).text);
                if (ltGlow) {
                    slot.setBackground(SideLanternTheme.roundedRectBordered(
                            SideLanternTheme.withAlpha(pine, 0x3A), pine, Math.max(2, dp(1.5f)), dp(8)));
                    badge.setBackground(SideLanternTheme.roundedRect(pine, dp(5)));
                    badge.setTextColor(0xFF0B1410);
                    word.setTextColor(Color.WHITE);
                } else {
                    slot.setBackground(SideLanternTheme.roundedRectBordered(
                            0xFF1E2924, 0xFF304239, dp(1), dp(8)));
                    badge.setBackground(SideLanternTheme.roundedRect(
                            SideLanternTheme.withAlpha(pine, 0x33), dp(5)));
                    badge.setTextColor(pine);
                    word.setTextColor(0xFFF2F7F4);
                }
            } else {
                slot.setVisibility(INVISIBLE);
                slot.setEnabled(false);
            }
        }

        if (totalPages > 1) {
            candidatePagerGroup.setVisibility(VISIBLE);
            candidatePageIndicator.setText((pinyinPageIndex + 1) + "/" + totalPages);
            int pagerBorder = ltGlow ? pine : 0xFF33443C;
            int pagerText = ltGlow ? Color.WHITE : 0xFFD4E2DA;
            candidatePrevBtn.setBackground(SideLanternTheme.roundedRectBordered(0xFF202C26, pagerBorder, dp(1), dp(6)));
            candidateNextBtn.setBackground(SideLanternTheme.roundedRectBordered(0xFF202C26, pagerBorder, dp(1), dp(6)));
            candidatePrevBtn.setTextColor(pagerText);
            candidateNextBtn.setTextColor(pagerText);
        } else {
            candidatePagerGroup.setVisibility(GONE);
        }
    }

    private void triggerPressFlash(int row, int col) {
        flashRow = row;
        flashCol = col;
        mainHandler.removeCallbacks(clearFlashRunnable);
        refreshKeyStyles();
        mainHandler.postDelayed(clearFlashRunnable, PRESS_FLASH_MS);
    }

    private void handleActivationResult(TvKeyboardModel.ActivationResult result) {
        if (result == null) {
            return;
        }
        switch (result.actionType) {
            case SEND_TEXT:
                soundPlayer.play(TvKeyboardSoundPlayer.Cue.TYPE);
                if (callbacks != null && result.text != null) {
                    callbacks.onSendText(result.text);
                }
                if (result.layoutStateChanged) {
                    refreshKeyLabelsAndStyles();
                }
                break;
            case SEND_VIRTUAL_KEY:
                soundPlayer.play(resolveCueForVirtualKey(result.vk, result.modifiers));
                dispatchVirtualKey(result.vk, result.modifiers);
                if (result.layoutStateChanged) {
                    refreshKeyLabelsAndStyles();
                }
                break;
            case STATE_CHANGED:
                soundPlayer.play(TvKeyboardSoundPlayer.Cue.ACTION);
                if (!model.isPinyinMode() || model.getCurrentPage() != TvKeyboardModel.Page.ALPHA) {
                    clearPinyinBuffer();
                }
                updateCardSize();
                if (model.getCurrentPage() != renderedPage) {
                    rebuildRows();
                } else {
                    refreshKeyLabelsAndStyles();
                }
                refreshCandidateBar();
                break;
            case SWITCH_TO_SYSTEM_IME:
                soundPlayer.play(TvKeyboardSoundPlayer.Cue.ACTION);
                dismissSilently();
                if (callbacks != null) {
                    callbacks.onSwitchToSystemIme();
                }
                break;
            case CLOSE:
                dismiss();
                break;
            case NONE:
            default:
                break;
        }
    }

    private static TvKeyboardSoundPlayer.Cue resolveCueForVirtualKey(int vk, int modifiers) {
        if (vk == TvKeyboardModel.VK_BACK || vk == TvKeyboardModel.VK_DELETE) {
            return TvKeyboardSoundPlayer.Cue.BACKSPACE;
        }
        if (vk == TvKeyboardModel.VK_RETURN
                || vk == TvKeyboardModel.VK_ESCAPE
                || vk == TvKeyboardModel.VK_TAB
                || vk == TvKeyboardModel.VK_SHIFT
                || vk == TvKeyboardModel.VK_WIN
                || (modifiers & ~KeyboardShortcut.MOD_SHIFT) != 0) {
            return TvKeyboardSoundPlayer.Cue.ACTION;
        }
        return TvKeyboardSoundPlayer.Cue.TYPE;
    }

    private void dispatchVirtualKey(int vk, int modifiers) {
        if (callbacks != null) {
            callbacks.onSendVirtualKey(vk, modifiers);
        }
    }

    private void rebuildRows() {
        renderedPage = model.getCurrentPage();
        rowsContainer.removeAllViews();
        keyViews.clear();

        List<List<TvKeyboardModel.KeySpec>> rows = model.getCurrentRows();
        int keyHeight = dp(42);
        int rowGap = dp(5);
        int keyGap = dp(4);

        for (int r = 0; r < rows.size(); r++) {
            List<TvKeyboardModel.KeySpec> rowSpecs = rows.get(r);
            LinearLayout rowLayout = new LinearLayout(getContext());
            rowLayout.setOrientation(LinearLayout.HORIZONTAL);
            rowLayout.setGravity(Gravity.CENTER_VERTICAL);
            TvFocusHelper.allowChildFocusOverflow(rowLayout);

            List<TextView> rowViews = new ArrayList<>(rowSpecs.size());
            for (int c = 0; c < rowSpecs.size(); c++) {
                final int rowIdx = r;
                final int colIdx = c;
                TvKeyboardModel.KeySpec spec = rowSpecs.get(c);

                TextView keyBtn = new TextView(getContext());
                keyBtn.setGravity(Gravity.CENTER);
                keyBtn.setSingleLine(true);
                keyBtn.setEllipsize(TextUtils.TruncateAt.END);
                keyBtn.setText(resolveKeyLabel(spec));
                keyBtn.setTextSize(spec.type == TvKeyboardModel.KeyType.CHAR ? 15f : 12.5f);
                keyBtn.setTypeface(null, spec.type == TvKeyboardModel.KeyType.CHAR
                        ? Typeface.BOLD : Typeface.NORMAL);
                keyBtn.setFocusable(false);
                keyBtn.setFocusableInTouchMode(false);
                keyBtn.setClickable(true);
                keyBtn.setOnClickListener(v -> activateKeyAt(rowIdx, colIdx));

                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, keyHeight, spec.weight);
                if (c > 0) {
                    lp.leftMargin = keyGap;
                }
                rowLayout.addView(keyBtn, lp);
                rowViews.add(keyBtn);
            }

            LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (r > 0) {
                rowLp.topMargin = rowGap;
            }
            rowsContainer.addView(rowLayout, rowLp);
            keyViews.add(rowViews);
        }

        refreshKeyLabelsAndStyles();
    }

    private void refreshKeyLabelsAndStyles() {
        List<List<TvKeyboardModel.KeySpec>> rows = model.getCurrentRows();
        for (int r = 0; r < rows.size() && r < keyViews.size(); r++) {
            List<TvKeyboardModel.KeySpec> rowSpecs = rows.get(r);
            List<TextView> rowViews = keyViews.get(r);
            for (int c = 0; c < rowSpecs.size() && c < rowViews.size(); c++) {
                rowViews.get(c).setText(resolveKeyLabel(rowSpecs.get(c)));
            }
        }
        updateShiftBadge();
        refreshKeyStyles();
    }

    private void updateShiftBadge() {
        TvKeyboardModel.ShiftState shift = model.getShiftState();
        if (model.getCurrentPage() == TvKeyboardModel.Page.SYMBOLS) {
            shiftBadgeView.setText(R.string.sl_tv_kb_page_symbols);
            shiftBadgeView.setTextColor(0xFF0E1411);
            shiftBadgeView.setBackground(SideLanternTheme.roundedRect(
                    SideLanternTheme.ACCENT_PINE_DARK, dp(6)));
            shiftBadgeView.setVisibility(VISIBLE);
            return;
        }
        if (model.isPinyinMode() && shift == TvKeyboardModel.ShiftState.OFF) {
            shiftBadgeView.setText(R.string.sl_tv_kb_pinyin_badge);
            shiftBadgeView.setTextColor(0xFF0E1411);
            shiftBadgeView.setBackground(SideLanternTheme.roundedRect(
                    SideLanternTheme.ACCENT_PINE_DARK, dp(6)));
            shiftBadgeView.setVisibility(VISIBLE);
            return;
        }
        if (shift == TvKeyboardModel.ShiftState.OFF) {
            shiftBadgeView.setVisibility(GONE);
        } else if (shift == TvKeyboardModel.ShiftState.ONCE) {
            shiftBadgeView.setText("SHIFT");
            shiftBadgeView.setTextColor(0xFF0E1411);
            shiftBadgeView.setBackground(SideLanternTheme.roundedRect(
                    SideLanternTheme.ACCENT_PINE_DARK, dp(6)));
            shiftBadgeView.setVisibility(VISIBLE);
        } else {
            shiftBadgeView.setText("CAPS");
            shiftBadgeView.setTextColor(0xFF0E1411);
            shiftBadgeView.setBackground(SideLanternTheme.roundedRect(
                    SideLanternTheme.ACCENT_GOLD_DARK, dp(6)));
            shiftBadgeView.setVisibility(VISIBLE);
        }
    }

    private void refreshKeyStyles() {
        int focusRow = model.getFocusRow();
        int focusCol = model.getFocusCol();
        int pine = SideLanternTheme.ACCENT_PINE_DARK;
        List<List<TvKeyboardModel.KeySpec>> rows = model.getCurrentRows();

        for (int r = 0; r < rows.size() && r < keyViews.size(); r++) {
            List<TvKeyboardModel.KeySpec> rowSpecs = rows.get(r);
            List<TextView> rowViews = keyViews.get(r);
            for (int c = 0; c < rowSpecs.size() && c < rowViews.size(); c++) {
                TvKeyboardModel.KeySpec spec = rowSpecs.get(c);
                TextView btn = rowViews.get(c);
                boolean focused = (r == focusRow && c == focusCol);
                boolean flashing = (r == flashRow && c == flashCol);
                boolean shiftActive = (spec.type == TvKeyboardModel.KeyType.SHIFT
                        && model.getShiftState() != TvKeyboardModel.ShiftState.OFF)
                        || (spec.type == TvKeyboardModel.KeyType.TOGGLE_PINYIN
                        && model.isPinyinMode());

                int fill;
                int border;
                int strokePx;
                int textColor;

                if (flashing) {
                    fill = pine;
                    border = Color.WHITE;
                    strokePx = dp(2);
                    textColor = 0xFF0B1410;
                } else if (focused) {
                    fill = spec.accentStyle
                            ? pine
                            : SideLanternTheme.withAlpha(pine, 0x45);
                    border = spec.accentStyle ? Color.WHITE : pine;
                    strokePx = Math.max(2, dp(2.5f));
                    textColor = spec.accentStyle ? 0xFF0B1410 : Color.WHITE;
                } else if (shiftActive) {
                    fill = SideLanternTheme.withAlpha(pine, 0x3A);
                    border = pine;
                    strokePx = dp(1);
                    textColor = Color.WHITE;
                } else if (spec.accentStyle) {
                    fill = SideLanternTheme.withAlpha(pine, 0x2E);
                    border = SideLanternTheme.withAlpha(pine, 0x80);
                    strokePx = dp(1);
                    textColor = 0xFFEAF7F0;
                } else if (spec.functionStyle) {
                    fill = 0xFF232F2A;
                    border = 0xFF33443C;
                    strokePx = dp(1);
                    textColor = 0xFFD4E2DA;
                } else {
                    fill = 0xFF1A221E;
                    border = 0xFF2B3831;
                    strokePx = dp(1);
                    textColor = 0xFFF2F7F4;
                }

                GradientDrawable bg = SideLanternTheme.roundedRectBordered(fill, border, strokePx, dp(8));
                btn.setBackground(bg);
                btn.setTextColor(textColor);
                float scale = focused ? 1.05f : 1.0f;
                btn.setScaleX(scale);
                btn.setScaleY(scale);
                btn.setElevation(focused ? dp(6) : 0f);
            }
        }
    }

    private String resolveKeyLabel(TvKeyboardModel.KeySpec spec) {
        if (spec.type == TvKeyboardModel.KeyType.TOGGLE_DOCK_POSITION) {
            return getContext().getString(
                    model.getDockPosition() == TvKeyboardModel.DockPosition.BOTTOM
                            ? R.string.sl_tv_kb_dock_top
                            : R.string.sl_tv_kb_dock_bottom);
        }
        if (spec.type == TvKeyboardModel.KeyType.SYSTEM_IME) {
            return getContext().getString(R.string.sl_tv_kb_system_ime);
        }
        if (spec.type == TvKeyboardModel.KeyType.CLOSE) {
            return getContext().getString(R.string.sl_tv_kb_close);
        }
        if ("vk:space".equals(spec.id)) {
            return getContext().getString(R.string.sl_tv_kb_space);
        }
        return spec.getDisplayLabel(model.getShiftState());
    }

    private boolean isGamepadKeyEvent(KeyEvent event) {
        int source = event.getSource();
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    private int normalizeGamepadKeyCode(int keyCode, boolean fromGamepad) {
        if (!fromGamepad || !flipFaceButtons) {
            return keyCode;
        }
        switch (keyCode) {
            case KeyEvent.KEYCODE_BUTTON_A:
                return KeyEvent.KEYCODE_BUTTON_B;
            case KeyEvent.KEYCODE_BUTTON_B:
                return KeyEvent.KEYCODE_BUTTON_A;
            case KeyEvent.KEYCODE_BUTTON_X:
                return KeyEvent.KEYCODE_BUTTON_Y;
            case KeyEvent.KEYCODE_BUTTON_Y:
                return KeyEvent.KEYCODE_BUTTON_X;
            default:
                return keyCode;
        }
    }

    private int dp(float value) {
        return Math.max(1, Math.round(value * getResources().getDisplayMetrics().density));
    }
}
