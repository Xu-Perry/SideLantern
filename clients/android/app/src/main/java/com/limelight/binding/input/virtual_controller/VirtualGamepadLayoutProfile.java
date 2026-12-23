package com.limelight.binding.input.virtual_controller;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * Orientation-specific virtual gamepad layout profile holding normalized coordinates,
 * scale, opacity override, and visibility for every canonical control element, plus
 * optional custom macro buttons.
 */
public final class VirtualGamepadLayoutProfile {
    public String presetId;
    private final LinkedHashMap<String, VirtualGamepadElementLayout> elements = new LinkedHashMap<>();
    private final List<VirtualGamepadMacroButton> macros = new ArrayList<>();

    public VirtualGamepadLayoutProfile(String presetId) {
        this.presetId = presetId != null ? presetId : VirtualGamepadLayoutStore.PRESET_DEFAULT;
    }

    public VirtualGamepadElementLayout get(String key) {
        return elements.get(key);
    }

    public void put(String key, VirtualGamepadElementLayout layout) {
        if (key != null && layout != null) {
            elements.put(key, layout);
        }
    }

    public Map<String, VirtualGamepadElementLayout> getElements() {
        return Collections.unmodifiableMap(elements);
    }

    public List<VirtualGamepadMacroButton> getMacros() {
        return Collections.unmodifiableList(macros);
    }

    public VirtualGamepadMacroButton getMacroById(String id) {
        if (id == null) {
            return null;
        }
        for (int i = 0; i < macros.size(); i++) {
            VirtualGamepadMacroButton m = macros.get(i);
            if (id.equals(m.id)) {
                return m;
            }
        }
        return null;
    }

    public boolean addMacro(VirtualGamepadMacroButton macro) {
        if (macro == null) {
            return false;
        }
        for (int i = 0; i < macros.size(); i++) {
            if (macro.id.equals(macros.get(i).id)) {
                macros.set(i, macro);
                return true;
            }
        }
        if (macros.size() >= VirtualGamepadMacroButton.MAX_MACROS) {
            return false;
        }
        macros.add(macro);
        return true;
    }

    public boolean updateMacro(VirtualGamepadMacroButton macro) {
        if (macro == null) {
            return false;
        }
        for (int i = 0; i < macros.size(); i++) {
            if (macro.id.equals(macros.get(i).id)) {
                macros.set(i, macro);
                return true;
            }
        }
        return false;
    }

    public boolean removeMacro(String id) {
        if (id == null) {
            return false;
        }
        for (int i = 0; i < macros.size(); i++) {
            if (id.equals(macros.get(i).id)) {
                macros.remove(i);
                return true;
            }
        }
        return false;
    }

    public void setMacros(List<VirtualGamepadMacroButton> newMacros) {
        macros.clear();
        if (newMacros == null) {
            return;
        }
        int limit = Math.min(VirtualGamepadMacroButton.MAX_MACROS, newMacros.size());
        for (int i = 0; i < limit; i++) {
            VirtualGamepadMacroButton m = newMacros.get(i);
            if (m != null) {
                macros.add(m.copy());
            }
        }
    }

    public void clearMacros() {
        macros.clear();
    }

    public VirtualGamepadLayoutProfile copy() {
        VirtualGamepadLayoutProfile clone = new VirtualGamepadLayoutProfile(presetId);
        for (Map.Entry<String, VirtualGamepadElementLayout> entry : elements.entrySet()) {
            clone.put(entry.getKey(), entry.getValue().copy());
        }
        for (VirtualGamepadMacroButton macro : macros) {
            clone.addMacro(macro.copy());
        }
        return clone;
    }

    public JSONObject toJson() throws JSONException {
        JSONObject root = new JSONObject();
        root.put("preset", presetId != null ? presetId : VirtualGamepadLayoutStore.PRESET_CUSTOM);
        JSONObject elemsObj = new JSONObject();
        for (Map.Entry<String, VirtualGamepadElementLayout> entry : elements.entrySet()) {
            elemsObj.put(entry.getKey(), entry.getValue().toJson());
        }
        root.put("elements", elemsObj);

        JSONArray macrosArr = new JSONArray();
        int limit = Math.min(VirtualGamepadMacroButton.MAX_MACROS, macros.size());
        for (int i = 0; i < limit; i++) {
            macrosArr.put(macros.get(i).toJson());
        }
        root.put("macros", macrosArr);
        return root;
    }

    public static VirtualGamepadLayoutProfile fromJson(
            JSONObject obj,
            VirtualGamepadLayoutProfile fallbackProfile) {
        VirtualGamepadLayoutProfile base = fallbackProfile != null
                ? fallbackProfile.copy()
                : new VirtualGamepadLayoutProfile(VirtualGamepadLayoutStore.PRESET_DEFAULT);
        if (obj == null) {
            return base;
        }
        if (!obj.isNull("preset")) {
            String parsedPreset = obj.optString("preset", base.presetId);
            if (parsedPreset != null && !parsedPreset.isEmpty()) {
                base.presetId = parsedPreset;
            }
        }
        JSONObject elemsObj = obj.optJSONObject("elements");
        if (elemsObj != null) {
            for (String key : VirtualGamepadLayoutStore.CANONICAL_KEYS) {
                VirtualGamepadElementLayout fallbackElem = base.get(key);
                JSONObject elemJson = elemsObj.optJSONObject(key);
                if (elemJson != null) {
                    base.put(key, VirtualGamepadElementLayout.fromJson(elemJson, fallbackElem));
                }
            }
        }

        if (obj.has("macros") && !obj.isNull("macros")) {
            JSONArray macrosArr = obj.optJSONArray("macros");
            base.clearMacros();
            if (macrosArr != null) {
                for (int i = 0; i < macrosArr.length()
                        && base.macros.size() < VirtualGamepadMacroButton.MAX_MACROS; i++) {
                    JSONObject macroJson = macrosArr.optJSONObject(i);
                    if (macroJson != null) {
                        VirtualGamepadMacroButton parsed = VirtualGamepadMacroButton.fromJson(macroJson);
                        if (parsed != null) {
                            base.addMacro(parsed);
                        }
                    }
                }
            }
        }
        return base;
    }
}
