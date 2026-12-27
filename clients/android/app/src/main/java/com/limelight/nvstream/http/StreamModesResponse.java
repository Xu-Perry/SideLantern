package com.limelight.nvstream.http;

import android.content.Context;

import com.limelight.R;
import com.limelight.nvstream.mic.MicProtocol;

import org.xmlpull.v1.XmlPullParser;
import org.xmlpull.v1.XmlPullParserFactory;

import java.io.StringReader;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;

/**
 * Parses GET /sidelantern/v1/stream-modes responses and maps SideLantern display
 * mode identifiers and failure reasons to user-facing messages.
 */
public class StreamModesResponse {
    public static final String MODE_PRIMARY = "primary";
    public static final String MODE_SECONDARY = "secondary";
    public static final String MODE_EXTEND = "extend";

    public static final String JOIN_POLICY_JOIN = "join";
    public static final String JOIN_POLICY_TAKEOVER = "takeover";

    private static final Set<String> VALID_MODES = new HashSet<>(
            Arrays.asList(MODE_PRIMARY, MODE_SECONDARY, MODE_EXTEND));

    private final int httpStatusCode;
    private int statusCode;
    private String statusMessage;
    private boolean validDocument;
    private boolean versionSupported;
    private boolean successStatus;
    private boolean manualVideoSupported;
    private boolean clipboardSupported;
    private boolean clipboardEnabled;
    private int micVersion;
    private boolean micEnabled;
    private boolean micDriverReady;
    private boolean micAutoTrigger;
    private boolean multiVirtualDisplay;
    private int activeSessions;
    private boolean primaryActive;
    private String primaryViewers = "";
    private boolean secondaryActive;
    private String secondaryViewers = "";
    private final Map<String, ModeInfo> modes = new HashMap<>();

    private static final class ModeInfo {
        final boolean available;
        final String reason;
        final boolean isVirtual;
        final int width;
        final int height;

        ModeInfo(boolean available, String reason, boolean isVirtual, int width, int height) {
            this.available = available;
            this.reason = reason;
            this.isVirtual = isVirtual;
            this.width = width;
            this.height = height;
        }
    }

    public StreamModesResponse(int httpStatusCode, String xmlBody) {
        this.httpStatusCode = httpStatusCode;
        parse(xmlBody);
    }

