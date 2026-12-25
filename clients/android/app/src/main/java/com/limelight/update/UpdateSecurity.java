package com.limelight.update;

import java.io.File;
import java.io.IOException;
import java.net.URI;
import java.net.URISyntaxException;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Locale;
import java.util.regex.Pattern;

/**
 * Pure JVM security validators for metadata/download URLs, redirect chains,
 * filenames, SHA-256 digests, and target storage paths.
 */
public final class UpdateSecurity {
    public static final String HOST_WEBSITE = "sidelantern.com";
    public static final String HOST_DOWNLOAD_CDN = "dl.sidelantern.com";
    public static final String HOST_GITHUB = "github.com";
    public static final String HOST_GITHUB_OBJECTS = "objects.githubusercontent.com";
    public static final String HOST_GITHUB_RELEASE_ASSETS = "release-assets.githubusercontent.com";

    public static final String METADATA_PATH = "/releases.json";
    public static final String GITHUB_DOWNLOAD_PATH_PREFIX = "/Xu-Perry/SideLantern/releases/download/";

    private static final Pattern SAFE_APK_FILENAME_PATTERN =
            Pattern.compile("^[A-Za-z0-9._-]+\\.apk$");
    private static final Pattern SHA256_HEX_PATTERN =
            Pattern.compile("^[0-9a-f]{64}$");
    private static final Pattern ENCODED_TRAVERSAL_PATTERN =
            Pattern.compile("(?i)(%2e%2e|%2f|%5c|%00)");

    private UpdateSecurity() {}

    /**
     * Validates that {@code filename} is a safe basename ending in {@code .apk} with no
     * directory separators, traversal sequences, or control characters.
     */
    public static boolean isSafeApkFilename(String filename) {
        if (filename == null || filename.isEmpty() || filename.length() > 128) {
            return false;
        }
        if (filename.contains("..") || filename.contains("/") || filename.contains("\\")) {
            return false;
        }
        return SAFE_APK_FILENAME_PATTERN.matcher(filename).matches();
    }

    /**
     * Validates a metadata endpoint URL: strict HTTPS, no userinfo, default port only,
     * no traversal, and exact allowed host + {@code /releases.json} path.
     */
    public static boolean isAllowedMetadataUrl(String rawUrl) {
        URI uri = parseStrictHttpsUri(rawUrl);
        if (uri == null) {
            return false;
        }
        String host = normalizeHost(uri.getHost());
        String rawPath = uri.getRawPath();
        if (rawPath == null || !METADATA_PATH.equals(rawPath)) {
            return false;
        }
        return HOST_WEBSITE.equals(host) || HOST_DOWNLOAD_CDN.equals(host);
    }

    /**
     * Validates an artifact download URL or redirect target against the strict HTTPS allowlist
     * defined in the SideLantern in-app updater specification.
     */
    public static boolean isAllowedDownloadUrl(String rawUrl) {
        URI uri = parseStrictHttpsUri(rawUrl);
        if (uri == null) {
            return false;
        }
        String host = normalizeHost(uri.getHost());
        String rawPath = uri.getRawPath();
        if (rawPath == null || rawPath.isEmpty() || !rawPath.startsWith("/")) {
            return false;
        }
        if (HOST_DOWNLOAD_CDN.equals(host)) {
            return rawPath.startsWith("/v") && rawPath.length() > 2;
        }
        if (HOST_GITHUB.equals(host)) {
            return rawPath.startsWith(GITHUB_DOWNLOAD_PATH_PREFIX)
                    && rawPath.length() > GITHUB_DOWNLOAD_PATH_PREFIX.length();
        }
        return HOST_GITHUB_OBJECTS.equals(host) || HOST_GITHUB_RELEASE_ASSETS.equals(host);
    }

    /**
     * Validates that {@code rawUrl} is an allowed download URL whose path matches the exact
     * {@code /<tag>/<filename>} convention for {@code dl.sidelantern.com} or GitHub Releases.
     */
    public static boolean isAllowedReleaseAssetUrl(String rawUrl, String tag, String filename) {
        if (!isAllowedDownloadUrl(rawUrl) || tag == null || tag.isEmpty() || !isSafeApkFilename(filename)) {
            return false;
        }
        URI uri = parseStrictHttpsUri(rawUrl);
        if (uri == null) {
            return false;
        }
        String host = normalizeHost(uri.getHost());
        String rawPath = uri.getRawPath();
        if (HOST_DOWNLOAD_CDN.equals(host)) {
            return ("/" + tag + "/" + filename).equals(rawPath);
        }
        if (HOST_GITHUB.equals(host)) {
            return (GITHUB_DOWNLOAD_PATH_PREFIX + tag + "/" + filename).equals(rawPath);
        }
        return false;
    }

