package com.limelight.binding.input.driver;

import com.limelight.nvstream.input.ControllerPacket;
import com.limelight.nvstream.jni.MoonBridge;

import org.junit.Test;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

public class SwitchProControllerTest {
    private static final float AXIS_EPS = 0.01f;

    private static void packStick(byte[] buf, int offset, int x, int y) {
        x &= 0x0FFF;
        y &= 0x0FFF;
        buf[offset] = (byte) (x & 0xFF);
        buf[offset + 1] = (byte) (((x >> 8) & 0x0F) | ((y & 0x0F) << 4));
        buf[offset + 2] = (byte) ((y >> 4) & 0xFF);
    }

    @Test
    public void vidPidMatching() {
        assertTrue(SwitchProController.isSupportedProduct(0x057E, 0x2009));
        assertFalse(SwitchProController.isSupportedProduct(0x057E, 0x2006));
        assertFalse(SwitchProController.isSupportedProduct(0x054C, 0x0CE6));
        assertFalse(SwitchProController.isSupportedProduct(0x20D6, 0x2009));
    }

    @Test
    public void capabilitiesAdvertiseRumbleOnly() {
        assertEquals(MoonBridge.LI_CTYPE_NINTENDO, SwitchProController.CONTROLLER_TYPE);
        assertEquals(MoonBridge.LI_CCAP_RUMBLE, SwitchProController.CAPABILITIES);
        assertEquals(0, SwitchProController.CAPABILITIES & MoonBridge.LI_CCAP_ANALOG_TRIGGERS);
        assertEquals(0, SwitchProController.CAPABILITIES & MoonBridge.LI_CCAP_RGB_LED);
    }

    @Test
    public void parseInputReportIgnoresNonInputReports() {
        AbstractHidGamepadController.InputState state = new AbstractHidGamepadController.InputState();
        state.buttonFlags = ControllerPacket.X_FLAG;
        state.leftStickX = 0.5f;

        byte[] usb0x81 = new byte[64];
        usb0x81[0] = (byte) 0x81;
        assertFalse(SwitchProController.parseInputReport(usb0x81, usb0x81.length, state));
        assertEquals(ControllerPacket.X_FLAG, state.buttonFlags);
        assertEquals(0.5f, state.leftStickX, AXIS_EPS);

        byte[] unknown = new byte[64];
        unknown[0] = 0x55;
        assertFalse(SwitchProController.parseInputReport(unknown, unknown.length, state));
        assertEquals(ControllerPacket.X_FLAG, state.buttonFlags);

        assertFalse(SwitchProController.parseInputReport(null, 64, state));
        assertFalse(SwitchProController.parseInputReport(new byte[11], 11, state));
    }

    @Test
    public void parseSubcommandReply0x21ExtractsButtonsAndSticks() {
        byte[] reply = new byte[64];
        reply[0] = 0x21;
        reply[3] = (byte) (0x08 | 0x80); // A + ZR
        reply[4] = 0x02;        // Plus
        reply[5] = 0x01 | 0x40; // Down + L
        packStick(reply, 6, 4095, 2048);
        packStick(reply, 9, 2048, 0);
        reply[13] = (byte) 0x80;
        reply[14] = 0x03;

        AbstractHidGamepadController.InputState state = new AbstractHidGamepadController.InputState();
        assertTrue(SwitchProController.parseInputReport(reply, reply.length, state));
        assertEquals(
                ControllerPacket.A_FLAG | ControllerPacket.PLAY_FLAG | ControllerPacket.DOWN_FLAG | ControllerPacket.LB_FLAG,
                state.buttonFlags);
        assertEquals(0.0f, state.leftTrigger, 0.0001f);
        assertEquals(1.0f, state.rightTrigger, 0.0001f);
        assertEquals(1.0f, state.leftStickX, AXIS_EPS);
        assertEquals(0.0f, state.leftStickY, AXIS_EPS);
        assertEquals(0.0f, state.rightStickX, AXIS_EPS);
        assertEquals(1.0f, state.rightStickY, AXIS_EPS);
    }

