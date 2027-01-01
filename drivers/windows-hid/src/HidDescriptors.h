/**
 * @file drivers/windows-hid/src/HidDescriptors.h
 * @brief Clean-room USB HID 1.11 / HUT 1.4 report descriptors and profile defaults.
 *
 * All descriptors in this file are authored strictly from public USB-IF HID
 * specifications, public Linux hid-playstation / hid-nintendo report layouts,
 * and standard Windows HUT gamepad conventions. Zero material is derived from
 * LicenseRef-LizardByte-SAL-1.0 files.
 */
#pragma once

// standard includes
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// local includes
#include "sidelantern_hid_ioctl.h"

namespace SideLantern::Hid {

  /** @brief Windows XInput-compatible Xbox Series X|S Bluetooth HID descriptor (VID 0x045E, PID 0x0B13, 306 bytes). */
  inline constexpr uint8_t kXboxOneReportDescriptor[] = {
    0x05, 0x01,  // Usage Page (Generic Desktop)
    0x09, 0x05,  // Usage (Game Pad)
    0xA1, 0x01,  // Collection (Application)

    // Input Report 0x01 (15 bytes payload = 16 bytes with Report ID)
    0x85, 0x01,  //   Report ID (1)
    // Left stick X/Y (16-bit unsigned, 0..65535)
    0x09, 0x01,  //   Usage (Pointer)
    0xA1, 0x00,  //   Collection (Physical)
    0x09, 0x30,  //     Usage (X)
    0x09, 0x31,  //     Usage (Y)
    0x15, 0x00,  //     Logical Minimum (0)
    0x27, 0xFF, 0xFF, 0x00, 0x00,  // Logical Maximum (65535)
    0x95, 0x02,  //     Report Count (2)
    0x75, 0x10,  //     Report Size (16)
    0x81, 0x02,  //     Input (Data, Var, Abs)
    0xC0,        //   End Collection
    // Right stick Rx/Ry (16-bit unsigned, 0..65535)
    0x09, 0x01,  //   Usage (Pointer)
    0xA1, 0x00,  //   Collection (Physical)
    0x09, 0x33,  //     Usage (Rx)
    0x09, 0x34,  //     Usage (Ry)
    0x15, 0x00,  //     Logical Minimum (0)
    0x27, 0xFF, 0xFF, 0x00, 0x00,  // Logical Maximum (65535)
    0x95, 0x02,  //     Report Count (2)
    0x75, 0x10,  //     Report Size (16)
    0x81, 0x02,  //     Input (Data, Var, Abs)
    0xC0,        //   End Collection
    // Left trigger (Z, 10-bit + 6-bit pad)
    0x05, 0x01,  //   Usage Page (Generic Desktop)
    0x09, 0x32,  //   Usage (Z)
    0x15, 0x00,  //   Logical Minimum (0)
    0x26, 0xFF, 0x03,  // Logical Maximum (1023)
    0x95, 0x01,  //   Report Count (1)
    0x75, 0x0A,  //   Report Size (10)
    0x81, 0x02,  //   Input (Data, Var, Abs)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x00,  //   Logical Maximum (0)
    0x75, 0x06,  //   Report Size (6)
    0x95, 0x01,  //   Report Count (1)
    0x81, 0x03,  //   Input (Const, Var, Abs)
    // Right trigger (Rz, 10-bit + 6-bit pad)
    0x05, 0x01,  //   Usage Page (Generic Desktop)
    0x09, 0x35,  //   Usage (Rz)
    0x15, 0x00,  //   Logical Minimum (0)
    0x26, 0xFF, 0x03,  // Logical Maximum (1023)
    0x95, 0x01,  //   Report Count (1)
    0x75, 0x0A,  //   Report Size (10)
    0x81, 0x02,  //   Input (Data, Var, Abs)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x00,  //   Logical Maximum (0)
    0x75, 0x06,  //   Report Size (6)
    0x95, 0x01,  //   Report Count (1)
    0x81, 0x03,  //   Input (Const, Var, Abs)
    // D-pad Hat switch (4-bit, 1..8, null=0) + 4-bit pad
    0x05, 0x01,  //   Usage Page (Generic Desktop)
    0x09, 0x39,  //   Usage (Hat Switch)
    0x15, 0x01,  //   Logical Minimum (1)
    0x25, 0x08,  //   Logical Maximum (8)
    0x35, 0x00,  //   Physical Minimum (0)
    0x46, 0x3B, 0x01,  // Physical Maximum (315)
    0x66, 0x14, 0x00,  // Unit (Eng Rot: Degree)
    0x75, 0x04,  //   Report Size (4)
    0x95, 0x01,  //   Report Count (1)
    0x81, 0x42,  //   Input (Data, Var, Abs, Null)
    0x75, 0x04,  //   Report Size (4)
    0x95, 0x01,  //   Report Count (1)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x00,  //   Logical Maximum (0)
    0x35, 0x00,  //   Physical Minimum (0)
    0x45, 0x00,  //   Physical Maximum (0)
    0x65, 0x00,  //   Unit (None)
    0x81, 0x03,  //   Input (Const, Var, Abs)
    // 10 standard XInput buttons + 6-bit pad
    0x05, 0x09,  //   Usage Page (Button)
    0x19, 0x01,  //   Usage Minimum (1)
    0x29, 0x0A,  //   Usage Maximum (10)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x01,  //   Logical Maximum (1)
    0x75, 0x01,  //   Report Size (1)
    0x95, 0x0A,  //   Report Count (10)
    0x81, 0x02,  //   Input (Data, Var, Abs)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x00,  //   Logical Maximum (0)
    0x75, 0x06,  //   Report Size (6)
    0x95, 0x01,  //   Report Count (1)
    0x81, 0x03,  //   Input (Const, Var, Abs)

    // Input Report 0x02 (1 byte payload = 2 bytes with Report ID): Guide / System Main Menu
    0x05, 0x01,  //   Usage Page (Generic Desktop)
    0x09, 0x80,  //   Usage (System Control)
    0x85, 0x02,  //   Report ID (2)
    0xA1, 0x00,  //   Collection (Physical)
    0x09, 0x85,  //     Usage (System Main Menu)
    0x15, 0x00,  //     Logical Minimum (0)
    0x25, 0x01,  //     Logical Maximum (1)
    0x95, 0x01,  //     Report Count (1)
    0x75, 0x01,  //     Report Size (1)
    0x81, 0x02,  //     Input (Data, Var, Abs)
    0x15, 0x00,  //     Logical Minimum (0)
    0x25, 0x00,  //     Logical Maximum (0)
    0x75, 0x07,  //     Report Size (7)
    0x95, 0x01,  //     Report Count (1)
    0x81, 0x03,  //     Input (Const, Var, Abs)
    0xC0,        //   End Collection

    // Output Report 0x03 (8 bytes payload = 9 bytes with Report ID): PID Set Effect Report
    0x05, 0x0F,  //   Usage Page (Physical Interface)
    0x09, 0x21,  //   Usage (Set Effect Report)
    0x85, 0x03,  //   Report ID (3)
    0xA1, 0x02,  //   Collection (Logical)
    // Must stay a single 4-bit field (Report Size 4 / Count 1) exactly like real 045E:0B13
    // hardware: inbox xinputhid.sys writes the actuator mask as one usage value and fails to
    // start the stack (no XInput pad) if this becomes a 4-element 1-bit array.
    0x09, 0x97,  //     Usage (DC Enable Actuators)
    0x15, 0x00,  //     Logical Minimum (0)
    0x25, 0x01,  //     Logical Maximum (1)
    0x75, 0x04,  //     Report Size (4)
    0x95, 0x01,  //     Report Count (1)
    0x91, 0x02,  //     Output (Data, Var, Abs)
    0x15, 0x00,  //     Logical Minimum (0)
    0x25, 0x00,  //     Logical Maximum (0)
    0x75, 0x04,  //     Report Size (4)
    0x95, 0x01,  //     Report Count (1)
    0x91, 0x03,  //     Output (Const, Var, Abs)
    0x09, 0x70,  //     Usage (Magnitude)
    0x15, 0x00,  //     Logical Minimum (0)
    0x25, 0x64,  //     Logical Maximum (100)
    0x75, 0x08,  //     Report Size (8)
    0x95, 0x04,  //     Report Count (4)
    0x91, 0x02,  //     Output (Data, Var, Abs)
    0x09, 0x50,  //     Usage (Duration)
    0x66, 0x01, 0x10,  // Unit (Eng Lin: Time)
    0x55, 0x0E,  //     Unit Exponent (-2)
    0x15, 0x00,  //     Logical Minimum (0)
    0x26, 0xFF, 0x00,  // Logical Maximum (255)
    0x75, 0x08,  //     Report Size (8)
    0x95, 0x01,  //     Report Count (1)
    0x91, 0x02,  //     Output (Data, Var, Abs)
    0x09, 0xA7,  //     Usage (Start Delay)
    0x15, 0x00,  //     Logical Minimum (0)
    0x26, 0xFF, 0x00,  // Logical Maximum (255)
    0x75, 0x08,  //     Report Size (8)
    0x95, 0x01,  //     Report Count (1)
    0x91, 0x02,  //     Output (Data, Var, Abs)
    0x65, 0x00,  //     Unit (None)
    0x55, 0x00,  //     Unit Exponent (0)
    0x09, 0x7C,  //     Usage (Loop Count)
    0x15, 0x00,  //     Logical Minimum (0)
    0x26, 0xFF, 0x00,  // Logical Maximum (255)
    0x75, 0x08,  //     Report Size (8)
    0x95, 0x01,  //     Report Count (1)
    0x91, 0x02,  //     Output (Data, Var, Abs)
    0xC0,        //   End Collection

    // Input Report 0x04 (1 byte payload = 2 bytes with Report ID): Battery Strength
    0x85, 0x04,  //   Report ID (4)
    0x05, 0x06,  //   Usage Page (Generic Device Controls)
    0x09, 0x20,  //   Usage (Battery Strength)
    0x15, 0x00,  //   Logical Minimum (0)
    0x26, 0xFF, 0x00,  // Logical Maximum (255)
    0x75, 0x08,  //   Report Size (8)
    0x95, 0x01,  //   Report Count (1)
    0x81, 0x02,  //   Input (Data, Var, Abs)

    0xC0         // End Collection
  };
  static_assert(sizeof(kXboxOneReportDescriptor) == 306, "Windows XInput HID descriptor must be 306 bytes");

