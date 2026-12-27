package com.limelight.ui;

import android.content.Context;
import android.content.SharedPreferences;

import com.limelight.nvstream.http.NvApp;
import com.limelight.nvstream.http.StreamModesResponse;

import org.json.JSONArray;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Per-host preferences for SideLantern device browser:
 * - Selected desktop application ID (or auto-matched by common desktop names)
 * - Selected quick-launch application IDs
 * - Selected unified display mode (extend / secondary / primary)
 */
public final class DeviceBrowserPrefs {
    private static final String PREF_FILE = "SideLanternDeviceBrowser";
    private static final String DESKTOP_KEY_PREFIX = "SideLantern.DesktopApp.";
    private static final String QUICK_KEY_PREFIX = "SideLantern.QuickLaunch.";
    private static final String DISPLAY_MODE_KEY_PREFIX = "SideLantern.DisplayMode.";
    private static final String LEGACY_VIRTUAL_SUBMODE_KEY_PREFIX = "SideLantern.VirtualSubmode.";
    private static final String LEGACY_APP_DISPLAY_TARGET_KEY_PREFIX = "SideLantern.AppDisplayTarget.";

    public static final class StreamLaunchDecision {
        public enum Action {
            LAUNCH,
            GUARD_SECONDARY_WHILE_PRIMARY_ACTIVE,
            GUARD_PRIMARY_WHILE_SECONDARY_ACTIVE,
            PRIMARY_CONFLICT,
            SECONDARY_CONFLICT
        }

        public final Action action;
        public final String mode;
        public final boolean resumeAnyRunningSession;

        public StreamLaunchDecision(Action action, String mode, boolean resumeAnyRunningSession) {
            this.action = action;
            this.mode = mode;
            this.resumeAnyRunningSession = resumeAnyRunningSession;
        }
    }

    private static final Set<String> DESKTOP_NAMES = new HashSet<>(Arrays.asList(
            "desktop", "桌面", "远程桌面", "entire desktop"
    ));

    private DeviceBrowserPrefs() {}