    @Test
    public void parseSimpleInputReport0x3FButtonsHatAndAxes() {
        byte[] report = new byte[12];
        report[0] = 0x3F;
        report[1] = (byte) 0xFF; // B,A,Y,X,L,R,ZL,ZR
        report[2] = 0x3F;        // -,+,LS,RS,Home,Capture
        report[3] = 0x01;        // Hat NE (high nibble ignored even if dirty)
        report[3] |= (byte) 0xF0;
        // LX=65535 (+1), LY=0 (up -> Android -1 -> Moonlight +0x7FFE)
        report[4] = (byte) 0xFF;
        report[5] = (byte) 0xFF;
        report[6] = 0x00;
        report[7] = 0x00;
        // RX=0 (-1), RY=65535 (down -> Android +1 -> Moonlight -0x7FFE)
        report[8] = 0x00;
        report[9] = 0x00;
        report[10] = (byte) 0xFF;
        report[11] = (byte) 0xFF;

        AbstractHidGamepadController.InputState state = new AbstractHidGamepadController.InputState();
        assertTrue(SwitchProController.parseInputReport(report, report.length, state));

        int expected =
                ControllerPacket.B_FLAG | ControllerPacket.A_FLAG |
                        ControllerPacket.Y_FLAG | ControllerPacket.X_FLAG |
                        ControllerPacket.LB_FLAG | ControllerPacket.RB_FLAG |
                        ControllerPacket.BACK_FLAG | ControllerPacket.PLAY_FLAG |
                        ControllerPacket.LS_CLK_FLAG | ControllerPacket.RS_CLK_FLAG |
                        ControllerPacket.SPECIAL_BUTTON_FLAG | ControllerPacket.MISC_FLAG |
                        ControllerPacket.UP_FLAG | ControllerPacket.RIGHT_FLAG;
        assertEquals(expected, state.buttonFlags);
        assertEquals(1.0f, state.leftTrigger, 0.0001f);
        assertEquals(1.0f, state.rightTrigger, 0.0001f);
        assertEquals(1.0f, state.leftStickX, AXIS_EPS);
        assertEquals(-1.0f, state.leftStickY, AXIS_EPS);
        assertEquals(-1.0f, state.rightStickX, AXIS_EPS);
        assertEquals(1.0f, state.rightStickY, AXIS_EPS);
        assertEquals(0x7FFE, (short) (-state.leftStickY * 0x7FFE));
        assertEquals(-0x7FFE, (short) (-state.rightStickY * 0x7FFE));

        // Neutral hat (8) and centered sticks (0x8000).
        byte[] neutral = {0x3F, 0x00, 0x00, 0x08, 0x00, (byte) 0x80, 0x00, (byte) 0x80, 0x00, (byte) 0x80, 0x00, (byte) 0x80};
        assertTrue(SwitchProController.parseInputReport(neutral, neutral.length, state));
        assertEquals(0, state.buttonFlags);
        assertEquals(0.0f, state.leftTrigger, 0.0001f);
        assertEquals(0.0f, state.rightTrigger, 0.0001f);
        assertEquals(0.0f, state.leftStickX, AXIS_EPS);
        assertEquals(0.0f, state.leftStickY, AXIS_EPS);
        assertEquals(0.0f, state.rightStickX, AXIS_EPS);
        assertEquals(0.0f, state.rightStickY, AXIS_EPS);
    }