  /** @brief DualShock 4 USB HID descriptor (VID 0x054C, PID 0x09CC). */
  inline constexpr uint8_t kDs4ReportDescriptor[] = {
    0x05, 0x01,  // Usage Page (Generic Desktop)
    0x09, 0x05,  // Usage (Gamepad)
    0xA1, 0x01,  // Collection (Application)

    // Input Report 0x01 (63 bytes payload = 64 bytes with Report ID)
    0x85, 0x01,  //   Report ID (1)
    0x09, 0x30,  //   Usage (X)
    0x09, 0x31,  //   Usage (Y)
    0x09, 0x32,  //   Usage (Z)
    0x09, 0x35,  //   Usage (Rz)
    0x15, 0x00,  //   Logical Minimum (0)
    0x26, 0xFF, 0x00,  // Logical Maximum (255)
    0x75, 0x08,  //   Report Size (8)
    0x95, 0x04,  //   Report Count (4)
    0x81, 0x02,  //   Input (Data, Var, Abs)
    // Hat switch (0..7, null=8)
    0x09, 0x39,  //   Usage (Hat Switch)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x07,  //   Logical Maximum (7)
    0x35, 0x00,  //   Physical Minimum (0)
    0x46, 0x3B, 0x01,  // Physical Maximum (315)
    0x65, 0x14,  //   Unit (Degree)
    0x75, 0x04,  //   Report Size (4)
    0x95, 0x01,  //   Report Count (1)
    0x81, 0x42,  //   Input (Data, Var, Abs, Null)
    // 14 buttons + 6-bit report counter
    0x65, 0x00,  //   Unit (None)
    0x05, 0x09,  //   Usage Page (Button)
    0x19, 0x01,  //   Usage Minimum (1)
    0x29, 0x0E,  //   Usage Maximum (14)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x01,  //   Logical Maximum (1)
    0x75, 0x01,  //   Report Size (1)
    0x95, 0x0E,  //   Report Count (14)
    0x81, 0x02,  //   Input (Data, Var, Abs)
    0x06, 0x00, 0xFF,  // Usage Page (Vendor Defined 0xFF00)
    0x09, 0x20,  //   Usage (0x20)
    0x75, 0x06,  //   Report Size (6)
    0x95, 0x01,  //   Report Count (1)
    0x81, 0x02,  //   Input (Data, Var, Abs)
    // Analog triggers L2/R2
    0x05, 0x01,  //   Usage Page (Generic Desktop)
    0x09, 0x33,  //   Usage (Rx)
    0x09, 0x34,  //   Usage (Ry)
    0x15, 0x00,  //   Logical Minimum (0)
    0x26, 0xFF, 0x00,  // Logical Maximum (255)
    0x75, 0x08,  //   Report Size (8)
    0x95, 0x02,  //   Report Count (2)
    0x81, 0x02,  //   Input (Data, Var, Abs)
    // 54-byte vendor payload (timestamp, temp, IMU, battery, 3x touch packets)
    0x06, 0x00, 0xFF,  // Usage Page (Vendor Defined 0xFF00)
    0x09, 0x21,  //   Usage (0x21)
    0x95, 0x36,  //   Report Count (54)
    0x81, 0x02,  //   Input (Data, Var, Abs)

    // Output Report 0x05 (31 bytes payload = 32 bytes with Report ID)
    0x85, 0x05,  //   Report ID (5)
    0x09, 0x22,  //   Usage (0x22)
    0x95, 0x1F,  //   Report Count (31)
    0x91, 0x02,  //   Output (Data, Var, Abs)

    // Feature Reports: 0x02 (IMU cal), 0x03 (capabilities), 0x12 (MAC), 0xA3 (FW)
    0x85, 0x02,  //   Report ID (0x02)
    0x09, 0x24,  //   Usage (0x24)
    0x95, 0x24,  //   Report Count (36 payload bytes)
    0xB1, 0x02,  //   Feature (Data, Var, Abs)

    0x85, 0x03,  //   Report ID (0x03)
    0x09, 0x25,  //   Usage (0x25)
    0x95, 0x2F,  //   Report Count (47 payload bytes)
    0xB1, 0x02,  //   Feature (Data, Var, Abs)

    0x85, 0x12,  //   Report ID (0x12)
    0x09, 0x26,  //   Usage (0x26)
    0x95, 0x0F,  //   Report Count (15 payload bytes)
    0xB1, 0x02,  //   Feature (Data, Var, Abs)

    0x85, 0xA3,  //   Report ID (0xA3)
    0x09, 0x27,  //   Usage (0x27)
    0x95, 0x30,  //   Report Count (48 payload bytes)
    0xB1, 0x02,  //   Feature (Data, Var, Abs)

    0xC0         // End Collection
  };

