package com.limelight.binding.input.touch;

import com.limelight.binding.input.KeyboardShortcut;
import com.limelight.nvstream.input.KeyboardPacket;
import com.limelight.nvstream.input.MouseButtonPacket;

/**
 * Pure-Java native-feel multi-finger trackpad gesture engine.
 *
 * Supports:
 * - Velocity-adaptive pointer acceleration with sub-pixel fractional accumulation
 * - Single-finger tap (left click), ~380ms long-press drag with haptic feedback,
 *   and double-tap-and-hold drag (~280ms window) with haptic feedback
 * - Two-finger tap (right click), high-res vertical + horizontal scrolling with
 *   natural/traditional direction and momentum inertia, and step-quantized pinch-to-zoom
 *   (Cmd + =/- on macOS, Ctrl + high-res vertical scroll on Windows)
 * - Three-finger tap (middle click), configurable 3-finger drag vs 3-finger system gestures,
 *   and 4-finger host-OS-aware system swipe gestures
 * - Strict held-button and held-modifier tracking with guaranteed release on cancel/pause/disconnect
 */
public final class TrackpadGestureEngine {

    public enum Action {
        DOWN,
        POINTER_DOWN,
        MOVE,
        POINTER_UP,
        UP,
        CANCEL
    }

    public enum HapticType {
        DRAG_START,
        GESTURE_TRIGGER
    }

    public static final class Pointer {
        public int id;
        public float x;
        public float y;

        public Pointer() {
        }

        public Pointer(int id, float x, float y) {
            this.id = id;
            this.x = x;
            this.y = y;
        }

        public void set(int id, float x, float y) {
            this.id = id;
            this.x = x;
            this.y = y;
        }
    }

    public static final class Config {
        public float density = 3.0f;
        public int viewWidth = 1920;
        public int viewHeight = 1080;
        public boolean absoluteMouseMode = false;
        public boolean macOsHost = false;
        public boolean naturalScroll = false;
        public boolean threeFingerDrag = false;
        public boolean suppressMultiTouch = false;
        public float pointerSpeed = TrackpadPreferences.POINTER_SPEED_DEFAULT;

        public Config copy() {
            Config c = new Config();
            c.density = density;
            c.viewWidth = viewWidth;
            c.viewHeight = viewHeight;
            c.absoluteMouseMode = absoluteMouseMode;
            c.macOsHost = macOsHost;
            c.naturalScroll = naturalScroll;
            c.threeFingerDrag = threeFingerDrag;
            c.suppressMultiTouch = suppressMultiTouch;
            c.pointerSpeed = TrackpadPreferences.clampPointerSpeed(pointerSpeed);
            return c;
        }
    }

    public interface Sink {
        void sendMouseMove(short deltaX, short deltaY);
        void sendMouseMoveAsPosition(short deltaX, short deltaY, short refWidth, short refHeight);
        void sendMouseButtonDown(byte button);
        void sendMouseButtonUp(byte button);
        void sendMouseHighResScroll(short amount);
        void sendMouseHighResHScroll(short amount);
        void sendKeyboardInput(short keyCode, byte keyDirection, byte modifiers, byte flags);
        void performHapticFeedback(HapticType type);
    }

    public interface Scheduler {
        void schedule(Runnable task, long delayMs);
        void cancel(Runnable task);
    }

    // Gesture thresholds & timing constants (package-visible for unit tests)
    static final float TAP_SLOP_DP = 10.0f;
    static final float MULTI_FINGER_TAP_SLOP_DP = 12.0f;
    static final float DOUBLE_TAP_SLOP_DP = 28.0f;
    static final float DOUBLE_TAP_DRAG_MOVE_DP = 3.0f;
    static final long TAP_TIMEOUT_MS = 250L;
    static final long MULTI_FINGER_TAP_TIMEOUT_MS = 300L;
    static final long LONG_PRESS_DRAG_MS = 380L;
    static final long DOUBLE_TAP_WINDOW_MS = 280L;
    static final long DOUBLE_TAP_HOLD_MS = 120L;
    static final long TAP_CLICK_RELEASE_MS = 50L;

    static final float SCROLL_COMMIT_DP = 8.0f;
    static final float PINCH_COMMIT_SPAN_DP = 18.0f;
    static final float PINCH_STEP_DP = 18.0f;
    static final long PINCH_MODIFIER_IDLE_RELEASE_MS = 350L;

    static final float THREE_FINGER_DRAG_COMMIT_DP = 6.0f;
    static final float SYSTEM_SWIPE_THRESHOLD_DP = 45.0f;
    static final long SHORTCUT_HOLD_MS = 40L;

    static final long INERTIA_FRAME_MS = 16L;
    static final double INERTIA_FRICTION = 0.92;
    static final double INERTIA_MIN_START_VELOCITY = 6.0;
    static final double INERTIA_STOP_VELOCITY = 1.5;
    static final int INERTIA_MAX_TICKS = 120;
    static final long INERTIA_STALE_MOVE_MS = 80L;

    static final double BASE_POINTER_UNITS_PER_DP = 1.6;
    static final double SCROLL_UNITS_PER_DP = 10.0;
    static final short WIN_PINCH_SCROLL_STEP = 120;

    // Win32 virtual key codes used by pinch and system gestures
    public static final int VK_TAB = 0x09;
    public static final int VK_LEFT = 0x25;
    public static final int VK_UP = 0x26;
    public static final int VK_RIGHT = 0x27;
    public static final int VK_DOWN = 0x28;
    public static final int VK_D = 0x44;
    public static final int VK_OEM_PLUS = 0xBB;
    public static final int VK_OEM_MINUS = 0xBD;

    private static final int MAX_TRACKED_POINTERS = 10;

    private enum State {
        IDLE,
        ONE_FINGER_DOWN,
        DOUBLE_TAP_CANDIDATE,
        ONE_FINGER_MOVE,
        ONE_FINGER_DRAG,
        TWO_FINGER_UNDECIDED,
        TWO_FINGER_SCROLL,
        TWO_FINGER_PINCH,
        THREE_FINGER_UNDECIDED,
        THREE_FINGER_DRAG,
        FOUR_FINGER_UNDECIDED,
        MULTI_FINGER_TAP_FINISHING,
        CONSUMED_UNTIL_ALL_UP
    }

    private static final class TrackedPointer {
        int id = -1;
        float downX;
        float downY;
        float lastX;
        float lastY;
    }

    private final Sink sink;
    private final Scheduler scheduler;
    private Config config;

