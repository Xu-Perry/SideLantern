/**
 * @file src/video_idr_policy.h
 * @brief Cross-platform WAN/overlay mid-stream recovery IDR frame-size budget, QP floor, and anti-storm policy.
 */
#pragma once

// standard includes
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>

namespace video {

  /**
   * @brief Minimum encoded payload budget in bytes for a WAN/overlay recovery IDR (24 KiB).
   */
  inline constexpr std::uint32_t MIN_RECOVERY_IDR_BYTES = 24U * 1024U;

  /**
   * @brief Maximum encoded payload budget in bytes for a WAN/overlay recovery IDR (128 KiB).
   */
  inline constexpr std::uint32_t MAX_RECOVERY_IDR_BYTES = 128U * 1024U;

  /**
   * @brief Target wire burst window for one recovery IDR expressed in steady-state frame intervals.
   */
  inline constexpr double RECOVERY_IDR_BURST_FRAME_MULTIPLIER = 3.0;

  /**
   * @brief Fraction of wire budget available to raw video payload after ~20% FEC and UDP/WireGuard framing.
   */
  inline constexpr double RECOVERY_IDR_WIRE_EFFICIENCY = 0.78;

  /**
   * @brief Fraction of steady-state bitrate used for single-frame rate-control tightening during recovery IDRs.
   */
  inline constexpr double RECOVERY_IDR_BITRATE_FRACTION = 0.30;

  /**
   * @brief Minimum temporary single-frame recovery bitrate target in kbps when bitrate >= 1500 kbps.
   */
  inline constexpr int MIN_RECOVERY_IDR_BITRATE_KBPS = 1500;

  /**
   * @brief Maximum temporary single-frame recovery bitrate target in kbps on high-bitrate WAN links.
   */
  inline constexpr int MAX_RECOVERY_IDR_BITRATE_KBPS = 25000;

  /**
   * @brief Video codec families supported by the recovery IDR policy.
   */
  enum class recovery_idr_codec_e : int {
    h264 = 0,  ///< H.264 / AVC (QP range 0-51).
    hevc = 1,  ///< HEVC / H.265 (QP range 0-51).
    av1 = 2,  ///< AV1 (Q-index range 0-255).
  };

  /**
   * @brief Convert `video::config_t::videoFormat` into a `recovery_idr_codec_e`.
   *
   * @param video_format Encoded format identifier (`0 = H.264`, `1 = HEVC`, `2 = AV1`).
   * @return Matching codec enum value, defaulting to `h264` for unknown values.
   */
  constexpr recovery_idr_codec_e recovery_idr_codec_from_video_format(int video_format) {
    switch (video_format) {
      case 1:
        return recovery_idr_codec_e::hevc;
      case 2:
        return recovery_idr_codec_e::av1;
      default:
        return recovery_idr_codec_e::h264;
    }
  }

  /**
   * @brief Bounded per-frame rate-control and QP limits applied strictly to one WAN/overlay recovery IDR.
   */
  struct recovery_idr_policy_t {
    bool active = false;  ///< True only for WAN/overlay mid-stream packet-loss recovery IDRs.
    std::uint32_t max_frame_bytes = 0;  ///< Target maximum encoded frame budget in bytes (`0` when inactive).
    std::uint32_t min_intra_qp = 0;  ///< Minimum intra QP (H.264/HEVC 0-51) or Q-index (AV1 0-255) (`0` when inactive).
    int recovery_bitrate_kbps = 0;  ///< Temporary single-frame rate-control bitrate cap in kbps (`0` when inactive).
  };

