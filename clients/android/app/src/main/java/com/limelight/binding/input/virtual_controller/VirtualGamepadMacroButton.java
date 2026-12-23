package com.limelight.binding.input.virtual_controller;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.UUID;

/**
 * Cross-platform JSON model for a custom virtual gamepad macro button (Chord or Sequence)
 * stored inside {@link VirtualGamepadLayoutProfile#getMacros()}.
 */
public final class VirtualGamepadMacroButton {
    public static final int MAX_MACROS = 12;
    public static final int MAX_STEPS = 12;
    public static final int MIN_LABEL_LENGTH = 1;
    public static final int MAX_LABEL_LENGTH = 8;

    public static final String MODE_CHORD = "chord";
    public static final String MODE_SEQUENCE = "sequence";

    public static final int MIN_MODIFIER_LEAD_MS = 0;
    public static final int MAX_MODIFIER_LEAD_MS = 100;
    public static final int DEFAULT_MODIFIER_LEAD_MS = 40;

    public static final int MIN_HOLD_MS = 20;
    public static final int MAX_HOLD_MS = 2000;
    public static final int DEFAULT_HOLD_MS = 60;

    public static final int MIN_DELAY_AFTER_MS = 0;
    public static final int MAX_DELAY_AFTER_MS = 3000;
    public static final int DEFAULT_DELAY_AFTER_MS = 100;

    public static final String TOKEN_A = "a";
    public static final String TOKEN_B = "b";
    public static final String TOKEN_X = "x";
    public static final String TOKEN_Y = "y";
    public static final String TOKEN_L1 = "l1";
    public static final String TOKEN_R1 = "r1";
    public static final String TOKEN_L2 = "l2";
    public static final String TOKEN_R2 = "r2";
    public static final String TOKEN_L3 = "l3";
    public static final String TOKEN_R3 = "r3";
    public static final String TOKEN_START = "start";
    public static final String TOKEN_SELECT = "select";
    public static final String TOKEN_GUIDE = "guide";
    public static final String TOKEN_DPAD_UP = "dpad_up";
    public static final String TOKEN_DPAD_DOWN = "dpad_down";
    public static final String TOKEN_DPAD_LEFT = "dpad_left";
    public static final String TOKEN_DPAD_RIGHT = "dpad_right";

    public static final String[] CANONICAL_TOKENS = new String[]{
            TOKEN_A, TOKEN_B, TOKEN_X, TOKEN_Y,
            TOKEN_L1, TOKEN_R1, TOKEN_L2, TOKEN_R2,
            TOKEN_L3, TOKEN_R3,
            TOKEN_DPAD_UP, TOKEN_DPAD_DOWN, TOKEN_DPAD_LEFT, TOKEN_DPAD_RIGHT,
            TOKEN_START, TOKEN_SELECT, TOKEN_GUIDE
    };

    private static final Set<String> VALID_TOKEN_SET = Collections.unmodifiableSet(
            new LinkedHashSet<>(Arrays.asList(CANONICAL_TOKENS)));

    private static final String EDITOR_KEY_PREFIX = "macro:";

    /**
     * Single step within a sequence macro. Supports a single token or a simultaneous combo.
     */
    public static final class Step {
        public final List<String> inputs;
        public int holdMs;
        public int delayAfterMs;

        public Step(List<String> inputs, int holdMs, int delayAfterMs) {
            this.inputs = sanitizeTokens(inputs);
            this.holdMs = clampHoldMs(holdMs);
            this.delayAfterMs = clampDelayAfterMs(delayAfterMs);
        }

        public Step copy() {
            return new Step(new ArrayList<>(inputs), holdMs, delayAfterMs);
        }

        public JSONObject toJson() throws JSONException {
            JSONObject obj = new JSONObject();
            JSONArray arr = new JSONArray();
            for (String token : inputs) {
                arr.put(token);
            }
            obj.put("inputs", arr);
            obj.put("holdMs", clampHoldMs(holdMs));
            obj.put("delayAfterMs", clampDelayAfterMs(delayAfterMs));
            return obj;
        }

