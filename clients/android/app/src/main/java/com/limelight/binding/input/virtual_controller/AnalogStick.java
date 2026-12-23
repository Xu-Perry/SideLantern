/**
 * Created by Karim Mreisi.
 */

package com.limelight.binding.input.virtual_controller;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.MotionEvent;

import java.util.ArrayList;
import java.util.List;

/**
 * This is a analog stick on screen element. It is used to get 2-Axis user input.
 */
public class AnalogStick extends VirtualControllerElement {

    /**
     * outer radius size in percent of the ui element
     */
    public static final int SIZE_RADIUS_COMPLETE = 90;
    /**
     * analog stick size in percent of the ui element
     */
    public static final int SIZE_RADIUS_ANALOG_STICK = 90;
    /**
     * dead zone size in percent of the ui element
     */
    public static final int SIZE_RADIUS_DEADZONE = 90;
    /**
     * time frame for a double click
     */
    public final static long timeoutDoubleClick = 350;

    /**
     * touch down time until the deadzone is lifted to allow precise movements with the analog sticks
     */
    public final static long timeoutDeadzone = 150;

    /**
     * Listener interface to update registered observers.
     */
    public interface AnalogStickListener {

        /**
         * onMovement event will be fired on real analog stick movement (outside of the deadzone).
         *
         * @param x horizontal position, value from -1.0 ... 0 .. 1.0
         * @param y vertical position, value from -1.0 ... 0 .. 1.0
         */
        void onMovement(float x, float y);

        /**
         * onClick event will be fired on click on the analog stick
         */
        void onClick();

        /**
         * onDoubleClick event will be fired on a double click in a short time frame on the analog
         * stick.
         */
        void onDoubleClick();

        /**
         * onRevoke event will be fired on unpress of the analog stick.
         */
        void onRevoke();
    }

    /**
     * Movement states of the analog sick.
     */
    private enum STICK_STATE {
        NO_MOVEMENT,
        MOVED_IN_DEAD_ZONE,
        MOVED_ACTIVE
    }

    /**
     * Click type states.
     */
    private enum CLICK_STATE {
        SINGLE,
        DOUBLE
    }

    /**
     * configuration if the analog stick should be displayed as circle or square
     */
    private boolean circle_stick = true; // TODO: implement square sick for simulations

    /**
     * outer radius, this size will be automatically updated on resize
     */
    private float radius_complete = 0;
    /**
     * analog stick radius, this size will be automatically updated on resize
     */
    private float radius_analog_stick = 0;
    /**
     * dead zone radius, this size will be automatically updated on resize
     */
    private float radius_dead_zone = 0;

    /**
     * horizontal position in relation to the center of the element
     */
    private float relative_x = 0;
    /**
     * vertical position in relation to the center of the element
     */
    private float relative_y = 0;


    private double movement_radius = 0;
    private double movement_angle = 0;

    private float position_stick_x = 0;
    private float position_stick_y = 0;

    private static final int COLOR_BASE_FILL_IDLE = 0x58101614;
    private static final int COLOR_BASE_FILL_CLICKED = 0x78206850;
    private static final int COLOR_BASE_RIM_ACTIVE = 0xAAFFFFFF;
    private static final int COLOR_TICK_IDLE = 0x4CFFFFFF;
    private static final int COLOR_DEADZONE_RING = 0x28FFFFFF;
    private static final int COLOR_CAP_SHADOW = 0x40000000;
    private static final int COLOR_CAP_FILL_IDLE = 0xCC1C2623;
    private static final int COLOR_CAP_FILL_ACTIVE = 0xD41D352C;
    private static final int COLOR_CAP_FILL_CLICKED = 0xDC206850;
    private static final int COLOR_CAP_RIM_IDLE = 0xCCFFFFFF;
    private static final int COLOR_CAP_RIM_ACTIVE = 0xEB34D399;
    private static final int COLOR_CAP_BEVEL_IDLE = 0x38FFFFFF;
    private static final int COLOR_CAP_BEVEL_ACTIVE = 0x58A7F3D0;

    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint highlightPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF capHighlightRect = new RectF();

    private STICK_STATE stick_state = STICK_STATE.NO_MOVEMENT;
    private CLICK_STATE click_state = CLICK_STATE.SINGLE;

