/**
 * @file player/src/input_map.cpp
 * @brief SDL3-to-Moonlight input translation tables and local hotkey detection.
 */
#include "input_map.h"

#include <algorithm>
#include <cmath>

namespace sidelantern::player {

  KeyMapping sdl_scancode_to_vk(SDL_Scancode scancode) {
    // Letters A-Z (0x41 - 0x5A)
    if (scancode >= SDL_SCANCODE_A && scancode <= SDL_SCANCODE_Z) {
      return {static_cast<short>(0x41 + (scancode - SDL_SCANCODE_A)), false};
    }

    // Top-row digits 1-9 (0x31 - 0x39) and 0 (0x30)
    if (scancode >= SDL_SCANCODE_1 && scancode <= SDL_SCANCODE_9) {
      return {static_cast<short>(0x31 + (scancode - SDL_SCANCODE_1)), false};
    }
    if (scancode == SDL_SCANCODE_0) {
      return {0x30, false};
    }

    // Function keys F1-F12 (0x70 - 0x7B) and F13-F24 (0x7C - 0x87)
    if (scancode >= SDL_SCANCODE_F1 && scancode <= SDL_SCANCODE_F12) {
      return {static_cast<short>(0x70 + (scancode - SDL_SCANCODE_F1)), false};
    }
    if (scancode >= SDL_SCANCODE_F13 && scancode <= SDL_SCANCODE_F24) {
      return {static_cast<short>(0x7C + (scancode - SDL_SCANCODE_F13)), false};
    }

    // Numpad digits 1-9 (0x61 - 0x69) and 0 (0x60)
    if (scancode >= SDL_SCANCODE_KP_1 && scancode <= SDL_SCANCODE_KP_9) {
      return {static_cast<short>(0x61 + (scancode - SDL_SCANCODE_KP_1)), false};
    }
    if (scancode == SDL_SCANCODE_KP_0) {
      return {0x60, false};
    }

    switch (scancode) {
      // Editing & whitespace
      case SDL_SCANCODE_RETURN:
        return {0x0D, false};  // VK_RETURN
      case SDL_SCANCODE_ESCAPE:
        return {0x1B, false};  // VK_ESCAPE
      case SDL_SCANCODE_BACKSPACE:
        return {0x08, false};  // VK_BACK
      case SDL_SCANCODE_TAB:
        return {0x09, false};  // VK_TAB
      case SDL_SCANCODE_SPACE:
        return {0x20, false};  // VK_SPACE

      // Punctuation / OEM keys (US layout)
      case SDL_SCANCODE_MINUS:
        return {0xBD, false};  // VK_OEM_MINUS
      case SDL_SCANCODE_EQUALS:
        return {0xBB, false};  // VK_OEM_PLUS
      case SDL_SCANCODE_LEFTBRACKET:
        return {0xDB, false};  // VK_OEM_4
      case SDL_SCANCODE_RIGHTBRACKET:
        return {0xDD, false};  // VK_OEM_6
      case SDL_SCANCODE_BACKSLASH:
      case SDL_SCANCODE_NONUSHASH:
        return {0xDC, false};  // VK_OEM_5
      case SDL_SCANCODE_SEMICOLON:
        return {0xBA, false};  // VK_OEM_1
      case SDL_SCANCODE_APOSTROPHE:
        return {0xDE, false};  // VK_OEM_7
      case SDL_SCANCODE_GRAVE:
        return {0xC0, false};  // VK_OEM_3
      case SDL_SCANCODE_COMMA:
        return {0xBC, false};  // VK_OEM_COMMA
      case SDL_SCANCODE_PERIOD:
        return {0xBE, false};  // VK_OEM_PERIOD
      case SDL_SCANCODE_SLASH:
        return {0xBF, false};  // VK_OEM_2
      case SDL_SCANCODE_NONUSBACKSLASH:
        return {0xE2, false};  // VK_OEM_102

      // Lock & system keys
      case SDL_SCANCODE_CAPSLOCK:
        return {0x14, false};  // VK_CAPITAL
      case SDL_SCANCODE_PRINTSCREEN:
        return {0x2C, true};  // VK_SNAPSHOT
      case SDL_SCANCODE_SCROLLLOCK:
        return {0x91, false};  // VK_SCROLL
      case SDL_SCANCODE_PAUSE:
        return {0x13, false};  // VK_PAUSE
      case SDL_SCANCODE_NUMLOCKCLEAR:
        return {0x90, true};  // VK_NUMLOCK

      // Navigation cluster (extended)
      case SDL_SCANCODE_INSERT:
        return {0x2D, true};  // VK_INSERT
      case SDL_SCANCODE_HOME:
        return {0x24, true};  // VK_HOME
      case SDL_SCANCODE_PAGEUP:
        return {0x21, true};  // VK_PRIOR
      case SDL_SCANCODE_DELETE:
        return {0x2E, true};  // VK_DELETE
      case SDL_SCANCODE_END:
        return {0x23, true};  // VK_END
      case SDL_SCANCODE_PAGEDOWN:
        return {0x22, true};  // VK_NEXT
      case SDL_SCANCODE_RIGHT:
        return {0x27, true};  // VK_RIGHT
      case SDL_SCANCODE_LEFT:
        return {0x25, true};  // VK_LEFT
      case SDL_SCANCODE_DOWN:
        return {0x28, true};  // VK_DOWN
      case SDL_SCANCODE_UP:
        return {0x26, true};  // VK_UP

      // Numpad operators
      case SDL_SCANCODE_KP_DIVIDE:
        return {0x6F, true};  // VK_DIVIDE
      case SDL_SCANCODE_KP_MULTIPLY:
        return {0x6A, false};  // VK_MULTIPLY
      case SDL_SCANCODE_KP_MINUS:
        return {0x6D, false};  // VK_SUBTRACT
      case SDL_SCANCODE_KP_PLUS:
        return {0x6B, false};  // VK_ADD
      case SDL_SCANCODE_KP_ENTER:
        return {0x0D, true};  // VK_RETURN (extended)
      case SDL_SCANCODE_KP_PERIOD:
        return {0x6E, false};  // VK_DECIMAL

      // Modifiers & menu
      case SDL_SCANCODE_LCTRL:
        return {0xA2, false};  // VK_LCONTROL
      case SDL_SCANCODE_LSHIFT:
        return {0xA0, false};  // VK_LSHIFT
      case SDL_SCANCODE_LALT:
        return {0xA4, false};  // VK_LMENU
      case SDL_SCANCODE_LGUI:
        return {0x5B, true};  // VK_LWIN
      case SDL_SCANCODE_RCTRL:
        return {0xA3, true};  // VK_RCONTROL
      case SDL_SCANCODE_RSHIFT:
        return {0xA1, false};  // VK_RSHIFT
      case SDL_SCANCODE_RALT:
        return {0xA5, true};  // VK_RMENU
      case SDL_SCANCODE_RGUI:
        return {0x5C, true};  // VK_RWIN
      case SDL_SCANCODE_APPLICATION:
        return {0x5D, true};  // VK_APPS

      // Media / volume
      case SDL_SCANCODE_MUTE:
        return {0xAD, true};  // VK_VOLUME_MUTE
      case SDL_SCANCODE_VOLUMEDOWN:
        return {0xAE, true};  // VK_VOLUME_DOWN
      case SDL_SCANCODE_VOLUMEUP:
        return {0xAF, true};  // VK_VOLUME_UP
      case SDL_SCANCODE_MEDIA_NEXT_TRACK:
        return {0xB0, true};  // VK_MEDIA_NEXT_TRACK
      case SDL_SCANCODE_MEDIA_PREVIOUS_TRACK:
        return {0xB1, true};  // VK_MEDIA_PREV_TRACK
      case SDL_SCANCODE_MEDIA_STOP:
        return {0xB2, true};  // VK_MEDIA_STOP
      case SDL_SCANCODE_MEDIA_PLAY:
      case SDL_SCANCODE_MEDIA_PLAY_PAUSE:
        return {0xB3, true};  // VK_MEDIA_PLAY_PAUSE

      default:
        return {0, false};
    }
  }