    private State state = State.IDLE;
    private final TrackedPointer[] tracked = new TrackedPointer[MAX_TRACKED_POINTERS];
    private int trackedCount = 0;

    private int primaryPointerId = -1;
    private long gestureStartTime = 0L;
    private long lastMoveTime = 0L;
    private int peakPointerCount = 0;
    private boolean multiFingerTapEligible = false;
    private int pendingMultiFingerTapCount = 0;

    // Single-tap memory for double-tap-and-hold drag
    private long lastSingleTapUpTime = 0L;
    private float lastSingleTapUpX = 0f;
    private float lastSingleTapUpY = 0f;

    // Pointer fractional accumulator
    private double pointerFracX = 0.0;
    private double pointerFracY = 0.0;

    // Two-finger & multi-finger anchor state
    private float startCentroidX = 0f;
    private float startCentroidY = 0f;
    private float lastCentroidX = 0f;
    private float lastCentroidY = 0f;
    private float twoFingerStartSpan = 0f;
    private float twoFingerLastSpan = 0f;
    private float pinchAccumDp = 0f;

    // Scroll fractional accumulator & inertia state
    private double scrollFracX = 0.0;
    private double scrollFracY = 0.0;
    private double scrollVelX = 0.0;
    private double scrollVelY = 0.0;
    private long lastScrollMoveTime = 0L;
    private boolean inertiaActive = false;
    private int inertiaTicks = 0;

    // Strictly tracked held inputs for guaranteed leak-free cleanup
    private byte heldMouseButton = 0;
    private byte pendingTapReleaseButton = 0;
    private int heldPinchModifierVk = 0;
    private byte heldPinchModifierMask = 0;
    private int activeShortcutPrimaryVk = 0;
    private int activeShortcutModifiers = 0;

    private final Runnable longPressDragRunnable = new Runnable() {
        @Override
        public void run() {
            if (state == State.ONE_FINGER_DOWN && trackedCount == 1) {
                engageOneFingerDrag();
            }
        }
    };

    private final Runnable doubleTapHoldRunnable = new Runnable() {
        @Override
        public void run() {
            if (state == State.DOUBLE_TAP_CANDIDATE && trackedCount == 1) {
                engageOneFingerDrag();
            }
        }
    };

    private final Runnable tapReleaseRunnable = new Runnable() {
        @Override
        public void run() {
            flushPendingTapRelease();
        }
    };

    private final Runnable pinchModifierReleaseRunnable = new Runnable() {
        @Override
        public void run() {
            releasePinchModifier();
        }
    };

    private final Runnable shortcutReleaseRunnable = new Runnable() {
        @Override
        public void run() {
            flushActiveShortcutRelease();
        }
    };

    private final Runnable inertiaRunnable = new Runnable() {
        @Override
        public void run() {
            onInertiaTick();
        }
    };

    public TrackpadGestureEngine(Sink sink, Scheduler scheduler, Config initialConfig) {
        if (sink == null) {
            throw new IllegalArgumentException("sink must not be null");
        }
        if (scheduler == null) {
            throw new IllegalArgumentException("scheduler must not be null");
        }
        this.sink = sink;
        this.scheduler = scheduler;
        this.config = initialConfig != null ? initialConfig.copy() : new Config();
        for (int i = 0; i < MAX_TRACKED_POINTERS; i++) {
            tracked[i] = new TrackedPointer();
        }
    }

    public void updateConfig(Config newConfig) {
        if (newConfig == null) {
            return;
        }
        boolean wasSuppressed = this.config.suppressMultiTouch;
        this.config = newConfig.copy();
        if (!wasSuppressed && this.config.suppressMultiTouch) {
            cancelMultiFingerStateOnSuppression();
        }
    }

    public void setSuppressMultiTouch(boolean suppressMultiTouch) {
        boolean wasSuppressed = this.config.suppressMultiTouch;
        this.config.suppressMultiTouch = suppressMultiTouch;
        if (!wasSuppressed && suppressMultiTouch) {
            cancelMultiFingerStateOnSuppression();
        }
    }

    public void setViewSize(int viewWidth, int viewHeight) {
        if (viewWidth > 0 && viewHeight > 0) {
            this.config.viewWidth = viewWidth;
            this.config.viewHeight = viewHeight;
        }
    }

    private static boolean isMultiFingerState(State s) {
        return s == State.TWO_FINGER_UNDECIDED
                || s == State.TWO_FINGER_SCROLL
                || s == State.TWO_FINGER_PINCH
                || s == State.THREE_FINGER_UNDECIDED
                || s == State.THREE_FINGER_DRAG
                || s == State.FOUR_FINGER_UNDECIDED
                || s == State.MULTI_FINGER_TAP_FINISHING;
    }

    private void cancelMultiFingerStateOnSuppression() {
        stopInertia();
        if (isMultiFingerState(state)) {
            releasePinchModifier();
            if (state == State.THREE_FINGER_DRAG) {
                releaseDragButtonIfHeld();
            }
            multiFingerTapEligible = false;
            pendingMultiFingerTapCount = 0;
            resetTransientAccumulators();
            state = State.CONSUMED_UNTIL_ALL_UP;
        }
    }

    public Config getConfigSnapshot() {
        return config.copy();
    }

    public boolean isInertiaActive() {
        return inertiaActive;
    }

    public boolean hasHeldInput() {
        return heldMouseButton != 0
                || pendingTapReleaseButton != 0
                || heldPinchModifierVk != 0
                || activeShortcutPrimaryVk != 0
                || activeShortcutModifiers != 0;
    }

    /**
     * Smooth, monotonic velocity-adaptive pointer acceleration multiplier.
     * Slow precision movements stay gentle (< 1.0x); fast swipes across 4K displays ramp up smoothly.
     */
    public static double computeAccelerationMultiplier(double speedDpPerSec) {
        if (Double.isNaN(speedDpPerSec) || speedDpPerSec <= 0.0) {
            return 0.65;
        }
        if (speedDpPerSec < 80.0) {
            return 0.65 + (speedDpPerSec / 80.0) * 0.20;
        }
        if (speedDpPerSec < 350.0) {
            double t = (speedDpPerSec - 80.0) / 270.0;
            return 0.85 + t * 0.80;
        }
        if (speedDpPerSec < 1200.0) {
            double t = (speedDpPerSec - 350.0) / 850.0;
            return 1.65 + t * 1.85;
        }
        return 3.50;
    }

