/**
 * @file src/display_device.h
 * @brief Declarations for display device handling.
 */
#pragma once

// standard includes
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// lib includes
#include <display_device/display_power_interface.h>
#include <display_device/types.h>

// forward declarations
namespace platf {
  class deinit_t;
}

namespace config {
  struct video_t;
}

namespace rtsp_stream {
  struct launch_session_t;
}

namespace display_device {
  /**
   * @brief Initialize the implementation and perform the initial state recovery (if needed).
   * @param persistence_filepath File location for reading/saving persistent state.
   * @param video_config User's video related configuration.
   * @returns A deinit_t instance that performs cleanup when destroyed.
   *
   * @examples
   * const config::video_t &video_config { config::video };
   * const auto init_guard { init("/my/persitence/file.state", video_config) };
   * @examples_end
   */
  [[nodiscard]] std::unique_ptr<platf::deinit_t> init(const std::filesystem::path &persistence_filepath, const config::video_t &video_config);

  /**
   * @brief Map the output name to a specific display.
   * @param output_name The user-configurable output name.
   * @returns Mapped display name or empty string if the output name could not be mapped.
   *
   * @examples
   * const auto mapped_name_config { map_output_name(config::video.output_name) };
   * const auto mapped_name_custom { map_output_name("{some-device-id}") };
   * @examples_end
   */
  [[nodiscard]] std::string map_output_name(const std::string &output_name);

  /**
   * @brief Ask the platform to wake displays before detection or capture.
   * @param display_name Platform capture selector.
   * @param timeout Maximum time to wait for platform-specific wake detection.
   * @returns True if the display was already available or the wake request succeeded.
   */
  [[nodiscard]] bool wake_display(const std::string &display_name, std::chrono::milliseconds timeout);

  /**
   * @brief Keep displays awake until the returned guard is destroyed.
   * @param reason Short human-readable reason for the power assertion.
   * @returns A guard owning the platform assertion, or nullptr if unsupported or unavailable.
   */
  [[nodiscard]] std::unique_ptr<DisplayPowerGuardInterface> keep_display_awake(const std::string &reason);

  /**
   * @brief Configure the display device based on the user configuration and the session information.
   * @note This is a convenience method for calling similar method of a different signature.
   *
   * @param video_config User's video related configuration.
   * @param session Session information.
   *
   * @examples
   * const std::shared_ptr<rtsp_stream::launch_session_t> launch_session;
   * const config::video_t &video_config { config::video };
   *
   * configure_display(video_config, *launch_session);
   * @examples_end
   */
  void configure_display(const config::video_t &video_config, const rtsp_stream::launch_session_t &session);

  /**
   * @brief Configure the display device using the provided configuration.
   *
   * In some cases configuring display can fail due to transient issues and
   * we will keep trying every 5 seconds, even if the stream has already started as there was
   * no possibility to apply settings before the stream start.
   *
   * Therefore, there is no return value as we still want to continue with the stream, so that
   * the users can do something about it once they are connected. Otherwise, we might
   * prevent users from logging in at all if we keep failing to apply configuration.
   *
   * @param config Configuration for the display.
   *
   * @examples
   * const SingleDisplayConfiguration valid_config { };
   * configure_display(valid_config);
   * @examples_end
   */
  void configure_display(const SingleDisplayConfiguration &config);

  /**
   * @brief Revert the display configuration and restore the previous state.
   *
   * In case the state could not be restored, by default it will be retried again in 5 seconds
   * (repeating indefinitely until success or until persistence is reset).
   * A recovery that still has settings saved for an unavailable display also keeps retrying
   * until that display returns and those settings are restored.
   *
   * @examples
   * revert_configuration();
   * @examples_end
   */
  void revert_configuration();

  /**
   * @brief Attempt one synchronous bounded revert when no stream capture is claimed and recovery state is pending.
   */
  void flush_pending_revert();

  /**
   * @brief Report whether a SideLantern secondary display recovery snapshot is currently active.
   * @return True when `secondary_display_recovery.json` is loaded and has not yet been verified restored.
   */
  [[nodiscard]] bool has_secondary_recovery();

  /**
   * @brief Reset persisted display state and the captured initial state.
   *
   * This is normally used to get out of the "broken" state where the algorithm wants
   * to restore the initial display state, but it is no longer possible.
   *
   * This could happen if the display is no longer available or the hardware was changed
   * and the device ids no longer match.
   *
   * The user then accepts that Sunshine is not able to restore the state and "agrees" to
   * do it manually.
   *
   * @return True if persistence was reset, false otherwise.
   * @note Whether the function succeeds or fails, any of the scheduled "retries" from
   *       other methods will be stopped to not interfere with the user actions.
   *
   * @examples
   * const auto result = reset_persistence();
   * @examples_end
   */
  [[nodiscard]] bool reset_persistence();

  /**
   * @brief Enumerate the available devices.
   * @return A list of devices.
   *
   * @examples
   * const auto devices = enumerate_devices();
   * @examples_end
   */
  [[nodiscard]] EnumeratedDeviceList enumerate_devices();

  /** @brief Display modes available to paired SideLantern clients. */
  enum class stream_mode_e {
    primary,  ///< Capture the current primary display.
    secondary,  ///< Capture the configured extended display with the primary display disabled.
    extend,  ///< Capture a separate display, activating it for the session if necessary.
  };

  /** @brief An explicit capture target selected for a SideLantern request. */
  struct stream_display_t {
    std::string device_id;  ///< Stable display ID valid for the lifetime of the request.
    std::string display_name;  ///< Current platform capture name used for encoder probing.
    std::string_view reason;  ///< Empty for a valid target, otherwise the protocol failure reason.
    bool needs_activation {false};  ///< The target is available but not yet active in Windows.
    bool is_mttvdd {false};  ///< The target is a managed virtual display target (SideLanternVDD, MttVDD, or macOS virtual display).
    std::optional<Resolution> current_resolution;  ///< Current desktop resolution when the target is active and reports valid dimensions.
    bool already_sole {false};  ///< True when the target is already the sole active primary display and secondary recovery can restore the original monitor.
    bool is_sidelantern_vdd {false};  ///< True when the target is backed by the dynamic on-demand SideLanternVDD driver.
  };

