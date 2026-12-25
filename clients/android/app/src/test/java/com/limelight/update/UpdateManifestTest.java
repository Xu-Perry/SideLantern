package com.limelight.update;

import org.junit.Test;

import java.util.List;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class UpdateManifestTest {
    private static final String VALID_SHA256 =
            "ed93f6f77576d50986e90422dbd7f30327f7ededc037f9325e3309d7e84f13e1";

    private static String buildSampleJson(int schemaVersion,
                                          String version,
                                          String channel,
                                          String tag,
                                          int versionCode,
                                          int minSdk,
                                          String filename,
                                          String url,
                                          String fallbackUrl,
                                          String sha256,
                                          long sizeBytes) {
        return "{"
                + "\"schemaVersion\":" + schemaVersion + ","
                + "\"platforms\":{"
                + "\"android-apk\":{"
                + "\"version\":\"" + version + "\","
                + "\"channel\":\"" + channel + "\","
                + "\"tag\":\"" + tag + "\","
                + "\"publishedAt\":\"2026-12-25T03:23:25Z\","
                + "\"versionCode\":" + versionCode + ","
                + "\"minSdk\":" + minSdk + ","
                + "\"filename\":\"" + filename + "\","
                + "\"url\":\"" + url + "\","
                + "\"fallbackUrl\":\"" + fallbackUrl + "\","
                + "\"sha256\":\"" + sha256 + "\","
                + "\"sizeBytes\":" + sizeBytes + ","
                + "\"notes\":{"
                + "\"zh\":[\"竖屏串流体验优化\",\"修复已知问题\"],"
                + "\"en\":[\"Improved portrait streaming\",\"Bug fixes\"]"
                + "}"
                + "}"
                + "}"
                + "}";
    }

    private static UpdateManifest samplePrerelease(int versionCode, int minSdk) {
        String json = buildSampleJson(
                1,
                "0.0.5-rc.9",
                "prerelease",
                "v0.0.5-rc.9",
                versionCode,
                minSdk,
                "SideLantern-0.0.5-rc.9-android.apk",
                "https://dl.sidelantern.com/v0.0.5-rc.9/SideLantern-0.0.5-rc.9-android.apk",
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.9/SideLantern-0.0.5-rc.9-android.apk",
                VALID_SHA256,
                53515223L);
        return UpdateManifest.parseAndroidManifest(json);
    }

    private static UpdateManifest sampleStable(int versionCode, int minSdk) {
        String json = buildSampleJson(
                1,
                "0.0.5",
                "stable",
                "v0.0.5",
                versionCode,
                minSdk,
                "SideLantern-0.0.5-android.apk",
                "https://dl.sidelantern.com/v0.0.5/SideLantern-0.0.5-android.apk",
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/SideLantern-0.0.5-android.apk",
                VALID_SHA256,
                54000000L);
        return UpdateManifest.parseAndroidManifest(json);
    }

    @Test
    public void parseValidAndroidManifestAndLocalizedNotes() {
        UpdateManifest m = samplePrerelease(330, 21);
        assertEquals("0.0.5-rc.9", m.version);
        assertEquals("prerelease", m.channel);
        assertEquals("v0.0.5-rc.9", m.tag);
        assertEquals(330, m.versionCode);
        assertEquals(21, m.minSdk);
        assertEquals("SideLantern-0.0.5-rc.9-android.apk", m.filename);
        assertEquals(53515223L, m.sizeBytes);
        assertEquals(VALID_SHA256, m.sha256);

        List<String> zh = m.getLocalizedNotes(true);
        List<String> en = m.getLocalizedNotes(false);
        assertEquals(2, zh.size());
        assertEquals(2, en.size());
        assertEquals("• 竖屏串流体验优化\n• 修复已知问题", m.formatNotesText(true));
        assertEquals("• Improved portrait streaming\n• Bug fixes", m.formatNotesText(false));
    }

    @Test
    public void parseRejectsInvalidSchemaAndFields() {
        // Unsupported schema version
        expectParseFailure(buildSampleJson(
                2, "0.0.5-rc.9", "prerelease", "v0.0.5-rc.9", 330, 21,
                "SideLantern.apk",
                "https://dl.sidelantern.com/v0.0.5-rc.9/SideLantern.apk",
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.9/SideLantern.apk",
                VALID_SHA256, 100L));

        // Channel mismatch with prerelease version
        expectParseFailure(buildSampleJson(
                1, "0.0.5-rc.9", "stable", "v0.0.5-rc.9", 330, 21,
                "SideLantern.apk",
                "https://dl.sidelantern.com/v0.0.5-rc.9/SideLantern.apk",
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.9/SideLantern.apk",
                VALID_SHA256, 100L));

        // Tag mismatch
        expectParseFailure(buildSampleJson(
                1, "0.0.5-rc.9", "prerelease", "v0.0.5-rc.8", 330, 21,
                "SideLantern.apk",
                "https://dl.sidelantern.com/v0.0.5-rc.9/SideLantern.apk",
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.9/SideLantern.apk",
                VALID_SHA256, 100L));

        // Uppercase SHA-256
        expectParseFailure(buildSampleJson(
                1, "0.0.5", "stable", "v0.0.5", 330, 21,
                "SideLantern.apk",
                "https://dl.sidelantern.com/v0.0.5/SideLantern.apk",
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/SideLantern.apk",
                VALID_SHA256.toUpperCase(), 100L));

        // Disallowed host in url
        expectParseFailure(buildSampleJson(
                1, "0.0.5", "stable", "v0.0.5", 330, 21,
                "SideLantern.apk",
                "https://evil.example/v0.0.5/SideLantern.apk",
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/SideLantern.apk",
                VALID_SHA256, 100L));

        // Traversal filename
        expectParseFailure(buildSampleJson(
                1, "0.0.5", "stable", "v0.0.5", 330, 21,
                "../SideLantern.apk",
                "https://dl.sidelantern.com/v0.0.5/SideLantern.apk",
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/SideLantern.apk",
                VALID_SHA256, 100L));

        // Zero versionCode
        expectParseFailure(buildSampleJson(
                1, "0.0.5", "stable", "v0.0.5", 0, 21,
                "SideLantern.apk",
                "https://dl.sidelantern.com/v0.0.5/SideLantern.apk",
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/SideLantern.apk",
                VALID_SHA256, 100L));

        // Non-integer schemaVersion (float, string, boolean, missing)
        String baseTail = ",\"platforms\":{\"android-apk\":{"
                + "\"version\":\"0.0.5\",\"channel\":\"stable\",\"tag\":\"v0.0.5\","
                + "\"versionCode\":330,\"minSdk\":21,\"filename\":\"SideLantern.apk\","
                + "\"url\":\"https://dl.sidelantern.com/v0.0.5/SideLantern.apk\","
                + "\"fallbackUrl\":\"https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/SideLantern.apk\","
                + "\"sha256\":\"" + VALID_SHA256 + "\",\"sizeBytes\":100,"
                + "\"notes\":{\"zh\":[\"修复\"],\"en\":[\"Fix\"]}}}}";
        expectParseFailure("{\"schemaVersion\":1.0" + baseTail);
        expectParseFailure("{\"schemaVersion\":\"1\"" + baseTail);
        expectParseFailure("{\"schemaVersion\":true" + baseTail);
        expectParseFailure("{" + baseTail.substring(1));

        // Missing explicit tag field
        expectParseFailure("{\"schemaVersion\":1,\"platforms\":{\"android-apk\":{"
                + "\"version\":\"0.0.5\",\"channel\":\"stable\","
                + "\"versionCode\":330,\"minSdk\":21,\"filename\":\"SideLantern.apk\","
                + "\"url\":\"https://dl.sidelantern.com/v0.0.5/SideLantern.apk\","
                + "\"fallbackUrl\":\"https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/SideLantern.apk\","
                + "\"sha256\":\"" + VALID_SHA256 + "\",\"sizeBytes\":100,"
                + "\"notes\":{\"zh\":[\"修复\"],\"en\":[\"Fix\"]}}}}");

        // URL path does not match <tag>/<filename>
        expectParseFailure(buildSampleJson(
                1, "0.0.5", "stable", "v0.0.5", 330, 21,
                "SideLantern.apk",
                "https://dl.sidelantern.com/v0.0.5/Other.apk",
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/SideLantern.apk",
                VALID_SHA256, 100L));
        expectParseFailure(buildSampleJson(
                1, "0.0.5", "stable", "v0.0.5", 330, 21,
                "SideLantern.apk",
                "https://dl.sidelantern.com/v0.0.4/SideLantern.apk",
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/SideLantern.apk",
                VALID_SHA256, 100L));
        expectParseFailure(buildSampleJson(
                1, "0.0.5", "stable", "v0.0.5", 330, 21,
                "SideLantern.apk",
                "https://dl.sidelantern.com/v0.0.5/SideLantern.apk",
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/Other.apk",
                VALID_SHA256, 100L));
        expectParseFailure(buildSampleJson(
                1, "0.0.5", "stable", "v0.0.5", 330, 21,
                "SideLantern.apk",
                "https://objects.githubusercontent.com/asset/SideLantern.apk",
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/SideLantern.apk",
                VALID_SHA256, 100L));

        // Missing notes / empty notes / bad JSON
        expectParseFailure("");
        expectParseFailure("{not json");
        expectParseFailure("{\"schemaVersion\":1,\"platforms\":{}}");
    }

    @Test
    public void channelGatingRules() {
        assertEquals("prerelease", UpdateManifest.deriveChannel("0.0.5-rc.8"));
        assertEquals("prerelease", UpdateManifest.deriveChannel("v0.0.5-rc.8+build1"));
        assertEquals("stable", UpdateManifest.deriveChannel("0.0.5"));
        assertEquals("stable", UpdateManifest.deriveChannel("0.0.5+meta"));

        // Prerelease tracks both prerelease and stable
        assertTrue(UpdateManifest.isChannelAllowed("0.0.5-rc.8", "prerelease"));
        assertTrue(UpdateManifest.isChannelAllowed("0.0.5-rc.8", "stable"));

        // Stable tracks stable only
        assertTrue(UpdateManifest.isChannelAllowed("0.0.5", "stable"));
        assertFalse(UpdateManifest.isChannelAllowed("0.0.5", "prerelease"));
    }

    @Test
    public void evaluateUpdateHandlesVersionCodeMinSdkIgnoreAndBuildGuards() {
        UpdateManifest rc330 = samplePrerelease(330, 21);
        UpdateManifest stable331 = sampleStable(331, 21);

        // Newer versionCode on release nonRoot build
        assertEquals(UpdateManifest.Decision.UPDATE_AVAILABLE,
                UpdateManifest.evaluateUpdate(rc330, 329, "0.0.5-rc.8", 34, false, "com.sidelantern", null, false));

        // Equal or older versionCode
        assertEquals(UpdateManifest.Decision.UP_TO_DATE,
                UpdateManifest.evaluateUpdate(rc330, 330, "0.0.5-rc.9", 34, false, "com.sidelantern", null, true));
        assertEquals(UpdateManifest.Decision.UP_TO_DATE,
                UpdateManifest.evaluateUpdate(rc330, 331, "0.0.5-rc.10", 34, false, "com.sidelantern", null, true));

        // Stable build skips prerelease candidate
        assertEquals(UpdateManifest.Decision.UP_TO_DATE,
                UpdateManifest.evaluateUpdate(rc330, 320, "0.0.4", 34, false, "com.sidelantern", null, true));

        // Stable build accepts newer stable candidate
        assertEquals(UpdateManifest.Decision.UPDATE_AVAILABLE,
                UpdateManifest.evaluateUpdate(stable331, 320, "0.0.4", 34, false, "com.sidelantern", null, false));

        // minSdk check
        UpdateManifest api35Only = sampleStable(340, 35);
        assertEquals(UpdateManifest.Decision.UNSUPPORTED_MIN_SDK,
                UpdateManifest.evaluateUpdate(api35Only, 329, "0.0.5-rc.8", 34, false, "com.sidelantern", null, true));

        // Ignored version suppressed on auto-check, surfaced on manual check
        assertEquals(UpdateManifest.Decision.IGNORED_VERSION,
                UpdateManifest.evaluateUpdate(rc330, 329, "0.0.5-rc.8", 34, false, "com.sidelantern", "0.0.5-rc.9", false));
        assertEquals(UpdateManifest.Decision.UPDATE_AVAILABLE,
                UpdateManifest.evaluateUpdate(rc330, 329, "0.0.5-rc.8", 34, false, "com.sidelantern", "0.0.5-rc.9", true));

        // Newer version bypasses older ignored version
        assertEquals(UpdateManifest.Decision.UPDATE_AVAILABLE,
                UpdateManifest.evaluateUpdate(stable331, 329, "0.0.5-rc.8", 34, false, "com.sidelantern", "0.0.5-rc.9", false));

        // Root and debug builds never attempt in-place APK overwrite
        assertFalse(UpdateManifest.isInPlaceInstallAllowed(true, "com.sidelantern.root"));
        assertFalse(UpdateManifest.isInPlaceInstallAllowed(false, "com.sidelantern.debug"));
        assertTrue(UpdateManifest.isInPlaceInstallAllowed(false, "com.sidelantern"));

        assertEquals(UpdateManifest.Decision.EXTERNAL_ONLY_BUILD,
                UpdateManifest.evaluateUpdate(rc330, 329, "0.0.5-rc.8", 34, true, "com.sidelantern.root", null, true));
        assertEquals(UpdateManifest.Decision.EXTERNAL_ONLY_BUILD,
                UpdateManifest.evaluateUpdate(rc330, 329, "0.0.5-rc.8", 34, false, "com.sidelantern.debug", null, true));
    }

    private static void expectParseFailure(String json) {
        try {
            UpdateManifest.parseAndroidManifest(json);
            fail("Expected IllegalArgumentException for input: " + json);
        } catch (IllegalArgumentException expected) {
            // Expected
        }
    }
}
