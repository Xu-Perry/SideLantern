/**
 * @file src/nvenc/nvenc_config.h
 * @brief Declarations for NVENC encoder configuration.
 */
#pragma once

// standard includes
#include <algorithm>
#include <cstdint>
#include <limits>

// local includes
#include "src/video_idr_policy.h"

namespace nvenc {

  /**
   * @brief Enumerates supported nVENC two pass options.
   */
  enum class nvenc_two_pass {
    disabled,  ///< Single pass, the fastest and no extra vram
    quarter_resolution,  ///< Larger motion vectors being caught, faster and uses less extra vram
    full_resolution,  ///< Better overall statistics, slower and uses more extra vram
  };

  /**
   * @brief Enumerates supported nVENC split frame encoding options.
   */
  enum class nvenc_split_frame_encoding {
    disabled,  ///< Disable
    driver_decides,  ///< Let driver decide
    force_enabled,  ///< Force-enable
  };

  /**
   * @brief Enumerates high-level host encoding quality preset profiles.
   */
  enum class nvenc_quality_profile {
    auto_,  ///< Automatically tune NVENC from GPU capability tier and session bitrate.
    low_latency,  ///< Lowest encoding overhead (P1, quarter-res two-pass, AQ off, VBV+0).
    balanced,  ///< Balanced latency and compression quality (P3, quarter-res two-pass, AQ on, VBV+20).
    high_quality,  ///< High compression quality for capable GPUs (P5, full-res two-pass, AQ on, VBV+30).
  };

  /**
   * @brief Hardware capability summary queried from an NVENC session for automatic preset tiering.
   */
  struct nvenc_hardware_caps_t {
    int encoder_engines = 1;  ///< Number of NVENC hardware engines (`NV_ENC_CAPS_NUM_ENCODER_ENGINES`, default 1 on SDK < 13.0).
    bool supports_av1 = false;  ///< Whether the GPU supports AV1 hardware encoding.
    bool supports_multi_ref = false;  ///< Whether the GPU supports multiple reference frames (`NV_ENC_CAPS_SUPPORT_MULTIPLE_REF_FRAMES`).
  };

  /**
   * @brief NVENC encoder configuration.
   */
  struct nvenc_config {
    // High-level quality profile selected by encoding_quality_preset
    nvenc_quality_profile encoding_quality_preset = nvenc_quality_profile::auto_;  ///< High-level host encoding quality preset.

    // Quality preset from 1 to 7, higher is slower
    int quality_preset = 1;  ///< Quality preset.

    // Use optional preliminary pass for better motion vectors, bitrate distribution and stricter VBV(HRD), uses CUDA cores
    nvenc_two_pass two_pass = nvenc_two_pass::quarter_resolution;  ///< Two pass.

    // Percentage increase of VBV/HRD from the default single frame, allows low-latency variable bitrate
    int vbv_percentage_increase = 0;  ///< Vbv percentage increase.

    // Improves fades compression, uses CUDA cores
    bool weighted_prediction = false;  ///< Enable weighted prediction for NVENC.

    // Allocate more bitrate to flat regions since they're visually more perceptible, uses CUDA cores
    bool adaptive_quantization = false;  ///< Enable adaptive quantization for NVENC.

    // Don't use QP below certain value, limits peak image quality to save bitrate
    bool enable_min_qp = false;  ///< Enable minimum QP limits for NVENC.

    // Min QP value for H.264 when enable_min_qp is selected
    unsigned min_qp_h264 = 19;  ///< Min qp h264.

    // Min QP value for HEVC when enable_min_qp is selected
    unsigned min_qp_hevc = 23;  ///< Min qp HEVC.

    // Min QP value for AV1 when enable_min_qp is selected
    unsigned min_qp_av1 = 23;  ///< Min qp AV1.

    // Use CAVLC entropy coding in H.264 instead of CABAC, not relevant and here for historical reasons
    bool h264_cavlc = false;  ///< Use CAVLC entropy coding for H.264.

    // Add filler data to encoded frames to stay at target bitrate, mainly for testing
    bool insert_filler_data = false;  ///< Insert filler data to maintain bitrate constraints.

    // Enable split-frame encoding if the gpu has multiple NVENC hardware clusters
    nvenc_split_frame_encoding split_frame_encoding = nvenc_split_frame_encoding::driver_decides;  ///< Split frame encoding.