  /** @brief DualSense USB HID descriptor (VID 0x054C, PID 0x0CE6). */
  inline constexpr uint8_t kDualSenseReportDescriptor[] = {
    0x05, 0x01,  // Usage Page (Generic Desktop)
    0x09, 0x05,  // Usage (Gamepad)
    0xA1, 0x01,  // Collection (Application)

    // Input Report 0x01 (63 bytes payload = 64 bytes with Report ID)
    0x85, 0x01,  //   Report ID (1)
    0x09, 0x30,  //   Usage (X)
    0x09, 0x31,  //   Usage (Y)
    0x09, 0x32,  //   Usage (Z)
    0x09, 0x35,  //   Usage (Rz)
    0x09, 0x33,  //   Usage (Rx - L2)
    0x09, 0x34,  //   Usage (Ry - R2)
    0x15, 0x00,  //   Logical Minimum (0)
    0x26, 0xFF, 0x00,  // Logical Maximum (255)
    0x75, 0x08,  //   Report Size (8)
    0x95, 0x06,  //   Report Count (6)
    0x81, 0x02,  //   Input (Data, Var, Abs)
    // Sequence counter byte
    0x06, 0x00, 0xFF,  // Usage Page (Vendor Defined 0xFF00)
    0x09, 0x20,  //   Usage (0x20)
    0x95, 0x01,  //   Report Count (1)
    0x81, 0x02,  //   Input (Data, Var, Abs)
    // Hat switch (0..7, null=8)
    0x05, 0x01,  //   Usage Page (Generic Desktop)
    0x09, 0x39,  //   Usage (Hat Switch)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x07,  //   Logical Maximum (7)
    0x35, 0x00,  //   Physical Minimum (0)
    0x46, 0x3B, 0x01,  // Physical Maximum (315)
    0x65, 0x14,  //   Unit (Degree)
    0x75, 0x04,  //   Report Size (4)
    0x95, 0x01,  //   Report Count (1)
    0x81, 0x42,  //   Input (Data, Var, Abs, Null)
    // 15 standard buttons + 13 vendor/status bits -> 4 bytes total with hat
    0x35, 0x00,  //   Physical Minimum (0)
    0x45, 0x00,  //   Physical Maximum (0)
    0x65, 0x00,  //   Unit (None)
    0x05, 0x09,  //   Usage Page (Button)
    0x19, 0x01,  //   Usage Minimum (1)
    0x29, 0x0F,  //   Usage Maximum (15)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x01,  //   Logical Maximum (1)
    0x75, 0x01,  //   Report Size (1)
    0x95, 0x0F,  //   Report Count (15)
    0x81, 0x02,  //   Input (Data, Var, Abs)
    0x06, 0x00, 0xFF,  // Usage Page (Vendor Defined 0xFF00)
    0x09, 0x21,  //   Usage (0x21)
    0x75, 0x01,  //   Report Size (1)
    0x95, 0x0D,  //   Report Count (13)
    0x81, 0x02,  //   Input (Data, Var, Abs)
    // Remaining 52 vendor payload bytes (reserved, gyro, accel, ts, touch, battery)
    0x09, 0x22,  //   Usage (0x22)
    0x15, 0x00,  //   Logical Minimum (0)
    0x26, 0xFF, 0x00,  // Logical Maximum (255)
    0x75, 0x08,  //   Report Size (8)
    0x95, 0x34,  //   Report Count (52)
    0x81, 0x02,  //   Input (Data, Var, Abs)

    // Output Report 0x02 (47 bytes payload = 48 bytes with Report ID; offsets 11..21 & 22..32 reserved for Phase 2 adaptive triggers)
    0x85, 0x02,  //   Report ID (2)
    0x09, 0x23,  //   Usage (0x23)
    0x95, 0x2F,  //   Report Count (47)
    0x91, 0x02,  //   Output (Data, Var, Abs)

    // Feature Reports: 0x05 (IMU cal), 0x09 (MAC pairing), 0x20 (FW info)
    0x85, 0x05,  //   Report ID (0x05)
    0x09, 0x24,  //   Usage (0x24)
    0x95, 0x28,  //   Report Count (40 payload bytes)
    0xB1, 0x02,  //   Feature (Data, Var, Abs)

    0x85, 0x09,  //   Report ID (0x09)
    0x09, 0x25,  //   Usage (0x25)
    0x95, 0x13,  //   Report Count (19 payload bytes)
    0xB1, 0x02,  //   Feature (Data, Var, Abs)

    0x85, 0x20,  //   Report ID (0x20)
    0x09, 0x26,  //   Usage (0x26)
    0x95, 0x3F,  //   Report Count (63 payload bytes)
    0xB1, 0x02,  //   Feature (Data, Var, Abs)

    0xC0         // End Collection
  };

