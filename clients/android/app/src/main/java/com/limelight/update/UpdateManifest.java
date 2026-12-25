package com.limelight.update;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * Parsed Android APK release entry from {@code website/releases.json} along with
 * pure JVM version/channel/build-type evaluation rules.
 */
public final class UpdateManifest {
    public static final int SCHEMA_VERSION = 1;
    public static final int MAX_METADATA_BYTES = 262_144;
    public static final String PLATFORM_KEY = "android-apk";
    public static final String CHANNEL_PRERELEASE = "prerelease";
    public static final String CHANNEL_STABLE = "stable";

    public static final String PRIMARY_METADATA_URL = "https://sidelantern.com/releases.json";
    public static final String FALLBACK_METADATA_URL = "https://dl.sidelantern.com/releases.json";
    public static final String OFFICIAL_DOWNLOAD_PAGE_URL = "https://sidelantern.com/#download";

    public enum Decision {
        UPDATE_AVAILABLE,
        EXTERNAL_ONLY_BUILD,
        UP_TO_DATE,
        IGNORED_VERSION,
        UNSUPPORTED_MIN_SDK
    }

    public final String version;
    public final String channel;
    public final String tag;
    public final String publishedAt;
    public final int versionCode;
    public final int minSdk;
    public final String filename;
    public final String url;
    public final String fallbackUrl;
    public final String sha256;
    public final long sizeBytes;
    public final List<String> notesZh;
    public final List<String> notesEn;

    public UpdateManifest(String version,
                          String channel,
                          String tag,
                          String publishedAt,
                          int versionCode,
                          int minSdk,
                          String filename,
                          String url,
                          String fallbackUrl,
                          String sha256,
                          long sizeBytes,
                          List<String> notesZh,
                          List<String> notesEn) {
        this.version = version;
        this.channel = channel;
        this.tag = tag;
        this.publishedAt = publishedAt;
        this.versionCode = versionCode;
        this.minSdk = minSdk;
        this.filename = filename;
        this.url = url;
        this.fallbackUrl = fallbackUrl;
        this.sha256 = sha256;
        this.sizeBytes = sizeBytes;
        this.notesZh = Collections.unmodifiableList(new ArrayList<>(notesZh));
        this.notesEn = Collections.unmodifiableList(new ArrayList<>(notesEn));
    }