  char sdl_keymod_to_li_modifiers(uint16_t sdl_mod, bool extended) {
    char modifiers = 0;
    if ((sdl_mod & SDL_KMOD_SHIFT) != 0) {
      modifiers |= MODIFIER_SHIFT;
    }
    if ((sdl_mod & SDL_KMOD_CTRL) != 0) {
      modifiers |= MODIFIER_CTRL;
    }
    if ((sdl_mod & SDL_KMOD_ALT) != 0) {
      modifiers |= MODIFIER_ALT;
    }
    if ((sdl_mod & SDL_KMOD_GUI) != 0) {
      modifiers |= MODIFIER_META;
    }
    if (extended) {
      modifiers |= MODIFIER_EXTENDED;
    }
    return modifiers;
  }

  uint16_t combine_physical_modifier_mask(
    uint16_t event_mod,
    uint16_t live_mod,
    bool ctrl_down,
    bool alt_down,
    bool shift_down
  ) {
    uint16_t combined = static_cast<uint16_t>(event_mod | live_mod);
    if (ctrl_down) {
      combined = static_cast<uint16_t>(combined | SDL_KMOD_LCTRL);
    }
    if (alt_down) {
      combined = static_cast<uint16_t>(combined | SDL_KMOD_LALT);
    }
    if (shift_down) {
      combined = static_cast<uint16_t>(combined | SDL_KMOD_LSHIFT);
    }
    return combined;
  }

