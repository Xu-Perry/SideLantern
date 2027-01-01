package com.limelight.binding.input.driver;

import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;

import com.limelight.LimeLog;
import com.limelight.nvstream.input.ControllerPacket;
import com.limelight.nvstream.jni.MoonBridge;

/**
 * Native USB HID driver for Sony DualSense (PS5) and DualSense Edge controllers.
 */
public class DualSenseController extends AbstractHidGamepadController {
    static final int VENDOR_ID_SONY = 0x054C;
    static final int PRODUCT_ID_DUALSENSE = 0x0CE6;
    static final int PRODUCT_ID_DUALSENSE_EDGE = 0x0DF2;

    static final int INPUT_REPORT_ID = 0x01;
    static final int INPUT_REPORT_MIN_LENGTH = 11;
    static final int OUTPUT_REPORT_ID = 0x02;
    static final int OUTPUT_REPORT_LENGTH = 48;

    static final int FEATURE_REPORT_FW_INFO_ID = 0x20;
    static final int FEATURE_REPORT_FW_INFO_LENGTH = 64;
    static final int FW_UPDATE_VERSION_OFFSET = 44;
    static final int ENHANCED_RUMBLE_FW_VERSION = 0x0224;

    static final byte VALID_FLAG0_COMPATIBLE_VIBRATION = 0x01;
    static final byte VALID_FLAG0_HAPTICS_SELECT = 0x02;
    static final byte VALID_FLAG0_RIGHT_TRIGGER_MOTOR_ENABLE = MoonBridge.DS_EFFECT_RIGHT_TRIGGER;
    static final byte VALID_FLAG0_LEFT_TRIGGER_MOTOR_ENABLE = MoonBridge.DS_EFFECT_LEFT_TRIGGER;
    static final byte VALID_FLAG1_LIGHTBAR_CONTROL_ENABLE = 0x04;
    static final byte VALID_FLAG2_COMPATIBLE_VIBRATION2 = 0x04;

    static final int RIGHT_TRIGGER_EFFECT_OFFSET = 11;
    static final int LEFT_TRIGGER_EFFECT_OFFSET = 22;
    static final int TRIGGER_EFFECT_PARAM_LENGTH = MoonBridge.DS_EFFECT_PAYLOAD_SIZE;
    static final byte TRIGGER_EFFECT_MODE_OFF = 0x05;

    private static final int USB_REQ_TYPE_HID_GET_REPORT = 0xA1;
    private static final int HID_REQ_GET_REPORT = 0x01;
    private static final int HID_FEATURE_REPORT_TYPE = 0x03;
    private static final int FW_INFO_TIMEOUT_MS = 1000;

    static final int SUPPORTED_BUTTON_FLAGS =
            ControllerPacket.A_FLAG | ControllerPacket.B_FLAG | ControllerPacket.X_FLAG | ControllerPacket.Y_FLAG |
                    ControllerPacket.UP_FLAG | ControllerPacket.DOWN_FLAG | ControllerPacket.LEFT_FLAG | ControllerPacket.RIGHT_FLAG |
                    ControllerPacket.LB_FLAG | ControllerPacket.RB_FLAG |
                    ControllerPacket.LS_CLK_FLAG | ControllerPacket.RS_CLK_FLAG |
                    ControllerPacket.BACK_FLAG | ControllerPacket.PLAY_FLAG |
                    ControllerPacket.SPECIAL_BUTTON_FLAG | ControllerPacket.TOUCHPAD_FLAG | ControllerPacket.MISC_FLAG;

    static final byte CONTROLLER_TYPE = MoonBridge.LI_CTYPE_PS;
    static final short CAPABILITIES =
            MoonBridge.LI_CCAP_ANALOG_TRIGGERS | MoonBridge.LI_CCAP_RUMBLE | MoonBridge.LI_CCAP_RGB_LED;

    private boolean useEnhancedRumble;
    private boolean leftTriggerActive;
    private boolean rightTriggerActive;

    public static boolean isSupportedProduct(int vendorId, int productId) {
        return vendorId == VENDOR_ID_SONY &&
                (productId == PRODUCT_ID_DUALSENSE || productId == PRODUCT_ID_DUALSENSE_EDGE);
    }

    public static boolean canClaimDevice(UsbDevice device) {
        return device != null &&
                isSupportedProduct(device.getVendorId(), device.getProductId()) &&
                hasHidInterface(device);
    }

