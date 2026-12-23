package com.limelight.ui;

import android.app.AlertDialog;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.text.InputFilter;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import com.limelight.R;
import com.limelight.binding.input.virtual_controller.VirtualGamepadMacroButton;
import com.limelight.preferences.PreferenceConfiguration;

import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;

/**
 * Dark-themed scrollable dialog for creating or editing a custom virtual gamepad macro button
 * (Chord or multi-step Sequence).
 */
final class MacroButtonEditorDialog {
    interface OnMacroSavedListener {
        void onMacroSaved(VirtualGamepadMacroButton macro);
    }

    private static final int BG_CARD = 0xFF121815;
    private static final int BG_SECTION = 0xFF1A231E;
    private static final int BG_INPUT = 0xFF0E1411;
    private static final int BORDER_SUBTLE = 0xFF2B3A33;
    private static final int ACCENT = 0xFF9BD5AD;
    private static final int ACCENT_DARK_TEXT = 0xFF0E1210;
    private static final int TEXT_PRIMARY = 0xFFEBF2EC;
    private static final int TEXT_SECONDARY = 0xFF9EB0A3;
    private static final int DANGER = 0xFFFF6B6B;

    private static final String[][] TOKEN_ROWS = new String[][]{
            {
                    VirtualGamepadMacroButton.TOKEN_A,
                    VirtualGamepadMacroButton.TOKEN_B,
                    VirtualGamepadMacroButton.TOKEN_X,
                    VirtualGamepadMacroButton.TOKEN_Y
            },
            {
                    VirtualGamepadMacroButton.TOKEN_L1,
                    VirtualGamepadMacroButton.TOKEN_R1,
                    VirtualGamepadMacroButton.TOKEN_L2,
                    VirtualGamepadMacroButton.TOKEN_R2
            },
            {
                    VirtualGamepadMacroButton.TOKEN_L3,
                    VirtualGamepadMacroButton.TOKEN_R3,
                    VirtualGamepadMacroButton.TOKEN_DPAD_UP,
                    VirtualGamepadMacroButton.TOKEN_DPAD_DOWN,
                    VirtualGamepadMacroButton.TOKEN_DPAD_LEFT,
                    VirtualGamepadMacroButton.TOKEN_DPAD_RIGHT
            },
            {
                    VirtualGamepadMacroButton.TOKEN_START,
                    VirtualGamepadMacroButton.TOKEN_SELECT,
                    VirtualGamepadMacroButton.TOKEN_GUIDE
            }
    };

    private static final class DraftStep {
        final Set<String> tokens = new LinkedHashSet<>();
        int holdMs = VirtualGamepadMacroButton.DEFAULT_HOLD_MS;
        int delayAfterMs = VirtualGamepadMacroButton.DEFAULT_DELAY_AFTER_MS;
        EditText holdInput;
        EditText delayInput;
    }

    private MacroButtonEditorDialog() {}

    static AlertDialog show(
            final Context ctx,
            final VirtualGamepadMacroButton existing,
            final float defaultCx,
            final float defaultCy,
            final OnMacroSavedListener listener) {
        final boolean isEdit = existing != null;
        final boolean swapABXY = PreferenceConfiguration.readPreferences(ctx).flipFaceButtons;

        final String[] modeState = new String[]{
                isEdit ? existing.mode : VirtualGamepadMacroButton.MODE_CHORD
        };
        final Set<String> chordTokens = new LinkedHashSet<>();
        if (isEdit) {
            chordTokens.addAll(existing.chordInputs);
        }

        final List<DraftStep> draftSteps = new ArrayList<>();
        if (isEdit && !existing.steps.isEmpty()) {
            for (VirtualGamepadMacroButton.Step s : existing.steps) {
                DraftStep ds = new DraftStep();
                ds.tokens.addAll(s.inputs);
                ds.holdMs = s.holdMs;
                ds.delayAfterMs = s.delayAfterMs;
                draftSteps.add(ds);
            }
        } else {
            draftSteps.add(new DraftStep());
        }

        final int initialLeadMs = isEdit
                ? existing.modifierLeadMs
                : VirtualGamepadMacroButton.DEFAULT_MODIFIER_LEAD_MS;
        final boolean initialRepeat = isEdit && existing.repeatWhileHeld;
        final boolean initialHideSource = isEdit && existing.hideSourceButtons;

        // Outer card
        LinearLayout card = new LinearLayout(ctx);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(ctx, 16), dp(ctx, 14), dp(ctx, 16), dp(ctx, 14));
        card.setBackground(SideLanternTheme.roundedRectBordered(
                BG_CARD, BORDER_SUBTLE, dp(ctx, 1), dp(ctx, 16)));

