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
import java.util.List;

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
    private static final long REPEAT_INITIAL_DELAY_MS = 320L;
    private static final long REPEAT_INTERVAL_MS = 105L;
    private static final long PRESS_FLASH_MS = 90L;

    private static final int DIR_NONE = 0;
    private static final int DIR_UP = 1;
    private static final int DIR_DOWN = 2;
    private static final int DIR_LEFT = 3;
    private static final int DIR_RIGHT = 4;

    private final TvKeyboardModel model = new TvKeyboardModel(false);
    private final TvKeyboardSoundPlayer soundPlayer;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final LinearLayout cardContainer;
    private final TextView titleView;
    private final TextView shiftBadgeView;
    private final TextView hintView;
    private final LinearLayout rowsContainer;
    private final List<List<TextView>> keyViews = new ArrayList<>();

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
        lastUsbButtons = 0;
        usbReadyForButtons = false;

        model.resetForOpen();
        updateCardSize();
        rebuildRows();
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
        lastUsbButtons = 0;
        usbReadyForButtons = false;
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
            }
            return true;
        }
        if (action != KeyEvent.ACTION_DOWN) {
            return true;
        }

        int repeat = event.getRepeatCount();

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
                } else {
                    soundPlayer.play(TvKeyboardSoundPlayer.Cue.BACKSPACE);
                    dispatchVirtualKey(TvKeyboardModel.VK_BACK, 0);
                }
                return true;
            case KeyEvent.KEYCODE_BUTTON_Y:
                if (repeat == 0) {
                    soundPlayer.play(TvKeyboardSoundPlayer.Cue.TYPE);
                    dispatchVirtualKey(TvKeyboardModel.VK_SPACE, 0);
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
                    model.togglePage();
                    rebuildRows();
                }
                return true;
            case KeyEvent.KEYCODE_BUTTON_START:
                if (repeat == 0) {
                    soundPlayer.play(TvKeyboardSoundPlayer.Cue.ACTION);
                    dispatchVirtualKey(TvKeyboardModel.VK_RETURN, 0);
                }
                return true;
            case KeyEvent.KEYCODE_BUTTON_B:
            case KeyEvent.KEYCODE_BACK:
            case KeyEvent.KEYCODE_ESCAPE:
            case KeyEvent.KEYCODE_MENU:
                if (repeat == 0) {
                    dismiss();
                }
                return true;
            default:
                // Consume all other keys while keyboard is open so nothing leaks to the host.
                return true;
        }
    }

    /**
     * Handles analog stick and D-pad HAT MotionEvents from Bluetooth/system gamepads while open.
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
    public void handleUsbGamepadState(int buttonFlags, float leftStickX, float leftStickY) {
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

        int pressed = buttonFlags & ~lastUsbButtons;
        lastUsbButtons = buttonFlags;

        boolean selectDown = (buttonFlags & ControllerPacket.BACK_FLAG) != 0;
        if (selectDown && (pressed & ControllerPacket.X_FLAG) != 0) {
            dismiss();
            return;
        }
        if ((pressed & ControllerPacket.B_FLAG) != 0) {
            dismiss();
            return;
        }
        if ((pressed & ControllerPacket.A_FLAG) != 0) {
            activateFocusedWithFeedback();
        }
        if ((pressed & ControllerPacket.X_FLAG) != 0) {
            soundPlayer.play(TvKeyboardSoundPlayer.Cue.BACKSPACE);
            dispatchVirtualKey(TvKeyboardModel.VK_BACK, 0);
        }
        if ((pressed & ControllerPacket.Y_FLAG) != 0) {
            soundPlayer.play(TvKeyboardSoundPlayer.Cue.TYPE);
            dispatchVirtualKey(TvKeyboardModel.VK_SPACE, 0);
        }
        if ((pressed & ControllerPacket.LB_FLAG) != 0) {
            soundPlayer.play(TvKeyboardSoundPlayer.Cue.ACTION);
            model.cycleShift();
            refreshKeyLabelsAndStyles();
        }
        if ((pressed & ControllerPacket.RB_FLAG) != 0) {
            soundPlayer.play(TvKeyboardSoundPlayer.Cue.ACTION);
            model.togglePage();
            rebuildRows();
        }
        if ((pressed & ControllerPacket.PLAY_FLAG) != 0) {
            soundPlayer.play(TvKeyboardSoundPlayer.Cue.ACTION);
            dispatchVirtualKey(TvKeyboardModel.VK_RETURN, 0);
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
        handleActivationResult(model.activateFocusedKey());
    }

    private void activateKeyAt(int row, int col) {
        model.setFocus(row, col);
        triggerPressFlash(row, col);
        handleActivationResult(model.activateFocusedKey());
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
                updateCardSize();
                if (model.getCurrentPage() != renderedPage) {
                    rebuildRows();
                } else {
                    refreshKeyLabelsAndStyles();
                }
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
                boolean shiftActive = spec.type == TvKeyboardModel.KeyType.SHIFT
                        && model.getShiftState() != TvKeyboardModel.ShiftState.OFF;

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