    @Test
    public void parseInputReportButtonsAndDigitalTriggers() {
        byte[] report = new byte[64];
        report[0] = 0x30;
        report[3] = (byte) (0x01 | 0x02 | 0x04 | 0x08 | 0x40 | 0x80); // Y,X,B,A,R,ZR
        report[4] = (byte) (0x01 | 0x02 | 0x04 | 0x08 | 0x10 | 0x20); // -,+,RS,LS,Home,Capture
        report[5] = (byte) (0x01 | 0x02 | 0x04 | 0x08 | 0x40 | 0x80); // D,U,R,L,L,ZL
        packStick(report, 6, 2048, 2048);
        packStick(report, 9, 2048, 2048);

        AbstractHidGamepadController.InputState state = new AbstractHidGamepadController.InputState();
        assertTrue(SwitchProController.parseInputReport(report, report.length, state));

        int expected =
                ControllerPacket.Y_FLAG | ControllerPacket.X_FLAG |
                        ControllerPacket.B_FLAG | ControllerPacket.A_FLAG |
                        ControllerPacket.RB_FLAG |
                        ControllerPacket.BACK_FLAG | ControllerPacket.PLAY_FLAG |
                        ControllerPacket.RS_CLK_FLAG | ControllerPacket.LS_CLK_FLAG |
                        ControllerPacket.SPECIAL_BUTTON_FLAG | ControllerPacket.MISC_FLAG |
                        ControllerPacket.DOWN_FLAG | ControllerPacket.UP_FLAG |
                        ControllerPacket.RIGHT_FLAG | ControllerPacket.LEFT_FLAG |
                        ControllerPacket.LB_FLAG;
        assertEquals(expected, state.buttonFlags);
        assertEquals(1.0f, state.leftTrigger, 0.0001f);
        assertEquals(1.0f, state.rightTrigger, 0.0001f);
        assertEquals(0.0f, state.leftStickX, AXIS_EPS);
        assertEquals(0.0f, state.leftStickY, AXIS_EPS);
        assertEquals(0.0f, state.rightStickX, AXIS_EPS);
        assertEquals(0.0f, state.rightStickY, AXIS_EPS);
    }

    @Test
    public void parseInputReportUnpacks12BitSticksWithMoonlightYConvention() {
        byte[] report = new byte[64];
        report[0] = 0x30;
        packStick(report, 6, 4095, 4095); // LX right (+1), LY raw up (4095 -> Android -1 -> Moonlight +0x7FFE)
        packStick(report, 9, 0, 0);       // RX left (-1), RY raw down (0 -> Android +1 -> Moonlight -0x7FFE)

        AbstractHidGamepadController.InputState state = new AbstractHidGamepadController.InputState();
        assertTrue(SwitchProController.parseInputReport(report, report.length, state));
        assertEquals(1.0f, state.leftStickX, AXIS_EPS);
        assertEquals(-1.0f, state.leftStickY, AXIS_EPS);
        assertEquals(-1.0f, state.rightStickX, AXIS_EPS);
        assertEquals(1.0f, state.rightStickY, AXIS_EPS);

        assertEquals(0x7FFE, (short) (-state.leftStickY * 0x7FFE));
        assertEquals(-0x7FFE, (short) (-state.rightStickY * 0x7FFE));
        assertEquals(0.0f, state.leftTrigger, 0.0001f);
        assertEquals(0.0f, state.rightTrigger, 0.0001f);
    }