  /**
   * @brief Compute bounded recovery IDR size budget, intra QP floor, and single-frame rate cap.
   *
   * Policy derivation:
   * - Active **only** when `is_wan_or_overlay && is_recovery_idr && bitrate_kbps > 0`. Direct LAN
   *   sessions, initial startup IDRs, manual mode/display switches, and steady-state P-frames always
   *   receive an inactive policy (`active == false`) with zero quality or size restrictions.
   * - Byte budget: `avg_frame_bytes = (bitrate_kbps * 1000 / 8) / clamp(fps, 15, 240)`.
   *   Multiplying by `RECOVERY_IDR_BURST_FRAME_MULTIPLIER (3.0)` and `RECOVERY_IDR_WIRE_EFFICIENCY (0.78)`
   *   keeps one recovery IDR + ~20% FEC + WireGuard/UDP overhead within a ~3-frame ISP/5G burst window
   *   (rather than spiking to 10-30 frame times), clamped to `[24 KiB, 128 KiB]`.
   * - Intra QP floor: log2-interpolated smoothly from 5 Mbps to 60 Mbps (H.264 `36 -> 26`, HEVC `37 -> 27`,
   *   AV1 Q-index `175 -> 115`) so low/mid WAN recovery keyframes stay compact while high-bitrate WAN links
   *   relax naturally.
   * - Storm escalation: when `consecutive_recovery_idrs >= 2` (repeated losses within the storm window),
   *   tightens the byte/bitrate budget by 20% and raises the intra QP floor (`+2` H.264/HEVC, `+10` AV1)
   *   to break cascading IDR-storm loops.
   *
   * @param is_wan_or_overlay True when the session traverses WAN, an encrypted overlay, or an overlay loopback proxy.
   * @param bitrate_kbps Current effective video encoder bitrate in kbps (after ABR and host clamping).
   * @param fps Active stream frame rate in frames per second.
   * @param codec Active video codec family.
   * @param is_recovery_idr True strictly for mid-stream packet-loss recovery IDRs.
   * @param consecutive_recovery_idrs Count of recent recovery IDRs emitted within the storm window (`0` for first).
   * @return Computed recovery IDR policy (`active == false` when no restriction applies).
   */
  inline recovery_idr_policy_t compute_recovery_idr_policy(
    bool is_wan_or_overlay,
    int bitrate_kbps,
    int fps,
    recovery_idr_codec_e codec,
    bool is_recovery_idr,
    int consecutive_recovery_idrs = 0
  ) {
    if (!is_wan_or_overlay || !is_recovery_idr || bitrate_kbps <= 0) {
      return {};
    }

    const bool storm_escalated = consecutive_recovery_idrs >= 2;
    const int safe_fps = std::clamp(fps > 0 ? fps : 60, 15, 240);

    const double avg_frame_bytes =
      (static_cast<double>(bitrate_kbps) * 1000.0) / (8.0 * static_cast<double>(safe_fps));
    double raw_max_bytes =
      avg_frame_bytes * RECOVERY_IDR_BURST_FRAME_MULTIPLIER * RECOVERY_IDR_WIRE_EFFICIENCY;
    if (storm_escalated) {
      raw_max_bytes *= 0.80;
    }
    const auto clamped_bytes = static_cast<std::uint32_t>(
      std::clamp(
        std::llround(raw_max_bytes),
        static_cast<long long>(MIN_RECOVERY_IDR_BYTES),
        static_cast<long long>(MAX_RECOVERY_IDR_BYTES)
      )
    );

    constexpr double BITRATE_LOW_KBPS = 5000.0;
    constexpr double BITRATE_HIGH_KBPS = 60000.0;
    const double clamped_kbps = std::clamp(static_cast<double>(bitrate_kbps), BITRATE_LOW_KBPS, BITRATE_HIGH_KBPS);
    const double t = std::log2(clamped_kbps / BITRATE_LOW_KBPS) / std::log2(BITRATE_HIGH_KBPS / BITRATE_LOW_KBPS);

    double qp_low = 36.0;
    double qp_high = 26.0;
    long long qp_storm_boost = 2;
    long long qp_max = 42;
    switch (codec) {
      case recovery_idr_codec_e::h264:
        qp_low = 36.0;
        qp_high = 26.0;
        qp_storm_boost = 2;
        qp_max = 42;
        break;
      case recovery_idr_codec_e::hevc:
        qp_low = 37.0;
        qp_high = 27.0;
        qp_storm_boost = 2;
        qp_max = 43;
        break;
      case recovery_idr_codec_e::av1:
        qp_low = 175.0;
        qp_high = 115.0;
        qp_storm_boost = 10;
        qp_max = 205;
        break;
    }
    long long qp_val = std::llround(qp_low + (qp_high - qp_low) * t);
    if (storm_escalated) {
      qp_val += qp_storm_boost;
    }
    const auto min_intra_qp = static_cast<std::uint32_t>(std::clamp(qp_val, 0LL, qp_max));

    double scaled_bitrate = static_cast<double>(bitrate_kbps) * RECOVERY_IDR_BITRATE_FRACTION;
    if (storm_escalated) {
      scaled_bitrate *= 0.80;
    }
    const int clamped_scaled = std::clamp(
      static_cast<int>(std::llround(scaled_bitrate)),
      MIN_RECOVERY_IDR_BITRATE_KBPS,
      MAX_RECOVERY_IDR_BITRATE_KBPS
    );
    const int recovery_bitrate_kbps = (std::max) (1, (std::min) (bitrate_kbps, clamped_scaled));

    return recovery_idr_policy_t {
      .active = true,
      .max_frame_bytes = clamped_bytes,
      .min_intra_qp = min_intra_qp,
      .recovery_bitrate_kbps = recovery_bitrate_kbps,
    };
  }

