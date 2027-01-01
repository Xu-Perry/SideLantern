package com.limelight.binding.input.driver;

import com.limelight.nvstream.input.ControllerPacket;
import com.limelight.nvstream.jni.MoonBridge;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

public class DualShock4ControllerTest {
    private static final float AXIS_EPS = 0.01f;

    @Test
    public void vidPidMatching() {
        assertTrue(DualShock4Controller.isSupportedProduct(0x054C, 0x05C4));
        assertTrue(DualShock4Controller.isSupportedProduct(0x054C, 0x09CC));
        assertTrue(DualShock4Controller.isSupportedProduct(0x054C, 0x0BA0));
        assertFalse(DualShock4Controller.isSupportedProduct(0x054C, 0x0CE6));
        assertFalse(DualShock4Controller.isSupportedProduct(0x054C, 0x0DF2));
        assertFalse(DualShock4Controller.isSupportedProduct(0x057E, 0x2009));
    }

    @Test
    public void capabilitiesAdvertiseRumbleAnalogTriggersAndLed() {
        assertEquals(MoonBridge.LI_CTYPE_PS, DualShock4Controller.CONTROLLER_TYPE);
        assertTrue((DualShock4Controller.CAPABILITIES & MoonBridge.LI_CCAP_RUMBLE) != 0);
        assertTrue((DualShock4Controller.CAPABILITIES & MoonBridge.LI_CCAP_ANALOG_TRIGGERS) != 0);
        assertTrue((DualShock4Controller.CAPABILITIES & MoonBridge.LI_CCAP_RGB_LED) != 0);
        assertTrue((DualShock4Controller.SUPPORTED_BUTTON_FLAGS & ControllerPacket.TOUCHPAD_FLAG) != 0);
        assertEquals(0, DualShock4Controller.SUPPORTED_BUTTON_FLAGS & ControllerPacket.MISC_FLAG);
    }

    @Test
    public void parseInputReportSticksTriggersAndMoonlightYConvention() {
        byte[] report = new byte[64];
        report[0] = 0x01;
        report[1] = 0x00;        // LX left
        report[2] = 0x00;        // LY up (raw 0 -> Android -1 -> Moonlight +0x7FFE)
        report[3] = (byte) 0xFF; // RX right
        report[4] = (byte) 0xFF; // RY down (raw 255 -> Android +1 -> Moonlight -0x7FFE)
        report[5] = 0x08;        // neutral hat
        report[8] = (byte) 0xFF; // LT full
        report[9] = 0x40;        // RT ~25%

        AbstractHidGamepadController.InputState state = new AbstractHidGamepadController.InputState();
        assertTrue(DualShock4Controller.parseInputReport(report, report.length, state));
        assertEquals(-1.0f, state.leftStickX, AXIS_EPS);
        assertEquals(-1.0f, state.leftStickY, AXIS_EPS);
        assertEquals(1.0f, state.rightStickX, AXIS_EPS);
        assertEquals(1.0f, state.rightStickY, AXIS_EPS);
        assertEquals(0x7FFE, (short) (-state.leftStickY * 0x7FFE));
        assertEquals(-0x7FFE, (short) (-state.rightStickY * 0x7FFE));
        assertEquals(1.0f, state.leftTrigger, AXIS_EPS);
        assertEquals(64.0f / 255.0f, state.rightTrigger, AXIS_EPS);
        assertEquals(0, state.buttonFlags);
    }

    @Test
    public void parseInputReportButtonsAndHat() {
        byte[] report = new byte[64];
        report[0] = 0x01;
        report[5] = (byte) (0x03 | 0x10 | 0x20 | 0x40 | 0x80); // SE + all face
        report[6] = (byte) (0x01 | 0x02 | 0x10 | 0x20 | 0x40 | 0x80);
        report[7] = (byte) (0x01 | 0x02 | 0xFC); // PS + Touchpad + sequence bits ignored

        AbstractHidGamepadController.InputState state = new AbstractHidGamepadController.InputState();
        assertTrue(DualShock4Controller.parseInputReport(report, report.length, state));
        int expected =
                ControllerPacket.DOWN_FLAG | ControllerPacket.RIGHT_FLAG |
                        ControllerPacket.X_FLAG | ControllerPacket.A_FLAG |
                        ControllerPacket.B_FLAG | ControllerPacket.Y_FLAG |
                        ControllerPacket.LB_FLAG | ControllerPacket.RB_FLAG |
                        ControllerPacket.BACK_FLAG | ControllerPacket.PLAY_FLAG |
                        ControllerPacket.LS_CLK_FLAG | ControllerPacket.RS_CLK_FLAG |
                        ControllerPacket.SPECIAL_BUTTON_FLAG | ControllerPacket.TOUCHPAD_FLAG;
        assertEquals(expected, state.buttonFlags);
    }

    @Test
    public void parseInputReportRejectsInvalidPackets() {
        AbstractHidGamepadController.InputState state = new AbstractHidGamepadController.InputState();
        assertFalse(DualShock4Controller.parseInputReport(null, 64, state));
        assertFalse(DualShock4Controller.parseInputReport(new byte[9], 9, state));
        byte[] bad = new byte[64];
        bad[0] = 0x05;
        assertFalse(DualShock4Controller.parseInputReport(bad, bad.length, state));
    }

    @Test
    public void buildRumbleAndLedReports() {
        byte[] rumble = DualShock4Controller.buildRumbleReport((short) 0xAB00, (short) 0xCD00);
        assertEquals(32, rumble.length);
        assertEquals(0x05, rumble[0] & 0xFF);
        assertEquals(0x01, rumble[1] & 0xFF);
        assertEquals(0xCD, rumble[4] & 0xFF); // right / high freq
        assertEquals(0xAB, rumble[5] & 0xFF); // left / low freq
        assertEquals(0, rumble[6]);

        byte[] stop = DualShock4Controller.buildRumbleReport((short) 0, (short) 0);
        assertEquals(0x05, stop[0] & 0xFF);
        assertEquals(0x01, stop[1] & 0xFF);
        assertEquals(0, stop[4]);
        assertEquals(0, stop[5]);

        byte[] led = DualShock4Controller.buildLedReport((byte) 0x01, (byte) 0x80, (byte) 0xFF);
        assertEquals(32, led.length);
        assertEquals(0x05, led[0] & 0xFF);
        assertEquals(0x02, led[1] & 0xFF);
        assertEquals(0x01, led[6] & 0xFF);
        assertEquals(0x80, led[7] & 0xFF);
        assertEquals(0xFF, led[8] & 0xFF);
    }
}
