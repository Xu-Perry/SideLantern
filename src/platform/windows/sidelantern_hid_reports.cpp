/**
 * @file src/platform/windows/sidelantern_hid_reports.cpp
 * @brief Clean-room implementation of SideLanternHID report codecs, selection, and policy helpers.
 */

// local includes
#include "sidelantern_hid_reports.h"

// standard includes
#include <algorithm>
#include <cmath>
#include <cstring>

namespace platf::windows::slhid {

  namespace {

    /** @brief Write a little-endian 16-bit unsigned integer into `dst`. */
    void write_le16(std::uint8_t *dst, std::uint16_t value) noexcept {
      dst[0] = static_cast<std::uint8_t>(value & 0xFFU);
      dst[1] = static_cast<std::uint8_t>((value >> 8) & 0xFFU);
    }

    /** @brief Write a little-endian 32-bit unsigned integer into `dst`. */
    void write_le32(std::uint8_t *dst, std::uint32_t value) noexcept {
      dst[0] = static_cast<std::uint8_t>(value & 0xFFU);
      dst[1] = static_cast<std::uint8_t>((value >> 8) & 0xFFU);
      dst[2] = static_cast<std::uint8_t>((value >> 16) & 0xFFU);
      dst[3] = static_cast<std::uint8_t>((value >> 24) & 0xFFU);
    }

    /** @brief Convert signed 16-bit stick axis (`-32768..32767`) to unsigned 16-bit (`0..65535`). */
    std::uint16_t s16_to_u16_axis(std::int16_t v) noexcept {
      return static_cast<std::uint16_t>(static_cast<std::int32_t>(v) + 32768);
    }

    /** @brief Convert signed 16-bit stick axis (`-32768..32767`) to unsigned 8-bit (`0..255`). */
    std::uint8_t s16_to_u8_axis(std::int16_t v) noexcept {
      return static_cast<std::uint8_t>(s16_to_u16_axis(v) >> 8);
    }

    /** @brief Convert signed 16-bit Y stick axis (Moonlight +up) to HID Y axis (+down). */
    std::uint16_t s16_to_u16_axis_inverted(std::int16_t v) noexcept {
      const std::int32_t inverted = -static_cast<std::int32_t>(v);
      return static_cast<std::uint16_t>(std::clamp<std::int32_t>(inverted + 32767, 0, 65535));
    }

    /** @brief Convert signed 16-bit Y stick axis (Moonlight +up) to 8-bit HID Y axis (+down). */
    std::uint8_t s16_to_u8_axis_inverted(std::int16_t v) noexcept {
      return static_cast<std::uint8_t>(s16_to_u16_axis_inverted(v) >> 8);
    }

    /** @brief Convert signed 16-bit axis (`-32768..32767`) to Switch Pro 12-bit axis (`0..4095`). */
    std::uint16_t s16_to_u12_axis(std::int16_t v) noexcept {
      return static_cast<std::uint16_t>(s16_to_u16_axis(v) >> 4);
    }

    /** @brief Pack a pair of Switch Pro 12-bit X/Y stick values into 3 bytes. */
    void pack_switch_stick(std::uint8_t *dst, std::uint16_t x, std::uint16_t y) noexcept {
      x &= 0x0FFFU;
      y &= 0x0FFFU;
      dst[0] = static_cast<std::uint8_t>(x & 0xFFU);
      dst[1] = static_cast<std::uint8_t>(((x >> 8) & 0x0FU) | ((y & 0x0FU) << 4));
      dst[2] = static_cast<std::uint8_t>((y >> 4) & 0xFFU);
    }

    /** @brief Compute 1..8 Xbox BT hat switch value (0 = neutral). */
    std::uint8_t xbox_hat(std::uint32_t flags) noexcept {
      const bool up = (flags & DPAD_UP) != 0;
      const bool down = (flags & DPAD_DOWN) != 0;
      const bool left = (flags & DPAD_LEFT) != 0;
      const bool right = (flags & DPAD_RIGHT) != 0;
      if (up && right) {
        return 2;
      }
      if (up && left) {
        return 8;
      }
      if (down && right) {
        return 4;
      }
      if (down && left) {
        return 6;
      }
      if (up) {
        return 1;
      }
      if (right) {
        return 3;
      }
      if (down) {
        return 5;
      }
      if (left) {
        return 7;
      }
      return 0;
    }

    /** @brief Compute 0..7 PlayStation hat switch value (8 = neutral). */
    std::uint8_t ps_hat(std::uint32_t flags) noexcept {
      const bool up = (flags & DPAD_UP) != 0;
      const bool down = (flags & DPAD_DOWN) != 0;
      const bool left = (flags & DPAD_LEFT) != 0;
      const bool right = (flags & DPAD_RIGHT) != 0;
      if (up && right) {
        return 1;
      }
      if (up && left) {
        return 7;
      }
      if (down && right) {
        return 3;
      }
      if (down && left) {
        return 5;
      }
      if (up) {
        return 0;
      }
      if (right) {
        return 2;
      }
      if (down) {
        return 4;
      }
      if (left) {
        return 6;
      }
      return 8;
    }

    /** @brief Pack a DS4/DualSense 12-bit touchpad coordinate pair into 3 bytes. */
    void pack_ps_touch_xy(std::uint8_t *dst, std::uint16_t x, std::uint16_t y) noexcept {
      dst[0] = static_cast<std::uint8_t>(x & 0xFFU);
      dst[1] = static_cast<std::uint8_t>(((x >> 8) & 0x0FU) | ((y & 0x0FU) << 4));
      dst[2] = static_cast<std::uint8_t>((y >> 4) & 0xFFU);
    }

    /** @brief Compute PlayStation battery nibble encoding (`0x00..0x0A` + charging flags). */
    std::uint8_t encode_ps_battery_status(std::uint8_t state, std::uint8_t percentage) noexcept {
      const std::uint8_t pct_level = percentage == LI_BATTERY_PERCENTAGE_UNKNOWN
        ? 0x0A
        : static_cast<std::uint8_t>(std::min<int>((percentage + 5) / 10, 10));

      switch (state) {
        case LI_BATTERY_STATE_CHARGING:
          return static_cast<std::uint8_t>(0x10U | pct_level);
        case LI_BATTERY_STATE_FULL:
          return 0x1BU;
        case LI_BATTERY_STATE_DISCHARGING:
          return pct_level;
        case LI_BATTERY_STATE_NOT_PRESENT:
        case LI_BATTERY_STATE_NOT_CHARGING:
          return 0x1FU;
        default:
          return static_cast<std::uint8_t>(0x10U | pct_level);
      }
    }

    /** @brief Clamp float motion sample into signed 16-bit integer range. */
    std::int16_t clamp_i16(float value) noexcept {
      if (!std::isfinite(value)) {
        return 0;
      }
      return static_cast<std::int16_t>(std::clamp(std::lround(value), -32768L, 32767L));
    }

    /** @brief Normalize raw output slice so index 0 is always the Report ID. */
    std::vector<std::uint8_t> normalize_output_report(std::uint8_t report_id, std::span<const std::uint8_t> data) {
      std::vector<std::uint8_t> normalized;
      if (!data.empty() && data[0] == report_id) {
        normalized.assign(data.begin(), data.end());
      } else {
        normalized.reserve(data.size() + 1);
        normalized.push_back(report_id);
        normalized.insert(normalized.end(), data.begin(), data.end());
      }
      return normalized;
    }