  LocalHotkey detect_local_hotkey(SDL_Scancode scancode, uint16_t sdl_mod) {
    const bool has_ctrl = (sdl_mod & SDL_KMOD_CTRL) != 0;
    const bool has_alt = (sdl_mod & SDL_KMOD_ALT) != 0;
    const bool has_shift = (sdl_mod & SDL_KMOD_SHIFT) != 0;
    if (!has_ctrl || !has_alt || !has_shift) {
      return LocalHotkey::None;
    }
    switch (scancode) {
      case SDL_SCANCODE_Q:
        return LocalHotkey::Quit;
      case SDL_SCANCODE_Z:
        return LocalHotkey::ToggleGrab;
      case SDL_SCANCODE_F:
        return LocalHotkey::ToggleFullscreen;
      case SDL_SCANCODE_S:
        return LocalHotkey::ToggleStatsOverlay;
      case SDL_SCANCODE_M:
        return LocalHotkey::ToggleMic;
      default:
        return LocalHotkey::None;
    }
  }

  int sdl_mouse_button_to_li(uint8_t sdl_button) {
    switch (sdl_button) {
      case SDL_BUTTON_LEFT:
        return BUTTON_LEFT;
      case SDL_BUTTON_MIDDLE:
        return BUTTON_MIDDLE;
      case SDL_BUTTON_RIGHT:
        return BUTTON_RIGHT;
      case SDL_BUTTON_X1:
        return BUTTON_X1;
      case SDL_BUTTON_X2:
        return BUTTON_X2;
      default:
        return 0;
    }
  }

