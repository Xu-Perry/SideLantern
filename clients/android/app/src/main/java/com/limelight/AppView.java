package com.limelight;

import java.io.File;
import java.io.IOException;
import java.io.StringReader;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

import com.limelight.binding.PlatformBinding;
import com.limelight.computers.ComputerManagerListener;
import com.limelight.computers.ComputerManagerService;
import com.limelight.files.FileTransferActivity;
import com.limelight.files.FileTransferClient;
import com.limelight.files.FileTransferManager;
import com.limelight.grid.assets.CachedAppAssetLoader;
import com.limelight.grid.assets.DiskAssetLoader;
import com.limelight.grid.assets.MemoryAssetLoader;
import com.limelight.grid.assets.NetworkAssetLoader;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.NvApp;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.nvstream.http.PairingManager;
import com.limelight.nvstream.http.StreamModesResponse;
import com.limelight.nvstream.wol.WakeOnLanSender;
import com.limelight.preferences.AppLanguageManager;
import com.limelight.preferences.StreamSettings;
import com.limelight.easytier.EasyTierManager;
import com.limelight.easytier.EasyTierProvider;
import com.limelight.easytier.EasyTierState;
import com.limelight.network.MeshRoute;
import com.limelight.network.NetworkRouter;
import com.limelight.tailscale.TailscaleManager;
import com.limelight.tailscale.TailscaleState;
import com.limelight.ui.DeviceBrowserPrefs;
import com.limelight.ui.SideLanternTheme;
import com.limelight.ui.TvFocusHelper;
import com.limelight.utils.CacheHelper;
import com.limelight.utils.Dialog;
import com.limelight.utils.HelpLauncher;
import com.limelight.utils.ServerHelper;
import com.limelight.utils.ShortcutHelper;
import com.limelight.utils.SpinnerDialog;
import com.limelight.utils.StreamOrientationHelper;
import com.limelight.utils.UiHelper;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.AlertDialog;
import android.app.Service;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.IBinder;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.xmlpull.v1.XmlPullParserException;

/**
 * SideLantern device detail screen (Unified 3-Mode Entry):
 * Slim top bar (back, status dot, host name, more),
 * pine-green hero card titled Enter Desktop with top-right 3-mode selector pill
 * (Wireless Display / Secondary Only / Primary) and 2-column File Transfer / Settings strip,
 * and Quick Launch application grid following the same selected display mode.
 */
public class AppView extends Activity implements FileTransferManager.Listener {
    private String uuidString;
    private ShortcutHelper shortcutHelper;

    private ComputerDetails computer;
    private ComputerManagerService.ApplistPoller poller;
    private SpinnerDialog blockingLoadSpinner;
    private String lastRawApplist;
    private int lastRunningAppId;
    private boolean suspendGridUpdates;
    private boolean inForeground;
    private boolean showAllApps;
    private final Set<Integer> hiddenAppIds = new HashSet<>();
    private final List<NvApp> allApps = new ArrayList<>();
    private final Map<Integer, Bitmap> artCache = new HashMap<>();
    private CachedAppAssetLoader assetLoader;
    private FileTransferManager fileTransferManager;
    private AlertDialog activeAppMenu;
    private StreamModesResponse streamModes;
    private boolean streamModesProbeInFlight;
    private long lastStreamModesProbeMs;
    private ComputerDetails.State lastObservedState = ComputerDetails.State.UNKNOWN;
    private PairingManager.PairState lastObservedPairState = PairingManager.PairState.NOT_PAIRED;
    private SpinnerDialog streamModesProbeSpinner;
    private final List<StreamModesCallback> streamModesWaiters = new ArrayList<>();
    private static final long STREAM_MODES_PROBE_INTERVAL_MS = 2000L;

    private interface StreamModesCallback {
        void onComplete(StreamModesResponse probed);
    }

    /**
     * Pure policy helper deciding whether {@code notifyComputerUpdated} should trigger a
     * {@code /sidelantern/v1/stream-modes} refresh and whether it should bypass throttling.
     */
    public static boolean shouldForceStreamModesRefresh(boolean onlinePaired,
                                                        boolean wasOnlinePaired,
                                                        int runningGameId,
                                                        int previousRunningGameId) {
        if (!onlinePaired) {
            return false;
        }
        return !wasOnlinePaired || runningGameId != previousRunningGameId;
    }

    public static boolean shouldRefreshStreamModes(boolean onlinePaired,
                                                   boolean wasOnlinePaired,
                                                   boolean hasStreamModes,
                                                   int runningGameId,
                                                   int previousRunningGameId) {
        if (!onlinePaired) {
            return false;
        }
        return !wasOnlinePaired || !hasStreamModes || runningGameId != previousRunningGameId;
    }

    private ScrollView scrollView;
    private LinearLayout contentStack;
    private String lastRenderSignature;
    private int lastRenderedOrientation = Configuration.ORIENTATION_UNDEFINED;
    private boolean hasCompletedInitialHeroPromotion = false;
    private boolean userMovedFocus = false;
    private TailscaleState tailscaleState = TailscaleState.stopped();
    private final TailscaleManager.Listener tailscaleListener = state -> {
        TailscaleState previous = tailscaleState;
        tailscaleState = state != null ? state : TailscaleState.stopped();
        if (tailscaleState.isRunning() && (previous == null || !previous.isRunning())) {
            warmupCurrentHostIfTailscale();
        }
    };

    public final static String HIDDEN_APPS_PREF_FILENAME = "HiddenApps";
    public final static String NAME_EXTRA = "Name";
    public final static String UUID_EXTRA = "UUID";
    public final static String NEW_PAIR_EXTRA = "NewPair";
    public final static String SHOW_HIDDEN_APPS_EXTRA = "ShowHiddenApps";

    private ComputerManagerService.ComputerManagerBinder managerBinder;
    private final ServiceConnection serviceConnection = new ServiceConnection() {
        public void onServiceConnected(ComponentName className, IBinder binder) {
            final ComputerManagerService.ComputerManagerBinder localBinder =
                    ((ComputerManagerService.ComputerManagerBinder) binder);

            new Thread() {
                @Override
                public void run() {
                    localBinder.waitForReady();
                    computer = localBinder.getComputer(uuidString);
                    if (computer == null) {
                        finish();
                        return;
                    }

                    shortcutHelper.createAppViewShortcut(computer, true, getIntent().getBooleanExtra(NEW_PAIR_EXTRA, false));
                    shortcutHelper.reportComputerShortcutUsed(computer);

                    assetLoader = new CachedAppAssetLoader(computer, 1.0,
                            new NetworkAssetLoader(AppView.this, localBinder.getUniqueId()),
                            new MemoryAssetLoader(),
                            new DiskAssetLoader(AppView.this),
                            android.graphics.BitmapFactory.decodeResource(getResources(), R.drawable.no_app_image));

                    fileTransferManager = FileTransferClient.managerForHost(AppView.this, computer);
                    if (fileTransferManager != null) {
                        fileTransferManager.addListener(AppView.this);
                        if (computer.state == ComputerDetails.State.ONLINE
                                && computer.pairState == PairingManager.PairState.PAIRED
                                && !fileTransferManager.isCapabilitiesProbed()) {
                            fileTransferManager.refreshCapabilities(null);
                        }
                    }

                    managerBinder = localBinder;
                    warmupCurrentHostIfTailscale();
                    populateAppListWithCache();
                    probeStreamModesAsync(true);
                    startComputerUpdates();

                    runOnUiThread(() -> {
                        if (!isFinishing()) {
                            lastRenderSignature = null;
                            renderDetail();
                        }
                    });
                }
            }.start();
        }

        public void onServiceDisconnected(ComponentName className) {
            managerBinder = null;
        }
    };

    @Override
    protected void attachBaseContext(Context newBase) {
        super.attachBaseContext(AppLanguageManager.wrapContext(newBase));
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        inForeground = true;
        shortcutHelper = new ShortcutHelper(this);
        UiHelper.setLocale(this);

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            setShouldDockBigOverlays(false);
        }

        showAllApps = getIntent().getBooleanExtra(SHOW_HIDDEN_APPS_EXTRA, false);
        uuidString = getIntent().getStringExtra(UUID_EXTRA);

        SharedPreferences hiddenAppsPrefs = getSharedPreferences(HIDDEN_APPS_PREF_FILENAME, MODE_PRIVATE);
        for (String hiddenAppIdStr : hiddenAppsPrefs.getStringSet(uuidString, new HashSet<>())) {
            try {
                hiddenAppIds.add(Integer.parseInt(hiddenAppIdStr));
            } catch (NumberFormatException ignored) {
            }
        }