    /**
     * @brief Switch Pro HD Rumble piecewise-logarithmic amplitude table (`step 0..100` -> `0..65535`).
     *
     * Maps encoded Switch HD Rumble amplitude steps (`HA 0x00..0xC8` / `LA 0x0040..0x0072`)
     * to rounded 16-bit amplitudes (`min(65535, round(amp * 65535))`) matching the standard
     * Nintendo Switch HD Rumble curve.
     */
    constexpr std::array<std::uint16_t, 101> SWITCH_HD_RUMBLE_AMP_U16 {{
         0,   514,   775,   921,  1096,  1303,  1550,  1843,  2192,  2606,
      3100,  3686,  4383,  5213,  6199,  7372,  7698,  8039,  8395,  8767,
      9155,  9560,  9984, 10426, 10887, 11369, 11873, 12398, 12947, 13520,
     14119, 14744, 15067, 15397, 15734, 16079, 16431, 16790, 17158, 17534,
     17918, 18310, 18711, 19121, 19540, 19967, 20405, 20851, 21308, 21775,
     22251, 22739, 23236, 23745, 24265, 24797, 25340, 25894, 26462, 27041,
     27633, 28238, 28856, 29488, 30134, 30794, 31468, 32157, 32861, 33581,
     34316, 35068, 35836, 36620, 37422, 38242, 39079, 39935, 40809, 41703,
     42616, 43549, 44503, 45477, 46473, 47491, 48531, 49593, 50679, 51789,
     52923, 54082, 55266, 56476, 57713, 58977, 60268, 61588, 62936, 64315,
     65535,
    }};

    /**
     * @brief Convert a Switch Pro 4-byte encoded HD rumble bank into 16-bit motor strength.
     *
     * Follows the Switch HD Rumble encoding table where both bands decode to a
     * `0..100` (`0x00..0x64`) amplitude step mapped through `SWITCH_HD_RUMBLE_AMP_U16`:
     * - High band: `bank[1] & 0xFE` holds `step * 2` (`0x00..0xC8`; bit 0 is HF freq MSB).
     * - Low band: `bank[3]` holds `(step >> 1) + 0x40` (`0x40..0x72`) and `bank[2]` bit 7
     *   (`0x80`) holds the odd half-step parity bit (`0x8040` = step 1, `0x0041` = step 2, ...).
     *
     * @param bank Pointer to the 4-byte Switch Pro HD rumble bank.
     * @return Full-range 16-bit motor strength (`0..65535`), taking the peak of both bands.
     */
    std::uint16_t decode_switch_rumble_bank(const std::uint8_t *bank) noexcept {
      const unsigned hf_step = std::min<unsigned>((bank[1] & 0xFEU) >> 1, 100U);
      unsigned lf_step = 0;
      if (bank[3] >= 0x40U) {
        const unsigned lf_raw = (static_cast<unsigned>(bank[3] - 0x40U) << 1) | ((bank[2] & 0x80U) ? 1U : 0U);
        lf_step = std::min<unsigned>(lf_raw, 100U);
      }
      const unsigned peak_step = std::max(hf_step, lf_step);
      return SWITCH_HD_RUMBLE_AMP_U16[peak_step];
    }

    /** @brief Pack a pair of 12-bit Switch Pro values (`0..4095`) into 3 bytes. */
    void pack_switch_12bit_pair(std::uint8_t *dst, std::uint16_t a, std::uint16_t b) noexcept {
      pack_switch_stick(dst, a, b);
    }

    /** @brief Fill a virtual Switch Pro SPI flash slice (`addr`, `len`) with factory calibration and defaults. */
    void fill_switch_pro_spi_slice(std::uint32_t addr, std::uint8_t *dst, std::size_t len) noexcept {
      // Default to 0xFF (unprogrammed flash) so user calibration at 0x8010/0x8026 cleanly falls back to factory.
      std::memset(dst, 0xFF, len);

      constexpr std::uint32_t kImuCalAddr = 0x6020U;
      constexpr std::uint32_t kLeftStickCalAddr = 0x603DU;
      constexpr std::uint32_t kRightStickCalAddr = 0x6046U;
      constexpr std::uint32_t kColorsAddr = 0x6050U;

      // Factory 6-axis IMU calibration (0x6020, 24 bytes): neutral offsets, nominal Pro sensitivities.
      std::array<std::uint8_t, 24> imu_cal {};
      write_le16(&imu_cal[6], 0x4000U);   // accel X sensitivity
      write_le16(&imu_cal[8], 0x4000U);   // accel Y sensitivity
      write_le16(&imu_cal[10], 0x4000U);  // accel Z sensitivity
      write_le16(&imu_cal[18], 0x343BU);  // gyro X sensitivity
      write_le16(&imu_cal[20], 0x343BU);  // gyro Y sensitivity
      write_le16(&imu_cal[22], 0x343BU);  // gyro Z sensitivity

      // Factory left stick calibration (0x603D, 9 bytes): max_above, center, min_below.
      std::array<std::uint8_t, 9> left_cal {};
      pack_switch_12bit_pair(&left_cal[0], 0x07FFU, 0x07FFU);
      pack_switch_12bit_pair(&left_cal[3], 0x0800U, 0x0800U);
      pack_switch_12bit_pair(&left_cal[6], 0x0800U, 0x0800U);

      // Factory right stick calibration (0x6046, 9 bytes): center, min_below, max_above.
      std::array<std::uint8_t, 9> right_cal {};
      pack_switch_12bit_pair(&right_cal[0], 0x0800U, 0x0800U);
      pack_switch_12bit_pair(&right_cal[3], 0x0800U, 0x0800U);
      pack_switch_12bit_pair(&right_cal[6], 0x07FFU, 0x07FFU);

      // Default charcoal Pro Controller shell/button/grip colors (0x6050, 12 bytes).
      constexpr std::array<std::uint8_t, 12> colors {{
        0x32, 0x32, 0x32,  // body
        0xE6, 0xE6, 0xE6,  // buttons
        0x32, 0x32, 0x32,  // left grip
        0x32, 0x32, 0x32,  // right grip
      }};

      const auto overlay = [&](std::uint32_t base, std::span<const std::uint8_t> src) {
        const std::uint32_t src_end = base + static_cast<std::uint32_t>(src.size());
        const std::uint32_t dst_end = addr + static_cast<std::uint32_t>(len);
        const std::uint32_t overlap_start = std::max(addr, base);
        const std::uint32_t overlap_end = std::min(dst_end, src_end);
        if (overlap_start < overlap_end) {
          std::memcpy(
            dst + (overlap_start - addr),
            src.data() + (overlap_start - base),
            overlap_end - overlap_start
          );
        }
      };

      overlay(kImuCalAddr, imu_cal);
      overlay(kLeftStickCalAddr, left_cal);
      overlay(kRightStickCalAddr, right_cal);
      overlay(kColorsAddr, colors);
    }

    /** @brief Build a 64-byte Switch Pro USB proprietary command reply (`0x81`), or empty if no reply is expected. */
    std::vector<std::uint8_t> build_switch_pro_usb_reply(
      std::uint8_t usb_cmd,
      report_state_t &state
    ) {
      std::vector<std::uint8_t> reply(64, 0);
      reply[0] = 0x81;
      reply[1] = usb_cmd;

      switch (usb_cmd) {
        case 0x01:  // Status / MAC query (MAC is reversed relative to subcommand 0x02)
          reply[2] = 0x00;
          reply[3] = 0x03;  // Pro Controller
          for (std::size_t i = 0; i < MAC_BYTES; ++i) {
            reply[4 + i] = state.mac[MAC_BYTES - 1 - i];
          }
          return reply;

        case 0x02:  // USB handshake
        case 0x03:  // Switch UART baud rate to 3 Mbit
          return reply;

        case 0x04:  // Force USB / disable timeout (no reply on real hardware / SDL / hid-nintendo)
          state.switch_usb_force_hid = true;
          return {};

        case 0x05:  // Allow USB timeout (no reply)
          state.switch_usb_force_hid = false;
          return {};

        default:
          return {};
      }
    }