    private List<AnalogStickListener> listeners = new ArrayList<>();
    private long timeLastClick = 0;

    private static double getMovementRadius(float x, float y) {
        return Math.sqrt(x * x + y * y);
    }

    private static double getAngle(float way_x, float way_y) {
        // prevent divisions by zero for corner cases
        if (way_x == 0) {
            return way_y < 0 ? Math.PI : 0;
        } else if (way_y == 0) {
            if (way_x > 0) {
                return Math.PI * 3 / 2;
            } else if (way_x < 0) {
                return Math.PI * 1 / 2;
            }
        }
        // return correct calculated angle for each quadrant
        if (way_x > 0) {
            if (way_y < 0) {
                // first quadrant
                return 3 * Math.PI / 2 + Math.atan((double) (-way_y / way_x));
            } else {
                // second quadrant
                return Math.PI + Math.atan((double) (way_x / way_y));
            }
        } else {
            if (way_y > 0) {
                // third quadrant
                return Math.PI / 2 + Math.atan((double) (way_y / -way_x));
            } else {
                // fourth quadrant
                return 0 + Math.atan((double) (-way_x / -way_y));
            }
        }
    }

    public AnalogStick(VirtualController controller, Context context, int elementId) {
        super(controller, context, elementId);
        fillPaint.setStyle(Paint.Style.FILL);
        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setStrokeCap(Paint.Cap.ROUND);
        highlightPaint.setStyle(Paint.Style.STROKE);
        highlightPaint.setStrokeCap(Paint.Cap.ROUND);
        // reset stick position
        position_stick_x = getWidth() / 2;
        position_stick_y = getHeight() / 2;
    }

    public void addAnalogStickListener(AnalogStickListener listener) {
        listeners.add(listener);
    }

    @Override
    public void resetInputState() {
        stick_state = STICK_STATE.NO_MOVEMENT;
        click_state = CLICK_STATE.SINGLE;
        super.resetInputState();
    }

    private void notifyOnMovement(float x, float y) {
        _DBG("movement x: " + x + " movement y: " + y);
        // notify listeners
        for (AnalogStickListener listener : listeners) {
            listener.onMovement(x, y);
        }
    }

    private void notifyOnClick() {
        _DBG("click");
        // notify listeners
        for (AnalogStickListener listener : listeners) {
            listener.onClick();
        }
    }

    private void notifyOnDoubleClick() {
        _DBG("double click");
        // notify listeners
        for (AnalogStickListener listener : listeners) {
            listener.onDoubleClick();
        }
    }

    private void notifyOnRevoke() {
        _DBG("revoke");
        // notify listeners
        for (AnalogStickListener listener : listeners) {
            listener.onRevoke();
        }
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        // calculate new radius sizes depending
        radius_complete = getPercent(getCorrectWidth() / 2, 100) - 2 * getDefaultStrokeWidth();
        radius_dead_zone = getPercent(getCorrectWidth() / 2, 30);
        radius_analog_stick = getPercent(getCorrectWidth() / 2, 20);

        super.onSizeChanged(w, h, oldw, oldh);
    }

