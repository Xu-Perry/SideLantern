package com.limelight.binding.input.driver;

import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;

import com.limelight.LimeLog;
import com.limelight.nvstream.input.ControllerPacket;
import com.limelight.nvstream.jni.MoonBridge;

/**
 * Native USB HID driver for the Nintendo Switch Pro Controller ({@code 057E:2009}).
 */
public class SwitchProController extends AbstractHidGamepadController {
    static final int VENDOR_ID_NINTENDO = 0x057E;
    static final int PRODUCT_ID_SWITCH_PRO = 0x2009;

    static final int INPUT_REPORT_FULL_ID = 0x30;
    static final int INPUT_REPORT_MIN_LENGTH = 12;

    static final byte OUTPUT_REPORT_SUBCMD = 0x01;
    static final byte OUTPUT_REPORT_RUMBLE = 0x10;
    static final byte OUTPUT_REPORT_USB_CMD = (byte) 0x80;

    static final byte USB_CMD_HANDSHAKE = 0x02;
    static final byte USB_CMD_FORCE_USB = 0x04;

    static final byte SUBCMD_SET_INPUT_REPORT_MODE = 0x03;
    static final byte SUBCMD_SET_PLAYER_LEDS = 0x30;
    static final byte SUBCMD_ENABLE_VIBRATION = 0x48;

    static final int RUMBLE_REPORT_LENGTH = 10;

    static final byte[] NEUTRAL_RUMBLE_BANK = {0x00, 0x01, 0x40, 0x40};

    /**
     * Standard 101-step Nintendo Switch HD Rumble piecewise-logarithmic amplitude table
     * ({@code step 0..100 -> 0..65535}), matching the host codec in {@code sidelantern_hid_reports.cpp}.
     */
    static final int[] HD_RUMBLE_AMP_U16 = {
               0,   514,   775,   921,  1096,  1303,  1550,  1843,  2192,  2606,
            3100,  3686,  4383,  5213,  6199,  7372,  7698,  8039,  8395,  8767,
            9155,  9560,  9984, 10426, 10887, 11369, 11873, 12398, 12947, 13520,
           14119, 14744, 15067, 15397, 15734, 16079, 16431, 16790, 17158, 17534,
           17918, 18310, 18711, 19121, 19540, 19967, 20405, 20851, 21308, 21775,
           22251, 22739, 23236, 23745, 24265, 24797, 25340, 25894, 26462, 27041,
           27633, 28238, 28856, 29488, 30134, 30794, 31468, 32157, 32861, 33581,
           34316, 35068, 35836, 36620, 37422, 38242, 39079, 39935, 40809, 41703,
           42616, 43549, 44503, 45477, 46473, 47491, 48531, 49593, 50679, 51789,
           52923, 54082, 55266, 56476, 57713, 58977, 60268, 61588, 62936, 64315,
           65535,
    };

    static final int SUPPORTED_BUTTON_FLAGS =
            ControllerPacket.A_FLAG | ControllerPacket.B_FLAG | ControllerPacket.X_FLAG | ControllerPacket.Y_FLAG |
                    ControllerPacket.UP_FLAG | ControllerPacket.DOWN_FLAG | ControllerPacket.LEFT_FLAG | ControllerPacket.RIGHT_FLAG |
                    ControllerPacket.LB_FLAG | ControllerPacket.RB_FLAG |
                    ControllerPacket.LS_CLK_FLAG | ControllerPacket.RS_CLK_FLAG |
                    ControllerPacket.BACK_FLAG | ControllerPacket.PLAY_FLAG |
                    ControllerPacket.SPECIAL_BUTTON_FLAG | ControllerPacket.MISC_FLAG;

    static final byte CONTROLLER_TYPE = MoonBridge.LI_CTYPE_NINTENDO;
    static final short CAPABILITIES = MoonBridge.LI_CCAP_RUMBLE;

    private byte packetCounter;

    public static boolean isSupportedProduct(int vendorId, int productId) {
        return vendorId == VENDOR_ID_NINTENDO && productId == PRODUCT_ID_SWITCH_PRO;
    }

