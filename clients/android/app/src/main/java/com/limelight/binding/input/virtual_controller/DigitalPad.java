/**
 * Created by Karim Mreisi.
 */

package com.limelight.binding.input.virtual_controller;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.view.MotionEvent;

import java.util.ArrayList;
import java.util.List;

public class DigitalPad extends VirtualControllerElement {
    public final static int DIGITAL_PAD_DIRECTION_NO_DIRECTION = 0;
    int direction = DIGITAL_PAD_DIRECTION_NO_DIRECTION;
    public final static int DIGITAL_PAD_DIRECTION_LEFT = 1;
    public final static int DIGITAL_PAD_DIRECTION_UP = 2;
    public final static int DIGITAL_PAD_DIRECTION_RIGHT = 4;
    public final static int DIGITAL_PAD_DIRECTION_DOWN = 8;
    List<DigitalPadListener> listeners = new ArrayList<>();

    private static final int COLOR_DPAD_DIMPLE_FILL = 0x52060A08;
    private static final int COLOR_DPAD_DIMPLE_RIM = 0x28FFFFFF;
    private static final int COLOR_DPAD_ARROW_IDLE = 0x9EEAF4EE;
    private static final int COLOR_DPAD_ARROW_GLOW = 0x7034D399;
    private static final int COLOR_DPAD_CENTER_ACTIVE = 0x66206850;

    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint highlightPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint arrowPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

    private final Path crossPath = new Path();
    private final Path arrowUpPath = new Path();
    private final Path arrowDownPath = new Path();
    private final Path arrowLeftPath = new Path();
    private final Path arrowRightPath = new Path();

    private int cachedW = -1;
    private int cachedH = -1;
    private float padLeft;
    private float padTop;
    private float padRight;
    private float padBottom;
    private float vx1;
    private float vx2;
    private float hy1;
    private float hy2;
    private float centerX;
    private float centerY;
    private float outerCornerRadius;
    private float innerFillet;
    private float dimpleRadius;

    public DigitalPad(VirtualController controller, Context context) {
        super(controller, context, EID_DPAD);

        fillPaint.setStyle(Paint.Style.FILL);
        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setStrokeJoin(Paint.Join.ROUND);
        strokePaint.setStrokeCap(Paint.Cap.ROUND);
        highlightPaint.setStyle(Paint.Style.STROKE);
        highlightPaint.setStrokeCap(Paint.Cap.ROUND);
        arrowPaint.setStrokeJoin(Paint.Join.ROUND);
        arrowPaint.setStrokeCap(Paint.Cap.ROUND);
    }

    public void addDigitalPadListener(DigitalPadListener listener) {
        listeners.add(listener);
    }

    @Override
    public void resetInputState() {
        direction = DIGITAL_PAD_DIRECTION_NO_DIRECTION;
        super.resetInputState();
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        if (w > 0 && h > 0) {
            rebuildGeometry(w, h);
        }
    }

