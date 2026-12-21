/**
 * @file src/platform/macos/secondary_display.mm
 * @brief Definitions for macOS secondary display mode (virtual mirror master + backlight dimming).
 */

// platform includes
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include <dlfcn.h>
#import <Foundation/Foundation.h>
#include <IOKit/pwr_mgt/IOPMLib.h>

// standard includes
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

// local includes
#include "src/logging.h"
#include "src/platform/common.h"
#include "src/platform/macos/lock_screen.h"
#include "src/platform/macos/secondary_display.h"

namespace platf::macos::secondary_display {
  using namespace std::literals;

  namespace {
    constexpr std::string_view RECOVERY_FILENAME = "macos_display_recovery.json";
    constexpr auto MIRROR_VERIFY_TIMEOUT = 1500ms;
    constexpr auto MIRROR_VERIFY_POLL_INTERVAL = 50ms;

    using get_brightness_fn = int (*)(CGDirectDisplayID, float *);
    using set_brightness_fn = int (*)(CGDirectDisplayID, float);

    /** @brief Dynamically loaded private `DisplayServices.framework` brightness symbols. */
    struct display_services_api_t {
      void *handle {nullptr};  ///< `dlopen` handle kept open for the process lifetime.
      get_brightness_fn get_brightness {nullptr};  ///< Resolved `DisplayServicesGetBrightness` pointer.
      set_brightness_fn set_brightness {nullptr};  ///< Resolved `DisplayServicesSetBrightness` pointer.

      /** @brief Report whether both brightness symbols resolved cleanly. */
      [[nodiscard]] bool available() const {
        return get_brightness != nullptr && set_brightness != nullptr;
      }
    };

    const display_services_api_t &display_services() {
      static const display_services_api_t api = [] {
        display_services_api_t loaded;
        loaded.handle = dlopen("/System/Library/PrivateFrameworks/DisplayServices.framework/DisplayServices", RTLD_LAZY);
        if (!loaded.handle) {
          BOOST_LOG(warning) << "Could not load DisplayServices.framework: "sv << (dlerror() ? dlerror() : "unknown error");
          return loaded;
        }
        loaded.get_brightness = reinterpret_cast<get_brightness_fn>(dlsym(loaded.handle, "DisplayServicesGetBrightness"));
        loaded.set_brightness = reinterpret_cast<set_brightness_fn>(dlsym(loaded.handle, "DisplayServicesSetBrightness"));
        if (!loaded.available()) {
          BOOST_LOG(warning) << "DisplayServices brightness symbols unavailable; physical dimming will be skipped."sv;
        }
        return loaded;
      }();
      return api;
    }

    /** @brief Global state for the active macOS secondary mirror-and-dim session. */
    struct session_state_t {
      std::mutex mutex;  ///< Serializes secondary session activation, re-sync, and teardown.
      bool active {false};  ///< True when a secondary display session is currently active.
      recovery_state_t recovery;  ///< Snapshot of virtual master and touched physical displays.
      IOPMAssertionID sleep_assertion {kIOPMNullAssertionID};  ///< Display-sleep prevention assertion held for the session.
      id sleep_observer {nil};  ///< `NSWorkspaceWillSleepNotification` observer restoring brightness on sleep.
      std::filesystem::path recovery_path;  ///< Path used when the active session persisted recovery state.
#ifdef SUNSHINE_TESTS
      std::filesystem::path test_recovery_path;  ///< Optional test override for the recovery snapshot path.
#endif
    };

    session_state_t &state() {
      static auto *instance = new session_state_t();
      return *instance;
    }

    std::filesystem::path default_recovery_path() {
      return platf::appdata() / RECOVERY_FILENAME;
    }

    std::filesystem::path current_recovery_path_unlocked() {
#ifdef SUNSHINE_TESTS
      if (!state().test_recovery_path.empty()) {
        return state().test_recovery_path;
      }
#endif
      return default_recovery_path();
    }

    std::optional<float> read_brightness(CGDirectDisplayID display_id) {
      const auto &api = display_services();
      if (!api.available() || display_id == kCGNullDirectDisplay) {
        return std::nullopt;
      }
      float value = 0.0f;
      if (api.get_brightness(display_id, &value) != 0 || !std::isfinite(value)) {
        return std::nullopt;
      }
      return std::clamp(value, 0.0f, 1.0f);
    }

