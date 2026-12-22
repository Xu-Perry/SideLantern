/**
 * @file tests/unit/platform/macos/test_virtual_display.mm
 * @brief Tests for macOS CGVirtualDisplay management.
 */

#ifdef __APPLE__
  // test includes
  #include "../../../tests_common.h"

  // standard includes
  #include <algorithm>
  #include <cmath>
  #include <filesystem>
  #include <fstream>
  #include <sstream>
  #include <string>
  #include <thread>

  // lib includes
  #include <CoreGraphics/CoreGraphics.h>
  #include <CoreMedia/CoreMedia.h>
  #include <CoreVideo/CoreVideo.h>
  #include <display_device/settings_manager_interface.h>

  // local includes
  #include "src/config.h"
  #include "src/display_device.h"
  #include "src/platform/macos/display_helpers.h"
  #include "src/platform/macos/misc.h"
  #import "src/platform/macos/sc_capture.h"
  #include "src/platform/macos/virtual_display.h"
  #include "src/thread_safe.h"

  // Avoid conflict between AVFoundation (via ScreenCaptureKit) and libavutil both defining AVMediaType.
  #define AVMediaType AVMediaType_FFmpeg
  #include "src/video.h"
  #undef AVMediaType

namespace {
  /**
   * @brief RAII guard ensuring the macOS virtual display is disabled after each test.
   */
  struct virtual_display_guard_t {
    ~virtual_display_guard_t() {
      platf::macos::virtual_display::disable();
    }
  };

  /**
   * @brief Verify that CoreGraphics has published the active display's expected physical and logical mode.
   * @param display_id The display assigned by CoreGraphics.
   * @param expected The expected physical mode.
   */
  void expect_active_mode(CGDirectDisplayID display_id, const platf::macos::virtual_display::mode_t &expected) {
    auto mode = CGDisplayCopyDisplayMode(display_id);
    ASSERT_NE(mode, nullptr);
    EXPECT_EQ(CGDisplayModeGetPixelWidth(mode), expected.width);
    EXPECT_EQ(CGDisplayModeGetPixelHeight(mode), expected.height);
    const bool expect_hidpi = platf::macos::virtual_display::prefer_hidpi_for_mode(expected);
    EXPECT_EQ(CGDisplayModeGetWidth(mode), expect_hidpi ? expected.width / 2U : expected.width);
    EXPECT_EQ(CGDisplayModeGetHeight(mode), expect_hidpi ? expected.height / 2U : expected.height);
    const double raw_rate = CGDisplayModeGetRefreshRate(mode);
    if (raw_rate > 1.0) {
      EXPECT_EQ(static_cast<unsigned int>(std::llround(raw_rate)), expected.refresh_rate);
    }
    CGDisplayModeRelease(mode);
  }
}  // namespace

TEST(MacosVirtualDisplayTest, PresetModesIncludeDefault1080p60) {
  const auto &modes = platf::macos::virtual_display::supported_modes();
  EXPECT_FALSE(modes.empty());
  EXPECT_NE(std::ranges::find(modes, platf::macos::virtual_display::DEFAULT_MODE), modes.end());
  EXPECT_NE(std::ranges::find(modes, platf::macos::virtual_display::mode_t {1920, 1200, 60}), modes.end());
  EXPECT_NE(std::ranges::find(modes, platf::macos::virtual_display::mode_t {2560, 1600, 60}), modes.end());
  EXPECT_NE(std::ranges::find(modes, platf::macos::virtual_display::mode_t {3440, 1440, 60}), modes.end());
  EXPECT_NE(std::ranges::find(modes, platf::macos::virtual_display::mode_t {3840, 2160, 60}), modes.end());
}

TEST(MacosVirtualDisplayTest, SanitizeRequestedModeValidatesCommonAndEdgeCases) {
  using platf::macos::virtual_display::mode_t;
  using platf::macos::virtual_display::sanitize_requested_mode;

  EXPECT_EQ(sanitize_requested_mode(3840, 2160, 60), (mode_t {3840, 2160, 60}));
  EXPECT_EQ(sanitize_requested_mode(3440, 1440, 60), (mode_t {3440, 1440, 60}));
  EXPECT_EQ(sanitize_requested_mode(2560, 1600, 60), (mode_t {2560, 1600, 60}));
  EXPECT_EQ(sanitize_requested_mode(2560, 1440, 120), (mode_t {2560, 1440, 120}));

  // Odd dimensions round down to even pixels; refresh rate clamps to [30, 120] or defaults to 60.
  EXPECT_EQ(sanitize_requested_mode(1921, 1081, 60), (mode_t {1920, 1080, 60}));
  EXPECT_EQ(sanitize_requested_mode(2560, 1440, 0), (mode_t {2560, 1440, 60}));
  EXPECT_EQ(sanitize_requested_mode(2560, 1440, 24), (mode_t {2560, 1440, 30}));
  EXPECT_EQ(sanitize_requested_mode(2560, 1440, 144), (mode_t {2560, 1440, 120}));

  // Dimensions above 3840x2160 scale down proportionally to even pixels within CGVirtualDisplay bounds.
  EXPECT_EQ(sanitize_requested_mode(7680, 4320, 60), (mode_t {3840, 2160, 60}));
  EXPECT_EQ(sanitize_requested_mode(5120, 2160, 60), (mode_t {3840, 1620, 60}));
  EXPECT_EQ(sanitize_requested_mode(5120, 2880, 120), (mode_t {3840, 2160, 120}));
  EXPECT_EQ(sanitize_requested_mode(4096, 2160, 60), (mode_t {3840, 2024, 60}));
  EXPECT_EQ(sanitize_requested_mode(3840, 2400, 60), (mode_t {3456, 2160, 60}));

  // Non-positive, undersized, or extreme-aspect dimensions that scale below minimum height are rejected.
  EXPECT_EQ(sanitize_requested_mode(0, 0, 60), std::nullopt);
  EXPECT_EQ(sanitize_requested_mode(-1920, 1080, 60), std::nullopt);
  EXPECT_EQ(sanitize_requested_mode(320, 240, 60), std::nullopt);
  EXPECT_EQ(sanitize_requested_mode(5000, 500, 60), std::nullopt);
}