  int sdl_controller_button_to_li_flag(SDL_GamepadButton button) {
    switch (button) {
      case SDL_GAMEPAD_BUTTON_SOUTH:
        return A_FLAG;
      case SDL_GAMEPAD_BUTTON_EAST:
        return B_FLAG;
      case SDL_GAMEPAD_BUTTON_WEST:
        return X_FLAG;
      case SDL_GAMEPAD_BUTTON_NORTH:
        return Y_FLAG;
      case SDL_GAMEPAD_BUTTON_BACK:
        return BACK_FLAG;
      case SDL_GAMEPAD_BUTTON_GUIDE:
        return SPECIAL_FLAG;
      case SDL_GAMEPAD_BUTTON_START:
        return PLAY_FLAG;
      case SDL_GAMEPAD_BUTTON_LEFT_STICK:
        return LS_CLK_FLAG;
      case SDL_GAMEPAD_BUTTON_RIGHT_STICK:
        return RS_CLK_FLAG;
      case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        return LB_FLAG;
      case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
        return RB_FLAG;
      case SDL_GAMEPAD_BUTTON_DPAD_UP:
        return UP_FLAG;
      case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        return DOWN_FLAG;
      case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        return LEFT_FLAG;
      case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        return RIGHT_FLAG;
      case SDL_GAMEPAD_BUTTON_MISC1:
        return MISC_FLAG;
      case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1:
        return PADDLE1_FLAG;
      case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1:
        return PADDLE2_FLAG;
      case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2:
        return PADDLE3_FLAG;
      case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2:
        return PADDLE4_FLAG;
      case SDL_GAMEPAD_BUTTON_TOUCHPAD:
        return TOUCHPAD_FLAG;
      default:
        return 0;
    }
  }

  uint8_t sdl_gamepad_type_to_li(SDL_GamepadType type) {
    switch (type) {
      case SDL_GAMEPAD_TYPE_PS3:
      case SDL_GAMEPAD_TYPE_PS4:
      case SDL_GAMEPAD_TYPE_PS5:
        return LI_CTYPE_PS;
      case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
      case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
      case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
      case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        return LI_CTYPE_NINTENDO;
      case SDL_GAMEPAD_TYPE_XBOX360:
      case SDL_GAMEPAD_TYPE_XBOXONE:
      case SDL_GAMEPAD_TYPE_STANDARD:
      case SDL_GAMEPAD_TYPE_UNKNOWN:
      default:
        return LI_CTYPE_XBOX;
    }
  }

  const char *li_gamepad_type_label(uint8_t li_type) {
    switch (li_type) {
      case LI_CTYPE_PS:
        return "ps";
      case LI_CTYPE_NINTENDO:
        return "nintendo";
      case LI_CTYPE_XBOX:
        return "xbox";
      case LI_CTYPE_STEAM:
        return "steam";
      default:
        return "unknown";
    }
  }

  LiBatteryInfo sdl_power_state_to_li_battery(SDL_PowerState state, int percent) {
    LiBatteryInfo info;
    switch (state) {
      case SDL_POWERSTATE_ON_BATTERY:
        info.state = LI_BATTERY_STATE_DISCHARGING;
        break;
      case SDL_POWERSTATE_NO_BATTERY:
        info.state = LI_BATTERY_STATE_NOT_PRESENT;
        break;
      case SDL_POWERSTATE_CHARGING:
        info.state = LI_BATTERY_STATE_CHARGING;
        break;
      case SDL_POWERSTATE_CHARGED:
        info.state = LI_BATTERY_STATE_FULL;
        break;
      case SDL_POWERSTATE_ERROR:
      case SDL_POWERSTATE_UNKNOWN:
      default:
        info.state = LI_BATTERY_STATE_UNKNOWN;
        break;
    }
    if (percent >= 0 && percent <= 100) {
      info.percentage = static_cast<uint8_t>(percent);
    } else {
      info.percentage = LI_BATTERY_PERCENTAGE_UNKNOWN;
    }
    return info;
  }

