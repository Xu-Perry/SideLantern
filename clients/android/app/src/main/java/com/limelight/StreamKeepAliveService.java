package com.limelight;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;

import com.limelight.nvstream.StreamBackgroundStateMachine;

/**
 * Bounded foreground service that keeps the process and network sockets alive during the
 * Tier 1 short-background grace window (20 s) so Android 12+ App Freezer / cached-process
 * throttling cannot suspend {@code graceTimeoutRunnable} or ENet/UDP heartbeats.
 *
 * <p>Lifecycle guarantees:
 * <ul>
 *   <li>Started when {@link Game} transitions into background while {@code ACTIVE}, and stopped
 *       immediately on foreground return, grace timeout, disconnect, or exit.</li>
 *   <li>Enforces an independent {@link #HARD_TIMEOUT_MS} (25 s) self-stop failsafe so it can
 *       never linger in the background.</li>
 *   <li>Uses {@code START_NOT_STICKY} and {@code stopWithTask="true"}.</li>
 *   <li>Holds a service-scoped {@link WifiManager.WifiLock} released unconditionally on stop/destroy.</li>
 * </ul>
 */
public class StreamKeepAliveService extends Service {

    public static final String ACTION_START = "com.limelight.StreamKeepAliveService.START";
    public static final String ACTION_STOP = "com.limelight.StreamKeepAliveService.STOP";

    public static final String CHANNEL_ID = "sidelantern_stream_keepalive";
    public static final int NOTIFICATION_ID = 0x51A1;

    /** Hard self-stop ceiling (20 s grace + 5 s safety margin; never lingers). */
    public static final long HARD_TIMEOUT_MS = 25_000L;

    private static final String LOG_PREFIX = "SideLantern-BG: ";

    /**
     * Pure JVM-testable coordinator enforcing idempotent start/stop gating for
     * {@link StreamKeepAliveService}.
     */
    public static final class Coordinator {
        private boolean active = false;

        /**
         * Returns {@code true} when {@link Game#onPause()} should pre-arm the foreground service
         * while the activity is still visible (satisfying Android 12+ FGS start restrictions).
         */
        public boolean shouldArmOnPause(StreamBackgroundStateMachine.State state,
                                        boolean isFinishing,
                                        boolean isChangingConfigurations,
                                        boolean isInPictureInPicture) {
            return state == StreamBackgroundStateMachine.State.ACTIVE
                    && !isFinishing
                    && !isChangingConfigurations
                    && !isInPictureInPicture;
        }

        /**
         * Returns {@code true} when the state machine action entering background requires the
         * keepalive foreground service to be running.
         */
        public boolean shouldStartForBackgroundAction(StreamBackgroundStateMachine.Action action) {
            return action == StreamBackgroundStateMachine.Action.ENTER_BACKGROUND_GRACE;
        }

        /**
         * Marks the service start as requested. Returns {@code true} only on transition from
         * inactive to active so repeated start calls are idempotent.
         */
        public synchronized boolean requestStart() {
            if (active) {
                return false;
            }
            active = true;
            return true;
        }

        /**
         * Resets active state when {@code startForegroundService()} fails (for example due to
         * {@code ForegroundServiceStartNotAllowedException}) so graceful fallback can proceed.
         */
        public synchronized void onStartFailed() {
            active = false;
        }

        /**
         * Marks the service stop as requested. Returns {@code true} only on transition from
         * active to inactive so repeated stop calls are idempotent.
         */
        public synchronized boolean requestStop() {
            if (!active) {
                return false;
            }
            active = false;
            return true;
        }

        public synchronized boolean isActive() {
            return active;
        }
    }

    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final Runnable hardTimeoutRunnable = this::onHardTimeout;

    private boolean foregroundStarted = false;
    private WifiManager.WifiLock wifiLock;

