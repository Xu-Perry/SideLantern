/**
 * @file tests/unit/test_macos_secondary_display.cpp
 * @brief Unit tests for macOS secondary display recovery, dimming, and mirror policies.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <vector>

// local includes
#include "src/platform/macos/secondary_display_helpers.h"
#include "src/utility.h"

#ifdef __APPLE__
  // local includes
  #include "src/platform/macos/secondary_display.h"
#endif

namespace sd = platf::macos::secondary_display;

TEST(MacosSecondaryDisplayHelpersTest, SelectPhysicalDisplaysExcludesVirtualZeroAndDuplicates) {
  const std::vector<sd::online_display_info_t> online {
    {.display_id = 0, .is_builtin = false, .mirror_of = 0, .brightness = 0.5f},
    {.display_id = 42, .is_builtin = false, .mirror_of = 0, .brightness = std::nullopt},
    {.display_id = 1, .is_builtin = true, .mirror_of = 42, .brightness = 0.72f},
    {.display_id = 1, .is_builtin = true, .mirror_of = 0, .brightness = 0.10f},
    {.display_id = 2, .is_builtin = false, .mirror_of = 1, .brightness = 1.4f},
    {.display_id = 3, .is_builtin = false, .mirror_of = 3, .brightness = std::numeric_limits<float>::quiet_NaN()},
  };

  const auto physical = sd::select_physical_displays(online, 42);
  ASSERT_EQ(physical.size(), 3U);

  EXPECT_EQ(physical[0].display_id, 1U);
  EXPECT_TRUE(physical[0].is_builtin);
  ASSERT_TRUE(physical[0].original_brightness.has_value());
  EXPECT_FLOAT_EQ(*physical[0].original_brightness, 0.72f);
  EXPECT_EQ(physical[0].original_mirror_of, 0U);

  EXPECT_EQ(physical[1].display_id, 2U);
  EXPECT_FALSE(physical[1].is_builtin);
  ASSERT_TRUE(physical[1].original_brightness.has_value());
  EXPECT_FLOAT_EQ(*physical[1].original_brightness, 1.0f);
  EXPECT_EQ(physical[1].original_mirror_of, 1U);

  EXPECT_EQ(physical[2].display_id, 3U);
  EXPECT_FALSE(physical[2].is_builtin);
  EXPECT_FALSE(physical[2].original_brightness.has_value());
  EXPECT_EQ(physical[2].original_mirror_of, 0U);
}

TEST(MacosSecondaryDisplayHelpersTest, SelectPhysicalDisplaysHandlesHeadlessEmptyList) {
  EXPECT_TRUE(sd::select_physical_displays({}, 99).empty());
  const std::vector<sd::online_display_info_t> virtual_only {
    {.display_id = 99, .is_builtin = false, .mirror_of = 0, .brightness = std::nullopt},
  };
  EXPECT_TRUE(sd::select_physical_displays(virtual_only, 99).empty());
}

TEST(MacosSecondaryDisplayHelpersTest, ShouldDimDisplaySkipsUnsupportedMonitors) {
  EXPECT_TRUE(sd::should_dim_display({.display_id = 1, .is_builtin = true, .original_brightness = 0.65f, .original_mirror_of = 0}));
  EXPECT_TRUE(sd::should_dim_display({.display_id = 2, .is_builtin = false, .original_brightness = 0.0f, .original_mirror_of = 0}));
  EXPECT_FALSE(sd::should_dim_display({.display_id = 3, .is_builtin = false, .original_brightness = std::nullopt, .original_mirror_of = 0}));
  EXPECT_FALSE(sd::should_dim_display({.display_id = 4, .is_builtin = true, .original_brightness = std::numeric_limits<float>::infinity(), .original_mirror_of = 0}));
}

TEST(MacosSecondaryDisplayHelpersTest, ResolveBrightnessToRestoreRespectsManualAdjustment) {
  const sd::recovery_display_entry_t bright_panel {
    .display_id = 1,
    .is_builtin = true,
    .original_brightness = 0.75f,
    .original_mirror_of = 0,
  };

  // Still dimmed below threshold -> restore original brightness.
  EXPECT_EQ(sd::resolve_brightness_to_restore(bright_panel, 0.0f), 0.75f);
  EXPECT_EQ(sd::resolve_brightness_to_restore(bright_panel, 0.049f), 0.75f);

  // User manually raised brightness >= 0.05 -> preserve user setting.
  EXPECT_EQ(sd::resolve_brightness_to_restore(bright_panel, 0.05f), std::nullopt);
  EXPECT_EQ(sd::resolve_brightness_to_restore(bright_panel, 0.55f), std::nullopt);

  // Unreadable current brightness or non-finite value -> do not write.
  EXPECT_EQ(sd::resolve_brightness_to_restore(bright_panel, std::nullopt), std::nullopt);
  EXPECT_EQ(sd::resolve_brightness_to_restore(bright_panel, std::numeric_limits<float>::quiet_NaN()), std::nullopt);

  // Display was already effectively off before the session -> leave unchanged.
  const sd::recovery_display_entry_t dark_panel {
    .display_id = 1,
    .is_builtin = true,
    .original_brightness = 0.02f,
    .original_mirror_of = 0,
  };
  EXPECT_EQ(sd::resolve_brightness_to_restore(dark_panel, 0.0f), std::nullopt);

  // Unsupported external monitor -> never write brightness.
  const sd::recovery_display_entry_t external_panel {
    .display_id = 2,
    .is_builtin = false,
    .original_brightness = std::nullopt,
    .original_mirror_of = 0,
  };
  EXPECT_EQ(sd::resolve_brightness_to_restore(external_panel, 0.0f), std::nullopt);
}

TEST(MacosSecondaryDisplayHelpersTest, ResolveMirrorTargetToRestoreHandlesTeardownAndCrashRecovery) {
  const sd::recovery_display_entry_t unmirrored_entry {
    .display_id = 1,
    .is_builtin = true,
    .original_brightness = 0.6f,
    .original_mirror_of = 0,
  };
  const sd::recovery_display_entry_t mirrored_entry {
    .display_id = 2,
    .is_builtin = false,
    .original_brightness = std::nullopt,
    .original_mirror_of = 1,
  };

  // Normal teardown unmirrors display pointing at session virtual ID.
  EXPECT_EQ(sd::resolve_mirror_target_to_restore(unmirrored_entry, 42, 42, {1, 2, 42}, false), 0U);
  // Normal teardown restores prior online mirror master.
  EXPECT_EQ(sd::resolve_mirror_target_to_restore(mirrored_entry, 42, 42, {1, 2, 42}, false), 1U);
  // Prior mirror master offline -> unmirror to 0.
  EXPECT_EQ(sd::resolve_mirror_target_to_restore(mirrored_entry, 42, 42, {2, 42}, false), 0U);
  // User switched mirror target to a different online display -> do not override.
  EXPECT_EQ(sd::resolve_mirror_target_to_restore(unmirrored_entry, 5, 42, {1, 5, 42}, false), std::nullopt);
  // Already unmirrored -> no-op.
  EXPECT_EQ(sd::resolve_mirror_target_to_restore(unmirrored_entry, 0, 42, {1, 42}, false), std::nullopt);

  // Crash recovery unmirrors display pointing at a missing/destroyed display even if ID differs.
  EXPECT_EQ(sd::resolve_mirror_target_to_restore(unmirrored_entry, 77, 42, {1}, true), 0U);
  EXPECT_EQ(sd::resolve_mirror_target_to_restore(mirrored_entry, 77, 42, {1, 2}, true), 1U);
  // Crash recovery leaves a display alone if it is mirroring another currently online physical display.
  EXPECT_EQ(sd::resolve_mirror_target_to_restore(unmirrored_entry, 2, 42, {1, 2}, true), std::nullopt);
}

TEST(MacosSecondaryDisplayHelpersTest, RecoveryJsonRoundTripAndValidation) {
  const sd::recovery_state_t original {
    .schema_version = sd::RECOVERY_SCHEMA_VERSION,
    .virtual_display_id = 42,
    .displays = {
      {.display_id = 1, .is_builtin = true, .original_brightness = 0.625f, .original_mirror_of = 0},
      {.display_id = 2, .is_builtin = false, .original_brightness = std::nullopt, .original_mirror_of = 1},
    },
  };

  const auto serialized = sd::serialize_recovery_state(original);
  const auto parsed = sd::parse_recovery_state(serialized);
  ASSERT_TRUE(parsed.has_value());
  EXPECT_EQ(*parsed, original);

  // Reject malformed or unsupported documents.
  EXPECT_EQ(sd::parse_recovery_state("not json"), std::nullopt);
  EXPECT_EQ(sd::parse_recovery_state("[]"), std::nullopt);
  EXPECT_EQ(sd::parse_recovery_state(R"({"schema_version": 2, "virtual_display_id": 42, "displays": []})"), std::nullopt);
  EXPECT_EQ(sd::parse_recovery_state(R"({"schema_version": 1, "virtual_display_id": 42, "displays": [{"display_id": 0, "is_builtin": true}]})"), std::nullopt);
  EXPECT_EQ(sd::parse_recovery_state(R"({"schema_version": 1, "virtual_display_id": 42, "displays": [{"display_id": 1, "is_builtin": "yes"}]})"), std::nullopt);
  EXPECT_EQ(sd::parse_recovery_state(R"({"schema_version": 1, "virtual_display_id": 42, "displays": [{"display_id": 1, "is_builtin": true, "original_brightness": "bright"}]})"), std::nullopt);
  EXPECT_EQ(sd::parse_recovery_state(R"({"schema_version": 1, "virtual_display_id": 42, "displays": [{"display_id": 1, "is_builtin": true, "original_mirror_of": -1}]})"), std::nullopt);
}

TEST(MacosSecondaryDisplayHelpersTest, RecoveryFileAtomicWriteReadAndRemove) {
  const auto dir = std::filesystem::temp_directory_path() / "sidelantern_test_macos_secondary_recovery";
  const auto file = dir / "nested" / "macos_display_recovery.json";
  auto cleanup = util::fail_guard([&] {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  });

  EXPECT_FALSE(sd::write_recovery_file({}, {}));
  EXPECT_EQ(sd::read_recovery_file({}), std::nullopt);
  EXPECT_EQ(sd::read_recovery_file(file), std::nullopt);

  const sd::recovery_state_t state {
    .schema_version = sd::RECOVERY_SCHEMA_VERSION,
    .virtual_display_id = 55,
    .displays = {
      {.display_id = 1, .is_builtin = true, .original_brightness = 0.5f, .original_mirror_of = 0},
    },
  };
  ASSERT_TRUE(sd::write_recovery_file(file, state));
  EXPECT_TRUE(std::filesystem::exists(file));
  EXPECT_FALSE(std::filesystem::exists(file.string() + ".tmp"));

  const auto loaded = sd::read_recovery_file(file);
  ASSERT_TRUE(loaded.has_value());
  EXPECT_EQ(*loaded, state);

  sd::remove_recovery_file(file);
  EXPECT_FALSE(std::filesystem::exists(file));
  sd::remove_recovery_file({});
}

#ifdef __APPLE__
TEST(MacosSecondaryDisplayTest, RecoverStaleHandlesMissingAndCorruptFilesAndDeactivateIsIdempotent) {
  const auto dir = std::filesystem::temp_directory_path() / "sidelantern_test_macos_secondary_runtime";
  const auto file = dir / "macos_display_recovery.json";
  sd::test_set_recovery_file_path(file);
  auto cleanup = util::fail_guard([&] {
    sd::test_set_recovery_file_path({});
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  });

  EXPECT_FALSE(sd::is_active());
  sd::deactivate_and_restore();
  EXPECT_FALSE(sd::is_active());

  // Missing file is a clean no-op.
  sd::recover_stale_secondary_display();
  EXPECT_FALSE(std::filesystem::exists(file));

  // Corrupt file is deleted safely.
  std::filesystem::create_directories(dir);
  {
    std::ofstream out {file, std::ios::binary | std::ios::trunc};
    out << "{corrupt";
  }
  ASSERT_TRUE(std::filesystem::exists(file));
  sd::recover_stale_secondary_display();
  EXPECT_FALSE(std::filesystem::exists(file));
}
#endif
