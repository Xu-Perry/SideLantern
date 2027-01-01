/**
 * @file tests/unit/test_win_sidelantern_hid.cpp
 * @brief Cross-platform unit tests for SideLanternHID report codecs, selection, and fallback policy.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <array>
#include <cstdint>
#include <vector>

// local includes
#include <src/platform/windows/sidelantern_hid_reports.h>

namespace slhid = platf::windows::slhid;

namespace {
  std::uint16_t read_le16(const std::uint8_t *src) {
    return static_cast<std::uint16_t>(src[0]) | (static_cast<std::uint16_t>(src[1]) << 8);
  }

  std::uint32_t read_le32(const std::uint8_t *src) {
    return static_cast<std::uint32_t>(src[0]) |
           (static_cast<std::uint32_t>(src[1]) << 8) |
           (static_cast<std::uint32_t>(src[2]) << 16) |
           (static_cast<std::uint32_t>(src[3]) << 24);
  }
}  // namespace

TEST(WinSideLanternHidTest, ProtocolVersionCompatibilityAndDriverPolicy) {
  EXPECT_TRUE(slhid::is_protocol_compatible({1, 0, 0, 0}, {1, 0, 0, 0}));
  EXPECT_TRUE(slhid::is_protocol_compatible({1, 0, 0, 0}, {1, 2, 3, 0}));
  EXPECT_FALSE(slhid::is_protocol_compatible({1, 2, 0, 0}, {1, 1, 0, 0}));
  EXPECT_FALSE(slhid::is_protocol_compatible({2, 0, 0, 0}, {1, 9, 0, 0}));

  EXPECT_TRUE(slhid::should_use_sidelantern_hid_driver("sidelantern_hid", true));
  EXPECT_FALSE(slhid::should_use_sidelantern_hid_driver("sidelantern_hid", false));
  EXPECT_FALSE(slhid::should_use_sidelantern_hid_driver("vigembus", true));
  EXPECT_FALSE(slhid::should_use_sidelantern_hid_driver("none", true));

  EXPECT_TRUE(slhid::should_fallback_to_vigembus("sidelantern_hid", false));
  EXPECT_FALSE(slhid::should_fallback_to_vigembus("sidelantern_hid", true));
  EXPECT_FALSE(slhid::should_fallback_to_vigembus("virtualhid", false));
}

TEST(WinSideLanternHidTest, ProfileSelectionAndCapabilities) {
  platf::gamepad_arrival_t arrival {};

  EXPECT_EQ(slhid::select_profile("x360", arrival, false, false), slhid::profile_e::xbox_one);
  EXPECT_EQ(slhid::select_profile("xone", arrival, false, false), slhid::profile_e::xbox_one);
  EXPECT_EQ(slhid::select_profile("xseries", arrival, false, false), slhid::profile_e::xbox_one);
  EXPECT_EQ(slhid::select_profile("ds4", arrival, false, false), slhid::profile_e::ds4);
  EXPECT_EQ(slhid::select_profile("ds5", arrival, false, false), slhid::profile_e::dualsense);
  EXPECT_EQ(slhid::select_profile("dualsense", arrival, false, false), slhid::profile_e::dualsense);
  EXPECT_EQ(slhid::select_profile("switch", arrival, false, false), slhid::profile_e::switch_pro);
  EXPECT_EQ(slhid::select_profile("switch_pro", arrival, false, false), slhid::profile_e::switch_pro);

  arrival.type = LI_CTYPE_PS;
  EXPECT_EQ(slhid::select_profile("auto", arrival, false, false), slhid::profile_e::dualsense);

  arrival.type = LI_CTYPE_NINTENDO;
  EXPECT_EQ(slhid::select_profile("auto", arrival, false, false), slhid::profile_e::switch_pro);

  arrival.type = LI_CTYPE_XBOX;
  EXPECT_EQ(slhid::select_profile("auto", arrival, true, true), slhid::profile_e::xbox_one);

  arrival.type = LI_CTYPE_UNKNOWN;
  arrival.capabilities = LI_CCAP_GYRO;
  EXPECT_EQ(slhid::select_profile("auto", arrival, true, false), slhid::profile_e::dualsense);
  EXPECT_EQ(slhid::select_profile("auto", arrival, false, false), slhid::profile_e::xbox_one);

  arrival.capabilities = LI_CCAP_TOUCHPAD;
  EXPECT_EQ(slhid::select_profile("auto", arrival, false, true), slhid::profile_e::dualsense);

  EXPECT_TRUE(slhid::configured_gamepad_supports_touchpad("auto"));
  EXPECT_TRUE(slhid::configured_gamepad_supports_touchpad("ds4"));
  EXPECT_TRUE(slhid::configured_gamepad_supports_touchpad("ds5"));
  EXPECT_FALSE(slhid::configured_gamepad_supports_touchpad("switch"));
  EXPECT_TRUE(slhid::configured_gamepad_supports_controller_extensions("switch"));
  EXPECT_FALSE(slhid::configured_gamepad_supports_controller_extensions("x360"));

  const auto slhid_list = slhid::supported_gamepads(true, false);
  ASSERT_EQ(slhid_list.size(), 7U);
  EXPECT_TRUE(slhid_list.back().is_enabled);
  const auto fallback_list = slhid::supported_gamepads(false, true);
  ASSERT_EQ(fallback_list.size(), 3U);
  EXPECT_TRUE(fallback_list[0].is_enabled);
  const auto unavail_list = slhid::supported_gamepads(false, false);
  ASSERT_EQ(unavail_list.size(), 3U);
  EXPECT_FALSE(unavail_list[0].is_enabled);
}

TEST(WinSideLanternHidTest, XboxOneEncodeAndOutputRumbleDecode) {
  slhid::report_state_t state;
  state.buttons.buttonFlags =
    platf::A | platf::B | platf::X | platf::Y |
    platf::LEFT_BUTTON | platf::RIGHT_BUTTON |
    platf::BACK | platf::START |
    platf::LEFT_STICK | platf::RIGHT_STICK |
    platf::DPAD_UP | platf::DPAD_RIGHT | platf::HOME;
  state.buttons.lt = 255;
  state.buttons.rt = 128;
  state.buttons.lsX = 32767;
  state.buttons.lsY = 32767;  // +up -> HID Y near 0
  state.buttons.rsX = -32768;
  state.buttons.rsY = -32767;  // -down -> HID Y near 65535

  std::array<std::uint8_t, slhid::MAX_REPORT_BYTES> buf {};
  const auto len = slhid::encode_input_report(slhid::profile_e::xbox_one, state, buf);
  ASSERT_EQ(len, 16U);
  EXPECT_EQ(buf[0], 0x01);
  EXPECT_EQ(read_le16(&buf[1]), 65535U);
  EXPECT_EQ(read_le16(&buf[3]), 0U);
  EXPECT_EQ(read_le16(&buf[5]), 0U);
  EXPECT_EQ(read_le16(&buf[7]), 65534U);
  EXPECT_EQ(read_le16(&buf[9]), 1023U);
  EXPECT_GT(read_le16(&buf[11]), 500U);
  EXPECT_EQ(buf[13], 2U);  // Up + Right
  EXPECT_EQ(read_le16(&buf[14]), 0x03FFU);  // All 10 XInput buttons (HOME uses Report ID 0x02)

  const auto meta = slhid::get_profile_metadata(slhid::profile_e::xbox_one);
  EXPECT_EQ(meta.input_report_bytes, 16U);
  EXPECT_EQ(meta.output_report_bytes, 9U);
  EXPECT_TRUE(meta.supports_battery);

  ASSERT_EQ(slhid::encode_xbox_one_guide_input(true, buf), 2U);
  EXPECT_EQ(buf[0], 0x02);
  EXPECT_EQ(buf[1], 0x01);
  ASSERT_EQ(slhid::encode_xbox_one_guide_input(false, buf), 2U);
  EXPECT_EQ(buf[0], 0x02);
  EXPECT_EQ(buf[1], 0x00);

  ASSERT_EQ(slhid::encode_xbox_one_battery_input(0, buf), 2U);
  EXPECT_EQ(buf[0], 0x04);
  EXPECT_EQ(buf[1], 0x00);
  ASSERT_EQ(slhid::encode_xbox_one_battery_input(50, buf), 2U);
  EXPECT_EQ(buf[0], 0x04);
  EXPECT_EQ(buf[1], 128U);
  ASSERT_EQ(slhid::encode_xbox_one_battery_input(100, buf), 2U);
  EXPECT_EQ(buf[0], 0x04);
  EXPECT_EQ(buf[1], 0xFF);
  ASSERT_EQ(slhid::encode_xbox_one_battery_input(LI_BATTERY_PERCENTAGE_UNKNOWN, buf), 2U);
  EXPECT_EQ(buf[0], 0x04);
  EXPECT_EQ(buf[1], 0xFF);

  // Xbox PID Set Effect Report 0x03 magnitudes have HID logical range 0..100.
  const std::array<std::uint8_t, 9> rumble_out {0x03, 0x03, 0x00, 0x00, 50, 100, 0x05, 0x00, 0x00};
  const auto decoded = slhid::decode_output_report(slhid::profile_e::xbox_one, 0x03, rumble_out, state);
  ASSERT_TRUE(decoded.has_rumble);
  EXPECT_EQ(decoded.low_freq_rumble, 32768U);
  EXPECT_EQ(decoded.high_freq_rumble, 65535U);
}

TEST(WinSideLanternHidTest, XboxOneRumbleScalingAndClampingBoundaries) {
  slhid::report_state_t state;

  struct case_t {
    std::uint8_t raw_left;
    std::uint8_t raw_right;
    std::uint16_t expected_low;
    std::uint16_t expected_high;
  };

  constexpr std::array<case_t, 6> cases {{
    {0, 0, 0, 0},
    {1, 1, 655, 655},
    {50, 50, 32768, 32768},
    {100, 100, 65535, 65535},
    {101, 101, 65535, 65535},
    {255, 255, 65535, 65535},
  }};

  for (const auto &c : cases) {
    const std::array<std::uint8_t, 9> out {0x03, 0x03, 0x00, 0x00, c.raw_left, c.raw_right, 0xFF, 0x00, 0x00};
    const auto evt = slhid::decode_output_report(slhid::profile_e::xbox_one, 0x03, out, state);
    ASSERT_TRUE(evt.has_rumble);
    EXPECT_EQ(evt.low_freq_rumble, c.expected_low) << "raw_left=" << static_cast<int>(c.raw_left);
    EXPECT_EQ(evt.high_freq_rumble, c.expected_high) << "raw_right=" << static_cast<int>(c.raw_right);
    EXPECT_EQ(slhid::scale_rumble_u100_to_u16(c.raw_left), c.expected_low);
    EXPECT_EQ(slhid::scale_rumble_u100_to_u16(c.raw_right), c.expected_high);
  }

  // Actuator enable mask bits control left (0x02) and right (0x01) independently.
  const std::array<std::uint8_t, 9> left_only {0x03, 0x02, 0x00, 0x00, 100, 100, 0xFF, 0x00, 0x00};
  const auto left_evt = slhid::decode_output_report(slhid::profile_e::xbox_one, 0x03, left_only, state);
  ASSERT_TRUE(left_evt.has_rumble);
  EXPECT_EQ(left_evt.low_freq_rumble, 65535U);
  EXPECT_EQ(left_evt.high_freq_rumble, 0U);

  const std::array<std::uint8_t, 9> right_only {0x03, 0x01, 0x00, 0x00, 100, 100, 0xFF, 0x00, 0x00};
  const auto right_evt = slhid::decode_output_report(slhid::profile_e::xbox_one, 0x03, right_only, state);
  ASSERT_TRUE(right_evt.has_rumble);
  EXPECT_EQ(right_evt.low_freq_rumble, 0U);
  EXPECT_EQ(right_evt.high_freq_rumble, 65535U);

  const std::array<std::uint8_t, 9> masked_off {0x03, 0x00, 0x00, 0x00, 100, 100, 0xFF, 0x00, 0x00};
  const auto off_evt = slhid::decode_output_report(slhid::profile_e::xbox_one, 0x03, masked_off, state);
  ASSERT_TRUE(off_evt.has_rumble);
  EXPECT_EQ(off_evt.low_freq_rumble, 0U);
  EXPECT_EQ(off_evt.high_freq_rumble, 0U);
}

TEST(WinSideLanternHidTest, Ds4EncodeTouchMotionBatteryAndOutputDecode) {
  slhid::report_state_t state;
  state.ds4_timestamp = 0x1234;
  state.sequence = 5;
  state.buttons.buttonFlags = platf::A | platf::BACK | platf::START | platf::DPAD_LEFT;
  state.ds4_back_as_touchpad_click = true;
  state.buttons.lt = 100;
  state.buttons.rt = 200;
  state.battery_state = LI_BATTERY_STATE_CHARGING;
  state.battery_percentage = 80;

  platf::gamepad_motion_t accel {};
  accel.motionType = LI_MOTION_TYPE_ACCEL;
  accel.y = slhid::EARTH_G;
  ASSERT_TRUE(slhid::apply_motion(slhid::profile_e::ds4, state, accel));

  platf::gamepad_motion_t gyro {};
  gyro.motionType = LI_MOTION_TYPE_GYRO;
  gyro.z = 10.0f;
  ASSERT_TRUE(slhid::apply_motion(slhid::profile_e::ds4, state, gyro));

  ASSERT_TRUE(state.touch.apply({.id = {0, 0}, .eventType = LI_TOUCH_EVENT_DOWN, .pointerId = 1, .x = 0.5f, .y = 0.5f, .pressure = 1.0f}, 1920, 943));
  ASSERT_TRUE(state.touch.apply({.id = {0, 0}, .eventType = LI_TOUCH_EVENT_DOWN, .pointerId = 2, .x = 1.0f, .y = 1.0f, .pressure = 1.0f}, 1920, 943));
  EXPECT_FALSE(state.touch.apply({.id = {0, 0}, .eventType = LI_TOUCH_EVENT_DOWN, .pointerId = 3, .x = 0.0f, .y = 0.0f, .pressure = 1.0f}, 1920, 943));

  std::array<std::uint8_t, slhid::MAX_REPORT_BYTES> buf {};
  const auto len = slhid::encode_input_report(slhid::profile_e::ds4, state, buf);
  ASSERT_EQ(len, 64U);
  EXPECT_EQ(buf[0], 0x01);
  EXPECT_EQ(buf[5], 0x26);  // Cross + D-pad Left
  EXPECT_EQ(buf[6], 0x3C);  // L2 + R2 + Share + Options
  EXPECT_EQ(buf[7] & 0x02, 0x02);  // Touchpad click via ds4_back_as_touchpad_click
  EXPECT_EQ(buf[8], 100);
  EXPECT_EQ(buf[9], 200);
  EXPECT_EQ(read_le16(&buf[10]), 0x1234U);
  EXPECT_EQ(static_cast<std::int16_t>(read_le16(&buf[17])), 160);
  EXPECT_EQ(static_cast<std::int16_t>(read_le16(&buf[21])), 8192);
  EXPECT_EQ(buf[30], 0x18);  // USB charging + 8/10
  EXPECT_EQ(buf[33], 0x01);
  EXPECT_EQ(buf[35] & 0x80, 0x00);  // Finger 0 active
  EXPECT_EQ(buf[39] & 0x80, 0x00);  // Finger 1 active

  ASSERT_TRUE(state.touch.apply({.id = {0, 0}, .eventType = LI_TOUCH_EVENT_CANCEL_ALL, .pointerId = 0, .x = 0.0f, .y = 0.0f, .pressure = 0.0f}, 1920, 943));
  EXPECT_EQ(slhid::encode_input_report(slhid::profile_e::ds4, state, buf), 64U);
  EXPECT_EQ(buf[35] & 0x80, 0x80);
  EXPECT_EQ(buf[39] & 0x80, 0x80);

  const std::array<std::uint8_t, 10> out_pkt {0x05, 0x03, 0x00, 0x00, 0x40, 0xC0, 0x11, 0x22, 0x33, 0x00};
  const auto decoded = slhid::decode_output_report(slhid::profile_e::ds4, 0x05, out_pkt, state);
  ASSERT_TRUE(decoded.has_rumble);
  ASSERT_TRUE(decoded.has_rgb_led);
  EXPECT_EQ(decoded.high_freq_rumble, slhid::scale_rumble_u8_to_u16(0x40));
  EXPECT_EQ(decoded.low_freq_rumble, slhid::scale_rumble_u8_to_u16(0xC0));
  EXPECT_EQ(decoded.led_r, 0x11);
  EXPECT_EQ(decoded.led_g, 0x22);
  EXPECT_EQ(decoded.led_b, 0x33);

  const auto features = slhid::build_default_feature_reports(slhid::profile_e::ds4, state.mac);
  ASSERT_EQ(features.size(), 4U);
  EXPECT_EQ(features[0].report_id, 0x02);
  EXPECT_EQ(features[0].data.size(), 37U);
  EXPECT_EQ(features[2].report_id, 0x12);
  EXPECT_EQ(features[2].data[1], state.mac[5]);
}

TEST(WinSideLanternHidTest, DualSenseEncodeAndPhase2AdaptiveTriggerHook) {
  slhid::report_state_t state;
  state.sequence = 42;
  state.sensor_timestamp = 0x01020304U;
  state.buttons.buttonFlags = platf::MISC_BUTTON | platf::TOUCHPAD_BUTTON | platf::HOME;
  state.battery_state = LI_BATTERY_STATE_FULL;
  state.battery_percentage = 100;

  ASSERT_TRUE(state.touch.apply({.id = {0, 0}, .eventType = LI_TOUCH_EVENT_DOWN, .pointerId = 9, .x = 0.25f, .y = 0.75f, .pressure = 1.0f}, 1920, 1080));

  std::array<std::uint8_t, slhid::MAX_REPORT_BYTES> buf {};
  const auto len = slhid::encode_input_report(slhid::profile_e::dualsense, state, buf);
  ASSERT_EQ(len, 64U);
  EXPECT_EQ(buf[0], 0x01);
  EXPECT_EQ(buf[7], 42);
  EXPECT_EQ(buf[10], 0x07);  // PS + Touchpad + Mute
  EXPECT_EQ(read_le32(&buf[28]), 0x01020304U);
  EXPECT_EQ(buf[33] & 0x80, 0x00);
  EXPECT_EQ(buf[53], 0x1B);

  std::array<std::uint8_t, 48> ds5_out {};
  ds5_out[0] = 0x02;
  ds5_out[1] = 0x01 | 0x04 | 0x08;  // Rumble + Right trigger + Left trigger
  ds5_out[2] = 0x04 | 0x10;  // Lightbar + Player LED
  ds5_out[3] = 0x55;  // Right high-freq motor
  ds5_out[4] = 0xAA;  // Left low-freq motor
  ds5_out[11] = 0x26;  // Right trigger effect mode byte (Phase 2 hook)
  ds5_out[21] = 0x7F;  // Right trigger last effect byte
  ds5_out[22] = 0x21;  // Left trigger effect mode byte (Phase 2 hook)
  ds5_out[32] = 0x5A;  // Left trigger last effect byte
  ds5_out[44] = 0x04;  // Player LED center
  ds5_out[45] = 0xDE;
  ds5_out[46] = 0xAD;
  ds5_out[47] = 0xBE;

  const auto decoded = slhid::decode_output_report(slhid::profile_e::dualsense, 0x02, ds5_out, state);
  ASSERT_TRUE(decoded.has_rumble);
  ASSERT_TRUE(decoded.has_rgb_led);
  ASSERT_TRUE(decoded.has_player_led);
  ASSERT_TRUE(decoded.has_right_trigger_effect);
  ASSERT_TRUE(decoded.has_left_trigger_effect);
  EXPECT_EQ(decoded.high_freq_rumble, slhid::scale_rumble_u8_to_u16(0x55));
  EXPECT_EQ(decoded.low_freq_rumble, slhid::scale_rumble_u8_to_u16(0xAA));
  EXPECT_EQ(decoded.right_trigger_effect[0], 0x26);
  EXPECT_EQ(decoded.right_trigger_effect[10], 0x7F);
  EXPECT_EQ(decoded.left_trigger_effect[0], 0x21);
  EXPECT_EQ(decoded.left_trigger_effect[10], 0x5A);
  EXPECT_EQ(decoded.player_led, 0x04);
  EXPECT_EQ(decoded.led_r, 0xDE);
  EXPECT_EQ(decoded.led_g, 0xAD);
  EXPECT_EQ(decoded.led_b, 0xBE);

  const auto features = slhid::build_default_feature_reports(slhid::profile_e::dualsense, state.mac);
  ASSERT_EQ(features.size(), 3U);
  EXPECT_EQ(features[0].report_id, 0x05);
  EXPECT_EQ(features[0].data.size(), 41U);
  EXPECT_EQ(features[1].report_id, 0x09);
  EXPECT_EQ(features[2].report_id, 0x20);
  EXPECT_EQ(features[2].data.size(), 64U);
  EXPECT_EQ(std::string(reinterpret_cast<const char *>(&features[2].data[1]), 11U), "Oct 28 2024");
  EXPECT_EQ(std::string(reinterpret_cast<const char *>(&features[2].data[12]), 8U), "12:00:00");
  EXPECT_EQ(read_le16(&features[2].data[20]), 0x0001U);
  EXPECT_EQ(read_le16(&features[2].data[22]), 0x0004U);
  EXPECT_EQ(read_le16(&features[2].data[24]), 0x0400U);
  EXPECT_GE(read_le16(&features[2].data[44]), 0x0390U);
  EXPECT_EQ(read_le16(&features[2].data[44]), 0x0520U);
}

TEST(WinSideLanternHidTest, DualSenseEnhancedRumbleStopAndBluetoothReports) {
  slhid::report_state_t state;

  // Modern SDL enhanced_rumble USB Report 0x02: ucEnableBits1=0x02 (bit 0 clear), ucEnableBits3=0x04 at buf[39].
  std::array<std::uint8_t, 48> enhanced_usb {};
  enhanced_usb[0] = 0x02;
  enhanced_usb[1] = 0x02;  // HAPTICS_SELECT only
  enhanced_usb[3] = 0x80;  // Right high-freq motor
  enhanced_usb[4] = 0xFF;  // Left low-freq motor
  enhanced_usb[39] = 0x04;  // ucEnableBits3: enhanced rumble emulation
  const auto enh_evt = slhid::decode_output_report(slhid::profile_e::dualsense, 0x02, enhanced_usb, state);
  ASSERT_TRUE(enh_evt.has_rumble);
  EXPECT_EQ(enh_evt.high_freq_rumble, slhid::scale_rumble_u8_to_u16(0x80));
  EXPECT_EQ(enh_evt.low_freq_rumble, 65535U);

  // Legacy USB Report 0x02 (valid0 & 0x01) continues to work.
  std::array<std::uint8_t, 48> legacy_usb {};
  legacy_usb[0] = 0x02;
  legacy_usb[1] = 0x03;  // COMPATIBLE_VIBRATION | HAPTICS_SELECT
  legacy_usb[3] = 0x40;
  legacy_usb[4] = 0xC0;
  const auto leg_evt = slhid::decode_output_report(slhid::profile_e::dualsense, 0x02, legacy_usb, state);
  ASSERT_TRUE(leg_evt.has_rumble);
  EXPECT_EQ(leg_evt.high_freq_rumble, slhid::scale_rumble_u8_to_u16(0x40));
  EXPECT_EQ(leg_evt.low_freq_rumble, slhid::scale_rumble_u8_to_u16(0xC0));

  // Explicit stop-rumble USB Report 0x02 (all enable bits cleared).
  std::array<std::uint8_t, 48> stop_usb {};
  stop_usb[0] = 0x02;
  const auto stop_evt = slhid::decode_output_report(slhid::profile_e::dualsense, 0x02, stop_usb, state);
  ASSERT_TRUE(stop_evt.has_rumble);
  EXPECT_EQ(stop_evt.high_freq_rumble, 0U);
  EXPECT_EQ(stop_evt.low_freq_rumble, 0U);

  // k_EDS5EffectRumbleStart USB Report 0x02 (valid0=0x02, valid1=0x00, valid2=0x00).
  std::array<std::uint8_t, 48> start_usb {};
  start_usb[0] = 0x02;
  start_usb[1] = 0x02;
  const auto start_evt = slhid::decode_output_report(slhid::profile_e::dualsense, 0x02, start_usb, state);
  ASSERT_TRUE(start_evt.has_rumble);
  EXPECT_EQ(start_evt.high_freq_rumble, 0U);
  EXPECT_EQ(start_evt.low_freq_rumble, 0U);

  // Pure LED-only update must not clobber active rumble.
  std::array<std::uint8_t, 48> led_only {};
  led_only[0] = 0x02;
  led_only[1] = 0x00;
  led_only[2] = 0x04;  // Lightbar update only
  led_only[45] = 0x11;
  led_only[46] = 0x22;
  led_only[47] = 0x33;
  const auto led_evt = slhid::decode_output_report(slhid::profile_e::dualsense, 0x02, led_only, state);
  EXPECT_FALSE(led_evt.has_rumble);
  ASSERT_TRUE(led_evt.has_rgb_led);
  EXPECT_EQ(led_evt.led_r, 0x11);
  EXPECT_EQ(led_evt.led_g, 0x22);
  EXPECT_EQ(led_evt.led_b, 0x33);

  // Pure trigger-effect-only update must not clobber active rumble.
  std::array<std::uint8_t, 48> trig_only {};
  trig_only[0] = 0x02;
  trig_only[1] = 0x04;  // Right trigger effect only
  trig_only[11] = 0x26;
  const auto trig_evt = slhid::decode_output_report(slhid::profile_e::dualsense, 0x02, trig_only, state);
  EXPECT_FALSE(trig_evt.has_rumble);
  EXPECT_TRUE(trig_evt.has_right_trigger_effect);

  // Bluetooth Report 0x31 (78 bytes): DS5EffectsState_t starts at buf[3], ucEnableBits3 at buf[41].
  std::array<std::uint8_t, 78> bt_out {};
  bt_out[0] = 0x31;
  bt_out[1] = 0x01;  // Sequence tag
  bt_out[2] = 0x10;
  bt_out[3] = 0x02 | 0x04 | 0x08;  // HAPTICS_SELECT + Right/Left trigger effects
  bt_out[4] = 0x04 | 0x10;  // Lightbar + Player LED
  bt_out[5] = 0x60;  // Right high-freq motor
  bt_out[6] = 0xA0;  // Left low-freq motor
  bt_out[13] = 0x26;  // RT effect byte 0 (eff[10])
  bt_out[23] = 0x7E;  // RT effect byte 10 (eff[20])
  bt_out[24] = 0x21;  // LT effect byte 0 (eff[21])
  bt_out[34] = 0x5B;  // LT effect byte 10 (eff[31])
  bt_out[41] = 0x04;  // ucEnableBits3 (eff[38]): enhanced rumble emulation
  bt_out[46] = 0x08;  // Player LED (eff[43])
  bt_out[47] = 0xAA;  // R (eff[44])
  bt_out[48] = 0xBB;  // G (eff[45])
  bt_out[49] = 0xCC;  // B (eff[46])
  const auto bt_evt = slhid::decode_output_report(slhid::profile_e::dualsense, 0x31, bt_out, state);
  ASSERT_TRUE(bt_evt.has_rumble);
  EXPECT_EQ(bt_evt.high_freq_rumble, slhid::scale_rumble_u8_to_u16(0x60));
  EXPECT_EQ(bt_evt.low_freq_rumble, slhid::scale_rumble_u8_to_u16(0xA0));
  ASSERT_TRUE(bt_evt.has_right_trigger_effect);
  EXPECT_EQ(bt_evt.right_trigger_effect[0], 0x26);
  EXPECT_EQ(bt_evt.right_trigger_effect[10], 0x7E);
  ASSERT_TRUE(bt_evt.has_left_trigger_effect);
  EXPECT_EQ(bt_evt.left_trigger_effect[0], 0x21);
  EXPECT_EQ(bt_evt.left_trigger_effect[10], 0x5B);
  ASSERT_TRUE(bt_evt.has_player_led);
  EXPECT_EQ(bt_evt.player_led, 0x08);
  ASSERT_TRUE(bt_evt.has_rgb_led);
  EXPECT_EQ(bt_evt.led_r, 0xAA);
  EXPECT_EQ(bt_evt.led_g, 0xBB);
  EXPECT_EQ(bt_evt.led_b, 0xCC);
}

TEST(WinSideLanternHidTest, SwitchProEncodeRumbleAndSubcommandReplies) {
  slhid::report_state_t state;
  state.mac = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
  state.buttons.buttonFlags = platf::A | platf::DPAD_DOWN | platf::START | platf::HOME;
  state.buttons.lt = 200;
  state.buttons.rt = 200;

  platf::gamepad_motion_t accel {};
  accel.motionType = LI_MOTION_TYPE_ACCEL;
  accel.z = slhid::EARTH_G;
  ASSERT_TRUE(slhid::apply_motion(slhid::profile_e::switch_pro, state, accel));

  // Default mode is simple HID 0x3F (12 bytes) for DirectInput/joy.cpl/browser compatibility.
  std::array<std::uint8_t, slhid::MAX_REPORT_BYTES> buf {};
  EXPECT_FALSE(state.switch_full_mode);
  ASSERT_EQ(slhid::encode_input_report(slhid::profile_e::switch_pro, state, buf), 12U);
  EXPECT_EQ(buf[0], 0x3F);
  EXPECT_EQ(buf[1], 0x02 | 0x40 | 0x80);  // A + ZL + ZR
  EXPECT_EQ(buf[2], 0x02 | 0x10);  // Plus + Home
  EXPECT_EQ(buf[3], 4U);  // D-pad Down
  EXPECT_EQ(read_le16(&buf[4]), 32768U);
  EXPECT_EQ(read_le16(&buf[6]), 32767U);
  EXPECT_EQ(read_le16(&buf[8]), 32768U);
  EXPECT_EQ(read_le16(&buf[10]), 32767U);

  // Subcommand 0x03 0x30 switches to full 0x30 input report mode.
  const std::array<std::uint8_t, 12> mode_full_cmd {0x01, 0x00, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40, 0x03, 0x30};
  const auto mode_full_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x01, mode_full_cmd, state);
  ASSERT_TRUE(mode_full_evt.has_switch_reply);
  EXPECT_EQ(mode_full_evt.switch_reply[0], 0x21);
  EXPECT_EQ(mode_full_evt.switch_reply[13], 0x80);
  EXPECT_EQ(mode_full_evt.switch_reply[14], 0x03);
  EXPECT_TRUE(state.switch_full_mode);
  EXPECT_EQ(state.switch_input_mode, 0x30);

  ASSERT_EQ(slhid::encode_input_report(slhid::profile_e::switch_pro, state, buf), 64U);
  EXPECT_EQ(buf[0], 0x30);
  EXPECT_EQ(buf[3] & 0x88, 0x88);  // A + ZR
  EXPECT_EQ(buf[4] & 0x12, 0x12);  // Plus + Home
  EXPECT_EQ(buf[5] & 0x81, 0x81);  // Down + ZL
  EXPECT_EQ(static_cast<std::int16_t>(read_le16(&buf[17])), 4096);  // Accel Z frame 0
  EXPECT_EQ(static_cast<std::int16_t>(read_le16(&buf[29])), 4096);  // Accel Z frame 1

  // Subcommand 0x03 0x3F switches back to simple HID 0x3F mode.
  const std::array<std::uint8_t, 12> mode_simple_cmd {0x01, 0x00, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40, 0x03, 0x3F};
  const auto mode_simple_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x01, mode_simple_cmd, state);
  ASSERT_TRUE(mode_simple_evt.has_switch_reply);
  EXPECT_FALSE(state.switch_full_mode);
  EXPECT_EQ(state.switch_input_mode, 0x3F);
  ASSERT_EQ(slhid::encode_input_report(slhid::profile_e::switch_pro, state, buf), 12U);
  EXPECT_EQ(buf[0], 0x3F);

  // Idle rumble bank should decode to 0.
  const std::array<std::uint8_t, 10> idle_rumble {0x10, 0x00, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40};
  const auto idle_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x10, idle_rumble, state);
  ASSERT_TRUE(idle_evt.has_rumble);
  EXPECT_EQ(idle_evt.low_freq_rumble, 0U);
  EXPECT_EQ(idle_evt.high_freq_rumble, 0U);

  // Subcommand 0x02 (device info) + active rumble.
  const std::array<std::uint8_t, 12> info_cmd {0x01, 0x01, 0x20, 0x80, 0x40, 0x40, 0x20, 0x40, 0x40, 0x40, 0x02, 0x00};
  const auto info_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x01, info_cmd, state);
  ASSERT_TRUE(info_evt.has_switch_reply);
  EXPECT_EQ(info_evt.switch_reply.size(), 64U);
  EXPECT_EQ(info_evt.switch_reply[0], 0x21);
  EXPECT_EQ(info_evt.switch_reply[13], 0x82);
  EXPECT_EQ(info_evt.switch_reply[14], 0x02);
  EXPECT_EQ(info_evt.switch_reply[15], 0x03);  // Firmware 3.48
  EXPECT_EQ(info_evt.switch_reply[16], 0x48);
  EXPECT_EQ(info_evt.switch_reply[17], 0x03);  // Pro Controller
  EXPECT_EQ(info_evt.switch_reply[19], 0x02);
  EXPECT_EQ(info_evt.switch_reply[24], 0x55);
  EXPECT_EQ(info_evt.switch_reply[26], 0x01);  // Use SPI colors
  EXPECT_GT(info_evt.low_freq_rumble, 0U);

  // Subcommand 0x30 (player LEDs), 0x40 (IMU), and 0x48 (vibration).
  const std::array<std::uint8_t, 12> led_cmd {0x01, 0x02, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40, 0x30, 0x05};
  const auto led_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x01, led_cmd, state);
  ASSERT_TRUE(led_evt.has_player_led);
  EXPECT_EQ(led_evt.player_led, 0x05);
  EXPECT_EQ(state.switch_player_leds, 0x05);

  const std::array<std::uint8_t, 12> imu_cmd {0x01, 0x03, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40, 0x40, 0x01};
  const auto imu_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x01, imu_cmd, state);
  ASSERT_TRUE(imu_evt.has_switch_reply);
  EXPECT_EQ(imu_evt.switch_reply[13], 0x80);
  EXPECT_EQ(imu_evt.switch_reply[14], 0x40);
  EXPECT_TRUE(state.switch_imu_enabled);

  const std::array<std::uint8_t, 12> vib_cmd {0x01, 0x04, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40, 0x48, 0x01};
  const auto vib_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x01, vib_cmd, state);
  ASSERT_TRUE(vib_evt.has_switch_reply);
  EXPECT_EQ(vib_evt.switch_reply[13], 0x80);
  EXPECT_EQ(vib_evt.switch_reply[14], 0x48);
  EXPECT_TRUE(state.switch_rumble_enabled);
}

TEST(WinSideLanternHidTest, SwitchProSimpleReportButtonsHatAndAxes) {
  slhid::report_state_t state;
  state.buttons.buttonFlags =
    platf::B | platf::A | platf::Y | platf::X |
    platf::LEFT_BUTTON | platf::RIGHT_BUTTON |
    platf::BACK | platf::START |
    platf::LEFT_STICK | platf::RIGHT_STICK |
    platf::HOME | platf::MISC_BUTTON |
    platf::DPAD_UP | platf::DPAD_LEFT;
  state.buttons.lt = 255;
  state.buttons.rt = 255;
  state.buttons.lsX = 32767;
  state.buttons.lsY = 32767;  // +up -> HID Y near 0
  state.buttons.rsX = -32768;
  state.buttons.rsY = -32767;  // -down -> HID Y near 65535

  std::array<std::uint8_t, slhid::MAX_REPORT_BYTES> buf {};
  ASSERT_EQ(slhid::encode_switch_pro_simple_report(state, buf), 12U);
  EXPECT_EQ(buf[0], 0x3F);
  EXPECT_EQ(buf[1], 0xFF);
  EXPECT_EQ(buf[2], 0x3F);
  EXPECT_EQ(buf[3], 7U);  // North-West
  EXPECT_EQ(read_le16(&buf[4]), 65535U);
  EXPECT_EQ(read_le16(&buf[6]), 0U);
  EXPECT_EQ(read_le16(&buf[8]), 0U);
  EXPECT_EQ(read_le16(&buf[10]), 65534U);

  state.buttons = {};
  ASSERT_EQ(slhid::encode_switch_pro_simple_report(state, buf), 12U);
  EXPECT_EQ(buf[1], 0x00);
  EXPECT_EQ(buf[2], 0x00);
  EXPECT_EQ(buf[3], 8U);  // Neutral hat
}

TEST(WinSideLanternHidTest, SwitchProUsbHandshakeAndSpiFactoryCalibration) {
  slhid::report_state_t state;
  state.mac = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};

  // 0x80 0x01: status + reversed MAC.
  const std::array<std::uint8_t, 2> status_cmd {0x80, 0x01};
  const auto status_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x80, status_cmd, state);
  ASSERT_TRUE(status_evt.has_switch_reply);
  ASSERT_EQ(status_evt.switch_reply.size(), 64U);
  EXPECT_EQ(status_evt.switch_reply[0], 0x81);
  EXPECT_EQ(status_evt.switch_reply[1], 0x01);
  EXPECT_EQ(status_evt.switch_reply[3], 0x03);
  EXPECT_EQ(status_evt.switch_reply[4], 0x55);
  EXPECT_EQ(status_evt.switch_reply[9], 0x02);

  // 0x80 0x02: handshake ACK.
  const std::array<std::uint8_t, 2> hs_cmd {0x80, 0x02};
  const auto hs_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x80, hs_cmd, state);
  ASSERT_TRUE(hs_evt.has_switch_reply);
  EXPECT_EQ(hs_evt.switch_reply.size(), 64U);
  EXPECT_EQ(hs_evt.switch_reply[0], 0x81);
  EXPECT_EQ(hs_evt.switch_reply[1], 0x02);

  // 0x80 0x03: 3Mbit baud switch ACK.
  const std::array<std::uint8_t, 2> baud_cmd {0x80, 0x03};
  const auto baud_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x80, baud_cmd, state);
  ASSERT_TRUE(baud_evt.has_switch_reply);
  EXPECT_EQ(baud_evt.switch_reply[0], 0x81);
  EXPECT_EQ(baud_evt.switch_reply[1], 0x03);

  // 0x80 0x04 / 0x05: force USB / allow timeout without spurious 0x81 reply, preserving 0x3F mode until 0x01 0x03 0x30.
  const std::array<std::uint8_t, 2> force_cmd {0x80, 0x04};
  const auto force_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x80, force_cmd, state);
  EXPECT_FALSE(force_evt.has_switch_reply);
  EXPECT_TRUE(state.switch_usb_force_hid);
  EXPECT_FALSE(state.switch_full_mode);

  const std::array<std::uint8_t, 2> allow_cmd {0x80, 0x05};
  const auto allow_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x80, allow_cmd, state);
  EXPECT_FALSE(allow_evt.has_switch_reply);
  EXPECT_FALSE(state.switch_usb_force_hid);

  // SPI 0x603D: factory stick calibration (18 bytes: left then right).
  const std::array<std::uint8_t, 16> stick_spi {
    0x01, 0x05, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40,
    0x10, 0x3D, 0x60, 0x00, 0x00, 18,
  };
  const auto stick_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x01, stick_spi, state);
  ASSERT_TRUE(stick_evt.has_switch_reply);
  EXPECT_EQ(stick_evt.switch_reply[13], 0x90);
  EXPECT_EQ(stick_evt.switch_reply[14], 0x10);
  const auto unpack_x = [](const std::uint8_t *p) -> std::uint16_t {
    return static_cast<std::uint16_t>(p[0] | ((p[1] & 0x0FU) << 8));
  };
  const auto unpack_y = [](const std::uint8_t *p) -> std::uint16_t {
    return static_cast<std::uint16_t>((p[1] >> 4) | (p[2] << 4));
  };
  const std::uint8_t *lcal = &stick_evt.switch_reply[20];
  EXPECT_EQ(unpack_x(&lcal[0]), 0x07FFU);  // max_above
  EXPECT_EQ(unpack_y(&lcal[0]), 0x07FFU);
  EXPECT_EQ(unpack_x(&lcal[3]), 0x0800U);  // center
  EXPECT_EQ(unpack_y(&lcal[3]), 0x0800U);
  EXPECT_EQ(unpack_x(&lcal[6]), 0x0800U);  // min_below
  EXPECT_EQ(unpack_y(&lcal[6]), 0x0800U);
  const std::uint8_t *rcal = &stick_evt.switch_reply[29];
  EXPECT_EQ(unpack_x(&rcal[0]), 0x0800U);  // center
  EXPECT_EQ(unpack_y(&rcal[0]), 0x0800U);
  EXPECT_EQ(unpack_x(&rcal[3]), 0x0800U);  // min_below
  EXPECT_EQ(unpack_y(&rcal[3]), 0x0800U);
  EXPECT_EQ(unpack_x(&rcal[6]), 0x07FFU);  // max_above
  EXPECT_EQ(unpack_y(&rcal[6]), 0x07FFU);

  // SPI 0x6020: factory IMU calibration (24 bytes).
  const std::array<std::uint8_t, 16> imu_spi {
    0x01, 0x06, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40,
    0x10, 0x20, 0x60, 0x00, 0x00, 24,
  };
  const auto imu_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x01, imu_spi, state);
  ASSERT_TRUE(imu_evt.has_switch_reply);
  EXPECT_EQ(read_le16(&imu_evt.switch_reply[20]), 0x0000U);
  EXPECT_EQ(read_le16(&imu_evt.switch_reply[26]), 0x4000U);
  EXPECT_EQ(read_le16(&imu_evt.switch_reply[32]), 0x0000U);
  EXPECT_EQ(read_le16(&imu_evt.switch_reply[38]), 0x343BU);

  // SPI 0x6050: factory colors (12 bytes).
  const std::array<std::uint8_t, 16> color_spi {
    0x01, 0x07, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40,
    0x10, 0x50, 0x60, 0x00, 0x00, 12,
  };
  const auto color_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x01, color_spi, state);
  ASSERT_TRUE(color_evt.has_switch_reply);
  EXPECT_EQ(color_evt.switch_reply[20], 0x32);
  EXPECT_EQ(color_evt.switch_reply[23], 0xE6);
  EXPECT_EQ(color_evt.switch_reply[26], 0x32);
  EXPECT_EQ(color_evt.switch_reply[29], 0x32);

  // SPI 0x8010: user calibration absent (all 0xFF).
  const std::array<std::uint8_t, 16> user_spi {
    0x01, 0x08, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40,
    0x10, 0x10, 0x80, 0x00, 0x00, 22,
  };
  const auto user_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x01, user_spi, state);
  ASSERT_TRUE(user_evt.has_switch_reply);
  for (std::size_t i = 0; i < 22; ++i) {
    EXPECT_EQ(user_evt.switch_reply[20 + i], 0xFF) << "i=" << i;
  }
}

TEST(WinSideLanternHidTest, SwitchProHdRumbleDecoding) {
  slhid::report_state_t state;

  // Non-default HF/LF frequency bits with zero amplitude must decode to 0 (not ~50%).
  const std::array<std::uint8_t, 10> non_default_zero {
    0x10, 0x01,
    0xA5, 0x01, 0x33, 0x40,  // Left: HF freq 0x1A5 amp 0, LF freq 0x33 bit7=0 amp 0x40 (0)
    0xFF, 0x01, 0x7F, 0x40,  // Right: HF freq 0x1FF amp 0, LF freq 0x7F bit7=0 amp 0x40 (0)
  };
  const auto zero_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x10, non_default_zero, state);
  ASSERT_TRUE(zero_evt.has_rumble);
  EXPECT_EQ(zero_evt.low_freq_rumble, 0U);
  EXPECT_EQ(zero_evt.high_freq_rumble, 0U);

  // Exact piecewise-logarithmic amplitude checks (matching Switch HD Rumble table).
  // Subtle / half-step LF encoding: step 1 (0x8040 -> 514), step 2 (0x0041 -> 775).
  const std::array<std::uint8_t, 10> lf_half_steps {
    0x10, 0x02,
    0x00, 0x00, 0xC0, 0x40,  // Left: 0x8040 -> step 1
    0x00, 0x00, 0x40, 0x41,  // Right: 0x0041 -> step 2
  };
  const auto half_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x10, lf_half_steps, state);
  ASSERT_TRUE(half_evt.has_rumble);
  EXPECT_EQ(half_evt.low_freq_rumble, 514U);
  EXPECT_EQ(half_evt.high_freq_rumble, 775U);

  // Step 3 (0x8041 -> 921) and step 99 (0x8071 -> 64315).
  const std::array<std::uint8_t, 10> lf_odd_steps {
    0x10, 0x03,
    0x00, 0x00, 0xA0, 0x41,  // Left: freq 0x20, bit7=1, 0x41 -> step 3
    0x00, 0x00, 0xC0, 0x71,  // Right: freq 0x40, bit7=1, 0x71 -> step 99
  };
  const auto odd_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x10, lf_odd_steps, state);
  ASSERT_TRUE(odd_evt.has_rumble);
  EXPECT_EQ(odd_evt.low_freq_rumble, 921U);
  EXPECT_EQ(odd_evt.high_freq_rumble, 64315U);

  // Low, mid, and 0.5x-curve HF amplitudes (bit 0 is HF freq MSB and must not affect amplitude).
  // Step 1 (0x02 -> 514), step 32 (0x40 -> 15067), step 50 (0x64 -> 22251), step 68 (0x88 -> 32861).
  const std::array<std::uint8_t, 10> hf_low_step32 {
    0x10, 0x04,
    0x20, 0x02 | 0x01, 0x40, 0x40,  // Left: HF 0x02 (step 1) with freq bit 0 set
    0x20, 0x40 | 0x01, 0x40, 0x40,  // Right: HF 0x40 (step 32) with freq bit 0 set
  };
  const auto hf_32_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x10, hf_low_step32, state);
  ASSERT_TRUE(hf_32_evt.has_rumble);
  EXPECT_EQ(hf_32_evt.low_freq_rumble, 514U);
  EXPECT_EQ(hf_32_evt.high_freq_rumble, 15067U);

  const std::array<std::uint8_t, 10> hf_mid_step68 {
    0x10, 0x05,
    0x20, 0x64 | 0x01, 0x40, 0x40,  // Left: HF 0x64 (step 50) -> 22251
    0x20, 0x88 | 0x01, 0x40, 0x40,  // Right: HF 0x88 (step 68) -> 32861
  };
  const auto hf_68_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x10, hf_mid_step68, state);
  ASSERT_TRUE(hf_68_evt.has_rumble);
  EXPECT_EQ(hf_68_evt.low_freq_rumble, 22251U);
  EXPECT_EQ(hf_68_evt.high_freq_rumble, 32861U);

  // Equivalent LF steps match HF steps (step 32: 0x0050 -> 15067, step 68: 0x0062 -> 32861).
  const std::array<std::uint8_t, 10> lf_curve_check {
    0x10, 0x06,
    0x00, 0x00, 0x40, 0x50,  // Left: LF step 32 -> 15067
    0x00, 0x00, 0x40, 0x62,  // Right: LF step 68 -> 32861
  };
  const auto lf_curve_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x10, lf_curve_check, state);
  ASSERT_TRUE(lf_curve_evt.has_rumble);
  EXPECT_EQ(lf_curve_evt.low_freq_rumble, 15067U);
  EXPECT_EQ(lf_curve_evt.high_freq_rumble, 32861U);

  // Standard max HF (0xC8) and standard max LF (0x0072) both map to 65535.
  const std::array<std::uint8_t, 10> max_standard {
    0x10, 0x07,
    0x00, 0xC8, 0x40, 0x40,  // Left: HF max 0xC8 (step 100), LF 0
    0x00, 0x00, 0x40, 0x72,  // Right: HF 0, LF max 0x0072 (step 100)
  };
  const auto max_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x10, max_standard, state);
  ASSERT_TRUE(max_evt.has_rumble);
  EXPECT_EQ(max_evt.low_freq_rumble, 65535U);
  EXPECT_EQ(max_evt.high_freq_rumble, 65535U);

  // Mid LF (0x0059 = step 50 -> 22251) and combined HF + LF taking the peak band per block.
  const std::array<std::uint8_t, 10> combined_peak {
    0x10, 0x08,
    0x00, 0x20, 0x40, 0x59,  // Left: HF step 16 (7698), LF step 50 (22251) -> peak 22251
    0x00, 0xA0, 0xC0, 0x48,  // Right: HF step 80 (42616), LF step 17 (8039) -> peak 42616
  };
  const auto peak_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x10, combined_peak, state);
  ASSERT_TRUE(peak_evt.has_rumble);
  EXPECT_EQ(peak_evt.low_freq_rumble, 22251U);
  EXPECT_EQ(peak_evt.high_freq_rumble, 42616U);

  // Strict monotonic increase across all 101 HF and LF encoded steps, with HF == LF at every step.
  std::uint16_t prev = 0;
  for (unsigned step = 0; step <= 100; ++step) {
    const auto hf_byte = static_cast<std::uint8_t>(step << 1);
    const auto lf_b2 = static_cast<std::uint8_t>((step & 1U) ? 0xC0U : 0x40U);
    const auto lf_b3 = static_cast<std::uint8_t>(0x40U + (step >> 1));
    const std::array<std::uint8_t, 10> sweep {
      0x10, static_cast<std::uint8_t>(step),
      0x00, hf_byte, 0x40, 0x40,  // Left: HF only
      0x00, 0x00, lf_b2, lf_b3,   // Right: LF only
    };
    const auto sweep_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x10, sweep, state);
    ASSERT_TRUE(sweep_evt.has_rumble);
    EXPECT_EQ(sweep_evt.low_freq_rumble, sweep_evt.high_freq_rumble) << "step=" << step;
    if (step == 0) {
      EXPECT_EQ(sweep_evt.low_freq_rumble, 0U);
    } else {
      EXPECT_GT(sweep_evt.low_freq_rumble, prev) << "step=" << step;
    }
    prev = sweep_evt.low_freq_rumble;
  }
  EXPECT_EQ(prev, 65535U);

  // Sub-baseline LF (< 0x40, even with bit 7 set) clamps to 0 without underflow.
  const std::array<std::uint8_t, 10> sub_baseline {
    0x10, 0x09,
    0x00, 0x00, 0x40, 0x00,  // Left: LF 0x00 < 0x40 -> 0
    0x00, 0x00, 0xC0, 0x3F,  // Right: LF 0x3F < 0x40 with parity bit -> 0
  };
  const auto sub_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x10, sub_baseline, state);
  ASSERT_TRUE(sub_evt.has_rumble);
  EXPECT_EQ(sub_evt.low_freq_rumble, 0U);
  EXPECT_EQ(sub_evt.high_freq_rumble, 0U);

  // Overdrive / invalid high values safely clamp to 65535 without wraparound.
  const std::array<std::uint8_t, 10> overdrive {
    0x10, 0x0A,
    0x00, 0xFE, 0xC0, 0x72,  // Left: HF 0xFE (step 127), LF 0x8072 (step 101) -> 65535
    0x00, 0x00, 0x40, 0xC0,  // Right: LF 0xC0 (bit 7 set in byte[3], > 0x72) -> 65535 (not 0)
  };
  const auto over_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x10, overdrive, state);
  ASSERT_TRUE(over_evt.has_rumble);
  EXPECT_EQ(over_evt.low_freq_rumble, 65535U);
  EXPECT_EQ(over_evt.high_freq_rumble, 65535U);

  // Independent left vs right blocks on subcommand report 0x01.
  const std::array<std::uint8_t, 12> left_only_01 {
    0x01, 0x0B,
    0x00, 0x64, 0x40, 0x40,  // Left: HF step 50 -> 22251
    0x00, 0x01, 0x40, 0x40,  // Right: idle -> 0
    0x48, 0x01,
  };
  const auto left_01_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x01, left_only_01, state);
  ASSERT_TRUE(left_01_evt.has_rumble);
  EXPECT_EQ(left_01_evt.low_freq_rumble, 22251U);
  EXPECT_EQ(left_01_evt.high_freq_rumble, 0U);
}

TEST(WinSideLanternHidTest, FeedbackDeduplicationHelper) {
  slhid::rumble_led_dedup_t dedup;
  EXPECT_TRUE(dedup.should_send_rumble(0, 0));
  EXPECT_FALSE(dedup.should_send_rumble(0, 0));
  EXPECT_TRUE(dedup.should_send_rumble(1000, 0));
  EXPECT_FALSE(dedup.should_send_rumble(1000, 0));
  EXPECT_TRUE(dedup.should_send_rgb_led(10, 20, 30));
  EXPECT_FALSE(dedup.should_send_rgb_led(10, 20, 30));
  EXPECT_TRUE(dedup.should_send_rgb_led(10, 20, 31));
  dedup.reset();
  EXPECT_TRUE(dedup.should_send_rumble(1000, 0));
  EXPECT_TRUE(dedup.should_send_rgb_led(10, 20, 31));
}

TEST(WinSideLanternHidTest, AdaptiveTriggerDedupMappingAndRebindReplay) {
  slhid::report_state_t state;
  slhid::rumble_led_dedup_t dedup;

  // Empty snapshot before any adaptive trigger packet has been observed.
  EXPECT_TRUE(dedup.snapshot_adaptive_triggers().empty());

  // Build DualSense USB Output Report 0x02 with distinct Right (11..21) and Left (22..32) blocks.
  std::array<std::uint8_t, 48> ds5_out {};
  ds5_out[0] = 0x02;
  ds5_out[1] = 0x04 | 0x08;  // Right + Left adaptive triggers
  ds5_out[11] = 0x25;  // Right trigger mode (Weapon)
  for (std::size_t i = 0; i < DS_EFFECT_PAYLOAD_SIZE; ++i) {
    ds5_out[12 + i] = static_cast<std::uint8_t>(0xA0 + i);
  }
  ds5_out[22] = 0x21;  // Left trigger mode (Feedback)
  for (std::size_t i = 0; i < DS_EFFECT_PAYLOAD_SIZE; ++i) {
    ds5_out[23 + i] = static_cast<std::uint8_t>(0x10 + i);
  }

  const auto evt1 = slhid::decode_output_report(slhid::profile_e::dualsense, 0x02, ds5_out, state);
  const auto update1 = dedup.filter_adaptive_triggers(evt1);
  ASSERT_FALSE(update1.empty());
  EXPECT_EQ(update1.event_flags, static_cast<std::uint8_t>(DS_EFFECT_LEFT_TRIGGER | DS_EFFECT_RIGHT_TRIGGER));
  EXPECT_EQ(update1.type_left, 0x21);
  EXPECT_EQ(update1.type_right, 0x25);
  EXPECT_EQ(update1.left[0], 0x10);
  EXPECT_EQ(update1.left[9], 0x19);
  EXPECT_EQ(update1.right[0], 0xA0);
  EXPECT_EQ(update1.right[9], 0xA9);

  // Verify Moonlight feedback message keeps Left and Right strictly aligned (no swap).
  const auto msg = slhid::make_adaptive_triggers_feedback(3, update1);
  EXPECT_EQ(msg.type, platf::gamepad_feedback_e::set_adaptive_triggers);
  EXPECT_EQ(msg.id, 3U);
  EXPECT_EQ(msg.data.adaptive_triggers.event_flags, static_cast<std::uint8_t>(DS_EFFECT_LEFT_TRIGGER | DS_EFFECT_RIGHT_TRIGGER));
  EXPECT_EQ(msg.data.adaptive_triggers.type_left, 0x21);
  EXPECT_EQ(msg.data.adaptive_triggers.type_right, 0x25);
  EXPECT_EQ(msg.data.adaptive_triggers.left[0], 0x10);
  EXPECT_EQ(msg.data.adaptive_triggers.left[9], 0x19);
  EXPECT_EQ(msg.data.adaptive_triggers.right[0], 0xA0);
  EXPECT_EQ(msg.data.adaptive_triggers.right[9], 0xA9);

  // Identical repeat (e.g. game resending full 48-byte report every frame) must be suppressed.
  EXPECT_TRUE(dedup.filter_adaptive_triggers(evt1).empty());

  // Changing only the right trigger emits only DS_EFFECT_RIGHT_TRIGGER and leaves left zeroed.
  ds5_out[11] = 0x26;  // Right trigger -> Vibration
  ds5_out[12] = 0x3C;
  const auto evt2 = slhid::decode_output_report(slhid::profile_e::dualsense, 0x02, ds5_out, state);
  const auto update2 = dedup.filter_adaptive_triggers(evt2);
  ASSERT_FALSE(update2.empty());
  EXPECT_EQ(update2.event_flags, DS_EFFECT_RIGHT_TRIGGER);
  EXPECT_EQ(update2.type_right, 0x26);
  EXPECT_EQ(update2.right[0], 0x3C);
  EXPECT_EQ(update2.type_left, 0x00);
  EXPECT_EQ(update2.left[0], 0x00);

  // Changing only the left trigger to Off (0x05) emits only DS_EFFECT_LEFT_TRIGGER.
  ds5_out[22] = 0x05;
  for (std::size_t i = 0; i < DS_EFFECT_PAYLOAD_SIZE; ++i) {
    ds5_out[23 + i] = 0x00;
  }
  const auto evt3 = slhid::decode_output_report(slhid::profile_e::dualsense, 0x02, ds5_out, state);
  const auto update3 = dedup.filter_adaptive_triggers(evt3);
  ASSERT_FALSE(update3.empty());
  EXPECT_EQ(update3.event_flags, DS_EFFECT_LEFT_TRIGGER);
  EXPECT_EQ(update3.type_left, 0x05);
  EXPECT_EQ(update3.left[0], 0x00);
  EXPECT_EQ(update3.type_right, 0x00);

  // Rebind replay: snapshot -> reset -> restore preserves latest Left (0x05) + Right (0x26).
  const auto snap = dedup.snapshot_adaptive_triggers();
  ASSERT_EQ(snap.event_flags, static_cast<std::uint8_t>(DS_EFFECT_LEFT_TRIGGER | DS_EFFECT_RIGHT_TRIGGER));
  EXPECT_EQ(snap.type_left, 0x05);
  EXPECT_EQ(snap.type_right, 0x26);
  EXPECT_EQ(snap.right[0], 0x3C);

  dedup.reset();
  EXPECT_TRUE(dedup.snapshot_adaptive_triggers().empty());
  dedup.restore_adaptive_triggers(snap);
  // After restoring the replayed state, identical repeat is still deduplicated.
  EXPECT_TRUE(dedup.filter_adaptive_triggers(evt3).empty());
  // A subsequent change is forwarded immediately.
  ds5_out[11] = 0x05;
  const auto evt4 = slhid::decode_output_report(slhid::profile_e::dualsense, 0x02, ds5_out, state);
  const auto update4 = dedup.filter_adaptive_triggers(evt4);
  EXPECT_EQ(update4.event_flags, DS_EFFECT_RIGHT_TRIGGER);
  EXPECT_EQ(update4.type_right, 0x05);
}