TEST(MacosVirtualDisplayTest, ResolveExtendModePrefersClientThenSavedThenDefault) {
  using platf::macos::virtual_display::DEFAULT_MODE;
  using platf::macos::virtual_display::mode_t;
  using platf::macos::virtual_display::resolve_extend_mode;

  const mode_t saved {2560, 1440, 60};
  EXPECT_EQ(resolve_extend_mode(3840, 2160, 60, saved), (mode_t {3840, 2160, 60}));
  EXPECT_EQ(resolve_extend_mode(3440, 1440, 60, saved), (mode_t {3440, 1440, 60}));
  EXPECT_EQ(resolve_extend_mode(2560, 1600, 60, saved), (mode_t {2560, 1600, 60}));

  // Invalid client geometry falls back to saved preference, then DEFAULT_MODE.
  EXPECT_EQ(resolve_extend_mode(0, 0, 0, saved), saved);
  EXPECT_EQ(resolve_extend_mode(0, 0, 0, std::nullopt), DEFAULT_MODE);
  EXPECT_EQ(resolve_extend_mode(-1, 1080, 60, mode_t {100, 100, 60}), DEFAULT_MODE);
}

TEST(MacosVirtualDisplayTest, OrderedModesPlacesPrimaryFirstWithoutDuplicates) {
  using platf::macos::virtual_display::mode_t;
  using platf::macos::virtual_display::ordered_modes_for_primary;
  using platf::macos::virtual_display::supported_modes;

  const mode_t preset_primary {3840, 2160, 60};
  const auto preset_ordered = ordered_modes_for_primary(preset_primary);
  ASSERT_FALSE(preset_ordered.empty());
  EXPECT_EQ(preset_ordered.front(), preset_primary);
  EXPECT_EQ(std::ranges::count(preset_ordered, preset_primary), 1);
  EXPECT_EQ(preset_ordered.size(), supported_modes().size());

  const mode_t custom_primary {3440, 1440, 75};
  const auto custom_ordered = ordered_modes_for_primary(custom_primary);
  ASSERT_FALSE(custom_ordered.empty());
  EXPECT_EQ(custom_ordered.front(), custom_primary);
  EXPECT_EQ(std::ranges::count(custom_ordered, custom_primary), 1);
  EXPECT_EQ(custom_ordered.size(), supported_modes().size() + 1);
}

TEST(MacosVirtualDisplayTest, PreferHidpiPolicyAppliesThresholdAndEvenness) {
  using platf::macos::virtual_display::mode_t;
  using platf::macos::virtual_display::prefer_hidpi_for_mode;
  using platf::macos::virtual_display::sanitize_requested_mode;

  // High-resolution even modes >= 2560px wide default to HiDPI 2x.
  EXPECT_TRUE(prefer_hidpi_for_mode({3840, 2160, 60}));
  EXPECT_TRUE(prefer_hidpi_for_mode({3840, 2160, 120}));
  EXPECT_TRUE(prefer_hidpi_for_mode({2560, 1600, 60}));
  EXPECT_TRUE(prefer_hidpi_for_mode({2560, 1440, 60}));
  EXPECT_TRUE(prefer_hidpi_for_mode({3440, 1440, 60}));
  EXPECT_TRUE(prefer_hidpi_for_mode({2732, 2048, 60}));

  // Modes narrower than 2560px default to 1x LoDPI so 1080p/720p are not enlarged.
  EXPECT_FALSE(prefer_hidpi_for_mode({1920, 1080, 60}));
  EXPECT_FALSE(prefer_hidpi_for_mode({1280, 720, 60}));
  EXPECT_FALSE(prefer_hidpi_for_mode({1920, 1200, 60}));
  EXPECT_FALSE(prefer_hidpi_for_mode({2388, 1668, 60}));

  // Odd dimensions where exact 2x is unavailable gracefully fall back to 1x.
  EXPECT_FALSE(prefer_hidpi_for_mode({2556, 1179, 60}));
  const auto sanitized_phone = sanitize_requested_mode(2556, 1179, 60);
  ASSERT_TRUE(sanitized_phone.has_value());
  EXPECT_EQ(*sanitized_phone, (mode_t {2556, 1178, 60}));
  EXPECT_FALSE(prefer_hidpi_for_mode(*sanitized_phone));
  EXPECT_FALSE(prefer_hidpi_for_mode({2561, 1440, 60}));
  EXPECT_FALSE(prefer_hidpi_for_mode({2560, 1441, 60}));
  EXPECT_FALSE(prefer_hidpi_for_mode({2560, 0, 60}));
}

