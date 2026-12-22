package com.limelight;

import com.limelight.binding.input.touch.TrackpadPreferences;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.LimelightCryptoProvider;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.preferences.PreferenceConfiguration;
import com.limelight.preferences.StreamSettings;
import com.limelight.ui.StreamSidebarOverlay;

import org.junit.Test;

import java.security.PrivateKey;
import java.security.cert.X509Certificate;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

public class TrackpadPreferencesAndPolicyTest {

    private static final class DummyCryptoProvider implements LimelightCryptoProvider {
        @Override public X509Certificate getClientCertificate() { return null; }
        @Override public PrivateKey getClientPrivateKey() { return null; }
        @Override public byte[] getPemEncodedClientCertificate() { return new byte[0]; }
        @Override public String encodeBase64String(byte[] data) { return ""; }
    }

    private static String buildServerInfoXml(String hostPlatform, String threeFingerDrag, String naturalScroll) {
        StringBuilder sb = new StringBuilder();
        sb.append("<root status_code=\"200\">");
        sb.append("<hostname>TestHost</hostname>");
        sb.append("<uniqueid>01234567-89ab-cdef-0123-456789abcdef</uniqueid>");
        sb.append("<HttpsPort>47984</HttpsPort>");
        sb.append("<LocalIP>192.168.1.10</LocalIP>");
        sb.append("<PairStatus>1</PairStatus>");
        sb.append("<currentgame>0</currentgame>");
        sb.append("<state>SUNSHINE_SERVER_FREE</state>");
        if (hostPlatform != null) {
            sb.append("<HostPlatform>").append(hostPlatform).append("</HostPlatform>");
        }
        if (threeFingerDrag != null) {
            sb.append("<HostTrackpadThreeFingerDrag>").append(threeFingerDrag).append("</HostTrackpadThreeFingerDrag>");
        }
        if (naturalScroll != null) {
            sb.append("<HostNaturalScroll>").append(naturalScroll).append("</HostNaturalScroll>");
        }
        sb.append("</root>");
        return sb.toString();
    }

    @Test
    public void nvHttpParsesOptionalHostTrackpadPreferencesAndDistinguishesOlderHosts() throws Exception {
        NvHTTP http = new NvHTTP(
                new ComputerDetails.AddressTuple("192.168.1.10", 47989),
                47984, "test", null, new DummyCryptoProvider());

        ComputerDetails macAdvertised = http.getComputerDetails(buildServerInfoXml("macOS", "1", "1"));
        assertEquals("macos", macAdvertised.hostPlatform);
        assertEquals(Boolean.TRUE, macAdvertised.hostTrackpadThreeFingerDrag);
        assertEquals(Boolean.TRUE, macAdvertised.hostNaturalScroll);

        ComputerDetails winAdvertised = http.getComputerDetails(buildServerInfoXml("Windows", "0", "0"));
        assertEquals("windows", winAdvertised.hostPlatform);
        assertEquals(Boolean.FALSE, winAdvertised.hostTrackpadThreeFingerDrag);
        assertEquals(Boolean.FALSE, winAdvertised.hostNaturalScroll);

        ComputerDetails olderHost = http.getComputerDetails(buildServerInfoXml("macos", null, null));
        assertEquals("macos", olderHost.hostPlatform);
        assertNull("Older host without HostTrackpadThreeFingerDrag must remain null",
                olderHost.hostTrackpadThreeFingerDrag);
        assertNull("Older host without HostNaturalScroll must remain null",
                olderHost.hostNaturalScroll);

        // ComputerDetails.update preserves previously known advertised values when later details omit them
        ComputerDetails merged = new ComputerDetails(macAdvertised);
        merged.update(olderHost);
        assertEquals(Boolean.TRUE, merged.hostTrackpadThreeFingerDrag);
        assertEquals(Boolean.TRUE, merged.hostNaturalScroll);
    }

