/**
 * @file src/platform/macos/virtual_display.h
 * @brief Declarations for macOS CGVirtualDisplay management.
 */
#pragma once

// standard includes
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platf::macos::virtual_display {
  /** @brief Stable SideLantern device identifier assigned to the default macOS virtual display. */
  inline constexpr std::string_view VIRTUAL_DISPLAY_ID = "macos-virtual-sidelantern";

  /** @brief Prefix for keyed per-client macOS virtual display device identifiers. */
  inline constexpr std::string_view VIRTUAL_DISPLAY_ID_PREFIX = "macos-virtual-sidelantern:";

  /** @brief Instance key representing the default single/manual macOS virtual display. */
  inline constexpr std::string_view DEFAULT_INSTANCE_KEY = "";

  /**
   * @brief Build the stable SideLantern device ID for a virtual display instance key.
   *
   * Returns `VIRTUAL_DISPLAY_ID` for an empty key to preserve single-display and manual toggle
   * compatibility, or `macos-virtual-sidelantern:<key>` for keyed per-client instances.
   *
   * @param key Client or display instance key (empty for the default instance).
   * @return Stable SideLantern device identifier.
   */
  [[nodiscard]] std::string instance_device_id(std::string_view key);

  /**
   * @brief Parse a SideLantern macOS virtual display device ID into its instance key.
   *
   * @param device_id Candidate device ID string.
   * @return Empty string for `VIRTUAL_DISPLAY_ID`, the non-empty suffix for keyed IDs, or `std::nullopt` otherwise.
   */
  [[nodiscard]] std::optional<std::string> parse_instance_key(std::string_view device_id);

  /**
   * @brief Derive a deterministic non-zero `CGVirtualDisplayDescriptor.serialNum` from an instance key.
   *
   * Returns `0x0001` for the empty default key and a non-zero FNV-1a 32-bit hash (avoiding `0x0001`)
   * for keyed instances so macOS persists arrangement and scaling independently per client.
   *
   * @param key Client or display instance key.
   * @return Deterministic non-zero serial number.
   */
  [[nodiscard]] std::uint32_t serial_num_for_key(std::string_view key);

  /** @brief Minimum physical pixel width at which HiDPI 2x scaling is preferred by default. */
  inline constexpr unsigned int HIDPI_MIN_PHYSICAL_WIDTH = 2200;

  /** @brief Maximum horizontal backing pixel width advertised to `CGVirtualDisplayDescriptor`. */
  inline constexpr unsigned int DESCRIPTOR_MAX_PIXELS_WIDE = 7680;

  /** @brief Maximum vertical backing pixel height advertised to `CGVirtualDisplayDescriptor`. */
  inline constexpr unsigned int DESCRIPTOR_MAX_PIXELS_HIGH = 4320;

  /** @brief Display resolution and refresh rate mode for the virtual display. */
  struct mode_t {
    unsigned int width {0};  ///< Pixel width of the virtual display mode.
    unsigned int height {0};  ///< Pixel height of the virtual display mode.
    unsigned int refresh_rate {60};  ///< Refresh rate in Hz.

    /** @brief Compare two modes by dimensions and refresh rate. */
    bool operator==(const mode_t &) const = default;
  };

  /** @brief Aspect-matched `CGVirtualDisplayDescriptor` pixel ceiling and physical panel size. */
  struct descriptor_profile_t {
    unsigned int max_pixels_wide {6016};  ///< Maximum horizontal backing pixel width for `CGVirtualDisplayDescriptor`.
    unsigned int max_pixels_high {3384};  ///< Maximum vertical backing pixel height for `CGVirtualDisplayDescriptor`.
    double size_mm_width {597.0};  ///< Reported physical panel width in millimeters.
    double size_mm_height {336.0};  ///< Reported physical panel height in millimeters.

    /** @brief Compare two descriptor profiles for equality. */
    bool operator==(const descriptor_profile_t &) const = default;
  };

  /** @brief CoreGraphics display mode metadata used for pure HiDPI/LoDPI mode matching. */
  struct cg_mode_candidate_t {
    unsigned int logical_width {0};  ///< Logical desktop width in points (`CGDisplayModeGetWidth`).
    unsigned int logical_height {0};  ///< Logical desktop height in points (`CGDisplayModeGetHeight`).
    unsigned int pixel_width {0};  ///< Backing framebuffer width in pixels (`CGDisplayModeGetPixelWidth`).
    unsigned int pixel_height {0};  ///< Backing framebuffer height in pixels (`CGDisplayModeGetPixelHeight`).
    unsigned int refresh_rate {60};  ///< Rounded refresh rate in Hz.
    bool usable_for_desktop_gui {true};  ///< Whether CoreGraphics marks the mode usable for desktop GUI.

    /**
     * @brief Report whether this candidate uses a HiDPI backing store larger than its logical bounds.
     * @return True when backing pixel width or height exceeds logical width or height.
     */
    [[nodiscard]] bool is_hidpi() const {
      return pixel_width > logical_width || pixel_height > logical_height;
    }
  };

  /** @brief Active CoreGraphics mode metadata including backing pixels, logical points, and source provenance. */
  struct active_cg_mode_t {
    mode_t physical_mode;  ///< Physical backing pixel dimensions and refresh rate.
    unsigned int logical_width {0};  ///< Logical desktop width in points.
    unsigned int logical_height {0};  ///< Logical desktop height in points.
    bool is_hidpi {false};  ///< True when backing pixels exceed logical dimensions.
    bool from_cg_mode {false};  ///< True when read from a non-null `CGDisplayModeRef`, false when synthesized.
  };

  /** @brief Current availability, attachment state, and supported modes of the macOS virtual display. */
  struct status_t {
    bool available {false};  ///< Whether CoreGraphics CGVirtualDisplay classes are available at runtime.
    bool enabled {false};  ///< Whether SideLantern currently owns an active virtual display.
    std::uint32_t display_id {0};  ///< Active CoreGraphics display ID, or zero when disabled.
    std::optional<mode_t> current_mode;  ///< Active display mode, if enabled.
    std::vector<mode_t> modes;  ///< Supported resolution and refresh-rate presets.
  };

  /** @brief Default virtual display mode used when no preference is stored. */
  inline constexpr mode_t DEFAULT_MODE {1920, 1080, 60};

  /**
   * @brief Report whether `CGVirtualDisplay` is available in the current macOS runtime.
   * @return True when all required private CoreGraphics classes are present.
   */
  [[nodiscard]] bool is_available();

  /**
   * @brief List preset modes supported by the SideLantern virtual display.
   * @return Ordered list of preset display modes.
   */
  [[nodiscard]] const std::vector<mode_t> &supported_modes();

  /**
   * @brief Sanitize client-requested stream geometry into a valid `CGVirtualDisplay` mode.
   *
   * Dimensions exceeding `CGVirtualDisplay`'s `3840x2160` ceiling are proportionally scaled down
   * to fit while preserving aspect ratio. Odd dimensions are rounded down to even pixels. Refresh
   * rates outside the supported range are clamped (or defaulted to `DEFAULT_MODE.refresh_rate`
   * when non-positive). Returns `std::nullopt` when width or height is non-positive or falls
   * below minimum bounds after scaling.
   *
   * @param width Client-requested stream width in pixels.
   * @param height Client-requested stream height in pixels.
   * @param refresh_rate Client-requested stream frame rate in Hz.
   * @return Sanitized virtual display mode, or `std::nullopt` when dimensions are invalid.
   */
  [[nodiscard]] std::optional<mode_t> sanitize_requested_mode(int width, int height, int refresh_rate);

  /**
   * @brief Resolve the target virtual display mode for a macOS `extend` stream.
   *
   * Prefers the sanitized client-requested geometry, falling back to a valid saved preference
   * and finally `DEFAULT_MODE`.
   *
   * @param width Client-requested stream width in pixels.
   * @param height Client-requested stream height in pixels.
   * @param refresh_rate Client-requested stream frame rate in Hz.
   * @param preferred_mode Optional saved preference mode to use when client geometry is invalid.
   * @return Valid virtual display mode to apply.
   */
  [[nodiscard]] mode_t resolve_extend_mode(int width, int height, int refresh_rate, std::optional<mode_t> preferred_mode = std::nullopt);

  /**
   * @brief Build the ordered mode list applied to `CGVirtualDisplaySettings` for a primary mode.
   *
   * Places `primary_mode` first and appends all remaining unique presets from `supported_modes()`.
   *
   * @param primary_mode Mode that must be placed first in the settings mode list.
   * @return Deduplicated mode list starting with `primary_mode`.
   */
  [[nodiscard]] std::vector<mode_t> ordered_modes_for_primary(const mode_t &primary_mode);

  /**
   * @brief Determine whether a target physical display mode should default to HiDPI 2x scaling.
   *
   * Modes with even dimensions and physical width >= `HIDPI_MIN_PHYSICAL_WIDTH` (2200px) prefer
   * HiDPI 2x (`logical = target / 2`, `pixel = target`). Smaller modes (such as 1920x1080 or
   * 1280x720) and odd dimensions where exact 2x is unavailable default to 1x LoDPI.
   *
   * @param mode Target physical pixel dimensions and refresh rate.
   * @return True when HiDPI 2x scaling should be preferred for `mode`.
   */
  [[nodiscard]] bool prefer_hidpi_for_mode(const mode_t &mode);

  /**
   * @brief Compute the aspect-matched `CGVirtualDisplayDescriptor` geometry for a target display mode.
   *
   * Standard 16:9 modes up to 6K share the canonical Apple 4K/6K `6016x3384` (`597x336mm`) profile
   * so in-place switches between 1080p, 1440p, 4K, and 5K/6K scaled modes do not recreate the
   * virtual display. Non-16:9 HiDPI modes receive an exact-aspect backing ceiling `>= 3840x2160`
   * (capped at `DESCRIPTOR_MAX_PIXELS_WIDE x DESCRIPTOR_MAX_PIXELS_HIGH`) and Retina physical
   * density (`~218 PPI`) so macOS System Settings -> Displays exposes native visual scaling tiles.
   *
   * @param primary_mode Target physical pixel mode.
   * @return Aspect-matched descriptor pixel ceiling and physical panel dimensions.
   */
  [[nodiscard]] descriptor_profile_t descriptor_profile_for_mode(const mode_t &primary_mode);

  /**
   * @brief Determine whether changing from `current_profile` to `target_mode` requires recreating the virtual display.
   *
   * Returns true only when the display is not mirrored and `descriptor_profile_for_mode(target_mode)`
   * differs from `current_profile` (for example, switching between 16:9 and 19.5:9 mobile aspect
   * ratios). Same-aspect switches (such as `1920x1080 <-> 3840x2160` or `60Hz <-> 120Hz`) return
   * false so they stay in-place via `applySettings:`.
   *
   * @param current_profile Descriptor profile currently attached to the active virtual display.
   * @param target_mode Target physical display mode.
   * @param is_mirrored True when `CGDisplayIsInMirrorSet` reports the display is mirrored.
   * @return True when the `CGVirtualDisplay` should be torn down and recreated with a new descriptor.
   */
  [[nodiscard]] bool should_recreate_descriptor(
    const descriptor_profile_t &current_profile,
    const mode_t &target_mode,
    bool is_mirrored
  );

  /**
   * @brief Build the deduplicated same-aspect logical mode list passed to `CGVirtualDisplaySettings` with `hiDPI = 1`.
   *
   * Places the primary mode's target logical entry first and registers a clean same-aspect HiDPI
   * scaling ladder without mixing foreign aspect ratios into `settings.modes`, so macOS System
   * Settings -> Displays renders native visual scaling tiles ("Larger Text ... More Space"). Every
   * returned entry fits within `descriptor_profile_for_mode(primary_mode)` and
   * `DESCRIPTOR_MAX_PIXELS_WIDE x DESCRIPTOR_MAX_PIXELS_HIGH`.
   *
   * @param primary_mode Target physical mode to prioritize.
   * @return Deduplicated list of same-aspect logical `CGVirtualDisplayMode` entries.
   */
  [[nodiscard]] std::vector<mode_t> hidpi_settings_modes_for_primary(const mode_t &primary_mode);

  /**
   * @brief Select the best CoreGraphics display mode candidate matching a target physical mode.
   *
   * Filters candidates to exact `(pixel_width, pixel_height, refresh_rate)` matches, preferring
   * `is_hidpi() == prefer_hidpi` and desktop-GUI-usable modes first, with graceful fallback to
   * the opposite HiDPI variant if only one variant is published.
   *
   * @param candidates Enumerated CoreGraphics mode candidates.
   * @param target Desired physical pixel dimensions and refresh rate.
   * @param prefer_hidpi Whether a HiDPI 2x mode is preferred over 1x LoDPI.
   * @return Index into `candidates` for the best match, or `std::nullopt` if none match.
   */
  [[nodiscard]] std::optional<std::size_t> select_matching_cg_mode(
    const std::vector<cg_mode_candidate_t> &candidates,
    const mode_t &target,
    bool prefer_hidpi
  );

  /**
   * @brief Check whether a mode has valid backing pixel dimensions and refresh rate for `CGVirtualDisplay`.
   *
   * Accepts even dimensions from `640x480` up to the `7680x4320` descriptor backing ceiling
   * (`DESCRIPTOR_MAX_PIXELS_WIDE x DESCRIPTOR_MAX_PIXELS_HIGH`) and refresh rates within `[30, 120]`,
   * so user-selected System Settings scaled HiDPI presets can be preserved and restored.
   *
   * @param mode Candidate physical backing pixel mode.
   * @return True when `mode` is valid for `CGVirtualDisplay`.
   */
  [[nodiscard]] bool is_valid_backing_mode(const mode_t &mode);

  /**
   * @brief Check whether a CoreGraphics active-mode reading confirms a target physical mode and HiDPI state.
   *
   * Requires `active.from_cg_mode == true` so synthesized readings from `CGDisplayPixelsWide/High`
   * when `CGDisplayCopyDisplayMode` returns null cannot satisfy pre-switch skip or post-switch
   * confirmation checks. Compares full `mode_t` including width, height, and refresh rate.
   *
   * @param active Observed active display mode metadata.
   * @param target Desired physical pixel mode including refresh rate.
   * @param expected_hidpi Expected HiDPI state (`true` for 2x backing, `false` for 1x).
   * @return True only when a real `CGDisplayModeRef` matches `target` and `expected_hidpi`.
   */
  [[nodiscard]] bool active_cg_mode_matches_target(
    const active_cg_mode_t &active,
    const mode_t &target,
    bool expected_hidpi
  );

  /**
   * @brief Determine whether `CGVirtualDisplay` settings must be re-applied before switching modes.
   *
   * Skips redundant `applySettings:` rebuilds only when the display is not mirrored, CoreGraphics
   * mode enumeration is available, the applied `hiDPI` flag matches `desired_hidpi`, and every
   * required logical mode is already registered. While mirrored or when CoreGraphics mode
   * enumeration is unavailable, always returns true so `applySettings:` applies the new primary
   * mode and HiDPI flag directly.
   *
   * @param registered_modes Logical modes currently registered on the virtual display.
   * @param registered_hidpi Whether the currently applied settings enabled `hiDPI`.
   * @param required_modes Logical modes required for the target primary mode.
   * @param desired_hidpi Desired `hiDPI` flag for the target mode.
   * @param is_mirrored True when `CGDisplayIsInMirrorSet` reports the display is mirrored.
   * @param cg_modes_enumerable True when `CGDisplayCopyAllDisplayModes` returned at least one mode.
   * @return True when `[display applySettings:]` must be invoked.
   */
  [[nodiscard]] bool should_reapply_settings(
    const std::vector<mode_t> &registered_modes,
    bool registered_hidpi,
    const std::vector<mode_t> &required_modes,
    bool desired_hidpi,
    bool is_mirrored,
    bool cg_modes_enumerable
  );

  /**
   * @brief Check whether a mirrored display's logical dimensions match a target physical mode.
   *
   * While mirrored on macOS 27.2.1+, `CGDisplayPixelsWide/High` reports logical points rather
   * than backing pixels. This helper accepts exact 2x logical dimensions (`target / 2`) when
   * HiDPI is preferred as well as exact 1x dimensions.
   *
   * @param logical_width Logical display width reported by `CGDisplayPixelsWide`.
   * @param logical_height Logical display height reported by `CGDisplayPixelsHigh`.
   * @param target Target physical display mode.
   * @param prefer_hidpi Whether HiDPI 2x scaling is preferred for `target`.
   * @return True when the logical dimensions match the target mode.
   */
  [[nodiscard]] bool mirrored_logical_size_matches_target(
    unsigned int logical_width,
    unsigned int logical_height,
    const mode_t &target,
    bool prefer_hidpi
  );

  /**
   * @brief Read the current virtual display status and supported modes for the default instance.
   * @return Snapshot of availability, attachment state, active ID, and modes.
   */
  [[nodiscard]] status_t status();

  /**
   * @brief Read the current virtual display status and supported modes for a keyed instance.
   * @param key Client or display instance key (empty for the default instance).
   * @return Snapshot of availability, attachment state, active ID, and modes.
   */
  [[nodiscard]] status_t status(std::string_view key);

  /**
   * @brief Return the active CoreGraphics display ID owned by SideLantern for the default instance, if any.
   * @return Active `CGDirectDisplayID`, or `std::nullopt` when disabled.
   */
  [[nodiscard]] std::optional<std::uint32_t> active_display_id();

  /**
   * @brief Return the active CoreGraphics display ID owned by SideLantern for a keyed instance, if any.
   * @param key Client or display instance key (empty for the default instance).
   * @return Active `CGDirectDisplayID`, or `std::nullopt` when disabled.
   */
  [[nodiscard]] std::optional<std::uint32_t> active_display_id(std::string_view key);

  /**
   * @brief Snapshot all currently active SideLantern-owned macOS virtual displays.
   * @return Pairs of `(device_id, CGDirectDisplayID)` for every active instance.
   */
  [[nodiscard]] std::vector<std::pair<std::string, std::uint32_t>> active_display_ids();

  /**
   * @brief Return the active physical pixel mode if `display_id` is any SideLantern virtual display.
   *
   * Provides a HiDPI-aware physical pixel fallback for capture backends when
   * `CGDisplayCopyDisplayMode` returns null while the virtual display is mirrored.
   *
   * @param display_id CoreGraphics display identifier to query.
   * @return Physical pixel mode of the active virtual display, or `std::nullopt` if `display_id` is not it.
   */
  [[nodiscard]] std::optional<mode_t> active_mode_for_display(std::uint32_t display_id);

  /**
   * @brief Create or update the default SideLantern virtual display with the requested mode.
   * @param requested_mode Optional width, height, and refresh rate; defaults to 1920x1080@60Hz.
   * @return True if the virtual display is active with valid settings.
   */
  [[nodiscard]] bool enable(std::optional<mode_t> requested_mode = std::nullopt);

  /**
   * @brief Create or update a keyed SideLantern virtual display with the requested mode.
   * @param key Client or display instance key (empty for the default instance).
   * @param requested_mode Optional width, height, and refresh rate; defaults to 1920x1080@60Hz.
   * @return True if the virtual display is active with valid settings.
   */
  [[nodiscard]] bool enable(std::string_view key, std::optional<mode_t> requested_mode = std::nullopt);

  /**
   * @brief Update the resolution and refresh rate of the already-active default virtual display without creating one.
   * @param requested_mode Valid target mode to apply.
   * @return True if an active virtual display was updated, false if disabled, invalid, or the update failed.
   */
  [[nodiscard]] bool update_mode(mode_t requested_mode);

  /**
   * @brief Update the resolution and refresh rate of an already-active keyed virtual display without creating one.
   * @param key Client or display instance key (empty for the default instance).
   * @param requested_mode Valid target mode to apply.
   * @return True if an active virtual display was updated, false if disabled, invalid, or the update failed.
   */
  [[nodiscard]] bool update_mode(std::string_view key, mode_t requested_mode);

  /**
   * @brief Destroy the default SideLantern-owned virtual display if currently active.
   * @return True after the virtual display has been released.
   */
  bool disable();

  /**
   * @brief Destroy only the keyed SideLantern-owned virtual display without affecting sibling instances.
   * @param key Client or display instance key (empty for the default instance).
   * @return True after the virtual display has been released.
   */
  bool disable(std::string_view key);

  /**
   * @brief Destroy all active SideLantern-owned macOS virtual displays.
   * @return True after all virtual displays have been released.
   */
  bool disable_all();
}  // namespace platf::macos::virtual_display