    public void onTouchEvent(Action action, int actionPointerId, Pointer[] pointers, int pointerCount, long eventTime) {
        if (action == null) {
            return;
        }
        if (action == Action.CANCEL) {
            cancel();
            return;
        }
        if (pointers == null || pointerCount <= 0) {
            if (action == Action.UP) {
                finishAllFingersUp(eventTime);
            }
            return;
        }

        switch (action) {
            case DOWN:
                handleDown(pointers, pointerCount, eventTime);
                break;
            case POINTER_DOWN:
                handlePointerDown(actionPointerId, pointers, pointerCount, eventTime);
                break;
            case MOVE:
                handleMove(pointers, pointerCount, eventTime);
                break;
            case POINTER_UP:
                handlePointerUp(actionPointerId, pointers, pointerCount, eventTime);
                break;
            case UP:
                handleUp(actionPointerId, pointers, pointerCount, eventTime);
                break;
            default:
                break;
        }
    }

    /**
     * Cancels all active gestures, timers, and inertia, and guarantees every pressed mouse button,
     * keyboard key, and modifier is released immediately.
     */
    public void cancel() {
        cancelDragTimers();
        stopInertia();
        releaseAllHeldInput();
        resetGestureState();
    }

    // ---- Event handlers ----

    private void handleDown(Pointer[] pointers, int pointerCount, long eventTime) {
        // Any fresh touch immediately stops ongoing scroll inertia.
        stopInertia();
        cancelDragTimers();
        releasePinchModifier();
        releaseDragButtonIfHeld();
        resetTransientAccumulators();

        trackedCount = 0;
        int limit = Math.min(pointerCount, MAX_TRACKED_POINTERS);
        for (int i = 0; i < limit; i++) {
            addOrUpdateTrackedPointer(pointers[i].id, pointers[i].x, pointers[i].y, true);
        }
        if (trackedCount == 0) {
            state = State.IDLE;
            return;
        }

        TrackedPointer p0 = tracked[0];
        primaryPointerId = p0.id;
        gestureStartTime = eventTime;
        lastMoveTime = eventTime;
        peakPointerCount = trackedCount;
        multiFingerTapEligible = true;
        pendingMultiFingerTapCount = 0;

        if (trackedCount == 1) {
            boolean isDoubleTapWindow = lastSingleTapUpTime > 0L
                    && (eventTime - lastSingleTapUpTime) >= 0L
                    && (eventTime - lastSingleTapUpTime) <= DOUBLE_TAP_WINDOW_MS
                    && distanceDp(p0.downX, p0.downY, lastSingleTapUpX, lastSingleTapUpY) <= DOUBLE_TAP_SLOP_DP;

            if (isDoubleTapWindow) {
                // Ensure the first tap's button-up is sent before the second tap can engage drag.
                flushPendingTapRelease();
                state = State.DOUBLE_TAP_CANDIDATE;
                scheduler.schedule(doubleTapHoldRunnable, DOUBLE_TAP_HOLD_MS);
            } else {
                state = State.ONE_FINGER_DOWN;
                scheduler.schedule(longPressDragRunnable, LONG_PRESS_DRAG_MS);
            }
        } else if (!config.suppressMultiTouch) {
            enterMultiFingerState(eventTime);
        } else {
            state = State.ONE_FINGER_DOWN;
        }
    }

    private void handlePointerDown(int actionPointerId, Pointer[] pointers, int pointerCount, long eventTime) {
        stopInertia();
        syncPointers(pointers, pointerCount, -1);

        if (config.suppressMultiTouch) {
            // While OSC is actively touched, keep single-finger tracking on primary pointer only.
            return;
        }

        if (trackedCount > peakPointerCount) {
            peakPointerCount = trackedCount;
        }

        // If already dragging with 1 finger or already consumed, don't jump into a new gesture.
        if (state == State.ONE_FINGER_DRAG || state == State.CONSUMED_UNTIL_ALL_UP) {
            return;
        }

        if (state == State.MULTI_FINGER_TAP_FINISHING) {
            state = State.CONSUMED_UNTIL_ALL_UP;
            return;
        }

        if (state == State.TWO_FINGER_SCROLL || state == State.TWO_FINGER_PINCH) {
            // Already committed to 2-finger scroll/pinch; finish cleanly rather than firing 3-finger shortcuts.
            releasePinchModifier();
            state = State.CONSUMED_UNTIL_ALL_UP;
            return;
        }

        if (state == State.THREE_FINGER_DRAG) {
            releaseDragButtonIfHeld();
            state = State.CONSUMED_UNTIL_ALL_UP;
            return;
        }

        cancelDragTimers();

        if (state == State.ONE_FINGER_MOVE) {
            multiFingerTapEligible = false;
        } else if (state == State.DOUBLE_TAP_CANDIDATE) {
            // Second finger landed quickly after a single tap -> treat as normal 2-finger gesture.
            lastSingleTapUpTime = 0L;
        }

        enterMultiFingerState(eventTime);
    }

    private void enterMultiFingerState(long eventTime) {
        lastMoveTime = eventTime;
        pointerFracX = 0.0;
        pointerFracY = 0.0;
        scrollFracX = 0.0;
        scrollFracY = 0.0;
        scrollVelX = 0.0;
        scrollVelY = 0.0;
        pinchAccumDp = 0f;

        if (trackedCount == 2) {
            state = State.TWO_FINGER_UNDECIDED;
            captureCentroidAsStart();
            twoFingerStartSpan = computeTwoFingerSpan();
            twoFingerLastSpan = twoFingerStartSpan;
        } else if (trackedCount == 3) {
            state = State.THREE_FINGER_UNDECIDED;
            captureCentroidAsStart();
        } else if (trackedCount >= 4) {
            multiFingerTapEligible = false;
            state = State.FOUR_FINGER_UNDECIDED;
            captureCentroidAsStart();
        }
    }