    /**
     * Resolves an HTTP {@code Location} header relative to {@code currentUrl} and validates
     * the resulting redirect hop against the metadata or download allowlist.
     *
     * @return the normalized resolved URL string if allowed, or {@code null} if rejected.
     */
    public static String resolveAndValidateRedirect(String currentUrl,
                                                    String locationHeader,
                                                    boolean isMetadataRequest) {
        if (currentUrl == null || locationHeader == null) {
            return null;
        }
        String trimmedLocation = locationHeader.trim();
        if (trimmedLocation.isEmpty()) {
            return null;
        }
        URI base = parseStrictHttpsUri(currentUrl);
        if (base == null) {
            return null;
        }
        URI resolved;
        try {
            resolved = base.resolve(trimmedLocation);
        } catch (IllegalArgumentException e) {
            return null;
        }
        String resolvedStr = resolved.toString();
        boolean allowed = isMetadataRequest
                ? isAllowedMetadataUrl(resolvedStr)
                : isAllowedDownloadUrl(resolvedStr);
        return allowed ? resolvedStr : null;
    }

    /**
     * Validates that {@code sha256} is exactly 64 lowercase hexadecimal characters.
     */
    public static boolean isValidSha256Hex(String sha256) {
        return sha256 != null && SHA256_HEX_PATTERN.matcher(sha256).matches();
    }

    /**
     * Constant-time equality check for two non-null strings (used for SHA-256 comparison).
     */
    public static boolean constantTimeEquals(String a, String b) {
        if (a == null || b == null) {
            return false;
        }
        return MessageDigest.isEqual(
                a.getBytes(StandardCharsets.UTF_8),
                b.getBytes(StandardCharsets.UTF_8));
    }

    /**
     * Encodes raw digest bytes as lowercase hexadecimal.
     */
    public static String toHexLower(byte[] bytes) {
        char[] hex = new char[bytes.length * 2];
        final char[] alphabet = "0123456789abcdef".toCharArray();
        for (int i = 0; i < bytes.length; i++) {
            int v = bytes[i] & 0xFF;
            hex[i * 2] = alphabet[v >>> 4];
            hex[i * 2 + 1] = alphabet[v & 0x0F];
        }
        return new String(hex);
    }

    /**
     * Resolves {@code filename} safely inside {@code updatesDir}, rejecting invalid filenames
     * and any canonical path escape.
     */
    public static File resolveSafeApkFile(File updatesDir, String filename) throws IOException {
        if (updatesDir == null) {
            throw new IllegalArgumentException("updatesDir must not be null");
        }
        if (!isSafeApkFilename(filename)) {
            throw new SecurityException("Unsafe APK filename: " + filename);
        }
        File target = new File(updatesDir, filename);
        assertInsideDirectory(updatesDir, target);
        return target;
    }

    /**
     * Returns the {@code .part} staging file corresponding to a validated APK target file.
     */
    public static File resolvePartFile(File updatesDir, String filename) throws IOException {
        File target = resolveSafeApkFile(updatesDir, filename);
        File part = new File(updatesDir, target.getName() + ".part");
        assertInsideDirectory(updatesDir, part);
        return part;
    }

    private static void assertInsideDirectory(File dir, File candidate) throws IOException {
        String dirCanonical = dir.getCanonicalPath();
        String candidateCanonical = candidate.getCanonicalPath();
        if (!candidateCanonical.startsWith(dirCanonical + File.separator)) {
            throw new SecurityException("Path escapes updates directory: " + candidate.getName());
        }
    }

    private static URI parseStrictHttpsUri(String rawUrl) {
        if (rawUrl == null) {
            return null;
        }
        String trimmed = rawUrl.trim();
        if (trimmed.isEmpty() || containsControlChars(trimmed)) {
            return null;
        }
        URI uri;
        try {
            uri = new URI(trimmed);
        } catch (URISyntaxException e) {
            return null;
        }
        String scheme = uri.getScheme();
        if (scheme == null || !"https".equalsIgnoreCase(scheme)) {
            return null;
        }
        if (uri.getRawUserInfo() != null) {
            return null;
        }
        String rawAuthority = uri.getRawAuthority();
        if (rawAuthority != null && rawAuthority.contains("@")) {
            return null;
        }
        int port = uri.getPort();
        if (port != -1 && port != 443) {
            return null;
        }
        String host = uri.getHost();
        if (host == null || host.isEmpty()) {
            return null;
        }
        String rawPath = uri.getRawPath();
        String decodedPath = uri.getPath();
        if (rawPath == null || decodedPath == null) {
            return null;
        }
        if (hasPathTraversal(rawPath) || hasPathTraversal(decodedPath)) {
            return null;
        }
        if (ENCODED_TRAVERSAL_PATTERN.matcher(rawPath).find()) {
            return null;
        }
        if (uri.getRawFragment() != null) {
            return null;
        }
        return uri;
    }

    private static boolean hasPathTraversal(String path) {
        if (path.contains("\\") || path.indexOf('\0') >= 0) {
            return true;
        }
        String[] segments = path.split("/");
        for (String segment : segments) {
            if ("..".equals(segment)) {
                return true;
            }
        }
        return false;
    }

    private static boolean containsControlChars(String s) {
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c <= 0x1F || c == 0x7F) {
                return true;
            }
        }
        return false;
    }

    private static String normalizeHost(String host) {
        return host == null ? "" : host.toLowerCase(Locale.US);
    }
}
