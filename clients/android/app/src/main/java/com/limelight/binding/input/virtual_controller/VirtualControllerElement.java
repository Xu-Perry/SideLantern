/**
 * Created by Karim Mreisi.
 */

package com.limelight.binding.input.virtual_controller;

import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.util.DisplayMetrics;
import android.view.MotionEvent;
import android.view.View;
import android.widget.FrameLayout;

import org.json.JSONException;
import org.json.JSONObject;

public abstract class VirtualControllerElement extends View {
    protected static boolean _PRINT_DEBUG_INFORMATION = false;

    public static final int EID_DPAD = 1;
    public static final int EID_LT = 2;
    public static final int EID_RT = 3;
    public static final int EID_LB = 4;
    public static final int EID_RB = 5;
    public static final int EID_A = 6;
    public static final int EID_B = 7;
    public static final int EID_X = 8;
    public static final int EID_Y = 9;
    public static final int EID_BACK = 10;
    public static final int EID_START = 11;
    public static final int EID_LS = 12;
    public static final int EID_RS = 13;
    public static final int EID_LSB = 14;
    public static final int EID_RSB = 15;
    public static final int EID_GDB = 16;
    /** Base element ID for custom macro buttons (isolated from native button clusters). */
    public static final int EID_MACRO_BASE = 1000;

    // Shared translucent dark-glass palette (Apple / PlayStation / SideLantern aesthetic)
    protected static final int COLOR_IDLE_FILL = 0x94101614;
    protected static final int COLOR_IDLE_RIM = 0x88FFFFFF;
    protected static final int COLOR_IDLE_HIGHLIGHT = 0x2AFFFFFF;
    protected static final int COLOR_PRESSED_FILL = 0xB8206850;
    protected static final int COLOR_PRESSED_RIM = 0xCC34D399;
    protected static final int COLOR_PRESSED_HIGHLIGHT = 0x44A7F3D0;
    protected static final int COLOR_LABEL_IDLE = 0xEBFFFFFF;
    protected static final int COLOR_LABEL_PRESSED = 0xFFFFFFFF;
    protected static final int COLOR_EMERALD_ACCENT_RGB = 0x34D399;

    private static Typeface labelTypeface;