  /** @brief Synthetic stable display ID advertised when the dynamic SideLanternVDD driver is installed. */
  inline constexpr std::string_view SIDELANTERN_VDD_DEVICE_ID {"sidelantern-vdd-dynamic"};
  /** @brief Prefix for per-client keyed dynamic SideLanternVDD device IDs. */
  inline constexpr std::string_view SIDELANTERN_VDD_DEVICE_ID_PREFIX {"sidelantern-vdd-dynamic:"};
  /** @brief Driver identifier reported in `/api/virtual-display` for SideLanternVDD. */
  inline constexpr std::string_view SIDELANTERN_VDD_DRIVER_NAME {"sidelanternvdd"};
  /** @brief Driver identifier reported in `/api/virtual-display` for legacy MttVDD. */
  inline constexpr std::string_view MTTVDD_DRIVER_NAME {"mttvdd"};
  /** @brief Minimum accepted SideLanternVDD width or height in pixels. */
  inline constexpr std::uint32_t DYNAMIC_VDD_MIN_DIMENSION {320U};
  /** @brief Maximum accepted SideLanternVDD width or height in pixels. */
  inline constexpr std::uint32_t DYNAMIC_VDD_MAX_DIMENSION {7680U};
  /** @brief Maximum accepted SideLanternVDD pixel budget (7680x4320). */
  inline constexpr std::uint64_t DYNAMIC_VDD_MAX_PIXELS {7680ULL * 4320ULL};
  /** @brief Minimum accepted SideLanternVDD refresh rate in millihertz (24 Hz). */
  inline constexpr std::uint32_t DYNAMIC_VDD_MIN_REFRESH_MHZ {24000U};
  /** @brief Maximum accepted SideLanternVDD refresh rate in millihertz (500 Hz). */
  inline constexpr std::uint32_t DYNAMIC_VDD_MAX_REFRESH_MHZ {500000U};
  /** @brief Default virtual monitor width when no mode is requested. */
  inline constexpr std::uint32_t DYNAMIC_VDD_DEFAULT_WIDTH {1920U};
  /** @brief Default virtual monitor height when no mode is requested. */
  inline constexpr std::uint32_t DYNAMIC_VDD_DEFAULT_HEIGHT {1080U};
  /** @brief Default virtual monitor refresh rate in millihertz (60 Hz). */
  inline constexpr std::uint32_t DYNAMIC_VDD_DEFAULT_REFRESH_MHZ {60000U};
  /** @brief Maximum printable ASCII characters accepted in SideLanternVDD EDID text fields (excluding NUL). */
  inline constexpr std::size_t DYNAMIC_VDD_MAX_STRING_LEN {13U};

  /** @brief Virtual display backend selection precedence for Windows streaming and status APIs. */
  enum class virtual_display_backend_e {
    none,  ///< No virtual display driver or physical secondary target is available.
    sidelantern_vdd,  ///< Dynamic on-demand SideLanternVDD UMDF/IddCx driver (preferred).
    mttvdd,  ///< Legacy static MttVDD virtual display driver.
    physical,  ///< Physical secondary monitor.
  };

  /** @brief Normalized exact display mode parameters for SideLanternVDD monitor creation. */
  struct dynamic_vdd_mode_t {
    std::uint32_t width {DYNAMIC_VDD_DEFAULT_WIDTH};  ///< Even-aligned horizontal resolution within driver bounds.
    std::uint32_t height {DYNAMIC_VDD_DEFAULT_HEIGHT};  ///< Even-aligned vertical resolution within driver bounds.
    std::uint32_t refresh_mhz {DYNAMIC_VDD_DEFAULT_REFRESH_MHZ};  ///< Refresh rate in millihertz within [24000, 500000].

    /** @brief Compare two normalized dynamic VDD modes for equality. */
    bool operator==(const dynamic_vdd_mode_t &) const = default;
  };

  /**
   * @brief Select the active virtual display backend using SideLantern precedence rules.
   *
   * Precedence: `sidelantern_vdd` > `mttvdd` > `physical` > `none`.
   *
   * @param sidelantern_vdd_ready True when SideLanternVDD is installed and protocol-compatible.
   * @param mttvdd_present True when legacy MttVDD is present.
   * @param has_physical_secondary True when a physical secondary display is available.
   * @return Selected backend identifier.
   */
  [[nodiscard]] virtual_display_backend_e select_virtual_display_backend(
    bool sidelantern_vdd_ready,
    bool mttvdd_present,
    bool has_physical_secondary
  );

  /**
   * @brief Derive a deterministic RFC 4122 UUID v5 (SHA-1) for a client's dynamic virtual monitor.
   *
   * Uses the fixed SideLanternVDD namespace `{6C47B1A8-7A2F-4F36-9B83-1D74C3A5E2B1}` so each
   * authenticated client receives a stable Windows display profile across reconnects. When
   * @p client_id is empty or whitespace-only, derives a stable fallback UUID v5.
   *
   * @param client_id Authenticated client identifier (e.g., paired client UUID or Moonlight `uniqueid`).
   * @return 16-byte UUID in RFC 4122 network byte order with version 5 and variant 1 bits set.
   */
  [[nodiscard]] std::array<std::uint8_t, 16> derive_client_virtual_monitor_guid(std::string_view client_id);

  /**
   * @brief Format a 16-byte RFC 4122 UUID as an uppercase braced GUID string.
   * @param guid 16-byte UUID in network byte order.
   * @return String formatted as `{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}`.
   */
  [[nodiscard]] std::string format_virtual_monitor_guid(const std::array<std::uint8_t, 16> &guid);

