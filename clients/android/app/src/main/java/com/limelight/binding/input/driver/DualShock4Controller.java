package com.limelight.binding.input.driver;

import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;

import com.limelight.LimeLog;
import com.limelight.nvstream.input.ControllerPacket;
import com.limelight.nvstream.jni.MoonBridge;

/**
 * Native USB HID driver for Sony DualShock 4 (CUH-ZCT1, CUH-ZCT2, and USB Wireless Adaptor).
 */
public class DualShock4Controller extends AbstractHidGamepadController {
    static final int VENDOR_ID_SONY = 0x054C;
    static final int PRODUCT_ID_DS4_V1 = 0x05C4;
    static final int PRODUCT_ID_DS4_V2 = 0x09CC;
    static final int PRODUCT_ID_DS4_WIRELESS_ADAPTOR = 0x0BA0;

    static final int INPUT_REPORT_ID = 0x01;
    static final int INPUT_REPORT_MIN_LENGTH = 10;
    static final int OUTPUT_REPORT_ID = 0x05;
    static final int OUTPUT_REPORT_LENGTH = 32;

    static final byte VALID_FLAG0_RUMBLE = 0x01;
    static final byte VALID_FLAG0_LED = 0x02;

    static final int SUPPORTED_BUTTON_FLAGS =
            ControllerPacket.A_FLAG | ControllerPacket.B_FLAG | ControllerPacket.X_FLAG | ControllerPacket.Y_FLAG |
                    ControllerPacket.UP_FLAG | ControllerPacket.DOWN_FLAG | ControllerPacket.LEFT_FLAG | ControllerPacket.RIGHT_FLAG |
                    ControllerPacket.LB_FLAG | ControllerPacket.RB_FLAG |
                    ControllerPacket.LS_CLK_FLAG | ControllerPacket.RS_CLK_FLAG |
                    ControllerPacket.BACK_FLAG | ControllerPacket.PLAY_FLAG |
                    ControllerPacket.SPECIAL_BUTTON_FLAG | ControllerPacket.TOUCHPAD_FLAG;

    static final byte CONTROLLER_TYPE = MoonBridge.LI_CTYPE_PS;
    static final short CAPABILITIES =
            MoonBridge.LI_CCAP_ANALOG_TRIGGERS | MoonBridge.LI_CCAP_RUMBLE | MoonBridge.LI_CCAP_RGB_LED;

    public static boolean isSupportedProduct(int vendorId, int productId) {
        return vendorId == VENDOR_ID_SONY &&
                (productId == PRODUCT_ID_DS4_V1 ||
                        productId == PRODUCT_ID_DS4_V2 ||
                        productId == PRODUCT_ID_DS4_WIRELESS_ADAPTOR);
    }

    public static boolean canClaimDevice(UsbDevice device) {
        return device != null &&
                isSupportedProduct(device.getVendorId(), device.getProductId()) &&
                hasHidInterface(device);
    }

    public DualShock4Controller(UsbDevice device, UsbDeviceConnection connection, int deviceId, UsbDriverListener listener) {
        super(device, connection, deviceId, listener);
        this.type = CONTROLLER_TYPE;
        this.capabilities = CAPABILITIES;
        this.supportedButtonFlags = SUPPORTED_BUTTON_FLAGS;
        this.buttonFlags = 0;
    }

    /**
     * Parses a DualShock 4 USB Input Report {@code 0x01} into {@code outState}.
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

        int flags = PlayStationHidHelper.parseHatAndFaceButtons(data[5]);
        flags |= PlayStationHidHelper.parseShoulderAndMenuButtons(data[6]);

        byte b2 = data[7];
        if ((b2 & 0x01) != 0) {
            flags |= ControllerPacket.SPECIAL_BUTTON_FLAG; // PS
        }
        if ((b2 & 0x02) != 0) {
            flags |= ControllerPacket.TOUCHPAD_FLAG; // Touchpad click
        }

        outState.leftTrigger = PlayStationHidHelper.normalizeTriggerU8(data[8]);
        outState.rightTrigger = PlayStationHidHelper.normalizeTriggerU8(data[9]);
        outState.buttonFlags = flags;
        return true;
    }

    /**
     * Builds a 32-byte DualShock 4 USB Output Report {@code 0x05} for rumble and/or RGB LED.
     */
    static byte[] buildOutputReport(boolean setRumble,
                                    short lowFreqMotor,
                                    short highFreqMotor,
                                    boolean setLed,
                                    byte r,
                                    byte g,
                                    byte b) {
        byte[] buf = new byte[OUTPUT_REPORT_LENGTH];
        buf[0] = OUTPUT_REPORT_ID;
        byte valid = 0;
        if (setRumble) {
            valid |= VALID_FLAG0_RUMBLE;
            buf[4] = (byte) ((highFreqMotor >> 8) & 0xFF); // right / light motor
            buf[5] = (byte) ((lowFreqMotor >> 8) & 0xFF);  // left / heavy motor
        }
        if (setLed) {
            valid |= VALID_FLAG0_LED;
            buf[6] = r;
            buf[7] = g;
            buf[8] = b;
        }
        buf[1] = valid;
        return buf;
    }

    static byte[] buildRumbleReport(short lowFreqMotor, short highFreqMotor) {
        return buildOutputReport(true, lowFreqMotor, highFreqMotor, false, (byte) 0, (byte) 0, (byte) 0);
    }

    static byte[] buildLedReport(byte r, byte g, byte b) {
        return buildOutputReport(false, (short) 0, (short) 0, true, r, g, b);
    }

    @Override
    protected boolean doInit() {
        return true;
    }

    @Override
    protected boolean handleRead(byte[] buffer, int length, InputState outState) {
        return parseInputReport(buffer, length, outState);
    }

    @Override
    protected void sendStopRumble() {
        byte[] data = buildRumbleReport((short) 0, (short) 0);
        synchronized (outputLock) {
            if (outEndpt != null) {
                connection.bulkTransfer(outEndpt, data, data.length, OUTPUT_TRANSFER_TIMEOUT_MS);
            }
        }
    }

    @Override
    public void rumble(short lowFreqMotor, short highFreqMotor) {
        byte[] data = buildRumbleReport(lowFreqMotor, highFreqMotor);
        int res = writeOutputReport(data, OUTPUT_TRANSFER_TIMEOUT_MS);
        if (res != data.length && !isStopped()) {
            LimeLog.warning("DualShock 4 rumble transfer failed: " + res);
        }
    }

    @Override
    public void setControllerLed(byte r, byte g, byte b) {
        byte[] data = buildLedReport(r, g, b);
        int res = writeOutputReport(data, OUTPUT_TRANSFER_TIMEOUT_MS);
        if (res != data.length && !isStopped()) {
            LimeLog.warning("DualShock 4 LED transfer failed: " + res);
        }
    }
}