    @Test
    public void hostPreferenceResolutionFollowsHostDefaultsAndRespectsManualOverrides() {
        // 1. Natural scroll: follow_host with advertised values
        assertTrue(TrackpadPreferences.resolveNaturalScroll(TrackpadPreferences.SCROLL_FOLLOW_HOST, "macos", Boolean.TRUE));
        assertFalse(TrackpadPreferences.resolveNaturalScroll(TrackpadPreferences.SCROLL_FOLLOW_HOST, "macos", Boolean.FALSE));
        assertTrue(TrackpadPreferences.resolveNaturalScroll(TrackpadPreferences.SCROLL_FOLLOW_HOST, "windows", Boolean.TRUE));
        assertFalse(TrackpadPreferences.resolveNaturalScroll(TrackpadPreferences.SCROLL_FOLLOW_HOST, "windows", Boolean.FALSE));

        // 2. Natural scroll: follow_host with older host (null advertised tag) -> macOS=true, Windows=false
        assertTrue(TrackpadPreferences.resolveNaturalScroll(TrackpadPreferences.SCROLL_FOLLOW_HOST, "macos", null));
        assertFalse(TrackpadPreferences.resolveNaturalScroll(TrackpadPreferences.SCROLL_FOLLOW_HOST, "windows", null));
        assertFalse(TrackpadPreferences.resolveNaturalScroll(TrackpadPreferences.SCROLL_FOLLOW_HOST, null, null));

        // 3. Natural scroll: manual overrides always win regardless of host
        assertTrue(TrackpadPreferences.resolveNaturalScroll(TrackpadPreferences.SCROLL_NATURAL, "windows", Boolean.FALSE));
        assertFalse(TrackpadPreferences.resolveNaturalScroll(TrackpadPreferences.SCROLL_TRADITIONAL, "macos", Boolean.TRUE));

        // 4. Three-finger mode: follow_host with advertised values
        assertTrue(TrackpadPreferences.resolveThreeFingerDrag(TrackpadPreferences.THREE_FINGER_FOLLOW_HOST, "macos", Boolean.TRUE));
        assertFalse(TrackpadPreferences.resolveThreeFingerDrag(TrackpadPreferences.THREE_FINGER_FOLLOW_HOST, "macos", Boolean.FALSE));
        assertTrue(TrackpadPreferences.resolveThreeFingerDrag(TrackpadPreferences.THREE_FINGER_FOLLOW_HOST, "windows", Boolean.TRUE));
        assertFalse(TrackpadPreferences.resolveThreeFingerDrag(TrackpadPreferences.THREE_FINGER_FOLLOW_HOST, "windows", Boolean.FALSE));

        // 5. Three-finger mode: follow_host with older host (null) -> false on both macOS and Windows
        assertFalse(TrackpadPreferences.resolveThreeFingerDrag(TrackpadPreferences.THREE_FINGER_FOLLOW_HOST, "macos", null));
        assertFalse(TrackpadPreferences.resolveThreeFingerDrag(TrackpadPreferences.THREE_FINGER_FOLLOW_HOST, "windows", null));

        // 6. Three-finger mode: manual overrides always win
        assertTrue(TrackpadPreferences.resolveThreeFingerDrag(TrackpadPreferences.THREE_FINGER_DRAG, "windows", Boolean.FALSE));
        assertFalse(TrackpadPreferences.resolveThreeFingerDrag(TrackpadPreferences.THREE_FINGER_SYSTEM_GESTURES, "macos", Boolean.TRUE));
    }