TEST(MacosVirtualDisplayTest, HidpiSettingsModesIncludeNativeScaledPresetsWithoutDuplicates) {
  using platf::macos::virtual_display::DESCRIPTOR_MAX_PIXELS_HIGH;
  using platf::macos::virtual_display::DESCRIPTOR_MAX_PIXELS_WIDE;
  using platf::macos::virtual_display::hidpi_settings_modes_for_primary;
  using platf::macos::virtual_display::mode_t;

  const auto expect_unique_and_in_bounds = [](const std::vector<mode_t> &modes) {
    ASSERT_FALSE(modes.empty());
    for (std::size_t i = 0; i < modes.size(); ++i) {
      EXPECT_GT(modes[i].width, 0U);
      EXPECT_GT(modes[i].height, 0U);
      EXPECT_LE(modes[i].width, DESCRIPTOR_MAX_PIXELS_WIDE);
      EXPECT_LE(modes[i].height, DESCRIPTOR_MAX_PIXELS_HIGH);
      for (std::size_t j = i + 1; j < modes.size(); ++j) {
        EXPECT_NE(modes[i], modes[j]) << "Duplicate mode at indices " << i << " and " << j;
      }
    }
  };

  // 16:9 4K exposes 1920x1080@2x first plus Apple-native 4K/5K/6K scaled presets and 1x 4K.
  const auto modes_4k = hidpi_settings_modes_for_primary({3840, 2160, 60});
  expect_unique_and_in_bounds(modes_4k);
  EXPECT_EQ(modes_4k.front(), (mode_t {1920, 1080, 60}));
  EXPECT_NE(std::ranges::find(modes_4k, mode_t {2304, 1296, 60}), modes_4k.end());
  EXPECT_NE(std::ranges::find(modes_4k, mode_t {2560, 1440, 60}), modes_4k.end());
  EXPECT_NE(std::ranges::find(modes_4k, mode_t {3008, 1692, 60}), modes_4k.end());
  EXPECT_NE(std::ranges::find(modes_4k, mode_t {3840, 2160, 60}), modes_4k.end());

  // 16:10 exposes 1280x800@2x first plus scaled 16:10 HiDPI presets.
  const auto modes_16_10 = hidpi_settings_modes_for_primary({2560, 1600, 60});
  expect_unique_and_in_bounds(modes_16_10);
  EXPECT_EQ(modes_16_10.front(), (mode_t {1280, 800, 60}));
  EXPECT_NE(std::ranges::find(modes_16_10, mode_t {1440, 900, 60}), modes_16_10.end());
  EXPECT_NE(std::ranges::find(modes_16_10, mode_t {1680, 1050, 60}), modes_16_10.end());
  EXPECT_NE(std::ranges::find(modes_16_10, mode_t {1920, 1200, 60}), modes_16_10.end());
  EXPECT_NE(std::ranges::find(modes_16_10, mode_t {2560, 1600, 60}), modes_16_10.end());

  // 21:9 ultrawide exposes 1720x720@2x first plus ultrawide scaled HiDPI presets and 1x 3440x1440.
  const auto modes_21_9 = hidpi_settings_modes_for_primary({3440, 1440, 60});
  expect_unique_and_in_bounds(modes_21_9);
  EXPECT_EQ(modes_21_9.front(), (mode_t {1720, 720, 60}));
  EXPECT_NE(std::ranges::find(modes_21_9, mode_t {2048, 858, 60}), modes_21_9.end());
  EXPECT_NE(std::ranges::find(modes_21_9, mode_t {2580, 1080, 60}), modes_21_9.end());
  EXPECT_NE(std::ranges::find(modes_21_9, mode_t {3440, 1440, 60}), modes_21_9.end());

  // 4:3 iPad exposes 1366x1024@2x first plus scaled 4:3 presets.
  const auto modes_4_3 = hidpi_settings_modes_for_primary({2732, 2048, 60});
  expect_unique_and_in_bounds(modes_4_3);
  EXPECT_EQ(modes_4_3.front(), (mode_t {1366, 1024, 60}));
  EXPECT_NE(std::ranges::find(modes_4_3, mode_t {1600, 1200, 60}), modes_4_3.end());
  EXPECT_NE(std::ranges::find(modes_4_3, mode_t {2048, 1536, 60}), modes_4_3.end());
  EXPECT_NE(std::ranges::find(modes_4_3, mode_t {2732, 2048, 60}), modes_4_3.end());

  // Custom aspect ratio (3:2) generates proportional scaled HiDPI presets within descriptor bounds.
  const auto modes_custom = hidpi_settings_modes_for_primary({3000, 2000, 60});
  expect_unique_and_in_bounds(modes_custom);
  EXPECT_EQ(modes_custom.front(), (mode_t {1500, 1000, 60}));
  EXPECT_NE(std::ranges::find(modes_custom, mode_t {1800, 1200, 60}), modes_custom.end());
  EXPECT_NE(std::ranges::find(modes_custom, mode_t {2000, 1332, 60}), modes_custom.end());
  EXPECT_NE(std::ranges::find(modes_custom, mode_t {3000, 2000, 60}), modes_custom.end());

  // 1080p LoDPI keeps 1920x1080 first.
  const auto modes_1080p = hidpi_settings_modes_for_primary({1920, 1080, 60});
  expect_unique_and_in_bounds(modes_1080p);
  EXPECT_EQ(modes_1080p.front(), (mode_t {1920, 1080, 60}));
}

TEST(MacosVirtualDisplayTest, SelectMatchingCgModeRespectsHidpiPreferenceUsabilityAndFallback) {
  using platf::macos::virtual_display::cg_mode_candidate_t;
  using platf::macos::virtual_display::mode_t;
  using platf::macos::virtual_display::select_matching_cg_mode;

  const std::vector<cg_mode_candidate_t> candidates {
    {3840, 2160, 3840, 2160, 60, true},  // 0: 4K 1x usable
    {1920, 1080, 3840, 2160, 60, false},  // 1: 4K 2x non-usable
    {1920, 1080, 3840, 2160, 60, true},  // 2: 4K 2x usable
    {960, 540, 1920, 1080, 60, true},  // 3: 1080p 2x usable
    {1920, 1080, 1920, 1080, 60, true},  // 4: 1080p 1x usable
    {1280, 720, 2560, 1440, 60, false},  // 5: 1440p 2x non-usable only
    {2560, 1440, 2560, 1440, 60, true},  // 6: 1440p 1x usable
    {2560, 1600, 2560, 1600, 60, true},  // 7: 1600p 1x only
  };

  EXPECT_EQ(select_matching_cg_mode(candidates, mode_t {3840, 2160, 60}, true), 2U);
  EXPECT_EQ(select_matching_cg_mode(candidates, mode_t {3840, 2160, 60}, false), 0U);
  EXPECT_EQ(select_matching_cg_mode(candidates, mode_t {1920, 1080, 60}, false), 4U);
  EXPECT_EQ(select_matching_cg_mode(candidates, mode_t {1920, 1080, 60}, true), 3U);

  // Matching HiDPI preference beats usability when only a non-usable HiDPI entry exists.
  EXPECT_EQ(select_matching_cg_mode(candidates, mode_t {2560, 1440, 60}, true), 5U);
  // Falls back gracefully to 1x when no HiDPI variant exists for the target pixel size.
  EXPECT_EQ(select_matching_cg_mode(candidates, mode_t {2560, 1600, 60}, true), 7U);
  // No match when refresh rate or dimensions are absent.
  EXPECT_EQ(select_matching_cg_mode(candidates, mode_t {3840, 2160, 120}, true), std::nullopt);
  EXPECT_EQ(select_matching_cg_mode(candidates, mode_t {1280, 720, 60}, false), std::nullopt);
}