    /** @brief Build a 64-byte Switch Pro subcommand ACK (`0x21`) input report. */
    std::vector<std::uint8_t> build_switch_pro_reply(
      std::uint8_t subcmd,
      std::span<const std::uint8_t> args,
      report_state_t &state
    ) {
      std::array<std::uint8_t, MAX_REPORT_BYTES> hdr {};
      encode_switch_pro_full_report(state, hdr);

      std::vector<std::uint8_t> reply(64, 0);
      std::memcpy(reply.data(), hdr.data(), 13);
      reply[0] = 0x21;  // Subcommand reply Report ID.

      switch (subcmd) {
        case 0x02:  // Request device info
          reply[13] = 0x82;
          reply[14] = 0x02;
          reply[15] = 0x03;  // Firmware major (3.48)
          reply[16] = 0x48;  // Firmware minor
          reply[17] = 0x03;  // Pro Controller type
          reply[18] = 0x02;  // Reserved
          std::memcpy(&reply[19], state.mac.data(), MAC_BYTES);
          reply[25] = 0x01;
          reply[26] = 0x01;  // Use SPI colors
          break;

        case 0x03:  // Set input report mode
          if (!args.empty()) {
            state.switch_input_mode = args[0];
            if (args[0] == 0x30) {
              state.switch_full_mode = true;
            } else if (args[0] == 0x3F) {
              state.switch_full_mode = false;
            }
          }
          reply[13] = 0x80;
          reply[14] = 0x03;
          break;

        case 0x10: {  // SPI flash read (stick/IMU calibration, colors)
          reply[13] = 0x90;
          reply[14] = 0x10;
          const std::size_t copy_len = std::min<std::size_t>(args.size(), 5);
          if (copy_len > 0) {
            std::memcpy(&reply[15], args.data(), copy_len);
          }
          const std::uint8_t read_len = args.size() >= 5 ? std::min<std::uint8_t>(args[4], 29) : 0;
          if (read_len > 0) {
            const std::uint32_t spi_addr =
              static_cast<std::uint32_t>(args[0]) |
              (static_cast<std::uint32_t>(args[1]) << 8) |
              (static_cast<std::uint32_t>(args[2]) << 16) |
              (static_cast<std::uint32_t>(args[3]) << 24);
            fill_switch_pro_spi_slice(spi_addr, &reply[20], read_len);
          }
          break;
        }

        case 0x30:  // Set player LEDs
          if (!args.empty()) {
            state.switch_player_leds = static_cast<std::uint8_t>(args[0] & 0x0FU);
          }
          reply[13] = 0x80;
          reply[14] = 0x30;
          break;

        case 0x40:  // Enable IMU
          state.switch_imu_enabled = !args.empty() && args[0] != 0;
          reply[13] = 0x80;
          reply[14] = 0x40;
          break;

        case 0x48:  // Enable vibration
          state.switch_rumble_enabled = !args.empty() && args[0] != 0;
          reply[13] = 0x80;
          reply[14] = 0x48;
          break;

        default:
          reply[13] = 0x80;
          reply[14] = subcmd;
          break;
      }

      return reply;
    }

  }  // namespace

  bool touch_tracker_t::apply(const gamepad_touch_t &touch, std::uint16_t max_x, std::uint16_t max_y) {
    std::uint8_t slot = 0;

    if (touch.eventType == LI_TOUCH_EVENT_DOWN) {
      if ((m_free_mask & 0x01U) != 0) {
        slot = 0;
      } else if ((m_free_mask & 0x02U) != 0) {
        slot = 1;
      } else {
        return false;
      }
      m_free_mask = static_cast<std::uint8_t>(m_free_mask & ~(1U << slot));
      m_pointer_map[touch.pointerId] = slot;
      m_contacts[slot].active = true;
      m_contacts[slot].tracking_id = static_cast<std::uint8_t>((m_contacts[slot].tracking_id + 1U) & 0x7FU);
    } else if (touch.eventType == LI_TOUCH_EVENT_CANCEL_ALL) {
      m_contacts[0].active = false;
      m_contacts[1].active = false;
      m_pointer_map.clear();
      m_free_mask = 0x03U;
      m_packet_counter++;
      return true;
    } else {
      const auto it = m_pointer_map.find(touch.pointerId);
      if (it == m_pointer_map.end()) {
        return false;
      }
      slot = it->second;

      if (touch.eventType == LI_TOUCH_EVENT_UP || touch.eventType == LI_TOUCH_EVENT_CANCEL) {
        m_contacts[slot].active = false;
        m_pointer_map.erase(it);
        m_free_mask = static_cast<std::uint8_t>(m_free_mask | (1U << slot));
      } else if (touch.eventType != LI_TOUCH_EVENT_MOVE) {
        return false;
      }
    }

    const float cx = std::clamp(std::isfinite(touch.x) ? touch.x : 0.0f, 0.0f, 1.0f);
    const float cy = std::clamp(std::isfinite(touch.y) ? touch.y : 0.0f, 0.0f, 1.0f);
    m_contacts[slot].x = static_cast<std::uint16_t>(std::lround(cx * static_cast<float>(max_x)));
    m_contacts[slot].y = static_cast<std::uint16_t>(std::lround(cy * static_cast<float>(max_y)));
    m_packet_counter++;
    return true;
  }

  void touch_tracker_t::reset() noexcept {
    m_contacts = {};
    m_pointer_map.clear();
    m_free_mask = 0x03U;
    m_packet_counter = 0;
  }

  gamepad_feedback_msg_t make_adaptive_triggers_feedback(
    std::uint16_t client_idx,
    const adaptive_trigger_update_t &update
  ) noexcept {
    return gamepad_feedback_msg_t::make_adaptive_triggers(
      client_idx,
      update.event_flags,
      update.type_left,
      update.type_right,
      update.left,
      update.right
    );
  }

  bool rumble_led_dedup_t::should_send_rumble(std::uint16_t low_freq, std::uint16_t high_freq) noexcept {
    if (m_has_rumble && m_last_low == low_freq && m_last_high == high_freq) {
      return false;
    }
    m_has_rumble = true;
    m_last_low = low_freq;
    m_last_high = high_freq;
    return true;
  }

  bool rumble_led_dedup_t::should_send_rgb_led(std::uint8_t r, std::uint8_t g, std::uint8_t b) noexcept {
    if (m_has_rgb && m_last_r == r && m_last_g == g && m_last_b == b) {
      return false;
    }
    m_has_rgb = true;
    m_last_r = r;
    m_last_g = g;
    m_last_b = b;
    return true;
  }

