package com.limelight.update;

import android.content.Context;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;

import okhttp3.Call;
import okhttp3.OkHttpClient;
import okhttp3.Request;
import okhttp3.Response;
import okhttp3.ResponseBody;

/**
 * Proxy-aware HTTPS client for SideLantern metadata fetching, redirect-validated APK
 * downloading, streaming SHA-256 verification, cancellation, and updates-directory cleanup.
 *
 * <p>Uses a dedicated {@link OkHttpClient} that preserves system proxy settings and disables
 * automatic redirect following so every redirect hop is explicitly allowlist-checked.
 */
public final class UpdateClient {
    public static final String TRANSFERS_DIR_NAME = "SideLanternTransfers";
    public static final String UPDATES_DIR_NAME = "updates";
    public static final int MAX_REDIRECT_HOPS = 5;
    public static final long CONNECT_TIMEOUT_SECONDS = 10L;
    public static final long READ_TIMEOUT_SECONDS = 10L;
    public static final long METADATA_CALL_TIMEOUT_SECONDS = 15L;
    public static final long DOWNLOAD_IDLE_TIMEOUT_SECONDS = 30L;
    public static final long STALE_APK_MAX_AGE_MS = 7L * 24L * 60L * 60L * 1000L;
    private static final int STREAM_BUFFER_SIZE = 16 * 1024;
    private static final long PROGRESS_THROTTLE_MS = 100L;
    private static final long PROGRESS_THROTTLE_NANOS = TimeUnit.MILLISECONDS.toNanos(PROGRESS_THROTTLE_MS);

    public interface ProgressListener {
        void onProgress(long downloadedBytes, long totalBytes);
    }

    public static final class CancellationHandle {
        private final AtomicBoolean cancelled = new AtomicBoolean(false);
        private final AtomicReference<Call> activeCall = new AtomicReference<>();

        public void setActiveCall(Call call) {
            activeCall.set(call);
            if (cancelled.get() && call != null) {
                call.cancel();
            }
        }

        public void clearActiveCall() {
            activeCall.set(null);
        }

        public void cancel() {
            cancelled.set(true);
            Call call = activeCall.get();
            if (call != null) {
                call.cancel();
            }
        }

        public boolean isCancelled() {
            return cancelled.get();
        }
    }

    public static final class VerificationException extends IOException {
        public enum Reason {
            SIZE_MISMATCH,
            SHA256_MISMATCH
        }

        public final Reason reason;

        public VerificationException(Reason reason, String message) {
            super(message);
            this.reason = reason;
        }
    }

    public static final class CancelledException extends IOException {
        public CancelledException() {
            super("Update operation cancelled");
        }
    }

    /**
     * Checked exception thrown when a URL, redirect target, or local update path is rejected
     * by the allowlist or path-containment rules. Using a checked {@link IOException} ensures
     * captive-portal redirects and disallowed targets never crash callers with an uncaught
     * {@link SecurityException}.
     */
    public static final class BlockedRequestException extends IOException {
        public BlockedRequestException(String message) {
            super(message);
        }

        public BlockedRequestException(String message, Throwable cause) {
            super(message, cause);
        }
    }

    private final OkHttpClient metadataClient;
    private final OkHttpClient downloadClient;

    public UpdateClient() {
        // Dedicated client: intentionally does NOT set Proxy.NO_PROXY so OS proxy settings apply.
        this.metadataClient = new OkHttpClient.Builder()
                .followRedirects(false)
                .followSslRedirects(false)
                .connectTimeout(CONNECT_TIMEOUT_SECONDS, TimeUnit.SECONDS)
                .readTimeout(READ_TIMEOUT_SECONDS, TimeUnit.SECONDS)
                .writeTimeout(READ_TIMEOUT_SECONDS, TimeUnit.SECONDS)
                .callTimeout(METADATA_CALL_TIMEOUT_SECONDS, TimeUnit.SECONDS)
                .build();
        // Reset callTimeout to 0 so large APK downloads are bounded by the 30s idle readTimeout.
        this.downloadClient = this.metadataClient.newBuilder()
                .connectTimeout(CONNECT_TIMEOUT_SECONDS, TimeUnit.SECONDS)
                .readTimeout(DOWNLOAD_IDLE_TIMEOUT_SECONDS, TimeUnit.SECONDS)
                .writeTimeout(DOWNLOAD_IDLE_TIMEOUT_SECONDS, TimeUnit.SECONDS)
                .callTimeout(0L, TimeUnit.SECONDS)
                .build();
    }

