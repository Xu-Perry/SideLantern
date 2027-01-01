/**
 * @file player/src/input_map.h
 * @brief SDL3 keyboard, mouse, hotkey, and gamepad mappings for moonlight-common-c.
 */
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <Limelight.h>
#include <SDL3/SDL.h>

namespace sidelantern::player {

  /**
   * @brief Windows Virtual-Key mapping for an SDL scancode.
   */
  struct KeyMapping {
    short vk = 0;  ///< Windows Virtual-Key code (`VK_*`), or `0` if unmapped.
    bool extended = false;  ///< Whether the key requires `MODIFIER_EXTENDED` (0xE0 scancode prefix).
  };

  /**
   * @brief Local player hotkeys intercepted before forwarding to the remote host.
   */
  enum class LocalHotkey {
    None,  ///< Not a local hotkey; forward to host.
    Quit,  ///< `Ctrl+Alt+Shift+Q`: disconnect and exit cleanly.
    ToggleGrab,  ///< `Ctrl+Alt+Shift+Z`: toggle mouse/keyboard grab.
    ToggleFullscreen,  ///< `Ctrl+Alt+Shift+F`: toggle fullscreen window mode.
    ToggleStatsOverlay,  ///< `Ctrl+Alt+Shift+S`: toggle on-screen performance overlay HUD.
    ToggleMic,  ///< `Ctrl+Alt+Shift+M`: toggle microphone mute or manual capture.
  };

  /**
   * @brief Map a physical `SDL_Scancode` to its Windows Virtual-Key (`VK_*`) equivalent.
   *
   * @param scancode SDL physical key scancode.
   * @return Populated `KeyMapping` with `vk == 0` when unmapped.
   */
  KeyMapping sdl_scancode_to_vk(SDL_Scancode scancode);

  /**
   * @brief Convert SDL modifier bitmask and extended flag to `moonlight-common-c` modifier flags.
   *
   * @param sdl_mod SDL `SDL_KMOD_*` bitmask.
   * @param extended `true` if the target key is an extended key (`MODIFIER_EXTENDED`).
   * @return Bitmask of `MODIFIER_*` flags.
   */
  char sdl_keymod_to_li_modifiers(uint16_t sdl_mod, bool extended);

  /**
   * @brief Combine SDL event modifiers, live modifier state, and physical Ctrl/Alt/Shift key states.
   *
   * On Windows with IME or Alt-key interception, `ev.key.mod` can miss modifier bits even
   * while the physical Ctrl/Alt/Shift keys are held. Merging physical key state ensures local
   * escape hotkeys (`Ctrl+Alt+Shift+Q/Z/F/S`) always trigger reliably.
   *
   * @param event_mod Modifier bitmask from `SDL_KeyboardEvent::mod`.
   * @param live_mod Modifier bitmask from `SDL_GetModState()`.
   * @param ctrl_down Whether left or right Ctrl physical scancode is currently pressed.
   * @param alt_down Whether left or right Alt physical scancode is currently pressed.
   * @param shift_down Whether left or right Shift physical scancode is currently pressed.
   * @return Combined `SDL_KMOD_*` bitmask suitable for `detect_local_hotkey()`.
   */
  uint16_t combine_physical_modifier_mask(
    uint16_t event_mod,
    uint16_t live_mod,
    bool ctrl_down,
    bool alt_down,
    bool shift_down
  );

  /**
   * @brief Detect built-in `Ctrl+Alt+Shift+<key>` local player hotkeys.
   *
   * @param scancode Pressed key scancode.
   * @param sdl_mod Active SDL `SDL_KMOD_*` modifier bitmask.
   * @return Detected `LocalHotkey`, or `LocalHotkey::None`.
   */
  LocalHotkey detect_local_hotkey(SDL_Scancode scancode, uint16_t sdl_mod);

  /**
   * @brief Map an SDL mouse button constant (`SDL_BUTTON_*`) to a Moonlight `BUTTON_*` constant.
   *
   * @param sdl_button SDL button index.
   * @return Moonlight `BUTTON_*` code, or `0` if unsupported.
   */
  int sdl_mouse_button_to_li(uint8_t sdl_button);