  /**
   * @brief Build a deterministic EDID serial string (at most 13 ASCII characters) from a monitor GUID.
   * @param guid 16-byte UUID in network byte order.
   * @return Serial string `"SLV"` followed by the first 10 uppercase hex digits of @p guid.
   */
  [[nodiscard]] std::string make_virtual_monitor_serial(const std::array<std::uint8_t, 16> &guid);

  /**
   * @brief Sanitize an optional client name into a printable ASCII EDID product name (at most 13 characters).
   * @param client_name Friendly client name supplied by pairing metadata.
   * @return Sanitized ASCII name, or `"SideLantern"` when empty or containing no printable ASCII characters.
   */
  [[nodiscard]] std::string make_virtual_monitor_device_name(std::string_view client_name);

  /**
   * @brief Normalize a client-requested resolution and refresh rate for SideLanternVDD creation.
   *
   * Preserves portrait and ultrawide geometries while rounding odd dimensions down to even pixels,
   * clamping each axis to `[320, 7680]`, scaling proportionally if `width * height > 7680 * 4320`,
   * interpreting refresh rates `< 1000` as Hz and `>= 1000` as millihertz, and clamping refresh to
   * `[24000, 500000]` mHz. Non-positive dimensions default to `1920x1080`; non-positive refresh
   * defaults to `60000` mHz (60 Hz).
   *
   * @param req_w Requested width in pixels.
   * @param req_h Requested height in pixels.
   * @param req_fps Requested refresh rate in Hz (`< 1000`) or millihertz (`>= 1000`).
   * @return Normalized mode safe to pass to `SLVDD_IOCTL_ADD_VIRTUAL_DISPLAY`.
   */
  [[nodiscard]] dynamic_vdd_mode_t normalize_dynamic_vdd_mode(int req_w, int req_h, int req_fps);

  /** @brief Ordered teardown callbacks executed when releasing a dynamic SideLanternVDD monitor. */
  struct dynamic_vdd_teardown_ops_t {
    std::function<void()> restore_topology;  ///< Restore physical display topology first.
    std::function<void()> remove_virtual_display;  ///< Detach/remove the virtual monitor via driver IOCTL.
    std::function<void()> stop_watchdog_and_close;  ///< Stop/join the heartbeat thread, then close the driver handle.
  };

  /**
   * @brief Execute dynamic SideLanternVDD teardown in strict safety order.
   *
   * Always invokes `restore_topology` before `remove_virtual_display` so the desktop is never
   * stranded without an active display, then invokes `stop_watchdog_and_close`.
   *
   * @param ops Nullable teardown callback hooks.
   */
  void run_dynamic_vdd_teardown(const dynamic_vdd_teardown_ops_t &ops);

  /**
   * @brief Check whether removing a dynamic virtual monitor would leave the desktop with zero active displays.
   *
   * Returns `false` when `has_secondary_recovery` is true (physical primary recovery has not yet been
   * verified) or when `virtual_device_id` is currently the sole active display in @p devices.
   *
   * @param devices Live enumerated display list.
   * @param virtual_device_id Real Windows CCD device ID of the dynamic virtual monitor.
   * @param has_secondary_recovery True when a secondary display recovery snapshot is still pending.
   * @return True when it is safe to remove the virtual monitor immediately.
   */
  [[nodiscard]] bool can_safely_remove_virtual_display(
    const EnumeratedDeviceList &devices,
    std::string_view virtual_device_id,
    bool has_secondary_recovery
  );

  /**
   * @brief Condition-variable-backed heartbeat thread keeping the SideLanternVDD watchdog alive.
   *
   * Stops and joins promptly on teardown instead of sleeping out the full ping interval.
   */
  class dynamic_vdd_watchdog_t {
  public:
    /** @brief Construct an idle watchdog timer. */
    dynamic_vdd_watchdog_t() = default;

    /** @brief Stop and join any active heartbeat thread on destruction. */
    ~dynamic_vdd_watchdog_t();

    dynamic_vdd_watchdog_t(const dynamic_vdd_watchdog_t &) = delete;
    dynamic_vdd_watchdog_t &operator=(const dynamic_vdd_watchdog_t &) = delete;

    /**
     * @brief Start (or restart) sending keep-alive pings every @p interval.
     *
     * Any previously running thread is stopped and joined before starting the replacement.
     *
     * @param ping_fn Callback invoked on each interval; returning `false` ends the loop.
     * @param interval Delay between consecutive pings.
     */
    void start(std::function<bool()> ping_fn, std::chrono::milliseconds interval);

    /** @brief Wake and join the heartbeat thread if running. */
    void stop();

    /** @brief Report whether the heartbeat thread is currently running. */
    [[nodiscard]] bool is_running() const;

  private:
    mutable std::mutex mutex {};  ///< Guards `stop_requested` and `running` state.
    std::condition_variable cv {};  ///< Wakes the worker thread immediately on stop.
    bool stop_requested {false};  ///< Signals the worker loop to exit.
    bool running {false};  ///< True while the worker thread loop has not finished.
    std::thread worker {};  ///< Background heartbeat thread.
  };

  /** @brief Find the IDs of available virtual display targets managed by SideLantern.
   * @return Stable display IDs for active and inactive virtual outputs.
   */
  [[nodiscard]] StringSet enumerate_mttvdd_targets();

  /** @brief Return the real OS display device IDs of active dynamic multi-virtual-display instances.
   * @return Active sibling virtual display IDs (empty on platforms without dynamic multi-VDD).
   */
  [[nodiscard]] StringSet active_virtual_display_device_ids();

  /** @brief Enumerate display devices normalized for SideLantern stream mode selection.
   * @return Display list including inactive/active SideLantern virtual outputs when supported.
   */
  [[nodiscard]] EnumeratedDeviceList enumerate_stream_devices();