        public static Step fromJson(JSONObject obj) {
            if (obj == null) {
                return null;
            }
            List<String> parsedInputs = parseTokenArray(obj.optJSONArray("inputs"));
            int holdMs = obj.has("holdMs") && !obj.isNull("holdMs")
                    ? obj.optInt("holdMs", DEFAULT_HOLD_MS)
                    : DEFAULT_HOLD_MS;
            int delayAfterMs = obj.has("delayAfterMs") && !obj.isNull("delayAfterMs")
                    ? obj.optInt("delayAfterMs", DEFAULT_DELAY_AFTER_MS)
                    : DEFAULT_DELAY_AFTER_MS;
            return new Step(parsedInputs, holdMs, delayAfterMs);
        }
    }

    public String id;
    public String label;
    public String mode;
    public final List<String> chordInputs = new ArrayList<>();
    public int modifierLeadMs;
    public final List<Step> steps = new ArrayList<>();
    public boolean repeatWhileHeld;
    public boolean hideSourceButtons;

    public float cx;
    public float cy;
    public float scale;
    /** Nullable per-macro opacity override in [0.05, 1.0]. Null inherits globalOpacity. */
    public Float opacity;
    public boolean visible;

    public VirtualGamepadMacroButton(
            String id,
            String label,
            String mode,
            List<String> chordInputs,
            int modifierLeadMs,
            List<Step> steps,
            boolean repeatWhileHeld,
            boolean hideSourceButtons,
            float cx,
            float cy,
            float scale,
            Float opacity,
            boolean visible) {
        this.id = sanitizeId(id);
        this.label = clampLabel(label);
        this.mode = sanitizeMode(mode);
        this.chordInputs.addAll(sanitizeTokens(chordInputs));
        this.modifierLeadMs = clampModifierLeadMs(modifierLeadMs);
        if (steps != null) {
            int limit = Math.min(MAX_STEPS, steps.size());
            for (int i = 0; i < limit; i++) {
                Step step = steps.get(i);
                if (step != null) {
                    this.steps.add(step.copy());
                }
            }
        }
        this.repeatWhileHeld = repeatWhileHeld;
        this.hideSourceButtons = hideSourceButtons;
        this.cx = VirtualGamepadElementLayout.clampCoord(cx);
        this.cy = VirtualGamepadElementLayout.clampCoord(cy);
        this.scale = VirtualGamepadElementLayout.clampScale(scale);
        this.opacity = opacity == null ? null : VirtualGamepadElementLayout.clampOpacity(opacity);
        this.visible = visible;
    }

    public static VirtualGamepadMacroButton createChord(
            String id,
            String label,
            List<String> chordInputs,
            int modifierLeadMs,
            boolean hideSourceButtons,
            float cx,
            float cy) {
        return new VirtualGamepadMacroButton(
                id,
                label,
                MODE_CHORD,
                chordInputs,
                modifierLeadMs,
                Collections.emptyList(),
                false,
                hideSourceButtons,
                cx,
                cy,
                1.0f,
                null,
                true);
    }

    public static VirtualGamepadMacroButton createSequence(
            String id,
            String label,
            List<Step> steps,
            int modifierLeadMs,
            boolean repeatWhileHeld,
            boolean hideSourceButtons,
            float cx,
            float cy) {
        return new VirtualGamepadMacroButton(
                id,
                label,
                MODE_SEQUENCE,
                Collections.emptyList(),
                modifierLeadMs,
                steps,
                repeatWhileHeld,
                hideSourceButtons,
                cx,
                cy,
                1.0f,
                null,
                true);
    }

    public boolean isChordMode() {
        return MODE_CHORD.equals(mode);
    }

