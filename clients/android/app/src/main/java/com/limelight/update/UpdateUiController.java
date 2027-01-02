package com.limelight.update;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import com.limelight.BuildConfig;
import com.limelight.Game;
import com.limelight.LimeLog;
import com.limelight.R;
import com.limelight.files.SideLanternFileProvider;
import com.limelight.ui.SideLanternTheme;
import com.limelight.ui.TvFocusHelper;
import com.limelight.utils.UiHelper;

import java.io.File;
import java.io.IOException;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Coordinates lifecycle-safe update checks, Android TV focus-friendly dialogs,
 * APK download progress/cancellation, unknown-app-sources permission guidance,
 * and FileProvider-backed installer launching.
 */
public final class UpdateUiController {
    private static final String LOG_PREFIX = "SideLantern-Update: ";
    private static final long AUTO_CHECK_RESUME_DELAY_MS = 1_500L;
    private static final AtomicBoolean startupCleanupDone = new AtomicBoolean(false);

    private final Activity activity;
    private final UpdateClient client;
    private final UpdateStore store;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());

    private static final class DownloadDialogViews {
        final AlertDialog dialog;
        final ProgressBar progressBar;
        final TextView statusText;

        DownloadDialogViews(AlertDialog dialog, ProgressBar progressBar, TextView statusText) {
            this.dialog = dialog;
            this.progressBar = progressBar;
            this.statusText = statusText;
        }
    }

    private Runnable pendingAutoCheck;
    private UpdateClient.CancellationHandle activeHandle;
    private AlertDialog activeDialog;
    private boolean checkingOrDownloading = false;
    private boolean activeCheckIsManual = false;
    private boolean activeOperationIsDownload = false;
    private boolean stoppedSinceLastStart = false;
    private File pendingInstallApk;

    public UpdateUiController(Activity activity) {
        this.activity = activity;
        this.client = new UpdateClient();
        this.store = new UpdateStore(activity);
    }

    /**
     * Pure JVM guard deciding whether returning from background ({@code onStop} -> {@code onStart})
     * should schedule a silent update check. Ensures dialog dismissals, active streams, in-flight
     * update work, pending installs, root/external builds, and unexpired 24-hour throttle windows
     * are all clean no-ops.
     */
    public static boolean shouldRunForegroundResumeCheck(
            boolean returnedFromStop,
            boolean streamingActive,
            boolean operationInFlight,
            boolean pendingInstall,
            boolean dialogShowing,
            boolean inPlaceInstallAllowed,
            long nowMs,
            long lastCheckedAtMs,
            long throttleMs) {
        if (!returnedFromStop
                || streamingActive
                || operationInFlight
                || pendingInstall
                || dialogShowing
                || !inPlaceInstallAllowed) {
            return false;
        }
        return UpdateStore.shouldRunAutoCheck(nowMs, lastCheckedAtMs, throttleMs);
    }

    /**
     * Schedules a silent cold-start check after the spec's 4-second delay (respecting the
     * 24-hour throttle, {@code ignoredVersion}, active streaming state, and debug/root guards).
     */
    public void scheduleAutoCheck() {
        runStartupCleanupOnce();
        scheduleDelayedAutoCheck(UpdateStore.AUTO_CHECK_DELAY_MS);
    }

    private void scheduleDelayedAutoCheck(long delayMs) {
        cancelAutoCheck();
        pendingAutoCheck = () -> {
            pendingAutoCheck = null;
            if (!canPresentUi() || Game.isStreamingActive()) {
                return;
            }
            if (checkingOrDownloading || pendingInstallApk != null || isDialogShowing()) {
                return;
            }
            if (!UpdateManifest.isInPlaceInstallAllowed(BuildConfig.ROOT_BUILD, BuildConfig.APPLICATION_ID)) {
                return;
            }
            if (!store.shouldRunAutoCheck(System.currentTimeMillis())) {
                return;
            }
            startCheck(false);
        };
        mainHandler.postDelayed(pendingAutoCheck, delayMs);
    }

    private boolean isDialogShowing() {
        return activeDialog != null && activeDialog.isShowing();
    }

    /**
     * Triggers a user-initiated check that bypasses both the 24-hour throttle and
     * {@code ignoredVersion}.
     */
    public void checkManually() {
        if (!canPresentUi()) {
            return;
        }
        cancelAutoCheck();
        if (checkingOrDownloading) {
            if (!activeOperationIsDownload && !activeCheckIsManual) {
                // Preempt an in-flight silent auto-check so manual result UI is shown.
                cancelActiveOperation();
            } else {
                return;
            }
        }
        startCheck(true);
    }

    /**
     * Schedules a throttled silent check when returning to the main device list after the
     * activity was stopped in the background (avoids firing on dialog dismiss).
     */
    public void onStart() {
        if (!stoppedSinceLastStart) {
            return;
        }
        stoppedSinceLastStart = false;
        boolean inPlaceAllowed = UpdateManifest.isInPlaceInstallAllowed(
                BuildConfig.ROOT_BUILD, BuildConfig.APPLICATION_ID);
        if (!shouldRunForegroundResumeCheck(
                true,
                Game.isStreamingActive(),
                checkingOrDownloading,
                pendingInstallApk != null,
                isDialogShowing(),
                inPlaceAllowed,
                System.currentTimeMillis(),
                store.getLastCheckedAt(),
                UpdateStore.AUTO_CHECK_THROTTLE_MS)) {
            return;
        }
        scheduleDelayedAutoCheck(AUTO_CHECK_RESUME_DELAY_MS);
    }

    /**
     * Resumes pending APK installation if the user just returned from system unknown-app-sources
     * settings and granted permission.
     */
    public void onResume() {
        if (pendingInstallApk != null && pendingInstallApk.isFile() && canRequestPackageInstalls()) {
            File apk = pendingInstallApk;
            pendingInstallApk = null;
            launchApkInstaller(apk);
        }
    }

    /**
     * Cancels any delayed auto-check runnable when the host activity pauses.
     */
    public void onPause() {
        cancelAutoCheck();
    }

    /**
     * Marks that the host activity actually moved to the background so the next {@link #onStart()}
     * can trigger a throttled silent update check.
     */
    public void onStop() {
        stoppedSinceLastStart = true;
        cancelAutoCheck();
    }

    /**
     * Cancels pending work and dismisses dialogs cleanly when the host activity is destroyed.
     */
    public void onDestroy() {
        cancelAutoCheck();
        cancelActiveOperation();
        dismissActiveDialog();
        pendingInstallApk = null;
    }

    private void runStartupCleanupOnce() {
        if (!startupCleanupDone.compareAndSet(false, true)) {
            return;
        }
        final File updatesDir = UpdateClient.getUpdatesDir(activity.getApplicationContext());
        Thread cleanupThread = new Thread(() -> {
            int pruned = UpdateClient.pruneUpdatesDir(
                    updatesDir,
                    UpdateClient.STALE_APK_MAX_AGE_MS,
                    System.currentTimeMillis(),
                    false);
            if (pruned > 0) {
                LimeLog.info(LOG_PREFIX + "Pruned " + pruned + " stale update file(s)");
            }
        }, "SideLanternUpdateCleanup");
        cleanupThread.setDaemon(true);
        cleanupThread.start();
    }

    private void startCheck(final boolean manualCheck) {
        if (checkingOrDownloading) {
            return;
        }
        checkingOrDownloading = true;
        activeCheckIsManual = manualCheck;
        activeOperationIsDownload = false;
        final UpdateClient.CancellationHandle handle = new UpdateClient.CancellationHandle();
        activeHandle = handle;

        if (manualCheck) {
            showCheckingDialog(handle);
        }

        Thread thread = new Thread(() -> {
            UpdateManifest manifest = null;
            IOException error = null;
            try {
                manifest = client.fetchManifest(handle);
            } catch (IOException e) {
                error = e;
            } catch (RuntimeException e) {
                error = new IOException(e.getMessage(), e);
            }
            final UpdateManifest resultManifest = manifest;
            final IOException resultError = error;
            mainHandler.post(() -> onCheckFinished(manualCheck, handle, resultManifest, resultError));
        }, "SideLanternUpdateCheck");
        thread.setDaemon(true);
        thread.start();
    }

    private void onCheckFinished(boolean manualCheck,
                                 UpdateClient.CancellationHandle handle,
                                 UpdateManifest manifest,
                                 IOException error) {
        if (activeHandle != handle) {
            return;
        }
        activeHandle = null;
        checkingOrDownloading = false;
        activeCheckIsManual = false;
        activeOperationIsDownload = false;
        if (manualCheck) {
            dismissActiveDialog();
        }
        if (handle.isCancelled() || !canPresentUi()) {
            return;
        }
        if (!manualCheck && Game.isStreamingActive()) {
            return;
        }

        store.setLastCheckedAt(System.currentTimeMillis());

        if (error != null || manifest == null) {
            LimeLog.warning(LOG_PREFIX + "Update check failed: " + (error != null ? error.getMessage() : "null manifest"));
            if (manualCheck) {
                showCheckErrorDialog();
            }
            return;
        }

        UpdateManifest.Decision decision = UpdateManifest.evaluateUpdate(
                manifest,
                BuildConfig.VERSION_CODE,
                BuildConfig.VERSION_NAME,
                Build.VERSION.SDK_INT,
                BuildConfig.ROOT_BUILD,
                BuildConfig.APPLICATION_ID,
                store.getIgnoredVersion(),
                manualCheck);

        switch (decision) {
            case UPDATE_AVAILABLE:
                if (store.getIgnoredVersion() != null
                        && !UpdateStore.isVersionIgnored(store.getIgnoredVersion(), manifest.version)) {
                    store.setIgnoredVersion(null);
                }
                showUpdateAvailableDialog(manifest);
                break;
            case EXTERNAL_ONLY_BUILD:
                if (manualCheck) {
                    showExternalOnlyDialog(manifest);
                }
                break;
            case UNSUPPORTED_MIN_SDK:
                if (manualCheck) {
                    showInfoDialog(
                            activity.getString(R.string.sl_update_incompatible_title),
                            activity.getString(R.string.sl_update_min_sdk_msg, manifest.version, manifest.minSdk));
                }
                break;
            case IGNORED_VERSION:
                break;
            case UP_TO_DATE:
            default:
                if (manualCheck) {
                    showInfoDialog(
                            activity.getString(R.string.sl_update_up_to_date_title),
                            activity.getString(R.string.sl_update_up_to_date_msg, BuildConfig.VERSION_NAME));
                }
                break;
        }
    }

    private void startDownload(final UpdateManifest manifest) {
        if (!canPresentUi() || checkingOrDownloading) {
            return;
        }
        checkingOrDownloading = true;
        activeCheckIsManual = false;
        activeOperationIsDownload = true;
        store.setIgnoredVersion(null);

        final UpdateClient.CancellationHandle handle = new UpdateClient.CancellationHandle();
        activeHandle = handle;
        final File updatesDir = UpdateClient.getUpdatesDir(activity.getApplicationContext());
        final DownloadDialogViews progressViews = showDownloadingDialog(manifest, handle);

        Thread thread = new Thread(() -> {
            File apkFile = null;
            IOException error = null;
            try {
                apkFile = client.downloadAndVerify(
                        manifest,
                        updatesDir,
                        (downloadedBytes, totalBytes) -> mainHandler.post(() -> {
                            if (progressViews != null && shouldDispatchDownloadProgress(
                                    activeHandle,
                                    handle,
                                    handle.isCancelled(),
                                    activeDialog,
                                    progressViews.dialog)) {
                                updateDownloadProgress(progressViews, downloadedBytes, totalBytes);
                            }
                        }),
                        handle);
            } catch (IOException e) {
                error = e;
            } catch (RuntimeException e) {
                error = new IOException(e.getMessage(), e);
            }
            if (error != null && !(error instanceof UpdateClient.CancelledException)) {
                UpdateClient.pruneUpdatesDir(updatesDir, UpdateClient.STALE_APK_MAX_AGE_MS, System.currentTimeMillis(), false);
            }
            final File resultApk = apkFile;
            final IOException resultError = error;
            mainHandler.post(() -> onDownloadFinished(manifest, handle, resultApk, resultError));
        }, "SideLanternUpdateDownload");
        thread.setDaemon(true);
        thread.start();
    }

    private void onDownloadFinished(UpdateManifest manifest,
                                    UpdateClient.CancellationHandle handle,
                                    File apkFile,
                                    IOException error) {
        if (activeHandle != handle) {
            return;
        }
        activeHandle = null;
        checkingOrDownloading = false;
        activeCheckIsManual = false;
        activeOperationIsDownload = false;
        dismissActiveDialog();

        if (handle.isCancelled() || error instanceof UpdateClient.CancelledException || !canPresentUi()) {
            return;
        }
        if (error != null || apkFile == null || !apkFile.isFile()) {
            int msgRes = R.string.sl_update_error_network;
            if (error instanceof UpdateClient.VerificationException) {
                UpdateClient.VerificationException ve = (UpdateClient.VerificationException) error;
                msgRes = ve.reason == UpdateClient.VerificationException.Reason.SIZE_MISMATCH
                        ? R.string.sl_update_error_size
                        : R.string.sl_update_error_verify;
            }
            LimeLog.warning(LOG_PREFIX + "Update download failed: " + (error != null ? error.getMessage() : "missing file"));
            showDownloadErrorDialog(manifest, msgRes);
            return;
        }

        proceedToInstall(manifest, apkFile);
    }

    private void proceedToInstall(UpdateManifest manifest, File apkFile) {
        if (!canPresentUi()) {
            return;
        }
        if (!canRequestPackageInstalls()) {
            pendingInstallApk = apkFile;
            showUnknownSourcesPermissionDialog(manifest, apkFile);
            return;
        }
        launchApkInstaller(apkFile);
    }

    private boolean canRequestPackageInstalls() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) {
            return true;
        }
        try {
            return activity.getPackageManager().canRequestPackageInstalls();
        } catch (RuntimeException e) {
            return false;
        }
    }

    private void showUnknownSourcesPermissionDialog(UpdateManifest manifest, File apkFile) {
        AlertDialog dialog = new AlertDialog.Builder(activity)
                .setTitle(R.string.sl_update_permission_title)
                .setMessage(activity.getString(R.string.sl_update_permission_msg, manifest.version))
                .setPositiveButton(R.string.sl_update_permission_open_settings, (d, w) -> {
                    Intent settingsIntent = new Intent(
                            Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                            Uri.parse("package:" + activity.getPackageName()));
                    try {
                        activity.startActivity(settingsIntent);
                    } catch (ActivityNotFoundException | SecurityException e) {
                        pendingInstallApk = null;
                        LimeLog.warning(LOG_PREFIX + "Unknown app sources settings unavailable: " + e.getMessage());
                        showFallbackDownloadDialog(
                                activity.getString(R.string.sl_update_permission_title),
                                activity.getString(
                                        R.string.sl_update_permission_unavailable,
                                        UpdateManifest.OFFICIAL_DOWNLOAD_PAGE_URL));
                    }
                })
                .setNeutralButton(R.string.sl_update_open_website, (d, w) -> {
                    pendingInstallApk = null;
                    openDownloadPage();
                })
                .setNegativeButton(R.string.sl_update_later, (d, w) -> pendingInstallApk = null)
                .setOnCancelListener(d -> pendingInstallApk = null)
                .create();
        presentDialog(dialog, AlertDialog.BUTTON_POSITIVE);
    }

    private void launchApkInstaller(File apkFile) {
        Uri uri = SideLanternFileProvider.getUriForFile(activity, apkFile);
        if (uri == null) {
            showFallbackDownloadDialog(
                    activity.getString(R.string.sl_update_error_title),
                    activity.getString(
                            R.string.sl_update_installer_unavailable,
                            UpdateManifest.OFFICIAL_DOWNLOAD_PAGE_URL));
            return;
        }

        Intent viewIntent = new Intent(Intent.ACTION_VIEW);
        viewIntent.setDataAndType(uri, SideLanternFileProvider.APK_MIME_TYPE);
        viewIntent.setClipData(ClipData.newRawUri(apkFile.getName(), uri));
        viewIntent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            activity.startActivity(viewIntent);
            return;
        } catch (ActivityNotFoundException | SecurityException e) {
            LimeLog.warning(LOG_PREFIX + "ACTION_VIEW installer unavailable, trying fallback: " + e.getMessage());
        }

        Intent installIntent = new Intent(Intent.ACTION_INSTALL_PACKAGE);
        installIntent.setData(uri);
        installIntent.setClipData(ClipData.newRawUri(apkFile.getName(), uri));
        installIntent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            activity.startActivity(installIntent);
        } catch (ActivityNotFoundException | SecurityException e) {
            LimeLog.warning(LOG_PREFIX + "No APK installer available: " + e.getMessage());
            showFallbackDownloadDialog(
                    activity.getString(R.string.sl_update_error_title),
                    activity.getString(
                            R.string.sl_update_installer_unavailable,
                            UpdateManifest.OFFICIAL_DOWNLOAD_PAGE_URL));
        }
    }

    private void showCheckingDialog(UpdateClient.CancellationHandle handle) {
        LinearLayout container = new LinearLayout(activity);
        container.setOrientation(LinearLayout.HORIZONTAL);
        container.setGravity(Gravity.CENTER_VERTICAL);
        int pad = dp(20);
        container.setPadding(pad, pad, pad, pad);

        ProgressBar spinner = new ProgressBar(activity);
        spinner.setIndeterminate(true);
        LinearLayout.LayoutParams spinLp = new LinearLayout.LayoutParams(dp(28), dp(28));
        spinLp.rightMargin = dp(16);
        container.addView(spinner, spinLp);

        TextView msg = new TextView(activity);
        msg.setText(R.string.sl_update_checking);
        msg.setTextSize(15);
        container.addView(msg, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        AlertDialog dialog = new AlertDialog.Builder(activity)
                .setView(container)
                .setCancelable(true)
                .setNegativeButton(R.string.sl_cancel, (d, w) -> handle.cancel())
                .setOnCancelListener(d -> handle.cancel())
                .create();
        presentDialog(dialog, AlertDialog.BUTTON_NEGATIVE);
    }

    private void showUpdateAvailableDialog(UpdateManifest manifest) {
        boolean preferChinese = isChineseLocale();
        String sizeText = formatBytesMb(manifest.sizeBytes);

        ScrollView scroll = new ScrollView(activity);
        LinearLayout content = new LinearLayout(activity);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(dp(22), dp(14), dp(22), dp(6));

        TextView header = new TextView(activity);
        header.setText(activity.getString(R.string.sl_update_available_header, manifest.version, sizeText));
        header.setTextSize(16);
        header.setTypeface(null, Typeface.BOLD);
        content.addView(header);

        TextView meta = new TextView(activity);
        meta.setText(activity.getString(R.string.sl_update_available_meta, BuildConfig.VERSION_NAME));
        meta.setTextSize(13);
        meta.setTextColor(SideLanternTheme.textSecondary(activity));
        LinearLayout.LayoutParams metaLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        metaLp.topMargin = dp(4);
        metaLp.bottomMargin = dp(12);
        content.addView(meta, metaLp);

        TextView notes = new TextView(activity);
        notes.setText(manifest.formatNotesText(preferChinese));
        notes.setTextSize(14);
        notes.setLineSpacing(dp(3), 1f);
        content.addView(notes);

        scroll.addView(content);

        AlertDialog dialog = new AlertDialog.Builder(activity)
                .setTitle(R.string.sl_update_available_title)
                .setView(scroll)
                .setPositiveButton(R.string.sl_update_now, (d, w) -> startDownload(manifest))
                .setNeutralButton(R.string.sl_update_ignore, (d, w) -> store.setIgnoredVersion(manifest.version))
                .setNegativeButton(R.string.sl_update_later, null)
                .create();
        presentDialog(dialog, AlertDialog.BUTTON_POSITIVE);
    }

    private void showExternalOnlyDialog(UpdateManifest manifest) {
        boolean preferChinese = isChineseLocale();
        String message = activity.getString(
                R.string.sl_update_external_msg,
                manifest.version,
                manifest.formatNotesText(preferChinese));
        AlertDialog dialog = new AlertDialog.Builder(activity)
                .setTitle(R.string.sl_update_external_title)
                .setMessage(message)
                .setPositiveButton(R.string.sl_update_open_website, (d, w) -> openDownloadPage())
                .setNegativeButton(R.string.sl_update_later, null)
                .create();
        presentDialog(dialog, AlertDialog.BUTTON_POSITIVE);
    }

    private DownloadDialogViews showDownloadingDialog(UpdateManifest manifest,
                                                      UpdateClient.CancellationHandle handle) {
        LinearLayout content = new LinearLayout(activity);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(dp(22), dp(14), dp(22), dp(8));

        TextView status = new TextView(activity);
        status.setText(R.string.sl_update_downloading_preparing);
        status.setTextSize(14);
        content.addView(status);

        ProgressBar progressBar = new ProgressBar(activity, null, android.R.attr.progressBarStyleHorizontal);
        progressBar.setIndeterminate(true);
        progressBar.setMax(100);
        progressBar.setProgress(0);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
            ColorStateList accent = ColorStateList.valueOf(SideLanternTheme.ACCENT_PINE_DARK);
            progressBar.setProgressTintList(accent);
            progressBar.setIndeterminateTintList(accent);
        }
        LinearLayout.LayoutParams pbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        pbLp.topMargin = dp(12);
        content.addView(progressBar, pbLp);

        AlertDialog dialog = new AlertDialog.Builder(activity)
                .setTitle(activity.getString(R.string.sl_update_downloading_title) + " · " + manifest.version)
                .setView(content)
                .setCancelable(false)
                .setNegativeButton(R.string.sl_cancel, (d, w) -> handle.cancel())
                .create();
        if (!presentDialog(dialog, AlertDialog.BUTTON_NEGATIVE)) {
            return null;
        }
        return new DownloadDialogViews(dialog, progressBar, status);
    }

    /**
     * Pure JVM guard ensuring a posted download progress callback only updates the dialog
     * created for the currently active, non-cancelled download operation.
     */
    static boolean shouldDispatchDownloadProgress(Object currentActiveHandle,
                                                  Object callbackHandle,
                                                  boolean cancelled,
                                                  Object currentActiveDialog,
                                                  Object progressDialog) {
        return callbackHandle != null
                && currentActiveHandle == callbackHandle
                && !cancelled
                && progressDialog != null
                && currentActiveDialog == progressDialog;
    }

    /**
     * Computes a clamped {@code 0..100} integer percentage from byte counts without overflow.
     */
    static int computeProgressPercent(long downloadedBytes, long totalBytes) {
        if (totalBytes <= 0L || downloadedBytes <= 0L) {
            return 0;
        }
        if (downloadedBytes >= totalBytes) {
            return 100;
        }
        return (int) Math.min(100L, Math.max(0L, (downloadedBytes * 100L) / totalBytes));
    }

    private void updateDownloadProgress(DownloadDialogViews views, long downloadedBytes, long totalBytes) {
        if (views == null || totalBytes <= 0L) {
            return;
        }
        int percent = computeProgressPercent(downloadedBytes, totalBytes);
        if (views.progressBar.isIndeterminate()) {
            views.progressBar.setIndeterminate(false);
        }
        views.progressBar.setProgress(percent);
        views.statusText.setText(activity.getString(
                R.string.sl_update_downloading_progress,
                percent,
                formatBytesMb(downloadedBytes),
                formatBytesMb(totalBytes)));
    }

    private void showCheckErrorDialog() {
        AlertDialog dialog = new AlertDialog.Builder(activity)
                .setTitle(R.string.sl_update_error_title)
                .setMessage(R.string.sl_update_error_network)
                .setPositiveButton(R.string.sl_update_retry, (d, w) -> checkManually())
                .setNeutralButton(R.string.sl_update_open_website, (d, w) -> openDownloadPage())
                .setNegativeButton(R.string.sl_cancel, null)
                .create();
        presentDialog(dialog, AlertDialog.BUTTON_POSITIVE);
    }

    private void showDownloadErrorDialog(UpdateManifest manifest, int messageRes) {
        AlertDialog dialog = new AlertDialog.Builder(activity)
                .setTitle(R.string.sl_update_error_title)
                .setMessage(messageRes)
                .setPositiveButton(R.string.sl_update_retry, (d, w) -> startDownload(manifest))
                .setNeutralButton(R.string.sl_update_open_website, (d, w) -> openDownloadPage())
                .setNegativeButton(R.string.sl_cancel, null)
                .create();
        presentDialog(dialog, AlertDialog.BUTTON_POSITIVE);
    }

    private void showFallbackDownloadDialog(String title, String message) {
        AlertDialog dialog = new AlertDialog.Builder(activity)
                .setTitle(title)
                .setMessage(message)
                .setPositiveButton(R.string.sl_update_open_website, (d, w) -> openDownloadPage())
                .setNegativeButton(R.string.sl_update_later, null)
                .create();
        presentDialog(dialog, AlertDialog.BUTTON_POSITIVE);
    }

    private void showInfoDialog(String title, String message) {
        AlertDialog dialog = new AlertDialog.Builder(activity)
                .setTitle(title)
                .setMessage(message)
                .setPositiveButton(android.R.string.ok, null)
                .create();
        presentDialog(dialog, AlertDialog.BUTTON_POSITIVE);
    }

    private boolean presentDialog(AlertDialog dialog, int preferredButtonId) {
        if (!canPresentUi()) {
            return false;
        }
        dismissActiveDialog();
        activeDialog = dialog;
        dialog.setOnShowListener(d -> {
            int[] buttonIds = new int[]{
                    AlertDialog.BUTTON_POSITIVE,
                    AlertDialog.BUTTON_NEUTRAL,
                    AlertDialog.BUTTON_NEGATIVE
            };
            for (int id : buttonIds) {
                Button btn = dialog.getButton(id);
                if (btn != null) {
                    TvFocusHelper.applyFocusRing(btn, 8f);
                }
            }
            if (UiHelper.isTelevision(activity)) {
                Button preferred = dialog.getButton(preferredButtonId);
                if (preferred != null) {
                    preferred.requestFocus();
                }
            }
        });
        dialog.setOnDismissListener(d -> {
            if (activeDialog == dialog) {
                activeDialog = null;
            }
        });
        dialog.show();
        return true;
    }

    private void openDownloadPage() {
        Intent intent = new Intent(Intent.ACTION_VIEW, Uri.parse(UpdateManifest.OFFICIAL_DOWNLOAD_PAGE_URL));
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            activity.startActivity(intent);
        } catch (ActivityNotFoundException | SecurityException e) {
            Toast.makeText(
                    activity,
                    activity.getString(R.string.sl_update_browser_unavailable, UpdateManifest.OFFICIAL_DOWNLOAD_PAGE_URL),
                    Toast.LENGTH_LONG).show();
        }
    }

    private void cancelAutoCheck() {
        if (pendingAutoCheck != null) {
            mainHandler.removeCallbacks(pendingAutoCheck);
            pendingAutoCheck = null;
        }
    }

    private void cancelActiveOperation() {
        if (activeHandle != null) {
            activeHandle.cancel();
            activeHandle = null;
        }
        checkingOrDownloading = false;
        activeCheckIsManual = false;
        activeOperationIsDownload = false;
    }

    private void dismissActiveDialog() {
        if (activeDialog != null) {
            try {
                if (activeDialog.isShowing()) {
                    activeDialog.dismiss();
                }
            } catch (IllegalArgumentException ignored) {
                // Window already detached
            }
            activeDialog = null;
        }
    }

    private boolean canPresentUi() {
        return activity != null && !activity.isFinishing() && !activity.isDestroyed();
    }

    private boolean isChineseLocale() {
        Configuration config = activity.getResources().getConfiguration();
        Locale locale = Build.VERSION.SDK_INT >= Build.VERSION_CODES.N && !config.getLocales().isEmpty()
                ? config.getLocales().get(0)
                : config.locale;
        return locale != null && "zh".equalsIgnoreCase(locale.getLanguage());
    }

    static String formatBytesMb(long bytes) {
        double mb = Math.max(0L, bytes) / (1024.0 * 1024.0);
        return String.format(Locale.US, "%.1f MB", mb);
    }

    private int dp(float v) {
        return SideLanternTheme.dp(activity, v);
    }
}