  /** @brief Select a capture target from a snapshot of available displays.
   * @param mode Requested display mode.
   * @param devices Enumerated display topology.
   * @param configured_output Host-selected display ID.
   * @param virtual_targets Verified MttVDD outputs eligible for automatic selection.
   * @param has_secondary_recovery True when a SideLantern secondary display recovery snapshot is pending.
   * @param coexisting_virtual_targets Active sibling virtual display IDs excluded from `other_displays_active` checks.
   * @return Valid display identity or the reason it could not be selected.
   */
  [[nodiscard]] stream_display_t select_stream_display(
    stream_mode_e mode,
    const EnumeratedDeviceList &devices,
    std::string_view configured_output,
    const StringSet &virtual_targets = {},
    bool has_secondary_recovery = false,
    const StringSet &coexisting_virtual_targets = {}
  );

  /** @brief Client-requested stream geometry and HDR preference used when configuring temporary virtual displays. */
  struct stream_request_mode_t {
    int width {0};  ///< Client-requested stream width in pixels.
    int height {0};  ///< Client-requested stream height in pixels.
    int fps {0};  ///< Client-requested stream frame rate in Hz.
    std::optional<bool> enable_hdr;  ///< Optional client HDR request (`true` = HDR, `false` = SDR, `std::nullopt` = leave unchanged).
    std::string client_id {};  ///< Persistent client identifier (`client_uuid` or Moonlight `uniqueid`) for deterministic MonitorGuid derivation.
    std::string client_name {};  ///< Optional friendly client name for virtual monitor EDID product name.
  };

  /** @brief Claim the capture source and apply any temporary display changes required by the mode.
   * @param mode Requested display mode.
   * @param target Selected display identity.
   * @param requested_mode Optional client-requested stream geometry for sizing an `extend` virtual display.
   * @return Lifetime guard, or null when the layout could not be prepared.
   */
  [[nodiscard]] std::shared_ptr<platf::deinit_t> prepare_stream_display(
    stream_mode_e mode,
    const stream_display_t &target,
    std::optional<stream_request_mode_t> requested_mode = std::nullopt
  );

  /**
   * @brief Build the stable dynamic SideLanternVDD device ID for a client key.
   *
   * Returns `SIDELANTERN_VDD_DEVICE_ID` for an empty key to preserve single-display compatibility,
   * or `sidelantern-vdd-dynamic:<client_key>` for keyed multi-instance sessions.
   *
   * @param client_key Persistent client identifier (empty for default/legacy ID).
   * @return Stable SideLanternVDD device ID.
   */
  [[nodiscard]] std::string dynamic_vdd_device_id(std::string_view client_key);

  /**
   * @brief Parse a dynamic SideLanternVDD device ID into its client key.
   *
   * @param device_id Candidate device ID string.
   * @return Empty string for `SIDELANTERN_VDD_DEVICE_ID`, the non-empty suffix for keyed IDs, or `std::nullopt` otherwise.
   */
  [[nodiscard]] std::optional<std::string> parse_dynamic_vdd_key(std::string_view device_id);

  /**
   * @brief Report whether @p device_id refers to any dynamic SideLanternVDD target (default or keyed).
   * @param device_id Candidate device ID string.
   * @return True when @p device_id matches `SIDELANTERN_VDD_DEVICE_ID` or `SIDELANTERN_VDD_DEVICE_ID_PREFIX`.
   */
  [[nodiscard]] bool is_dynamic_vdd_device_id(std::string_view device_id);

  /**
   * @brief Report whether this host supports multiple concurrent per-client virtual displays.
   *
   * Returns true when Windows `SideLanternVDD` is installed/ready or macOS `CGVirtualDisplay` is
   * available at runtime; returns false otherwise (including legacy single-display MttVDD hosts).
   *
   * @return True when multi-virtual-display mode is supported.
   */
  [[nodiscard]] bool supports_multi_virtual_display();

  /**
   * @brief Report whether a keyed multi-virtual-display claim is supported for @p client_id on this host.
   *
   * Returns the platform-specific per-client virtual display ID (`sidelantern-vdd-dynamic:<key>`
   * on Windows SideLanternVDD, `macos-virtual-sidelantern:<key>` on macOS CGVirtualDisplay), or an
   * empty string when multi-virtual-display is unavailable.
   *
   * @param client_id Persistent client identifier (`client_uuid` or Moonlight `uniqueid`).
   * @return Keyed virtual display ID, or empty string when unsupported.
   */
  [[nodiscard]] std::string multi_virtual_display_id_for_client(std::string_view client_id);

  /** @brief Report whether an explicit display request still holds any capture claim.
   * @return True while at least one launch ticket or stream claim is alive.
   */
  [[nodiscard]] bool stream_display_claimed();

  /** @brief Report whether a `secondary` (dim-primary) display claim is currently active.
   * @return True while at least one `secondary` claim is active.
   */
  [[nodiscard]] bool is_secondary_display_claimed();

  /** @brief Report whether a `primary` display claim is currently active.
   * @return True while at least one `primary` claim is active.
   */
  [[nodiscard]] bool is_primary_display_claimed();

  /** @brief Report whether a `secondary` (dim-primary) display claim is currently active.
   * @return True while a `secondary` claim holds ownership.
   */
  [[nodiscard]] bool is_exclusive_secondary_claimed();

  /** @brief Report whether the specified display device ID currently has at least one active claim.
   * @param device_id Display device ID to inspect.
   * @return True when at least one active claim matches @p device_id.
   */
  [[nodiscard]] bool is_display_claimed(std::string_view device_id);

  /** @brief Report whether a display target is actively being promoted from a deferred lock-screen fallback.
   * @param device_id Logical display ID (`required_display_id`).
   * @return True while the deferred unlock watcher is promoting @p device_id.
   */
  [[nodiscard]] bool is_display_target_promoting(std::string_view device_id);

  /** @brief Report whether a display target belongs to a deferred-capable `secondary` claim.
   * @param device_id Logical display ID (`required_display_id`).
   * @return True when @p device_id has an active deferred secondary claim whose capture pool should key on @p device_id.
   */
  [[nodiscard]] bool is_deferred_secondary_target(std::string_view device_id);