    bool write_brightness(CGDirectDisplayID display_id, float brightness) {
      const auto &api = display_services();
      if (!api.available() || display_id == kCGNullDirectDisplay || !std::isfinite(brightness)) {
        return false;
      }
      const float clamped = std::clamp(brightness, 0.0f, 1.0f);
      return api.set_brightness(display_id, clamped) == 0;
    }

    std::vector<CGDirectDisplayID> online_display_ids() {
      std::uint32_t count = 0;
      if (CGGetOnlineDisplayList(0, nullptr, &count) != kCGErrorSuccess || count == 0) {
        return {};
      }
      std::vector<CGDirectDisplayID> ids(count);
      if (CGGetOnlineDisplayList(count, ids.data(), &count) != kCGErrorSuccess || count == 0) {
        return {};
      }
      ids.resize(count);
      return ids;
    }

    bool is_online(const std::vector<CGDirectDisplayID> &online_ids, CGDirectDisplayID display_id) {
      return display_id != kCGNullDirectDisplay && std::ranges::find(online_ids, display_id) != online_ids.end();
    }

    IOPMAssertionID acquire_display_sleep_assertion() {
      IOPMAssertionID assertion = kIOPMNullAssertionID;
      const IOReturn rc = IOPMAssertionCreateWithName(
        kIOPMAssertPreventUserIdleDisplaySleep,
        kIOPMAssertionLevelOn,
        CFSTR("SideLantern secondary display mirror session"),
        &assertion
      );
      if (rc != kIOReturnSuccess) {
        BOOST_LOG(warning) << "IOPMAssertionCreateWithName failed for secondary display session: "sv << rc;
        return kIOPMNullAssertionID;
      }
      return assertion;
    }

    void release_display_sleep_assertion(IOPMAssertionID assertion) {
      if (assertion != kIOPMNullAssertionID) {
        (void) IOPMAssertionRelease(assertion);
      }
    }

    bool apply_mirror_configuration(const std::vector<std::pair<CGDirectDisplayID, CGDirectDisplayID>> &targets) {
      if (targets.empty()) {
        return true;
      }
      CGDisplayConfigRef cfg = nullptr;
      CGError err = CGBeginDisplayConfiguration(&cfg);
      if (err != kCGErrorSuccess || !cfg) {
        BOOST_LOG(error) << "CGBeginDisplayConfiguration failed: "sv << err;
        return false;
      }
      for (const auto &[display_id, mirror_master] : targets) {
        err = CGConfigureDisplayMirrorOfDisplay(cfg, display_id, mirror_master);
        if (err != kCGErrorSuccess) {
          BOOST_LOG(error) << "CGConfigureDisplayMirrorOfDisplay failed for display "sv << display_id
                           << " -> "sv << mirror_master << ": "sv << err;
          (void) CGCancelDisplayConfiguration(cfg);
          return false;
        }
      }
      err = CGCompleteDisplayConfiguration(cfg, kCGConfigureForSession);
      if (err != kCGErrorSuccess) {
        BOOST_LOG(error) << "CGCompleteDisplayConfiguration failed: "sv << err;
        return false;
      }
      return true;
    }

    bool wait_for_mirror_targets(const std::vector<std::pair<CGDirectDisplayID, CGDirectDisplayID>> &expected) {
      const auto deadline = std::chrono::steady_clock::now() + MIRROR_VERIFY_TIMEOUT;
      while (true) {
        const bool all_match = std::ranges::all_of(expected, [](const auto &pair) {
          return CGDisplayMirrorsDisplay(pair.first) == pair.second;
        });
        if (all_match) {
          return true;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
          return false;
        }
        std::this_thread::sleep_for(MIRROR_VERIFY_POLL_INTERVAL);
      }
    }

    void restore_brightness_for_entries(
      const std::vector<recovery_display_entry_t> &entries,
      const std::vector<CGDirectDisplayID> &online_ids,
      std::string_view context
    ) {
      for (const auto &entry : entries) {
        if (!is_online(online_ids, entry.display_id)) {
          continue;
        }
        const auto current = read_brightness(entry.display_id);
        const auto restore_value = resolve_brightness_to_restore(entry, current);
        if (!restore_value) {
          continue;
        }
        if (write_brightness(entry.display_id, *restore_value)) {
          BOOST_LOG(info) << "Restored macOS display brightness ("sv << context << ") for display "sv
                          << entry.display_id << ": "sv << *current << " -> "sv << *restore_value;
        } else {
          BOOST_LOG(warning) << "Failed to restore macOS display brightness ("sv << context << ") for display "sv
                             << entry.display_id << " to "sv << *restore_value;
        }
      }
    }