  /**
   * @brief Map an `SDL_GamepadButton` to its Moonlight controller button bitflag.
   *
   * @param button SDL gamepad button enum.
   * @return Moonlight `*_FLAG` bitmask, or `0` if unmapped.
   */
  int sdl_controller_button_to_li_flag(SDL_GamepadButton button);

  /**
   * @brief Map an `SDL_GamepadType` to a Moonlight `LI_CTYPE_*` controller type.
   *
   * @param type SDL3 gamepad type reported by `SDL_GetGamepadType()`.
   * @return `LI_CTYPE_PS`, `LI_CTYPE_NINTENDO`, or `LI_CTYPE_XBOX`.
   */
  uint8_t sdl_gamepad_type_to_li(SDL_GamepadType type);

  /**
   * @brief Return a concise human-readable label for a `LI_CTYPE_*` constant.
   *
   * @param li_type Moonlight controller type constant.
   * @return Static label string (e.g. `"ps"`, `"nintendo"`, `"xbox"`).
   */
  const char *li_gamepad_type_label(uint8_t li_type);

  /**
   * @brief Raw SDL3 capability probes used to compute Moonlight arrival metadata.
   */
  struct GamepadCapabilityInputs {
    SDL_GamepadType sdl_type = SDL_GAMEPAD_TYPE_UNKNOWN;  ///< Reported SDL3 gamepad type.
    bool has_left_trigger_axis = false;  ///< `SDL_GamepadHasAxis(ctrl, SDL_GAMEPAD_AXIS_LEFT_TRIGGER)`.
    bool has_right_trigger_axis = false;  ///< `SDL_GamepadHasAxis(ctrl, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)`.
    bool has_rumble = false;  ///< `SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN`.
    bool has_trigger_rumble = false;  ///< `SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN`.
    bool has_accel = false;  ///< `SDL_GamepadHasSensor(ctrl, SDL_SENSOR_ACCEL)`.
    bool has_gyro = false;  ///< `SDL_GamepadHasSensor(ctrl, SDL_SENSOR_GYRO)`.
    int num_touchpads = 0;  ///< `SDL_GetNumGamepadTouchpads(ctrl)`.
    bool has_rgb_led = false;  ///< `SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN`.
    SDL_PowerState power_state = SDL_POWERSTATE_UNKNOWN;  ///< `SDL_GetGamepadPowerInfo(ctrl, &pct)`.
  };

  /**
   * @brief Computed Moonlight controller type, capability bitmask, and per-feature flags.
   */
  struct GamepadMetadata {
    uint8_t li_type = LI_CTYPE_XBOX;  ///< Moonlight `LI_CTYPE_*` controller type.
    uint16_t capabilities = 0;  ///< Bitmask of `LI_CCAP_*` flags for `LiSendControllerArrivalEvent()`.
    bool has_accel = false;  ///< `true` if accelerometer sensor is present.
    bool has_gyro = false;  ///< `true` if gyroscope sensor is present.
    bool has_touchpad = false;  ///< `true` if native PS touchpad forwarding should be advertised/used.
    bool has_rgb_led = false;  ///< `true` if RGB LED control is supported.
    bool has_battery = false;  ///< `true` if a valid power state was reported by SDL3.
    bool has_adaptive_triggers = false;  ///< `true` for DualSense (`SDL_GAMEPAD_TYPE_PS5`) adaptive triggers.
  };

  /**
   * @brief Compute Moonlight controller type and `LI_CCAP_*` flags from SDL3 capability probes.
   *
   * Nintendo Switch controllers omit `LI_CCAP_ANALOG_TRIGGERS` because their triggers are digital.
   * `LI_CCAP_TOUCHPAD` is advertised only for PlayStation (`LI_CTYPE_PS`) controllers so non-PS
   * devices (such as Steam Deck pads) do not unexpectedly trigger DS4 emulation on the host.
   *
   * @param inputs Populated SDL3 capability probe values.
   * @return Derived `GamepadMetadata`.
   */
  GamepadMetadata compute_gamepad_metadata(const GamepadCapabilityInputs &inputs);

  /**
   * @brief Compute Moonlight `supportedButtonFlags` from a button-presence predicate.
   *
   * @param has_button Predicate returning `true` when the gamepad exposes the given button.
   * @return Bitmask of supported Moonlight button `*_FLAG` bits.
   */
  uint32_t compute_supported_button_flags(const std::function<bool(SDL_GamepadButton)> &has_button);

