package com.limelight.binding.input.virtual_controller;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.MotionEvent;

/**
 * Runtime virtual gamepad element representing a user-defined custom macro button.
 * Renders as a sleek rounded pill/circle with a subtle emerald accent border, centered
 * label, and pressed/running highlight.
 */
public class MacroButtonElement extends VirtualControllerElement {
    private static final int IDLE_FILL_RGB = 0x16221D;
    private static final int IDLE_BORDER_RGB = 0x5AD49A;
    private static final int IDLE_TEXT_RGB = 0xEFFAF3;

    private static final int ACTIVE_FILL_RGB = 0x267554;
    private static final int ACTIVE_BORDER_RGB = 0x9BD5AD;
    private static final int ACTIVE_TEXT_RGB = 0xFFFFFF;

    private VirtualGamepadMacroButton macro;
    private boolean macroRunning = false;
    private int opacityAlpha = 230;

    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint borderPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF pillRect = new RectF();

    public MacroButtonElement(
            VirtualController controller,
            Context context,
            VirtualGamepadMacroButton macro,
            int elementId) {
        super(controller, context, elementId,
                VirtualGamepadMacroButton.editorKeyForId(macro != null ? macro.id : ""));
        this.macro = macro != null ? macro.copy() : null;

        fillPaint.setStyle(Paint.Style.FILL);
        borderPaint.setStyle(Paint.Style.STROKE);
        textPaint.setTextAlign(Paint.Align.CENTER);
        textPaint.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
    }

    public String getMacroId() {
        return macro != null ? macro.id : null;
    }

    public VirtualGamepadMacroButton getMacro() {
        return macro;
    }

    public void setMacro(VirtualGamepadMacroButton macro, int elementId) {
        this.macro = macro != null ? macro.copy() : null;
        setElementId(elementId);
        invalidate();
    }

    public void setMacroRunning(boolean running) {
        if (this.macroRunning != running) {
            this.macroRunning = running;
            invalidate();
        }
    }

    @Override
    public void setOpacity(int opacity) {
        int clampedPercent = Math.max(0, Math.min(100, opacity));
        this.opacityAlpha = Math.max(0, Math.min(255, Math.round(clampedPercent * 255f / 100f)));
        super.setOpacity(clampedPercent);
    }

    @Override
    public void setLayoutVisible(boolean visible) {
        super.setLayoutVisible(visible);
        if (!visible) {
            boolean wasActive = isPressed() || macroRunning;
            resetInputState();
            if (wasActive && virtualController != null && macro != null) {
                virtualController.cancelMacro(macro.id);
            }
        }
    }

    @Override
    public void resetInputState() {
        this.macroRunning = false;
        super.resetInputState();
    }

    @Override
    protected void onDetachedFromWindow() {
        boolean wasActive = isPressed() || macroRunning;
        this.macroRunning = false;
        setPressed(false);
        if (wasActive && virtualController != null) {
            virtualController.cancelAllMacros();
        }
        super.onDetachedFromWindow();
    }

    @Override
    protected void onElementDraw(Canvas canvas) {
        canvas.drawColor(Color.TRANSPARENT);

        int w = getWidth();
        int h = getHeight();
        if (w <= 0 || h <= 0) {
            return;
        }

        boolean active = isPressed() || macroRunning;
        float strokeW = Math.max(2f, getDefaultStrokeWidth() * (active ? 1.25f : 1.0f));
        float inset = strokeW * 0.5f + 1f;
        pillRect.set(inset, inset, Math.max(inset, w - inset), Math.max(inset, h - inset));
        float cornerRadius = Math.min(pillRect.width(), pillRect.height()) * 0.45f;

        int fillAlpha = Math.round(opacityAlpha * (active ? 0.88f : 0.72f));
        fillPaint.setColor((fillAlpha << 24) | (active ? ACTIVE_FILL_RGB : IDLE_FILL_RGB));
        canvas.drawRoundRect(pillRect, cornerRadius, cornerRadius, fillPaint);

        int borderAlpha = Math.round(opacityAlpha * (active ? 1.0f : 0.92f));
        borderPaint.setStrokeWidth(strokeW);
        borderPaint.setColor((borderAlpha << 24) | (active ? ACTIVE_BORDER_RGB : IDLE_BORDER_RGB));
        canvas.drawRoundRect(pillRect, cornerRadius, cornerRadius, borderPaint);

        String label = macro != null ? macro.label : "";
        if (label != null && !label.isEmpty()) {
            float maxTextW = pillRect.width() * 0.80f;
            float baseSize = Math.min(h * 0.36f, w * 0.30f);
            float textSize = Math.max(10f, baseSize);
            textPaint.setTextSize(textSize);
            float measuredW = textPaint.measureText(label);
            if (measuredW > maxTextW && measuredW > 0f) {
                textSize = Math.max(9f, textSize * (maxTextW / measuredW));
                textPaint.setTextSize(textSize);
            }
            textPaint.setColor((opacityAlpha << 24) | (active ? ACTIVE_TEXT_RGB : IDLE_TEXT_RGB));
            Paint.FontMetrics fm = textPaint.getFontMetrics();
            float baselineY = pillRect.centerY() - (fm.ascent + fm.descent) * 0.5f;
            canvas.drawText(label, pillRect.centerX(), baselineY, textPaint);
        }
    }

    @Override
    public boolean onElementTouchEvent(MotionEvent event) {
        if (macro == null || virtualController == null) {
            return false;
        }
        int action = event.getActionMasked();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
                setPressed(true);
                virtualController.onMacroButtonPressed(macro);
                invalidate();
                return true;
            case MotionEvent.ACTION_MOVE:
                return true;
            case MotionEvent.ACTION_UP:
                setPressed(false);
                virtualController.onMacroButtonReleased(macro);
                invalidate();
                return true;
            case MotionEvent.ACTION_CANCEL:
                setPressed(false);
                virtualController.cancelAllMacros();
                invalidate();
                return true;
            default:
                return true;
        }
    }
}
