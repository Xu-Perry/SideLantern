/**
 * @file tests/unit/test_recovery_idr_policy.cpp
 * @brief Unit tests for src/video_idr_policy.h and NVENC recovery IDR rate-control helpers.
 */
// test includes
#include "../tests_common.h"

// standard includes
#include <array>
#include <chrono>
#include <cstdint>

// local includes
#include <src/nvenc/nvenc_config.h>
#include <src/video_idr_policy.h>

using namespace std::literals;

/**
 * @brief Verify LAN sessions, initial IDRs, normal P-frames, and non-positive bitrates never trigger recovery IDR caps.
 */
TEST(RecoveryIdrPolicyTest, InactiveForLanInitialIdrNormalFrameAndInvalidBitrate) {
  using video::compute_recovery_idr_policy;
  using video::recovery_idr_codec_e;

  // LAN session: completely untouched even for recovery IDRs across all codecs and bitrates.
  for (const auto codec : std::array {recovery_idr_codec_e::h264, recovery_idr_codec_e::hevc, recovery_idr_codec_e::av1}) {
    for (const int kbps : std::array {5000, 15000, 50000, 100000}) {
      const auto lan_policy = compute_recovery_idr_policy(false, kbps, 60, codec, true);
      EXPECT_FALSE(lan_policy.active);
      EXPECT_EQ(lan_policy.max_frame_bytes, 0U);
      EXPECT_EQ(lan_policy.min_intra_qp, 0U);
      EXPECT_EQ(lan_policy.recovery_bitrate_kbps, 0);
    }
  }

  // WAN initial IDR / manual mode switch / steady-state P-frame (`is_recovery_idr == false`): untouched.
  const auto wan_initial = compute_recovery_idr_policy(true, 15000, 60, recovery_idr_codec_e::hevc, false);
  EXPECT_FALSE(wan_initial.active);
  EXPECT_EQ(wan_initial.max_frame_bytes, 0U);
  EXPECT_EQ(wan_initial.min_intra_qp, 0U);
  EXPECT_EQ(wan_initial.recovery_bitrate_kbps, 0);

  // Zero or negative bitrate safely yields an inactive policy.
  EXPECT_FALSE(compute_recovery_idr_policy(true, 0, 60, recovery_idr_codec_e::h264, true).active);
  EXPECT_FALSE(compute_recovery_idr_policy(true, -5000, 60, recovery_idr_codec_e::h264, true).active);
}

/**
 * @brief Verify recovery IDR byte budget scales smoothly with bitrate and FPS and obeys [24 KiB, 128 KiB] bounds.
 */
