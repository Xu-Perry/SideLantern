package com.limelight.binding.input.virtual_controller;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.UUID;

/**
 * Cross-platform unified v1 schema document storing global opacity, separate
 * landscape and portrait virtual gamepad layout profiles, and optional named custom presets.
 */
public final class VirtualGamepadLayoutDocument {
    public static final int SCHEMA_VERSION = 1;
    public static final int MAX_CUSTOM_PRESETS = 12;
    public static final int MAX_CUSTOM_PRESET_NAME_LENGTH = 24;

    public static final class CustomPreset {
        public final String id;
        public final String name;
        public VirtualGamepadLayoutProfile landscape;
        public VirtualGamepadLayoutProfile portrait;

        public CustomPreset(
                String id,
                String name,
                VirtualGamepadLayoutProfile landscape,
                VirtualGamepadLayoutProfile portrait) {
            String trimmedId = id != null ? id.trim() : "";
            this.id = trimmedId.isEmpty() ? generateCustomPresetId() : trimmedId;
            this.name = sanitizeCustomPresetName(name, true);
            this.landscape = landscape != null
                    ? landscape.copy()
                    : VirtualGamepadLayoutStore.createPresetProfile(VirtualGamepadLayoutStore.PRESET_DEFAULT, false, false);
            this.portrait = portrait != null
                    ? portrait.copy()
                    : VirtualGamepadLayoutStore.createPresetProfile(VirtualGamepadLayoutStore.PRESET_DEFAULT, true, false);
        }

        public CustomPreset copy() {
            return new CustomPreset(id, name, landscape.copy(), portrait.copy());
        }

        public JSONObject toJson() throws JSONException {
            JSONObject obj = new JSONObject();
            obj.put("id", id);
            obj.put("name", name);
            obj.put("landscape", landscape.toJson());
            obj.put("portrait", portrait.toJson());
            return obj;
        }

        public static CustomPreset fromJson(
                JSONObject obj,
                VirtualGamepadLayoutProfile fallbackLandscape,
                VirtualGamepadLayoutProfile fallbackPortrait) {
            if (obj == null) {
                return null;
            }
            String parsedId = !obj.isNull("id") ? obj.optString("id", null) : null;
            String parsedName = !obj.isNull("name") ? obj.optString("name", "Preset") : "Preset";
            VirtualGamepadLayoutProfile parsedLandscape = VirtualGamepadLayoutProfile.fromJson(
                    obj.optJSONObject("landscape"), fallbackLandscape);
            VirtualGamepadLayoutProfile parsedPortrait = VirtualGamepadLayoutProfile.fromJson(
                    obj.optJSONObject("portrait"), fallbackPortrait);
            return new CustomPreset(parsedId, parsedName, parsedLandscape, parsedPortrait);
        }
    }

    public int version = SCHEMA_VERSION;
    public float globalOpacity;
    public VirtualGamepadLayoutProfile landscape;
    public VirtualGamepadLayoutProfile portrait;
    public String activeCustomPresetId = null;
    private final List<CustomPreset> customPresets = new ArrayList<>();

    public VirtualGamepadLayoutDocument(
            float globalOpacity,
            VirtualGamepadLayoutProfile landscape,
            VirtualGamepadLayoutProfile portrait) {
        this(globalOpacity, landscape, portrait, null, null);
    }

    public VirtualGamepadLayoutDocument(
            float globalOpacity,
            VirtualGamepadLayoutProfile landscape,
            VirtualGamepadLayoutProfile portrait,
            List<CustomPreset> customPresets,
            String activeCustomPresetId) {
        this.globalOpacity = VirtualGamepadElementLayout.clampOpacity(globalOpacity);
        this.landscape = landscape != null
                ? landscape
                : VirtualGamepadLayoutStore.createPresetProfile(VirtualGamepadLayoutStore.PRESET_DEFAULT, false, false);
        this.portrait = portrait != null
                ? portrait
                : VirtualGamepadLayoutStore.createPresetProfile(VirtualGamepadLayoutStore.PRESET_DEFAULT, true, false);
        setCustomPresets(customPresets);
        if (activeCustomPresetId != null) {
            String trimmed = activeCustomPresetId.trim();
            if (!trimmed.isEmpty() && getCustomPresetById(trimmed) != null) {
                this.activeCustomPresetId = trimmed;
            }
        }
    }