    void restore_mirror_for_entries(
      const recovery_state_t &recovery,
      const std::vector<CGDirectDisplayID> &online_ids,
      bool is_crash_recovery,
      std::string_view context
    ) {
      std::vector<std::pair<CGDirectDisplayID, CGDirectDisplayID>> restores;
      for (const auto &entry : recovery.displays) {
        if (!is_online(online_ids, entry.display_id)) {
          continue;
        }
        const CGDirectDisplayID current_mirror_of = CGDisplayMirrorsDisplay(entry.display_id);
        const auto target = resolve_mirror_target_to_restore(
          entry,
          current_mirror_of,
          recovery.virtual_display_id,
          online_ids,
          is_crash_recovery
        );
        if (target) {
          restores.emplace_back(entry.display_id, *target);
        }
      }
      if (restores.empty()) {
        return;
      }
      if (apply_mirror_configuration(restores)) {
        (void) wait_for_mirror_targets(restores);
        BOOST_LOG(info) << "Restored macOS display mirror topology ("sv << context << ") for "sv
                        << restores.size() << " display(s)."sv;
      } else {
        BOOST_LOG(warning) << "Failed to restore macOS display mirror topology ("sv << context << ")."sv;
      }
    }
  }  // namespace

  bool is_active() {
    std::lock_guard lock {state().mutex};
    return state().active;
  }

  bool is_brightness_control_available() {
    return display_services().available();
  }

  std::optional<float> get_display_brightness(std::uint32_t display_id) {
    return read_brightness(display_id);
  }

