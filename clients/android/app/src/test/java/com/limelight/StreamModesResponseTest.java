package com.limelight;

import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.nvstream.http.StreamModesResponse;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

public class StreamModesResponseTest {

    private static final String VALID_XML =
            "<root status_code=\"200\" version=\"1\" manual_video_version=\"1\">"
                    + "<mode id=\"primary\" available=\"1\" reason=\"\"/>"
                    + "<mode id=\"secondary\" available=\"0\" reason=\"secondary_display_unavailable\"/>"
                    + "<mode id=\"extend\" available=\"1\" reason=\"\"/>"
                    + "</root>";

    @Test
    public void parsesValidV1AndManualVideoVersion() {
        StreamModesResponse resp = new StreamModesResponse(200, VALID_XML);
        assertTrue(resp.supportsDisplayModes());
        assertTrue(resp.supportsManualVideo());
        assertFalse(resp.supportsClipboardSync());
        assertFalse(resp.isClipboardSyncEnabled());
        assertFalse(resp.isLegacyHost());

        assertTrue(resp.isModeAvailable(StreamModesResponse.MODE_PRIMARY));
        assertEquals("", resp.reasonForMode(StreamModesResponse.MODE_PRIMARY));

        assertFalse(resp.isModeAvailable(StreamModesResponse.MODE_SECONDARY));
        assertEquals("secondary_display_unavailable", resp.reasonForMode(StreamModesResponse.MODE_SECONDARY));

        assertTrue(resp.isModeAvailable(StreamModesResponse.MODE_EXTEND));
    }

    @Test
    public void rejectsMissingOrDuplicateModesOrBadAttributes() {
        String missingExtend =
                "<root status_code=\"200\" version=\"1\">"
                        + "<mode id=\"primary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"secondary\" available=\"1\" reason=\"\"/>"
                        + "</root>";
        assertFalse(new StreamModesResponse(200, missingExtend).supportsDisplayModes());

        String duplicatePrimary =
                "<root status_code=\"200\" version=\"1\">"
                        + "<mode id=\"primary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"primary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"secondary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"extend\" available=\"1\" reason=\"\"/>"
                        + "</root>";
        assertFalse(new StreamModesResponse(200, duplicatePrimary).supportsDisplayModes());

        String availableWithNonEmptyReason =
                "<root status_code=\"200\" version=\"1\">"
                        + "<mode id=\"primary\" available=\"1\" reason=\"unexpected\"/>"
                        + "<mode id=\"secondary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"extend\" available=\"1\" reason=\"\"/>"
                        + "</root>";
        assertFalse(new StreamModesResponse(200, availableWithNonEmptyReason).supportsDisplayModes());

        String unsupportedVersion =
                "<root status_code=\"200\" version=\"2\">"
                        + "<mode id=\"primary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"secondary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"extend\" available=\"1\" reason=\"\"/>"
                        + "</root>";
        assertFalse(new StreamModesResponse(200, unsupportedVersion).supportsDisplayModes());
    }

    @Test
    public void identifiesLegacy404And501Only() {
        assertTrue(new StreamModesResponse(404, "").isLegacyHost());
        assertTrue(new StreamModesResponse(501, "").isLegacyHost());
        assertTrue(new StreamModesResponse(200, "<root status_code=\"404\"/>").isLegacyHost());
        assertFalse(new StreamModesResponse(500, "").isLegacyHost());
        assertFalse(new StreamModesResponse(401, "").isLegacyHost());
    }

    @Test
    public void mapsAllFailureReasonsToDistinctResources() {
        assertEquals(R.string.sl_target_error_unknown_mode,
                StreamModesResponse.getFailureMessageResId("unknown_mode"));
        assertEquals(R.string.sl_target_error_capture_busy,
                StreamModesResponse.getFailureMessageResId("capture_busy"));
        assertEquals(R.string.sl_target_error_primary_display_unavailable,
                StreamModesResponse.getFailureMessageResId("primary_display_unavailable"));
        assertEquals(R.string.sl_target_error_secondary_display_unavailable,
                StreamModesResponse.getFailureMessageResId("secondary_display_unavailable"));
        assertEquals(R.string.sl_target_error_other_displays_active,
                StreamModesResponse.getFailureMessageResId("other_displays_active"));
        assertEquals(R.string.sl_target_error_display_preparation_failed,
                StreamModesResponse.getFailureMessageResId("display_preparation_failed"));
        assertEquals(R.string.sl_target_error_unsupported_platform,
                StreamModesResponse.getFailureMessageResId("unsupported_platform"));
        assertEquals(R.string.sl_target_error_unavailable,
                StreamModesResponse.getFailureMessageResId("something_else"));
    }

