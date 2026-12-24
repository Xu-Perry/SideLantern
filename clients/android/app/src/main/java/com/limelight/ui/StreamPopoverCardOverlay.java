package com.limelight.ui;

import android.app.AlertDialog;
import android.content.Context;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Build;
import android.os.IBinder;
import android.text.InputType;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.animation.AccelerateInterpolator;
import android.view.animation.DecelerateInterpolator;
import android.view.animation.OvershootInterpolator;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import com.limelight.R;
import com.limelight.binding.input.KeyboardShortcut;
import com.limelight.binding.input.KeyboardShortcutStore;
import com.limelight.binding.input.touch.TrackpadPreferences;
import com.limelight.binding.input.virtual_controller.VirtualGamepadLayoutDocument;
import com.limelight.binding.input.virtual_controller.VirtualGamepadLayoutProfile;
import com.limelight.binding.input.virtual_controller.VirtualGamepadLayoutStore;
import com.limelight.nvstream.ManualVideoController;
import com.limelight.nvstream.http.ManualVideoSettings;
import com.limelight.nvstream.mic.MicProtocol.MicMode;
import com.limelight.nvstream.mic.MicProtocol.MicUiState;
import com.limelight.nvstream.mic.MicStateMachine.StatusSnapshot;
import com.limelight.preferences.PreferenceConfiguration;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Centered translucent dark-glass modal domain micro-card overlay hosting the 6 focused cards
 * opened from the Dual-Ring Stream Radial Control Hub (1:1 parity with iOS SLStreamPopoverCardView).
 */
public class StreamPopoverCardOverlay extends FrameLayout {

    public enum CardType {
        DISPLAY,
        TOUCH,
        GAMEPAD,
        MIC,
        CLIPBOARD,
        SHORTCUTS
    }

    public interface ClipboardSendCallback {
        void onComplete(String statusMessage, boolean isError);
    }

    public interface Callbacks {
        void onDismissed();
        void onResolutionSelected(int width, int height);
        void onFrameRateSelected(int fps);
        void onBitrateTouchStarted();
        void onBitrateCommitted(int bitrateBudgetKbps);
        void onTouchModeChanged(int touchMode);
        void onTrackpadPointerSpeedChanged(float pointerSpeed);
        void onTrackpadScrollDirectionChanged(String scrollDirection);
        void onTrackpadThreeFingerModeChanged(String threeFingerMode);
        void onGamepadEnabledChanged(boolean enabled);
        void onSelectCustomGamepadPreset(String presetId);
        void onSelectBuiltInGamepadPreset(String builtInPresetId);
        void onEditGamepadLayout();
        void onMicModeSelected(MicMode mode);
        void onMicToggleMuteOrManual();
        void onClipboardSyncChanged(boolean enabled);
        void onSendClipboard(ClipboardSendCallback callback);
        void onTriggerShortcut(KeyboardShortcut shortcut);
        void onShortcutEditorOpened();
    }

    private static final int COLOR_EMERALD = 0xFF34D399;
    private static final int COLOR_EMERALD_FILL = 0xF2206850;
    private static final int COLOR_AMBER = 0xFFF59E0B;
    private static final int COLOR_CORAL = 0xFFF87171;
    private static final int COLOR_CARD_BG = 0xEB0E1412;         // #0E1412 frosted dark glass
    private static final int COLOR_CARD_BORDER = 0x33FFFFFF;     // white 20%
    private static final int COLOR_SECTION_BG = 0x11FFFFFF;      // subtle glass section box
    private static final int COLOR_SECTION_BORDER = 0x1FFFFFFF;
    private static final int COLOR_TEXT_PRIMARY = 0xF5FFFFFF;
    private static final int COLOR_TEXT_SECONDARY = 0x99FFFFFF;
    private static final int COLOR_DIVIDER = 0x1FFFFFFF;

    private static final int[][] RESOLUTION_PRESETS = new int[][]{
            {640, 360},
            {854, 480},
            {1280, 720},
            {1920, 1080},
            {2560, 1440},
            {3840, 2160}
    };
    private static final String[] RESOLUTION_LABELS = new String[]{
            "360p (640 × 360)",
            "480p (854 × 480)",
            "720p (1280 × 720)",
            "1080p (1920 × 1080)",
            "1440p (2560 × 1440)",
            "4K (3840 × 2160)"
    };
    private static final int[] STANDARD_FPS = new int[]{30, 60, 90, 120};
    private static final int[] BITRATE_STEPS = new int[]{
            500, 1000, 1500, 2000, 2500, 3000, 4000, 5000, 6000, 7000, 8000, 9000, 10000,
            12000, 15000, 18000, 20000, 25000, 30000, 35000, 40000, 45000, 50000,
            60000, 70000, 80000, 90000, 100000, 120000, 150000
    };

    private final KeyboardShortcutStore shortcutStore;
    private Callbacks callbacks;

    private final View scrimView;
    private final LinearLayout cardContainer;
    private final TextView headerIconView;
    private final TextView headerTitleView;
    private final TextView headerBadgeView;
    private final FrameLayout bodyHost;

    private CardType activeCardType = null;
    private boolean open = false;
    private int imeBottomInset = 0;
    private int navBottomInset = 0;
    private int statusBarTopInset = 0;

    // Shared live state
    private String hostPlatform;
    private boolean remoteRoute = false;
    private boolean manualVideoAvailable = false;
    private int currentWidth = 1920;
    private int currentHeight = 1080;
    private int currentFps = 60;
    private int currentBitrateBudgetKbps = 20000;
    private ManualVideoController.State manualVideoState = ManualVideoController.State.UNAVAILABLE;
    private String manualVideoErrorReason = null;
    private boolean bitrateDragging = false;

    private int touchMode = PreferenceConfiguration.TOUCH_MODE_TRACKPAD;
    private float pointerSpeed = TrackpadPreferences.POINTER_SPEED_DEFAULT;
    private String scrollDirection = TrackpadPreferences.SCROLL_FOLLOW_HOST;
    private String threeFingerMode = TrackpadPreferences.THREE_FINGER_FOLLOW_HOST;

    private boolean gamepadEnabled = false;
    private StatusSnapshot micSnapshot = null;
    private boolean clipboardSyncEnabled = true;
    private String clipboardStatusMessage = null;
    private boolean clipboardStatusIsError = false;

    // Active card control references (rebuilt per card type)
    private TextView videoNoticeView;
    private TextView resolutionPickerBtn;
    private LinearLayout fpsRow;
    private TextView bitrateTitleView;
    private TextView bitrateValueView;
    private SeekBar bitrateSeekBar;
    private boolean updatingBitrateSeekBar = false;

    private LinearLayout touchModeRow;
    private TextView pointerSpeedValueView;
    private SeekBar pointerSpeedSeekBar;
    private boolean updatingPointerSpeedSeekBar = false;
    private LinearLayout scrollDirectionRow;
    private LinearLayout threeFingerRow;

    private Switch gamepadSwitch;
    private LinearLayout presetListContainer;

    private LinearLayout micModeRow;
    private TextView micQuickActionBtn;
    private TextView micStatusView;

    private Switch clipboardSyncSwitch;
    private TextView sendClipboardBtn;
    private TextView clipboardStatusView;

    private KeyboardShortcutsPanel shortcutsPanel;

    public StreamPopoverCardOverlay(Context context, KeyboardShortcutStore shortcutStore) {
        super(context);
        this.shortcutStore = shortcutStore;
        setVisibility(GONE);
        setClickable(true);
        setFocusable(false);

        // 1. Dark tap-outside scrim
        scrimView = new View(context);
        scrimView.setBackgroundColor(0x6B000000); // alpha 0.42
        scrimView.setClickable(true);
        scrimView.setOnClickListener(v -> dismissAnimated(true));
        addView(scrimView, new FrameLayout.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));

        // 2. Centered translucent dark-glass rounded modal card
        cardContainer = new LinearLayout(context);
        cardContainer.setOrientation(LinearLayout.VERTICAL);
        cardContainer.setClickable(true);
        cardContainer.setBackground(SideLanternTheme.roundedRectBordered(
                COLOR_CARD_BG, COLOR_CARD_BORDER, Math.max(1, dp(0.75f)), dp(22)));
        cardContainer.setElevation(dp(16));
        cardContainer.setClipToOutline(true);
        addView(cardContainer, new FrameLayout.LayoutParams(dp(360), dp(360), Gravity.CENTER));

        // 3. Shared Card Header (52dp)
        LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(dp(16), 0, dp(14), 0);