    public DualSenseController(UsbDevice device, UsbDeviceConnection connection, int deviceId, UsbDriverListener listener) {
        super(device, connection, deviceId, listener);
        this.type = CONTROLLER_TYPE;
        this.capabilities = CAPABILITIES;
        this.supportedButtonFlags = SUPPORTED_BUTTON_FLAGS;
        this.buttonFlags = 0;
    }

    /**
     * Extracts the little-endian 16-bit {@code update_version} from DualSense Feature Report {@code 0x20}.
     *
     * @return unsigned 16-bit firmware update version, or {@code -1} if the report is invalid.
     */
    static int parseFirmwareUpdateVersion(byte[] data, int length) {
        if (data == null || length < FW_UPDATE_VERSION_OFFSET + 2 || data.length < FW_UPDATE_VERSION_OFFSET + 2) {
            return -1;
        }
        if ((data[0] & 0xFF) != FEATURE_REPORT_FW_INFO_ID) {
            return -1;
        }
        return (data[FW_UPDATE_VERSION_OFFSET] & 0xFF) |
                ((data[FW_UPDATE_VERSION_OFFSET + 1] & 0xFF) << 8);
    }

    /**
     * Determines whether a DualSense firmware update version supports unattenuated
     * {@code COMPATIBLE_VIBRATION2} rumble via {@code valid_flag2}.
     */
    static boolean shouldUseEnhancedRumble(int updateVersion) {
        return updateVersion >= ENHANCED_RUMBLE_FW_VERSION;
    }

    /**
     * Parses a DualSense USB Input Report {@code 0x01} into {@code outState}.
     *
     * <p>Y-axis values are kept in Android {@code AXIS_Y} (+down) convention because
     * {@link com.limelight.binding.input.ControllerHandler#reportControllerState} negates Y
     * to Moonlight's +up convention before sending packets to the host.
     */
    static boolean parseInputReport(byte[] data, int length, InputState outState) {
        if (data == null || outState == null || length < INPUT_REPORT_MIN_LENGTH || data.length < INPUT_REPORT_MIN_LENGTH) {
            return false;
        }
        if ((data[0] & 0xFF) != INPUT_REPORT_ID) {
            return false;
        }

        outState.leftStickX = PlayStationHidHelper.normalizeAxisU8(data[1]);
        outState.leftStickY = PlayStationHidHelper.normalizeAxisU8(data[2]);
        outState.rightStickX = PlayStationHidHelper.normalizeAxisU8(data[3]);
        outState.rightStickY = PlayStationHidHelper.normalizeAxisU8(data[4]);

        outState.leftTrigger = PlayStationHidHelper.normalizeTriggerU8(data[5]);
        outState.rightTrigger = PlayStationHidHelper.normalizeTriggerU8(data[6]);

        int flags = PlayStationHidHelper.parseHatAndFaceButtons(data[8]);
        flags |= PlayStationHidHelper.parseShoulderAndMenuButtons(data[9]);

        byte b2 = data[10];
        if ((b2 & 0x01) != 0) {
            flags |= ControllerPacket.SPECIAL_BUTTON_FLAG; // PS
        }
        if ((b2 & 0x02) != 0) {
            flags |= ControllerPacket.TOUCHPAD_FLAG; // Touchpad click
        }
        if ((b2 & 0x04) != 0) {
            flags |= ControllerPacket.MISC_FLAG; // Mute
        }

        outState.buttonFlags = flags;
        return true;
    }

    /**
     * Builds a 48-byte DualSense USB Output Report {@code 0x02} for rumble.
     *
     * <p>On firmware {@code >= 0x0224}, uses {@code valid_flag0 = 0x02} ({@code HAPTICS_SELECT})
     * with {@code valid_flag2 = 0x04} ({@code COMPATIBLE_VIBRATION2}) for full-range rumble.
     * On older or unknown firmware, falls back to legacy {@code valid_flag0 = 0x03}.
     */
    static byte[] buildRumbleReport(short lowFreqMotor, short highFreqMotor, boolean useEnhancedRumble) {
        byte[] buf = new byte[OUTPUT_REPORT_LENGTH];
        buf[0] = OUTPUT_REPORT_ID;
        if (useEnhancedRumble) {
            buf[1] = VALID_FLAG0_HAPTICS_SELECT;
            buf[39] = VALID_FLAG2_COMPATIBLE_VIBRATION2;
        }
        else {
            buf[1] = (byte) (VALID_FLAG0_COMPATIBLE_VIBRATION | VALID_FLAG0_HAPTICS_SELECT);
        }
        buf[3] = (byte) ((highFreqMotor >> 8) & 0xFF); // right / light motor
        buf[4] = (byte) ((lowFreqMotor >> 8) & 0xFF);  // left / heavy motor
        return buf;
    }