    @Test
    public void parsesClipboardCapabilityAttributes() {
        String enabledXml =
                "<root status_code=\"200\" version=\"1\" manual_video_version=\"1\""
                        + " clipboard_version=\"1\" clipboard_enabled=\"1\">"
                        + "<mode id=\"primary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"secondary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"extend\" available=\"1\" reason=\"\"/>"
                        + "</root>";
        StreamModesResponse enabledResp = new StreamModesResponse(200, enabledXml);
        assertTrue(enabledResp.supportsClipboardSync());
        assertTrue(enabledResp.isClipboardSyncEnabled());

        String disabledXml =
                "<root status_code=\"200\" version=\"1\" clipboard_version=\"1\" clipboard_enabled=\"0\">"
                        + "<mode id=\"primary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"secondary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"extend\" available=\"1\" reason=\"\"/>"
                        + "</root>";
        StreamModesResponse disabledResp = new StreamModesResponse(200, disabledXml);
        assertTrue(disabledResp.supportsClipboardSync());
        assertFalse(disabledResp.isClipboardSyncEnabled());
        assertFalse(disabledResp.supportsMicForwarding());
    }

    @Test
    public void parsesMicForwardingCapabilityAttributes() {
        String micReadyXml =
                "<root status_code=\"200\" version=\"1\" mic_version=\"1\""
                        + " mic_enabled=\"1\" mic_driver_ready=\"1\" mic_auto_trigger=\"1\">"
                        + "<mode id=\"primary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"secondary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"extend\" available=\"1\" reason=\"\"/>"
                        + "</root>";
        StreamModesResponse readyResp = new StreamModesResponse(200, micReadyXml);
        assertTrue(readyResp.supportsMicForwarding());
        assertEquals(1, readyResp.getMicVersion());
        assertTrue(readyResp.isMicEnabled());
        assertTrue(readyResp.isMicDriverReady());
        assertTrue(readyResp.isMicAutoTriggerSupported());

        String micDisabledDriverMissingXml =
                "<root status_code=\"200\" version=\"1\" mic_version=\"1\""
                        + " mic_enabled=\"0\" mic_driver_ready=\"0\" mic_auto_trigger=\"0\">"
                        + "<mode id=\"primary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"secondary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"extend\" available=\"1\" reason=\"\"/>"
                        + "</root>";
        StreamModesResponse disabledResp = new StreamModesResponse(200, micDisabledDriverMissingXml);
        assertTrue(disabledResp.supportsMicForwarding());
        assertFalse(disabledResp.isMicEnabled());
        assertFalse(disabledResp.isMicDriverReady());
        assertFalse(disabledResp.isMicAutoTriggerSupported());

        String unsupportedMicVersionXml =
                "<root status_code=\"200\" version=\"1\" mic_version=\"2\""
                        + " mic_enabled=\"1\" mic_driver_ready=\"1\" mic_auto_trigger=\"1\">"
                        + "<mode id=\"primary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"secondary\" available=\"1\" reason=\"\"/>"
                        + "<mode id=\"extend\" available=\"1\" reason=\"\"/>"
                        + "</root>";
        StreamModesResponse v2Resp = new StreamModesResponse(200, unsupportedMicVersionXml);
        assertEquals(2, v2Resp.getMicVersion());
        assertFalse(v2Resp.supportsMicForwarding());
        assertFalse(v2Resp.isMicEnabled());
    }