    private void rebuildGeometry(int w, int h) {
        cachedW = w;
        cachedH = h;

        float minDim = Math.min(w, h);
        float stroke = clampStroke(dp(1.5f), minDim);
        float pad = Math.max(dp(2.0f), stroke + dp(0.75f));

        padLeft = pad;
        padTop = pad;
        padRight = w - pad;
        padBottom = h - pad;

        float usableW = Math.max(4f, padRight - padLeft);
        float usableH = Math.max(4f, padBottom - padTop);
        centerX = (padLeft + padRight) * 0.5f;
        centerY = (padTop + padBottom) * 0.5f;

        float armW = usableW * 0.34f;
        float armH = usableH * 0.34f;
        float armMin = Math.min(armW, armH);

        vx1 = centerX - armW * 0.5f;
        vx2 = centerX + armW * 0.5f;
        hy1 = centerY - armH * 0.5f;
        hy2 = centerY + armH * 0.5f;

        // Smoothly rounded outer corners (~16% of arm width) and subtle concave inner fillets
        outerCornerRadius = armMin * 0.16f;
        innerFillet = armMin * 0.10f;
        dimpleRadius = armMin * 0.27f;

        // Build unified sculpted rounded cross path (clockwise from top-left of top arm)
        crossPath.rewind();
        crossPath.moveTo(vx1 + outerCornerRadius, padTop);
        crossPath.lineTo(vx2 - outerCornerRadius, padTop);
        crossPath.quadTo(vx2, padTop, vx2, padTop + outerCornerRadius);
        crossPath.lineTo(vx2, hy1 - innerFillet);
        crossPath.quadTo(vx2, hy1, vx2 + innerFillet, hy1);
        crossPath.lineTo(padRight - outerCornerRadius, hy1);
        crossPath.quadTo(padRight, hy1, padRight, hy1 + outerCornerRadius);
        crossPath.lineTo(padRight, hy2 - outerCornerRadius);
        crossPath.quadTo(padRight, hy2, padRight - outerCornerRadius, hy2);
        crossPath.lineTo(vx2 + innerFillet, hy2);
        crossPath.quadTo(vx2, hy2, vx2, hy2 + innerFillet);
        crossPath.lineTo(vx2, padBottom - outerCornerRadius);
        crossPath.quadTo(vx2, padBottom, vx2 - outerCornerRadius, padBottom);
        crossPath.lineTo(vx1 + outerCornerRadius, padBottom);
        crossPath.quadTo(vx1, padBottom, vx1, padBottom - outerCornerRadius);
        crossPath.lineTo(vx1, hy2 + innerFillet);
        crossPath.quadTo(vx1, hy2, vx1 - innerFillet, hy2);
        crossPath.lineTo(padLeft + outerCornerRadius, hy2);
        crossPath.quadTo(padLeft, hy2, padLeft, hy2 - outerCornerRadius);
        crossPath.lineTo(padLeft, hy1 + outerCornerRadius);
        crossPath.quadTo(padLeft, hy1, padLeft + outerCornerRadius, hy1);
        crossPath.lineTo(vx1 - innerFillet, hy1);
        crossPath.quadTo(vx1, hy1, vx1, hy1 - innerFillet);
        crossPath.lineTo(vx1, padTop + outerCornerRadius);
        crossPath.quadTo(vx1, padTop, vx1 + outerCornerRadius, padTop);
        crossPath.close();

        // Build 4 crisp directional triangle arrows inside each arm
        float arrowHalfW = armMin * 0.21f;
        float arrowH = armMin * 0.19f;

        float upCy = padTop + (hy1 - padTop) * 0.48f;
        arrowUpPath.rewind();
        arrowUpPath.moveTo(centerX, upCy - arrowH * 0.55f);
        arrowUpPath.lineTo(centerX - arrowHalfW, upCy + arrowH * 0.45f);
        arrowUpPath.lineTo(centerX + arrowHalfW, upCy + arrowH * 0.45f);
        arrowUpPath.close();

        float downCy = hy2 + (padBottom - hy2) * 0.52f;
        arrowDownPath.rewind();
        arrowDownPath.moveTo(centerX, downCy + arrowH * 0.55f);
        arrowDownPath.lineTo(centerX - arrowHalfW, downCy - arrowH * 0.45f);
        arrowDownPath.lineTo(centerX + arrowHalfW, downCy - arrowH * 0.45f);
        arrowDownPath.close();

        float leftCx = padLeft + (vx1 - padLeft) * 0.48f;
        arrowLeftPath.rewind();
        arrowLeftPath.moveTo(leftCx - arrowH * 0.55f, centerY);
        arrowLeftPath.lineTo(leftCx + arrowH * 0.45f, centerY - arrowHalfW);
        arrowLeftPath.lineTo(leftCx + arrowH * 0.45f, centerY + arrowHalfW);
        arrowLeftPath.close();

        float rightCx = vx2 + (padRight - vx2) * 0.52f;
        arrowRightPath.rewind();
        arrowRightPath.moveTo(rightCx + arrowH * 0.55f, centerY);
        arrowRightPath.lineTo(rightCx - arrowH * 0.45f, centerY - arrowHalfW);
        arrowRightPath.lineTo(rightCx - arrowH * 0.45f, centerY + arrowHalfW);
        arrowRightPath.close();
    }