  /** @brief Nintendo Switch Pro HID descriptor (VID 0x057E, PID 0x2009). */
  inline constexpr uint8_t kSwitchProReportDescriptor[] = {
    0x05, 0x01,  // Usage Page (Generic Desktop)
    0x09, 0x05,  // Usage (Gamepad)
    0xA1, 0x01,  // Collection (Application)

    // Input Report 0x3F (simple HID state, 11 bytes payload = 12 bytes total)
    0x85, 0x3F,  //   Report ID (0x3F)
    // 16 buttons: B, A, Y, X, L, R, ZL, ZR, -, +, LS, RS, Home, Capture, reserved x2
    0x05, 0x09,  //   Usage Page (Button)
    0x19, 0x01,  //   Usage Minimum (1)
    0x29, 0x10,  //   Usage Maximum (16)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x01,  //   Logical Maximum (1)
    0x75, 0x01,  //   Report Size (1)
    0x95, 0x10,  //   Report Count (16)
    0x81, 0x02,  //   Input (Data, Var, Abs)
    // Hat switch (0..7, null=8) + 4-bit padding
    0x05, 0x01,  //   Usage Page (Generic Desktop)
    0x09, 0x39,  //   Usage (Hat Switch)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x07,  //   Logical Maximum (7)
    0x35, 0x00,  //   Physical Minimum (0)
    0x46, 0x3B, 0x01,  // Physical Maximum (315)
    0x65, 0x14,  //   Unit (Eng Rot: Degree)
    0x75, 0x04,  //   Report Size (4)
    0x95, 0x01,  //   Report Count (1)
    0x81, 0x42,  //   Input (Data, Var, Abs, Null)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x00,  //   Logical Maximum (0)
    0x35, 0x00,  //   Physical Minimum (0)
    0x45, 0x00,  //   Physical Maximum (0)
    0x65, 0x00,  //   Unit (None)
    0x75, 0x04,  //   Report Size (4)
    0x95, 0x01,  //   Report Count (1)
    0x81, 0x03,  //   Input (Const, Var, Abs)
    // 4x16-bit unsigned axes: Left Stick (X, Y), Right Stick (Z, Rz)
    0x05, 0x01,  //   Usage Page (Generic Desktop)
    0x09, 0x30,  //   Usage (X)
    0x09, 0x31,  //   Usage (Y)
    0x09, 0x32,  //   Usage (Z)
    0x09, 0x35,  //   Usage (Rz)
    0x15, 0x00,  //   Logical Minimum (0)
    0x27, 0xFF, 0xFF, 0x00, 0x00,  // Logical Maximum (65535)
    0x75, 0x10,  //   Report Size (16)
    0x95, 0x04,  //   Report Count (4)
    0x81, 0x02,  //   Input (Data, Var, Abs)

    // Vendor-defined Switch Pro reports (63 bytes payload = 64 bytes total each)
    0x06, 0x00, 0xFF,  // Usage Page (Vendor Defined 0xFF00)
    0x15, 0x00,  // Logical Minimum (0)
    0x26, 0xFF, 0x00,  // Logical Maximum (255)
    0x75, 0x08,  // Report Size (8)

    // Input Report 0x21 (subcommand ACK reply, 63 bytes payload = 64 total)
    0x85, 0x21,  //   Report ID (0x21)
    0x09, 0x01,  //   Usage (0x01)
    0x95, 0x3F,  //   Report Count (63)
    0x81, 0x02,  //   Input (Data, Var, Abs)

    // Input Report 0x30 (full standard state + IMU, 63 bytes payload = 64 total)
    0x85, 0x30,  //   Report ID (0x30)
    0x09, 0x02,  //   Usage (0x02)
    0x95, 0x3F,  //   Report Count (63)
    0x81, 0x02,  //   Input (Data, Var, Abs)

    // Input Report 0x81 (USB handshake reply, 63 bytes payload = 64 total)
    0x85, 0x81,  //   Report ID (0x81)
    0x09, 0x03,  //   Usage (0x03)
    0x95, 0x3F,  //   Report Count (63)
    0x81, 0x02,  //   Input (Data, Var, Abs)

    // Output Report 0x01 (subcommand + rumble, 63 bytes payload = 64 total)
    0x85, 0x01,  //   Report ID (0x01)
    0x09, 0x04,  //   Usage (0x04)
    0x95, 0x3F,  //   Report Count (63)
    0x91, 0x02,  //   Output (Data, Var, Abs)

    // Output Report 0x10 (rumble-only, 63 bytes payload = 64 total)
    0x85, 0x10,  //   Report ID (0x10)
    0x09, 0x05,  //   Usage (0x05)
    0x95, 0x3F,  //   Report Count (63)
    0x91, 0x02,  //   Output (Data, Var, Abs)

    // Output Report 0x80 (USB proprietary command, 63 bytes payload = 64 total)
    0x85, 0x80,  //   Report ID (0x80)
    0x09, 0x06,  //   Usage (0x06)
    0x95, 0x3F,  //   Report Count (63)
    0x91, 0x02,  //   Output (Data, Var, Abs)

    0xC0         // End Collection
  };