    public static boolean canClaimDevice(UsbDevice device) {
        return device != null &&
                isSupportedProduct(device.getVendorId(), device.getProductId()) &&
                hasHidInterface(device);
    }

    public SwitchProController(UsbDevice device, UsbDeviceConnection connection, int deviceId, UsbDriverListener listener) {
        super(device, connection, deviceId, listener);
        this.type = CONTROLLER_TYPE;
        this.capabilities = CAPABILITIES;
        this.supportedButtonFlags = SUPPORTED_BUTTON_FLAGS;
        this.buttonFlags = 0;
    }

    /**
     * Unpacks a 12-bit Switch Pro stick X value from 3 packed bytes starting at {@code offset}.
     */
    static int unpackStickX(byte[] data, int offset) {
        return (data[offset] & 0xFF) | ((data[offset + 1] & 0x0F) << 8);
    }

    /**
     * Unpacks a 12-bit Switch Pro stick Y value from 3 packed bytes starting at {@code offset}.
     */
    static int unpackStickY(byte[] data, int offset) {
        return ((data[offset + 1] & 0xF0) >> 4) | ((data[offset + 2] & 0xFF) << 4);
    }

    /**
     * Normalizes a 12-bit Switch Pro stick axis ({@code 0..4095}, center {@code 2048})
     * into {@code -1.0f..1.0f}.
     */
    static float normalizeStickAxis12Bit(int raw) {
        return PlayStationHidHelper.clampUnit((raw - 2048) / 2047.0f);
    }

    /**
     * Parses a Switch Pro Input Report {@code 0x30} into {@code outState}.
     *
     * <p>Non-{@code 0x30} reports (such as {@code 0x21} subcommand ACKs and {@code 0x81} USB replies)
     * return {@code false} without modifying {@code outState}.
     *
     * <p>Nintendo label order is preserved for face buttons (A/B/X/Y), matching the host
     * encoder in {@code sidelantern_hid_reports.cpp}. Raw Switch Pro Y is +up, so it is
     * negated into Android {@code AXIS_Y} (+down) convention for
     * {@link com.limelight.binding.input.ControllerHandler#reportControllerState}, which
     * negates Y back to Moonlight +up.
     */
    static boolean parseInputReport(byte[] data, int length, InputState outState) {
        if (data == null || outState == null || length < INPUT_REPORT_MIN_LENGTH || data.length < INPUT_REPORT_MIN_LENGTH) {
            return false;
        }
        if ((data[0] & 0xFF) != INPUT_REPORT_FULL_ID) {
            return false;
        }

        int flags = 0;

        // Byte 3: Right buttons (Y=0, X=1, B=2, A=3, R=6, ZR=7)
        byte rbtn = data[3];
        if ((rbtn & 0x01) != 0) {
            flags |= ControllerPacket.Y_FLAG;
        }
        if ((rbtn & 0x02) != 0) {
            flags |= ControllerPacket.X_FLAG;
        }
        if ((rbtn & 0x04) != 0) {
            flags |= ControllerPacket.B_FLAG;
        }
        if ((rbtn & 0x08) != 0) {
            flags |= ControllerPacket.A_FLAG;
        }
        if ((rbtn & 0x40) != 0) {
            flags |= ControllerPacket.RB_FLAG;
        }
        outState.rightTrigger = (rbtn & 0x80) != 0 ? 1.0f : 0.0f;

        // Byte 4: Shared buttons (Minus=0, Plus=1, RStick=2, LStick=3, Home=4, Capture=5)
        byte sbtn = data[4];
        if ((sbtn & 0x01) != 0) {
            flags |= ControllerPacket.BACK_FLAG;
        }
        if ((sbtn & 0x02) != 0) {
            flags |= ControllerPacket.PLAY_FLAG;
        }
        if ((sbtn & 0x04) != 0) {
            flags |= ControllerPacket.RS_CLK_FLAG;
        }
        if ((sbtn & 0x08) != 0) {
            flags |= ControllerPacket.LS_CLK_FLAG;
        }
        if ((sbtn & 0x10) != 0) {
            flags |= ControllerPacket.SPECIAL_BUTTON_FLAG;
        }
        if ((sbtn & 0x20) != 0) {
            flags |= ControllerPacket.MISC_FLAG;
        }

        // Byte 5: Left buttons (Down=0, Up=1, Right=2, Left=3, L=6, ZL=7)
        byte lbtn = data[5];
        if ((lbtn & 0x01) != 0) {
            flags |= ControllerPacket.DOWN_FLAG;
        }
        if ((lbtn & 0x02) != 0) {
            flags |= ControllerPacket.UP_FLAG;
        }
        if ((lbtn & 0x04) != 0) {
            flags |= ControllerPacket.RIGHT_FLAG;
        }
        if ((lbtn & 0x08) != 0) {
            flags |= ControllerPacket.LEFT_FLAG;
        }
        if ((lbtn & 0x40) != 0) {
            flags |= ControllerPacket.LB_FLAG;
        }
        outState.leftTrigger = (lbtn & 0x80) != 0 ? 1.0f : 0.0f;

        int lx = unpackStickX(data, 6);
        int ly = unpackStickY(data, 6);
        int rx = unpackStickX(data, 9);
        int ry = unpackStickY(data, 9);

        outState.leftStickX = normalizeStickAxis12Bit(lx);
        outState.leftStickY = -normalizeStickAxis12Bit(ly);
        outState.rightStickX = normalizeStickAxis12Bit(rx);
        outState.rightStickY = -normalizeStickAxis12Bit(ry);
        outState.buttonFlags = flags;
        return true;
    }