    @Test
    public void parsesMultiVirtualDisplayAndPerModeMetadataAttributes() {
        String multiXml =
                "<root status_code=\"200\" version=\"1\" manual_video_version=\"1\""
                        + " multi_virtual_display=\"1\" active_sessions=\"3\""
                        + " primary_active=\"1\" primary_viewers=\"iPhone,MacBook\""
                        + " secondary_active=\"1\" secondary_viewers=\"iPad,Pixel\">"
                        + "<mode id=\"primary\" available=\"1\" reason=\"\" is_virtual=\"0\" width=\"3840\" height=\"2160\"/>"
                        + "<mode id=\"secondary\" available=\"1\" reason=\"\" is_virtual=\"1\" width=\"2400\" height=\"1080\"/>"
                        + "<mode id=\"extend\" available=\"1\" reason=\"\" is_virtual=\"1\" width=\"2560\" height=\"1600\"/>"
                        + "</root>";
        StreamModesResponse resp = new StreamModesResponse(200, multiXml);
        assertTrue(resp.supportsDisplayModes());
        assertTrue(resp.supportsAnyVirtualDisplay());
        assertTrue(resp.isMultiVirtualDisplay());
        assertEquals(3, resp.getActiveSessions());
        assertTrue(resp.isPrimaryActive());
        assertEquals("iPhone,MacBook", resp.getPrimaryViewers());
        assertTrue(resp.isSecondaryActive());
        assertEquals("iPad,Pixel", resp.getSecondaryViewers());
        assertTrue(resp.hasAnyActiveSession());

        assertFalse(resp.isModeVirtual(StreamModesResponse.MODE_PRIMARY));
        assertEquals(3840, resp.getModeWidth(StreamModesResponse.MODE_PRIMARY));
        assertEquals(2160, resp.getModeHeight(StreamModesResponse.MODE_PRIMARY));

        assertTrue(resp.isModeVirtual(StreamModesResponse.MODE_SECONDARY));
        assertEquals(2400, resp.getModeWidth(StreamModesResponse.MODE_SECONDARY));
        assertEquals(1080, resp.getModeHeight(StreamModesResponse.MODE_SECONDARY));

        assertTrue(resp.isModeVirtual(StreamModesResponse.MODE_EXTEND));
        assertEquals(2560, resp.getModeWidth(StreamModesResponse.MODE_EXTEND));
        assertEquals(1600, resp.getModeHeight(StreamModesResponse.MODE_EXTEND));
    }

    @Test
    public void defaultsOptionalMultiDisplayAttributesForLegacyV1Host() {
        String legacyV1Xml =
                "<root status_code=\"200\" version=\"1\" active_sessions=\"-2\">"
                        + "<mode id=\"primary\" available=\"1\" reason=\"\" width=\"bad\" height=\"-5\"/>"
                        + "<mode id=\"secondary\" available=\"0\" reason=\"secondary_display_unavailable\"/>"
                        + "<mode id=\"extend\" available=\"0\" reason=\"unsupported_platform\"/>"
                        + "</root>";
        StreamModesResponse resp = new StreamModesResponse(200, legacyV1Xml);
        assertTrue(resp.supportsDisplayModes());
        assertFalse(resp.supportsAnyVirtualDisplay());
        assertFalse(resp.isMultiVirtualDisplay());
        assertEquals(0, resp.getActiveSessions());
        assertFalse(resp.isPrimaryActive());
        assertEquals("", resp.getPrimaryViewers());
        assertFalse(resp.isSecondaryActive());
        assertEquals("", resp.getSecondaryViewers());
        assertFalse(resp.hasAnyActiveSession());
        assertFalse(resp.isModeVirtual(StreamModesResponse.MODE_PRIMARY));
        assertEquals(0, resp.getModeWidth(StreamModesResponse.MODE_PRIMARY));
        assertEquals(0, resp.getModeHeight(StreamModesResponse.MODE_PRIMARY));

        // 404/501 legacy hosts return safe defaults
        StreamModesResponse legacy404 = new StreamModesResponse(404, "");
        assertFalse(legacy404.supportsAnyVirtualDisplay());
        assertFalse(legacy404.isMultiVirtualDisplay());
        assertEquals(0, legacy404.getActiveSessions());
        assertFalse(legacy404.isPrimaryActive());
        assertEquals("", legacy404.getPrimaryViewers());
        assertFalse(legacy404.isSecondaryActive());
        assertEquals("", legacy404.getSecondaryViewers());
        assertFalse(legacy404.hasAnyActiveSession());
    }