  GamepadMetadata compute_gamepad_metadata(const GamepadCapabilityInputs &inputs) {
    GamepadMetadata meta;
    meta.li_type = sdl_gamepad_type_to_li(inputs.sdl_type);

    // Nintendo Switch Pro / Joy-Con expose digital ZL/ZR buttons even though SDL maps them to trigger axes.
    if (meta.li_type != LI_CTYPE_NINTENDO && inputs.has_left_trigger_axis && inputs.has_right_trigger_axis) {
      meta.capabilities |= LI_CCAP_ANALOG_TRIGGERS;
    }
    if (inputs.has_rumble) {
      meta.capabilities |= LI_CCAP_RUMBLE;
    }
    if (inputs.has_trigger_rumble) {
      meta.capabilities |= LI_CCAP_TRIGGER_RUMBLE;
    }
    if (inputs.has_accel) {
      meta.has_accel = true;
      meta.capabilities |= LI_CCAP_ACCEL;
    }
    if (inputs.has_gyro) {
      meta.has_gyro = true;
      meta.capabilities |= LI_CCAP_GYRO;
    }
    // Restrict LI_CCAP_TOUCHPAD to PlayStation controllers so non-PS touchpads (e.g. Steam Deck)
    // keep local trackpad mouse behavior and do not unexpectedly force DS4 emulation on the host.
    if (inputs.num_touchpads > 0 && meta.li_type == LI_CTYPE_PS) {
      meta.has_touchpad = true;
      meta.capabilities |= LI_CCAP_TOUCHPAD;
    }
    if (inputs.has_rgb_led) {
      meta.has_rgb_led = true;
      meta.capabilities |= LI_CCAP_RGB_LED;
    }
    const LiBatteryInfo battery = sdl_power_state_to_li_battery(inputs.power_state, -1);
    if (battery.state != LI_BATTERY_STATE_UNKNOWN) {
      meta.has_battery = true;
      meta.capabilities |= LI_CCAP_BATTERY_STATE;
    }
    if (inputs.sdl_type == SDL_GAMEPAD_TYPE_PS5) {
      meta.has_adaptive_triggers = true;
    }
    return meta;
  }

  uint32_t compute_supported_button_flags(const std::function<bool(SDL_GamepadButton)> &has_button) {
    if (!has_button) {
      return 0;
    }
    uint32_t flags = 0;
    for (int b = 0; b < static_cast<int>(SDL_GAMEPAD_BUTTON_COUNT); ++b) {
      const auto btn = static_cast<SDL_GamepadButton>(b);
      const int li_flag = sdl_controller_button_to_li_flag(btn);
      if (li_flag != 0 && has_button(btn)) {
        flags |= static_cast<uint32_t>(li_flag);
      }
    }
    return flags;
  }

  bool convert_sdl_sensor_to_li_motion(
    SDL_SensorType sensor_type,
    float in_x,
    float in_y,
    float in_z,
    uint8_t &out_motion_type,
    MotionVector3 &out_vec
  ) {
    out_motion_type = 0;
    out_vec = MotionVector3 {};
    if (!std::isfinite(in_x) || !std::isfinite(in_y) || !std::isfinite(in_z)) {
      return false;
    }
    constexpr float kRadToDeg = 57.2957795130823208768f;
    switch (sensor_type) {
      case SDL_SENSOR_ACCEL:
        out_motion_type = LI_MOTION_TYPE_ACCEL;
        out_vec = {in_x, in_y, in_z};
        return true;
      case SDL_SENSOR_GYRO:
        out_motion_type = LI_MOTION_TYPE_GYRO;
        out_vec = {in_x * kRadToDeg, in_y * kRadToDeg, in_z * kRadToDeg};
        return true;
      default:
        return false;
    }
  }

  bool should_use_native_ps_touchpad(
    uint8_t li_type,
    bool has_touchpad,
    bool gamepad_mouse_enabled,
    bool overlay_open,
    bool streaming
  ) {
    return streaming && !overlay_open && !gamepad_mouse_enabled && li_type == LI_CTYPE_PS && has_touchpad;
  }

  uint32_t make_controller_touch_pointer_id(int slot, int touchpad, int finger) {
    return (static_cast<uint32_t>(slot & 0xFF) << 24) |
           (static_cast<uint32_t>(touchpad & 0xFF) << 16) |
           static_cast<uint32_t>(finger & 0xFFFF);
  }

  float clamp_touch_unit(float value) {
    if (!std::isfinite(value)) {
      return 0.0f;
    }
    return std::clamp(value, 0.0f, 1.0f);
  }