  /**
   * @brief Converted Moonlight controller battery state and percentage.
   */
  struct LiBatteryInfo {
    uint8_t state = LI_BATTERY_STATE_UNKNOWN;  ///< Moonlight `LI_BATTERY_STATE_*` constant.
    uint8_t percentage = LI_BATTERY_PERCENTAGE_UNKNOWN;  ///< Battery percentage `[0, 100]` or `LI_BATTERY_PERCENTAGE_UNKNOWN`.
  };

  /**
   * @brief Map SDL3 `SDL_PowerState` and percent reading to Moonlight battery constants.
   *
   * @param state SDL power state from `SDL_GetGamepadPowerInfo()` or `SDL_JoyBatteryEvent`.
   * @param percent Battery percentage reported by SDL3 (negative or >100 treated as unknown).
   * @return Translated `LiBatteryInfo`.
   */
  LiBatteryInfo sdl_power_state_to_li_battery(SDL_PowerState state, int percent);

  /**
   * @brief 3-axis motion vector formatted for `LiSendControllerMotionEvent()`.
   */
  struct MotionVector3 {
    float x = 0.0f;  ///< X axis component.
    float y = 0.0f;  ///< Y axis component.
    float z = 0.0f;  ///< Z axis component.
  };

  /**
   * @brief Convert SDL3 sensor values into Moonlight motion type and units.
   *
   * `SDL_SENSOR_GYRO` (rad/s) is converted to `LI_MOTION_TYPE_GYRO` (deg/s).
   * `SDL_SENSOR_ACCEL` (m/s^2) is forwarded 1:1 as `LI_MOTION_TYPE_ACCEL` (m/s^2).
   * Axis conventions match SDL3 directly per `Limelight.h`.
   *
   * @param sensor_type SDL3 sensor type from `SDL_GamepadSensorEvent::sensor`.
   * @param in_x Raw X component.
   * @param in_y Raw Y component.
   * @param in_z Raw Z component.
   * @param out_motion_type Receives `LI_MOTION_TYPE_ACCEL` or `LI_MOTION_TYPE_GYRO` on success.
   * @param out_vec Receives converted 3-axis values on success.
   * @return `true` when valid and finite; `false` for unsupported sensors or NaN/Inf inputs.
   */
  bool convert_sdl_sensor_to_li_motion(
    SDL_SensorType sensor_type,
    float in_x,
    float in_y,
    float in_z,
    uint8_t &out_motion_type,
    MotionVector3 &out_vec
  );

  /**
   * @brief Decide whether touchpad events for a controller should be forwarded natively to the host.
   *
   * Native forwarding is enabled strictly for PlayStation controllers (`LI_CTYPE_PS`) with a
   * touchpad while streaming, with both the overlay sidebar and gamepad-mouse mode closed.
   *
   * @param li_type Controller `LI_CTYPE_*` type.
   * @param has_touchpad Whether the controller advertises a native PS touchpad.
   * @param gamepad_mouse_enabled Whether local gamepad-as-mouse emulation is enabled.
   * @param overlay_open Whether the in-stream settings sidebar is open.
   * @param streaming Whether the Moonlight session is actively streaming.
   * @return `true` to call `LiSendControllerTouchEvent()`; `false` to keep local `touchpad_mouse_` routing.
   */
  bool should_use_native_ps_touchpad(
    uint8_t li_type,
    bool has_touchpad,
    bool gamepad_mouse_enabled,
    bool overlay_open,
    bool streaming
  );

  /**
   * @brief Build a stable unique `pointerId` for `LiSendControllerTouchEvent()`.
   *
   * @param slot Controller slot index `[0, 15]`.
   * @param touchpad Touchpad index on the controller.
   * @param finger Finger index reported by SDL3.
   * @return Unique 32-bit pointer ID.
   */
  uint32_t make_controller_touch_pointer_id(int slot, int touchpad, int finger);

  /**
   * @brief Clamp a normalized touchpad coordinate or pressure value to `[0.0f, 1.0f]`.
   *
   * Non-finite (NaN/Inf) inputs return `0.0f`.
   *
   * @param value Raw float from `SDL_GamepadTouchpadEvent`.
   * @return Clamped float in `[0.0f, 1.0f]`.
   */
  float clamp_touch_unit(float value);

