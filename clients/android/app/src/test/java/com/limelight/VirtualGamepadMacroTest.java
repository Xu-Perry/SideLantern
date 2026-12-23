package com.limelight;

import com.limelight.binding.input.virtual_controller.VirtualControllerElement;
import com.limelight.binding.input.virtual_controller.VirtualControllerZoneHelper;
import com.limelight.binding.input.virtual_controller.VirtualGamepadElementLayout;
import com.limelight.binding.input.virtual_controller.VirtualGamepadLayoutDocument;
import com.limelight.binding.input.virtual_controller.VirtualGamepadLayoutProfile;
import com.limelight.binding.input.virtual_controller.VirtualGamepadLayoutStore;
import com.limelight.binding.input.virtual_controller.VirtualGamepadMacroButton;
import com.limelight.binding.input.virtual_controller.VirtualGamepadMacroEngine;
import com.limelight.nvstream.input.ControllerPacket;

import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.PriorityQueue;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class VirtualGamepadMacroTest {

    // ---- Deterministic fake clock / scheduler for pure-JVM engine tests ----

    private static final class FakeScheduler implements VirtualGamepadMacroEngine.Scheduler {
        private static final class ScheduledTask implements Comparable<ScheduledTask>, VirtualGamepadMacroEngine.Cancellable {
            final long runAtMs;
            final long seq;
            final Runnable runnable;
            boolean cancelled = false;

            ScheduledTask(long runAtMs, long seq, Runnable runnable) {
                this.runAtMs = runAtMs;
                this.seq = seq;
                this.runnable = runnable;
            }

            @Override
            public void cancel() {
                cancelled = true;
            }

            @Override
            public int compareTo(ScheduledTask other) {
                int cmp = Long.compare(this.runAtMs, other.runAtMs);
                return cmp != 0 ? cmp : Long.compare(this.seq, other.seq);
            }
        }

        private long nowMs = 0;
        private long nextSeq = 0;
        private final PriorityQueue<ScheduledTask> queue = new PriorityQueue<>();

        long now() {
            return nowMs;
        }

        @Override
        public long nowMs() {
            return nowMs;
        }

        int pendingCount() {
            int count = 0;
            for (ScheduledTask t : queue) {
                if (!t.cancelled) {
                    count++;
                }
            }
            return count;
        }

        @Override
        public VirtualGamepadMacroEngine.Cancellable schedule(long delayMs, Runnable task) {
            ScheduledTask item = new ScheduledTask(nowMs + Math.max(0L, delayMs), nextSeq++, task);
            queue.add(item);
            return item;
        }

        void advanceBy(long deltaMs) {
            long target = nowMs + Math.max(0L, deltaMs);
            while (!queue.isEmpty() && queue.peek().runAtMs <= target) {
                ScheduledTask next = queue.poll();
                if (next.cancelled) {
                    continue;
                }
                nowMs = next.runAtMs;
                next.runnable.run();
            }
            nowMs = target;
        }
    }

    private static final class OutputEvent {
        final long timeMs;
        final short inputMap;
        final int leftTrigger;
        final int rightTrigger;

        OutputEvent(long timeMs, short inputMap, int leftTrigger, int rightTrigger) {
            this.timeMs = timeMs;
            this.inputMap = inputMap;
            this.leftTrigger = leftTrigger;
            this.rightTrigger = rightTrigger;
        }
    }

    private static final class RecordingOutput implements VirtualGamepadMacroEngine.OutputListener {
        private final FakeScheduler scheduler;
        final List<OutputEvent> events = new ArrayList<>();

        RecordingOutput(FakeScheduler scheduler) {
            this.scheduler = scheduler;
        }

        @Override
        public void onOutputChanged(short inputMap, int leftTrigger, int rightTrigger) {
            events.add(new OutputEvent(scheduler.now(), inputMap, leftTrigger, rightTrigger));
        }

        OutputEvent last() {
            return events.isEmpty() ? null : events.get(events.size() - 1);
        }
    }

    // ---- 1. JSON round-trip, backward compatibility & validation ----

    @Test
    public void legacyV1JsonWithoutMacrosLoadsCleanlyAsEmptyList() {
        String legacyJson = "{"
                + "\"version\":1,"
                + "\"globalOpacity\":0.8,"
                + "\"profiles\":{"
                + "  \"landscape\":{"
                + "    \"preset\":\"custom\","
                + "    \"elements\":{\"a\":{\"cx\":0.85,\"cy\":0.52,\"scale\":1.0,\"opacity\":null,\"visible\":true}}"
                + "  },"
                + "  \"portrait\":{"
                + "    \"preset\":\"default\","
                + "    \"elements\":{}"
                + "  }"
                + "}}";

        VirtualGamepadLayoutDocument doc = VirtualGamepadLayoutDocument.fromJsonString(legacyJson, 0.9f, false);
        assertNotNull(doc);
        assertTrue(doc.landscape.getMacros().isEmpty());
        assertTrue(doc.portrait.getMacros().isEmpty());
        assertEquals(VirtualGamepadLayoutStore.PRESET_CUSTOM, doc.landscape.presetId);
    }

    @Test
    public void macroJsonRoundTripPreservesChordAndSequenceFieldsAndClampsBounds() throws Exception {
        VirtualGamepadLayoutDocument doc = VirtualGamepadLayoutStore.createDefaultDocument(0.85f, false, false);

        VirtualGamepadMacroButton chord = new VirtualGamepadMacroButton(
                "m_skill1",
                "副技能1",
                VirtualGamepadMacroButton.MODE_CHORD,
                Arrays.asList("l2", "x", "x", "INVALID_TOKEN"),
                20,
                Collections.emptyList(),
                false,
                true,
                0.42f,
                0.35f,
                1.25f,
                0.70f,
                true);

        List<VirtualGamepadMacroButton.Step> steps = Arrays.asList(
                new VirtualGamepadMacroButton.Step(Arrays.asList("l2", "b"), 60, 100),
                new VirtualGamepadMacroButton.Step(Arrays.asList("dpad_up", "x"), 80, 150)
        );
        VirtualGamepadMacroButton seq = new VirtualGamepadMacroButton(
                "m_combo",
                "连招",
                VirtualGamepadMacroButton.MODE_SEQUENCE,
                Collections.emptyList(),
                25,
                steps,
                true,
                false,
                0.58f,
                0.62f,
                0.95f,
                null,
                false);

        assertTrue(doc.landscape.addMacro(chord));
        assertTrue(doc.landscape.addMacro(seq));

        String json = doc.toJsonString();
        JSONObject raw = new JSONObject(json);
        JSONArray rawMacros = raw.getJSONObject("profiles").getJSONObject("landscape").getJSONArray("macros");
        assertEquals(2, rawMacros.length());

        VirtualGamepadLayoutDocument restored = VirtualGamepadLayoutDocument.fromJsonString(json, 0.90f, false);
        assertEquals(2, restored.landscape.getMacros().size());
        assertTrue(restored.portrait.getMacros().isEmpty());

        VirtualGamepadMacroButton rChord = restored.landscape.getMacroById("m_skill1");
        assertNotNull(rChord);
        assertEquals("副技能1", rChord.label);
        assertEquals(VirtualGamepadMacroButton.MODE_CHORD, rChord.mode);
        assertEquals(Arrays.asList("l2", "x"), rChord.chordInputs);
        assertEquals(20, rChord.modifierLeadMs);
        assertFalse(rChord.repeatWhileHeld);
        assertTrue(rChord.hideSourceButtons);
        assertEquals(0.42f, rChord.cx, 0.001f);
        assertEquals(0.35f, rChord.cy, 0.001f);
        assertEquals(1.25f, rChord.scale, 0.001f);
        assertNotNull(rChord.opacity);
        assertEquals(0.70f, rChord.opacity, 0.001f);
        assertTrue(rChord.visible);

        VirtualGamepadMacroButton rSeq = restored.landscape.getMacroById("m_combo");
        assertNotNull(rSeq);
        assertEquals("连招", rSeq.label);
        assertEquals(VirtualGamepadMacroButton.MODE_SEQUENCE, rSeq.mode);
        assertEquals(25, rSeq.modifierLeadMs);
        assertTrue(rSeq.repeatWhileHeld);
        assertFalse(rSeq.hideSourceButtons);
        assertEquals(2, rSeq.steps.size());
        assertEquals(Arrays.asList("l2", "b"), rSeq.steps.get(0).inputs);
        assertEquals(60, rSeq.steps.get(0).holdMs);
        assertEquals(100, rSeq.steps.get(0).delayAfterMs);
        assertEquals(Arrays.asList("dpad_up", "x"), rSeq.steps.get(1).inputs);
        assertEquals(80, rSeq.steps.get(1).holdMs);
        assertEquals(150, rSeq.steps.get(1).delayAfterMs);
        assertNull(rSeq.opacity);
        assertFalse(rSeq.visible);

        // Enforce default modifierLeadMs=40, clamping [0, 100], and backward-compatible JSON round-trip
        assertEquals(40, VirtualGamepadMacroButton.DEFAULT_MODIFIER_LEAD_MS);
        assertEquals(0, VirtualGamepadMacroButton.MIN_MODIFIER_LEAD_MS);
        assertEquals(100, VirtualGamepadMacroButton.MAX_MODIFIER_LEAD_MS);
        assertEquals(60L, VirtualGamepadMacroEngine.CHORD_MIN_PRIMARY_HOLD_MS);

        VirtualGamepadMacroButton omittedLead = VirtualGamepadMacroButton.fromJson(
                new JSONObject("{\"id\":\"m_def\",\"label\":\"Def\",\"mode\":\"chord\",\"chordInputs\":[\"l2\",\"x\"]}"));
        assertNotNull(omittedLead);
        assertEquals(40, omittedLead.modifierLeadMs);

        VirtualGamepadMacroButton legacy20 = VirtualGamepadMacroButton.fromJson(
                new JSONObject("{\"id\":\"m_20\",\"label\":\"L20\",\"mode\":\"chord\",\"chordInputs\":[\"l2\",\"x\"],\"modifierLeadMs\":20}"));
        assertNotNull(legacy20);
        assertEquals(20, legacy20.modifierLeadMs);
        assertEquals(20, VirtualGamepadMacroButton.fromJson(legacy20.toJson()).modifierLeadMs);

        VirtualGamepadMacroButton custom60 = VirtualGamepadMacroButton.fromJson(
                new JSONObject("{\"id\":\"m_60\",\"label\":\"L60\",\"mode\":\"chord\",\"chordInputs\":[\"l2\",\"x\"],\"modifierLeadMs\":60}"));
        assertNotNull(custom60);
        assertEquals(60, custom60.modifierLeadMs);
        assertEquals(60, VirtualGamepadMacroButton.fromJson(custom60.toJson()).modifierLeadMs);

        VirtualGamepadMacroButton custom0 = VirtualGamepadMacroButton.fromJson(
                new JSONObject("{\"id\":\"m_0\",\"label\":\"L0\",\"mode\":\"chord\",\"chordInputs\":[\"l2\",\"x\"],\"modifierLeadMs\":0}"));
        assertNotNull(custom0);
        assertEquals(0, custom0.modifierLeadMs);
        assertEquals(0, VirtualGamepadMacroButton.fromJson(custom0.toJson()).modifierLeadMs);

        // Enforce max 12 macros per profile & field clamping
        VirtualGamepadLayoutProfile p = new VirtualGamepadLayoutProfile(VirtualGamepadLayoutStore.PRESET_CUSTOM);
        for (int i = 0; i < 15; i++) {
            VirtualGamepadMacroButton m = VirtualGamepadMacroButton.createChord(
                    "m_" + i, "VeryLongLabelName", Collections.singletonList("a"), 999, false, -1f, 5f);
            boolean added = p.addMacro(m);
            assertEquals(i < VirtualGamepadMacroButton.MAX_MACROS, added);
            assertEquals(VirtualGamepadMacroButton.MAX_LABEL_LENGTH, m.label.length());
            assertEquals(100, m.modifierLeadMs);
            assertEquals(0f, m.cx, 0.0001f);
            assertEquals(1f, m.cy, 0.0001f);
        }
        assertEquals(VirtualGamepadMacroButton.MAX_MACROS, p.getMacros().size());

        // Enforce max 12 steps and hold/delay clamping
        List<VirtualGamepadMacroButton.Step> tooManySteps = new ArrayList<>();
        for (int i = 0; i < 16; i++) {
            tooManySteps.add(new VirtualGamepadMacroButton.Step(Collections.singletonList("a"), 5, 99999));
        }
        VirtualGamepadMacroButton clampedSeq = VirtualGamepadMacroButton.createSequence(
                "seq_max", "Seq", tooManySteps, -10, false, false, 0.5f, 0.5f);
        assertEquals(VirtualGamepadMacroButton.MAX_STEPS, clampedSeq.steps.size());
        assertEquals(0, clampedSeq.modifierLeadMs);
        assertEquals(VirtualGamepadMacroButton.MIN_HOLD_MS, clampedSeq.steps.get(0).holdMs);
        assertEquals(VirtualGamepadMacroButton.MAX_DELAY_AFTER_MS, clampedSeq.steps.get(0).delayAfterMs);
    }

    // ---- 2. Chord mode with modifier-lead ----

    @Test
    public void chordModeModifierLeadStagesPressAndReleaseOrderCleanly() {
        FakeScheduler scheduler = new FakeScheduler();
        RecordingOutput output = new RecordingOutput(scheduler);
        VirtualGamepadMacroEngine engine = new VirtualGamepadMacroEngine(scheduler, output);

        VirtualGamepadMacroButton macro = VirtualGamepadMacroButton.createChord(
                "poe_skill", "副技能1", Arrays.asList("l2", "x"), 20, false, 0.5f, 0.5f);

        // Press at t=0 -> modifier l2 presses immediately, primary x waits 20ms
        engine.onMacroPress(macro);
        assertTrue(engine.isMacroActive("poe_skill"));
        assertEquals(255, engine.getMergedLeftTrigger());
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(1, output.events.size());
        assertEquals(0L, output.events.get(0).timeMs);

        // At t=19ms -> x still not pressed
        scheduler.advanceBy(19);
        assertEquals(255, engine.getMergedLeftTrigger());
        assertEquals(0, engine.getMergedInputMap());

        // At t=20ms -> x presses while l2 stays held
        scheduler.advanceBy(1);
        assertEquals(255, engine.getMergedLeftTrigger());
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());
        assertEquals(2, output.events.size());
        assertEquals(20L, output.events.get(1).timeMs);

        // Long hold (200ms): x held 180ms (>= 50ms) -> primary x releases immediately at t=200ms, modifier l2 trails 20ms to t=220ms
        scheduler.advanceBy(180);
        engine.onMacroRelease("poe_skill");
        assertFalse(engine.isMacroActive("poe_skill"));
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(255, engine.getMergedLeftTrigger());
        assertEquals(3, output.events.size());
        assertEquals(200L, output.events.get(2).timeMs);

        // At t=219ms -> l2 still held
        scheduler.advanceBy(19);
        assertEquals(255, engine.getMergedLeftTrigger());

        // At t=220ms -> l2 releases cleanly, zero stuck buttons, zero pending tasks
        scheduler.advanceBy(1);
        assertEquals(0, engine.getMergedLeftTrigger());
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(4, output.events.size());
        assertEquals(220L, output.events.get(3).timeMs);
        assertEquals(0, scheduler.pendingCount());
        assertFalse(engine.hasActiveMacros());
    }

    @Test
    public void chordModeUltraQuickTapBeforeModifierLeadStillFiresPrimaryForMinimumHoldFloor() {
        FakeScheduler scheduler = new FakeScheduler();
        RecordingOutput output = new RecordingOutput(scheduler);
        VirtualGamepadMacroEngine engine = new VirtualGamepadMacroEngine(scheduler, output);

        VirtualGamepadMacroButton macro = VirtualGamepadMacroButton.createChord(
                "quick_r2_x", "RT+X", Arrays.asList("r2", "x"), 20, false, 0.5f, 0.5f);

        // Press at t=0 -> r2 presses immediately
        engine.onMacroPress(macro);
        assertTrue(engine.isMacroActive("quick_r2_x"));
        assertEquals(255, engine.getMergedRightTrigger());
        assertEquals(0, engine.getMergedInputMap());

        // Release at t=10ms (< 20ms modifierLeadMs): visual active clears, r2 stays held, x press NOT cancelled
        scheduler.advanceBy(10);
        engine.onMacroRelease("quick_r2_x");
        assertFalse(engine.isMacroActive("quick_r2_x"));
        assertEquals(255, engine.getMergedRightTrigger());
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(1, scheduler.pendingCount());

        // At t=19ms -> x still waiting for modifierLeadMs
        scheduler.advanceBy(9);
        assertEquals(255, engine.getMergedRightTrigger());
        assertEquals(0, engine.getMergedInputMap());

        // At t=20ms -> x STILL presses and holds for full 60ms (t=20..80ms)
        scheduler.advanceBy(1);
        assertEquals(255, engine.getMergedRightTrigger());
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());

        // At t=79ms -> x still held
        scheduler.advanceBy(59);
        assertEquals(255, engine.getMergedRightTrigger());
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());

        // At t=80ms -> x releases, r2 trails 20ms
        scheduler.advanceBy(1);
        assertEquals(255, engine.getMergedRightTrigger());
        assertEquals(0, engine.getMergedInputMap());

        // At t=99ms -> r2 still held
        scheduler.advanceBy(19);
        assertEquals(255, engine.getMergedRightTrigger());
        assertEquals(0, engine.getMergedInputMap());

        // At t=100ms -> r2 releases cleanly
        scheduler.advanceBy(1);
        assertEquals(0, engine.getMergedRightTrigger());
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(0, scheduler.pendingCount());
        assertFalse(engine.hasActiveMacros());

        // Exact event timestamps: t=0 (r2 down), t=20 (x down), t=80 (x up), t=100 (r2 up)
        assertEquals(4, output.events.size());
        assertEquals(0L, output.events.get(0).timeMs);
        assertEquals(20L, output.events.get(1).timeMs);
        assertEquals(80L, output.events.get(2).timeMs);
        assertEquals(100L, output.events.get(3).timeMs);
    }

    @Test
    public void chordModeShortTapDefersPrimaryReleaseToSatisfy60msFloorAndCancelAllStopsImmediately() {
        FakeScheduler scheduler = new FakeScheduler();
        RecordingOutput output = new RecordingOutput(scheduler);
        VirtualGamepadMacroEngine engine = new VirtualGamepadMacroEngine(scheduler, output);

        VirtualGamepadMacroButton macro = VirtualGamepadMacroButton.createChord(
                "short_r2_x", "RT+X", Arrays.asList("r2", "x"), 20, false, 0.5f, 0.5f);

        // Short tap: press at t=0, x down at t=20, release at t=30 (x held only 10ms)
        engine.onMacroPress(macro);
        scheduler.advanceBy(20);
        assertEquals(255, engine.getMergedRightTrigger());
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());

        scheduler.advanceBy(10); // t=30
        engine.onMacroRelease("short_r2_x");
        assertFalse(engine.isMacroActive("short_r2_x"));
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());
        assertEquals(255, engine.getMergedRightTrigger());

        // Deferred by remaining 50ms -> x stays held at t=79, releases at t=80
        scheduler.advanceBy(49); // t=79
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());
        scheduler.advanceBy(1); // t=80
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(255, engine.getMergedRightTrigger());

        // r2 trails 20ms -> releases at t=100
        scheduler.advanceBy(20); // t=100
        assertEquals(0, engine.getMergedRightTrigger());
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(0, scheduler.pendingCount());
        assertFalse(engine.hasActiveMacros());

        // cancelAll() mid-quick-tap (both pre-primary at t+15 and during deferred hold at t+40)
        engine.onMacroPress(macro);
        scheduler.advanceBy(10);
        engine.onMacroRelease("short_r2_x");
        scheduler.advanceBy(5); // pre-primary window
        engine.cancelAll();
        assertEquals(0, engine.getMergedRightTrigger());
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(0, scheduler.pendingCount());
        assertFalse(engine.hasActiveMacros());
        int eventsAfterPrePrimaryCancel = output.events.size();
        scheduler.advanceBy(200);
        assertEquals(eventsAfterPrePrimaryCancel, output.events.size());

        engine.onMacroPress(macro);
        scheduler.advanceBy(30);
        engine.onMacroRelease("short_r2_x");
        scheduler.advanceBy(10); // inside deferred 50ms hold floor
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());
        engine.cancelAll();
        assertEquals(0, engine.getMergedRightTrigger());
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(0, scheduler.pendingCount());
        assertFalse(engine.hasActiveMacros());
        int eventsAfterDeferredCancel = output.events.size();
        scheduler.advanceBy(200);
        assertEquals(eventsAfterDeferredCancel, output.events.size());

        // Re-pressing same chord during pre-primary quick-tap window keeps normal modifierLeadMs without flicker
        engine.onMacroPress(macro);
        scheduler.advanceBy(10);
        engine.onMacroRelease("short_r2_x");
        scheduler.advanceBy(5); // r2 still held, NOT in modifier-release tail yet
        int eventsBeforeRepress = output.events.size();
        engine.onMacroPress(macro);
        assertEquals(eventsBeforeRepress, output.events.size()); // r2 stays held seamlessly without flicker
        assertEquals(255, engine.getMergedRightTrigger());
        scheduler.advanceBy(20);
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());
        scheduler.advanceBy(60);
        engine.onMacroRelease("short_r2_x");
        scheduler.advanceBy(20);
        assertEquals(0, engine.getMergedRightTrigger());
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(0, scheduler.pendingCount());
    }

    @Test
    public void chordModeRapidRetapDuringModifierReleaseTailSkipsRedundantLeadWithoutFlicker() {
        FakeScheduler scheduler = new FakeScheduler();
        RecordingOutput output = new RecordingOutput(scheduler);
        VirtualGamepadMacroEngine engine = new VirtualGamepadMacroEngine(scheduler, output);

        VirtualGamepadMacroButton chord40 = VirtualGamepadMacroButton.createChord(
                "rapid_r2_x", "RT+X", Arrays.asList("r2", "x"), 40, false, 0.5f, 0.5f);

        // First press: r2 at t=0, x at t=40, hold 60ms, release at t=100 -> x up immediately, r2 enters 40ms tail
        engine.onMacroPress(chord40);
        scheduler.advanceBy(40);
        assertEquals(255, engine.getMergedRightTrigger());
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());
        scheduler.advanceBy(60);
        engine.onMacroRelease("rapid_r2_x");
        assertEquals(255, engine.getMergedRightTrigger());
        assertEquals(0, engine.getMergedInputMap());

        // Rapid re-tap 15ms into the 40ms modifier-release tail:
        // r2 stays continuously held (zero flicker) and x presses IMMEDIATELY (0ms redundant lead!)
        scheduler.advanceBy(15);
        int eventsBeforeRapid = output.events.size();
        engine.onMacroPress(chord40);
        assertEquals(255, engine.getMergedRightTrigger());
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());
        assertEquals(eventsBeforeRapid + 1, output.events.size());
        assertEquals(255, output.last().rightTrigger);
        assertEquals((short) ControllerPacket.X_FLAG, output.last().inputMap);
        assertEquals(0, scheduler.pendingCount());

        // Quick release after 10ms still honors 60ms minimum hold floor and 40ms modifier trail
        scheduler.advanceBy(10);
        engine.onMacroRelease("rapid_r2_x");
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());
        scheduler.advanceBy(49);
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());
        scheduler.advanceBy(1); // 60ms hold complete -> x up, enters 40ms tail
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(255, engine.getMergedRightTrigger());

        // Third rapid re-tap during that tail also skips redundant lead seamlessly
        scheduler.advanceBy(20);
        int eventsBeforeThird = output.events.size();
        engine.onMacroPress(chord40);
        assertEquals(255, engine.getMergedRightTrigger());
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());
        assertEquals(eventsBeforeThird + 1, output.events.size());

        scheduler.advanceBy(60);
        engine.onMacroRelease("rapid_r2_x");
        scheduler.advanceBy(40);
        assertEquals(0, engine.getMergedRightTrigger());
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(0, scheduler.pendingCount());

        // Re-tap during tail when a NEW unheld modifier is required falls back to normal 40ms lead
        VirtualGamepadMacroButton switchedMod = VirtualGamepadMacroButton.createChord(
                "rapid_r2_x", "LT+X", Arrays.asList("l2", "x"), 40, false, 0.5f, 0.5f);
        engine.onMacroPress(chord40);
        scheduler.advanceBy(100);
        engine.onMacroRelease("rapid_r2_x"); // r2 in tail
        scheduler.advanceBy(10);
        engine.onMacroPress(switchedMod); // requires unheld l2 -> must wait 40ms lead
        assertEquals(255, engine.getMergedLeftTrigger());
        assertEquals(0, engine.getMergedRightTrigger());
        assertEquals(0, engine.getMergedInputMap());
        scheduler.advanceBy(40);
        assertEquals(255, engine.getMergedLeftTrigger());
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());
        engine.cancelAll();
    }

    // ---- 3. Sequence mode: combo step, repeatWhileHeld, re-tap interrupt, cancelAll ----

    @Test
    public void sequenceModePlaysComboStepThenDelayThenNextStepWithExactTimings() {
        FakeScheduler scheduler = new FakeScheduler();
        RecordingOutput output = new RecordingOutput(scheduler);
        VirtualGamepadMacroEngine engine = new VirtualGamepadMacroEngine(scheduler, output);

        VirtualGamepadMacroButton seq = VirtualGamepadMacroButton.createSequence(
                "combo1",
                "连招",
                Arrays.asList(
                        new VirtualGamepadMacroButton.Step(Arrays.asList("l2", "b"), 60, 100),
                        new VirtualGamepadMacroButton.Step(Collections.singletonList("x"), 60, 0)
                ),
                20,
                false,
                false,
                0.5f,
                0.5f);

        // Quick tap (press + release at t=5ms) should still play full non-repeating sequence
        engine.onMacroPress(seq);
        assertTrue(engine.isMacroActive("combo1"));
        assertEquals(255, engine.getMergedLeftTrigger());
        assertEquals(0, engine.getMergedInputMap());

        scheduler.advanceBy(5);
        engine.onMacroRelease("combo1");
        assertTrue(engine.isMacroActive("combo1"));

        // t=20: b presses alongside l2
        scheduler.advanceBy(15);
        assertEquals(255, engine.getMergedLeftTrigger());
        assertEquals((short) ControllerPacket.B_FLAG, engine.getMergedInputMap());

        // t=80 (20 + 60): b releases, l2 trails for 20ms
        scheduler.advanceBy(60);
        assertEquals(255, engine.getMergedLeftTrigger());
        assertEquals(0, engine.getMergedInputMap());

        // t=100 (80 + 20): l2 releases, 100ms delay begins
        scheduler.advanceBy(20);
        assertEquals(0, engine.getMergedLeftTrigger());
        assertEquals(0, engine.getMergedInputMap());

        // t=199: still waiting in delayAfterMs
        scheduler.advanceBy(99);
        assertEquals(0, engine.getMergedInputMap());

        // t=200: step 1 (x) presses
        scheduler.advanceBy(1);
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());
        assertEquals(0, engine.getMergedLeftTrigger());

        // t=260: step 1 (x) releases, sequence complete!
        scheduler.advanceBy(60);
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(0, engine.getMergedLeftTrigger());
        assertFalse(engine.isMacroActive("combo1"));
        assertFalse(engine.hasActiveMacros());
        assertEquals(0, scheduler.pendingCount());
    }

    @Test
    public void sequenceModeRepeatWhileHeldLoopsUntilReleased() {
        FakeScheduler scheduler = new FakeScheduler();
        RecordingOutput output = new RecordingOutput(scheduler);
        VirtualGamepadMacroEngine engine = new VirtualGamepadMacroEngine(scheduler, output);

        VirtualGamepadMacroButton loop = VirtualGamepadMacroButton.createSequence(
                "turbo_a",
                "连点A",
                Collections.singletonList(new VirtualGamepadMacroButton.Step(Collections.singletonList("a"), 40, 60)),
                0,
                true,
                false,
                0.5f,
                0.5f);

        engine.onMacroPress(loop);
        // Pass 1: press at t=0, release at t=40
        assertEquals((short) ControllerPacket.A_FLAG, engine.getMergedInputMap());
        scheduler.advanceBy(40);
        assertEquals(0, engine.getMergedInputMap());
        assertTrue(engine.isMacroActive("turbo_a"));

        // Delay 60ms -> Pass 2 presses at t=100
        scheduler.advanceBy(60);
        assertEquals((short) ControllerPacket.A_FLAG, engine.getMergedInputMap());

        // Release finger during Pass 2 hold (at t=120) -> Pass 2 finishes at t=140 and stops
        scheduler.advanceBy(20);
        engine.onMacroRelease("turbo_a");
        scheduler.advanceBy(20); // t=140
        assertEquals(0, engine.getMergedInputMap());
        assertFalse(engine.isMacroActive("turbo_a"));
        assertEquals(0, scheduler.pendingCount());

        // Advancing further does NOT trigger a Pass 3
        int countAfterStop = output.events.size();
        scheduler.advanceBy(500);
        assertEquals(countAfterStop, output.events.size());
        assertEquals(0, engine.getMergedInputMap());
    }

    @Test
    public void sequenceModeRetapInterruptsAndStopsWithoutRestarting() {
        FakeScheduler scheduler = new FakeScheduler();
        RecordingOutput output = new RecordingOutput(scheduler);
        VirtualGamepadMacroEngine engine = new VirtualGamepadMacroEngine(scheduler, output);

        VirtualGamepadMacroButton seq = VirtualGamepadMacroButton.createSequence(
                "combo_retap",
                "连招",
                Arrays.asList(
                        new VirtualGamepadMacroButton.Step(Collections.singletonList("a"), 50, 50),
                        new VirtualGamepadMacroButton.Step(Collections.singletonList("y"), 80, 0)
                ),
                0,
                false,
                false,
                0.5f,
                0.5f);

        // Tap 1: step 0 (A) at t=0..50, delay 50..100, step 1 (Y) starts at t=100..180
        engine.onMacroPress(seq);
        engine.onMacroRelease("combo_retap");
        scheduler.advanceBy(120); // mid-way through step 1 (Y held!)
        assertEquals((short) ControllerPacket.Y_FLAG, engine.getMergedInputMap());
        assertTrue(engine.isMacroActive("combo_retap"));

        // Re-tap at t=120 -> interrupts step 1 (releases Y immediately) and STOPS without restarting
        engine.onMacroPress(seq);
        engine.onMacroRelease("combo_retap");
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(0, engine.getTokenRefCount("y"));
        assertEquals(0, engine.getTokenRefCount("a"));
        assertFalse(engine.isMacroActive("combo_retap"));
        assertFalse(engine.hasActiveMacros());
        assertEquals(0, scheduler.pendingCount());

        // Advancing time afterwards fires nothing
        int eventsAfterStop = output.events.size();
        scheduler.advanceBy(500);
        assertEquals(eventsAfterStop, output.events.size());
        assertEquals(0, engine.getMergedInputMap());

        // A subsequent tap starts cleanly from step 0 (A) -> step 1 (Y)
        engine.onMacroPress(seq);
        engine.onMacroRelease("combo_retap");
        assertEquals((short) ControllerPacket.A_FLAG, engine.getMergedInputMap());
        scheduler.advanceBy(50);
        assertEquals(0, engine.getMergedInputMap());
        scheduler.advanceBy(50);
        assertEquals((short) ControllerPacket.Y_FLAG, engine.getMergedInputMap());
        scheduler.advanceBy(80);
        assertEquals(0, engine.getMergedInputMap());
        assertFalse(engine.hasActiveMacros());
        assertEquals(0, scheduler.pendingCount());
    }

    @Test
    public void sequenceModeRepeatWhileHeldStopsImmediatelyBetweenStepsOnRelease() {
        FakeScheduler scheduler = new FakeScheduler();
        RecordingOutput output = new RecordingOutput(scheduler);
        VirtualGamepadMacroEngine engine = new VirtualGamepadMacroEngine(scheduler, output);

        VirtualGamepadMacroButton seq = VirtualGamepadMacroButton.createSequence(
                "repeat_multi",
                "连招循环",
                Arrays.asList(
                        new VirtualGamepadMacroButton.Step(Collections.singletonList("a"), 50, 100),
                        new VirtualGamepadMacroButton.Step(Collections.singletonList("b"), 50, 100)
                ),
                0,
                true,
                false,
                0.5f,
                0.5f);

        // Case 1: release while waiting inside inter-step delayAfterMs (after step 0 finishes)
        engine.onMacroPress(seq);
        assertEquals((short) ControllerPacket.A_FLAG, engine.getMergedInputMap());
        scheduler.advanceBy(50); // step 0 released, now in 100ms inter-step delay
        assertEquals(0, engine.getMergedInputMap());
        assertTrue(engine.isMacroActive("repeat_multi"));

        scheduler.advanceBy(30); // mid-way through inter-step delay
        engine.onMacroRelease("repeat_multi");
        assertFalse(engine.isMacroActive("repeat_multi"));
        assertFalse(engine.hasActiveMacros());
        assertEquals(0, scheduler.pendingCount());

        int eventsAfterCase1 = output.events.size();
        scheduler.advanceBy(500);
        assertEquals(eventsAfterCase1, output.events.size());
        assertEquals(0, engine.getMergedInputMap());

        // Case 2: release during step 0 hold -> step 0 finishes cleanly, step 1 MUST NOT run
        engine.onMacroPress(seq);
        assertEquals((short) ControllerPacket.A_FLAG, engine.getMergedInputMap());
        scheduler.advanceBy(20);
        engine.onMacroRelease("repeat_multi");
        scheduler.advanceBy(30); // step 0 finishes at t+50
        assertEquals(0, engine.getMergedInputMap());
        assertFalse(engine.isMacroActive("repeat_multi"));
        assertEquals(0, scheduler.pendingCount());

        int eventsAfterCase2 = output.events.size();
        scheduler.advanceBy(500);
        assertEquals(eventsAfterCase2, output.events.size());
        assertEquals(0, engine.getMergedInputMap());
    }

    @Test
    public void sequenceModeFiltersEmptyStepsAndIgnoresAllEmptySequence() {
        FakeScheduler scheduler = new FakeScheduler();
        RecordingOutput output = new RecordingOutput(scheduler);
        VirtualGamepadMacroEngine engine = new VirtualGamepadMacroEngine(scheduler, output);

        // All-empty steps sequence -> no-op, never schedules or activates
        VirtualGamepadMacroButton allEmpty = VirtualGamepadMacroButton.createSequence(
                "empty_seq",
                "Empty",
                Collections.singletonList(new VirtualGamepadMacroButton.Step(Collections.emptyList(), 50, 0)),
                0,
                true,
                false,
                0.5f,
                0.5f);
        engine.onMacroPress(allEmpty);
        assertFalse(engine.isMacroActive("empty_seq"));
        assertFalse(engine.hasActiveMacros());
        assertEquals(0, scheduler.pendingCount());
        assertEquals(0, output.events.size());

        // Mixed empty + valid step -> only valid step executes
        VirtualGamepadMacroButton mixed = VirtualGamepadMacroButton.createSequence(
                "mixed_seq",
                "Mixed",
                Arrays.asList(
                        new VirtualGamepadMacroButton.Step(Collections.emptyList(), 100, 100),
                        new VirtualGamepadMacroButton.Step(Collections.singletonList("x"), 40, 0)
                ),
                0,
                false,
                false,
                0.5f,
                0.5f);
        engine.onMacroPress(mixed);
        assertTrue(engine.isMacroActive("mixed_seq"));
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());
        scheduler.advanceBy(40);
        assertEquals(0, engine.getMergedInputMap());
        assertFalse(engine.isMacroActive("mixed_seq"));
        assertEquals(0, scheduler.pendingCount());
    }

    @Test
    public void clampLabelUsesMacroFallbackRetrimsAndPreservesSurrogatePairs() {
        assertEquals("Macro", VirtualGamepadMacroButton.clampLabel(null));
        assertEquals("Macro", VirtualGamepadMacroButton.clampLabel("   \n\t "));
        assertEquals("1234567", VirtualGamepadMacroButton.clampLabel("1234567   abc"));
        // 7 ASCII chars + 1 surrogate-pair emoji (2 UTF-16 code units) = 8 code points, intact!
        String withEmoji = VirtualGamepadMacroButton.clampLabel("1234567\uD83D\uDD2599");
        assertEquals("1234567\uD83D\uDD25", withEmoji);
        assertEquals(8, withEmoji.codePointCount(0, withEmoji.length()));
    }

    @Test
    public void displayLabelAndFormatTokenComboRespectSwapABXY() {
        assertEquals("A", VirtualGamepadMacroButton.displayLabelForToken("a", false));
        assertEquals("B", VirtualGamepadMacroButton.displayLabelForToken("a", true));
        assertEquals("A", VirtualGamepadMacroButton.displayLabelForToken("b", true));
        assertEquals("Y", VirtualGamepadMacroButton.displayLabelForToken("x", true));
        assertEquals("X", VirtualGamepadMacroButton.displayLabelForToken("y", true));
        assertEquals("LT+X", VirtualGamepadMacroButton.formatTokenCombo(Arrays.asList("l2", "x"), false));
        assertEquals("LT+Y", VirtualGamepadMacroButton.formatTokenCombo(Arrays.asList("l2", "x"), true));
        assertEquals("B+A", VirtualGamepadMacroButton.formatTokenCombo(Arrays.asList("a", "b"), true));
    }

    @Test
    public void cancelAllReleasesAllActiveChordsAndSequencesWithZeroStuckButtons() {
        FakeScheduler scheduler = new FakeScheduler();
        RecordingOutput output = new RecordingOutput(scheduler);
        VirtualGamepadMacroEngine engine = new VirtualGamepadMacroEngine(scheduler, output);

        VirtualGamepadMacroButton chord = VirtualGamepadMacroButton.createChord(
                "c1", "LT+X", Arrays.asList("l2", "x"), 20, false, 0.3f, 0.5f);
        VirtualGamepadMacroButton seq = VirtualGamepadMacroButton.createSequence(
                "s1",
                "Combo",
                Arrays.asList(
                        new VirtualGamepadMacroButton.Step(Arrays.asList("r2", "b"), 100, 100),
                        new VirtualGamepadMacroButton.Step(Collections.singletonList("y"), 100, 0)
                ),
                20,
                true,
                false,
                0.7f,
                0.5f);

        engine.onMacroPress(chord);
        engine.onMacroPress(seq);
        scheduler.advanceBy(20);

        assertEquals(255, engine.getMergedLeftTrigger());
        assertEquals(255, engine.getMergedRightTrigger());
        assertEquals((short) (ControllerPacket.X_FLAG | ControllerPacket.B_FLAG), engine.getMergedInputMap());

        // Cancel everything mid-flight
        engine.cancelAll();
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(0, engine.getMergedLeftTrigger());
        assertEquals(0, engine.getMergedRightTrigger());
        assertFalse(engine.hasActiveMacros());
        assertEquals(0, scheduler.pendingCount());

        // Advancing time afterwards fires nothing
        int eventsCount = output.events.size();
        scheduler.advanceBy(1000);
        assertEquals(eventsCount, output.events.size());
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(0, engine.getMergedLeftTrigger());
        assertEquals(0, engine.getMergedRightTrigger());
    }

    // ---- 4. Ref-counted merging with native buttons, swapABXY, hideSourceElements & deadzones ----

    @Test
    public void refCountedMergingNeverPrematurelyReleasesSharedButtonsOrTriggers() {
        FakeScheduler scheduler = new FakeScheduler();
        RecordingOutput output = new RecordingOutput(scheduler);
        VirtualGamepadMacroEngine engine = new VirtualGamepadMacroEngine(scheduler, output);

        VirtualGamepadMacroButton macro1 = VirtualGamepadMacroButton.createChord(
                "m1", "LT+X", Arrays.asList("l2", "x"), 20, false, 0.4f, 0.4f);
        VirtualGamepadMacroButton macro2 = VirtualGamepadMacroButton.createChord(
                "m2", "LT+Y", Arrays.asList("l2", "y"), 20, false, 0.6f, 0.4f);

        // Native LT and native X are held first
        engine.setNativeTokenPressed("l2", true);
        engine.setNativeTokenPressed("x", true);
        assertEquals(255, engine.getMergedLeftTrigger());
        assertEquals((short) ControllerPacket.X_FLAG, engine.getMergedInputMap());

        // Press macro1 (l2 + x) and macro2 (l2 + y), hold past 60ms minimum primary hold floor
        engine.onMacroPress(macro1);
        engine.onMacroPress(macro2);
        scheduler.advanceBy(80);
        assertEquals(2, engine.getTokenRefCount("l2"));
        assertEquals(1, engine.getTokenRefCount("x"));
        assertEquals(1, engine.getTokenRefCount("y"));
        assertEquals((short) (ControllerPacket.X_FLAG | ControllerPacket.Y_FLAG), engine.getMergedInputMap());

        // Release native X while macro1 still holds X -> X MUST stay pressed!
        engine.setNativeTokenPressed("x", false);
        assertEquals((short) (ControllerPacket.X_FLAG | ControllerPacket.Y_FLAG), engine.getMergedInputMap());

        // Release macro1 completely -> X releases, but LT stays pressed (both native LT and macro2 hold it!)
        engine.onMacroRelease("m1");
        scheduler.advanceBy(20);
        assertEquals((short) ControllerPacket.Y_FLAG, engine.getMergedInputMap());
        assertEquals(255, engine.getMergedLeftTrigger());
        assertEquals(1, engine.getTokenRefCount("l2"));

        // Release macro2 completely -> Y releases, but native LT STILL holds leftTrigger=255!
        engine.onMacroRelease("m2");
        scheduler.advanceBy(20);
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(255, engine.getMergedLeftTrigger());
        assertEquals(0, engine.getTokenRefCount("l2"));

        // Finally release native LT -> leftTrigger drops to 0
        engine.setNativeTokenPressed("l2", false);
        assertEquals(0, engine.getMergedLeftTrigger());
        assertEquals(0, engine.getMergedInputMap());
    }

    @Test
    public void swapABXYMapsFaceButtonTokensConsistentlyAndNoLeadChordHonorsMinimumHoldFloor() {
        FakeScheduler scheduler = new FakeScheduler();
        RecordingOutput output = new RecordingOutput(scheduler);
        VirtualGamepadMacroEngine engine = new VirtualGamepadMacroEngine(scheduler, output);
        engine.setSwapABXY(true);

        VirtualGamepadMacroButton chord = VirtualGamepadMacroButton.createChord(
                "swap_test", "A+X", Arrays.asList("a", "x"), 0, false, 0.5f, 0.5f);
        // Ultra-quick tap (10ms) on no-lead chord holds for full 60ms before releasing
        engine.onMacroPress(chord);
        assertEquals((short) (ControllerPacket.B_FLAG | ControllerPacket.Y_FLAG), engine.getMergedInputMap());
        scheduler.advanceBy(10);
        engine.onMacroRelease("swap_test");
        assertEquals((short) (ControllerPacket.B_FLAG | ControllerPacket.Y_FLAG), engine.getMergedInputMap());
        scheduler.advanceBy(49);
        assertEquals((short) (ControllerPacket.B_FLAG | ControllerPacket.Y_FLAG), engine.getMergedInputMap());
        scheduler.advanceBy(1);
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(0, scheduler.pendingCount());

        // Long hold (>= 60ms) releases immediately on lift
        engine.onMacroPress(chord);
        scheduler.advanceBy(60);
        engine.onMacroRelease("swap_test");
        assertEquals(0, engine.getMergedInputMap());
        assertEquals(0, scheduler.pendingCount());
    }

    @Test
    public void hideSourceElementsForMacroHidesReferencedCanonicalControlsWithoutDeletingThem() {
        VirtualGamepadLayoutProfile profile = VirtualGamepadLayoutStore.createPresetProfile(
                VirtualGamepadLayoutStore.PRESET_DEFAULT, false, true);

        VirtualGamepadMacroButton seq = VirtualGamepadMacroButton.createSequence(
                "hide_test",
                "Combo",
                Arrays.asList(
                        new VirtualGamepadMacroButton.Step(Arrays.asList("l2", "x"), 60, 80),
                        new VirtualGamepadMacroButton.Step(Arrays.asList("dpad_up", "dpad_left"), 60, 0)
                ),
                20,
                false,
                true,
                0.5f,
                0.5f);

        int hidden = VirtualGamepadLayoutStore.hideSourceElementsForMacro(profile, seq);
        assertEquals(3, hidden); // l2, x, dpad

        // Referenced native elements exist in profile with visible = false
        VirtualGamepadElementLayout l2 = profile.get(VirtualGamepadLayoutStore.KEY_L2);
        VirtualGamepadElementLayout x = profile.get(VirtualGamepadLayoutStore.KEY_X);
        VirtualGamepadElementLayout dpad = profile.get(VirtualGamepadLayoutStore.KEY_DPAD);
        assertNotNull(l2);
        assertNotNull(x);
        assertNotNull(dpad);
        assertFalse(l2.visible);
        assertFalse(x.visible);
        assertFalse(dpad.visible);

        // Unrelated native controls stay visible
        assertTrue(profile.get(VirtualGamepadLayoutStore.KEY_A).visible);
        assertTrue(profile.get(VirtualGamepadLayoutStore.KEY_R2).visible);
        assertTrue(profile.get(VirtualGamepadLayoutStore.KEY_LS).visible);
    }

    @Test
    public void visibleMacroButtonsAreIncludedInDeadzoneBoundsAndHiddenMacrosAreExcluded() {
        VirtualGamepadLayoutStore.SafeArea safe = new VirtualGamepadLayoutStore.SafeArea(0, 0, 1920, 1080);
        VirtualGamepadLayoutProfile profile = VirtualGamepadLayoutStore.createPresetProfile(
                VirtualGamepadLayoutStore.PRESET_MINIMAL, false, false);

        VirtualGamepadMacroButton visibleMacro = VirtualGamepadMacroButton.createChord(
                "m_vis", "Skill1", Arrays.asList("l2", "x"), 20, false, 0.50f, 0.50f);
        profile.addMacro(visibleMacro);

        VirtualGamepadLayoutStore.PixelRect rect = VirtualGamepadLayoutStore.resolveMacroBounds(safe, visibleMacro);
        List<VirtualControllerZoneHelper.ElementBounds> bounds =
                VirtualGamepadLayoutStore.buildVisibleElementBounds(profile, safe);

        // Touch inside visible macro center MUST be guarded by deadzone
        assertTrue(VirtualControllerZoneHelper.isPointInControlOrDeadzone(
                rect.centerX(), rect.centerY(), 24f, bounds));

        // Hiding macro excludes it from deadzone immediately
        visibleMacro.visible = false;
        List<VirtualControllerZoneHelper.ElementBounds> updatedBounds =
                VirtualGamepadLayoutStore.buildVisibleElementBounds(profile, safe);
        assertFalse(VirtualControllerZoneHelper.isPointInControlOrDeadzone(
                rect.centerX(), rect.centerY(), 24f, updatedBounds));
    }

    @Test
    public void customPresetsRoundTripBackwardCompatCapAndSeparateMacroSets() throws Exception {
        // 1) Legacy v1 JSON lacking customPresets & activeCustomPresetId loads cleanly
        String legacyJson = "{\"version\":1,\"globalOpacity\":0.85,\"profiles\":{\"landscape\":{\"preset\":\"default\",\"elements\":{}},\"portrait\":{\"preset\":\"default\",\"elements\":{}}}}";
        VirtualGamepadLayoutDocument legacy = VirtualGamepadLayoutDocument.fromJsonString(legacyJson, 0.85f, true);
        assertTrue(legacy.getCustomPresets().isEmpty());
        assertNull(legacy.activeCustomPresetId);

        // 2) Save "PoE 2" preset with its own macro set
        VirtualGamepadLayoutDocument doc = VirtualGamepadLayoutStore.createDefaultDocument(0.85f, false, true);
        VirtualGamepadMacroButton poeMacro = VirtualGamepadMacroButton.createChord(
                "poe_1", "副技能1", Arrays.asList("l2", "x"), 20, true, 0.72f, 0.42f);
        doc.landscape.addMacro(poeMacro);
        VirtualGamepadLayoutDocument.CustomPreset poePreset = doc.saveCurrentAsCustomPreset("  PoE 2  ");
        assertNotNull(poePreset);
        assertEquals("PoE 2", poePreset.name);
        assertTrue(poePreset.id.startsWith("preset_"));
        assertEquals(poePreset.id, doc.activeCustomPresetId);

        // 3) Create second preset "怪物猎人" with different macro set
        doc.landscape = VirtualGamepadLayoutStore.createPresetProfile(
                VirtualGamepadLayoutStore.PRESET_DEFAULT, false, true);
        VirtualGamepadMacroButton mhMacro = VirtualGamepadMacroButton.createChord(
                "mh_1", "登龙", Arrays.asList("r2", "y"), 20, false, 0.65f, 0.45f);
        doc.landscape.addMacro(mhMacro);
        VirtualGamepadLayoutDocument.CustomPreset mhPreset = doc.saveCurrentAsCustomPreset("怪物猎人");
        assertNotNull(mhPreset);
        assertEquals("怪物猎人", mhPreset.name);
        assertEquals(2, doc.getCustomPresets().size());

        // Deep-copy isolation: mutating active layout must NOT mutate saved preset
        doc.landscape.removeMacro("mh_1");
        assertEquals(1, doc.getCustomPresetById(mhPreset.id).landscape.getMacros().size());

        // Update active preset snapshot with a new macro
        VirtualGamepadMacroButton mhMacro2 = VirtualGamepadMacroButton.createChord(
                "mh_2", "居合", Arrays.asList("r2", "a"), 20, false, 0.60f, 0.45f);
        doc.landscape.addMacro(mhMacro2);
        assertTrue(doc.updateActiveCustomPreset());
        assertNotNull(doc.getCustomPresetById(mhPreset.id).landscape.getMacroById("mh_2"));

        // Switch back to PoE 2 -> restores PoE 2 macro set and removes MH macros
        assertTrue(doc.applyCustomPreset(poePreset.id));
        assertEquals(poePreset.id, doc.activeCustomPresetId);
        assertEquals(1, doc.landscape.getMacros().size());
        assertNotNull(doc.landscape.getMacroById("poe_1"));
        assertNull(doc.landscape.getMacroById("mh_2"));

        // Unsaved-change detection via hasSameContentAs
        VirtualGamepadLayoutDocument snapshot = doc.copy();
        assertTrue(doc.hasSameContentAs(snapshot));
        doc.landscape.get(VirtualGamepadLayoutStore.KEY_A).visible = false;
        assertFalse(doc.hasSameContentAs(snapshot));
        doc.landscape.get(VirtualGamepadLayoutStore.KEY_A).visible = true;
        assertTrue(doc.hasSameContentAs(snapshot));

        // JSON round-trip preserves customPresets & activeCustomPresetId
        String json = doc.toJsonString();
        VirtualGamepadLayoutDocument reloaded = VirtualGamepadLayoutDocument.fromJsonString(json, 0.85f, true);
        assertTrue(reloaded.hasSameContentAs(doc));
        assertEquals(2, reloaded.getCustomPresets().size());
        assertEquals(poePreset.id, reloaded.activeCustomPresetId);
        assertNotNull(reloaded.getCustomPresetById(mhPreset.id).landscape.getMacroById("mh_2"));

        // Delete active preset clears activeCustomPresetId while keeping other presets
        assertTrue(reloaded.deleteCustomPreset(poePreset.id));
        assertNull(reloaded.activeCustomPresetId);
        assertEquals(1, reloaded.getCustomPresets().size());

        // Orphan activeCustomPresetId in JSON is sanitized to null
        String orphanJson = json.replace(poePreset.id, "preset_nonexistent");
        VirtualGamepadLayoutDocument orphanParsed = VirtualGamepadLayoutDocument.fromJsonString(orphanJson, 0.85f, true);
        assertNotNull(orphanParsed);
        // If activeCustomPresetId points to nonexistent id:
        org.json.JSONObject obj = new org.json.JSONObject(json);
        obj.put("activeCustomPresetId", "preset_missing");
        VirtualGamepadLayoutDocument sanitized = VirtualGamepadLayoutDocument.fromJsonString(obj.toString(), 0.85f, true);
        assertNull(sanitized.activeCustomPresetId);

        // Max 12 cap enforcement (updating existing name at cap still succeeds)
        VirtualGamepadLayoutDocument capDoc = VirtualGamepadLayoutStore.createDefaultDocument(0.85f, false, true);
        for (int i = 0; i < VirtualGamepadLayoutDocument.MAX_CUSTOM_PRESETS; i++) {
            assertNotNull(capDoc.saveCurrentAsCustomPreset("Game " + (i + 1)));
        }
        assertEquals(VirtualGamepadLayoutDocument.MAX_CUSTOM_PRESETS, capDoc.getCustomPresets().size());
        assertNull(capDoc.saveCurrentAsCustomPreset("Game 13"));
        assertNotNull(capDoc.saveCurrentAsCustomPreset("Game 1"));
        assertEquals(VirtualGamepadLayoutDocument.MAX_CUSTOM_PRESETS, capDoc.getCustomPresets().size());
        assertNull(capDoc.saveCurrentAsCustomPreset("   "));
    }

    @Test
    public void presetFileExportImportRoundTripValidationDedupAndMinOpacity() throws Exception {
        // 1) Min opacity lowered to 0.05 on native elements and macros
        assertEquals(0.05f, VirtualGamepadElementLayout.MIN_OPACITY, 0.0001f);
        VirtualGamepadElementLayout elemLow = new VirtualGamepadElementLayout(0.5f, 0.5f, 1.0f, 0.01f, true);
        assertEquals(0.05f, elemLow.opacity, 0.0001f);
        VirtualGamepadElementLayout elem08 = new VirtualGamepadElementLayout(0.5f, 0.5f, 1.0f, 0.08f, true);
        assertEquals(0.08f, elem08.opacity, 0.0001f);

        VirtualGamepadMacroButton macroLow = new VirtualGamepadMacroButton(
                "op-low",
                "Low",
                VirtualGamepadMacroButton.MODE_CHORD,
                Arrays.asList("l2", "x"),
                20,
                Collections.emptyList(),
                false,
                false,
                0.4f,
                0.4f,
                1.0f,
                0.01f,
                true);
        assertEquals(0.05f, macroLow.opacity, 0.0001f);
        VirtualGamepadMacroButton macro10 = new VirtualGamepadMacroButton(
                "op-10",
                "Ten",
                VirtualGamepadMacroButton.MODE_CHORD,
                Arrays.asList("l2", "y"),
                20,
                Collections.emptyList(),
                false,
                false,
                0.4f,
                0.4f,
                1.0f,
                0.10f,
                true);
        assertEquals(0.10f, macro10.opacity, 0.0001f);

        // 2) Cross-platform .slgamepad export / import round-trip
        VirtualGamepadLayoutDocument src = VirtualGamepadLayoutStore.createDefaultDocument(0.85f, false, true);
        src.landscape.get(VirtualGamepadLayoutStore.KEY_A).opacity = 0.05f;
        src.landscape.get(VirtualGamepadLayoutStore.KEY_B).visible = false;
        src.portrait.get(VirtualGamepadLayoutStore.KEY_X).opacity = 0.12f;

        VirtualGamepadMacroButton seq = new VirtualGamepadMacroButton(
                "export-seq",
                "连招1",
                VirtualGamepadMacroButton.MODE_SEQUENCE,
                Collections.emptyList(),
                20,
                Arrays.asList(
                        new VirtualGamepadMacroButton.Step(Arrays.asList("l2", "b"), 70, 110),
                        new VirtualGamepadMacroButton.Step(Collections.singletonList("x"), 50, 0)),
                true,
                true,
                0.66f,
                0.38f,
                1.25f,
                0.05f,
                true);
        assertTrue(src.landscape.addMacro(seq));

        String exported = VirtualGamepadLayoutDocument.exportPresetToJson("PoE 2", src.landscape, src.portrait);
        assertNotNull(exported);
        assertTrue(exported.getBytes(java.nio.charset.StandardCharsets.UTF_8).length
                <= VirtualGamepadLayoutDocument.MAX_PRESET_FILE_BYTES);

        org.json.JSONObject envelope = new org.json.JSONObject(exported);
        assertEquals(VirtualGamepadLayoutDocument.PRESET_FILE_FORMAT, envelope.getString("format"));
        assertEquals(1, envelope.getInt("version"));
        assertEquals("PoE 2", envelope.getString("name"));
        assertTrue(envelope.getString("exportedAt").endsWith("Z"));
        assertNotNull(envelope.getJSONObject("landscape"));
        assertNotNull(envelope.getJSONObject("portrait"));

        VirtualGamepadLayoutDocument.CustomPreset imported = VirtualGamepadLayoutDocument.importPresetFromJson(exported);
        assertNotNull(imported);
        assertEquals("PoE 2", imported.name);
        assertTrue(imported.id.startsWith("preset_"));
        assertEquals(0.05f, imported.landscape.get(VirtualGamepadLayoutStore.KEY_A).opacity, 0.0001f);
        assertFalse(imported.landscape.get(VirtualGamepadLayoutStore.KEY_B).visible);
        assertEquals(0.12f, imported.portrait.get(VirtualGamepadLayoutStore.KEY_X).opacity, 0.0001f);
        VirtualGamepadMacroButton impSeq = imported.landscape.getMacroById("export-seq");
        assertNotNull(impSeq);
        assertEquals(2, impSeq.steps.size());
        assertTrue(impSeq.repeatWhileHeld);
        assertTrue(impSeq.hideSourceButtons);
        assertEquals(0.05f, impSeq.opacity, 0.0001f);

        // Cross-platform compatibility: iOS-exported profile with per-profile globalOpacity & single orientation
        String iosStyle = "{\"format\":\"sidelantern-gamepad-preset\",\"version\":1,\"name\":\"iOS PoE\","
                + "\"landscape\":{\"globalOpacity\":0.75,\"preset\":\"custom\","
                + "\"elements\":{\"a\":{\"cx\":0.7,\"cy\":0.6,\"scale\":1.1,\"opacity\":0.05,\"visible\":false}},"
                + "\"macros\":[]}}";
        VirtualGamepadLayoutDocument.CustomPreset fromIos = VirtualGamepadLayoutDocument.importPresetFromJson(iosStyle);
        assertEquals("iOS PoE", fromIos.name);
        assertFalse(fromIos.landscape.get(VirtualGamepadLayoutStore.KEY_A).visible);
        assertEquals(0.05f, fromIos.landscape.get(VirtualGamepadLayoutStore.KEY_A).opacity, 0.0001f);

        // 3) Validation rejections
        assertImportFails("{corrupt", VirtualGamepadLayoutDocument.PresetImportException.ErrorCode.INVALID_JSON);
        assertImportFails("", VirtualGamepadLayoutDocument.PresetImportException.ErrorCode.INVALID_JSON);
        assertImportFails("{\"format\":\"other\",\"version\":1,\"landscape\":{}}",
                VirtualGamepadLayoutDocument.PresetImportException.ErrorCode.INVALID_FORMAT);
        assertImportFails("{\"format\":\"sidelantern-gamepad-preset\",\"version\":2,\"landscape\":{}}",
                VirtualGamepadLayoutDocument.PresetImportException.ErrorCode.UNSUPPORTED_VERSION);
        assertImportFails("{\"format\":\"sidelantern-gamepad-preset\",\"version\":true,\"landscape\":{}}",
                VirtualGamepadLayoutDocument.PresetImportException.ErrorCode.UNSUPPORTED_VERSION);
        assertImportFails("{\"format\":\"sidelantern-gamepad-preset\",\"version\":1,\"name\":\"Empty\"}",
                VirtualGamepadLayoutDocument.PresetImportException.ErrorCode.MISSING_PROFILES);

        char[] hugeChars = new char[VirtualGamepadLayoutDocument.MAX_PRESET_FILE_BYTES + 1];
        Arrays.fill(hugeChars, ' ');
        assertImportFails(new String(hugeChars),
                VirtualGamepadLayoutDocument.PresetImportException.ErrorCode.FILE_TOO_LARGE);

        // 4) Duplicate name suffixing ("PoE 2" -> "PoE 2 (2)" -> "PoE 2 (3)"), 24-char clamp & cap-12 draft load
        VirtualGamepadLayoutDocument dest = VirtualGamepadLayoutStore.createDefaultDocument(0.85f, false, true);
        VirtualGamepadLayoutDocument.ImportResult r1 = dest.importCustomPreset(imported);
        assertTrue(r1.savedToList);
        assertEquals("PoE 2", r1.preset.name);
        assertFalse(dest.landscape.get(VirtualGamepadLayoutStore.KEY_B).visible);

        VirtualGamepadLayoutDocument.ImportResult r2 = dest.importCustomPreset(imported);
        assertTrue(r2.savedToList);
        assertEquals("PoE 2 (2)", r2.preset.name);
        assertNotEquals(r1.preset.id, r2.preset.id);

        VirtualGamepadLayoutDocument.ImportResult r3 = dest.importCustomPreset(imported);
        assertTrue(r3.savedToList);
        assertEquals("PoE 2 (3)", r3.preset.name);

        String maxLenName = "ABCDEFGHIJKLMNOPQRSTUVWX"; // 24 chars
        VirtualGamepadLayoutDocument.CustomPreset longPreset = new VirtualGamepadLayoutDocument.CustomPreset(
                null, maxLenName, src.landscape, src.portrait);
        VirtualGamepadLayoutDocument.ImportResult l1 = dest.importCustomPreset(longPreset);
        assertEquals(maxLenName, l1.preset.name);
        VirtualGamepadLayoutDocument.ImportResult l2 = dest.importCustomPreset(longPreset);
        assertEquals("ABCDEFGHIJKLMNOPQRST (2)", l2.preset.name);
        assertEquals(24, l2.preset.name.length());

        // Cap of 12: still loads into active draft, savedToList == false
        VirtualGamepadLayoutDocument full = VirtualGamepadLayoutStore.createDefaultDocument(0.85f, false, true);
        for (int i = 0; i < VirtualGamepadLayoutDocument.MAX_CUSTOM_PRESETS; i++) {
            assertNotNull(full.saveCurrentAsCustomPreset("Slot " + (i + 1)));
        }
        VirtualGamepadLayoutDocument.ImportResult atCap = full.importCustomPreset(imported);
        assertFalse(atCap.savedToList);
        assertEquals(VirtualGamepadLayoutDocument.MAX_CUSTOM_PRESETS, full.getCustomPresets().size());
        assertNull(full.activeCustomPresetId);
        assertNotNull(full.landscape.getMacroById("export-seq"));

        // Filename sanitization
        assertEquals("PoE 2 _ Boss_Run.slgamepad",
                VirtualGamepadLayoutDocument.sanitizePresetFilename("PoE 2 / Boss:Run"));
    }

    private static void assertImportFails(
            String payload,
            VirtualGamepadLayoutDocument.PresetImportException.ErrorCode expectedCode) {
        try {
            VirtualGamepadLayoutDocument.importPresetFromJson(payload);
            fail("Expected PresetImportException with code " + expectedCode);
        } catch (VirtualGamepadLayoutDocument.PresetImportException e) {
            assertEquals(expectedCode, e.errorCode);
        }
    }
}