    protected static Typeface getLabelTypeface() {
        if (labelTypeface == null) {
            labelTypeface = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD);
        }
        return labelTypeface;
    }

    protected VirtualController virtualController;
    protected int elementId;
    private final String elementKey;
    protected final float density;

    private float layoutScale = 1.0f;
    private Float customOpacity = null;
    private float opacityFactor = 1.0f;
    private boolean layoutVisible = true;
    private boolean editorMode = false;

    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

    private int normalColor = 0xF0888888;
    protected int pressedColor = 0xF00000FF;
    private int configMoveColor = 0xF0FF0000;
    private int configResizeColor = 0xF0FF00FF;
    private int configSelectedColor = 0xF000FF00;

    protected int startSize_x;
    protected int startSize_y;

    float position_pressed_x = 0;
    float position_pressed_y = 0;

    private enum Mode {
        Normal,
        Resize,
        Move
    }

    private Mode currentMode = Mode.Normal;

    protected VirtualControllerElement(VirtualController controller, Context context, int elementId) {
        this(controller, context, elementId, VirtualGamepadLayoutStore.keyForElementId(elementId));
    }

    protected VirtualControllerElement(
            VirtualController controller,
            Context context,
            int elementId,
            String elementKey) {
        super(context);

        this.virtualController = controller;
        this.elementId = elementId;
        this.elementKey = elementKey != null
                ? elementKey
                : VirtualGamepadLayoutStore.keyForElementId(elementId);
        DisplayMetrics metrics = (context != null && context.getResources() != null)
                ? context.getResources().getDisplayMetrics()
                : null;
        this.density = (metrics != null && metrics.density > 0f) ? metrics.density : 1.0f;
    }

    public int getElementId() {
        return elementId;
    }

    protected void setElementId(int elementId) {
        this.elementId = elementId;
    }

    public String getElementKey() {
        return elementKey;
    }

    public float getLayoutScale() {
        return layoutScale;
    }

    public void setLayoutScale(float scale) {
        this.layoutScale = VirtualGamepadElementLayout.clampScale(scale);
    }

    public Float getCustomOpacity() {
        return customOpacity;
    }

    public void setCustomOpacity(Float opacity) {
        this.customOpacity = opacity == null ? null : VirtualGamepadElementLayout.clampOpacity(opacity);
    }

    public boolean isLayoutVisible() {
        return layoutVisible;
    }

    public void setLayoutVisible(boolean visible) {
        this.layoutVisible = visible;
    }

    public void setEffectiveOpacity(float opacity) {
        int percent = VirtualGamepadLayoutStore.opacityToPercent(opacity);
        setOpacity(percent);
    }

    public void setEditorMode(boolean editorMode) {
        if (this.editorMode != editorMode) {
            this.editorMode = editorMode;
            invalidate();
        }
    }

    /**
     * Resets local pressed/visual state when the controller is hidden, detached, or entering
     * layout edit mode so no visual or gesture state remains stuck.
     */
    public void resetInputState() {
        setPressed(false);
        actionCancel();
        invalidate();
    }

    protected void moveElement(int pressed_x, int pressed_y, int x, int y) {
        int newPos_x = (int) getX() + x - pressed_x;
        int newPos_y = (int) getY() + y - pressed_y;

        FrameLayout.LayoutParams layoutParams = (FrameLayout.LayoutParams) getLayoutParams();

        layoutParams.leftMargin = newPos_x > 0 ? newPos_x : 0;
        layoutParams.topMargin = newPos_y > 0 ? newPos_y : 0;
        layoutParams.rightMargin = 0;
        layoutParams.bottomMargin = 0;

        requestLayout();
    }

    protected void resizeElement(int pressed_x, int pressed_y, int width, int height) {
        FrameLayout.LayoutParams layoutParams = (FrameLayout.LayoutParams) getLayoutParams();

        int newHeight = height + (startSize_y - pressed_y);
        int newWidth = width + (startSize_x - pressed_x);

        layoutParams.height = newHeight > 20 ? newHeight : 20;
        layoutParams.width = newWidth > 20 ? newWidth : 20;

        requestLayout();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        onElementDraw(canvas);

        if (currentMode != Mode.Normal) {
            paint.setColor(configSelectedColor);
            paint.setStrokeWidth(getDefaultStrokeWidth());
            paint.setStyle(Paint.Style.STROKE);

            canvas.drawRect(paint.getStrokeWidth(), paint.getStrokeWidth(),
                    getWidth()-paint.getStrokeWidth(), getHeight()-paint.getStrokeWidth(),
                    paint);
        }

        super.onDraw(canvas);
    }

    /*
    protected void actionShowNormalColorChooser() {
        AmbilWarnaDialog colorDialog = new AmbilWarnaDialog(getContext(), normalColor, true, new AmbilWarnaDialog.OnAmbilWarnaListener() {
            @Override
            public void onCancel(AmbilWarnaDialog dialog)
            {}

            @Override
            public void onOk(AmbilWarnaDialog dialog, int color) {
                normalColor = color;
                invalidate();
            }
        });
        colorDialog.show();
    }

    protected void actionShowPressedColorChooser() {
        AmbilWarnaDialog colorDialog = new AmbilWarnaDialog(getContext(), normalColor, true, new AmbilWarnaDialog.OnAmbilWarnaListener() {
            @Override
            public void onCancel(AmbilWarnaDialog dialog) {
            }

            @Override
            public void onOk(AmbilWarnaDialog dialog, int color) {
                pressedColor = color;
                invalidate();
            }
        });
        colorDialog.show();
    }
    */

    protected void actionEnableMove() {
        currentMode = Mode.Move;
    }

    protected void actionEnableResize() {
        currentMode = Mode.Resize;
    }

    protected void actionCancel() {
        currentMode = Mode.Normal;
        invalidate();
    }

    protected int getDefaultColor() {
        if (virtualController.getControllerMode() == VirtualController.ControllerMode.MoveButtons)
            return configMoveColor;
        else if (virtualController.getControllerMode() == VirtualController.ControllerMode.ResizeButtons)
            return configResizeColor;
        else
            return normalColor;
    }

    protected int getDefaultStrokeWidth() {
        DisplayMetrics screen = getResources().getDisplayMetrics();
        int minDim = Math.min(screen.widthPixels, screen.heightPixels);
        return Math.max(2, (int) (minDim * 0.004f));
    }

    protected void showConfigurationDialog() {
        AlertDialog.Builder alertBuilder = new AlertDialog.Builder(getContext());

        alertBuilder.setTitle("Configuration");

        CharSequence functions[] = new CharSequence[]{
                "Move",
                "Resize",
            /*election
            "Set n
            Disable color sormal color",
            "Set pressed color",
            */
                "Cancel"
        };

        alertBuilder.setItems(functions, new DialogInterface.OnClickListener() {

            @Override
            public void onClick(DialogInterface dialog, int which) {
                switch (which) {
                    case 0: { // move
                        actionEnableMove();
                        break;
                    }
                    case 1: { // resize
                        actionEnableResize();
                        break;
                    }
                /*
                case 2: { // set default color
                    actionShowNormalColorChooser();
                    break;
                }
                case 3: { // set pressed color
                    actionShowPressedColorChooser();
                    break;
                }
                */
                    default: { // cancel
                        actionCancel();
                        break;
                    }
                }
            }
        });
        AlertDialog alert = alertBuilder.create();
        // show menu
        alert.show();
    }

    @Override
    protected void onDetachedFromWindow() {
        if (virtualController != null) {
            virtualController.onElementTouchEnded(this);
        }
        super.onDetachedFromWindow();
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        int action = event.getActionMasked();
        if (!layoutVisible || getVisibility() != View.VISIBLE || editorMode || virtualController.isEditingLayout()) {
            if (action == MotionEvent.ACTION_CANCEL) {
                virtualController.onElementTouchEnded(this);
                resetInputState();
            }
            return false;
        }
        int actionIndex = event.getActionIndex();
        int pointerId = event.getPointerId(actionIndex);

        // Ignore secondary touches on controls
        //
        // NB: We can get an additional pointer down if the user touches a non-StreamView area
        // while also touching an OSC control, even if that pointer down doesn't correspond to
        // an area of the OSC control.
        if (actionIndex != 0) {
            if (action == MotionEvent.ACTION_POINTER_DOWN) {
                virtualController.onElementPointerDown(this, pointerId);
            } else if (action == MotionEvent.ACTION_POINTER_UP) {
                virtualController.onElementPointerUp(this, pointerId);
            } else if (action == MotionEvent.ACTION_CANCEL) {
                virtualController.onElementTouchEnded(this);
            }
            return true;
        }

        if (virtualController.getControllerMode() == VirtualController.ControllerMode.Active) {
            boolean handled = onElementTouchEvent(event);
            updateActiveTouchState(action, pointerId, handled);
            return handled;
        }

        switch (action) {
            case MotionEvent.ACTION_DOWN: {
                position_pressed_x = event.getX();
                position_pressed_y = event.getY();
                startSize_x = getWidth();
                startSize_y = getHeight();

                if (virtualController.getControllerMode() == VirtualController.ControllerMode.MoveButtons)
                    actionEnableMove();
                else if (virtualController.getControllerMode() == VirtualController.ControllerMode.ResizeButtons)
                    actionEnableResize();

                updateActiveTouchState(action, pointerId, true);
                return true;
            }
            case MotionEvent.ACTION_MOVE: {
                switch (currentMode) {
                    case Move: {
                        moveElement(
                                (int) position_pressed_x,
                                (int) position_pressed_y,
                                (int) event.getX(),
                                (int) event.getY());
                        break;
                    }
                    case Resize: {
                        resizeElement(
                                (int) position_pressed_x,
                                (int) position_pressed_y,
                                (int) event.getX(),
                                (int) event.getY());
                        break;
                    }
                    case Normal: {
                        break;
                    }
                }
                return true;
            }
            case MotionEvent.ACTION_POINTER_UP: {
                updateActiveTouchState(action, pointerId, true);
                return true;
            }
            case MotionEvent.ACTION_CANCEL:
            case MotionEvent.ACTION_UP: {
                actionCancel();
                updateActiveTouchState(action, pointerId, true);
                return true;
            }
            default: {
            }
        }
        return true;
    }

    private void updateActiveTouchState(int action, int pointerId, boolean handled) {
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                if (handled) {
                    virtualController.onElementPointerDown(this, pointerId);
                }
                break;
            case MotionEvent.ACTION_POINTER_UP:
                virtualController.onElementPointerUp(this, pointerId);
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                virtualController.onElementPointerUp(this, pointerId);
                virtualController.onElementTouchEnded(this);
                break;
            default:
                break;
        }
    }

    abstract protected void onElementDraw(Canvas canvas);

    abstract public boolean onElementTouchEvent(MotionEvent event);

    protected static final void _DBG(String text) {
        if (_PRINT_DEBUG_INFORMATION) {
            System.out.println(text);
        }
    }

    public void setColors(int normalColor, int pressedColor) {
        this.normalColor = normalColor;
        this.pressedColor = pressedColor;

        invalidate();
    }


    public void setOpacity(int opacity) {
        int clamped = Math.max(0, Math.min(100, opacity));
        this.opacityFactor = clamped / 100.0f;
        int hexOpacity = clamped * 255 / 100;
        this.normalColor = (hexOpacity << 24) | (normalColor & 0x00FFFFFF);
        this.pressedColor = (hexOpacity << 24) | (pressedColor & 0x00FFFFFF);

        invalidate();
    }

    /**
     * Scales an ARGB color's alpha channel proportionally by {@code opacityFactor} (0..1)
     * without allocating any objects.
     */
    public static int scaleColorAlpha(int argb, float opacityFactor) {
        float clampedFactor = Math.max(0f, Math.min(1f, opacityFactor));
        int baseAlpha = (argb >>> 24) & 0xFF;
        int scaledAlpha = Math.round(baseAlpha * clampedFactor);
        if (scaledAlpha < 0) {
            scaledAlpha = 0;
        } else if (scaledAlpha > 255) {
            scaledAlpha = 255;
        }
        return (scaledAlpha << 24) | (argb & 0x00FFFFFF);
    }

    protected final float getOpacityFactor() {
        return opacityFactor;
    }

    protected final int applyOpacity(int argb) {
        return scaleColorAlpha(argb, opacityFactor);
    }

    protected final int scaleAlpha(int baseAlpha) {
        int scaled = Math.round(baseAlpha * opacityFactor);
        if (scaled < 0) {
            return 0;
        }
        return Math.min(255, scaled);
    }

    protected final float dp(float value) {
        return value * density;
    }

    protected final float clampStroke(float targetPx, float minDimPx) {
        float maxAllowed = Math.max(1f, minDimPx * 0.08f);
        return Math.max(1f, Math.min(targetPx, maxAllowed));
    }

    protected final boolean isLegacyConfigMode() {
        if (virtualController == null) {
            return false;
        }
        VirtualController.ControllerMode mode = virtualController.getControllerMode();
        return mode == VirtualController.ControllerMode.MoveButtons
                || mode == VirtualController.ControllerMode.ResizeButtons;
    }

    protected final float getPercent(float value, float percent) {
        return value / 100 * percent;
    }

    protected final int getCorrectWidth() {
        return getWidth() > getHeight() ? getHeight() : getWidth();
    }


    public JSONObject getConfiguration() throws JSONException {
        JSONObject configuration = new JSONObject();

        FrameLayout.LayoutParams layoutParams = (FrameLayout.LayoutParams) getLayoutParams();

        configuration.put("LEFT", layoutParams.leftMargin);
        configuration.put("TOP", layoutParams.topMargin);
        configuration.put("WIDTH", layoutParams.width);
        configuration.put("HEIGHT", layoutParams.height);

        return configuration;
    }

    public void loadConfiguration(JSONObject configuration) throws JSONException {
        FrameLayout.LayoutParams layoutParams = (FrameLayout.LayoutParams) getLayoutParams();

        layoutParams.leftMargin = configuration.getInt("LEFT");
        layoutParams.topMargin = configuration.getInt("TOP");
        layoutParams.width = configuration.getInt("WIDTH");
        layoutParams.height = configuration.getInt("HEIGHT");

        requestLayout();
    }
}