    public static String sanitizeCustomPresetName(String raw, boolean allowFallback) {
        if (raw == null) {
            return allowFallback ? "Preset" : null;
        }
        String trimmed = raw.trim();
        if (trimmed.isEmpty()) {
            return allowFallback ? "Preset" : null;
        }
        int cpCount = trimmed.codePointCount(0, trimmed.length());
        String clamped = cpCount > MAX_CUSTOM_PRESET_NAME_LENGTH
                ? trimmed.substring(0, trimmed.offsetByCodePoints(0, MAX_CUSTOM_PRESET_NAME_LENGTH)).trim()
                : trimmed;
        if (clamped.isEmpty()) {
            return allowFallback ? "Preset" : null;
        }
        return clamped;
    }

    public static String generateCustomPresetId() {
        String hex = UUID.randomUUID().toString().replace("-", "").toLowerCase(Locale.US);
        String shortHex = hex.length() >= 8 ? hex.substring(0, 8) : hex;
        return "preset_" + shortHex;
    }

    public VirtualGamepadLayoutProfile getProfile(boolean isPortrait) {
        return isPortrait ? portrait : landscape;
    }

    public void setProfile(boolean isPortrait, VirtualGamepadLayoutProfile profile) {
        if (profile == null) {
            return;
        }
        if (isPortrait) {
            portrait = profile;
        } else {
            landscape = profile;
        }
    }

    public List<CustomPreset> getCustomPresets() {
        return Collections.unmodifiableList(customPresets);
    }

    public void setCustomPresets(List<CustomPreset> presets) {
        customPresets.clear();
        if (presets != null) {
            Set<String> seenIds = new HashSet<>();
            for (int i = 0; i < presets.size() && customPresets.size() < MAX_CUSTOM_PRESETS; i++) {
                CustomPreset preset = presets.get(i);
                if (preset != null && seenIds.add(preset.id)) {
                    customPresets.add(preset.copy());
                }
            }
        }
        if (activeCustomPresetId != null && getCustomPresetById(activeCustomPresetId) == null) {
            activeCustomPresetId = null;
        }
    }

    public CustomPreset getCustomPresetById(String id) {
        if (id == null || id.isEmpty()) {
            return null;
        }
        for (int i = 0; i < customPresets.size(); i++) {
            CustomPreset preset = customPresets.get(i);
            if (id.equals(preset.id)) {
                return preset;
            }
        }
        return null;
    }

    public CustomPreset getActiveCustomPreset() {
        return getCustomPresetById(activeCustomPresetId);
    }

    public CustomPreset saveCurrentAsCustomPreset(String name) {
        String sanitized = sanitizeCustomPresetName(name, false);
        if (sanitized == null) {
            return null;
        }
        for (int i = 0; i < customPresets.size(); i++) {
            CustomPreset existing = customPresets.get(i);
            if (sanitized.equals(existing.name)) {
                CustomPreset updated = new CustomPreset(
                        existing.id, sanitized, landscape.copy(), portrait.copy());
                customPresets.set(i, updated);
                activeCustomPresetId = updated.id;
                return updated;
            }
        }
        if (customPresets.size() >= MAX_CUSTOM_PRESETS) {
            return null;
        }
        String newId = generateCustomPresetId();
        while (getCustomPresetById(newId) != null) {
            newId = generateCustomPresetId();
        }
        CustomPreset created = new CustomPreset(newId, sanitized, landscape.copy(), portrait.copy());
        customPresets.add(created);
        activeCustomPresetId = created.id;
        return created;
    }

    public boolean updateActiveCustomPreset() {
        if (activeCustomPresetId == null || activeCustomPresetId.isEmpty()) {
            return false;
        }
        for (int i = 0; i < customPresets.size(); i++) {
            CustomPreset existing = customPresets.get(i);
            if (activeCustomPresetId.equals(existing.id)) {
                CustomPreset updated = new CustomPreset(
                        existing.id, existing.name, landscape.copy(), portrait.copy());
                customPresets.set(i, updated);
                return true;
            }
        }
        return false;
    }

    public boolean applyCustomPreset(String id) {
        CustomPreset preset = getCustomPresetById(id);
        if (preset == null) {
            return false;
        }
        this.landscape = preset.landscape.copy();
        this.portrait = preset.portrait.copy();
        this.activeCustomPresetId = preset.id;
        return true;
    }

    public boolean deleteCustomPreset(String id) {
        if (id == null || id.isEmpty()) {
            return false;
        }
        for (int i = 0; i < customPresets.size(); i++) {
            if (id.equals(customPresets.get(i).id)) {
                customPresets.remove(i);
                if (id.equals(activeCustomPresetId)) {
                    activeCustomPresetId = null;
                }
                return true;
            }
        }
        return false;
    }

