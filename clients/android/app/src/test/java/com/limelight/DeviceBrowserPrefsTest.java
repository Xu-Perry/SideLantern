package com.limelight;

import com.limelight.AppView;
import com.limelight.nvstream.http.StreamModesResponse;
import com.limelight.ui.DeviceBrowserPrefs;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

public class DeviceBrowserPrefsTest {

    @Test
    public void normalizesAndResolvesVirtualSubmode() {
        assertEquals(StreamModesResponse.MODE_EXTEND, DeviceBrowserPrefs.normalizeVirtualSubmode(null));
        assertEquals(StreamModesResponse.MODE_EXTEND, DeviceBrowserPrefs.normalizeVirtualSubmode("primary"));
        assertEquals(StreamModesResponse.MODE_EXTEND, DeviceBrowserPrefs.normalizeVirtualSubmode("extend"));
        assertEquals(StreamModesResponse.MODE_SECONDARY, DeviceBrowserPrefs.normalizeVirtualSubmode("secondary"));

        // Honors secondary when supported
        assertEquals(StreamModesResponse.MODE_SECONDARY,
                DeviceBrowserPrefs.resolveEffectiveVirtualSubmode("secondary", true, true));
        // Falls back to extend when secondary is unsupported
        assertEquals(StreamModesResponse.MODE_EXTEND,
                DeviceBrowserPrefs.resolveEffectiveVirtualSubmode("secondary", true, false));
        // Falls back to secondary when only secondary is supported
        assertEquals(StreamModesResponse.MODE_SECONDARY,
                DeviceBrowserPrefs.resolveEffectiveVirtualSubmode("extend", false, true));
        // Defaults to extend when both available
        assertEquals(StreamModesResponse.MODE_EXTEND,
                DeviceBrowserPrefs.resolveEffectiveVirtualSubmode("extend", true, true));
    }

    @Test
    public void normalizesAppDisplayTarget() {
        assertEquals(DeviceBrowserPrefs.APP_TARGET_AUTO, DeviceBrowserPrefs.normalizeAppDisplayTarget(null));
        assertEquals(DeviceBrowserPrefs.APP_TARGET_AUTO, DeviceBrowserPrefs.normalizeAppDisplayTarget("unknown"));
        assertEquals(DeviceBrowserPrefs.APP_TARGET_AUTO, DeviceBrowserPrefs.normalizeAppDisplayTarget("auto"));
        assertEquals(DeviceBrowserPrefs.APP_TARGET_PRIMARY, DeviceBrowserPrefs.normalizeAppDisplayTarget("primary"));
        assertEquals(DeviceBrowserPrefs.APP_TARGET_EXTEND, DeviceBrowserPrefs.normalizeAppDisplayTarget("extend"));
        assertEquals(DeviceBrowserPrefs.APP_TARGET_SECONDARY, DeviceBrowserPrefs.normalizeAppDisplayTarget("secondary"));
    }

    @Test
    public void resolvesAutoAppLaunchDecision() {
        // Secondary available and primary idle -> 1-tap full-screen virtual display (secondary)
        DeviceBrowserPrefs.AppLaunchDecision d1 = DeviceBrowserPrefs.resolveAppLaunchDecision(
                DeviceBrowserPrefs.APP_TARGET_AUTO, false, true, true, true, false);
        assertEquals(DeviceBrowserPrefs.AppLaunchDecision.Action.LAUNCH, d1.action);
        assertEquals(StreamModesResponse.MODE_SECONDARY, d1.mode);
        assertFalse(d1.resumeAnyRunningSession);

        // Primary active -> confirm shared primary instead of dimming someone else's screen
        DeviceBrowserPrefs.AppLaunchDecision d2 = DeviceBrowserPrefs.resolveAppLaunchDecision(
                DeviceBrowserPrefs.APP_TARGET_AUTO, false, true, true, true, true);
        assertEquals(DeviceBrowserPrefs.AppLaunchDecision.Action.CONFIRM_SHARED_PRIMARY, d2.action);
        assertEquals(StreamModesResponse.MODE_PRIMARY, d2.mode);
        assertTrue(d2.resumeAnyRunningSession);

        // Secondary unavailable and primary idle -> legacy primary launch
        DeviceBrowserPrefs.AppLaunchDecision d3 = DeviceBrowserPrefs.resolveAppLaunchDecision(
                DeviceBrowserPrefs.APP_TARGET_AUTO, false, true, false, true, false);
        assertEquals(DeviceBrowserPrefs.AppLaunchDecision.Action.LAUNCH, d3.action);
        assertEquals(StreamModesResponse.MODE_PRIMARY, d3.mode);
        assertFalse(d3.resumeAnyRunningSession);
    }

