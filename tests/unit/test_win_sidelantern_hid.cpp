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

  const std::array<std::uint8_t, 9> rumble_out {0x03, 0x03, 0x00, 0x00, 0x80, 0xFF, 0x05, 0x00, 0x00};
  const auto decoded = slhid::decode_output_report(slhid::profile_e::xbox_one, 0x03, rumble_out, state);
  ASSERT_TRUE(decoded.has_rumble);
  EXPECT_EQ(decoded.low_freq_rumble, slhid::scale_rumble_u8_to_u16(0x80));
  EXPECT_EQ(decoded.high_freq_rumble, 65535U);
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

  std::array<std::uint8_t, slhid::MAX_REPORT_BYTES> buf {};
  ASSERT_EQ(slhid::encode_input_report(slhid::profile_e::switch_pro, state, buf), 64U);
  EXPECT_EQ(buf[0], 0x30);
  EXPECT_EQ(buf[3] & 0x88, 0x88);  // A + ZR
  EXPECT_EQ(buf[4] & 0x12, 0x12);  // Plus + Home
  EXPECT_EQ(buf[5] & 0x81, 0x81);  // Down + ZL
  EXPECT_EQ(static_cast<std::int16_t>(read_le16(&buf[17])), 4096);  // Accel Z frame 0
  EXPECT_EQ(static_cast<std::int16_t>(read_le16(&buf[29])), 4096);  // Accel Z frame 1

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
  EXPECT_EQ(info_evt.switch_reply[19], 0x02);
  EXPECT_EQ(info_evt.switch_reply[24], 0x55);
  EXPECT_GT(info_evt.low_freq_rumble, 0U);

  // Subcommand 0x30 (player LEDs).
  const std::array<std::uint8_t, 12> led_cmd {0x01, 0x02, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40, 0x30, 0x05};
  const auto led_evt = slhid::decode_output_report(slhid::profile_e::switch_pro, 0x01, led_cmd, state);
  ASSERT_TRUE(led_evt.has_player_led);
  EXPECT_EQ(led_evt.player_led, 0x05);
  EXPECT_EQ(state.switch_player_leds, 0x05);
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