    /**
     * Maps an unsigned 16-bit motor strength ({@code 0..65535}) onto the nearest
     * Nintendo Switch HD Rumble step ({@code 0..100}) using the piecewise-logarithmic table.
     *
     * <p>Zero always maps to step {@code 0}; any nonzero input maps into {@code 1..100}
     * monotonically.
     */
    static int encodeAmplitudeStep(short motorStrength) {
        int amp = motorStrength & 0xFFFF;
        if (amp == 0) {
            return 0;
        }
        if (amp >= HD_RUMBLE_AMP_U16[100]) {
            return 100;
        }

        int bestStep = 1;
        int bestDiff = Math.abs(amp - HD_RUMBLE_AMP_U16[1]);
        for (int step = 2; step <= 100; step++) {
            int diff = Math.abs(amp - HD_RUMBLE_AMP_U16[step]);
            if (diff < bestDiff) {
                bestDiff = diff;
                bestStep = step;
            }
            else if (HD_RUMBLE_AMP_U16[step] > amp) {
                break;
            }
        }
        return bestStep;
    }

    /**
     * Encodes one 4-byte Switch Pro HD Rumble bank at resonant neutral frequencies
     * (HF 320 Hz {@code 0x0100}, LF 160 Hz {@code 0x40}).
     *
     * <p>Amplitude {@code 0} writes exact neutral bytes {@code 00 01 40 40}.
     */
    static void encodeRumbleBank(short motorStrength, byte[] out, int offset) {
        int step = encodeAmplitudeStep(motorStrength);
        if (step == 0) {
            System.arraycopy(NEUTRAL_RUMBLE_BANK, 0, out, offset, 4);
            return;
        }

        int hfAmp = (step * 2) & 0xFE;         // 0x02..0xC8
        int lfAmp = (step >> 1) + 0x40;        // 0x40..0x72
        int lfParity = (step & 1) != 0 ? 0x80 : 0x00;

        out[offset] = 0x00;                    // HF freq low byte (320 Hz)
        out[offset + 1] = (byte) (hfAmp | 0x01); // HF amp | HF freq MSB
        out[offset + 2] = (byte) (0x40 | lfParity); // LF freq (160 Hz) | odd-step parity
        out[offset + 3] = (byte) lfAmp;        // LF amp
    }

    /**
     * Builds a 10-byte Switch Pro Output Report {@code 0x10} (rumble-only).
     */
    static byte[] buildRumbleReport(byte seq, short lowFreqMotor, short highFreqMotor) {
        byte[] buf = new byte[RUMBLE_REPORT_LENGTH];
        buf[0] = OUTPUT_REPORT_RUMBLE;
        buf[1] = (byte) (seq & 0x0F);
        encodeRumbleBank(lowFreqMotor, buf, 2);
        encodeRumbleBank(highFreqMotor, buf, 6);
        return buf;
    }