  /** @brief Register a targeted capture reinitialization callback for a logical display target.
   *
   * Returns an RAII guard that removes the callback when destroyed, preventing dangling references
   * on capture-pool teardown.
   *
   * @param device_id Logical display ID (`required_display_id`).
   * @param callback Callback invoked outside `display_device` locks when promotion finishes.
   * @return Guard owning the registration, or empty if @p device_id or @p callback is empty.
   */
  [[nodiscard]] std::shared_ptr<void> register_capture_reinit_callback(
    std::string_view device_id,
    std::function<void()> callback
  );

  /** @brief Synchronize a specific active stream's virtual display mode to a mid-stream encoding change.
   *
   * No-op returning `false` when `config::video.virtual_display_sync_resolution` is disabled,
   * the matching claim is missing or not virtual (physical displays are never modified), or the
   * OS mode update fails. When @p display_id is empty, falls back to the single live claim only if
   * exactly one claim is currently registered. Preserves the original pre-stream restore mode saved
   * at launch and updates the initial virtual resolution baseline so `virtual_display_resolutions.json`
   * is not dirtied.
   *
   * @param width Target encoding width in pixels.
   * @param height Target encoding height in pixels.
   * @param fps Target encoding frame rate in Hz.
   * @param display_id Optional target display claim ID (`required_display_id`); empty allows single-claim fallback.
   * @return True when the target virtual display already matched or was updated to the target mode.
   */
  [[nodiscard]] bool sync_active_virtual_display_mode(int width, int height, int fps, std::string_view display_id = {});

  /** @brief Discrete resolution and refresh-rate mode for a virtual display. */
  struct virtual_display_mode_t {
    unsigned int width {0};  ///< Pixel width of the display mode.
    unsigned int height {0};  ///< Pixel height of the display mode.
    unsigned int refresh_rate {0};  ///< Refresh rate in Hz.

    /** @brief Compare two modes by dimensions and refresh rate. */
    bool operator==(const virtual_display_mode_t &) const = default;
  };

  /** @brief Classification of the host's controllable virtual display state. */
  enum class virtual_display_state_e {
    unavailable,  ///< No virtual display target is available.
    ready,  ///< Single controllable virtual display is available and currently detached.
    active,  ///< Single controllable virtual display is active as an independent extended display.
    multiple_targets,  ///< Multiple virtual display targets exist and none is uniquely configured.
    primary_or_sole,  ///< Virtual display is currently the primary or sole active display.
    mirrored,  ///< Virtual display is currently mirrored or duplicated with another display.
  };

  /** @brief Convert a virtual display state enum value to its stable API identifier.
   * @param state Virtual display state classification.
   * @return Lowercase snake_case string identifier.
   */
  [[nodiscard]] std::string_view virtual_display_state_name(virtual_display_state_e state);

  /** @brief Snapshot of a host virtual display's availability, control state, and supported modes. */
  struct virtual_display_status_t {
    bool available {false};  ///< True when at least one virtual display target is present.
    bool controllable {false};  ///< True when SideLantern can safely enable, disable, and change modes.
    bool detected {false};  ///< True when the virtual display driver or target is detected.
    bool enabled {false};  ///< True when the virtual display is currently active on the desktop.
    virtual_display_state_e state {virtual_display_state_e::unavailable};  ///< Detailed control state.
    std::string output_id;  ///< Stable display device ID when a single target is selected.
    std::string display_name;  ///< Current platform display name when active.
    std::string driver;  ///< Optional virtual display driver identifier (`"sidelanternvdd"` or `"mttvdd"`).
    std::optional<virtual_display_mode_t> current_mode;  ///< Active mode when enabled.
    std::vector<virtual_display_mode_t> modes;  ///< Deduplicated sorted supported modes.
  };

  /** @brief Request payload to enable, disable, or change mode of a virtual display. */
  struct virtual_display_request_t {
    bool enabled {false};  ///< Desired attachment state of the virtual display.
    std::optional<unsigned int> width;  ///< Optional target pixel width when enabling or updating mode.
    std::optional<unsigned int> height;  ///< Optional target pixel height when enabling or updating mode.
    std::optional<unsigned int> refresh_rate;  ///< Optional target refresh rate in Hz.
  };

  /** @brief Outcome of applying a virtual display configuration request. */
  struct virtual_display_apply_result_t {
    bool ok {false};  ///< True when the requested state or mode was applied.
    int http_status {200};  ///< Suggested HTTP status code (200, 400, or 409).
    std::string error;  ///< Machine-readable error code when `ok` is false.
  };

  /** @brief Filter, deduplicate, and sort raw virtual display modes.
   * @param raw_modes Unsorted modes that may contain duplicates or invalid values.
   * @return Sorted deduplicated list of valid modes (`width > 0`, `height > 0`, `refresh_rate > 1`).
   */
  [[nodiscard]] std::vector<virtual_display_mode_t> normalize_virtual_display_modes(const std::vector<virtual_display_mode_t> &raw_modes);

  /** @brief Select a supported virtual display mode matching a requested resolution and optional refresh rate.
   * @param supported_modes Supported modes for the virtual display.
   * @param width Requested pixel width.
   * @param height Requested pixel height.
   * @param refresh_rate Optional exact refresh rate in Hz; if omitted, chooses the highest supported refresh rate for `width` x `height`.
   * @return Matching mode, or `std::nullopt` if unsupported.
   */
  [[nodiscard]] std::optional<virtual_display_mode_t> select_virtual_display_mode(
    const std::vector<virtual_display_mode_t> &supported_modes,
    unsigned int width,
    unsigned int height,
    std::optional<unsigned int> refresh_rate = std::nullopt
  );

