package com.limelight;

import com.limelight.binding.input.KeyboardShortcut;
import com.limelight.binding.input.touch.TrackpadGestureEngine;
import com.limelight.binding.input.touch.TrackpadGestureEngine.Action;
import com.limelight.binding.input.touch.TrackpadGestureEngine.Config;
import com.limelight.binding.input.touch.TrackpadGestureEngine.HapticType;
import com.limelight.binding.input.touch.TrackpadGestureEngine.Pointer;
import com.limelight.nvstream.input.KeyboardPacket;
import com.limelight.nvstream.input.MouseButtonPacket;

import org.junit.Test;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

public class TrackpadGestureEngineTest {

    private static final float DENSITY = 3.0f; // 1dp = 3px

    private static float dp(float dp) {
        return dp * DENSITY;
    }

    private static Pointer[] ptrs(Pointer... items) {
        return items;
    }

    private static Pointer p(int id, float xDp, float yDp) {
        return new Pointer(id, dp(xDp), dp(yDp));
    }

    private static final class RecordingSink implements TrackpadGestureEngine.Sink {
        final List<String> events = new ArrayList<>();
        final List<int[]> mouseMoves = new ArrayList<>();
        final List<Integer> vScrolls = new ArrayList<>();
        final List<Integer> hScrolls = new ArrayList<>();
        final List<HapticType> haptics = new ArrayList<>();
        final Map<Byte, Integer> buttonBalance = new HashMap<>();
        final Map<Short, Integer> keyBalance = new HashMap<>();

        @Override
        public void sendMouseMove(short deltaX, short deltaY) {
            mouseMoves.add(new int[]{deltaX, deltaY});
            events.add("MOVE:" + deltaX + "," + deltaY);
        }

        @Override
        public void sendMouseMoveAsPosition(short deltaX, short deltaY, short refWidth, short refHeight) {
            mouseMoves.add(new int[]{deltaX, deltaY});
            events.add("MOVE_ABS:" + deltaX + "," + deltaY);
        }

        @Override
        public void sendMouseButtonDown(byte button) {
            buttonBalance.put(button, buttonBalance.getOrDefault(button, 0) + 1);
            events.add("BTN_DOWN:" + button);
        }

        @Override
        public void sendMouseButtonUp(byte button) {
            buttonBalance.put(button, buttonBalance.getOrDefault(button, 0) - 1);
            events.add("BTN_UP:" + button);
        }

        @Override
        public void sendMouseHighResScroll(short amount) {
            vScrolls.add((int) amount);
            events.add("VSCROLL:" + amount);
        }

        @Override
        public void sendMouseHighResHScroll(short amount) {
            hScrolls.add((int) amount);
            events.add("HSCROLL:" + amount);
        }

        @Override
        public void sendKeyboardInput(short keyCode, byte keyDirection, byte modifiers, byte flags) {
            int delta = (keyDirection == KeyboardPacket.KEY_DOWN) ? 1 : -1;
            keyBalance.put(keyCode, keyBalance.getOrDefault(keyCode, 0) + delta);
            int vk = keyCode & 0x00FF;
            String dir = keyDirection == KeyboardPacket.KEY_DOWN ? "DOWN" : "UP";
            events.add("KEY_" + dir + ":" + String.format("0x%02X", vk) + ":M" + (modifiers & 0xFF));
        }

        @Override
        public void performHapticFeedback(HapticType type) {
            haptics.add(type);
            events.add("HAPTIC:" + type.name());
        }

        int totalMouseMoveX() {
            int sum = 0;
            for (int[] m : mouseMoves) sum += m[0];
            return sum;
        }

        int totalMouseMoveY() {
            int sum = 0;
            for (int[] m : mouseMoves) sum += m[1];
            return sum;
        }

        int totalVScroll() {
            int sum = 0;
            for (int v : vScrolls) sum += v;
            return sum;
        }

        int totalHScroll() {
            int sum = 0;
            for (int h : hScrolls) sum += h;
            return sum;
        }

        void assertAllButtonsAndKeysReleased() {
            for (Map.Entry<Byte, Integer> e : buttonBalance.entrySet()) {
                assertEquals("Mouse button " + e.getKey() + " leaked held state", 0, e.getValue().intValue());
            }
            for (Map.Entry<Short, Integer> e : keyBalance.entrySet()) {
                assertEquals("Key 0x" + Integer.toHexString(e.getKey() & 0xFFFF) + " leaked held state",
                        0, e.getValue().intValue());
            }
        }
    }

    private static final class VirtualScheduler implements TrackpadGestureEngine.Scheduler {
        private static final class TaskEntry {
            final Runnable task;
            final long runAt;

            TaskEntry(Runnable task, long runAt) {
                this.task = task;
                this.runAt = runAt;
            }
        }

        long nowMs = 0L;
        private final List<TaskEntry> queue = new ArrayList<>();

        @Override
        public void schedule(Runnable task, long delayMs) {
            cancel(task);
            queue.add(new TaskEntry(task, nowMs + Math.max(0L, delayMs)));
        }

        @Override
        public void cancel(Runnable task) {
            for (int i = queue.size() - 1; i >= 0; i--) {
                if (queue.get(i).task == task) {
                    queue.remove(i);
                }
            }
        }

        void advanceTo(long targetMs) {
            while (true) {
                TaskEntry earliest = null;
                int earliestIdx = -1;
                for (int i = 0; i < queue.size(); i++) {
                    TaskEntry e = queue.get(i);
                    if (e.runAt <= targetMs && (earliest == null || e.runAt < earliest.runAt)) {
                        earliest = e;
                        earliestIdx = i;
                    }
                }
                if (earliest == null) {
                    nowMs = Math.max(nowMs, targetMs);
                    return;
                }
                queue.remove(earliestIdx);
                nowMs = earliest.runAt;
                earliest.task.run();
            }
        }