    /**
     * Builds a Switch Pro Output Report {@code 0x01} carrying a subcommand with neutral rumble.
     */
    static byte[] buildSubcommandReport(byte seq, byte subcommand, byte[] args) {
        int argLen = args != null ? args.length : 0;
        byte[] buf = new byte[11 + argLen];
        buf[0] = OUTPUT_REPORT_SUBCMD;
        buf[1] = (byte) (seq & 0x0F);
        System.arraycopy(NEUTRAL_RUMBLE_BANK, 0, buf, 2, 4);
        System.arraycopy(NEUTRAL_RUMBLE_BANK, 0, buf, 6, 4);
        buf[10] = subcommand;
        if (argLen > 0) {
            System.arraycopy(args, 0, buf, 11, argLen);
        }
        return buf;
    }

    private void drainAck() {
        byte[] scratch = new byte[DEFAULT_INPUT_REPORT_SIZE];
        readInputReport(scratch, INIT_TRANSFER_TIMEOUT_MS);
    }

    private void sendSubcommand(byte subcommand, byte[] args) {
        int res;
        int expectedLen;
        synchronized (outputLock) {
            if (isStopped() || outEndpt == null) {
                return;
            }
            byte[] pkt = buildSubcommandReport(packetCounter++, subcommand, args);
            expectedLen = pkt.length;
            res = connection.bulkTransfer(outEndpt, pkt, pkt.length, INIT_TRANSFER_TIMEOUT_MS);
        }
        if (res != expectedLen) {
            LimeLog.warning(String.format("Switch Pro subcommand 0x%02x failed: %d", subcommand & 0xFF, res));
            return;
        }
        drainAck();
    }

    @Override
    protected boolean doInit() {
        byte[] handshake = {OUTPUT_REPORT_USB_CMD, USB_CMD_HANDSHAKE};
        if (writeOutputReport(handshake, INIT_TRANSFER_TIMEOUT_MS) == handshake.length) {
            drainAck();
        }
        else {
            LimeLog.warning("Switch Pro USB handshake (0x80 0x02) failed");
        }

        byte[] forceUsb = {OUTPUT_REPORT_USB_CMD, USB_CMD_FORCE_USB};
        if (writeOutputReport(forceUsb, INIT_TRANSFER_TIMEOUT_MS) != forceUsb.length) {
            LimeLog.warning("Switch Pro USB force-HID command (0x80 0x04) failed");
        }

        // Standard full input report mode 0x30
        sendSubcommand(SUBCMD_SET_INPUT_REPORT_MODE, new byte[]{0x30});
        // Enable HD rumble vibration
        sendSubcommand(SUBCMD_ENABLE_VIBRATION, new byte[]{0x01});
        // Set player 1 indicator LED
        sendSubcommand(SUBCMD_SET_PLAYER_LEDS, new byte[]{0x01});
        return true;
    }

    @Override
    protected boolean handleRead(byte[] buffer, int length, InputState outState) {
        return parseInputReport(buffer, length, outState);
    }

    @Override
    protected void sendStopRumble() {
        synchronized (outputLock) {
            if (outEndpt != null) {
                byte[] data = buildRumbleReport(packetCounter++, (short) 0, (short) 0);
                connection.bulkTransfer(outEndpt, data, data.length, OUTPUT_TRANSFER_TIMEOUT_MS);
            }
        }
    }

    @Override
    public void rumble(short lowFreqMotor, short highFreqMotor) {
        synchronized (outputLock) {
            if (isStopped() || outEndpt == null) {
                return;
            }
            byte[] data = buildRumbleReport(packetCounter++, lowFreqMotor, highFreqMotor);
            int res = connection.bulkTransfer(outEndpt, data, data.length, OUTPUT_TRANSFER_TIMEOUT_MS);
            if (res != data.length && !isStopped()) {
                LimeLog.warning("Switch Pro rumble transfer failed: " + res);
            }
        }
    }
}