    private void parse(String xmlBody) {
        modes.clear();
        validDocument = false;
        versionSupported = false;
        successStatus = false;
        manualVideoSupported = false;
        clipboardSupported = false;
        clipboardEnabled = false;
        micVersion = 0;
        micEnabled = false;
        micDriverReady = false;
        micAutoTrigger = false;
        multiVirtualDisplay = false;
        activeSessions = 0;
        primaryActive = false;
        primaryViewers = "";
        secondaryActive = false;
        secondaryViewers = "";
        statusCode = 0;
        statusMessage = null;

        if (xmlBody == null || xmlBody.trim().isEmpty()) {
            return;
        }

        try {
            XmlPullParserFactory factory = XmlPullParserFactory.newInstance();
            factory.setNamespaceAware(false);
            XmlPullParser xpp = factory.newPullParser();
            xpp.setInput(new StringReader(xmlBody));

            int depth = 0;
            boolean valid = true;
            boolean sawRoot = false;
            int eventType = xpp.getEventType();

            while (eventType != XmlPullParser.END_DOCUMENT) {
                if (eventType == XmlPullParser.START_TAG) {
                    depth++;
                    String name = xpp.getName();
                    if (depth == 1) {
                        sawRoot = true;
                        if (!"root".equals(name)) {
                            valid = false;
                        }
                        String codeAttr = xpp.getAttributeValue(null, "status_code");
                        if (codeAttr != null) {
                            try {
                                statusCode = Integer.parseInt(codeAttr);
                            } catch (NumberFormatException e) {
                                valid = false;
                            }
                        }
                        successStatus = "200".equals(codeAttr);
                        versionSupported = "1".equals(xpp.getAttributeValue(null, "version"));
                        manualVideoSupported = "1".equals(xpp.getAttributeValue(null, "manual_video_version"));
                        clipboardSupported = "1".equals(xpp.getAttributeValue(null, "clipboard_version"));
                        clipboardEnabled = "1".equals(xpp.getAttributeValue(null, "clipboard_enabled"));
                        String micVerAttr = xpp.getAttributeValue(null, "mic_version");
                        if (micVerAttr != null && !micVerAttr.isEmpty()) {
                            try {
                                micVersion = Integer.parseInt(micVerAttr);
                            } catch (NumberFormatException ignored) {
                                micVersion = 0;
                            }
                        }
                        micEnabled = "1".equals(xpp.getAttributeValue(null, "mic_enabled"));
                        micDriverReady = "1".equals(xpp.getAttributeValue(null, "mic_driver_ready"));
                        micAutoTrigger = "1".equals(xpp.getAttributeValue(null, "mic_auto_trigger"));
                        multiVirtualDisplay = "1".equals(xpp.getAttributeValue(null, "multi_virtual_display"));
                        activeSessions = parseUnsignedInt(xpp.getAttributeValue(null, "active_sessions"));
                        primaryActive = "1".equals(xpp.getAttributeValue(null, "primary_active"));
                        String viewersAttr = xpp.getAttributeValue(null, "primary_viewers");
                        primaryViewers = viewersAttr != null ? viewersAttr.trim() : "";
                        secondaryActive = "1".equals(xpp.getAttributeValue(null, "secondary_active"));
                        String secViewersAttr = xpp.getAttributeValue(null, "secondary_viewers");
                        secondaryViewers = secViewersAttr != null ? secViewersAttr.trim() : "";
                        String msg = xpp.getAttributeValue(null, "status_message");
                        if (msg != null && !msg.isEmpty()) {
                            statusMessage = msg;
                        }
                    } else if (depth == 2 && "mode".equals(name)) {
                        String id = xpp.getAttributeValue(null, "id");
                        if (id != null && VALID_MODES.contains(id)) {
                            String available = xpp.getAttributeValue(null, "available");
                            String reason = xpp.getAttributeValue(null, "reason");
                            if (modes.containsKey(id) ||
                                    (!"1".equals(available) && !"0".equals(available)) ||
                                    reason == null ||
                                    ("1".equals(available) && !reason.isEmpty())) {
                                valid = false;
                            } else {
                                boolean isVirtual = "1".equals(xpp.getAttributeValue(null, "is_virtual"));
                                int width = parseUnsignedInt(xpp.getAttributeValue(null, "width"));
                                int height = parseUnsignedInt(xpp.getAttributeValue(null, "height"));
                                modes.put(id, new ModeInfo("1".equals(available), reason, isVirtual, width, height));
                            }
                        }
                    }
                } else if (eventType == XmlPullParser.END_TAG) {
                    depth--;
                }
                eventType = xpp.next();
            }

            validDocument = sawRoot && valid;
        } catch (Exception e) {
            validDocument = false;
        }
    }

    public int getHttpStatusCode() {
        return httpStatusCode;
    }

    public int getStatusCode() {
        return statusCode;
    }

    public String getStatusMessage() {
        return statusMessage;
    }

    public boolean supportsDisplayModes() {
        return validDocument && versionSupported && successStatus && statusCode == 200 && modes.size() == 3;
    }

    public boolean isLegacyHost() {
        return httpStatusCode == 404 || httpStatusCode == 501 || statusCode == 404 || statusCode == 501;
    }

    public boolean supportsManualVideo() {
        return supportsDisplayModes() && manualVideoSupported;
    }

    public boolean supportsClipboardSync() {
        return supportsDisplayModes() && clipboardSupported;
    }

    public boolean isClipboardSyncEnabled() {
        return supportsClipboardSync() && clipboardEnabled;
    }

    public boolean supportsMicForwarding() {
        return validDocument && successStatus && statusCode == 200 && micVersion == MicProtocol.PROTOCOL_VERSION;
    }

    public int getMicVersion() {
        return micVersion;
    }

    public boolean isMicEnabled() {
        return supportsMicForwarding() && micEnabled;
    }

    public boolean isMicDriverReady() {
        return supportsMicForwarding() && micDriverReady;
    }

    public boolean isMicAutoTriggerSupported() {
        return supportsMicForwarding() && micAutoTrigger;
    }