    @Test
    public void hdRumbleEncodingNeutralMidMaxAndMonotonic() {
        // Zero produces exact neutral bytes 00 01 40 40
        byte[] neutral = SwitchProController.buildRumbleReport((byte) 0x13, (short) 0, (short) 0);
        assertEquals(10, neutral.length);
        assertEquals(0x10, neutral[0] & 0xFF);
        assertEquals(0x03, neutral[1] & 0xFF); // masked to 4-bit counter
        assertArrayEquals(new byte[]{0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40},
                new byte[]{neutral[2], neutral[3], neutral[4], neutral[5],
                        neutral[6], neutral[7], neutral[8], neutral[9]});

        // Max (0xFFFF) encodes to step 100 -> HF amp 0xC8 (| 0x01 = 0xC9), LF amp 0x72, parity 0
        byte[] max = SwitchProController.buildRumbleReport((byte) 0x01, (short) 0xFFFF, (short) 0xFFFF);
        assertEquals(0x00, max[2] & 0xFF);
        assertEquals(0xC9, max[3] & 0xFF);
        assertEquals(0xC8, max[3] & 0xFE);
        assertEquals(0x40, max[4] & 0xFF);
        assertEquals(0x72, max[5] & 0xFF);
        assertEquals(0x00, max[6] & 0xFF);
        assertEquals(0xC9, max[7] & 0xFF);
        assertEquals(0x40, max[8] & 0xFF);
        assertEquals(0x72, max[9] & 0xFF);

        // Minimal nonzero produces step 1 -> HF 0x02|0x01=0x03, LF parity 0x80|0x40=0xC0, LF amp 0x40
        byte[] min = SwitchProController.buildRumbleReport((byte) 0x02, (short) 1, (short) 0);
        assertEquals(0x03, min[3] & 0xFF);
        assertEquals(0xC0, min[4] & 0xFF);
        assertEquals(0x40, min[5] & 0xFF);
        assertArrayEquals(new byte[]{0x00, 0x01, 0x40, 0x40},
                new byte[]{min[6], min[7], min[8], min[9]});

        // Monotonic step curve across full 0..65535 range and round-trip decode check
        int prevStep = -1;
        for (int v = 0; v <= 65535; v += 257) {
            int step = SwitchProController.encodeAmplitudeStep((short) v);
            assertTrue("non-monotonic at v=" + v + ": " + prevStep + " -> " + step, step >= prevStep);
            prevStep = step;

            byte[] bank = new byte[4];
            SwitchProController.encodeRumbleBank((short) v, bank, 0);
            int decodedHf = (bank[1] & 0xFE) >> 1;
            int decodedLf = ((bank[3] - 0x40) << 1) | ((bank[2] & 0x80) != 0 ? 1 : 0);
            assertEquals("HF step round-trip at v=" + v, step, decodedHf);
            assertEquals("LF step round-trip at v=" + v, step, decodedLf);
        }

        // Exact table mid-value check
        int step50 = SwitchProController.encodeAmplitudeStep((short) SwitchProController.HD_RUMBLE_AMP_U16[50]);
        assertEquals(50, step50);
    }

    @Test
    public void buildSubcommandReportIsPaddedTo64BytesAndContainsNeutralRumble() {
        byte[] pkt = SwitchProController.buildSubcommandReport((byte) 0x25, (byte) 0x03, new byte[]{0x30});
        assertEquals(64, pkt.length);
        assertEquals(0x01, pkt[0] & 0xFF);
        assertEquals(0x05, pkt[1] & 0xFF);
        assertArrayEquals(new byte[]{0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40},
                new byte[]{pkt[2], pkt[3], pkt[4], pkt[5], pkt[6], pkt[7], pkt[8], pkt[9]});
        assertEquals(0x03, pkt[10] & 0xFF);
        assertEquals(0x30, pkt[11] & 0xFF);
        for (int i = 12; i < pkt.length; i++) {
            assertEquals("byte " + i + " should be zero-padded", 0, pkt[i]);
        }
    }

    @Test
    public void buildUsbCommandReportIsPaddedTo64Bytes() {
        byte[] pkt = SwitchProController.buildUsbCommandReport(SwitchProController.USB_CMD_STATUS);
        assertEquals(64, pkt.length);
        assertEquals(0x80, pkt[0] & 0xFF);
        assertEquals(0x01, pkt[1] & 0xFF);
        for (int i = 2; i < pkt.length; i++) {
            assertEquals(0, pkt[i]);
        }
    }

    @Test
    public void matchesPhysicalGamepadInputIgnoresNonGamepadDevices() {
        assertTrue(UsbDriverService.matchesPhysicalGamepadInput(0x057E, 0x2009, 0x057E, 0x2009, true));
        assertFalse(UsbDriverService.matchesPhysicalGamepadInput(0x057E, 0x2009, 0x057E, 0x2009, false));
        assertFalse(UsbDriverService.matchesPhysicalGamepadInput(0x057E, 0x2009, 0x054C, 0x0CE6, true));
    }
}