    private void handleMove(Pointer[] pointers, int pointerCount, long eventTime) {
        if (state == State.IDLE || state == State.CONSUMED_UNTIL_ALL_UP) {
            syncPointers(pointers, pointerCount, -1);
            return;
        }

        switch (state) {
            case ONE_FINGER_DOWN: {
                TrackedPointer p = findTracked(primaryPointerId);
                Pointer cur = findInputPointer(pointers, pointerCount, primaryPointerId);
                if (p == null || cur == null) {
                    return;
                }
                float dispDp = distanceDp(cur.x, cur.y, p.downX, p.downY);
                if (dispDp > TAP_SLOP_DP) {
                    cancelDragTimers();
                    lastSingleTapUpTime = 0L;
                    state = State.ONE_FINGER_MOVE;
                    emitAcceleratedPointerMove(cur.x - p.lastX, cur.y - p.lastY, eventTime - lastMoveTime);
                }
                p.lastX = cur.x;
                p.lastY = cur.y;
                lastMoveTime = eventTime;
                break;
            }
            case DOUBLE_TAP_CANDIDATE: {
                TrackedPointer p = findTracked(primaryPointerId);
                Pointer cur = findInputPointer(pointers, pointerCount, primaryPointerId);
                if (p == null || cur == null) {
                    return;
                }
                float dispDp = distanceDp(cur.x, cur.y, p.downX, p.downY);
                if (dispDp >= DOUBLE_TAP_DRAG_MOVE_DP) {
                    cancelDragTimers();
                    engageOneFingerDrag();
                    emitAcceleratedPointerMove(cur.x - p.lastX, cur.y - p.lastY, eventTime - lastMoveTime);
                    p.lastX = cur.x;
                    p.lastY = cur.y;
                    lastMoveTime = eventTime;
                }
                break;
            }
            case ONE_FINGER_MOVE:
            case ONE_FINGER_DRAG: {
                TrackedPointer p = findTracked(primaryPointerId);
                Pointer cur = findInputPointer(pointers, pointerCount, primaryPointerId);
                if (p == null || cur == null) {
                    return;
                }
                float dx = cur.x - p.lastX;
                float dy = cur.y - p.lastY;
                if (dx != 0f || dy != 0f) {
                    emitAcceleratedPointerMove(dx, dy, eventTime - lastMoveTime);
                    p.lastX = cur.x;
                    p.lastY = cur.y;
                    lastMoveTime = eventTime;
                }
                break;
            }
            case TWO_FINGER_UNDECIDED: {
                syncPointers(pointers, pointerCount, -1);
                if (trackedCount < 2) {
                    return;
                }
                float cx = computeCentroidX();
                float cy = computeCentroidY();
                float span = computeTwoFingerSpan();
                float centroidDispDp = distanceDp(cx, cy, startCentroidX, startCentroidY);
                float spanDeltaDp = Math.abs(span - twoFingerStartSpan) / safeDensity();

                if (centroidDispDp > MULTI_FINGER_TAP_SLOP_DP || spanDeltaDp > MULTI_FINGER_TAP_SLOP_DP) {
                    multiFingerTapEligible = false;
                }

                // Pinch disambiguation: inter-finger span changes strongly relative to centroid drift.
                if (spanDeltaDp >= PINCH_COMMIT_SPAN_DP && spanDeltaDp > centroidDispDp * 1.15f) {
                    multiFingerTapEligible = false;
                    state = State.TWO_FINGER_PINCH;
                    pinchAccumDp = (span - twoFingerStartSpan) / safeDensity();
                    twoFingerLastSpan = span;
                    lastCentroidX = cx;
                    lastCentroidY = cy;
                    lastMoveTime = eventTime;
                    drainPinchSteps();
                } else if (centroidDispDp >= SCROLL_COMMIT_DP && centroidDispDp >= spanDeltaDp * 1.1f) {
                    multiFingerTapEligible = false;
                    state = State.TWO_FINGER_SCROLL;
                    float dx = cx - lastCentroidX;
                    float dy = cy - lastCentroidY;
                    long dt = eventTime - lastMoveTime;
                    lastCentroidX = cx;
                    lastCentroidY = cy;
                    twoFingerLastSpan = span;
                    lastMoveTime = eventTime;
                    emitTwoFingerScroll(dx, dy, dt, eventTime);
                }
                break;
            }
            case TWO_FINGER_SCROLL: {
                syncPointers(pointers, pointerCount, -1);
                if (trackedCount < 2) {
                    return;
                }
                float cx = computeCentroidX();
                float cy = computeCentroidY();
                float dx = cx - lastCentroidX;
                float dy = cy - lastCentroidY;
                long dt = eventTime - lastMoveTime;
                if (dx != 0f || dy != 0f) {
                    emitTwoFingerScroll(dx, dy, dt, eventTime);
                    lastCentroidX = cx;
                    lastCentroidY = cy;
                    lastMoveTime = eventTime;
                }
                break;
            }
            case TWO_FINGER_PINCH: {
                syncPointers(pointers, pointerCount, -1);
                if (trackedCount < 2) {
                    return;
                }
                float span = computeTwoFingerSpan();
                float dSpanDp = (span - twoFingerLastSpan) / safeDensity();
                twoFingerLastSpan = span;
                lastMoveTime = eventTime;
                if (dSpanDp != 0f) {
                    pinchAccumDp += dSpanDp;
                    drainPinchSteps();
                }
                break;
            }
            case THREE_FINGER_UNDECIDED: {
                syncPointers(pointers, pointerCount, -1);
                if (trackedCount < 3) {
                    return;
                }
                float cx = computeCentroidX();
                float cy = computeCentroidY();
                float dispDp = distanceDp(cx, cy, startCentroidX, startCentroidY);

                if (dispDp > MULTI_FINGER_TAP_SLOP_DP) {
                    multiFingerTapEligible = false;
                }

                if (config.threeFingerDrag) {
                    if (dispDp >= THREE_FINGER_DRAG_COMMIT_DP) {
                        multiFingerTapEligible = false;
                        flushPendingTapRelease();
                        state = State.THREE_FINGER_DRAG;
                        heldMouseButton = MouseButtonPacket.BUTTON_LEFT;
                        sink.sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
                        sink.performHapticFeedback(HapticType.DRAG_START);
                        emitAcceleratedPointerMove(cx - lastCentroidX, cy - lastCentroidY, eventTime - lastMoveTime);
                        lastCentroidX = cx;
                        lastCentroidY = cy;
                        lastMoveTime = eventTime;
                    }
                } else {
                    float dxDp = (cx - startCentroidX) / safeDensity();
                    float dyDp = (cy - startCentroidY) / safeDensity();
                    if (Math.max(Math.abs(dxDp), Math.abs(dyDp)) >= SYSTEM_SWIPE_THRESHOLD_DP) {
                        multiFingerTapEligible = false;
                        triggerSystemSwipeGesture(dxDp, dyDp);
                        state = State.CONSUMED_UNTIL_ALL_UP;
                    }
                }
                break;
            }
            case THREE_FINGER_DRAG: {
                syncPointers(pointers, pointerCount, -1);
                if (trackedCount < 3) {
                    return;
                }
                float cx = computeCentroidX();
                float cy = computeCentroidY();
                float dx = cx - lastCentroidX;
                float dy = cy - lastCentroidY;
                if (dx != 0f || dy != 0f) {
                    emitAcceleratedPointerMove(dx, dy, eventTime - lastMoveTime);
                    lastCentroidX = cx;
                    lastCentroidY = cy;
                    lastMoveTime = eventTime;
                }
                break;
            }
            case FOUR_FINGER_UNDECIDED: {
                syncPointers(pointers, pointerCount, -1);
                if (trackedCount < 4) {
                    return;
                }
                float cx = computeCentroidX();
                float cy = computeCentroidY();
                float dxDp = (cx - startCentroidX) / safeDensity();
                float dyDp = (cy - startCentroidY) / safeDensity();
                if (Math.max(Math.abs(dxDp), Math.abs(dyDp)) >= SYSTEM_SWIPE_THRESHOLD_DP) {
                    triggerSystemSwipeGesture(dxDp, dyDp);
                    state = State.CONSUMED_UNTIL_ALL_UP;
                }
                break;
            }
            case MULTI_FINGER_TAP_FINISHING: {
                syncPointers(pointers, pointerCount, -1);
                for (int i = 0; i < trackedCount; i++) {
                    TrackedPointer p = tracked[i];
                    if (distanceDp(p.lastX, p.lastY, p.downX, p.downY) > MULTI_FINGER_TAP_SLOP_DP) {
                        state = State.CONSUMED_UNTIL_ALL_UP;
                        break;
                    }
                }
                break;
            }
            default:
                break;
        }
    }