TEST(RecoveryIdrPolicyTest, ScalesByteBudgetWithBitrateAndFpsWithinSafeBounds) {
  using video::compute_recovery_idr_policy;
  using video::MAX_RECOVERY_IDR_BYTES;
  using video::MIN_RECOVERY_IDR_BYTES;
  using video::recovery_idr_codec_e;

  const auto p5 = compute_recovery_idr_policy(true, 5000, 60, recovery_idr_codec_e::h264, true);
  const auto p10 = compute_recovery_idr_policy(true, 10000, 60, recovery_idr_codec_e::h264, true);
  const auto p15 = compute_recovery_idr_policy(true, 15000, 60, recovery_idr_codec_e::h264, true);
  const auto p20 = compute_recovery_idr_policy(true, 20000, 60, recovery_idr_codec_e::h264, true);
  const auto p40 = compute_recovery_idr_policy(true, 40000, 60, recovery_idr_codec_e::h264, true);
  const auto p100 = compute_recovery_idr_policy(true, 100000, 60, recovery_idr_codec_e::h264, true);

  ASSERT_TRUE(p5.active);
  ASSERT_TRUE(p10.active);
  ASSERT_TRUE(p15.active);
  ASSERT_TRUE(p20.active);
  ASSERT_TRUE(p40.active);
  ASSERT_TRUE(p100.active);

  EXPECT_EQ(p5.max_frame_bytes, MIN_RECOVERY_IDR_BYTES);  // 24 KiB floor at 5 Mbps / 60 fps
  EXPECT_GT(p10.max_frame_bytes, p5.max_frame_bytes);
  EXPECT_LT(p10.max_frame_bytes, 55U * 1024U);  // ~47.6 KiB at 10 Mbps / 60 fps
  EXPECT_GT(p15.max_frame_bytes, p10.max_frame_bytes);
  EXPECT_GT(p20.max_frame_bytes, p15.max_frame_bytes);
  EXPECT_EQ(p40.max_frame_bytes, MAX_RECOVERY_IDR_BYTES);  // 128 KiB ceiling at 40+ Mbps / 60 fps
  EXPECT_EQ(p100.max_frame_bytes, MAX_RECOVERY_IDR_BYTES);

  // Higher FPS means shorter frame interval and therefore a tighter single-frame burst cap.
  const auto p15_30fps = compute_recovery_idr_policy(true, 15000, 30, recovery_idr_codec_e::hevc, true);
  const auto p15_60fps = compute_recovery_idr_policy(true, 15000, 60, recovery_idr_codec_e::hevc, true);
  const auto p15_120fps = compute_recovery_idr_policy(true, 15000, 120, recovery_idr_codec_e::hevc, true);
  EXPECT_GT(p15_30fps.max_frame_bytes, p15_60fps.max_frame_bytes);
  EXPECT_GT(p15_60fps.max_frame_bytes, p15_120fps.max_frame_bytes);
  EXPECT_GE(p15_120fps.max_frame_bytes, MIN_RECOVERY_IDR_BYTES);

  // Non-positive FPS falls back safely to 60 fps without dividing by zero.
  const auto p10_bad_fps = compute_recovery_idr_policy(true, 10000, 0, recovery_idr_codec_e::h264, true);
  EXPECT_EQ(p10_bad_fps.max_frame_bytes, p10.max_frame_bytes);

  // Temporary recovery bitrate cap stays strictly positive and never exceeds steady-state bitrate.
  const auto ultra_low = compute_recovery_idr_policy(true, 1000, 60, recovery_idr_codec_e::h264, true);
  EXPECT_TRUE(ultra_low.active);
  EXPECT_EQ(ultra_low.recovery_bitrate_kbps, 1000);
  EXPECT_EQ(p10.recovery_bitrate_kbps, 3000);
  EXPECT_EQ(p15.recovery_bitrate_kbps, 4500);
  EXPECT_EQ(p100.recovery_bitrate_kbps, video::MAX_RECOVERY_IDR_BITRATE_KBPS);
}

/**
 * @brief Verify intra QP floor scales smoothly by codec and bitrate, relaxes at high bitrates, and escalates under storms.
 */
