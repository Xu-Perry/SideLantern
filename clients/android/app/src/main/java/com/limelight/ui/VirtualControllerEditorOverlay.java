package com.limelight.ui;

import android.app.AlertDialog;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import com.limelight.R;
import com.limelight.binding.input.virtual_controller.VirtualController;
import com.limelight.binding.input.virtual_controller.VirtualGamepadElementLayout;
import com.limelight.binding.input.virtual_controller.VirtualGamepadLayoutDocument;
import com.limelight.binding.input.virtual_controller.VirtualGamepadLayoutProfile;
import com.limelight.binding.input.virtual_controller.VirtualGamepadLayoutStore;
import com.limelight.binding.input.virtual_controller.VirtualGamepadMacroButton;
import com.limelight.preferences.PreferenceConfiguration;

import org.json.JSONException;

import java.util.List;
import java.util.Locale;

/**
 * In-stream interactive layout editor for the virtual gamepad:
 * - Suspends stream touch & zoom while open
 * - Renders alignment grid, safe-area frame, and live selection/drag crosshairs
 * - Supports drag-to-reposition (safe-area clamped), tap-to-select, per-element scale (0.6x-1.8x),
 *   global/selected opacity (5%-100%) with auto-focus & inherit reset, hide/restore chips, presets,
 *   cross-platform .slgamepad export/import, auto-switching Landscape/Portrait profile indicator,
 *   collapse/expand & top/bottom dock toggles, Reset, Cancel, and Save.
 */
public class VirtualControllerEditorOverlay extends FrameLayout {
    public interface Callbacks {
        void onClosed(boolean saved);

        default void onRequestExportPreset(String suggestedFilename, String presetJson) {}

        default void onRequestImportPreset() {}
    }

    private static final int SCALE_STEPS = 24; // 0.60 .. 1.80 in 0.05 increments
    private static final int OPACITY_MIN_PERCENT = 5;
    private static final int OPACITY_MAX_PERCENT = 100;

    private Callbacks callbacks;
    private VirtualController virtualController;
    private VirtualGamepadLayoutDocument initialDoc;
    private VirtualGamepadLayoutDocument draftDoc;
    private String selectedKey = null;
    private boolean opacityScopeSelected = false;
    private boolean dockedBottom = false;
    private boolean inspectorCollapsed = false;
    private boolean updatingSeekBars = false;

    // Touch / drag state
    private final float touchSlopPx;
    private int activePointerId = MotionEvent.INVALID_POINTER_ID;
    private String dragKey = null;
    private float downX;
    private float downY;
    private float dragOffsetX;
    private float dragOffsetY;
    private boolean dragging = false;

    // Paints for grid, safe-area frame, element outlines, and selection label
    private final Paint gridPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint centerAxisPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint safeFramePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint elementOutlinePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint macroOutlinePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint selectedFillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint selectedStrokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint dragGuidePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint badgeBgPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint badgeTextPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF scratchRect = new RectF();

    // Floating inspector views
    private final LinearLayout inspectorCard;
    private final LinearLayout inspectorBody;
    private final TextView profileBadgeView;
    private final TextView collapseToggleBtn;
    private final TextView dockToggleBtn;
    private final LinearLayout presetRow;
    private final TextView tapHintView;
    private final LinearLayout selectedSection;
    private final TextView selectedNameView;
    private final TextView scaleValueView;
    private final TextView editMacroBtn;
    private final TextView deleteMacroBtn;
    private final SeekBar scaleSeekBar;
    private final TextView opacityScopeGlobalChip;
    private final TextView opacityScopeSelectedChip;
    private final TextView opacityInheritChip;
    private final TextView opacityValueView;
    private final SeekBar opacitySeekBar;
    private final LinearLayout hiddenContainer;
    private final LinearLayout hiddenChipsRow;
    private AlertDialog activeMacroDialog;
    private AlertDialog activeUtilityDialog;