    public boolean isModeAvailable(String mode) {
        if (!supportsDisplayModes() || mode == null) {
            return false;
        }
        ModeInfo info = modes.get(mode);
        return info != null && info.available;
    }

    public boolean supportsAnyVirtualDisplay() {
        return supportsDisplayModes()
                && (isModeAvailable(MODE_EXTEND) || isModeAvailable(MODE_SECONDARY));
    }

    public boolean isMultiVirtualDisplay() {
        return supportsDisplayModes() && multiVirtualDisplay;
    }

    public int getActiveSessions() {
        return supportsDisplayModes() ? activeSessions : 0;
    }

    public boolean isPrimaryActive() {
        return supportsDisplayModes() && primaryActive;
    }

    public String getPrimaryViewers() {
        return supportsDisplayModes() && primaryViewers != null ? primaryViewers : "";
    }

    public boolean isSecondaryActive() {
        return supportsDisplayModes() && secondaryActive;
    }

    public String getSecondaryViewers() {
        return supportsDisplayModes() && secondaryViewers != null ? secondaryViewers : "";
    }

    public boolean hasAnyActiveSession() {
        return isPrimaryActive() || isSecondaryActive() || getActiveSessions() > 0;
    }

    public boolean isModeVirtual(String mode) {
        if (!supportsDisplayModes() || mode == null) {
            return false;
        }
        ModeInfo info = modes.get(mode);
        return info != null && info.isVirtual;
    }

    public int getModeWidth(String mode) {
        if (!supportsDisplayModes() || mode == null) {
            return 0;
        }
        ModeInfo info = modes.get(mode);
        return info != null ? info.width : 0;
    }

    public int getModeHeight(String mode) {
        if (!supportsDisplayModes() || mode == null) {
            return 0;
        }
        ModeInfo info = modes.get(mode);
        return info != null ? info.height : 0;
    }

    public static String normalizeJoinPolicy(String policy) {
        if (policy == null) {
            return null;
        }
        String trimmed = policy.trim();
        if (JOIN_POLICY_JOIN.equals(trimmed)) {
            return JOIN_POLICY_JOIN;
        }
        if (JOIN_POLICY_TAKEOVER.equals(trimmed)) {
            return JOIN_POLICY_TAKEOVER;
        }
        return null;
    }

    /**
     * Downgrades a one-shot {@code takeover} policy to {@code join} after the initial session
     * starts so transient reconnects do not disconnect a subsequent viewer.
     */
    public static String downgradeJoinPolicyAfterStart(String policy) {
        String normalized = normalizeJoinPolicy(policy);
        if (JOIN_POLICY_TAKEOVER.equals(normalized)) {
            return JOIN_POLICY_JOIN;
        }
        return normalized;
    }

    private static int parseUnsignedInt(String value) {
        if (value == null || value.isEmpty()) {
            return 0;
        }
        try {
            int parsed = Integer.parseInt(value.trim());
            return Math.max(0, parsed);
        } catch (NumberFormatException ignored) {
            return 0;
        }
    }

    public String reasonForMode(String mode) {
        if (!supportsDisplayModes() || mode == null) {
            return null;
        }
        ModeInfo info = modes.get(mode);
        return info != null ? info.reason : null;
    }

    public static int getFailureMessageResId(String reason) {
        if (reason == null) {
            return R.string.sl_target_error_unavailable;
        }
        switch (reason) {
            case "unknown_mode":
                return R.string.sl_target_error_unknown_mode;
            case "capture_busy":
                return R.string.sl_target_error_capture_busy;
            case "primary_display_unavailable":
                return R.string.sl_target_error_primary_display_unavailable;
            case "secondary_display_unavailable":
                return R.string.sl_target_error_secondary_display_unavailable;
            case "other_displays_active":
                return R.string.sl_target_error_other_displays_active;
            case "display_preparation_failed":
                return R.string.sl_target_error_display_preparation_failed;
            case "unsupported_platform":
                return R.string.sl_target_error_unsupported_platform;
            default:
                return R.string.sl_target_error_unavailable;
        }
    }

    public static String getFailureMessage(Context context, String reason) {
        return context.getString(getFailureMessageResId(reason));
    }
}