TEST(RecoveryIdrPolicyTest, IntraQpFloorScalesByCodecBitrateAndStormEscalation) {
  using video::compute_recovery_idr_policy;
  using video::recovery_idr_codec_e;
  using video::recovery_idr_codec_from_video_format;

  EXPECT_EQ(recovery_idr_codec_from_video_format(0), recovery_idr_codec_e::h264);
  EXPECT_EQ(recovery_idr_codec_from_video_format(1), recovery_idr_codec_e::hevc);
  EXPECT_EQ(recovery_idr_codec_from_video_format(2), recovery_idr_codec_e::av1);
  EXPECT_EQ(recovery_idr_codec_from_video_format(99), recovery_idr_codec_e::h264);

  // H.264: 36 at 5 Mbps -> 26 at 60+ Mbps, monotonically non-increasing as bitrate rises.
  const auto h264_5 = compute_recovery_idr_policy(true, 5000, 60, recovery_idr_codec_e::h264, true);
  const auto h264_15 = compute_recovery_idr_policy(true, 15000, 60, recovery_idr_codec_e::h264, true);
  const auto h264_35 = compute_recovery_idr_policy(true, 35000, 60, recovery_idr_codec_e::h264, true);
  const auto h264_80 = compute_recovery_idr_policy(true, 80000, 60, recovery_idr_codec_e::h264, true);
  EXPECT_EQ(h264_5.min_intra_qp, 36U);
  EXPECT_GE(h264_15.min_intra_qp, 30U);
  EXPECT_LE(h264_15.min_intra_qp, 34U);
  EXPECT_GE(h264_35.min_intra_qp, 27U);
  EXPECT_LE(h264_35.min_intra_qp, 30U);
  EXPECT_EQ(h264_80.min_intra_qp, 26U);
  EXPECT_GE(h264_5.min_intra_qp, h264_15.min_intra_qp);
  EXPECT_GE(h264_15.min_intra_qp, h264_35.min_intra_qp);
  EXPECT_GE(h264_35.min_intra_qp, h264_80.min_intra_qp);

  // HEVC: 37 at 5 Mbps -> 27 at 60+ Mbps.
  const auto hevc_5 = compute_recovery_idr_policy(true, 5000, 60, recovery_idr_codec_e::hevc, true);
  const auto hevc_15 = compute_recovery_idr_policy(true, 15000, 60, recovery_idr_codec_e::hevc, true);
  const auto hevc_80 = compute_recovery_idr_policy(true, 80000, 60, recovery_idr_codec_e::hevc, true);
  EXPECT_EQ(hevc_5.min_intra_qp, 37U);
  EXPECT_EQ(hevc_15.min_intra_qp, h264_15.min_intra_qp + 1U);
  EXPECT_EQ(hevc_80.min_intra_qp, 27U);

  // AV1: Q-index scaled into [115, 175] (well within AV1 0-255 range).
  const auto av1_5 = compute_recovery_idr_policy(true, 5000, 60, recovery_idr_codec_e::av1, true);
  const auto av1_15 = compute_recovery_idr_policy(true, 15000, 60, recovery_idr_codec_e::av1, true);
  const auto av1_80 = compute_recovery_idr_policy(true, 80000, 60, recovery_idr_codec_e::av1, true);
  EXPECT_EQ(av1_5.min_intra_qp, 175U);
  EXPECT_GT(av1_15.min_intra_qp, av1_80.min_intra_qp);
  EXPECT_LT(av1_15.min_intra_qp, av1_5.min_intra_qp);
  EXPECT_EQ(av1_80.min_intra_qp, 115U);

  // Storm escalation (`consecutive_recovery_idrs >= 2`) tightens budget and raises QP floor.
  const auto hevc_storm = compute_recovery_idr_policy(true, 15000, 60, recovery_idr_codec_e::hevc, true, 2);
  EXPECT_EQ(hevc_storm.min_intra_qp, hevc_15.min_intra_qp + 2U);
  EXPECT_LT(hevc_storm.max_frame_bytes, hevc_15.max_frame_bytes);
  EXPECT_LT(hevc_storm.recovery_bitrate_kbps, hevc_15.recovery_bitrate_kbps);

  const auto av1_storm = compute_recovery_idr_policy(true, 15000, 60, recovery_idr_codec_e::av1, true, 3);
  EXPECT_EQ(av1_storm.min_intra_qp, av1_15.min_intra_qp + 10U);
}

/**
 * @brief Verify anti-storm guard enforces WAN cooldown, escalates consecutive recovery IDRs, resets after calm periods, and never throttles LAN.
 */
