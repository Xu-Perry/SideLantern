/**
 * @file src/platform/macos/vt_encoder.h
 * @brief Declarations for the native VideoToolbox encoder on macOS.
 */
#pragma once

// standard includes
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

// platform includes
#include <CoreMedia/CoreMedia.h>

// local includes
#include "src/platform/common.h"

namespace platf::vt {
  /**
   * @brief Callback that configures the capture output resolution and frame rate.
   */
  using capture_config_fn_t = std::function<void(int width, int height, int frame_rate)>;

  /**
   * @brief Callback that selects the capture pixel format.
   */
  using pixel_format_fn_t = std::function<void(int pixel_format)>;

  /**
   * @brief Decide whether to request low-latency rate control before standard rate control.
   *
   * A session without low-latency rate control is always tried next, so encoders that reject
   * it still get a session. FFmpeg only enabled it for HEVC on Apple silicon, so HEVC on Intel
   * goes straight to standard rate control.
   *
   * @param codec CoreMedia codec type of the session.
   * @param arm64 Whether the host is Apple silicon.
   * @return True when low-latency rate control should be tried first.
   */
  bool try_low_latency(CMVideoCodecType codec, bool arm64);

  inline constexpr uint64_t HEVC_LOW_LATENCY_MAX_PIXEL_RATE = 3840ULL * 2160ULL * 60ULL;  ///< Maximum HEVC pixel rate (4K60) that starts with VideoToolbox low-latency rate control.

  /**
   * @brief Decide whether a VideoToolbox stream should attempt low-latency rate control initially.
   *
   * On Apple silicon, `EnableLowLatencyRateControl` routes HEVC to `hevc.rtvc`, which rejects
   * `PrioritizeEncodingSpeedOverQuality` and caps throughput below 4K120. Skipping it above
   * 4K60 lets high-pixel-rate HEVC sessions start directly on standard rate control (`ave.hevc`)
   * with speed priority enabled instead of dropping frames during startup fallback.
   *
   * Non-positive dimensions or frame rates leave the existing low-latency default unchanged.
   * Division-based comparison avoids `uint64_t` overflow for arbitrarily large positive inputs.
   *
   * @param width Encoded width in pixels.
   * @param height Encoded height in pixels.
   * @param fps Negotiated stream frame rate.
   * @param is_hevc True when the session encodes HEVC.
   * @return True when low-latency rate control should be tried initially.
   */
  constexpr bool should_try_low_latency_rc(int width, int height, int fps, bool is_hevc) noexcept {
    if (!is_hevc || width <= 0 || height <= 0 || fps <= 0) {
      return true;
    }
    const auto w = static_cast<uint64_t>(width);
    const auto h = static_cast<uint64_t>(height);
    const auto f = static_cast<uint64_t>(fps);
    if (w > HEVC_LOW_LATENCY_MAX_PIXEL_RATE / h) {
      return false;
    }
    return (w * h) <= (HEVC_LOW_LATENCY_MAX_PIXEL_RATE / f);
  }

  /**
   * @brief Map the `vt_coder` setting to an H.264 entropy mode.
   *
   * @param coder Value of `config::video.vt.vt_coder` (1 = CABAC, 2 = CAVLC, anything else = auto).
   * @return Entropy mode to set, or null to leave the encoder default.
   */
  CFStringRef h264_entropy_mode(int coder);

  /**
   * @brief Convert one encoded sample buffer from AVCC framing to an Annex-B elementary stream.
   *
   * On IDR frames the parameter sets held out-of-band in the format description are emitted
   * first (H.264: SPS, PPS; HEVC: VPS, SPS, PPS), because Moonlight identifies IDR frames by
   * the leading parameter-set NAL and decodes each packet as a self-contained frame.
   *
   * @param sample_buffer Encoded sample buffer delivered by the compression session.
   * @param idr Whether the sample buffer holds a sync (IDR) frame.
   * @param out Vector that receives the Annex-B bytes; left unchanged when conversion fails.
   * @return True when the complete frame was converted.
   */
  bool append_annexb(CMSampleBufferRef sample_buffer, bool idr, std::vector<uint8_t> &out);

  /**
   * @brief Compute the frame rate to declare to a VideoToolbox compression session.
   *
   * Low-latency H.264 sessions drop every frame when the declared rate exceeds what H.264
   * level 5.2 (the highest level the hardware encoder offers) allows at the session's
   * resolution, so H.264 rates are capped at that limit. Frames are still submitted at the
   * negotiated rate; only the rate-control hint changes. Other codecs are not capped.
   *
   * @param codec CoreMedia codec type of the session.
   * @param width Encoded width in pixels.
   * @param height Encoded height in pixels.
   * @param framerate Negotiated stream frame rate.
   * @return Frame rate to set as `kVTCompressionPropertyKey_ExpectedFrameRate`.
   */
  int expected_frame_rate(CMVideoCodecType codec, int width, int height, int framerate);

