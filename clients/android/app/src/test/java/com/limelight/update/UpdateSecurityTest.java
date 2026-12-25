package com.limelight.update;

import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.io.File;
import java.io.IOException;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class UpdateSecurityTest {
    @Rule
    public TemporaryFolder tempFolder = new TemporaryFolder();

    @Test
    public void safeApkFilenameValidation() {
        assertTrue(UpdateSecurity.isSafeApkFilename("SideLantern-0.0.5-rc.8-android.apk"));
        assertTrue(UpdateSecurity.isSafeApkFilename("update_1.apk"));

        assertFalse(UpdateSecurity.isSafeApkFilename(null));
        assertFalse(UpdateSecurity.isSafeApkFilename(""));
        assertFalse(UpdateSecurity.isSafeApkFilename("../evil.apk"));
        assertFalse(UpdateSecurity.isSafeApkFilename("a/b.apk"));
        assertFalse(UpdateSecurity.isSafeApkFilename("a\\b.apk"));
        assertFalse(UpdateSecurity.isSafeApkFilename("foo..bar.apk"));
        assertFalse(UpdateSecurity.isSafeApkFilename("SideLantern.exe"));
        assertFalse(UpdateSecurity.isSafeApkFilename("SideLantern.apk.part"));
        assertFalse(UpdateSecurity.isSafeApkFilename("SideLantern bad.apk"));
        assertFalse(UpdateSecurity.isSafeApkFilename("SideLantern\n.apk"));
    }

    @Test
    public void metadataUrlAllowlist() {
        assertTrue(UpdateSecurity.isAllowedMetadataUrl("https://sidelantern.com/releases.json"));
        assertTrue(UpdateSecurity.isAllowedMetadataUrl("https://dl.sidelantern.com/releases.json"));

        assertFalse(UpdateSecurity.isAllowedMetadataUrl("http://sidelantern.com/releases.json"));
        assertFalse(UpdateSecurity.isAllowedMetadataUrl("https://sidelantern.com:8443/releases.json"));
        assertFalse(UpdateSecurity.isAllowedMetadataUrl("https://user:pass@sidelantern.com/releases.json"));
        assertFalse(UpdateSecurity.isAllowedMetadataUrl("https://sidelantern.com.evil.com/releases.json"));
        assertFalse(UpdateSecurity.isAllowedMetadataUrl("https://github.com/Xu-Perry/SideLantern/releases.json"));
        assertFalse(UpdateSecurity.isAllowedMetadataUrl("https://dl.sidelantern.com/v0.0.5/releases.json"));
        assertFalse(UpdateSecurity.isAllowedMetadataUrl("https://sidelantern.com/releases.json#frag"));
        assertFalse(UpdateSecurity.isAllowedMetadataUrl("https://sidelantern.com/../releases.json"));
    }

    @Test
    public void downloadUrlAllowlistAndRedirectValidation() {
        assertTrue(UpdateSecurity.isAllowedDownloadUrl(
                "https://dl.sidelantern.com/v0.0.5-rc.8/SideLantern-0.0.5-rc.8-android.apk"));
        assertTrue(UpdateSecurity.isAllowedDownloadUrl(
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.8/SideLantern-0.0.5-rc.8-android.apk"));
        assertTrue(UpdateSecurity.isAllowedDownloadUrl(
                "https://objects.githubusercontent.com/github-production-release-asset-123/abc?token=xyz"));
        assertTrue(UpdateSecurity.isAllowedDownloadUrl(
                "https://release-assets.githubusercontent.com/github-production-release-asset-123/abc"));

        // Rejected hosts, schemes, ports, userinfo, paths
        assertFalse(UpdateSecurity.isAllowedDownloadUrl(
                "http://dl.sidelantern.com/v0.0.5-rc.8/SideLantern.apk"));
        assertFalse(UpdateSecurity.isAllowedDownloadUrl(
                "https://dl.sidelantern.com/releases.json"));
        assertFalse(UpdateSecurity.isAllowedDownloadUrl(
                "https://dl.sidelantern.com/v"));
        assertFalse(UpdateSecurity.isAllowedDownloadUrl(
                "https://dl.sidelantern.com:444/v0.0.5/SideLantern.apk"));
        assertFalse(UpdateSecurity.isAllowedDownloadUrl(
                "https://admin@dl.sidelantern.com/v0.0.5/SideLantern.apk"));
        assertFalse(UpdateSecurity.isAllowedDownloadUrl(
                "https://github.com/OtherUser/SideLantern/releases/download/v1/app.apk"));
        assertFalse(UpdateSecurity.isAllowedDownloadUrl(
                "https://evil.github.com/Xu-Perry/SideLantern/releases/download/v1/app.apk"));
        assertFalse(UpdateSecurity.isAllowedDownloadUrl(
                "https://dl.sidelantern.com/v0.0.5/../secret.apk"));
        assertFalse(UpdateSecurity.isAllowedDownloadUrl(
                "https://dl.sidelantern.com/v0.0.5/%2e%2e/secret.apk"));
        assertFalse(UpdateSecurity.isAllowedDownloadUrl(
                "https://dl.sidelantern.com/v0.0.5/a%2fb.apk"));

        assertTrue(UpdateSecurity.isAllowedReleaseAssetUrl(
                "https://dl.sidelantern.com/v0.0.5-rc.8/SideLantern-0.0.5-rc.8-android.apk",
                "v0.0.5-rc.8",
                "SideLantern-0.0.5-rc.8-android.apk"));
        assertTrue(UpdateSecurity.isAllowedReleaseAssetUrl(
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.8/SideLantern-0.0.5-rc.8-android.apk",
                "v0.0.5-rc.8",
                "SideLantern-0.0.5-rc.8-android.apk"));
        assertFalse(UpdateSecurity.isAllowedReleaseAssetUrl(
                "https://dl.sidelantern.com/v0.0.5-rc.8/extra/SideLantern-0.0.5-rc.8-android.apk",
                "v0.0.5-rc.8",
                "SideLantern-0.0.5-rc.8-android.apk"));
        assertFalse(UpdateSecurity.isAllowedReleaseAssetUrl(
                "https://dl.sidelantern.com/v0.0.5-rc.7/SideLantern-0.0.5-rc.8-android.apk",
                "v0.0.5-rc.8",
                "SideLantern-0.0.5-rc.8-android.apk"));
        assertFalse(UpdateSecurity.isAllowedReleaseAssetUrl(
                "https://objects.githubusercontent.com/v0.0.5-rc.8/SideLantern-0.0.5-rc.8-android.apk",
                "v0.0.5-rc.8",
                "SideLantern-0.0.5-rc.8-android.apk"));

        // Valid redirects
        assertEquals(
                "https://objects.githubusercontent.com/asset/app.apk",
                UpdateSecurity.resolveAndValidateRedirect(
                        "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/app.apk",
                        "https://objects.githubusercontent.com/asset/app.apk",
                        false));
        assertEquals(
                "https://dl.sidelantern.com/releases.json",
                UpdateSecurity.resolveAndValidateRedirect(
                        "https://sidelantern.com/releases.json",
                        "https://dl.sidelantern.com/releases.json",
                        true));

        // Rejected redirects
        assertNull(UpdateSecurity.resolveAndValidateRedirect(
                "https://dl.sidelantern.com/v0.0.5/app.apk",
                "http://dl.sidelantern.com/v0.0.5/app.apk",
                false));
        assertNull(UpdateSecurity.resolveAndValidateRedirect(
                "https://dl.sidelantern.com/v0.0.5/app.apk",
                "https://attacker.example/app.apk",
                false));
        assertNull(UpdateSecurity.resolveAndValidateRedirect(
                "https://sidelantern.com/releases.json",
                "https://dl.sidelantern.com/v0.0.5/app.apk",
                true));
        assertNull(UpdateSecurity.resolveAndValidateRedirect(
                "https://dl.sidelantern.com/v0.0.5/app.apk",
                "",
                false));
    }

    @Test
    public void sha256AndSafeFileResolution() throws IOException {
        String valid = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        assertTrue(UpdateSecurity.isValidSha256Hex(valid));
        assertFalse(UpdateSecurity.isValidSha256Hex(valid.toUpperCase()));
        assertFalse(UpdateSecurity.isValidSha256Hex(valid.substring(0, 63)));
        assertFalse(UpdateSecurity.isValidSha256Hex("g" + valid.substring(1)));
        assertTrue(UpdateSecurity.constantTimeEquals(valid, valid));
        assertFalse(UpdateSecurity.constantTimeEquals(valid, "a" + valid.substring(1)));
        assertEquals("000aff", UpdateSecurity.toHexLower(new byte[]{0x00, 0x0A, (byte) 0xFF}));

        File dir = tempFolder.newFolder("updates");
        File apk = UpdateSecurity.resolveSafeApkFile(dir, "SideLantern-0.0.5.apk");
        File part = UpdateSecurity.resolvePartFile(dir, "SideLantern-0.0.5.apk");
        assertNotNull(apk);
        assertEquals("SideLantern-0.0.5.apk.part", part.getName());

        try {
            UpdateSecurity.resolveSafeApkFile(dir, "../escape.apk");
            fail("Expected SecurityException");
        } catch (SecurityException expected) {
            // Expected
        }
    }
}
