package com.limelight.binding.input.driver;

import com.limelight.nvstream.input.ControllerPacket;
import com.limelight.nvstream.jni.MoonBridge;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

public class DualSenseControllerTest {
    private static final float AXIS_EPS = 0.01f;

    @Test
    public void vidPidMatching() {
        assertTrue(DualSenseController.isSupportedProduct(0x054C, 0x0CE6));
        assertTrue(DualSenseController.isSupportedProduct(0x054C, 0x0DF2));
        assertFalse(DualSenseController.isSupportedProduct(0x054C, 0x09CC));
        assertFalse(DualSenseController.isSupportedProduct(0x054C, 0x05C4));
        assertFalse(DualSenseController.isSupportedProduct(0x057E, 0x2009));
        assertFalse(DualSenseController.isSupportedProduct(0x045E, 0x0B13));
    }

    @Test
    public void metadataReportsPlayStationTypeAndCapabilities() {
        assertEquals(MoonBridge.LI_CTYPE_PS, DualSenseController.CONTROLLER_TYPE);
        assertTrue((DualSenseController.CAPABILITIES & MoonBridge.LI_CCAP_RUMBLE) != 0);
        assertTrue((DualSenseController.CAPABILITIES & MoonBridge.LI_CCAP_ANALOG_TRIGGERS) != 0);
        assertTrue((DualSenseController.CAPABILITIES & MoonBridge.LI_CCAP_RGB_LED) != 0);
        assertTrue((DualSenseController.SUPPORTED_BUTTON_FLAGS & ControllerPacket.TOUCHPAD_FLAG) != 0);
        assertTrue((DualSenseController.SUPPORTED_BUTTON_FLAGS & ControllerPacket.MISC_FLAG) != 0);
    }

    @Test
    public void parseInputReportNeutralState() {
        byte[] report = new byte[64];
        report[0] = 0x01;
        report[1] = (byte) 0x80;
        report[2] = (byte) 0x80;
        report[3] = (byte) 0x80;
        report[4] = (byte) 0x80;
        report[8] = 0x08; // neutral hat

        AbstractHidGamepadController.InputState state = new AbstractHidGamepadController.InputState();
        assertTrue(DualSenseController.parseInputReport(report, report.length, state));
        assertEquals(0, state.buttonFlags);
        assertEquals(0.0f, state.leftStickX, AXIS_EPS);
        assertEquals(0.0f, state.leftStickY, AXIS_EPS);
        assertEquals(0.0f, state.rightStickX, AXIS_EPS);
        assertEquals(0.0f, state.rightStickY, AXIS_EPS);
        assertEquals(0.0f, state.leftTrigger, AXIS_EPS);
        assertEquals(0.0f, state.rightTrigger, AXIS_EPS);
    }

    @Test
    public void parseInputReportSticksAndMoonlightYConvention() {
        byte[] report = new byte[64];
        report[0] = 0x01;
        report[1] = (byte) 0xFF; // LX right (+1)
        report[2] = 0x00;        // LY up (raw 0 -> Android -1 -> Moonlight +0x7FFE)
        report[3] = 0x00;        // RX left (-1)
        report[4] = (byte) 0xFF; // RY down (raw 255 -> Android +1 -> Moonlight -0x7FFE)
        report[5] = (byte) 0x80; // LT half
        report[6] = (byte) 0xFF; // RT full
        report[8] = 0x08;

        AbstractHidGamepadController.InputState state = new AbstractHidGamepadController.InputState();
        assertTrue(DualSenseController.parseInputReport(report, report.length, state));
        assertEquals(1.0f, state.leftStickX, AXIS_EPS);
        assertEquals(-1.0f, state.leftStickY, AXIS_EPS);
        assertEquals(-1.0f, state.rightStickX, AXIS_EPS);
        assertEquals(1.0f, state.rightStickY, AXIS_EPS);
        // Verify ControllerHandler.reportControllerState negation yields Moonlight +up
        short moonlightLeftY = (short) (-state.leftStickY * 0x7FFE);
        short moonlightRightY = (short) (-state.rightStickY * 0x7FFE);
        assertEquals(0x7FFE, moonlightLeftY);
        assertEquals(-0x7FFE, moonlightRightY);
        assertEquals(128.0f / 255.0f, state.leftTrigger, AXIS_EPS);
        assertEquals(1.0f, state.rightTrigger, AXIS_EPS);
    }

