package com.limelight.update;

import android.content.Context;
import android.content.SharedPreferences;

/**
 * Dedicated SharedPreferences store for in-app updater anti-nagging state
 * ({@code lastCheckedAt} throttle timestamp and {@code ignoredVersion}).
 */
public final class UpdateStore {
    public static final String PREFS_NAME = "sidelantern_updater";
    public static final String KEY_LAST_CHECKED_AT = "last_checked_at";
    public static final String KEY_IGNORED_VERSION = "ignored_version";
    public static final long AUTO_CHECK_THROTTLE_MS = 24L * 60L * 60L * 1000L;
    public static final long AUTO_CHECK_DELAY_MS = 4_000L;

    private final SharedPreferences prefs;

    public UpdateStore(Context context) {
        this.prefs = context.getApplicationContext()
                .getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
    }

    /**
     * Pure JVM throttle decision: returns {@code true} when an automatic update check is due.
     */
    public static boolean shouldRunAutoCheck(long nowMs, long lastCheckedAtMs, long throttleMs) {
        if (lastCheckedAtMs <= 0L) {
            return true;
        }
        if (nowMs < lastCheckedAtMs) {
            return true;
        }
        return (nowMs - lastCheckedAtMs) >= throttleMs;
    }

    /**
     * Pure JVM version-ignore comparison.
     */
    public static boolean isVersionIgnored(String ignoredVersion, String remoteVersion) {
        if (ignoredVersion == null || remoteVersion == null) {
            return false;
        }
        String ignored = ignoredVersion.trim();
        String remote = remoteVersion.trim();
        return !ignored.isEmpty() && ignored.equals(remote);
    }

    public long getLastCheckedAt() {
        return prefs.getLong(KEY_LAST_CHECKED_AT, 0L);
    }

    public void setLastCheckedAt(long timestampMs) {
        prefs.edit().putLong(KEY_LAST_CHECKED_AT, timestampMs).apply();
    }

    public String getIgnoredVersion() {
        return prefs.getString(KEY_IGNORED_VERSION, null);
    }

    public void setIgnoredVersion(String version) {
        if (version == null || version.trim().isEmpty()) {
            prefs.edit().remove(KEY_IGNORED_VERSION).apply();
        } else {
            prefs.edit().putString(KEY_IGNORED_VERSION, version.trim()).apply();
        }
    }

    public boolean shouldRunAutoCheck(long nowMs) {
        return shouldRunAutoCheck(nowMs, getLastCheckedAt(), AUTO_CHECK_THROTTLE_MS);
    }
}