        void advanceBy(long deltaMs) {
            advanceTo(nowMs + deltaMs);
        }
    }

    private static Config defaultConfig(boolean macOs, boolean naturalScroll, boolean threeFingerDrag) {
        Config c = new Config();
        c.density = DENSITY;
        c.viewWidth = 1920;
        c.viewHeight = 1080;
        c.macOsHost = macOs;
        c.naturalScroll = naturalScroll;
        c.threeFingerDrag = threeFingerDrag;
        return c;
    }

    // -------------------------------------------------------------------------
    // 1. Pointer acceleration curve & sub-pixel fractional accumulator
    // -------------------------------------------------------------------------

    @Test
    public void accelerationCurveIsMonotonicAndBoostsFastSwipesOverSlowMoves() {
        double verySlow = TrackpadGestureEngine.computeAccelerationMultiplier(20.0);
        double medium = TrackpadGestureEngine.computeAccelerationMultiplier(200.0);
        double fast = TrackpadGestureEngine.computeAccelerationMultiplier(900.0);
        double max = TrackpadGestureEngine.computeAccelerationMultiplier(3000.0);

        assertTrue("Very slow movement should have precision multiplier < 1.0", verySlow < 1.0);
        assertTrue("Medium speed should exceed slow speed", medium > verySlow);
        assertTrue("Fast swipe should significantly exceed medium speed", fast > medium * 1.5);
        assertTrue("Max acceleration should be bounded smoothly", max >= fast && max <= 4.0);

        // Compare identical total distance (60dp) moved slowly vs fast
        RecordingSink slowSink = new RecordingSink();
        VirtualScheduler slowSched = new VirtualScheduler();
        TrackpadGestureEngine slowEngine = new TrackpadGestureEngine(slowSink, slowSched, defaultConfig(false, false, false));

        slowEngine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        // Leave 10dp deadzone first
        slowEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 112, 100)), 1, 200);
        slowSink.mouseMoves.clear();
        for (int i = 1; i <= 60; i++) {
            // 1dp every 40ms = 25 dp/s (slow precision)
            slowEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 112 + i, 100)), 1, 200 + i * 40L);
        }
        int slowTotalX = slowSink.totalMouseMoveX();

        RecordingSink fastSink = new RecordingSink();
        VirtualScheduler fastSched = new VirtualScheduler();
        TrackpadGestureEngine fastEngine = new TrackpadGestureEngine(fastSink, fastSched, defaultConfig(false, false, false));

        fastEngine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        fastEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 112, 100)), 1, 16);
        fastSink.mouseMoves.clear();
        for (int i = 1; i <= 4; i++) {
            // 15dp every 16ms = ~937 dp/s (fast swipe across 4K screen)
            fastEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 112 + i * 15, 100)), 1, 16 + i * 16L);
        }
        int fastTotalX = fastSink.totalMouseMoveX();

        assertTrue("Fast swipe (" + fastTotalX + ") should cover much more pointer distance than slow crawl (" + slowTotalX + ")",
                fastTotalX > slowTotalX * 2);
    }

    @Test
    public void subPixelFractionalAccumulatorPreservesTinySlowDeltas() {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, defaultConfig(false, false, false));

        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        // Cross 10dp deadzone into ONE_FINGER_MOVE
        engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 112, 100)), 1, 20);
        sink.mouseMoves.clear();

        // Feed 20 tiny moves of 0.2dp each (4dp total). Each step alone produces ~0.22 remote px (< 1.0),
        // which would truncate to 0 without a fractional accumulator.
        float x = 112f;
        for (int i = 1; i <= 20; i++) {
            x += 0.2f;
            engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, x, 100)), 1, 20 + i * 30L);
        }

        int totalX = sink.totalMouseMoveX();
        assertTrue("Fractional accumulator must emit positive movement across sub-pixel steps (got " + totalX + ")",
                totalX >= 3);
    }

    // -------------------------------------------------------------------------
    // 2. Single tap, long-press drag, double-tap-and-hold drag, cancel cleanup
    // -------------------------------------------------------------------------

    @Test
    public void singleTapEmitsLeftClickAndReleasesCleanly() {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, defaultConfig(false, false, false));

        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 50, 50)), 1, 0);
        // Small jitter within 10dp deadzone should still count as tap
        engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 56, 54)), 1, 40);
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 56, 54)), 1, 80);

        assertTrue(sink.events.contains("BTN_DOWN:" + MouseButtonPacket.BUTTON_LEFT));
        sched.advanceBy(60);
        assertTrue(sink.events.contains("BTN_UP:" + MouseButtonPacket.BUTTON_LEFT));
        assertFalse(engine.hasHeldInput());
        sink.assertAllButtonsAndKeysReleased();
    }

    @Test
    public void longPressDragEngagesAt380msWithHapticAndReleasesOnLift() {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, defaultConfig(false, false, false));

        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        // Before 380ms: not dragging yet
        sched.advanceTo(350);
        assertTrue(sink.events.isEmpty());

        // Cross 380ms: engages left-button drag with haptic
        sched.advanceTo(390);
        assertEquals("BTN_DOWN:" + MouseButtonPacket.BUTTON_LEFT, sink.events.get(0));
        assertTrue(sink.haptics.contains(HapticType.DRAG_START));

        // Moving drags while holding left button
        engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 130, 110)), 1, 410);
        assertTrue(sink.totalMouseMoveX() > 0);
        assertTrue(sink.totalMouseMoveY() > 0);

        // Lifting releases left button
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 130, 110)), 1, 440);
        assertEquals("BTN_UP:" + MouseButtonPacket.BUTTON_LEFT, sink.events.get(sink.events.size() - 1));
        assertFalse(engine.hasHeldInput());
        sink.assertAllButtonsAndKeysReleased();
    }

    @Test
    public void doubleTapAndHoldDragEngagesImmediatelyOnMoveAndReleasesOnLift() {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, defaultConfig(false, false, false));

        // First tap
        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 100, 100)), 1, 60);
        sched.advanceTo(140);
        sink.events.clear();
        sink.haptics.clear();

        // Second tap within 280ms window (140 - 60 = 80ms) and move immediately
        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 102, 100)), 1, 140);
        engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 120, 105)), 1, 160);

        assertTrue("Double-tap-and-hold move must immediately press left button",
                sink.events.contains("BTN_DOWN:" + MouseButtonPacket.BUTTON_LEFT));
        assertTrue("Double-tap-and-hold drag must trigger drag haptic",
                sink.haptics.contains(HapticType.DRAG_START));
        assertTrue("Drag move must move cursor", sink.totalMouseMoveX() > 0);

        // Lift releases left button cleanly
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 120, 105)), 1, 200);
        assertEquals("BTN_UP:" + MouseButtonPacket.BUTTON_LEFT, sink.events.get(sink.events.size() - 1));
        assertFalse(engine.hasHeldInput());
        sink.assertAllButtonsAndKeysReleased();
    }

    @Test
    public void cancelDuringActiveDragAndPendingTapReleasesAllButtons() {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, defaultConfig(false, false, false));

        // Cancel during long-press drag
        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        sched.advanceTo(400);
        assertTrue(engine.hasHeldInput());
        engine.onTouchEvent(Action.CANCEL, 0, ptrs(p(0, 100, 100)), 1, 420);
        assertFalse(engine.hasHeldInput());
        sink.assertAllButtonsAndKeysReleased();

        // Cancel during pending tap release window (before 50ms release timer fires)
        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 500);
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 100, 100)), 1, 540);
        assertTrue(engine.hasHeldInput());
        engine.cancel();
        assertFalse(engine.hasHeldInput());
        sink.assertAllButtonsAndKeysReleased();
    }

    // -------------------------------------------------------------------------
    // 3. Two-finger tap, H+V scroll, natural vs traditional, inertia, pinch
    // -------------------------------------------------------------------------

    @Test
    public void twoFingerTapEmitsRightClick() {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, defaultConfig(false, false, false));

        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        engine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 140, 100)), 2, 20);
        engine.onTouchEvent(Action.POINTER_UP, 1, ptrs(p(0, 100, 100), p(1, 140, 100)), 2, 80);
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 100, 100)), 1, 100);

        assertTrue(sink.events.contains("BTN_DOWN:" + MouseButtonPacket.BUTTON_RIGHT));
        sched.advanceBy(60);
        assertTrue(sink.events.contains("BTN_UP:" + MouseButtonPacket.BUTTON_RIGHT));
        sink.assertAllButtonsAndKeysReleased();
    }

    @Test
    public void twoFingerScrollSupportsHorizontalAndVerticalAndRespectsNaturalVsTraditionalDirection() {
        // Natural scroll: swipe down (+Y) -> +VScroll; swipe left (-X) -> +HScroll
        RecordingSink natSink = new RecordingSink();
        VirtualScheduler natSched = new VirtualScheduler();
        TrackpadGestureEngine natEngine = new TrackpadGestureEngine(natSink, natSched, defaultConfig(true, true, false));

        natEngine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        natEngine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 150, 100)), 2, 10);
        natEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 80, 125), p(1, 130, 125)), 2, 30);

        assertTrue("Natural scroll: swipe down must emit positive vertical scroll", natSink.totalVScroll() > 0);
        assertTrue("Natural scroll: swipe left must emit positive horizontal scroll", natSink.totalHScroll() > 0);

        // Traditional scroll: identical swipe down (+Y) & left (-X) must emit opposite signs
        RecordingSink tradSink = new RecordingSink();
        VirtualScheduler tradSched = new VirtualScheduler();
        TrackpadGestureEngine tradEngine = new TrackpadGestureEngine(tradSink, tradSched, defaultConfig(false, false, false));

        tradEngine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        tradEngine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 150, 100)), 2, 10);
        tradEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 80, 125), p(1, 130, 125)), 2, 30);

        assertTrue("Traditional scroll: swipe down must emit negative vertical scroll", tradSink.totalVScroll() < 0);
        assertTrue("Traditional scroll: swipe left must emit negative horizontal scroll", tradSink.totalHScroll() < 0);
        assertEquals(natSink.totalVScroll(), -tradSink.totalVScroll());
        assertEquals(natSink.totalHScroll(), -tradSink.totalHScroll());
    }

    @Test
    public void twoFingerScrollInertiaDecaysAndCancelsImmediatelyOnNextTouchDown() {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, defaultConfig(true, true, false));

        // Fast vertical swipe down
        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        engine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 140, 100)), 2, 10);
        engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 100, 120), p(1, 140, 120)), 2, 26);
        engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 100, 150), p(1, 140, 150)), 2, 42);
        int scrollBeforeLift = sink.vScrolls.size();

        // Lift fingers -> inertia begins
        engine.onTouchEvent(Action.POINTER_UP, 1, ptrs(p(0, 100, 150), p(1, 140, 150)), 2, 50);
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 100, 150)), 1, 58);
        assertTrue("Inertia must start after brisk 2-finger scroll lift", engine.isInertiaActive());

        // Advance 3 frames (~48ms) and check monotonic decay of emitted scroll ticks
        sched.nowMs = 58;
        sched.advanceBy(50);
        assertTrue("Inertia must emit additional scroll events", sink.vScrolls.size() > scrollBeforeLift + 1);
        int firstInertia = Math.abs(sink.vScrolls.get(scrollBeforeLift));
        int laterInertia = Math.abs(sink.vScrolls.get(sink.vScrolls.size() - 1));
        assertTrue("Inertia must decay over time (" + firstInertia + " -> " + laterInertia + ")",
                laterInertia < firstInertia);

        // Next touch down must cancel inertia immediately
        int countAtTouchDown = sink.vScrolls.size();
        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 120);
        assertFalse("Touch down must stop inertia immediately", engine.isInertiaActive());
        sched.advanceBy(200);
        assertEquals("No inertia scroll events may fire after touch down", countAtTouchDown, sink.vScrolls.size());
    }

    @Test
    public void twoFingerPinchDisambiguatesFromScrollOnMacOsAndWindowsAndReleasesModifiers() {
        // 1. macOS host: pinch out -> Cmd + '=', pinch in -> Cmd + '-'
        RecordingSink macSink = new RecordingSink();
        VirtualScheduler macSched = new VirtualScheduler();
        TrackpadGestureEngine macEngine = new TrackpadGestureEngine(macSink, macSched, defaultConfig(true, true, false));

        macEngine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        macEngine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 150, 100)), 2, 10);
        // Symmetric spread: span grows by 24dp (from 50dp to 74dp), centroid unchanged -> PINCH, not scroll
        macEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 88, 100), p(1, 162, 100)), 2, 30);

        assertTrue("Pinch must not emit normal scroll events on macOS", macSink.vScrolls.isEmpty() && macSink.hScrolls.isEmpty());
        assertTrue("macOS pinch out must press Cmd (VK_WIN)", macSink.events.contains("KEY_DOWN:0x5B:M8"));
        assertTrue("macOS pinch out must send '=' (0xBB) with Meta", macSink.events.contains("KEY_DOWN:0xBB:M8"));
        assertTrue("macOS pinch out must release '=' (0xBB)", macSink.events.contains("KEY_UP:0xBB:M8"));

        // Pinch back in by 30dp -> Cmd + '-'
        macEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 103, 100), p(1, 147, 100)), 2, 60);
        assertTrue("macOS pinch in must send '-' (0xBD) with Meta", macSink.events.contains("KEY_DOWN:0xBD:M8"));

        // Lift finger -> Cmd modifier released immediately
        macEngine.onTouchEvent(Action.POINTER_UP, 1, ptrs(p(0, 103, 100), p(1, 147, 100)), 2, 80);
        macEngine.onTouchEvent(Action.UP, 0, ptrs(p(0, 103, 100)), 1, 90);
        assertFalse(macEngine.hasHeldInput());
        macSink.assertAllButtonsAndKeysReleased();

        // 2. Windows host: pinch out -> Ctrl + high-res VScroll(+120), cancel releases Ctrl cleanly
        RecordingSink winSink = new RecordingSink();
        VirtualScheduler winSched = new VirtualScheduler();
        TrackpadGestureEngine winEngine = new TrackpadGestureEngine(winSink, winSched, defaultConfig(false, false, false));

        winEngine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        winEngine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 150, 100)), 2, 10);
        winEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 88, 100), p(1, 162, 100)), 2, 30);

        assertTrue("Windows pinch out must hold Ctrl (0xA2)", winSink.events.contains("KEY_DOWN:0xA2:M2"));
        assertEquals("Windows pinch out must send +120 high-res VScroll", 120, winSink.totalVScroll());

        // Cancel mid-pinch must release Ctrl cleanly
        winEngine.cancel();
        assertFalse(winEngine.hasHeldInput());
        winSink.assertAllButtonsAndKeysReleased();
    }

    // -------------------------------------------------------------------------
    // 4. Three-finger tap, 3-finger drag vs 3/4-finger macOS & Windows gestures
    // -------------------------------------------------------------------------

    @Test
    public void threeFingerTapEmitsMiddleClick() {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, defaultConfig(true, true, false));

        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        engine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 130, 100)), 2, 15);
        engine.onTouchEvent(Action.POINTER_DOWN, 2, ptrs(p(0, 100, 100), p(1, 130, 100), p(2, 160, 100)), 3, 30);
        engine.onTouchEvent(Action.POINTER_UP, 2, ptrs(p(0, 100, 100), p(1, 130, 100), p(2, 160, 100)), 3, 90);
        engine.onTouchEvent(Action.POINTER_UP, 1, ptrs(p(0, 100, 100), p(1, 130, 100)), 2, 100);
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 100, 100)), 1, 110);

        assertTrue("3-finger tap must emit BUTTON_MIDDLE down",
                sink.events.contains("BTN_DOWN:" + MouseButtonPacket.BUTTON_MIDDLE));
        sched.advanceBy(60);
        assertTrue("3-finger tap must release BUTTON_MIDDLE",
                sink.events.contains("BTN_UP:" + MouseButtonPacket.BUTTON_MIDDLE));
        sink.assertAllButtonsAndKeysReleased();
    }

    @Test
    public void threeFingerDragModeDragsWithThreeFingersAndUsesFourFingersForSystemGestures() {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, defaultConfig(true, true, true));

        // 3-finger drag engages left button and moves cursor
        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        engine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 130, 100)), 2, 10);
        engine.onTouchEvent(Action.POINTER_DOWN, 2, ptrs(p(0, 100, 100), p(1, 130, 100), p(2, 160, 100)), 3, 20);
        engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 125, 110), p(1, 155, 110), p(2, 185, 110)), 3, 45);

        assertTrue(sink.events.contains("BTN_DOWN:" + MouseButtonPacket.BUTTON_LEFT));
        assertTrue(sink.totalMouseMoveX() > 0);
        assertTrue(sink.haptics.contains(HapticType.DRAG_START));

        // Lift one finger -> releases left button immediately
        engine.onTouchEvent(Action.POINTER_UP, 2, ptrs(p(0, 125, 110), p(1, 155, 110), p(2, 185, 110)), 3, 70);
        engine.onTouchEvent(Action.POINTER_UP, 1, ptrs(p(0, 125, 110), p(1, 155, 110)), 2, 80);
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 125, 110)), 1, 90);
        sink.assertAllButtonsAndKeysReleased();

        // 4-finger swipe up on macOS -> Ctrl + Up (Mission Control)
        sink.events.clear();
        sink.haptics.clear();
        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 200)), 1, 200);
        engine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 200), p(1, 125, 200)), 2, 210);
        engine.onTouchEvent(Action.POINTER_DOWN, 2, ptrs(p(0, 100, 200), p(1, 125, 200), p(2, 150, 200)), 3, 220);
        engine.onTouchEvent(Action.POINTER_DOWN, 3, ptrs(p(0, 100, 200), p(1, 125, 200), p(2, 150, 200), p(3, 175, 200)), 4, 230);
        engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 100, 145), p(1, 125, 145), p(2, 150, 145), p(3, 175, 145)), 4, 260);

        assertTrue("4-finger swipe must trigger gesture haptic", sink.haptics.contains(HapticType.GESTURE_TRIGGER));
        assertTrue("macOS 4-finger swipe up must press Ctrl+Up",
                sink.events.contains("KEY_DOWN:0xA2:M2") && sink.events.contains("KEY_DOWN:0x26:M2"));

        // Further movement in same gesture must NOT fire a second shortcut
        int keyEventsBeforeExtraMove = sink.events.size();
        engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 100, 80), p(1, 125, 80), p(2, 150, 80), p(3, 175, 80)), 4, 280);
        assertEquals("System swipe must fire strictly once per gesture", keyEventsBeforeExtraMove, sink.events.size());

        sched.advanceBy(60);
        sink.assertAllButtonsAndKeysReleased();
    }

    @Test
    public void threeFingerSystemGesturesSendHostAwareShortcutsOnMacOsAndWindowsAndReleaseOnCancel() {
        // macOS: Left -> Ctrl+Right, Right -> Ctrl+Left, Up -> Ctrl+Up, Down -> Ctrl+Down
        assertThreeFingerSwipeShortcut(true, -55, 0, KeyboardPacket.MODIFIER_CTRL, TrackpadGestureEngine.VK_RIGHT);
        assertThreeFingerSwipeShortcut(true, 55, 0, KeyboardPacket.MODIFIER_CTRL, TrackpadGestureEngine.VK_LEFT);
        assertThreeFingerSwipeShortcut(true, 0, -55, KeyboardPacket.MODIFIER_CTRL, TrackpadGestureEngine.VK_UP);
        assertThreeFingerSwipeShortcut(true, 0, 55, KeyboardPacket.MODIFIER_CTRL, TrackpadGestureEngine.VK_DOWN);

        // Windows: Left -> Ctrl+Win+Right, Right -> Ctrl+Win+Left, Up -> Win+Tab, Down -> Win+D
        assertThreeFingerSwipeShortcut(false, -55, 0,
                KeyboardPacket.MODIFIER_CTRL | KeyboardPacket.MODIFIER_META, TrackpadGestureEngine.VK_RIGHT);
        assertThreeFingerSwipeShortcut(false, 55, 0,
                KeyboardPacket.MODIFIER_CTRL | KeyboardPacket.MODIFIER_META, TrackpadGestureEngine.VK_LEFT);
        assertThreeFingerSwipeShortcut(false, 0, -55,
                KeyboardPacket.MODIFIER_META, TrackpadGestureEngine.VK_TAB);
        assertThreeFingerSwipeShortcut(false, 0, 55,
                KeyboardPacket.MODIFIER_META, TrackpadGestureEngine.VK_D);
    }

    private static void assertThreeFingerSwipeShortcut(boolean macOs, float dxDp, float dyDp,
                                                       int expectedMods, int expectedVk) {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, defaultConfig(macOs, macOs, false));

        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        engine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 130, 100)), 2, 10);
        engine.onTouchEvent(Action.POINTER_DOWN, 2, ptrs(p(0, 100, 100), p(1, 130, 100), p(2, 160, 100)), 3, 20);
        engine.onTouchEvent(Action.MOVE, 0,
                ptrs(p(0, 100 + dxDp, 100 + dyDp), p(1, 130 + dxDp, 100 + dyDp), p(2, 160 + dxDp, 100 + dyDp)),
                3, 50);

        String expectedPrimaryDown = "KEY_DOWN:" + String.format("0x%02X", expectedVk) + ":M" + expectedMods;
        assertTrue("Expected " + expectedPrimaryDown + " in " + sink.events, sink.events.contains(expectedPrimaryDown));
        assertTrue(sink.haptics.contains(HapticType.GESTURE_TRIGGER));

        if ((expectedMods & KeyboardPacket.MODIFIER_CTRL) != 0) {
            assertTrue("Expected Ctrl down in " + sink.events,
                    sink.events.contains("KEY_DOWN:" + String.format("0x%02X", KeyboardShortcut.VK_CTRL) + ":M2"));
        }
        if ((expectedMods & KeyboardPacket.MODIFIER_META) != 0) {
            assertTrue("Expected Win/Cmd down in " + sink.events,
                    sink.events.stream().anyMatch(e -> e.startsWith("KEY_DOWN:0x5B:")));
        }

        // Cancel immediately before release timer fires -> must release every modifier & primary key immediately!
        engine.cancel();
        assertFalse(engine.hasHeldInput());
        sink.assertAllButtonsAndKeysReleased();
    }

    @Test
    public void doubleTapStationaryHoldEngagesDragAndQuickDoubleTapPerformsDoubleClick() {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, defaultConfig(false, false, false));

        // Tap 1
        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 100, 100)), 1, 50);
        sched.advanceTo(120);
        sink.events.clear();
        sink.haptics.clear();

        // Tap 2 within 280ms, held stationary for 130ms -> engages drag via hold timer with haptic
        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 101, 101)), 1, 120);
        sched.nowMs = 120;
        sched.advanceBy(130);
        assertTrue(sink.events.contains("BTN_DOWN:" + MouseButtonPacket.BUTTON_LEFT));
        assertTrue(sink.haptics.contains(HapticType.DRAG_START));

        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 101, 101)), 1, 260);
        sink.assertAllButtonsAndKeysReleased();

        // Normal quick double-click (no drag haptic, two clean left clicks)
        sink.events.clear();
        sink.haptics.clear();
        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 1000);
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 100, 100)), 1, 1040);
        sched.nowMs = 1040;
        sched.advanceTo(1110);
        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 1110);
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 100, 100)), 1, 1150);
        sched.nowMs = 1150;
        sched.advanceBy(80);

        long leftDowns = sink.events.stream().filter(e -> e.equals("BTN_DOWN:" + MouseButtonPacket.BUTTON_LEFT)).count();
        long leftUps = sink.events.stream().filter(e -> e.equals("BTN_UP:" + MouseButtonPacket.BUTTON_LEFT)).count();
        assertEquals(2L, leftDowns);
        assertEquals(2L, leftUps);
        assertTrue("Quick normal double-click should not trigger drag haptic", sink.haptics.isEmpty());
        sink.assertAllButtonsAndKeysReleased();
    }

    @Test
    public void asymmetricPinchDoesNotFalseTriggerScrollAndOscSuppressionBlocksMultiTouch() {
        // 1. Asymmetric pinch: thumb fixed at 100dp, index moves from 140dp to 165dp (+25dp span, +12.5dp centroid)
        RecordingSink pinchSink = new RecordingSink();
        VirtualScheduler pinchSched = new VirtualScheduler();
        TrackpadGestureEngine pinchEngine = new TrackpadGestureEngine(pinchSink, pinchSched, defaultConfig(true, true, false));

        pinchEngine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        pinchEngine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 140, 100)), 2, 10);
        pinchEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 100, 100), p(1, 155, 100)), 2, 25);
        assertTrue("Halfway asymmetric pinch must not prematurely commit scroll",
                pinchSink.vScrolls.isEmpty() && pinchSink.hScrolls.isEmpty());
        pinchEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 100, 100), p(1, 165, 100)), 2, 40);
        assertTrue("Asymmetric pinch must commit to Cmd + '=' zoom",
                pinchSink.events.contains("KEY_DOWN:0xBB:M8"));
        assertTrue("Asymmetric pinch must emit zero scroll events",
                pinchSink.vScrolls.isEmpty() && pinchSink.hScrolls.isEmpty());
        pinchEngine.cancel();
        pinchSink.assertAllButtonsAndKeysReleased();

        // 2. suppressMultiTouch = true (OSC touched) suppresses 2-finger scroll/pinch & 3-finger gestures
        RecordingSink oscSink = new RecordingSink();
        VirtualScheduler oscSched = new VirtualScheduler();
        Config oscCfg = defaultConfig(true, true, false);
        oscCfg.suppressMultiTouch = true;
        TrackpadGestureEngine oscEngine = new TrackpadGestureEngine(oscSink, oscSched, oscCfg);

        oscEngine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        oscEngine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 140, 100)), 2, 10);
        oscEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 100, 140), p(1, 140, 140)), 2, 30);
        assertTrue("OSC multi-touch suppression must block 2-finger scrolling", oscSink.vScrolls.isEmpty());
        assertTrue("Primary finger movement still works while OSC suppresses multi-touch",
                oscSink.totalMouseMoveY() > 0);
    }

    @Test
    public void pendingTapReleaseIsFlushedBeforeThreeFingerDragSoButtonStaysHeld() {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, defaultConfig(true, true, true));

        // 1-finger tap leaves a 50ms pending tapReleaseRunnable (due at t=70ms)
        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 100, 100)), 1, 20);
        sched.nowMs = 20;
        assertEquals(Integer.valueOf(1), sink.buttonBalance.get(MouseButtonPacket.BUTTON_LEFT));

        // 20ms later (t=40ms), start a 3-finger drag before the 50ms tap release fires
        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 40);
        engine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 130, 100)), 2, 44);
        engine.onTouchEvent(Action.POINTER_DOWN, 2, ptrs(p(0, 100, 100), p(1, 130, 100), p(2, 160, 100)), 3, 48);
        engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 120, 100), p(1, 150, 100), p(2, 180, 100)), 3, 55);
        sched.nowMs = 55;

        // Pending tap UP must have flushed before drag DOWN; advancing 60ms must NOT release drag early!
        sched.advanceBy(60);
        assertTrue("3-finger drag must remain held after 50ms tap-release window passes", engine.hasHeldInput());
        assertEquals("BUTTON_LEFT must remain held (balance == 1) mid-drag",
                Integer.valueOf(1), sink.buttonBalance.get(MouseButtonPacket.BUTTON_LEFT));

        // Lifting fingers releases drag cleanly with balanced DOWN/UP count (2 DOWNs, 2 UPs)
        engine.onTouchEvent(Action.POINTER_UP, 2, ptrs(p(0, 120, 100), p(1, 150, 100), p(2, 180, 100)), 3, 125);
        engine.onTouchEvent(Action.POINTER_UP, 1, ptrs(p(0, 120, 100), p(1, 150, 100)), 2, 130);
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 120, 100)), 1, 135);
        assertFalse(engine.hasHeldInput());
        sink.assertAllButtonsAndKeysReleased();
        long downs = sink.events.stream().filter(e -> e.equals("BTN_DOWN:" + MouseButtonPacket.BUTTON_LEFT)).count();
        long ups = sink.events.stream().filter(e -> e.equals("BTN_UP:" + MouseButtonPacket.BUTTON_LEFT)).count();
        assertEquals(2L, downs);
        assertEquals(2L, ups);
    }

    @Test
    public void midGestureOscSuppressionCancelsActiveMultiFingerScrollPinchDragAndSwipeCleanly() {
        // 1. Active 2-finger scroll cancelled mid-gesture by OSC suppression -> no further scroll, no inertia
        RecordingSink scrollSink = new RecordingSink();
        VirtualScheduler scrollSched = new VirtualScheduler();
        TrackpadGestureEngine scrollEngine = new TrackpadGestureEngine(scrollSink, scrollSched, defaultConfig(true, true, false));

        scrollEngine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        scrollEngine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 140, 100)), 2, 10);
        scrollEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 100, 130), p(1, 140, 130)), 2, 26);
        int scrollCountBeforeSuppress = scrollSink.vScrolls.size();
        assertTrue(scrollCountBeforeSuppress > 0);

        scrollEngine.setSuppressMultiTouch(true);
        scrollEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 100, 170), p(1, 140, 170)), 2, 42);
        scrollEngine.onTouchEvent(Action.POINTER_UP, 1, ptrs(p(0, 100, 170), p(1, 140, 170)), 2, 50);
        scrollEngine.onTouchEvent(Action.UP, 0, ptrs(p(0, 100, 170)), 1, 58);

        assertEquals("Suppressed 2-finger scroll must emit no further scroll events",
                scrollCountBeforeSuppress, scrollSink.vScrolls.size());
        assertFalse("Suppressed 2-finger scroll must not start inertia", scrollEngine.isInertiaActive());
        scrollSink.assertAllButtonsAndKeysReleased();

        // 2. Active 2-finger pinch cancelled mid-gesture -> held modifier released immediately
        RecordingSink pinchSink = new RecordingSink();
        VirtualScheduler pinchSched = new VirtualScheduler();
        TrackpadGestureEngine pinchEngine = new TrackpadGestureEngine(pinchSink, pinchSched, defaultConfig(false, false, false));

        pinchEngine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        pinchEngine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 150, 100)), 2, 10);
        pinchEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 88, 100), p(1, 162, 100)), 2, 30);
        assertTrue("Expected Ctrl held during Windows pinch", pinchEngine.hasHeldInput());

        pinchEngine.setSuppressMultiTouch(true);
        assertFalse("Mid-gesture OSC suppression must release held pinch modifier immediately", pinchEngine.hasHeldInput());
        pinchSink.assertAllButtonsAndKeysReleased();
        int scrollsAfterSuppress = pinchSink.vScrolls.size();
        pinchEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 60, 100), p(1, 190, 100)), 2, 50);
        assertEquals("Suppressed pinch must emit no further zoom events", scrollsAfterSuppress, pinchSink.vScrolls.size());

        // 3. Active 3-finger drag cancelled mid-gesture -> BUTTON_LEFT released immediately
        RecordingSink dragSink = new RecordingSink();
        VirtualScheduler dragSched = new VirtualScheduler();
        TrackpadGestureEngine dragEngine = new TrackpadGestureEngine(dragSink, dragSched, defaultConfig(true, true, true));

        dragEngine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        dragEngine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 130, 100)), 2, 10);
        dragEngine.onTouchEvent(Action.POINTER_DOWN, 2, ptrs(p(0, 100, 100), p(1, 130, 100), p(2, 160, 100)), 3, 20);
        dragEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 120, 100), p(1, 150, 100), p(2, 180, 100)), 3, 40);
        assertTrue("Expected BUTTON_LEFT held during 3-finger drag", dragEngine.hasHeldInput());

        dragEngine.setSuppressMultiTouch(true);
        assertFalse("Mid-gesture OSC suppression must release 3-finger drag BUTTON_LEFT immediately", dragEngine.hasHeldInput());
        dragSink.assertAllButtonsAndKeysReleased();
        int movesAfterSuppress = dragSink.mouseMoves.size();
        dragEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 160, 100), p(1, 190, 100), p(2, 220, 100)), 3, 60);
        assertEquals("Suppressed 3-finger drag must emit no further cursor moves", movesAfterSuppress, dragSink.mouseMoves.size());

        // 4. Undecided 3-finger swipe cancelled mid-gesture via updateConfig -> never fires shortcut
        RecordingSink swipeSink = new RecordingSink();
        VirtualScheduler swipeSched = new VirtualScheduler();
        Config swipeCfg = defaultConfig(true, true, false);
        TrackpadGestureEngine swipeEngine = new TrackpadGestureEngine(swipeSink, swipeSched, swipeCfg);

        swipeEngine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        swipeEngine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 130, 100)), 2, 10);
        swipeEngine.onTouchEvent(Action.POINTER_DOWN, 2, ptrs(p(0, 100, 100), p(1, 130, 100), p(2, 160, 100)), 3, 20);
        swipeCfg.suppressMultiTouch = true;
        swipeEngine.updateConfig(swipeCfg);
        swipeEngine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 170, 100), p(1, 200, 100), p(2, 230, 100)), 3, 50);
        assertTrue("Suppressed 3-finger swipe must not emit system gesture keys", swipeSink.events.isEmpty());
        swipeSink.assertAllButtonsAndKeysReleased();
    }

    @Test
    public void subSlopJitterBeforeLongPressDragDoesNotCauseInitialCursorJump() {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, defaultConfig(false, false, false));

        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        // Sub-slop drift of +8dp (inside 10dp deadzone)
        engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 108, 100)), 1, 100);
        sched.nowMs = 100;
        // Cross 380ms long-press drag threshold
        sched.advanceTo(390);
        assertTrue(sink.events.contains("BTN_DOWN:" + MouseButtonPacket.BUTTON_LEFT));

        // First move after drag engages is only +1dp (from 108 -> 109), NOT +9dp from downX=100!
        engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 109, 100)), 1, 410);
        assertTrue("Initial drag move must reflect only the 1dp incremental delta (got " + sink.totalMouseMoveX() + ")",
                sink.totalMouseMoveX() <= 3);

        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, 109, 100)), 1, 430);
        sink.assertAllButtonsAndKeysReleased();
    }

    private static int measureSingleFingerMoveTravelX(float pointerSpeed) {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        Config cfg = defaultConfig(true, true, true);
        cfg.pointerSpeed = pointerSpeed;
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, cfg);

        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        float x = 100f;
        long t = 0L;
        for (int i = 1; i <= 10; i++) {
            x += 8f;
            t += 16L;
            engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, x, 100)), 1, t);
        }
        engine.onTouchEvent(Action.UP, 0, ptrs(p(0, x, 100)), 1, t + 16L);
        sink.assertAllButtonsAndKeysReleased();
        return sink.totalMouseMoveX();
    }

    private static int measureThreeFingerDragTravelX(float pointerSpeed) {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        Config cfg = defaultConfig(true, true, true);
        cfg.pointerSpeed = pointerSpeed;
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, cfg);

        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        engine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 130, 100)), 2, 10);
        engine.onTouchEvent(Action.POINTER_DOWN, 2, ptrs(p(0, 100, 100), p(1, 130, 100), p(2, 160, 100)), 3, 20);
        float dx = 0f;
        long t = 20L;
        for (int i = 1; i <= 6; i++) {
            dx += 10f;
            t += 16L;
            engine.onTouchEvent(Action.MOVE, 0,
                    ptrs(p(0, 100 + dx, 100), p(1, 130 + dx, 100), p(2, 160 + dx, 100)),
                    3, t);
        }
        engine.cancel();
        sink.assertAllButtonsAndKeysReleased();
        return sink.totalMouseMoveX();
    }

    private static int measureTwoFingerScrollTotalV(float pointerSpeed) {
        RecordingSink sink = new RecordingSink();
        VirtualScheduler sched = new VirtualScheduler();
        Config cfg = defaultConfig(true, true, true);
        cfg.pointerSpeed = pointerSpeed;
        TrackpadGestureEngine engine = new TrackpadGestureEngine(sink, sched, cfg);

        engine.onTouchEvent(Action.DOWN, 0, ptrs(p(0, 100, 100)), 1, 0);
        engine.onTouchEvent(Action.POINTER_DOWN, 1, ptrs(p(0, 100, 100), p(1, 140, 100)), 2, 10);
        float dy = 0f;
        long t = 10L;
        for (int i = 1; i <= 5; i++) {
            dy += 12f;
            t += 16L;
            engine.onTouchEvent(Action.MOVE, 0, ptrs(p(0, 100, 100 + dy), p(1, 140, 100 + dy)), 2, t);
        }
        engine.cancel();
        return sink.totalVScroll();
    }

    @Test
    public void pointerSpeedScalesSingleFingerAndThreeFingerDragDisplacementWithoutAffectingScroll() {
        int move1x = measureSingleFingerMoveTravelX(1.0f);
        int move2x = measureSingleFingerMoveTravelX(2.0f);
        int moveHalf = measureSingleFingerMoveTravelX(0.5f);

        assertTrue("1.0x move should emit substantial displacement", move1x > 50);
        assertEquals(2.0, (double) move2x / (double) move1x, 0.08);
        assertEquals(0.5, (double) moveHalf / (double) move1x, 0.08);

        int drag1x = measureThreeFingerDragTravelX(1.0f);
        int drag2x = measureThreeFingerDragTravelX(2.0f);
        int dragHalf = measureThreeFingerDragTravelX(0.5f);

        assertTrue("1.0x 3-finger drag should emit substantial displacement", drag1x > 30);
        assertEquals(2.0, (double) drag2x / (double) drag1x, 0.08);
        assertEquals(0.5, (double) dragHalf / (double) drag1x, 0.08);

        int scroll1x = measureTwoFingerScrollTotalV(1.0f);
        int scroll2x = measureTwoFingerScrollTotalV(2.0f);
        int scrollHalf = measureTwoFingerScrollTotalV(0.5f);
        assertTrue("Expected non-zero 2-finger scroll", scroll1x != 0);
        assertEquals("2.0x pointer speed must not affect scroll speed", scroll1x, scroll2x);
        assertEquals("0.5x pointer speed must not affect scroll speed", scroll1x, scrollHalf);
    }
}