    private void handlePointerUp(int actionPointerId, Pointer[] pointers, int pointerCount, long eventTime) {
        // Update remaining pointers (excluding the lifting actionPointerId)
        syncPointers(pointers, pointerCount, actionPointerId);

        if (trackedCount == 0) {
            finishAllFingersUp(eventTime);
            return;
        }

        switch (state) {
            case ONE_FINGER_DRAG:
                if (actionPointerId == primaryPointerId) {
                    releaseDragButtonIfHeld();
                    state = State.CONSUMED_UNTIL_ALL_UP;
                }
                break;
            case ONE_FINGER_DOWN:
            case DOUBLE_TAP_CANDIDATE:
            case ONE_FINGER_MOVE:
                if (actionPointerId == primaryPointerId) {
                    cancelDragTimers();
                    state = State.CONSUMED_UNTIL_ALL_UP;
                }
                break;
            case TWO_FINGER_UNDECIDED:
                if (multiFingerTapEligible
                        && peakPointerCount == 2
                        && (eventTime - gestureStartTime) <= MULTI_FINGER_TAP_TIMEOUT_MS) {
                    pendingMultiFingerTapCount = 2;
                    state = State.MULTI_FINGER_TAP_FINISHING;
                } else {
                    state = State.CONSUMED_UNTIL_ALL_UP;
                }
                break;
            case TWO_FINGER_SCROLL:
                maybeStartInertia(eventTime);
                state = State.CONSUMED_UNTIL_ALL_UP;
                break;
            case TWO_FINGER_PINCH:
                releasePinchModifier();
                state = State.CONSUMED_UNTIL_ALL_UP;
                break;
            case THREE_FINGER_UNDECIDED:
                if (multiFingerTapEligible
                        && peakPointerCount == 3
                        && (eventTime - gestureStartTime) <= MULTI_FINGER_TAP_TIMEOUT_MS) {
                    pendingMultiFingerTapCount = 3;
                    state = State.MULTI_FINGER_TAP_FINISHING;
                } else {
                    state = State.CONSUMED_UNTIL_ALL_UP;
                }
                break;
            case THREE_FINGER_DRAG:
                releaseDragButtonIfHeld();
                state = State.CONSUMED_UNTIL_ALL_UP;
                break;
            case FOUR_FINGER_UNDECIDED:
                state = State.CONSUMED_UNTIL_ALL_UP;
                break;
            case MULTI_FINGER_TAP_FINISHING:
                if ((eventTime - gestureStartTime) > MULTI_FINGER_TAP_TIMEOUT_MS) {
                    state = State.CONSUMED_UNTIL_ALL_UP;
                }
                break;
            default:
                break;
        }
    }

    private void handleUp(int actionPointerId, Pointer[] pointers, int pointerCount, long eventTime) {
        // Record final coordinates of the lifting pointer before finalizing
        Pointer finalPtr = findInputPointer(pointers, pointerCount, actionPointerId);
        if (finalPtr == null && pointerCount > 0) {
            finalPtr = pointers[0];
        }
        TrackedPointer primary = findTracked(primaryPointerId);
        if (primary != null && finalPtr != null && finalPtr.id == primary.id) {
            primary.lastX = finalPtr.x;
            primary.lastY = finalPtr.y;
        }
        finishAllFingersUp(eventTime);
    }