    /**
     * Package-private constructor for unit testing redirect handling and fallback behavior
     * without network access.
     */
    UpdateClient(OkHttpClient metadataClient, OkHttpClient downloadClient) {
        this.metadataClient = metadataClient;
        this.downloadClient = downloadClient;
    }

    /**
     * Exposes the configured metadata client call timeout (in milliseconds) for verification.
     */
    long getMetadataCallTimeoutMillis() {
        return metadataClient.callTimeoutMillis();
    }

    /**
     * Exposes the configured download client call timeout (in milliseconds) for verification.
     */
    long getDownloadCallTimeoutMillis() {
        return downloadClient.callTimeoutMillis();
    }

    /**
     * Returns {@code files/SideLanternTransfers/updates/} under {@code context}.
     */
    public static File getUpdatesDir(Context context) {
        File transfersDir = new File(context.getFilesDir(), TRANSFERS_DIR_NAME);
        return new File(transfersDir, UPDATES_DIR_NAME);
    }

    /**
     * Fetches and validates the latest {@code android-apk} manifest from the primary endpoint,
     * falling back once to the mirror endpoint on network/HTTP/validation error.
     */
    public UpdateManifest fetchManifest(CancellationHandle handle) throws IOException {
        IOException primaryError = null;
        try {
            return fetchManifestFromUrl(UpdateManifest.PRIMARY_METADATA_URL, handle);
        } catch (CancelledException e) {
            throw e;
        } catch (IOException | IllegalArgumentException | SecurityException e) {
            primaryError = e instanceof IOException ? (IOException) e : new IOException(e.getMessage(), e);
        }

        if (handle != null && handle.isCancelled()) {
            throw new CancelledException();
        }

        try {
            return fetchManifestFromUrl(UpdateManifest.FALLBACK_METADATA_URL, handle);
        } catch (CancelledException e) {
            throw e;
        } catch (IOException | IllegalArgumentException | SecurityException e) {
            IOException fallbackError = e instanceof IOException ? (IOException) e : new IOException(e.getMessage(), e);
            if (primaryError != null) {
                fallbackError.addSuppressed(primaryError);
            }
            throw fallbackError;
        }
    }

    private UpdateManifest fetchManifestFromUrl(String url, CancellationHandle handle) throws IOException {
        Response response = executeWithValidatedRedirects(metadataClient, url, true, handle);
        try {
            if (!response.isSuccessful()) {
                throw new IOException("HTTP " + response.code() + " fetching update metadata");
            }
            ResponseBody body = response.body();
            if (body == null) {
                throw new IOException("Empty response body");
            }
            long contentLength = body.contentLength();
            if (contentLength > UpdateManifest.MAX_METADATA_BYTES) {
                throw new IOException("Metadata exceeds 256 KiB limit");
            }
            String json = readBoundedUtf8(body.byteStream(), UpdateManifest.MAX_METADATA_BYTES, handle);
            return UpdateManifest.parseAndroidManifest(json);
        } finally {
            response.close();
        }
    }

    /**
     * Downloads and verifies the APK referenced by {@code manifest}, trying {@code fallbackUrl}
     * once if {@code url} fails with a network or HTTP error. Verification mismatches and
     * cancellations abort immediately and delete any staging file.
     */
    public File downloadAndVerify(UpdateManifest manifest,
                                  File updatesDir,
                                  ProgressListener listener,
                                  CancellationHandle handle) throws IOException {
        if (manifest == null) {
            throw new IllegalArgumentException("manifest must not be null");
        }
        if (!updatesDir.exists() && !updatesDir.mkdirs()) {
            throw new IOException("Could not create updates directory");
        }
        final File targetFile;
        final File partFile;
        try {
            targetFile = UpdateSecurity.resolveSafeApkFile(updatesDir, manifest.filename);
            partFile = UpdateSecurity.resolvePartFile(updatesDir, manifest.filename);
        } catch (SecurityException e) {
            throw new BlockedRequestException(e.getMessage(), e);
        }

        IOException primaryError = null;
        try {
            return downloadOnce(manifest.url, manifest, partFile, targetFile, listener, handle);
        } catch (CancelledException | VerificationException e) {
            deleteQuietly(partFile);
            deleteQuietly(targetFile);
            throw e;
        } catch (IOException | SecurityException e) {
            deleteQuietly(partFile);
            primaryError = e instanceof IOException
                    ? (IOException) e
                    : new BlockedRequestException(e.getMessage(), e);
        }

        if (handle != null && handle.isCancelled()) {
            throw new CancelledException();
        }

        try {
            return downloadOnce(manifest.fallbackUrl, manifest, partFile, targetFile, listener, handle);
        } catch (IOException | SecurityException e) {
            deleteQuietly(partFile);
            if (e instanceof VerificationException) {
                deleteQuietly(targetFile);
            }
            IOException fallbackError = e instanceof IOException
                    ? (IOException) e
                    : new BlockedRequestException(e.getMessage(), e);
            if (primaryError != null) {
                fallbackError.addSuppressed(primaryError);
            }
            throw fallbackError;
        }
    }

