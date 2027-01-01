/**
 * @file src/platform/windows/sidelantern_hid_reports.h
 * @brief Clean-room cross-platform HID report codecs, profile selection, and driver policy helpers for SideLanternHID.
 *
 * This header deliberately avoids `<Windows.h>` and WDK headers so all report
 * encoding, decoding, Phase 2 adaptive-trigger hooks, protocol negotiation, and
 * fallback policies can be unit-tested on every platform.
 */
#pragma once

// standard includes
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string_view>
#include <vector>

// local includes
#include "src/platform/common.h"

namespace platf::windows::slhid {

  inline constexpr std::size_t MAX_REPORT_BYTES = 128;  ///< Maximum raw HID input/output report length in bytes.
  inline constexpr std::size_t MAX_FEATURE_BYTES = 128;  ///< Maximum raw HID feature report length in bytes.
  inline constexpr std::size_t MAC_BYTES = 6;  ///< Byte count of a Bluetooth/controller MAC address.
  inline constexpr std::size_t TRIGGER_EFFECT_BYTES = 11;  ///< Byte count of a DualSense adaptive trigger block.
  static_assert(
    TRIGGER_EFFECT_BYTES == DS_EFFECT_PAYLOAD_SIZE + 1,
    "DualSense trigger effect block must be 1 mode byte plus DS_EFFECT_PAYLOAD_SIZE parameter bytes"
  );
  inline constexpr float EARTH_G = 9.80665f;  ///< Meters per second squared per standard gravity unit.

  /** @brief Virtual gamepad profiles implemented by SideLanternHID Phase 1. */
  enum class profile_e : std::uint32_t {
    unknown = 0,  ///< Invalid or uninitialized profile.
    xbox_one = 1,  ///< Xbox Series BT HID (`045E:0B13`, inbox `xinputhid.sys`).
    ds4 = 2,  ///< Sony DualShock 4 USB HID (`054C:09CC`).
    dualsense = 3,  ///< Sony DualSense USB HID (`054C:0CE6`).
    switch_pro = 4,  ///< Nintendo Switch Pro HID (`057E:2009`).
  };

  /** @brief Cross-platform mirror of `SLHID::SLHID_PROTOCOL_VERSION`. */
  struct protocol_version_t {
    std::uint8_t major {0};  ///< Breaking protocol revision; must match exactly.
    std::uint8_t minor {0};  ///< Additive backward-compatible revision; client must be <= driver.
    std::uint8_t patch {0};  ///< Patch revision without ABI changes.
    std::uint8_t reserved {0};  ///< Reserved alignment byte.
  };

  inline constexpr protocol_version_t CURRENT_PROTOCOL_VERSION {1, 0, 0, 0};  ///< Protocol version expected by this host client.

  /** @brief Static capability and identifier metadata for one virtual gamepad profile. */
  struct profile_metadata_t {
    profile_e profile {profile_e::unknown};  ///< Profile discriminator.
    std::uint16_t vendor_id {0};  ///< Default USB/BT Vendor ID.
    std::uint16_t product_id {0};  ///< Default USB/BT Product ID.
    std::uint16_t version_number {0};  ///< Default BCD version number.
    std::size_t input_report_bytes {0};  ///< Input report length in bytes including Report ID.
    std::size_t output_report_bytes {0};  ///< Output report length in bytes including Report ID.
    bool supports_motion {false};  ///< True if gyro/accel are encoded in input reports.
    bool supports_touchpad {false};  ///< True if 2-finger capacitive touchpad is supported.
    bool supports_rgb_led {false};  ///< True if RGB lightbar output reports are parsed.
    bool supports_player_led {false};  ///< True if player indicator LEDs are supported.
    bool supports_battery {false};  ///< True if battery state/level is encoded.
    bool supports_adaptive_triggers {false};  ///< True if Phase 2 adaptive trigger bytes are present.
  };

  /** @brief Raw cached HID Feature Report payload sent via `SLHID_IOCTL_SET_FEATURE_REPORT`. */
  struct feature_report_t {
    std::uint8_t report_id {0};  ///< HID Feature Report ID.
    std::vector<std::uint8_t> data;  ///< Raw feature report bytes starting with `report_id`.
  };

  /** @brief Two-finger capacitive touchpad contact slot state. */
  struct touch_contact_t {
    bool active {false};  ///< True while a finger is down on the touchpad.
    std::uint8_t tracking_id {0};  ///< Incrementing 7-bit tracking identifier.
    std::uint16_t x {0};  ///< Scaled horizontal coordinate.
    std::uint16_t y {0};  ///< Scaled vertical coordinate.
  };