    private void finishAllFingersUp(long eventTime) {
        cancelDragTimers();

        switch (state) {
            case ONE_FINGER_DOWN: {
                TrackedPointer p = findTracked(primaryPointerId);
                long duration = eventTime - gestureStartTime;
                if (p != null
                        && peakPointerCount == 1
                        && duration <= TAP_TIMEOUT_MS
                        && distanceDp(p.lastX, p.lastY, p.downX, p.downY) <= TAP_SLOP_DP) {
                    emitTapClick(MouseButtonPacket.BUTTON_LEFT);
                    lastSingleTapUpTime = eventTime;
                    lastSingleTapUpX = p.lastX;
                    lastSingleTapUpY = p.lastY;
                } else {
                    lastSingleTapUpTime = 0L;
                }
                break;
            }
            case DOUBLE_TAP_CANDIDATE: {
                TrackedPointer p = findTracked(primaryPointerId);
                long duration = eventTime - gestureStartTime;
                if (p != null
                        && duration <= TAP_TIMEOUT_MS
                        && distanceDp(p.lastX, p.lastY, p.downX, p.downY) <= TAP_SLOP_DP) {
                    // Quick second tap -> normal double-click second pulse
                    emitTapClick(MouseButtonPacket.BUTTON_LEFT);
                }
                lastSingleTapUpTime = 0L;
                break;
            }
            case ONE_FINGER_DRAG:
            case THREE_FINGER_DRAG:
                releaseDragButtonIfHeld();
                lastSingleTapUpTime = 0L;
                break;
            case TWO_FINGER_SCROLL:
                maybeStartInertia(eventTime);
                lastSingleTapUpTime = 0L;
                break;
            case TWO_FINGER_PINCH:
                releasePinchModifier();
                lastSingleTapUpTime = 0L;
                break;
            case MULTI_FINGER_TAP_FINISHING:
                if ((eventTime - gestureStartTime) <= MULTI_FINGER_TAP_TIMEOUT_MS) {
                    if (pendingMultiFingerTapCount == 2) {
                        emitTapClick(MouseButtonPacket.BUTTON_RIGHT);
                    } else if (pendingMultiFingerTapCount == 3) {
                        emitTapClick(MouseButtonPacket.BUTTON_MIDDLE);
                    }
                }
                lastSingleTapUpTime = 0L;
                break;
            case TWO_FINGER_UNDECIDED:
                if (multiFingerTapEligible
                        && peakPointerCount == 2
                        && (eventTime - gestureStartTime) <= MULTI_FINGER_TAP_TIMEOUT_MS) {
                    emitTapClick(MouseButtonPacket.BUTTON_RIGHT);
                }
                lastSingleTapUpTime = 0L;
                break;
            case THREE_FINGER_UNDECIDED:
                if (multiFingerTapEligible
                        && peakPointerCount == 3
                        && (eventTime - gestureStartTime) <= MULTI_FINGER_TAP_TIMEOUT_MS) {
                    emitTapClick(MouseButtonPacket.BUTTON_MIDDLE);
                }
                lastSingleTapUpTime = 0L;
                break;
            default:
                lastSingleTapUpTime = 0L;
                break;
        }

        resetGestureState();
    }

    // ---- Gesture emission helpers ----

    private void engageOneFingerDrag() {
        cancelDragTimers();
        flushPendingTapRelease();
        lastSingleTapUpTime = 0L;
        state = State.ONE_FINGER_DRAG;
        heldMouseButton = MouseButtonPacket.BUTTON_LEFT;
        sink.sendMouseButtonDown(MouseButtonPacket.BUTTON_LEFT);
        sink.performHapticFeedback(HapticType.DRAG_START);
    }

    private void emitTapClick(byte button) {
        flushPendingTapRelease();
        sink.sendMouseButtonDown(button);
        pendingTapReleaseButton = button;
        scheduler.schedule(tapReleaseRunnable, TAP_CLICK_RELEASE_MS);
    }

    private void flushPendingTapRelease() {
        scheduler.cancel(tapReleaseRunnable);
        if (pendingTapReleaseButton != 0) {
            byte btn = pendingTapReleaseButton;
            pendingTapReleaseButton = 0;
            sink.sendMouseButtonUp(btn);
        }
    }

    private void releaseDragButtonIfHeld() {
        if (heldMouseButton != 0) {
            byte btn = heldMouseButton;
            heldMouseButton = 0;
            sink.sendMouseButtonUp(btn);
        }
    }

    private void emitAcceleratedPointerMove(float dxPx, float dyPx, long dtMs) {
        float density = safeDensity();
        double dxDp = dxPx / density;
        double dyDp = dyPx / density;
        double distDp = Math.hypot(dxDp, dyDp);
        if (distDp <= 0.0) {
            return;
        }
        double clampedDtMs = dtMs <= 0L ? 16.0 : Math.max(4.0, Math.min(50.0, (double) dtMs));
        double speedDpPerSec = (distDp / clampedDtMs) * 1000.0;
        double pointerSpeed = TrackpadPreferences.clampPointerSpeed(config.pointerSpeed);
        double gain = BASE_POINTER_UNITS_PER_DP * computeAccelerationMultiplier(speedDpPerSec) * pointerSpeed;

        pointerFracX += dxDp * gain;
        pointerFracY += dyDp * gain;

        int emitX = (int) pointerFracX;
        int emitY = (int) pointerFracY;
        pointerFracX -= emitX;
        pointerFracY -= emitY;

        if (emitX != 0 || emitY != 0) {
            short sx = clampToShort(emitX);
            short sy = clampToShort(emitY);
            if (config.absoluteMouseMode) {
                sink.sendMouseMoveAsPosition(sx, sy,
                        clampToShort(Math.max(1, config.viewWidth)),
                        clampToShort(Math.max(1, config.viewHeight)));
            } else {
                sink.sendMouseMove(sx, sy);
            }
        }
    }

    private void emitTwoFingerScroll(float dxPx, float dyPx, long dtMs, long eventTime) {
        float density = safeDensity();
        double dxDp = dxPx / density;
        double dyDp = dyPx / density;

        // Vertical: positive high-res scroll = wheel UP (content down).
        //   Natural: swipe down (dy > 0) -> +; swipe up (dy < 0) -> -
        //   Traditional: swipe up (dy < 0) -> +; swipe down (dy > 0) -> -
        double vSign = config.naturalScroll ? 1.0 : -1.0;
        // Horizontal: positive high-res H-scroll = scroll RIGHT (content left).
        //   Natural: swipe left (dx < 0) -> +; swipe right (dx > 0) -> -
        //   Traditional: swipe right (dx > 0) -> +; swipe left (dx < 0) -> -
        double hSign = config.naturalScroll ? -1.0 : 1.0;

        double scrollDeltaH = dxDp * SCROLL_UNITS_PER_DP * hSign;
        double scrollDeltaV = dyDp * SCROLL_UNITS_PER_DP * vSign;

        emitAccumulatedScroll(scrollDeltaH, scrollDeltaV);

        double clampedDtMs = dtMs <= 0L ? 16.0 : Math.max(4.0, Math.min(60.0, (double) dtMs));
        double instVelX = (scrollDeltaH / clampedDtMs) * INERTIA_FRAME_MS;
        double instVelY = (scrollDeltaV / clampedDtMs) * INERTIA_FRAME_MS;
        scrollVelX = 0.65 * instVelX + 0.35 * scrollVelX;
        scrollVelY = 0.65 * instVelY + 0.35 * scrollVelY;
        lastScrollMoveTime = eventTime;
    }

    private void emitAccumulatedScroll(double deltaH, double deltaV) {
        scrollFracX += deltaH;
        scrollFracY += deltaV;

        int emitH = (int) scrollFracX;
        int emitV = (int) scrollFracY;
        scrollFracX -= emitH;
        scrollFracY -= emitV;

        if (emitV != 0) {
            sink.sendMouseHighResScroll(clampToShort(emitV));
        }
        if (emitH != 0) {
            sink.sendMouseHighResHScroll(clampToShort(emitH));
        }
    }

