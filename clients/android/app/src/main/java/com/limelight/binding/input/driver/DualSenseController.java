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
    static final byte VALID_FLAG1_LIGHTBAR_CONTROL_ENABLE = 0x04;
    static final byte VALID_FLAG2_COMPATIBLE_VIBRATION2 = 0x04;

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
        return true;
    }

    @Override
    protected boolean handleRead(byte[] buffer, int length, InputState outState) {
        return parseInputReport(buffer, length, outState);
    }

    @Override
    protected void sendStopRumble() {
        byte[] data = buildRumbleReport((short) 0, (short) 0, useEnhancedRumble);
        synchronized (outputLock) {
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
}