        buildShellView();
        bindService(new Intent(this, ComputerManagerService.class), serviceConnection, Service.BIND_AUTO_CREATE);
    }

    private void buildShellView() {
        int bg = SideLanternTheme.background(this);
        scrollView = new ScrollView(this);
        scrollView.setFillViewport(true);
        scrollView.setBackgroundColor(bg);
        TvFocusHelper.allowChildFocusOverflow(scrollView);

        contentStack = new LinearLayout(this);
        contentStack.setOrientation(LinearLayout.VERTICAL);
        contentStack.setPadding(dp(18), dp(12), dp(18), dp(32));
        TvFocusHelper.allowChildFocusOverflow(contentStack);
        scrollView.addView(contentStack, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        setContentView(scrollView);
        UiHelper.notifyNewRootView(this);
        SideLanternTheme.applySystemBarAppearance(this);
        lastRenderedOrientation = getResources().getConfiguration().orientation;
        lastRenderSignature = null;
        renderDetail();
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        lastRenderSignature = null;
        buildShellView();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (event != null && event.getAction() == KeyEvent.ACTION_DOWN) {
            int code = event.getKeyCode();
            if (code == KeyEvent.KEYCODE_DPAD_UP
                    || code == KeyEvent.KEYCODE_DPAD_DOWN
                    || code == KeyEvent.KEYCODE_DPAD_LEFT
                    || code == KeyEvent.KEYCODE_DPAD_RIGHT
                    || code == KeyEvent.KEYCODE_TAB) {
                userMovedFocus = true;
            }
        }
        return super.dispatchKeyEvent(event);
    }

    private void startComputerUpdates() {
        if (managerBinder == null || !inForeground || computer == null) {
            return;
        }
        managerBinder.startPolling(new ComputerManagerListener() {
            @Override
            public void notifyComputerUpdated(final ComputerDetails details) {
                if (suspendGridUpdates || details == null || !details.uuid.equalsIgnoreCase(uuidString)) {
                    return;
                }
                computer = details;

                if (details.state == ComputerDetails.State.ONLINE && details.pairState != PairingManager.PairState.PAIRED) {
                    runOnUiThread(() -> {
                        shortcutHelper.disableComputerShortcut(details, getString(R.string.scut_not_paired));
                        Toast.makeText(AppView.this, getText(R.string.scut_not_paired), Toast.LENGTH_SHORT).show();
                        finish();
                    });
                    return;
                }

                boolean onlinePaired = details.state == ComputerDetails.State.ONLINE
                        && details.pairState == PairingManager.PairState.PAIRED;
                boolean wasOnlinePaired = lastObservedState == ComputerDetails.State.ONLINE
                        && lastObservedPairState == PairingManager.PairState.PAIRED;
                boolean forceModesRefresh = shouldForceStreamModesRefresh(
                        onlinePaired, wasOnlinePaired, details.runningGameId, lastRunningAppId);
                boolean needsModesRefresh = shouldRefreshStreamModes(
                        onlinePaired, wasOnlinePaired, streamModes != null, details.runningGameId, lastRunningAppId);
                lastObservedState = details.state;
                lastObservedPairState = details.pairState;

                if (onlinePaired
                        && fileTransferManager != null
                        && !fileTransferManager.isCapabilitiesProbed()) {
                    fileTransferManager.refreshCapabilities(null);
                }

                if (onlinePaired) {
                    // Always force refresh on state/runningGameId transitions; otherwise throttle periodic refreshes
                    // so primaryActive / primaryViewers / activeSessions remain fresh while AppView stays open.
                    probeStreamModesAsync(forceModesRefresh || needsModesRefresh && streamModes == null, null);
                } else {
                    streamModes = null;
                }

                if (details.rawAppList != null && !details.rawAppList.equals(lastRawApplist)) {
                    lastRawApplist = details.rawAppList;
                    lastRunningAppId = details.runningGameId;
                    try {
                        List<NvApp> parsed = NvHTTP.getAppListByReader(new StringReader(details.rawAppList));
                        runOnUiThread(() -> {
                            updateAppList(parsed);
                            if (blockingLoadSpinner != null) {
                                blockingLoadSpinner.dismiss();
                                blockingLoadSpinner = null;
                            }
                        });
                    } catch (XmlPullParserException | IOException e) {
                        e.printStackTrace();
                    }
                } else {
                    lastRunningAppId = details.runningGameId;
                    runOnUiThread(() -> renderDetail());
                }
            }
        });

        if (poller == null) {
            poller = managerBinder.createAppListPoller(computer);
        }
        poller.start();
    }

    private void stopComputerUpdates() {
        if (poller != null) poller.stop();
        if (managerBinder != null) managerBinder.stopPolling();
        if (assetLoader != null) assetLoader.cancelForegroundLoads();
    }

    private void populateAppListWithCache() {
        try {
            lastRawApplist = CacheHelper.readInputStreamToString(
                    CacheHelper.openCacheFileForInput(getCacheDir(), "applist", uuidString));
            final List<NvApp> applist = NvHTTP.getAppListByReader(new StringReader(lastRawApplist));
            runOnUiThread(() -> updateAppList(applist));
        } catch (IOException | XmlPullParserException e) {
            if (computer != null && computer.state == ComputerDetails.State.ONLINE) {
                runOnUiThread(() -> {
                    blockingLoadSpinner = SpinnerDialog.displayDialog(
                            this,
                            getString(R.string.applist_refresh_title),
                            getString(R.string.applist_refresh_msg),
                            true);
                });
            }
        }
    }

    private void updateAppList(List<NvApp> apps) {
        allApps.clear();
        if (apps != null) {
            allApps.addAll(apps);
            Collections.sort(allApps, (a, b) -> {
                String na = a.getAppName() != null ? a.getAppName() : "";
                String nb = b.getAppName() != null ? b.getAppName() : "";
                return na.compareToIgnoreCase(nb);
            });
            for (NvApp app : allApps) {
                shortcutHelper.enableAppShortcut(computer, app);
                loadBoxArtAsync(app);
            }
        }
        lastRenderSignature = null;
        renderDetail();
    }

    private void loadBoxArtAsync(final NvApp app) {
        if (app == null || artCache.containsKey(app.getAppId()) || computer == null) return;
        new Thread(() -> {
            Bitmap bmp = null;
            try {
                File art = CacheHelper.openPath(false, getCacheDir(), "boxart", computer.uuid, app.getAppId() + ".png");
                if (art != null && art.isFile()) {
                    bmp = BitmapFactory.decodeFile(art.getAbsolutePath());
                } else if (computer.state == ComputerDetails.State.ONLINE && managerBinder != null && computer.activeAddress != null) {
                    NvHTTP http = new NvHTTP(AppView.this, computer.activeAddress, computer.httpsPort, managerBinder.getUniqueId(),
                            computer.serverCert, com.limelight.binding.PlatformBinding.getCryptoProvider(AppView.this));
                    try (java.io.InputStream in = http.getBoxArt(app)) {
                        bmp = BitmapFactory.decodeStream(in);
                        if (bmp != null && art != null) {
                            File parent = art.getParentFile();
                            if (parent != null && !parent.exists()) parent.mkdirs();
                            try (java.io.FileOutputStream out = new java.io.FileOutputStream(art)) {
                                bmp.compress(Bitmap.CompressFormat.PNG, 90, out);
                            }
                        }
                    }
                }
            } catch (Exception ignored) {
            }
            if (bmp != null) {
                if ((bmp.getWidth() == 130 && bmp.getHeight() == 180)
                        || (bmp.getWidth() == 628 && bmp.getHeight() == 888)) {
                    return;
                }
                final Bitmap loaded = bmp;
                runOnUiThread(() -> {
                    artCache.put(app.getAppId(), loaded);
                    lastRenderSignature = null;
                    renderDetail();
                });
            }
        }).start();
    }

    private void renderDetail() {
        if (contentStack == null || isFinishing()) return;
        String name = computer != null ? computer.name : getIntent().getStringExtra(NAME_EXTRA);
        ComputerDetails.State state = computer != null ? computer.state : ComputerDetails.State.UNKNOWN;
        PairingManager.PairState pairState = computer != null ? computer.pairState : PairingManager.PairState.NOT_PAIRED;
        boolean onlinePaired = state == ComputerDetails.State.ONLINE && pairState == PairingManager.PairState.PAIRED;
        boolean filesSupported = onlinePaired && fileTransferManager != null && fileTransferManager.getCapabilities() != null;
        boolean displayModesConfirmed = streamModes != null && streamModes.supportsDisplayModes();
        boolean showModeSelector = DeviceBrowserPrefs.shouldShowVirtualDisplayHero(
                computer != null && computer.nvidiaServer, streamModes);
        boolean extendAvailable = displayModesConfirmed
                ? streamModes.isModeAvailable(StreamModesResponse.MODE_EXTEND)
                : showModeSelector;
        boolean secondaryAvailable = displayModesConfirmed
                ? streamModes.isModeAvailable(StreamModesResponse.MODE_SECONDARY)
                : showModeSelector;
        String preferredMode = DeviceBrowserPrefs.getSelectedDisplayMode(this, uuidString);
        String effectiveDisplayMode = DeviceBrowserPrefs.resolveEffectiveDisplayMode(
                preferredMode, extendAvailable, secondaryAvailable);
        boolean primaryActive = displayModesConfirmed && streamModes.isPrimaryActive();
        String primaryViewers = displayModesConfirmed
                ? DeviceBrowserPrefs.formatViewerSummary(streamModes.getPrimaryViewers())
                : "";
        boolean secondaryActive = displayModesConfirmed && streamModes.isSecondaryActive();
        String secondaryViewers = displayModesConfirmed
                ? DeviceBrowserPrefs.formatViewerSummary(streamModes.getSecondaryViewers())
                : "";
        int primaryW = displayModesConfirmed ? streamModes.getModeWidth(StreamModesResponse.MODE_PRIMARY) : 0;
        int primaryH = displayModesConfirmed ? streamModes.getModeHeight(StreamModesResponse.MODE_PRIMARY) : 0;

        NvApp desktopApp = DeviceBrowserPrefs.findDesktopApp(this, uuidString, allApps);
        Set<String> quickIds = DeviceBrowserPrefs.getQuickLaunchAppIds(this, uuidString, allApps, hiddenAppIds);

        List<NvApp> displayedApps = new ArrayList<>();
        for (NvApp app : allApps) {
            boolean isHidden = hiddenAppIds.contains(app.getAppId());
            if (showAllApps || (!isHidden && quickIds.contains(Integer.toString(app.getAppId())))) {
                displayedApps.add(app);
            }
        }

        int widthDp = getResources().getConfiguration().screenWidthDp;
        StringBuilder sig = new StringBuilder();
        sig.append(name).append('|').append(state).append('|').append(pairState)
                .append('|').append(filesSupported).append('|').append(showAllApps)
                .append('|').append(lastRunningAppId).append('|').append(widthDp)
                .append('|').append(desktopApp != null ? desktopApp.getAppId() : -1)
                .append('|').append(artCache.size())
                .append('|').append(displayModesConfirmed)
                .append('|').append(showModeSelector)
                .append('|').append(extendAvailable)
                .append('|').append(secondaryAvailable)
                .append('|').append(effectiveDisplayMode)
                .append('|').append(primaryActive)
                .append('|').append(primaryViewers)
                .append('|').append(secondaryActive)
                .append('|').append(secondaryViewers)
                .append('|').append(primaryW).append('x').append(primaryH);
        for (NvApp app : displayedApps) {
            sig.append(',').append(app.getAppId()).append(':').append(hiddenAppIds.contains(app.getAppId()));
        }
        String nextSig = sig.toString();
        if (nextSig.equals(lastRenderSignature)) return;
        lastRenderSignature = nextSig;

        final int scrollY = scrollView != null ? scrollView.getScrollY() : 0;
        final String previousFocusKey = TvFocusHelper.captureFocusKey(contentStack);
        final boolean manageFocus = !contentStack.isInTouchMode() || UiHelper.isTelevision(this);
        final List<String> availableFocusKeys = new ArrayList<>();
        final List<String> fallbackFocusKeys = new ArrayList<>();

        contentStack.removeAllViews();

        int surface = SideLanternTheme.surface(this);
        int primary = SideLanternTheme.textPrimary(this);
        int secondary = SideLanternTheme.textSecondary(this);
        int divider = SideLanternTheme.divider(this);
        int blue = SideLanternTheme.accentBlue(this);

        // Slim Top Bar: Back, Compact Status Dot, Host Name, More (···)
        LinearLayout topBar = new LinearLayout(this);
        topBar.setOrientation(LinearLayout.HORIZONTAL);
        topBar.setGravity(Gravity.CENTER_VERTICAL);
        TvFocusHelper.allowChildFocusOverflow(topBar);
        LinearLayout.LayoutParams topLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        topLp.bottomMargin = dp(16);

        TextView backBtn = new TextView(this);
        backBtn.setId(R.id.sl_appview_back_btn);
        backBtn.setText("‹");
        backBtn.setTextColor(primary);
        backBtn.setTextSize(30);
        backBtn.setGravity(Gravity.CENTER);
        backBtn.setOnClickListener(v -> finish());
        TvFocusHelper.applyFocusRing(backBtn, 10f);
        TvFocusHelper.setFocusKey(backBtn, "btn:back");
        backBtn.setNextFocusRightId(R.id.sl_appview_more_btn);
        availableFocusKeys.add("btn:back");
        topBar.addView(backBtn, new LinearLayout.LayoutParams(dp(40), dp(44)));

        View statusDot = createStatusDot(state);
        LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(dp(9), dp(9));
        dotLp.leftMargin = dp(2);
        dotLp.rightMargin = dp(9);
        topBar.addView(statusDot, dotLp);

        TextView nameTv = new TextView(this);
        nameTv.setText(name != null ? name : "");
        nameTv.setTextColor(primary);
        nameTv.setTextSize(22);
        nameTv.setTypeface(null, Typeface.BOLD);
        nameTv.setMaxLines(1);
        nameTv.setEllipsize(TextUtils.TruncateAt.END);
        topBar.addView(nameTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        ImageButton moreBtn = new ImageButton(this);
        moreBtn.setId(R.id.sl_appview_more_btn);
        moreBtn.setImageResource(R.drawable.ic_sl_more);
        moreBtn.setColorFilter(primary);
        moreBtn.setBackgroundColor(Color.TRANSPARENT);
        moreBtn.setContentDescription(getString(R.string.sl_more));
        moreBtn.setOnClickListener(v -> showHostMoreMenu());
        TvFocusHelper.applyFocusRing(moreBtn, 10f);
        TvFocusHelper.setFocusKey(moreBtn, "btn:more");
        moreBtn.setNextFocusLeftId(R.id.sl_appview_back_btn);
        availableFocusKeys.add("btn:more");
        topBar.addView(moreBtn, new LinearLayout.LayoutParams(dp(44), dp(44)));

        contentStack.addView(topBar, topLp);

        // Unified Pine Green Hero Card (single Enter Desktop entry + optional 3-mode selector pill)
        LinearLayout heroCard = new LinearLayout(this);
        heroCard.setOrientation(LinearLayout.VERTICAL);
        heroCard.setBackground(SideLanternTheme.roundedRect(surface, dp(14)));
        TvFocusHelper.allowChildFocusOverflow(heroCard);

        boolean canStreamDesktop = onlinePaired && !allApps.isEmpty();
        int coverHeight = dp(Math.min(230, Math.max(164, (int) ((widthDp - 36) * 0.48f))));
        FrameLayout coverArea = SideLanternTheme.createFullBleedFrameLayout(this);
        coverArea.setId(R.id.sl_appview_hero_card);
        float coverRadius = dp(14);
        GradientDrawable coverBg = SideLanternTheme.pineHeroGradient();
        coverBg.setCornerRadii(new float[]{coverRadius, coverRadius, coverRadius, coverRadius, 0f, 0f, 0f, 0f});
        coverArea.setBackground(coverBg);
        coverArea.setClipToOutline(true);

        boolean isPrimaryMode = StreamModesResponse.MODE_PRIMARY.equals(effectiveDisplayMode);
        Bitmap desktopArt = desktopApp != null ? artCache.get(desktopApp.getAppId()) : null;
        if (desktopArt != null) {
            ImageView coverImg = new ImageView(this);
            coverImg.setAdjustViewBounds(false);
            coverImg.setImageBitmap(desktopArt);
            coverImg.setScaleType(ImageView.ScaleType.CENTER_CROP);
            coverArea.addView(coverImg, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT, Gravity.FILL));
        } else {
            ImageView watermark = new ImageView(this);
            watermark.setImageResource(isPrimaryMode ? R.drawable.ic_computer : R.drawable.ic_sl_display);
            watermark.setColorFilter(Color.argb(46, 255, 255, 255));
            FrameLayout.LayoutParams embLp = new FrameLayout.LayoutParams(
                    dp(72), dp(72), Gravity.CENTER_HORIZONTAL | Gravity.TOP);
            embLp.topMargin = dp(24);
            coverArea.addView(watermark, embLp);
        }

        // Bottom dark gradient scrim over cover artwork / pine surface for crisp typography
        View vdScrim = new View(this);
        GradientDrawable scrimGrad = new GradientDrawable(
                GradientDrawable.Orientation.TOP_BOTTOM,
                new int[]{0x00000000, desktopArt != null ? 0xCC000000 : 0x7A071A12});
        vdScrim.setBackground(scrimGrad);
        coverArea.addView(vdScrim, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(desktopArt != null ? 116 : 104), Gravity.BOTTOM));

        // Bottom-left title + dynamic subtitle reflecting selected display mode
        LinearLayout vdTextStack = new LinearLayout(this);
        vdTextStack.setOrientation(LinearLayout.VERTICAL);
        vdTextStack.setPadding(dp(18), dp(10), dp(18), dp(16));

        LinearLayout titleRow = new LinearLayout(this);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);

        TextView heroTitle = new TextView(this);
        int heroTitleRes = desktopApp != null ? R.string.sl_desktop_enter
                : (!allApps.isEmpty() ? R.string.sl_desktop_choose : R.string.sl_desktop_unavailable);
        heroTitle.setText(heroTitleRes);
        heroTitle.setTextColor(Color.WHITE);
        heroTitle.setTextSize(20);
        heroTitle.setTypeface(null, Typeface.BOLD);
        heroTitle.setShadowLayer(4f, 0f, 1f, 0x99000000);
        titleRow.addView(heroTitle, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView chevron = new TextView(this);
        chevron.setText("  ›");
        chevron.setTextColor(0xE6C9EED3);
        chevron.setTextSize(21);
        chevron.setTypeface(null, Typeface.BOLD);
        chevron.setShadowLayer(4f, 0f, 1f, 0x99000000);
        titleRow.addView(chevron);

        boolean showWatchingBadge =
                (isPrimaryMode && (primaryActive || secondaryActive))
                || (StreamModesResponse.MODE_SECONDARY.equals(effectiveDisplayMode)
                    && (secondaryActive || primaryActive));
        if (showWatchingBadge) {
            TextView badge = new TextView(this);
            badge.setText(R.string.sl_primary_watching_badge);
            badge.setTextColor(SideLanternTheme.ACCENT_GOLD_DARK);
            badge.setTextSize(10.5f);
            badge.setTypeface(null, Typeface.BOLD);
            badge.setBackground(SideLanternTheme.roundedRectBordered(
                    0x993D280C, 0x99FFE29E, dp(1), dp(999)));
            badge.setPadding(dp(8), dp(2), dp(8), dp(2));
            LinearLayout.LayoutParams badgeLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            badgeLp.leftMargin = dp(10);
            titleRow.addView(badge, badgeLp);
        }
        vdTextStack.addView(titleRow);

        TextView heroSubtitle = new TextView(this);
        heroSubtitle.setText(buildHeroSubtitle(
                effectiveDisplayMode, primaryActive, primaryViewers,
                secondaryActive, secondaryViewers, primaryW, primaryH));
        heroSubtitle.setTextColor(0xDDE9F4EC);
        heroSubtitle.setTextSize(12.5f);
        heroSubtitle.setMaxLines(2);
        heroSubtitle.setEllipsize(TextUtils.TruncateAt.END);
        heroSubtitle.setPadding(0, dp(4), 0, 0);
        if (desktopArt != null) {
            heroSubtitle.setShadowLayer(3f, 0f, 1f, 0x99000000);
        }
        vdTextStack.addView(heroSubtitle);

        coverArea.addView(vdTextStack, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM));

        // Top-right dark-translucent glass mode selector pill (hidden on legacy/primary-only hosts)
        boolean canSwitchModes = showModeSelector && (extendAvailable || secondaryAvailable);
        if (canSwitchModes) {
            TextView modePill = new TextView(this);
            modePill.setId(R.id.sl_appview_vd_mode_pill);
            modePill.setText(getDisplayModeLabel(effectiveDisplayMode) + " ▾");
            modePill.setTextColor(Color.WHITE);
            modePill.setTextSize(11.5f);
            modePill.setTypeface(null, Typeface.BOLD);
            modePill.setPadding(dp(11), dp(6), dp(11), dp(6));
            int pillBgColor = desktopArt != null ? 0x80000000 : 0x66000000;
            int pillStrokeColor = desktopArt != null ? 0x66FFFFFF : 0x55FFFFFF;
            modePill.setBackground(SideLanternTheme.roundedRectBordered(pillBgColor, pillStrokeColor, dp(1), dp(999)));

            FrameLayout pillHitArea = new FrameLayout(this);
            pillHitArea.setMinimumHeight(dp(48));
            pillHitArea.setMinimumWidth(dp(48));
            pillHitArea.setPadding(dp(12), dp(12), dp(12), dp(12));
            pillHitArea.setFocusable(false);
            pillHitArea.addView(modePill, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                    Gravity.TOP | Gravity.END));

            FrameLayout.LayoutParams subLp = new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                    Gravity.TOP | Gravity.END);
            View.OnClickListener openPicker = v -> showDisplayModePicker(
                    effectiveDisplayMode, extendAvailable, secondaryAvailable, primaryActive, secondaryActive);
            modePill.setOnClickListener(openPicker);
            pillHitArea.setOnClickListener(openPicker);
            TvFocusHelper.applyFocusRing(modePill, 999f);
            TvFocusHelper.setFocusKey(modePill, "hero:mode_pill");
            modePill.setNextFocusUpId(R.id.sl_appview_more_btn);
            modePill.setNextFocusDownId(R.id.sl_appview_hero_card);
            modePill.setNextFocusLeftId(R.id.sl_appview_hero_card);
            availableFocusKeys.add("hero:mode_pill");
            coverArea.addView(pillHitArea, subLp);
            coverArea.setNextFocusRightId(R.id.sl_appview_vd_mode_pill);
        }

        coverArea.setOnClickListener(v -> onHeroDesktopClicked());
        coverArea.setEnabled(canStreamDesktop);
        coverArea.setAlpha(canStreamDesktop ? 1.0f : 0.65f);
        TvFocusHelper.applyFocusRing(coverArea, 14f);
        TvFocusHelper.setFocusKey(coverArea, "hero:desktop");
        coverArea.setNextFocusUpId(R.id.sl_appview_more_btn);
        if (canStreamDesktop) {
            availableFocusKeys.add("hero:desktop");
            fallbackFocusKeys.add("hero:desktop");
        } else {
            coverArea.setFocusable(false);
        }
        heroCard.addView(coverArea, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, coverHeight));

        // Clean 2-column feature strip in ALL modes: File Transfer | Settings
        LinearLayout featureBar = new LinearLayout(this);
        featureBar.setOrientation(LinearLayout.HORIZONTAL);
        featureBar.setGravity(Gravity.CENTER_VERTICAL);
        TvFocusHelper.allowChildFocusOverflow(featureBar);

        LinearLayout filesItem = createFeatureItem(R.drawable.ic_sl_files, getString(R.string.sl_feature_file_transfer),
                filesSupported, "feat:files", v -> openFileTransfer());
        filesItem.setNextFocusUpId(R.id.sl_appview_hero_card);
        if (filesSupported) {
            availableFocusKeys.add("feat:files");
            fallbackFocusKeys.add("feat:files");
        }
        featureBar.addView(filesItem);
        featureBar.addView(createVerticalDivider(divider));

        LinearLayout settingsItem = createFeatureItem(R.drawable.ic_settings,
                getString(R.string.sl_feature_settings),
                true, "feat:settings", v -> {
                    LimeLog.info("AppView: opening StreamSettings");
                    startActivity(new Intent(AppView.this, StreamSettings.class));
                });
        settingsItem.setNextFocusUpId(R.id.sl_appview_hero_card);
        settingsItem.setContentDescription(getString(R.string.sl_settings));
        availableFocusKeys.add("feat:settings");
        fallbackFocusKeys.add("feat:settings");
        featureBar.addView(settingsItem);

        heroCard.addView(featureBar, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(68)));
        LinearLayout.LayoutParams heroLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        heroLp.bottomMargin = dp(24);
        contentStack.addView(heroCard, heroLp);

        // Quick Launch Header Row
        LinearLayout quickHeader = new LinearLayout(this);
        quickHeader.setOrientation(LinearLayout.HORIZONTAL);
        quickHeader.setGravity(Gravity.CENTER_VERTICAL);
        TvFocusHelper.allowChildFocusOverflow(quickHeader);
        LinearLayout.LayoutParams qhLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        qhLp.bottomMargin = dp(14);

        TextView quickTitle = new TextView(this);
        quickTitle.setText(showAllApps ? R.string.sl_apps_all : R.string.sl_apps_quick_launch);
        quickTitle.setTextColor(primary);
        quickTitle.setTextSize(20);
        quickTitle.setTypeface(null, Typeface.BOLD);
        quickHeader.addView(quickTitle, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TextView manageBtn = new TextView(this);
        manageBtn.setText(R.string.sl_apps_manage);
        manageBtn.setTextColor(blue);
        manageBtn.setTextSize(14);
        manageBtn.setTypeface(null, Typeface.BOLD);
        manageBtn.setBackground(SideLanternTheme.pillButtonBg(this));
        manageBtn.setPadding(dp(14), dp(9), dp(14), dp(9));
        manageBtn.setOnClickListener(v -> showManageQuickLaunchDialog());
        TvFocusHelper.applyFocusRing(manageBtn, 999f);
        TvFocusHelper.setFocusKey(manageBtn, "btn:manage");
        availableFocusKeys.add("btn:manage");
        fallbackFocusKeys.add("btn:manage");
        quickHeader.addView(manageBtn);
        contentStack.addView(quickHeader, qhLp);

        // Adaptive App Grid (no "Add App" card)
        if (displayedApps.isEmpty()) {
            TextView empty = new TextView(this);
            empty.setText(allApps.isEmpty() ? R.string.sl_apps_none_published : R.string.sl_apps_choose_quick_launch);
            empty.setTextColor(secondary);
            empty.setTextSize(14);
            empty.setGravity(Gravity.CENTER);
            empty.setPadding(dp(16), dp(24), dp(16), dp(24));
            contentStack.addView(empty);
        } else {
            int cols = Math.max(2, (widthDp - 36 + 14) / 154);
            for (int i = 0; i < displayedApps.size(); i += cols) {
                LinearLayout row = new LinearLayout(this);
                row.setOrientation(LinearLayout.HORIZONTAL);
                row.setBaselineAligned(false);
                TvFocusHelper.allowChildFocusOverflow(row);
                LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                rowLp.bottomMargin = dp(14);
                for (int c = 0; c < cols; c++) {
                    LinearLayout.LayoutParams cellLp = new LinearLayout.LayoutParams(0, dp(164), 1f);
                    if (c > 0) cellLp.leftMargin = dp(12);
                    if (i + c < displayedApps.size()) {
                        NvApp app = displayedApps.get(i + c);
                        if (onlinePaired) {
                            String appKey = "app:" + app.getAppId();
                            availableFocusKeys.add(appKey);
                            fallbackFocusKeys.add(appKey);
                        }
                        row.addView(createAppCard(app, onlinePaired), cellLp);
                    } else {
                        row.addView(new View(this), cellLp);
                    }
                }
                contentStack.addView(row, rowLp);
            }
        }

        fallbackFocusKeys.add("feat:settings");
        fallbackFocusKeys.add("btn:more");
        fallbackFocusKeys.add("btn:back");

        final String targetFocusKey;
        if (TvFocusHelper.shouldPromoteInitialFocus(
                manageFocus, canStreamDesktop, hasCompletedInitialHeroPromotion, userMovedFocus)) {
            hasCompletedInitialHeroPromotion = true;
            targetFocusKey = "hero:desktop";
        } else {
            targetFocusKey = manageFocus
                    ? TvFocusHelper.resolveFocusKey(previousFocusKey, availableFocusKeys, fallbackFocusKeys)
                    : null;
        }
        if (targetFocusKey != null) {
            TvFocusHelper.restoreFocusKey(contentStack, targetFocusKey);
        }

        if (scrollView != null) {
            scrollView.post(() -> {
                scrollView.scrollTo(0, scrollY);
                if (targetFocusKey != null
                        && (!contentStack.isInTouchMode() || UiHelper.isTelevision(AppView.this))
                        && contentStack.findFocus() == null) {
                    TvFocusHelper.restoreFocusKey(contentStack, targetFocusKey);
                }
            });
        }
    }

    private LinearLayout createFeatureItem(int iconRes, String title, boolean enabled,
                                           String focusKey, View.OnClickListener listener) {
        LinearLayout item = new LinearLayout(this);
        item.setOrientation(LinearLayout.VERTICAL);
        item.setGravity(Gravity.CENTER);
        item.setPadding(dp(4), dp(8), dp(4), dp(8));
        item.setLayoutParams(new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
        item.setEnabled(enabled);
        item.setAlpha(enabled ? 1.0f : 0.35f);

        ImageView iconIv = new ImageView(this);
        iconIv.setImageResource(iconRes);
        iconIv.setColorFilter(SideLanternTheme.textPrimary(this));
        iconIv.setScaleType(ImageView.ScaleType.FIT_CENTER);
        item.addView(iconIv, new LinearLayout.LayoutParams(dp(22), dp(22)));

        TextView labelTv = new TextView(this);
        labelTv.setText(title);
        labelTv.setTextSize(12);
        labelTv.setTextColor(SideLanternTheme.textPrimary(this));
        labelTv.setMaxLines(1);
        labelTv.setEllipsize(TextUtils.TruncateAt.END);
        labelTv.setGravity(Gravity.CENTER);
        labelTv.setPadding(0, dp(5), 0, 0);
        item.addView(labelTv);

        item.setOnClickListener(listener);
        TvFocusHelper.applyFocusRing(item, 8f);
        TvFocusHelper.setFocusKey(item, focusKey);
        if (!enabled) {
            item.setFocusable(false);
        }
        return item;
    }

    private String getDisplayModeLabel(String mode) {
        if (StreamModesResponse.MODE_SECONDARY.equals(mode)) {
            return getString(R.string.sl_mode_secondary_label);
        }
        if (StreamModesResponse.MODE_PRIMARY.equals(mode)) {
            return getString(R.string.sl_mode_primary_label);
        }
        return getString(R.string.sl_mode_extend_label);
    }

    private String buildHeroSubtitle(String mode,
                                     boolean primaryActive,
                                     String primaryViewers,
                                     boolean secondaryActive,
                                     String secondaryViewers,
                                     int primaryW,
                                     int primaryH) {
        if (StreamModesResponse.MODE_SECONDARY.equals(mode)) {
            if (primaryActive) {
                return getString(R.string.sl_mode_secondary_hero_sub_primary_active);
            }
            if (secondaryActive) {
                if (secondaryViewers != null && !secondaryViewers.isEmpty()) {
                    return getString(R.string.sl_mode_secondary_hero_sub_viewers, secondaryViewers);
                }
                return getString(R.string.sl_mode_secondary_hero_sub_generic);
            }
            return getString(R.string.sl_mode_secondary_hero_sub);
        }
        if (StreamModesResponse.MODE_PRIMARY.equals(mode)) {
            if (primaryActive) {
                if (primaryViewers != null && !primaryViewers.isEmpty()) {
                    return getString(R.string.sl_mode_primary_hero_sub_viewers, primaryViewers);
                }
                return getString(R.string.sl_mode_primary_hero_sub_generic);
            }
            if (secondaryActive) {
                return getString(R.string.sl_mode_primary_hero_sub_secondary_active);
            }
            String base = getString(R.string.sl_mode_primary_hero_sub);
            if (primaryW > 0 && primaryH > 0) {
                return base + " · " + primaryW + "×" + primaryH;
            }
            return base;
        }
        return getString(R.string.sl_mode_extend_hero_sub);
    }

    private void showDisplayModePicker(String currentMode,
                                       boolean extendAvailable,
                                       boolean secondaryAvailable,
                                       boolean primaryActive,
                                       boolean secondaryActive) {
        LinearLayout list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        list.setPadding(dp(16), dp(8), dp(16), dp(8));
        final AlertDialog[] holder = new AlertDialog[1];

        // Exact order: 1. 无线副屏 (extend), 2. 只看副屏 (secondary), 3. 主屏 (primary)
        if (extendAvailable) {
            list.addView(createModeOptionView(
                    getString(R.string.sl_mode_extend_label),
                    getString(R.string.sl_mode_extend_picker_sub),
                    StreamModesResponse.MODE_EXTEND.equals(currentMode),
                    () -> selectDisplayMode(holder[0], StreamModesResponse.MODE_EXTEND)));
        }
        if (secondaryAvailable) {
            String secondarySub = getString(R.string.sl_mode_secondary_picker_sub)
                    + (secondaryActive ? getString(R.string.sl_mode_primary_watching_suffix) : "");
            list.addView(createModeOptionView(
                    getString(R.string.sl_mode_secondary_label),
                    secondarySub,
                    StreamModesResponse.MODE_SECONDARY.equals(currentMode),
                    () -> selectDisplayMode(holder[0], StreamModesResponse.MODE_SECONDARY)));
        }
        String primarySub = getString(R.string.sl_mode_primary_picker_sub)
                + (primaryActive ? getString(R.string.sl_mode_primary_watching_suffix) : "");
        list.addView(createModeOptionView(
                getString(R.string.sl_mode_primary_label),
                primarySub,
                StreamModesResponse.MODE_PRIMARY.equals(currentMode),
                () -> selectDisplayMode(holder[0], StreamModesResponse.MODE_PRIMARY)));

        AlertDialog dialog = new AlertDialog.Builder(this)
                .setTitle(R.string.sl_display_modes_title)
                .setView(list)
                .setNegativeButton(R.string.sl_cancel, null)
                .create();
        holder[0] = dialog;
        dialog.show();
    }

    private void selectDisplayMode(AlertDialog dialog, String mode) {
        if (dialog != null) {
            dialog.dismiss();
        }
        DeviceBrowserPrefs.setSelectedDisplayMode(AppView.this, uuidString, mode);
        lastRenderSignature = null;
        renderDetail();
    }

    private View createModeOptionView(String title, String subtitle, boolean selected, Runnable action) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(14), dp(12), dp(14), dp(12));
        int bg = SideLanternTheme.secondarySurface(this);
        if (selected) {
            row.setBackground(SideLanternTheme.roundedRectBordered(
                    SideLanternTheme.withAlpha(SideLanternTheme.accent(this), SideLanternTheme.isDarkMode(this) ? 40 : 22),
                    SideLanternTheme.accent(this), dp(1), dp(10)));
        } else {
            row.setBackground(SideLanternTheme.roundedRect(bg, dp(10)));
        }
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(8);
        row.setLayoutParams(lp);

        LinearLayout textCol = new LinearLayout(this);
        textCol.setOrientation(LinearLayout.VERTICAL);

        TextView titleTv = new TextView(this);
        titleTv.setText(title);
        titleTv.setTextColor(selected ? SideLanternTheme.accent(this) : SideLanternTheme.textPrimary(this));
        titleTv.setTextSize(15);
        titleTv.setTypeface(null, Typeface.BOLD);
        textCol.addView(titleTv);

        if (subtitle != null && !subtitle.isEmpty()) {
            TextView subTv = new TextView(this);
            subTv.setText(subtitle);
            subTv.setTextColor(SideLanternTheme.textSecondary(this));
            subTv.setTextSize(12);
            subTv.setPadding(0, dp(3), 0, 0);
            textCol.addView(subTv);
        }
        row.addView(textCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (selected) {
            TextView check = new TextView(this);
            check.setText("✓");
            check.setTextColor(SideLanternTheme.accent(this));
            check.setTextSize(16);
            check.setTypeface(null, Typeface.BOLD);
            check.setPadding(dp(10), 0, 0, 0);
            row.addView(check);
        }

        row.setOnClickListener(v -> action.run());
        TvFocusHelper.applyFocusRing(row, 10f);
        return row;
    }

    private void onHeroDesktopClicked() {
        if (computer == null || managerBinder == null || allApps.isEmpty()) return;
        if (needsStreamModesProbeBeforeLaunch()) {
            runWithFreshStreamModes(this::dispatchHeroDesktopWithFreshModes);
            return;
        }
        dispatchHeroDesktopWithFreshModes();
    }

    private void dispatchHeroDesktopWithFreshModes() {
        if (computer == null || managerBinder == null || allApps.isEmpty()) return;
        boolean displayModesConfirmed = streamModes != null && streamModes.supportsDisplayModes();
        boolean extendAvailable = displayModesConfirmed && streamModes.isModeAvailable(StreamModesResponse.MODE_EXTEND);
        boolean secondaryAvailable = displayModesConfirmed && streamModes.isModeAvailable(StreamModesResponse.MODE_SECONDARY);
        boolean primaryActive = displayModesConfirmed && streamModes.isPrimaryActive();
        boolean secondaryActive = displayModesConfirmed && streamModes.isSecondaryActive();
        String selectedMode = DeviceBrowserPrefs.getSelectedDisplayMode(this, uuidString);

        DeviceBrowserPrefs.StreamLaunchDecision decision = DeviceBrowserPrefs.resolveStreamLaunchDecision(
                selectedMode, true, displayModesConfirmed, extendAvailable, secondaryAvailable,
                primaryActive, secondaryActive);

        if (decision.action == DeviceBrowserPrefs.StreamLaunchDecision.Action.GUARD_SECONDARY_WHILE_PRIMARY_ACTIVE) {
            showSecondaryGuardDialog(extendAvailable,
                    () -> launchDesktopEntry(StreamModesResponse.MODE_EXTEND, true, null),
                    () -> launchDesktopEntry(StreamModesResponse.MODE_PRIMARY, true, StreamModesResponse.JOIN_POLICY_JOIN));
            return;
        }
        if (decision.action == DeviceBrowserPrefs.StreamLaunchDecision.Action.GUARD_PRIMARY_WHILE_SECONDARY_ACTIVE) {
            showPrimaryBlockedBySecondaryDialog(extendAvailable,
                    () -> launchDesktopEntry(StreamModesResponse.MODE_EXTEND, true, null),
                    () -> launchDesktopEntry(StreamModesResponse.MODE_SECONDARY, true, StreamModesResponse.JOIN_POLICY_JOIN));
            return;
        }
        if (decision.action == DeviceBrowserPrefs.StreamLaunchDecision.Action.PRIMARY_CONFLICT) {
            showPrimaryConflictDialog(extendAvailable,
                    () -> launchDesktopEntry(StreamModesResponse.MODE_PRIMARY, true, StreamModesResponse.JOIN_POLICY_JOIN),
                    () -> launchDesktopEntry(StreamModesResponse.MODE_EXTEND, true, null),
                    () -> launchDesktopEntry(StreamModesResponse.MODE_PRIMARY, true, StreamModesResponse.JOIN_POLICY_TAKEOVER));
            return;
        }
        if (decision.action == DeviceBrowserPrefs.StreamLaunchDecision.Action.SECONDARY_CONFLICT) {
            showSecondaryConflictDialog(extendAvailable,
                    () -> launchDesktopEntry(StreamModesResponse.MODE_SECONDARY, true, StreamModesResponse.JOIN_POLICY_JOIN),
                    () -> launchDesktopEntry(StreamModesResponse.MODE_EXTEND, true, null),
                    () -> launchDesktopEntry(StreamModesResponse.MODE_SECONDARY, true, StreamModesResponse.JOIN_POLICY_TAKEOVER));
            return;
        }
        launchDesktopEntry(decision.mode, decision.resumeAnyRunningSession, null);
    }

    private void showSecondaryGuardDialog(boolean extendAvailable,
                                          Runnable onUseWireless,
                                          Runnable onJoinPrimary) {
        int msgRes = extendAvailable
                ? R.string.sl_vd_secondary_guard_msg
                : R.string.sl_vd_secondary_guard_msg_no_extend;
        AlertDialog.Builder builder = new AlertDialog.Builder(this)
                .setTitle(R.string.sl_vd_secondary_guard_title)
                .setMessage(msgRes)
                .setNegativeButton(R.string.sl_cancel, null);
        if (extendAvailable && onUseWireless != null) {
            builder.setPositiveButton(R.string.sl_mode_use_wireless, (d, which) -> onUseWireless.run());
        }
        if (onJoinPrimary != null) {
            builder.setNeutralButton(R.string.sl_secondary_guard_join_primary, (d, which) -> onJoinPrimary.run());
        }
        builder.show();
    }

    private void showPrimaryBlockedBySecondaryDialog(boolean extendAvailable,
                                                     Runnable onUseWireless,
                                                     Runnable onJoinSecondary) {
        int msgRes = extendAvailable
                ? R.string.sl_primary_blocked_secondary_msg
                : R.string.sl_primary_blocked_secondary_msg_no_extend;
        AlertDialog.Builder builder = new AlertDialog.Builder(this)
                .setTitle(R.string.sl_primary_blocked_secondary_title)
                .setMessage(msgRes)
                .setNegativeButton(R.string.sl_cancel, null);
        if (extendAvailable && onUseWireless != null) {
            builder.setPositiveButton(R.string.sl_mode_use_wireless, (d, which) -> onUseWireless.run());
        }
        if (onJoinSecondary != null) {
            builder.setNeutralButton(R.string.sl_secondary_conflict_join, (d, which) -> onJoinSecondary.run());
        }
        builder.show();
    }

    private void showPrimaryConflictDialog(boolean extendAvailable,
                                           Runnable onJoin,
                                           Runnable onUseWireless,
                                           Runnable onTakeover) {
        showSharedModeConflictDialog(
                R.string.sl_primary_conflict_title,
                R.string.sl_primary_conflict_join,
                R.string.sl_primary_conflict_join_sub,
                R.string.sl_primary_conflict_takeover,
                extendAvailable,
                onJoin,
                onUseWireless,
                onTakeover);
    }

    private void showSecondaryConflictDialog(boolean extendAvailable,
                                             Runnable onJoin,
                                             Runnable onUseWireless,
                                             Runnable onTakeover) {
        showSharedModeConflictDialog(
                R.string.sl_secondary_conflict_title,
                R.string.sl_secondary_conflict_join,
                R.string.sl_secondary_conflict_join_sub,
                R.string.sl_secondary_conflict_takeover,
                extendAvailable,
                onJoin,
                onUseWireless,
                onTakeover);
    }

    private void showSharedModeConflictDialog(int titleRes,
                                              int joinTitleRes,
                                              int joinSubRes,
                                              int takeoverTitleRes,
                                              boolean extendAvailable,
                                              Runnable onJoin,
                                              Runnable onUseWireless,
                                              Runnable onTakeover) {
        LinearLayout list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        list.setPadding(dp(16), dp(8), dp(16), dp(8));

        final AlertDialog[] holder = new AlertDialog[1];

        View joinItem = createConflictOptionView(
                getString(joinTitleRes),
                getString(joinSubRes),
                SideLanternTheme.textPrimary(this),
                () -> {
                    if (holder[0] != null) holder[0].dismiss();
                    if (onJoin != null) onJoin.run();
                });
        list.addView(joinItem);

        if (extendAvailable && onUseWireless != null) {
            View vdItem = createConflictOptionView(
                    getString(R.string.sl_primary_conflict_use_wireless),
                    getString(R.string.sl_mode_extend_picker_sub),
                    SideLanternTheme.accent(this),
                    () -> {
                        if (holder[0] != null) holder[0].dismiss();
                        onUseWireless.run();
                    });
            list.addView(vdItem);
        }

        View takeoverItem = createConflictOptionView(
                getString(takeoverTitleRes),
                null,
                SideLanternTheme.dangerRed(this),
                () -> {
                    if (holder[0] != null) holder[0].dismiss();
                    if (onTakeover != null) onTakeover.run();
                });
        list.addView(takeoverItem);

        AlertDialog dialog = new AlertDialog.Builder(this)
                .setTitle(titleRes)
                .setView(list)
                .setNegativeButton(R.string.sl_cancel, null)
                .create();
        holder[0] = dialog;
        dialog.show();
    }

    private View createConflictOptionView(String title, String subtitle, int titleColor, Runnable action) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setPadding(dp(14), dp(12), dp(14), dp(12));
        row.setBackground(SideLanternTheme.roundedRect(SideLanternTheme.secondarySurface(this), dp(10)));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(8);
        row.setLayoutParams(lp);

        TextView titleTv = new TextView(this);
        titleTv.setText(title);
        titleTv.setTextColor(titleColor);
        titleTv.setTextSize(15);
        titleTv.setTypeface(null, Typeface.BOLD);
        row.addView(titleTv);

        if (subtitle != null && !subtitle.isEmpty()) {
            TextView subTv = new TextView(this);
            subTv.setText(subtitle);
            subTv.setTextColor(SideLanternTheme.textSecondary(this));
            subTv.setTextSize(12);
            subTv.setPadding(0, dp(3), 0, 0);
            row.addView(subTv);
        }

        row.setOnClickListener(v -> action.run());
        TvFocusHelper.applyFocusRing(row, 10f);
        return row;
    }

    private View createVerticalDivider(int color) {
        View v = new View(this);
        v.setBackgroundColor(color);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(1), dp(40));
        v.setLayoutParams(lp);
        return v;
    }

    private View createStatusDot(ComputerDetails.State state) {
        View dot = new View(this);
        int dotColor = state == ComputerDetails.State.ONLINE ? SideLanternTheme.STATUS_GREEN_BRIGHT
                : (state == ComputerDetails.State.OFFLINE ? SideLanternTheme.STATUS_GRAY : SideLanternTheme.STATUS_ORANGE);
        dot.setBackground(SideLanternTheme.roundedRect(dotColor, dp(999)));
        int descRes = state == ComputerDetails.State.ONLINE ? R.string.sl_online
                : (state == ComputerDetails.State.OFFLINE ? R.string.sl_offline : R.string.sl_connecting);
        dot.setContentDescription(getString(descRes));
        return dot;
    }

    private View createAppCard(final NvApp app, boolean onlinePaired) {
        int surface = SideLanternTheme.surface(this);
        int primary = SideLanternTheme.textPrimary(this);
        boolean hidden = hiddenAppIds.contains(app.getAppId());
        boolean running = lastRunningAppId != 0 && lastRunningAppId == app.getAppId();

        FrameLayout card = SideLanternTheme.createFullBleedFrameLayout(this);
        card.setBackground(SideLanternTheme.roundedRect(surface, dp(12)));
        card.setClipToOutline(true);
        card.setAlpha(hidden ? 0.45f : (onlinePaired ? 1.0f : 0.6f));
        card.setEnabled(onlinePaired);

        LinearLayout inner = new LinearLayout(this);
        inner.setOrientation(LinearLayout.VERTICAL);
        inner.setGravity(Gravity.CENTER_HORIZONTAL);
        inner.setPadding(dp(10), dp(12), dp(10), dp(10));

        ImageView img = new ImageView(this);
        Bitmap bmp = artCache.get(app.getAppId());
        if (bmp != null) {
            img.setImageBitmap(bmp);
            img.setScaleType(ImageView.ScaleType.FIT_CENTER);
        } else {
            img.setImageResource(R.drawable.ic_play);
            img.setColorFilter(SideLanternTheme.accentBlue(this));
            img.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        }
        inner.addView(img, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        TextView label = new TextView(this);
        label.setText(app.getAppName());
        label.setTextColor(primary);
        label.setTextSize(13);
        label.setMaxLines(2);
        label.setEllipsize(TextUtils.TruncateAt.END);
        label.setGravity(Gravity.CENTER);
        label.setPadding(0, dp(8), 0, 0);
        inner.addView(label, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(40)));
        card.addView(inner, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        if (running) {
            TextView runBadge = new TextView(this);
            runBadge.setText("▶");
            runBadge.setTextColor(Color.WHITE);
            runBadge.setTextSize(10);
            runBadge.setGravity(Gravity.CENTER);
            runBadge.setBackground(SideLanternTheme.roundedRect(SideLanternTheme.STATUS_GREEN, dp(11)));
            FrameLayout.LayoutParams runLp = new FrameLayout.LayoutParams(dp(22), dp(22), Gravity.TOP | Gravity.END);
            runLp.setMargins(0, dp(8), dp(8), 0);
            card.addView(runBadge, runLp);
        }

        card.setOnClickListener(v -> onAppClicked(app));
        card.setOnLongClickListener(v -> {
            showAppActionMenu(app);
            return true;
        });
        TvFocusHelper.applyCardFocus(card, 12f);
        TvFocusHelper.setFocusKey(card, "app:" + app.getAppId());
        if (!onlinePaired) {
            card.setFocusable(false);
        }
        return card;
    }

    private void launchDesktopEntry(final String mode, final boolean resumeAnyRunningSession, final String joinPolicy) {
        if (computer == null || managerBinder == null || allApps.isEmpty()) return;
        NvApp desktop = DeviceBrowserPrefs.findDesktopApp(this, uuidString, allApps);
        if (desktop != null) {
            startDesktopWithMode(desktop, mode, resumeAnyRunningSession, joinPolicy);
            return;
        }
        String[] names = new String[allApps.size()];
        for (int i = 0; i < allApps.size(); i++) {
            names[i] = allApps.get(i).getAppName();
        }
        new AlertDialog.Builder(this)
                .setTitle(R.string.sl_desktop_choose)
                .setItems(names, (d, which) -> {
                    NvApp chosen = allApps.get(which);
                    DeviceBrowserPrefs.setDesktopApp(AppView.this, uuidString, chosen);
                    lastRenderSignature = null;
                    renderDetail();
                    startDesktopWithMode(chosen, mode, resumeAnyRunningSession, joinPolicy);
                })
                .setNegativeButton(R.string.sl_cancel, null)
                .show();
    }

    private void startDesktopWithMode(NvApp desktopApp, String mode, boolean resumeAnyRunningSession, String joinPolicy) {
        String displayName = desktopApp.getAppName();
        if (StreamModesResponse.MODE_SECONDARY.equals(mode)) {
            displayName = getString(R.string.sl_mode_secondary_label);
        } else if (StreamModesResponse.MODE_EXTEND.equals(mode)) {
            displayName = getString(R.string.sl_mode_extend_label);
        }
        NvApp launchApp = new NvApp(displayName, desktopApp.getAppId(), desktopApp.isHdrSupported());
        // Desktop & display mode entries connect immediately and resume any running session without quitting it.
        ServerHelper.doStart(this, launchApp, computer, managerBinder, mode,
                resumeAnyRunningSession || StreamModesResponse.MODE_EXTEND.equals(mode), joinPolicy);
    }

    private void onAppClicked(NvApp app) {
        if (computer == null || managerBinder == null) return;
        if (needsStreamModesProbeBeforeLaunch()) {
            runWithFreshStreamModes(() -> dispatchAppLaunchWithFreshModes(app, false, false));
            return;
        }
        dispatchAppLaunchWithFreshModes(app, false, false);
    }

    private void launchAppFromMenu(NvApp app, boolean confirmQuitOtherAppWhenIdlePrimary) {
        if (computer == null || managerBinder == null) return;
        if (needsStreamModesProbeBeforeLaunch()) {
            runWithFreshStreamModes(() -> dispatchAppLaunchWithFreshModes(app, true, confirmQuitOtherAppWhenIdlePrimary));
            return;
        }
        dispatchAppLaunchWithFreshModes(app, true, confirmQuitOtherAppWhenIdlePrimary);
    }

    private void dispatchAppLaunchWithFreshModes(NvApp app, boolean fromMenu, boolean confirmQuitOtherAppWhenIdlePrimary) {
        if (computer == null || managerBinder == null) return;
        NvApp desktop = DeviceBrowserPrefs.findDesktopApp(this, uuidString, allApps);
        boolean isDesktop = desktop != null && desktop.getAppId() == app.getAppId();
        boolean displayModesConfirmed = streamModes != null && streamModes.supportsDisplayModes();
        boolean extendAvailable = displayModesConfirmed && streamModes.isModeAvailable(StreamModesResponse.MODE_EXTEND);
        boolean secondaryAvailable = displayModesConfirmed && streamModes.isModeAvailable(StreamModesResponse.MODE_SECONDARY);
        boolean primaryActive = displayModesConfirmed && streamModes.isPrimaryActive();
        boolean secondaryActive = displayModesConfirmed && streamModes.isSecondaryActive();
        String selectedMode = DeviceBrowserPrefs.getSelectedDisplayMode(this, uuidString);

        DeviceBrowserPrefs.StreamLaunchDecision decision = DeviceBrowserPrefs.resolveStreamLaunchDecision(
                selectedMode, isDesktop, displayModesConfirmed, extendAvailable, secondaryAvailable,
                primaryActive, secondaryActive);

        if (decision.action == DeviceBrowserPrefs.StreamLaunchDecision.Action.GUARD_SECONDARY_WHILE_PRIMARY_ACTIVE) {
            showSecondaryGuardDialog(extendAvailable,
                    () -> ServerHelper.doStart(AppView.this, app, computer, managerBinder,
                            StreamModesResponse.MODE_EXTEND, true, null),
                    () -> ServerHelper.doStart(AppView.this, app, computer, managerBinder,
                            StreamModesResponse.MODE_PRIMARY, true, StreamModesResponse.JOIN_POLICY_JOIN));
            return;
        }
        if (decision.action == DeviceBrowserPrefs.StreamLaunchDecision.Action.GUARD_PRIMARY_WHILE_SECONDARY_ACTIVE) {
            showPrimaryBlockedBySecondaryDialog(extendAvailable,
                    () -> ServerHelper.doStart(AppView.this, app, computer, managerBinder,
                            StreamModesResponse.MODE_EXTEND, true, null),
                    () -> ServerHelper.doStart(AppView.this, app, computer, managerBinder,
                            StreamModesResponse.MODE_SECONDARY, true, StreamModesResponse.JOIN_POLICY_JOIN));
            return;
        }
        if (decision.action == DeviceBrowserPrefs.StreamLaunchDecision.Action.PRIMARY_CONFLICT) {
            showPrimaryConflictDialog(extendAvailable,
                    () -> ServerHelper.doStart(AppView.this, app, computer, managerBinder,
                            StreamModesResponse.MODE_PRIMARY, true, StreamModesResponse.JOIN_POLICY_JOIN),
                    () -> ServerHelper.doStart(AppView.this, app, computer, managerBinder,
                            StreamModesResponse.MODE_EXTEND, true, null),
                    () -> ServerHelper.doStart(AppView.this, app, computer, managerBinder,
                            StreamModesResponse.MODE_PRIMARY, true, StreamModesResponse.JOIN_POLICY_TAKEOVER));
            return;
        }
        if (decision.action == DeviceBrowserPrefs.StreamLaunchDecision.Action.SECONDARY_CONFLICT) {
            showSecondaryConflictDialog(extendAvailable,
                    () -> ServerHelper.doStart(AppView.this, app, computer, managerBinder,
                            StreamModesResponse.MODE_SECONDARY, true, StreamModesResponse.JOIN_POLICY_JOIN),
                    () -> ServerHelper.doStart(AppView.this, app, computer, managerBinder,
                            StreamModesResponse.MODE_EXTEND, true, null),
                    () -> ServerHelper.doStart(AppView.this, app, computer, managerBinder,
                            StreamModesResponse.MODE_SECONDARY, true, StreamModesResponse.JOIN_POLICY_TAKEOVER));
            return;
        }

        boolean resumeAny = decision.resumeAnyRunningSession
                || StreamModesResponse.MODE_EXTEND.equals(decision.mode)
                || (fromMenu && lastRunningAppId == app.getAppId());

        if (confirmQuitOtherAppWhenIdlePrimary && lastRunningAppId != 0 && lastRunningAppId != app.getAppId()
                && !resumeAny) {
            confirmQuitForHostSessions(() -> ServerHelper.doStart(AppView.this, app, computer, managerBinder,
                    decision.mode, false, null));
            return;
        }

        if (!fromMenu && lastRunningAppId != 0 && !isDesktop && !resumeAny) {
            showAppActionMenu(app);
        } else {
            ServerHelper.doStart(this, app, computer, managerBinder, decision.mode, resumeAny, null);
        }
    }

    private void confirmQuitForHostSessions(final Runnable onConfirm) {
        if (streamModes != null && streamModes.hasAnyActiveSession()) {
            new AlertDialog.Builder(this)
                    .setMessage(R.string.sl_quit_active_sessions_warning)
                    .setPositiveButton(R.string.yes, (d, which) -> {
                        if (onConfirm != null) {
                            onConfirm.run();
                        }
                    })
                    .setNegativeButton(R.string.no, null)
                    .show();
            return;
        }
        UiHelper.displayQuitConfirmationDialog(this, onConfirm, null);
    }

    private void showAppActionMenu(final NvApp app) {
        if (activeAppMenu != null && activeAppMenu.isShowing()) {
            return;
        }
        List<String> labels = new ArrayList<>();
        List<Runnable> actions = new ArrayList<>();

        if (lastRunningAppId != 0) {
            if (lastRunningAppId == app.getAppId()) {
                labels.add(getString(R.string.applist_menu_resume));
                actions.add(() -> launchAppFromMenu(app, false));
                labels.add(getString(R.string.applist_menu_quit));
                actions.add(() -> confirmQuitForHostSessions(() -> {
                    suspendGridUpdates = true;
                    ServerHelper.doQuit(AppView.this, computer, app, managerBinder, () -> {
                        suspendGridUpdates = false;
                        if (poller != null) poller.pollNow();
                    });
                }));
            } else {
                labels.add(getString(R.string.applist_menu_quit_and_start));
                actions.add(() -> launchAppFromMenu(app, true));
            }
        } else {
            labels.add(getString(R.string.applist_menu_resume));
            actions.add(() -> onAppClicked(app));
        }

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O && artCache.containsKey(app.getAppId())) {
            labels.add(getString(R.string.applist_menu_scut));
            actions.add(() -> {
                if (!shortcutHelper.createPinnedGameShortcut(computer, app, artCache.get(app.getAppId()))) {
                    Toast.makeText(AppView.this, getString(R.string.unable_to_pin_shortcut), Toast.LENGTH_LONG).show();
                }
            });
        }

        AlertDialog dialog = new AlertDialog.Builder(this)
                .setTitle(app.getAppName())
                .setItems(labels.toArray(new String[0]), (d, which) -> actions.get(which).run())
                .setNegativeButton(R.string.sl_cancel, null)
                .create();
        dialog.setOnDismissListener(d -> activeAppMenu = null);
        activeAppMenu = dialog;
        dialog.show();
    }

    private void showManageQuickLaunchDialog() {
        List<NvApp> visibleApps = new ArrayList<>();
        for (NvApp app : allApps) {
            if (!hiddenAppIds.contains(app.getAppId())) {
                visibleApps.add(app);
            }
        }
        if (visibleApps.isEmpty()) {
            Toast.makeText(this, R.string.sl_apps_none_published, Toast.LENGTH_SHORT).show();
            return;
        }
        Set<String> selected = new HashSet<>(DeviceBrowserPrefs.getQuickLaunchAppIds(this, uuidString, allApps, hiddenAppIds));
        String[] names = new String[visibleApps.size()];
        boolean[] checked = new boolean[visibleApps.size()];
        for (int i = 0; i < visibleApps.size(); i++) {
            names[i] = visibleApps.get(i).getAppName();
            checked[i] = selected.contains(Integer.toString(visibleApps.get(i).getAppId()));
        }
        new AlertDialog.Builder(this)
                .setTitle(R.string.sl_apps_choose_quick_launch)
                .setMultiChoiceItems(names, checked, (dialog, which, isChecked) -> {
                    String id = Integer.toString(visibleApps.get(which).getAppId());
                    if (isChecked) selected.add(id);
                    else selected.remove(id);
                })
                .setNegativeButton(R.string.sl_cancel, null)
                .setPositiveButton(R.string.sl_done, (dialog, which) -> {
                    showAllApps = false;
                    DeviceBrowserPrefs.setQuickLaunchAppIds(AppView.this, uuidString, selected);
                    lastRenderSignature = null;
                    renderDetail();
                })
                .show();
    }

    private void openFileTransfer() {
        if (computer == null) return;
        Intent i = new Intent(this, FileTransferActivity.class);
        i.putExtra(FileTransferActivity.EXTRA_HOST_UUID, computer.uuid);
        i.putExtra(FileTransferActivity.EXTRA_HOST_NAME, computer.name);
        startActivity(i);
    }

    private void showHostMoreMenu() {
        if (computer == null) return;
        List<String> labels = new ArrayList<>();
        List<Runnable> actions = new ArrayList<>();

        boolean onlinePaired = computer.state == ComputerDetails.State.ONLINE
                && computer.pairState == PairingManager.PairState.PAIRED;

        if (!allApps.isEmpty()) {
            labels.add(getString(showAllApps ? R.string.sl_apps_quick_launch : R.string.sl_feature_all_apps));
            actions.add(() -> {
                showAllApps = !showAllApps;
                lastRenderSignature = null;
                renderDetail();
            });
        }

        if (onlinePaired && managerBinder != null) {
            labels.add(getString(R.string.pcview_menu_unpair_pc));
            actions.add(this::doUnpairHost);
        }

        labels.add(getString(R.string.sl_remove_device));
        actions.add(() -> {
            if (ActivityManager.isUserAMonkey() || managerBinder == null) return;
            UiHelper.displayDeletePcConfirmationDialog(AppView.this, computer, () -> {
                managerBinder.removeComputer(computer);
                new DiskAssetLoader(AppView.this).deleteAssetsForComputer(computer.uuid);
                DeviceBrowserPrefs.clearForHost(AppView.this, computer.uuid);
                finish();
            }, null);
        });

        new AlertDialog.Builder(this)
                .setTitle(computer.name)
                .setItems(labels.toArray(new String[0]), (d, which) -> actions.get(which).run())
                .setNegativeButton(R.string.sl_cancel, null)
                .show();
    }

    private void doUnpairHost() {
        if (computer == null || managerBinder == null || computer.activeAddress == null) {
            return;
        }
        Toast.makeText(this, getString(R.string.unpairing), Toast.LENGTH_SHORT).show();
        new Thread(() -> {
            String message;
            try {
                NvHTTP httpConn = new NvHTTP(
                        AppView.this,
                        ServerHelper.getCurrentAddressFromComputer(computer),
                        computer.httpsPort,
                        managerBinder.getUniqueId(),
                        computer.serverCert,
                        PlatformBinding.getCryptoProvider(AppView.this));
                if (httpConn.getPairState() == PairingManager.PairState.PAIRED) {
                    httpConn.unpair();
                    message = httpConn.getPairState() == PairingManager.PairState.NOT_PAIRED
                            ? getString(R.string.unpair_success)
                            : getString(R.string.unpair_fail);
                } else {
                    message = getString(R.string.unpair_error);
                }
            } catch (Exception e) {
                message = e.getMessage() != null ? e.getMessage() : getString(R.string.unpair_fail);
            }
            final String toastMsg = message;
            runOnUiThread(() -> {
                if (!isFinishing() && !isDestroyed()) {
                    Toast.makeText(AppView.this, toastMsg, Toast.LENGTH_LONG).show();
                }
            });
        }, "UnpairHost").start();
    }

    private void saveHiddenApps() {
        Set<String> set = new HashSet<>();
        for (Integer id : hiddenAppIds) set.add(id.toString());
        getSharedPreferences(HIDDEN_APPS_PREF_FILENAME, MODE_PRIVATE)
                .edit()
                .putStringSet(uuidString, set)
                .apply();
    }

    @Override
    public void onFileTransferChanged(FileTransferManager manager) {
        runOnUiThread(() -> {
            lastRenderSignature = null;
            renderDetail();
        });
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (getRequestedOrientation() != StreamOrientationHelper.exitRestoreOrientation()) {
            setRequestedOrientation(StreamOrientationHelper.exitRestoreOrientation());
        }
        SideLanternTheme.applySystemBarAppearance(this);
        UiHelper.showDecoderCrashDialog(this);
        inForeground = true;
        TailscaleManager ts = TailscaleManager.getInstance(this);
        tailscaleState = ts.getState();
        ts.addListener(tailscaleListener);
        warmupCurrentHostIfTailscale();
        probeStreamModesAsync(false);
        startComputerUpdates();
        int currentOrientation = getResources().getConfiguration().orientation;
        if (StreamOrientationHelper.needsOrientationReconcile(currentOrientation, lastRenderedOrientation)) {
            buildShellView();
        } else {
            lastRenderSignature = null;
            renderDetail();
        }
        View decor = getWindow().getDecorView();
        if (decor != null) {
            decor.requestApplyInsets();
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        inForeground = false;
        clearPendingStreamModesWaiters();
        TailscaleManager.getInstance(this).removeListener(tailscaleListener);
        stopComputerUpdates();
    }

    private boolean needsStreamModesProbeBeforeLaunch() {
        return computer != null
                && !computer.nvidiaServer
                && computer.state == ComputerDetails.State.ONLINE
                && computer.pairState == PairingManager.PairState.PAIRED
                && streamModes == null;
    }

    private void runWithFreshStreamModes(final Runnable onReady) {
        if (!needsStreamModesProbeBeforeLaunch()) {
            if (onReady != null) {
                onReady.run();
            }
            return;
        }
        dismissStreamModesProbeSpinner();
        streamModesProbeSpinner = SpinnerDialog.displayDialog(
                this,
                getString(R.string.sl_display_modes),
                getString(R.string.sl_checking_display_modes),
                false);
        probeStreamModesAsync(true, probed -> {
            dismissStreamModesProbeSpinner();
            if (isFinishing() || isDestroyed()) {
                return;
            }
            if (probed == null || probed.getHttpStatusCode() == 0) {
                Toast.makeText(AppView.this, R.string.sl_target_error_discovery, Toast.LENGTH_SHORT).show();
                return;
            }
            if (onReady != null) {
                onReady.run();
            }
        });
    }

    private void dismissStreamModesProbeSpinner() {
        if (streamModesProbeSpinner != null) {
            streamModesProbeSpinner.dismiss();
            streamModesProbeSpinner = null;
        }
    }

    private void clearPendingStreamModesWaiters() {
        synchronized (this) {
            streamModesWaiters.clear();
        }
        dismissStreamModesProbeSpinner();
    }

    private void probeStreamModesAsync(boolean force) {
        probeStreamModesAsync(force, null);
    }

    private void probeStreamModesAsync(boolean force, StreamModesCallback callback) {
        final ComputerDetails host = computer;
        final ComputerManagerService.ComputerManagerBinder binder = managerBinder;
        if (host == null || binder == null
                || host.state != ComputerDetails.State.ONLINE
                || host.pairState != PairingManager.PairState.PAIRED
                || host.activeAddress == null
                || host.nvidiaServer) {
            if (callback != null) {
                runOnUiThread(() -> callback.onComplete(null));
            }
            return;
        }
        long now = android.os.SystemClock.elapsedRealtime();
        synchronized (this) {
            if (callback != null) {
                streamModesWaiters.add(callback);
            }
            if (streamModesProbeInFlight) {
                return;
            }
            if (!force && lastStreamModesProbeMs > 0 && (now - lastStreamModesProbeMs) < STREAM_MODES_PROBE_INTERVAL_MS) {
                if (callback != null) {
                    streamModesWaiters.remove(callback);
                    final StreamModesResponse cached = streamModes;
                    runOnUiThread(() -> callback.onComplete(cached));
                }
                return;
            }
            streamModesProbeInFlight = true;
            lastStreamModesProbeMs = now;
        }
        final Context appContext = getApplicationContext();
        final String targetUuid = host.uuid;
        final ComputerDetails.AddressTuple activeAddress = host.activeAddress;
        final int httpsPort = host.httpsPort;
        final String uniqueId = binder.getUniqueId();
        final java.security.cert.X509Certificate serverCert = host.serverCert;
        new Thread(() -> {
            StreamModesResponse result = null;
            try {
                NvHTTP http = new NvHTTP(
                        appContext,
                        activeAddress,
                        httpsPort,
                        uniqueId,
                        serverCert,
                        PlatformBinding.getCryptoProvider(appContext));
                result = http.getStreamModes();
            } catch (Exception ignored) {
            }
            final List<StreamModesCallback> waiters;
            synchronized (AppView.this) {
                streamModesProbeInFlight = false;
                waiters = new ArrayList<>(streamModesWaiters);
                streamModesWaiters.clear();
            }
            final StreamModesResponse probed = result;
            final boolean hasValidHttp = probed != null && probed.getHttpStatusCode() != 0;
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                if (hasValidHttp && (targetUuid == null || uuidString == null || targetUuid.equalsIgnoreCase(uuidString))) {
                    streamModes = probed;
                    lastRenderSignature = null;
                    renderDetail();
                }
                for (StreamModesCallback waiter : waiters) {
                    waiter.onComplete(hasValidHttp ? probed : null);
                }
            });
        }, "StreamModesProbe").start();
    }

    private void warmupCurrentHostIfTailscale() {
        TailscaleManager ts = TailscaleManager.getInstance(this);
        if (!ts.isEnabled() || !ts.getState().isRunning()) {
            return;
        }
        String ip = null;
        ComputerDetails host = computer;
        if (host != null) {
            if (ts.getHostRoute(host.uuid).isTailscale()
                    || ts.hasTailscaleAssociationForHost(host)
                    || (host.activeAddress != null
                            && TailscaleState.isTailscaleIp(host.activeAddress.address))) {
                ip = ts.resolvePeerIpForComputer(host);
            }
        } else if (uuidString != null && !uuidString.isEmpty()) {
            String persisted = ts.getPersistedTailscaleIp(uuidString);
            if (!persisted.isEmpty()) {
                ip = persisted;
            }
        }
        if (ip != null && !ip.isEmpty()) {
            ts.warmupPeers(Collections.singletonList(ip));
        }

        EasyTierManager et = EasyTierManager.getInstance(this);
        if (et.isEnabled() && et.getState().isConnected()) {
            String etIp = null;
            if (host != null) {
                EasyTierState.Peer matched = et.findMatchingOnlinePeerForHost(host);
                if (matched != null && !matched.ip.isEmpty()) {
                    etIp = matched.ip;
                }
            }
            if ((etIp == null || etIp.isEmpty()) && uuidString != null && !uuidString.isEmpty()) {
                NetworkRouter router = NetworkRouter.getInstance(this);
                MeshRoute.HostBinding binding = router.getBinding(uuidString, EasyTierProvider.PROVIDER_ID);
                if (binding != null && !binding.peerIp.isEmpty()) {
                    etIp = binding.peerIp;
                }
            }
            if (etIp != null && !etIp.isEmpty()) {
                et.warmupPeers(Collections.singletonList(etIp));
            }
        }
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        clearPendingStreamModesWaiters();
        SpinnerDialog.closeDialogs(this);
        Dialog.closeDialogs();
        if (fileTransferManager != null) {
            fileTransferManager.removeListener(this);
        }
        if (managerBinder != null) {
            unbindService(serviceConnection);
        }
    }

    private int dp(float v) {
        return SideLanternTheme.dp(this, v);
    }

    public static class AppObject {
        public final NvApp app;
        public boolean isRunning;
        public boolean isHidden;

        public AppObject(NvApp app) {
            if (app == null) {
                throw new IllegalArgumentException("app must not be null");
            }
            this.app = app;
        }

        @Override
        public String toString() {
            return app.getAppName();
        }
    }
}