  /** @brief Select the exact or nearest supported virtual display mode for a client stream request.
   *
   * Rejects non-positive requested dimensions and rounds odd dimensions down to even pixels.
   * Prefers an exact `(width, height)` match, otherwise falls back to same-orientation candidates
   * at least `640x360` ranked by quantized aspect-ratio error (`< 0.03` grouped together), pixel
   * scale error (preferring slight supersampling on ties), and refresh-rate closeness (exact, then
   * smallest `>= req_fps`, then highest `< req_fps`).
   *
   * @param supported_modes Available display modes reported by the virtual display driver.
   * @param req_w Client-requested stream width in pixels.
   * @param req_h Client-requested stream height in pixels.
   * @param req_fps Client-requested stream frame rate in Hz (non-positive selects the highest refresh rate).
   * @return Best matching mode, or `std::nullopt` when inputs are invalid or no eligible mode exists.
   */
  [[nodiscard]] std::optional<virtual_display_mode_t> select_nearest_virtual_display_mode(
    const std::vector<virtual_display_mode_t> &supported_modes,
    int req_w,
    int req_h,
    int req_fps = 0
  );

  /** @brief Compute virtual display control status from a display topology snapshot.
   * @param devices Enumerated display devices.
   * @param virtual_targets Verified virtual display device IDs.
   * @param configured_output Optional configured `output_name` used to disambiguate multiple virtual targets.
   * @param supported_modes Supported modes reported for the active virtual display.
   * @param current_mode Active mode reported for the virtual display, if already queried.
   * @param driver_detected Whether the virtual display driver is present even if no target is currently exposed.
   * @return Evaluated virtual display status snapshot.
   */
  [[nodiscard]] virtual_display_status_t evaluate_virtual_display_status(
    const EnumeratedDeviceList &devices,
    const StringSet &virtual_targets,
    std::string_view configured_output,
    const std::vector<virtual_display_mode_t> &supported_modes = {},
    std::optional<virtual_display_mode_t> current_mode = std::nullopt,
    bool driver_detected = false
  );

  /** @brief Query the current Windows MttVDD virtual display status and supported modes.
   * @param configured_output Configured `output_name` used to disambiguate multiple MttVDD targets.
   * @return Virtual display status snapshot (unavailable on non-Windows platforms).
   */
  [[nodiscard]] virtual_display_status_t windows_virtual_display_status(std::string_view configured_output = {});

  /** @brief Evaluate whether a virtual display mutation must be blocked by active streams or pending layout reverts.
   * @param request Requested virtual display state and optional display mode.
   * @param status Current virtual display status snapshot.
   * @param configured_output Configured `output_name` from Sunshine settings.
   * @param stream_active True when at least one streaming session is currently active.
   * @param active_capture_output Platform display name currently being captured by an active stream.
   * @param display_claimed True when an explicit SideLantern stream display mode holds the capture claim.
   * @param has_pending_restores True when display-device persistence still has unrestored layout state.
   * @return Error result when the mutation must be rejected, or `std::nullopt` when safe to proceed.
   */
  [[nodiscard]] std::optional<virtual_display_apply_result_t> check_virtual_display_mutation_guard(
    const virtual_display_request_t &request,
    const virtual_display_status_t &status,
    std::string_view configured_output,
    bool stream_active,
    std::string_view active_capture_output,
    bool display_claimed,
    bool has_pending_restores
  );

  /** @brief Enable, disable, or change the mode of the Windows MttVDD virtual display.
   * @param request Requested state and optional display mode.
   * @param configured_output Configured `output_name` used to disambiguate multiple targets and check stream usage.
   * @param stream_active True when at least one streaming session is currently active.
   * @param active_capture_output Platform display name currently being captured by an active stream.
   * @return Result indicating success or a structured HTTP error code and reason.
   */
  [[nodiscard]] virtual_display_apply_result_t set_windows_virtual_display(
    const virtual_display_request_t &request,
    std::string_view configured_output = {},
    bool stream_active = false,
    std::string_view active_capture_output = {}
  );

  /** @brief Evaluate whether a macOS virtual display mutation must be blocked by active streams, display claims, or secondary sessions.
   *
   * Rejects all mutations (disable, enable, or mode change) with HTTP 409 `stream_active` when
   * `display_claimed` or `secondary_display_active` is true — independently of `stream_active` —
   * to prevent races during `prepare_stream_display()` before RTSP sessions are populated.
   * Also rejects mutations when an active RTSP stream is currently using the macOS virtual display.
   *
   * @param active_display_id Active macOS virtual `CGDirectDisplayID`, or `std::nullopt` when disabled.
   * @param configured_output Configured `output_name` from Sunshine settings.
   * @param stream_active True when at least one RTSP streaming session is currently active.
   * @param active_capture_output Platform display name currently being captured by an active stream.
   * @param display_claimed True when an explicit SideLantern stream display mode or launch preparation holds the capture claim.
   * @param secondary_display_active True when a macOS secondary mirror-and-dim session is currently active.
   * @return Error result (`http_status = 409`, `error = "stream_active"`) when the mutation must be rejected, or `std::nullopt` when safe to proceed.
   */
  [[nodiscard]] std::optional<virtual_display_apply_result_t> check_macos_virtual_display_mutation_guard(
    std::optional<std::uint32_t> active_display_id,
    std::string_view configured_output,
    bool stream_active,
    std::string_view active_capture_output,
    bool display_claimed,
    bool secondary_display_active
  );

  /** @brief Enable, disable, or change the mode of the macOS `CGVirtualDisplay` while serializing against stream preparation.
   * @param request Requested state and optional display mode.
   * @param configured_output Configured `output_name` from Sunshine settings.
   * @param stream_active True when at least one RTSP streaming session is currently active.
   * @param active_capture_output Platform display name currently being captured by an active stream.
   * @return Result indicating success or a structured HTTP error code and reason.
   */
  [[nodiscard]] virtual_display_apply_result_t set_macos_virtual_display(
    const virtual_display_request_t &request,
    std::string_view configured_output = {},
    bool stream_active = false,
    std::string_view active_capture_output = {}
  );