  bool build_dualsense_adaptive_trigger_effect(
    uint8_t event_flags,
    uint8_t type_left,
    uint8_t type_right,
    const uint8_t *left_params,
    const uint8_t *right_params,
    std::array<uint8_t, kDualSenseEffectsStateSize> &out_effect
  ) {
    const uint8_t masked_flags = static_cast<uint8_t>(event_flags & (kDualSenseTriggerFlagRight | kDualSenseTriggerFlagLeft));
    if (masked_flags == 0) {
      return false;
    }
    out_effect.fill(0);
    // ucEnableBits1: bit 2 = right trigger motor (0x04), bit 3 = left trigger motor (0x08).
    // Rumble (0x01/0x02) and ucEnableBits2 (LED/lightbar) remain 0 so active state is preserved.
    out_effect[0] = masked_flags;
    // DualSense DS5EffectsState_t hardware layout places right trigger (R2) at [10..20]
    // and left trigger (L2) at [21..31] (opposite of Moonlight 0x5503 wire order).
    if ((masked_flags & kDualSenseTriggerFlagRight) != 0) {
      out_effect[10] = type_right;
      if (right_params != nullptr) {
        std::copy_n(right_params, kDualSenseEffectPayloadSize, out_effect.begin() + 11);
      }
    }
    if ((masked_flags & kDualSenseTriggerFlagLeft) != 0) {
      out_effect[21] = type_left;
      if (left_params != nullptr) {
        std::copy_n(left_params, kDualSenseEffectPayloadSize, out_effect.begin() + 22);
      }
    }
    return true;
  }

  std::array<uint8_t, kDualSenseEffectsStateSize> build_dualsense_adaptive_trigger_reset_effect() {
    std::array<uint8_t, kDualSenseEffectsStateSize> effect {};
    build_dualsense_adaptive_trigger_effect(
      static_cast<uint8_t>(kDualSenseTriggerFlagRight | kDualSenseTriggerFlagLeft),
      kDualSenseTriggerModeOff,
      kDualSenseTriggerModeOff,
      nullptr,
      nullptr,
      effect
    );
    return effect;
  }

  bool GamepadFeedbackQueue::set_motion_request(std::size_t slot, uint8_t motion_type, uint16_t report_rate_hz) {
    if (slot >= kMaxSlots) {
      return false;
    }
    SlotState &s = slots_[slot];
    if (motion_type == LI_MOTION_TYPE_GYRO) {
      s.gyro_rate_hz = report_rate_hz;
      s.gyro_dirty = true;
      return true;
    }
    if (motion_type == LI_MOTION_TYPE_ACCEL) {
      s.accel_rate_hz = report_rate_hz;
      s.accel_dirty = true;
      return true;
    }
    return false;
  }

  bool GamepadFeedbackQueue::set_led_request(std::size_t slot, uint8_t r, uint8_t g, uint8_t b) {
    if (slot >= kMaxSlots) {
      return false;
    }
    SlotState &s = slots_[slot];
    s.led_r = r;
    s.led_g = g;
    s.led_b = b;
    s.led_set = true;
    s.led_dirty = true;
    return true;
  }

  bool GamepadFeedbackQueue::set_adaptive_triggers_request(
    std::size_t slot,
    uint8_t event_flags,
    uint8_t type_left,
    uint8_t type_right,
    const uint8_t *left_params,
    const uint8_t *right_params
  ) {
    if (slot >= kMaxSlots) {
      return false;
    }
    const uint8_t masked_flags = static_cast<uint8_t>(event_flags & (kDualSenseTriggerFlagRight | kDualSenseTriggerFlagLeft));
    if (masked_flags == 0) {
      return false;
    }
    SlotState &s = slots_[slot];
    if ((masked_flags & kDualSenseTriggerFlagLeft) != 0) {
      s.left_trigger_type = type_left;
      if (left_params != nullptr) {
        std::copy_n(left_params, kDualSenseEffectPayloadSize, s.left_trigger_params.begin());
      } else {
        s.left_trigger_params.fill(0);
      }
      s.left_trigger_set = true;
      s.left_trigger_dirty = true;
    }
    if ((masked_flags & kDualSenseTriggerFlagRight) != 0) {
      s.right_trigger_type = type_right;
      if (right_params != nullptr) {
        std::copy_n(right_params, kDualSenseEffectPayloadSize, s.right_trigger_params.begin());
      } else {
        s.right_trigger_params.fill(0);
      }
      s.right_trigger_set = true;
      s.right_trigger_dirty = true;
    }
    return true;
  }