  adaptive_trigger_update_t rumble_led_dedup_t::filter_adaptive_triggers(const feedback_event_t &evt) noexcept {
    adaptive_trigger_update_t update {};

    if (evt.has_left_trigger_effect && (!m_has_left_trigger || m_last_left_trigger != evt.left_trigger_effect)) {
      m_has_left_trigger = true;
      m_last_left_trigger = evt.left_trigger_effect;
      update.event_flags = static_cast<std::uint8_t>(update.event_flags | DS_EFFECT_LEFT_TRIGGER);
      update.type_left = evt.left_trigger_effect[0];
      std::copy_n(evt.left_trigger_effect.begin() + 1, DS_EFFECT_PAYLOAD_SIZE, update.left.begin());
    }

    if (evt.has_right_trigger_effect && (!m_has_right_trigger || m_last_right_trigger != evt.right_trigger_effect)) {
      m_has_right_trigger = true;
      m_last_right_trigger = evt.right_trigger_effect;
      update.event_flags = static_cast<std::uint8_t>(update.event_flags | DS_EFFECT_RIGHT_TRIGGER);
      update.type_right = evt.right_trigger_effect[0];
      std::copy_n(evt.right_trigger_effect.begin() + 1, DS_EFFECT_PAYLOAD_SIZE, update.right.begin());
    }

    return update;
  }

  adaptive_trigger_update_t rumble_led_dedup_t::snapshot_adaptive_triggers() const noexcept {
    adaptive_trigger_update_t update {};
    if (m_has_left_trigger) {
      update.event_flags = static_cast<std::uint8_t>(update.event_flags | DS_EFFECT_LEFT_TRIGGER);
      update.type_left = m_last_left_trigger[0];
      std::copy_n(m_last_left_trigger.begin() + 1, DS_EFFECT_PAYLOAD_SIZE, update.left.begin());
    }
    if (m_has_right_trigger) {
      update.event_flags = static_cast<std::uint8_t>(update.event_flags | DS_EFFECT_RIGHT_TRIGGER);
      update.type_right = m_last_right_trigger[0];
      std::copy_n(m_last_right_trigger.begin() + 1, DS_EFFECT_PAYLOAD_SIZE, update.right.begin());
    }
    return update;
  }

  void rumble_led_dedup_t::restore_adaptive_triggers(const adaptive_trigger_update_t &update) noexcept {
    if ((update.event_flags & DS_EFFECT_LEFT_TRIGGER) != 0) {
      m_has_left_trigger = true;
      m_last_left_trigger[0] = update.type_left;
      std::copy_n(update.left.begin(), DS_EFFECT_PAYLOAD_SIZE, m_last_left_trigger.begin() + 1);
    }
    if ((update.event_flags & DS_EFFECT_RIGHT_TRIGGER) != 0) {
      m_has_right_trigger = true;
      m_last_right_trigger[0] = update.type_right;
      std::copy_n(update.right.begin(), DS_EFFECT_PAYLOAD_SIZE, m_last_right_trigger.begin() + 1);
    }
  }

  void rumble_led_dedup_t::reset() noexcept {
    m_has_rumble = false;
    m_last_low = 0;
    m_last_high = 0;
    m_has_rgb = false;
    m_last_r = 0;
    m_last_g = 0;
    m_last_b = 0;
    m_has_left_trigger = false;
    m_last_left_trigger.fill(0);
    m_has_right_trigger = false;
    m_last_right_trigger.fill(0);
  }

  bool is_protocol_compatible(protocol_version_t client, protocol_version_t driver) noexcept {
    return client.major == driver.major && client.minor <= driver.minor;
  }

  bool should_use_sidelantern_hid_driver(std::string_view configured_driver, bool driver_ready) noexcept {
    return configured_driver == "sidelantern_hid" && driver_ready;
  }

  bool should_fallback_to_vigembus(std::string_view configured_driver, bool slhid_active) noexcept {
    return configured_driver == "sidelantern_hid" && !slhid_active;
  }

  profile_metadata_t get_profile_metadata(profile_e profile) noexcept {
    switch (profile) {
      case profile_e::xbox_one:
        return {
          .profile = profile_e::xbox_one,
          .vendor_id = 0x045E,
          .product_id = 0x0B13,
          .version_number = 0x0509,
          .input_report_bytes = 16,
          .output_report_bytes = 9,
          .supports_motion = false,
          .supports_touchpad = false,
          .supports_rgb_led = false,
          .supports_player_led = false,
          .supports_battery = true,
          .supports_adaptive_triggers = false,
        };
      case profile_e::ds4:
        return {
          .profile = profile_e::ds4,
          .vendor_id = 0x054C,
          .product_id = 0x09CC,
          .version_number = 0x0100,
          .input_report_bytes = 64,
          .output_report_bytes = 32,
          .supports_motion = true,
          .supports_touchpad = true,
          .supports_rgb_led = true,
          .supports_player_led = false,
          .supports_battery = true,
          .supports_adaptive_triggers = false,
        };
      case profile_e::dualsense:
        return {
          .profile = profile_e::dualsense,
          .vendor_id = 0x054C,
          .product_id = 0x0CE6,
          .version_number = 0x0100,
          .input_report_bytes = 64,
          .output_report_bytes = 48,
          .supports_motion = true,
          .supports_touchpad = true,
          .supports_rgb_led = true,
          .supports_player_led = true,
          .supports_battery = true,
          .supports_adaptive_triggers = true,
        };
      case profile_e::switch_pro:
        return {
          .profile = profile_e::switch_pro,
          .vendor_id = 0x057E,
          .product_id = 0x2009,
          .version_number = 0x0200,
          .input_report_bytes = 64,
          .output_report_bytes = 64,
          .supports_motion = true,
          .supports_touchpad = false,
          .supports_rgb_led = false,
          .supports_player_led = true,
          .supports_battery = true,
          .supports_adaptive_triggers = false,
        };
      default:
        return {};
    }
  }

  profile_e select_profile(
    std::string_view configured_gamepad,
    const gamepad_arrival_t &arrival,
    bool motion_as_ds4,
    bool touchpad_as_ds4
  ) noexcept {
    if (configured_gamepad == "x360" || configured_gamepad == "xone" ||
        configured_gamepad == "xseries" || configured_gamepad == "xbox" ||
        configured_gamepad == "xbox_one") {
      return profile_e::xbox_one;
    }
    if (configured_gamepad == "ds4") {
      return profile_e::ds4;
    }
    if (configured_gamepad == "ds5" || configured_gamepad == "dualsense") {
      return profile_e::dualsense;
    }
    if (configured_gamepad == "switch" || configured_gamepad == "switch_pro") {
      return profile_e::switch_pro;
    }

    if (arrival.type == LI_CTYPE_PS) {
      return profile_e::dualsense;
    }
    if (arrival.type == LI_CTYPE_NINTENDO) {
      return profile_e::switch_pro;
    }
    if (arrival.type == LI_CTYPE_XBOX) {
      return profile_e::xbox_one;
    }
    if (motion_as_ds4 && (arrival.capabilities & (LI_CCAP_ACCEL | LI_CCAP_GYRO))) {
      return profile_e::dualsense;
    }
    if (touchpad_as_ds4 && (arrival.capabilities & LI_CCAP_TOUCHPAD)) {
      return profile_e::dualsense;
    }
    return profile_e::xbox_one;
  }

  bool configured_gamepad_supports_touchpad(std::string_view configured_gamepad) noexcept {
    return configured_gamepad == "auto" || configured_gamepad == "ds4" ||
           configured_gamepad == "ds5" || configured_gamepad == "dualsense";
  }

  bool configured_gamepad_supports_controller_extensions(std::string_view configured_gamepad) noexcept {
    return configured_gamepad_supports_touchpad(configured_gamepad) ||
           configured_gamepad == "switch" || configured_gamepad == "switch_pro";
  }