  /**
   * @brief Sliding-window tracker for rate-controller frame drops under low-latency mode.
   *
   * Ignores transient startup rate-controller drops during an initial warm-up window (until
   * either `STARTUP_GRACE_PERIOD` has elapsed since the first outcome or `reset(now)`, or
   * `STARTUP_WARMUP_FRAMES` non-dropped frames have been encoded), except that
   * `STARTUP_ZERO_ENCODE_FALLBACK_DROPS` consecutive drops before any frame has encoded
   * trigger an immediate fallback so callers such as `validate_config()` cannot starve.
   * After warm-up, triggers a fallback to standard rate control when drops repeat frequently
   * (at least `FALLBACK_DROP_THRESHOLD` drops within the most recent `WINDOW_SIZE` encode
   * attempts, which also covers `FALLBACK_DROP_THRESHOLD` consecutive drops).
   */
  struct low_latency_drop_tracker_t {
    using clock_t = std::chrono::steady_clock;  ///< Monotonic clock used for startup warm-up tracking.
    using time_point_t = clock_t::time_point;  ///< Timestamp type matching `clock_t`.

    static constexpr std::size_t WINDOW_SIZE = 15;  ///< Number of recent encode attempts tracked in the sliding window.
    static constexpr std::size_t FALLBACK_DROP_THRESHOLD = 3;  ///< Drops in the window required to trigger standard-rate-control fallback.
    static constexpr std::chrono::milliseconds STARTUP_GRACE_PERIOD {1500};  ///< Maximum warm-up duration before sustained drops can trigger fallback.
    static constexpr std::size_t STARTUP_WARMUP_FRAMES = 30;  ///< Number of encoded frames that end startup warm-up early.
    static constexpr std::size_t STARTUP_ZERO_ENCODE_FALLBACK_DROPS = 5;  ///< Consecutive drops with zero encoded frames that bypass warm-up so `validate_config()` can fall back to standard RC.

    /**
     * @brief Report whether startup warm-up is still active at `now`.
     *
     * @param now Timestamp to compare against the warm-up start time.
     * @return True while startup transient drops should be ignored.
     */
    [[nodiscard]] bool in_warmup(time_point_t now = clock_t::now()) const {
      if (!has_start_time) {
        return true;
      }
      return (now - start_time) < STARTUP_GRACE_PERIOD && warmup_encoded_frames < STARTUP_WARMUP_FRAMES;
    }

    /**
     * @brief Record the outcome of one encode attempt.
     *
     * @param dropped True when VideoToolbox set `kVTEncodeInfo_FrameDropped`.
     * @param now Monotonic timestamp for this outcome (injectable for deterministic tests).
     * @return True when warm-up has ended and the drop threshold has been reached, or when
     *         consecutive zero-encoded-frame startup drops hit `STARTUP_ZERO_ENCODE_FALLBACK_DROPS`.
     */
    bool record(bool dropped, time_point_t now = clock_t::now()) {
      if (!has_start_time) {
        start_time = now;
        has_start_time = true;
      }

      if (in_warmup(now)) {
        if (!dropped) {
          ++warmup_encoded_frames;
          warmup_zero_encode_drops = 0;
          return false;
        }
        if (warmup_encoded_frames == 0 && ++warmup_zero_encode_drops >= STARTUP_ZERO_ENCODE_FALLBACK_DROPS) {
          return true;
        }
        return false;
      }

      constexpr uint32_t window_mask_limit = (1u << WINDOW_SIZE) - 1u;
      window_mask = ((window_mask << 1u) | (dropped ? 1u : 0u)) & window_mask_limit;
      if (dropped) {
        ++consecutive_drops;
      } else {
        consecutive_drops = 0;
      }
      return should_fallback();
    }

    /**
     * @brief Report how many drops occurred inside the current sliding window.
     *
     * @return Number of dropped frames in the last `WINDOW_SIZE` attempts.
     */
    [[nodiscard]] std::size_t recent_drops() const {
      return static_cast<std::size_t>(std::popcount(window_mask));
    }

    /**
     * @brief Report whether the tracker has reached either fallback threshold.
     *
     * @return True when recent post-warm-up drops reach `FALLBACK_DROP_THRESHOLD` or
     *         zero-encoded-frame startup drops reach `STARTUP_ZERO_ENCODE_FALLBACK_DROPS`.
     */
    [[nodiscard]] bool should_fallback() const {
      return recent_drops() >= FALLBACK_DROP_THRESHOLD ||
             (warmup_encoded_frames == 0 && warmup_zero_encode_drops >= STARTUP_ZERO_ENCODE_FALLBACK_DROPS);
    }

    /**
     * @brief Clear all tracked drop and warm-up history.
     *
     * The warm-up timer will start lazily on the next call to `record()`.
     */
    void reset() {
      window_mask = 0;
      consecutive_drops = 0;
      warmup_encoded_frames = 0;
      warmup_zero_encode_drops = 0;
      start_time = {};
      has_start_time = false;
    }

    /**
     * @brief Clear all tracked drop history and start a fresh warm-up window at `now`.
     *
     * @param now Timestamp at which the new session's warm-up period begins.
     */
    void reset(time_point_t now) {
      window_mask = 0;
      consecutive_drops = 0;
      warmup_encoded_frames = 0;
      warmup_zero_encode_drops = 0;
      start_time = now;
      has_start_time = true;
    }