    public VirtualControllerEditorOverlay(Context context) {
        super(context);
        setVisibility(GONE);
        setWillNotDraw(false);
        touchSlopPx = ViewConfiguration.get(context).getScaledTouchSlop();

        initPaints(context);

        inspectorCard = new LinearLayout(context);
        inspectorCard.setOrientation(LinearLayout.VERTICAL);
        inspectorCard.setClickable(true);
        inspectorCard.setPadding(dp(10), dp(8), dp(10), dp(8));
        inspectorCard.setBackground(SideLanternTheme.roundedRectBordered(
                SideLanternTheme.withAlpha(SideLanternTheme.background(context), 0xEE),
                SideLanternTheme.divider(context),
                dp(1),
                dp(14)));

        // Row 1: Scroll-safe header row (Profile badge + collapse + dock flip + Reset / Cancel / Save)
        HorizontalScrollView headerScroll = new HorizontalScrollView(context);
        headerScroll.setHorizontalScrollBarEnabled(false);
        headerScroll.setFillViewport(true);

        LinearLayout headerRow = new LinearLayout(context);
        headerRow.setOrientation(LinearLayout.HORIZONTAL);
        headerRow.setGravity(Gravity.CENTER_VERTICAL);

        profileBadgeView = new TextView(context);
        profileBadgeView.setTextSize(11);
        profileBadgeView.setTypeface(null, Typeface.BOLD);
        profileBadgeView.setSingleLine(true);
        profileBadgeView.setEllipsize(TextUtils.TruncateAt.END);
        profileBadgeView.setMaxWidth(dp(136));
        profileBadgeView.setPadding(dp(7), dp(4), dp(7), dp(4));
        int gold = SideLanternTheme.accentGold(context);
        profileBadgeView.setTextColor(gold);
        profileBadgeView.setBackground(SideLanternTheme.roundedRect(
                SideLanternTheme.withAlpha(gold, 0x26), dp(8)));
        headerRow.addView(profileBadgeView);

        View spacer = new View(context);
        headerRow.addView(spacer, new LinearLayout.LayoutParams(dp(4), 1, 1f));

        collapseToggleBtn = makeCompactButton("▴", SideLanternTheme.textSecondary(context),
                SideLanternTheme.surface(context));
        collapseToggleBtn.setOnClickListener(v -> {
            inspectorCollapsed = !inspectorCollapsed;
            updateCollapseState();
        });
        addWithLeftMargin(headerRow, collapseToggleBtn, dp(4));

        dockToggleBtn = makeCompactButton("⇅", SideLanternTheme.textSecondary(context),
                SideLanternTheme.surface(context));
        dockToggleBtn.setOnClickListener(v -> {
            dockedBottom = !dockedBottom;
            updateInspectorPosition();
        });
        addWithLeftMargin(headerRow, dockToggleBtn, dp(4));

        TextView resetBtn = makeCompactButton(
                context.getString(R.string.sl_osc_editor_reset),
                SideLanternTheme.textPrimary(context),
                SideLanternTheme.surface(context));
        resetBtn.setOnClickListener(v -> resetCurrentProfile());
        addWithLeftMargin(headerRow, resetBtn, dp(4));

        TextView cancelBtn = makeCompactButton(
                context.getString(R.string.sl_cancel),
                SideLanternTheme.textPrimary(context),
                SideLanternTheme.surface(context));
        cancelBtn.setOnClickListener(v -> requestCancel());
        addWithLeftMargin(headerRow, cancelBtn, dp(4));

        int onAccent = SideLanternTheme.isDarkMode(context) ? 0xFF0E1210 : Color.WHITE;
        TextView saveBtn = makeCompactButton(
                context.getString(R.string.sl_osc_editor_save),
                onAccent,
                SideLanternTheme.accent(context));
        saveBtn.setTypeface(null, Typeface.BOLD);
        saveBtn.setOnClickListener(v -> saveAndClose());
        addWithLeftMargin(headerRow, saveBtn, dp(4));

        headerScroll.addView(headerRow, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        inspectorCard.addView(headerScroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // Collapsible inspector body
        inspectorBody = new LinearLayout(context);
        inspectorBody.setOrientation(LinearLayout.VERTICAL);
        inspectorCard.addView(inspectorBody, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // Row 2: "+ Macro" action button + horizontally scrollable Presets
        LinearLayout presetsBar = new LinearLayout(context);
        presetsBar.setOrientation(LinearLayout.HORIZONTAL);
        presetsBar.setGravity(Gravity.CENTER_VERTICAL);

        int accentColor = SideLanternTheme.accent(context);
        TextView addMacroBtn = makeCompactButton(
                context.getString(R.string.sl_osc_macro_add),
                accentColor,
                SideLanternTheme.withAlpha(accentColor, 0x26));
        addMacroBtn.setTypeface(null, Typeface.BOLD);
        addMacroBtn.setOnClickListener(v -> openCreateMacroDialog());
        presetsBar.addView(addMacroBtn, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView savePresetBtn = makeCompactButton(
                context.getString(R.string.sl_osc_preset_save_btn),
                gold,
                SideLanternTheme.withAlpha(gold, 0x26));
        savePresetBtn.setTypeface(null, Typeface.BOLD);
        savePresetBtn.setOnClickListener(v -> openSaveCustomPresetDialog());
        addWithLeftMargin(presetsBar, savePresetBtn, dp(4));

        HorizontalScrollView presetScroll = new HorizontalScrollView(context);
        presetScroll.setHorizontalScrollBarEnabled(false);
        presetRow = new LinearLayout(context);
        presetRow.setOrientation(LinearLayout.HORIZONTAL);
        presetScroll.addView(presetRow);
        LinearLayout.LayoutParams presetScrollLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        presetScrollLp.leftMargin = dp(6);
        presetsBar.addView(presetScroll, presetScrollLp);

        LinearLayout.LayoutParams presetLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        presetLp.topMargin = dp(6);
        inspectorBody.addView(presetsBar, presetLp);

        // Row 3a: Hint when no control selected
        tapHintView = new TextView(context);
        tapHintView.setText(R.string.sl_osc_editor_tap_hint);
        tapHintView.setTextColor(SideLanternTheme.textSecondary(context));
        tapHintView.setTextSize(11);
        tapHintView.setGravity(Gravity.CENTER_HORIZONTAL);
        LinearLayout.LayoutParams hintLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        hintLp.topMargin = dp(6);
        inspectorBody.addView(tapHintView, hintLp);

        // Row 3b: Selected control section (header row + full-width Scale SeekBar)
        selectedSection = new LinearLayout(context);
        selectedSection.setOrientation(LinearLayout.VERTICAL);
        selectedSection.setVisibility(GONE);

        HorizontalScrollView selectedHeaderScroll = new HorizontalScrollView(context);
        selectedHeaderScroll.setHorizontalScrollBarEnabled(false);
        selectedHeaderScroll.setFillViewport(true);

        LinearLayout selectedHeaderRow = new LinearLayout(context);
        selectedHeaderRow.setOrientation(LinearLayout.HORIZONTAL);
        selectedHeaderRow.setGravity(Gravity.CENTER_VERTICAL);

        selectedNameView = new TextView(context);
        selectedNameView.setTextSize(12);
        selectedNameView.setTypeface(null, Typeface.BOLD);
        selectedNameView.setTextColor(SideLanternTheme.accent(context));
        selectedNameView.setSingleLine(true);
        selectedNameView.setEllipsize(TextUtils.TruncateAt.END);
        selectedNameView.setMaxWidth(dp(96));
        selectedHeaderRow.addView(selectedNameView);

        TextView sizeLabel = new TextView(context);
        sizeLabel.setText(R.string.sl_osc_editor_size);
        sizeLabel.setTextSize(11);
        sizeLabel.setTextColor(SideLanternTheme.textSecondary(context));
        addWithLeftMargin(selectedHeaderRow, sizeLabel, dp(8));

        scaleValueView = new TextView(context);
        scaleValueView.setTextSize(11);
        scaleValueView.setTextColor(SideLanternTheme.textPrimary(context));
        scaleValueView.setSingleLine(true);
        addWithLeftMargin(selectedHeaderRow, scaleValueView, dp(4));

        View selSpacer = new View(context);
        selectedHeaderRow.addView(selSpacer, new LinearLayout.LayoutParams(0, 1, 1f));

        editMacroBtn = makeCompactButton(
                context.getString(R.string.sl_osc_macro_edit),
                accentColor,
                SideLanternTheme.withAlpha(accentColor, 0x24));
        editMacroBtn.setOnClickListener(v -> openEditSelectedMacroDialog());
        editMacroBtn.setVisibility(GONE);
        addWithLeftMargin(selectedHeaderRow, editMacroBtn, dp(4));

        int danger = SideLanternTheme.dangerRed(context);
        deleteMacroBtn = makeCompactButton(
                context.getString(R.string.sl_osc_macro_delete),
                danger,
                SideLanternTheme.withAlpha(danger, 0x24));
        deleteMacroBtn.setOnClickListener(v -> deleteSelectedMacro());
        deleteMacroBtn.setVisibility(GONE);
        addWithLeftMargin(selectedHeaderRow, deleteMacroBtn, dp(4));

        TextView hideBtn = makeCompactButton(
                context.getString(R.string.sl_osc_editor_hide),
                danger,
                SideLanternTheme.withAlpha(danger, 0x24));
        hideBtn.setOnClickListener(v -> hideSelectedControl());
        addWithLeftMargin(selectedHeaderRow, hideBtn, dp(4));

        selectedHeaderScroll.addView(selectedHeaderRow, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        selectedSection.addView(selectedHeaderScroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        scaleSeekBar = new SeekBar(context);
        scaleSeekBar.setMax(SCALE_STEPS);
        tintSeekBar(scaleSeekBar, context);
        scaleSeekBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                if (updatingSeekBars || !fromUser || selectedKey == null) {
                    return;
                }
                float scale = VirtualGamepadElementLayout.MIN_SCALE + progress * 0.05f;
                applySelectedScale(scale);
            }

            @Override
            public void onStartTrackingTouch(SeekBar seekBar) {}

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {}
        });
        LinearLayout.LayoutParams scaleSeekLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        scaleSeekLp.topMargin = dp(2);
        selectedSection.addView(scaleSeekBar, scaleSeekLp);

        LinearLayout.LayoutParams selSecLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        selSecLp.topMargin = dp(6);
        inspectorBody.addView(selectedSection, selSecLp);

        // Row 4: Opacity section (Scope chips header row + full-width Opacity SeekBar)
        LinearLayout opacitySection = new LinearLayout(context);
        opacitySection.setOrientation(LinearLayout.VERTICAL);

        LinearLayout opacityHeaderRow = new LinearLayout(context);
        opacityHeaderRow.setOrientation(LinearLayout.HORIZONTAL);
        opacityHeaderRow.setGravity(Gravity.CENTER_VERTICAL);

        TextView opacityLabel = new TextView(context);
        opacityLabel.setText(R.string.sl_osc_editor_opacity);
        opacityLabel.setTextSize(11);
        opacityLabel.setTextColor(SideLanternTheme.textSecondary(context));
        opacityHeaderRow.addView(opacityLabel);

        opacityScopeGlobalChip = makeMiniChip(context.getString(R.string.sl_osc_editor_scope_global));
        opacityScopeGlobalChip.setOnClickListener(v -> {
            opacityScopeSelected = false;
            refreshInspectorUi();
        });
        addWithLeftMargin(opacityHeaderRow, opacityScopeGlobalChip, dp(6));

        opacityScopeSelectedChip = makeMiniChip(context.getString(R.string.sl_osc_editor_scope_selected));
        opacityScopeSelectedChip.setOnClickListener(v -> {
            if (selectedKey != null) {
                opacityScopeSelected = true;
                refreshInspectorUi();
            }
        });
        addWithLeftMargin(opacityHeaderRow, opacityScopeSelectedChip, dp(4));

        opacityInheritChip = makeMiniChip(context.getString(R.string.sl_osc_editor_inherit));
        opacityInheritChip.setOnClickListener(v -> clearSelectedOpacityOverride());
        opacityInheritChip.setVisibility(GONE);
        addWithLeftMargin(opacityHeaderRow, opacityInheritChip, dp(4));

        View opSpacer = new View(context);
        opacityHeaderRow.addView(opSpacer, new LinearLayout.LayoutParams(dp(4), 1, 1f));

        opacityValueView = new TextView(context);
        opacityValueView.setTextSize(11);
        opacityValueView.setTextColor(SideLanternTheme.textPrimary(context));
        opacityValueView.setSingleLine(true);
        addWithLeftMargin(opacityHeaderRow, opacityValueView, dp(4));

        opacitySection.addView(opacityHeaderRow, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        opacitySeekBar = new SeekBar(context);
        opacitySeekBar.setMax(OPACITY_MAX_PERCENT - OPACITY_MIN_PERCENT);
        tintSeekBar(opacitySeekBar, context);
        opacitySeekBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                if (updatingSeekBars || !fromUser) {
                    return;
                }
                int percent = OPACITY_MIN_PERCENT + progress;
                applyOpacityChange(percent / 100.0f);
            }

            @Override
            public void onStartTrackingTouch(SeekBar seekBar) {}

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {}
        });
        LinearLayout.LayoutParams opSeekLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        opSeekLp.topMargin = dp(2);
        opacitySection.addView(opacitySeekBar, opSeekLp);

        LinearLayout.LayoutParams opSecLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        opSecLp.topMargin = dp(6);
        inspectorBody.addView(opacitySection, opSecLp);

        // Row 5: Hidden control restore chips
        hiddenContainer = new LinearLayout(context);
        hiddenContainer.setOrientation(LinearLayout.HORIZONTAL);
        hiddenContainer.setGravity(Gravity.CENTER_VERTICAL);
        hiddenContainer.setVisibility(GONE);

        TextView hiddenLabel = new TextView(context);
        hiddenLabel.setText(R.string.sl_osc_editor_hidden_label);
        hiddenLabel.setTextSize(11);
        hiddenLabel.setTextColor(SideLanternTheme.textSecondary(context));
        hiddenContainer.addView(hiddenLabel);

        HorizontalScrollView hiddenScroll = new HorizontalScrollView(context);
        hiddenScroll.setHorizontalScrollBarEnabled(false);
        hiddenChipsRow = new LinearLayout(context);
        hiddenChipsRow.setOrientation(LinearLayout.HORIZONTAL);
        hiddenScroll.addView(hiddenChipsRow);
        LinearLayout.LayoutParams hsLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        hsLp.leftMargin = dp(6);
        hiddenContainer.addView(hiddenScroll, hsLp);

        LinearLayout.LayoutParams hidLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        hidLp.topMargin = dp(6);
        inspectorBody.addView(hiddenContainer, hidLp);

        FrameLayout.LayoutParams cardLp = new FrameLayout.LayoutParams(
                dp(380), ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        addView(inspectorCard, cardLp);
    }

    private void initPaints(Context context) {
        int accent = SideLanternTheme.accent(context);

        gridPaint.setColor(0x28FFFFFF);
        gridPaint.setStrokeWidth(Math.max(1f, dp(0.75f)));
        gridPaint.setStyle(Paint.Style.STROKE);

        centerAxisPaint.setColor(0x4CFFFFFF);
        centerAxisPaint.setStrokeWidth(Math.max(1f, dp(1f)));
        centerAxisPaint.setStyle(Paint.Style.STROKE);

        safeFramePaint.setColor(SideLanternTheme.withAlpha(accent, 0x99));
        safeFramePaint.setStrokeWidth(dp(1.5f));
        safeFramePaint.setStyle(Paint.Style.STROKE);
        safeFramePaint.setPathEffect(new DashPathEffect(new float[]{dp(6), dp(4)}, 0));

        elementOutlinePaint.setColor(0x44FFFFFF);
        elementOutlinePaint.setStrokeWidth(Math.max(1f, dp(1f)));
        elementOutlinePaint.setStyle(Paint.Style.STROKE);

        macroOutlinePaint.setColor(SideLanternTheme.withAlpha(accent, 0x88));
        macroOutlinePaint.setStrokeWidth(Math.max(1.5f, dp(1.25f)));
        macroOutlinePaint.setStyle(Paint.Style.STROKE);

        selectedFillPaint.setColor(SideLanternTheme.withAlpha(accent, 0x26));
        selectedFillPaint.setStyle(Paint.Style.FILL);

        selectedStrokePaint.setColor(accent);
        selectedStrokePaint.setStrokeWidth(dp(2.5f));
        selectedStrokePaint.setStyle(Paint.Style.STROKE);

        dragGuidePaint.setColor(SideLanternTheme.withAlpha(SideLanternTheme.accentGold(context), 0xCC));
        dragGuidePaint.setStrokeWidth(dp(1.25f));
        dragGuidePaint.setStyle(Paint.Style.STROKE);
        dragGuidePaint.setPathEffect(new DashPathEffect(new float[]{dp(4), dp(4)}, 0));

        badgeBgPaint.setColor(accent);
        badgeBgPaint.setStyle(Paint.Style.FILL);

        badgeTextPaint.setColor(SideLanternTheme.isDarkMode(context) ? 0xFF0E1210 : Color.WHITE);
        badgeTextPaint.setTextSize(dp(11));
        badgeTextPaint.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
        badgeTextPaint.setTextAlign(Paint.Align.CENTER);
    }

    public void setCallbacks(Callbacks callbacks) {
        this.callbacks = callbacks;
    }

    public boolean isOpen() {
        return getVisibility() == VISIBLE;
    }

    public void open(VirtualController controller) {
        if (controller == null) {
            return;
        }
        this.virtualController = controller;
        this.draftDoc = controller.beginLayoutEdit();
        this.initialDoc = draftDoc.copy();
        this.selectedKey = null;
        this.opacityScopeSelected = false;
        this.dockedBottom = false;
        this.inspectorCollapsed = false;
        resetDragState();

        setVisibility(VISIBLE);
        bringToFront();
        updateCollapseState();
        updateInspectorPosition();
        refreshInspectorUi();
        invalidate();
    }

    public boolean hasUnsavedChanges() {
        return draftDoc != null && initialDoc != null && !draftDoc.hasSameContentAs(initialDoc);
    }

    public void requestCancel() {
        if (!isOpen()) {
            return;
        }
        if (!hasUnsavedChanges()) {
            cancelAndClose();
            return;
        }
        dismissUtilityDialog();
        AlertDialog dialog = new AlertDialog.Builder(getContext())
                .setTitle(R.string.sl_osc_editor_unsaved_title)
                .setMessage(R.string.sl_osc_editor_unsaved_message)
                .setPositiveButton(R.string.sl_osc_editor_unsaved_save_exit, (d, which) -> saveAndClose())
                .setNegativeButton(R.string.sl_osc_editor_unsaved_discard, (d, which) -> cancelAndClose())
                .setNeutralButton(R.string.sl_osc_editor_unsaved_keep, null)
                .create();
        activeUtilityDialog = dialog;
        dialog.setOnDismissListener(d -> {
            if (activeUtilityDialog == d) {
                activeUtilityDialog = null;
            }
        });
        dialog.show();
    }

    private void dismissUtilityDialog() {
        if (activeUtilityDialog != null) {
            activeUtilityDialog.dismiss();
            activeUtilityDialog = null;
        }
    }

    public void onHostBoundsChanged() {
        if (!isOpen() || virtualController == null || draftDoc == null) {
            return;
        }
        resetDragState();
        virtualController.onContainerSizeChanged();
        VirtualGamepadLayoutProfile activeProfile = getActiveProfile();
        if (selectedKey != null && !isKeyVisible(activeProfile, selectedKey)) {
            selectedKey = null;
            opacityScopeSelected = false;
        }
        virtualController.applyPreviewLayout(draftDoc);
        updateInspectorPosition();
        refreshInspectorUi();
        invalidate();
    }

    public void saveAndClose() {
        if (!isOpen()) {
            return;
        }
        if (virtualController != null && draftDoc != null) {
            virtualController.commitLayoutEdit(draftDoc);
        }
        Toast.makeText(getContext(), R.string.sl_osc_editor_saved_toast, Toast.LENGTH_SHORT).show();
        closeInternal(true);
    }

    public void cancelAndClose() {
        if (!isOpen()) {
            return;
        }
        if (virtualController != null) {
            virtualController.cancelLayoutEdit();
        }
        closeInternal(false);
    }

    @Override
    protected void onDetachedFromWindow() {
        if (activeMacroDialog != null) {
            activeMacroDialog.dismiss();
            activeMacroDialog = null;
        }
        dismissUtilityDialog();
        super.onDetachedFromWindow();
    }

    private void closeInternal(boolean saved) {
        if (activeMacroDialog != null) {
            activeMacroDialog.dismiss();
            activeMacroDialog = null;
        }
        dismissUtilityDialog();
        setVisibility(GONE);
        draftDoc = null;
        initialDoc = null;
        selectedKey = null;
        resetDragState();
        if (callbacks != null) {
            callbacks.onClosed(saved);
        }
    }

    private void resetDragState() {
        dragging = false;
        dragKey = null;
        activePointerId = MotionEvent.INVALID_POINTER_ID;
    }

    private void updateCollapseState() {
        inspectorBody.setVisibility(inspectorCollapsed ? GONE : VISIBLE);
        collapseToggleBtn.setText(inspectorCollapsed ? "▾" : "▴");
    }

    private VirtualGamepadLayoutProfile getActiveProfile() {
        boolean portrait = virtualController != null && virtualController.isPortraitOrientation();
        return draftDoc.getProfile(portrait);
    }

    private void updateInspectorPosition() {
        if (virtualController == null) {
            return;
        }
        VirtualGamepadLayoutStore.SafeArea safe = virtualController.computeSafeArea();
        int maxWidth = Math.max(dp(260), Math.min(dp(420), Math.round(safe.width()) - dp(16)));
        int gravity = (dockedBottom ? Gravity.BOTTOM : Gravity.TOP) | Gravity.CENTER_HORIZONTAL;
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                maxWidth, ViewGroup.LayoutParams.WRAP_CONTENT, gravity);
        int edgeOffset = dp(8);
        if (dockedBottom) {
            int bottomInset = Math.max(edgeOffset, getHeight() > 0
                    ? Math.round(getHeight() - safe.bottom) + edgeOffset
                    : edgeOffset);
            lp.bottomMargin = bottomInset;
        } else {
            lp.topMargin = Math.round(safe.top) + edgeOffset;
        }
        inspectorCard.setLayoutParams(lp);
    }

    private void refreshInspectorUi() {
        if (draftDoc == null || virtualController == null) {
            return;
        }
        boolean portrait = virtualController.isPortraitOrientation();
        String orientationLabel = getContext().getString(portrait
                ? R.string.sl_osc_editor_profile_portrait
                : R.string.sl_osc_editor_profile_landscape);
        VirtualGamepadLayoutDocument.CustomPreset activeCustomPreset = draftDoc.getActiveCustomPreset();
        profileBadgeView.setText(activeCustomPreset != null
                ? (orientationLabel + " · " + activeCustomPreset.name)
                : orientationLabel);

        VirtualGamepadLayoutProfile profile = draftDoc.getProfile(portrait);
        rebuildPresetChips(profile.presetId);
        rebuildHiddenChips(profile);

        boolean hasSelection = selectedKey != null && isKeyVisible(profile, selectedKey);
        if (!hasSelection) {
            selectedKey = null;
            opacityScopeSelected = false;
        }

        if (hasSelection) {
            boolean isMacro = VirtualGamepadMacroButton.isMacroEditorKey(selectedKey);
            float selectedScale = getKeyScale(profile, selectedKey);
            tapHintView.setVisibility(GONE);
            selectedSection.setVisibility(VISIBLE);
            selectedNameView.setText(getKeyDisplayName(profile, selectedKey));
            editMacroBtn.setVisibility(isMacro ? VISIBLE : GONE);
            deleteMacroBtn.setVisibility(isMacro ? VISIBLE : GONE);
            updatingSeekBars = true;
            int scaleProgress = Math.round(
                    (selectedScale - VirtualGamepadElementLayout.MIN_SCALE) / 0.05f);
            scaleSeekBar.setProgress(Math.max(0, Math.min(SCALE_STEPS, scaleProgress)));
            scaleValueView.setText(String.format(Locale.US, "%.2fx", selectedScale));
            updatingSeekBars = false;
        } else {
            tapHintView.setVisibility(VISIBLE);
            selectedSection.setVisibility(GONE);
            editMacroBtn.setVisibility(GONE);
            deleteMacroBtn.setVisibility(GONE);
        }

        // Opacity scope & SeekBar
        boolean useSelectedScope = opacityScopeSelected && hasSelection;
        styleMiniChip(opacityScopeGlobalChip, !useSelectedScope, true);
        styleMiniChip(opacityScopeSelectedChip, useSelectedScope, hasSelection);

        float displayedOpacity = useSelectedScope
                ? getKeyEffectiveOpacity(profile, selectedKey, draftDoc.globalOpacity)
                : draftDoc.globalOpacity;
        int opPercent = VirtualGamepadLayoutStore.opacityToPercent(displayedOpacity);

        updatingSeekBars = true;
        opacitySeekBar.setProgress(Math.max(0, Math.min(
                OPACITY_MAX_PERCENT - OPACITY_MIN_PERCENT,
                opPercent - OPACITY_MIN_PERCENT)));
        opacityValueView.setText(opPercent + "%");
        updatingSeekBars = false;

        boolean hasOverride = useSelectedScope && getKeyOpacityOverride(profile, selectedKey) != null;
        opacityInheritChip.setVisibility(hasOverride ? VISIBLE : GONE);
        if (hasOverride) {
            styleMiniChip(opacityInheritChip, false, true);
        }
    }

    private void rebuildPresetChips(String activePreset) {
        presetRow.removeAllViews();
        Context ctx = getContext();
        int itemCount = 0;

        VirtualGamepadLayoutDocument.CustomPreset activeCustom = draftDoc != null ? draftDoc.getActiveCustomPreset() : null;
        if (activeCustom != null) {
            TextView updateChip = makeMiniChip(ctx.getString(R.string.sl_osc_preset_update_chip, activeCustom.name));
            int gold = SideLanternTheme.accentGold(ctx);
            updateChip.setTextColor(gold);
            updateChip.setBackground(SideLanternTheme.roundedRectBordered(
                    SideLanternTheme.withAlpha(gold, 0x20),
                    SideLanternTheme.withAlpha(gold, 0x80),
                    dp(1), dp(8)));
            updateChip.setOnClickListener(v -> updateActiveCustomPreset());
            presetRow.addView(updateChip, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            itemCount++;
        }

        List<VirtualGamepadLayoutDocument.CustomPreset> customPresets = draftDoc != null
                ? draftDoc.getCustomPresets()
                : java.util.Collections.emptyList();
        for (int i = 0; i < customPresets.size(); i++) {
            final VirtualGamepadLayoutDocument.CustomPreset preset = customPresets.get(i);
            boolean selected = preset.id.equals(draftDoc.activeCustomPresetId);
            TextView chip = makeMiniChip(preset.name);
            styleMiniChip(chip, selected, true);
            chip.setOnClickListener(v -> applyCustomPreset(preset.id));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (itemCount > 0) {
                lp.leftMargin = dp(6);
            }
            presetRow.addView(chip, lp);
            itemCount++;
        }

        if (!customPresets.isEmpty()) {
            int danger = SideLanternTheme.dangerRed(ctx);
            TextView manageChip = makeMiniChip(ctx.getString(R.string.sl_osc_preset_manage_chip));
            manageChip.setTextColor(danger);
            manageChip.setBackground(SideLanternTheme.roundedRectBordered(
                    SideLanternTheme.withAlpha(danger, 0x1A),
                    SideLanternTheme.withAlpha(danger, 0x55),
                    dp(1), dp(8)));
            manageChip.setOnClickListener(v -> openDeleteCustomPresetDialog());
            LinearLayout.LayoutParams manageLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            manageLp.leftMargin = dp(6);
            presetRow.addView(manageChip, manageLp);
            itemCount++;
        }

        // Cross-platform .slgamepad Export / Import chips
        int accent = SideLanternTheme.accent(ctx);
        TextView exportChip = makeMiniChip(ctx.getString(R.string.sl_osc_preset_export_btn));
        exportChip.setTextColor(SideLanternTheme.textPrimary(ctx));
        exportChip.setBackground(SideLanternTheme.roundedRectBordered(
                SideLanternTheme.surface(ctx),
                SideLanternTheme.divider(ctx),
                dp(1), dp(8)));
        exportChip.setOnClickListener(v -> requestExportCurrentPreset());
        LinearLayout.LayoutParams exportLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        if (itemCount > 0) {
            exportLp.leftMargin = dp(6);
        }
        presetRow.addView(exportChip, exportLp);
        itemCount++;

        TextView importChip = makeMiniChip(ctx.getString(R.string.sl_osc_preset_import_btn));
        importChip.setTextColor(accent);
        importChip.setBackground(SideLanternTheme.roundedRectBordered(
                SideLanternTheme.withAlpha(accent, 0x1A),
                SideLanternTheme.withAlpha(accent, 0x66),
                dp(1), dp(8)));
        importChip.setOnClickListener(v -> {
            if (callbacks != null) {
                callbacks.onRequestImportPreset();
            }
        });
        LinearLayout.LayoutParams importLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        importLp.leftMargin = dp(6);
        presetRow.addView(importChip, importLp);
        itemCount++;

        View sep = new View(ctx);
        sep.setBackgroundColor(SideLanternTheme.divider(ctx));
        LinearLayout.LayoutParams sepLp = new LinearLayout.LayoutParams(dp(1), dp(18));
        sepLp.leftMargin = dp(6);
        sepLp.gravity = Gravity.CENTER_VERTICAL;
        presetRow.addView(sep, sepLp);

        boolean hasActiveCustom = draftDoc != null && draftDoc.activeCustomPresetId != null;
        String[][] presets = new String[][]{
                {VirtualGamepadLayoutStore.PRESET_DEFAULT, ctx.getString(R.string.sl_osc_editor_preset_default)},
                {VirtualGamepadLayoutStore.PRESET_COMPACT, ctx.getString(R.string.sl_osc_editor_preset_compact)},
                {VirtualGamepadLayoutStore.PRESET_FPS, ctx.getString(R.string.sl_osc_editor_preset_fps)},
                {VirtualGamepadLayoutStore.PRESET_MINIMAL, ctx.getString(R.string.sl_osc_editor_preset_minimal)}
        };
        for (int i = 0; i < presets.length; i++) {
            final String presetId = presets[i][0];
            boolean selected = !hasActiveCustom && presetId.equals(activePreset);
            TextView chip = makeMiniChip(presets[i][1]);
            styleMiniChip(chip, selected, true);
            chip.setOnClickListener(v -> applyPreset(presetId, true));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (itemCount > 0 || i > 0) {
                lp.leftMargin = dp(6);
            }
            presetRow.addView(chip, lp);
            itemCount++;
        }
    }

    private void syncPersistedCustomPresets() {
        if (virtualController == null || draftDoc == null) {
            return;
        }
        virtualController.persistCustomPresets(draftDoc);
        if (initialDoc != null) {
            initialDoc.setCustomPresets(draftDoc.getCustomPresets());
        }
    }

    public void refreshPreviewAfterForegroundReturn() {
        if (!isOpen() || virtualController == null || draftDoc == null) {
            return;
        }
        virtualController.show();
        virtualController.applyPreviewLayout(draftDoc);
        bringToFront();
        refreshInspectorUi();
        invalidate();
    }

    private void requestExportCurrentPreset() {
        if (draftDoc == null || callbacks == null) {
            return;
        }
        VirtualGamepadLayoutDocument.CustomPreset active = draftDoc.getActiveCustomPreset();
        String presetName = active != null ? active.name : "SideLantern";
        try {
            String json = VirtualGamepadLayoutDocument.exportPresetToJson(
                    presetName, draftDoc.landscape, draftDoc.portrait);
            String filename = VirtualGamepadLayoutDocument.sanitizePresetFilename(presetName);
            callbacks.onRequestExportPreset(filename, json);
        } catch (JSONException e) {
            Toast.makeText(getContext(), R.string.sl_osc_preset_export_failed, Toast.LENGTH_SHORT).show();
        }
    }

    public void importPresetJson(String jsonString) {
        if (!isOpen() || draftDoc == null || virtualController == null) {
            return;
        }
        Context ctx = getContext();
        final VirtualGamepadLayoutDocument.CustomPreset imported;
        try {
            imported = VirtualGamepadLayoutDocument.importPresetFromJson(jsonString);
        } catch (VirtualGamepadLayoutDocument.PresetImportException e) {
            int msgRes;
            switch (e.errorCode) {
                case FILE_TOO_LARGE:
                    msgRes = R.string.sl_osc_preset_import_error_too_large;
                    break;
                case INVALID_FORMAT:
                    msgRes = R.string.sl_osc_preset_import_error_invalid_format;
                    break;
                case UNSUPPORTED_VERSION:
                    msgRes = R.string.sl_osc_preset_import_error_unsupported_version;
                    break;
                case MISSING_PROFILES:
                    msgRes = R.string.sl_osc_preset_import_error_missing_profiles;
                    break;
                case INVALID_JSON:
                default:
                    msgRes = R.string.sl_osc_preset_import_error_invalid_json;
                    break;
            }
            Toast.makeText(ctx, msgRes, Toast.LENGTH_LONG).show();
            return;
        }

        VirtualGamepadLayoutDocument.ImportResult result = draftDoc.importCustomPreset(imported);
        if (result == null) {
            return;
        }
        selectedKey = null;
        opacityScopeSelected = false;
        if (result.savedToList) {
            syncPersistedCustomPresets();
        }
        virtualController.show();
        virtualController.applyPreviewLayout(draftDoc);
        bringToFront();
        refreshInspectorUi();
        invalidate();

        String toastMsg = result.savedToList
                ? ctx.getString(R.string.sl_osc_preset_import_success, result.preset.name)
                : ctx.getString(R.string.sl_osc_preset_import_cap_reached, result.preset.name);
        Toast.makeText(ctx, toastMsg, Toast.LENGTH_LONG).show();
    }

    private void openSaveCustomPresetDialog() {
        if (draftDoc == null || virtualController == null) {
            return;
        }
        dismissUtilityDialog();
        Context ctx = getContext();
        EditText input = new EditText(ctx);
        input.setSingleLine(true);
        input.setInputType(InputType.TYPE_CLASS_TEXT);
        input.setHint(R.string.sl_osc_preset_save_hint);
        input.setFilters(new InputFilter[]{
                new InputFilter.LengthFilter(VirtualGamepadLayoutDocument.MAX_CUSTOM_PRESET_NAME_LENGTH)
        });
        FrameLayout container = new FrameLayout(ctx);
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        int padH = dp(20);
        int padV = dp(8);
        lp.setMargins(padH, padV, padH, padV);
        container.addView(input, lp);

        AlertDialog dialog = new AlertDialog.Builder(ctx)
                .setTitle(R.string.sl_osc_preset_save_title)
                .setView(container)
                .setPositiveButton(R.string.sl_osc_editor_save, (d, which) -> {
                    if (draftDoc == null || virtualController == null) {
                        return;
                    }
                    String rawName = input.getText() != null ? input.getText().toString() : "";
                    String sanitized = VirtualGamepadLayoutDocument.sanitizeCustomPresetName(rawName, false);
                    if (sanitized == null) {
                        Toast.makeText(ctx, R.string.sl_osc_preset_error_empty, Toast.LENGTH_SHORT).show();
                        return;
                    }
                    VirtualGamepadLayoutDocument.CustomPreset saved = draftDoc.saveCurrentAsCustomPreset(sanitized);
                    if (saved == null) {
                        Toast.makeText(ctx, R.string.sl_osc_preset_error_limit, Toast.LENGTH_LONG).show();
                        return;
                    }
                    syncPersistedCustomPresets();
                    refreshInspectorUi();
                    Toast.makeText(ctx, ctx.getString(R.string.sl_osc_preset_saved_toast, saved.name), Toast.LENGTH_SHORT).show();
                })
                .setNegativeButton(R.string.sl_cancel, null)
                .create();
        activeUtilityDialog = dialog;
        dialog.setOnDismissListener(d -> {
            if (activeUtilityDialog == d) {
                activeUtilityDialog = null;
            }
        });
        dialog.show();
    }

    private void updateActiveCustomPreset() {
        if (draftDoc == null || virtualController == null) {
            return;
        }
        VirtualGamepadLayoutDocument.CustomPreset active = draftDoc.getActiveCustomPreset();
        if (active == null) {
            return;
        }
        if (draftDoc.updateActiveCustomPreset()) {
            syncPersistedCustomPresets();
            refreshInspectorUi();
            Toast.makeText(getContext(),
                    getContext().getString(R.string.sl_osc_preset_updated_toast, active.name),
                    Toast.LENGTH_SHORT).show();
        }
    }

    private void applyCustomPreset(String presetId) {
        if (draftDoc == null || virtualController == null) {
            return;
        }
        if (!draftDoc.applyCustomPreset(presetId)) {
            return;
        }
        selectedKey = null;
        opacityScopeSelected = false;
        virtualController.applyPreviewLayout(draftDoc);
        bringToFront();
        refreshInspectorUi();
        invalidate();
    }

    private void openDeleteCustomPresetDialog() {
        if (draftDoc == null || virtualController == null) {
            return;
        }
        List<VirtualGamepadLayoutDocument.CustomPreset> presets = draftDoc.getCustomPresets();
        if (presets.isEmpty()) {
            return;
        }
        final String[] names = new String[presets.size()];
        final String[] ids = new String[presets.size()];
        for (int i = 0; i < presets.size(); i++) {
            names[i] = presets.get(i).name;
            ids[i] = presets.get(i).id;
        }
        dismissUtilityDialog();
        Context ctx = getContext();
        AlertDialog dialog = new AlertDialog.Builder(ctx)
                .setTitle(R.string.sl_osc_preset_delete_title)
                .setItems(names, (d, which) -> {
                    if (draftDoc == null || virtualController == null || which < 0 || which >= ids.length) {
                        return;
                    }
                    if (draftDoc.deleteCustomPreset(ids[which])) {
                        syncPersistedCustomPresets();
                        refreshInspectorUi();
                        Toast.makeText(ctx, ctx.getString(R.string.sl_osc_preset_deleted_toast, names[which]), Toast.LENGTH_SHORT).show();
                    }
                })
                .setNegativeButton(R.string.sl_cancel, null)
                .create();
        activeUtilityDialog = dialog;
        dialog.setOnDismissListener(d -> {
            if (activeUtilityDialog == d) {
                activeUtilityDialog = null;
            }
        });
        dialog.show();
    }

    private void rebuildHiddenChips(VirtualGamepadLayoutProfile profile) {
        hiddenChipsRow.removeAllViews();
        int hiddenCount = 0;
        for (VirtualGamepadLayoutStore.ElementSpec spec : VirtualGamepadLayoutStore.getAllSpecs()) {
            VirtualGamepadElementLayout elem = profile.get(spec.key);
            if (elem != null && !elem.visible) {
                TextView chip = makeMiniChip("+ " + spec.displayName);
                styleMiniChip(chip, false, true);
                final String key = spec.key;
                chip.setOnClickListener(v -> restoreHiddenControl(key));
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                if (hiddenCount > 0) {
                    lp.leftMargin = dp(6);
                }
                hiddenChipsRow.addView(chip, lp);
                hiddenCount++;
            }
        }
        List<VirtualGamepadMacroButton> macros = profile.getMacros();
        for (int i = 0; i < macros.size(); i++) {
            VirtualGamepadMacroButton macro = macros.get(i);
            if (macro != null && !macro.visible) {
                TextView chip = makeMiniChip("+ " + macro.label);
                styleMiniChip(chip, false, true);
                final String key = VirtualGamepadMacroButton.editorKeyForId(macro.id);
                chip.setOnClickListener(v -> restoreHiddenControl(key));
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                if (hiddenCount > 0) {
                    lp.leftMargin = dp(6);
                }
                hiddenChipsRow.addView(chip, lp);
                hiddenCount++;
            }
        }
        hiddenContainer.setVisibility(hiddenCount > 0 ? VISIBLE : GONE);
    }

    private void applyPreset(String presetId, boolean preserveMacros) {
        if (draftDoc == null || virtualController == null) {
            return;
        }
        boolean portrait = virtualController.isPortraitOrientation();
        VirtualGamepadLayoutProfile oldProfile = draftDoc.getProfile(portrait);
        PreferenceConfiguration config = PreferenceConfiguration.readPreferences(getContext());
        VirtualGamepadLayoutProfile newProfile = VirtualGamepadLayoutStore.createPresetProfile(
                presetId, portrait, config.showGuideButton);
        if (preserveMacros && oldProfile != null && !oldProfile.getMacros().isEmpty()) {
            newProfile.setMacros(oldProfile.getMacros());
        }
        draftDoc.setProfile(portrait, newProfile);
        draftDoc.activeCustomPresetId = null;
        selectedKey = null;
        opacityScopeSelected = false;
        virtualController.applyPreviewLayout(draftDoc);
        bringToFront();
        refreshInspectorUi();
        invalidate();
    }

    private void resetCurrentProfile() {
        if (draftDoc == null || virtualController == null) {
            return;
        }
        PreferenceConfiguration config = PreferenceConfiguration.readPreferences(getContext());
        String defaultPreset = config.onlyL3R3
                ? VirtualGamepadLayoutStore.PRESET_MINIMAL
                : VirtualGamepadLayoutStore.PRESET_DEFAULT;
        applyPreset(defaultPreset, false);
    }

    private void openCreateMacroDialog() {
        if (draftDoc == null || virtualController == null) {
            return;
        }
        final boolean targetPortrait = virtualController.isPortraitOrientation();
        final VirtualGamepadLayoutProfile profile = draftDoc.getProfile(targetPortrait);
        if (profile.getMacros().size() >= VirtualGamepadMacroButton.MAX_MACROS) {
            Toast.makeText(getContext(), R.string.sl_osc_macro_error_max_macros, Toast.LENGTH_SHORT).show();
            return;
        }
        int idx = profile.getMacros().size();
        float defaultCx = Math.min(0.85f, Math.max(0.15f, 0.36f + (idx % 4) * 0.10f));
        float defaultCy = targetPortrait
                ? Math.min(0.88f, 0.62f + (idx / 4) * 0.10f)
                : Math.min(0.80f, 0.36f + (idx / 4) * 0.14f);

        if (activeMacroDialog != null) {
            activeMacroDialog.dismiss();
            activeMacroDialog = null;
        }
        final AlertDialog dialog = MacroButtonEditorDialog.show(
                getContext(),
                null,
                defaultCx,
                defaultCy,
                savedMacro -> {
                    if (draftDoc == null || virtualController == null) {
                        return;
                    }
                    VirtualGamepadLayoutProfile targetProfile = draftDoc.getProfile(targetPortrait);
                    if (!targetProfile.addMacro(savedMacro)) {
                        Toast.makeText(getContext(), R.string.sl_osc_macro_error_max_macros, Toast.LENGTH_SHORT).show();
                        return;
                    }
                    if (savedMacro.hideSourceButtons) {
                        VirtualGamepadLayoutStore.hideSourceElementsForMacro(targetProfile, savedMacro);
                    }
                    targetProfile.presetId = VirtualGamepadLayoutStore.PRESET_CUSTOM;
                    if (targetPortrait == virtualController.isPortraitOrientation()) {
                        selectedKey = VirtualGamepadMacroButton.editorKeyForId(savedMacro.id);
                        opacityScopeSelected = true;
                    }
                    virtualController.applyPreviewLayout(draftDoc);
                    bringToFront();
                    refreshInspectorUi();
                    invalidate();
                });
        activeMacroDialog = dialog;
        dialog.setOnDismissListener(d -> {
            if (activeMacroDialog == d) {
                activeMacroDialog = null;
            }
        });
    }

    private void openEditSelectedMacroDialog() {
        if (draftDoc == null || virtualController == null
                || !VirtualGamepadMacroButton.isMacroEditorKey(selectedKey)) {
            return;
        }
        final boolean targetPortrait = virtualController.isPortraitOrientation();
        final VirtualGamepadLayoutProfile profile = draftDoc.getProfile(targetPortrait);
        String macroId = VirtualGamepadMacroButton.macroIdFromEditorKey(selectedKey);
        VirtualGamepadMacroButton existing = profile.getMacroById(macroId);
        if (existing == null) {
            return;
        }
        if (activeMacroDialog != null) {
            activeMacroDialog.dismiss();
            activeMacroDialog = null;
        }
        final AlertDialog dialog = MacroButtonEditorDialog.show(
                getContext(),
                existing,
                existing.cx,
                existing.cy,
                savedMacro -> {
                    if (draftDoc == null || virtualController == null) {
                        return;
                    }
                    VirtualGamepadLayoutProfile targetProfile = draftDoc.getProfile(targetPortrait);
                    targetProfile.updateMacro(savedMacro);
                    if (savedMacro.hideSourceButtons) {
                        VirtualGamepadLayoutStore.hideSourceElementsForMacro(targetProfile, savedMacro);
                    }
                    targetProfile.presetId = VirtualGamepadLayoutStore.PRESET_CUSTOM;
                    if (targetPortrait == virtualController.isPortraitOrientation()) {
                        selectedKey = VirtualGamepadMacroButton.editorKeyForId(savedMacro.id);
                        opacityScopeSelected = true;
                    }
                    virtualController.applyPreviewLayout(draftDoc);
                    bringToFront();
                    refreshInspectorUi();
                    invalidate();
                });
        activeMacroDialog = dialog;
        dialog.setOnDismissListener(d -> {
            if (activeMacroDialog == d) {
                activeMacroDialog = null;
            }
        });
    }

    private void deleteSelectedMacro() {
        if (draftDoc == null || virtualController == null
                || !VirtualGamepadMacroButton.isMacroEditorKey(selectedKey)) {
            return;
        }
        VirtualGamepadLayoutProfile profile = getActiveProfile();
        String macroId = VirtualGamepadMacroButton.macroIdFromEditorKey(selectedKey);
        if (profile.removeMacro(macroId)) {
            profile.presetId = VirtualGamepadLayoutStore.PRESET_CUSTOM;
        }
        selectedKey = null;
        opacityScopeSelected = false;
        virtualController.applyPreviewLayout(draftDoc);
        refreshInspectorUi();
        invalidate();
    }

    private void applySelectedScale(float scale) {
        if (draftDoc == null || virtualController == null || selectedKey == null) {
            return;
        }
        VirtualGamepadLayoutProfile profile = getActiveProfile();
        float clamped = VirtualGamepadElementLayout.clampScale(scale);
        if (VirtualGamepadMacroButton.isMacroEditorKey(selectedKey)) {
            VirtualGamepadMacroButton macro = profile.getMacroById(
                    VirtualGamepadMacroButton.macroIdFromEditorKey(selectedKey));
            if (macro == null) {
                return;
            }
            macro.scale = clamped;
        } else {
            VirtualGamepadElementLayout elem = profile.get(selectedKey);
            if (elem == null) {
                return;
            }
            elem.scale = clamped;
        }
        profile.presetId = VirtualGamepadLayoutStore.PRESET_CUSTOM;
        scaleValueView.setText(String.format(Locale.US, "%.2fx", clamped));
        virtualController.applyPreviewLayout(draftDoc);
        rebuildPresetChips(profile.presetId);
        invalidate();
    }

    private void applyOpacityChange(float opacity) {
        if (draftDoc == null || virtualController == null) {
            return;
        }
        float clamped = VirtualGamepadElementLayout.clampOpacity(opacity);
        int percent = VirtualGamepadLayoutStore.opacityToPercent(clamped);
        opacityValueView.setText(percent + "%");

        VirtualGamepadLayoutProfile profile = getActiveProfile();
        if (opacityScopeSelected && selectedKey != null) {
            boolean updated = false;
            if (VirtualGamepadMacroButton.isMacroEditorKey(selectedKey)) {
                VirtualGamepadMacroButton macro = profile.getMacroById(
                        VirtualGamepadMacroButton.macroIdFromEditorKey(selectedKey));
                if (macro != null) {
                    macro.opacity = clamped;
                    updated = true;
                }
            } else {
                VirtualGamepadElementLayout elem = profile.get(selectedKey);
                if (elem != null) {
                    elem.opacity = clamped;
                    updated = true;
                }
            }
            if (updated) {
                if (!VirtualGamepadLayoutStore.PRESET_CUSTOM.equals(profile.presetId)) {
                    profile.presetId = VirtualGamepadLayoutStore.PRESET_CUSTOM;
                    rebuildPresetChips(profile.presetId);
                }
                opacityInheritChip.setVisibility(VISIBLE);
                styleMiniChip(opacityInheritChip, false, true);
            }
        } else {
            draftDoc.globalOpacity = clamped;
        }
        virtualController.applyPreviewLayout(draftDoc);
        invalidate();
    }

    private void clearSelectedOpacityOverride() {
        if (draftDoc == null || virtualController == null || selectedKey == null) {
            return;
        }
        VirtualGamepadLayoutProfile profile = getActiveProfile();
        boolean cleared = false;
        if (VirtualGamepadMacroButton.isMacroEditorKey(selectedKey)) {
            VirtualGamepadMacroButton macro = profile.getMacroById(
                    VirtualGamepadMacroButton.macroIdFromEditorKey(selectedKey));
            if (macro != null) {
                macro.opacity = null;
                cleared = true;
            }
        } else {
            VirtualGamepadElementLayout elem = profile.get(selectedKey);
            if (elem != null) {
                elem.opacity = null;
                cleared = true;
            }
        }
        if (cleared) {
            profile.presetId = VirtualGamepadLayoutStore.PRESET_CUSTOM;
            virtualController.applyPreviewLayout(draftDoc);
            refreshInspectorUi();
            invalidate();
        }
    }

    private void hideSelectedControl() {
        if (draftDoc == null || virtualController == null || selectedKey == null) {
            return;
        }
        VirtualGamepadLayoutProfile profile = getActiveProfile();
        if (VirtualGamepadMacroButton.isMacroEditorKey(selectedKey)) {
            VirtualGamepadMacroButton macro = profile.getMacroById(
                    VirtualGamepadMacroButton.macroIdFromEditorKey(selectedKey));
            if (macro != null) {
                macro.visible = false;
                profile.presetId = VirtualGamepadLayoutStore.PRESET_CUSTOM;
            }
        } else {
            VirtualGamepadElementLayout elem = profile.get(selectedKey);
            if (elem != null) {
                elem.visible = false;
                profile.presetId = VirtualGamepadLayoutStore.PRESET_CUSTOM;
            }
        }
        selectedKey = null;
        opacityScopeSelected = false;
        virtualController.applyPreviewLayout(draftDoc);
        refreshInspectorUi();
        invalidate();
    }

    private void restoreHiddenControl(String key) {
        if (draftDoc == null || virtualController == null || key == null) {
            return;
        }
        VirtualGamepadLayoutProfile profile = getActiveProfile();
        if (VirtualGamepadMacroButton.isMacroEditorKey(key)) {
            VirtualGamepadMacroButton macro = profile.getMacroById(
                    VirtualGamepadMacroButton.macroIdFromEditorKey(key));
            if (macro == null) {
                return;
            }
            macro.visible = true;
        } else {
            VirtualGamepadElementLayout elem = profile.get(key);
            if (elem == null) {
                return;
            }
            elem.visible = true;
        }
        profile.presetId = VirtualGamepadLayoutStore.PRESET_CUSTOM;
        selectedKey = key;
        opacityScopeSelected = true;
        virtualController.applyPreviewLayout(draftDoc);
        bringToFront();
        refreshInspectorUi();
        invalidate();
    }

    private boolean isKeyVisible(VirtualGamepadLayoutProfile profile, String key) {
        if (profile == null || key == null) {
            return false;
        }
        if (VirtualGamepadMacroButton.isMacroEditorKey(key)) {
            VirtualGamepadMacroButton m = profile.getMacroById(
                    VirtualGamepadMacroButton.macroIdFromEditorKey(key));
            return m != null && m.visible;
        }
        VirtualGamepadElementLayout elem = profile.get(key);
        return elem != null && elem.visible;
    }

    private float getKeyScale(VirtualGamepadLayoutProfile profile, String key) {
        if (VirtualGamepadMacroButton.isMacroEditorKey(key)) {
            VirtualGamepadMacroButton m = profile.getMacroById(
                    VirtualGamepadMacroButton.macroIdFromEditorKey(key));
            return m != null ? m.scale : 1.0f;
        }
        VirtualGamepadElementLayout elem = profile.get(key);
        return elem != null ? elem.scale : 1.0f;
    }

    private Float getKeyOpacityOverride(VirtualGamepadLayoutProfile profile, String key) {
        if (VirtualGamepadMacroButton.isMacroEditorKey(key)) {
            VirtualGamepadMacroButton m = profile.getMacroById(
                    VirtualGamepadMacroButton.macroIdFromEditorKey(key));
            return m != null ? m.opacity : null;
        }
        VirtualGamepadElementLayout elem = profile.get(key);
        return elem != null ? elem.opacity : null;
    }

    private float getKeyEffectiveOpacity(VirtualGamepadLayoutProfile profile, String key, float globalOpacity) {
        if (VirtualGamepadMacroButton.isMacroEditorKey(key)) {
            VirtualGamepadMacroButton m = profile.getMacroById(
                    VirtualGamepadMacroButton.macroIdFromEditorKey(key));
            return m != null ? m.effectiveOpacity(globalOpacity) : globalOpacity;
        }
        VirtualGamepadElementLayout elem = profile.get(key);
        return elem != null ? elem.effectiveOpacity(globalOpacity) : globalOpacity;
    }

    private String getKeyDisplayName(VirtualGamepadLayoutProfile profile, String key) {
        if (VirtualGamepadMacroButton.isMacroEditorKey(key)) {
            VirtualGamepadMacroButton m = profile.getMacroById(
                    VirtualGamepadMacroButton.macroIdFromEditorKey(key));
            return m != null ? m.label : "";
        }
        return VirtualGamepadLayoutStore.displayNameForKey(key);
    }

    private VirtualGamepadLayoutStore.PixelRect resolveKeyBounds(
            VirtualGamepadLayoutStore.SafeArea safe,
            VirtualGamepadLayoutProfile profile,
            String key) {
        if (key == null) {
            return null;
        }
        if (VirtualGamepadMacroButton.isMacroEditorKey(key)) {
            VirtualGamepadMacroButton m = profile.getMacroById(
                    VirtualGamepadMacroButton.macroIdFromEditorKey(key));
            if (m != null && m.visible) {
                return VirtualGamepadLayoutStore.resolveMacroBounds(safe, m);
            }
            return null;
        }
        VirtualGamepadLayoutStore.ElementSpec spec = VirtualGamepadLayoutStore.getSpec(key);
        VirtualGamepadElementLayout elem = profile.get(key);
        if (spec != null && elem != null && elem.visible) {
            return VirtualGamepadLayoutStore.resolveElementBounds(safe, spec, elem);
        }
        return null;
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        if (isOpen() && w > 0 && h > 0) {
            post(this::onHostBoundsChanged);
        }
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        if (!isOpen() || virtualController == null || draftDoc == null) {
            return;
        }

        VirtualGamepadLayoutStore.SafeArea safe = virtualController.computeSafeArea();
        VirtualGamepadLayoutProfile profile = draftDoc.getProfile(safe.isPortrait());

        // 1. Alignment grid inside safe area
        int cols = 10;
        int rows = 10;
        for (int i = 1; i < cols; i++) {
            float x = safe.left + (safe.width() * i / cols);
            Paint p = (i == cols / 2) ? centerAxisPaint : gridPaint;
            canvas.drawLine(x, safe.top, x, safe.bottom, p);
        }
        for (int j = 1; j < rows; j++) {
            float y = safe.top + (safe.height() * j / rows);
            Paint p = (j == rows / 2) ? centerAxisPaint : gridPaint;
            canvas.drawLine(safe.left, y, safe.right, y, p);
        }

        // 2. Safe-area frame
        scratchRect.set(safe.left, safe.top, safe.right, safe.bottom);
        canvas.drawRoundRect(scratchRect, dp(8), dp(8), safeFramePaint);

        // 3. Outlines for visible native elements and custom macro buttons
        VirtualGamepadLayoutStore.PixelRect selectedRect = null;
        float selectedScale = 1.0f;
        for (VirtualGamepadLayoutStore.ElementSpec spec : VirtualGamepadLayoutStore.getAllSpecs()) {
            VirtualGamepadElementLayout elem = profile.get(spec.key);
            if (elem == null || !elem.visible) {
                continue;
            }
            VirtualGamepadLayoutStore.PixelRect r = VirtualGamepadLayoutStore.resolveElementBounds(
                    safe, spec, elem);
            if (spec.key.equals(selectedKey)) {
                selectedRect = r;
                selectedScale = elem.scale;
            } else {
                scratchRect.set(r.left, r.top, r.right(), r.bottom());
                canvas.drawRoundRect(scratchRect, dp(6), dp(6), elementOutlinePaint);
            }
        }

        List<VirtualGamepadMacroButton> macros = profile.getMacros();
        for (int i = 0; i < macros.size(); i++) {
            VirtualGamepadMacroButton macro = macros.get(i);
            if (macro == null || !macro.visible) {
                continue;
            }
            String macroKey = VirtualGamepadMacroButton.editorKeyForId(macro.id);
            VirtualGamepadLayoutStore.PixelRect r = VirtualGamepadLayoutStore.resolveMacroBounds(safe, macro);
            if (macroKey.equals(selectedKey)) {
                selectedRect = r;
                selectedScale = macro.scale;
            } else {
                scratchRect.set(r.left, r.top, r.right(), r.bottom());
                float corner = Math.min(r.width, r.height) * 0.45f;
                canvas.drawRoundRect(scratchRect, corner, corner, macroOutlinePaint);
            }
        }

        if (selectedRect != null && selectedKey != null) {
            if (dragging) {
                canvas.drawLine(safe.left, selectedRect.centerY(), safe.right, selectedRect.centerY(), dragGuidePaint);
                canvas.drawLine(selectedRect.centerX(), safe.top, selectedRect.centerX(), safe.bottom, dragGuidePaint);
            }

            scratchRect.set(selectedRect.left, selectedRect.top, selectedRect.right(), selectedRect.bottom());
            float selCorner = VirtualGamepadMacroButton.isMacroEditorKey(selectedKey)
                    ? Math.min(selectedRect.width, selectedRect.height) * 0.45f
                    : dp(8);
            canvas.drawRoundRect(scratchRect, selCorner, selCorner, selectedFillPaint);
            canvas.drawRoundRect(scratchRect, selCorner, selCorner, selectedStrokePaint);

            // Label pill above (or below if near top)
            String label = String.format(Locale.US, "%s · %.2fx",
                    getKeyDisplayName(profile, selectedKey), selectedScale);
            float textW = badgeTextPaint.measureText(label);
            float pillW = textW + dp(14);
            float pillH = dp(20);
            float pillCx = Math.max(safe.left + pillW * 0.5f,
                    Math.min(safe.right - pillW * 0.5f, selectedRect.centerX()));
            float pillTop = selectedRect.top - pillH - dp(4);
            if (pillTop < safe.top) {
                pillTop = Math.min(safe.bottom - pillH, selectedRect.bottom() + dp(4));
            }
            scratchRect.set(pillCx - pillW * 0.5f, pillTop, pillCx + pillW * 0.5f, pillTop + pillH);
            canvas.drawRoundRect(scratchRect, dp(10), dp(10), badgeBgPaint);
            Paint.FontMetrics fm = badgeTextPaint.getFontMetrics();
            float textY = scratchRect.centerY() - (fm.ascent + fm.descent) * 0.5f;
            canvas.drawText(label, pillCx, textY, badgeTextPaint);
        }
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        if (!isOpen() || virtualController == null || draftDoc == null) {
            return false;
        }
        int action = event.getActionMasked();
        switch (action) {
            case MotionEvent.ACTION_DOWN: {
                activePointerId = event.getPointerId(0);
                downX = event.getX();
                downY = event.getY();
                dragging = false;

                VirtualGamepadLayoutStore.SafeArea safe = virtualController.computeSafeArea();
                VirtualGamepadLayoutProfile profile = draftDoc.getProfile(safe.isPortrait());
                String hitKey = findHitElementKey(downX, downY, safe, profile);
                dragKey = hitKey;
                if (hitKey != null) {
                    VirtualGamepadLayoutStore.PixelRect r = resolveKeyBounds(safe, profile, hitKey);
                    if (r != null) {
                        dragOffsetX = r.centerX() - downX;
                        dragOffsetY = r.centerY() - downY;
                    }
                    if (!hitKey.equals(selectedKey)) {
                        selectedKey = hitKey;
                        opacityScopeSelected = true;
                        virtualController.applyPreviewLayout(draftDoc);
                        refreshInspectorUi();
                    } else if (!opacityScopeSelected) {
                        opacityScopeSelected = true;
                        refreshInspectorUi();
                    }
                    invalidate();
                }
                return true;
            }
            case MotionEvent.ACTION_MOVE: {
                if (activePointerId == MotionEvent.INVALID_POINTER_ID || dragKey == null) {
                    return true;
                }
                int idx = event.findPointerIndex(activePointerId);
                if (idx < 0) {
                    return true;
                }
                float x = event.getX(idx);
                float y = event.getY(idx);
                if (!dragging) {
                    float dx = x - downX;
                    float dy = y - downY;
                    if (Math.hypot(dx, dy) >= touchSlopPx * 0.4f) {
                        dragging = true;
                    } else {
                        return true;
                    }
                }

                VirtualGamepadLayoutStore.SafeArea safe = virtualController.computeSafeArea();
                VirtualGamepadLayoutProfile profile = draftDoc.getProfile(safe.isPortrait());
                boolean moved = false;
                if (VirtualGamepadMacroButton.isMacroEditorKey(dragKey)) {
                    VirtualGamepadMacroButton macro = profile.getMacroById(
                            VirtualGamepadMacroButton.macroIdFromEditorKey(dragKey));
                    if (macro != null) {
                        float[] norm = VirtualGamepadLayoutStore.pixelCenterToNormalizedForMacro(
                                safe, macro.scale, x + dragOffsetX, y + dragOffsetY);
                        macro.cx = norm[0];
                        macro.cy = norm[1];
                        moved = true;
                    }
                } else {
                    VirtualGamepadLayoutStore.ElementSpec spec = VirtualGamepadLayoutStore.getSpec(dragKey);
                    VirtualGamepadElementLayout elem = profile.get(dragKey);
                    if (spec != null && elem != null) {
                        float[] norm = VirtualGamepadLayoutStore.pixelCenterToNormalized(
                                safe, spec, elem.scale, x + dragOffsetX, y + dragOffsetY);
                        elem.cx = norm[0];
                        elem.cy = norm[1];
                        moved = true;
                    }
                }
                if (moved) {
                    if (!VirtualGamepadLayoutStore.PRESET_CUSTOM.equals(profile.presetId)) {
                        profile.presetId = VirtualGamepadLayoutStore.PRESET_CUSTOM;
                        rebuildPresetChips(profile.presetId);
                    }
                    virtualController.applyPreviewLayout(draftDoc);
                    invalidate();
                }
                return true;
            }
            case MotionEvent.ACTION_POINTER_UP: {
                int pointerIndex = event.getActionIndex();
                if (event.getPointerId(pointerIndex) == activePointerId) {
                    finishDragOrTap();
                }
                return true;
            }
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL: {
                finishDragOrTap();
                return true;
            }
            default:
                return true;
        }
    }

    private void finishDragOrTap() {
        if (!dragging && dragKey == null && selectedKey != null) {
            selectedKey = null;
            opacityScopeSelected = false;
            if (virtualController != null && draftDoc != null) {
                virtualController.applyPreviewLayout(draftDoc);
            }
            refreshInspectorUi();
        }
        resetDragState();
        invalidate();
    }

    private String findHitElementKey(
            float x,
            float y,
            VirtualGamepadLayoutStore.SafeArea safe,
            VirtualGamepadLayoutProfile profile) {
        float cushion = dp(8);
        String bestKey = null;
        float bestDistSq = Float.MAX_VALUE;

        // First check if the currently selected element (native or macro) was tapped directly
        if (selectedKey != null) {
            VirtualGamepadLayoutStore.PixelRect r = resolveKeyBounds(safe, profile, selectedKey);
            if (r != null
                    && x >= r.left - cushion && x <= r.right() + cushion
                    && y >= r.top - cushion && y <= r.bottom() + cushion) {
                return selectedKey;
            }
        }

        // Check visible macro buttons
        List<VirtualGamepadMacroButton> macros = profile.getMacros();
        for (int i = 0; i < macros.size(); i++) {
            VirtualGamepadMacroButton macro = macros.get(i);
            if (macro == null || !macro.visible) {
                continue;
            }
            VirtualGamepadLayoutStore.PixelRect r = VirtualGamepadLayoutStore.resolveMacroBounds(safe, macro);
            if (x >= r.left - cushion && x <= r.right() + cushion
                    && y >= r.top - cushion && y <= r.bottom() + cushion) {
                float dx = x - r.centerX();
                float dy = y - r.centerY();
                float distSq = dx * dx + dy * dy;
                if (distSq < bestDistSq) {
                    bestDistSq = distSq;
                    bestKey = VirtualGamepadMacroButton.editorKeyForId(macro.id);
                }
            }
        }

        // Check visible canonical native elements
        for (VirtualGamepadLayoutStore.ElementSpec spec : VirtualGamepadLayoutStore.getAllSpecs()) {
            VirtualGamepadElementLayout elem = profile.get(spec.key);
            if (elem == null || !elem.visible) {
                continue;
            }
            VirtualGamepadLayoutStore.PixelRect r = VirtualGamepadLayoutStore.resolveElementBounds(
                    safe, spec, elem);
            if (x >= r.left - cushion && x <= r.right() + cushion
                    && y >= r.top - cushion && y <= r.bottom() + cushion) {
                float dx = x - r.centerX();
                float dy = y - r.centerY();
                float distSq = dx * dx + dy * dy;
                if (distSq < bestDistSq) {
                    bestDistSq = distSq;
                    bestKey = spec.key;
                }
            }
        }
        return bestKey;
    }

    // ---- UI helpers ----

    private TextView makeCompactButton(String text, int textColor, int bgColor) {
        TextView tv = new TextView(getContext());
        tv.setText(text);
        tv.setTextColor(textColor);
        tv.setTextSize(11);
        tv.setSingleLine(true);
        tv.setGravity(Gravity.CENTER);
        tv.setPadding(dp(8), dp(5), dp(8), dp(5));
        tv.setBackground(SideLanternTheme.roundedRect(bgColor, dp(8)));
        return tv;
    }

    private TextView makeMiniChip(String text) {
        TextView tv = new TextView(getContext());
        tv.setText(text);
        tv.setTextSize(11);
        tv.setSingleLine(true);
        tv.setGravity(Gravity.CENTER);
        tv.setPadding(dp(8), dp(4), dp(8), dp(4));
        return tv;
    }

    private void styleMiniChip(TextView tv, boolean active, boolean enabled) {
        Context ctx = getContext();
        int onAccent = SideLanternTheme.isDarkMode(ctx) ? 0xFF0E1210 : Color.WHITE;
        tv.setEnabled(enabled);
        tv.setAlpha(enabled ? 1.0f : 0.4f);
        tv.setTextColor(active ? onAccent : SideLanternTheme.textPrimary(ctx));
        tv.setTypeface(null, active ? Typeface.BOLD : Typeface.NORMAL);
        tv.setBackground(SideLanternTheme.roundedRect(
                active ? SideLanternTheme.accent(ctx) : SideLanternTheme.surface(ctx), dp(8)));
    }

    private void tintSeekBar(SeekBar seekBar, Context context) {
        ColorStateList accentTint = ColorStateList.valueOf(SideLanternTheme.accent(context));
        seekBar.setProgressTintList(accentTint);
        seekBar.setThumbTintList(accentTint);
    }

    private void addWithLeftMargin(LinearLayout parent, View child, int leftMarginPx) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.leftMargin = leftMarginPx;
        parent.addView(child, lp);
    }

    private int dp(float v) {
        return SideLanternTheme.dp(getContext(), v);
    }
}