  bool apply_motion(profile_e profile, report_state_t &state, const gamepad_motion_t &motion) noexcept {
    const auto meta = get_profile_metadata(profile);
    if (!meta.supports_motion) {
      return false;
    }

    if (motion.motionType == LI_MOTION_TYPE_ACCEL) {
      // Standard PlayStation scale: 8192 counts/g; Switch Pro scale: 4096 counts/g.
      const float counts_per_g = profile == profile_e::switch_pro ? 4096.0f : 8192.0f;
      state.accel_x = clamp_i16((motion.x / EARTH_G) * counts_per_g);
      state.accel_y = clamp_i16((motion.y / EARTH_G) * counts_per_g);
      state.accel_z = clamp_i16((motion.z / EARTH_G) * counts_per_g);
      return true;
    }

    if (motion.motionType == LI_MOTION_TYPE_GYRO) {
      // Standard PlayStation scale: 16 counts/(deg/s); Switch Pro scale: 16.4 counts/(deg/s).
      const float counts_per_dps = profile == profile_e::switch_pro ? 16.4f : 16.0f;
      state.gyro_x = clamp_i16(motion.x * counts_per_dps);
      state.gyro_y = clamp_i16(motion.y * counts_per_dps);
      state.gyro_z = clamp_i16(motion.z * counts_per_dps);
      return true;
    }

    return false;
  }