        // Dialog title
        TextView titleView = new TextView(ctx);
        titleView.setText(isEdit ? R.string.sl_osc_macro_dialog_edit : R.string.sl_osc_macro_dialog_new);
        titleView.setTextColor(TEXT_PRIMARY);
        titleView.setTextSize(16);
        titleView.setTypeface(null, Typeface.BOLD);
        card.addView(titleView);

        // Scrollable form body
        ScrollView scrollView = new ScrollView(ctx);
        scrollView.setFillViewport(true);
        LinearLayout body = new LinearLayout(ctx);
        body.setOrientation(LinearLayout.VERTICAL);
        scrollView.addView(body, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        LinearLayout.LayoutParams scrollLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        scrollLp.topMargin = dp(ctx, 10);
        card.addView(scrollView, scrollLp);

        // 1. Label field
        body.addView(makeSectionLabel(ctx, ctx.getString(R.string.sl_osc_macro_label_title)));
        final EditText labelInput = new EditText(ctx);
        labelInput.setSingleLine(true);
        labelInput.setFilters(new InputFilter[]{
                new InputFilter.LengthFilter(VirtualGamepadMacroButton.MAX_LABEL_LENGTH)
        });
        labelInput.setHint(R.string.sl_osc_macro_label_hint);
        labelInput.setHintTextColor(0xFF6B7D71);
        labelInput.setTextColor(TEXT_PRIMARY);
        labelInput.setTextSize(14);
        labelInput.setPadding(dp(ctx, 10), dp(ctx, 8), dp(ctx, 10), dp(ctx, 8));
        labelInput.setBackground(SideLanternTheme.roundedRectBordered(
                BG_INPUT, BORDER_SUBTLE, dp(ctx, 1), dp(ctx, 8)));
        if (isEdit && existing.label != null) {
            labelInput.setText(existing.label);
        }
        LinearLayout.LayoutParams labelLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        labelLp.topMargin = dp(ctx, 4);
        body.addView(labelInput, labelLp);

        // 2. Mode selector
        TextView modeLabel = makeSectionLabel(ctx, ctx.getString(R.string.sl_osc_macro_mode_title));
        LinearLayout.LayoutParams modeLabelLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        modeLabelLp.topMargin = dp(ctx, 12);
        body.addView(modeLabel, modeLabelLp);

        LinearLayout modeRow = new LinearLayout(ctx);
        modeRow.setOrientation(LinearLayout.HORIZONTAL);
        final TextView chordModeBtn = makeSegmentButton(ctx, ctx.getString(R.string.sl_osc_macro_mode_chord));
        final TextView seqModeBtn = makeSegmentButton(ctx, ctx.getString(R.string.sl_osc_macro_mode_sequence));
        LinearLayout.LayoutParams seg1 = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        LinearLayout.LayoutParams seg2 = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        seg2.leftMargin = dp(ctx, 8);
        modeRow.addView(chordModeBtn, seg1);
        modeRow.addView(seqModeBtn, seg2);
        LinearLayout.LayoutParams modeRowLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        modeRowLp.topMargin = dp(ctx, 6);
        body.addView(modeRow, modeRowLp);

        // Shared configurable modifier lead stepper (0-100ms, step 10ms)
        final int[] modifierLeadState = new int[]{
                VirtualGamepadMacroButton.clampModifierLeadMs(initialLeadMs)
        };
        LinearLayout leadRow = new LinearLayout(ctx);
        leadRow.setOrientation(LinearLayout.HORIZONTAL);
        leadRow.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams leadLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        leadLp.topMargin = dp(ctx, 10);

        TextView leadLabel = new TextView(ctx);
        leadLabel.setText(R.string.sl_osc_macro_modifier_lead);
        leadLabel.setTextColor(TEXT_PRIMARY);
        leadLabel.setTextSize(12);
        leadRow.addView(leadLabel, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView leadMinusBtn = makeStepAdjustBtn(ctx, "−");
        final TextView leadValueView = new TextView(ctx);
        leadValueView.setGravity(Gravity.CENTER);
        leadValueView.setSingleLine(true);
        leadValueView.setTextSize(12);
        leadValueView.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        leadValueView.setPadding(dp(ctx, 6), dp(ctx, 4), dp(ctx, 6), dp(ctx, 4));
        leadValueView.setMinWidth(dp(ctx, 54));
        leadValueView.setBackground(SideLanternTheme.roundedRectBordered(
                BG_INPUT, BORDER_SUBTLE, dp(ctx, 1), dp(ctx, 6)));
        final TextView leadPlusBtn = makeStepAdjustBtn(ctx, "+");

        final Runnable refreshModifierLeadUi = () -> {
            int val = modifierLeadState[0];
            leadValueView.setText(val + "ms");
            leadValueView.setTextColor(val > 0 ? ACCENT : TEXT_SECONDARY);
            boolean canDec = val > VirtualGamepadMacroButton.MIN_MODIFIER_LEAD_MS;
            boolean canInc = val < VirtualGamepadMacroButton.MAX_MODIFIER_LEAD_MS;
            leadMinusBtn.setEnabled(canDec);
            leadMinusBtn.setAlpha(canDec ? 1.0f : 0.38f);
            leadPlusBtn.setEnabled(canInc);
            leadPlusBtn.setAlpha(canInc ? 1.0f : 0.38f);
        };
        leadMinusBtn.setOnClickListener(v -> {
            modifierLeadState[0] = stepModifierLeadMs(modifierLeadState[0], -1);
            refreshModifierLeadUi.run();
        });
        leadPlusBtn.setOnClickListener(v -> {
            modifierLeadState[0] = stepModifierLeadMs(modifierLeadState[0], 1);
            refreshModifierLeadUi.run();
        });
        refreshModifierLeadUi.run();

        LinearLayout.LayoutParams minusLp = new LinearLayout.LayoutParams(dp(ctx, 28), dp(ctx, 28));
        minusLp.leftMargin = dp(ctx, 8);
        leadRow.addView(leadMinusBtn, minusLp);
        LinearLayout.LayoutParams valLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(ctx, 28));
        valLp.leftMargin = dp(ctx, 4);
        valLp.rightMargin = dp(ctx, 4);
        leadRow.addView(leadValueView, valLp);
        leadRow.addView(leadPlusBtn, new LinearLayout.LayoutParams(dp(ctx, 28), dp(ctx, 28)));
        body.addView(leadRow, leadLp);

        // 3a. Chord editor container
        final LinearLayout chordPanel = new LinearLayout(ctx);
        chordPanel.setOrientation(LinearLayout.VERTICAL);
        chordPanel.setPadding(dp(ctx, 10), dp(ctx, 10), dp(ctx, 10), dp(ctx, 10));
        chordPanel.setBackground(SideLanternTheme.roundedRectBordered(
                BG_SECTION, BORDER_SUBTLE, dp(ctx, 1), dp(ctx, 10)));
        LinearLayout.LayoutParams chordPanelLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        chordPanelLp.topMargin = dp(ctx, 10);

        LinearLayout chordHeader = new LinearLayout(ctx);
        chordHeader.setOrientation(LinearLayout.HORIZONTAL);
        chordHeader.setGravity(Gravity.CENTER_VERTICAL);
        TextView chordTitle = makeSectionLabel(ctx, ctx.getString(R.string.sl_osc_macro_chord_buttons));
        chordHeader.addView(chordTitle, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        final TextView chordPreview = new TextView(ctx);
        chordPreview.setTextColor(ACCENT);
        chordPreview.setTextSize(12);
        chordPreview.setTypeface(null, Typeface.BOLD);
        chordHeader.addView(chordPreview);
        chordPanel.addView(chordHeader);

        final Runnable updateChordPreview = () -> {
            if (chordTokens.isEmpty()) {
                chordPreview.setText(R.string.sl_osc_macro_preview_empty);
                chordPreview.setTextColor(TEXT_SECONDARY);
            } else {
                chordPreview.setText(VirtualGamepadMacroButton.formatTokenCombo(new ArrayList<>(chordTokens), swapABXY));
                chordPreview.setTextColor(ACCENT);
            }
        };
        chordPanel.addView(buildTokenGrid(ctx, chordTokens, swapABXY, updateChordPreview));
        updateChordPreview.run();
        body.addView(chordPanel, chordPanelLp);

        // 3b. Sequence editor container
        final LinearLayout sequencePanel = new LinearLayout(ctx);
        sequencePanel.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams seqPanelLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        seqPanelLp.topMargin = dp(ctx, 10);

        final Switch repeatSwitch = makeDarkSwitch(
                ctx,
                ctx.getString(R.string.sl_osc_macro_repeat_while_held),
                initialRepeat);
        sequencePanel.addView(repeatSwitch);

        LinearLayout stepsHeader = new LinearLayout(ctx);
        stepsHeader.setOrientation(LinearLayout.HORIZONTAL);
        stepsHeader.setGravity(Gravity.CENTER_VERTICAL);
        TextView stepsTitle = makeSectionLabel(ctx, ctx.getString(R.string.sl_osc_macro_steps_title));
        stepsHeader.addView(stepsTitle, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TextView addStepBtn = new TextView(ctx);
        addStepBtn.setText(R.string.sl_osc_macro_step_add);
        addStepBtn.setTextColor(ACCENT_DARK_TEXT);
        addStepBtn.setTextSize(11);
        addStepBtn.setTypeface(null, Typeface.BOLD);
        addStepBtn.setPadding(dp(ctx, 10), dp(ctx, 5), dp(ctx, 10), dp(ctx, 5));
        addStepBtn.setBackground(SideLanternTheme.roundedRect(ACCENT, dp(ctx, 8)));
        stepsHeader.addView(addStepBtn);

        LinearLayout.LayoutParams stepsHdrLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        stepsHdrLp.topMargin = dp(ctx, 8);
        sequencePanel.addView(stepsHeader, stepsHdrLp);

        final LinearLayout stepsListContainer = new LinearLayout(ctx);
        stepsListContainer.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams stepsListLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        stepsListLp.topMargin = dp(ctx, 6);
        sequencePanel.addView(stepsListContainer, stepsListLp);

        final Runnable[] rebuildStepsRef = new Runnable[1];
        rebuildStepsRef[0] = () -> {
            syncStepInputs(draftSteps);
            stepsListContainer.removeAllViews();
            for (int i = 0; i < draftSteps.size(); i++) {
                final int idx = i;
                final DraftStep ds = draftSteps.get(i);
                LinearLayout stepCard = new LinearLayout(ctx);
                stepCard.setOrientation(LinearLayout.VERTICAL);
                stepCard.setPadding(dp(ctx, 10), dp(ctx, 8), dp(ctx, 10), dp(ctx, 8));
                stepCard.setBackground(SideLanternTheme.roundedRectBordered(
                        BG_SECTION, BORDER_SUBTLE, dp(ctx, 1), dp(ctx, 10)));

                // Step header row
                LinearLayout sh = new LinearLayout(ctx);
                sh.setOrientation(LinearLayout.HORIZONTAL);
                sh.setGravity(Gravity.CENTER_VERTICAL);

                TextView stepNum = new TextView(ctx);
                stepNum.setText(ctx.getString(R.string.sl_osc_macro_step_header, idx + 1));
                stepNum.setTextColor(TEXT_PRIMARY);
                stepNum.setTextSize(12);
                stepNum.setTypeface(null, Typeface.BOLD);
                sh.addView(stepNum);

                final TextView stepPreview = new TextView(ctx);
                stepPreview.setTextSize(11);
                stepPreview.setTypeface(null, Typeface.BOLD);
                LinearLayout.LayoutParams spLp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                spLp.leftMargin = dp(ctx, 8);
                sh.addView(stepPreview, spLp);

                if (draftSteps.size() > 1) {
                    TextView removeBtn = new TextView(ctx);
                    removeBtn.setText("✕");
                    removeBtn.setTextColor(DANGER);
                    removeBtn.setTextSize(12);
                    removeBtn.setPadding(dp(ctx, 8), dp(ctx, 2), dp(ctx, 8), dp(ctx, 2));
                    removeBtn.setBackground(SideLanternTheme.roundedRect(
                            SideLanternTheme.withAlpha(DANGER, 0x24), dp(ctx, 6)));
                    removeBtn.setOnClickListener(v -> {
                        syncStepInputs(draftSteps);
                        if (draftSteps.size() > 1 && idx < draftSteps.size()) {
                            draftSteps.remove(idx);
                            rebuildStepsRef[0].run();
                        }
                    });
                    sh.addView(removeBtn);
                }
                stepCard.addView(sh);

                Runnable updateStepPreview = () -> {
                    if (ds.tokens.isEmpty()) {
                        stepPreview.setText(R.string.sl_osc_macro_preview_empty);
                        stepPreview.setTextColor(TEXT_SECONDARY);
                    } else {
                        stepPreview.setText(VirtualGamepadMacroButton.formatTokenCombo(new ArrayList<>(ds.tokens), swapABXY));
                        stepPreview.setTextColor(ACCENT);
                    }
                };
                stepCard.addView(buildTokenGrid(ctx, ds.tokens, swapABXY, updateStepPreview));
                updateStepPreview.run();

                // Hold ms & Delay ms row
                LinearLayout timingRow = new LinearLayout(ctx);
                timingRow.setOrientation(LinearLayout.HORIZONTAL);
                timingRow.setGravity(Gravity.CENTER_VERTICAL);
                LinearLayout.LayoutParams trLp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                trLp.topMargin = dp(ctx, 8);

                EditText[] holdRef = new EditText[1];
                View holdBox = buildMsStepper(
                        ctx,
                        ctx.getString(R.string.sl_osc_macro_step_hold_ms),
                        ds.holdMs,
                        VirtualGamepadMacroButton.MIN_HOLD_MS,
                        VirtualGamepadMacroButton.MAX_HOLD_MS,
                        20,
                        holdRef);
                ds.holdInput = holdRef[0];

                EditText[] delayRef = new EditText[1];
                View delayBox = buildMsStepper(
                        ctx,
                        ctx.getString(R.string.sl_osc_macro_step_delay_ms),
                        ds.delayAfterMs,
                        VirtualGamepadMacroButton.MIN_DELAY_AFTER_MS,
                        VirtualGamepadMacroButton.MAX_DELAY_AFTER_MS,
                        20,
                        delayRef);
                ds.delayInput = delayRef[0];

                LinearLayout.LayoutParams hLp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                dLp.leftMargin = dp(ctx, 8);
                timingRow.addView(holdBox, hLp);
                timingRow.addView(delayBox, dLp);
                stepCard.addView(timingRow, trLp);

                LinearLayout.LayoutParams scLp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                if (i > 0) {
                    scLp.topMargin = dp(ctx, 8);
                }
                stepsListContainer.addView(stepCard, scLp);
            }
        };

        addStepBtn.setOnClickListener(v -> {
            if (draftSteps.size() >= VirtualGamepadMacroButton.MAX_STEPS) {
                Toast.makeText(ctx, R.string.sl_osc_macro_error_max_steps, Toast.LENGTH_SHORT).show();
                return;
            }
            syncStepInputs(draftSteps);
            draftSteps.add(new DraftStep());
            rebuildStepsRef[0].run();
        });
        rebuildStepsRef[0].run();
        body.addView(sequencePanel, seqPanelLp);

        // 4. Hide source buttons checkbox
        final CheckBox hideSourceCheck = new CheckBox(ctx);
        hideSourceCheck.setText(R.string.sl_osc_macro_hide_source);
        hideSourceCheck.setTextColor(TEXT_PRIMARY);
        hideSourceCheck.setTextSize(12);
        hideSourceCheck.setChecked(initialHideSource);
        hideSourceCheck.setButtonTintList(ColorStateList.valueOf(ACCENT));
        LinearLayout.LayoutParams hideLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        hideLp.topMargin = dp(ctx, 10);
        body.addView(hideSourceCheck, hideLp);

        // Error banner
        final TextView errorView = new TextView(ctx);
        errorView.setTextColor(DANGER);
        errorView.setTextSize(12);
        errorView.setVisibility(View.GONE);
        LinearLayout.LayoutParams errLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        errLp.topMargin = dp(ctx, 6);
        body.addView(errorView, errLp);

        // Mode switcher refresh
        final Runnable refreshModeUi = () -> {
            boolean isSeq = VirtualGamepadMacroButton.MODE_SEQUENCE.equals(modeState[0]);
            styleSegmentButton(chordModeBtn, !isSeq);
            styleSegmentButton(seqModeBtn, isSeq);
            chordPanel.setVisibility(isSeq ? View.GONE : View.VISIBLE);
            sequencePanel.setVisibility(isSeq ? View.VISIBLE : View.GONE);
            errorView.setVisibility(View.GONE);
        };
        chordModeBtn.setOnClickListener(v -> {
            modeState[0] = VirtualGamepadMacroButton.MODE_CHORD;
            refreshModeUi.run();
        });
        seqModeBtn.setOnClickListener(v -> {
            modeState[0] = VirtualGamepadMacroButton.MODE_SEQUENCE;
            refreshModeUi.run();
        });
        refreshModeUi.run();

        // Footer buttons (Cancel / Save)
        LinearLayout footer = new LinearLayout(ctx);
        footer.setOrientation(LinearLayout.HORIZONTAL);
        footer.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams footLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        footLp.topMargin = dp(ctx, 12);

        TextView cancelBtn = new TextView(ctx);
        cancelBtn.setText(R.string.sl_cancel);
        cancelBtn.setTextColor(TEXT_PRIMARY);
        cancelBtn.setTextSize(13);
        cancelBtn.setPadding(dp(ctx, 14), dp(ctx, 8), dp(ctx, 14), dp(ctx, 8));
        cancelBtn.setBackground(SideLanternTheme.roundedRect(BG_SECTION, dp(ctx, 8)));
        footer.addView(cancelBtn);

        TextView saveBtn = new TextView(ctx);
        saveBtn.setText(R.string.sl_osc_editor_save);
        saveBtn.setTextColor(ACCENT_DARK_TEXT);
        saveBtn.setTextSize(13);
        saveBtn.setTypeface(null, Typeface.BOLD);
        saveBtn.setPadding(dp(ctx, 16), dp(ctx, 8), dp(ctx, 16), dp(ctx, 8));
        saveBtn.setBackground(SideLanternTheme.roundedRect(ACCENT, dp(ctx, 8)));
        LinearLayout.LayoutParams saveBtnLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        saveBtnLp.leftMargin = dp(ctx, 8);
        footer.addView(saveBtn, saveBtnLp);

        card.addView(footer, footLp);

        final AlertDialog dialog = new AlertDialog.Builder(ctx)
                .setView(card)
                .setCancelable(true)
                .create();

        cancelBtn.setOnClickListener(v -> dialog.dismiss());
        saveBtn.setOnClickListener(v -> {
            syncStepInputs(draftSteps);
            boolean isSeq = VirtualGamepadMacroButton.MODE_SEQUENCE.equals(modeState[0]);
            List<String> finalChord = new ArrayList<>(chordTokens);
            List<VirtualGamepadMacroButton.Step> finalSteps = new ArrayList<>();
            for (DraftStep ds : draftSteps) {
                if (!ds.tokens.isEmpty()) {
                    finalSteps.add(new VirtualGamepadMacroButton.Step(
                            new ArrayList<>(ds.tokens), ds.holdMs, ds.delayAfterMs));
                }
            }

            if (!isSeq && finalChord.isEmpty()) {
                errorView.setText(R.string.sl_osc_macro_error_no_inputs);
                errorView.setVisibility(View.VISIBLE);
                return;
            }
            if (isSeq && finalSteps.isEmpty()) {
                errorView.setText(R.string.sl_osc_macro_error_no_inputs);
                errorView.setVisibility(View.VISIBLE);
                return;
            }

            String rawLabel = labelInput.getText().toString().trim();
            if (rawLabel.isEmpty()) {
                List<String> seedTokens = isSeq ? finalSteps.get(0).inputs : finalChord;
                rawLabel = VirtualGamepadMacroButton.formatTokenCombo(seedTokens, swapABXY);
            }
            String finalLabel = VirtualGamepadMacroButton.clampLabel(rawLabel);

            int finalLeadMs = VirtualGamepadMacroButton.clampModifierLeadMs(modifierLeadState[0]);

            String finalId = isEdit ? existing.id : VirtualGamepadMacroButton.generateId();
            float cx = isEdit ? existing.cx : defaultCx;
            float cy = isEdit ? existing.cy : defaultCy;
            float scale = isEdit ? existing.scale : 1.0f;
            Float opacity = isEdit ? existing.opacity : null;
            boolean visible = !isEdit || existing.visible;

            VirtualGamepadMacroButton result = new VirtualGamepadMacroButton(
                    finalId,
                    finalLabel,
                    modeState[0],
                    finalChord,
                    finalLeadMs,
                    finalSteps,
                    repeatSwitch.isChecked(),
                    hideSourceCheck.isChecked(),
                    cx,
                    cy,
                    scale,
                    opacity,
                    visible);

            if (listener != null) {
                listener.onMacroSaved(result);
            }
            dialog.dismiss();
        });

        dialog.show();
        Window window = dialog.getWindow();
        if (window != null) {
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            int screenW = ctx.getResources().getDisplayMetrics().widthPixels;
            int dialogW = Math.min(dp(ctx, 440), Math.round(screenW * 0.92f));
            window.setLayout(dialogW, ViewGroup.LayoutParams.WRAP_CONTENT);
        }
        return dialog;
    }

    private static void syncStepInputs(List<DraftStep> steps) {
        for (DraftStep ds : steps) {
            if (ds.holdInput != null) {
                ds.holdMs = VirtualGamepadMacroButton.clampHoldMs(
                        parseIntSafe(ds.holdInput.getText().toString(), ds.holdMs));
            }
            if (ds.delayInput != null) {
                ds.delayAfterMs = VirtualGamepadMacroButton.clampDelayAfterMs(
                        parseIntSafe(ds.delayInput.getText().toString(), ds.delayAfterMs));
            }
        }
    }

    private static View buildTokenGrid(
            final Context ctx,
            final Set<String> selectedSet,
            final boolean swapABXY,
            final Runnable onSelectionChanged) {
        LinearLayout grid = new LinearLayout(ctx);
        grid.setOrientation(LinearLayout.VERTICAL);

        for (int r = 0; r < TOKEN_ROWS.length; r++) {
            String[] rowTokens = TOKEN_ROWS[r];
            LinearLayout row = new LinearLayout(ctx);
            row.setOrientation(LinearLayout.HORIZONTAL);
            LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            rowLp.topMargin = dp(ctx, 6);

            for (int c = 0; c < rowTokens.length; c++) {
                final String token = rowTokens[c];
                final TextView chip = new TextView(ctx);
                chip.setText(VirtualGamepadMacroButton.displayLabelForToken(token, swapABXY));
                chip.setTextSize(11);
                chip.setSingleLine(true);
                chip.setGravity(Gravity.CENTER);
                chip.setPadding(dp(ctx, 4), dp(ctx, 6), dp(ctx, 4), dp(ctx, 6));
                styleTokenChip(ctx, chip, selectedSet.contains(token));
                chip.setOnClickListener(v -> {
                    if (selectedSet.contains(token)) {
                        selectedSet.remove(token);
                    } else {
                        selectedSet.add(token);
                    }
                    styleTokenChip(ctx, chip, selectedSet.contains(token));
                    if (onSelectionChanged != null) {
                        onSelectionChanged.run();
                    }
                });
                LinearLayout.LayoutParams chipLp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                if (c > 0) {
                    chipLp.leftMargin = dp(ctx, 4);
                }
                row.addView(chip, chipLp);
            }
            grid.addView(row, rowLp);
        }
        return grid;
    }

    private static View buildMsStepper(
            final Context ctx,
            String label,
            int initialValue,
            final int minVal,
            final int maxVal,
            final int delta,
            final EditText[] outField) {
        LinearLayout container = new LinearLayout(ctx);
        container.setOrientation(LinearLayout.VERTICAL);

        TextView lbl = new TextView(ctx);
        lbl.setText(label);
        lbl.setTextColor(TEXT_SECONDARY);
        lbl.setTextSize(10);
        container.addView(lbl);

        LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rLp.topMargin = dp(ctx, 3);

        final EditText input = new EditText(ctx);
        input.setInputType(InputType.TYPE_CLASS_NUMBER);
        input.setSingleLine(true);
        input.setGravity(Gravity.CENTER);
        input.setText(String.valueOf(Math.max(minVal, Math.min(maxVal, initialValue))));
        input.setTextColor(TEXT_PRIMARY);
        input.setTextSize(12);
        input.setPadding(dp(ctx, 4), dp(ctx, 4), dp(ctx, 4), dp(ctx, 4));
        input.setBackground(SideLanternTheme.roundedRectBordered(
                BG_INPUT, BORDER_SUBTLE, dp(ctx, 1), dp(ctx, 6)));
        outField[0] = input;

        TextView minusBtn = makeStepAdjustBtn(ctx, "−");
        minusBtn.setOnClickListener(v -> {
            int cur = parseIntSafe(input.getText().toString(), initialValue);
            int next = Math.max(minVal, Math.min(maxVal, cur - delta));
            input.setText(String.valueOf(next));
        });

        TextView plusBtn = makeStepAdjustBtn(ctx, "+");
        plusBtn.setOnClickListener(v -> {
            int cur = parseIntSafe(input.getText().toString(), initialValue);
            int next = Math.max(minVal, Math.min(maxVal, cur + delta));
            input.setText(String.valueOf(next));
        });

        row.addView(minusBtn, new LinearLayout.LayoutParams(dp(ctx, 28), dp(ctx, 28)));
        LinearLayout.LayoutParams inLp = new LinearLayout.LayoutParams(0, dp(ctx, 28), 1f);
        inLp.leftMargin = dp(ctx, 4);
        inLp.rightMargin = dp(ctx, 4);
        row.addView(input, inLp);
        row.addView(plusBtn, new LinearLayout.LayoutParams(dp(ctx, 28), dp(ctx, 28)));

        container.addView(row, rLp);
        return container;
    }

    private static TextView makeStepAdjustBtn(Context ctx, String text) {
        TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextColor(TEXT_PRIMARY);
        tv.setTextSize(14);
        tv.setTypeface(null, Typeface.BOLD);
        tv.setGravity(Gravity.CENTER);
        tv.setBackground(SideLanternTheme.roundedRectBordered(
                BG_INPUT, BORDER_SUBTLE, dp(ctx, 1), dp(ctx, 6)));
        return tv;
    }

    private static void styleTokenChip(Context ctx, TextView chip, boolean selected) {
        chip.setTextColor(selected ? ACCENT_DARK_TEXT : TEXT_PRIMARY);
        chip.setTypeface(null, selected ? Typeface.BOLD : Typeface.NORMAL);
        chip.setBackground(selected
                ? SideLanternTheme.roundedRect(ACCENT, dp(ctx, 7))
                : SideLanternTheme.roundedRectBordered(BG_INPUT, BORDER_SUBTLE, dp(ctx, 1), dp(ctx, 7)));
    }

    private static TextView makeSegmentButton(Context ctx, String text) {
        TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextSize(12);
        tv.setGravity(Gravity.CENTER);
        tv.setPadding(dp(ctx, 10), dp(ctx, 7), dp(ctx, 10), dp(ctx, 7));
        return tv;
    }

    private static void styleSegmentButton(TextView tv, boolean active) {
        Context ctx = tv.getContext();
        tv.setTextColor(active ? ACCENT_DARK_TEXT : TEXT_PRIMARY);
        tv.setTypeface(null, active ? Typeface.BOLD : Typeface.NORMAL);
        tv.setBackground(active
                ? SideLanternTheme.roundedRect(ACCENT, dp(ctx, 8))
                : SideLanternTheme.roundedRectBordered(BG_SECTION, BORDER_SUBTLE, dp(ctx, 1), dp(ctx, 8)));
    }

    private static Switch makeDarkSwitch(Context ctx, String text, boolean checked) {
        Switch sw = new Switch(ctx);
        sw.setText(text);
        sw.setTextColor(TEXT_PRIMARY);
        sw.setTextSize(12);
        sw.setChecked(checked);
        sw.setThumbTintList(ColorStateList.valueOf(ACCENT));
        sw.setTrackTintList(ColorStateList.valueOf(BORDER_SUBTLE));
        return sw;
    }

    private static TextView makeSectionLabel(Context ctx, String text) {
        TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextColor(TEXT_SECONDARY);
        tv.setTextSize(11);
        tv.setTypeface(null, Typeface.BOLD);
        return tv;
    }

    private static int stepModifierLeadMs(int current, int direction) {
        int clamped = VirtualGamepadMacroButton.clampModifierLeadMs(current);
        int step = 10;
        int next = clamped;
        if (direction > 0) {
            next = (clamped % step != 0) ? (((clamped / step) + 1) * step) : (clamped + step);
        } else if (direction < 0) {
            next = (clamped % step != 0) ? ((clamped / step) * step) : (clamped - step);
        }
        return VirtualGamepadMacroButton.clampModifierLeadMs(next);
    }

    private static int parseIntSafe(String raw, int fallback) {
        if (raw == null) {
            return fallback;
        }
        try {
            return Integer.parseInt(raw.trim());
        } catch (NumberFormatException e) {
            return fallback;
        }
    }

    private static int dp(Context ctx, float v) {
        return SideLanternTheme.dp(ctx, v);
    }
}