    /**
     * Parses and strictly validates the {@code platforms["android-apk"]} entry from
     * a {@code releases.json} payload.
     */
    public static UpdateManifest parseAndroidManifest(String jsonText) throws IllegalArgumentException {
        if (jsonText == null || jsonText.trim().isEmpty()) {
            throw new IllegalArgumentException("Empty releases metadata");
        }
        final JSONObject root;
        try {
            root = new JSONObject(jsonText);
        } catch (JSONException e) {
            throw new IllegalArgumentException("Invalid releases metadata JSON: " + e.getMessage(), e);
        }

        int schemaVersion = root.optInt("schemaVersion", -1);
        if (schemaVersion != SCHEMA_VERSION) {
            throw new IllegalArgumentException("Unsupported schemaVersion: " + schemaVersion);
        }

        JSONObject platforms = root.optJSONObject("platforms");
        if (platforms == null) {
            throw new IllegalArgumentException("Missing platforms object");
        }

        JSONObject android = platforms.optJSONObject(PLATFORM_KEY);
        if (android == null) {
            throw new IllegalArgumentException("Missing " + PLATFORM_KEY + " entry");
        }

        String version = requireNonEmptyString(android, "version");
        String channel = requireNonEmptyString(android, "channel");
        if (!CHANNEL_PRERELEASE.equals(channel) && !CHANNEL_STABLE.equals(channel)) {
            throw new IllegalArgumentException("Invalid channel: " + channel);
        }
        String expectedChannel = deriveChannel(version);
        if (!expectedChannel.equals(channel)) {
            throw new IllegalArgumentException("Channel " + channel + " does not match version " + version);
        }

        String tag = android.has("tag") && !android.isNull("tag")
                ? requireNonEmptyString(android, "tag")
                : "v" + version;
        if (!("v" + version).equals(tag)) {
            throw new IllegalArgumentException("Tag " + tag + " does not match version " + version);
        }

        String publishedAt = android.optString("publishedAt", "").trim();
        int versionCode = requirePositiveInt(android, "versionCode");
        int minSdk = requirePositiveInt(android, "minSdk");

        String filename = requireNonEmptyString(android, "filename");
        if (!UpdateSecurity.isSafeApkFilename(filename)) {
            throw new IllegalArgumentException("Unsafe filename: " + filename);
        }

        String url = requireNonEmptyString(android, "url");
        if (!UpdateSecurity.isAllowedDownloadUrl(url)) {
            throw new IllegalArgumentException("Disallowed download url: " + url);
        }

        String fallbackUrl = requireNonEmptyString(android, "fallbackUrl");
        if (!UpdateSecurity.isAllowedDownloadUrl(fallbackUrl)) {
            throw new IllegalArgumentException("Disallowed fallbackUrl: " + fallbackUrl);
        }

        String sha256 = requireNonEmptyString(android, "sha256");
        if (!UpdateSecurity.isValidSha256Hex(sha256)) {
            throw new IllegalArgumentException("Invalid sha256 digest");
        }

        long sizeBytes = requirePositiveLong(android, "sizeBytes");

        JSONObject notesObj = android.optJSONObject("notes");
        if (notesObj == null) {
            throw new IllegalArgumentException("Missing notes object");
        }
        List<String> notesZh = parseNotesArray(notesObj, "zh");
        List<String> notesEn = parseNotesArray(notesObj, "en");
        if (notesZh.isEmpty() || notesEn.isEmpty()) {
            throw new IllegalArgumentException("Both notes.zh and notes.en must be non-empty");
        }

        return new UpdateManifest(
                version, channel, tag, publishedAt, versionCode, minSdk,
                filename, url, fallbackUrl, sha256, sizeBytes, notesZh, notesEn);
    }

    /**
     * Returns localized release notes bullets, falling back cleanly if needed.
     */
    public List<String> getLocalizedNotes(boolean preferChinese) {
        if (preferChinese) {
            return notesZh.isEmpty() ? notesEn : notesZh;
        }
        return notesEn.isEmpty() ? notesZh : notesEn;
    }