  ControllerFeedbackUpdate GamepadFeedbackQueue::take_pending(std::size_t slot) {
    ControllerFeedbackUpdate out;
    if (slot >= kMaxSlots) {
      return out;
    }
    SlotState &s = slots_[slot];
    if (s.gyro_dirty) {
      out.has_gyro_update = true;
      out.gyro_rate_hz = s.gyro_rate_hz;
      s.gyro_dirty = false;
    }
    if (s.accel_dirty) {
      out.has_accel_update = true;
      out.accel_rate_hz = s.accel_rate_hz;
      s.accel_dirty = false;
    }
    if (s.led_dirty) {
      out.has_led_update = true;
      out.led_r = s.led_r;
      out.led_g = s.led_g;
      out.led_b = s.led_b;
      s.led_dirty = false;
    }
    if (s.left_trigger_dirty) {
      out.adaptive_trigger_flags |= kDualSenseTriggerFlagLeft;
      out.adaptive_trigger_left_type = s.left_trigger_type;
      out.adaptive_trigger_left_params = s.left_trigger_params;
      s.left_trigger_dirty = false;
    }
    if (s.right_trigger_dirty) {
      out.adaptive_trigger_flags |= kDualSenseTriggerFlagRight;
      out.adaptive_trigger_right_type = s.right_trigger_type;
      out.adaptive_trigger_right_params = s.right_trigger_params;
      s.right_trigger_dirty = false;
    }
    return out;
  }

  ControllerFeedbackUpdate GamepadFeedbackQueue::consume_desired_for_arrival(std::size_t slot) {
    ControllerFeedbackUpdate out;
    if (slot >= kMaxSlots) {
      return out;
    }
    SlotState &s = slots_[slot];
    if (s.gyro_rate_hz > 0) {
      out.has_gyro_update = true;
      out.gyro_rate_hz = s.gyro_rate_hz;
    }
    s.gyro_dirty = false;
    if (s.accel_rate_hz > 0) {
      out.has_accel_update = true;
      out.accel_rate_hz = s.accel_rate_hz;
    }
    s.accel_dirty = false;
    if (s.led_set) {
      out.has_led_update = true;
      out.led_r = s.led_r;
      out.led_g = s.led_g;
      out.led_b = s.led_b;
    }
    s.led_dirty = false;
    if (s.left_trigger_set) {
      out.adaptive_trigger_flags |= kDualSenseTriggerFlagLeft;
      out.adaptive_trigger_left_type = s.left_trigger_type;
      out.adaptive_trigger_left_params = s.left_trigger_params;
    }
    s.left_trigger_dirty = false;
    if (s.right_trigger_set) {
      out.adaptive_trigger_flags |= kDualSenseTriggerFlagRight;
      out.adaptive_trigger_right_type = s.right_trigger_type;
      out.adaptive_trigger_right_params = s.right_trigger_params;
    }
    s.right_trigger_dirty = false;
    return out;
  }

  bool GamepadFeedbackQueue::desired_gyro_enabled(std::size_t slot) const {
    return slot < kMaxSlots && slots_[slot].gyro_rate_hz > 0;
  }

  bool GamepadFeedbackQueue::desired_accel_enabled(std::size_t slot) const {
    return slot < kMaxSlots && slots_[slot].accel_rate_hz > 0;
  }

  void GamepadFeedbackQueue::reset_all() {
    slots_ = {};
  }