    private void maybeStartInertia(long eventTime) {
        if ((eventTime - lastScrollMoveTime) > INERTIA_STALE_MOVE_MS) {
            scrollVelX = 0.0;
            scrollVelY = 0.0;
            return;
        }
        double speed = Math.hypot(scrollVelX, scrollVelY);
        if (speed >= INERTIA_MIN_START_VELOCITY) {
            inertiaActive = true;
            inertiaTicks = 0;
            scheduler.cancel(inertiaRunnable);
            scheduler.schedule(inertiaRunnable, INERTIA_FRAME_MS);
        } else {
            scrollVelX = 0.0;
            scrollVelY = 0.0;
        }
    }

    private void onInertiaTick() {
        if (!inertiaActive) {
            return;
        }
        inertiaTicks++;
        emitAccumulatedScroll(scrollVelX, scrollVelY);
        scrollVelX *= INERTIA_FRICTION;
        scrollVelY *= INERTIA_FRICTION;

        if (inertiaTicks >= INERTIA_MAX_TICKS
                || Math.hypot(scrollVelX, scrollVelY) < INERTIA_STOP_VELOCITY) {
            stopInertia();
            return;
        }
        scheduler.schedule(inertiaRunnable, INERTIA_FRAME_MS);
    }

    private void stopInertia() {
        inertiaActive = false;
        inertiaTicks = 0;
        scrollVelX = 0.0;
        scrollVelY = 0.0;
        scrollFracX = 0.0;
        scrollFracY = 0.0;
        scheduler.cancel(inertiaRunnable);
    }

    private void drainPinchSteps() {
        while (Math.abs(pinchAccumDp) >= PINCH_STEP_DP) {
            boolean zoomIn = pinchAccumDp > 0f;
            pinchAccumDp -= zoomIn ? PINCH_STEP_DP : -PINCH_STEP_DP;
            emitPinchStep(zoomIn);
        }
    }

    private void emitPinchStep(boolean zoomIn) {
        if (config.macOsHost) {
            ensurePinchModifierHeld(KeyboardShortcut.VK_WIN, KeyboardPacket.MODIFIER_META);
            short key = toMoonlightKeyCode(zoomIn ? VK_OEM_PLUS : VK_OEM_MINUS);
            sink.sendKeyboardInput(key, KeyboardPacket.KEY_DOWN, KeyboardPacket.MODIFIER_META, (byte) 0);
            sink.sendKeyboardInput(key, KeyboardPacket.KEY_UP, KeyboardPacket.MODIFIER_META, (byte) 0);
        } else {
            ensurePinchModifierHeld(KeyboardShortcut.VK_CTRL, KeyboardPacket.MODIFIER_CTRL);
            sink.sendMouseHighResScroll(zoomIn ? WIN_PINCH_SCROLL_STEP : (short) -WIN_PINCH_SCROLL_STEP);
        }
        scheduler.cancel(pinchModifierReleaseRunnable);
        scheduler.schedule(pinchModifierReleaseRunnable, PINCH_MODIFIER_IDLE_RELEASE_MS);
    }

    private void ensurePinchModifierHeld(int modifierVk, byte modifierMask) {
        if (heldPinchModifierVk == modifierVk && heldPinchModifierMask == modifierMask) {
            return;
        }
        releasePinchModifier();
        heldPinchModifierVk = modifierVk;
        heldPinchModifierMask = modifierMask;
        sink.sendKeyboardInput(
                toMoonlightKeyCode(modifierVk),
                KeyboardPacket.KEY_DOWN,
                modifierMask,
                (byte) 0);
    }

    private void releasePinchModifier() {
        scheduler.cancel(pinchModifierReleaseRunnable);
        if (heldPinchModifierVk != 0) {
            int vk = heldPinchModifierVk;
            heldPinchModifierVk = 0;
            heldPinchModifierMask = 0;
            sink.sendKeyboardInput(
                    toMoonlightKeyCode(vk),
                    KeyboardPacket.KEY_UP,
                    (byte) 0,
                    (byte) 0);
        }
    }

    private void triggerSystemSwipeGesture(float dxDp, float dyDp) {
        int primaryVk;
        int modifiers;
        boolean horizontal = Math.abs(dxDp) >= Math.abs(dyDp);

        if (config.macOsHost) {
            modifiers = KeyboardPacket.MODIFIER_CTRL;
            if (horizontal) {
                primaryVk = dxDp < 0f ? VK_RIGHT : VK_LEFT;
            } else {
                primaryVk = dyDp < 0f ? VK_UP : VK_DOWN;
            }
        } else {
            if (horizontal) {
                modifiers = KeyboardPacket.MODIFIER_CTRL | KeyboardPacket.MODIFIER_META;
                primaryVk = dxDp < 0f ? VK_RIGHT : VK_LEFT;
            } else if (dyDp < 0f) {
                modifiers = KeyboardPacket.MODIFIER_META;
                primaryVk = VK_TAB;
            } else {
                modifiers = KeyboardPacket.MODIFIER_META;
                primaryVk = VK_D;
            }
        }

        sink.performHapticFeedback(HapticType.GESTURE_TRIGGER);
        pressSystemShortcut(primaryVk, modifiers);
    }

    private void pressSystemShortcut(int primaryVk, int modifiers) {
        flushActiveShortcutRelease();
        releasePinchModifier();

        int held = 0;
        if ((modifiers & KeyboardPacket.MODIFIER_CTRL) != 0) {
            held |= KeyboardPacket.MODIFIER_CTRL;
            sink.sendKeyboardInput(
                    toMoonlightKeyCode(KeyboardShortcut.VK_CTRL),
                    KeyboardPacket.KEY_DOWN,
                    (byte) held,
                    (byte) 0);
        }
        if ((modifiers & KeyboardPacket.MODIFIER_META) != 0) {
            held |= KeyboardPacket.MODIFIER_META;
            sink.sendKeyboardInput(
                    toMoonlightKeyCode(KeyboardShortcut.VK_WIN),
                    KeyboardPacket.KEY_DOWN,
                    (byte) held,
                    (byte) 0);
        }
        sink.sendKeyboardInput(
                toMoonlightKeyCode(primaryVk),
                KeyboardPacket.KEY_DOWN,
                (byte) held,
                (byte) 0);

        activeShortcutPrimaryVk = primaryVk;
        activeShortcutModifiers = held;
        scheduler.schedule(shortcutReleaseRunnable, SHORTCUT_HOLD_MS);
    }