    private File downloadOnce(String url,
                              UpdateManifest manifest,
                              File partFile,
                              File targetFile,
                              ProgressListener listener,
                              CancellationHandle handle) throws IOException {
        Response response = executeWithValidatedRedirects(downloadClient, url, false, handle);
        try {
            if (!response.isSuccessful()) {
                throw new IOException("HTTP " + response.code() + " downloading update");
            }
            ResponseBody body = response.body();
            if (body == null) {
                throw new IOException("Empty download response body");
            }
            long contentLength = body.contentLength();
            if (contentLength > manifest.sizeBytes) {
                throw new VerificationException(
                        VerificationException.Reason.SIZE_MISMATCH,
                        "Server content length exceeds expected size");
            }
            return streamAndVerify(
                    body.byteStream(),
                    partFile,
                    targetFile,
                    manifest.sizeBytes,
                    manifest.sha256,
                    listener,
                    handle);
        } finally {
            response.close();
        }
    }

    /**
     * Executes an HTTP GET while validating the initial URL and every redirect hop against
     * the strict HTTPS allowlist up to {@link #MAX_REDIRECT_HOPS} hops.
     */
    static Response executeWithValidatedRedirects(OkHttpClient client,
                                                    String initialUrl,
                                                    boolean isMetadata,
                                                    CancellationHandle handle) throws IOException {
        boolean initialAllowed = isMetadata
                ? UpdateSecurity.isAllowedMetadataUrl(initialUrl)
                : UpdateSecurity.isAllowedDownloadUrl(initialUrl);
        if (!initialAllowed) {
            throw new BlockedRequestException("Blocked disallowed URL: " + initialUrl);
        }

        String currentUrl = initialUrl;
        for (int hop = 0; hop <= MAX_REDIRECT_HOPS; hop++) {
            if (handle != null && handle.isCancelled()) {
                throw new CancelledException();
            }
            Request request = new Request.Builder()
                    .url(currentUrl)
                    .get()
                    .build();
            Call call = client.newCall(request);
            if (handle != null) {
                handle.setActiveCall(call);
            }
            final Response response;
            try {
                response = call.execute();
            } catch (IOException e) {
                if (handle != null && handle.isCancelled()) {
                    throw new CancelledException();
                }
                throw e;
            } finally {
                if (handle != null) {
                    handle.clearActiveCall();
                }
            }

            if (isRedirectCode(response.code())) {
                String location = response.header("Location");
                response.close();
                if (hop >= MAX_REDIRECT_HOPS) {
                    throw new IOException("Too many redirects");
                }
                String nextUrl = UpdateSecurity.resolveAndValidateRedirect(currentUrl, location, isMetadata);
                if (nextUrl == null) {
                    throw new BlockedRequestException("Blocked disallowed redirect target");
                }
                currentUrl = nextUrl;
                continue;
            }
            return response;
        }
        throw new IOException("Too many redirects");
    }