  /**
   * @brief DualSense adaptive trigger payload and SDL3 `DS5EffectsState_t` constants.
   */
  constexpr std::size_t kDualSenseEffectPayloadSize = DS_EFFECT_PAYLOAD_SIZE;  ///< Per-trigger parameter payload length (10 bytes).
  constexpr std::size_t kDualSenseEffectsStateSize = 47;  ///< SDL3 `DS5EffectsState_t` size for `SDL_SendGamepadEffect()`.
  constexpr uint8_t kDualSenseTriggerFlagRight = DS_EFFECT_RIGHT_TRIGGER;  ///< Right trigger (`R2`) update flag (`0x04`).
  constexpr uint8_t kDualSenseTriggerFlagLeft = DS_EFFECT_LEFT_TRIGGER;  ///< Left trigger (`L2`) update flag (`0x08`).
  constexpr uint8_t kDualSenseTriggerModeOff = 0x05;  ///< DualSense active trigger release/off mode (`0x05`).

  /**
   * @brief Build a 47-byte SDL3 `DS5EffectsState_t` buffer for DualSense adaptive triggers.
   *
   * Sets only the masked trigger enable bits (`0x04` right / `0x08` left) in `ucEnableBits1`
   * (`out_effect[0]`) and leaves rumble/lightbar enable flags zeroed so active rumble and RGB LED
   * state are preserved by the DualSense firmware. Maps wire-order left/right arguments into the
   * hardware DualSense order (right trigger at bytes `10..20`, left trigger at bytes `21..31`).
   *
   * @param event_flags Bitmask of triggers to update (`0x04` right, `0x08` left).
   * @param type_left Left trigger (`L2`) DualSense effect mode byte.
   * @param type_right Right trigger (`R2`) DualSense effect mode byte.
   * @param left_params Optional 10-byte left trigger parameters (`nullptr` zero-fills).
   * @param right_params Optional 10-byte right trigger parameters (`nullptr` zero-fills).
   * @param out_effect Output 47-byte `DS5EffectsState_t` payload.
   * @return `true` if at least one valid trigger flag bit was set; `false` otherwise.
   */
  bool build_dualsense_adaptive_trigger_effect(
    uint8_t event_flags,
    uint8_t type_left,
    uint8_t type_right,
    const uint8_t *left_params,
    const uint8_t *right_params,
    std::array<uint8_t, kDualSenseEffectsStateSize> &out_effect
  );

  /**
   * @brief Build a 47-byte SDL3 `DS5EffectsState_t` payload that resets both triggers to mode `0x05` (Off).
   *
   * @return 47-byte DualSense reset effect payload.
   */
  std::array<uint8_t, kDualSenseEffectsStateSize> build_dualsense_adaptive_trigger_reset_effect();

  /**
   * @brief Queued motion-sensor, RGB LED, and adaptive-trigger state for one controller slot.
   */
  struct ControllerFeedbackUpdate {
    bool has_gyro_update = false;  ///< `true` if `gyro_rate_hz` should be applied.
    uint16_t gyro_rate_hz = 0;  ///< Requested gyro rate (0 disables).
    bool has_accel_update = false;  ///< `true` if `accel_rate_hz` should be applied.
    uint16_t accel_rate_hz = 0;  ///< Requested accel rate (0 disables).
    bool has_led_update = false;  ///< `true` if `(led_r, led_g, led_b)` should be applied.
    uint8_t led_r = 0;  ///< LED red channel `[0, 255]`.
    uint8_t led_g = 0;  ///< LED green channel `[0, 255]`.
    uint8_t led_b = 0;  ///< LED blue channel `[0, 255]`.
    uint8_t adaptive_trigger_flags = 0;  ///< Bitmask (`0x04` right, `0x08` left) of pending adaptive trigger updates.
    uint8_t adaptive_trigger_left_type = 0;  ///< Left trigger (`L2`) DualSense effect mode byte.
    uint8_t adaptive_trigger_right_type = 0;  ///< Right trigger (`R2`) DualSense effect mode byte.
    std::array<uint8_t, kDualSenseEffectPayloadSize> adaptive_trigger_left_params {};  ///< Left trigger (`L2`) parameters.
    std::array<uint8_t, kDualSenseEffectPayloadSize> adaptive_trigger_right_params {};  ///< Right trigger (`R2`) parameters.
  };