    @Test
    public void macOsSidebarHidesNativeMultiTouchWhileWindowsAndUnknownHostsShowIt() {
        assertArrayEquals(
                new int[]{
                        PreferenceConfiguration.TOUCH_MODE_TRACKPAD,
                        PreferenceConfiguration.TOUCH_MODE_TOUCHSCREEN
                },
                StreamSidebarOverlay.getVisibleTouchModes("macos"));
        assertArrayEquals(
                new int[]{
                        PreferenceConfiguration.TOUCH_MODE_TRACKPAD,
                        PreferenceConfiguration.TOUCH_MODE_TOUCHSCREEN
                },
                StreamSidebarOverlay.getVisibleTouchModes("macOS"));
        assertFalse(TrackpadPreferences.isNativeMultiTouchSelectableForHost("macos"));

        assertArrayEquals(
                new int[]{
                        PreferenceConfiguration.TOUCH_MODE_TRACKPAD,
                        PreferenceConfiguration.TOUCH_MODE_TOUCHSCREEN,
                        PreferenceConfiguration.TOUCH_MODE_NATIVE
                },
                StreamSidebarOverlay.getVisibleTouchModes("windows"));
        assertArrayEquals(
                new int[]{
                        PreferenceConfiguration.TOUCH_MODE_TRACKPAD,
                        PreferenceConfiguration.TOUCH_MODE_TOUCHSCREEN,
                        PreferenceConfiguration.TOUCH_MODE_NATIVE
                },
                StreamSidebarOverlay.getVisibleTouchModes(null));
        assertTrue(TrackpadPreferences.isNativeMultiTouchSelectableForHost("windows"));
    }

    @Test
    public void macOsAndUnsupportedHostAutoFallbackToTrackpadWithoutMutatingSavedGlobalPreference() {
        PreferenceConfiguration savedConfig = new PreferenceConfiguration();
        savedConfig.touchMode = PreferenceConfiguration.TOUCH_MODE_NATIVE;

        // Connecting to macOS host resolves session mode to Trackpad without mutating savedConfig.touchMode
        int macSessionMode = TrackpadPreferences.resolveEffectiveTouchMode(savedConfig.touchMode, "macos", false);
        assertEquals(PreferenceConfiguration.TOUCH_MODE_TRACKPAD, macSessionMode);
        assertTrue(TrackpadPreferences.isNativeTouchAutoFallbackToTrackpad(savedConfig.touchMode, "macos", false));
        assertEquals("Saved global touch mode must remain TOUCH_MODE_NATIVE",
                PreferenceConfiguration.TOUCH_MODE_NATIVE, savedConfig.touchMode);

        // Subsequent session to Windows host still gets Native Multi-Touch because global pref was untouched
        int winSessionMode = TrackpadPreferences.resolveEffectiveTouchMode(savedConfig.touchMode, "windows", false);
        assertEquals(PreferenceConfiguration.TOUCH_MODE_NATIVE, winSessionMode);
        assertFalse(TrackpadPreferences.isNativeTouchAutoFallbackToTrackpad(savedConfig.touchMode, "windows", false));

        // If a non-macOS host rejects native touch (LI_ERR_UNSUPPORTED), fallback is Trackpad (not Touchscreen)
        int unsupportedSessionMode = TrackpadPreferences.resolveEffectiveTouchMode(savedConfig.touchMode, "windows", true);
        assertEquals(PreferenceConfiguration.TOUCH_MODE_TRACKPAD, unsupportedSessionMode);
        assertTrue(TrackpadPreferences.isNativeTouchAutoFallbackToTrackpad(savedConfig.touchMode, "windows", true));
        assertEquals(PreferenceConfiguration.TOUCH_MODE_NATIVE, savedConfig.touchMode);

        // Touchscreen mode on macOS remains Touchscreen (only Native Multi-Touch auto-falls-back)
        assertEquals(PreferenceConfiguration.TOUCH_MODE_TOUCHSCREEN,
                TrackpadPreferences.resolveEffectiveTouchMode(PreferenceConfiguration.TOUCH_MODE_TOUCHSCREEN, "macos", false));
    }

    @Test
    public void androidTvRemovesTrackpadPreferenceKeysCleanly() {
        assertTrue(StreamSettings.NON_TOUCHSCREEN_REMOVED_KEYS.contains(
                PreferenceConfiguration.TRACKPAD_SCROLL_DIRECTION_PREF_STRING));
        assertTrue(StreamSettings.NON_TOUCHSCREEN_REMOVED_KEYS.contains(
                PreferenceConfiguration.TRACKPAD_THREE_FINGER_MODE_PREF_STRING));
    }
}