  /** @brief Reusable 2-finger pointer allocator for DS4 (1920x943) and DualSense (1920x1080). */
  class touch_tracker_t {
  public:
    /**
     * @brief Apply one Moonlight touchpad contact event.
     *
     * @param touch Incoming client touch event.
     * @param max_x Touchpad horizontal resolution (1920).
     * @param max_y Touchpad vertical resolution (943 for DS4, 1080 for DualSense).
     * @return True when contact state changed and an updated report should be submitted.
     */
    bool apply(const gamepad_touch_t &touch, std::uint16_t max_x, std::uint16_t max_y);

    /** @brief Return contact state for slot 0 or 1. */
    [[nodiscard]] const touch_contact_t &contact(std::size_t index) const noexcept {
      return m_contacts[index < 2 ? index : 0];
    }

    /** @brief Return the rolling touchpad packet counter. */
    [[nodiscard]] std::uint8_t packet_counter() const noexcept {
      return m_packet_counter;
    }

    /** @brief Clear all active touch contacts and reset free slot masks. */
    void reset() noexcept;

  private:
    std::array<touch_contact_t, 2> m_contacts {};  ///< Hardware finger slots 0 and 1.
    std::map<std::uint32_t, std::uint8_t> m_pointer_map;  ///< Maps client pointerId -> slot (0 or 1).
    std::uint8_t m_free_mask {0x03};  ///< Bitmask of free finger slots.
    std::uint8_t m_packet_counter {0};  ///< Incrementing touch report sequence byte.
  };

  /** @brief Mutable per-slot gamepad state serialized into HID input reports. */
  struct report_state_t {
    gamepad_state_t buttons {};  ///< Latest button/stick/trigger state.
    bool ds4_back_as_touchpad_click {false};  ///< Optional PlayStation BACK -> touchpad click mapping.
    std::uint16_t ds4_timestamp {0};  ///< DS4 5.333us rolling timestamp counter.
    std::uint8_t sequence {0};  ///< DualSense / Switch Pro rolling report counter.
    std::int16_t gyro_x {0};  ///< Raw profile-scaled gyroscope X sample.
    std::int16_t gyro_y {0};  ///< Raw profile-scaled gyroscope Y sample.
    std::int16_t gyro_z {0};  ///< Raw profile-scaled gyroscope Z sample.
    std::int16_t accel_x {0};  ///< Raw profile-scaled accelerometer X sample.
    std::int16_t accel_y {0};  ///< Raw profile-scaled accelerometer Y sample.
    std::int16_t accel_z {0};  ///< Raw profile-scaled accelerometer Z sample.
    std::uint32_t sensor_timestamp {0};  ///< DualSense monotonic sensor timestamp (0.33us units).
    std::uint8_t battery_state {0};  ///< Moonlight `LI_BATTERY_STATE_*` value.
    std::uint8_t battery_percentage {0xFF};  ///< Moonlight battery percentage (0..100 or `0xFF` unknown).
    std::uint8_t switch_player_leds {0};  ///< Cached Switch Pro player LED bitmask.
    bool switch_imu_enabled {false};  ///< Whether Switch Pro host enabled 6-axis IMU reports.
    bool switch_rumble_enabled {false};  ///< Whether Switch Pro host enabled vibration reports.
    bool switch_full_mode {false};  ///< True after host requests full `0x30` reports; false emits simple HID `0x3F`.
    bool switch_usb_force_hid {false};  ///< True after host sends USB command `0x80 0x04` (disable timeout).
    std::uint8_t switch_input_mode {0x3F};  ///< Current Switch Pro input report mode (`0x3F` or `0x30`).
    touch_tracker_t touch;  ///< Two-finger touchpad contact tracker (DS4 / DualSense).
    std::array<std::uint8_t, MAC_BYTES> mac {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};  ///< Deterministic or randomized private MAC.
  };

  /** @brief Decoded feedback event produced from a raw HID Output Report. */
  struct feedback_event_t {
    bool has_rumble {false};  ///< True when rumble motor speeds were present.
    std::uint16_t low_freq_rumble {0};  ///< Heavy/left motor strength (`0..65535`).
    std::uint16_t high_freq_rumble {0};  ///< Light/right motor strength (`0..65535`).

    bool has_rgb_led {false};  ///< True when an RGB lightbar update was present.
    std::uint8_t led_r {0};  ///< Red channel (`0..255`).
    std::uint8_t led_g {0};  ///< Green channel (`0..255`).
    std::uint8_t led_b {0};  ///< Blue channel (`0..255`).