TEST(MacosVirtualDisplayTest, MirroredLogicalSizeMatchesTargetRecognizesHidpiHalfAndOneX) {
  using platf::macos::virtual_display::mirrored_logical_size_matches_target;
  using platf::macos::virtual_display::mode_t;

  const mode_t mode_4k {3840, 2160, 60};
  EXPECT_TRUE(mirrored_logical_size_matches_target(1920, 1080, mode_4k, true));
  EXPECT_TRUE(mirrored_logical_size_matches_target(3840, 2160, mode_4k, true));
  EXPECT_FALSE(mirrored_logical_size_matches_target(1920, 1080, mode_4k, false));
  EXPECT_TRUE(mirrored_logical_size_matches_target(3840, 2160, mode_4k, false));

  const mode_t mode_1080p {1920, 1080, 60};
  EXPECT_TRUE(mirrored_logical_size_matches_target(1920, 1080, mode_1080p, false));
  EXPECT_FALSE(mirrored_logical_size_matches_target(960, 540, mode_1080p, false));
  EXPECT_FALSE(mirrored_logical_size_matches_target(0, 0, mode_1080p, false));
}

TEST(MacosVirtualDisplayTest, IsValidBackingModeAcceptsUpToSixKDescriptorCeiling) {
  using platf::macos::virtual_display::is_valid_backing_mode;
  using platf::macos::virtual_display::mode_t;
  using platf::macos::virtual_display::resolve_extend_mode;

  // Standard stream modes and Apple-native 5K/6K scaled HiDPI backing modes are valid.
  EXPECT_TRUE(is_valid_backing_mode({1920, 1080, 60}));
  EXPECT_TRUE(is_valid_backing_mode({3840, 2160, 120}));
  EXPECT_TRUE(is_valid_backing_mode({4608, 2592, 60}));
  EXPECT_TRUE(is_valid_backing_mode({5120, 2880, 60}));
  EXPECT_TRUE(is_valid_backing_mode({6016, 3384, 60}));
  EXPECT_EQ(resolve_extend_mode(0, 0, 0, mode_t {5120, 2880, 60}), (mode_t {5120, 2880, 60}));

  // Dimensions beyond descriptor ceiling, below minimum, odd pixels, or invalid refresh rates are rejected.
  EXPECT_FALSE(is_valid_backing_mode({6018, 3384, 60}));
  EXPECT_FALSE(is_valid_backing_mode({6016, 3386, 60}));
  EXPECT_FALSE(is_valid_backing_mode({320, 240, 60}));
  EXPECT_FALSE(is_valid_backing_mode({3841, 2160, 60}));
  EXPECT_FALSE(is_valid_backing_mode({3840, 2161, 60}));
  EXPECT_FALSE(is_valid_backing_mode({1920, 1080, 24}));
  EXPECT_FALSE(is_valid_backing_mode({1920, 1080, 144}));
}

TEST(MacosVirtualDisplayTest, ActiveCgModeMatchesTargetRequiresRealCgModeAndFullRefreshRate) {
  using platf::macos::virtual_display::active_cg_mode_matches_target;
  using platf::macos::virtual_display::active_cg_mode_t;
  using platf::macos::virtual_display::mode_t;

  const mode_t mode_4k_60 {3840, 2160, 60};
  const mode_t mode_4k_120 {3840, 2160, 120};
  const mode_t mode_1080p_60 {1920, 1080, 60};
  const mode_t mode_1080p_120 {1920, 1080, 120};

  // Real CGDisplayModeRef with exact dimensions, refresh rate, and HiDPI state matches.
  const active_cg_mode_t real_4k_60_hidpi {mode_4k_60, 1920, 1080, true, true};
  EXPECT_TRUE(active_cg_mode_matches_target(real_4k_60_hidpi, mode_4k_60, true));

  // Synthesized fallback readings (from_cg_mode == false) must NEVER satisfy pre-switch skip or confirmation.
  const active_cg_mode_t synthesized_4k_60_hidpi {mode_4k_60, 1920, 1080, true, false};
  EXPECT_FALSE(active_cg_mode_matches_target(synthesized_4k_60_hidpi, mode_4k_60, true));
  const active_cg_mode_t synthesized_1080p_60_lodpi {mode_1080p_60, 1920, 1080, false, false};
  EXPECT_FALSE(active_cg_mode_matches_target(synthesized_1080p_60_lodpi, mode_1080p_60, false));

  // Refresh-rate mismatches (60Hz vs 120Hz) must fail confirmation even when resolution and HiDPI match.
  EXPECT_FALSE(active_cg_mode_matches_target(real_4k_60_hidpi, mode_4k_120, true));
  const active_cg_mode_t real_1080p_60_lodpi {mode_1080p_60, 1920, 1080, false, true};
  EXPECT_TRUE(active_cg_mode_matches_target(real_1080p_60_lodpi, mode_1080p_60, false));
  EXPECT_FALSE(active_cg_mode_matches_target(real_1080p_60_lodpi, mode_1080p_120, false));

  // HiDPI mismatches and pixel dimension mismatches must fail.
  EXPECT_FALSE(active_cg_mode_matches_target(real_4k_60_hidpi, mode_4k_60, false));
  EXPECT_FALSE(active_cg_mode_matches_target(real_1080p_60_lodpi, mode_4k_60, true));
}