    /**
     * Builds a 48-byte DualSense USB Output Report {@code 0x02} for the RGB lightbar.
     */
    static byte[] buildLedReport(byte r, byte g, byte b) {
        byte[] buf = new byte[OUTPUT_REPORT_LENGTH];
        buf[0] = OUTPUT_REPORT_ID;
        buf[2] = VALID_FLAG1_LIGHTBAR_CONTROL_ENABLE;
        buf[45] = r;
        buf[46] = g;
        buf[47] = b;
        return buf;
    }

    /**
     * Builds a 48-byte DualSense USB Output Report {@code 0x02} for adaptive triggers.
     *
     * <p>Maps Moonlight {@code 0x5503} fields ({@code left} first, {@code right} second)
     * into DualSense USB Output Report {@code 0x02} layout where Right ({@code R2}) occupies
     * bytes {@code 11..21} and Left ({@code L2}) occupies bytes {@code 22..32}. Rumble and
     * lightbar enable bits are left clear so active vibration and LED color are preserved.
     *
     * @return 48-byte report, or {@code null} when neither trigger enable flag is set.
     */
    static byte[] buildAdaptiveTriggerReport(byte eventFlags, byte typeLeft, byte typeRight,
                                             byte[] left, byte[] right) {
        int maskedFlags = eventFlags & (VALID_FLAG0_RIGHT_TRIGGER_MOTOR_ENABLE | VALID_FLAG0_LEFT_TRIGGER_MOTOR_ENABLE);
        if (maskedFlags == 0) {
            return null;
        }

        byte[] buf = new byte[OUTPUT_REPORT_LENGTH];
        buf[0] = OUTPUT_REPORT_ID;
        buf[1] = (byte) maskedFlags;

        if ((maskedFlags & VALID_FLAG0_RIGHT_TRIGGER_MOTOR_ENABLE) != 0) {
            buf[RIGHT_TRIGGER_EFFECT_OFFSET] = typeRight;
            if (right != null && right.length > 0) {
                System.arraycopy(right, 0, buf, RIGHT_TRIGGER_EFFECT_OFFSET + 1,
                        Math.min(right.length, TRIGGER_EFFECT_PARAM_LENGTH));
            }
        }

        if ((maskedFlags & VALID_FLAG0_LEFT_TRIGGER_MOTOR_ENABLE) != 0) {
            buf[LEFT_TRIGGER_EFFECT_OFFSET] = typeLeft;
            if (left != null && left.length > 0) {
                System.arraycopy(left, 0, buf, LEFT_TRIGGER_EFFECT_OFFSET + 1,
                        Math.min(left.length, TRIGGER_EFFECT_PARAM_LENGTH));
            }
        }

        return buf;
    }

    /**
     * Builds a 48-byte DualSense USB Output Report {@code 0x02} that resets both adaptive
     * triggers to Off ({@code 0x05}) without altering rumble or lightbar state.
     */
    static byte[] buildResetTriggersReport() {
        return buildAdaptiveTriggerReport(
                (byte) (VALID_FLAG0_RIGHT_TRIGGER_MOTOR_ENABLE | VALID_FLAG0_LEFT_TRIGGER_MOTOR_ENABLE),
                TRIGGER_EFFECT_MODE_OFF,
                TRIGGER_EFFECT_MODE_OFF,
                null,
                null);
    }

    /**
     * Builds a single 48-byte DualSense USB Output Report {@code 0x02} that both stops rumble
     * and resets both adaptive triggers to Off ({@code 0x05}) on driver teardown.
     */
    static byte[] buildStopReport(boolean useEnhancedRumble) {
        byte[] buf = buildRumbleReport((short) 0, (short) 0, useEnhancedRumble);
        buf[1] = (byte) ((buf[1] & 0xFF) | VALID_FLAG0_RIGHT_TRIGGER_MOTOR_ENABLE | VALID_FLAG0_LEFT_TRIGGER_MOTOR_ENABLE);
        buf[RIGHT_TRIGGER_EFFECT_OFFSET] = TRIGGER_EFFECT_MODE_OFF;
        buf[LEFT_TRIGGER_EFFECT_OFFSET] = TRIGGER_EFFECT_MODE_OFF;
        return buf;
    }