  /** @brief Static defaults resolved for a requested `SLHID_PROFILE`. */
  struct ProfileDefaults {
    uint16_t vendorId;  ///< Default USB/BT Vendor ID.
    uint16_t productId;  ///< Default USB/BT Product ID.
    uint16_t versionNumber;  ///< Default BCD device revision.
    const uint8_t *reportDescriptor;  ///< Pointer to HID report descriptor bytes.
    uint16_t reportDescriptorLength;  ///< Byte length of `reportDescriptor`.
    uint32_t maxInputBytes;  ///< Largest input report length in bytes.
    uint32_t maxOutputBytes;  ///< Largest output report length in bytes.
    const wchar_t *hardwareIds;  ///< Double-NUL-terminated HardwareIDs multi-SZ passed to VHF.
    uint32_t hardwareIdsBytes;  ///< Byte size of `hardwareIds` including terminating double NUL.
  };

  /** @brief Double-NUL-terminated VHF bus HardwareID matching inbox `xinputhid.inf` (`HID\VID_045E&PID_0B13&IG_00`). */
  inline constexpr wchar_t kXboxHardwareIds[] =
    L"VHF\\VID_045E&PID_0B13&IG_00\0";

  /** @brief Double-NUL-terminated VHF bus HardwareID for Sony DualShock 4. */
  inline constexpr wchar_t kDs4HardwareIds[] =
    L"VHF\\VID_054C&PID_09CC\0";

