package com.limelight.ui;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.res.Configuration;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.Display;
import android.view.Surface;
import android.view.WindowManager;

import com.limelight.utils.UiHelper;

/**
 * Self-contained accelerometer gravity monitor enabling app-internal in-stream auto-rotation
 * even when Android's system Auto-Rotate lock is enabled.
 *
 * <p>Uses {@link Sensor#TYPE_ACCELEROMETER} at {@link SensorManager#SENSOR_DELAY_UI}, applies
 * {@link RadialControlHubMath#targetOrientationForAcceleration} (|z| > 0.75 flat deadzone +
 * hysteresis), 450ms steady-hold debounce, and manual-override friendliness so manual Rotate
 * never snaps back until the device physically rotates to another orientation first.
 */
public final class GravityOrientationMonitor {
    public static final String PREFS_NAME = "SideLanternStreamUi";
    public static final String KEY_GRAVITY_AUTO_ROTATE = "sl_stream_gravity_auto_rotate";

    public interface Listener {
        void onDetectedOrientationChanged(int requestedScreenOrientation);
    }

    private final Context appContext;
    private final SensorManager sensorManager;
    private final Sensor accelerometer;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private Listener listener;

    private boolean monitoring = false;
    private boolean naturalLandscapeDevice = false;

    private int currentOrientation = RadialControlHubMath.ORIENTATION_UNSPECIFIED;
    private int candidateOrientation = RadialControlHubMath.ORIENTATION_UNSPECIFIED;
    private long candidateSinceMs = 0L;
    private int lastSteadyGravityOrientation = RadialControlHubMath.ORIENTATION_UNSPECIFIED;
    private int manualOverrideSuppressedGravity = RadialControlHubMath.ORIENTATION_UNSPECIFIED;
    private boolean awaitingInitialManualGravityCapture = false;

    private final SensorEventListener sensorListener = new SensorEventListener() {
        @Override
        public void onSensorChanged(SensorEvent event) {
            if (!monitoring || event == null || event.values == null || event.values.length < 3) {
                return;
            }
            double rawX = event.values[0] / RadialControlHubMath.GRAVITY_STANDARD_G;
            double rawY = event.values[1] / RadialControlHubMath.GRAVITY_STANDARD_G;
            double rawZ = event.values[2] / RadialControlHubMath.GRAVITY_STANDARD_G;

            // Normalize natural-landscape tablets onto the same portrait-natural reference axes.
            double gx = naturalLandscapeDevice ? rawY : rawX;
            double gy = naturalLandscapeDevice ? -rawX : rawY;
            handleAcceleration(gx, gy, rawZ, SystemClock.elapsedRealtime());
        }

        @Override
        public void onAccuracyChanged(Sensor sensor, int accuracy) {
            // No-op
        }
    };