    @Test
    public void resolvesExplicitAppDisplayTargetPreferences() {
        // Explicit extend uses extend with resumeAnyRunningSession=true
        DeviceBrowserPrefs.AppLaunchDecision extendDecision = DeviceBrowserPrefs.resolveAppLaunchDecision(
                DeviceBrowserPrefs.APP_TARGET_EXTEND, false, true, true, true, true);
        assertEquals(DeviceBrowserPrefs.AppLaunchDecision.Action.LAUNCH, extendDecision.action);
        assertEquals(StreamModesResponse.MODE_EXTEND, extendDecision.mode);
        assertTrue(extendDecision.resumeAnyRunningSession);

        // Explicit secondary while primary active triggers safety guard
        DeviceBrowserPrefs.AppLaunchDecision secondaryGuard = DeviceBrowserPrefs.resolveAppLaunchDecision(
                DeviceBrowserPrefs.APP_TARGET_SECONDARY, false, true, true, true, true);
        assertEquals(DeviceBrowserPrefs.AppLaunchDecision.Action.GUARD_SECONDARY_WHILE_PRIMARY_ACTIVE,
                secondaryGuard.action);
        assertEquals(StreamModesResponse.MODE_SECONDARY, secondaryGuard.mode);

        // Explicit primary launches primary directly when idle
        DeviceBrowserPrefs.AppLaunchDecision primaryDecision = DeviceBrowserPrefs.resolveAppLaunchDecision(
                DeviceBrowserPrefs.APP_TARGET_PRIMARY, false, true, true, true, false);
        assertEquals(DeviceBrowserPrefs.AppLaunchDecision.Action.LAUNCH, primaryDecision.action);
        assertEquals(StreamModesResponse.MODE_PRIMARY, primaryDecision.mode);
        assertFalse(primaryDecision.resumeAnyRunningSession);

        // Explicit primary MUST confirm shared primary when primaryActive=true (P1-3)
        DeviceBrowserPrefs.AppLaunchDecision primaryActiveDecision = DeviceBrowserPrefs.resolveAppLaunchDecision(
                DeviceBrowserPrefs.APP_TARGET_PRIMARY, false, true, true, true, true);
        assertEquals(DeviceBrowserPrefs.AppLaunchDecision.Action.CONFIRM_SHARED_PRIMARY, primaryActiveDecision.action);
        assertEquals(StreamModesResponse.MODE_PRIMARY, primaryActiveDecision.mode);
        assertTrue(primaryActiveDecision.resumeAnyRunningSession);

        // Explicit primary on desktop with primaryActive=true also confirms shared primary
        DeviceBrowserPrefs.AppLaunchDecision primaryDesktopActive = DeviceBrowserPrefs.resolveAppLaunchDecision(
                DeviceBrowserPrefs.APP_TARGET_PRIMARY, true, true, true, true, true);
        assertEquals(DeviceBrowserPrefs.AppLaunchDecision.Action.CONFIRM_SHARED_PRIMARY, primaryDesktopActive.action);
        assertEquals(StreamModesResponse.MODE_PRIMARY, primaryDesktopActive.mode);
        assertTrue(primaryDesktopActive.resumeAnyRunningSession);

        // Explicit extend on legacy host with primary active asks to confirm shared primary
        DeviceBrowserPrefs.AppLaunchDecision extendFallback = DeviceBrowserPrefs.resolveAppLaunchDecision(
                DeviceBrowserPrefs.APP_TARGET_EXTEND, false, false, false, false, true);
        assertEquals(DeviceBrowserPrefs.AppLaunchDecision.Action.CONFIRM_SHARED_PRIMARY, extendFallback.action);
        assertEquals(StreamModesResponse.MODE_PRIMARY, extendFallback.mode);
        assertTrue(extendFallback.resumeAnyRunningSession);
    }