TEST(RecoveryIdrGuardTest, EnforcesWanCooldownEscalatesStormsAndLeavesLanUntouched) {
  using video::recovery_idr_guard_t;

  const auto t0 = recovery_idr_guard_t::time_point {100s};
  recovery_idr_guard_t guard {};

  // First recovery IDR is always allowed immediately.
  EXPECT_TRUE(guard.should_allow_recovery_idr(true, t0));
  EXPECT_EQ(guard.consecutive_count(t0), 0);

  guard.record_recovery_idr_emitted(t0);
  EXPECT_EQ(guard.consecutive_count(t0), 1);

  // Inside 200 ms WAN cooldown: suppressed on WAN, but never suppressed on LAN.
  EXPECT_FALSE(guard.should_allow_recovery_idr(true, t0 + 50ms));
  EXPECT_FALSE(guard.should_allow_recovery_idr(true, t0 + 199ms));
  EXPECT_TRUE(guard.should_allow_recovery_idr(false, t0 + 50ms));

  // At/after 200 ms cooldown: allowed again and increments storm streak inside 2000 ms window.
  EXPECT_TRUE(guard.should_allow_recovery_idr(true, t0 + 200ms));
  guard.record_recovery_idr_emitted(t0 + 250ms);
  EXPECT_EQ(guard.consecutive_count(t0 + 250ms), 2);

  // Once the 2000 ms storm window passes cleanly, streak returns to 0.
  EXPECT_EQ(guard.consecutive_count(t0 + 250ms + 2001ms), 0);
  guard.record_recovery_idr_emitted(t0 + 250ms + 2500ms);
  EXPECT_EQ(guard.consecutive_count(t0 + 250ms + 2500ms), 1);

  // Explicit reset clears both cooldown and streak.
  guard.reset();
  EXPECT_TRUE(guard.should_allow_recovery_idr(true, t0 + 250ms + 2501ms));
  EXPECT_EQ(guard.consecutive_count(t0 + 250ms + 2501ms), 0);
}

/**
 * @brief Verify cross-platform NVENC recovery IDR rate-control helper caps bitrate/VBV safely and preserves stricter user minQP.
 */
TEST(RecoveryIdrPolicyTest, NvencRecoveryRcHelperCapsBitrateVbvAndRespectsStricterUserMinQp) {
  const auto inactive = video::compute_recovery_idr_policy(false, 15000, 60, video::recovery_idr_codec_e::hevc, true);
  EXPECT_FALSE(nvenc::compute_nvenc_recovery_rc(inactive, 15000000U, 325000U, true, 60, false, 0).active);

  // Active WAN 15 Mbps HEVC recovery IDR with oversized VBV (+300% -> 1,000,000 bits = 125 KB) gets VBV capped to max_frame_bytes * 8.
  const auto policy = video::compute_recovery_idr_policy(true, 15000, 60, video::recovery_idr_codec_e::hevc, true);
  const auto rc = nvenc::compute_nvenc_recovery_rc(policy, 15000000U, 1000000U, true, 60, false, 0);
  ASSERT_TRUE(rc.active);
  EXPECT_TRUE(rc.apply_min_qp);
  EXPECT_EQ(rc.min_qp_intra, policy.min_intra_qp);
  EXPECT_EQ(rc.average_bitrate_bps, static_cast<std::uint32_t>(policy.recovery_bitrate_kbps) * 1000U);
  EXPECT_EQ(rc.vbv_buffer_size_bits, policy.max_frame_bytes * 8U);

  // When steady-state VBV is already tighter than policy.max_frame_bytes * 8, never raise VBV above steady-state.
  const auto tight_vbv_rc = nvenc::compute_nvenc_recovery_rc(policy, 15000000U, 250000U, true, 60, false, 0);
  EXPECT_EQ(tight_vbv_rc.vbv_buffer_size_bits, 250000U);

  // When custom VBV is unsupported, vbv_buffer_size_bits stays 0.
  const auto no_vbv_rc = nvenc::compute_nvenc_recovery_rc(policy, 15000000U, 250000U, false, 60, false, 0);
  EXPECT_EQ(no_vbv_rc.vbv_buffer_size_bits, 0U);

  // When user already configured a stricter minQP (e.g. 40 > policy.min_intra_qp), keep the stricter value.
  const auto strict_qp_rc = nvenc::compute_nvenc_recovery_rc(policy, 15000000U, 250000U, true, 60, true, 40U);
  EXPECT_EQ(strict_qp_rc.min_qp_intra, 40U);
}