  std::uint16_t scale_rumble_u8_to_u16(std::uint8_t strength) noexcept {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(strength) * 257U);
  }

  std::uint16_t scale_rumble_u100_to_u16(std::uint8_t strength) noexcept {
    const std::uint32_t clamped = std::min<std::uint32_t>(strength, 100U);
    return static_cast<std::uint16_t>((clamped * 65535U + 50U) / 100U);
  }

  std::size_t encode_xbox_one_input(const report_state_t &state, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept {
    out.fill(0);
    const auto &s = state.buttons;
    const std::uint32_t f = s.buttonFlags;

    out[0] = 0x01;
    write_le16(&out[1], s16_to_u16_axis(s.lsX));
    write_le16(&out[3], s16_to_u16_axis_inverted(s.lsY));
    write_le16(&out[5], s16_to_u16_axis(s.rsX));
    write_le16(&out[7], s16_to_u16_axis_inverted(s.rsY));

    // Scale 8-bit triggers (0..255) to 10-bit Xbox Series range (0..1023).
    const auto lt10 = static_cast<std::uint16_t>((static_cast<std::uint32_t>(s.lt) * 1023U) / 255U);
    const auto rt10 = static_cast<std::uint16_t>((static_cast<std::uint32_t>(s.rt) * 1023U) / 255U);
    write_le16(&out[9], lt10);
    write_le16(&out[11], rt10);

    out[13] = xbox_hat(f);

    std::uint16_t buttons = 0;
    if (f & A) {
      buttons |= (1U << 0);
    }
    if (f & B) {
      buttons |= (1U << 1);
    }
    if (f & X) {
      buttons |= (1U << 2);
    }
    if (f & Y) {
      buttons |= (1U << 3);
    }
    if (f & LEFT_BUTTON) {
      buttons |= (1U << 4);
    }
    if (f & RIGHT_BUTTON) {
      buttons |= (1U << 5);
    }
    if (f & BACK) {
      buttons |= (1U << 6);
    }
    if (f & START) {
      buttons |= (1U << 7);
    }
    if (f & LEFT_STICK) {
      buttons |= (1U << 8);
    }
    if (f & RIGHT_STICK) {
      buttons |= (1U << 9);
    }
    write_le16(&out[14], buttons);
    return 16;
  }

  std::size_t encode_xbox_one_guide_input(bool guide_pressed, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept {
    out.fill(0);
    out[0] = 0x02;
    out[1] = guide_pressed ? 0x01U : 0x00U;
    return 2;
  }

  std::size_t encode_xbox_one_battery_input(std::uint8_t percentage, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept {
    out.fill(0);
    out[0] = 0x04;
    if (percentage == LI_BATTERY_PERCENTAGE_UNKNOWN) {
      out[1] = 0xFFU;
    } else {
      const auto clamped = std::min<std::uint32_t>(percentage, 100U);
      out[1] = static_cast<std::uint8_t>((clamped * 255U + 50U) / 100U);
    }
    return 2;
  }

  std::size_t encode_ds4_input(const report_state_t &state, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept {
    out.fill(0);
    const auto &s = state.buttons;
    const std::uint32_t f = s.buttonFlags;

    out[0] = 0x01;
    out[1] = s16_to_u8_axis(s.lsX);
    out[2] = s16_to_u8_axis_inverted(s.lsY);
    out[3] = s16_to_u8_axis(s.rsX);
    out[4] = s16_to_u8_axis_inverted(s.rsY);

    std::uint8_t b0 = ps_hat(f);
    if (f & X) {
      b0 |= 0x10U;  // Square
    }
    if (f & A) {
      b0 |= 0x20U;  // Cross
    }
    if (f & B) {
      b0 |= 0x40U;  // Circle
    }
    if (f & Y) {
      b0 |= 0x80U;  // Triangle
    }
    out[5] = b0;

    std::uint8_t b1 = 0;
    if (f & LEFT_BUTTON) {
      b1 |= 0x01U;  // L1
    }
    if (f & RIGHT_BUTTON) {
      b1 |= 0x02U;  // R1
    }
    if (s.lt > 0) {
      b1 |= 0x04U;  // L2 digital
    }
    if (s.rt > 0) {
      b1 |= 0x08U;  // R2 digital
    }
    if (f & BACK) {
      b1 |= 0x10U;  // Share
    }
    if (f & START) {
      b1 |= 0x20U;  // Options
    }
    if (f & LEFT_STICK) {
      b1 |= 0x40U;  // L3
    }
    if (f & RIGHT_STICK) {
      b1 |= 0x80U;  // R3
    }
    out[6] = b1;

    std::uint8_t b2 = static_cast<std::uint8_t>((state.sequence & 0x3FU) << 2);
    if (f & HOME) {
      b2 |= 0x01U;  // PS
    }
    if ((f & (TOUCHPAD_BUTTON | MISC_BUTTON)) || (state.ds4_back_as_touchpad_click && (f & BACK))) {
      b2 |= 0x02U;  // Touchpad click
    }
    out[7] = b2;

    out[8] = s.lt;
    out[9] = s.rt;

    write_le16(&out[10], state.ds4_timestamp);
    out[12] = 0x18;  // Nominal sensor temperature.

    write_le16(&out[13], static_cast<std::uint16_t>(state.gyro_x));
    write_le16(&out[15], static_cast<std::uint16_t>(state.gyro_y));
    write_le16(&out[17], static_cast<std::uint16_t>(state.gyro_z));
    write_le16(&out[19], static_cast<std::uint16_t>(state.accel_x));
    write_le16(&out[21], static_cast<std::uint16_t>(state.accel_y));
    write_le16(&out[23], static_cast<std::uint16_t>(state.accel_z));

    out[30] = encode_ps_battery_status(state.battery_state, state.battery_percentage);
    out[33] = 0x01;  // One touch packet present.
    out[34] = state.touch.packet_counter();

    const auto &p0 = state.touch.contact(0);
    out[35] = p0.active ? static_cast<std::uint8_t>(p0.tracking_id & 0x7FU) : static_cast<std::uint8_t>(0x80U | (p0.tracking_id & 0x7FU));
    pack_ps_touch_xy(&out[36], p0.x, p0.y);

    const auto &p1 = state.touch.contact(1);
    out[39] = p1.active ? static_cast<std::uint8_t>(p1.tracking_id & 0x7FU) : static_cast<std::uint8_t>(0x80U | (p1.tracking_id & 0x7FU));
    pack_ps_touch_xy(&out[40], p1.x, p1.y);
    return 64;
  }

  std::size_t encode_dualsense_input(const report_state_t &state, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept {
    out.fill(0);
    const auto &s = state.buttons;
    const std::uint32_t f = s.buttonFlags;

    out[0] = 0x01;
    out[1] = s16_to_u8_axis(s.lsX);
    out[2] = s16_to_u8_axis_inverted(s.lsY);
    out[3] = s16_to_u8_axis(s.rsX);
    out[4] = s16_to_u8_axis_inverted(s.rsY);
    out[5] = s.lt;
    out[6] = s.rt;
    out[7] = state.sequence;

    std::uint8_t b0 = ps_hat(f);
    if (f & X) {
      b0 |= 0x10U;
    }
    if (f & A) {
      b0 |= 0x20U;
    }
    if (f & B) {
      b0 |= 0x40U;
    }
    if (f & Y) {
      b0 |= 0x80U;
    }
    out[8] = b0;

    std::uint8_t b1 = 0;
    if (f & LEFT_BUTTON) {
      b1 |= 0x01U;
    }
    if (f & RIGHT_BUTTON) {
      b1 |= 0x02U;
    }
    if (s.lt > 0) {
      b1 |= 0x04U;
    }
    if (s.rt > 0) {
      b1 |= 0x08U;
    }
    if (f & BACK) {
      b1 |= 0x10U;  // Create
    }
    if (f & START) {
      b1 |= 0x20U;  // Options
    }
    if (f & LEFT_STICK) {
      b1 |= 0x40U;
    }
    if (f & RIGHT_STICK) {
      b1 |= 0x80U;
    }
    out[9] = b1;

    std::uint8_t b2 = 0;
    if (f & HOME) {
      b2 |= 0x01U;  // PS
    }
    if ((f & TOUCHPAD_BUTTON) || (state.ds4_back_as_touchpad_click && (f & BACK))) {
      b2 |= 0x02U;  // Touchpad click
    }
    if (f & MISC_BUTTON) {
      b2 |= 0x04U;  // Mute
    }
    out[10] = b2;
    out[11] = 0x00;

    write_le16(&out[16], static_cast<std::uint16_t>(state.gyro_x));
    write_le16(&out[18], static_cast<std::uint16_t>(state.gyro_y));
    write_le16(&out[20], static_cast<std::uint16_t>(state.gyro_z));
    write_le16(&out[22], static_cast<std::uint16_t>(state.accel_x));
    write_le16(&out[24], static_cast<std::uint16_t>(state.accel_y));
    write_le16(&out[26], static_cast<std::uint16_t>(state.accel_z));
    write_le32(&out[28], state.sensor_timestamp);
    out[32] = 0x18;  // Nominal temperature.

    const auto &p0 = state.touch.contact(0);
    out[33] = p0.active ? static_cast<std::uint8_t>(p0.tracking_id & 0x7FU) : static_cast<std::uint8_t>(0x80U | (p0.tracking_id & 0x7FU));
    pack_ps_touch_xy(&out[34], p0.x, p0.y);

    const auto &p1 = state.touch.contact(1);
    out[37] = p1.active ? static_cast<std::uint8_t>(p1.tracking_id & 0x7FU) : static_cast<std::uint8_t>(0x80U | (p1.tracking_id & 0x7FU));
    pack_ps_touch_xy(&out[38], p1.x, p1.y);

    out[53] = encode_ps_battery_status(state.battery_state, state.battery_percentage);
    return 64;
  }

  std::size_t encode_switch_pro_simple_report(const report_state_t &state, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept {
    out.fill(0);
    const auto &s = state.buttons;
    const std::uint32_t f = s.buttonFlags;

    out[0] = 0x3F;

    // Byte 1: B, A, Y, X, L, R, ZL, ZR (Nintendo label order matching 0x30).
    std::uint8_t b1 = 0;
    if (f & B) {
      b1 |= 0x01U;
    }
    if (f & A) {
      b1 |= 0x02U;
    }
    if (f & Y) {
      b1 |= 0x04U;
    }
    if (f & X) {
      b1 |= 0x08U;
    }
    if (f & LEFT_BUTTON) {
      b1 |= 0x10U;
    }
    if (f & RIGHT_BUTTON) {
      b1 |= 0x20U;
    }
    if (s.lt > 16) {
      b1 |= 0x40U;
    }
    if (s.rt > 16) {
      b1 |= 0x80U;
    }
    out[1] = b1;

    // Byte 2: Minus, Plus, LS, RS, Home, Capture.
    std::uint8_t b2 = 0;
    if (f & BACK) {
      b2 |= 0x01U;
    }
    if (f & START) {
      b2 |= 0x02U;
    }
    if (f & LEFT_STICK) {
      b2 |= 0x04U;
    }
    if (f & RIGHT_STICK) {
      b2 |= 0x08U;
    }
    if (f & HOME) {
      b2 |= 0x10U;
    }
    if (f & MISC_BUTTON) {
      b2 |= 0x20U;
    }
    out[2] = b2;

    // Byte 3: Hat switch (0..7 clockwise from North, 8 = neutral).
    out[3] = ps_hat(f);

    // Bytes 4..11: 4x uint16 LE sticks (standard HID Y is +down, inverted from Moonlight +up).
    write_le16(&out[4], s16_to_u16_axis(s.lsX));
    write_le16(&out[6], s16_to_u16_axis_inverted(s.lsY));
    write_le16(&out[8], s16_to_u16_axis(s.rsX));
    write_le16(&out[10], s16_to_u16_axis_inverted(s.rsY));
    return 12;
  }

  std::size_t encode_switch_pro_full_report(const report_state_t &state, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept {
    out.fill(0);
    const auto &s = state.buttons;
    const std::uint32_t f = s.buttonFlags;

    out[0] = 0x30;
    out[1] = state.sequence;

    // Battery high nibble: 0..8 (step 2) + bit 4 charging flag; low nibble 0 = Pro Controller USB.
    std::uint8_t bat = 0x80U;
    if (state.battery_percentage != LI_BATTERY_PERCENTAGE_UNKNOWN) {
      const std::uint8_t level = static_cast<std::uint8_t>(std::min<int>((state.battery_percentage + 12) / 25, 4) * 2);
      bat = static_cast<std::uint8_t>(level << 4);
    }
    if (state.battery_state == LI_BATTERY_STATE_CHARGING || state.battery_state == LI_BATTERY_STATE_FULL) {
      bat |= 0x10U;
    }
    out[2] = bat;

    // Byte 3: Right buttons (Y=0, X=1, B=2, A=3, R=6, ZR=7). Preserve Nintendo label order from Moonlight flags.
    std::uint8_t rbtn = 0;
    if (f & Y) {
      rbtn |= 0x01U;
    }
    if (f & X) {
      rbtn |= 0x02U;
    }
    if (f & B) {
      rbtn |= 0x04U;
    }
    if (f & A) {
      rbtn |= 0x08U;
    }
    if (f & RIGHT_BUTTON) {
      rbtn |= 0x40U;
    }
    if (s.rt > 16) {
      rbtn |= 0x80U;
    }
    out[3] = rbtn;

    // Byte 4: Shared buttons (Minus=0, Plus=1, RStick=2, LStick=3, Home=4, Capture=5).
    std::uint8_t sbtn = 0;
    if (f & BACK) {
      sbtn |= 0x01U;
    }
    if (f & START) {
      sbtn |= 0x02U;
    }
    if (f & RIGHT_STICK) {
      sbtn |= 0x04U;
    }
    if (f & LEFT_STICK) {
      sbtn |= 0x08U;
    }
    if (f & HOME) {
      sbtn |= 0x10U;
    }
    if (f & MISC_BUTTON) {
      sbtn |= 0x20U;
    }
    out[4] = sbtn;

    // Byte 5: Left buttons (Down=0, Up=1, Right=2, Left=3, L=6, ZL=7).
    std::uint8_t lbtn = 0;
    if (f & DPAD_DOWN) {
      lbtn |= 0x01U;
    }
    if (f & DPAD_UP) {
      lbtn |= 0x02U;
    }
    if (f & DPAD_RIGHT) {
      lbtn |= 0x04U;
    }
    if (f & DPAD_LEFT) {
      lbtn |= 0x08U;
    }
    if (f & LEFT_BUTTON) {
      lbtn |= 0x40U;
    }
    if (s.lt > 16) {
      lbtn |= 0x80U;
    }
    out[5] = lbtn;

    // Switch Pro sticks are +up on Y, matching Moonlight's convention.
    pack_switch_stick(&out[6], s16_to_u12_axis(s.lsX), s16_to_u12_axis(s.lsY));
    pack_switch_stick(&out[9], s16_to_u12_axis(s.rsX), s16_to_u12_axis(s.rsY));
    out[12] = 0x80;  // Vibrator ready indicator.

    // Populate 3 identical IMU frames (offset 13, 25, 37) for 6-axis motion consumers.
    for (std::size_t frame = 0; frame < 3; ++frame) {
      std::uint8_t *imu = &out[13 + frame * 12];
      write_le16(&imu[0], static_cast<std::uint16_t>(state.accel_x));
      write_le16(&imu[2], static_cast<std::uint16_t>(state.accel_y));
      write_le16(&imu[4], static_cast<std::uint16_t>(state.accel_z));
      write_le16(&imu[6], static_cast<std::uint16_t>(state.gyro_x));
      write_le16(&imu[8], static_cast<std::uint16_t>(state.gyro_y));
      write_le16(&imu[10], static_cast<std::uint16_t>(state.gyro_z));
    }

    return 64;
  }

  std::size_t encode_switch_pro_input(const report_state_t &state, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept {
    if (!state.switch_full_mode) {
      return encode_switch_pro_simple_report(state, out);
    }
    return encode_switch_pro_full_report(state, out);
  }

  std::size_t encode_input_report(profile_e profile, const report_state_t &state, std::array<std::uint8_t, MAX_REPORT_BYTES> &out) noexcept {
    switch (profile) {
      case profile_e::xbox_one:
        return encode_xbox_one_input(state, out);
      case profile_e::ds4:
        return encode_ds4_input(state, out);
      case profile_e::dualsense:
        return encode_dualsense_input(state, out);
      case profile_e::switch_pro:
        return encode_switch_pro_input(state, out);
      default:
        return 0;
    }
  }

  std::vector<feature_report_t> build_default_feature_reports(
    profile_e profile,
    const std::array<std::uint8_t, MAC_BYTES> &mac
  ) {
    std::vector<feature_report_t> reports;

    if (profile == profile_e::ds4) {
      // Feature 0x02: Identity IMU calibration (37 bytes).
      feature_report_t cal {.report_id = 0x02, .data = std::vector<std::uint8_t>(37, 0)};
      cal.data[0] = 0x02;
      write_le16(&cal.data[7], 0x2000);   // gyro pitch+
      write_le16(&cal.data[9], 0xE000);   // gyro pitch-
      write_le16(&cal.data[11], 0x2000);  // gyro yaw+
      write_le16(&cal.data[13], 0xE000);  // gyro yaw-
      write_le16(&cal.data[15], 0x2000);  // gyro roll+
      write_le16(&cal.data[17], 0xE000);  // gyro roll-
      write_le16(&cal.data[19], 0x0258);  // speed+ (600 dps)
      write_le16(&cal.data[21], 0x0258);  // speed-
      write_le16(&cal.data[23], 0x2000);  // accel x+
      write_le16(&cal.data[25], 0xE000);  // accel x-
      write_le16(&cal.data[27], 0x2000);  // accel y+
      write_le16(&cal.data[29], 0xE000);  // accel y-
      write_le16(&cal.data[31], 0x2000);  // accel z+
      write_le16(&cal.data[33], 0xE000);  // accel z-
      reports.push_back(std::move(cal));

      // Feature 0x03: Capabilities/info (48 bytes).
      feature_report_t info {.report_id = 0x03, .data = std::vector<std::uint8_t>(48, 0)};
      info.data[0] = 0x03;
      info.data[1] = 0x21;
      info.data[2] = 0x27;
      info.data[3] = 0x04;
      info.data[4] = 0x02;
      reports.push_back(std::move(info));

      // Feature 0x12: Controller MAC address (16 bytes, reversed byte order per DS4 convention).
      feature_report_t pairing {.report_id = 0x12, .data = std::vector<std::uint8_t>(16, 0)};
      pairing.data[0] = 0x12;
      for (std::size_t i = 0; i < MAC_BYTES; ++i) {
        pairing.data[1 + i] = mac[MAC_BYTES - 1 - i];
      }
      reports.push_back(std::move(pairing));

      // Feature 0xA3: Firmware info (49 bytes).
      feature_report_t fw {.report_id = 0xA3, .data = std::vector<std::uint8_t>(49, 0)};
      fw.data[0] = 0xA3;
      fw.data[35] = 0x01;
      fw.data[41] = 0x01;
      reports.push_back(std::move(fw));
    } else if (profile == profile_e::dualsense) {
      // Feature 0x05: Identity IMU calibration (41 bytes).
      feature_report_t cal {.report_id = 0x05, .data = std::vector<std::uint8_t>(41, 0)};
      cal.data[0] = 0x05;
      write_le16(&cal.data[7], 0x2000);
      write_le16(&cal.data[9], 0xE000);
      write_le16(&cal.data[11], 0x2000);
      write_le16(&cal.data[13], 0xE000);
      write_le16(&cal.data[15], 0x2000);
      write_le16(&cal.data[17], 0xE000);
      write_le16(&cal.data[19], 0x0258);
      write_le16(&cal.data[21], 0x0258);
      write_le16(&cal.data[23], 0x2000);
      write_le16(&cal.data[25], 0xE000);
      write_le16(&cal.data[27], 0x2000);
      write_le16(&cal.data[29], 0xE000);
      write_le16(&cal.data[31], 0x2000);
      write_le16(&cal.data[33], 0xE000);
      reports.push_back(std::move(cal));

      // Feature 0x09: Pairing info / MAC (20 bytes, reversed byte order per DualSense convention).
      feature_report_t pairing {.report_id = 0x09, .data = std::vector<std::uint8_t>(20, 0)};
      pairing.data[0] = 0x09;
      for (std::size_t i = 0; i < MAC_BYTES; ++i) {
        pairing.data[1 + i] = mac[MAC_BYTES - 1 - i];
      }
      reports.push_back(std::move(pairing));

      // Feature 0x20: Firmware version info (64 bytes, standard DualSense USB layout).
      // Populate ASCII build date/time, hw_info, main/sub firmware versions, and
      // update_version 0x0520 (>= 0x0390) so SDL/Steam and native libScePad titles
      // recognize the virtual DualSense with full enhanced rumble & adaptive triggers.
      feature_report_t fw {.report_id = 0x20, .data = std::vector<std::uint8_t>(64, 0)};
      fw.data[0] = 0x20;
      static constexpr char kBuildDate[11] = {'O', 'c', 't', ' ', '2', '8', ' ', '2', '0', '2', '4'};
      static constexpr char kBuildTime[8] = {'1', '2', ':', '0', '0', ':', '0', '0'};
      std::memcpy(&fw.data[1], kBuildDate, sizeof(kBuildDate));
      std::memcpy(&fw.data[12], kBuildTime, sizeof(kBuildTime));
      write_le16(&fw.data[20], 0x0001U);       // fw_type
      write_le16(&fw.data[22], 0x0004U);       // sw_series
      write_le32(&fw.data[24], 0x00000400U);   // hw_info (BDM-020/030 DualSense)
      write_le32(&fw.data[28], 0x00050000U);   // main_fw_version
      write_le16(&fw.data[44], 0x0520U);       // update_version (>= 0x0390)
      write_le32(&fw.data[48], 0x00010000U);   // sbl_fw_version
      write_le32(&fw.data[52], 0x00010000U);   // venom_fw_version
      write_le32(&fw.data[56], 0x00010000U);   // spider_dsp_fw_version
      reports.push_back(std::move(fw));
    }

    return reports;
  }

  feedback_event_t decode_output_report(
    profile_e profile,
    std::uint8_t report_id,
    std::span<const std::uint8_t> data,
    report_state_t &state
  ) {
    feedback_event_t evt;
    const auto buf = normalize_output_report(report_id, data);

    switch (profile) {
      case profile_e::xbox_one:
        // Report 0x03: [0]=ID, [1]=actuators, [2]=lt_imp, [3]=rt_imp, [4]=left_heavy, [5]=right_light, [6..8]=timing
        // HID descriptor defines Magnitude logical range 0..100 (0x00..0x64).
        if (buf[0] == 0x03 && buf.size() >= 6) {
          const std::uint8_t mask = buf[1];
          const std::uint8_t left = (mask & 0x02U) ? buf[4] : 0;
          const std::uint8_t right = (mask & 0x01U) ? buf[5] : 0;
          evt.has_rumble = true;
          evt.low_freq_rumble = scale_rumble_u100_to_u16(left);
          evt.high_freq_rumble = scale_rumble_u100_to_u16(right);
        }
        break;

      case profile_e::ds4:
        // Report 0x05: [0]=ID, [1]=valid0, [2]=valid1, [3]=rsv, [4]=right, [5]=left, [6]=r, [7]=g, [8]=b
        if (buf[0] == 0x05 && buf.size() >= 9) {
          const std::uint8_t valid0 = buf[1];
          if (valid0 & 0x01U) {
            evt.has_rumble = true;
            evt.high_freq_rumble = scale_rumble_u8_to_u16(buf[4]);
            evt.low_freq_rumble = scale_rumble_u8_to_u16(buf[5]);
          }
          if (valid0 & 0x02U) {
            evt.has_rgb_led = true;
            evt.led_r = buf[6];
            evt.led_g = buf[7];
            evt.led_b = buf[8];
          }
        }
        break;

      case profile_e::dualsense: {
        // USB Report 0x02: DS5EffectsState_t starts at buf[1].
        // BT Report 0x31:  DS5EffectsState_t starts at buf[3].
        std::size_t eff_offset = 0;
        if (buf[0] == 0x02 && buf.size() >= 5) {
          eff_offset = 1;
        } else if (buf[0] == 0x31 && buf.size() >= 7) {
          eff_offset = 3;
        } else {
          break;
        }

        const auto eff = std::span<const std::uint8_t>(buf).subspan(eff_offset);
        const std::uint8_t valid0 = eff[0];  // ucEnableBits1
        const std::uint8_t valid1 = eff[1];  // ucEnableBits2
        const std::uint8_t right = eff[2];  // ucRumbleRight
        const std::uint8_t left = eff[3];  // ucRumbleLeft
        const std::uint8_t valid2 = eff.size() >= 39 ? eff[38] : 0;  // ucEnableBits3 (buf[39] USB, buf[41] BT)

        if ((valid0 & 0x01U) != 0 || (valid2 & 0x04U) != 0) {
          evt.has_rumble = true;
          evt.high_freq_rumble = scale_rumble_u8_to_u16(right);
          evt.low_freq_rumble = scale_rumble_u8_to_u16(left);
        } else if ((valid0 & ~0x02U) == 0 && valid1 == 0) {
          // Explicit rumble-off / haptics-reset packet (e.g. SDL RumbleJoystick(0, 0) or k_EDS5EffectRumbleStart).
          evt.has_rumble = true;
          evt.high_freq_rumble = 0;
          evt.low_freq_rumble = 0;
        }

        // Phase 2 adaptive trigger effect extraction (zero ABI changes required).
        if ((valid0 & 0x04U) && eff.size() >= 21) {
          evt.has_right_trigger_effect = true;
          std::memcpy(evt.right_trigger_effect.data(), &eff[10], TRIGGER_EFFECT_BYTES);
        }
        if ((valid0 & 0x08U) && eff.size() >= 32) {
          evt.has_left_trigger_effect = true;
          std::memcpy(evt.left_trigger_effect.data(), &eff[21], TRIGGER_EFFECT_BYTES);
        }
        if ((valid1 & 0x10U) && eff.size() >= 44) {
          evt.has_player_led = true;
          evt.player_led = static_cast<std::uint8_t>(eff[43] & 0x1FU);
        }
        if ((valid1 & 0x04U) && eff.size() >= 47) {
          evt.has_rgb_led = true;
          evt.led_r = eff[44];
          evt.led_g = eff[45];
          evt.led_b = eff[46];
        }
        break;
      }

      case profile_e::switch_pro:
        // Report 0x01 (subcommand + rumble) or 0x10 (rumble-only): [2..5]=left bank, [6..9]=right bank.
        if ((buf[0] == 0x01 || buf[0] == 0x10) && buf.size() >= 10) {
          evt.has_rumble = true;
          evt.low_freq_rumble = decode_switch_rumble_bank(&buf[2]);
          evt.high_freq_rumble = decode_switch_rumble_bank(&buf[6]);
        }
        if (buf[0] == 0x01 && buf.size() >= 11) {
          const std::uint8_t subcmd = buf[10];
          const auto args = std::span<const std::uint8_t>(buf).subspan(11);
          evt.has_switch_reply = true;
          evt.switch_reply = build_switch_pro_reply(subcmd, args, state);
          if (subcmd == 0x30) {
            evt.has_player_led = true;
            evt.player_led = state.switch_player_leds;
          }
        } else if (buf[0] == 0x80 && buf.size() >= 2) {
          auto usb_reply = build_switch_pro_usb_reply(buf[1], state);
          if (!usb_reply.empty()) {
            evt.has_switch_reply = true;
            evt.switch_reply = std::move(usb_reply);
          }
        }
        break;

      default:
        break;
    }

    return evt;
  }

  std::vector<supported_gamepad_t> supported_gamepads(bool slhid_available, bool vigem_available) {
    if (slhid_available) {
      return {
        {"auto", true, ""},
        {"x360", true, ""},
        {"xone", true, ""},
        {"xseries", true, ""},
        {"ds4", true, ""},
        {"ds5", true, ""},
        {"switch", true, ""},
      };
    }

    const auto reason = vigem_available ? "" : "gamepads.vigembus-not-available";
    return {
      {"auto", vigem_available, reason},
      {"x360", vigem_available, reason},
      {"ds4", vigem_available, reason},
    };
  }

}  // namespace platf::windows::slhid