    bool has_player_led {false};  ///< True when a player LED mask update was present.
    std::uint8_t player_led {0};  ///< Controller player LED bitmask.

    bool has_right_trigger_effect {false};  ///< Phase 2 hook: DualSense right adaptive trigger block valid.
    std::array<std::uint8_t, TRIGGER_EFFECT_BYTES> right_trigger_effect {};  ///< DualSense Report `0x02` bytes `11..21`.
    bool has_left_trigger_effect {false};  ///< Phase 2 hook: DualSense left adaptive trigger block valid.
    std::array<std::uint8_t, TRIGGER_EFFECT_BYTES> left_trigger_effect {};  ///< DualSense Report `0x02` bytes `22..32`.

    bool has_switch_reply {false};  ///< True when Switch Pro command requires an `0x21` or `0x81` input report reply.
    std::vector<std::uint8_t> switch_reply;  ///< Encoded Switch Pro `0x21` or `0x81` reply report.
  };

  /**
   * @brief Phase 2 extension callback receiving unmodified raw HID Output Reports.
   *
   * Invoked on DualSense adaptive-trigger updates (or any output report) without
   * requiring driver binary or IOCTL ABI changes.
   */
  using raw_output_hook_t = std::function<void(profile_e profile, std::uint8_t report_id, std::span<const std::uint8_t> raw_data)>;

  /** @brief Moonlight `0x5503` DualSense adaptive-trigger payload ready for forwarding. */
  struct adaptive_trigger_update_t {
    std::uint8_t event_flags {0};  ///< Bitmask of `DS_EFFECT_RIGHT_TRIGGER` (`0x04`) and `DS_EFFECT_LEFT_TRIGGER` (`0x08`).
    std::uint8_t type_left {0};  ///< Left trigger (`L2`) DualSense effect mode byte.
    std::uint8_t type_right {0};  ///< Right trigger (`R2`) DualSense effect mode byte.
    std::array<std::uint8_t, DS_EFFECT_PAYLOAD_SIZE> left {};  ///< Left trigger (`L2`) 10-byte effect parameters.
    std::array<std::uint8_t, DS_EFFECT_PAYLOAD_SIZE> right {};  ///< Right trigger (`R2`) 10-byte effect parameters.

    /** @brief Return true when neither left nor right trigger update is flagged. */
    [[nodiscard]] bool empty() const noexcept {
      return event_flags == 0;
    }
  };

  /**
   * @brief Build a Moonlight `set_adaptive_triggers` feedback message from a filtered update.
   *
   * @param client_idx Client-relative controller index (`0..15`).
   * @param update Non-empty adaptive-trigger update produced by `filter_adaptive_triggers()`.
   * @return Constructed `gamepad_feedback_msg_t` ready for `feedback_queue->raise()`.
   */
  [[nodiscard]] gamepad_feedback_msg_t make_adaptive_triggers_feedback(
    std::uint16_t client_idx,
    const adaptive_trigger_update_t &update
  ) noexcept;

  /** @brief Deduplicates consecutive identical rumble, RGB LED, and adaptive trigger feedback messages. */
  class rumble_led_dedup_t {
  public:
    /** @brief Return true when the rumble tuple differs from the last forwarded state. */
    bool should_send_rumble(std::uint16_t low_freq, std::uint16_t high_freq) noexcept;
    /** @brief Return true when the RGB color differs from the last forwarded state. */
    bool should_send_rgb_led(std::uint8_t r, std::uint8_t g, std::uint8_t b) noexcept;
    /**
     * @brief Filter decoded DualSense adaptive trigger blocks per side against cached state.
     *
     * Only trigger sides whose 11-byte block differs from the last forwarded state
     * are flagged in the returned `adaptive_trigger_update_t`.
     *
     * @param evt Decoded output report containing optional left/right trigger blocks.
     * @return Update containing only changed side(s), or empty when nothing changed.
     */
    [[nodiscard]] adaptive_trigger_update_t filter_adaptive_triggers(const feedback_event_t &evt) noexcept;
    /**
     * @brief Snapshot the last forwarded adaptive trigger state for replay after client rebind.
     *
     * @return Cached adaptive trigger state, or empty if no trigger effect was previously sent.
     */
    [[nodiscard]] adaptive_trigger_update_t snapshot_adaptive_triggers() const noexcept;
    /**
     * @brief Seed cached adaptive trigger state (used after `reset()` when replaying on rebind).
     *
     * @param update Previously snapshotted adaptive trigger state.
     */
    void restore_adaptive_triggers(const adaptive_trigger_update_t &update) noexcept;
    /** @brief Reset cached states (used on slot allocation and client rebind). */
    void reset() noexcept;