  /** @brief Result of probing the live active Windows display topology with `SDC_VALIDATE`. */
  struct active_display_config_probe_t {
    long query_status {0};  ///< Win32 status from `GetDisplayConfigBufferSizes` / `QueryDisplayConfig`.
    long validate_status {0};  ///< Win32 status from `SetDisplayConfig(..., SDC_VALIDATE | SDC_USE_SUPPLIED_DISPLAY_CONFIG)`.
    bool has_active_paths {false};  ///< True when at least one active display path was retrieved for validation.
  };

  /**
   * @brief Evaluate whether the Windows display configuration API is accessible.
   *
   * Checks `SDC_VALIDATE | SDC_USE_DATABASE_CURRENT` first. Returns `true` on
   * `ERROR_SUCCESS` (`0`) and `false` immediately on `ERROR_ACCESS_DENIED` (`5`)
   * without invoking the fallback (for example on the `Winlogon` secure desktop).
   * For other non-success codes such as `ERROR_GEN_FAILURE` (`31`) when an unsaved
   * dynamic SideLanternVDD topology is active, falls back to validating the currently
   * active display configuration via `SDC_VALIDATE | SDC_USE_SUPPLIED_DISPLAY_CONFIG`.
   *
   * @param probe_database_current Callback returning the Win32 status of `SDC_VALIDATE | SDC_USE_DATABASE_CURRENT`.
   * @param probe_active_supplied Callback querying and validating active paths via `SDC_VALIDATE | SDC_USE_SUPPLIED_DISPLAY_CONFIG`.
   * @return True when display configuration API calls are permitted in the current desktop context.
   */
  [[nodiscard]] bool evaluate_windows_display_api_availability(
    const std::function<long()> &probe_database_current,
    const std::function<active_display_config_probe_t()> &probe_active_supplied
  );

  /**
   * @brief A tag structure indicating that configuration parsing has failed.
   */
  struct failed_to_parse_tag_t {};

  /**
   * @brief A tag structure indicating that configuration is disabled.
   */
  struct configuration_disabled_tag_t {};

  /**
   * @brief Parse the user configuration and the session information.
   * @param video_config User's video related configuration.
   * @param session Session information.
   * @return Parsed single display configuration or
   *         a tag indicating that the parsing has failed or
   *         a tag indicating that the user does not want to perform any configuration.
   *
   * @examples
   * const std::shared_ptr<rtsp_stream::launch_session_t> launch_session;
   * const config::video_t &video_config { config::video };
   *
   * const auto config { parse_configuration(video_config, *launch_session) };
   * if (const auto *parsed_config { std::get_if<SingleDisplayConfiguration>(&result) }; parsed_config) {
   *    configure_display(*config);
   * }
   * @examples_end
   */
  [[nodiscard]] std::variant<failed_to_parse_tag_t, configuration_disabled_tag_t, SingleDisplayConfiguration> parse_configuration(const config::video_t &video_config, const rtsp_stream::launch_session_t &session);

#ifdef SUNSHINE_TESTS
  class SettingsManagerInterface;
  class SettingsPersistenceInterface;

  /**
   * @brief Create in-memory persistence that records whether settings are still stored.
   * @return Persistence object observed by the revert retry loop.
   */
  [[nodiscard]] std::shared_ptr<SettingsPersistenceInterface> test_make_watched_persistence();

  /**
   * @brief Install a settings manager and the persistence object the revert loop watches.
   * @param manager Settings manager used by later revert calls.
   * @param persistence Persistence object returned by `test_make_watched_persistence()`.
   * @param resolution_file Optional per-profile virtual display settings file.
   * @param apply_virtual_resolution Optional direct virtual display resolution applier.
   */
  void test_install_settings_manager(
    std::unique_ptr<SettingsManagerInterface> manager,
    const std::shared_ptr<SettingsPersistenceInterface> &persistence,
    const std::filesystem::path &resolution_file = {},
    std::function<bool(const std::string &, const Resolution &)> apply_virtual_resolution = {}
  );

  /**
   * @brief Install optional virtual display mode hooks for unit tests.
   * @param enumerate_virtual_modes Live mode enumeration callback keyed by stable device ID.
   * @param apply_virtual_mode Direct resolution and optional refresh-rate applier.
   * @param set_pending_single_display_mode Optional callback receiving the atomic single-display hint.
   */
  void test_set_virtual_display_hooks(
    std::function<std::vector<virtual_display_mode_t>(const std::string &, std::optional<virtual_display_mode_t> &)> enumerate_virtual_modes,
    std::function<bool(const std::string &, const Resolution &, std::optional<unsigned int>)> apply_virtual_mode,
    std::function<void(std::optional<std::pair<std::string, Resolution>>)> set_pending_single_display_mode = {}
  );

  /**
   * @brief Install optional virtual display HDR hooks for unit tests.
   * @param get_virtual_hdr_state Callback returning the virtual display's current HDR state.
   * @param set_virtual_hdr_state Callback applying a requested HDR state to the virtual display.
   */
  void test_set_virtual_display_hdr_hooks(
    std::function<std::optional<HdrState>(const std::string &)> get_virtual_hdr_state,
    std::function<bool(const std::string &, HdrState)> set_virtual_hdr_state
  );

  /**
   * @brief Install optional revert recovery hooks for unit tests.
   * @param try_restore_supplied_topology Callback attempting to restore a saved active topology.
   * @param set_as_primary Callback promoting an active display to primary.
   */
  void test_set_revert_hooks(
    std::function<bool(const std::vector<std::vector<std::string>> &)> try_restore_supplied_topology,
    std::function<bool(const std::string &)> set_as_primary
  );

  /**
   * @brief Override the secondary display recovery snapshot path used by unit tests.
   * @param recovery_file Path to the recovery JSON file, or empty to disable disk persistence in tests.
   */
  void test_set_secondary_recovery_file(const std::filesystem::path &recovery_file);

  /**
   * @brief Report whether a SideLantern secondary recovery snapshot is currently active.
   * @return True when a recovery snapshot is held in memory.
   */
  [[nodiscard]] bool test_has_secondary_recovery();

