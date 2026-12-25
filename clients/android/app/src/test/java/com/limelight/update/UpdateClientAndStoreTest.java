package com.limelight.update;

import com.limelight.files.SideLanternFileProvider;

import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.concurrent.atomic.AtomicInteger;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class UpdateClientAndStoreTest {
    @Rule
    public TemporaryFolder tempFolder = new TemporaryFolder();

    private static String sha256Hex(byte[] data) throws Exception {
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        return UpdateSecurity.toHexLower(md.digest(data));
    }

    @Test
    public void storeThrottleAndIgnoreRules() {
        long dayMs = UpdateStore.AUTO_CHECK_THROTTLE_MS;
        long now = 10L * dayMs;

        // First run always allowed
        assertTrue(UpdateStore.shouldRunAutoCheck(now, 0L, dayMs));
        // Within 24h throttled
        assertFalse(UpdateStore.shouldRunAutoCheck(now, now - dayMs + 1L, dayMs));
        // At/after 24h allowed
        assertTrue(UpdateStore.shouldRunAutoCheck(now, now - dayMs, dayMs));
        assertTrue(UpdateStore.shouldRunAutoCheck(now, now - dayMs - 5_000L, dayMs));
        // Clock rollback allowed
        assertTrue(UpdateStore.shouldRunAutoCheck(now, now + 10_000L, dayMs));

        assertTrue(UpdateStore.isVersionIgnored("0.0.5-rc.9", "0.0.5-rc.9"));
        assertTrue(UpdateStore.isVersionIgnored(" 0.0.5-rc.9 ", "0.0.5-rc.9"));
        assertFalse(UpdateStore.isVersionIgnored("0.0.5-rc.9", "0.0.5-rc.10"));
        assertFalse(UpdateStore.isVersionIgnored(null, "0.0.5-rc.9"));
        assertFalse(UpdateStore.isVersionIgnored("", "0.0.5-rc.9"));
    }

    @Test
    public void readBoundedUtf8EnforcesCap() throws IOException {
        byte[] okData = "hello".getBytes(StandardCharsets.UTF_8);
        assertEquals("hello", UpdateClient.readBoundedUtf8(new ByteArrayInputStream(okData), 5, null));

        try {
            UpdateClient.readBoundedUtf8(new ByteArrayInputStream(okData), 4, null);
            fail("Expected IOException when exceeding byte cap");
        } catch (IOException expected) {
            // Expected
        }
    }

    @Test
    public void streamAndVerifySucceedsWithMatchingSha256AndCleansPartFile() throws Exception {
        byte[] payload = "SideLantern APK binary content".getBytes(StandardCharsets.UTF_8);
        String digest = sha256Hex(payload);

        File dir = tempFolder.newFolder("updates");
        File target = new File(dir, "SideLantern-0.0.5-rc.9-android.apk");
        File part = new File(dir, "SideLantern-0.0.5-rc.9-android.apk.part");
        AtomicInteger progressCalls = new AtomicInteger(0);

        File out = UpdateClient.streamAndVerify(
                new ByteArrayInputStream(payload),
                part,
                target,
                payload.length,
                digest,
                (downloaded, total) -> progressCalls.incrementAndGet(),
                new UpdateClient.CancellationHandle());

        assertEquals(target.getCanonicalPath(), out.getCanonicalPath());
        assertTrue(target.isFile());
        assertEquals(payload.length, target.length());
        assertFalse(part.exists());
        assertTrue(progressCalls.get() >= 1);
    }

    @Test
    public void streamAndVerifyDeletesPartFileOnSha256Mismatch() throws Exception {
        byte[] payload = "corrupted payload".getBytes(StandardCharsets.UTF_8);
        String wrongDigest = "0000000000000000000000000000000000000000000000000000000000000000";

        File dir = tempFolder.newFolder("updates");
        File target = new File(dir, "SideLantern.apk");
        File part = new File(dir, "SideLantern.apk.part");

        try {
            UpdateClient.streamAndVerify(
                    new ByteArrayInputStream(payload),
                    part,
                    target,
                    payload.length,
                    wrongDigest,
                    null,
                    null);
            fail("Expected VerificationException for SHA-256 mismatch");
        } catch (UpdateClient.VerificationException e) {
            assertEquals(UpdateClient.VerificationException.Reason.SHA256_MISMATCH, e.reason);
        }
        assertFalse(part.exists());
        assertFalse(target.exists());
    }

    @Test
    public void streamAndVerifyDeletesPartFileOnSizeMismatchAndCancel() throws Exception {
        byte[] payload = "0123456789".getBytes(StandardCharsets.UTF_8);
        String digest = sha256Hex(payload);

        File dir = tempFolder.newFolder("updates");
        File target = new File(dir, "SideLantern.apk");
        File part = new File(dir, "SideLantern.apk.part");

        // Truncated download
        try {
            UpdateClient.streamAndVerify(
                    new ByteArrayInputStream(payload),
                    part,
                    target,
                    payload.length + 5,
                    digest,
                    null,
                    null);
            fail("Expected SIZE_MISMATCH for truncated stream");
        } catch (UpdateClient.VerificationException e) {
            assertEquals(UpdateClient.VerificationException.Reason.SIZE_MISMATCH, e.reason);
        }
        assertFalse(part.exists());
        assertFalse(target.exists());

        // Oversized download
        try {
            UpdateClient.streamAndVerify(
                    new ByteArrayInputStream(payload),
                    part,
                    target,
                    payload.length - 1,
                    digest,
                    null,
                    null);
            fail("Expected SIZE_MISMATCH for oversized stream");
        } catch (UpdateClient.VerificationException e) {
            assertEquals(UpdateClient.VerificationException.Reason.SIZE_MISMATCH, e.reason);
        }
        assertFalse(part.exists());
        assertFalse(target.exists());

        // Cancelled download
        UpdateClient.CancellationHandle handle = new UpdateClient.CancellationHandle();
        handle.cancel();
        try {
            UpdateClient.streamAndVerify(
                    new ByteArrayInputStream(payload),
                    part,
                    target,
                    payload.length,
                    digest,
                    null,
                    handle);
            fail("Expected CancelledException");
        } catch (UpdateClient.CancelledException expected) {
            // Expected
        }
        assertFalse(part.exists());
        assertFalse(target.exists());
    }

    @Test
    public void pruneUpdatesDirRemovesPartsAndStaleApks() throws IOException {
        File dir = tempFolder.newFolder("updates");
        File part = new File(dir, "stale.apk.part");
        File oldApk = new File(dir, "old.apk");
        File freshApk = new File(dir, "fresh.apk");
        File other = new File(dir, "keep.txt");

        touch(part);
        touch(oldApk);
        touch(freshApk);
        touch(other);

        long now = System.currentTimeMillis();
        long eightDaysAgo = now - (8L * 24L * 60L * 60L * 1000L);
        assertTrue(oldApk.setLastModified(eightDaysAgo));
        assertTrue(freshApk.setLastModified(now));

        int removed = UpdateClient.pruneUpdatesDir(dir, UpdateClient.STALE_APK_MAX_AGE_MS, now, false);
        assertEquals(2, removed);
        assertFalse(part.exists());
        assertFalse(oldApk.exists());
        assertTrue(freshApk.exists());
        assertTrue(other.exists());

        int removedAll = UpdateClient.pruneUpdatesDir(dir, UpdateClient.STALE_APK_MAX_AGE_MS, now, true);
        assertEquals(1, removedAll);
        assertFalse(freshApk.exists());
        assertTrue(other.exists());
    }

    @Test
    public void fileProviderResolvesApkAndLogMimeTypes() {
        assertEquals("application/vnd.android.package-archive",
                SideLanternFileProvider.resolveKnownMimeType("SideLantern-0.0.5-rc.8-android.apk"));
        assertEquals("application/vnd.android.package-archive",
                SideLanternFileProvider.resolveKnownMimeType("UPDATE.APK"));
        assertEquals("text/plain",
                SideLanternFileProvider.resolveKnownMimeType("sidelantern-android.log"));
        assertNull(SideLanternFileProvider.resolveKnownMimeType("photo.png"));
        assertNull(SideLanternFileProvider.resolveKnownMimeType("noext"));
        assertNull(SideLanternFileProvider.resolveKnownMimeType(null));
    }

    private static void touch(File file) throws IOException {
        try (FileOutputStream fos = new FileOutputStream(file)) {
            fos.write(1);
        }
    }
}