  /** @brief Double-NUL-terminated VHF bus HardwareID matching real USB Sony DualSense HID interface (`MI_03`). */
  inline constexpr wchar_t kDualSenseHardwareIds[] =
    L"VHF\\VID_054C&PID_0CE6&MI_03\0";

  /** @brief Double-NUL-terminated VHF bus HardwareID for Nintendo Switch Pro. */
  inline constexpr wchar_t kSwitchProHardwareIds[] =
    L"VHF\\VID_057E&PID_2009\0";

  /**
   * @brief Resolve default descriptors and identifiers for a profile.
   *
   * @param profile Requested `SLHID_PROFILE`.
   * @param outDefaults Output defaults structure on success.
   * @return True if `profile` is supported.
   */
  inline bool GetProfileDefaults(SLHID::SLHID_PROFILE profile, ProfileDefaults &outDefaults) {
    switch (profile) {
      case SLHID::SLHID_PROFILE_XBOX_ONE:
        outDefaults = {
          0x045E,
          0x0B13,
          0x0509,
          kXboxOneReportDescriptor,
          static_cast<uint16_t>(sizeof(kXboxOneReportDescriptor)),
          16,
          9,
          kXboxHardwareIds,
          static_cast<uint32_t>(sizeof(kXboxHardwareIds)),
        };
        return true;
      case SLHID::SLHID_PROFILE_DS4:
        outDefaults = {
          0x054C,
          0x09CC,
          0x0100,
          kDs4ReportDescriptor,
          static_cast<uint16_t>(sizeof(kDs4ReportDescriptor)),
          64,
          32,
          kDs4HardwareIds,
          static_cast<uint32_t>(sizeof(kDs4HardwareIds)),
        };
        return true;
      case SLHID::SLHID_PROFILE_DUALSENSE:
        outDefaults = {
          0x054C,
          0x0CE6,
          0x0100,
          kDualSenseReportDescriptor,
          static_cast<uint16_t>(sizeof(kDualSenseReportDescriptor)),
          64,
          48,
          kDualSenseHardwareIds,
          static_cast<uint32_t>(sizeof(kDualSenseHardwareIds)),
        };
        return true;
      case SLHID::SLHID_PROFILE_SWITCH_PRO:
        outDefaults = {
          0x057E,
          0x2009,
          0x0200,
          kSwitchProReportDescriptor,
          static_cast<uint16_t>(sizeof(kSwitchProReportDescriptor)),
          64,
          64,
          kSwitchProHardwareIds,
          static_cast<uint32_t>(sizeof(kSwitchProHardwareIds)),
        };
        return true;
      default:
        return false;
    }
  }

