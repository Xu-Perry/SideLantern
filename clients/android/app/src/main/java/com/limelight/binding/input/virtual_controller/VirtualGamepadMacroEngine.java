package com.limelight.binding.input.virtual_controller;

import com.limelight.nvstream.input.ControllerPacket;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * Pure JVM-testable virtual gamepad macro execution engine with:
 * - Injectable {@link Scheduler} (zero Android framework dependency)
 * - Ref-counted token merging across concurrent macros and native virtual controller inputs
 * - Chord mode with optional modifier-lead press/release staging and minimum primary hold floor
 * - Multi-step Sequence mode supporting combo steps, repeat-while-held looping, and clean re-tap interruption
 * - {@link #cancelAll()} guarantee leaving zero pending callbacks or stuck buttons/triggers
 */
public final class VirtualGamepadMacroEngine {
    /**
     * Minimum hold duration (ms) guaranteed for chord primaries (and no-lead chords) so quick taps
     * (~3-4 frames at 60 fps) never drop before a game polls controller state.
     */
    public static final long CHORD_MIN_PRIMARY_HOLD_MS = 60L;

    public interface Cancellable {
        void cancel();
    }

    public interface Scheduler {
        Cancellable schedule(long delayMs, Runnable task);
        long nowMs();
    }

    public interface OutputListener {
        /**
         * Invoked whenever merged gamepad button/trigger output changes.
         *
         * @param inputMap     merged {@link ControllerPacket} button bitmask
         * @param leftTrigger  merged left trigger value in [0, 255]
         * @param rightTrigger merged right trigger value in [0, 255]
         */
        void onOutputChanged(short inputMap, int leftTrigger, int rightTrigger);
    }

    public interface MacroStateListener {
        /**
         * Invoked when a macro's visual active state changes (pressed chord or running sequence).
         */
        void onMacroActiveChanged(String macroId, boolean active);
    }

    private final Scheduler scheduler;
    private final OutputListener outputListener;
    private MacroStateListener stateListener;

    private boolean swapABXY = false;

    private short nativeInputMap = 0;
    private int nativeLeftTrigger = 0;
    private int nativeRightTrigger = 0;

    private short lastEmittedInputMap = 0;
    private int lastEmittedLeftTrigger = 0;
    private int lastEmittedRightTrigger = 0;

    private final Map<String, Integer> macroTokenRefCounts = new HashMap<>();
    private final Map<String, ActiveRun> activeRuns = new HashMap<>();

    public VirtualGamepadMacroEngine(Scheduler scheduler, OutputListener outputListener) {
        if (scheduler == null) {
            throw new IllegalArgumentException("scheduler must not be null");
        }
        this.scheduler = scheduler;
        this.outputListener = outputListener;
    }

    public void setMacroStateListener(MacroStateListener listener) {
        this.stateListener = listener;
    }

    public void setSwapABXY(boolean swapABXY) {
        if (this.swapABXY != swapABXY) {
            this.swapABXY = swapABXY;
            emitIfChanged();
        }
    }

    public boolean isSwapABXY() {
        return swapABXY;
    }

    // ---- Native state merging ----

    /**
     * Updates the native virtual controller's current button/trigger snapshot without firing
     * {@link OutputListener} (used inside {@link VirtualController#sendControllerInputContext()}
     * to avoid recursion).
     */
    public void updateNativeInputStateQuietly(short inputMap, int leftTrigger, int rightTrigger) {
        this.nativeInputMap = inputMap;
        this.nativeLeftTrigger = clampTrigger(leftTrigger);
        this.nativeRightTrigger = clampTrigger(rightTrigger);
        this.lastEmittedInputMap = getMergedInputMap();
        this.lastEmittedLeftTrigger = getMergedLeftTrigger();
        this.lastEmittedRightTrigger = getMergedRightTrigger();
    }

    /**
     * Updates the native virtual controller's button/trigger snapshot and notifies
     * {@link OutputListener} if the merged output changed.
     */
    public void setNativeInputState(short inputMap, int leftTrigger, int rightTrigger) {
        this.nativeInputMap = inputMap;
        this.nativeLeftTrigger = clampTrigger(leftTrigger);
        this.nativeRightTrigger = clampTrigger(rightTrigger);
        emitIfChanged();
    }

    /**
     * Convenience helper for setting or clearing a single canonical native token (respecting
     * {@link #isSwapABXY()}) and emitting merged output if changed.
     */
    public void setNativeTokenPressed(String token, boolean pressed) {
        String norm = VirtualGamepadMacroButton.normalizeToken(token);
        if (norm == null) {
            return;
        }
        if (VirtualGamepadMacroButton.TOKEN_L2.equals(norm)) {
            this.nativeLeftTrigger = pressed ? 255 : 0;
        } else if (VirtualGamepadMacroButton.TOKEN_R2.equals(norm)) {
            this.nativeRightTrigger = pressed ? 255 : 0;
        } else {
            int flag = tokenToButtonFlag(norm);
            if (flag != 0) {
                if (pressed) {
                    this.nativeInputMap = (short) (this.nativeInputMap | flag);
                } else {
                    this.nativeInputMap = (short) (this.nativeInputMap & ~flag);
                }
            }
        }
        emitIfChanged();
    }

    // ---- Macro press / release / cancel ----

    public void onMacroPress(VirtualGamepadMacroButton macro) {
        if (macro == null || macro.id == null) {
            return;
        }
        if (macro.isSequenceMode()) {
            startSequenceMacro(macro);
        } else {
            startChordMacro(macro);
        }
    }

    public void onMacroRelease(String macroId) {
        if (macroId == null) {
            return;
        }
        ActiveRun run = activeRuns.get(macroId);
        if (run == null) {
            return;
        }
        if (run instanceof ChordRun) {
            releaseChordRun((ChordRun) run);
        } else if (run instanceof SequenceRun) {
            releaseSequenceRun((SequenceRun) run);
        }
    }

    public void cancelMacro(String macroId) {
        if (macroId == null) {
            return;
        }
        ActiveRun run = activeRuns.remove(macroId);
        if (run == null) {
            return;
        }
        boolean wasActive = run.visuallyActive;
        run.cancelAndReleaseAll();
        if (wasActive) {
            notifyMacroActive(macroId, false);
        }
        emitIfChanged();
    }

    /**
     * Cancels all pending scheduled callbacks and releases every macro-held button and trigger
     * immediately. Native inputs remain intact unless cleared separately.
     */
    public void cancelAll() {
        List<ActiveRun> runs = new ArrayList<>(activeRuns.values());
        activeRuns.clear();
        for (int i = 0; i < runs.size(); i++) {
            ActiveRun run = runs.get(i);
            boolean wasActive = run.visuallyActive;
            run.cancelAndReleaseAll();
            if (wasActive) {
                notifyMacroActive(run.macroId, false);
            }
        }
        macroTokenRefCounts.clear();
        emitIfChanged();
    }

    // ---- State inspection ----

    public short getMacroInputMap() {
        int map = 0;
        for (Map.Entry<String, Integer> entry : macroTokenRefCounts.entrySet()) {
            if (entry.getValue() != null && entry.getValue() > 0) {
                map |= tokenToButtonFlag(entry.getKey());
            }
        }
        return (short) map;
    }

    public int getMacroLeftTrigger() {
        return getTokenRefCount(VirtualGamepadMacroButton.TOKEN_L2) > 0 ? 255 : 0;
    }

    public int getMacroRightTrigger() {
        return getTokenRefCount(VirtualGamepadMacroButton.TOKEN_R2) > 0 ? 255 : 0;
    }

    public boolean hasMacroOutput() {
        return getMacroInputMap() != 0 || getMacroLeftTrigger() != 0 || getMacroRightTrigger() != 0;
    }

    public short getMergedInputMap() {
        return (short) (nativeInputMap | getMacroInputMap());
    }

    public int getMergedLeftTrigger() {
        return Math.max(nativeLeftTrigger, getMacroLeftTrigger());
    }

    public int getMergedRightTrigger() {
        return Math.max(nativeRightTrigger, getMacroRightTrigger());
    }

    public boolean isMacroActive(String macroId) {
        if (macroId == null) {
            return false;
        }
        ActiveRun run = activeRuns.get(macroId);
        return run != null && run.visuallyActive;
    }

    public boolean hasActiveMacros() {
        return !activeRuns.isEmpty();
    }

    public int getTokenRefCount(String token) {
        String norm = VirtualGamepadMacroButton.normalizeToken(token);
        if (norm == null) {
            return 0;
        }
        Integer count = macroTokenRefCounts.get(norm);
        return count != null ? count : 0;
    }

    public int tokenToButtonFlag(String token) {
        if (token == null) {
            return 0;
        }
        switch (token) {
            case VirtualGamepadMacroButton.TOKEN_A:
                return swapABXY ? ControllerPacket.B_FLAG : ControllerPacket.A_FLAG;
            case VirtualGamepadMacroButton.TOKEN_B:
                return swapABXY ? ControllerPacket.A_FLAG : ControllerPacket.B_FLAG;
            case VirtualGamepadMacroButton.TOKEN_X:
                return swapABXY ? ControllerPacket.Y_FLAG : ControllerPacket.X_FLAG;
            case VirtualGamepadMacroButton.TOKEN_Y:
                return swapABXY ? ControllerPacket.X_FLAG : ControllerPacket.Y_FLAG;
            case VirtualGamepadMacroButton.TOKEN_L1:
                return ControllerPacket.LB_FLAG;
            case VirtualGamepadMacroButton.TOKEN_R1:
                return ControllerPacket.RB_FLAG;
            case VirtualGamepadMacroButton.TOKEN_L3:
                return ControllerPacket.LS_CLK_FLAG;
            case VirtualGamepadMacroButton.TOKEN_R3:
                return ControllerPacket.RS_CLK_FLAG;
            case VirtualGamepadMacroButton.TOKEN_START:
                return ControllerPacket.PLAY_FLAG;
            case VirtualGamepadMacroButton.TOKEN_SELECT:
                return ControllerPacket.BACK_FLAG;
            case VirtualGamepadMacroButton.TOKEN_GUIDE:
                return ControllerPacket.SPECIAL_BUTTON_FLAG;
            case VirtualGamepadMacroButton.TOKEN_DPAD_UP:
                return ControllerPacket.UP_FLAG;
            case VirtualGamepadMacroButton.TOKEN_DPAD_DOWN:
                return ControllerPacket.DOWN_FLAG;
            case VirtualGamepadMacroButton.TOKEN_DPAD_LEFT:
                return ControllerPacket.LEFT_FLAG;
            case VirtualGamepadMacroButton.TOKEN_DPAD_RIGHT:
                return ControllerPacket.RIGHT_FLAG;
            default:
                return 0;
        }
    }

    // ---- Chord execution ----

    private void startChordMacro(VirtualGamepadMacroButton macro) {
        List<String> sanitized = VirtualGamepadMacroButton.sanitizeTokens(macro.chordInputs);
        if (sanitized.isEmpty()) {
            return;
        }

        List<String> modifiers = new ArrayList<>();
        List<String> primaries = new ArrayList<>();
        partitionTokens(sanitized, modifiers, primaries);

        int leadMs = VirtualGamepadMacroButton.clampModifierLeadMs(macro.modifierLeadMs);
        boolean useLead = leadMs > 0 && !modifiers.isEmpty() && !primaries.isEmpty();

        // Inspect any lingering run before canceling so rapid re-taps during the modifier-release
        // tail keep modifiers continuously held (zero release flicker) and press primaries immediately.
        ActiveRun previous = activeRuns.remove(macro.id);
        boolean canSkipModifierLead = false;
        if (useLead && previous instanceof ChordRun) {
            ChordRun prevChord = (ChordRun) previous;
            if (prevChord.inModifierReleaseTail) {
                canSkipModifierLead = true;
                for (int i = 0; i < modifiers.size(); i++) {
                    String mod = modifiers.get(i);
                    if (!prevChord.heldTokens.contains(mod) && getTokenRefCount(mod) <= 0) {
                        canSkipModifierLead = false;
                        break;
                    }
                }
            }
        }
        if (previous != null) {
            previous.cancelAndReleaseAll();
        }

        final ChordRun run = new ChordRun(macro.id, modifiers, primaries, leadMs, useLead);
        run.visuallyActive = true;
        activeRuns.put(macro.id, run);
        notifyMacroActive(macro.id, true);

        if (!useLead || canSkipModifierLead) {
            run.primariesPressed = true;
            run.primariesPressedAtMs = scheduler.nowMs();
            run.acquire(sanitized);
            emitIfChanged();
        } else {
            run.acquire(modifiers);
            emitIfChanged();
            run.waitingForPrimaryPress = true;
            run.scheduleNext(leadMs, new Runnable() {
                @Override
                public void run() {
                    run.waitingForPrimaryPress = false;
                    if (run.cancelled || activeRuns.get(run.macroId) != run) {
                        return;
                    }
                    run.primariesPressed = true;
                    run.primariesPressedAtMs = scheduler.nowMs();
                    run.acquire(run.primaries);
                    emitIfChanged();
                    if (run.releasePending) {
                        scheduleDeferredChordRelease(run, CHORD_MIN_PRIMARY_HOLD_MS);
                    }
                }
            });
        }
    }

    private void releaseChordRun(final ChordRun run) {
        if (run.releasePending) {
            return;
        }
        run.buttonHeld = false;
        run.releasePending = true;
        if (run.visuallyActive) {
            run.visuallyActive = false;
            notifyMacroActive(run.macroId, false);
        }

        if (run.waitingForPrimaryPress || !run.primariesPressed) {
            // Quick tap (< modifierLeadMs): keep the pending primary press timer alive so
            // primaries still fire and hold for CHORD_MIN_PRIMARY_HOLD_MS before releasing.
            return;
        }

        long elapsedMs = Math.max(0L, scheduler.nowMs() - run.primariesPressedAtMs);
        long remainingHoldMs = Math.max(0L, CHORD_MIN_PRIMARY_HOLD_MS - elapsedMs);
        if (remainingHoldMs > 0L) {
            scheduleDeferredChordRelease(run, remainingHoldMs);
        } else {
            finishChordPrimaryRelease(run);
        }
    }

    private void scheduleDeferredChordRelease(final ChordRun run, long delayMs) {
        run.scheduleNext(delayMs, new Runnable() {
            @Override
            public void run() {
                if (run.cancelled || activeRuns.get(run.macroId) != run) {
                    return;
                }
                finishChordPrimaryRelease(run);
            }
        });
    }

    private void finishChordPrimaryRelease(final ChordRun run) {
        if (run.cancelled || activeRuns.get(run.macroId) != run) {
            return;
        }
        if (run.useLead) {
            // Release primaries now, then release modifiers after modifierLeadMs.
            run.release(run.primaries);
            run.inModifierReleaseTail = true;
            emitIfChanged();
            run.scheduleNext(run.modifierLeadMs, new Runnable() {
                @Override
                public void run() {
                    run.inModifierReleaseTail = false;
                    if (run.cancelled) {
                        return;
                    }
                    run.releaseAll();
                    if (activeRuns.get(run.macroId) == run) {
                        activeRuns.remove(run.macroId);
                    }
                    emitIfChanged();
                }
            });
        } else {
            run.inModifierReleaseTail = false;
            run.releaseAll();
            if (activeRuns.get(run.macroId) == run) {
                activeRuns.remove(run.macroId);
            }
            emitIfChanged();
        }
    }

    // ---- Sequence execution ----

    private void startSequenceMacro(VirtualGamepadMacroButton macro) {
        // Re-tapping an active sequence macro interrupts and stops it cleanly without restarting
        // (Spec §4.3 / iOS parity).
        ActiveRun previous = activeRuns.remove(macro.id);
        if (previous != null) {
            boolean wasActive = previous.visuallyActive;
            previous.cancelAndReleaseAll();
            if (wasActive) {
                notifyMacroActive(macro.id, false);
            }
            emitIfChanged();
            return;
        }

        List<VirtualGamepadMacroButton.Step> snapshot = new ArrayList<>();
        for (int i = 0; i < macro.steps.size() && snapshot.size() < VirtualGamepadMacroButton.MAX_STEPS; i++) {
            VirtualGamepadMacroButton.Step step = macro.steps.get(i);
            if (step != null && step.inputs != null && !step.inputs.isEmpty()) {
                snapshot.add(step.copy());
            }
        }
        if (snapshot.isEmpty()) {
            return;
        }

        int leadMs = VirtualGamepadMacroButton.clampModifierLeadMs(macro.modifierLeadMs);
        SequenceRun run = new SequenceRun(macro.id, snapshot, leadMs, macro.repeatWhileHeld);
        run.visuallyActive = true;
        activeRuns.put(macro.id, run);
        notifyMacroActive(macro.id, true);

        runSequenceStep(run, 0);
    }

    private void runSequenceStep(final SequenceRun run, final int stepIndex) {
        if (run.cancelled) {
            return;
        }
        if (stepIndex >= run.steps.size()) {
            completeSequenceRun(run);
            return;
        }

        final VirtualGamepadMacroButton.Step step = run.steps.get(stepIndex);
        final int holdMs = VirtualGamepadMacroButton.clampHoldMs(step.holdMs);
        final int delayAfterMs = VirtualGamepadMacroButton.clampDelayAfterMs(step.delayAfterMs);

        final List<String> modifiers = new ArrayList<>();
        final List<String> primaries = new ArrayList<>();
        partitionTokens(step.inputs, modifiers, primaries);
        boolean useLead = run.modifierLeadMs > 0 && !modifiers.isEmpty() && !primaries.isEmpty();

        if (useLead) {
            run.acquire(modifiers);
            emitIfChanged();
            run.scheduleNext(run.modifierLeadMs, new Runnable() {
                @Override
                public void run() {
                    if (run.cancelled) {
                        return;
                    }
                    run.acquire(primaries);
                    emitIfChanged();
                    run.scheduleNext(holdMs, new Runnable() {
                        @Override
                        public void run() {
                            if (run.cancelled) {
                                return;
                            }
                            run.release(primaries);
                            emitIfChanged();
                            run.scheduleNext(run.modifierLeadMs, new Runnable() {
                                @Override
                                public void run() {
                                    if (run.cancelled) {
                                        return;
                                    }
                                    run.release(modifiers);
                                    emitIfChanged();
                                    advanceAfterSequenceStep(run, stepIndex, delayAfterMs);
                                }
                            });
                        }
                    });
                }
            });
        } else {
            if (!step.inputs.isEmpty()) {
                run.acquire(step.inputs);
                emitIfChanged();
            }
            run.scheduleNext(holdMs, new Runnable() {
                @Override
                public void run() {
                    if (run.cancelled) {
                        return;
                    }
                    if (!step.inputs.isEmpty()) {
                        run.release(step.inputs);
                        emitIfChanged();
                    }
                    advanceAfterSequenceStep(run, stepIndex, delayAfterMs);
                }
            });
        }
    }

    private void advanceAfterSequenceStep(final SequenceRun run, final int stepIndex, int delayAfterMs) {
        if (run.cancelled) {
            return;
        }
        if (run.repeatWhileHeld && !run.buttonHeld) {
            completeSequenceRun(run);
            return;
        }
        final boolean hasNextStep = (stepIndex + 1) < run.steps.size();
        if (hasNextStep) {
            if (delayAfterMs <= 0) {
                runSequenceStep(run, stepIndex + 1);
            } else {
                run.waitingInDelayAfter = true;
                run.scheduleNext(delayAfterMs, new Runnable() {
                    @Override
                    public void run() {
                        run.waitingInDelayAfter = false;
                        if (run.cancelled) {
                            return;
                        }
                        if (run.repeatWhileHeld && !run.buttonHeld) {
                            completeSequenceRun(run);
                            return;
                        }
                        runSequenceStep(run, stepIndex + 1);
                    }
                });
            }
            return;
        }

        // End of sequence
        if (run.repeatWhileHeld && run.buttonHeld) {
            run.waitingInDelayAfter = true;
            run.scheduleNext(delayAfterMs, new Runnable() {
                @Override
                public void run() {
                    run.waitingInDelayAfter = false;
                    if (run.cancelled) {
                        return;
                    }
                    if (run.repeatWhileHeld && run.buttonHeld) {
                        runSequenceStep(run, 0);
                    } else {
                        completeSequenceRun(run);
                    }
                }
            });
        } else {
            completeSequenceRun(run);
        }
    }

    private void releaseSequenceRun(SequenceRun run) {
        run.buttonHeld = false;
        if (run.repeatWhileHeld && run.waitingInDelayAfter) {
            run.waitingInDelayAfter = false;
            run.cancelTimerOnly();
            completeSequenceRun(run);
        }
    }

    private void completeSequenceRun(SequenceRun run) {
        run.waitingInDelayAfter = false;
        run.cancelTimerOnly();
        run.releaseAll();
        if (activeRuns.get(run.macroId) == run) {
            activeRuns.remove(run.macroId);
        }
        if (run.visuallyActive) {
            run.visuallyActive = false;
            notifyMacroActive(run.macroId, false);
        }
        emitIfChanged();
    }

    // ---- Internal ref-counting & emission helpers ----

    private void incrementTokenRef(String token) {
        Integer cur = macroTokenRefCounts.get(token);
        macroTokenRefCounts.put(token, cur != null ? cur + 1 : 1);
    }

    private void decrementTokenRef(String token) {
        Integer cur = macroTokenRefCounts.get(token);
        if (cur == null || cur <= 1) {
            macroTokenRefCounts.remove(token);
        } else {
            macroTokenRefCounts.put(token, cur - 1);
        }
    }

    private void emitIfChanged() {
        short mergedMap = getMergedInputMap();
        int mergedLt = getMergedLeftTrigger();
        int mergedRt = getMergedRightTrigger();
        if (mergedMap != lastEmittedInputMap
                || mergedLt != lastEmittedLeftTrigger
                || mergedRt != lastEmittedRightTrigger) {
            lastEmittedInputMap = mergedMap;
            lastEmittedLeftTrigger = mergedLt;
            lastEmittedRightTrigger = mergedRt;
            if (outputListener != null) {
                outputListener.onOutputChanged(mergedMap, mergedLt, mergedRt);
            }
        }
    }

    private void notifyMacroActive(String macroId, boolean active) {
        if (stateListener != null) {
            stateListener.onMacroActiveChanged(macroId, active);
        }
    }

    private static void partitionTokens(List<String> source, List<String> modifiers, List<String> primaries) {
        for (int i = 0; i < source.size(); i++) {
            String token = source.get(i);
            if (VirtualGamepadMacroButton.isModifierToken(token)) {
                modifiers.add(token);
            } else {
                primaries.add(token);
            }
        }
    }

    private static int clampTrigger(int value) {
        return Math.max(0, Math.min(255, value));
    }

    // ---- Run state models ----

    private abstract class ActiveRun {
        final String macroId;
        final Set<String> heldTokens = new LinkedHashSet<>();
        boolean buttonHeld = true;
        boolean visuallyActive = false;
        boolean cancelled = false;
        Cancellable pendingTask = null;

        ActiveRun(String macroId) {
            this.macroId = macroId;
        }

        void acquire(List<String> tokens) {
            for (int i = 0; i < tokens.size(); i++) {
                String t = tokens.get(i);
                if (heldTokens.add(t)) {
                    incrementTokenRef(t);
                }
            }
        }

        void release(List<String> tokens) {
            for (int i = 0; i < tokens.size(); i++) {
                String t = tokens.get(i);
                if (heldTokens.remove(t)) {
                    decrementTokenRef(t);
                }
            }
        }

        void releaseAll() {
            if (heldTokens.isEmpty()) {
                return;
            }
            for (String t : heldTokens) {
                decrementTokenRef(t);
            }
            heldTokens.clear();
        }

        void scheduleNext(long delayMs, final Runnable task) {
            cancelTimerOnly();
            final long safeDelay = Math.max(0L, delayMs);
            final Cancellable[] holder = new Cancellable[1];
            final boolean[] executed = new boolean[1];
            holder[0] = scheduler.schedule(safeDelay, new Runnable() {
                @Override
                public void run() {
                    executed[0] = true;
                    if (pendingTask == holder[0]) {
                        pendingTask = null;
                    }
                    if (!cancelled) {
                        task.run();
                    }
                }
            });
            if (!executed[0] && !cancelled) {
                pendingTask = holder[0];
            }
        }

        void cancelTimerOnly() {
            if (pendingTask != null) {
                Cancellable toCancel = pendingTask;
                pendingTask = null;
                toCancel.cancel();
            }
        }

        void cancelAndReleaseAll() {
            cancelled = true;
            visuallyActive = false;
            buttonHeld = false;
            cancelTimerOnly();
            releaseAll();
        }
    }

    private final class ChordRun extends ActiveRun {
        final List<String> modifiers;
        final List<String> primaries;
        final int modifierLeadMs;
        final boolean useLead;
        boolean waitingForPrimaryPress = false;
        boolean primariesPressed = false;
        long primariesPressedAtMs = 0L;
        boolean releasePending = false;
        boolean inModifierReleaseTail = false;

        ChordRun(
                String macroId,
                List<String> modifiers,
                List<String> primaries,
                int modifierLeadMs,
                boolean useLead) {
            super(macroId);
            this.modifiers = modifiers;
            this.primaries = primaries;
            this.modifierLeadMs = modifierLeadMs;
            this.useLead = useLead;
        }

        @Override
        void cancelAndReleaseAll() {
            inModifierReleaseTail = false;
            super.cancelAndReleaseAll();
        }
    }

    private final class SequenceRun extends ActiveRun {
        final List<VirtualGamepadMacroButton.Step> steps;
        final int modifierLeadMs;
        final boolean repeatWhileHeld;
        boolean waitingInDelayAfter = false;

        SequenceRun(
                String macroId,
                List<VirtualGamepadMacroButton.Step> steps,
                int modifierLeadMs,
                boolean repeatWhileHeld) {
            super(macroId);
            this.steps = steps;
            this.modifierLeadMs = modifierLeadMs;
            this.repeatWhileHeld = repeatWhileHeld;
        }
    }
}
