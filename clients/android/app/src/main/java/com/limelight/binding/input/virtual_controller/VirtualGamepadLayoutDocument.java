package com.limelight.binding.input.virtual_controller;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Date;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.TimeZone;
import java.util.UUID;

/**
 * Cross-platform unified v1 schema document storing global opacity, separate
 * landscape and portrait virtual gamepad layout profiles, and optional named custom presets.
 */
public final class VirtualGamepadLayoutDocument {
    public static final int SCHEMA_VERSION = 1;
    public static final int MAX_CUSTOM_PRESETS = 12;
    public static final int MAX_CUSTOM_PRESET_NAME_LENGTH = 24;

    public static final String PRESET_FILE_FORMAT = "sidelantern-gamepad-preset";
    public static final int PRESET_FILE_VERSION = 1;
    public static final int MAX_PRESET_FILE_BYTES = 256 * 1024;

    public static final class PresetImportException extends Exception {
        public enum ErrorCode {
            FILE_TOO_LARGE,
            INVALID_JSON,
            INVALID_FORMAT,
            UNSUPPORTED_VERSION,
            MISSING_PROFILES
        }

        public final ErrorCode errorCode;

        public PresetImportException(ErrorCode errorCode, String message) {
            super(message);
            this.errorCode = errorCode;
        }
    }

    public static final class ImportResult {
        public final CustomPreset preset;
        public final boolean savedToList;

        public ImportResult(CustomPreset preset, boolean savedToList) {
            this.preset = preset;
            this.savedToList = savedToList;
        }
    }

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

    // ---- Cross-platform .slgamepad preset file export / import ----

    private static String truncateCodePoints(String str, int maxCodePoints) {
        if (str == null || str.isEmpty() || maxCodePoints <= 0) {
            return "";
        }
        int cpCount = str.codePointCount(0, str.length());
        if (cpCount <= maxCodePoints) {
            return str;
        }
        return str.substring(0, str.offsetByCodePoints(0, maxCodePoints));
    }

    public static String deduplicatePresetName(String baseName, List<CustomPreset> existingPresets) {
        String sanitized = sanitizeCustomPresetName(baseName, true);
        Set<String> existingNames = new HashSet<>();
        if (existingPresets != null) {
            for (int i = 0; i < existingPresets.size(); i++) {
                CustomPreset p = existingPresets.get(i);
                if (p != null && p.name != null) {
                    existingNames.add(p.name);
                }
            }
        }
        if (!existingNames.contains(sanitized)) {
            return sanitized;
        }
        for (int n = 2; n < 10000; n++) {
            String suffix = " (" + n + ")";
            int suffixLen = suffix.codePointCount(0, suffix.length());
            int maxBaseLen = Math.max(1, MAX_CUSTOM_PRESET_NAME_LENGTH - suffixLen);
            String prefix = truncateCodePoints(sanitized, maxBaseLen).trim();
            if (prefix.isEmpty()) {
                prefix = "Preset";
            }
            String candidate = prefix + suffix;
            if (!existingNames.contains(candidate)) {
                return candidate;
            }
        }
        return sanitized;
    }

    public static String sanitizePresetFilename(String name) {
        String safeName = sanitizeCustomPresetName(name, true);
        StringBuilder sb = new StringBuilder(safeName.length());
        for (int i = 0; i < safeName.length(); i++) {
            char ch = safeName.charAt(i);
            if (ch < 0x20 || ch == '/' || ch == '\\' || ch == ':' || ch == '*'
                    || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') {
                sb.append('_');
            } else {
                sb.append(ch);
            }
        }
        String cleaned = sb.toString().trim();
        while (cleaned.startsWith(".")) {
            cleaned = cleaned.substring(1).trim();
        }
        while (cleaned.endsWith(".")) {
            cleaned = cleaned.substring(0, cleaned.length() - 1).trim();
        }
        if (cleaned.isEmpty()) {
            cleaned = "SideLantern-Preset";
        }
        return cleaned + ".slgamepad";
    }

    public static String exportPresetToJson(
            String name,
            VirtualGamepadLayoutProfile landscape,
            VirtualGamepadLayoutProfile portrait) throws JSONException {
        String safeName = sanitizeCustomPresetName(name, true);
        VirtualGamepadLayoutProfile land = landscape != null
                ? landscape
                : VirtualGamepadLayoutStore.createPresetProfile(VirtualGamepadLayoutStore.PRESET_DEFAULT, false, false);
        VirtualGamepadLayoutProfile port = portrait != null
                ? portrait
                : VirtualGamepadLayoutStore.createPresetProfile(VirtualGamepadLayoutStore.PRESET_DEFAULT, true, false);

        SimpleDateFormat iso = new SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss'Z'", Locale.US);
        iso.setTimeZone(TimeZone.getTimeZone("UTC"));

        JSONObject root = new JSONObject();
        root.put("format", PRESET_FILE_FORMAT);
        root.put("version", PRESET_FILE_VERSION);
        root.put("name", safeName);
        root.put("exportedAt", iso.format(new Date()));
        root.put("landscape", land.toJson());
        root.put("portrait", port.toJson());
        return root.toString(2);
    }