  bool activate_secondary_mirror_and_dim(std::uint32_t virtual_id) {
    if (virtual_id == kCGNullDirectDisplay) {
      BOOST_LOG(error) << "Cannot activate secondary display mirror for invalid virtual display ID 0."sv;
      return false;
    }

    {
      std::lock_guard lock {state().mutex};
      if (state().active && state().recovery.virtual_display_id == virtual_id) {
        // Already active for this virtual display; refresh dimming and return.
        const auto online_ids = online_display_ids();
        for (const auto &entry : state().recovery.displays) {
          if (should_dim_display(entry) && is_online(online_ids, entry.display_id)) {
            if (const auto current = read_brightness(entry.display_id); current && *current >= DIM_RESTORE_THRESHOLD) {
              (void) write_brightness(entry.display_id, 0.0f);
            }
          }
        }
        return true;
      }
    }

    // Ensure any previous session is cleanly torn down before starting a new one.
    deactivate_and_restore();

    // Physical display MUST be awake before CGCompleteDisplayConfiguration to avoid macOS 27.2.1 CGError 1014 timeout.
    (void) platf::macos::lock_screen::wake_display_and_wait();

    IOPMAssertionID assertion = acquire_display_sleep_assertion();

    auto online_ids = online_display_ids();
    // If a virtual display temporarily became CGMainDisplayID(), explicitly wait for physical panels to wake too.
    const auto wake_deadline = std::chrono::steady_clock::now() + MIRROR_VERIFY_TIMEOUT;
    while (std::chrono::steady_clock::now() < wake_deadline) {
      const bool any_physical_asleep = std::ranges::any_of(online_ids, [&](CGDirectDisplayID id) {
        return id != virtual_id && CGDisplayIsAsleep(id) != 0;
      });
      if (!any_physical_asleep) {
        break;
      }
      platf::macos::lock_screen::wake_display();
      std::this_thread::sleep_for(MIRROR_VERIFY_POLL_INTERVAL);
      online_ids = online_display_ids();
    }
    std::vector<online_display_info_t> infos;
    infos.reserve(online_ids.size());
    for (const auto id : online_ids) {
      infos.push_back(online_display_info_t {
        .display_id = id,
        .is_builtin = CGDisplayIsBuiltin(id) != 0,
        .mirror_of = CGDisplayMirrorsDisplay(id),
        .brightness = read_brightness(id),
      });
    }

    const auto physical_entries = select_physical_displays(infos, virtual_id);
    if (physical_entries.empty()) {
      BOOST_LOG(info) << "No online physical displays found; macOS secondary virtual display "sv << virtual_id
                      << " will run without mirroring or dimming."sv;
      std::lock_guard lock {state().mutex};
      state().active = true;
      state().recovery = recovery_state_t {
        .schema_version = RECOVERY_SCHEMA_VERSION,
        .virtual_display_id = virtual_id,
        .displays = {},
      };
      state().sleep_assertion = assertion;
      state().recovery_path.clear();
      return true;
    }

    const recovery_state_t recovery {
      .schema_version = RECOVERY_SCHEMA_VERSION,
      .virtual_display_id = virtual_id,
      .displays = physical_entries,
    };

    std::filesystem::path recovery_path;
    {
      std::lock_guard lock {state().mutex};
      recovery_path = current_recovery_path_unlocked();
    }

    // Persist crash-recovery state atomically BEFORE mutating mirroring or brightness.
    if (!write_recovery_file(recovery_path, recovery)) {
      BOOST_LOG(error) << "Failed to persist macOS display recovery snapshot to "sv << recovery_path
                       << "; aborting secondary display mirror activation."sv;
      release_display_sleep_assertion(assertion);
      return false;
    }

    std::vector<std::pair<CGDirectDisplayID, CGDirectDisplayID>> mirror_targets;
    mirror_targets.reserve(physical_entries.size());
    for (const auto &entry : physical_entries) {
      mirror_targets.emplace_back(entry.display_id, virtual_id);
    }

    if (!apply_mirror_configuration(mirror_targets) || !wait_for_mirror_targets(mirror_targets)) {
      BOOST_LOG(error) << "Failed to mirror physical display(s) onto virtual display "sv << virtual_id
                       << "; rolling back."sv;
      restore_mirror_for_entries(recovery, online_display_ids(), false, "activation rollback");
      remove_recovery_file(recovery_path);
      release_display_sleep_assertion(assertion);
      return false;
    }

    // Dim every physical display with readable DisplayServices brightness to 0.0f.
    // External monitors without DisplayServices support are skipped; never apply software gamma blackout.
    for (const auto &entry : physical_entries) {
      if (!should_dim_display(entry)) {
        BOOST_LOG(info) << "Skipping brightness dimming for non-dimmable macOS display "sv << entry.display_id
                        << " (is_builtin="sv << entry.is_builtin << ")."sv;
        continue;
      }
      if (write_brightness(entry.display_id, 0.0f)) {
        BOOST_LOG(info) << "Dimmed macOS physical display "sv << entry.display_id
                        << " (is_builtin="sv << entry.is_builtin << "): "sv
                        << *entry.original_brightness << " -> 0.0"sv;
      } else {
        BOOST_LOG(warning) << "DisplayServicesSetBrightness(0.0) failed for display "sv << entry.display_id
                           << "; continuing without software gamma blackout."sv;
      }
    }

    id observer = nil;
    @autoreleasepool {
      observer = [[NSWorkspace sharedWorkspace].notificationCenter
        addObserverForName:NSWorkspaceWillSleepNotification
                    object:nil
                     queue:nil
                usingBlock:^(NSNotification *) {
                  // Restore saved brightness immediately on forced sleep (e.g. lid close) so the Mac cannot wake black.
                  std::vector<recovery_display_entry_t> entries_copy;
                  {
                    std::unique_lock lock {state().mutex, std::try_to_lock};
                    if (!lock.owns_lock() || !state().active) {
                      return;
                    }
                    entries_copy = state().recovery.displays;
                  }
                  restore_brightness_for_entries(entries_copy, online_display_ids(), "sleep safety");
                }];
      if (observer) {
        [observer retain];
      }
    }

    {
      std::lock_guard lock {state().mutex};
      state().active = true;
      state().recovery = recovery;
      state().sleep_assertion = assertion;
      state().sleep_observer = observer;
      state().recovery_path = recovery_path;
    }

    BOOST_LOG(info) << "Activated macOS secondary display mirror (virtual master="sv << virtual_id
                    << ", physical displays="sv << physical_entries.size() << ")."sv;
    return true;
  }