  /**
   * @brief Register a deferred dynamic virtual display removal callback executed after physical recovery completes.
   * @param callback Callback to run once `try_revert_settings` verifies physical display restoration.
   */
  void test_set_deferred_vdd_removal(std::function<void()> callback);

  /**
   * @brief Report whether a deferred dynamic virtual display removal callback is currently pending.
   * @return True when a callback is queued waiting for physical display recovery.
   */
  [[nodiscard]] bool test_has_deferred_vdd_removal();

  /**
   * @brief Override how long the revert loop waits between device checks.
   * @param interval Delay between attempts. Must be greater than zero.
   */
  void test_set_retry_interval(std::chrono::milliseconds interval);

  /**
   * @brief Override the delayed revert wait duration used by `revert_configuration()`.
   * @param delay Delay applied before the first scheduled attempt of a delayed revert.
   */
  void test_set_config_revert_delay(std::chrono::milliseconds delay);

  /**
   * @brief Report whether another revert attempt is still scheduled.
   * @return True when the revert scheduler will run again.
   */
  [[nodiscard]] bool test_revert_retry_is_scheduled();

  /**
   * @brief Invoke the production secondary-with-siblings topology application helper.
   * @param target_device_id Real device ID of the secondary virtual display.
   * @param sibling_vdd_ids Active sibling extend virtual display IDs that must remain enabled.
   * @param try_restore Optional supplied-topology applier.
   * @param apply_single_display Fallback single-display applier (must never run when siblings exist).
   * @return True when topology application succeeded.
   */
  [[nodiscard]] bool test_apply_secondary_topology_preserving_siblings(
    const std::string &target_device_id,
    const StringSet &sibling_vdd_ids,
    const std::function<bool(const std::vector<std::vector<std::string>> &)> &try_restore,
    const std::function<bool()> &apply_single_display
  );

  /**
   * @brief Invoke the production `is_stream_topology_prepared` invariant check.
   * @param mode Stream mode (`extend` or `secondary`).
   * @param before Topology snapshot before preparation.
   * @param devices Topology snapshot after preparation.
   * @param target_device_id Target display device ID.
   * @param allowed_coexisting_ids Active sibling extend virtual display IDs allowed to coexist.
   * @return True when the topology satisfies all invariants.
   */
  [[nodiscard]] bool test_is_stream_topology_prepared(
    stream_mode_e mode,
    const EnumeratedDeviceList &before,
    const EnumeratedDeviceList &devices,
    const std::string &target_device_id,
    const StringSet &allowed_coexisting_ids = {}
  );

  /**
   * @brief Timing parameters controlling the deferred lock-screen secondary watcher in unit tests.
   */
  struct deferred_secondary_timing_t {
    std::chrono::milliseconds poll_interval {250};  ///< Delay between availability polls.
    std::chrono::milliseconds settle_duration {500};  ///< Sustained available duration required before promotion.
    std::chrono::milliseconds retry_backoff {250};  ///< Delay before retrying after `ApiTemporarilyUnavailable`.
  };

  /**
   * @brief Result returned by a unit-test dynamic SideLanternVDD attach hook.
   */
  struct test_dynamic_vdd_attach_result_t {
    std::string device_id;  ///< Simulated real Windows CCD device ID.
    std::string display_name;  ///< Simulated GDI display name (for example `\\.\DISPLAY5`).
    std::shared_ptr<void> handle;  ///< Opaque test ownership token passed back to teardown.
  };

  /**
   * @brief Optional unit-test hooks simulating dynamic SideLanternVDD attach, teardown, and siblings.
   */
  struct test_dynamic_vdd_hooks_t {
    std::function<std::optional<test_dynamic_vdd_attach_result_t>(const dynamic_vdd_mode_t &, std::string_view, std::string_view)> attach {};  ///< Attaches a simulated dynamic VDD monitor.
    std::function<void(const std::string &, const std::shared_ptr<void> &)> teardown {};  ///< Tears down a simulated dynamic VDD monitor outside locks.
    std::function<StringSet()> sibling_ids {};  ///< Returns active sibling `extend` virtual display IDs.
    std::function<bool(const std::string &)> is_device_still_active {};  ///< Optional override for `can_safely_remove_virtual_display` checks.
  };

  /**
   * @brief Enable or disable the Windows deferred lock-screen secondary gate in unit tests.
   * @param enabled True to enable the gate on non-Windows test builds.
   */
  void test_set_deferred_secondary_enabled(bool enabled);

  /**
   * @brief Install a callback standing in for `DisplayDeviceInterface::isApiAccessAvailable()` in unit tests.
   * @param hook Callback returning whether the display config API is currently accessible.
   */
  void test_set_api_access_available_hook(std::function<bool()> hook);

  /**
   * @brief Override poll, settle, and retry timing for deferred lock-screen secondary watchers in unit tests.
   * @param timing Timing configuration to install.
   */
  void test_set_deferred_secondary_timing(deferred_secondary_timing_t timing);

  /**
   * @brief Install optional simulated dynamic SideLanternVDD hooks for unit tests.
   * @param hooks Hook callbacks (empty resets hooks).
   */
  void test_set_dynamic_vdd_hooks(test_dynamic_vdd_hooks_t hooks);

  /**
   * @brief Report the current deferred secondary promotion state name for @p device_id.
   * @param device_id Logical display ID (`claim_key`).
   * @return `"deferred_primary"`, `"promoting"`, `"promoted"`, `"fallback_primary"`, or empty if absent/non-deferred.
   */
  [[nodiscard]] std::string test_claim_promotion_state(std::string_view device_id);

  /**
   * @brief Verify that concurrent calls to `deferred_secondary_watcher_t::stop()` all wait for worker exit.
   * @return True when both concurrent callers observe the worker finished before returning.
   */
  [[nodiscard]] bool test_verify_concurrent_watcher_stop();

  /**
   * @brief Stop the revert scheduler and drop the test settings manager.
   */
  void test_reset_display_device();
#endif
}  // namespace display_device
