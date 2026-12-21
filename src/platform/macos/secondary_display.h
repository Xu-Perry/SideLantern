/**
 * @file src/platform/macos/secondary_display.h
 * @brief Declarations for macOS secondary display mode (virtual mirror master + backlight dimming).
 */
#pragma once

// standard includes
#include <cstdint>
#include <filesystem>

// local includes
#include "src/platform/macos/secondary_display_helpers.h"

namespace platf::macos::secondary_display {
  /**
   * @brief Report whether a macOS secondary mirror-and-dim session is currently active.
   *
   * @return True while SideLantern holds an active secondary display mirror session.
   */
  [[nodiscard]] bool is_active();

  /**
   * @brief Query whether `DisplayServices.framework` brightness control is available at runtime.
   *
   * @return True when both `DisplayServicesGetBrightness` and `DisplayServicesSetBrightness` resolved.
   */
  [[nodiscard]] bool is_brightness_control_available();

  /**
   * @brief Read the current hardware backlight brightness for a CoreGraphics display, if supported.
   *
   * @param display_id CoreGraphics display identifier to query.
   * @return Brightness in `[0.0f, 1.0f]`, or `std::nullopt` for unsupported displays (e.g. external HDMI/DP).
   */
  [[nodiscard]] std::optional<float> get_display_brightness(std::uint32_t display_id);

  /**
   * @brief Mirror all online physical displays onto `virtual_id` and dim dimmable panels to zero.
   *
   * Ensures displays are awake, holds an `IOPMAssertion` preventing idle display sleep for the
   * lifetime of the session, atomically writes `macos_display_recovery.json` before mutating
   * display state, configures `virtual_id` as the mirror master, dims displays that expose
   * `DisplayServices` brightness, and registers an `NSWorkspaceWillSleepNotification` observer
   * to restore brightness before system sleep.
   *
   * @param virtual_id Active `CGDirectDisplayID` of the SideLantern virtual display.
   * @return True on success (including headless Macs with no physical displays), false on failure.
   */
  [[nodiscard]] bool activate_secondary_mirror_and_dim(std::uint32_t virtual_id);

  /**
   * @brief Re-verify mirroring and re-apply zero brightness if macOS raised it during a mode change.
   *
   * Safe no-op when no secondary display session is active.
   */
  void reapply_dim_if_active();

  /**
   * @brief Restore physical display brightness, undo mirroring, release assertions, and remove recovery state.
   *
   * Idempotent, thread-safe, and `noexcept` so it can be called safely from destructors and shutdown paths.
   */
  void deactivate_and_restore() noexcept;

  /**
   * @brief Recover brightness and mirror topology left behind by a previous unclean exit.
   *
   * Should be called during macOS platform initialization. Restores brightness only when the saved
   * value was `>= DIM_RESTORE_THRESHOLD` and the display is still dimmed below that threshold,
   * unmirrors displays still bound to a missing/session virtual display, and deletes the recovery file.
   */
  void recover_stale_secondary_display();

#ifdef SUNSHINE_TESTS
  /**
   * @brief Override the recovery file path used during unit tests.
   *
   * @param path Custom file path, or empty to restore the default `platf::appdata()` location.
   */
  void test_set_recovery_file_path(const std::filesystem::path &path);
#endif
}  // namespace platf::macos::secondary_display