    @Override
    protected boolean doInit() {
        byte[] fwBuf = new byte[FEATURE_REPORT_FW_INFO_LENGTH];
        int wValue = (HID_FEATURE_REPORT_TYPE << 8) | FEATURE_REPORT_FW_INFO_ID;
        int res = connection.controlTransfer(
                USB_REQ_TYPE_HID_GET_REPORT,
                HID_REQ_GET_REPORT,
                wValue,
                claimedInterface.getId(),
                fwBuf,
                fwBuf.length,
                FW_INFO_TIMEOUT_MS);

        int updateVersion = res > 0 ? parseFirmwareUpdateVersion(fwBuf, res) : -1;
        useEnhancedRumble = shouldUseEnhancedRumble(updateVersion);
        if (updateVersion >= 0) {
            LimeLog.info(String.format("DualSense fw update_version=0x%04x enhancedRumble=%b",
                    updateVersion, useEnhancedRumble));
        }
        else {
            LimeLog.warning("DualSense Feature 0x20 read failed (" + res + "); using legacy rumble flags");
        }

        // Clear any residual trigger resistance left by another app before streaming starts
        byte[] resetTriggers = buildResetTriggersReport();
        int resetRes = writeOutputReport(resetTriggers, INIT_TRANSFER_TIMEOUT_MS);
        if (resetRes != resetTriggers.length) {
            LimeLog.warning("DualSense initial trigger reset transfer failed: " + resetRes);
        }
        return true;
    }

    @Override
    protected boolean handleRead(byte[] buffer, int length, InputState outState) {
        return parseInputReport(buffer, length, outState);
    }

    @Override
    protected void sendStopRumble() {
        byte[] data = buildStopReport(useEnhancedRumble);
        synchronized (outputLock) {
            leftTriggerActive = false;
            rightTriggerActive = false;
            if (outEndpt != null) {
                connection.bulkTransfer(outEndpt, data, data.length, OUTPUT_TRANSFER_TIMEOUT_MS);
            }
        }
    }

    @Override
    public void rumble(short lowFreqMotor, short highFreqMotor) {
        byte[] data = buildRumbleReport(lowFreqMotor, highFreqMotor, useEnhancedRumble);
        int res = writeOutputReport(data, OUTPUT_TRANSFER_TIMEOUT_MS);
        if (res != data.length && !isStopped()) {
            LimeLog.warning("DualSense rumble transfer failed: " + res);
        }
    }

    @Override
    public void setControllerLed(byte r, byte g, byte b) {
        byte[] data = buildLedReport(r, g, b);
        int res = writeOutputReport(data, OUTPUT_TRANSFER_TIMEOUT_MS);
        if (res != data.length && !isStopped()) {
            LimeLog.warning("DualSense LED transfer failed: " + res);
        }
    }

    @Override
    public void setAdaptiveTriggers(byte eventFlags, byte typeLeft, byte typeRight, byte[] left, byte[] right) {
        byte[] data = buildAdaptiveTriggerReport(eventFlags, typeLeft, typeRight, left, right);
        if (data == null) {
            return;
        }

        int res;
        synchronized (outputLock) {
            if (isStopped() || outEndpt == null) {
                return;
            }
            if ((eventFlags & VALID_FLAG0_LEFT_TRIGGER_MOTOR_ENABLE) != 0) {
                leftTriggerActive = (typeLeft != TRIGGER_EFFECT_MODE_OFF && typeLeft != 0x00);
            }
            if ((eventFlags & VALID_FLAG0_RIGHT_TRIGGER_MOTOR_ENABLE) != 0) {
                rightTriggerActive = (typeRight != TRIGGER_EFFECT_MODE_OFF && typeRight != 0x00);
            }
            res = connection.bulkTransfer(outEndpt, data, data.length, OUTPUT_TRANSFER_TIMEOUT_MS);
        }

        if (res != data.length && !isStopped()) {
            LimeLog.warning("DualSense adaptive trigger transfer failed: " + res);
        }
    }

    @Override
    public void resetAdaptiveTriggers() {
        byte[] data = buildResetTriggersReport();
        int res;
        synchronized (outputLock) {
            if ((!leftTriggerActive && !rightTriggerActive) || isStopped() || outEndpt == null) {
                leftTriggerActive = false;
                rightTriggerActive = false;
                return;
            }
            leftTriggerActive = false;
            rightTriggerActive = false;
            res = connection.bulkTransfer(outEndpt, data, data.length, OUTPUT_TRANSFER_TIMEOUT_MS);
        }

        if (res != data.length && !isStopped()) {
            LimeLog.warning("DualSense adaptive trigger reset transfer failed: " + res);
        }
    }
}