  /**
   * @brief Pure per-slot tracker bridging moonlight-common-c feedback callbacks to the SDL main thread.
   *
   * Retains the desired gyro/accel report rate, RGB LED color, and DualSense adaptive triggers per slot
   * so requests arriving before `add_gamepad()` (or right around stream start/reconnect) are applied
   * once the controller opens on the main thread. External locking is required when shared across threads.
   */
  class GamepadFeedbackQueue {
  public:
    static constexpr std::size_t kMaxSlots = 16;  ///< Maximum Moonlight controller slots.

    /**
     * @brief Record a host `setMotionEventState` request for `slot`.
     *
     * @param slot Controller slot index `[0, 15]`.
     * @param motion_type `LI_MOTION_TYPE_GYRO` or `LI_MOTION_TYPE_ACCEL`.
     * @param report_rate_hz Requested rate in Hz (`0` disables reporting).
     * @return `true` if accepted; `false` for invalid slot or unknown motion type.
     */
    bool set_motion_request(std::size_t slot, uint8_t motion_type, uint16_t report_rate_hz);

    /**
     * @brief Record a host `setControllerLED` request for `slot`.
     *
     * @param slot Controller slot index `[0, 15]`.
     * @param r Red channel `[0, 255]`.
     * @param g Green channel `[0, 255]`.
     * @param b Blue channel `[0, 255]`.
     * @return `true` if accepted; `false` for invalid slot.
     */
    bool set_led_request(std::size_t slot, uint8_t r, uint8_t g, uint8_t b);

    /**
     * @brief Record a host `setAdaptiveTriggers` request for `slot`.
     *
     * Left and right trigger state are tracked independently so back-to-back single-side updates
     * coalesce cleanly without dropping the opposite side.
     *
     * @param slot Controller slot index `[0, 15]`.
     * @param event_flags Trigger update mask (`0x04` right, `0x08` left).
     * @param type_left Left trigger (`L2`) DualSense effect mode byte.
     * @param type_right Right trigger (`R2`) DualSense effect mode byte.
     * @param left_params Optional 10-byte left trigger parameters (`nullptr` zero-fills).
     * @param right_params Optional 10-byte right trigger parameters (`nullptr` zero-fills).
     * @return `true` if accepted; `false` for invalid slot or empty masked `event_flags`.
     */
    bool set_adaptive_triggers_request(
      std::size_t slot,
      uint8_t event_flags,
      uint8_t type_left,
      uint8_t type_right,
      const uint8_t *left_params,
      const uint8_t *right_params
    );

    /**
     * @brief Pop pending dirty motion/LED/adaptive-trigger updates for `slot` without clearing desired state.
     *
     * @param slot Controller slot index `[0, 15]`.
     * @return Pending updates to apply on the SDL main thread.
     */
    ControllerFeedbackUpdate take_pending(std::size_t slot);

    /**
     * @brief Return the full desired motion/LED/adaptive-trigger snapshot for `slot` (e.g. on controller arrival).
     *
     * Also clears any pending dirty flags for `slot` because the caller is applying the full state.
     *
     * @param slot Controller slot index `[0, 15]`.
     * @return Desired state update reflecting any prior host requests.
     */
    ControllerFeedbackUpdate consume_desired_for_arrival(std::size_t slot);

    /**
     * @brief Return whether gyro reporting is currently requested for `slot`.
     *
     * @param slot Controller slot index `[0, 15]`.
     * @return `true` if `gyro_rate_hz > 0`.
     */
    bool desired_gyro_enabled(std::size_t slot) const;

    /**
     * @brief Return whether accelerometer reporting is currently requested for `slot`.
     *
     * @param slot Controller slot index `[0, 15]`.
     * @return `true` if `accel_rate_hz > 0`.
     */
    bool desired_accel_enabled(std::size_t slot) const;

    /**
     * @brief Clear all desired and pending state across every slot (on session start/stop).
     */
    void reset_all();