    @Override
    protected void onElementDraw(Canvas canvas) {
        int w = getWidth();
        int h = getHeight();
        if (w <= 0 || h <= 0 || radius_complete <= 0f) {
            return;
        }

        // set transparent background
        canvas.drawColor(Color.TRANSPARENT);

        float cx = w * 0.5f;
        float cy = h * 0.5f;
        float minDim = Math.min(w, h);
        float outerStroke = clampStroke(dp(1.5f), minDim);
        float capRimStroke = clampStroke(dp(1.75f), minDim);

        boolean active = isPressed() || stick_state != STICK_STATE.NO_MOVEMENT;
        boolean doubleClicked = isPressed() && click_state == CLICK_STATE.DOUBLE;
        boolean legacyConfig = isLegacyConfigMode();

        // 1. Outer base: soft translucent dark disc
        fillPaint.setColor(applyOpacity(doubleClicked ? COLOR_BASE_FILL_CLICKED : COLOR_BASE_FILL_IDLE));
        canvas.drawCircle(cx, cy, radius_complete, fillPaint);

        // 2. Outer base hairline ring
        strokePaint.setStrokeWidth(doubleClicked ? clampStroke(dp(2.0f), minDim) : outerStroke);
        if (legacyConfig) {
            strokePaint.setColor(getDefaultColor());
        } else if (doubleClicked) {
            strokePaint.setColor(applyOpacity(COLOR_PRESSED_RIM));
        } else if (active) {
            strokePaint.setColor(applyOpacity(COLOR_BASE_RIM_ACTIVE));
        } else {
            strokePaint.setColor(applyOpacity(COLOR_IDLE_RIM));
        }
        canvas.drawCircle(cx, cy, radius_complete, strokePaint);

        // 3. Four subtle cardinal tick marks (N / S / E / W)
        float tickOuter = radius_complete - outerStroke * 0.5f - dp(2.0f);
        float tickLen = Math.max(dp(4.0f), radius_complete * 0.065f);
        float tickInner = Math.max(radius_dead_zone + dp(2.0f), tickOuter - tickLen);
        if (tickOuter > tickInner) {
            strokePaint.setStrokeWidth(clampStroke(dp(1.25f), minDim));
            strokePaint.setColor(applyOpacity(doubleClicked ? COLOR_PRESSED_RIM : COLOR_TICK_IDLE));
            // North
            canvas.drawLine(cx, cy - tickOuter, cx, cy - tickInner, strokePaint);
            // South
            canvas.drawLine(cx, cy + tickOuter, cx, cy + tickInner, strokePaint);
            // West
            canvas.drawLine(cx - tickOuter, cy, cx - tickInner, cy, strokePaint);
            // East
            canvas.drawLine(cx + tickOuter, cy, cx + tickInner, cy, strokePaint);
        }

        // 4. Ultra-subtle deadzone indicator ring
        if (radius_dead_zone > 1f) {
            strokePaint.setStrokeWidth(clampStroke(dp(1.0f), minDim));
            strokePaint.setColor(applyOpacity(COLOR_DEADZONE_RING));
            canvas.drawCircle(cx, cy, radius_dead_zone, strokePaint);
        }

        // 5. Sculpted thumbstick cap (visually scaled so it sits neatly inside deadzone at rest
        //    and kisses the outer base ring cleanly at 100% deflection without changing touch math)
        float visualCapRadius = Math.min(
                radius_complete * 0.34f,
                Math.max(radius_analog_stick, radius_dead_zone * 0.86f));
        float capX = cx;
        float capY = cy;
        if (stick_state != STICK_STATE.NO_MOVEMENT) {
            float maxTouchTravel = radius_complete - radius_analog_stick;
            float maxVisualTravel = Math.max(0f, radius_complete - visualCapRadius - capRimStroke * 0.5f);
            float travelScale = maxTouchTravel > 0.001f ? (maxVisualTravel / maxTouchTravel) : 1f;
            capX = cx + (position_stick_x - cx) * travelScale;
            capY = cy + (position_stick_y - cy) * travelScale;
        }

        // Subtle elevation shadow beneath cap
        fillPaint.setColor(applyOpacity(COLOR_CAP_SHADOW));
        canvas.drawCircle(capX, capY + dp(1.5f), visualCapRadius + dp(0.75f), fillPaint);

        // Frosted dark circular cap fill
        int capFillColor = doubleClicked
                ? COLOR_CAP_FILL_CLICKED
                : (active ? COLOR_CAP_FILL_ACTIVE : COLOR_CAP_FILL_IDLE);
        fillPaint.setColor(applyOpacity(capFillColor));
        canvas.drawCircle(capX, capY, visualCapRadius, fillPaint);

        // Subtle top specular sheen arc on cap
        float sheenRadius = visualCapRadius - capRimStroke * 1.15f;
        if (sheenRadius > 2f) {
            capHighlightRect.set(
                    capX - sheenRadius, capY - sheenRadius,
                    capX + sheenRadius, capY + sheenRadius);
            highlightPaint.setStrokeWidth(clampStroke(dp(1.0f), minDim));
            highlightPaint.setColor(applyOpacity(active ? COLOR_PRESSED_HIGHLIGHT : COLOR_IDLE_HIGHLIGHT));
            canvas.drawArc(capHighlightRect, 210f, 120f, false, highlightPaint);
        }

        // Subtle inner concave bevel ring
        float bevelRadius = visualCapRadius * 0.66f;
        if (bevelRadius > 2f) {
            strokePaint.setStrokeWidth(clampStroke(dp(1.1f), minDim));
            strokePaint.setColor(applyOpacity(active ? COLOR_CAP_BEVEL_ACTIVE : COLOR_CAP_BEVEL_IDLE));
            canvas.drawCircle(capX, capY, bevelRadius, strokePaint);
        }

        // Crisp 1.75dp thumbstick cap rim (emerald when pressed / L3-R3 clicked)
        strokePaint.setStrokeWidth(capRimStroke);
        if (legacyConfig) {
            strokePaint.setColor(getDefaultColor());
        } else {
            strokePaint.setColor(applyOpacity(active ? COLOR_CAP_RIM_ACTIVE : COLOR_CAP_RIM_IDLE));
        }
        canvas.drawCircle(capX, capY, visualCapRadius, strokePaint);
    }