  void reapply_dim_if_active() {
    recovery_state_t recovery_copy;
    {
      std::lock_guard lock {state().mutex};
      if (!state().active || state().recovery.displays.empty()) {
        return;
      }
      recovery_copy = state().recovery;
    }

    const auto online_ids = online_display_ids();
    std::vector<std::pair<CGDirectDisplayID, CGDirectDisplayID>> remirror_targets;
    for (const auto &entry : recovery_copy.displays) {
      if (!is_online(online_ids, entry.display_id)) {
        continue;
      }
      if (CGDisplayMirrorsDisplay(entry.display_id) != recovery_copy.virtual_display_id) {
        remirror_targets.emplace_back(entry.display_id, recovery_copy.virtual_display_id);
      }
    }

    if (!remirror_targets.empty()) {
      BOOST_LOG(warning) << "Detected dropped mirror state during secondary mode sync; re-applying mirroring."sv;
      if (apply_mirror_configuration(remirror_targets)) {
        (void) wait_for_mirror_targets(remirror_targets);
      }
    }

    for (const auto &entry : recovery_copy.displays) {
      if (!should_dim_display(entry) || !is_online(online_ids, entry.display_id)) {
        continue;
      }
      if (const auto current = read_brightness(entry.display_id); current && *current >= DIM_RESTORE_THRESHOLD) {
        if (write_brightness(entry.display_id, 0.0f)) {
          BOOST_LOG(info) << "Re-applied zero brightness after mode change for display "sv << entry.display_id
                          << " ("sv << *current << " -> 0.0)."sv;
        }
      }
    }
  }

  void deactivate_and_restore() noexcept {
    try {
      bool was_active = false;
      recovery_state_t recovery_copy;
      IOPMAssertionID assertion = kIOPMNullAssertionID;
      id observer = nil;
      std::filesystem::path recovery_path;

      {
        std::lock_guard lock {state().mutex};
        if (!state().active) {
          return;
        }
        was_active = true;
        state().active = false;
        recovery_copy = std::move(state().recovery);
        state().recovery = {};
        assertion = state().sleep_assertion;
        state().sleep_assertion = kIOPMNullAssertionID;
        observer = state().sleep_observer;
        state().sleep_observer = nil;
        recovery_path = std::move(state().recovery_path);
        state().recovery_path.clear();
      }

      if (!was_active) {
        return;
      }

      // 1. Unregister sleep observer outside the mutex to prevent deadlocking with an in-flight callback.
      if (observer) {
        @autoreleasepool {
          [[NSWorkspace sharedWorkspace].notificationCenter removeObserver:observer];
          [observer release];
        }
      }

      const auto online_ids = online_display_ids();

      // 2. Restore physical display brightness FIRST so panels light up immediately.
      if (!recovery_copy.displays.empty()) {
        restore_brightness_for_entries(recovery_copy.displays, online_ids, "session teardown");
        // 3. Undo mirroring back to each display's prior mirror state.
        restore_mirror_for_entries(recovery_copy, online_ids, false, "session teardown");
      }

      // 4. Release IOPMAssertion preventing display sleep.
      release_display_sleep_assertion(assertion);

      // 5. Remove persisted crash-recovery file.
      if (!recovery_path.empty()) {
        remove_recovery_file(recovery_path);
      }

      BOOST_LOG(info) << "Deactivated macOS secondary display mirror and restored physical display state."sv;
    } catch (const std::exception &err) {
      BOOST_LOG(error) << "Exception while deactivating macOS secondary display mode: "sv << err.what();
    } catch (...) {
      BOOST_LOG(error) << "Unknown exception while deactivating macOS secondary display mode."sv;
    }
  }

  void recover_stale_secondary_display() {
    std::filesystem::path recovery_path;
    {
      std::lock_guard lock {state().mutex};
      recovery_path = current_recovery_path_unlocked();
    }

    std::error_code ec;
    if (!std::filesystem::exists(recovery_path, ec)) {
      return;
    }

    const auto recovered = read_recovery_file(recovery_path);
    if (!recovered) {
      BOOST_LOG(warning) << "Removing corrupt macOS display recovery snapshot at "sv << recovery_path;
      remove_recovery_file(recovery_path);
      return;
    }

    BOOST_LOG(warning) << "Found stale macOS display recovery snapshot at "sv << recovery_path
                       << "; attempting restoration for "sv << recovered->displays.size() << " display(s)."sv;
    const auto online_ids = online_display_ids();
    restore_brightness_for_entries(recovered->displays, online_ids, "crash recovery");
    restore_mirror_for_entries(*recovered, online_ids, true, "crash recovery");
    remove_recovery_file(recovery_path);
  }

#ifdef SUNSHINE_TESTS
  void test_set_recovery_file_path(const std::filesystem::path &path) {
    std::lock_guard lock {state().mutex};
    state().test_recovery_path = path;
  }
#endif
}  // namespace platf::macos::secondary_display
