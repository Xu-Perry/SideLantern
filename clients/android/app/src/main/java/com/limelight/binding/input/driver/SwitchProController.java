package com.limelight.binding.input.driver;

import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;
import android.os.SystemClock;

import com.limelight.LimeLog;
import com.limelight.nvstream.input.ControllerPacket;
import com.limelight.nvstream.jni.MoonBridge;

/**
 * Native USB HID driver for the Nintendo Switch Pro Controller ({@code 057E:2009}).
 */
public class SwitchProController extends AbstractHidGamepadController {
    static final int VENDOR_ID_NINTENDO = 0x057E;
    static final int PRODUCT_ID_SWITCH_PRO = 0x2009;

    static final int INPUT_REPORT_SUBCMD_REPLY_ID = 0x21;
    static final int INPUT_REPORT_FULL_ID = 0x30;
    static final int INPUT_REPORT_SIMPLE_ID = 0x3F;
    static final int INPUT_REPORT_USB_REPLY_ID = 0x81;
    static final int INPUT_REPORT_MIN_LENGTH = 12;

    static final byte OUTPUT_REPORT_SUBCMD = 0x01;
    static final byte OUTPUT_REPORT_RUMBLE = 0x10;
    static final byte OUTPUT_REPORT_USB_CMD = (byte) 0x80;

    static final byte USB_CMD_STATUS = 0x01;
    static final byte USB_CMD_HANDSHAKE = 0x02;
    static final byte USB_CMD_BAUDRATE_3M = 0x03;
    static final byte USB_CMD_FORCE_USB = 0x04;

    static final byte SUBCMD_SET_INPUT_REPORT_MODE = 0x03;
    static final byte SUBCMD_SET_PLAYER_LEDS = 0x30;
    static final byte SUBCMD_ENABLE_VIBRATION = 0x48;

    static final int RUMBLE_REPORT_LENGTH = 10;
    static final int OUTPUT_SUBCMD_REPORT_LENGTH = 64;
    static final int OUTPUT_USB_CMD_REPORT_LENGTH = 64;
    private static final int MAX_REPLY_DRAIN_READS = 8;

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
     * Normalizes a 16-bit unsigned simple-HID stick axis ({@code 0..65535}, center {@code 32768})
     * into {@code -1.0f..1.0f}.
     */
    static float normalizeStickAxisU16(int raw) {
        return PlayStationHidHelper.clampUnit((raw - 32768) / 32767.0f);
    }

    private static int readLe16(byte[] data, int offset) {
        return (data[offset] & 0xFF) | ((data[offset + 1] & 0xFF) << 8);
    }