    uint32_t window_mask = 0;  ///< Bitmask of the last `WINDOW_SIZE` post-warm-up frame outcomes (1 = dropped).
    std::size_t consecutive_drops = 0;  ///< Current streak of consecutive post-warm-up dropped frames.
    std::size_t warmup_encoded_frames = 0;  ///< Non-dropped frames encoded during startup warm-up.
    std::size_t warmup_zero_encode_drops = 0;  ///< Consecutive drops observed before any frame encoded in the current session.
    time_point_t start_time {};  ///< Timestamp when the current session's warm-up window started.
    bool has_start_time = false;  ///< Whether `start_time` has been initialized for the current session.
  };

  /**
   * @brief Safe bounded GOP length for HEVC sessions using standard rate control.
   *
   * Apple silicon VideoToolbox HEVC standard rate control with `DataRateLimits` configures
   * `log2_max_pic_order_cnt_lsb_minus4 = 7` (`MaxPicOrderCntLsb = 2048`) and emits inline 1-ref
   * short-term RPS on P-frames, then erroneously references SPS RPS 0 (requiring 4 negative
   * references including POC 2045) when `slice_pic_order_cnt_lsb` wraps to 0 at frame 2048.
   * Keeping the GOP at 1800 frames (30 s at 60 fps) leaves a 248-frame safety margin below 2048.
   */
  inline constexpr int HEVC_STANDARD_MAX_KEYFRAME_INTERVAL = 1800;

  /**
   * @brief Compute the maximum keyframe interval to declare to a VideoToolbox session.
   *
   * @param codec CoreMedia codec type of the session.
   * @param low_latency Whether the session uses low-latency rate control.
   * @return Frame count to set as `kVTCompressionPropertyKey_MaxKeyFrameInterval`.
   */
  int max_key_frame_interval(CMVideoCodecType codec, bool low_latency);

  /**
   * @brief Tracks frames elapsed since the last IDR and enforces a bounded GOP backstop.
   *
   * When configured with a bounded interval (`0 < interval < INT_MAX`), requests an explicit
   * keyframe once `max_interval` frames have elapsed since the previous IDR so the stream never
   * reaches VideoToolbox's HEVC POC 2048 wrap even if `MaxKeyFrameInterval` is ignored or
   * rate-controller drops skew internal frame counting.
   */
  struct keyframe_interval_tracker_t {
    /**
     * @brief Configure the tracker for a new compression session.
     *
     * @param interval Maximum frames per GOP (`INT_MAX` or `<= 0` disables periodic forced IDRs).
     */
    void configure(int interval) {
      max_interval = (interval > 0 && interval < std::numeric_limits<int>::max()) ? interval : 0;
      frames_in_gop = 0;
    }

    /**
     * @brief Report whether the next submitted frame should force an IDR.
     *
     * @return True when a bounded interval is active and `frames_in_gop >= max_interval`.
     */
    [[nodiscard]] bool should_force_idr() const {
      return max_interval > 0 && frames_in_gop >= max_interval;
    }

    /**
     * @brief Record a successfully encoded frame.
     *
     * @param emitted_idr True when the encoded frame was a sync (IDR) frame.
     */
    void record_encoded(bool emitted_idr) {
      if (emitted_idr) {
        frames_in_gop = 1;
      } else if (frames_in_gop < std::numeric_limits<int>::max()) {
        ++frames_in_gop;
      }
    }

    /**
     * @brief Record a rate-controller frame drop.
     *
     * Conservatively advances the GOP counter once a GOP has started so dropped inputs cannot
     * push an HEVC session past its POC wrap boundary.
     */
    void record_dropped() {
      if (frames_in_gop > 0 && frames_in_gop < std::numeric_limits<int>::max()) {
        ++frames_in_gop;
      }
    }

    int max_interval = 0;  ///< Bounded GOP length in frames (`0` disables periodic forced IDRs).
    int frames_in_gop = 0;  ///< Frames elapsed in the current GOP (`1` immediately after an IDR).
  };

  /**
   * @brief Create a native VideoToolbox encode device bound to the capture display.
   *
   * @param pix_fmt Sunshine pixel format to capture and encode.
   * @param capture_config_fn Callback that configures the capture output dimensions and frame rate.
   * @param pixel_format_fn Callback that selects the capture pixel format; invoked before capture starts.
   * @param allow_low_latency Whether to attempt low-latency rate control before standard rate control.
   * @return Constructed encode device object, or null on failure.
   */
  std::unique_ptr<vt_encode_device_t> make_encode_device(pix_fmt_e pix_fmt, capture_config_fn_t capture_config_fn, const pixel_format_fn_t &pixel_format_fn, bool allow_low_latency = true);

  /**
   * @brief Report whether a native VideoToolbox encode device currently uses low-latency rate control.
   *
   * @param device Encode device created by `make_encode_device()`.
   * @return True when the device has an active session using `EnableLowLatencyRateControl`.
   */
  bool using_low_latency_rc(const vt_encode_device_t &device);
}  // namespace platf::vt
