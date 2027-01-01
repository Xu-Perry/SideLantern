package com.limelight.binding.input.driver;

import com.limelight.nvstream.input.ControllerPacket;
import com.limelight.nvstream.jni.MoonBridge;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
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

    @Test
    public void buildAdaptiveTriggerReportMapsLeftAndRightOffsetsWithoutSwapping() {
        byte[] leftParams = new byte[] {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19};
        byte[] rightParams = new byte[] {(byte) 0xA0, (byte) 0xA1, (byte) 0xA2, (byte) 0xA3, (byte) 0xA4,
                (byte) 0xA5, (byte) 0xA6, (byte) 0xA7, (byte) 0xA8, (byte) 0xA9};

        byte bothFlags = (byte) (MoonBridge.DS_EFFECT_LEFT_TRIGGER | MoonBridge.DS_EFFECT_RIGHT_TRIGGER);
        byte[] both = DualSenseController.buildAdaptiveTriggerReport(
                bothFlags, (byte) 0x21, (byte) 0x25, leftParams, rightParams);
        assertNotNull(both);
        assertEquals(48, both.length);
        assertEquals(0x02, both[0] & 0xFF);
        assertEquals(0x0C, both[1] & 0xFF); // Only right (0x04) + left (0x08), no rumble bits
        assertEquals(0x00, both[2] & 0xFF); // No lightbar bits
        assertEquals(0x00, both[39] & 0xFF); // No enhanced rumble bits

        // Right trigger occupies bytes 11..21
        assertEquals(0x25, both[11] & 0xFF);
        for (int i = 0; i < 10; i++) {
            assertEquals(rightParams[i], both[12 + i]);
        }

        // Left trigger occupies bytes 22..32
        assertEquals(0x21, both[22] & 0xFF);
        for (int i = 0; i < 10; i++) {
            assertEquals(leftParams[i], both[23 + i]);
        }
    }

    @Test
    public void buildAdaptiveTriggerReportSingleSideMaskingAndEdgeCases() {
        byte[] rightOnly = DualSenseController.buildAdaptiveTriggerReport(
                (byte) (MoonBridge.DS_EFFECT_RIGHT_TRIGGER | 0xF0),
                (byte) 0x21, (byte) 0x26,
                new byte[] {0x11, 0x22}, new byte[] {0x33, 0x44});
        assertNotNull(rightOnly);
        assertEquals(0x04, rightOnly[1] & 0xFF); // Unknown bits masked out
        assertEquals(0x26, rightOnly[11] & 0xFF);
        assertEquals(0x33, rightOnly[12] & 0xFF);
        assertEquals(0x44, rightOnly[13] & 0xFF);
        assertEquals(0x00, rightOnly[14] & 0xFF); // Zero-padded past short array
        assertEquals(0x00, rightOnly[22] & 0xFF); // Left trigger untouched

        byte[] oversized = new byte[16];
        for (int i = 0; i < oversized.length; i++) {
            oversized[i] = (byte) (i + 1);
        }
        byte[] leftOnly = DualSenseController.buildAdaptiveTriggerReport(
                MoonBridge.DS_EFFECT_LEFT_TRIGGER, (byte) 0x02, (byte) 0x25, oversized, null);
        assertNotNull(leftOnly);
        assertEquals(0x08, leftOnly[1] & 0xFF);
        assertEquals(0x00, leftOnly[11] & 0xFF); // Right trigger untouched
        assertEquals(0x02, leftOnly[22] & 0xFF);
        assertEquals(1, leftOnly[23] & 0xFF);
        assertEquals(10, leftOnly[32] & 0xFF);
        assertEquals(0, leftOnly[33] & 0xFF); // Never overflows past 10-byte payload

        // Zero or unrelated flags produce null (no-op)
        assertNull(DualSenseController.buildAdaptiveTriggerReport((byte) 0x00, (byte) 0x21, (byte) 0x25, null, null));
        assertNull(DualSenseController.buildAdaptiveTriggerReport((byte) 0x03, (byte) 0x21, (byte) 0x25, null, null));
    }

    @Test
    public void buildResetTriggersAndStopReportsClearBothTriggers() {
        byte[] reset = DualSenseController.buildResetTriggersReport();
        assertNotNull(reset);
        assertEquals(48, reset.length);
        assertEquals(0x02, reset[0] & 0xFF);
        assertEquals(0x0C, reset[1] & 0xFF);
        assertEquals(0x00, reset[2] & 0xFF);
        assertEquals(0x00, reset[39] & 0xFF);
        assertEquals(0x05, reset[11] & 0xFF);
        assertEquals(0x05, reset[22] & 0xFF);

        byte[] stopEnhanced = DualSenseController.buildStopReport(true);
        assertEquals(48, stopEnhanced.length);
        assertEquals(0x02, stopEnhanced[0] & 0xFF);
        assertEquals(0x0E, stopEnhanced[1] & 0xFF); // HAPTICS_SELECT | RIGHT_TRIGGER | LEFT_TRIGGER
        assertEquals(0x04, stopEnhanced[39] & 0xFF); // COMPATIBLE_VIBRATION2
        assertEquals(0x00, stopEnhanced[3] & 0xFF);
        assertEquals(0x00, stopEnhanced[4] & 0xFF);
        assertEquals(0x05, stopEnhanced[11] & 0xFF);
        assertEquals(0x05, stopEnhanced[22] & 0xFF);

        byte[] stopLegacy = DualSenseController.buildStopReport(false);
        assertEquals(48, stopLegacy.length);
        assertEquals(0x02, stopLegacy[0] & 0xFF);
        assertEquals(0x0F, stopLegacy[1] & 0xFF); // COMPATIBLE_VIBRATION | HAPTICS_SELECT | RIGHT | LEFT
        assertEquals(0x00, stopLegacy[39] & 0xFF);
        assertEquals(0x00, stopLegacy[3] & 0xFF);
        assertEquals(0x00, stopLegacy[4] & 0xFF);
        assertEquals(0x05, stopLegacy[11] & 0xFF);
        assertEquals(0x05, stopLegacy[22] & 0xFF);
    }
}
