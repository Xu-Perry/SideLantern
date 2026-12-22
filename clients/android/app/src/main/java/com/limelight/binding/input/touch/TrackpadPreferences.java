package com.limelight.binding.input.touch;

import com.limelight.binding.input.KeyboardShortcut;
import com.limelight.preferences.PreferenceConfiguration;

/**
 * Pure-Java resolution helpers for trackpad host preferences and macOS native multi-touch fallback.
 */
public final class TrackpadPreferences {
    public static final String SCROLL_FOLLOW_HOST = "follow_host";
    public static final String SCROLL_NATURAL = "natural";
    public static final String SCROLL_TRADITIONAL = "traditional";

    public static final String THREE_FINGER_FOLLOW_HOST = "follow_host";
    public static final String THREE_FINGER_DRAG = "three_finger_drag";
    public static final String THREE_FINGER_SYSTEM_GESTURES = "system_gestures";

    public static final float POINTER_SPEED_MIN = 0.5f;
    public static final float POINTER_SPEED_MAX = 2.5f;
    public static final float POINTER_SPEED_STEP = 0.1f;
    public static final float POINTER_SPEED_DEFAULT = 1.0f;

    public static final int POINTER_SPEED_MIN_PERCENT = 50;
    public static final int POINTER_SPEED_MAX_PERCENT = 250;
    public static final int POINTER_SPEED_STEP_PERCENT = 10;
    public static final int POINTER_SPEED_DEFAULT_PERCENT = 100;
    public static final int POINTER_SPEED_SEEKBAR_MAX =
            (POINTER_SPEED_MAX_PERCENT - POINTER_SPEED_MIN_PERCENT) / POINTER_SPEED_STEP_PERCENT;

    private TrackpadPreferences() {
    }

    public static float clampPointerSpeed(float speed) {
        if (Float.isNaN(speed) || Float.isInfinite(speed)) {
            return POINTER_SPEED_DEFAULT;
        }
        if (speed < POINTER_SPEED_MIN) {
            return POINTER_SPEED_MIN;
        }
        if (speed > POINTER_SPEED_MAX) {
            return POINTER_SPEED_MAX;
        }
        return speed;
    }

    public static int clampPointerSpeedPercent(int percent) {
        if (percent < POINTER_SPEED_MIN_PERCENT) {
            return POINTER_SPEED_MIN_PERCENT;
        }
        if (percent > POINTER_SPEED_MAX_PERCENT) {
            return POINTER_SPEED_MAX_PERCENT;
        }
        return percent;
    }

    public static int quantizePointerSpeedPercent(int percent) {
        int clamped = clampPointerSpeedPercent(percent);
        int rounded = ((clamped + (POINTER_SPEED_STEP_PERCENT / 2)) / POINTER_SPEED_STEP_PERCENT)
                * POINTER_SPEED_STEP_PERCENT;
        return clampPointerSpeedPercent(rounded);
    }

    public static float pointerSpeedPercentToMultiplier(int percent) {
        return clampPointerSpeedPercent(percent) / 100.0f;
    }

    public static int pointerSpeedMultiplierToPercent(float speed) {
        return quantizePointerSpeedPercent(Math.round(clampPointerSpeed(speed) * 100.0f));
    }

    public static int pointerSpeedProgressToPercent(int progress) {
        int clampedProgress = Math.max(0, Math.min(POINTER_SPEED_SEEKBAR_MAX, progress));
        return POINTER_SPEED_MIN_PERCENT + clampedProgress * POINTER_SPEED_STEP_PERCENT;
    }

    public static int pointerSpeedPercentToProgress(int percent) {
        int quantized = quantizePointerSpeedPercent(percent);
        return (quantized - POINTER_SPEED_MIN_PERCENT) / POINTER_SPEED_STEP_PERCENT;
    }

    public static String normalizeScrollDirection(String value) {
        if (SCROLL_NATURAL.equals(value)) {
            return SCROLL_NATURAL;
        }
        if (SCROLL_TRADITIONAL.equals(value)) {
            return SCROLL_TRADITIONAL;
        }
        return SCROLL_FOLLOW_HOST;
    }

    public static String normalizeThreeFingerMode(String value) {
        if (THREE_FINGER_DRAG.equals(value)) {
            return THREE_FINGER_DRAG;
        }
        if (THREE_FINGER_SYSTEM_GESTURES.equals(value)) {
            return THREE_FINGER_SYSTEM_GESTURES;
        }
        return THREE_FINGER_FOLLOW_HOST;
    }

    /**
     * Resolves effective natural scroll direction for the current session.
     * Older hosts without <HostNaturalScroll> default to true on macOS and false otherwise.
     */
    public static boolean resolveNaturalScroll(String scrollPref,
                                               String hostPlatform,
                                               Boolean hostNaturalScroll) {
        String normalized = normalizeScrollDirection(scrollPref);
        if (SCROLL_NATURAL.equals(normalized)) {
            return true;
        }
        if (SCROLL_TRADITIONAL.equals(normalized)) {
            return false;
        }
        if (hostNaturalScroll != null) {
            return hostNaturalScroll.booleanValue();
        }
        return KeyboardShortcut.isMacOsHost(hostPlatform);
    }

    /**
     * Resolves whether 3-finger drag is active for the current session.
     * Older hosts without <HostTrackpadThreeFingerDrag> default to false on all platforms.
     */
    public static boolean resolveThreeFingerDrag(String threeFingerPref,
                                                 String hostPlatform,
                                                 Boolean hostThreeFingerDrag) {
        String normalized = normalizeThreeFingerMode(threeFingerPref);
        if (THREE_FINGER_DRAG.equals(normalized)) {
            return true;
        }
        if (THREE_FINGER_SYSTEM_GESTURES.equals(normalized)) {
            return false;
        }
        if (hostThreeFingerDrag != null) {
            return hostThreeFingerDrag.booleanValue();
        }
        return false;
    }

    /**
     * Returns whether Native Multi-Touch should be shown in the in-stream settings sidebar
     * for the connected host platform.
     */
    public static boolean isNativeMultiTouchSelectableForHost(String hostPlatform) {
        return !KeyboardShortcut.isMacOsHost(hostPlatform);
    }

    /**
     * Resolves the effective session touch mode without mutating the user's saved global preference.
     * When Native Multi-Touch is configured on a macOS host or on a host that rejected native touch,
     * falls back cleanly to Trackpad mode for the session.
     */
    public static int resolveEffectiveTouchMode(int configuredTouchMode,
                                                String hostPlatform,
                                                boolean hostRejectedNativeTouch) {
        if (isNativeTouchAutoFallbackToTrackpad(configuredTouchMode, hostPlatform, hostRejectedNativeTouch)) {
            return PreferenceConfiguration.TOUCH_MODE_TRACKPAD;
        }
        return configuredTouchMode;
    }

    public static boolean isNativeTouchAutoFallbackToTrackpad(int configuredTouchMode,
                                                              String hostPlatform,
                                                              boolean hostRejectedNativeTouch) {
        return configuredTouchMode == PreferenceConfiguration.TOUCH_MODE_NATIVE
                && (KeyboardShortcut.isMacOsHost(hostPlatform) || hostRejectedNativeTouch);
    }
}