TEST(MacosVirtualDisplayTest, ShouldReapplySettingsNeverSkipsWhenMirroredOrModesUnenumerable) {
  using platf::macos::virtual_display::hidpi_settings_modes_for_primary;
  using platf::macos::virtual_display::mode_t;
  using platf::macos::virtual_display::should_reapply_settings;

  const auto registered_4k_60 = hidpi_settings_modes_for_primary({3840, 2160, 60});
  const auto required_1080p_60 = hidpi_settings_modes_for_primary({1920, 1080, 60});
  const auto required_4k_120 = hidpi_settings_modes_for_primary({3840, 2160, 120});

  // Unmirrored with enumerable CG modes, matching hiDPI flag, and all modes registered -> skip applySettings:.
  EXPECT_FALSE(should_reapply_settings(registered_4k_60, true, required_1080p_60, true, false, true));

  // Mirrored (secondary mode) must NEVER skip applySettings:, even when every mode is already registered.
  EXPECT_TRUE(should_reapply_settings(registered_4k_60, true, required_1080p_60, false, true, true));
  EXPECT_TRUE(should_reapply_settings(registered_4k_60, true, required_1080p_60, true, true, true));
  EXPECT_TRUE(should_reapply_settings(registered_4k_60, true, registered_4k_60, true, true, false));

  // Unenumerable CoreGraphics display modes must also re-apply settings.
  EXPECT_TRUE(should_reapply_settings(registered_4k_60, true, required_1080p_60, true, false, false));

  // Changing hiDPI flag (e.g., recovering from mirrored 1x to unmirrored HiDPI) must re-apply settings.
  EXPECT_TRUE(should_reapply_settings(registered_4k_60, false, required_1080p_60, true, false, true));

  // Switching to an unregistered refresh rate or custom preset must re-apply settings.
  EXPECT_TRUE(should_reapply_settings(registered_4k_60, true, required_4k_120, true, false, true));
}

TEST(MacosVirtualDisplayTest, HidpiDisplayGeometryAndTouchPortMappingHaveZeroOffset) {
  struct dummy_display_t final: public platf::display_t {
    platf::capture_e capture(const push_captured_image_cb_t &, const pull_free_image_cb_t &, bool *) override {
      return platf::capture_e::ok;
    }

    std::shared_ptr<platf::img_t> alloc_img() override {
      return nullptr;
    }

    int dummy_img(platf::img_t *) override {
      return 0;
    }
  };

  // Extended 4K HiDPI 2x virtual display placed to the right of a 1920x1080 logical primary display.
  dummy_display_t display;
  display.width = 3840;
  display.height = 2160;
  platf::display_helpers::apply_display_geometry(
    display,
    CGRectMake(1920.0, 0.0, 1920.0, 1080.0),
    CGRectMake(0.0, 0.0, 3840.0, 1080.0)
  );

  video::config_t config {};
  config.width = 3840;
  config.height = 2160;
  const auto port = video::make_port(&display, config);
  EXPECT_EQ(port.offset_x, 1920);
  EXPECT_EQ(port.offset_y, 0);
  EXPECT_EQ(port.logical_width, 1920);
  EXPECT_EQ(port.logical_height, 1080);
  EXPECT_EQ(port.env_logical_width, 3840);
  EXPECT_EQ(port.env_logical_height, 1080);
  EXPECT_FLOAT_EQ(port.client_offsetX, 0.0f);
  EXPECT_FLOAT_EQ(port.client_offsetY, 0.0f);
  EXPECT_FLOAT_EQ(port.scalar_inv, 1.0f);
  EXPECT_FLOAT_EQ(port.scalar_tpcoords, 2.0f);

  // Verify corner and center client coordinates map cleanly to [1920..3840] x [0..1080] logical points.
  const auto map_point = [&](float client_x, float client_y) -> std::pair<float, float> {
    const float x = (client_x - port.client_offsetX) * port.scalar_inv;
    const float y = (client_y - port.client_offsetY) * port.scalar_inv;
    return {
      (x + static_cast<float>(port.offset_x) * port.scalar_tpcoords) / port.scalar_tpcoords,
      (y + static_cast<float>(port.offset_y) * port.scalar_tpcoords) / port.scalar_tpcoords,
    };
  };
  EXPECT_EQ(map_point(0.0f, 0.0f), (std::pair {1920.0f, 0.0f}));
  EXPECT_EQ(map_point(1920.0f, 1080.0f), (std::pair {2880.0f, 540.0f}));
  EXPECT_EQ(map_point(3840.0f, 2160.0f), (std::pair {3840.0f, 1080.0f}));
}