  uint32_t GamepadChordDetector::chord_bit(SDL_GamepadButton button) {
    switch (button) {
      case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        return kBitLB;
      case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
        return kBitRB;
      case SDL_GAMEPAD_BUTTON_BACK:
        return kBitBack;
      case SDL_GAMEPAD_BUTTON_START:
        return kBitStart;
      default:
        return 0;
    }
  }

  bool GamepadChordDetector::is_chord_button(SDL_GamepadButton button) {
    return chord_bit(button) != 0;
  }

  GamepadChordAction GamepadChordDetector::on_button(SDL_GamepadButton button, bool is_down) {
    const uint32_t bit = chord_bit(button);
    if (bit == 0) {
      // Never leak Guide/Share while any chord or Back+Start suppression is active.
      if (is_suppressing() && (button == SDL_GAMEPAD_BUTTON_GUIDE || button == SDL_GAMEPAD_BUTTON_MISC1)) {
        return GamepadChordAction::SwallowSuppressed;
      }
      return GamepadChordAction::Forward;
    }

    if (is_down) {
      held_mask_ |= bit;
      if (!latched_ && (held_mask_ & kChordMask) == kChordMask) {
        latched_ = true;
        suppressed_mask_ |= held_mask_;
        return GamepadChordAction::TriggeredOpenOrToggle;
      }
      // Suppress Back/Start whenever both shoulders are already held so staggered
      // LB+RB+View+Menu entry never starts Sunshine's BACK->HOME/Guide timer on the host.
      if ((bit & kMenuPairMask) != 0 && (held_mask_ & kShoulderMask) == kShoulderMask) {
        suppressed_mask_ |= bit;
        return GamepadChordAction::SwallowSuppressed;
      }
      // Suppress simultaneous Back+Start (View+Menu / Option+Start) regardless of shoulder order.
      if ((held_mask_ & kMenuPairMask) == kMenuPairMask) {
        suppressed_mask_ |= (held_mask_ & (kMenuPairMask | kShoulderMask));
        return GamepadChordAction::SwallowSuppressed;
      }
      // Suppress shoulder press when either menu button is already held alongside the other shoulder.
      if ((bit & kShoulderMask) != 0 && (held_mask_ & kShoulderMask) == kShoulderMask && (held_mask_ & kMenuPairMask) != 0) {
        suppressed_mask_ |= (held_mask_ & kMenuPairMask);
        return GamepadChordAction::SwallowSuppressed;
      }
      if ((suppressed_mask_ & bit) != 0) {
        return GamepadChordAction::SwallowSuppressed;
      }
      return GamepadChordAction::Forward;
    }

    held_mask_ &= ~bit;
    if ((held_mask_ & kChordMask) != kChordMask) {
      latched_ = false;
    }
    if ((suppressed_mask_ & bit) != 0) {
      suppressed_mask_ &= ~bit;
      return GamepadChordAction::SwallowSuppressed;
    }
    return GamepadChordAction::Forward;
  }

  void GamepadChordDetector::suppress_held_chord_buttons() {
    suppressed_mask_ |= held_mask_;
  }

  void GamepadChordDetector::reset() {
    held_mask_ = 0;
    suppressed_mask_ = 0;
    latched_ = false;
  }

  bool GamepadChordDetector::is_suppressing() const {
    return latched_ || suppressed_mask_ != 0 || (held_mask_ & kMenuPairMask) == kMenuPairMask;
  }

  int GamepadChordDetector::suppressed_li_button_mask() const {
    if (!is_suppressing()) {
      return 0;
    }
    int mask = BACK_FLAG | PLAY_FLAG | SPECIAL_FLAG | MISC_FLAG;
    if ((suppressed_mask_ & kBitLB) != 0) {
      mask |= LB_FLAG;
    }
    if ((suppressed_mask_ & kBitRB) != 0) {
      mask |= RB_FLAG;
    }
    return mask;
  }

}  // namespace sidelantern::player
