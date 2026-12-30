/**
 * @file tests/unit/test_win_synthetic_touch.cpp
 * @brief Cross-platform unit tests for Windows synthetic touchscreen helpers.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <chrono>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

// local includes
#include <src/platform/windows/synthetic_touch_helpers.h>

namespace helpers = platf::windows::synthetic_touch_helpers;

namespace {
  helpers::touch_viewport_t uhd_viewport() {
    return {.offset_x = 0, .offset_y = 0, .width = 3840, .height = 2160};
  }

  std::size_t count_primary_flags(const helpers::touch_frame_t &frame) {
    std::size_t count = 0;
    for (std::size_t index = 0; index < frame.count; ++index) {
      if ((frame.contacts[index].pointer_flags & helpers::flag_primary) != 0U) {
        ++count;
      }
    }
    return count;
  }

  const helpers::touch_contact_frame_t *find_contact(const helpers::touch_frame_t &frame, std::int32_t pointer_id) {
    for (std::size_t index = 0; index < frame.count; ++index) {
      if (frame.contacts[index].pointer_id == pointer_id) {
        return &frame.contacts[index];
      }
    }
    return nullptr;
  }
}  // namespace

TEST(WinSyntheticTouchHelpersTest, SingleTapLifecycleSetsPrimaryConfidenceAndUpdateFlags) {
  helpers::touch_state_machine machine;
  const auto vp = uhd_viewport();

  const auto down = machine.apply_event({
    .kind = helpers::touch_event_kind_e::down,
    .pointer_id = 5,
    .viewport = vp,
    .x = 0.5F,
    .y = 0.5F,
    .pressure = 0.0F,
    .contact_major_px = 24.0F,
    .contact_minor_px = 24.0F,
    .orientation_deg = 0,
  });
  ASSERT_EQ(down.count, 1U);
  EXPECT_EQ(count_primary_flags(down), 1U);
  EXPECT_EQ(machine.primary_pointer_id(), std::optional<std::int32_t> {5});
  EXPECT_EQ(
    down.contacts[0].pointer_flags,
    helpers::flag_inrange | helpers::flag_incontact | helpers::flag_down | helpers::flag_confidence | helpers::flag_primary
  );
  EXPECT_EQ(down.contacts[0].touch_mask, helpers::touch_mask_contactarea);
  EXPECT_EQ(down.contacts[0].pressure, 0U);

  const auto move = machine.apply_event({
    .kind = helpers::touch_event_kind_e::move,
    .pointer_id = 5,
    .viewport = vp,
    .x = 0.51F,
    .y = 0.52F,
    .pressure = 0.5F,
    .contact_major_px = 20.0F,
    .contact_minor_px = 16.0F,
    .orientation_deg = -45,
  });
  ASSERT_EQ(move.count, 1U);
  EXPECT_EQ(
    move.contacts[0].pointer_flags,
    helpers::flag_inrange | helpers::flag_incontact | helpers::flag_update | helpers::flag_confidence | helpers::flag_primary
  );
  EXPECT_EQ(
    move.contacts[0].touch_mask,
    helpers::touch_mask_pressure | helpers::touch_mask_contactarea | helpers::touch_mask_orientation
  );
  EXPECT_EQ(move.contacts[0].pressure, 512U);
  EXPECT_EQ(move.contacts[0].orientation, 315U);

  const auto keepalive = machine.build_keepalive_frame();
  ASSERT_EQ(keepalive.count, 1U);
  EXPECT_EQ(
    keepalive.contacts[0].pointer_flags,
    helpers::flag_inrange | helpers::flag_incontact | helpers::flag_update | helpers::flag_confidence | helpers::flag_primary
  );

  const auto up = machine.apply_event({
    .kind = helpers::touch_event_kind_e::up,
    .pointer_id = 5,
  });
  ASSERT_EQ(up.count, 1U);
  EXPECT_EQ(up.contacts[0].pointer_flags, helpers::flag_up | helpers::flag_confidence | helpers::flag_primary);
  EXPECT_EQ(machine.active_count(), 0U);
  EXPECT_FALSE(machine.primary_pointer_id().has_value());
  EXPECT_TRUE(machine.build_keepalive_frame().empty());
}

TEST(WinSyntheticTouchHelpersTest, MultiTouchPreservesSinglePrimaryAndClearsOnPrimaryRelease) {
  helpers::touch_state_machine machine;
  const auto vp = uhd_viewport();

  const auto down1 = machine.apply_event({
    .kind = helpers::touch_event_kind_e::down,
    .pointer_id = 10,
    .viewport = vp,
    .x = 0.25F,
    .y = 0.25F,
  });
  ASSERT_EQ(down1.count, 1U);
  EXPECT_EQ(machine.primary_pointer_id(), std::optional<std::int32_t> {10});

  const auto down2 = machine.apply_event({
    .kind = helpers::touch_event_kind_e::down,
    .pointer_id = 20,
    .viewport = vp,
    .x = 0.75F,
    .y = 0.75F,
  });
  ASSERT_EQ(down2.count, 2U);
  EXPECT_EQ(count_primary_flags(down2), 1U);
  const auto *c1 = find_contact(down2, 10);
  const auto *c2 = find_contact(down2, 20);
  ASSERT_NE(c1, nullptr);
  ASSERT_NE(c2, nullptr);
  EXPECT_EQ(
    c1->pointer_flags,
    helpers::flag_inrange | helpers::flag_incontact | helpers::flag_update | helpers::flag_confidence | helpers::flag_primary
  );
  EXPECT_EQ(
    c2->pointer_flags,
    helpers::flag_inrange | helpers::flag_incontact | helpers::flag_down | helpers::flag_confidence
  );

  const auto keepalive = machine.build_keepalive_frame();
  ASSERT_EQ(keepalive.count, 2U);
  EXPECT_EQ(count_primary_flags(keepalive), 1U);
  EXPECT_NE(find_contact(keepalive, 10)->pointer_flags & helpers::flag_update, 0U);
  EXPECT_NE(find_contact(keepalive, 10)->pointer_flags & helpers::flag_primary, 0U);
  EXPECT_NE(find_contact(keepalive, 20)->pointer_flags & helpers::flag_update, 0U);
  EXPECT_EQ(find_contact(keepalive, 20)->pointer_flags & helpers::flag_primary, 0U);

  const auto up1 = machine.apply_event({.kind = helpers::touch_event_kind_e::up, .pointer_id = 10});
  ASSERT_EQ(up1.count, 2U);
  EXPECT_EQ(count_primary_flags(up1), 1U);
  EXPECT_EQ(find_contact(up1, 10)->pointer_flags, helpers::flag_up | helpers::flag_confidence | helpers::flag_primary);
  EXPECT_EQ(find_contact(up1, 20)->pointer_flags, helpers::flag_inrange | helpers::flag_incontact | helpers::flag_update | helpers::flag_confidence);
  EXPECT_FALSE(machine.primary_pointer_id().has_value());
  EXPECT_EQ(machine.active_count(), 1U);

  const auto keepalive_after = machine.build_keepalive_frame();
  ASSERT_EQ(keepalive_after.count, 1U);
  EXPECT_EQ(count_primary_flags(keepalive_after), 0U);
  EXPECT_NE(keepalive_after.contacts[0].pointer_flags & helpers::flag_update, 0U);

  // While finger 2 remains active, a new finger 3 must NOT re-acquire PRIMARY mid-gesture.
  const auto down3 = machine.apply_event({
    .kind = helpers::touch_event_kind_e::down,
    .pointer_id = 30,
    .viewport = vp,
    .x = 0.5F,
    .y = 0.5F,
  });
  ASSERT_EQ(down3.count, 2U);
  EXPECT_EQ(count_primary_flags(down3), 0U);
  EXPECT_FALSE(machine.primary_pointer_id().has_value());
  EXPECT_EQ(find_contact(down3, 30)->pointer_flags & helpers::flag_primary, 0U);
  EXPECT_EQ(find_contact(down3, 20)->pointer_flags & helpers::flag_primary, 0U);

  // Once ALL contacts lift (active count reaches 0), the next gesture acquires PRIMARY.
  static_cast<void>(machine.apply_event({.kind = helpers::touch_event_kind_e::up, .pointer_id = 20}));
  EXPECT_EQ(machine.active_count(), 1U);
  static_cast<void>(machine.apply_event({.kind = helpers::touch_event_kind_e::up, .pointer_id = 30}));
  EXPECT_EQ(machine.active_count(), 0U);

  const auto down4 = machine.apply_event({
    .kind = helpers::touch_event_kind_e::down,
    .pointer_id = 40,
    .viewport = vp,
    .x = 0.6F,
    .y = 0.6F,
  });
  ASSERT_EQ(down4.count, 1U);
  EXPECT_EQ(count_primary_flags(down4), 1U);
  EXPECT_EQ(machine.primary_pointer_id(), std::optional<std::int32_t> {40});
  EXPECT_NE(find_contact(down4, 40)->pointer_flags & helpers::flag_primary, 0U);
}

TEST(WinSyntheticTouchHelpersTest, CancelAndCancelAllClearConfidenceAndPrimary) {
  helpers::touch_state_machine machine;
  const auto vp = uhd_viewport();

  static_cast<void>(machine.apply_event({.kind = helpers::touch_event_kind_e::down, .pointer_id = 1, .viewport = vp, .x = 0.1F, .y = 0.1F}));
  const auto cancel_one = machine.apply_event({.kind = helpers::touch_event_kind_e::cancel, .pointer_id = 1});
  ASSERT_EQ(cancel_one.count, 1U);
  EXPECT_EQ(cancel_one.contacts[0].pointer_flags, helpers::flag_canceled | helpers::flag_up | helpers::flag_primary);
  EXPECT_EQ(cancel_one.contacts[0].pointer_flags & helpers::flag_confidence, 0U);
  EXPECT_FALSE(machine.primary_pointer_id().has_value());
  EXPECT_EQ(machine.active_count(), 0U);

  static_cast<void>(machine.apply_event({.kind = helpers::touch_event_kind_e::down, .pointer_id = 2, .viewport = vp, .x = 0.2F, .y = 0.2F}));
  static_cast<void>(machine.apply_event({.kind = helpers::touch_event_kind_e::hover, .pointer_id = 3, .viewport = vp, .x = 0.3F, .y = 0.3F}));
  const auto cancel_all = machine.apply_event({.kind = helpers::touch_event_kind_e::cancel_all});
  ASSERT_EQ(cancel_all.count, 2U);
  EXPECT_EQ(count_primary_flags(cancel_all), 1U);
  EXPECT_EQ(find_contact(cancel_all, 2)->pointer_flags, helpers::flag_canceled | helpers::flag_up | helpers::flag_primary);
  EXPECT_EQ(find_contact(cancel_all, 3)->pointer_flags, helpers::flag_canceled | helpers::flag_update);
  EXPECT_EQ(find_contact(cancel_all, 2)->pointer_flags & helpers::flag_confidence, 0U);
  EXPECT_EQ(find_contact(cancel_all, 3)->pointer_flags & helpers::flag_confidence, 0U);
  EXPECT_EQ(machine.active_count(), 0U);
  EXPECT_FALSE(machine.primary_pointer_id().has_value());
  EXPECT_TRUE(machine.apply_event({.kind = helpers::touch_event_kind_e::cancel_all}).empty());
}

TEST(WinSyntheticTouchHelpersTest, HoverTransitionsDoNotClaimPrimaryUntilDown) {
  helpers::touch_state_machine machine;
  const auto vp = uhd_viewport();

  const auto hover = machine.apply_event({
    .kind = helpers::touch_event_kind_e::hover,
    .pointer_id = 7,
    .viewport = vp,
    .x = 0.4F,
    .y = 0.4F,
    .pressure = 0.5F,
    .contact_major_px = 30.0F,
    .contact_minor_px = 30.0F,
  });
  ASSERT_EQ(hover.count, 1U);
  EXPECT_EQ(hover.contacts[0].pointer_flags, helpers::flag_inrange | helpers::flag_update | helpers::flag_confidence);
  EXPECT_EQ(hover.contacts[0].touch_mask, helpers::touch_mask_none);
  EXPECT_FALSE(machine.primary_pointer_id().has_value());

  const auto hover_keepalive = machine.build_keepalive_frame();
  EXPECT_EQ(hover_keepalive.contacts[0].pointer_flags, helpers::flag_inrange | helpers::flag_update | helpers::flag_confidence);

  const auto down = machine.apply_event({
    .kind = helpers::touch_event_kind_e::down,
    .pointer_id = 7,
    .viewport = vp,
    .x = 0.4F,
    .y = 0.4F,
  });
  EXPECT_EQ(
    down.contacts[0].pointer_flags,
    helpers::flag_inrange | helpers::flag_incontact | helpers::flag_down | helpers::flag_confidence | helpers::flag_primary
  );
  EXPECT_EQ(machine.primary_pointer_id(), std::optional<std::int32_t> {7});

  static_cast<void>(machine.apply_event({.kind = helpers::touch_event_kind_e::hover, .pointer_id = 8, .viewport = vp, .x = 0.6F, .y = 0.6F}));
  const auto leave = machine.apply_event({.kind = helpers::touch_event_kind_e::hover_leave, .pointer_id = 8});
  EXPECT_EQ(find_contact(leave, 8)->pointer_flags, helpers::flag_update | helpers::flag_confidence);
  EXPECT_FALSE(machine.has_contact(8));
}

TEST(WinSyntheticTouchHelpersTest, RejectsNegativeIdsUnknownReleasesAndContactOverflow) {
  helpers::touch_state_machine machine;
  const auto vp = uhd_viewport();

  EXPECT_TRUE(machine.apply_event({.kind = helpers::touch_event_kind_e::down, .pointer_id = -1, .viewport = vp}).empty());
  EXPECT_TRUE(machine.apply_event({.kind = helpers::touch_event_kind_e::up, .pointer_id = 99}).empty());
  EXPECT_TRUE(machine.apply_event({.kind = helpers::touch_event_kind_e::cancel, .pointer_id = 99}).empty());

  for (std::int32_t id = 0; id < static_cast<std::int32_t>(helpers::max_contacts); ++id) {
    EXPECT_FALSE(machine.apply_event({.kind = helpers::touch_event_kind_e::down, .pointer_id = id, .viewport = vp}).empty());
  }
  EXPECT_EQ(machine.active_count(), helpers::max_contacts);
  EXPECT_TRUE(machine.apply_event({.kind = helpers::touch_event_kind_e::down, .pointer_id = 100, .viewport = vp}).empty());

  machine.reset();
  EXPECT_EQ(machine.active_count(), 0U);
  EXPECT_FALSE(machine.primary_pointer_id().has_value());
}

TEST(WinSyntheticTouchHelpersTest, ComputesPixelLocationsInsideViewportBounds) {
  const helpers::touch_viewport_t secondary {.offset_x = -1920, .offset_y = -1080, .width = 3840, .height = 2160};
  const auto top_left = helpers::compute_pixel_location(secondary, -0.5F, std::numeric_limits<float>::quiet_NaN());
  EXPECT_EQ(top_left.x, -1920);
  EXPECT_EQ(top_left.y, -1080);

  const auto bottom_right = helpers::compute_pixel_location(secondary, 1.5F, 1.0F);
  EXPECT_EQ(bottom_right.x, 1919);
  EXPECT_EQ(bottom_right.y, 1079);

  const auto single_px = helpers::compute_pixel_location({.offset_x = 10, .offset_y = 20, .width = 1, .height = 1}, 1.0F, 1.0F);
  EXPECT_EQ(single_px.x, 10);
  EXPECT_EQ(single_px.y, 20);
}

TEST(WinSyntheticTouchHelpersTest, ClampsAndCentersContactAreaAcrossEdgeCases) {
  const helpers::touch_point_t center {.x = 1920, .y = 1080};

  const auto zero = helpers::compute_contact_area(center, 0.0F, 0.0F, 0);
  EXPECT_FALSE(zero.valid);

  const auto negative = helpers::compute_contact_area(center, -5.0F, -2.0F, 0);
  EXPECT_FALSE(negative.valid);

  const auto nan_area = helpers::compute_contact_area(center, std::numeric_limits<float>::quiet_NaN(), 0.0F, 0);
  EXPECT_FALSE(nan_area.valid);

  const auto circular = helpers::compute_contact_area(center, 20.0F, 0.0F, 0);
  ASSERT_TRUE(circular.valid);
  EXPECT_EQ(circular.rect.left, 1910);
  EXPECT_EQ(circular.rect.right, 1930);
  EXPECT_EQ(circular.rect.top, 1070);
  EXPECT_EQ(circular.rect.bottom, 1090);

  const auto oversized = helpers::compute_contact_area(center, 560.0F, 480.0F, 45);
  ASSERT_TRUE(oversized.valid);
  EXPECT_LE(oversized.rect.left, center.x);
  EXPECT_LE(center.x, oversized.rect.right);
  EXPECT_LE(oversized.rect.top, center.y);
  EXPECT_LE(center.y, oversized.rect.bottom);
  EXPECT_LE(oversized.rect.right - oversized.rect.left, static_cast<std::int32_t>(helpers::max_contact_axis_px));
  EXPECT_LE(oversized.rect.bottom - oversized.rect.top, static_cast<std::int32_t>(helpers::max_contact_axis_px));
}

TEST(WinSyntheticTouchHelpersTest, RateLimitsFailureLogsAndCountsSuppressedEvents) {
  using clock_t = helpers::failure_log_limiter::clock_t;
  helpers::failure_log_limiter limiter {std::chrono::milliseconds {2000}};
  const auto t0 = clock_t::now();

  const auto first = limiter.record_failure(t0);
  EXPECT_TRUE(first.should_log);
  EXPECT_EQ(first.suppressed_count, 0U);

  EXPECT_FALSE(limiter.record_failure(t0 + std::chrono::milliseconds {50}).should_log);
  EXPECT_FALSE(limiter.record_failure(t0 + std::chrono::milliseconds {500}).should_log);
  EXPECT_FALSE(limiter.record_failure(t0 + std::chrono::milliseconds {1999}).should_log);

  const auto second = limiter.record_failure(t0 + std::chrono::milliseconds {2000});
  EXPECT_TRUE(second.should_log);
  EXPECT_EQ(second.suppressed_count, 3U);
}

namespace {
  struct mock_touch_backend_t {
    using clock_t = helpers::touch_backend_ops_t::clock_t;

    clock_t::time_point current_time = clock_t::time_point {std::chrono::seconds {100}};
    std::string thread_desktop = "Winlogon";
    std::string input_desktop = "Winlogon";
    int sync_calls = 0;
    int create_calls = 0;
    int destroy_calls = 0;
    std::uintptr_t next_handle = 1;
    std::vector<void *> destroyed_handles;
    std::vector<helpers::touch_frame_t> injected_frames;
    std::vector<void *> injected_handles;
    std::vector<std::string> logs;
    std::vector<helpers::device_create_result_t> create_results;
    std::vector<helpers::inject_result_t> inject_results;

    void advance_ms(std::int64_t ms) {
      current_time += std::chrono::milliseconds {ms};
    }

    helpers::touch_backend_ops_t make_ops() {
      return {
        .sync_desktop = [this]() -> helpers::desktop_sync_result_t {
          ++sync_calls;
          helpers::desktop_sync_result_t res;
          res.old_desktop = thread_desktop;
          res.new_desktop = input_desktop;
          res.synced = true;
          if (!helpers::desktop_names_equal(thread_desktop, input_desktop)) {
            thread_desktop = input_desktop;
            res.switched = true;
          }
          return res;
        },
        .create_device = [this]() -> helpers::device_create_result_t {
          ++create_calls;
          if (!create_results.empty()) {
            auto next = create_results.front();
            create_results.erase(create_results.begin());
            return next;
          }
          return {.handle = reinterpret_cast<void *>(next_handle++), .error_code = 0U};
        },
        .destroy_device = [this](void *handle) {
          ++destroy_calls;
          destroyed_handles.push_back(handle);
        },
        .inject = [this](void *handle, const helpers::touch_frame_t &frame) -> helpers::inject_result_t {
          injected_handles.push_back(handle);
          injected_frames.push_back(frame);
          if (!inject_results.empty()) {
            auto next = inject_results.front();
            inject_results.erase(inject_results.begin());
            return next;
          }
          return {.ok = true, .error_code = 0U};
        },
        .now = [this]() {
          return current_time;
        },
        .log = [this](bool, std::string_view message) {
          logs.emplace_back(message);
        },
      };
    }
  };
}  // namespace

TEST(WinSyntheticTouchHelpersTest, DetectsRecoverableInjectionErrors) {
  EXPECT_TRUE(helpers::should_recover_injection_error(helpers::win32_error_access_denied));
  EXPECT_TRUE(helpers::should_recover_injection_error(helpers::win32_error_invalid_handle));
  EXPECT_FALSE(helpers::should_recover_injection_error(87U));
  EXPECT_FALSE(helpers::should_recover_injection_error(0U));
}

TEST(WinSyntheticTouchHelpersTest, ComparesDesktopNamesCaseInsensitively) {
  EXPECT_TRUE(helpers::desktop_names_equal("Default", "default"));
  EXPECT_TRUE(helpers::desktop_names_equal("Winlogon", "WINLOGON"));
  EXPECT_TRUE(helpers::desktop_names_equal("", ""));
  EXPECT_FALSE(helpers::desktop_names_equal("Default", "Winlogon"));
  EXPECT_FALSE(helpers::desktop_names_equal("Default", "Default2"));
}

TEST(WinSyntheticTouchHelpersTest, RecoveryCooldownAllowsFirstAttemptAndResetsOnSuccess) {
  using clock_t = helpers::recovery_cooldown::clock_t;
  helpers::recovery_cooldown cooldown {std::chrono::milliseconds {750}};
  const auto t0 = clock_t::now();

  EXPECT_TRUE(cooldown.allow_recovery(t0));
  EXPECT_FALSE(cooldown.allow_recovery(t0 + std::chrono::milliseconds {100}));
  EXPECT_FALSE(cooldown.allow_recovery(t0 + std::chrono::milliseconds {749}));
  EXPECT_TRUE(cooldown.allow_recovery(t0 + std::chrono::milliseconds {750}));

  EXPECT_FALSE(cooldown.allow_recovery(t0 + std::chrono::milliseconds {800}));
  cooldown.reset();
  EXPECT_TRUE(cooldown.allow_recovery(t0 + std::chrono::milliseconds {801}));
}

TEST(WinSyntheticTouchSessionTest, RecoversFromError5WithDesktopSyncAndRecreatesDevice) {
  mock_touch_backend_t backend;
  helpers::touch_device_session session {backend.make_ops()};

  session.initialize();
  ASSERT_TRUE(session.has_device());
  EXPECT_EQ(backend.sync_calls, 1);
  EXPECT_EQ(backend.create_calls, 1);

  // Unlock host from Winlogon to Default; old handle fails with ERROR_ACCESS_DENIED (5).
  backend.input_desktop = "Default";
  backend.inject_results.push_back({.ok = false, .error_code = helpers::win32_error_access_denied});
  backend.inject_results.push_back({.ok = true, .error_code = 0U});

  const bool ok = session.submit({
    .kind = helpers::touch_event_kind_e::down,
    .pointer_id = 1,
    .viewport = uhd_viewport(),
    .x = 0.5F,
    .y = 0.5F,
  });

  EXPECT_TRUE(ok);
  EXPECT_TRUE(session.has_device());
  EXPECT_EQ(backend.sync_calls, 2);
  EXPECT_EQ(backend.thread_desktop, "Default");
  EXPECT_EQ(backend.destroy_calls, 1);
  EXPECT_EQ(backend.create_calls, 2);
  ASSERT_EQ(backend.injected_frames.size(), 2U);
  EXPECT_NE(backend.injected_handles[0], backend.injected_handles[1]);
  EXPECT_EQ(
    backend.injected_frames[1].contacts[0].pointer_flags,
    helpers::flag_inrange | helpers::flag_incontact | helpers::flag_down | helpers::flag_confidence | helpers::flag_primary
  );
  EXPECT_EQ(session.active_count(), 1U);
  EXPECT_EQ(session.primary_pointer_id(), std::optional<std::int32_t> {1});

  session.shutdown();
  EXPECT_FALSE(session.has_device());
  EXPECT_EQ(backend.destroy_calls, 2);
}

TEST(WinSyntheticTouchSessionTest, LazilyCreatesDeviceAfterInitialLockScreenFailure) {
  mock_touch_backend_t backend;
  backend.create_results.push_back({.handle = nullptr, .error_code = helpers::win32_error_access_denied});
  helpers::touch_device_session session {backend.make_ops()};

  session.initialize();
  EXPECT_FALSE(session.has_device());
  EXPECT_EQ(backend.create_calls, 1);

  // Release events while device is null must not attempt lazy creation.
  EXPECT_FALSE(session.submit({.kind = helpers::touch_event_kind_e::up, .pointer_id = 1}));
  EXPECT_EQ(backend.create_calls, 1);

  // Immediate touch within cooldown must not hammer CreateSyntheticPointerDevice.
  backend.advance_ms(200);
  EXPECT_FALSE(session.submit({
    .kind = helpers::touch_event_kind_e::down,
    .pointer_id = 1,
    .viewport = uhd_viewport(),
    .x = 0.25F,
    .y = 0.25F,
  }));
  EXPECT_EQ(backend.create_calls, 1);

  // After unlock and cooldown expiration, lazy creation succeeds and injects cleanly.
  backend.input_desktop = "Default";
  backend.advance_ms(600);
  EXPECT_TRUE(session.submit({
    .kind = helpers::touch_event_kind_e::down,
    .pointer_id = 1,
    .viewport = uhd_viewport(),
    .x = 0.25F,
    .y = 0.25F,
  }));
  EXPECT_TRUE(session.has_device());
  EXPECT_EQ(backend.create_calls, 2);
  EXPECT_EQ(backend.thread_desktop, "Default");
  EXPECT_EQ(session.active_count(), 1U);

  session.shutdown();
}

TEST(WinSyntheticTouchSessionTest, RecoversMultiTouchCleanlyAfterMidGestureError5) {
  mock_touch_backend_t backend;
  backend.thread_desktop = "Default";
  backend.input_desktop = "Default";
  helpers::touch_device_session session {backend.make_ops()};
  const auto vp = uhd_viewport();

  session.initialize();
  ASSERT_TRUE(session.submit({.kind = helpers::touch_event_kind_e::down, .pointer_id = 1, .viewport = vp, .x = 0.2F, .y = 0.2F}));
  ASSERT_TRUE(session.submit({.kind = helpers::touch_event_kind_e::down, .pointer_id = 2, .viewport = vp, .x = 0.8F, .y = 0.8F}));
  EXPECT_EQ(session.active_count(), 2U);

  backend.injected_frames.clear();
  backend.inject_results.push_back({.ok = false, .error_code = helpers::win32_error_access_denied});
  backend.inject_results.push_back({.ok = true, .error_code = 0U});

  // Mid-gesture move on finger 1 hits error 5 -> resets stale contacts and restarts finger 1 cleanly as DOWN|PRIMARY.
  EXPECT_TRUE(session.submit({.kind = helpers::touch_event_kind_e::move, .pointer_id = 1, .viewport = vp, .x = 0.25F, .y = 0.25F}));
  ASSERT_EQ(backend.injected_frames.size(), 2U);
  ASSERT_EQ(backend.injected_frames[1].count, 1U);
  EXPECT_EQ(
    backend.injected_frames[1].contacts[0].pointer_flags,
    helpers::flag_inrange | helpers::flag_incontact | helpers::flag_down | helpers::flag_confidence | helpers::flag_primary
  );
  EXPECT_EQ(session.active_count(), 1U);
  EXPECT_EQ(session.primary_pointer_id(), std::optional<std::int32_t> {1});

  // Finger 2's next move re-establishes cleanly as a non-primary DOWN on the new device.
  EXPECT_TRUE(session.submit({.kind = helpers::touch_event_kind_e::move, .pointer_id = 2, .viewport = vp, .x = 0.75F, .y = 0.75F}));
  ASSERT_EQ(backend.injected_frames.back().count, 2U);
  EXPECT_EQ(count_primary_flags(backend.injected_frames.back()), 1U);
  EXPECT_EQ(
    find_contact(backend.injected_frames.back(), 2)->pointer_flags,
    helpers::flag_inrange | helpers::flag_incontact | helpers::flag_down | helpers::flag_confidence
  );
  EXPECT_TRUE(session.keepalive());
  EXPECT_EQ(count_primary_flags(backend.injected_frames.back()), 1U);

  session.shutdown();
}

TEST(WinSyntheticTouchSessionTest, RespectsRecoveryCooldownUnderRepeatedError5) {
  mock_touch_backend_t backend;
  backend.thread_desktop = "Default";
  backend.input_desktop = "Default";
  helpers::touch_device_session session {backend.make_ops()};
  const auto vp = uhd_viewport();

  session.initialize();
  EXPECT_EQ(backend.create_calls, 1);

  // Persistent denials on both initial inject and retry trigger only one recreation within cooldown.
  backend.inject_results.push_back({.ok = false, .error_code = helpers::win32_error_access_denied});
  backend.inject_results.push_back({.ok = false, .error_code = helpers::win32_error_access_denied});
  EXPECT_FALSE(session.submit({.kind = helpers::touch_event_kind_e::down, .pointer_id = 1, .viewport = vp, .x = 0.5F, .y = 0.5F}));
  EXPECT_EQ(backend.create_calls, 2);

  backend.advance_ms(100);
  backend.inject_results.push_back({.ok = false, .error_code = helpers::win32_error_access_denied});
  EXPECT_FALSE(session.submit({.kind = helpers::touch_event_kind_e::down, .pointer_id = 1, .viewport = vp, .x = 0.5F, .y = 0.5F}));
  EXPECT_EQ(backend.create_calls, 2);

  // After cooldown elapses, recovery is allowed once more.
  backend.advance_ms(700);
  backend.inject_results.push_back({.ok = false, .error_code = helpers::win32_error_access_denied});
  backend.inject_results.push_back({.ok = true, .error_code = 0U});
  EXPECT_TRUE(session.submit({.kind = helpers::touch_event_kind_e::down, .pointer_id = 1, .viewport = vp, .x = 0.5F, .y = 0.5F}));
  EXPECT_EQ(backend.create_calls, 3);

  session.shutdown();
}

TEST(WinSyntheticTouchSessionTest, KeepaliveRecoversAndResetsStaleContactsOnError5) {
  mock_touch_backend_t backend;
  helpers::touch_device_session session {backend.make_ops()};

  session.initialize();
  ASSERT_TRUE(session.submit({.kind = helpers::touch_event_kind_e::down, .pointer_id = 3, .viewport = uhd_viewport(), .x = 0.4F, .y = 0.4F}));
  EXPECT_EQ(session.active_count(), 1U);

  backend.input_desktop = "Default";
  backend.inject_results.push_back({.ok = false, .error_code = helpers::win32_error_access_denied});
  EXPECT_FALSE(session.keepalive());
  EXPECT_EQ(backend.thread_desktop, "Default");
  EXPECT_EQ(backend.destroy_calls, 1);
  EXPECT_EQ(backend.create_calls, 2);
  EXPECT_EQ(session.active_count(), 0U);
  EXPECT_FALSE(session.keepalive());

  session.shutdown();
}

TEST(WinSyntheticTouchSessionTest, ShutdownDoesNotRecreateAndInvalidHandleRecoversWhileError87DoesNot) {
  mock_touch_backend_t backend;
  backend.thread_desktop = "Default";
  backend.input_desktop = "Default";
  helpers::touch_device_session session {backend.make_ops()};
  const auto vp = uhd_viewport();

  session.initialize();

  // ERROR_INVALID_HANDLE (6) triggers recovery.
  backend.inject_results.push_back({.ok = false, .error_code = helpers::win32_error_invalid_handle});
  backend.inject_results.push_back({.ok = true, .error_code = 0U});
  EXPECT_TRUE(session.submit({.kind = helpers::touch_event_kind_e::down, .pointer_id = 1, .viewport = vp, .x = 0.1F, .y = 0.1F}));
  EXPECT_EQ(backend.create_calls, 2);

  // ERROR_INVALID_PARAMETER (87) must NOT trigger recovery, and release still clears local state.
  backend.inject_results.push_back({.ok = false, .error_code = 87U});
  EXPECT_FALSE(session.submit({.kind = helpers::touch_event_kind_e::up, .pointer_id = 1}));
  EXPECT_EQ(backend.create_calls, 2);
  EXPECT_EQ(session.active_count(), 0U);

  // Shutdown hitting error 5 cancels once and destroys without recreating a new handle.
  ASSERT_TRUE(session.submit({.kind = helpers::touch_event_kind_e::down, .pointer_id = 2, .viewport = vp, .x = 0.2F, .y = 0.2F}));
  backend.inject_results.push_back({.ok = false, .error_code = helpers::win32_error_access_denied});
  session.shutdown();
  EXPECT_EQ(backend.create_calls, 2);
  EXPECT_EQ(backend.destroy_calls, 2);
  EXPECT_FALSE(session.has_device());
  EXPECT_EQ(session.active_count(), 0U);
}