    /**
     * Starts the bounded keepalive foreground service. Callers on API 31+ must invoke this
     * while the activity is still visible/foreground-eligible and catch {@link RuntimeException}
     * (including {@code ForegroundServiceStartNotAllowedException}) to fall back gracefully.
     */
    public static void start(Context context) {
        Intent intent = new Intent(context, StreamKeepAliveService.class);
        intent.setAction(ACTION_START);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            context.startForegroundService(intent);
        } else {
            context.startService(intent);
        }
    }

    /**
     * Stops the keepalive foreground service if running.
     */
    public static void stop(Context context) {
        Intent intent = new Intent(context, StreamKeepAliveService.class);
        context.stopService(intent);
    }

    @Override
    public void onCreate() {
        super.onCreate();
        // Promote to foreground immediately in onCreate() so a rapid Home -> return cycle that
        // calls stopService() before onStartCommand() runs still satisfies the FGS contract.
        ensureForeground();
        scheduleHardTimeout();
        acquireWifiLock();
        LimeLog.info(LOG_PREFIX + "StreamKeepAliveService created (hard timeout " + HARD_TIMEOUT_MS + " ms)");
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent != null ? intent.getAction() : ACTION_START;
        if (ACTION_STOP.equals(action)) {
            LimeLog.info(LOG_PREFIX + "StreamKeepAliveService received ACTION_STOP");
            stopSelfCleanly();
            return START_NOT_STICKY;
        }

        if (!ensureForeground()) {
            stopSelfCleanly();
            return START_NOT_STICKY;
        }
        scheduleHardTimeout();
        acquireWifiLock();
        return START_NOT_STICKY;
    }

    @Override
    public void onTaskRemoved(Intent rootIntent) {
        LimeLog.info(LOG_PREFIX + "StreamKeepAliveService task removed; stopping");
        stopSelfCleanly();
        super.onTaskRemoved(rootIntent);
    }

    @Override
    public void onDestroy() {
        cancelHardTimeout();
        releaseWifiLock();
        stopForegroundCompat();
        LimeLog.info(LOG_PREFIX + "StreamKeepAliveService destroyed");
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    private void onHardTimeout() {
        LimeLog.info(LOG_PREFIX + "StreamKeepAliveService hard timeout reached (" + HARD_TIMEOUT_MS + " ms); self-stopping");
        stopSelfCleanly();
    }

    private void scheduleHardTimeout() {
        mainHandler.removeCallbacks(hardTimeoutRunnable);
        mainHandler.postDelayed(hardTimeoutRunnable, HARD_TIMEOUT_MS);
    }

    private void cancelHardTimeout() {
        mainHandler.removeCallbacks(hardTimeoutRunnable);
    }

    private void stopSelfCleanly() {
        cancelHardTimeout();
        releaseWifiLock();
        stopForegroundCompat();
        stopSelf();
    }

    private boolean ensureForeground() {
        if (foregroundStarted) {
            return true;
        }
        try {
            ensureNotificationChannel();
            Notification notification = buildNotification();
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                startForeground(
                        NOTIFICATION_ID,
                        notification,
                        ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
            } else {
                startForeground(NOTIFICATION_ID, notification);
            }
            foregroundStarted = true;
            return true;
        } catch (RuntimeException e) {
            LimeLog.warning(LOG_PREFIX + "StreamKeepAliveService startForeground failed: " + e.getMessage());
            return false;
        }
    }

    private void stopForegroundCompat() {
        if (!foregroundStarted) {
            return;
        }
        foregroundStarted = false;
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
                stopForeground(STOP_FOREGROUND_REMOVE);
            } else {
                stopForegroundLegacy();
            }
        } catch (RuntimeException e) {
            LimeLog.warning(LOG_PREFIX + "StreamKeepAliveService stopForeground failed: " + e.getMessage());
        }
    }

    @SuppressWarnings("deprecation")
    private void stopForegroundLegacy() {
        stopForeground(true);
    }

    private void ensureNotificationChannel() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) {
            return;
        }
        NotificationManager nm = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
        if (nm == null) {
            return;
        }
        if (nm.getNotificationChannel(CHANNEL_ID) != null) {
            return;
        }
        NotificationChannel channel = new NotificationChannel(
                CHANNEL_ID,
                getString(R.string.sl_bg_keepalive_channel_name),
                NotificationManager.IMPORTANCE_LOW);
        channel.setDescription(getString(R.string.sl_bg_keepalive_channel_desc));
        channel.setSound(null, null);
        channel.enableVibration(false);
        channel.enableLights(false);
        channel.setShowBadge(false);
        nm.createNotificationChannel(channel);
    }

    private Notification buildNotification() {
        Intent returnIntent = new Intent(this, Game.class);
        returnIntent.setFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        int pendingFlags = PendingIntent.FLAG_UPDATE_CURRENT;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            pendingFlags |= PendingIntent.FLAG_IMMUTABLE;
        }
        PendingIntent contentIntent = PendingIntent.getActivity(this, 0, returnIntent, pendingFlags);

        String title = getString(R.string.sl_bg_keepalive_title);
        String text = getString(R.string.sl_bg_keepalive_text);

        Notification.Builder builder;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            builder = new Notification.Builder(this, CHANNEL_ID);
        } else {
            builder = createLegacyNotificationBuilder();
        }

        builder.setSmallIcon(R.drawable.ic_stat_sidelantern)
                .setContentTitle(title)
                .setContentText(text)
                .setContentIntent(contentIntent)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setCategory(Notification.CATEGORY_SERVICE)
                .setVisibility(Notification.VISIBILITY_PUBLIC);

        return builder.build();
    }

    @SuppressWarnings("deprecation")
    private Notification.Builder createLegacyNotificationBuilder() {
        return new Notification.Builder(this)
                .setPriority(Notification.PRIORITY_LOW)
                .setDefaults(0)
                .setSound(null)
                .setVibrate(null);
    }

    private void acquireWifiLock() {
        if (wifiLock != null && wifiLock.isHeld()) {
            return;
        }
        try {
            WifiManager wifiMgr = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            if (wifiMgr == null) {
                return;
            }
            if (wifiLock == null) {
                int mode = createWifiLockMode();
                wifiLock = wifiMgr.createWifiLock(mode, "SideLantern KeepAlive Lock");
                wifiLock.setReferenceCounted(false);
            }
            wifiLock.acquire();
        } catch (RuntimeException e) {
            // Some OEM ROMs throw SecurityException even with WAKE_LOCK declared.
            LimeLog.warning(LOG_PREFIX + "StreamKeepAliveService WifiLock acquire failed: " + e.getMessage());
            wifiLock = null;
        }
    }

    @SuppressWarnings("deprecation")
    private static int createWifiLockMode() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            return WifiManager.WIFI_MODE_FULL_LOW_LATENCY;
        }
        return WifiManager.WIFI_MODE_FULL_HIGH_PERF;
    }

    private void releaseWifiLock() {
        WifiManager.WifiLock lock = wifiLock;
        wifiLock = null;
        if (lock == null) {
            return;
        }
        try {
            if (lock.isHeld()) {
                lock.release();
            }
        } catch (RuntimeException e) {
            LimeLog.warning(LOG_PREFIX + "StreamKeepAliveService WifiLock release failed: " + e.getMessage());
        }
    }
}