  /**
   * @brief Anti-storm cooldown and consecutive-recovery tracker for WAN/overlay mid-stream IDRs.
   *
   * Prevents back-to-back duplicate recovery IDR requests within one cooldown window from saturating
   * constrained WAN/overlay uplinks while ensuring genuine subsequent loss always recovers promptly.
   * Direct LAN sessions are never throttled.
   */
  class recovery_idr_guard_t {
  public:
    using clock_t = std::chrono::steady_clock;  ///< Monotonic clock used for cooldown and storm windows.
    using time_point = clock_t::time_point;  ///< Timestamp type accepted by guard methods.

    static constexpr auto DEFAULT_COOLDOWN = std::chrono::milliseconds(200);  ///< Minimum spacing between WAN recovery IDRs.
    static constexpr auto STORM_WINDOW = std::chrono::milliseconds(2000);  ///< Window during which repeated recovery IDRs escalate protection.

    /**
     * @brief Construct a recovery IDR guard with the specified inter-IDR cooldown.
     *
     * @param cooldown Minimum time between consecutive WAN/overlay recovery IDRs.
     */
    explicit recovery_idr_guard_t(std::chrono::milliseconds cooldown = DEFAULT_COOLDOWN):
        cooldown_ {cooldown} {
    }

    /**
     * @brief Report whether a mid-stream recovery IDR request should be emitted now.
     *
     * @param is_wan_or_overlay True for WAN/overlay sessions; false for direct LAN (always allowed).
     * @param now Current monotonic timestamp.
     * @return True to emit the recovery IDR now; false to suppress a duplicate request inside the cooldown window.
     */
    [[nodiscard]] bool should_allow_recovery_idr(bool is_wan_or_overlay, time_point now = clock_t::now()) const {
      if (!is_wan_or_overlay || !last_emitted_time_) {
        return true;
      }
      if (now < *last_emitted_time_) {
        return true;
      }
      return (now - *last_emitted_time_) >= cooldown_;
    }

    /**
     * @brief Evaluate a recovery IDR request, coalescing and deferring it when inside the WAN cooldown window.
     *
     * When the cooldown allows immediate emission (or the session is direct LAN), clears any pending
     * deferred flag and returns `true`. When inside the WAN/overlay cooldown window, records
     * `deferred_pending_ = true` instead of dropping the request so one coalesced recovery IDR fires
     * automatically once the cooldown expires.
     *
     * @param is_wan_or_overlay True for WAN/overlay sessions; false for direct LAN (always allowed).
     * @param now Current monotonic timestamp.
     * @return True to emit the recovery IDR now; false when coalesced into a deferred request.
     */
    [[nodiscard]] bool request_recovery_idr(bool is_wan_or_overlay, time_point now = clock_t::now()) {
      if (should_allow_recovery_idr(is_wan_or_overlay, now)) {
        deferred_pending_ = false;
        return true;
      }
      deferred_pending_ = true;
      return false;
    }