    public boolean isSequenceMode() {
        return MODE_SEQUENCE.equals(mode);
    }

    public float effectiveOpacity(float globalOpacity) {
        return opacity != null
                ? VirtualGamepadElementLayout.clampOpacity(opacity)
                : VirtualGamepadElementLayout.clampOpacity(globalOpacity);
    }

    /**
     * Returns all distinct canonical tokens referenced by this macro in its active mode.
     */
    public List<String> getReferencedTokens() {
        LinkedHashSet<String> set = new LinkedHashSet<>();
        if (isSequenceMode()) {
            for (Step step : steps) {
                if (step != null) {
                    set.addAll(step.inputs);
                }
            }
        } else {
            set.addAll(chordInputs);
        }
        return new ArrayList<>(set);
    }

    public VirtualGamepadMacroButton copy() {
        return new VirtualGamepadMacroButton(
                id,
                label,
                mode,
                new ArrayList<>(chordInputs),
                modifierLeadMs,
                steps,
                repeatWhileHeld,
                hideSourceButtons,
                cx,
                cy,
                scale,
                opacity,
                visible);
    }

    public JSONObject toJson() throws JSONException {
        JSONObject obj = new JSONObject();
        obj.put("id", sanitizeId(id));
        obj.put("label", clampLabel(label));
        obj.put("mode", sanitizeMode(mode));

        JSONArray chordArr = new JSONArray();
        for (String token : sanitizeTokens(chordInputs)) {
            chordArr.put(token);
        }
        obj.put("chordInputs", chordArr);
        obj.put("modifierLeadMs", clampModifierLeadMs(modifierLeadMs));

        JSONArray stepsArr = new JSONArray();
        int stepLimit = Math.min(MAX_STEPS, steps.size());
        for (int i = 0; i < stepLimit; i++) {
            Step step = steps.get(i);
            if (step != null) {
                stepsArr.put(step.toJson());
            }
        }
        obj.put("steps", stepsArr);

        obj.put("repeatWhileHeld", repeatWhileHeld);
        obj.put("hideSourceButtons", hideSourceButtons);
        obj.put("cx", round4(VirtualGamepadElementLayout.clampCoord(cx)));
        obj.put("cy", round4(VirtualGamepadElementLayout.clampCoord(cy)));
        obj.put("scale", round4(VirtualGamepadElementLayout.clampScale(scale)));
        if (opacity == null) {
            obj.put("opacity", JSONObject.NULL);
        } else {
            obj.put("opacity", round4(VirtualGamepadElementLayout.clampOpacity(opacity)));
        }
        obj.put("visible", visible);
        return obj;
    }