    private void flushActiveShortcutRelease() {
        scheduler.cancel(shortcutReleaseRunnable);
        if (activeShortcutPrimaryVk == 0 && activeShortcutModifiers == 0) {
            return;
        }
        int primaryVk = activeShortcutPrimaryVk;
        int held = activeShortcutModifiers;
        activeShortcutPrimaryVk = 0;
        activeShortcutModifiers = 0;

        if (primaryVk != 0) {
            sink.sendKeyboardInput(
                    toMoonlightKeyCode(primaryVk),
                    KeyboardPacket.KEY_UP,
                    (byte) held,
                    (byte) 0);
        }
        if ((held & KeyboardPacket.MODIFIER_META) != 0) {
            held &= ~KeyboardPacket.MODIFIER_META;
            sink.sendKeyboardInput(
                    toMoonlightKeyCode(KeyboardShortcut.VK_WIN),
                    KeyboardPacket.KEY_UP,
                    (byte) held,
                    (byte) 0);
        }
        if ((held & KeyboardPacket.MODIFIER_CTRL) != 0) {
            held &= ~KeyboardPacket.MODIFIER_CTRL;
            sink.sendKeyboardInput(
                    toMoonlightKeyCode(KeyboardShortcut.VK_CTRL),
                    KeyboardPacket.KEY_UP,
                    (byte) held,
                    (byte) 0);
        }
    }

    private void releaseAllHeldInput() {
        flushPendingTapRelease();
        releaseDragButtonIfHeld();
        flushActiveShortcutRelease();
        releasePinchModifier();
    }

    private void cancelDragTimers() {
        scheduler.cancel(longPressDragRunnable);
        scheduler.cancel(doubleTapHoldRunnable);
    }

    private void resetTransientAccumulators() {
        pointerFracX = 0.0;
        pointerFracY = 0.0;
        scrollFracX = 0.0;
        scrollFracY = 0.0;
        pinchAccumDp = 0f;
    }

    private void resetGestureState() {
        state = State.IDLE;
        trackedCount = 0;
        primaryPointerId = -1;
        peakPointerCount = 0;
        multiFingerTapEligible = false;
        pendingMultiFingerTapCount = 0;
        resetTransientAccumulators();
    }

    // ---- Pointer tracking & geometry helpers ----

    private void syncPointers(Pointer[] pointers, int pointerCount, int excludePointerId) {
        // Keep downX/downY for already-tracked pointers; add new ones; drop absent or excluded ones.
        int newCount = 0;
        int[] keepIds = new int[MAX_TRACKED_POINTERS];
        float[] keepDownX = new float[MAX_TRACKED_POINTERS];
        float[] keepDownY = new float[MAX_TRACKED_POINTERS];
        float[] keepLastX = new float[MAX_TRACKED_POINTERS];
        float[] keepLastY = new float[MAX_TRACKED_POINTERS];

        int limit = Math.min(pointerCount, MAX_TRACKED_POINTERS);
        for (int i = 0; i < limit; i++) {
            Pointer inp = pointers[i];
            if (inp == null || inp.id == excludePointerId) {
                continue;
            }
            TrackedPointer existing = findTracked(inp.id);
            keepIds[newCount] = inp.id;
            if (existing != null) {
                keepDownX[newCount] = existing.downX;
                keepDownY[newCount] = existing.downY;
            } else {
                keepDownX[newCount] = inp.x;
                keepDownY[newCount] = inp.y;
            }
            keepLastX[newCount] = inp.x;
            keepLastY[newCount] = inp.y;
            newCount++;
        }

        trackedCount = newCount;
        for (int i = 0; i < newCount; i++) {
            tracked[i].id = keepIds[i];
            tracked[i].downX = keepDownX[i];
            tracked[i].downY = keepDownY[i];
            tracked[i].lastX = keepLastX[i];
            tracked[i].lastY = keepLastY[i];
        }
    }

    private void addOrUpdateTrackedPointer(int id, float x, float y, boolean resetDown) {
        TrackedPointer existing = findTracked(id);
        if (existing != null) {
            if (resetDown) {
                existing.downX = x;
                existing.downY = y;
            }
            existing.lastX = x;
            existing.lastY = y;
            return;
        }
        if (trackedCount < MAX_TRACKED_POINTERS) {
            TrackedPointer slot = tracked[trackedCount++];
            slot.id = id;
            slot.downX = x;
            slot.downY = y;
            slot.lastX = x;
            slot.lastY = y;
        }
    }

    private TrackedPointer findTracked(int id) {
        for (int i = 0; i < trackedCount; i++) {
            if (tracked[i].id == id) {
                return tracked[i];
            }
        }
        return null;
    }

    private static Pointer findInputPointer(Pointer[] pointers, int pointerCount, int id) {
        for (int i = 0; i < pointerCount; i++) {
            if (pointers[i] != null && pointers[i].id == id) {
                return pointers[i];
            }
        }
        return null;
    }

    private void captureCentroidAsStart() {
        startCentroidX = computeCentroidX();
        startCentroidY = computeCentroidY();
        lastCentroidX = startCentroidX;
        lastCentroidY = startCentroidY;
    }

    private float computeCentroidX() {
        if (trackedCount <= 0) return 0f;
        float sum = 0f;
        for (int i = 0; i < trackedCount; i++) {
            sum += tracked[i].lastX;
        }
        return sum / trackedCount;
    }

    private float computeCentroidY() {
        if (trackedCount <= 0) return 0f;
        float sum = 0f;
        for (int i = 0; i < trackedCount; i++) {
            sum += tracked[i].lastY;
        }
        return sum / trackedCount;
    }

    private float computeTwoFingerSpan() {
        if (trackedCount < 2) return 0f;
        return (float) Math.hypot(
                tracked[1].lastX - tracked[0].lastX,
                tracked[1].lastY - tracked[0].lastY);
    }

    private float safeDensity() {
        return Math.max(0.5f, config.density);
    }

    private float distanceDp(float x1, float y1, float x2, float y2) {
        return (float) (Math.hypot(x1 - x2, y1 - y2) / safeDensity());
    }

    private static short clampToShort(int value) {
        if (value > Short.MAX_VALUE) {
            return Short.MAX_VALUE;
        }
        if (value < Short.MIN_VALUE) {
            return Short.MIN_VALUE;
        }
        return (short) value;
    }

    private static short toMoonlightKeyCode(int win32Vk) {
        return (short) (win32Vk | 0x8000);
    }
}