    private void updatePosition(long eventTime) {
        // get 100% way
        float complete = radius_complete - radius_analog_stick;

        // calculate relative way
        float correlated_y = (float) (Math.sin(Math.PI / 2 - movement_angle) * (movement_radius));
        float correlated_x = (float) (Math.cos(Math.PI / 2 - movement_angle) * (movement_radius));

        // update positions
        position_stick_x = getWidth() / 2 - correlated_x;
        position_stick_y = getHeight() / 2 - correlated_y;

        // Stay active even if we're back in the deadzone because we know the user is actively
        // giving analog stick input and we don't want to snap back into the deadzone.
        // We also release the deadzone if the user keeps the stick pressed for a bit to allow
        // them to make precise movements.
        stick_state = (stick_state == STICK_STATE.MOVED_ACTIVE ||
                eventTime - timeLastClick > timeoutDeadzone ||
                movement_radius > radius_dead_zone) ?
                STICK_STATE.MOVED_ACTIVE : STICK_STATE.MOVED_IN_DEAD_ZONE;

        //  trigger move event if state active
        if (stick_state == STICK_STATE.MOVED_ACTIVE) {
            notifyOnMovement(-correlated_x / complete, correlated_y / complete);
        }
    }

    @Override
    public boolean onElementTouchEvent(MotionEvent event) {
        // save last click state
        CLICK_STATE lastClickState = click_state;

        // get absolute way for each axis
        relative_x = -(getWidth() / 2 - event.getX());
        relative_y = -(getHeight() / 2 - event.getY());

        // get radius and angel of movement from center
        movement_radius = getMovementRadius(relative_x, relative_y);
        movement_angle = getAngle(relative_x, relative_y);

        // pass touch event to parent if out of outer circle
        if (movement_radius > radius_complete && !isPressed())
            return false;

        // chop radius if out of outer circle or near the edge
        if (movement_radius > (radius_complete - radius_analog_stick)) {
            movement_radius = radius_complete - radius_analog_stick;
        }

        // handle event depending on action
        switch (event.getActionMasked()) {
            // down event (touch event)
            case MotionEvent.ACTION_DOWN: {
                // set to dead zoned, will be corrected in update position if necessary
                stick_state = STICK_STATE.MOVED_IN_DEAD_ZONE;
                // check for double click
                if (lastClickState == CLICK_STATE.SINGLE &&
                        event.getEventTime() - timeLastClick <= timeoutDoubleClick) {
                    click_state = CLICK_STATE.DOUBLE;
                    notifyOnDoubleClick();
                } else {
                    click_state = CLICK_STATE.SINGLE;
                    notifyOnClick();
                }
                // reset last click timestamp
                timeLastClick = event.getEventTime();
                // set item pressed and update
                setPressed(true);
                break;
            }
            // up event (revoke touch)
            case MotionEvent.ACTION_CANCEL:
            case MotionEvent.ACTION_UP: {
                setPressed(false);
                break;
            }
        }

        if (isPressed()) {
            // when is pressed calculate new positions (will trigger movement if necessary)
            updatePosition(event.getEventTime());
        } else {
            stick_state = STICK_STATE.NO_MOVEMENT;
            notifyOnRevoke();

            // not longer pressed reset analog stick
            notifyOnMovement(0, 0);
        }
        // refresh view
        invalidate();
        // accept the touch event
        return true;
    }
}