    public static VirtualGamepadMacroButton fromJson(JSONObject obj) {
        if (obj == null) {
            return null;
        }
        String id = obj.has("id") && !obj.isNull("id") ? obj.optString("id", "") : "";
        String label = obj.has("label") && !obj.isNull("label") ? obj.optString("label", "") : "";
        String mode = obj.has("mode") && !obj.isNull("mode") ? obj.optString("mode", MODE_CHORD) : MODE_CHORD;

        List<String> chordInputs = parseTokenArray(obj.optJSONArray("chordInputs"));
        int modifierLeadMs = obj.has("modifierLeadMs") && !obj.isNull("modifierLeadMs")
                ? obj.optInt("modifierLeadMs", DEFAULT_MODIFIER_LEAD_MS)
                : DEFAULT_MODIFIER_LEAD_MS;

        List<Step> steps = new ArrayList<>();
        JSONArray stepsArr = obj.optJSONArray("steps");
        if (stepsArr != null) {
            int limit = Math.min(MAX_STEPS, stepsArr.length());
            for (int i = 0; i < limit; i++) {
                Step step = Step.fromJson(stepsArr.optJSONObject(i));
                if (step != null) {
                    steps.add(step);
                }
            }
        }

        boolean repeatWhileHeld = obj.has("repeatWhileHeld") && !obj.isNull("repeatWhileHeld")
                && obj.optBoolean("repeatWhileHeld", false);
        boolean hideSourceButtons = obj.has("hideSourceButtons") && !obj.isNull("hideSourceButtons")
                && obj.optBoolean("hideSourceButtons", false);

        float cx = readFiniteFloat(obj, "cx", 0.5f);
        float cy = readFiniteFloat(obj, "cy", 0.5f);
        float scale = readFiniteFloat(obj, "scale", 1.0f);

        Float opacity;
        if (!obj.has("opacity") || obj.isNull("opacity")) {
            opacity = null;
        } else {
            double rawOp = obj.optDouble("opacity", Double.NaN);
            opacity = (Double.isNaN(rawOp) || Double.isInfinite(rawOp))
                    ? null
                    : VirtualGamepadElementLayout.clampOpacity((float) rawOp);
        }

        boolean visible = !obj.has("visible") || obj.isNull("visible") || obj.optBoolean("visible", true);

        return new VirtualGamepadMacroButton(
                id,
                label,
                mode,
                chordInputs,
                modifierLeadMs,
                steps,
                repeatWhileHeld,
                hideSourceButtons,
                cx,
                cy,
                scale,
                opacity,
                visible);
    }

    // ---- Token & key helpers ----

    public static boolean isValidToken(String token) {
        return token != null && VALID_TOKEN_SET.contains(token);
    }

    public static String normalizeToken(String raw) {
        if (raw == null) {
            return null;
        }
        String norm = raw.trim().toLowerCase(Locale.US);
        return VALID_TOKEN_SET.contains(norm) ? norm : null;
    }

    public static List<String> sanitizeTokens(List<String> tokens) {
        if (tokens == null || tokens.isEmpty()) {
            return new ArrayList<>();
        }
        LinkedHashSet<String> deduped = new LinkedHashSet<>();
        for (String raw : tokens) {
            String norm = normalizeToken(raw);
            if (norm != null) {
                deduped.add(norm);
            }
        }
        return new ArrayList<>(deduped);
    }

    public static boolean isModifierToken(String token) {
        return TOKEN_L1.equals(token)
                || TOKEN_R1.equals(token)
                || TOKEN_L2.equals(token)
                || TOKEN_R2.equals(token);
    }

    /**
     * Maps a canonical macro token to the corresponding canonical native layout element key.
     * D-Pad directions map to {@link VirtualGamepadLayoutStore#KEY_DPAD}; all others map 1:1.
     */
    public static String canonicalElementKeyForToken(String token) {
        String norm = normalizeToken(token);
        if (norm == null) {
            return null;
        }
        if (TOKEN_DPAD_UP.equals(norm)
                || TOKEN_DPAD_DOWN.equals(norm)
                || TOKEN_DPAD_LEFT.equals(norm)
                || TOKEN_DPAD_RIGHT.equals(norm)) {
            return VirtualGamepadLayoutStore.KEY_DPAD;
        }
        return norm;
    }

    public static String displayLabelForToken(String token) {
        return displayLabelForToken(token, false);
    }

    public static String displayLabelForToken(String token, boolean swapABXY) {
        if (token == null) {
            return "";
        }
        switch (token) {
            case TOKEN_A: return swapABXY ? "B" : "A";
            case TOKEN_B: return swapABXY ? "A" : "B";
            case TOKEN_X: return swapABXY ? "Y" : "X";
            case TOKEN_Y: return swapABXY ? "X" : "Y";
            case TOKEN_L1: return "LB";
            case TOKEN_R1: return "RB";
            case TOKEN_L2: return "LT";
            case TOKEN_R2: return "RT";
            case TOKEN_L3: return "L3";
            case TOKEN_R3: return "R3";
            case TOKEN_DPAD_UP: return "↑";
            case TOKEN_DPAD_DOWN: return "↓";
            case TOKEN_DPAD_LEFT: return "←";
            case TOKEN_DPAD_RIGHT: return "→";
            case TOKEN_START: return "Start";
            case TOKEN_SELECT: return "Select";
            case TOKEN_GUIDE: return "Guide";
            default: return token.toUpperCase(Locale.US);
        }
    }

