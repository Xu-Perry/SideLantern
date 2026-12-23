/**
 * Created by Karim Mreisi.
 */

package com.limelight.binding.input.virtual_controller;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.drawable.Drawable;
import android.view.MotionEvent;

import java.util.ArrayList;
import java.util.List;

/**
 * This is a digital button on screen element. It is used to get click and double click user input.
 */
public class DigitalButton extends VirtualControllerElement {

    private static final int FACE_A_ACCENT_RGB = 0x34D399;
    private static final int FACE_B_ACCENT_RGB = 0xF87171;
    private static final int FACE_X_ACCENT_RGB = 0x60A5FA;
    private static final int FACE_Y_ACCENT_RGB = 0xFBBF24;

    private static final int FACE_A_PRESSED_FILL = COLOR_PRESSED_FILL;
    private static final int FACE_B_PRESSED_FILL = 0xB86B2429;
    private static final int FACE_X_PRESSED_FILL = 0xB81E4976;
    private static final int FACE_Y_PRESSED_FILL = 0xB86E4F14;

    private static final int FACE_IDLE_RING_ALPHA = 0x8C;    // ~55% alpha idle
    private static final int FACE_PRESSED_RING_ALPHA = 0xEB; // ~92% alpha pressed

    private enum ButtonStyle {
        FACE,
        SHOULDER_LEFT,
        SHOULDER_RIGHT,
        STICK_CLICK,
        START,
        SELECT,
        GUIDE,
        GENERIC
    }

    /**
     * Listener interface to update registered observers.
     */
    public interface DigitalButtonListener {

        /**
         * onClick event will be fired on button click.
         */
        void onClick();

        /**
         * onLongClick event will be fired on button long click.
         */
        void onLongClick();

        /**
         * onRelease event will be fired on button unpress.
         */
        void onRelease();
    }

    private List<DigitalButtonListener> listeners = new ArrayList<>();
    private String text = "";
    private int icon = -1;
    private Drawable cachedIcon = null;
    private long timerLongClickTimeout = 3000;
    private final Runnable longClickRunnable = new Runnable() {
        @Override
        public void run() {
            onLongClickCallback();
        }
    };