    @Override
    protected void onElementDraw(Canvas canvas) {
        int w = getWidth();
        int h = getHeight();
        if (w <= 0 || h <= 0) {
            return;
        }
        if (w != cachedW || h != cachedH) {
            rebuildGeometry(w, h);
        }

        // set transparent background
        canvas.drawColor(Color.TRANSPARENT);

        float minDim = Math.min(w, h);
        float stroke = clampStroke(dp(1.5f), minDim);
        boolean upPressed = (direction & DIGITAL_PAD_DIRECTION_UP) != 0;
        boolean downPressed = (direction & DIGITAL_PAD_DIRECTION_DOWN) != 0;
        boolean leftPressed = (direction & DIGITAL_PAD_DIRECTION_LEFT) != 0;
        boolean rightPressed = (direction & DIGITAL_PAD_DIRECTION_RIGHT) != 0;
        boolean anyPressed = direction != DIGITAL_PAD_DIRECTION_NO_DIRECTION;
        boolean legacyConfig = isLegacyConfigMode();

        // 1. Unified sculpted cross base fill (translucent dark glass)
        fillPaint.setColor(applyOpacity(COLOR_IDLE_FILL));
        canvas.drawPath(crossPath, fillPaint);

        // 2. Highlighted arm glow for active cardinal or diagonal directions (clipped cleanly to cross)
        if (anyPressed) {
            canvas.save();
            canvas.clipPath(crossPath);

            fillPaint.setColor(applyOpacity(COLOR_PRESSED_FILL));
            if (upPressed) {
                canvas.drawRect(vx1, padTop, vx2, hy1, fillPaint);
            }
            if (downPressed) {
                canvas.drawRect(vx1, hy2, vx2, padBottom, fillPaint);
            }
            if (leftPressed) {
                canvas.drawRect(padLeft, hy1, vx1, hy2, fillPaint);
            }
            if (rightPressed) {
                canvas.drawRect(vx2, hy1, padRight, hy2, fillPaint);
            }

            // Seamlessly bridge concave inner fillets when a diagonal pair is pressed
            if (upPressed && leftPressed) {
                canvas.drawRect(vx1 - innerFillet, hy1 - innerFillet, vx1, hy1, fillPaint);
            }
            if (upPressed && rightPressed) {
                canvas.drawRect(vx2, hy1 - innerFillet, vx2 + innerFillet, hy1, fillPaint);
            }
            if (downPressed && leftPressed) {
                canvas.drawRect(vx1 - innerFillet, hy2, vx1, hy2 + innerFillet, fillPaint);
            }
            if (downPressed && rightPressed) {
                canvas.drawRect(vx2, hy2, vx2 + innerFillet, hy2 + innerFillet, fillPaint);
            }

            // Subtle emerald tie-in across the center hub (drawn once so diagonals never double-blend)
            fillPaint.setColor(applyOpacity(COLOR_DPAD_CENTER_ACTIVE));
            canvas.drawRect(vx1, hy1, vx2, hy2, fillPaint);

            canvas.restore();
        }

        // 3. Subtle upper-edge glass sheen along top edges of top, left, and right arms
        float sheenInset = stroke * 1.15f + dp(0.5f);
        highlightPaint.setStrokeWidth(clampStroke(dp(1.0f), minDim));
        highlightPaint.setColor(applyOpacity(anyPressed ? COLOR_PRESSED_HIGHLIGHT : COLOR_IDLE_HIGHLIGHT));
        if (vx2 - outerCornerRadius > vx1 + outerCornerRadius) {
            canvas.drawLine(
                    vx1 + outerCornerRadius, padTop + sheenInset,
                    vx2 - outerCornerRadius, padTop + sheenInset,
                    highlightPaint);
        }
        if (vx1 - innerFillet > padLeft + outerCornerRadius) {
            canvas.drawLine(
                    padLeft + outerCornerRadius, hy1 + sheenInset,
                    vx1 - innerFillet, hy1 + sheenInset,
                    highlightPaint);
        }
        if (padRight - outerCornerRadius > vx2 + innerFillet) {
            canvas.drawLine(
                    vx2 + innerFillet, hy1 + sheenInset,
                    padRight - outerCornerRadius, hy1 + sheenInset,
                    highlightPaint);
        }

        // 4. Crisp hairline cross silhouette outline
        strokePaint.setStrokeWidth(stroke);
        strokePaint.setColor(legacyConfig
                ? getDefaultColor()
                : applyOpacity(anyPressed ? COLOR_PRESSED_RIM : COLOR_IDLE_RIM));
        canvas.drawPath(crossPath, strokePaint);

        // 5. Subtle recessed circular center dimple
        fillPaint.setColor(applyOpacity(COLOR_DPAD_DIMPLE_FILL));
        canvas.drawCircle(centerX, centerY, dimpleRadius, fillPaint);
        strokePaint.setStrokeWidth(clampStroke(dp(1.0f), minDim));
        strokePaint.setColor(applyOpacity(COLOR_DPAD_DIMPLE_RIM));
        canvas.drawCircle(centerX, centerY, dimpleRadius, strokePaint);

        // 6. Four crisp directional triangle arrows
        drawDirectionalArrow(canvas, arrowUpPath, upPressed, minDim);
        drawDirectionalArrow(canvas, arrowDownPath, downPressed, minDim);
        drawDirectionalArrow(canvas, arrowLeftPath, leftPressed, minDim);
        drawDirectionalArrow(canvas, arrowRightPath, rightPressed, minDim);
    }