    public static String formatTokenCombo(List<String> tokens) {
        return formatTokenCombo(tokens, false);
    }

    public static String formatTokenCombo(List<String> tokens, boolean swapABXY) {
        if (tokens == null || tokens.isEmpty()) {
            return "";
        }
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < tokens.size(); i++) {
            if (i > 0) {
                sb.append("+");
            }
            sb.append(displayLabelForToken(tokens.get(i), swapABXY));
        }
        return sb.toString();
    }

    public static String editorKeyForId(String macroId) {
        return EDITOR_KEY_PREFIX + (macroId != null ? macroId : "");
    }

    public static boolean isMacroEditorKey(String key) {
        return key != null && key.startsWith(EDITOR_KEY_PREFIX);
    }

    public static String macroIdFromEditorKey(String key) {
        if (!isMacroEditorKey(key)) {
            return null;
        }
        return key.substring(EDITOR_KEY_PREFIX.length());
    }

    public static String generateId() {
        return "macro_" + UUID.randomUUID().toString().replace("-", "").substring(0, 8);
    }

    // ---- Validation & clamping ----

    public static String sanitizeId(String id) {
        if (id == null) {
            return generateId();
        }
        String trimmed = id.trim();
        return trimmed.isEmpty() ? generateId() : trimmed;
    }

    public static String clampLabel(String label) {
        if (label == null) {
            return "Macro";
        }
        String trimmed = label.trim();
        if (trimmed.isEmpty()) {
            return "Macro";
        }
        int cpCount = trimmed.codePointCount(0, trimmed.length());
        String clamped = cpCount > MAX_LABEL_LENGTH
                ? trimmed.substring(0, trimmed.offsetByCodePoints(0, MAX_LABEL_LENGTH))
                : trimmed;
        String retrimmed = clamped.trim();
        return retrimmed.isEmpty() ? "Macro" : retrimmed;
    }

    public static String sanitizeMode(String mode) {
        if (MODE_SEQUENCE.equals(mode)) {
            return MODE_SEQUENCE;
        }
        return MODE_CHORD;
    }

    public static int clampModifierLeadMs(int value) {
        return Math.max(MIN_MODIFIER_LEAD_MS, Math.min(MAX_MODIFIER_LEAD_MS, value));
    }

    public static int clampHoldMs(int value) {
        return Math.max(MIN_HOLD_MS, Math.min(MAX_HOLD_MS, value));
    }

    public static int clampDelayAfterMs(int value) {
        return Math.max(MIN_DELAY_AFTER_MS, Math.min(MAX_DELAY_AFTER_MS, value));
    }

    private static List<String> parseTokenArray(JSONArray arr) {
        if (arr == null) {
            return new ArrayList<>();
        }
        LinkedHashSet<String> deduped = new LinkedHashSet<>();
        for (int i = 0; i < arr.length(); i++) {
            if (!arr.isNull(i)) {
                String norm = normalizeToken(arr.optString(i, null));
                if (norm != null) {
                    deduped.add(norm);
                }
            }
        }
        return new ArrayList<>(deduped);
    }

    private static float readFiniteFloat(JSONObject obj, String key, float fallback) {
        if (!obj.has(key) || obj.isNull(key)) {
            return fallback;
        }
        double val = obj.optDouble(key, Double.NaN);
        if (Double.isNaN(val) || Double.isInfinite(val)) {
            return fallback;
        }
        return (float) val;
    }

    private static double round4(float value) {
        return Math.round(value * 10000.0d) / 10000.0d;
    }
}