TEST(MacosVirtualDisplayTest, HidpiActivates2xFor4kAnd1xFor1080pAndSwitchesCleanly) {
  if (!platf::macos::virtual_display::is_available()) {
    GTEST_SKIP() << "CGVirtualDisplay is unavailable in this environment.";
  }

  auto main_mode = CGDisplayCopyDisplayMode(CGMainDisplayID());
  ASSERT_NE(main_mode, nullptr);
  CGDisplayModeRelease(main_mode);
  platf::init_background_application();

  safe::event_t<bool> finished;
  const std::jthread request {[&] {
    auto signal_finished = util::fail_guard([&] {
      finished.raise(true);
    });
    [[maybe_unused]] const virtual_display_guard_t guard;

    // 4K activates at Retina HiDPI 2x (logical 1920x1080, backing pixels 3840x2160).
    const platf::macos::virtual_display::mode_t mode_4k {3840, 2160, 60};
    ASSERT_TRUE(platf::macos::virtual_display::enable(mode_4k));
    const auto display_id = platf::macos::virtual_display::active_display_id();
    ASSERT_TRUE(display_id.has_value());
    expect_active_mode(*display_id, mode_4k);
    EXPECT_EQ(platf::macos::virtual_display::active_mode_for_display(*display_id), mode_4k);
    EXPECT_EQ(platf::macos::virtual_display::active_mode_for_display(0), std::nullopt);
    EXPECT_EQ(platf::macos::virtual_display::active_mode_for_display(CGMainDisplayID()), std::nullopt);

    // Verify CoreGraphics exposes native scaled 4K HiDPI presets alongside 1x 4K.
    const void *option_keys[] = {kCGDisplayShowDuplicateLowResolutionModes};
    const void *option_values[] = {kCFBooleanTrue};
    CFDictionaryRef mode_options = CFDictionaryCreate(
      kCFAllocatorDefault,
      option_keys,
      option_values,
      1,
      &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks
    );
    CFArrayRef all_modes = CGDisplayCopyAllDisplayModes(*display_id, mode_options);
    if (mode_options) {
      CFRelease(mode_options);
    }
    ASSERT_NE(all_modes, nullptr);
    bool has_1920_2x = false;
    bool has_2304_2x = false;
    bool has_2560_2x = false;
    bool has_3008_2x = false;
    bool has_3840_1x = false;
    const CFIndex count = CFArrayGetCount(all_modes);
    for (CFIndex i = 0; i < count; ++i) {
      auto m = static_cast<CGDisplayModeRef>(const_cast<void *>(CFArrayGetValueAtIndex(all_modes, i)));
      if (!m) {
        continue;
      }
      const auto lw = CGDisplayModeGetWidth(m);
      const auto lh = CGDisplayModeGetHeight(m);
      const auto pw = CGDisplayModeGetPixelWidth(m);
      const auto ph = CGDisplayModeGetPixelHeight(m);
      has_1920_2x = has_1920_2x || (lw == 1920 && lh == 1080 && pw == 3840 && ph == 2160);
      has_2304_2x = has_2304_2x || (lw == 2304 && lh == 1296 && pw == 4608 && ph == 2592);
      has_2560_2x = has_2560_2x || (lw == 2560 && lh == 1440 && pw == 5120 && ph == 2880);
      has_3008_2x = has_3008_2x || (lw == 3008 && lh == 1692 && pw == 6016 && ph == 3384);
      has_3840_1x = has_3840_1x || (lw == 3840 && lh == 2160 && pw == 3840 && ph == 2160);
    }
    CFRelease(all_modes);
    EXPECT_TRUE(has_1920_2x);
    EXPECT_TRUE(has_2304_2x);
    EXPECT_TRUE(has_2560_2x);
    EXPECT_TRUE(has_3008_2x);
    EXPECT_TRUE(has_3840_1x);

    // Switching 60Hz <-> 120Hz at 4K HiDPI confirms full refresh-rate transitions.
    const platf::macos::virtual_display::mode_t mode_4k_120 {3840, 2160, 120};
    ASSERT_TRUE(platf::macos::virtual_display::update_mode(mode_4k_120));
    EXPECT_EQ(platf::macos::virtual_display::active_display_id(), display_id);
    expect_active_mode(*display_id, mode_4k_120);
    ASSERT_TRUE(platf::macos::virtual_display::update_mode(mode_4k));
    EXPECT_EQ(platf::macos::virtual_display::active_display_id(), display_id);
    expect_active_mode(*display_id, mode_4k);

    // Switching to 1080p activates at 1x LoDPI (logical 1920x1080, pixel 1920x1080) and handles 60Hz <-> 120Hz.
    const platf::macos::virtual_display::mode_t mode_1080p {1920, 1080, 60};
    ASSERT_TRUE(platf::macos::virtual_display::update_mode(mode_1080p));
    EXPECT_EQ(platf::macos::virtual_display::active_display_id(), display_id);
    expect_active_mode(*display_id, mode_1080p);
    const platf::macos::virtual_display::mode_t mode_1080p_120 {1920, 1080, 120};
    ASSERT_TRUE(platf::macos::virtual_display::update_mode(mode_1080p_120));
    EXPECT_EQ(platf::macos::virtual_display::active_display_id(), display_id);
    expect_active_mode(*display_id, mode_1080p_120);
    ASSERT_TRUE(platf::macos::virtual_display::update_mode(mode_1080p));
    expect_active_mode(*display_id, mode_1080p);

    // Restoring a user-picked 5K scaled HiDPI mode (2560x1440 logical, 5120x2880 pixel) succeeds.
    const platf::macos::virtual_display::mode_t mode_5k_scaled {5120, 2880, 60};
    ASSERT_TRUE(platf::macos::virtual_display::update_mode(mode_5k_scaled));
    EXPECT_EQ(platf::macos::virtual_display::active_display_id(), display_id);
    expect_active_mode(*display_id, mode_5k_scaled);

    // Switching to 2560x1600 activates at HiDPI 2x (logical 1280x800, pixel 2560x1600).
    const platf::macos::virtual_display::mode_t mode_1600p {2560, 1600, 60};
    ASSERT_TRUE(platf::macos::virtual_display::update_mode(mode_1600p));
    EXPECT_EQ(platf::macos::virtual_display::active_display_id(), display_id);
    expect_active_mode(*display_id, mode_1600p);

    // Switching back to 4K restores HiDPI 2x cleanly without recreating the display.
    ASSERT_TRUE(platf::macos::virtual_display::update_mode(mode_4k));
    EXPECT_EQ(platf::macos::virtual_display::active_display_id(), display_id);
    expect_active_mode(*display_id, mode_4k);

    EXPECT_TRUE(platf::macos::virtual_display::disable());
    EXPECT_EQ(platf::macos::virtual_display::active_mode_for_display(*display_id), std::nullopt);
  }};
  platf::run_background_event_loop(finished);
}