    @Test
    public void normalizesJoinPolicyAndBuildsLaunchQueryParams() {
        assertEquals("join", StreamModesResponse.normalizeJoinPolicy("join"));
        assertEquals("join", StreamModesResponse.normalizeJoinPolicy(" join "));
        assertEquals("takeover", StreamModesResponse.normalizeJoinPolicy("takeover"));
        assertNull(StreamModesResponse.normalizeJoinPolicy(null));
        assertNull(StreamModesResponse.normalizeJoinPolicy(""));
        assertNull(StreamModesResponse.normalizeJoinPolicy("replace"));

        // P2-1: one-shot takeover downgrades to join after initial session starts
        assertEquals("join", StreamModesResponse.downgradeJoinPolicyAfterStart("takeover"));
        assertEquals("join", StreamModesResponse.downgradeJoinPolicyAfterStart(" takeover "));
        assertEquals("join", StreamModesResponse.downgradeJoinPolicyAfterStart("join"));
        assertNull(StreamModesResponse.downgradeJoinPolicyAfterStart(null));
        assertNull(StreamModesResponse.downgradeJoinPolicyAfterStart("invalid"));

        StringBuilder q1 = new StringBuilder("appid=1");
        NvHTTP.appendSideLanternLaunchQueryParams(q1, "primary", "join", true);
        assertEquals("appid=1&sidelantern_mode=primary&sidelantern_join_policy=join&sidelantern_manual_video=1",
                q1.toString());

        StringBuilder q2 = new StringBuilder("appid=1");
        NvHTTP.appendSideLanternLaunchQueryParams(q2, "extend", null, false);
        assertEquals("appid=1&sidelantern_mode=extend", q2.toString());

        StringBuilder q3 = new StringBuilder("appid=1");
        NvHTTP.appendSideLanternLaunchQueryParams(q3, "primary", "invalid", false);
        assertEquals("appid=1&sidelantern_mode=primary", q3.toString());

        StringBuilder q4 = new StringBuilder("appid=1");
        NvHTTP.appendSideLanternLaunchQueryParams(q4, "secondary", "takeover", true);
        assertEquals("appid=1&sidelantern_mode=secondary&sidelantern_join_policy=takeover&sidelantern_manual_video=1",
                q4.toString());
    }

    @Test
    public void resumesExistingSessionWithoutCancelForMultiVirtualExtendAndJoinPolicy() {
        // Same app resumes
        assertTrue(NvConnection.shouldResumeExistingSession(10, 10, false, false, "primary", null));
        // Explicit resumeAnyRunningSession resumes
        assertTrue(NvConnection.shouldResumeExistingSession(10, 20, true, false, "primary", null));
        // Extend on multiVirtualDisplay host MUST resume and never cancel another session
        assertTrue(NvConnection.shouldResumeExistingSession(10, 20, false, true, "extend", null));
        // Extend on non-multiVirtualDisplay host without resumeAny keeps legacy cancel behavior
        assertFalse(NvConnection.shouldResumeExistingSession(10, 20, false, false, "extend", null));
        // Primary with join or takeover policy resumes without cancelling
        assertTrue(NvConnection.shouldResumeExistingSession(10, 20, false, true, "primary", "join"));
        assertTrue(NvConnection.shouldResumeExistingSession(10, 20, false, false, "primary", "takeover"));
        // Secondary with join/takeover policy or on multiVirtualDisplay host resumes without cancelling
        assertTrue(NvConnection.shouldResumeExistingSession(10, 20, false, false, "secondary", "join"));
        assertTrue(NvConnection.shouldResumeExistingSession(10, 20, false, false, "secondary", "takeover"));
        assertTrue(NvConnection.shouldResumeExistingSession(10, 20, false, true, "secondary", null));
        assertFalse(NvConnection.shouldResumeExistingSession(10, 20, false, false, "secondary", null));
        // Primary without join policy or resumeAny keeps legacy cancel behavior
        assertFalse(NvConnection.shouldResumeExistingSession(10, 20, false, true, "primary", null));
    }
}