    private static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences(PREF_FILE, Context.MODE_PRIVATE);
    }

    public static NvApp findDesktopApp(Context context, String hostUuid, List<NvApp> apps) {
        if (apps == null || apps.isEmpty()) {
            return null;
        }
        String savedId = hostUuid != null ? prefs(context).getString(DESKTOP_KEY_PREFIX + hostUuid, null) : null;
        return selectDesktopApp(savedId, apps);
    }

    public static NvApp selectDesktopApp(String savedAppId, List<NvApp> apps) {
        if (apps == null || apps.isEmpty()) {
            return null;
        }
        if (savedAppId != null && !savedAppId.isEmpty()) {
            for (NvApp app : apps) {
                if (savedAppId.equals(Integer.toString(app.getAppId()))) {
                    return app;
                }
            }
        }
        List<NvApp> sorted = new ArrayList<>(apps);
        Collections.sort(sorted, (a, b) -> {
            String na = a.getAppName() != null ? a.getAppName() : "";
            String nb = b.getAppName() != null ? b.getAppName() : "";
            return na.compareToIgnoreCase(nb);
        });
        for (NvApp app : sorted) {
            if (app.getAppName() != null && DESKTOP_NAMES.contains(app.getAppName().trim().toLowerCase(Locale.US))) {
                return app;
            }
        }
        return null;
    }

    public static void setDesktopApp(Context context, String hostUuid, NvApp app) {
        if (hostUuid == null || app == null) return;
        prefs(context).edit()
                .putString(DESKTOP_KEY_PREFIX + hostUuid, Integer.toString(app.getAppId()))
                .apply();
    }

    public static Set<String> getQuickLaunchAppIds(Context context, String hostUuid, List<NvApp> apps, Set<Integer> hiddenIds) {
        if (hostUuid != null && prefs(context).contains(QUICK_KEY_PREFIX + hostUuid)) {
            String json = prefs(context).getString(QUICK_KEY_PREFIX + hostUuid, null);
            Set<String> parsed = parseIdSet(json);
            if (parsed != null) {
                return parsed;
            }
        }
        NvApp desktop = findDesktopApp(context, hostUuid, apps);
        Set<String> defaults = new HashSet<>();
        if (apps != null) {
            for (NvApp app : apps) {
                if (hiddenIds != null && hiddenIds.contains(app.getAppId())) continue;
                if (desktop != null && app.getAppId() == desktop.getAppId()) continue;
                defaults.add(Integer.toString(app.getAppId()));
            }
        }
        return defaults;
    }

    public static void setQuickLaunchAppIds(Context context, String hostUuid, Set<String> appIds) {
        if (hostUuid == null) return;
        JSONArray arr = new JSONArray();
        if (appIds != null) {
            for (String id : appIds) {
                if (id != null && !id.isEmpty()) {
                    arr.put(id);
                }
            }
        }
        prefs(context).edit()
                .putString(QUICK_KEY_PREFIX + hostUuid, arr.toString())
                .apply();
    }

    public static String normalizeDisplayMode(String raw) {
        if (StreamModesResponse.MODE_PRIMARY.equals(raw)) {
            return StreamModesResponse.MODE_PRIMARY;
        }
        if (StreamModesResponse.MODE_SECONDARY.equals(raw)) {
            return StreamModesResponse.MODE_SECONDARY;
        }
        return StreamModesResponse.MODE_EXTEND;
    }

    public static String resolveEffectiveDisplayMode(String preferred,
                                                     boolean extendAvailable,
                                                     boolean secondaryAvailable) {
        if (!extendAvailable && !secondaryAvailable) {
            return StreamModesResponse.MODE_PRIMARY;
        }
        String normalized = normalizeDisplayMode(preferred);
        if (StreamModesResponse.MODE_PRIMARY.equals(normalized)) {
            return StreamModesResponse.MODE_PRIMARY;
        }
        if (StreamModesResponse.MODE_SECONDARY.equals(normalized) && secondaryAvailable) {
            return StreamModesResponse.MODE_SECONDARY;
        }
        if (StreamModesResponse.MODE_EXTEND.equals(normalized) && extendAvailable) {
            return StreamModesResponse.MODE_EXTEND;
        }
        if (extendAvailable) {
            return StreamModesResponse.MODE_EXTEND;
        }
        return StreamModesResponse.MODE_SECONDARY;
    }

    public static String getSelectedDisplayMode(Context context, String hostUuid) {
        if (hostUuid == null) {
            return StreamModesResponse.MODE_EXTEND;
        }
        SharedPreferences shared = prefs(context);
        String saved = shared.getString(DISPLAY_MODE_KEY_PREFIX + hostUuid, null);
        if (saved == null) {
            saved = shared.getString(LEGACY_VIRTUAL_SUBMODE_KEY_PREFIX + hostUuid, null);
        }
        return normalizeDisplayMode(saved);
    }

    public static void setSelectedDisplayMode(Context context, String hostUuid, String mode) {
        if (hostUuid == null) {
            return;
        }
        prefs(context).edit()
                .putString(DISPLAY_MODE_KEY_PREFIX + hostUuid, normalizeDisplayMode(mode))
                .apply();
    }

    public static StreamLaunchDecision resolveStreamLaunchDecision(String selectedMode,
                                                                   boolean isDesktop,
                                                                   boolean supportsDisplayModes,
                                                                   boolean extendAvailable,
                                                                   boolean secondaryAvailable,
                                                                   boolean primaryActive,
                                                                   boolean secondaryActive) {
        String effectiveMode = supportsDisplayModes
                ? resolveEffectiveDisplayMode(selectedMode, extendAvailable, secondaryAvailable)
                : StreamModesResponse.MODE_PRIMARY;

        if (StreamModesResponse.MODE_EXTEND.equals(effectiveMode)) {
            return new StreamLaunchDecision(
                    StreamLaunchDecision.Action.LAUNCH,
                    StreamModesResponse.MODE_EXTEND,
                    true);
        }
        if (StreamModesResponse.MODE_SECONDARY.equals(effectiveMode)) {
            if (primaryActive) {
                return new StreamLaunchDecision(
                        StreamLaunchDecision.Action.GUARD_SECONDARY_WHILE_PRIMARY_ACTIVE,
                        StreamModesResponse.MODE_SECONDARY,
                        true);
            }
            if (secondaryActive) {
                return new StreamLaunchDecision(
                        StreamLaunchDecision.Action.SECONDARY_CONFLICT,
                        StreamModesResponse.MODE_SECONDARY,
                        true);
            }
            return new StreamLaunchDecision(
                    StreamLaunchDecision.Action.LAUNCH,
                    StreamModesResponse.MODE_SECONDARY,
                    isDesktop);
        }
        if (primaryActive) {
            return new StreamLaunchDecision(
                    StreamLaunchDecision.Action.PRIMARY_CONFLICT,
                    StreamModesResponse.MODE_PRIMARY,
                    true);
        }
        if (secondaryActive) {
            return new StreamLaunchDecision(
                    StreamLaunchDecision.Action.GUARD_PRIMARY_WHILE_SECONDARY_ACTIVE,
                    StreamModesResponse.MODE_PRIMARY,
                    true);
        }
        return new StreamLaunchDecision(
                StreamLaunchDecision.Action.LAUNCH,
                StreamModesResponse.MODE_PRIMARY,
                isDesktop);
    }

    public static boolean shouldShowVirtualDisplayHero(boolean isNvidiaServer,
                                                       StreamModesResponse probedModes) {
        if (isNvidiaServer) {
            return false;
        }
        if (probedModes == null || probedModes.getHttpStatusCode() == 0) {
            return true;
        }
        return probedModes.supportsAnyVirtualDisplay();
    }

    public static String formatViewerSummary(String primaryViewersCsv) {
        if (primaryViewersCsv == null || primaryViewersCsv.trim().isEmpty()) {
            return "";
        }
        StringBuilder sb = new StringBuilder();
        for (String part : primaryViewersCsv.split(",")) {
            String trimmed = part.trim();
            if (trimmed.isEmpty()) {
                continue;
            }
            if (sb.length() > 0) {
                sb.append(", ");
            }
            sb.append(trimmed);
        }
        return sb.toString();
    }

    public static void clearForHost(Context context, String hostUuid) {
        if (hostUuid == null) return;
        SharedPreferences shared = prefs(context);
        SharedPreferences.Editor editor = shared.edit()
                .remove(DESKTOP_KEY_PREFIX + hostUuid)
                .remove(QUICK_KEY_PREFIX + hostUuid)
                .remove(DISPLAY_MODE_KEY_PREFIX + hostUuid)
                .remove(LEGACY_VIRTUAL_SUBMODE_KEY_PREFIX + hostUuid);
        String appTargetPrefix = LEGACY_APP_DISPLAY_TARGET_KEY_PREFIX + hostUuid + ".";
        Map<String, ?> all = shared.getAll();
        if (all != null) {
            for (String key : all.keySet()) {
                if (key != null && key.startsWith(appTargetPrefix)) {
                    editor.remove(key);
                }
            }
        }
        editor.apply();
    }

    private static Set<String> parseIdSet(String json) {
        if (json == null) return null;
        try {
            JSONArray arr = new JSONArray(json);
            Set<String> ids = new HashSet<>();
            for (int i = 0; i < arr.length(); i++) {
                String id = arr.optString(i, null);
                if (id != null && !id.isEmpty()) {
                    ids.add(id);
                }
            }
            return ids;
        } catch (Exception e) {
            return null;
        }
    }
}