    private void drawDirectionalArrow(Canvas canvas, Path arrowPath, boolean pressed, float minDim) {
        if (pressed) {
            // Soft emerald glow halo behind active arrow
            arrowPaint.setStyle(Paint.Style.STROKE);
            arrowPaint.setStrokeWidth(clampStroke(dp(2.5f), minDim));
            arrowPaint.setColor(applyOpacity(COLOR_DPAD_ARROW_GLOW));
            canvas.drawPath(arrowPath, arrowPaint);

            arrowPaint.setStyle(Paint.Style.FILL);
            arrowPaint.setColor(applyOpacity(COLOR_LABEL_PRESSED));
            canvas.drawPath(arrowPath, arrowPaint);
        } else {
            arrowPaint.setStyle(Paint.Style.FILL);
            arrowPaint.setColor(applyOpacity(COLOR_DPAD_ARROW_IDLE));
            canvas.drawPath(arrowPath, arrowPaint);
        }
    }

    private void newDirectionCallback(int direction) {
        _DBG("direction: " + direction);

        // notify listeners
        for (DigitalPadListener listener : listeners) {
            listener.onDirectionChange(direction);
        }
    }

    @Override
    public boolean onElementTouchEvent(MotionEvent event) {
        // get masked (not specific to a pointer) action
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_MOVE: {
                direction = 0;

                if (event.getX() < getPercent(getWidth(), 33)) {
                    direction |= DIGITAL_PAD_DIRECTION_LEFT;
                }
                if (event.getX() > getPercent(getWidth(), 66)) {
                    direction |= DIGITAL_PAD_DIRECTION_RIGHT;
                }
                if (event.getY() > getPercent(getHeight(), 66)) {
                    direction |= DIGITAL_PAD_DIRECTION_DOWN;
                }
                if (event.getY() < getPercent(getHeight(), 33)) {
                    direction |= DIGITAL_PAD_DIRECTION_UP;
                }
                newDirectionCallback(direction);
                invalidate();

                return true;
            }
            case MotionEvent.ACTION_CANCEL:
            case MotionEvent.ACTION_UP: {
                direction = 0;
                newDirectionCallback(direction);
                invalidate();

                return true;
            }
            default: {
            }
        }

        return true;
    }

    public interface DigitalPadListener {
        void onDirectionChange(int direction);
    }
}