    /**
     * Parses a Switch Pro full ({@code 0x30}) or subcommand-reply ({@code 0x21})
     * header containing buttons and 12-bit sticks at bytes {@code 3..11}.
     */
    private static boolean parseFullButtonAndStickReport(byte[] data, InputState outState) {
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
     * Parses a Switch Pro simple HID Input Report ({@code 0x3F}, 12 bytes) into {@code outState}.
     *
     * <p>Simple HID Y axes use standard HID +down convention (matching Android {@code AXIS_Y}),
     * so they are normalized without negation.
     */
    private static boolean parseSimpleInputReport(byte[] data, InputState outState) {
        int flags = 0;

        // Byte 1: B, A, Y, X, L, R, ZL, ZR
        byte b1 = data[1];
        if ((b1 & 0x01) != 0) {
            flags |= ControllerPacket.B_FLAG;
        }
        if ((b1 & 0x02) != 0) {
            flags |= ControllerPacket.A_FLAG;
        }
        if ((b1 & 0x04) != 0) {
            flags |= ControllerPacket.Y_FLAG;
        }
        if ((b1 & 0x08) != 0) {
            flags |= ControllerPacket.X_FLAG;
        }
        if ((b1 & 0x10) != 0) {
            flags |= ControllerPacket.LB_FLAG;
        }
        if ((b1 & 0x20) != 0) {
            flags |= ControllerPacket.RB_FLAG;
        }
        outState.leftTrigger = (b1 & 0x40) != 0 ? 1.0f : 0.0f;
        outState.rightTrigger = (b1 & 0x80) != 0 ? 1.0f : 0.0f;

        // Byte 2: Minus, Plus, LS, RS, Home, Capture
        byte b2 = data[2];
        if ((b2 & 0x01) != 0) {
            flags |= ControllerPacket.BACK_FLAG;
        }
        if ((b2 & 0x02) != 0) {
            flags |= ControllerPacket.PLAY_FLAG;
        }
        if ((b2 & 0x04) != 0) {
            flags |= ControllerPacket.LS_CLK_FLAG;
        }
        if ((b2 & 0x08) != 0) {
            flags |= ControllerPacket.RS_CLK_FLAG;
        }
        if ((b2 & 0x10) != 0) {
            flags |= ControllerPacket.SPECIAL_BUTTON_FLAG;
        }
        if ((b2 & 0x20) != 0) {
            flags |= ControllerPacket.MISC_FLAG;
        }

        // Byte 3: Hat switch (0..7 clockwise from North, >= 8 neutral). Mask low nibble only.
        flags |= PlayStationHidHelper.parseHatAndFaceButtons((byte) (data[3] & 0x0F));

        outState.leftStickX = normalizeStickAxisU16(readLe16(data, 4));
        outState.leftStickY = normalizeStickAxisU16(readLe16(data, 6));
        outState.rightStickX = normalizeStickAxisU16(readLe16(data, 8));
        outState.rightStickY = normalizeStickAxisU16(readLe16(data, 10));
        outState.buttonFlags = flags;
        return true;
    }

    /**
     * Parses a Switch Pro Input Report ({@code 0x30} full, {@code 0x21} subcommand reply,
     * or {@code 0x3F} simple HID) into {@code outState}.
     *
     * <p>Non-input reports (such as {@code 0x81} USB handshake replies) return {@code false}
     * without modifying {@code outState}.
     *
     * <p>Nintendo label order is preserved for face buttons (A/B/X/Y), matching the host
     * encoder in {@code sidelantern_hid_reports.cpp}. Raw {@code 0x30}/{@code 0x21} Y is +up,
     * so it is negated into Android {@code AXIS_Y} (+down) convention for
     * {@link com.limelight.binding.input.ControllerHandler#reportControllerState}, which
     * negates Y back to Moonlight +up.
     */
    static boolean parseInputReport(byte[] data, int length, InputState outState) {
        if (data == null || outState == null || length < INPUT_REPORT_MIN_LENGTH || data.length < INPUT_REPORT_MIN_LENGTH) {
            return false;
        }
        int reportId = data[0] & 0xFF;
        if (reportId == INPUT_REPORT_FULL_ID || reportId == INPUT_REPORT_SUBCMD_REPLY_ID) {
            return parseFullButtonAndStickReport(data, outState);
        }
        if (reportId == INPUT_REPORT_SIMPLE_ID) {
            return parseSimpleInputReport(data, outState);
        }
        return false;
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
     * Builds a 64-byte Switch Pro USB proprietary command Output Report {@code 0x80}.
     */
    static byte[] buildUsbCommandReport(byte usbCommand) {
        byte[] buf = new byte[OUTPUT_USB_CMD_REPORT_LENGTH];
        buf[0] = OUTPUT_REPORT_USB_CMD;
        buf[1] = usbCommand;
        return buf;
    }

    /**
     * Builds a 64-byte zero-padded Switch Pro Output Report {@code 0x01} carrying a
     * subcommand with neutral rumble.
     */
    static byte[] buildSubcommandReport(byte seq, byte subcommand, byte[] args) {
        int argLen = args != null ? args.length : 0;
        int len = Math.max(OUTPUT_SUBCMD_REPORT_LENGTH, 11 + argLen);
        byte[] buf = new byte[len];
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

    private int resolveOutputReportLength(int baseLength) {
        if (outEndpt != null) {
            int maxPacket = outEndpt.getMaxPacketSize();
            if (maxPacket > 0 && maxPacket < baseLength) {
                return maxPacket;
            }
        }
        return baseLength;
    }

    private int writePaddedOutputReport(byte[] pkt) {
        int sendLen = resolveOutputReportLength(pkt.length);
        synchronized (outputLock) {
            if (isStopped() || outEndpt == null) {
                return -1;
            }
            return connection.bulkTransfer(outEndpt, pkt, sendLen, INIT_TRANSFER_TIMEOUT_MS);
        }
    }

    private boolean waitForReply(int expectedReportId, int expectedCmdOrSubcmd, int timeoutMs) {
        byte[] scratch = new byte[DEFAULT_INPUT_REPORT_SIZE];
        long deadline = SystemClock.uptimeMillis() + timeoutMs;
        int drained = 0;

        for (int attempt = 0; attempt < MAX_REPLY_DRAIN_READS; attempt++) {
            long remaining = deadline - SystemClock.uptimeMillis();
            if (remaining <= 0) {
                break;
            }
            int res = readInputReport(scratch, (int) remaining);
            if (res <= 0) {
                break;
            }
            int reportId = scratch[0] & 0xFF;
            if (reportId == expectedReportId) {
                boolean match = (expectedReportId == INPUT_REPORT_USB_REPLY_ID && res >= 2 && (scratch[1] & 0xFF) == expectedCmdOrSubcmd) ||
                        (expectedReportId == INPUT_REPORT_SUBCMD_REPLY_ID && res >= 15 && (scratch[14] & 0xFF) == expectedCmdOrSubcmd);
                if (match) {
                    LimeLog.info(String.format("Switch Pro reply 0x%02x cmd=0x%02x len=%d",
                            reportId, expectedCmdOrSubcmd, res));
                    return true;
                }
            }
            if (drained < 3) {
                LimeLog.info(String.format("Switch Pro drained report 0x%02x len=%d while awaiting 0x%02x/0x%02x",
                        reportId, res, expectedReportId, expectedCmdOrSubcmd));
                drained++;
            }
        }
        return false;
    }

    private boolean sendUsbCommand(byte usbCommand, boolean expectReply) {
        byte[] pkt = buildUsbCommandReport(usbCommand);
        int res = writePaddedOutputReport(pkt);
        if (res < 2) {
            LimeLog.warning(String.format("Switch Pro USB cmd 0x80 0x%02x failed: %d", usbCommand & 0xFF, res));
            return false;
        }
        if (expectReply) {
            boolean acked = waitForReply(INPUT_REPORT_USB_REPLY_ID, usbCommand & 0xFF, INIT_TRANSFER_TIMEOUT_MS);
            if (!acked) {
                LimeLog.info(String.format("Switch Pro USB cmd 0x80 0x%02x wrote %d bytes without 0x81 reply",
                        usbCommand & 0xFF, res));
            }
        }
        return true;
    }

    private boolean sendSubcommand(byte subcommand, byte[] args) {
        byte[] pkt = buildSubcommandReport(packetCounter++, subcommand, args);
        int res = writePaddedOutputReport(pkt);
        if (res < 11 + (args != null ? args.length : 0)) {
            LimeLog.warning(String.format("Switch Pro subcommand 0x%02x failed: %d", subcommand & 0xFF, res));
            return false;
        }
        boolean acked = waitForReply(INPUT_REPORT_SUBCMD_REPLY_ID, subcommand & 0xFF, INIT_TRANSFER_TIMEOUT_MS);
        if (!acked) {
            LimeLog.info(String.format("Switch Pro subcommand 0x%02x wrote %d bytes without 0x21 ACK",
                    subcommand & 0xFF, res));
        }
        return true;
    }

    @Override
    protected boolean doInit() {
        int successfulWrites = 0;

        // Standard Switch Pro USB init sequence; tolerate clones skipping optional 0x01/0x03 replies.
        if (sendUsbCommand(USB_CMD_STATUS, true)) {
            successfulWrites++;
        }
        if (sendUsbCommand(USB_CMD_HANDSHAKE, true)) {
            successfulWrites++;
        }
        if (sendUsbCommand(USB_CMD_BAUDRATE_3M, true)) {
            successfulWrites++;
        }
        if (sendUsbCommand(USB_CMD_HANDSHAKE, true)) {
            successfulWrites++;
        }
        if (sendUsbCommand(USB_CMD_FORCE_USB, false)) {
            successfulWrites++;
        }

        // Standard full input report mode 0x30 (parser also accepts 0x3F / 0x21 fallback)
        if (sendSubcommand(SUBCMD_SET_INPUT_REPORT_MODE, new byte[]{0x30})) {
            successfulWrites++;
        }
        // Enable HD rumble vibration
        if (sendSubcommand(SUBCMD_ENABLE_VIBRATION, new byte[]{0x01})) {
            successfulWrites++;
        }
        // Set player 1 indicator LED
        if (sendSubcommand(SUBCMD_SET_PLAYER_LEDS, new byte[]{0x01})) {
            successfulWrites++;
        }

        if (successfulWrites == 0) {
            LimeLog.warning("Switch Pro USB init failed: all handshake and subcommand writes failed");
            return false;
        }
        LimeLog.info("Switch Pro USB init finished with " + successfulWrites + "/8 writes succeeded");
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