    public boolean hasSameContentAs(VirtualGamepadLayoutDocument other) {
        if (other == null) {
            return false;
        }
        if (this == other) {
            return true;
        }
        try {
            return toJsonString().equals(other.toJsonString());
        } catch (JSONException e) {
            return false;
        }
    }

    public VirtualGamepadLayoutDocument copy() {
        return new VirtualGamepadLayoutDocument(
                globalOpacity,
                landscape.copy(),
                portrait.copy(),
                customPresets,
                activeCustomPresetId);
    }

    public String toJsonString() throws JSONException {
        return toJson().toString();
    }

    public JSONObject toJson() throws JSONException {
        JSONObject root = new JSONObject();
        root.put("version", SCHEMA_VERSION);
        root.put("globalOpacity", Math.round(VirtualGamepadElementLayout.clampOpacity(globalOpacity) * 10000.0d) / 10000.0d);

        JSONObject profiles = new JSONObject();
        profiles.put("landscape", landscape.toJson());
        profiles.put("portrait", portrait.toJson());
        root.put("profiles", profiles);

        root.put("activeCustomPresetId", activeCustomPresetId != null ? activeCustomPresetId : JSONObject.NULL);
        JSONArray presetsArr = new JSONArray();
        int limit = Math.min(MAX_CUSTOM_PRESETS, customPresets.size());
        for (int i = 0; i < limit; i++) {
            presetsArr.put(customPresets.get(i).toJson());
        }
        root.put("customPresets", presetsArr);
        return root;
    }

    /**
     * Parses a v1 JSON layout string, falling back cleanly to defaults if the payload is
     * null, empty, malformed, or an unsupported schema version.
     */
    public static VirtualGamepadLayoutDocument fromJsonString(
            String json,
            float defaultGlobalOpacity,
            boolean showGuideByDefault) {
        VirtualGamepadLayoutDocument fallback = VirtualGamepadLayoutStore.createDefaultDocument(
                defaultGlobalOpacity, false, showGuideByDefault);
        if (json == null || json.trim().isEmpty()) {
            return fallback;
        }
        try {
            JSONObject root = new JSONObject(json);
            int version = root.optInt("version", -1);
            if (version != SCHEMA_VERSION) {
                return fallback;
            }
            double rawGlobal = root.optDouble("globalOpacity", Double.NaN);
            float parsedGlobalOpacity = (!Double.isNaN(rawGlobal) && !Double.isInfinite(rawGlobal))
                    ? VirtualGamepadElementLayout.clampOpacity((float) rawGlobal)
                    : fallback.globalOpacity;

            JSONObject profilesObj = root.optJSONObject("profiles");
            VirtualGamepadLayoutProfile parsedLandscape = profilesObj != null
                    ? VirtualGamepadLayoutProfile.fromJson(profilesObj.optJSONObject("landscape"), fallback.landscape)
                    : fallback.landscape;
            VirtualGamepadLayoutProfile parsedPortrait = profilesObj != null
                    ? VirtualGamepadLayoutProfile.fromJson(profilesObj.optJSONObject("portrait"), fallback.portrait)
                    : fallback.portrait;

            List<CustomPreset> parsedPresets = new ArrayList<>();
            if (root.has("customPresets") && !root.isNull("customPresets")) {
                JSONArray presetsArr = root.optJSONArray("customPresets");
                if (presetsArr != null) {
                    Set<String> seenIds = new HashSet<>();
                    for (int i = 0; i < presetsArr.length() && parsedPresets.size() < MAX_CUSTOM_PRESETS; i++) {
                        JSONObject presetJson = presetsArr.optJSONObject(i);
                        if (presetJson != null) {
                            CustomPreset parsed = CustomPreset.fromJson(presetJson, fallback.landscape, fallback.portrait);
                            if (parsed != null && seenIds.add(parsed.id)) {
                                parsedPresets.add(parsed);
                            }
                        }
                    }
                }
            }

            String parsedActiveId = null;
            if (root.has("activeCustomPresetId") && !root.isNull("activeCustomPresetId")) {
                Object rawActive = root.opt("activeCustomPresetId");
                if (rawActive instanceof String) {
                    String trimmed = ((String) rawActive).trim();
                    if (!trimmed.isEmpty()) {
                        parsedActiveId = trimmed;
                    }
                }
            }

            return new VirtualGamepadLayoutDocument(
                    parsedGlobalOpacity, parsedLandscape, parsedPortrait, parsedPresets, parsedActiveId);
        } catch (JSONException e) {
            return fallback;
        }
    }
}