    public static CustomPreset importPresetFromJson(String jsonString) throws PresetImportException {
        if (jsonString == null) {
            throw new PresetImportException(
                    PresetImportException.ErrorCode.INVALID_JSON,
                    "Preset file is empty.");
        }
        byte[] utf8Bytes = jsonString.getBytes(StandardCharsets.UTF_8);
        if (utf8Bytes.length > MAX_PRESET_FILE_BYTES) {
            throw new PresetImportException(
                    PresetImportException.ErrorCode.FILE_TOO_LARGE,
                    "Preset file exceeds the 256 KiB size limit.");
        }
        if (jsonString.trim().isEmpty()) {
            throw new PresetImportException(
                    PresetImportException.ErrorCode.INVALID_JSON,
                    "Preset file is empty.");
        }

        final JSONObject root;
        try {
            root = new JSONObject(jsonString);
        } catch (JSONException e) {
            throw new PresetImportException(
                    PresetImportException.ErrorCode.INVALID_JSON,
                    "Preset file is not valid JSON.");
        }

        Object rawFormat = root.opt("format");
        if (!(rawFormat instanceof String) || !PRESET_FILE_FORMAT.equals(rawFormat)) {
            throw new PresetImportException(
                    PresetImportException.ErrorCode.INVALID_FORMAT,
                    "Unsupported file format. Expected sidelantern-gamepad-preset.");
        }

        Object rawVersion = root.opt("version");
        boolean validVersion = false;
        if (rawVersion instanceof Number) {
            double v = ((Number) rawVersion).doubleValue();
            if (!Double.isNaN(v) && !Double.isInfinite(v) && Math.floor(v) == v
                    && v >= 1.0d && v <= (double) PRESET_FILE_VERSION) {
                validVersion = true;
            }
        }
        if (!validVersion) {
            throw new PresetImportException(
                    PresetImportException.ErrorCode.UNSUPPORTED_VERSION,
                    "Unsupported preset file version.");
        }

        JSONObject landscapeObj = root.optJSONObject("landscape");
        JSONObject portraitObj = root.optJSONObject("portrait");
        if (landscapeObj == null && portraitObj == null) {
            throw new PresetImportException(
                    PresetImportException.ErrorCode.MISSING_PROFILES,
                    "Preset file does not contain landscape or portrait layout profiles.");
        }

        VirtualGamepadLayoutProfile fallbackLand = VirtualGamepadLayoutStore.createPresetProfile(
                VirtualGamepadLayoutStore.PRESET_DEFAULT, false, false);
        VirtualGamepadLayoutProfile fallbackPort = VirtualGamepadLayoutStore.createPresetProfile(
                VirtualGamepadLayoutStore.PRESET_DEFAULT, true, false);
        VirtualGamepadLayoutProfile parsedLand = landscapeObj != null
                ? VirtualGamepadLayoutProfile.fromJson(landscapeObj, fallbackLand)
                : fallbackLand;
        VirtualGamepadLayoutProfile parsedPort = portraitObj != null
                ? VirtualGamepadLayoutProfile.fromJson(portraitObj, fallbackPort)
                : fallbackPort;

        String rawName = (!root.isNull("name") && root.opt("name") instanceof String)
                ? (String) root.opt("name")
                : "Preset";
        return new CustomPreset(generateCustomPresetId(), rawName, parsedLand, parsedPort);
    }

    public ImportResult importCustomPreset(CustomPreset imported) {
        if (imported == null) {
            return null;
        }
        this.landscape = imported.landscape.copy();
        this.portrait = imported.portrait.copy();

        String uniqueName = deduplicatePresetName(imported.name, customPresets);
        String freshId = generateCustomPresetId();
        while (getCustomPresetById(freshId) != null) {
            freshId = generateCustomPresetId();
        }
        CustomPreset copy = new CustomPreset(freshId, uniqueName, this.landscape.copy(), this.portrait.copy());
        if (customPresets.size() < MAX_CUSTOM_PRESETS) {
            customPresets.add(copy);
            activeCustomPresetId = copy.id;
            return new ImportResult(copy, true);
        } else {
            activeCustomPresetId = null;
            return new ImportResult(copy, false);
        }
    }
}