    private final ButtonStyle buttonStyle;
    private int faceAccentRgb = COLOR_EMERALD_ACCENT_RGB;
    private int facePressedFill = COLOR_PRESSED_FILL;

    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint highlightPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint glyphPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);
    private final Paint.FontMetrics fontMetrics = new Paint.FontMetrics();

    private final RectF rect = new RectF();
    private final RectF innerRect = new RectF();
    private final RectF glyphRect = new RectF();
    private final Path glyphPath = new Path();

    private int layer;
    private DigitalButton movingButton = null;

    boolean inRange(float x, float y) {
        return (this.getX() < x && this.getX() + this.getWidth() > x) &&
                (this.getY() < y && this.getY() + this.getHeight() > y);
    }

    public boolean checkMovement(float x, float y, DigitalButton movingButton) {
        // check if the movement happened in the same layer
        if (movingButton.layer != this.layer) {
            return false;
        }

        // save current pressed state
        boolean wasPressed = isPressed();

        // check if the movement directly happened on the button
        if ((this.movingButton == null || movingButton == this.movingButton)
                && this.inRange(x, y)) {
            // set button pressed state depending on moving button pressed state
            if (this.isPressed() != movingButton.isPressed()) {
                this.setPressed(movingButton.isPressed());
            }
        }
        // check if the movement is outside of the range and the movement button
        // is the saved moving button
        else if (movingButton == this.movingButton) {
            this.setPressed(false);
        }

        // check if a change occurred
        if (wasPressed != isPressed()) {
            if (isPressed()) {
                // is pressed set moving button and emit click event
                this.movingButton = movingButton;
                onClickCallback();
            } else {
                // no longer pressed reset moving button and emit release event
                this.movingButton = null;
                onReleaseCallback();
            }

            invalidate();

            return true;
        }

        return false;
    }

    private void checkMovementForAllButtons(float x, float y) {
        for (VirtualControllerElement element : virtualController.getElements()) {
            if (element != this && element instanceof DigitalButton
                    && element.isLayoutVisible() && element.getVisibility() == VISIBLE) {
                ((DigitalButton) element).checkMovement(x, y, this);
            }
        }
    }

    public DigitalButton(VirtualController controller, int elementId, int layer, Context context) {
        super(controller, context, elementId);
        this.layer = layer;
        this.buttonStyle = resolveButtonStyle(elementId);

        fillPaint.setStyle(Paint.Style.FILL);
        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setStrokeJoin(Paint.Join.ROUND);
        highlightPaint.setStyle(Paint.Style.STROKE);
        highlightPaint.setStrokeCap(Paint.Cap.ROUND);
        glyphPaint.setStrokeCap(Paint.Cap.ROUND);
        glyphPaint.setStrokeJoin(Paint.Join.ROUND);
        textPaint.setStyle(Paint.Style.FILL);
        textPaint.setTextAlign(Paint.Align.CENTER);
        textPaint.setTypeface(getLabelTypeface());

        updateFaceAccent();
    }

    private static ButtonStyle resolveButtonStyle(int elementId) {
        switch (elementId) {
            case EID_A:
            case EID_B:
            case EID_X:
            case EID_Y:
                return ButtonStyle.FACE;
            case EID_LB:
            case EID_LT:
                return ButtonStyle.SHOULDER_LEFT;
            case EID_RB:
            case EID_RT:
                return ButtonStyle.SHOULDER_RIGHT;
            case EID_LSB:
            case EID_RSB:
                return ButtonStyle.STICK_CLICK;
            case EID_START:
                return ButtonStyle.START;
            case EID_BACK:
                return ButtonStyle.SELECT;
            case EID_GDB:
                return ButtonStyle.GUIDE;
            default:
                return ButtonStyle.GENERIC;
        }
    }

    private void updateFaceAccent() {
        if (buttonStyle != ButtonStyle.FACE) {
            return;
        }
        String label = text != null ? text.trim() : "";
        if ("A".equalsIgnoreCase(label)) {
            faceAccentRgb = FACE_A_ACCENT_RGB;
            facePressedFill = FACE_A_PRESSED_FILL;
            return;
        } else if ("B".equalsIgnoreCase(label)) {
            faceAccentRgb = FACE_B_ACCENT_RGB;
            facePressedFill = FACE_B_PRESSED_FILL;
            return;
        } else if ("X".equalsIgnoreCase(label)) {
            faceAccentRgb = FACE_X_ACCENT_RGB;
            facePressedFill = FACE_X_PRESSED_FILL;
            return;
        } else if ("Y".equalsIgnoreCase(label)) {
            faceAccentRgb = FACE_Y_ACCENT_RGB;
            facePressedFill = FACE_Y_PRESSED_FILL;
            return;
        }

        switch (elementId) {
            case EID_B:
                faceAccentRgb = FACE_B_ACCENT_RGB;
                facePressedFill = FACE_B_PRESSED_FILL;
                break;
            case EID_X:
                faceAccentRgb = FACE_X_ACCENT_RGB;
                facePressedFill = FACE_X_PRESSED_FILL;
                break;
            case EID_Y:
                faceAccentRgb = FACE_Y_ACCENT_RGB;
                facePressedFill = FACE_Y_PRESSED_FILL;
                break;
            case EID_A:
            default:
                faceAccentRgb = FACE_A_ACCENT_RGB;
                facePressedFill = FACE_A_PRESSED_FILL;
                break;
        }
    }

    public void addDigitalButtonListener(DigitalButtonListener listener) {
        listeners.add(listener);
    }

    public void setText(String text) {
        this.text = text != null ? text : "";
        updateFaceAccent();
        invalidate();
    }

    public void setIcon(int id) {
        if (this.icon == id && (id == -1 || cachedIcon != null)) {
            return;
        }
        this.icon = id;
        if (id != -1 && getResources() != null && getContext() != null) {
            Drawable loaded = getResources().getDrawable(id, getContext().getTheme());
            if (loaded != null) {
                Drawable mutated = loaded.mutate();
                mutated.setTint(Color.WHITE);
                this.cachedIcon = mutated;
            } else {
                this.cachedIcon = null;
            }
        } else {
            this.cachedIcon = null;
        }
        invalidate();
    }

    @Override
    public void resetInputState() {
        if (virtualController != null) {
            virtualController.getHandler().removeCallbacks(longClickRunnable);
        }
        movingButton = null;
        super.resetInputState();
    }

    @Override
    protected void onDetachedFromWindow() {
        if (virtualController != null) {
            virtualController.getHandler().removeCallbacks(longClickRunnable);
        }
        movingButton = null;
        setPressed(false);
        super.onDetachedFromWindow();
    }

    @Override
    protected void onElementDraw(Canvas canvas) {
        int w = getWidth();
        int h = getHeight();
        if (w <= 0 || h <= 0) {
            return;
        }

        // set transparent background
        canvas.drawColor(Color.TRANSPARENT);

        boolean pressed = isPressed();
        boolean legacyConfig = isLegacyConfigMode();

        switch (buttonStyle) {
            case FACE:
                drawFaceButton(canvas, w, h, pressed, legacyConfig);
                break;
            case SHOULDER_LEFT:
                drawShoulderButton(canvas, w, h, pressed, legacyConfig, true);
                break;
            case SHOULDER_RIGHT:
                drawShoulderButton(canvas, w, h, pressed, legacyConfig, false);
                break;
            case STICK_CLICK:
                drawStickClickButton(canvas, w, h, pressed, legacyConfig);
                break;
            case START:
                drawMenuPillButton(canvas, w, h, pressed, legacyConfig, true);
                break;
            case SELECT:
                drawMenuPillButton(canvas, w, h, pressed, legacyConfig, false);
                break;
            case GUIDE:
                drawGuideButton(canvas, w, h, pressed, legacyConfig);
                break;
            case GENERIC:
            default:
                drawGenericButton(canvas, w, h, pressed, legacyConfig);
                break;
        }
    }

    private void drawFaceButton(Canvas canvas, int w, int h, boolean pressed, boolean legacyConfig) {
        float minDim = Math.min(w, h);
        float idleStroke = clampStroke(dp(1.5f), minDim);
        float activeStroke = clampStroke(dp(2.0f), minDim);
        float cx = w * 0.5f;
        float cy = h * 0.5f;
        float radius = minDim * 0.5f - activeStroke * 0.5f - dp(1.0f);
        if (radius <= 1f) {
            return;
        }

        // Translucent obsidian disc (or accent-tinted glass when pressed)
        fillPaint.setColor(applyOpacity(pressed ? facePressedFill : COLOR_IDLE_FILL));
        canvas.drawCircle(cx, cy, radius, fillPaint);

        // Subtle upper inner specular glass sheen
        float hlRadius = radius - idleStroke * 1.15f;
        if (hlRadius > 2f) {
            innerRect.set(cx - hlRadius, cy - hlRadius, cx + hlRadius, cy + hlRadius);
            highlightPaint.setStrokeWidth(clampStroke(dp(1.1f), minDim));
            highlightPaint.setColor(applyOpacity(pressed ? 0x48FFFFFF : COLOR_IDLE_HIGHLIGHT));
            canvas.drawArc(innerRect, 205f, 130f, false, highlightPaint);
        }

        // Restrained face-button accent ring (brighter on press; respects edit mode)
        strokePaint.setStrokeWidth(pressed ? activeStroke : idleStroke);
        if (legacyConfig) {
            strokePaint.setColor(getDefaultColor());
        } else {
            int ringAlpha = pressed ? FACE_PRESSED_RING_ALPHA : FACE_IDLE_RING_ALPHA;
            strokePaint.setColor(applyOpacity((ringAlpha << 24) | faceAccentRgb));
        }
        canvas.drawCircle(cx, cy, radius, strokePaint);

        if (cachedIcon != null) {
            drawPaddedIcon(canvas, cx, cy, radius * 1.25f, pressed);
        } else if (!text.isEmpty()) {
            drawCenteredLabel(canvas, text, cx, cy, radius * 0.94f, pressed);
        }
    }

    private void drawShoulderButton(
            Canvas canvas, int w, int h, boolean pressed, boolean legacyConfig, boolean leftSide) {
        float minDim = Math.min(w, h);
        float idleStroke = clampStroke(dp(1.5f), minDim);
        float activeStroke = clampStroke(dp(1.9f), minDim);
        float stroke = pressed ? activeStroke : idleStroke;
        float inset = activeStroke * 0.5f + dp(1.25f);
        rect.set(inset, inset, w - inset, h - inset);
        if (rect.width() <= 2f || rect.height() <= 2f) {
            return;
        }

        float cornerRadius = Math.min(rect.width(), rect.height()) * 0.38f;

        // Rounded shoulder capsule fill
        fillPaint.setColor(applyOpacity(pressed ? COLOR_PRESSED_FILL : COLOR_IDLE_FILL));
        canvas.drawRoundRect(rect, cornerRadius, cornerRadius, fillPaint);

        // Subtle angled top rim highlight evoking physical shoulder bumpers/triggers
        float padX = Math.min(rect.width() * 0.35f, Math.max(cornerRadius * 0.58f, dp(6f)));
        if (rect.right - padX > rect.left + padX) {
            float highY = rect.top + stroke * 1.15f + dp(0.75f);
            float slope = Math.min(dp(2.5f), rect.height() * 0.045f);
            glyphPath.rewind();
            if (leftSide) {
                glyphPath.moveTo(rect.left + padX, highY + slope);
                glyphPath.quadTo(rect.centerX(), highY - slope * 0.15f, rect.right - padX, highY);
            } else {
                glyphPath.moveTo(rect.left + padX, highY);
                glyphPath.quadTo(rect.centerX(), highY - slope * 0.15f, rect.right - padX, highY + slope);
            }
            highlightPaint.setStrokeWidth(clampStroke(dp(1.25f), minDim));
            highlightPaint.setColor(applyOpacity(pressed ? COLOR_PRESSED_HIGHLIGHT : 0x3AFFFFFF));
            canvas.drawPath(glyphPath, highlightPaint);
        }

        // Crisp hairline capsule outline
        strokePaint.setStrokeWidth(stroke);
        strokePaint.setColor(legacyConfig
                ? getDefaultColor()
                : applyOpacity(pressed ? COLOR_PRESSED_RIM : COLOR_IDLE_RIM));
        canvas.drawRoundRect(rect, cornerRadius, cornerRadius, strokePaint);

        if (cachedIcon != null) {
            drawPaddedIcon(canvas, rect.centerX(), rect.centerY(), Math.min(rect.width(), rect.height()) * 0.58f, pressed);
        } else if (!text.isEmpty()) {
            float textSize = Math.min(rect.height() * 0.44f, rect.width() * 0.30f);
            drawCenteredLabel(canvas, text, rect.centerX(), rect.centerY(), textSize, pressed);
        }
    }

    private void drawStickClickButton(Canvas canvas, int w, int h, boolean pressed, boolean legacyConfig) {
        float minDim = Math.min(w, h);
        float idleStroke = clampStroke(dp(1.5f), minDim);
        float activeStroke = clampStroke(dp(1.9f), minDim);
        float cx = w * 0.5f;
        float cy = h * 0.5f;
        float radius = minDim * 0.5f - activeStroke * 0.5f - dp(1.0f);
        if (radius <= 1f) {
            return;
        }

        // Sleek dark circular disc
        fillPaint.setColor(applyOpacity(pressed ? COLOR_PRESSED_FILL : COLOR_IDLE_FILL));
        canvas.drawCircle(cx, cy, radius, fillPaint);

        // Subtle upper inner specular glass sheen
        float hlRadius = radius - idleStroke * 1.15f;
        if (hlRadius > 2f) {
            innerRect.set(cx - hlRadius, cy - hlRadius, cx + hlRadius, cy + hlRadius);
            highlightPaint.setStrokeWidth(clampStroke(dp(1.0f), minDim));
            highlightPaint.setColor(applyOpacity(pressed ? COLOR_PRESSED_HIGHLIGHT : COLOR_IDLE_HIGHLIGHT));
            canvas.drawArc(innerRect, 205f, 130f, false, highlightPaint);
        }

        // Subtle inner concentric ring evoking thumbstick top bevel
        strokePaint.setStrokeWidth(clampStroke(dp(1.0f), minDim));
        strokePaint.setColor(applyOpacity(pressed ? 0x58A7F3D0 : 0x36FFFFFF));
        canvas.drawCircle(cx, cy, radius * 0.78f, strokePaint);

        // Outer rim
        strokePaint.setStrokeWidth(pressed ? activeStroke : idleStroke);
        strokePaint.setColor(legacyConfig
                ? getDefaultColor()
                : applyOpacity(pressed ? COLOR_PRESSED_RIM : COLOR_IDLE_RIM));
        canvas.drawCircle(cx, cy, radius, strokePaint);

        if (cachedIcon != null) {
            drawPaddedIcon(canvas, cx, cy, radius * 1.15f, pressed);
        } else if (!text.isEmpty()) {
            drawCenteredLabel(canvas, text, cx, cy, radius * 0.72f, pressed);
        }
    }

    private void drawMenuPillButton(
            Canvas canvas, int w, int h, boolean pressed, boolean legacyConfig, boolean isStart) {
        float minDim = Math.min(w, h);
        float idleStroke = clampStroke(dp(1.5f), minDim);
        float activeStroke = clampStroke(dp(1.9f), minDim);
        float stroke = pressed ? activeStroke : idleStroke;
        float inset = activeStroke * 0.5f + dp(1.25f);
        rect.set(inset, inset, w - inset, h - inset);
        if (rect.width() <= 2f || rect.height() <= 2f) {
            return;
        }

        float pillRadius = Math.min(rect.width(), rect.height()) * 0.5f;

        // Compact pill fill
        fillPaint.setColor(applyOpacity(pressed ? COLOR_PRESSED_FILL : COLOR_IDLE_FILL));
        canvas.drawRoundRect(rect, pillRadius, pillRadius, fillPaint);

        // Subtle top glass sheen along straight top edge
        float sheenPad = pillRadius * 0.85f;
        if (rect.right - sheenPad > rect.left + sheenPad) {
            float sheenY = rect.top + stroke * 1.1f + dp(0.5f);
            highlightPaint.setStrokeWidth(clampStroke(dp(1.0f), minDim));
            highlightPaint.setColor(applyOpacity(pressed ? COLOR_PRESSED_HIGHLIGHT : COLOR_IDLE_HIGHLIGHT));
            canvas.drawLine(rect.left + sheenPad, sheenY, rect.right - sheenPad, sheenY, highlightPaint);
        }

        // Crisp pill outline
        strokePaint.setStrokeWidth(stroke);
        strokePaint.setColor(legacyConfig
                ? getDefaultColor()
                : applyOpacity(pressed ? COLOR_PRESSED_RIM : COLOR_IDLE_RIM));
        canvas.drawRoundRect(rect, pillRadius, pillRadius, strokePaint);

        if (cachedIcon != null) {
            drawPaddedIcon(canvas, rect.centerX(), rect.centerY(), Math.min(rect.width(), rect.height()) * 0.54f, pressed);
            return;
        }

        float cx = rect.centerX();
        float cy = rect.centerY();
        int glyphColor = applyOpacity(pressed ? COLOR_LABEL_PRESSED : COLOR_LABEL_IDLE);

        if (isStart) {
            // Start: 3 clean horizontal menu bars
            float glyphH = rect.height() * 0.42f;
            float barW = Math.min(rect.width() * 0.28f, glyphH * 1.45f);
            float halfBarW = barW * 0.5f;
            float step = glyphH * 0.36f;

            glyphPaint.setStyle(Paint.Style.STROKE);
            glyphPaint.setStrokeWidth(clampStroke(Math.max(dp(1.6f), glyphH * 0.14f), minDim));
            glyphPaint.setColor(glyphColor);

            canvas.drawLine(cx - halfBarW, cy - step, cx + halfBarW, cy - step, glyphPaint);
            canvas.drawLine(cx - halfBarW, cy, cx + halfBarW, cy, glyphPaint);
            canvas.drawLine(cx - halfBarW, cy + step, cx + halfBarW, cy + step, glyphPaint);
        } else {
            // Select / Back: two overlapping mini rounded rectangles (non-overlapping open back L-path)
            float glyphH = rect.height() * 0.44f;
            float boxW = glyphH * 0.86f;
            float boxH = glyphH * 0.66f;
            float offset = glyphH * 0.28f;
            float boxCr = Math.max(dp(1.25f), boxH * 0.18f);
            float glyphStroke = clampStroke(Math.max(dp(1.45f), glyphH * 0.11f), minDim);

            float bx1 = cx - (boxW + offset) * 0.5f;
            float by1 = cy - (boxH + offset) * 0.5f;
            float bx2 = bx1 + boxW;
            float by2 = by1 + boxH;

            float fx1 = bx1 + offset;
            float fy1 = by1 + offset;
            float fx2 = fx1 + boxW;
            float fy2 = fy1 + boxH;

            float stopX = Math.max(bx1 + boxCr, fx1 - glyphStroke * 0.85f);
            float stopY = Math.max(by1 + boxCr, fy1 - glyphStroke * 0.85f);

            glyphPaint.setStyle(Paint.Style.STROKE);
            glyphPaint.setStrokeWidth(glyphStroke);
            glyphPaint.setColor(glyphColor);

            glyphPath.rewind();
            glyphPath.moveTo(stopX, by2);
            glyphPath.lineTo(bx1 + boxCr, by2);
            glyphPath.quadTo(bx1, by2, bx1, by2 - boxCr);
            glyphPath.lineTo(bx1, by1 + boxCr);
            glyphPath.quadTo(bx1, by1, bx1 + boxCr, by1);
            glyphPath.lineTo(bx2 - boxCr, by1);
            glyphPath.quadTo(bx2, by1, bx2, by1 + boxCr);
            glyphPath.lineTo(bx2, stopY);
            canvas.drawPath(glyphPath, glyphPaint);

            glyphRect.set(fx1, fy1, fx2, fy2);
            canvas.drawRoundRect(glyphRect, boxCr, boxCr, glyphPaint);
        }
    }

    private void drawGuideButton(Canvas canvas, int w, int h, boolean pressed, boolean legacyConfig) {
        float minDim = Math.min(w, h);
        float idleStroke = clampStroke(dp(1.5f), minDim);
        float activeStroke = clampStroke(dp(1.9f), minDim);
        float cx = w * 0.5f;
        float cy = h * 0.5f;
        float radius = minDim * 0.5f - activeStroke * 0.5f - dp(1.0f);
        if (radius <= 1f) {
            return;
        }

        // Sleek circular obsidian disc
        fillPaint.setColor(applyOpacity(pressed ? COLOR_PRESSED_FILL : COLOR_IDLE_FILL));
        canvas.drawCircle(cx, cy, radius, fillPaint);

        // Subtle upper specular highlight arc
        float hlRadius = radius - idleStroke * 1.15f;
        if (hlRadius > 2f) {
            innerRect.set(cx - hlRadius, cy - hlRadius, cx + hlRadius, cy + hlRadius);
            highlightPaint.setStrokeWidth(clampStroke(dp(1.0f), minDim));
            highlightPaint.setColor(applyOpacity(pressed ? COLOR_PRESSED_HIGHLIGHT : COLOR_IDLE_HIGHLIGHT));
            canvas.drawArc(innerRect, 205f, 130f, false, highlightPaint);
        }

        // Outer rim
        strokePaint.setStrokeWidth(pressed ? activeStroke : idleStroke);
        strokePaint.setColor(legacyConfig
                ? getDefaultColor()
                : applyOpacity(pressed ? COLOR_PRESSED_RIM : COLOR_IDLE_RIM));
        canvas.drawCircle(cx, cy, radius, strokePaint);

        if (cachedIcon != null) {
            drawPaddedIcon(canvas, cx, cy, radius * 1.15f, pressed);
            return;
        }

        // Clean geometric SideLantern home/lantern ring mark: outer white ring + emerald core jewel
        glyphPaint.setStyle(Paint.Style.STROKE);
        glyphPaint.setStrokeWidth(clampStroke(Math.max(dp(1.5f), radius * 0.11f), minDim));
        glyphPaint.setColor(applyOpacity(pressed ? COLOR_LABEL_PRESSED : COLOR_LABEL_IDLE));
        canvas.drawCircle(cx, cy, radius * 0.44f, glyphPaint);

        glyphPaint.setStyle(Paint.Style.FILL);
        glyphPaint.setColor(applyOpacity(pressed ? COLOR_LABEL_PRESSED : (0xE6000000 | COLOR_EMERALD_ACCENT_RGB)));
        canvas.drawCircle(cx, cy, radius * 0.17f, glyphPaint);
    }

    private void drawGenericButton(Canvas canvas, int w, int h, boolean pressed, boolean legacyConfig) {
        float minDim = Math.min(w, h);
        float idleStroke = clampStroke(dp(1.5f), minDim);
        float activeStroke = clampStroke(dp(1.9f), minDim);
        float stroke = pressed ? activeStroke : idleStroke;
        float cx = w * 0.5f;
        float cy = h * 0.5f;

        if (w > h * 1.15f) {
            float inset = activeStroke * 0.5f + dp(1.25f);
            rect.set(inset, inset, w - inset, h - inset);
            float cr = Math.min(rect.width(), rect.height()) * 0.38f;
            fillPaint.setColor(applyOpacity(pressed ? COLOR_PRESSED_FILL : COLOR_IDLE_FILL));
            canvas.drawRoundRect(rect, cr, cr, fillPaint);

            strokePaint.setStrokeWidth(stroke);
            strokePaint.setColor(legacyConfig
                    ? getDefaultColor()
                    : applyOpacity(pressed ? COLOR_PRESSED_RIM : COLOR_IDLE_RIM));
            canvas.drawRoundRect(rect, cr, cr, strokePaint);
        } else {
            float radius = minDim * 0.5f - activeStroke * 0.5f - dp(1.0f);
            if (radius <= 1f) {
                return;
            }
            fillPaint.setColor(applyOpacity(pressed ? COLOR_PRESSED_FILL : COLOR_IDLE_FILL));
            canvas.drawCircle(cx, cy, radius, fillPaint);

            strokePaint.setStrokeWidth(stroke);
            strokePaint.setColor(legacyConfig
                    ? getDefaultColor()
                    : applyOpacity(pressed ? COLOR_PRESSED_RIM : COLOR_IDLE_RIM));
            canvas.drawCircle(cx, cy, radius, strokePaint);
        }

        if (cachedIcon != null) {
            drawPaddedIcon(canvas, cx, cy, minDim * 0.56f, pressed);
        } else if (!text.isEmpty()) {
            drawCenteredLabel(canvas, text, cx, cy, minDim * 0.38f, pressed);
        }
    }

    private void drawCenteredLabel(
            Canvas canvas, String label, float cx, float cy, float textSize, boolean pressed) {
        textPaint.setTextSize(textSize);
        textPaint.setColor(applyOpacity(pressed ? COLOR_LABEL_PRESSED : COLOR_LABEL_IDLE));
        textPaint.getFontMetrics(fontMetrics);
        float baseline = cy - (fontMetrics.ascent + fontMetrics.descent) * 0.5f;
        canvas.drawText(label, cx, baseline, textPaint);
    }

    private void drawPaddedIcon(Canvas canvas, float cx, float cy, float iconSize, boolean pressed) {
        int half = Math.max(1, Math.round(iconSize * 0.5f));
        int left = Math.round(cx) - half;
        int top = Math.round(cy) - half;
        cachedIcon.setBounds(left, top, left + half * 2, top + half * 2);
        cachedIcon.setAlpha(scaleAlpha(pressed ? 0xFF : 0xEB));
        cachedIcon.draw(canvas);
    }

    private void onClickCallback() {
        _DBG("clicked");
        // notify listeners
        for (DigitalButtonListener listener : listeners) {
            listener.onClick();
        }

        virtualController.getHandler().removeCallbacks(longClickRunnable);
        virtualController.getHandler().postDelayed(longClickRunnable, timerLongClickTimeout);
    }

    private void onLongClickCallback() {
        _DBG("long click");
        // notify listeners
        for (DigitalButtonListener listener : listeners) {
            listener.onLongClick();
        }
    }

    private void onReleaseCallback() {
        _DBG("released");
        // notify listeners
        for (DigitalButtonListener listener : listeners) {
            listener.onRelease();
        }

        // We may be called for a release without a prior click
        virtualController.getHandler().removeCallbacks(longClickRunnable);
    }

    @Override
    public boolean onElementTouchEvent(MotionEvent event) {
        // get masked (not specific to a pointer) action
        float x = getX() + event.getX();
        float y = getY() + event.getY();
        int action = event.getActionMasked();

        switch (action) {
            case MotionEvent.ACTION_DOWN: {
                movingButton = null;
                setPressed(true);
                onClickCallback();

                invalidate();

                return true;
            }
            case MotionEvent.ACTION_MOVE: {
                checkMovementForAllButtons(x, y);

                return true;
            }
            case MotionEvent.ACTION_CANCEL:
            case MotionEvent.ACTION_UP: {
                setPressed(false);
                onReleaseCallback();

                checkMovementForAllButtons(x, y);

                invalidate();

                return true;
            }
            default: {
            }
        }
        return true;
    }
}
