package com.limelight;

import com.limelight.nvstream.http.StreamModesResponse;
import com.limelight.ui.DeviceBrowserPrefs;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

public class DeviceBrowserPrefsTest {

    @Test
    public void normalizesAndResolvesUnifiedDisplayMode() {
        assertEquals(StreamModesResponse.MODE_EXTEND, DeviceBrowserPrefs.normalizeDisplayMode(null));
        assertEquals(StreamModesResponse.MODE_EXTEND, DeviceBrowserPrefs.normalizeDisplayMode("unknown"));
        assertEquals(StreamModesResponse.MODE_EXTEND, DeviceBrowserPrefs.normalizeDisplayMode("extend"));
        assertEquals(StreamModesResponse.MODE_SECONDARY, DeviceBrowserPrefs.normalizeDisplayMode("secondary"));
        assertEquals(StreamModesResponse.MODE_PRIMARY, DeviceBrowserPrefs.normalizeDisplayMode("primary"));

        // Legacy / primary-only host always forces primary
        assertEquals(StreamModesResponse.MODE_PRIMARY,
                DeviceBrowserPrefs.resolveEffectiveDisplayMode("extend", false, false));
        assertEquals(StreamModesResponse.MODE_PRIMARY,
                DeviceBrowserPrefs.resolveEffectiveDisplayMode("secondary", false, false));

        // Honors each supported mode when available
        assertEquals(StreamModesResponse.MODE_EXTEND,
                DeviceBrowserPrefs.resolveEffectiveDisplayMode("extend", true, true));
        assertEquals(StreamModesResponse.MODE_SECONDARY,
                DeviceBrowserPrefs.resolveEffectiveDisplayMode("secondary", true, true));
        assertEquals(StreamModesResponse.MODE_PRIMARY,
                DeviceBrowserPrefs.resolveEffectiveDisplayMode("primary", true, true));
        assertEquals(StreamModesResponse.MODE_PRIMARY,
                DeviceBrowserPrefs.resolveEffectiveDisplayMode("primary", true, false));

        // Graceful fallbacks when preferred virtual mode is unavailable
        assertEquals(StreamModesResponse.MODE_EXTEND,
                DeviceBrowserPrefs.resolveEffectiveDisplayMode("secondary", true, false));
        assertEquals(StreamModesResponse.MODE_SECONDARY,
                DeviceBrowserPrefs.resolveEffectiveDisplayMode("extend", false, true));
    }