    public GravityOrientationMonitor(Context context) {
        this.appContext = context.getApplicationContext();
        this.sensorManager = (SensorManager) appContext.getSystemService(Context.SENSOR_SERVICE);
        this.accelerometer = sensorManager != null
                ? sensorManager.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)
                : null;
    }

    /**
     * Loads the persisted gravity auto-rotate preference (defaults to {@code true} on phone/tablet,
     * always {@code false} on Android TV).
     */
    public static boolean isAutoRotateEnabled(Context context) {
        if (context == null || UiHelper.isTelevision(context)) {
            return false;
        }
        SharedPreferences prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        return prefs.getBoolean(KEY_GRAVITY_AUTO_ROTATE, true);
    }

    /**
     * Persists the gravity auto-rotate preference (ignored on Android TV).
     */
    public static void setAutoRotateEnabled(Context context, boolean enabled) {
        if (context == null || UiHelper.isTelevision(context)) {
            return;
        }
        context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                .edit()
                .putBoolean(KEY_GRAVITY_AUTO_ROTATE, enabled)
                .apply();
    }

    /**
     * Resolves the current Activity display orientation into one of
     * {@link RadialControlHubMath#ORIENTATION_PORTRAIT},
     * {@link RadialControlHubMath#ORIENTATION_LANDSCAPE}, or
     * {@link RadialControlHubMath#ORIENTATION_REVERSE_LANDSCAPE}.
     */
    public static int resolveCurrentOrientation(Activity activity) {
        if (activity == null) {
            return RadialControlHubMath.ORIENTATION_UNSPECIFIED;
        }
        int configOrientation = activity.getResources().getConfiguration().orientation;
        int rotation = getDisplayRotation(activity);
        if (configOrientation == Configuration.ORIENTATION_PORTRAIT) {
            return RadialControlHubMath.ORIENTATION_PORTRAIT;
        }
        if (configOrientation == Configuration.ORIENTATION_LANDSCAPE) {
            boolean naturalLandscape = isNaturalLandscape(activity, configOrientation, rotation);
            if (naturalLandscape) {
                return (rotation == Surface.ROTATION_180)
                        ? RadialControlHubMath.ORIENTATION_REVERSE_LANDSCAPE
                        : RadialControlHubMath.ORIENTATION_LANDSCAPE;
            }
            return (rotation == Surface.ROTATION_270)
                    ? RadialControlHubMath.ORIENTATION_REVERSE_LANDSCAPE
                    : RadialControlHubMath.ORIENTATION_LANDSCAPE;
        }
        return RadialControlHubMath.ORIENTATION_UNSPECIFIED;
    }

    /**
     * Maps a requested Android {@code ActivityInfo.SCREEN_ORIENTATION_*} value into our normalized
     * orientation enum for manual override tracking.
     */
    public static int normalizeRequestedOrientation(int screenOrientation) {
        switch (screenOrientation) {
            case ActivityInfo.SCREEN_ORIENTATION_PORTRAIT:
            case ActivityInfo.SCREEN_ORIENTATION_USER_PORTRAIT:
            case ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT:
                return RadialControlHubMath.ORIENTATION_PORTRAIT;
            case ActivityInfo.SCREEN_ORIENTATION_REVERSE_LANDSCAPE:
                return RadialControlHubMath.ORIENTATION_REVERSE_LANDSCAPE;
            case ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE:
            case ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE:
            case ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE:
                return RadialControlHubMath.ORIENTATION_LANDSCAPE;
            default:
                return RadialControlHubMath.ORIENTATION_UNSPECIFIED;
        }
    }

    public void setListener(Listener listener) {
        this.listener = listener;
    }

    public boolean isMonitoring() {
        return monitoring;
    }

    /**
     * Starts low-power accelerometer monitoring synced to the current Activity orientation.
     * Gracefully no-ops when accelerometer hardware is unavailable.
     */
    public void start(Activity activity) {
        if (activity == null || UiHelper.isTelevision(activity)) {
            return;
        }
        int configOrientation = activity.getResources().getConfiguration().orientation;
        int rotation = getDisplayRotation(activity);
        this.naturalLandscapeDevice = isNaturalLandscape(activity, configOrientation, rotation);
        int resolved = resolveCurrentOrientation(activity);
        startWithCurrentOrientation(resolved);
    }

    public void startWithCurrentOrientation(int orientation) {
        if (orientation != RadialControlHubMath.ORIENTATION_UNSPECIFIED) {
            this.currentOrientation = orientation;
        }
        if (monitoring) {
            return;
        }
        if (sensorManager == null || accelerometer == null) {
            return;
        }
        monitoring = true;
        candidateOrientation = RadialControlHubMath.ORIENTATION_UNSPECIFIED;
        candidateSinceMs = 0L;
        try {
            sensorManager.registerListener(sensorListener, accelerometer, SensorManager.SENSOR_DELAY_UI);
        } catch (RuntimeException ignored) {
            monitoring = false;
        }
    }

    /**
     * Stops accelerometer updates immediately and clears pending candidate debounce state.
     */
    public void stop() {
        if (!monitoring) {
            return;
        }
        monitoring = false;
        candidateOrientation = RadialControlHubMath.ORIENTATION_UNSPECIFIED;
        candidateSinceMs = 0L;
        if (sensorManager != null) {
            try {
                sensorManager.unregisterListener(sensorListener);
            } catch (RuntimeException ignored) {
            }
        }
    }

    /**
     * Syncs the monitor after a user-initiated manual Rotate action so gravity does not
     * immediately flip back until the device physically rotates to a different orientation first.
     */
    public void notifyManualOrientationApplied(int requestedScreenOrientation) {
        int normalized = normalizeRequestedOrientation(requestedScreenOrientation);
        if (normalized == RadialControlHubMath.ORIENTATION_UNSPECIFIED) {
            return;
        }
        currentOrientation = normalized;
        candidateOrientation = RadialControlHubMath.ORIENTATION_UNSPECIFIED;
        candidateSinceMs = 0L;

        if (lastSteadyGravityOrientation != RadialControlHubMath.ORIENTATION_UNSPECIFIED
                && lastSteadyGravityOrientation != normalized) {
            manualOverrideSuppressedGravity = lastSteadyGravityOrientation;
            awaitingInitialManualGravityCapture = false;
        } else {
            manualOverrideSuppressedGravity = RadialControlHubMath.ORIENTATION_UNSPECIFIED;
            awaitingInitialManualGravityCapture = true;
        }
    }

    private void handleAcceleration(double x, double y, double z, long nowMs) {
        int detected = RadialControlHubMath.targetOrientationForAcceleration(x, y, z, currentOrientation);
        if (detected == RadialControlHubMath.ORIENTATION_UNSPECIFIED) {
            return;
        }

        if (detected != candidateOrientation) {
            candidateOrientation = detected;
            candidateSinceMs = nowMs;
            return;
        }

        if ((nowMs - candidateSinceMs) < RadialControlHubMath.GRAVITY_ORIENTATION_DEBOUNCE_MS) {
            return;
        }

        lastSteadyGravityOrientation = detected;

        if (awaitingInitialManualGravityCapture) {
            awaitingInitialManualGravityCapture = false;
            if (detected != currentOrientation) {
                manualOverrideSuppressedGravity = detected;
                return;
            }
        }

        if (manualOverrideSuppressedGravity != RadialControlHubMath.ORIENTATION_UNSPECIFIED) {
            if (detected == manualOverrideSuppressedGravity) {
                return;
            }
            // Device physically rotated to a different orientation: lift manual suppression.
            manualOverrideSuppressedGravity = RadialControlHubMath.ORIENTATION_UNSPECIFIED;
        }

        if (detected != currentOrientation) {
            currentOrientation = detected;
            final int requestedOrientation = toActivityInfoOrientation(detected);
            final Listener activeListener = this.listener;
            if (activeListener != null && requestedOrientation != ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED) {
                if (Looper.myLooper() == Looper.getMainLooper()) {
                    if (monitoring) {
                        activeListener.onDetectedOrientationChanged(requestedOrientation);
                    }
                } else {
                    mainHandler.post(() -> {
                        if (monitoring) {
                            activeListener.onDetectedOrientationChanged(requestedOrientation);
                        }
                    });
                }
            }
        }
    }

    private static int toActivityInfoOrientation(int orientation) {
        switch (orientation) {
            case RadialControlHubMath.ORIENTATION_PORTRAIT:
                return ActivityInfo.SCREEN_ORIENTATION_PORTRAIT;
            case RadialControlHubMath.ORIENTATION_LANDSCAPE:
                return ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE;
            case RadialControlHubMath.ORIENTATION_REVERSE_LANDSCAPE:
                return ActivityInfo.SCREEN_ORIENTATION_REVERSE_LANDSCAPE;
            default:
                return ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED;
        }
    }

    @SuppressWarnings("deprecation")
    private static int getDisplayRotation(Activity activity) {
        try {
            if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.R) {
                Display display = activity.getDisplay();
                if (display != null) {
                    return display.getRotation();
                }
            }
            WindowManager wm = activity.getWindowManager();
            if (wm != null && wm.getDefaultDisplay() != null) {
                return wm.getDefaultDisplay().getRotation();
            }
        } catch (RuntimeException ignored) {
        }
        return Surface.ROTATION_0;
    }

    private static boolean isNaturalLandscape(Activity activity, int configOrientation, int rotation) {
        boolean rotated90Or270 = (rotation == Surface.ROTATION_90 || rotation == Surface.ROTATION_270);
        if (configOrientation == Configuration.ORIENTATION_LANDSCAPE) {
            return !rotated90Or270;
        }
        if (configOrientation == Configuration.ORIENTATION_PORTRAIT) {
            return rotated90Or270;
        }
        return false;
    }
}
