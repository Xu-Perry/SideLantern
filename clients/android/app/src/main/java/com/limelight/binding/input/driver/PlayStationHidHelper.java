package com.limelight.binding.input.driver;

import com.limelight.nvstream.input.ControllerPacket;

/**
 * Shared pure decoding helpers for Sony PlayStation USB HID input reports
 * (DualShock 4 and DualSense).
 */
final class PlayStationHidHelper {
    private PlayStationHidHelper() {
    }

    /**
     * Normalizes an unsigned 8-bit stick axis ({@code 0..255}) into {@code -1.0f..1.0f}.
     *
     * <p>PlayStation USB HID reports encode Y as {@code 0} = up and {@code 255} = down,
     * which matches {@link com.limelight.binding.input.ControllerHandler#reportControllerState}'s
     * Android {@code AXIS_Y} input convention (negated to Moonlight +up there).
     */
    static float normalizeAxisU8(byte raw) {
        int unsigned = raw & 0xFF;
        float normalized = (unsigned - 127.5f) / 127.5f;
        return clampUnit(normalized);
    }

    /**
     * Normalizes an unsigned 8-bit analog trigger ({@code 0..255}) into {@code 0.0f..1.0f}.
     */
    static float normalizeTriggerU8(byte raw) {
        return (raw & 0xFF) / 255.0f;
    }

    /**
     * Decodes PlayStation hat switch (low nibble {@code 0..7}, {@code >= 8} neutral)
     * and face buttons (high nibble: Square, Cross, Circle, Triangle) into Moonlight flags.
     */
    static int parseHatAndFaceButtons(byte b) {
        int flags = 0;
        switch (b & 0x0F) {
            case 0:
                flags |= ControllerPacket.UP_FLAG;
                break;
            case 1:
                flags |= ControllerPacket.UP_FLAG | ControllerPacket.RIGHT_FLAG;
                break;
            case 2:
                flags |= ControllerPacket.RIGHT_FLAG;
                break;
            case 3:
                flags |= ControllerPacket.DOWN_FLAG | ControllerPacket.RIGHT_FLAG;
                break;
            case 4:
                flags |= ControllerPacket.DOWN_FLAG;
                break;
            case 5:
                flags |= ControllerPacket.DOWN_FLAG | ControllerPacket.LEFT_FLAG;
                break;
            case 6:
                flags |= ControllerPacket.LEFT_FLAG;
                break;
            case 7:
                flags |= ControllerPacket.UP_FLAG | ControllerPacket.LEFT_FLAG;
                break;
            default:
                break;
        }

        if ((b & 0x10) != 0) {
            flags |= ControllerPacket.X_FLAG; // Square
        }
        if ((b & 0x20) != 0) {
            flags |= ControllerPacket.A_FLAG; // Cross
        }
        if ((b & 0x40) != 0) {
            flags |= ControllerPacket.B_FLAG; // Circle
        }
        if ((b & 0x80) != 0) {
            flags |= ControllerPacket.Y_FLAG; // Triangle
        }
        return flags;
    }

    /**
     * Decodes the shared shoulder/menu/stick-click byte (L1, R1, Share/Create, Options, L3, R3).
     */
    static int parseShoulderAndMenuButtons(byte b) {
        int flags = 0;
        if ((b & 0x01) != 0) {
            flags |= ControllerPacket.LB_FLAG;
        }
        if ((b & 0x02) != 0) {
            flags |= ControllerPacket.RB_FLAG;
        }
        if ((b & 0x10) != 0) {
            flags |= ControllerPacket.BACK_FLAG; // Share / Create
        }
        if ((b & 0x20) != 0) {
            flags |= ControllerPacket.PLAY_FLAG; // Options
        }
        if ((b & 0x40) != 0) {
            flags |= ControllerPacket.LS_CLK_FLAG;
        }
        if ((b & 0x80) != 0) {
            flags |= ControllerPacket.RS_CLK_FLAG;
        }
        return flags;
    }

    static float clampUnit(float value) {
        if (value > 1.0f) {
            return 1.0f;
        }
        if (value < -1.0f) {
            return -1.0f;
        }
        return value;
    }
}