    // Explicit user overrides from sunshine.conf that take precedence over encoding_quality_preset
    bool quality_preset_explicit = false;  ///< Whether `nvenc_preset` was explicitly configured by the user.
    bool two_pass_explicit = false;  ///< Whether `nvenc_twopass` was explicitly configured by the user.
    bool adaptive_quantization_explicit = false;  ///< Whether `nvenc_spatial_aq` was explicitly configured by the user.
    bool vbv_percentage_increase_explicit = false;  ///< Whether `nvenc_vbv_increase` was explicitly configured by the user.
  };

  /**
   * @brief Resolve effective NVENC settings from the configured quality preset, GPU capabilities, and bitrate.
   *
   * Any parameter explicitly configured by the user in `sunshine.conf` always overrides the preset value;
   * non-explicit parameters inherit from the resolved preset.
   *
   * @param cfg Base NVENC configuration loaded from `sunshine.conf`.
   * @param caps Hardware capability summary queried from the NVENC driver.
   * @param effective_bitrate_kbps Effective session target bitrate in kbps after host ceiling clamping.
   * @return Effective NVENC configuration with preset defaults applied to non-explicit fields.
   */
  constexpr nvenc_config resolve_effective_nvenc_config(
    const nvenc_config &cfg,
    const nvenc_hardware_caps_t &caps,
    int effective_bitrate_kbps
  ) {
    int preset_quality = 1;
    nvenc_two_pass preset_two_pass = nvenc_two_pass::quarter_resolution;
    bool preset_aq = false;
    int preset_vbv = 0;

    switch (cfg.encoding_quality_preset) {
      case nvenc_quality_profile::low_latency:
        preset_quality = 1;
        preset_two_pass = nvenc_two_pass::quarter_resolution;
        preset_aq = false;
        preset_vbv = 0;
        break;
      case nvenc_quality_profile::balanced:
        preset_quality = 3;
        preset_two_pass = nvenc_two_pass::quarter_resolution;
        preset_aq = true;
        preset_vbv = 20;
        break;
      case nvenc_quality_profile::high_quality:
        preset_quality = 5;
        preset_two_pass = nvenc_two_pass::full_resolution;
        preset_aq = true;
        preset_vbv = 30;
        break;
      case nvenc_quality_profile::auto_:
      default:
        {
          const bool is_low_bitrate = effective_bitrate_kbps > 0 && effective_bitrate_kbps <= 35000;
          if (caps.encoder_engines >= 2 && caps.supports_av1) {
            if (is_low_bitrate) {
              preset_quality = 5;
              preset_two_pass = nvenc_two_pass::full_resolution;
              preset_aq = true;
              preset_vbv = 30;
            } else {
              preset_quality = 3;
              preset_two_pass = nvenc_two_pass::quarter_resolution;
              preset_aq = true;
              preset_vbv = 15;
            }
          } else if (caps.supports_av1 || caps.supports_multi_ref) {
            if (is_low_bitrate) {
              preset_quality = 3;
              preset_two_pass = nvenc_two_pass::quarter_resolution;
              preset_aq = true;
              preset_vbv = 20;
            } else {
              preset_quality = 2;
              preset_two_pass = nvenc_two_pass::quarter_resolution;
              preset_aq = false;
              preset_vbv = 0;
            }
          } else {
            preset_quality = 1;
            preset_two_pass = nvenc_two_pass::quarter_resolution;
            preset_aq = false;
            preset_vbv = 0;
          }
          break;
        }
    }

    nvenc_config resolved = cfg;
    if (!cfg.quality_preset_explicit) {
      resolved.quality_preset = preset_quality;
    }
    if (!cfg.two_pass_explicit) {
      resolved.two_pass = preset_two_pass;
    }
    if (!cfg.adaptive_quantization_explicit) {
      resolved.adaptive_quantization = preset_aq;
    }
    if (!cfg.vbv_percentage_increase_explicit) {
      resolved.vbv_percentage_increase = preset_vbv;
    }
    return resolved;
  }

  /**
   * @brief Computed NVENC rate-control bitrate and VBV buffer size in bits.
   */
  struct nvenc_rate_control_t {
    int effective_bitrate_kbps = 0;  ///< Requested bitrate clamped against host max_bitrate in kbps.
    std::uint32_t average_bitrate_bps = 0;  ///< Target average bitrate in bits per second.
    std::uint32_t vbv_buffer_size_bits = 0;  ///< Custom VBV buffer size in bits, or zero if unsupported.
  };

