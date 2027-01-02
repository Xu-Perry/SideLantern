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
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.atomic.AtomicInteger;

import okhttp3.Interceptor;
import okhttp3.MediaType;
import okhttp3.OkHttpClient;
import okhttp3.Protocol;
import okhttp3.Response;
import okhttp3.ResponseBody;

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
    public void foregroundResumeCheckRespectsLifecycleStreamAndThrottleGuards() {
        long dayMs = UpdateStore.AUTO_CHECK_THROTTLE_MS;
        long now = 20L * dayMs;
        long expired = now - dayMs - 1_000L;
        long recent = now - dayMs + 1_000L;

        // Allowed only after actual background stop, expired throttle, idle updater, no stream, in-place build.
        assertTrue(UpdateUiController.shouldRunForegroundResumeCheck(
                true, false, false, false, false, true, now, expired, dayMs));
        // Never checked before also allowed on foreground resume.
        assertTrue(UpdateUiController.shouldRunForegroundResumeCheck(
                true, false, false, false, false, true, now, 0L, dayMs));
        // Dialog dismiss (no onStop -> onStart transition) is skipped.
        assertFalse(UpdateUiController.shouldRunForegroundResumeCheck(
                false, false, false, false, false, true, now, expired, dayMs));
        // Active stream is skipped.
        assertFalse(UpdateUiController.shouldRunForegroundResumeCheck(
                true, true, false, false, false, true, now, expired, dayMs));
        // In-flight check/download is skipped.
        assertFalse(UpdateUiController.shouldRunForegroundResumeCheck(
                true, false, true, false, false, true, now, expired, dayMs));
        // Pending install permission flow is skipped.
        assertFalse(UpdateUiController.shouldRunForegroundResumeCheck(
                true, false, false, true, false, true, now, expired, dayMs));
        // Existing update dialog showing is skipped.
        assertFalse(UpdateUiController.shouldRunForegroundResumeCheck(
                true, false, false, false, true, true, now, expired, dayMs));
        // Root/external-only build is skipped.
        assertFalse(UpdateUiController.shouldRunForegroundResumeCheck(
                true, false, false, false, false, false, now, expired, dayMs));
        // Within 24h throttle window is skipped.
        assertFalse(UpdateUiController.shouldRunForegroundResumeCheck(
                true, false, false, false, false, true, now, recent, dayMs));
        // Clock rollback allows check.
        assertTrue(UpdateUiController.shouldRunForegroundResumeCheck(
                true, false, false, false, false, true, now, now + 5_000L, dayMs));
    }

    @Test
    public void downloadProgressPercentAndDialogBindingGuardsWorkCleanly() {
        assertEquals(0, UpdateUiController.computeProgressPercent(0L, 1_000L));
        assertEquals(0, UpdateUiController.computeProgressPercent(-10L, 1_000L));
        assertEquals(0, UpdateUiController.computeProgressPercent(500L, 0L));
        assertEquals(25, UpdateUiController.computeProgressPercent(250L, 1_000L));
        assertEquals(50, UpdateUiController.computeProgressPercent(25_000_000L, 50_000_000L));
        assertEquals(100, UpdateUiController.computeProgressPercent(1_000L, 1_000L));
        assertEquals(100, UpdateUiController.computeProgressPercent(2_000L, 1_000L));

        Object activeHandle = new Object();
        Object staleHandle = new Object();
        Object downloadDialog = new Object();
        Object previousDialog = new Object();

        // Active download handle + matching downloading dialog receives progress updates.
        assertTrue(UpdateUiController.shouldDispatchDownloadProgress(
                activeHandle, activeHandle, false, downloadDialog, downloadDialog));
        // Cancelled, stale handle, dismissed dialog, or replaced dialog must ignore progress.
        assertFalse(UpdateUiController.shouldDispatchDownloadProgress(
                activeHandle, activeHandle, true, downloadDialog, downloadDialog));
        assertFalse(UpdateUiController.shouldDispatchDownloadProgress(
                activeHandle, staleHandle, false, downloadDialog, downloadDialog));
        assertFalse(UpdateUiController.shouldDispatchDownloadProgress(
                activeHandle, activeHandle, false, null, downloadDialog));
        assertFalse(UpdateUiController.shouldDispatchDownloadProgress(
                activeHandle, activeHandle, false, previousDialog, downloadDialog));
    }

    @Test
    public void streamAndVerifyReportsFirstChunkAndFinalProgressAcrossChunks() throws Exception {
        byte[] payload = new byte[64 * 1024];
        for (int i = 0; i < payload.length; i++) {
            payload[i] = (byte) (i & 0xFF);
        }
        String digest = sha256Hex(payload);

        File dir = tempFolder.newFolder("updates-progress");
        File target = new File(dir, "SideLantern-progress.apk");
        File part = new File(dir, "SideLantern-progress.apk.part");
        List<Long> reportedBytes = new ArrayList<>();

        File out = UpdateClient.streamAndVerify(
                new ByteArrayInputStream(payload),
                part,
                target,
                payload.length,
                digest,
                (downloaded, total) -> {
                    assertEquals(payload.length, total);
                    reportedBytes.add(downloaded);
                },
                new UpdateClient.CancellationHandle());

        assertTrue(out.isFile());
        assertTrue("Expected at least initial + final progress callbacks", reportedBytes.size() >= 2);
        assertEquals(16 * 1024L, reportedBytes.get(0).longValue());
        assertEquals((long) payload.length, reportedBytes.get(reportedBytes.size() - 1).longValue());
        for (int i = 1; i < reportedBytes.size(); i++) {
            assertTrue("Progress must be non-decreasing", reportedBytes.get(i) >= reportedBytes.get(i - 1));
        }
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

    @Test
    public void defaultClientConfiguresExplicitMetadataCallTimeoutAndUnboundedDownloadCallTimeout() {
        UpdateClient client = new UpdateClient();
        assertEquals(15_000L, client.getMetadataCallTimeoutMillis());
        assertEquals(0L, client.getDownloadCallTimeoutMillis());
    }

    @Test
    public void executeWithValidatedRedirectsRejectsCaptivePortalAndFollowsAllowedHops() throws IOException {
        OkHttpClient captiveClient = clientWithInterceptor(chain -> {
            String url = chain.request().url().toString();
            if (url.startsWith("https://dl.sidelantern.com/")) {
                return mockRedirect(chain, 302, "https://captive.portal/login");
            }
            return mockResponse(chain, 200, "unexpected", "text/plain");
        });

        try {
            UpdateClient.executeWithValidatedRedirects(
                    captiveClient,
                    "https://dl.sidelantern.com/v0.0.5/SideLantern.apk",
                    false,
                    null);
            fail("Expected BlockedRequestException for captive-portal redirect");
        } catch (UpdateClient.BlockedRequestException expected) {
            // Checked IOException, not uncaught SecurityException
        }

        try {
            UpdateClient.executeWithValidatedRedirects(
                    captiveClient,
                    "https://evil.example/SideLantern.apk",
                    false,
                    null);
            fail("Expected BlockedRequestException for disallowed initial URL");
        } catch (UpdateClient.BlockedRequestException expected) {
            // Expected
        }

        // Valid GitHub Releases -> objects.githubusercontent.com redirect succeeds
        List<String> seen = new ArrayList<>();
        OkHttpClient validRedirectClient = clientWithInterceptor(chain -> {
            String url = chain.request().url().toString();
            seen.add(url);
            if (url.startsWith("https://github.com/")) {
                return mockRedirect(chain, 302, "https://objects.githubusercontent.com/asset/SideLantern.apk");
            }
            return mockResponse(chain, 200, "ok-body", "application/octet-stream");
        });

        Response okResp = UpdateClient.executeWithValidatedRedirects(
                validRedirectClient,
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/SideLantern.apk",
                false,
                null);
        try {
            assertEquals(200, okResp.code());
            assertEquals("ok-body", okResp.body().string());
        } finally {
            okResp.close();
        }
        assertEquals(2, seen.size());

        // Redirect loop (> 5 hops) fails cleanly with IOException
        OkHttpClient loopClient = clientWithInterceptor(chain ->
                mockRedirect(chain, 302, "https://objects.githubusercontent.com/hop/" + System.nanoTime()));
        try {
            UpdateClient.executeWithValidatedRedirects(
                    loopClient,
                    "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/SideLantern.apk",
                    false,
                    null);
            fail("Expected IOException for too many redirects");
        } catch (IOException expected) {
            assertTrue(expected.getMessage().contains("Too many redirects"));
        }
    }

    @Test
    public void fetchManifestAndDownloadGracefullyFallbackOnCaptivePortalRedirect() throws Exception {
        byte[] apkBytes = "verified-apk-bytes".getBytes(StandardCharsets.UTF_8);
        String apkSha256 = sha256Hex(apkBytes);
        String manifestJson = "{"
                + "\"schemaVersion\":1,"
                + "\"platforms\":{\"android-apk\":{"
                + "\"version\":\"0.0.5-rc.9\","
                + "\"channel\":\"prerelease\","
                + "\"tag\":\"v0.0.5-rc.9\","
                + "\"publishedAt\":\"2026-12-25T03:23:25Z\","
                + "\"versionCode\":330,"
                + "\"minSdk\":21,"
                + "\"filename\":\"SideLantern-0.0.5-rc.9-android.apk\","
                + "\"url\":\"https://dl.sidelantern.com/v0.0.5-rc.9/SideLantern-0.0.5-rc.9-android.apk\","
                + "\"fallbackUrl\":\"https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.9/SideLantern-0.0.5-rc.9-android.apk\","
                + "\"sha256\":\"" + apkSha256 + "\","
                + "\"sizeBytes\":" + apkBytes.length + ","
                + "\"notes\":{\"zh\":[\"修复问题\"],\"en\":[\"Fixes\"]}"
                + "}}}";

        // Primary redirects to captive portal; fallback succeeds
        OkHttpClient fallbackSuccessClient = clientWithInterceptor(chain -> {
            String url = chain.request().url().toString();
            if (UpdateManifest.PRIMARY_METADATA_URL.equals(url)) {
                return mockRedirect(chain, 302, "https://captive.portal/login");
            }
            if (UpdateManifest.FALLBACK_METADATA_URL.equals(url)) {
                return mockResponse(chain, 200, manifestJson, "application/json");
            }
            if (url.startsWith("https://dl.sidelantern.com/v0.0.5-rc.9/")) {
                return mockRedirect(chain, 302, "https://captive.portal/login");
            }
            if (url.startsWith("https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.9/")) {
                return mockResponse(chain, 200, apkBytes, "application/vnd.android.package-archive");
            }
            return mockResponse(chain, 404, "not found", "text/plain");
        });

        UpdateClient client = new UpdateClient(fallbackSuccessClient, fallbackSuccessClient);
        UpdateManifest fetched = client.fetchManifest(null);
        assertEquals("0.0.5-rc.9", fetched.version);

        File dir = tempFolder.newFolder("captive-fallback");
        File downloaded = client.downloadAndVerify(fetched, dir, null, null);
        assertTrue(downloaded.isFile());
        assertEquals(apkBytes.length, downloaded.length());
        assertFalse(new File(dir, fetched.filename + ".part").exists());

        // Both primary and fallback redirect to captive portal -> checked BlockedRequestException
        OkHttpClient allCaptiveClient = clientWithInterceptor(
                chain -> mockRedirect(chain, 302, "https://captive.portal/login"));
        UpdateClient blockedClient = new UpdateClient(allCaptiveClient, allCaptiveClient);

        try {
            blockedClient.fetchManifest(null);
            fail("Expected BlockedRequestException when both metadata URLs redirect to captive portal");
        } catch (UpdateClient.BlockedRequestException expected) {
            assertEquals(1, expected.getSuppressed().length);
            assertTrue(expected.getSuppressed()[0] instanceof UpdateClient.BlockedRequestException);
        }

        File dir2 = tempFolder.newFolder("captive-all-blocked");
        try {
            blockedClient.downloadAndVerify(fetched, dir2, null, null);
            fail("Expected BlockedRequestException when both download URLs redirect to captive portal");
        } catch (UpdateClient.BlockedRequestException expected) {
            assertEquals(1, expected.getSuppressed().length);
            assertTrue(expected.getSuppressed()[0] instanceof UpdateClient.BlockedRequestException);
        }
        assertFalse(new File(dir2, fetched.filename).exists());
        assertFalse(new File(dir2, fetched.filename + ".part").exists());
    }

    @Test
    public void downloadAndVerifyWrapsUnsafeFilenameSecurityExceptionAsCheckedException() throws IOException {
        UpdateManifest unsafe = new UpdateManifest(
                "0.0.5-rc.9",
                "prerelease",
                "v0.0.5-rc.9",
                "2026-12-25T03:23:25Z",
                330,
                21,
                "../evil.apk",
                "https://dl.sidelantern.com/v0.0.5-rc.9/evil.apk",
                "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.9/evil.apk",
                "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
                10L,
                Arrays.asList("修复"),
                Arrays.asList("Fix"));
        OkHttpClient dummy = clientWithInterceptor(chain -> mockResponse(chain, 500, "unused", "text/plain"));
        UpdateClient client = new UpdateClient(dummy, dummy);
        File dir = tempFolder.newFolder("unsafe-name");
        try {
            client.downloadAndVerify(unsafe, dir, null, null);
            fail("Expected BlockedRequestException for traversal filename");
        } catch (UpdateClient.BlockedRequestException expected) {
            // Expected checked IOException
        }
    }

    private static OkHttpClient clientWithInterceptor(Interceptor interceptor) {
        return new OkHttpClient.Builder()
                .followRedirects(false)
                .followSslRedirects(false)
                .addInterceptor(interceptor)
                .build();
    }

    private static Response mockRedirect(Interceptor.Chain chain, int code, String location) {
        return new Response.Builder()
                .request(chain.request())
                .protocol(Protocol.HTTP_1_1)
                .code(code)
                .message("Redirect")
                .header("Location", location)
                .body(ResponseBody.create(new byte[0], MediaType.get("text/plain")))
                .build();
    }

    private static Response mockResponse(Interceptor.Chain chain, int code, String body, String contentType) {
        return mockResponse(chain, code, body.getBytes(StandardCharsets.UTF_8), contentType);
    }

    private static Response mockResponse(Interceptor.Chain chain, int code, byte[] body, String contentType) {
        return new Response.Builder()
                .request(chain.request())
                .protocol(Protocol.HTTP_1_1)
                .code(code)
                .message(code == 200 ? "OK" : "Error")
                .body(ResponseBody.create(body, MediaType.get(contentType)))
                .build();
    }

    private static void touch(File file) throws IOException {
        try (FileOutputStream fos = new FileOutputStream(file)) {
            fos.write(1);
        }
    }
}
