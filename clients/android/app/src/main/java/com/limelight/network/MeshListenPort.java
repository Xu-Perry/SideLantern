package com.limelight.network;

/**
 * Shared defaults, validation, and parsing rules for unified mesh underlay
 * listen ports (Tailscale UDP and EasyTier UDP+TCP).
 */
public final class MeshListenPort {
    /** Default mobile Tailscale WireGuard UDP listen port. */
    public static final int TAILSCALE_DEFAULT_PORT = 41643;
    /** Default mobile EasyTier underlay UDP+TCP listen port. */
    public static final int EASYTIER_DEFAULT_PORT = 11013;
    /** Minimum allowed custom listen port (inclusive). */
    public static final int MIN_CUSTOM_PORT = 1024;
    /** Maximum allowed custom listen port (inclusive). */
    public static final int MAX_CUSTOM_PORT = 65535;

    private MeshListenPort() {}

    /**
     * Returns {@code true} if {@code port} is {@code 0} (platform default) or in {@code [1024, 65535]}.
     */
    public static boolean isValid(int port) {
        return port == 0 || (port >= MIN_CUSTOM_PORT && port <= MAX_CUSTOM_PORT);
    }

    /**
     * Validates a custom listen port value, accepting {@code 0} (default) or {@code [1024, 65535]}.
     *
     * @throws IllegalArgumentException if {@code port} is outside the valid range.
     */
    public static int validate(int port) {
        if (!isValid(port)) {
            throw new IllegalArgumentException(
                    "Listen port must be 0 (default) or between "
                            + MIN_CUSTOM_PORT + " and " + MAX_CUSTOM_PORT + ": " + port);
        }
        return port;
    }

    /**
     * Strictly parses user input into a validated custom listen port:
     * {@code null}, blank, or {@code "0"} resolves to {@code 0} (default);
     * ASCII integer strings in {@code [1024, 65535]} return that port;
     * anything else throws {@link IllegalArgumentException}.
     */
    public static int parseInput(String raw) {
        if (raw == null) {
            return 0;
        }
        String trimmed = raw.trim();
        if (trimmed.isEmpty()) {
            return 0;
        }
        for (int i = 0; i < trimmed.length(); i++) {
            char c = trimmed.charAt(i);
            if (c < '0' || c > '9') {
                throw new IllegalArgumentException("Listen port must be an integer: " + trimmed);
            }
        }
        final int parsed;
        try {
            parsed = Integer.parseInt(trimmed);
        } catch (NumberFormatException e) {
            throw new IllegalArgumentException("Listen port out of range: " + trimmed, e);
        }
        return validate(parsed);
    }

    /**
     * Normalizes a persisted custom listen port, falling back to {@code 0} (default)
     * if a stored value is out of range.
     */
    public static int normalizeStored(int raw) {
        return isValid(raw) ? raw : 0;
    }

    /**
     * Sanitizes an active bound listen port reported by a native engine.
     * Values outside {@code [1, 65535]} are normalized to {@code 0} (unknown/stopped).
     */
    public static int sanitizeReportedPort(int raw) {
        return (raw >= 1 && raw <= MAX_CUSTOM_PORT) ? raw : 0;
    }
}