TEST(MacosVirtualDisplayTest, MirroredSecondaryModeSwitchesBetween1080pAnd4kAndCapturesFullBacking) {
  if (!platf::macos::virtual_display::is_available()) {
    GTEST_SKIP() << "CGVirtualDisplay is unavailable in this environment.";
  }

  auto main_mode = CGDisplayCopyDisplayMode(CGMainDisplayID());
  ASSERT_NE(main_mode, nullptr);
  CGDisplayModeRelease(main_mode);
  platf::init_background_application();

  safe::event_t<bool> finished;
  const std::jthread request {[&] {
    auto signal_finished = util::fail_guard([&] {
      finished.raise(true);
    });
    [[maybe_unused]] const virtual_display_guard_t guard;

    const bool original_sync = config::video.virtual_display_sync_resolution.load();
    auto restore_sync = util::fail_guard([&] {
      config::video.virtual_display_sync_resolution.store(original_sync);
    });
    config::video.virtual_display_sync_resolution.store(true);

    display_device::stream_display_t target;
    target.device_id = std::string {platf::macos::virtual_display::VIRTUAL_DISPLAY_ID};

    const auto capture_one_frame_size = [](CGDirectDisplayID display_id, unsigned int expected_w, unsigned int expected_h, bool expected_hidpi) {
      if (@available(macOS 14.0, *)) {
        if (!CGPreflightScreenCaptureAccess()) {
          return;
        }
        @autoreleasepool {
          SCCapture *capture = [[SCCapture alloc] initWithDisplay:display_id frameRate:60];
          ASSERT_NE(capture, nil);
          auto release_capture = util::fail_guard([capture] {
            [capture stopCapture];
            [capture release];
          });
          EXPECT_EQ(capture.frameWidth, static_cast<int>(expected_w));
          EXPECT_EQ(capture.frameHeight, static_cast<int>(expected_h));
          dispatch_semaphore_t signal = [capture captureVideo];
          ASSERT_NE(signal, nullptr);
          ASSERT_NE(capture.contentFilter, nil);
          const float scale = capture.contentFilter.pointPixelScale;
          const CGRect content_rect = capture.contentFilter.contentRect;
          EXPECT_FLOAT_EQ(scale, expected_hidpi ? 2.0f : 1.0f);
          EXPECT_EQ(static_cast<unsigned int>(std::llround(content_rect.size.width * scale)), expected_w);
          EXPECT_EQ(static_cast<unsigned int>(std::llround(content_rect.size.height * scale)), expected_h);
          CMSampleBufferRef sample = nullptr;
          const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
          while (!sample && std::chrono::steady_clock::now() < deadline) {
            sample = [capture copyLatestSampleBuffer];
            if (!sample) {
              std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
          }
          ASSERT_NE(sample, nullptr);
          CVImageBufferRef image = CMSampleBufferGetImageBuffer(sample);
          ASSERT_NE(image, nullptr);
          EXPECT_EQ(CVPixelBufferGetWidth(image), expected_w);
          EXPECT_EQ(CVPixelBufferGetHeight(image), expected_h);
          CFRelease(sample);
        }
      }
    };

    {
      auto claim = display_device::prepare_stream_display(
        display_device::stream_mode_e::secondary,
        target,
        display_device::stream_request_mode_t {1920, 1080, 60, std::nullopt}
      );
      ASSERT_NE(claim, nullptr);
      const auto display_id = platf::macos::virtual_display::active_display_id();
      ASSERT_TRUE(display_id.has_value());
      EXPECT_EQ(platf::macos::virtual_display::active_mode_for_display(*display_id), (platf::macos::virtual_display::mode_t {1920, 1080, 60}));
      capture_one_frame_size(*display_id, 1920, 1080, false);

      // Switch mirrored virtual display from 1080p@1x -> 4K@2x HiDPI mid-stream.
      ASSERT_TRUE(display_device::sync_active_virtual_display_mode(3840, 2160, 60));
      EXPECT_EQ(platf::macos::virtual_display::active_display_id(), display_id);
      EXPECT_EQ(platf::macos::virtual_display::active_mode_for_display(*display_id), (platf::macos::virtual_display::mode_t {3840, 2160, 60}));
      EXPECT_EQ(platf::macos::virtual_display::status().current_mode, (platf::macos::virtual_display::mode_t {3840, 2160, 60}));
      capture_one_frame_size(*display_id, 3840, 2160, true);

      // Switch back from 4K@2x -> 1080p@1x while mirrored.
      ASSERT_TRUE(display_device::sync_active_virtual_display_mode(1920, 1080, 60));
      EXPECT_EQ(platf::macos::virtual_display::active_display_id(), display_id);
      EXPECT_EQ(platf::macos::virtual_display::active_mode_for_display(*display_id), (platf::macos::virtual_display::mode_t {1920, 1080, 60}));
      capture_one_frame_size(*display_id, 1920, 1080, false);

      // Switch back to 4K@2x again while mirrored.
      ASSERT_TRUE(display_device::sync_active_virtual_display_mode(3840, 2160, 60));
      EXPECT_EQ(platf::macos::virtual_display::active_mode_for_display(*display_id), (platf::macos::virtual_display::mode_t {3840, 2160, 60}));
      capture_one_frame_size(*display_id, 3840, 2160, true);
    }

    EXPECT_FALSE(platf::macos::virtual_display::active_display_id().has_value());
    EXPECT_FALSE(CGDisplayIsInMirrorSet(CGMainDisplayID()));
  }};
  platf::run_background_event_loop(finished);
}

TEST(MacosVirtualDisplayTest, TraylessHostPublishesAndUpdatesVirtualDisplayMode) {
  if (!platf::macos::virtual_display::is_available()) {
    GTEST_SKIP() << "CGVirtualDisplay is unavailable in this environment.";
  }

  // Prime the mode cache before a background request, as on a running host.
  auto main_mode = CGDisplayCopyDisplayMode(CGMainDisplayID());
  ASSERT_NE(main_mode, nullptr);
  CGDisplayModeRelease(main_mode);
  platf::init_background_application();

  safe::event_t<bool> finished;
  const std::jthread request {[&] {
    auto signal_finished = util::fail_guard([&] {
      finished.raise(true);
    });
    [[maybe_unused]] const virtual_display_guard_t guard;
    const auto default_mode = platf::macos::virtual_display::DEFAULT_MODE;
    ASSERT_TRUE(platf::macos::virtual_display::enable(default_mode));
    const auto initial_id = platf::macos::virtual_display::active_display_id();
    ASSERT_TRUE(initial_id.has_value());
    EXPECT_NE(*initial_id, CGMainDisplayID());
    EXPECT_FALSE(CGDisplayIsInMirrorSet(*initial_id));
    expect_active_mode(*initial_id, default_mode);

    const auto enabled_status = platf::macos::virtual_display::status();
    EXPECT_TRUE(enabled_status.available);
    EXPECT_TRUE(enabled_status.enabled);
    EXPECT_EQ(enabled_status.display_id, *initial_id);
    EXPECT_EQ(enabled_status.current_mode, default_mode);

    const platf::macos::virtual_display::mode_t new_mode {2560, 1440, 60};
    ASSERT_TRUE(platf::macos::virtual_display::enable(new_mode));
    expect_active_mode(*initial_id, new_mode);
    const auto updated_status = platf::macos::virtual_display::status();
    EXPECT_EQ(updated_status.display_id, *initial_id);
    EXPECT_EQ(updated_status.current_mode, new_mode);

    EXPECT_TRUE(platf::macos::virtual_display::disable());
    EXPECT_FALSE(platf::macos::virtual_display::active_display_id().has_value());
    EXPECT_FALSE(platf::macos::virtual_display::status().enabled);
  }};
  platf::run_background_event_loop(finished);
}

TEST(MacosVirtualDisplayTest, ExtendStreamDynamicallyMatchesClientModeAndRestoresPreexisting) {
  if (!platf::macos::virtual_display::is_available()) {
    GTEST_SKIP() << "CGVirtualDisplay is unavailable in this environment.";
  }

  auto main_mode = CGDisplayCopyDisplayMode(CGMainDisplayID());
  ASSERT_NE(main_mode, nullptr);
  CGDisplayModeRelease(main_mode);
  platf::init_background_application();

  safe::event_t<bool> finished;
  const std::jthread request {[&] {
    auto signal_finished = util::fail_guard([&] {
      finished.raise(true);
    });
    [[maybe_unused]] const virtual_display_guard_t guard;

    display_device::stream_display_t target;
    target.device_id = std::string {platf::macos::virtual_display::VIRTUAL_DISPLAY_ID};

    // Case 1: Extend auto-creates virtual display at client's requested 3440x1440@60, then removes on release.
    {
      auto claim = display_device::prepare_stream_display(
        display_device::stream_mode_e::extend,
        target,
        display_device::stream_request_mode_t {3440, 1440, 60, std::nullopt}
      );
      ASSERT_NE(claim, nullptr);
      const auto active_id = platf::macos::virtual_display::active_display_id();
      ASSERT_TRUE(active_id.has_value());
      expect_active_mode(*active_id, {3440, 1440, 60});
    }
    EXPECT_FALSE(platf::macos::virtual_display::active_display_id().has_value());

    // Case 2: Pre-existing manually enabled virtual display at 1920x1080@60 is resized to 2560x1600@60
    // for the extend stream, and restored back to 1920x1080@60 (still enabled) when the stream ends,
    // without overwriting any saved virtual_resolution_file preference.
    const auto temp_res_file = std::filesystem::temp_directory_path() / "sidelantern_test_macos_virtual_res.json";
    const std::string saved_pref = "{\n  \"macos-virtual-sidelantern\": [2560, 1440]\n}\n";
    {
      std::ofstream out {temp_res_file, std::ios::binary | std::ios::trunc};
      out << saved_pref;
    }
    display_device::test_install_settings_manager(nullptr, nullptr, temp_res_file);
    auto cleanup_pref = util::fail_guard([&] {
      display_device::test_reset_display_device();
      std::error_code ec;
      std::filesystem::remove(temp_res_file, ec);
    });

    const platf::macos::virtual_display::mode_t manual_mode {1920, 1080, 60};
    ASSERT_TRUE(platf::macos::virtual_display::enable(manual_mode));
    const auto manual_id = platf::macos::virtual_display::active_display_id();
    ASSERT_TRUE(manual_id.has_value());
    expect_active_mode(*manual_id, manual_mode);

    {
      auto claim = display_device::prepare_stream_display(
        display_device::stream_mode_e::extend,
        target,
        display_device::stream_request_mode_t {2560, 1600, 60, std::nullopt}
      );
      ASSERT_NE(claim, nullptr);
      EXPECT_EQ(platf::macos::virtual_display::active_display_id(), manual_id);
      expect_active_mode(*manual_id, {2560, 1600, 60});
    }

    EXPECT_EQ(platf::macos::virtual_display::active_display_id(), manual_id);
    expect_active_mode(*manual_id, manual_mode);

    {
      std::ifstream in {temp_res_file, std::ios::binary};
      std::ostringstream buffer;
      buffer << in.rdbuf();
      EXPECT_EQ(buffer.str(), saved_pref);
    }

    // Case 3: Toggle OFF keeps existing virtual display resolution untouched and ignores mid-stream sync.
    const bool original_sync = config::video.virtual_display_sync_resolution.load();
    auto restore_sync = util::fail_guard([&] {
      config::video.virtual_display_sync_resolution.store(original_sync);
    });
    config::video.virtual_display_sync_resolution.store(false);
    {
      auto claim = display_device::prepare_stream_display(
        display_device::stream_mode_e::extend,
        target,
        display_device::stream_request_mode_t {3840, 2160, 60, std::nullopt}
      );
      ASSERT_NE(claim, nullptr);
      expect_active_mode(*manual_id, manual_mode);
      EXPECT_FALSE(display_device::sync_active_virtual_display_mode(2560, 1440, 60));
      expect_active_mode(*manual_id, manual_mode);
    }

    // Case 4: Toggle ON mid-stream sync updates mode and preserves original pre-stream restore mode.
    config::video.virtual_display_sync_resolution.store(true);
    {
      auto claim = display_device::prepare_stream_display(
        display_device::stream_mode_e::extend,
        target,
        display_device::stream_request_mode_t {2560, 1440, 60, std::nullopt}
      );
      ASSERT_NE(claim, nullptr);
      expect_active_mode(*manual_id, {2560, 1440, 60});
      EXPECT_TRUE(display_device::sync_active_virtual_display_mode(1280, 720, 60));
      expect_active_mode(*manual_id, {1280, 720, 60});
    }
    EXPECT_EQ(platf::macos::virtual_display::active_display_id(), manual_id);
    expect_active_mode(*manual_id, manual_mode);

    // Case 5: update_mode() returns false and does not create a virtual display when disabled.
    EXPECT_TRUE(platf::macos::virtual_display::disable());
    EXPECT_FALSE(platf::macos::virtual_display::update_mode({1920, 1080, 60}));
    EXPECT_FALSE(platf::macos::virtual_display::active_display_id().has_value());

    // Case 6: Concurrent enable/update_mode/disable/status calls serialize cleanly without deadlock or crash.
    {
      std::jthread t_enable([&] {
        (void) platf::macos::virtual_display::enable(platf::macos::virtual_display::mode_t {1920, 1080, 60});
        (void) platf::macos::virtual_display::update_mode({2560, 1440, 60});
      });
      std::jthread t_disable([&] {
        (void) platf::macos::virtual_display::disable();
      });
      std::jthread t_status([&] {
        for (int i = 0; i < 10; ++i) {
          (void) platf::macos::virtual_display::status();
          (void) platf::macos::virtual_display::active_display_id();
        }
      });
    }
    EXPECT_TRUE(platf::macos::virtual_display::disable());
    EXPECT_FALSE(platf::macos::virtual_display::active_display_id().has_value());
  }};
  platf::run_background_event_loop(finished);
}
#endif