    /**
     * Pure JVM streaming reader that enforces an exact upper bound in bytes for metadata responses.
     */
    public static String readBoundedUtf8(InputStream in,
                                         int maxBytes,
                                         CancellationHandle handle) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        int total = 0;
        int n;
        while ((n = in.read(buf)) != -1) {
            if (handle != null && handle.isCancelled()) {
                throw new CancelledException();
            }
            total += n;
            if (total > maxBytes) {
                throw new IOException("Metadata exceeds " + maxBytes + " byte limit");
            }
            out.write(buf, 0, n);
        }
        return new String(out.toByteArray(), StandardCharsets.UTF_8);
    }

    /**
     * Pure JVM streaming download writer with live progress reporting, cancellation support,
     * exact byte-count enforcement, streaming SHA-256 verification, and safe final rename.
     */
    public static File streamAndVerify(InputStream in,
                                       File partFile,
                                       File targetFile,
                                       long expectedSizeBytes,
                                       String expectedSha256,
                                       ProgressListener listener,
                                       CancellationHandle handle) throws IOException {
        if (!UpdateSecurity.isValidSha256Hex(expectedSha256)) {
            throw new IllegalArgumentException("Invalid expected SHA-256 digest");
        }
        if (expectedSizeBytes <= 0L) {
            throw new IllegalArgumentException("expectedSizeBytes must be positive");
        }
        File parent = partFile.getParentFile();
        if (parent != null && !parent.exists() && !parent.mkdirs()) {
            throw new IOException("Failed to create staging directory");
        }
        deleteQuietly(partFile);

        final MessageDigest sha256;
        try {
            sha256 = MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException("SHA-256 unavailable", e);
        }

        long totalBytes = 0L;
        long lastProgressNanos = 0L;
        boolean reportedFirstProgress = false;
        boolean completed = false;
        try (FileOutputStream fos = new FileOutputStream(partFile)) {
            byte[] buf = new byte[STREAM_BUFFER_SIZE];
            int n;
            while ((n = in.read(buf)) != -1) {
                if (handle != null && handle.isCancelled()) {
                    throw new CancelledException();
                }
                totalBytes += n;
                if (totalBytes > expectedSizeBytes) {
                    throw new VerificationException(
                            VerificationException.Reason.SIZE_MISMATCH,
                            "Downloaded size exceeded expected size");
                }
                sha256.update(buf, 0, n);
                fos.write(buf, 0, n);

                if (listener != null) {
                    long nowNanos = System.nanoTime();
                    if (!reportedFirstProgress
                            || totalBytes == expectedSizeBytes
                            || (nowNanos - lastProgressNanos) >= PROGRESS_THROTTLE_NANOS) {
                        reportedFirstProgress = true;
                        lastProgressNanos = nowNanos;
                        listener.onProgress(totalBytes, expectedSizeBytes);
                    }
                }
            }
            fos.flush();

            if (handle != null && handle.isCancelled()) {
                throw new CancelledException();
            }
            if (totalBytes != expectedSizeBytes) {
                throw new VerificationException(
                        VerificationException.Reason.SIZE_MISMATCH,
                        "Downloaded " + totalBytes + " bytes, expected " + expectedSizeBytes);
            }
            String actualSha256 = UpdateSecurity.toHexLower(sha256.digest());
            if (!UpdateSecurity.constantTimeEquals(actualSha256, expectedSha256)) {
                throw new VerificationException(
                        VerificationException.Reason.SHA256_MISMATCH,
                        "SHA-256 verification failed");
            }
            completed = true;
        } finally {
            if (!completed) {
                deleteQuietly(partFile);
            }
        }

        if (targetFile.exists() && !targetFile.delete()) {
            deleteQuietly(partFile);
            throw new IOException("Could not replace existing APK file");
        }
        if (!partFile.renameTo(targetFile)) {
            deleteQuietly(partFile);
            throw new IOException("Could not finalize downloaded APK file");
        }
        if (listener != null) {
            listener.onProgress(totalBytes, expectedSizeBytes);
        }
        return targetFile;
    }

    /**
     * Prunes all {@code .part} staging files and any stale {@code .apk} files older than
     * {@code maxAgeMs} (or all {@code .apk} files when {@code deleteAllApks} is {@code true}).
     */
    public static int pruneUpdatesDir(File updatesDir, long maxAgeMs, long nowMs, boolean deleteAllApks) {
        if (updatesDir == null || !updatesDir.isDirectory()) {
            return 0;
        }
        File[] files = updatesDir.listFiles();
        if (files == null) {
            return 0;
        }
        int deleted = 0;
        for (File file : files) {
            if (file == null || !file.isFile()) {
                continue;
            }
            String name = file.getName();
            boolean shouldDelete = false;
            if (name.endsWith(".part")) {
                shouldDelete = true;
            } else if (name.endsWith(".apk")) {
                shouldDelete = deleteAllApks || (nowMs - file.lastModified()) > maxAgeMs;
            }
            if (shouldDelete && file.delete()) {
                deleted++;
            }
        }
        return deleted;
    }

    public static void deleteQuietly(File file) {
        if (file != null && file.exists()) {
            //noinspection ResultOfMethodCallIgnored
            file.delete();
        }
    }

    private static boolean isRedirectCode(int code) {
        return code == 301 || code == 302 || code == 303 || code == 307 || code == 308;
    }
}