  private:
    bool m_has_rumble {false};  ///< True after first rumble message.
    std::uint16_t m_last_low {0};  ///< Last forwarded low-frequency motor speed.
    std::uint16_t m_last_high {0};  ///< Last forwarded high-frequency motor speed.
    bool m_has_rgb {false};  ///< True after first RGB LED message.
    std::uint8_t m_last_r {0};  ///< Last forwarded red channel.
    std::uint8_t m_last_g {0};  ///< Last forwarded green channel.
    std::uint8_t m_last_b {0};  ///< Last forwarded blue channel.
    bool m_has_left_trigger {false};  ///< True after first left adaptive trigger update.
    std::array<std::uint8_t, TRIGGER_EFFECT_BYTES> m_last_left_trigger {};  ///< Last forwarded left trigger block.
    bool m_has_right_trigger {false};  ///< True after first right adaptive trigger update.
    std::array<std::uint8_t, TRIGGER_EFFECT_BYTES> m_last_right_trigger {};  ///< Last forwarded right trigger block.
  };

  /**
   * @brief Check protocol version compatibility between host client and kernel/UMDF driver.
   *
   * @param client Host client expected version.
   * @param driver Driver reported version.
   * @return True when major matches and `client.minor <= driver.minor`.
   */
  [[nodiscard]] bool is_protocol_compatible(protocol_version_t client, protocol_version_t driver) noexcept;

  /**
   * @brief Decide whether SideLanternHID should be attempted for the configured `gamepad_driver`.
   *
   * @param configured_driver Value of `config::input.gamepad_driver`.
   * @param driver_ready True when `SideLanternHID` probe succeeded and protocol matched.
   * @return True when SideLanternHID should own gamepad allocations.
   */
  [[nodiscard]] bool should_use_sidelantern_hid_driver(std::string_view configured_driver, bool driver_ready) noexcept;

  /**
   * @brief Decide whether Sunshine may safely fall back to ViGEmBus when SideLanternHID is selected.
   *
   * @param configured_driver Value of `config::input.gamepad_driver`.
   * @param slhid_active True when SideLanternHID handled the probe or allocation.
   * @return True when ViGEmBus fallback should be attempted.
   */
  [[nodiscard]] bool should_fallback_to_vigembus(std::string_view configured_driver, bool slhid_active) noexcept;

  /**
   * @brief Return static metadata for a SideLanternHID profile.
   *
   * @param profile Target controller profile.
   * @return Profile metadata (or `profile_e::unknown` defaults if unsupported).
   */
  [[nodiscard]] profile_metadata_t get_profile_metadata(profile_e profile) noexcept;

  /**
   * @brief Select the best Phase 1 profile from configuration and client arrival metadata.
   *
   * Accepts Sunshine's standard config tokens (`auto`, `x360`, `xone`, `xseries`,
   * `ds4`, `ds5`, `switch`) plus aliases (`xbox`, `xbox_one`, `dualsense`, `switch_pro`).
   *
   * @param configured_gamepad Value of `config::input.gamepad`.
   * @param arrival Client-reported controller type and capability flags.
   * @param motion_as_ds4 Prefer PlayStation emulation when client reports motion sensors.
   * @param touchpad_as_ds4 Prefer PlayStation emulation when client reports a touchpad.
   * @return Selected `profile_e`.
   */
  [[nodiscard]] profile_e select_profile(
    std::string_view configured_gamepad,
    const gamepad_arrival_t &arrival,
    bool motion_as_ds4,
    bool touchpad_as_ds4
  ) noexcept;

  /**
   * @brief Check whether the configured profile supports touchpad/motion extensions under SideLanternHID.
   *
   * @param configured_gamepad Value of `config::input.gamepad`.
   * @return True when touchpad input may be advertised.
   */
  [[nodiscard]] bool configured_gamepad_supports_touchpad(std::string_view configured_gamepad) noexcept;

  /**
   * @brief Check whether Moonlight controller extensions (touchpad or motion) should be advertised.
   *
   * @param configured_gamepad Value of `config::input.gamepad`.
   * @return True when controller extensions may be advertised.
   */
  [[nodiscard]] bool configured_gamepad_supports_controller_extensions(std::string_view configured_gamepad) noexcept;