  /**
   * @brief Clamp a requested video bitrate in kbps against an optional host ceiling.
   *
   * @param requested_bitrate_kbps Requested encoder bitrate in kbps.
   * @param max_bitrate_kbps Optional host maximum bitrate in kbps (<= 0 disables clamping).
   * @return Effective encoder bitrate in kbps, clamped to a non-negative value.
   */
  constexpr int clamp_bitrate_kbps(int requested_bitrate_kbps, int max_bitrate_kbps) {
    const int clamped = max_bitrate_kbps > 0 ? (std::min) (requested_bitrate_kbps, max_bitrate_kbps) : requested_bitrate_kbps;
    return (std::max) (clamped, 0);
  }

  /**
   * @brief Compute NVENC average bitrate and VBV buffer size for initial setup or live reconfiguration.
   *
   * @param requested_bitrate_kbps Requested encoder bitrate in kbps.
   * @param max_bitrate_kbps Optional host maximum bitrate in kbps (<= 0 disables clamping).
   * @param framerate Target frame rate in frames per second.
   * @param vbv_percentage_increase Configured percentage increase over a single-frame VBV buffer.
   * @param custom_vbv_supported Whether the GPU supports custom VBV buffer sizing.
   * @return Computed rate-control values for NVENC.
   */
  constexpr nvenc_rate_control_t compute_rate_control(
    int requested_bitrate_kbps,
    int max_bitrate_kbps,
    int framerate,
    int vbv_percentage_increase,
    bool custom_vbv_supported
  ) {
    const int effective_kbps = clamp_bitrate_kbps(requested_bitrate_kbps, max_bitrate_kbps);
    const std::uint64_t bps_64 = static_cast<std::uint64_t>(effective_kbps) * 1000ULL;
    const auto avg_bps = static_cast<std::uint32_t>(
      (std::min<std::uint64_t>) (bps_64, (std::numeric_limits<std::uint32_t>::max)())
    );
    std::uint32_t vbv_bits = 0;
    if (custom_vbv_supported && framerate > 0) {
      std::uint64_t vbv_64 = static_cast<std::uint64_t>(avg_bps) / static_cast<std::uint64_t>(framerate);
      if (vbv_percentage_increase > 0) {
        vbv_64 += vbv_64 * static_cast<std::uint64_t>(vbv_percentage_increase) / 100ULL;
      }
      vbv_bits = static_cast<std::uint32_t>(
        (std::min<std::uint64_t>) (vbv_64, (std::numeric_limits<std::uint32_t>::max)())
      );
    }
    return {effective_kbps, avg_bps, vbv_bits};
  }

  /**
   * @brief Temporary single-frame NVENC rate-control override applied strictly to a WAN/overlay recovery IDR.
   */
  struct nvenc_recovery_rc_t {
    bool active = false;  ///< True when temporary recovery IDR rate-control overrides should be applied.
    bool apply_min_qp = false;  ///< True when `min_qp_intra` should be enforced for the recovery IDR.
    std::uint32_t min_qp_intra = 0;  ///< Effective intra QP floor (`max(existing, policy.min_intra_qp)`).
    std::uint32_t average_bitrate_bps = 0;  ///< Effective recovery IDR average bitrate in bits per second.
    std::uint32_t vbv_buffer_size_bits = 0;  ///< Effective recovery IDR VBV buffer size in bits (`0` when custom VBV is disabled).
  };