  private:
    struct SlotState {
      uint16_t gyro_rate_hz = 0;
      bool gyro_dirty = false;
      uint16_t accel_rate_hz = 0;
      bool accel_dirty = false;
      bool led_set = false;
      bool led_dirty = false;
      uint8_t led_r = 0;
      uint8_t led_g = 0;
      uint8_t led_b = 0;
      bool left_trigger_set = false;
      bool left_trigger_dirty = false;
      uint8_t left_trigger_type = 0;
      std::array<uint8_t, kDualSenseEffectPayloadSize> left_trigger_params {};
      bool right_trigger_set = false;
      bool right_trigger_dirty = false;
      uint8_t right_trigger_type = 0;
      std::array<uint8_t, kDualSenseEffectPayloadSize> right_trigger_params {};
    };

    std::array<SlotState, kMaxSlots> slots_ {};  ///< Per-slot feedback state.
  };

  /**
   * @brief Event returned by `GamepadChordDetector` when handling a gamepad button transition.
   */
  enum class GamepadChordAction {
    Forward,  ///< Forward button transition normally to the remote host.
    TriggeredOpenOrToggle,  ///< `LB + RB + Back + Start` chord just fired on a rising edge.
    SwallowSuppressed,  ///< Button is suppressed after chord trigger until physically released.
  };

  /**
   * @brief Pure testable detector for the `LB + RB + Back(View) + Start(Menu)` overlay chord.
   *
   * Never binds `SDL_GAMEPAD_BUTTON_GUIDE` (reserved by SteamOS / Xbox Game Bar). Latches once
   * all four chord buttons are simultaneously held and suppresses releases of chord buttons
   * until released so no stale inputs stick on the remote host.
   *
   * Also suppresses `Back + Start` (`View + Menu` / `Option + Start`) combinations and
   * `Back`/`Start` presses while both shoulders (`LB + RB`) are held so staggered chord entry
   * never forwards `BACK_FLAG | PLAY_FLAG` or triggers Sunshine's long-press `BACK -> HOME/Guide`
   * emulation (`XUSB_GAMEPAD_GUIDE` / Xbox Game Bar) on the Windows host.
   */
  class GamepadChordDetector {
  public:
    static constexpr uint32_t kBitLB = (1U << 0);  ///< Bit for Left Shoulder (`LB`).
    static constexpr uint32_t kBitRB = (1U << 1);  ///< Bit for Right Shoulder (`RB`).
    static constexpr uint32_t kBitBack = (1U << 2);  ///< Bit for Back / View / Option.
    static constexpr uint32_t kBitStart = (1U << 3);  ///< Bit for Start / Menu.
    static constexpr uint32_t kShoulderMask = kBitLB | kBitRB;  ///< Both shoulder buttons held.
    static constexpr uint32_t kMenuPairMask = kBitBack | kBitStart;  ///< `Back + Start` (`View + Menu`) pair.
    static constexpr uint32_t kChordMask = kShoulderMask | kMenuPairMask;  ///< Full 4-button overlay chord.

    /**
     * @brief Process a gamepad button press or release.
     *
     * @param button SDL gamepad button identifier.
     * @param is_down `true` on button down, `false` on button up.
     * @return Action indicating whether to forward, swallow, or open/toggle the overlay.
     */
    GamepadChordAction on_button(SDL_GamepadButton button, bool is_down);

    /**
     * @brief Mark all currently held chord buttons as suppressed (e.g. when closing overlay via chord).
     */
    void suppress_held_chord_buttons();

    /**
     * @brief Clear all held, latched, and suppressed chord tracking state.
     */
    void reset();

    /**
     * @brief Report whether chord or `Back + Start` suppression is currently active.
     */
    bool is_suppressing() const;

    /**
     * @brief Return Moonlight button bitflags that must be cleared on the host while suppressed.
     */
    int suppressed_li_button_mask() const;

    /**
     * @brief Report whether the given button is part of the 4-button overlay chord.
     */
    static bool is_chord_button(SDL_GamepadButton button);

    /**
     * @brief Return the bit inside `kChordMask` for `button`, or `0` if not a chord button.
     */
    static uint32_t chord_bit(SDL_GamepadButton button);

  private:
    uint32_t held_mask_ = 0;  ///< Bitmask of currently held chord buttons.
    uint32_t suppressed_mask_ = 0;  ///< Bitmask of chord buttons suppressed until next release.
    bool latched_ = false;  ///< `true` once chord fired until at least one chord button is released.
  };

}  // namespace sidelantern::player