  /**
   * @brief Update profile-scaled gyro or accelerometer fields inside `state`.
   *
   * @param profile Active controller profile.
   * @param state Mutable report state.
   * @param motion Incoming motion sample (accel in m/s^2, gyro in deg/s).
   * @return True when `state` was updated.
   */
  bool apply_motion(profile_e profile, report_state_t &state, const gamepad_motion_t &motion) noexcept;

  /**
   * @brief Scale an 8-bit rumble amplitude (`0..255`) to 16-bit (`0..65535`).
   *
   * @param strength 8-bit motor strength.
   * @return Full-range 16-bit strength (`strength * 257`).
   */
  [[nodiscard]] std::uint16_t scale_rumble_u8_to_u16(std::uint8_t strength) noexcept;

  /**
   * @brief Scale a percentage-range rumble amplitude (`0..100`, clamped) to 16-bit (`0..65535`).
   *
   * Used for Xbox Series Bluetooth PID Set Effect Report magnitudes (HID logical range `0..100`).
   *
   * @param strength Motor strength in `0..100` (values above `100` are clamped to `100`).
   * @return Rounded full-range 16-bit strength (`0` maps to `0`, `100` maps to `65535`).
   */
  [[nodiscard]] std::uint16_t scale_rumble_u100_to_u16(std::uint8_t strength) noexcept;

  /** @brief Encode a Windows XInput-compatible Xbox Series BT HID input report (`0x01`, 16 bytes). */
  std::size_t encode_xbox_one_input(const report_state_t &state, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept;
  /** @brief Encode an Xbox Series BT Guide button input report (`0x02`, 2 bytes). */
  std::size_t encode_xbox_one_guide_input(bool guide_pressed, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept;
  /** @brief Encode an Xbox Series BT battery strength input report (`0x04`, 2 bytes). */
  std::size_t encode_xbox_one_battery_input(std::uint8_t percentage, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept;
  /** @brief Encode a DualShock 4 USB HID input report (`0x01`, 64 bytes). */
  std::size_t encode_ds4_input(const report_state_t &state, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept;
  /** @brief Encode a DualSense USB HID input report (`0x01`, 64 bytes). */
  std::size_t encode_dualsense_input(const report_state_t &state, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept;
  /** @brief Encode a Nintendo Switch Pro simple HID input report (`0x3F`, 12 bytes). */
  std::size_t encode_switch_pro_simple_report(const report_state_t &state, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept;
  /** @brief Encode a Nintendo Switch Pro full HID input report (`0x30`, 64 bytes). */
  std::size_t encode_switch_pro_full_report(const report_state_t &state, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept;
  /** @brief Encode the active Nintendo Switch Pro input report (`0x3F` or `0x30` based on `switch_full_mode`). */
  std::size_t encode_switch_pro_input(const report_state_t &state, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept;

  /** @brief Dispatch input report encoding by `profile`. */
  std::size_t encode_input_report(profile_e profile, const report_state_t &state, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept;

  /**
   * @brief Build default cached Feature Reports (IMU calibration, MAC, firmware info) for a profile.
   *
   * @param profile Active controller profile.
   * @param mac 6-byte controller MAC address.
   * @return Vector of Feature Report entries to send via `SLHID_IOCTL_SET_FEATURE_REPORT`.
   */
  [[nodiscard]] std::vector<feature_report_t> build_default_feature_reports(
    profile_e profile,
    const std::array<std::uint8_t, MAC_BYTES> &mac
  );

  /**
   * @brief Decode a raw HID Output Report into rumble, LED, Phase 2 trigger effects, and Switch Pro ACKs.
   *
   * @param profile Active controller profile.
   * @param report_id HID Output Report ID.
   * @param data Raw output report bytes (may start with `report_id` or payload depending on caller).
   * @param state Mutable slot state (updated for Switch Pro mode/LED/IMU/rumble subcommands).
   * @return Decoded `feedback_event_t`.
   */
  [[nodiscard]] feedback_event_t decode_output_report(
    profile_e profile,
    std::uint8_t report_id,
    std::span<const std::uint8_t> data,
    report_state_t &state
  );

  /**
   * @brief Return the supported gamepad list advertised to Sunshine UI when SideLanternHID is selected.
   *
   * @param slhid_available True when SideLanternHID probed successfully.
   * @param vigem_available True when ViGEmBus fallback is available.
   * @return Vector of gamepad options with availability metadata.
   */
  [[nodiscard]] std::vector<supported_gamepad_t> supported_gamepads(bool slhid_available, bool vigem_available);

}  // namespace platf::windows::slhid