  /**
   * @brief Build a neutral (all buttons released, sticks centered) HID input report.
   *
   * Used right after `VhfStart` and during `EvtFileCleanup` to guarantee zero stuck inputs.
   *
   * @param profile Active controller profile.
   * @param outBuffer Destination buffer of at least `SLHID_MAX_REPORT_BYTES` bytes.
   * @param outLength Receives the encoded byte count.
   * @return True if `profile` is supported and `outBuffer` was populated.
   */
  inline bool BuildNeutralInputReport(SLHID::SLHID_PROFILE profile, uint8_t *outBuffer, uint32_t *outLength) {
    if (!outBuffer || !outLength) {
      return false;
    }
    memset(outBuffer, 0, SLHID_MAX_REPORT_BYTES);

    switch (profile) {
      case SLHID::SLHID_PROFILE_XBOX_ONE:
        outBuffer[0] = 0x01;
        // Centered 16-bit unsigned sticks (0x8000 LE).
        outBuffer[2] = 0x80;
        outBuffer[4] = 0x80;
        outBuffer[6] = 0x80;
        outBuffer[8] = 0x80;
        // Hat switch 0 = null/centered.
        *outLength = 16;
        return true;

      case SLHID::SLHID_PROFILE_DS4:
        outBuffer[0] = 0x01;
        outBuffer[1] = 0x80;
        outBuffer[2] = 0x80;
        outBuffer[3] = 0x80;
        outBuffer[4] = 0x80;
        outBuffer[5] = 0x08;  // D-pad neutral.
        outBuffer[30] = 0x1A;  // Wired, full battery.
        outBuffer[33] = 0x01;  // One touch packet.
        outBuffer[35] = 0x80;  // Finger 0 inactive.
        outBuffer[39] = 0x80;  // Finger 1 inactive.
        *outLength = 64;
        return true;

      case SLHID::SLHID_PROFILE_DUALSENSE:
        outBuffer[0] = 0x01;
        outBuffer[1] = 0x80;
        outBuffer[2] = 0x80;
        outBuffer[3] = 0x80;
        outBuffer[4] = 0x80;
        outBuffer[8] = 0x08;  // D-pad neutral.
        outBuffer[33] = 0x80;  // Finger 0 inactive.
        outBuffer[37] = 0x80;  // Finger 1 inactive.
        outBuffer[53] = 0x1A;  // Full/charging status nibble.
        *outLength = 64;
        return true;

      case SLHID::SLHID_PROFILE_SWITCH_PRO:
        outBuffer[0] = 0x3F;
        outBuffer[3] = 0x08;  // D-pad neutral.
        // Centered 16-bit unsigned sticks (0x8000 LE).
        outBuffer[5] = 0x80;
        outBuffer[7] = 0x80;
        outBuffer[9] = 0x80;
        outBuffer[11] = 0x80;
        *outLength = 12;
        return true;

      default:
        *outLength = 0;
        return false;
    }
  }

}  // namespace SideLantern::Hid