    /**
     * Formats release notes as newline-separated bullet lines.
     */
    public String formatNotesText(boolean preferChinese) {
        List<String> notes = getLocalizedNotes(preferChinese);
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < notes.size(); i++) {
            if (i > 0) {
                sb.append('\n');
            }
            sb.append("• ").append(notes.get(i));
        }
        return sb.toString();
    }

    /**
     * Derives {@code "prerelease"} or {@code "stable"} from a version string.
     */
    public static String deriveChannel(String versionName) {
        if (versionName == null) {
            return CHANNEL_STABLE;
        }
        String normalized = versionName.trim();
        if (normalized.startsWith("v") || normalized.startsWith("V")) {
            normalized = normalized.substring(1);
        }
        int plusIdx = normalized.indexOf('+');
        if (plusIdx >= 0) {
            normalized = normalized.substring(0, plusIdx);
        }
        return normalized.contains("-") ? CHANNEL_PRERELEASE : CHANNEL_STABLE;
    }

    /**
     * Applies channel gating: prerelease ({@code -rc}) builds track both prerelease and stable
     * releases; stable builds track stable releases only.
     */
    public static boolean isChannelAllowed(String localVersionName, String remoteChannel) {
        if (!CHANNEL_PRERELEASE.equals(remoteChannel) && !CHANNEL_STABLE.equals(remoteChannel)) {
            return false;
        }
        String localChannel = deriveChannel(localVersionName);
        if (CHANNEL_PRERELEASE.equals(localChannel)) {
            return true;
        }
        return CHANNEL_STABLE.equals(remoteChannel);
    }

    /**
     * Returns {@code false} for root flavor builds or {@code .debug} builds whose package ID /
     * signing key differs from the official release APK.
     */
    public static boolean isInPlaceInstallAllowed(boolean isRootBuild, String applicationId) {
        if (isRootBuild) {
            return false;
        }
        return applicationId == null || !applicationId.endsWith(".debug");
    }

    /**
     * Evaluates whether a parsed remote manifest should prompt, show external-only notice,
     * be ignored, or report up-to-date.
     */
    public static Decision evaluateUpdate(UpdateManifest remote,
                                          int localVersionCode,
                                          String localVersionName,
                                          int localSdkInt,
                                          boolean isRootBuild,
                                          String applicationId,
                                          String ignoredVersion,
                                          boolean manualCheck) {
        if (remote == null) {
            return Decision.UP_TO_DATE;
        }
        if (!isChannelAllowed(localVersionName, remote.channel)) {
            return Decision.UP_TO_DATE;
        }
        if (remote.versionCode <= localVersionCode) {
            return Decision.UP_TO_DATE;
        }
        if (remote.minSdk > localSdkInt) {
            return Decision.UNSUPPORTED_MIN_SDK;
        }
        if (!manualCheck && UpdateStore.isVersionIgnored(ignoredVersion, remote.version)) {
            return Decision.IGNORED_VERSION;
        }
        if (!isInPlaceInstallAllowed(isRootBuild, applicationId)) {
            return Decision.EXTERNAL_ONLY_BUILD;
        }
        return Decision.UPDATE_AVAILABLE;
    }

    private static String requireNonEmptyString(JSONObject obj, String key) {
        if (!obj.has(key) || obj.isNull(key)) {
            throw new IllegalArgumentException("Missing field: " + key);
        }
        Object raw = obj.opt(key);
        if (!(raw instanceof String)) {
            throw new IllegalArgumentException("Field " + key + " must be a string");
        }
        String value = ((String) raw).trim();
        if (value.isEmpty()) {
            throw new IllegalArgumentException("Empty field: " + key);
        }
        return value;
    }

    private static int requirePositiveInt(JSONObject obj, String key) {
        if (!obj.has(key) || obj.isNull(key)) {
            throw new IllegalArgumentException("Missing field: " + key);
        }
        Object raw = obj.opt(key);
        if (!(raw instanceof Number)) {
            throw new IllegalArgumentException("Field " + key + " must be an integer");
        }
        double d = ((Number) raw).doubleValue();
        int value = ((Number) raw).intValue();
        if (d != value || value <= 0) {
            throw new IllegalArgumentException("Field " + key + " must be a positive integer");
        }
        return value;
    }

    private static long requirePositiveLong(JSONObject obj, String key) {
        if (!obj.has(key) || obj.isNull(key)) {
            throw new IllegalArgumentException("Missing field: " + key);
        }
        Object raw = obj.opt(key);
        if (!(raw instanceof Number)) {
            throw new IllegalArgumentException("Field " + key + " must be an integer");
        }
        double d = ((Number) raw).doubleValue();
        long value = ((Number) raw).longValue();
        if (d != value || value <= 0L) {
            throw new IllegalArgumentException("Field " + key + " must be a positive integer");
        }
        return value;
    }

    private static List<String> parseNotesArray(JSONObject notesObj, String langKey) {
        JSONArray arr = notesObj.optJSONArray(langKey);
        if (arr == null) {
            throw new IllegalArgumentException("Missing notes." + langKey + " array");
        }
        List<String> lines = new ArrayList<>();
        for (int i = 0; i < arr.length(); i++) {
            Object raw = arr.opt(i);
            if (!(raw instanceof String)) {
                throw new IllegalArgumentException("notes." + langKey + "[" + i + "] must be a string");
            }
            String line = ((String) raw).trim();
            if (!line.isEmpty()) {
                lines.add(line);
            }
        }
        return lines;
    }
}