        headerIconView = new TextView(context);
        headerIconView.setTextSize(17f);
        headerIconView.setTextColor(COLOR_EMERALD);
        headerIconView.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams iconLp = new LinearLayout.LayoutParams(dp(24), dp(24));
        iconLp.rightMargin = dp(8);
        header.addView(headerIconView, iconLp);

        headerTitleView = new TextView(context);
        headerTitleView.setTextSize(16.5f);
        headerTitleView.setTypeface(null, Typeface.BOLD);
        headerTitleView.setTextColor(COLOR_TEXT_PRIMARY);
        headerTitleView.setMaxLines(1);
        headerTitleView.setEllipsize(TextUtils.TruncateAt.END);
        header.addView(headerTitleView, new LinearLayout.LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f));

        headerBadgeView = new TextView(context);
        headerBadgeView.setTextSize(11.5f);
        headerBadgeView.setTypeface(null, Typeface.BOLD);
        headerBadgeView.setGravity(Gravity.CENTER);
        headerBadgeView.setPadding(dp(9), dp(3), dp(9), dp(3));
        headerBadgeView.setVisibility(GONE);
        LinearLayout.LayoutParams badgeLp = new LinearLayout.LayoutParams(
                LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
        badgeLp.rightMargin = dp(8);
        header.addView(headerBadgeView, badgeLp);

        TextView closeBtn = new TextView(context);
        closeBtn.setText("×");
        closeBtn.setTextSize(19f);
        closeBtn.setTypeface(null, Typeface.BOLD);
        closeBtn.setTextColor(0xE0FFFFFF);
        closeBtn.setGravity(Gravity.CENTER);
        closeBtn.setIncludeFontPadding(false);
        closeBtn.setContentDescription(context.getString(R.string.sl_settings_close));
        closeBtn.setBackground(SideLanternTheme.roundedRectBordered(
                0x1AFFFFFF, 0x24FFFFFF, Math.max(1, dp(0.5f)), dp(16)));
        closeBtn.setOnClickListener(v -> dismissAnimated(true));
        header.addView(closeBtn, new LinearLayout.LayoutParams(dp(32), dp(32)));

        cardContainer.addView(header, new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, dp(52)));

        View divider = new View(context);
        divider.setBackgroundColor(COLOR_DIVIDER);
        cardContainer.addView(divider, new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, Math.max(1, dp(0.5f))));

        // 4. Body host
        bodyHost = new FrameLayout(context);
        cardContainer.addView(bodyHost, new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, 0, 1f));
    }

    public void setCallbacks(Callbacks callbacks) {
        this.callbacks = callbacks;
    }

    public boolean isOpen() {
        return open && getVisibility() == VISIBLE;
    }

    public CardType getActiveCardType() {
        return activeCardType;
    }

    // ---- Presentation & Dismissal ----

    public void present(CardType type) {
        if (type == null) {
            return;
        }
        this.activeCardType = type;
        this.open = true;
        clearBodyReferences();
        bodyHost.removeAllViews();
        configureHeaderFor(type);

        switch (type) {
            case DISPLAY:
                buildDisplayCard();
                break;
            case TOUCH:
                buildTouchCard();
                break;
            case GAMEPAD:
                buildGamepadCard();
                break;
            case MIC:
                buildMicCard();
                break;
            case CLIPBOARD:
                buildClipboardCard();
                break;
            case SHORTCUTS:
                buildShortcutsCard();
                break;
        }

        updateCardLayout();
        setVisibility(VISIBLE);
        bringToFront();

        scrimView.animate().cancel();
        cardContainer.animate().cancel();
        scrimView.setAlpha(0f);
        cardContainer.setAlpha(0f);
        cardContainer.setScaleX(0.92f);
        cardContainer.setScaleY(0.92f);

        scrimView.animate()
                .alpha(1f)
                .setDuration(200L)
                .setInterpolator(new DecelerateInterpolator())
                .start();
        cardContainer.animate()
                .alpha(1f)
                .scaleX(1f)
                .scaleY(1f)
                .setDuration(230L)
                .setInterpolator(new OvershootInterpolator(0.75f))
                .start();
    }

    private void clearFocusAndHideIme() {
        View focused = findFocus();
        IBinder token = getWindowToken();
        if (token == null && focused != null) {
            token = focused.getWindowToken();
        }
        if (focused != null) {
            focused.clearFocus();
        }
        clearFocus();
        InputMethodManager imm = (InputMethodManager) getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null && token != null) {
            imm.hideSoftInputFromWindow(token, 0);
        }
        this.imeBottomInset = 0;
    }

    public void dismissAnimated(boolean animated) {
        boolean wasOpen = this.open || getVisibility() == VISIBLE;
        if (!wasOpen) {
            this.imeBottomInset = 0;
            return;
        }
        clearFocusAndHideIme();
        this.open = false;
        this.bitrateDragging = false;
        scrimView.animate().cancel();
        cardContainer.animate().cancel();

        if (!animated) {
            setVisibility(GONE);
            clearBodyReferences();
            bodyHost.removeAllViews();
            activeCardType = null;
            if (callbacks != null) {
                callbacks.onDismissed();
            }
            return;
        }

        scrimView.animate()
                .alpha(0f)
                .setDuration(150L)
                .start();
        cardContainer.animate()
                .alpha(0f)
                .scaleX(0.94f)
                .scaleY(0.94f)
                .setDuration(150L)
                .setInterpolator(new AccelerateInterpolator())
                .withEndAction(() -> {
                    if (!open) {
                        setVisibility(GONE);
                        cardContainer.setScaleX(1f);
                        cardContainer.setScaleY(1f);
                        clearBodyReferences();
                        bodyHost.removeAllViews();
                        activeCardType = null;
                    }
                })
                .start();

        if (callbacks != null) {
            callbacks.onDismissed();
        }
    }

    public void dismissImmediately() {
        dismissAnimated(false);
    }

    private void clearBodyReferences() {
        videoNoticeView = null;
        resolutionPickerBtn = null;
        fpsRow = null;
        bitrateTitleView = null;
        bitrateValueView = null;
        bitrateSeekBar = null;
        touchModeRow = null;
        pointerSpeedValueView = null;
        pointerSpeedSeekBar = null;
        scrollDirectionRow = null;
        threeFingerRow = null;
        gamepadSwitch = null;
        presetListContainer = null;
        micModeRow = null;
        micQuickActionBtn = null;
        micStatusView = null;
        clipboardSyncSwitch = null;
        sendClipboardBtn = null;
        clipboardStatusView = null;
        shortcutsPanel = null;
    }

    private void configureHeaderFor(CardType type) {
        Context ctx = getContext();
        headerBadgeView.setVisibility(GONE);
        switch (type) {
            case DISPLAY:
                headerIconView.setText("▣");
                headerTitleView.setText(R.string.sl_card_display_title);
                break;
            case TOUCH:
                headerIconView.setText("◎");
                headerTitleView.setText(R.string.sl_card_touch_title);
                break;
            case GAMEPAD:
                headerIconView.setText("⊕");
                headerTitleView.setText(R.string.sl_card_gamepad_title);
                break;
            case MIC:
                headerIconView.setText("●");
                headerTitleView.setText(R.string.sl_card_mic_title);
                headerBadgeView.setVisibility(VISIBLE);
                break;
            case CLIPBOARD:
                headerIconView.setText("❏");
                headerTitleView.setText(R.string.sl_card_clipboard_title);
                break;
            case SHORTCUTS:
                headerIconView.setText("⌘");
                headerTitleView.setText(R.string.sl_card_shortcuts_title);
                break;
        }
    }

    // ---- Responsive Sizing & Keyboard Avoidance ----

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        if (w > 0 && h > 0 && isOpen()) {
            post(this::updateCardLayout);
        }
    }

    @Override
    public WindowInsets onApplyWindowInsets(WindowInsets insets) {
        int top = 0;
        int nav = 0;
        int ime = 0;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            top = insets.getInsets(WindowInsets.Type.statusBars() | WindowInsets.Type.displayCutout()).top;
            nav = insets.getInsets(WindowInsets.Type.navigationBars()).bottom;
            ime = insets.getInsets(WindowInsets.Type.ime()).bottom;
        } else {
            top = insets.getSystemWindowInsetTop();
            nav = insets.getStableInsetBottom();
            int sys = insets.getSystemWindowInsetBottom();
            ime = sys > nav ? sys : 0;
        }
        if (top != statusBarTopInset || nav != navBottomInset || ime != imeBottomInset) {
            statusBarTopInset = top;
            navBottomInset = nav;
            imeBottomInset = ime;
            if (isOpen()) {
                updateCardLayout();
            }
        }
        return super.onApplyWindowInsets(insets);
    }

    public void setImeBottomInset(int imeBottomPx) {
        int clamped = Math.max(0, imeBottomPx);
        if (this.imeBottomInset != clamped) {
            this.imeBottomInset = clamped;
            if (isOpen()) {
                updateCardLayout();
            }
        }
    }

    public void updateCardLayout() {
        int parentW = getWidth();
        int parentH = getHeight();
        if (parentW <= 0 || parentH <= 0) {
            parentW = getResources().getDisplayMetrics().widthPixels;
            parentH = getResources().getDisplayMetrics().heightPixels;
        }
        int bottomReserve = Math.max(navBottomInset, imeBottomInset);
        int safeW = Math.max(dp(240), parentW);
        int safeH = Math.max(dp(180), parentH - statusBarTopInset - bottomReserve);

        int cardW = Math.min(dp(420), Math.max(dp(240), safeW - dp(24)));
        int maxH = Math.min(dp(560), Math.max(dp(180), safeH - dp(32)));

        int preferredH = maxH;
        if (activeCardType != null) {
            switch (activeCardType) {
                case DISPLAY:
                    preferredH = Math.min(maxH, dp(404));
                    break;
                case TOUCH:
                    preferredH = Math.min(maxH, dp(468));
                    break;
                case GAMEPAD: {
                    int customCount = VirtualGamepadLayoutStore.load(getContext()).getCustomPresets().size();
                    preferredH = Math.min(maxH, dp(416 + Math.min(customCount, 3) * 52));
                    break;
                }
                case MIC:
                    preferredH = Math.min(maxH, dp(324));
                    break;
                case CLIPBOARD:
                    preferredH = Math.min(maxH, dp(296));
                    break;
                case SHORTCUTS:
                    preferredH = Math.min(maxH, dp(540));
                    break;
            }
        }

        FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) cardContainer.getLayoutParams();
        lp.width = cardW;
        lp.height = preferredH;
        lp.gravity = Gravity.CENTER;
        lp.topMargin = statusBarTopInset / 2;
        lp.bottomMargin = bottomReserve / 2;
        cardContainer.setLayoutParams(lp);
    }

    // ---- Live State Updates from Game.java ----

    public void setHostPlatform(String hostPlatform) {
        this.hostPlatform = hostPlatform;
        if (shortcutsPanel != null) {
            shortcutsPanel.setHostPlatform(hostPlatform);
        }
        if (activeCardType == CardType.TOUCH) {
            refreshTouchCard();
        }
    }

    public void setRemoteRoute(boolean remoteRoute) {
        this.remoteRoute = remoteRoute;
        if (activeCardType == CardType.DISPLAY) {
            refreshDisplayCard();
        }
    }

    public void updateVideoState(boolean available, int width, int height, int fps,
                                 int bitrateBudgetKbps, ManualVideoController.State state,
                                 String errorReason) {
        this.manualVideoAvailable = available;
        if (width > 0 && height > 0) {
            this.currentWidth = width;
            this.currentHeight = height;
        }
        if (fps > 0) {
            this.currentFps = fps;
        }
        if (bitrateBudgetKbps > 0) {
            this.currentBitrateBudgetKbps = bitrateBudgetKbps;
        }
        this.manualVideoState = state != null ? state : ManualVideoController.State.UNAVAILABLE;
        this.manualVideoErrorReason = errorReason;
        if (activeCardType == CardType.DISPLAY) {
            refreshDisplayCard();
        }
    }

    public void updateControlState(int touchMode, boolean gamepadEnabled) {
        this.touchMode = touchMode;
        this.gamepadEnabled = gamepadEnabled;
        if (activeCardType == CardType.TOUCH) {
            refreshTouchCard();
        } else if (activeCardType == CardType.GAMEPAD) {
            refreshGamepadCard();
        }
    }

    public void updateTrackpadSettings(String scrollDirection, String threeFingerMode, float pointerSpeed) {
        this.scrollDirection = TrackpadPreferences.normalizeScrollDirection(scrollDirection);
        this.threeFingerMode = TrackpadPreferences.normalizeThreeFingerMode(threeFingerMode);
        this.pointerSpeed = TrackpadPreferences.clampPointerSpeed(pointerSpeed);
        if (activeCardType == CardType.TOUCH) {
            refreshTouchCard();
        }
    }

    public void refreshGamepadPresetsIfVisible() {
        if (activeCardType == CardType.GAMEPAD) {
            refreshGamepadCard();
            updateCardLayout();
        }
    }

    public void updateMicStatusSnapshot(StatusSnapshot snapshot) {
        this.micSnapshot = snapshot;
        if (activeCardType == CardType.MIC) {
            refreshMicCard();
        }
    }

    public void updateClipboardSyncEnabled(boolean enabled) {
        this.clipboardSyncEnabled = enabled;
        if (activeCardType == CardType.CLIPBOARD && clipboardSyncSwitch != null) {
            clipboardSyncSwitch.setOnCheckedChangeListener(null);
            clipboardSyncSwitch.setChecked(enabled);
            bindClipboardSwitchListener();
        }
    }

    // ---- 1. Display / Video Micro-Card ----

    private void buildDisplayCard() {
        LinearLayout stack = makeScrollableBodyStack();
        Context ctx = getContext();

        // Live status / read-only notice banner
        videoNoticeView = new TextView(ctx);
        videoNoticeView.setTextSize(12.5f);
        videoNoticeView.setPadding(dp(12), dp(10), dp(12), dp(10));
        videoNoticeView.setBackground(SideLanternTheme.roundedRectBordered(
                COLOR_SECTION_BG, COLOR_SECTION_BORDER, Math.max(1, dp(0.75f)), dp(12)));
        stack.addView(videoNoticeView, makeStackLp(0, 12));

        // Resolution Picker
        stack.addView(makeSectionCaption(ctx.getString(R.string.sl_settings_resolution)), makeStackLp(0, 6));
        resolutionPickerBtn = new TextView(ctx);
        resolutionPickerBtn.setTextSize(14.5f);
        resolutionPickerBtn.setTypeface(null, Typeface.BOLD);
        resolutionPickerBtn.setTextColor(COLOR_TEXT_PRIMARY);
        resolutionPickerBtn.setGravity(Gravity.CENTER_VERTICAL);
        resolutionPickerBtn.setPadding(dp(14), dp(12), dp(14), dp(12));
        resolutionPickerBtn.setBackground(SideLanternTheme.roundedRectBordered(
                0x14FFFFFF, 0x26FFFFFF, Math.max(1, dp(0.75f)), dp(12)));
        resolutionPickerBtn.setOnClickListener(v -> showResolutionPickerDialog());
        stack.addView(resolutionPickerBtn, makeStackLp(0, 14));

        // Frame Rate Segmented Row
        stack.addView(makeSectionCaption(ctx.getString(R.string.sl_settings_framerate)), makeStackLp(0, 6));
        fpsRow = new LinearLayout(ctx);
        fpsRow.setOrientation(LinearLayout.HORIZONTAL);
        stack.addView(fpsRow, makeStackLp(0, 14));

        // Bitrate Glass Box
        LinearLayout bitrateBox = makeGlassBox();
        LinearLayout brHeader = new LinearLayout(ctx);
        brHeader.setOrientation(LinearLayout.HORIZONTAL);
        brHeader.setGravity(Gravity.CENTER_VERTICAL);

        bitrateTitleView = new TextView(ctx);
        bitrateTitleView.setTextSize(13.5f);
        bitrateTitleView.setTypeface(null, Typeface.BOLD);
        bitrateTitleView.setTextColor(COLOR_TEXT_PRIMARY);
        brHeader.addView(bitrateTitleView, new LinearLayout.LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f));

        bitrateValueView = new TextView(ctx);
        bitrateValueView.setTextSize(13.5f);
        bitrateValueView.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        bitrateValueView.setTextColor(COLOR_EMERALD);
        brHeader.addView(bitrateValueView);
        bitrateBox.addView(brHeader, makeStackLp(0, 8));

        bitrateSeekBar = new SeekBar(ctx);
        bitrateSeekBar.setMax(BITRATE_STEPS.length - 1);
        styleEmeraldSeekBar(bitrateSeekBar);
        preventParentInterceptOnSeekBar(bitrateSeekBar);
        bitrateSeekBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                if (updatingBitrateSeekBar) return;
                int kbps = BITRATE_STEPS[Math.max(0, Math.min(progress, BITRATE_STEPS.length - 1))];
                bitrateValueView.setText(String.format(Locale.US, "%.1f Mbps", kbps / 1000.0));
            }

            @Override
            public void onStartTrackingTouch(SeekBar seekBar) {
                bitrateDragging = true;
                if (callbacks != null) {
                    callbacks.onBitrateTouchStarted();
                }
            }

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {
                bitrateDragging = false;
                int idx = Math.max(0, Math.min(seekBar.getProgress(), BITRATE_STEPS.length - 1));
                int kbps = BITRATE_STEPS[idx];
                currentBitrateBudgetKbps = kbps;
                bitrateValueView.setText(String.format(Locale.US, "%.1f Mbps", kbps / 1000.0));
                if (callbacks != null) {
                    callbacks.onBitrateCommitted(kbps);
                }
            }
        });
        bitrateBox.addView(bitrateSeekBar, new LinearLayout.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));
        stack.addView(bitrateBox, makeStackLp(0, 4));

        refreshDisplayCard();
    }

    private void refreshDisplayCard() {
        if (videoNoticeView == null || resolutionPickerBtn == null) return;
        Context ctx = getContext();
        boolean updating = manualVideoState == ManualVideoController.State.APPLYING
                || manualVideoState == ManualVideoController.State.LOADING;
        boolean interactive = manualVideoAvailable && !updating;

        // 1. Notice banner
        if (updating) {
            videoNoticeView.setText(manualVideoAvailable ? R.string.sl_manual_applying : R.string.sl_manual_loading);
            videoNoticeView.setTextColor(COLOR_AMBER);
            videoNoticeView.setBackground(SideLanternTheme.roundedRectBordered(
                    SideLanternTheme.withAlpha(COLOR_AMBER, 0x1A),
                    SideLanternTheme.withAlpha(COLOR_AMBER, 0x66),
                    Math.max(1, dp(0.75f)), dp(12)));
        } else if (manualVideoState == ManualVideoController.State.FAILED) {
            String detail = ctx.getString(ManualVideoSettings.getErrorMessageResId(manualVideoErrorReason));
            String prefix = "unconfirmed".equals(manualVideoErrorReason)
                    ? ctx.getString(R.string.sl_manual_compact_unconfirmed)
                    : ctx.getString(R.string.sl_manual_compact_failed);
            videoNoticeView.setText(prefix + " — " + detail);
            videoNoticeView.setTextColor(COLOR_CORAL);
            videoNoticeView.setBackground(SideLanternTheme.roundedRectBordered(
                    SideLanternTheme.withAlpha(COLOR_CORAL, 0x1C),
                    SideLanternTheme.withAlpha(COLOR_CORAL, 0x66),
                    Math.max(1, dp(0.75f)), dp(12)));
        } else if (manualVideoAvailable) {
            videoNoticeView.setText(R.string.sl_manual_ready);
            videoNoticeView.setTextColor(COLOR_EMERALD);
            videoNoticeView.setBackground(SideLanternTheme.roundedRectBordered(
                    SideLanternTheme.withAlpha(COLOR_EMERALD, 0x16),
                    SideLanternTheme.withAlpha(COLOR_EMERALD, 0x52),
                    Math.max(1, dp(0.75f)), dp(12)));
        } else {
            String summary = String.format(Locale.US, "%d × %d · %d FPS · %.1f Mbps\n%s",
                    currentWidth, currentHeight, currentFps, currentBitrateBudgetKbps / 1000.0,
                    ctx.getString(R.string.sl_manual_error_unavailable));
            videoNoticeView.setText(summary);
            videoNoticeView.setTextColor(COLOR_TEXT_SECONDARY);
            videoNoticeView.setBackground(SideLanternTheme.roundedRectBordered(
                    COLOR_SECTION_BG, COLOR_SECTION_BORDER, Math.max(1, dp(0.75f)), dp(12)));
        }

        // 2. Resolution picker text
        String resLabel = currentWidth + " × " + currentHeight;
        for (int i = 0; i < RESOLUTION_PRESETS.length; i++) {
            if (RESOLUTION_PRESETS[i][0] == currentWidth && RESOLUTION_PRESETS[i][1] == currentHeight) {
                resLabel = RESOLUTION_LABELS[i];
                break;
            }
        }
        resolutionPickerBtn.setText(resLabel + "   ▾");
        resolutionPickerBtn.setEnabled(interactive);
        resolutionPickerBtn.setAlpha(interactive ? 1f : 0.48f);

        // 3. FPS segmented row
        fpsRow.removeAllViews();
        List<Integer> fpsValues = new ArrayList<>();
        boolean matchedFps = false;
        for (int fps : STANDARD_FPS) {
            fpsValues.add(fps);
            if (fps == currentFps) matchedFps = true;
        }
        if (!matchedFps && currentFps > 0) {
            fpsValues.add(currentFps);
        }
        for (int i = 0; i < fpsValues.size(); i++) {
            final int fps = fpsValues.get(i);
            TextView seg = makeSegmentButton(fps + " FPS", fps == currentFps);
            seg.setEnabled(interactive);
            seg.setAlpha(interactive ? 1f : 0.48f);
            seg.setOnClickListener(v -> {
                if (interactive && fps != currentFps && callbacks != null) {
                    callbacks.onFrameRateSelected(fps);
                }
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(38), 1f);
            if (i > 0) lp.leftMargin = dp(6);
            fpsRow.addView(seg, lp);
        }

        // 4. Bitrate slider
        bitrateTitleView.setText(remoteRoute
                ? R.string.sl_card_display_remote_bitrate
                : R.string.sl_card_display_bitrate);
        if (!bitrateDragging) {
            updatingBitrateSeekBar = true;
            bitrateSeekBar.setProgress(findClosestBitrateIndex(currentBitrateBudgetKbps));
            bitrateValueView.setText(String.format(Locale.US, "%.1f Mbps", currentBitrateBudgetKbps / 1000.0));
            updatingBitrateSeekBar = false;
        }
        bitrateSeekBar.setEnabled(interactive);
        bitrateSeekBar.setAlpha(interactive ? 1f : 0.48f);
    }

    private void showResolutionPickerDialog() {
        Context ctx = getContext();
        String[] choices = new String[RESOLUTION_LABELS.length + 1];
        int selectedIdx = RESOLUTION_LABELS.length;
        for (int i = 0; i < RESOLUTION_LABELS.length; i++) {
            choices[i] = RESOLUTION_LABELS[i];
            if (RESOLUTION_PRESETS[i][0] == currentWidth && RESOLUTION_PRESETS[i][1] == currentHeight) {
                selectedIdx = i;
            }
        }
        choices[RESOLUTION_LABELS.length] = ctx.getString(R.string.sl_settings_custom) + "…";

        new AlertDialog.Builder(ctx)
                .setTitle(R.string.sl_settings_resolution)
                .setSingleChoiceItems(choices, selectedIdx, (dialog, which) -> {
                    dialog.dismiss();
                    if (which >= 0 && which < RESOLUTION_PRESETS.length) {
                        int w = RESOLUTION_PRESETS[which][0];
                        int h = RESOLUTION_PRESETS[which][1];
                        if ((w != currentWidth || h != currentHeight) && callbacks != null) {
                            callbacks.onResolutionSelected(w, h);
                        }
                    } else {
                        showCustomResolutionDialog();
                    }
                })
                .setNegativeButton(R.string.sl_cancel, null)
                .show();
    }

    private void showCustomResolutionDialog() {
        Context ctx = getContext();
        LinearLayout container = new LinearLayout(ctx);
        container.setOrientation(LinearLayout.VERTICAL);
        container.setPadding(dp(20), dp(12), dp(20), dp(4));

        EditText wInput = new EditText(ctx);
        wInput.setInputType(InputType.TYPE_CLASS_NUMBER);
        wInput.setHint(R.string.sl_settings_custom_width_hint);
        wInput.setText(Integer.toString(currentWidth));
        container.addView(wInput);

        EditText hInput = new EditText(ctx);
        hInput.setInputType(InputType.TYPE_CLASS_NUMBER);
        hInput.setHint(R.string.sl_settings_custom_height_hint);
        hInput.setText(Integer.toString(currentHeight));
        container.addView(hInput);

        new AlertDialog.Builder(ctx)
                .setTitle(R.string.sl_settings_custom_resolution_title)
                .setView(container)
                .setPositiveButton(R.string.sl_ok, (d, which) -> {
                    try {
                        int w = Integer.parseInt(wInput.getText().toString().trim());
                        int h = Integer.parseInt(hInput.getText().toString().trim());
                        if (w < 320 || h < 240 || w > 7680 || h > 4320) {
                            Toast.makeText(ctx, R.string.sl_manual_error_invalid_video_settings, Toast.LENGTH_SHORT).show();
                            return;
                        }
                        if (callbacks != null) {
                            callbacks.onResolutionSelected(w, h);
                        }
                    } catch (NumberFormatException e) {
                        Toast.makeText(ctx, R.string.sl_manual_error_invalid_video_settings, Toast.LENGTH_SHORT).show();
                    }
                })
                .setNegativeButton(R.string.sl_cancel, null)
                .show();
    }

    // ---- 2. Touch & Trackpad Micro-Card ----

    private void buildTouchCard() {
        LinearLayout stack = makeScrollableBodyStack();
        Context ctx = getContext();

        // 1. Touch Mode (hiding Native Multi-Touch on macOS hosts!)
        stack.addView(makeSectionCaption(ctx.getString(R.string.sl_settings_touch)), makeStackLp(0, 6));
        touchModeRow = new LinearLayout(ctx);
        touchModeRow.setOrientation(LinearLayout.HORIZONTAL);
        stack.addView(touchModeRow, makeStackLp(0, 14));

        // 2. Pointer Speed Slider (0.5x - 2.5x)
        LinearLayout speedBox = makeGlassBox();
        LinearLayout speedHeader = new LinearLayout(ctx);
        speedHeader.setOrientation(LinearLayout.HORIZONTAL);
        speedHeader.setGravity(Gravity.CENTER_VERTICAL);

        TextView speedTitle = new TextView(ctx);
        speedTitle.setText(R.string.sl_card_touch_pointer_speed);
        speedTitle.setTextSize(13.5f);
        speedTitle.setTypeface(null, Typeface.BOLD);
        speedTitle.setTextColor(COLOR_TEXT_PRIMARY);
        speedHeader.addView(speedTitle, new LinearLayout.LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f));

        pointerSpeedValueView = new TextView(ctx);
        pointerSpeedValueView.setTextSize(13.5f);
        pointerSpeedValueView.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        pointerSpeedValueView.setTextColor(COLOR_EMERALD);
        speedHeader.addView(pointerSpeedValueView);
        speedBox.addView(speedHeader, makeStackLp(0, 8));

        pointerSpeedSeekBar = new SeekBar(ctx);
        pointerSpeedSeekBar.setMax(TrackpadPreferences.POINTER_SPEED_SEEKBAR_MAX);
        styleEmeraldSeekBar(pointerSpeedSeekBar);
        preventParentInterceptOnSeekBar(pointerSpeedSeekBar);
        pointerSpeedSeekBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                if (updatingPointerSpeedSeekBar) return;
                int percent = TrackpadPreferences.pointerSpeedProgressToPercent(progress);
                float speed = TrackpadPreferences.pointerSpeedPercentToMultiplier(percent);
                pointerSpeedValueView.setText(String.format(Locale.US, "%.1fx", speed));
                if (fromUser && Math.abs(speed - pointerSpeed) > 0.001f) {
                    pointerSpeed = speed;
                    if (callbacks != null) {
                        callbacks.onTrackpadPointerSpeedChanged(speed);
                    }
                }
            }

            @Override
            public void onStartTrackingTouch(SeekBar seekBar) {}

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {
                int percent = TrackpadPreferences.pointerSpeedProgressToPercent(seekBar.getProgress());
                float speed = TrackpadPreferences.pointerSpeedPercentToMultiplier(percent);
                pointerSpeed = speed;
                pointerSpeedValueView.setText(String.format(Locale.US, "%.1fx", speed));
                if (callbacks != null) {
                    callbacks.onTrackpadPointerSpeedChanged(speed);
                }
            }
        });
        speedBox.addView(pointerSpeedSeekBar, new LinearLayout.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));
        stack.addView(speedBox, makeStackLp(0, 14));

        // 3. Scroll Direction
        stack.addView(makeSectionCaption(ctx.getString(R.string.sl_settings_trackpad_scroll_title)), makeStackLp(0, 6));
        scrollDirectionRow = new LinearLayout(ctx);
        scrollDirectionRow.setOrientation(LinearLayout.HORIZONTAL);
        stack.addView(scrollDirectionRow, makeStackLp(0, 14));

        // 4. Three-Finger Gesture
        stack.addView(makeSectionCaption(ctx.getString(R.string.sl_settings_trackpad_three_finger_title)), makeStackLp(0, 6));
        threeFingerRow = new LinearLayout(ctx);
        threeFingerRow.setOrientation(LinearLayout.HORIZONTAL);
        stack.addView(threeFingerRow, makeStackLp(0, 4));

        refreshTouchCard();
    }

    private void refreshTouchCard() {
        if (touchModeRow == null) return;
        Context ctx = getContext();

        // 1. Touch Mode (hide Native Multi-Touch on macOS hosts!)
        touchModeRow.removeAllViews();
        int[] visibleModes = StreamSidebarOverlay.getVisibleTouchModes(hostPlatform);
        for (int i = 0; i < visibleModes.length; i++) {
            final int modeVal = visibleModes[i];
            int labelRes;
            if (modeVal == PreferenceConfiguration.TOUCH_MODE_NATIVE) {
                labelRes = R.string.sl_settings_touch_native;
            } else if (modeVal == PreferenceConfiguration.TOUCH_MODE_TOUCHSCREEN) {
                labelRes = R.string.sl_settings_touchscreen;
            } else {
                labelRes = R.string.sl_settings_touchpad;
            }
            TextView seg = makeSegmentButton(ctx.getString(labelRes), touchMode == modeVal);
            seg.setOnClickListener(v -> {
                if (touchMode != modeVal) {
                    touchMode = modeVal;
                    refreshTouchCard();
                    if (callbacks != null) {
                        callbacks.onTouchModeChanged(modeVal);
                    }
                }
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(38), 1f);
            if (i > 0) lp.leftMargin = dp(6);
            touchModeRow.addView(seg, lp);
        }

        // 2. Pointer Speed
        updatingPointerSpeedSeekBar = true;
        pointerSpeedSeekBar.setProgress(TrackpadPreferences.pointerSpeedPercentToProgress(
                TrackpadPreferences.pointerSpeedMultiplierToPercent(pointerSpeed)));
        pointerSpeedValueView.setText(String.format(Locale.US, "%.1fx", pointerSpeed));
        updatingPointerSpeedSeekBar = false;

        // 3. Scroll Direction
        scrollDirectionRow.removeAllViews();
        String[] scrollVals = new String[]{
                TrackpadPreferences.SCROLL_FOLLOW_HOST,
                TrackpadPreferences.SCROLL_NATURAL,
                TrackpadPreferences.SCROLL_TRADITIONAL
        };
        int[] scrollLabels = new int[]{
                R.string.sl_trackpad_follow_host,
                R.string.sl_trackpad_scroll_natural,
                R.string.sl_trackpad_scroll_traditional
        };
        for (int i = 0; i < scrollVals.length; i++) {
            final String val = scrollVals[i];
            TextView seg = makeSegmentButton(ctx.getString(scrollLabels[i]), val.equals(scrollDirection));
            seg.setOnClickListener(v -> {
                if (!val.equals(scrollDirection)) {
                    scrollDirection = val;
                    refreshTouchCard();
                    if (callbacks != null) {
                        callbacks.onTrackpadScrollDirectionChanged(val);
                    }
                }
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(38), 1f);
            if (i > 0) lp.leftMargin = dp(6);
            scrollDirectionRow.addView(seg, lp);
        }

        // 4. Three-Finger Gesture
        threeFingerRow.removeAllViews();
        String[] tfVals = new String[]{
                TrackpadPreferences.THREE_FINGER_FOLLOW_HOST,
                TrackpadPreferences.THREE_FINGER_DRAG,
                TrackpadPreferences.THREE_FINGER_SYSTEM_GESTURES
        };
        int[] tfLabels = new int[]{
                R.string.sl_trackpad_follow_host,
                R.string.sl_trackpad_three_finger_drag,
                R.string.sl_trackpad_three_finger_gestures
        };
        for (int i = 0; i < tfVals.length; i++) {
            final String val = tfVals[i];
            TextView seg = makeSegmentButton(ctx.getString(tfLabels[i]), val.equals(threeFingerMode));
            seg.setOnClickListener(v -> {
                if (!val.equals(threeFingerMode)) {
                    threeFingerMode = val;
                    refreshTouchCard();
                    if (callbacks != null) {
                        callbacks.onTrackpadThreeFingerModeChanged(val);
                    }
                }
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(38), 1f);
            if (i > 0) lp.leftMargin = dp(6);
            threeFingerRow.addView(seg, lp);
        }
    }

    // ---- 3. Gamepad Presets Micro-Card ----

    private void buildGamepadCard() {
        LinearLayout stack = makeScrollableBodyStack();
        Context ctx = getContext();

        // Row 1: Show Virtual Gamepad switch
        LinearLayout toggleRow = makeGlassBox();
        toggleRow.setOrientation(LinearLayout.HORIZONTAL);
        toggleRow.setGravity(Gravity.CENTER_VERTICAL);
        TextView toggleTitle = new TextView(ctx);
        toggleTitle.setText(R.string.sl_card_gamepad_show_toggle);
        toggleTitle.setTextSize(15f);
        toggleTitle.setTypeface(null, Typeface.BOLD);
        toggleTitle.setTextColor(COLOR_TEXT_PRIMARY);
        toggleRow.addView(toggleTitle, new LinearLayout.LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f));

        gamepadSwitch = makeEmeraldSwitch(ctx, gamepadEnabled);
        gamepadSwitch.setOnCheckedChangeListener((btn, isChecked) -> {
            gamepadEnabled = isChecked;
            if (callbacks != null) {
                callbacks.onGamepadEnabledChanged(isChecked);
            }
        });
        toggleRow.addView(gamepadSwitch);
        stack.addView(toggleRow, makeStackLp(0, 14));

        // Row 2: Selectable preset list
        presetListContainer = new LinearLayout(ctx);
        presetListContainer.setOrientation(LinearLayout.VERTICAL);
        stack.addView(presetListContainer, makeStackLp(0, 14));

        // Row 3: Primary Emerald CTA ("Edit Layout & Macros")
        TextView editBtn = makePrimaryEmeraldButton(ctx.getString(R.string.sl_card_gamepad_edit_layout));
        editBtn.setOnClickListener(v -> {
            if (callbacks != null) {
                callbacks.onEditGamepadLayout();
            }
        });
        stack.addView(editBtn, makeStackLp(0, 4));

        refreshGamepadCard();
    }

    private void refreshGamepadCard() {
        if (presetListContainer == null) return;
        Context ctx = getContext();
        if (gamepadSwitch != null && gamepadSwitch.isChecked() != gamepadEnabled) {
            gamepadSwitch.setOnCheckedChangeListener(null);
            gamepadSwitch.setChecked(gamepadEnabled);
            gamepadSwitch.setOnCheckedChangeListener((btn, isChecked) -> {
                gamepadEnabled = isChecked;
                if (callbacks != null) {
                    callbacks.onGamepadEnabledChanged(isChecked);
                }
            });
        }

        VirtualGamepadLayoutDocument doc = VirtualGamepadLayoutStore.load(ctx);
        boolean portrait = ctx.getResources().getConfiguration().orientation == Configuration.ORIENTATION_PORTRAIT;
        VirtualGamepadLayoutProfile activeProfile = portrait ? doc.portrait : doc.landscape;
        String activeCustomId = doc.activeCustomPresetId;
        String activeBuiltInId = (activeCustomId == null || activeCustomId.isEmpty())
                ? (activeProfile != null ? activeProfile.presetId : null)
                : null;

        presetListContainer.removeAllViews();

        // 1. Custom presets (if any)
        List<VirtualGamepadLayoutDocument.CustomPreset> customPresets = doc.getCustomPresets();
        if (!customPresets.isEmpty()) {
            presetListContainer.addView(
                    makeSectionCaption(ctx.getString(R.string.sl_card_gamepad_my_presets)),
                    makeStackLp(0, 6));
            for (VirtualGamepadLayoutDocument.CustomPreset preset : customPresets) {
                boolean selected = activeCustomId != null && activeCustomId.equals(preset.id);
                int macroCount = Math.max(
                        preset.landscape != null ? preset.landscape.getMacros().size() : 0,
                        preset.portrait != null ? preset.portrait.getMacros().size() : 0);
                String subtitle = macroCount > 0
                        ? ctx.getString(R.string.sl_card_gamepad_macro_count_format, macroCount)
                        : null;
                View row = makePresetRow(preset.name, subtitle, selected, () -> {
                    if (callbacks != null) {
                        callbacks.onSelectCustomGamepadPreset(preset.id);
                    }
                    refreshGamepadCard();
                });
                presetListContainer.addView(row, makeStackLp(0, 8));
            }
        }

        // 2. Built-in templates
        presetListContainer.addView(
                makeSectionCaption(ctx.getString(R.string.sl_card_gamepad_builtin_templates)),
                makeStackLp(customPresets.isEmpty() ? 0 : 6, 6));

        String[][] builtIns = new String[][]{
                {VirtualGamepadLayoutStore.PRESET_DEFAULT, ctx.getString(R.string.sl_osc_editor_preset_default)},
                {VirtualGamepadLayoutStore.PRESET_COMPACT, ctx.getString(R.string.sl_osc_editor_preset_compact)},
                {VirtualGamepadLayoutStore.PRESET_FPS, ctx.getString(R.string.sl_osc_editor_preset_fps)},
                {VirtualGamepadLayoutStore.PRESET_MINIMAL, ctx.getString(R.string.sl_osc_editor_preset_minimal)}
        };
        for (String[] entry : builtIns) {
            final String presetId = entry[0];
            boolean selected = presetId.equals(activeBuiltInId);
            View row = makePresetRow(entry[1], null, selected, () -> {
                if (callbacks != null) {
                    callbacks.onSelectBuiltInGamepadPreset(presetId);
                }
                refreshGamepadCard();
            });
            presetListContainer.addView(row, makeStackLp(0, 8));
        }
    }

    private View makePresetRow(String title, String subtitle, boolean selected, Runnable onClick) {
        Context ctx = getContext();
        LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(14), dp(10), dp(14), dp(10));
        row.setMinimumHeight(dp(44));
        row.setBackground(SideLanternTheme.roundedRectBordered(
                selected ? SideLanternTheme.withAlpha(COLOR_EMERALD, 0x29) : 0x0FFFFFFF,
                selected ? COLOR_EMERALD : COLOR_SECTION_BORDER,
                Math.max(1, dp(selected ? 1f : 0.5f)),
                dp(12)));

        LinearLayout textCol = new LinearLayout(ctx);
        textCol.setOrientation(LinearLayout.VERTICAL);

        TextView titleTv = new TextView(ctx);
        titleTv.setText(title);
        titleTv.setTextSize(14.5f);
        titleTv.setTypeface(null, selected ? Typeface.BOLD : Typeface.NORMAL);
        titleTv.setTextColor(selected ? COLOR_EMERALD : COLOR_TEXT_PRIMARY);
        titleTv.setMaxLines(1);
        titleTv.setEllipsize(TextUtils.TruncateAt.END);
        textCol.addView(titleTv);

        if (subtitle != null && !subtitle.isEmpty()) {
            TextView subTv = new TextView(ctx);
            subTv.setText(subtitle);
            subTv.setTextSize(11.5f);
            subTv.setTextColor(COLOR_TEXT_SECONDARY);
            textCol.addView(subTv);
        }
        row.addView(textCol, new LinearLayout.LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f));

        TextView checkTv = new TextView(ctx);
        checkTv.setText(selected ? "✓" : "○");
        checkTv.setTextSize(16f);
        checkTv.setTypeface(null, Typeface.BOLD);
        checkTv.setTextColor(selected ? COLOR_EMERALD : 0x55FFFFFF);
        row.addView(checkTv);

        row.setOnClickListener(v -> onClick.run());
        return row;
    }

    // ---- 4. Microphone Micro-Card ----

    private void buildMicCard() {
        LinearLayout stack = makeScrollableBodyStack();
        Context ctx = getContext();

        // Mode selector (Off / Auto / Manual)
        stack.addView(makeSectionCaption(ctx.getString(R.string.sl_settings_mic_mode_title)), makeStackLp(0, 6));
        micModeRow = new LinearLayout(ctx);
        micModeRow.setOrientation(LinearLayout.HORIZONTAL);
        stack.addView(micModeRow, makeStackLp(0, 14));

        // Quick Mute / Unmute / Start / Stop / Permission button
        micQuickActionBtn = new TextView(ctx);
        micQuickActionBtn.setTextSize(15f);
        micQuickActionBtn.setTypeface(null, Typeface.BOLD);
        micQuickActionBtn.setGravity(Gravity.CENTER);
        micQuickActionBtn.setMinimumHeight(dp(46));
        micQuickActionBtn.setPadding(dp(14), dp(12), dp(14), dp(12));
        micQuickActionBtn.setOnClickListener(v -> {
            if (callbacks != null) {
                callbacks.onMicToggleMuteOrManual();
            }
        });
        stack.addView(micQuickActionBtn, makeStackLp(0, 12));

        // Live status caption
        micStatusView = new TextView(ctx);
        micStatusView.setTextSize(12.5f);
        micStatusView.setPadding(dp(4), 0, dp(4), 0);
        stack.addView(micStatusView, makeStackLp(0, 4));

        refreshMicCard();
    }

    private void refreshMicCard() {
        if (micModeRow == null || micQuickActionBtn == null) return;
        Context ctx = getContext();
        StatusSnapshot snap = micSnapshot;
        MicMode activeMode = (snap != null && snap.mode != null) ? snap.mode : MicMode.AUTO;

        // 1. Mode segmented row: Off | Auto | Manual
        micModeRow.removeAllViews();
        MicMode[] modes = new MicMode[]{MicMode.OFF, MicMode.AUTO, MicMode.MANUAL};
        int[] labels = new int[]{R.string.sl_mic_mode_off, R.string.sl_mic_mode_auto, R.string.sl_mic_mode_manual};
        for (int i = 0; i < modes.length; i++) {
            final MicMode mode = modes[i];
            TextView seg = makeSegmentButton(ctx.getString(labels[i]), activeMode == mode);
            seg.setOnClickListener(v -> {
                if (activeMode != mode && callbacks != null) {
                    callbacks.onMicModeSelected(mode);
                }
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(38), 1f);
            if (i > 0) lp.leftMargin = dp(6);
            micModeRow.addView(seg, lp);
        }

        // 2. Badge, Quick Action, Status caption
        String badgeText = ctx.getString(R.string.sl_mic_badge_standby);
        int badgeColor = 0xA6FFFFFF;
        String statusText = ctx.getString(activeMode == MicMode.MANUAL
                ? R.string.sl_mic_status_idle_manual
                : R.string.sl_mic_status_idle_auto);
        int statusColor = COLOR_TEXT_SECONDARY;

        String btnTitle = ctx.getString(R.string.sl_mic_action_mute);
        int btnTint = COLOR_EMERALD;
        boolean btnEnabled = true;

        if (snap == null || !snap.supported) {
            badgeText = ctx.getString(R.string.sl_mic_mode_off);
            statusText = ctx.getString(R.string.sl_mic_status_unavailable);
            btnEnabled = false;
        } else if (!snap.hostEnabled) {
            badgeText = ctx.getString(R.string.sl_mic_mode_off);
            statusText = ctx.getString(R.string.sl_mic_status_host_disabled);
            btnEnabled = false;
        } else if (snap.mode == MicMode.OFF) {
            badgeText = ctx.getString(R.string.sl_mic_mode_off);
            statusText = ctx.getString(R.string.sl_mic_status_off);
            btnTitle = ctx.getString(R.string.sl_mic_action_enable_manual);
        } else if (snap.uiState == MicUiState.DRIVER_UNAVAILABLE) {
            badgeText = ctx.getString(R.string.sl_mic_badge_driver_unavailable);
            badgeColor = COLOR_AMBER;
            statusText = ctx.getString(R.string.sl_mic_status_driver_unavailable);
            statusColor = COLOR_AMBER;
            btnEnabled = false;
        } else if (snap.uiState == MicUiState.PERMISSION_REQUIRED) {
            badgeText = ctx.getString(R.string.sl_mic_badge_permission);
            badgeColor = COLOR_AMBER;
            statusText = ctx.getString(R.string.sl_mic_status_permission_required);
            statusColor = COLOR_AMBER;
            btnTitle = ctx.getString(R.string.sl_mic_action_grant_permission);
            btnTint = COLOR_AMBER;
        } else if (snap.uiState == MicUiState.ERROR) {
            badgeText = ctx.getString(R.string.sl_mic_badge_error);
            badgeColor = COLOR_CORAL;
            statusText = ctx.getString(R.string.sl_mic_status_error);
            statusColor = COLOR_CORAL;
            btnTitle = ctx.getString(snap.mode == MicMode.MANUAL
                    ? R.string.sl_mic_action_start
                    : R.string.sl_mic_action_unmute);
            btnTint = COLOR_CORAL;
        } else if (snap.muted || snap.uiState == MicUiState.MUTED) {
            badgeText = ctx.getString(R.string.sl_mic_badge_muted);
            badgeColor = COLOR_AMBER;
            statusText = ctx.getString(R.string.sl_mic_status_muted);
            statusColor = COLOR_AMBER;
            btnTitle = ctx.getString(R.string.sl_mic_action_unmute);
            btnTint = COLOR_AMBER;
        } else if (snap.capturing
                || snap.uiState == MicUiState.DEMANDED_ACTIVE
                || snap.uiState == MicUiState.MANUAL_ACTIVE) {
            badgeText = ctx.getString(R.string.sl_mic_badge_live);
            badgeColor = COLOR_EMERALD;
            statusText = ctx.getString(snap.uiState == MicUiState.MANUAL_ACTIVE
                    ? R.string.sl_mic_status_recording_manual
                    : R.string.sl_mic_status_recording_auto);
            statusColor = COLOR_EMERALD;
            btnTitle = ctx.getString(snap.mode == MicMode.MANUAL
                    ? R.string.sl_mic_action_stop
                    : R.string.sl_mic_action_mute);
            btnTint = COLOR_CORAL;
        } else if (snap.mode == MicMode.MANUAL) {
            btnTitle = ctx.getString(R.string.sl_mic_action_start);
        }

        headerBadgeView.setText(badgeText);
        headerBadgeView.setTextColor(badgeColor);
        headerBadgeView.setBackground(SideLanternTheme.roundedRect(
                SideLanternTheme.withAlpha(badgeColor, 0x2E), dp(9)));

        micQuickActionBtn.setText(btnTitle);
        micQuickActionBtn.setTextColor(btnTint);
        micQuickActionBtn.setBackground(SideLanternTheme.roundedRectBordered(
                SideLanternTheme.withAlpha(btnTint, 0x24),
                SideLanternTheme.withAlpha(btnTint, 0x70),
                Math.max(1, dp(0.85f)), dp(14)));
        micQuickActionBtn.setEnabled(btnEnabled);
        micQuickActionBtn.setAlpha(btnEnabled ? 1f : 0.45f);

        micStatusView.setText(statusText);
        micStatusView.setTextColor(statusColor);
    }

    // ---- 5. Clipboard Micro-Card ----

    private void buildClipboardCard() {
        LinearLayout stack = makeScrollableBodyStack();
        Context ctx = getContext();

        // 1. Bidirectional Auto-Sync switch box
        LinearLayout syncBox = makeGlassBox();
        LinearLayout syncHeader = new LinearLayout(ctx);
        syncHeader.setOrientation(LinearLayout.HORIZONTAL);
        syncHeader.setGravity(Gravity.CENTER_VERTICAL);

        TextView syncTitle = new TextView(ctx);
        syncTitle.setText(R.string.sl_card_clipboard_auto_sync);
        syncTitle.setTextSize(15f);
        syncTitle.setTypeface(null, Typeface.BOLD);
        syncTitle.setTextColor(COLOR_TEXT_PRIMARY);
        syncHeader.addView(syncTitle, new LinearLayout.LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f));

        clipboardSyncSwitch = makeEmeraldSwitch(ctx, clipboardSyncEnabled);
        bindClipboardSwitchListener();
        syncHeader.addView(clipboardSyncSwitch);
        syncBox.addView(syncHeader, makeStackLp(0, 6));

        TextView descTv = new TextView(ctx);
        descTv.setText(R.string.sl_card_clipboard_description);
        descTv.setTextSize(12.5f);
        descTv.setTextColor(COLOR_TEXT_SECONDARY);
        syncBox.addView(descTv);
        stack.addView(syncBox, makeStackLp(0, 14));

        // 2. Prominent Send Clipboard to Host button
        sendClipboardBtn = makePrimaryEmeraldButton(ctx.getString(R.string.sl_card_clipboard_send_to_host));
        sendClipboardBtn.setOnClickListener(v -> handleSendClipboardClicked());
        stack.addView(sendClipboardBtn, makeStackLp(0, 10));

        // 3. Inline live status feedback
        clipboardStatusView = new TextView(ctx);
        clipboardStatusView.setTextSize(12.5f);
        clipboardStatusView.setTypeface(null, Typeface.BOLD);
        clipboardStatusView.setPadding(dp(4), 0, dp(4), 0);
        if (clipboardStatusMessage != null && !clipboardStatusMessage.isEmpty()) {
            clipboardStatusView.setText(clipboardStatusMessage);
            clipboardStatusView.setTextColor(clipboardStatusIsError ? COLOR_CORAL : COLOR_EMERALD);
            clipboardStatusView.setVisibility(VISIBLE);
        } else {
            clipboardStatusView.setVisibility(GONE);
        }
        stack.addView(clipboardStatusView, makeStackLp(0, 4));
    }

    private void bindClipboardSwitchListener() {
        if (clipboardSyncSwitch == null) return;
        clipboardSyncSwitch.setOnCheckedChangeListener((btn, isChecked) -> {
            clipboardSyncEnabled = isChecked;
            if (callbacks != null) {
                callbacks.onClipboardSyncChanged(isChecked);
            }
        });
    }

    private void handleSendClipboardClicked() {
        if (callbacks == null || sendClipboardBtn == null || clipboardStatusView == null) {
            return;
        }
        sendClipboardBtn.setEnabled(false);
        sendClipboardBtn.setAlpha(0.6f);
        clipboardStatusView.setText(R.string.sl_card_clipboard_sending);
        clipboardStatusView.setTextColor(COLOR_TEXT_SECONDARY);
        clipboardStatusView.setVisibility(VISIBLE);

        callbacks.onSendClipboard((statusMessage, isError) -> post(() -> {
            clipboardStatusMessage = statusMessage;
            clipboardStatusIsError = isError;
            if (sendClipboardBtn != null) {
                sendClipboardBtn.setEnabled(true);
                sendClipboardBtn.setAlpha(1f);
            }
            if (clipboardStatusView != null) {
                if (statusMessage != null && !statusMessage.isEmpty()) {
                    clipboardStatusView.setText(statusMessage);
                    clipboardStatusView.setTextColor(isError ? COLOR_CORAL : COLOR_EMERALD);
                    clipboardStatusView.setVisibility(VISIBLE);
                } else {
                    clipboardStatusView.setVisibility(GONE);
                }
            }
        }));
    }

    // ---- 6. Shortcuts Micro-Card ----

    private void buildShortcutsCard() {
        shortcutsPanel = new KeyboardShortcutsPanel(getContext(), shortcutStore, true);
        shortcutsPanel.setHostPlatform(hostPlatform);
        shortcutsPanel.setCallbacks(new KeyboardShortcutsPanel.Callbacks() {
            @Override
            public void onTriggerShortcut(KeyboardShortcut shortcut) {
                if (callbacks != null) {
                    callbacks.onTriggerShortcut(shortcut);
                }
            }

            @Override
            public void onEditingStarted() {
                if (callbacks != null) {
                    callbacks.onShortcutEditorOpened();
                }
            }
        });
        bodyHost.addView(shortcutsPanel, new FrameLayout.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
    }

    // ---- Shared UI Builders ----

    private LinearLayout makeScrollableBodyStack() {
        ScrollView scroll = new ScrollView(getContext());
        scroll.setVerticalScrollBarEnabled(true);
        LinearLayout stack = new LinearLayout(getContext());
        stack.setOrientation(LinearLayout.VERTICAL);
        stack.setPadding(dp(16), dp(14), dp(16), dp(16));
        scroll.addView(stack, new ViewGroup.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));
        bodyHost.addView(scroll, new FrameLayout.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
        return stack;
    }

    private LinearLayout makeGlassBox() {
        LinearLayout box = new LinearLayout(getContext());
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(14), dp(12), dp(14), dp(12));
        box.setBackground(SideLanternTheme.roundedRectBordered(
                COLOR_SECTION_BG, COLOR_SECTION_BORDER, Math.max(1, dp(0.5f)), dp(14)));
        return box;
    }

    private TextView makeSectionCaption(String text) {
        TextView tv = new TextView(getContext());
        tv.setText(text);
        tv.setTextSize(12f);
        tv.setTypeface(null, Typeface.BOLD);
        tv.setTextColor(COLOR_TEXT_SECONDARY);
        tv.setMaxLines(1);
        return tv;
    }

    private TextView makeSegmentButton(String title, boolean selected) {
        TextView tv = new TextView(getContext());
        tv.setText(title);
        tv.setTextSize(12.5f);
        tv.setTypeface(null, selected ? Typeface.BOLD : Typeface.NORMAL);
        tv.setTextColor(selected ? COLOR_EMERALD : 0xBDFFFFFF);
        tv.setGravity(Gravity.CENTER);
        tv.setMaxLines(1);
        tv.setEllipsize(TextUtils.TruncateAt.END);
        tv.setPadding(dp(6), 0, dp(6), 0);
        tv.setBackground(SideLanternTheme.roundedRectBordered(
                selected ? SideLanternTheme.withAlpha(COLOR_EMERALD, 0x45) : 0x12FFFFFF,
                selected ? SideLanternTheme.withAlpha(COLOR_EMERALD, 0xB0) : 0x1AFFFFFF,
                Math.max(1, dp(selected ? 1f : 0.5f)),
                dp(10)));
        return tv;
    }

    private TextView makePrimaryEmeraldButton(String title) {
        TextView btn = new TextView(getContext());
        btn.setText(title);
        btn.setTextSize(15f);
        btn.setTypeface(null, Typeface.BOLD);
        btn.setTextColor(Color.WHITE);
        btn.setGravity(Gravity.CENTER);
        btn.setMinimumHeight(dp(46));
        btn.setPadding(dp(14), dp(12), dp(14), dp(12));
        btn.setBackground(SideLanternTheme.roundedRectBordered(
                COLOR_EMERALD_FILL,
                SideLanternTheme.withAlpha(COLOR_EMERALD, 0x8C),
                Math.max(1, dp(0.75f)),
                dp(14)));
        return btn;
    }

    private Switch makeEmeraldSwitch(Context ctx, boolean checked) {
        Switch sw = new Switch(ctx);
        sw.setChecked(checked);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            ColorStateList thumbTint = new ColorStateList(
                    new int[][]{new int[]{android.R.attr.state_checked}, new int[]{}},
                    new int[]{COLOR_EMERALD, 0xFFD0D8D4});
            ColorStateList trackTint = new ColorStateList(
                    new int[][]{new int[]{android.R.attr.state_checked}, new int[]{}},
                    new int[]{SideLanternTheme.withAlpha(COLOR_EMERALD, 0x66), 0x33FFFFFF});
            sw.setThumbTintList(thumbTint);
            sw.setTrackTintList(trackTint);
        }
        return sw;
    }

    private void styleEmeraldSeekBar(SeekBar seekBar) {
        ColorStateList tint = ColorStateList.valueOf(COLOR_EMERALD);
        seekBar.setProgressTintList(tint);
        seekBar.setThumbTintList(tint);
        seekBar.setProgressBackgroundTintList(ColorStateList.valueOf(0x33FFFFFF));
    }

    private static void preventParentInterceptOnSeekBar(SeekBar seekBar) {
        seekBar.setOnTouchListener((v, event) -> {
            int action = event.getActionMasked();
            if (action == MotionEvent.ACTION_DOWN) {
                if (v.getParent() != null) {
                    v.getParent().requestDisallowInterceptTouchEvent(true);
                }
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                if (v.getParent() != null) {
                    v.getParent().requestDisallowInterceptTouchEvent(false);
                }
            }
            return false;
        });
    }

    private LinearLayout.LayoutParams makeStackLp(int topMarginDp, int bottomMarginDp) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(topMarginDp);
        lp.bottomMargin = dp(bottomMarginDp);
        return lp;
    }

    private static int findClosestBitrateIndex(int kbps) {
        for (int i = 0; i < BITRATE_STEPS.length; i++) {
            if (kbps <= BITRATE_STEPS[i]) {
                return i;
            }
        }
        return BITRATE_STEPS.length - 1;
    }

    private int dp(float v) {
        return SideLanternTheme.dp(getContext(), v);
    }
}