  /**
   * @brief Derive temporary NVENC rate-control and intra-QP overrides for one WAN/overlay recovery IDR.
   *
   * Never raises bitrate or VBV above steady-state limits and never lowers an already stricter
   * user-configured `minQP.qpIntra`. Always returns `active == false` when `policy.active` is false.
   *
   * @param policy Computed cross-platform recovery IDR policy for the current frame.
   * @param steady_avg_bitrate_bps Steady-state NVENC `averageBitRate` in bits per second.
   * @param steady_vbv_buffer_size_bits Steady-state NVENC `vbvBufferSize` in bits.
   * @param custom_vbv_supported Whether the GPU supports custom VBV buffer sizing.
   * @param framerate Active stream frame rate in frames per second.
   * @param steady_enable_min_qp Whether steady-state encoding already enabled `rcParams.enableMinQP`.
   * @param steady_min_qp_intra Steady-state `rcParams.minQP.qpIntra` when `steady_enable_min_qp` is true.
   * @return Computed single-frame NVENC recovery IDR override.
   */
  constexpr nvenc_recovery_rc_t compute_nvenc_recovery_rc(
    const video::recovery_idr_policy_t &policy,
    std::uint32_t steady_avg_bitrate_bps,
    std::uint32_t steady_vbv_buffer_size_bits,
    bool custom_vbv_supported,
    int framerate,
    bool steady_enable_min_qp,
    std::uint32_t steady_min_qp_intra
  ) {
    if (!policy.active || steady_avg_bitrate_bps == 0) {
      return {};
    }

    const std::uint32_t effective_min_qp = steady_enable_min_qp ?
                                             (std::max) (steady_min_qp_intra, policy.min_intra_qp) :
                                             policy.min_intra_qp;

    const std::uint64_t policy_bps_64 = static_cast<std::uint64_t>(
                                          (std::max) (policy.recovery_bitrate_kbps, 1)
                                        ) *
                                        1000ULL;
    const auto capped_policy_bps = static_cast<std::uint32_t>(
      (std::min<std::uint64_t>) (policy_bps_64, (std::numeric_limits<std::uint32_t>::max)())
    );
    const std::uint32_t recovery_avg_bps = (std::min) (steady_avg_bitrate_bps, capped_policy_bps);

    std::uint32_t recovery_vbv_bits = 0;
    if (custom_vbv_supported && steady_vbv_buffer_size_bits > 0) {
      const std::uint64_t max_frame_bits = static_cast<std::uint64_t>(policy.max_frame_bytes) * 8ULL;
      const std::uint64_t min_frame_bits =
        framerate > 0 ? (static_cast<std::uint64_t>(recovery_avg_bps) / static_cast<std::uint64_t>(framerate)) : 0ULL;
      const std::uint64_t target_vbv_bits = (std::max) (max_frame_bits, min_frame_bits);
      recovery_vbv_bits = static_cast<std::uint32_t>(
        (std::min<std::uint64_t>) (steady_vbv_buffer_size_bits, target_vbv_bits)
      );
    }

    return nvenc_recovery_rc_t {
      .active = true,
      .apply_min_qp = effective_min_qp > 0,
      .min_qp_intra = effective_min_qp,
      .average_bitrate_bps = recovery_avg_bps,
      .vbv_buffer_size_bits = recovery_vbv_bits,
    };
  }

  /**
   * @brief Outcome of attempting to restore steady-state NVENC rate control after a recovery IDR override.
   */
  enum class nvenc_restore_result_e {
    restored,  ///< Steady-state RC was restored directly.
    restored_with_zero_min_qp,  ///< Driver rejected clearing `enableMinQP`; restored with `enableMinQP = 1, minQP = {0, 0, 0}`.
    failed,  ///< Restoration failed and must be retried on subsequent frames.
  };

  /**
   * @brief Execute steady-state NVENC rate-control restoration with zero-`minQP` fallback when needed.
   *
   * Invokes `attempt_fn(false)` first to restore the original steady-state configuration. If steady-state
   * `enableMinQP` was false and the driver rejected clearing it with an invalid or unsupported parameter
   * error, immediately retries with `attempt_fn(true)` (keeping `enableMinQP = 1` and `minQP = {0, 0, 0}`
   * alongside the steady-state bitrate and VBV).
   *
   * @tparam AttemptFn Callable taking `(bool keep_min_qp_zeroed)` and returning an NVENC-style status code.
   * @tparam IsSuccessFn Callable taking a status code and returning true on success.
   * @tparam IsParamErrorFn Callable taking a status code and returning true on invalid/unsupported param errors.
   * @param steady_enable_min_qp Whether steady-state encoding originally enabled `enableMinQP`.
   * @param attempt_fn Reconfigure callback (`keep_min_qp_zeroed == true` forces `enableMinQP = 1, minQP = {0, 0, 0}`).
   * @param is_success_fn Predicate returning true when the status code indicates success.
   * @param is_param_error_fn Predicate returning true when the status code indicates invalid or unsupported params.
   * @return Restoration outcome indicating direct restore, zero-`minQP` fallback restore, or retryable failure.
   */
  template<typename AttemptFn, typename IsSuccessFn, typename IsParamErrorFn>
  nvenc_restore_result_e restore_nvenc_steady_rc_with_fallback(
    bool steady_enable_min_qp,
    AttemptFn &&attempt_fn,
    IsSuccessFn &&is_success_fn,
    IsParamErrorFn &&is_param_error_fn
  ) {
    const auto first_status = attempt_fn(false);
    if (is_success_fn(first_status)) {
      return nvenc_restore_result_e::restored;
    }
    if (!steady_enable_min_qp && is_param_error_fn(first_status)) {
      const auto fallback_status = attempt_fn(true);
      if (is_success_fn(fallback_status)) {
        return nvenc_restore_result_e::restored_with_zero_min_qp;
      }
    }
    return nvenc_restore_result_e::failed;
  }

}  // namespace nvenc