    @Test
    public void parseInputReportButtonsAndAllHatDirections() {
        int[] expectedDpad = {
                ControllerPacket.UP_FLAG,
                ControllerPacket.UP_FLAG | ControllerPacket.RIGHT_FLAG,
                ControllerPacket.RIGHT_FLAG,
                ControllerPacket.DOWN_FLAG | ControllerPacket.RIGHT_FLAG,
                ControllerPacket.DOWN_FLAG,
                ControllerPacket.DOWN_FLAG | ControllerPacket.LEFT_FLAG,
                ControllerPacket.LEFT_FLAG,
                ControllerPacket.UP_FLAG | ControllerPacket.LEFT_FLAG,
                0,
        };

        AbstractHidGamepadController.InputState state = new AbstractHidGamepadController.InputState();
        byte[] report = new byte[64];
        report[0] = 0x01;
        for (int hat = 0; hat < expectedDpad.length; hat++) {
            report[8] = (byte) hat;
            assertTrue(DualSenseController.parseInputReport(report, report.length, state));
            assertEquals("hat=" + hat, expectedDpad[hat], state.buttonFlags);
        }

        // All face + shoulder + menu + PS + touchpad + mute
        report[8] = (byte) (0x08 | 0x10 | 0x20 | 0x40 | 0x80);
        report[9] = (byte) (0x01 | 0x02 | 0x04 | 0x08 | 0x10 | 0x20 | 0x40 | 0x80);
        report[10] = (byte) (0x01 | 0x02 | 0x04);
        assertTrue(DualSenseController.parseInputReport(report, report.length, state));

        int expectedAll =
                ControllerPacket.X_FLAG | ControllerPacket.A_FLAG |
                        ControllerPacket.B_FLAG | ControllerPacket.Y_FLAG |
                        ControllerPacket.LB_FLAG | ControllerPacket.RB_FLAG |
                        ControllerPacket.BACK_FLAG | ControllerPacket.PLAY_FLAG |
                        ControllerPacket.LS_CLK_FLAG | ControllerPacket.RS_CLK_FLAG |
                        ControllerPacket.SPECIAL_BUTTON_FLAG | ControllerPacket.TOUCHPAD_FLAG |
                        ControllerPacket.MISC_FLAG;
        assertEquals(expectedAll, state.buttonFlags);
    }

    @Test
    public void parseInputReportRejectsInvalidPackets() {
        AbstractHidGamepadController.InputState state = new AbstractHidGamepadController.InputState();
        state.buttonFlags = ControllerPacket.A_FLAG;

        assertFalse(DualSenseController.parseInputReport(null, 64, state));
        assertFalse(DualSenseController.parseInputReport(new byte[10], 10, state));
        byte[] wrongId = new byte[64];
        wrongId[0] = 0x02;
        assertFalse(DualSenseController.parseInputReport(wrongId, wrongId.length, state));
        assertEquals(ControllerPacket.A_FLAG, state.buttonFlags);
    }

    @Test
    public void firmwareVersionDetectionAndEnhancedRumbleFlag() {
        byte[] fw = new byte[64];
        fw[0] = 0x20;
        fw[44] = 0x23;
        fw[45] = 0x02;
        assertEquals(0x0223, DualSenseController.parseFirmwareUpdateVersion(fw, fw.length));
        assertFalse(DualSenseController.shouldUseEnhancedRumble(0x0223));

        fw[44] = 0x24;
        fw[45] = 0x02;
        assertEquals(0x0224, DualSenseController.parseFirmwareUpdateVersion(fw, fw.length));
        assertTrue(DualSenseController.shouldUseEnhancedRumble(0x0224));

        fw[44] = 0x00;
        fw[45] = 0x05;
        assertEquals(0x0500, DualSenseController.parseFirmwareUpdateVersion(fw, fw.length));
        assertTrue(DualSenseController.shouldUseEnhancedRumble(0x0500));

        assertEquals(-1, DualSenseController.parseFirmwareUpdateVersion(fw, 45));
        assertFalse(DualSenseController.shouldUseEnhancedRumble(-1));
        fw[0] = 0x05;
        assertEquals(-1, DualSenseController.parseFirmwareUpdateVersion(fw, fw.length));
    }

    @Test
    public void buildRumbleReportLegacyAndEnhancedAndStop() {
        byte[] legacy = DualSenseController.buildRumbleReport((short) 0x8000, (short) 0x4000, false);
        assertEquals(48, legacy.length);
        assertEquals(0x02, legacy[0] & 0xFF);
        assertEquals(0x03, legacy[1] & 0xFF);
        assertEquals(0x00, legacy[39] & 0xFF);
        assertEquals(0x40, legacy[3] & 0xFF); // high freq / right
        assertEquals(0x80, legacy[4] & 0xFF); // low freq / left

        byte[] enhanced = DualSenseController.buildRumbleReport((short) 0xFFFF, (short) 0x2000, true);
        assertEquals(48, enhanced.length);
        assertEquals(0x02, enhanced[0] & 0xFF);
        assertEquals(0x02, enhanced[1] & 0xFF);
        assertEquals(0x04, enhanced[39] & 0xFF);
        assertEquals(0x20, enhanced[3] & 0xFF);
        assertEquals(0xFF, enhanced[4] & 0xFF);

        byte[] stopEnhanced = DualSenseController.buildRumbleReport((short) 0, (short) 0, true);
        assertEquals(0x02, stopEnhanced[1] & 0xFF);
        assertEquals(0x04, stopEnhanced[39] & 0xFF);
        assertEquals(0, stopEnhanced[3]);
        assertEquals(0, stopEnhanced[4]);

        byte[] stopLegacy = DualSenseController.buildRumbleReport((short) 0, (short) 0, false);
        assertEquals(0x03, stopLegacy[1] & 0xFF);
        assertEquals(0, stopLegacy[39]);
        assertEquals(0, stopLegacy[3]);
        assertEquals(0, stopLegacy[4]);
    }

    @Test
    public void buildLedReportEncodesRgbLightbar() {
        byte[] led = DualSenseController.buildLedReport((byte) 0x12, (byte) 0x34, (byte) 0xFE);
        assertEquals(48, led.length);
        assertEquals(0x02, led[0] & 0xFF);
        assertEquals(0x00, led[1] & 0xFF);
        assertEquals(0x04, led[2] & 0xFF);
        assertEquals(0x12, led[45] & 0xFF);
        assertEquals(0x34, led[46] & 0xFF);
        assertEquals(0xFE, led[47] & 0xFF);
    }
}