    @Test
    public void determinesVirtualDisplayHeroVisibilityWithFallback() {
        assertFalse(DeviceBrowserPrefs.shouldShowVirtualDisplayHero(true, null));
        assertTrue(DeviceBrowserPrefs.shouldShowVirtualDisplayHero(false, null));
        assertTrue(DeviceBrowserPrefs.shouldShowVirtualDisplayHero(false, new StreamModesResponse(0, null)));
        assertFalse(DeviceBrowserPrefs.shouldShowVirtualDisplayHero(false, new StreamModesResponse(404, "")));
        assertFalse(DeviceBrowserPrefs.shouldShowVirtualDisplayHero(false, new StreamModesResponse(501, "")));
        assertFalse(DeviceBrowserPrefs.shouldShowVirtualDisplayHero(false, new StreamModesResponse(200, "<bad/>")));

        String primaryOnlyXml =
                "<root status_code=\"200\" version=\"1\">"
                        + "<mode id=\"primary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"secondary\" available=\"0\" reason=\"secondary_display_unavailable\"/>"
                        + "<mode id=\"extend\" available=\"0\" reason=\"unsupported_platform\"/>"
                        + "</root>";
        assertFalse(DeviceBrowserPrefs.shouldShowVirtualDisplayHero(
                false, new StreamModesResponse(200, primaryOnlyXml)));

        String extendOnlyXml =
                "<root status_code=\"200\" version=\"1\">"
                        + "<mode id=\"primary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"secondary\" available=\"0\" reason=\"secondary_display_unavailable\"/>"
                        + "<mode id=\"extend\" available=\"1\" reason=\"\"/>"
                        + "</root>";
        assertTrue(DeviceBrowserPrefs.shouldShowVirtualDisplayHero(
                false, new StreamModesResponse(200, extendOnlyXml)));
    }

    @Test
    public void formatsPrimaryViewerSummaryCsv() {
        assertEquals("", DeviceBrowserPrefs.formatViewerSummary(null));
        assertEquals("", DeviceBrowserPrefs.formatViewerSummary("  , , "));
        assertEquals("iPhone, MacBook", DeviceBrowserPrefs.formatViewerSummary("iPhone,MacBook"));
        assertEquals("iPhone, iPad, MacBook", DeviceBrowserPrefs.formatViewerSummary(" iPhone , , iPad,MacBook "));
    }

    @Test
    public void refreshesStreamModesOnTransitionsAndRunningAppChanges() {
        // Offline / unpaired never probes
        assertFalse(AppView.shouldRefreshStreamModes(false, false, false, 0, 0));
        assertFalse(AppView.shouldForceStreamModesRefresh(false, true, 0, 0));

        // Transition back online/paired forces immediate refresh even if streamModes exists
        assertTrue(AppView.shouldForceStreamModesRefresh(true, false, 10, 10));
        assertTrue(AppView.shouldRefreshStreamModes(true, false, true, 10, 10));

        // Running game change while online/paired forces immediate refresh even with cached streamModes
        assertTrue(AppView.shouldForceStreamModesRefresh(true, true, 42, 0));
        assertTrue(AppView.shouldRefreshStreamModes(true, true, true, 42, 0));
        assertTrue(AppView.shouldForceStreamModesRefresh(true, true, 0, 42));

        // Missing streamModes triggers refresh
        assertTrue(AppView.shouldRefreshStreamModes(true, true, false, 0, 0));

        // Steady state does not force-bypass throttle (periodic poll still refreshes with force=false)
        assertFalse(AppView.shouldForceStreamModesRefresh(true, true, 42, 42));
        assertFalse(AppView.shouldRefreshStreamModes(true, true, true, 42, 42));
    }
}