    @Test
    public void resolvesUnifiedStreamLaunchDecisionForDesktopAndApps() {
        // Selected extend: 0-popup instant launch even when primaryActive AND/OR secondaryActive
        for (boolean isDesktop : new boolean[]{true, false}) {
            DeviceBrowserPrefs.StreamLaunchDecision extendIdle = DeviceBrowserPrefs.resolveStreamLaunchDecision(
                    StreamModesResponse.MODE_EXTEND, isDesktop, true, true, true, false, false);
            assertEquals(DeviceBrowserPrefs.StreamLaunchDecision.Action.LAUNCH, extendIdle.action);
            assertEquals(StreamModesResponse.MODE_EXTEND, extendIdle.mode);
            assertTrue(extendIdle.resumeAnyRunningSession);

            DeviceBrowserPrefs.StreamLaunchDecision extendBothActive = DeviceBrowserPrefs.resolveStreamLaunchDecision(
                    StreamModesResponse.MODE_EXTEND, isDesktop, true, true, true, true, true);
            assertEquals(DeviceBrowserPrefs.StreamLaunchDecision.Action.LAUNCH, extendBothActive.action);
            assertEquals(StreamModesResponse.MODE_EXTEND, extendBothActive.mode);
            assertTrue(extendBothActive.resumeAnyRunningSession);
        }

        // Selected secondary: 0-popup when idle, 3-choice conflict when secondaryActive && !primaryActive,
        // cross-mode guard when primaryActive
        DeviceBrowserPrefs.StreamLaunchDecision secAppIdle = DeviceBrowserPrefs.resolveStreamLaunchDecision(
                StreamModesResponse.MODE_SECONDARY, false, true, true, true, false, false);
        assertEquals(DeviceBrowserPrefs.StreamLaunchDecision.Action.LAUNCH, secAppIdle.action);
        assertEquals(StreamModesResponse.MODE_SECONDARY, secAppIdle.mode);
        assertFalse(secAppIdle.resumeAnyRunningSession);

        DeviceBrowserPrefs.StreamLaunchDecision secDesktopIdle = DeviceBrowserPrefs.resolveStreamLaunchDecision(
                StreamModesResponse.MODE_SECONDARY, true, true, true, true, false, false);
        assertEquals(DeviceBrowserPrefs.StreamLaunchDecision.Action.LAUNCH, secDesktopIdle.action);
        assertEquals(StreamModesResponse.MODE_SECONDARY, secDesktopIdle.mode);
        assertTrue(secDesktopIdle.resumeAnyRunningSession);

        DeviceBrowserPrefs.StreamLaunchDecision secSharedActive = DeviceBrowserPrefs.resolveStreamLaunchDecision(
                StreamModesResponse.MODE_SECONDARY, false, true, true, true, false, true);
        assertEquals(DeviceBrowserPrefs.StreamLaunchDecision.Action.SECONDARY_CONFLICT, secSharedActive.action);
        assertEquals(StreamModesResponse.MODE_SECONDARY, secSharedActive.mode);
        assertTrue(secSharedActive.resumeAnyRunningSession);

        DeviceBrowserPrefs.StreamLaunchDecision secPrimaryActive = DeviceBrowserPrefs.resolveStreamLaunchDecision(
                StreamModesResponse.MODE_SECONDARY, false, true, true, true, true, false);
        assertEquals(DeviceBrowserPrefs.StreamLaunchDecision.Action.GUARD_SECONDARY_WHILE_PRIMARY_ACTIVE,
                secPrimaryActive.action);
        assertEquals(StreamModesResponse.MODE_SECONDARY, secPrimaryActive.mode);
        assertTrue(secPrimaryActive.resumeAnyRunningSession);

        // Selected primary: 0-popup when idle, 3-choice conflict when primaryActive,
        // symmetric cross-mode guard when secondaryActive && !primaryActive
        DeviceBrowserPrefs.StreamLaunchDecision primAppIdle = DeviceBrowserPrefs.resolveStreamLaunchDecision(
                StreamModesResponse.MODE_PRIMARY, false, true, true, true, false, false);
        assertEquals(DeviceBrowserPrefs.StreamLaunchDecision.Action.LAUNCH, primAppIdle.action);
        assertEquals(StreamModesResponse.MODE_PRIMARY, primAppIdle.mode);
        assertFalse(primAppIdle.resumeAnyRunningSession);

        DeviceBrowserPrefs.StreamLaunchDecision primAppActive = DeviceBrowserPrefs.resolveStreamLaunchDecision(
                StreamModesResponse.MODE_PRIMARY, false, true, true, true, true, false);
        assertEquals(DeviceBrowserPrefs.StreamLaunchDecision.Action.PRIMARY_CONFLICT, primAppActive.action);
        assertEquals(StreamModesResponse.MODE_PRIMARY, primAppActive.mode);
        assertTrue(primAppActive.resumeAnyRunningSession);

        DeviceBrowserPrefs.StreamLaunchDecision primDesktopActive = DeviceBrowserPrefs.resolveStreamLaunchDecision(
                StreamModesResponse.MODE_PRIMARY, true, true, true, true, true, false);
        assertEquals(DeviceBrowserPrefs.StreamLaunchDecision.Action.PRIMARY_CONFLICT, primDesktopActive.action);
        assertEquals(StreamModesResponse.MODE_PRIMARY, primDesktopActive.mode);
        assertTrue(primDesktopActive.resumeAnyRunningSession);

        DeviceBrowserPrefs.StreamLaunchDecision primBlockedBySecondary = DeviceBrowserPrefs.resolveStreamLaunchDecision(
                StreamModesResponse.MODE_PRIMARY, true, true, true, true, false, true);
        assertEquals(DeviceBrowserPrefs.StreamLaunchDecision.Action.GUARD_PRIMARY_WHILE_SECONDARY_ACTIVE,
                primBlockedBySecondary.action);
        assertEquals(StreamModesResponse.MODE_PRIMARY, primBlockedBySecondary.mode);
        assertTrue(primBlockedBySecondary.resumeAnyRunningSession);

        // Unconfirmed / legacy host forces primary and still respects active guards
        DeviceBrowserPrefs.StreamLaunchDecision legacyIdle = DeviceBrowserPrefs.resolveStreamLaunchDecision(
                StreamModesResponse.MODE_EXTEND, false, false, false, false, false, false);
        assertEquals(DeviceBrowserPrefs.StreamLaunchDecision.Action.LAUNCH, legacyIdle.action);
        assertEquals(StreamModesResponse.MODE_PRIMARY, legacyIdle.mode);
        assertFalse(legacyIdle.resumeAnyRunningSession);

        DeviceBrowserPrefs.StreamLaunchDecision legacyActive = DeviceBrowserPrefs.resolveStreamLaunchDecision(
                StreamModesResponse.MODE_EXTEND, false, false, false, false, true, false);
        assertEquals(DeviceBrowserPrefs.StreamLaunchDecision.Action.PRIMARY_CONFLICT, legacyActive.action);
        assertEquals(StreamModesResponse.MODE_PRIMARY, legacyActive.mode);
        assertTrue(legacyActive.resumeAnyRunningSession);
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