    /**
     * @brief Report whether a coalesced recovery IDR request is currently deferred waiting for cooldown expiry.
     *
     * @return True when a deferred recovery IDR is pending.
     */
    [[nodiscard]] bool has_deferred() const {
      return deferred_pending_;
    }

    /**
     * @brief Return the remaining cooldown time before a deferred recovery IDR may fire.
     *
     * Rounds sub-millisecond remainders up to at least `1ms` so callers bounding a timed wait
     * do not busy-spin right before cooldown expiry.
     *
     * @param now Current monotonic timestamp.
     * @return Remaining cooldown duration, or `0ms` when no cooldown is active or it has elapsed.
     */
    [[nodiscard]] std::chrono::milliseconds remaining_cooldown(time_point now = clock_t::now()) const {
      if (!last_emitted_time_ || now < *last_emitted_time_) {
        return std::chrono::milliseconds::zero();
      }
      const auto elapsed = now - *last_emitted_time_;
      if (elapsed >= cooldown_) {
        return std::chrono::milliseconds::zero();
      }
      return std::chrono::ceil<std::chrono::milliseconds>(cooldown_ - elapsed);
    }

    /**
     * @brief Consume a pending deferred recovery IDR if the cooldown window has elapsed.
     *
     * @param now Current monotonic timestamp.
     * @return True when a deferred recovery IDR was pending and is now ready to emit.
     */
    [[nodiscard]] bool consume_deferred_if_ready(time_point now = clock_t::now()) {
      if (!deferred_pending_ || !should_allow_recovery_idr(true, now)) {
        return false;
      }
      deferred_pending_ = false;
      return true;
    }

    /**
     * @brief Clear any pending deferred recovery IDR (for example when a full IDR is scheduled or encoder rebuilds).
     */
    void clear_deferred() {
      deferred_pending_ = false;
    }

    /**
     * @brief Return the number of consecutive recovery IDRs emitted within the active storm window.
     *
     * @param now Current monotonic timestamp.
     * @return Active consecutive recovery IDR count (`0` when outside the storm window).
     */
    [[nodiscard]] int consecutive_count(time_point now = clock_t::now()) const {
      if (!last_emitted_time_ || now < *last_emitted_time_ || (now - *last_emitted_time_) > STORM_WINDOW) {
        return 0;
      }
      return consecutive_recovery_idrs_;
    }

    /**
     * @brief Record that a mid-stream recovery IDR was actually encoded and emitted.
     *
     * @param now Monotonic timestamp when the recovery IDR was emitted.
     */
    void record_recovery_idr_emitted(time_point now = clock_t::now()) {
      if (last_emitted_time_ && now >= *last_emitted_time_ && (now - *last_emitted_time_) <= STORM_WINDOW) {
        ++consecutive_recovery_idrs_;
      } else {
        consecutive_recovery_idrs_ = 1;
      }
      last_emitted_time_ = now;
      deferred_pending_ = false;
    }

    /**
     * @brief Reset cooldown, deferred request, and storm-escalation history (for example after an encoder rebuild).
     */
    void reset() {
      last_emitted_time_.reset();
      consecutive_recovery_idrs_ = 0;
      deferred_pending_ = false;
    }

  private:
    std::chrono::milliseconds cooldown_ {DEFAULT_COOLDOWN};  ///< Cooldown interval between WAN/overlay recovery IDRs.
    std::optional<time_point> last_emitted_time_;  ///< Timestamp of the most recently emitted recovery IDR.
    int consecutive_recovery_idrs_ = 0;  ///< Count of recovery IDRs emitted within `STORM_WINDOW`.
    bool deferred_pending_ = false;  ///< True when one or more recovery IDR requests arrived during cooldown and are deferred.
  };

}  // namespace video
