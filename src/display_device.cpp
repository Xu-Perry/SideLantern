/**
 * @file src/display_device.cpp
 * @brief Definitions for display device handling.
 */
// header include
#include "display_device.h"

// standard includes
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <fstream>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <regex>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// lib includes
#include <boost/algorithm/string.hpp>
#include <display_device/audio_context_interface.h>
#include <display_device/file_settings_persistence.h>
#include <display_device/json.h>
#include <display_device/retry_scheduler.h>
#include <display_device/settings_manager_interface.h>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>

// local includes
#include "audio.h"
#include "config.h"
#include "platform/common.h"
#include "rtsp.h"

// platform-specific includes
#ifdef _WIN32
// clang-format off
  // windows.h must precede cfgmgr32.h, setupapi.h, dxgi.h, and sidelantern_vdd.h for base Win32 types.
  #include <windows.h>
// clang-format on

  #include "platform/windows/utf_utils.h"

  #include <cfgmgr32.h>
  #include <display_device/windows/settings_manager.h>
  #include <display_device/windows/win_api_layer.h>
  #include <display_device/windows/win_api_utils.h>
  #include <display_device/windows/win_display_device.h>
  #include <dxgi.h>
  #include <setupapi.h>
  #include <sidelantern_vdd.h>

  static_assert(display_device::DYNAMIC_VDD_MIN_DIMENSION == SLVDD_MIN_DIMENSION, "DYNAMIC_VDD_MIN_DIMENSION mismatch");
  static_assert(display_device::DYNAMIC_VDD_MAX_DIMENSION == SLVDD_MAX_DIMENSION, "DYNAMIC_VDD_MAX_DIMENSION mismatch");
  static_assert(display_device::DYNAMIC_VDD_MAX_PIXELS == SLVDD_MAX_PIXELS, "DYNAMIC_VDD_MAX_PIXELS mismatch");
  static_assert(display_device::DYNAMIC_VDD_MIN_REFRESH_MHZ == SLVDD_MIN_REFRESH_MHZ, "DYNAMIC_VDD_MIN_REFRESH_MHZ mismatch");
  static_assert(display_device::DYNAMIC_VDD_MAX_REFRESH_MHZ == SLVDD_MAX_REFRESH_MHZ, "DYNAMIC_VDD_MAX_REFRESH_MHZ mismatch");
  static_assert(display_device::DYNAMIC_VDD_MAX_STRING_LEN + 1 == SLVDD_STRING_FIELD_LEN, "DYNAMIC_VDD_MAX_STRING_LEN mismatch");
#endif

#ifdef __APPLE__
  #include "platform/macos/lock_screen.h"
  #include "platform/macos/secondary_display.h"
  #include "platform/macos/virtual_display.h"

  #include <display_device/macos/display_power.h>
  #include <display_device/macos/mac_api_layer.h>
  #include <display_device/macos/mac_display_device.h>
  #include <display_device/macos/settings_manager.h>
#endif

namespace display_device {
  namespace {
    constexpr std::chrono::milliseconds DEFAULT_RETRY_INTERVAL {5000};
    constexpr std::chrono::milliseconds SLOW_DISPLAY_API_THRESHOLD {2000};
    constexpr std::array<std::chrono::milliseconds, 3> REVERT_BACKOFF_INTERVALS {
      std::chrono::milliseconds {2000},
      std::chrono::milliseconds {5000},
      std::chrono::milliseconds {10000},
    };

    /**
     * @brief Log a warning when a display device API call is slow or failed.
     * @param operation Short operation label for diagnostics.
     * @param elapsed Elapsed wall-clock duration of the call.
     * @param failed True when the call failed regardless of elapsed time.
     * @param detail Optional extra diagnostic detail such as `ApplyResult` name.
     */
    void log_slow_or_failed_display_api(
      const std::string_view operation,
      const std::chrono::milliseconds elapsed,
      const bool failed,
      const std::string_view detail = {}
    ) {
      if (!failed && elapsed <= SLOW_DISPLAY_API_THRESHOLD) {
        return;
      }
      if (detail.empty()) {
        BOOST_LOG(warning) << "Display API " << operation << " took " << elapsed.count()
                           << "ms" << (failed ? " (failed)." : ".");
      } else {
        BOOST_LOG(warning) << "Display API " << operation << " took " << elapsed.count()
                           << "ms (" << detail << ").";
      }
    }

    using topology_groups_t = std::vector<std::vector<std::string>>;

    /** @brief SideLantern-owned snapshot used to recover from secondary-only display sessions. */
    struct secondary_display_recovery_t {
      topology_groups_t original_topology;  ///< Active topology groups captured before entering secondary mode.
      std::string original_primary_device_id;  ///< Stable device ID of the primary display before entering secondary mode.
      std::string virtual_device_id;  ///< Stable device ID of the secondary/virtual display used for the session.
    };

    /**
     * @brief Load a persisted secondary display recovery snapshot from JSON.
     * @param path File path to read.
     * @return Parsed recovery snapshot when valid, otherwise `std::nullopt`.
     */
    std::optional<secondary_display_recovery_t> load_secondary_recovery_file(const std::filesystem::path &path) {
      if (path.empty()) {
        return std::nullopt;
      }
      std::ifstream file {path, std::ios::binary};
      if (!file) {
        return std::nullopt;
      }
      const auto json = nlohmann::json::parse(file, nullptr, false);
      if (!json.is_object()) {
        return std::nullopt;
      }
      const auto topology_it = json.find("original_topology");
      const auto primary_it = json.find("original_primary_device_id");
      const auto virtual_it = json.find("virtual_device_id");
      if (topology_it == json.end() || !topology_it->is_array() || topology_it->empty() ||
          primary_it == json.end() || !primary_it->is_string()) {
        return std::nullopt;
      }
      const std::string primary_id = primary_it->get<std::string>();
      if (primary_id.empty()) {
        return std::nullopt;
      }
      topology_groups_t topology;
      topology.reserve(topology_it->size());
      for (const auto &group_json : *topology_it) {
        if (!group_json.is_array() || group_json.empty()) {
          return std::nullopt;
        }
        std::vector<std::string> group;
        group.reserve(group_json.size());
        for (const auto &id_json : group_json) {
          if (!id_json.is_string()) {
            return std::nullopt;
          }
          auto id = id_json.get<std::string>();
          if (id.empty()) {
            return std::nullopt;
          }
          group.push_back(std::move(id));
        }
        topology.push_back(std::move(group));
      }
      std::string virtual_id;
      if (virtual_it != json.end() && virtual_it->is_string()) {
        virtual_id = virtual_it->get<std::string>();
      }
      return secondary_display_recovery_t {
        .original_topology = std::move(topology),
        .original_primary_device_id = primary_id,
        .virtual_device_id = std::move(virtual_id),
      };
    }

    /**
     * @brief Atomically persist a secondary display recovery snapshot to JSON.
     * @param path File path to write.
     * @param recovery Snapshot data to serialize.
     */
    void save_secondary_recovery_file(const std::filesystem::path &path, const secondary_display_recovery_t &recovery) {
      if (path.empty()) {
        return;
      }
      const nlohmann::json json {
        {"original_topology", recovery.original_topology},
        {"original_primary_device_id", recovery.original_primary_device_id},
        {"virtual_device_id", recovery.virtual_device_id},
      };
      auto temporary = path;
      temporary += ".tmp";
      std::ofstream file {temporary, std::ios::binary | std::ios::trunc};
      file << json.dump(2) << '\n';
      file.close();
      std::error_code error;
      if (file) {
        std::filesystem::rename(temporary, path, error);
        if (!error) {
          return;
        }
      }
      BOOST_LOG(warning) << "Could not persist secondary display recovery snapshot at " << path;
      std::filesystem::remove(temporary, error);
    }

    /**
     * @brief Remove the persisted secondary display recovery snapshot file if present.
     * @param path File path to remove.
     */
    void remove_secondary_recovery_file(const std::filesystem::path &path) {
      if (path.empty()) {
        return;
      }
      std::error_code error;
      std::filesystem::remove(path, error);
      if (error) {
        BOOST_LOG(warning) << "Could not remove secondary display recovery snapshot at " << path << ": " << error.message();
      }
    }

    /**
     * @brief Thread-safe leaf container for the active secondary display recovery snapshot and its backing file.
     *
     * Lock ordering: this mutex is always a leaf lock and must never call back into `DD_DATA.mutex`
     * or `RetryScheduler`.
     */
    class secondary_recovery_state_t {
    public:
      /**
       * @brief Configure the backing file path and optionally load an existing recovery snapshot from disk.
       * @param path Backing JSON file path, or empty for memory-only tracking.
       * @param load_existing When true, load any valid recovery snapshot currently stored at `path`.
       */
      void set_file(std::filesystem::path path, const bool load_existing) {
        std::lock_guard lock {mutex};
        file_path = std::move(path);
        snapshot = load_existing ? load_secondary_recovery_file(file_path) : std::nullopt;
      }

      /**
       * @brief Return a copy of the currently active recovery snapshot.
       * @return Snapshot if active, otherwise `std::nullopt`.
       */
      [[nodiscard]] std::optional<secondary_display_recovery_t> get() const {
        std::lock_guard lock {mutex};
        return snapshot;
      }

      /**
       * @brief Report whether a recovery snapshot is currently active.
       * @return True when a snapshot is held in memory.
       */
      [[nodiscard]] bool has_recovery() const {
        std::lock_guard lock {mutex};
        return snapshot.has_value();
      }

      /**
       * @brief Store a recovery snapshot in memory and persist it when a backing file is configured.
       * @param next Recovery snapshot to save.
       */
      void store(secondary_display_recovery_t next) {
        std::lock_guard lock {mutex};
        snapshot = std::move(next);
        if (!file_path.empty()) {
          save_secondary_recovery_file(file_path, *snapshot);
        }
      }

      /**
       * @brief Clear the recovery snapshot from memory and remove its backing file.
       */
      void clear() {
        std::lock_guard lock {mutex};
        snapshot.reset();
        if (!file_path.empty()) {
          remove_secondary_recovery_file(file_path);
        }
      }

    private:
      mutable std::mutex mutex {};  ///< Leaf mutex guarding `file_path` and `snapshot`.
      std::filesystem::path file_path {};  ///< Backing JSON file path for crash/reboot recovery.
      std::optional<secondary_display_recovery_t> snapshot {};  ///< Active recovery snapshot, if any.
    };

    /**
     * @brief Build active topology groups from an enumerated display list by grouping displays that share an origin.
     * @param devices Enumerated display snapshot.
     * @return Topology groups containing active display device IDs.
     */
    topology_groups_t build_topology_from_devices(const EnumeratedDeviceList &devices) {
      std::vector<std::pair<Point, std::size_t>> origin_to_index;
      topology_groups_t topology;
      for (const auto &device : devices) {
        if (!device.m_info || device.m_device_id.empty()) {
          continue;
        }
        const auto it = std::ranges::find_if(origin_to_index, [&](const auto &entry) {
          return entry.first == device.m_info->m_origin_point;
        });
        if (it == origin_to_index.end()) {
          origin_to_index.emplace_back(device.m_info->m_origin_point, topology.size());
          topology.push_back({device.m_device_id});
        } else {
          topology[it->second].push_back(device.m_device_id);
        }
      }
      return topology;
    }

    /**
     * @brief Check whether a display device ID is currently active in the snapshot.
     * @param devices Enumerated display snapshot.
     * @param device_id Stable display device ID to look up.
     * @return True when the device is present and active.
     */
    bool is_device_active(const EnumeratedDeviceList &devices, std::string_view device_id) {
      return !device_id.empty() && std::ranges::any_of(devices, [&](const auto &device) {
        return device.m_device_id == device_id && device.m_info.has_value();
      });
    }

    /**
     * @brief Check whether a display device ID is currently active and marked primary.
     * @param devices Enumerated display snapshot.
     * @param device_id Stable display device ID to look up.
     * @return True when the device is present, active, and primary.
     */
    bool is_device_active_and_primary(const EnumeratedDeviceList &devices, std::string_view device_id) {
      return !device_id.empty() && std::ranges::any_of(devices, [&](const auto &device) {
        return device.m_device_id == device_id && device.m_info.has_value() && device.m_info->m_primary;
      });
    }

    /**
     * @brief Check whether a display device ID is enumerated (active or inactive) in the snapshot.
     * @param devices Enumerated display snapshot.
     * @param device_id Stable display device ID to look up.
     * @return True when the device is present in `devices`.
     */
    bool is_device_enumerated(const EnumeratedDeviceList &devices, std::string_view device_id) {
      return !device_id.empty() && std::ranges::any_of(devices, [&](const auto &device) {
        return device.m_device_id == device_id;
      });
    }

    /**
     * @brief Return whether any device required by a secondary recovery snapshot is missing from enumeration.
     * @param devices Enumerated display snapshot.
     * @param recovery Saved secondary display recovery snapshot.
     * @return True when at least one device from `original_topology` (or `original_primary_device_id`) is not enumerated.
     */
    bool any_recovery_device_missing(const EnumeratedDeviceList &devices, const secondary_display_recovery_t &recovery) {
      if (!recovery.original_primary_device_id.empty() && !is_device_enumerated(devices, recovery.original_primary_device_id)) {
        return true;
      }
      for (const auto &group : recovery.original_topology) {
        for (const auto &id : group) {
          if (!is_device_enumerated(devices, id)) {
            return true;
          }
        }
      }
      return false;
    }

    /**
     * @brief Filter a saved recovery topology down to the subset of devices currently enumerated.
     * @param devices Enumerated display snapshot.
     * @param recovery Saved secondary display recovery snapshot.
     * @return Filtered topology containing only enumerated displays, ensuring the original primary is included when enumerated.
     */
    topology_groups_t build_available_recovery_topology(const EnumeratedDeviceList &devices, const secondary_display_recovery_t &recovery) {
      topology_groups_t filtered;
      bool primary_included = false;
      for (const auto &group : recovery.original_topology) {
        std::vector<std::string> available_group;
        for (const auto &id : group) {
          if (is_device_enumerated(devices, id)) {
            if (id == recovery.original_primary_device_id) {
              primary_included = true;
            }
            available_group.push_back(id);
          }
        }
        if (!available_group.empty()) {
          filtered.push_back(std::move(available_group));
        }
      }
      if (!primary_included && is_device_enumerated(devices, recovery.original_primary_device_id)) {
        filtered.insert(filtered.begin(), {recovery.original_primary_device_id});
      }
      return filtered;
    }

    /**
     * @brief Synthesize a recovery snapshot from inactive non-virtual display(s) when already stuck on a sole virtual display.
     * @param devices Enumerated display snapshot.
     * @param target_device_id Stable device ID of the sole active virtual display.
     * @param virtual_targets Verified virtual display IDs to exclude from physical recovery targets.
     * @return Synthesized recovery snapshot, or `std::nullopt` when no inactive non-virtual display exists.
     */
    std::optional<secondary_display_recovery_t> synthesize_secondary_recovery(
      const EnumeratedDeviceList &devices,
      const std::string &target_device_id,
      const StringSet &virtual_targets
    ) {
      topology_groups_t original_topology;
      std::string primary_id;
      for (const auto &device : devices) {
        if (device.m_device_id.empty() || device.m_info.has_value() ||
            device.m_device_id == target_device_id || virtual_targets.contains(device.m_device_id)) {
          continue;
        }
        original_topology.push_back({device.m_device_id});
        if (primary_id.empty() || device.m_is_internal) {
          primary_id = device.m_device_id;
        }
      }
      if (original_topology.empty() || primary_id.empty()) {
        return std::nullopt;
      }
      return secondary_display_recovery_t {
        .original_topology = std::move(original_topology),
        .original_primary_device_id = std::move(primary_id),
        .virtual_device_id = target_device_id,
      };
    }

    /** @brief Outcome of verifying and attempting to restore a secondary display recovery snapshot. */
    enum class recovery_check_e {
      no_recovery,  ///< No secondary display recovery snapshot is active.
      restored,  ///< The original primary display is verified active and primary; snapshot cleared.
      waiting_for_missing_device,  ///< A device required by the recovery snapshot is not currently enumerated.
      retry,  ///< Recovery devices are enumerated, but the original primary is not yet restored as active primary.
    };

    /**
     * @brief Persistence wrapper that remembers whether a settings record is still stored.
     *
     * `revertSettings()` returns success both when the original layout is fully restored and when an
     * unplugged display's settings are intentionally kept. The kept record is the library's signal that
     * another revert is still required: a store leaves the record in place, and a clear removes it.
     */
    class watched_settings_persistence_t: public SettingsPersistenceInterface {
    public:
      /**
       * @brief Wrap a persistence implementation and adopt its current contents.
       * @param inner Persistence implementation that reads and writes the record.
       */
      explicit watched_settings_persistence_t(std::shared_ptr<SettingsPersistenceInterface> inner):
          inner {std::move(inner)} {
        if (const auto loaded {this->inner->load()}; loaded && !loaded->empty()) {
          pending_restores = true;
        }
      }

      /**
       * @copydoc SettingsPersistenceInterface::store
       */
      [[nodiscard]] bool store(const std::vector<std::uint8_t> &data) override {
        if (!inner->store(data)) {
          return false;
        }

        pending_restores = !data.empty();
        return true;
      }

      /**
       * @copydoc SettingsPersistenceInterface::load
       */
      [[nodiscard]] std::optional<std::vector<std::uint8_t>> load() const override {
        return inner->load();
      }

      /**
       * @copydoc SettingsPersistenceInterface::clear
       */
      [[nodiscard]] bool clear() override {
        if (!inner->clear()) {
          return false;
        }

        pending_restores = false;
        return true;
      }

      /**
       * @brief Report whether a settings record is still stored.
       * @return True when a previous store has not been cleared.
       */
      [[nodiscard]] bool has_pending_restores() const {
        return pending_restores.load();
      }

    private:
      std::shared_ptr<SettingsPersistenceInterface> inner;  ///< Persistence implementation that owns the stored bytes.
      std::atomic_bool pending_restores {false};  ///< True while a non-empty settings record is stored.
    };

    /** @brief Virtual desktop state sampled before the session starts streaming. */
    struct virtual_resolution_observation_t {
      std::string device_id;  ///< Stable ID of the virtual display.
      Resolution initial;  ///< Desktop resolution after temporary layout preparation.
    };

    /** @brief Saved mode to restore when an already-active Windows MttVDD display was auto-adapted for a stream. */
    struct windows_virtual_mode_restore_t {
      std::string device_id;  ///< Stable display device ID to restore.
      Resolution resolution;  ///< Previous resolution before stream auto-adaptation.
      std::optional<unsigned int> refresh_rate;  ///< Previous refresh rate in Hz when known.
    };

    /** @brief Saved HDR state to restore when a Windows MttVDD display's HDR state was changed for a stream. */
    struct windows_virtual_hdr_restore_t {
      std::string device_id;  ///< Stable display device ID to restore.
      HdrState state;  ///< Previous HDR state before stream adaptation.
    };

    /** @brief Pending virtual display restorations retained across revert retries and flushes. */
    struct pending_virtual_restores_t {
      std::optional<windows_virtual_mode_restore_t> mode;  ///< Pending Windows virtual mode restore.
      std::optional<windows_virtual_hdr_restore_t> hdr;  ///< Pending Windows virtual HDR restore.
      std::optional<std::pair<std::string, Resolution>> resolution;  ///< Pending virtual desktop resolution restore.
    };

    /**
     * @brief Thread-safe leaf container for pending virtual display restores across retries and flushes.
     *
     * Lock ordering: this mutex is always a leaf lock and must never call back into `DD_DATA.mutex`
     * or `RetryScheduler`.
     */
    class pending_virtual_restores_state_t {
    public:
      /**
       * @brief Merge any non-empty restore entries into the pending state and return the merged snapshot.
       * @param mode Optional Windows virtual mode restore.
       * @param hdr Optional Windows virtual HDR restore.
       * @param resolution Optional virtual desktop resolution restore.
       * @return Current merged pending restore snapshot.
       */
      [[nodiscard]] pending_virtual_restores_t merge(
        const std::optional<windows_virtual_mode_restore_t> &mode,
        const std::optional<windows_virtual_hdr_restore_t> &hdr,
        const std::optional<std::pair<std::string, Resolution>> &resolution
      ) {
        std::lock_guard lock {mutex};
        if (mode) {
          state.mode = mode;
        }
        if (hdr) {
          state.hdr = hdr;
        }
        if (resolution) {
          state.resolution = resolution;
        }
        return state;
      }

      /**
       * @brief Return a copy of the currently pending virtual restore entries.
       * @return Pending restore snapshot.
       */
      [[nodiscard]] pending_virtual_restores_t get() const {
        std::lock_guard lock {mutex};
        return state;
      }

      /**
       * @brief Clear all pending virtual restore entries once revert completes or is reset.
       */
      void clear() {
        std::lock_guard lock {mutex};
        state = {};
      }

    private:
      mutable std::mutex mutex {};  ///< Leaf mutex guarding `state`.
      pending_virtual_restores_t state {};  ///< Pending virtual display restore state.
    };

    using apply_virtual_resolution_fn_t = std::function<bool(const std::string &, const Resolution &)>;
    using apply_virtual_mode_fn_t = std::function<bool(const std::string &, const Resolution &, std::optional<unsigned int>)>;
    using enumerate_virtual_modes_fn_t = std::function<std::vector<virtual_display_mode_t>(const std::string &, std::optional<virtual_display_mode_t> &)>;
    using set_pending_single_display_mode_fn_t = std::function<void(std::optional<std::pair<std::string, Resolution>>)>;
    using get_virtual_hdr_state_fn_t = std::function<std::optional<HdrState>(const std::string &)>;
    using set_virtual_hdr_state_fn_t = std::function<bool(const std::string &, HdrState)>;
    using get_current_topology_fn_t = std::function<topology_groups_t()>;
    using try_restore_supplied_topology_fn_t = std::function<bool(const topology_groups_t &)>;
    using set_as_primary_fn_t = std::function<bool(const std::string &)>;
    using set_reverting_topology_fn_t = std::function<void(bool)>;
    using is_api_access_available_fn_t = std::function<bool()>;

    /**
     * @brief Thread-safe leaf container for deferred dynamic virtual display removal callbacks.
     *
     * Lock ordering: this mutex is always a leaf lock and is released before invoking the callback
     * so callers (such as `try_revert_settings` or `flush_pending_revert_unlocked`) can never deadlock.
     */
    class deferred_vdd_removal_state_t {
    public:
      /**
       * @brief Store (replacing any prior entry) a callback to remove an active dynamic virtual display
       *        once physical display recovery completes.
       * @param callback Idempotent teardown callback.
       */
      void set(std::function<void()> callback) {
        std::lock_guard lock {mutex};
        pending_callback = std::move(callback);
      }

      /**
       * @brief Report whether a deferred dynamic virtual display removal callback is queued.
       * @return True when a callback is pending.
       */
      [[nodiscard]] bool has_pending() const {
        std::lock_guard lock {mutex};
        return static_cast<bool>(pending_callback);
      }

      /**
       * @brief Atomically take and clear the pending callback, then execute it outside the lock.
       */
      void run_and_clear() {
        std::function<void()> callback;
        {
          std::lock_guard lock {mutex};
          callback = std::exchange(pending_callback, {});
        }
        if (callback) {
          callback();
        }
      }

      /**
       * @brief Drop any queued removal callback without invoking it (for example when reusing the monitor).
       */
      void clear() {
        std::lock_guard lock {mutex};
        pending_callback = {};
      }

    private:
      mutable std::mutex mutex {};  ///< Leaf mutex guarding `pending_callback`.
      std::function<void()> pending_callback {};  ///< Pending dynamic virtual monitor removal action.
    };

    class stream_display_claim_t;
#ifdef _WIN32
    /**
     * @brief Active dynamic SideLanternVDD monitor session owned by this process.
     */
    struct active_sidelantern_vdd_t {
      std::mutex lifecycle_mutex {};  ///< Serializes idempotent teardown across claim/revert/deinit paths.
      std::mutex handle_mutex {};  ///< Leaf lock guarding `handle` across watchdog pings, health checks, and teardown.
      std::atomic_bool torn_down {false};  ///< True once RemoveVirtualDisplay, watchdog join, and handle close ran.
      std::atomic_bool handle_stale {false};  ///< True once a fatal IOCTL error closed/invalidated `handle`.
      std::atomic_uint32_t consecutive_ping_failures {0};  ///< Consecutive transient watchdog ping failures.
      SLVDD::DriverHandle handle;  ///< Synchronous RAII device handle for SideLanternVDD.
      GUID monitor_guid {};  ///< Deterministic container GUID passed to SLVDD_IOCTL_ADD_VIRTUAL_DISPLAY.
      SLVDD::SLVDD_ADD_OUT add_out {};  ///< Adapter LUID and CCD TargetId returned by driver.
      dynamic_vdd_mode_t mode {};  ///< Normalized preferred mode requested at creation time.
      std::string device_id;  ///< Real Windows CCD stable device ID for the arrived virtual monitor.
      std::string display_name;  ///< GDI display name (for example `\\.\DISPLAY5`) when active.
      bool owned_by_stream {false};  ///< True when attached for a stream claim, false for manual UI toggle.
      dynamic_vdd_watchdog_t watchdog;  ///< Keep-alive heartbeat thread feeding SLVDD_IOCTL_DRIVER_PING.
    };
#endif

    /**
     * @brief Promotion lifecycle states for a deferred lock-screen `secondary` claim.
     */
    enum class secondary_promotion_state_e {
      none,  ///< Immediate (non-deferred) claim.
      deferred_primary,  ///< Streaming physical primary while waiting for desktop unlock.
      promoting,  ///< Unlock settle elapsed; attaching or configuring requested secondary display.
      promoted,  ///< Requested secondary display is active and recovery snapshot is armed.
      fallback_primary,  ///< Permanent promotion failure; client stays on physical primary.
    };

    /**
     * @brief Outcome returned by the shared secondary display promotion helper.
     */
    enum class secondary_promote_result_e {
      ok,  ///< Secondary display attached, configured, and verified.
      transient_unavailable,  ///< Display API returned `ApiTemporarilyUnavailable`; safe to retry.
      cancelled,  ///< Watcher cancellation interrupted promotion before commit.
      failed,  ///< Permanent failure; rollback completed.
    };

    /**
     * @brief Mutable resource ownership fields populated when a `secondary` claim is prepared or promoted.
     */
    struct secondary_claim_fields_t {
      std::string device_id;  ///< Stable display device ID owned by this claim (may be real CCD ID on Windows).
      std::string display_name;  ///< Last known GDI display name (used when promoted).
      std::string virtual_instance_key;  ///< Client instance key for keyed SideLanternVDD instances.
      bool is_virtual {false};  ///< True when this claim targets a managed virtual display.
      bool virtual_display_was_active {false};  ///< True when the virtual display was already active before launch.
      bool restore_layout {false};  ///< Whether applying the temporary layout was attempted.
      bool remember_resolution {false};  ///< Whether a virtual desktop resolution is tracked for this capture.
      bool is_sidelantern_vdd {false};  ///< True when backed by the dynamic on-demand SideLanternVDD driver.
      bool destroy_sidelantern_vdd {false};  ///< Whether this claim's dynamic SideLanternVDD monitor must be removed on release.
      bool restore_hdr_before_revert {false};  ///< Whether HDR must be restored before topology revert detaches a temporary virtual display.
      std::optional<windows_virtual_mode_restore_t> restore_windows_virtual_display_mode;  ///< Previous mode to restore for resized MttVDD.
      std::optional<windows_virtual_hdr_restore_t> restore_windows_virtual_display_hdr;  ///< Previous HDR state to restore for MttVDD/VDD.
#ifdef _WIN32
      std::shared_ptr<active_sidelantern_vdd_t> vdd_session {};  ///< Exact SideLanternVDD session owned by this claim.
#endif
#ifdef SUNSHINE_TESTS
      std::shared_ptr<void> test_vdd_handle {};  ///< Opaque simulated SideLanternVDD handle for unit tests.
#endif
    };

    /**
     * @brief Shared state between a deferred `secondary` claim and its background unlock watcher.
     *
     * Separating this payload from `stream_display_claim_t` ensures the watcher thread never holds
     * a strong reference to `stream_display_claim_t`, eliminating reference cycles and self-join
     * deadlocks during claim destruction.
     */
    struct deferred_secondary_state_t {
      std::atomic<secondary_promotion_state_e> promotion_state {secondary_promotion_state_e::deferred_primary};  ///< Current lifecycle state.
      std::string claim_key;  ///< Original logical device ID registered in `claim_registry()` and `active_stream_claims`.
      std::string primary_device_id;  ///< Active physical primary device ID captured at lock-screen fallback time.
      std::string primary_display_name;  ///< Cached primary GDI display name fallback while locked.
      stream_display_t target;  ///< Originally requested secondary display target.
      std::optional<stream_request_mode_t> requested_mode;  ///< Client-requested resolution, FPS, HDR, and identity.
      bool sync_resolution {true};  ///< Snapshot of `virtual_display_sync_resolution` at launch time.
      secondary_claim_fields_t committed {};  ///< Guarded by `DD_DATA.mutex`; populated atomically on `promoted`.
    };

    /**
     * @brief Condition-variable-backed unlock watcher promoting a deferred lock-screen `secondary` claim.
     *
     * Lock ordering: `mutex` is a strict leaf lock below `DD_DATA.mutex` and is never held while
     * calling into `DD_DATA.mutex`, `SettingsManagerInterface`, attach/teardown, or capture callbacks.
     */
    class deferred_secondary_watcher_t {
    public:
      /** @brief Construct an idle watcher. */
      deferred_secondary_watcher_t() = default;

      /** @brief Cancel and join the background thread on destruction. */
      ~deferred_secondary_watcher_t() {
        stop();
      }

      deferred_secondary_watcher_t(const deferred_secondary_watcher_t &) = delete;
      deferred_secondary_watcher_t &operator=(const deferred_secondary_watcher_t &) = delete;

      /**
       * @brief Start (or restart) the unlock watcher thread.
       * @param fn Loop body receiving this watcher pointer to poll `wait_or_stop()` and `is_cancelled()`.
       */
      void start(std::function<void(deferred_secondary_watcher_t &)> fn) {
        stop();
        std::lock_guard lock {mutex};
        stop_requested = false;
        running = true;
        worker = std::thread {[this, fn = std::move(fn)]() mutable {
          fn(*this);
          std::lock_guard done_lock {mutex};
          running = false;
        }};
      }

      /**
       * @brief Wait up to @p duration or wake immediately when `stop()` is called.
       * @param duration Maximum wait interval.
       * @return True if cancellation was requested before the timeout elapsed.
       */
      [[nodiscard]] bool wait_or_stop(const std::chrono::milliseconds duration) {
        std::unique_lock lock {mutex};
        return cv.wait_for(lock, duration, [this] {
          return stop_requested;
        });
      }

      /**
       * @brief Report whether `stop()` has been requested.
       * @return True when cancelled.
       */
      [[nodiscard]] bool is_cancelled() const {
        std::lock_guard lock {mutex};
        return stop_requested;
      }

      /**
       * @brief Signal cancellation and join the watcher thread outside caller locks.
       *
       * Concurrent callers wait until the single joining caller finishes `join()` so no caller
       * returns while the worker body is still executing.
       */
      void stop() {
        std::thread to_join;
        {
          std::unique_lock lock {mutex};
          stop_requested = true;
          cv.notify_all();
          if (joining) {
            if (join_owner == std::this_thread::get_id()) {
              return;
            }
            join_cv.wait(lock, [this] {
              return !joining;
            });
            return;
          }
          to_join = std::move(worker);
          if (to_join.joinable() && to_join.get_id() != std::this_thread::get_id()) {
            joining = true;
            join_owner = std::this_thread::get_id();
          } else {
            running = false;
            return;
          }
        }
        to_join.join();
        {
          std::lock_guard lock {mutex};
          joining = false;
          join_owner = {};
          running = false;
        }
        join_cv.notify_all();
      }

    private:
      mutable std::mutex mutex {};  ///< Leaf mutex guarding `stop_requested`, `running`, `joining`, and `join_owner`.
      std::condition_variable cv {};  ///< Wakes the watcher immediately on disconnect or shutdown.
      std::condition_variable join_cv {};  ///< Wakes concurrent `stop()` callers after `join()` completes.
      bool stop_requested {false};  ///< True once cancellation is requested.
      bool running {false};  ///< True while the worker body is executing.
      bool joining {false};  ///< True while one caller is actively joining `worker`.
      std::thread::id join_owner {};  ///< Thread currently executing `to_join.join()`.
      std::thread worker {};  ///< Background unlock watcher thread.
    };

    /**
     * @brief Leaky-safe registry mapping logical display IDs to targeted capture reinit callbacks.
     *
     * Lock ordering: `mutex` is a strict leaf lock and is released before invoking any callback.
     */
    struct capture_reinit_registry_t {
      std::mutex mutex {};  ///< Leaf mutex guarding `entries` and `next_id`.
      std::uint64_t next_id {1};  ///< Monotonic registration token generator.
      std::unordered_map<std::string, std::vector<std::pair<std::uint64_t, std::function<void()>>>> entries {};  ///< Callbacks keyed by logical display ID.
    };

    /**
     * @brief Access the process-wide capture reinit callback registry.
     * @return Reference to the leaky-safe singleton registry.
     */
    capture_reinit_registry_t &capture_reinit_registry() {
      static auto *registry = new capture_reinit_registry_t();
      return *registry;
    }

    /**
     * @brief Invoke all registered capture reinit callbacks for @p device_id outside all locks.
     * @param device_id Logical display ID (`claim_key`).
     */
    void fire_capture_reinit_callbacks(const std::string_view device_id) {
      if (device_id.empty()) {
        return;
      }
      std::vector<std::function<void()>> to_invoke;
      {
        auto &reg = capture_reinit_registry();
        std::lock_guard lock {reg.mutex};
        if (const auto it = reg.entries.find(std::string {device_id}); it != reg.entries.end()) {
          to_invoke.reserve(it->second.size());
          for (const auto &[_, cb] : it->second) {
            if (cb) {
              to_invoke.push_back(cb);
            }
          }
        }
      }
      for (const auto &cb : to_invoke) {
        cb();
      }
    }

#ifdef SUNSHINE_TESTS
    /**
     * @brief Convert a promotion state enum value to a stable string label.
     * @param state Promotion lifecycle state.
     * @return String label matching test expectations.
     */
    std::string_view secondary_promotion_state_name(const secondary_promotion_state_e state) {
      switch (state) {
        case secondary_promotion_state_e::none:
          return {};
        case secondary_promotion_state_e::deferred_primary:
          return "deferred_primary";
        case secondary_promotion_state_e::promoting:
          return "promoting";
        case secondary_promotion_state_e::promoted:
          return "promoted";
        case secondary_promotion_state_e::fallback_primary:
          return "fallback_primary";
      }
      return {};
    }
#endif

    /**
     * @brief A global for the settings manager interface and other settings whose lifetime is managed by `display_device::init(...)`.
     */
    struct {
      std::mutex mutex {};
      std::chrono::milliseconds config_revert_delay {0};
      bool immediate_revert_active {false};  ///< True when an immediate (`try_indefinitely`) revert was scheduled most recently.
      std::unique_ptr<RetryScheduler<SettingsManagerInterface>> sm_instance {nullptr};
      std::shared_ptr<watched_settings_persistence_t> persistence_watch {};  ///< Observes whether revert left settings stored.
      std::shared_ptr<secondary_recovery_state_t> secondary_recovery_state {std::make_shared<secondary_recovery_state_t>()};  ///< Tracks SideLantern secondary recovery state across revert retries and restarts.
      std::shared_ptr<pending_virtual_restores_state_t> pending_virtual_restores_state {std::make_shared<pending_virtual_restores_state_t>()};  ///< Retains pending virtual display restores across retries and flushes.
      std::shared_ptr<deferred_vdd_removal_state_t> deferred_vdd_removal_state {std::make_shared<deferred_vdd_removal_state_t>()};  ///< Defers dynamic virtual display removal until physical display recovery completes.
      std::filesystem::path virtual_resolution_file;  ///< Per-profile store separate from temporary layout recovery.
      std::optional<virtual_resolution_observation_t> virtual_resolution;  ///< Active virtual screen whose desktop mode may have changed.
      apply_virtual_resolution_fn_t apply_virtual_resolution {};  ///< Applies a virtual display's resolution without recording it for revert.
      apply_virtual_mode_fn_t apply_virtual_mode {};  ///< Applies a virtual display's resolution and optional refresh rate without recording it for revert.
      enumerate_virtual_modes_fn_t enumerate_virtual_modes {};  ///< Enumerates live modes and current mode for an active virtual display.
      set_pending_single_display_mode_fn_t set_pending_single_display_mode {};  ///< Hints an atomic single-display resolution for the next topology switch.
      get_virtual_hdr_state_fn_t get_virtual_hdr_state {};  ///< Queries the current HDR state of an active virtual display.
      set_virtual_hdr_state_fn_t set_virtual_hdr_state {};  ///< Applies a requested HDR state to an active virtual display.
      get_current_topology_fn_t get_current_topology {};  ///< Queries the current active topology groups on platforms that support it.
      try_restore_supplied_topology_fn_t try_restore_supplied_topology {};  ///< Restores a saved topology using the CCD DB first, falling back to temporary supplied config.
      set_as_primary_fn_t set_as_primary {};  ///< Promotes an active display to primary during secondary recovery.
      set_reverting_topology_fn_t set_reverting_topology {};  ///< Marks the display device wrapper as reverting so `SDC_TOPOLOGY_SUPPLIED` is attempted first.
      is_api_access_available_fn_t is_api_access_available {};  ///< Queries `DisplayDeviceInterface::isApiAccessAvailable()` directly (including PR #140 fallback).
      std::unordered_map<std::string, std::weak_ptr<stream_display_claim_t>> active_stream_claims {};  ///< Keyed active stream display claims for per-session mid-stream virtual display mode sync.
      std::unordered_map<std::string, std::weak_ptr<deferred_secondary_state_t>> active_deferred_states {};  ///< Keyed active deferred secondary promotion states for lock-safe `map_output_name()` lookups.
      std::vector<std::weak_ptr<deferred_secondary_watcher_t>> active_deferred_watchers {};  ///< Tracked unlock watchers cancelled on `deinit_t` or test reset.
#ifdef _WIN32
      std::unordered_map<std::string, std::shared_ptr<active_sidelantern_vdd_t>> active_sidelantern_vdds {};  ///< Keyed active dynamic SideLanternVDD sessions and watchdogs.
      std::string active_secondary_vdd_key {};  ///< Key in `active_sidelantern_vdds` owned by the active exclusive `secondary` claim.
#endif
#ifdef SUNSHINE_TESTS
      std::optional<std::chrono::milliseconds> test_retry_interval {};  ///< Override for the revert retry delay.
      bool test_deferred_secondary_enabled {false};  ///< Enables the Windows lock-screen deferred secondary gate on non-Windows test builds.
      deferred_secondary_timing_t test_deferred_secondary_timing {};  ///< Override poll/settle/retry timing for deferred unlock watchers.
      test_dynamic_vdd_hooks_t test_dynamic_vdd_hooks {};  ///< Optional simulated SideLanternVDD attach/teardown hooks for unit tests.
      std::string test_active_secondary_vdd_key {};  ///< Tracks active simulated dynamic secondary key in unit tests.
#endif
    } DD_DATA;

    /**
     * @brief Collect and clear tracked deferred unlock watchers under `DD_DATA.mutex`.
     * @note The caller must hold `DD_DATA.mutex` and invoke `stop()` on each returned watcher after unlocking.
     * @return Live watcher handles to cancel and join outside `DD_DATA.mutex`.
     */
    std::vector<std::shared_ptr<deferred_secondary_watcher_t>> take_active_deferred_watchers_unlocked() {
      std::vector<std::shared_ptr<deferred_secondary_watcher_t>> watchers;
      watchers.reserve(DD_DATA.active_deferred_watchers.size());
      for (const auto &weak : DD_DATA.active_deferred_watchers) {
        if (auto watcher = weak.lock()) {
          watchers.push_back(std::move(watcher));
        }
      }
      DD_DATA.active_deferred_watchers.clear();
      return watchers;
    }

    /**
     * @brief Look up an active primary GDI display name from `devices`.
     * @param devices Enumerated display device list.
     * @return Primary display name, or empty string if none is active.
     */
    std::string find_active_primary_display_name(const EnumeratedDeviceList &devices) {
      const auto it = std::ranges::find_if(devices, [](const auto &device) {
        return device.m_info && device.m_info->m_primary && !device.m_display_name.empty();
      });
      return it != devices.end() ? it->m_display_name : std::string {};
    }

    /**
     * @brief Normalize a client key for dynamic SideLanternVDD session maps.
     * @param client_id Optional persistent client identifier.
     * @return Normalized non-empty map key (preserving deterministic GUID derivation).
     */
    std::string normalize_vdd_map_key(std::string_view client_id) {
      if (client_id.empty()) {
        return "default";
      }
      return std::string {client_id};
    }

    /**
     * @brief Re-enable saved physical displays while preserving active sibling `extend` virtual displays.
     * @note The caller must hold `DD_DATA.mutex`.
     * @param sibling_vdd_ids Active sibling virtual display device IDs to keep attached in the topology.
     * @return True when at least one non-virtual physical display is verified active and recovery state is cleared.
     */
    bool restore_physical_preserving_siblings_unlocked(const StringSet &sibling_vdd_ids) {
      if (!DD_DATA.secondary_recovery_state || !DD_DATA.secondary_recovery_state->has_recovery() || !DD_DATA.sm_instance) {
        return true;
      }
      const auto recovery = DD_DATA.secondary_recovery_state->get();
      if (!recovery) {
        return true;
      }
      topology_groups_t merged_topology;
      StringSet included_ids;
      for (const auto &group : recovery->original_topology) {
        std::vector<std::string> filtered_group;
        for (const auto &id : group) {
          if (id != recovery->virtual_device_id && included_ids.insert(id).second) {
            filtered_group.push_back(id);
          }
        }
        if (!filtered_group.empty()) {
          merged_topology.push_back(std::move(filtered_group));
        }
      }
      for (const auto &sibling_id : sibling_vdd_ids) {
        if (sibling_id != recovery->virtual_device_id && included_ids.insert(sibling_id).second) {
          merged_topology.push_back({sibling_id});
        }
      }
      if (DD_DATA.try_restore_supplied_topology && !merged_topology.empty()) {
        static_cast<void>(DD_DATA.try_restore_supplied_topology(merged_topology));
      }
      auto after_devices = DD_DATA.sm_instance->execute([](auto &settings_iface) {
        return settings_iface.enumAvailableDevices();
      });
      if (!recovery->original_primary_device_id.empty() &&
          is_device_active(after_devices, recovery->original_primary_device_id) &&
          !is_device_active_and_primary(after_devices, recovery->original_primary_device_id) &&
          DD_DATA.set_as_primary) {
        static_cast<void>(DD_DATA.set_as_primary(recovery->original_primary_device_id));
        after_devices = DD_DATA.sm_instance->execute([](auto &settings_iface) {
          return settings_iface.enumAvailableDevices();
        });
      }
      const bool physical_active = !recovery->original_primary_device_id.empty() ?
                                     is_device_active_and_primary(after_devices, recovery->original_primary_device_id) :
                                     std::ranges::any_of(after_devices, [&](const auto &device) {
                                       return device.m_info.has_value() &&
                                              device.m_device_id != recovery->virtual_device_id &&
                                              !sibling_vdd_ids.contains(device.m_device_id);
                                     });
      if (physical_active) {
        DD_DATA.secondary_recovery_state->clear();
        static_cast<void>(DD_DATA.sm_instance->execute([](auto &settings_iface) {
          return settings_iface.resetPersistence();
        }));
        if (DD_DATA.persistence_watch) {
          static_cast<void>(DD_DATA.persistence_watch->clear());
        }
        return true;
      }
      return false;
    }

    /**
     * @brief Extract a rounded integer refresh rate in Hz from a libdisplaydevice floating point value.
     * @param rate Refresh rate stored as double or Rational.
     * @return Rounded integer Hz, or 0 when unavailable/invalid.
     */
    unsigned int rounded_refresh_rate(const FloatingPoint &rate) {
      return std::visit([](const auto &value) -> unsigned int {
        using value_t = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<value_t, double>) {
          return value > 1.0 ? static_cast<unsigned int>(std::llround(value)) : 0U;
        } else {
          if (value.m_denominator == 0) {
            return 0U;
          }
          const double hz = static_cast<double>(value.m_numerator) / static_cast<double>(value.m_denominator);
          return hz > 1.0 ? static_cast<unsigned int>(std::llround(hz)) : 0U;
        }
      },
                        rate);
    }

    /**
     * @brief Convert an HDR state enum value to a readable log label.
     * @param state HDR state value.
     * @return `"enabled"` or `"disabled"`.
     */
    std::string_view hdr_state_name(const HdrState state) {
      return state == HdrState::Enabled ? "enabled" : "disabled";
    }

    /**
     * @brief Restore a virtual display's previously captured HDR state when it differs from the current state.
     * @param restore Saved HDR restore record.
     * @param get_virtual_hdr_state Optional HDR state query callback.
     * @param set_virtual_hdr_state Optional HDR state setter callback.
     */
    void restore_virtual_hdr_state(
      const windows_virtual_hdr_restore_t &restore,
      const get_virtual_hdr_state_fn_t &get_virtual_hdr_state,
      const set_virtual_hdr_state_fn_t &set_virtual_hdr_state
    ) {
      if (!set_virtual_hdr_state) {
        return;
      }
      if (get_virtual_hdr_state) {
        const auto current = get_virtual_hdr_state(restore.device_id);
        if (!current || *current == restore.state) {
          return;
        }
      }
      if (!set_virtual_hdr_state(restore.device_id, restore.state)) {
        BOOST_LOG(warning) << "Could not restore virtual display HDR state for " << restore.device_id
                           << " to " << hdr_state_name(restore.state) << '.';
      }
    }

    /**
     * @brief Helper class for capturing audio context when the API demands it.
     *
     * The capture is needed to be done in case some of the displays are going
     * to be deactivated before the stream starts. In this case the audio context
     * will be captured for this display and can be restored once it is turned back.
     */
    class sunshine_audio_context_t: public AudioContextInterface {
    public:
      [[nodiscard]] bool capture() override {
        return context_scheduler.execute([](auto &audio_context) {
          // Explicitly releasing the context first in case it was not release yet so that it can be potentially cleaned up.
          audio_context = boost::none;
          audio_context = audio_context_t {};

          // Always say that we have captured it successfully as otherwise the settings change procedure will be aborted.
          return true;
        });
      }

      [[nodiscard]] bool isCaptured() const override {
        return context_scheduler.execute([](const auto &audio_context) {
          if (audio_context) {
            // In case we still have context we need to check whether it was released or not.
            // If it was released we can pretend that we no longer have it as it will be immediately cleaned up in `capture` method before we acquire new context.
            return !audio_context->released;
          }

          return false;
        });
      }

      void release() override {
        context_scheduler.schedule([](auto &audio_context, auto &stop_token) {
          if (audio_context) {
            audio_context->released = true;

            const auto *audio_ctx_ptr = audio_context->audio_ctx_ref.get();
            if (audio_ctx_ptr && !audio::is_audio_ctx_sink_available(*audio_ctx_ptr) && audio_context->retry_counter > 0) {
              // It is possible that the audio sink is not immediately available after the display is turned on.
              // Therefore, we will hold on to the audio context a little longer, until it is either available
              // or we time out.
              --audio_context->retry_counter;
              return;
            }
          }

          audio_context = boost::none;
          stop_token.requestStop();
        },
                                   SchedulerOptions {.m_sleep_durations = {2s}});
      }

    private:
      struct audio_context_t {
        /**
         * @brief A reference to the audio context that will automatically extend the audio session.
         * @note It is auto-initialized here for convenience.
         */
        decltype(audio::get_audio_ctx_ref()) audio_ctx_ref {audio::get_audio_ctx_ref()};

        /**
         * @brief Will be set to true if the capture was released, but we still have to keep the context around, because the device is not available.
         */
        bool released {false};

        /**
         * @brief How many times to check if the audio sink is available before giving up.
         */
        int retry_counter {15};
      };

      RetryScheduler<boost::optional<audio_context_t>> context_scheduler {std::make_unique<boost::optional<audio_context_t>>(boost::none)};
    };

    /**
     * @brief Convert string to unsigned int.
     * @note For random reason there is std::stoi, but not std::stou...
     * @param value String to be converted
     * @return Parsed unsigned integer.
     */
    unsigned int stou(const std::string &value) {
      unsigned long result {std::stoul(value)};
      if (result > std::numeric_limits<unsigned int>::max()) {
        throw std::out_of_range("stou");
      }
      return (int) result;
    }

#ifdef __APPLE__
    bool is_unsigned_integer(std::string_view value) {
      return !value.empty() && std::ranges::all_of(value, [](unsigned char character) {
        return std::isdigit(character);
      });
    }
#endif

    std::string_view apply_result_name(SettingsManagerInterface::ApplyResult result) {
      using enum SettingsManagerInterface::ApplyResult;

      switch (result) {
        case Ok:
          return "Ok";
        case ApiTemporarilyUnavailable:
          return "ApiTemporarilyUnavailable";
        case DevicePrepFailed:
          return "DevicePrepFailed";
        case PrimaryDevicePrepFailed:
          return "PrimaryDevicePrepFailed";
        case DisplayModePrepFailed:
          return "DisplayModePrepFailed";
        case HdrStatePrepFailed:
          return "HdrStatePrepFailed";
        case PersistenceSaveFailed:
          return "PersistenceSaveFailed";
      }

      return "Unknown";
    }

    /**
     * @brief Call `SettingsManagerInterface::applySettings()` and warn if it is slow or fails.
     * @param settings_iface Settings manager executing the apply request.
     * @param config Display configuration to apply.
     * @param label Short caller label included in diagnostic warnings.
     * @return Result returned by `SettingsManagerInterface::applySettings()`.
     */
    SettingsManagerInterface::ApplyResult apply_settings_timed(
      SettingsManagerInterface &settings_iface,
      const SingleDisplayConfiguration &config,
      const std::string_view label
    ) {
      const auto started = std::chrono::steady_clock::now();
      const auto result = settings_iface.applySettings(config);
      const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
      log_slow_or_failed_display_api(label, elapsed, result != SettingsManagerInterface::ApplyResult::Ok, apply_result_name(result));
      return result;
    }

    /**
     * @brief Parse resolution value from the string.
     * @param input String to be parsed.
     * @param output Reference to output variable to fill in.
     * @returns True on successful parsing (empty string allowed), false otherwise.
     *
     * @examples
     * std::optional<Resolution> resolution;
     * if (parse_resolution_string("1920x1080", resolution)) {
     *   if (resolution) {
     *     BOOST_LOG(info) << "Value was specified";
     *   }
     *   else {
     *     BOOST_LOG(info) << "Value was empty";
     *   }
     * }
     * @examples_end
     */
    bool parse_resolution_string(const std::string &input, std::optional<Resolution> &output) {
      const std::string trimmed_input {boost::algorithm::trim_copy(input)};
      const std::regex resolution_regex {R"(^(\d+)x(\d+)$)"};

      if (std::smatch match; std::regex_match(trimmed_input, match, resolution_regex)) {
        try {
          output = Resolution {
            stou(match[1].str()),
            stou(match[2].str())
          };
          return true;
        } catch (const std::out_of_range &) {
          BOOST_LOG(error) << "Failed to parse resolution string " << trimmed_input << " (number out of range).";
        } catch (const std::exception &err) {
          BOOST_LOG(error) << "Failed to parse resolution string " << trimmed_input << ":\n"
                           << err.what();
        }
      } else {
        if (trimmed_input.empty()) {
          output = std::nullopt;
          return true;
        }

        BOOST_LOG(error) << "Failed to parse resolution string " << trimmed_input << R"(. It must match a "1920x1080" pattern!)";
      }

      return false;
    }

    /**
     * @brief Parse refresh rate value from the string.
     * @param input String to be parsed.
     * @param output Reference to output variable to fill in.
     * @param allow_decimal_point Specify whether the decimal point is allowed or not.
     * @returns True on successful parsing (empty string allowed), false otherwise.
     *
     * @examples
     * std::optional<FloatingPoint> refresh_rate;
     * if (parse_refresh_rate_string("59.95", refresh_rate)) {
     *   if (refresh_rate) {
     *     BOOST_LOG(info) << "Value was specified";
     *   }
     *   else {
     *     BOOST_LOG(info) << "Value was empty";
     *   }
     * }
     * @examples_end
     */
    bool parse_refresh_rate_string(const std::string &input, std::optional<FloatingPoint> &output, const bool allow_decimal_point = true) {
      static const auto is_zero {[](const auto &character) {
        return character == '0';
      }};
      const std::string trimmed_input {boost::algorithm::trim_copy(input)};
      const std::regex refresh_rate_regex {allow_decimal_point ? R"(^(\d+)(?:\.(\d+))?$)" : R"(^(\d+)$)"};

      if (std::smatch match; std::regex_match(trimmed_input, match, refresh_rate_regex)) {
        try {
          // Here we are trimming zeros from the string to possibly reduce out of bounds case
          std::string trimmed_match_1 {boost::algorithm::trim_left_copy_if(match[1].str(), is_zero)};
          if (trimmed_match_1.empty()) {
            trimmed_match_1 = "0"s;  // Just in case ALL the string is full of zeros, we want to leave one
          }

          std::string trimmed_match_2;
          if (allow_decimal_point && match[2].matched) {
            trimmed_match_2 = boost::algorithm::trim_right_copy_if(match[2].str(), is_zero);
          }

          if (!trimmed_match_2.empty()) {
            // We have a decimal point and will have to split it into numerator and denominator.
            // For example:
            //   59.995:
            //     numerator = 59995
            //     denominator = 1000

            // We are essentially removing the decimal point here: 59.995 -> 59995
            const std::string numerator_str {trimmed_match_1 + trimmed_match_2};
            const auto numerator {stou(numerator_str)};

            // Here we are counting decimal places and calculating denominator: 10^decimal_places
            const auto denominator {static_cast<unsigned int>(std::pow(10, trimmed_match_2.size()))};

            output = Rational {numerator, denominator};
          } else {
            // We do not have a decimal point, just a valid number.
            // For example:
            //   60:
            //     numerator = 60
            //     denominator = 1
            output = Rational {stou(trimmed_match_1), 1};
          }
          return true;
        } catch (const std::out_of_range &) {
          BOOST_LOG(error) << "Failed to parse refresh rate string " << trimmed_input << " (number out of range).";
        } catch (const std::exception &err) {
          BOOST_LOG(error) << "Failed to parse refresh rate string " << trimmed_input << ":\n"
                           << err.what();
        }
      } else {
        if (trimmed_input.empty()) {
          output = std::nullopt;
          return true;
        }

        BOOST_LOG(error) << "Failed to parse refresh rate string " << trimmed_input << ". Must have a pattern of " << (allow_decimal_point ? R"("123" or "123.456")" : R"("123")") << "!";
      }

      return false;
    }

    /**
     * @brief Parse device preparation option from the user configuration and the session information.
     * @param video_config User's video related configuration.
     * @returns Parsed device preparation value we need to use.
     *          Empty optional if no preparation nor configuration shall take place.
     *
     * @examples
     * const config::video_t &video_config { config::video };
     * const auto device_prep_option = parse_device_prep_option(video_config);
     * @examples_end
     */
    std::optional<SingleDisplayConfiguration::DevicePreparation> parse_device_prep_option(const config::video_t &video_config) {
      using enum config::video_t::dd_t::config_option_e;
      using enum SingleDisplayConfiguration::DevicePreparation;

      switch (video_config.dd.configuration_option) {
        case verify_only:
          return VerifyOnly;
        case ensure_active:
          return EnsureActive;
        case ensure_primary:
          return EnsurePrimary;
        case ensure_only_display:
          return EnsureOnlyDisplay;
        case disabled:
          break;
      }

      return std::nullopt;
    }

    /**
     * @brief Parse resolution option from the user configuration and the session information.
     * @param video_config User's video related configuration.
     * @param session Session information.
     * @param config A reference to a display config object that will be modified on success.
     * @returns True on successful parsing, false otherwise.
     *
     * @examples
     * const std::shared_ptr<rtsp_stream::launch_session_t> launch_session;
     * const config::video_t &video_config { config::video };
     *
     * SingleDisplayConfiguration config;
     * const bool success = parse_resolution_option(video_config, *launch_session, config);
     * @examples_end
     */
    bool parse_resolution_option(const config::video_t &video_config, const rtsp_stream::launch_session_t &session, SingleDisplayConfiguration &config) {
      using resolution_option_e = config::video_t::dd_t::resolution_option_e;

      switch (video_config.dd.resolution_option) {
        case resolution_option_e::automatic:
          {
            if (!session.enable_sops) {
              BOOST_LOG(warning) << R"(Sunshine is configured to change resolution automatically, but the "Optimize game settings" is not set in the client! Resolution will not be changed.)";
            } else if (session.width >= 0 && session.height >= 0) {
              config.m_resolution = Resolution {
                static_cast<unsigned int>(session.width),
                static_cast<unsigned int>(session.height)
              };
            } else {
              BOOST_LOG(error) << "Resolution provided by client session config is invalid: " << session.width << "x" << session.height;
              return false;
            }
            break;
          }
        case resolution_option_e::manual:
          {
            if (!session.enable_sops) {
              BOOST_LOG(warning) << R"(Sunshine is configured to change resolution manually, but the "Optimize game settings" is not set in the client! Resolution will not be changed.)";
            } else {
              if (!parse_resolution_string(video_config.dd.manual_resolution, config.m_resolution)) {
                BOOST_LOG(error) << "Failed to parse manual resolution string!";
                return false;
              }

              if (!config.m_resolution) {
                BOOST_LOG(error) << "Manual resolution must be specified!";
                return false;
              }
            }
            break;
          }
        case resolution_option_e::disabled:
          break;
      }

      return true;
    }

    /**
     * @brief Parse refresh rate option from the user configuration and the session information.
     * @param video_config User's video related configuration.
     * @param session Session information.
     * @param config A reference to a config object that will be modified on success.
     * @returns True on successful parsing, false otherwise.
     *
     * @examples
     * const std::shared_ptr<rtsp_stream::launch_session_t> launch_session;
     * const config::video_t &video_config { config::video };
     *
     * SingleDisplayConfiguration config;
     * const bool success = parse_refresh_rate_option(video_config, *launch_session, config);
     * @examples_end
     */
    bool parse_refresh_rate_option(const config::video_t &video_config, const rtsp_stream::launch_session_t &session, SingleDisplayConfiguration &config) {
      using refresh_rate_option_e = config::video_t::dd_t::refresh_rate_option_e;

      switch (video_config.dd.refresh_rate_option) {
        case refresh_rate_option_e::automatic:
          {
            if (session.fps >= 0) {
              config.m_refresh_rate = Rational {static_cast<unsigned int>(session.fps), 1};
            } else {
              BOOST_LOG(error) << "FPS value provided by client session config is invalid: " << session.fps;
              return false;
            }
            break;
          }
        case refresh_rate_option_e::manual:
          {
            if (!parse_refresh_rate_string(video_config.dd.manual_refresh_rate, config.m_refresh_rate)) {
              BOOST_LOG(error) << "Failed to parse manual refresh rate string!";
              return false;
            }

            if (!config.m_refresh_rate) {
              BOOST_LOG(error) << "Manual refresh rate must be specified!";
              return false;
            }
            break;
          }
        case refresh_rate_option_e::disabled:
          break;
      }

      return true;
    }

    /**
     * @brief Parse HDR option from the user configuration and the session information.
     * @param video_config User's video related configuration.
     * @param session Session information.
     * @returns Parsed HDR state value we need to switch to.
     *          Empty optional if no action is required.
     *
     * @examples
     * const std::shared_ptr<rtsp_stream::launch_session_t> launch_session;
     * const config::video_t &video_config { config::video };
     * const auto hdr_option = parse_hdr_option(video_config, *launch_session);
     * @examples_end
     */
    std::optional<HdrState> parse_hdr_option(const config::video_t &video_config, const rtsp_stream::launch_session_t &session) {
      using hdr_option_e = config::video_t::dd_t::hdr_option_e;

      switch (video_config.dd.hdr_option) {
        case hdr_option_e::automatic:
          return session.enable_hdr ? HdrState::Enabled : HdrState::Disabled;
        case hdr_option_e::disabled:
          break;
      }

      return std::nullopt;
    }

    /**
     * @brief Indicates which remapping fields and config structure shall be used.
     */
    enum class remapping_type_e {
      mixed,  ///! Both reseolution and refresh rate may be remapped
      resolution_only,  ///! Only resolution will be remapped
      refresh_rate_only  ///! Only refresh rate will be remapped
    };

    /**
     * @brief Determine the ramapping type from the user config.
     * @param video_config User's video related configuration.
     * @returns Enum value if remapping can be performed, null optional if remapping shall be skipped.
     */
    std::optional<remapping_type_e> determine_remapping_type(const config::video_t &video_config) {
      using dd_t = config::video_t::dd_t;
      const bool auto_resolution {video_config.dd.resolution_option == dd_t::resolution_option_e::automatic};
      const bool auto_refresh_rate {video_config.dd.refresh_rate_option == dd_t::refresh_rate_option_e::automatic};

      if (auto_resolution && auto_refresh_rate) {
        return remapping_type_e::mixed;
      }

      if (auto_resolution) {
        return remapping_type_e::resolution_only;
      }

      if (auto_refresh_rate) {
        return remapping_type_e::refresh_rate_only;
      }

      return std::nullopt;
    }

    /**
     * @brief Enumerates supported contains remapping data parsed from the string options.
     */
    struct parsed_remapping_entry_t {
      std::optional<Resolution> requested_resolution;
      std::optional<FloatingPoint> requested_fps;
      std::optional<Resolution> final_resolution;
      std::optional<FloatingPoint> final_refresh_rate;
    };

    /**
     * @brief Check if resolution is to be mapped based on remmaping type.
     * @param type Remapping type to check.
     * @returns True if resolution is to be mapped, false otherwise.
     */
    bool is_resolution_mapped(const remapping_type_e type) {
      return type == remapping_type_e::resolution_only || type == remapping_type_e::mixed;
    }

    /**
     * @brief Check if FPS is to be mapped based on remmaping type.
     * @param type Remapping type to check.
     * @returns True if FPS is to be mapped, false otherwise.
     */
    bool is_fps_mapped(const remapping_type_e type) {
      return type == remapping_type_e::refresh_rate_only || type == remapping_type_e::mixed;
    }

    /**
     * @brief Parse the remapping entry from the config into an internal structure.
     * @param entry Entry to parse.
     * @param type Specify which entry fields should be parsed.
     * @returns Parsed structure or null optional if a necessary field could not be parsed.
     */
    std::optional<parsed_remapping_entry_t> parse_remapping_entry(const config::video_t::dd_t::mode_remapping_entry_t &entry, const remapping_type_e type) {
      parsed_remapping_entry_t result {};

      if (is_resolution_mapped(type) && (!parse_resolution_string(entry.requested_resolution, result.requested_resolution) || !parse_resolution_string(entry.final_resolution, result.final_resolution))) {
        return std::nullopt;
      }

      if (is_fps_mapped(type) && (!parse_refresh_rate_string(entry.requested_fps, result.requested_fps, false) || !parse_refresh_rate_string(entry.final_refresh_rate, result.final_refresh_rate))) {
        return std::nullopt;
      }

      return result;
    }

    /**
     * @brief Remap the the requested display mode based on the config.
     * @param video_config User's video related configuration.
     * @param session Session information.
     * @param config A reference to a config object that will be modified on success.
     * @returns True if the remapping was performed or skipped, false if remapping has failed due to invalid config.
     *
     * @examples
     * const std::shared_ptr<rtsp_stream::launch_session_t> launch_session;
     * const config::video_t &video_config { config::video };
     *
     * SingleDisplayConfiguration config;
     * const bool success = remap_display_mode_if_needed(video_config, *launch_session, config);
     * @examples_end
     */
    bool remap_display_mode_if_needed(const config::video_t &video_config, const rtsp_stream::launch_session_t &session, SingleDisplayConfiguration &config) {
      const auto remapping_type {determine_remapping_type(video_config)};
      if (!remapping_type) {
        return true;
      }

      const auto &remapping_list {[&]() {
        using enum remapping_type_e;

        switch (*remapping_type) {
          case resolution_only:
            return video_config.dd.mode_remapping.resolution_only;
          case refresh_rate_only:
            return video_config.dd.mode_remapping.refresh_rate_only;
          case mixed:
          default:
            return video_config.dd.mode_remapping.mixed;
        }
      }()};

      if (remapping_list.empty()) {
        BOOST_LOG(debug) << "No values are available for display mode remapping.";
        return true;
      }
      BOOST_LOG(debug) << "Trying to remap display modes...";

      const auto entry_to_string {[type = *remapping_type](const config::video_t::dd_t::mode_remapping_entry_t &entry) {
        const bool mapping_resolution {is_resolution_mapped(type)};
        const bool mapping_fps {is_fps_mapped(type)};

        // clang-format off
        return (mapping_resolution ? "  - requested resolution: "s + entry.requested_resolution + "\n" : "") +
               (mapping_fps ?        "  - requested FPS: "s + entry.requested_fps + "\n" : "") +
               (mapping_resolution ? "  - final resolution: "s + entry.final_resolution + "\n" : "") +
               (mapping_fps ?        "  - final refresh rate: "s + entry.final_refresh_rate : "");
        // clang-format on
      }};

      for (const auto &entry : remapping_list) {
        const auto parsed_entry {parse_remapping_entry(entry, *remapping_type)};
        if (!parsed_entry) {
          BOOST_LOG(error) << "Failed to parse remapping entry from:\n"
                           << entry_to_string(entry);
          return false;
        }

        if (!parsed_entry->final_resolution && !parsed_entry->final_refresh_rate) {
          BOOST_LOG(error) << "At least one final value must be set for remapping display modes! Entry:\n"
                           << entry_to_string(entry);
          return false;
        }

        if (!session.enable_sops && (parsed_entry->requested_resolution || parsed_entry->final_resolution)) {
          BOOST_LOG(warning) << R"(Skipping remapping entry, because the "Optimize game settings" is not set in the client! Entry:\n)"
                             << entry_to_string(entry);
          continue;
        }

        // Note: at this point config should already have parsed resolution set.
        if (parsed_entry->requested_resolution && parsed_entry->requested_resolution != config.m_resolution) {
          BOOST_LOG(verbose) << "Skipping remapping because requested resolutions do not match! Entry:\n"
                             << entry_to_string(entry);
          continue;
        }

        // Note: at this point config should already have parsed refresh rate set.
        if (parsed_entry->requested_fps && parsed_entry->requested_fps != config.m_refresh_rate) {
          BOOST_LOG(verbose) << "Skipping remapping because requested FPS do not match! Entry:\n"
                             << entry_to_string(entry);
          continue;
        }

        BOOST_LOG(info) << "Remapping requested display mode. Entry:\n"
                        << entry_to_string(entry);
        if (parsed_entry->final_resolution) {
          config.m_resolution = parsed_entry->final_resolution;
        }
        if (parsed_entry->final_refresh_rate) {
          config.m_refresh_rate = parsed_entry->final_refresh_rate;
        }
        break;
      }

      return true;
    }

#if defined(_WIN32) || defined(__APPLE__)
    /**
     * @brief Create the persistence object shared by the settings manager and the revert loop.
     * @param persistence_filepath File location for saving persistent state.
     * @return Persistence wrapper that reports whether a settings record remains stored.
     */
    std::shared_ptr<watched_settings_persistence_t> make_persistence_watch(const std::filesystem::path &persistence_filepath) {
      auto watch {std::make_shared<watched_settings_persistence_t>(std::make_shared<FileSettingsPersistence>(persistence_filepath))};
      DD_DATA.persistence_watch = watch;
      return watch;
    }
#endif

#ifdef _WIN32
    /**
     * @brief Windows display device wrapper that applies preferred virtual resolutions without recording fallback modes for revert.
     *
     * When switching to a single virtual display, Windows defaults to 1366x768 if no source mode is supplied.
     * Passing the preferred source mode atomically avoids flashing 1366x768 on entry, and applying post-topology
     * virtual resolutions directly through `WinDisplayDevice` keeps `SettingsManager` from recording 1366x768
     * as an original mode to revert to on stream exit.
     */
    class virtual_resolution_display_device_t final: public WinDisplayDeviceInterface {
    public:
      virtual_resolution_display_device_t(std::shared_ptr<WinApiLayer> api, std::shared_ptr<WinDisplayDevice> inner):
          api {std::move(api)},
          inner {std::move(inner)} {}

      void set_pending_single_display_mode(std::optional<std::pair<std::string, Resolution>> mode) {
        std::lock_guard lock {hint_mutex};
        pending_single_display_mode = std::move(mode);
      }

      /**
       * @brief Mark whether the wrapper is currently executing a revert topology switch.
       * @param reverting True to attempt `SDC_TOPOLOGY_SUPPLIED` before falling back to `inner->setTopology()`.
       */
      void set_reverting_topology(const bool reverting) {
        reverting_topology.store(reverting);
      }

      /**
       * @brief Restore a saved topology by trying Windows CCD DB (`SDC_TOPOLOGY_SUPPLIED`) first, then `inner->setTopology()`.
       * @param topology Active topology groups to restore.
       * @return True when the topology was applied and verified.
       */
      [[nodiscard]] bool restore_topology_with_fallback(const ActiveTopology &topology) {
        if (try_set_topology_supplied(topology)) {
          return true;
        }
        return inner->setTopology(topology);
      }

      [[nodiscard]] bool apply_virtual_mode_direct(
        const std::string &device_id,
        const Resolution &resolution,
        std::optional<unsigned int> refresh_rate = std::nullopt
      ) {
        auto modes = inner->getCurrentDisplayModes({device_id});
        const auto it = modes.find(device_id);
        if (it == modes.end()) {
          return false;
        }
        const auto previous_mode = it->second;
        it->second.m_resolution = resolution;
        if (refresh_rate && *refresh_rate > 1) {
          it->second.m_refresh_rate = Rational {*refresh_rate, 1};
          if (inner->setDisplayModes(modes)) {
            BOOST_LOG(info) << "Applied virtual display mode for " << device_id << ": "
                            << resolution.m_width << 'x' << resolution.m_height << '@' << *refresh_rate << "Hz.";
            return true;
          }
          BOOST_LOG(warning) << "Direct virtual mode apply via SetDisplayConfig with refresh rate " << *refresh_rate
                             << "Hz failed for " << device_id << " (" << resolution.m_width << 'x' << resolution.m_height
                             << "); trying ChangeDisplaySettingsExW fallback.";
          if (try_apply_mode_via_change_display_settings(inner->getDisplayName(device_id), resolution, *refresh_rate)) {
            return true;
          }
          BOOST_LOG(warning) << "Direct virtual mode apply with refresh rate " << *refresh_rate
                             << "Hz failed for " << device_id << "; falling back to resolution only.";
          it->second.m_refresh_rate = previous_mode.m_refresh_rate;
        }
        return inner->setDisplayModes(modes);
      }

      [[nodiscard]] bool apply_resolution_direct(const std::string &device_id, const Resolution &resolution) {
        return apply_virtual_mode_direct(device_id, resolution, std::nullopt);
      }

      [[nodiscard]] bool isApiAccessAvailable() const override {
        return evaluate_windows_display_api_availability(
          []() -> long {
            return ::SetDisplayConfig(0, nullptr, 0, nullptr, SDC_VALIDATE | SDC_USE_DATABASE_CURRENT);
          },
          []() -> active_display_config_probe_t {
            constexpr UINT32 qdc_flags = QDC_ONLY_ACTIVE_PATHS;
            constexpr int max_qdc_attempts = 5;
            std::vector<DISPLAYCONFIG_PATH_INFO> paths;
            std::vector<DISPLAYCONFIG_MODE_INFO> modes;
            LONG qdc_rc = ERROR_INSUFFICIENT_BUFFER;

            for (int attempt = 0; attempt < max_qdc_attempts; ++attempt) {
              UINT32 path_count = 0;
              UINT32 mode_count = 0;
              qdc_rc = ::GetDisplayConfigBufferSizes(qdc_flags, &path_count, &mode_count);
              if (qdc_rc != ERROR_SUCCESS) {
                return {.query_status = qdc_rc};
              }
              if (path_count == 0) {
                return {.query_status = ERROR_SUCCESS, .has_active_paths = false};
              }
              paths.resize(path_count);
              modes.resize(mode_count);
              qdc_rc = ::QueryDisplayConfig(qdc_flags, &path_count, paths.data(), &mode_count, modes.data(), nullptr);
              if (qdc_rc == ERROR_SUCCESS) {
                paths.resize(path_count);
                modes.resize(mode_count);
                break;
              }
              if (qdc_rc != ERROR_INSUFFICIENT_BUFFER) {
                return {.query_status = qdc_rc};
              }
            }

            if (qdc_rc != ERROR_SUCCESS) {
              return {.query_status = qdc_rc};
            }
            if (paths.empty()) {
              return {.query_status = ERROR_SUCCESS, .has_active_paths = false};
            }

            const LONG supplied_rc = ::SetDisplayConfig(
              static_cast<UINT32>(paths.size()),
              paths.data(),
              static_cast<UINT32>(modes.size()),
              modes.empty() ? nullptr : modes.data(),
              SDC_VALIDATE | SDC_USE_SUPPLIED_DISPLAY_CONFIG
            );
            return {
              .query_status = ERROR_SUCCESS,
              .validate_status = supplied_rc,
              .has_active_paths = true,
            };
          }
        );
      }

      [[nodiscard]] EnumeratedDeviceList enumAvailableDevices() const override {
        const auto started = std::chrono::steady_clock::now();
        auto devices = inner->enumAvailableDevices();
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
        log_slow_or_failed_display_api("enumAvailableDevices", elapsed, devices.empty());
        return devices;
      }

      [[nodiscard]] std::string getDisplayName(const std::string &device_id) const override {
        return inner->getDisplayName(device_id);
      }

      [[nodiscard]] ActiveTopology getCurrentTopology() const override {
        return inner->getCurrentTopology();
      }

      [[nodiscard]] bool isTopologyValid(const ActiveTopology &topology) const override {
        return inner->isTopologyValid(topology);
      }

      [[nodiscard]] bool isTopologyTheSame(const ActiveTopology &lhs, const ActiveTopology &rhs) const override {
        return inner->isTopologyTheSame(lhs, rhs);
      }

      [[nodiscard]] bool setTopology(const ActiveTopology &new_topology) override {
        std::optional<std::pair<std::string, Resolution>> hint;
        {
          std::lock_guard lock {hint_mutex};
          hint = pending_single_display_mode;
        }

        if (hint && new_topology.size() == 1 && new_topology.front().size() == 1 && new_topology.front().front() == hint->first) {
          if (try_set_single_display_topology_with_resolution(new_topology, hint->first, hint->second)) {
            return true;
          }
        } else if (reverting_topology.load()) {
          if (try_set_topology_supplied(new_topology)) {
            return true;
          }
        }

        return inner->setTopology(new_topology);
      }

      [[nodiscard]] DeviceDisplayModeMap getCurrentDisplayModes(const StringSet &device_ids) const override {
        return inner->getCurrentDisplayModes(device_ids);
      }

      [[nodiscard]] bool setDisplayModes(const DeviceDisplayModeMap &modes) override {
        return inner->setDisplayModes(modes);
      }

      [[nodiscard]] bool isPrimary(const std::string &device_id) const override {
        return inner->isPrimary(device_id);
      }

      [[nodiscard]] bool setAsPrimary(const std::string &device_id) override {
        return inner->setAsPrimary(device_id);
      }

      [[nodiscard]] HdrStateMap getCurrentHdrStates(const StringSet &device_ids) const override {
        return inner->getCurrentHdrStates(device_ids);
      }

      [[nodiscard]] bool setHdrStates(const HdrStateMap &states) override {
        return inner->setHdrStates(states);
      }

    private:
      /**
       * @brief Apply a display resolution and refresh rate via Win32 `ChangeDisplaySettingsExW` using a driver-reported mode.
       *
       * Acts as a fallback when `WinDisplayDevice::setDisplayModes` rejects an explicit refresh rate on IddCx/MttVDD
       * drivers due to `DISPLAYCONFIG_RATIONAL` mismatches or `SDC_VIRTUAL_MODE_AWARE` constraints.
       *
       * @param display_name Windows GDI display name (for example `\\.\DISPLAY2`).
       * @param resolution Target pixel dimensions.
       * @param refresh_rate Target refresh rate in Hz.
       * @return True when Windows reports `DISP_CHANGE_SUCCESSFUL` for the matched driver mode.
       */
      [[nodiscard]] static bool try_apply_mode_via_change_display_settings(
        const std::string &display_name,
        const Resolution &resolution,
        const unsigned int refresh_rate
      ) {
        if (display_name.empty() || resolution.m_width == 0 || resolution.m_height == 0 || refresh_rate <= 1) {
          return false;
        }
        const auto wide_name = utf_utils::from_utf8(display_name);
        if (wide_name.empty()) {
          return false;
        }

        std::optional<DEVMODEW> match;
        for (DWORD mode_index = 0;; ++mode_index) {
          DEVMODEW candidate {};
          candidate.dmSize = sizeof(DEVMODEW);
          if (!EnumDisplaySettingsExW(wide_name.c_str(), mode_index, &candidate, 0)) {
            break;
          }
          if (candidate.dmPelsWidth != resolution.m_width ||
              candidate.dmPelsHeight != resolution.m_height ||
              candidate.dmDisplayFrequency != refresh_rate) {
            continue;
          }
          if (candidate.dmBitsPerPel != 0 && candidate.dmBitsPerPel < 32) {
            continue;
          }
          match = candidate;
          if (candidate.dmBitsPerPel >= 32) {
            break;
          }
        }
        if (!match) {
          BOOST_LOG(warning) << "No EnumDisplaySettingsExW mode found for " << display_name
                             << " at " << resolution.m_width << 'x' << resolution.m_height << '@' << refresh_rate << "Hz.";
          return false;
        }

        DEVMODEW desired = *match;
        desired.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
        if (match->dmBitsPerPel >= 32) {
          desired.dmFields |= DM_BITSPERPEL;
        }
        const LONG status = ChangeDisplaySettingsExW(wide_name.c_str(), &desired, nullptr, 0, nullptr);
        if (status != DISP_CHANGE_SUCCESSFUL) {
          BOOST_LOG(warning) << "ChangeDisplaySettingsExW(" << display_name << ", "
                             << resolution.m_width << 'x' << resolution.m_height << '@' << refresh_rate
                             << "Hz) failed with status " << status << '.';
          return false;
        }
        BOOST_LOG(info) << "Applied virtual display mode via ChangeDisplaySettingsExW: "
                        << display_name << " -> " << resolution.m_width << 'x' << resolution.m_height << '@' << refresh_rate << "Hz.";
        return true;
      }

      [[nodiscard]] bool try_set_single_display_topology_with_resolution(const ActiveTopology &new_topology, const std::string &device_id, const Resolution &resolution) {
        if (!inner->isTopologyValid(new_topology)) {
          return false;
        }
        const auto current_topology = inner->getCurrentTopology();
        if (!inner->isTopologyValid(current_topology) || inner->isTopologyTheSame(current_topology, new_topology)) {
          return false;
        }
        const auto original_data = api->queryDisplayConfig(QueryType::All);
        if (!original_data) {
          return false;
        }
        const auto path_it = std::ranges::find_if(original_data->m_paths, [&](const auto &path) {
          return path.targetInfo.targetAvailable == TRUE &&
                 api->getDeviceId(path) == device_id &&
                 !api->getDisplayName(path).empty();
        });
        if (path_it == original_data->m_paths.end()) {
          return false;
        }

        auto path = *path_it;
        path.flags = DISPLAYCONFIG_PATH_ACTIVE;
        path.sourceInfo.modeInfoIdx = 0;
        path.targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;

        DISPLAYCONFIG_MODE_INFO source_mode {};
        source_mode.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE;
        source_mode.id = path.sourceInfo.id;
        source_mode.adapterId = path.sourceInfo.adapterId;
        source_mode.sourceMode.width = resolution.m_width;
        source_mode.sourceMode.height = resolution.m_height;
        source_mode.sourceMode.pixelFormat = DISPLAYCONFIG_PIXELFORMAT_32BPP;
        source_mode.sourceMode.position = {0, 0};

        std::vector<DISPLAYCONFIG_PATH_INFO> paths {path};
        std::vector<DISPLAYCONFIG_MODE_INFO> modes {source_mode};

        // Omit SDC_VIRTUAL_MODE_AWARE when supplying only a source mode on an inactive path;
        // Windows rejects source-only virtual-mode configs with ERROR_INVALID_PARAMETER (87).
        constexpr std::array<UINT32, 2> flag_attempts {
          SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG,
          SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES
        };
        for (const UINT32 flags : flag_attempts) {
          const LONG result = api->setDisplayConfig(paths, modes, flags);
          if (result != ERROR_SUCCESS) {
            BOOST_LOG(debug) << "Atomic single-display switch to " << resolution.m_width << "x" << resolution.m_height
                             << " with flags 0x" << std::hex << flags << std::dec << " returned " << result;
            continue;
          }
          if (const auto updated = inner->getCurrentTopology(); inner->isTopologyValid(updated) && inner->isTopologyTheSame(new_topology, updated)) {
            BOOST_LOG(info) << "Switched directly to virtual display at " << resolution.m_width << "x" << resolution.m_height << ".";
            return true;
          }
          constexpr UINT32 undo_flags {SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_VIRTUAL_MODE_AWARE};
          static_cast<void>(api->setDisplayConfig(original_data->m_paths, original_data->m_modes, undo_flags));
        }

        return false;
      }

      /**
       * @brief Attempt to restore a topology from Windows' CCD database using `SDC_TOPOLOGY_SUPPLIED`.
       * @param new_topology Target active topology groups.
       * @return True when Windows accepted the switch and the resulting topology matches `new_topology`.
       */
      [[nodiscard]] bool try_set_topology_supplied(const ActiveTopology &new_topology) {
        if (!inner->isTopologyValid(new_topology)) {
          return false;
        }
        const auto current_topology = inner->getCurrentTopology();
        if (!inner->isTopologyValid(current_topology)) {
          return false;
        }
        if (inner->isTopologyTheSame(current_topology, new_topology)) {
          return true;
        }
        const auto original_data = api->queryDisplayConfig(QueryType::All);
        if (!original_data) {
          return false;
        }
        const auto path_data = win_utils::collectSourceDataForMatchingPaths(*api, original_data->m_paths);
        if (path_data.empty()) {
          return false;
        }
        auto paths = win_utils::makePathsForNewTopology(new_topology, path_data, original_data->m_paths);
        if (paths.empty()) {
          return false;
        }

        constexpr UINT32 flags {SDC_APPLY | SDC_TOPOLOGY_SUPPLIED | SDC_ALLOW_PATH_ORDER_CHANGES | SDC_VIRTUAL_MODE_AWARE};
        const LONG result = api->setDisplayConfig(std::move(paths), {}, flags);
        if (result != ERROR_SUCCESS) {
          BOOST_LOG(debug) << "SDC_TOPOLOGY_SUPPLIED revert returned " << api->getErrorString(result)
                           << "; falling back to temporary supplied display config.";
          return false;
        }
        if (const auto updated = inner->getCurrentTopology(); inner->isTopologyValid(updated) && inner->isTopologyTheSame(new_topology, updated)) {
          BOOST_LOG(info) << "Reverted display topology using Windows CCD database (SDC_TOPOLOGY_SUPPLIED).";
          return true;
        }
        BOOST_LOG(debug) << "SDC_TOPOLOGY_SUPPLIED returned success but topology did not match; restoring snapshot before fallback.";
        constexpr UINT32 undo_flags {SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_VIRTUAL_MODE_AWARE};
        static_cast<void>(api->setDisplayConfig(original_data->m_paths, original_data->m_modes, undo_flags));
        return false;
      }

      std::shared_ptr<WinApiLayer> api;
      std::shared_ptr<WinDisplayDevice> inner;
      std::mutex hint_mutex {};
      std::optional<std::pair<std::string, Resolution>> pending_single_display_mode {};
      std::atomic_bool reverting_topology {false};  ///< True while `try_revert_settings` is executing a revert.
    };

    /**
     * @brief Check whether a Windows device node has any of the supplied hardware IDs.
     * @param node Device instance handle to inspect.
     * @param primary_id Primary hardware ID (case-insensitive).
     * @param fallback_id Secondary hardware ID (case-insensitive).
     * @return True when the node's hardware IDs include either ID.
     */
    bool devnode_matches_hardware_id(DEVINST node, const wchar_t *primary_id, const wchar_t *fallback_id) {
      ULONG type {};
      std::array<wchar_t, 1024> hardware_ids {};
      ULONG bytes = sizeof(hardware_ids);
      if (CM_Get_DevNode_Registry_PropertyW(node, CM_DRP_HARDWAREID, &type, hardware_ids.data(), &bytes, 0) != CR_SUCCESS || type != REG_MULTI_SZ || bytes < 2 * sizeof(wchar_t) || bytes > sizeof(hardware_ids) || bytes % sizeof(wchar_t) != 0 || hardware_ids[bytes / sizeof(wchar_t) - 1] != L'\0') {
        return false;
      }
      for (std::wstring_view ids {hardware_ids.data(), bytes / sizeof(wchar_t)}; !ids.empty() && ids.front() != L'\0';) {
        const auto length = ids.find(L'\0');
        const auto same_id = [&](const wchar_t *expected) {
          return CompareStringOrdinal(ids.data(), static_cast<int>(length), expected, -1, TRUE) == CSTR_EQUAL;
        };
        if (same_id(primary_id) || same_id(fallback_id)) {
          return true;
        }
        ids.remove_prefix(length + 1);
      }
      return false;
    }

    /**
     * @brief Check whether a Windows device node has the MttVDD hardware ID.
     * @param node Device instance handle to inspect.
     * @return True when the node's hardware IDs include `Root\MttVDD` or `MttVDD`.
     */
    bool is_mttvdd_devnode(DEVINST node) {
      return devnode_matches_hardware_id(node, L"Root\\MttVDD", L"MttVDD");
    }

    /**
     * @brief Check whether a Windows device node has the SideLanternVDD hardware ID.
     * @param node Device instance handle to inspect.
     * @return True when the node's hardware IDs include `Root\SideLantern\VDD` or `SideLanternVDD`.
     */
    bool is_sidelantern_vdd_devnode(DEVINST node) {
      return devnode_matches_hardware_id(node, SLVDD::SLVDD_HARDWARE_ID_W, L"SideLanternVDD");
    }

    /**
     * @brief Convert RFC 4122 big-endian UUID bytes to a Win32 `GUID`.
     * @param bytes 16-byte UUID in network byte order.
     * @return Equivalent Win32 `GUID`.
     */
    GUID to_win32_guid(const std::array<std::uint8_t, 16> &bytes) noexcept {
      GUID guid {};
      guid.Data1 = (static_cast<std::uint32_t>(bytes[0]) << 24) |
                   (static_cast<std::uint32_t>(bytes[1]) << 16) |
                   (static_cast<std::uint32_t>(bytes[2]) << 8) |
                   static_cast<std::uint32_t>(bytes[3]);
      guid.Data2 = static_cast<std::uint16_t>((static_cast<std::uint16_t>(bytes[4]) << 8) | bytes[5]);
      guid.Data3 = static_cast<std::uint16_t>((static_cast<std::uint16_t>(bytes[6]) << 8) | bytes[7]);
      std::copy(bytes.begin() + 8, bytes.end(), guid.Data4);
      return guid;
    }

    /**
     * @brief Compare two Win32 `GUID` values for equality.
     * @param lhs First GUID.
     * @param rhs Second GUID.
     * @return True when all bytes match.
     */
    bool guids_equal(const GUID &lhs, const GUID &rhs) noexcept {
      return std::memcmp(&lhs, &rhs, sizeof(GUID)) == 0;
    }

    constexpr std::uint32_t kMaxConsecutiveVddPingFailures = 5;

    /**
     * @brief Report whether a Win32 error from SideLanternVDD IOCTL indicates a dead or removed handle.
     * @param err Win32 error code captured immediately after `DeviceIoControl` failed.
     * @return True when retrying on the same handle cannot succeed.
     */
    bool is_fatal_vdd_io_error(const DWORD err) noexcept {
      switch (err) {
        case ERROR_DEVICE_NOT_CONNECTED:
        case ERROR_INVALID_HANDLE:
        case ERROR_GEN_FAILURE:
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
        case ERROR_BAD_COMMAND:
        case ERROR_OPERATION_ABORTED:
#ifdef ERROR_NO_SUCH_DEVICE
        case ERROR_NO_SUCH_DEVICE:
#endif
#ifdef ERROR_DEVICE_REMOVED
        case ERROR_DEVICE_REMOVED:
#endif
          return true;
        default:
          return false;
      }
    }

    /**
     * @brief Log SideLanternVDD devnode problem state once per state change when the interface cannot be opened.
     * @param reset True when the device opened cleanly (clears last logged state so future faults log again).
     */
    void log_sidelantern_vdd_devnode_status_if_changed(const bool reset = false) {
      static std::mutex log_mutex;
      static bool has_logged = false;
      static bool last_found = false;
      static ULONG last_status = 0;
      static ULONG last_problem = 0;

      if (reset) {
        std::lock_guard guard {log_mutex};
        has_logged = false;
        return;
      }

      bool found = false;
      ULONG dev_status = 0;
      ULONG dev_problem = 0;
      GUID display_class {0x4d36e968, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};
      const HDEVINFO devices = SetupDiGetClassDevsW(&display_class, nullptr, nullptr, 0);
      if (devices != INVALID_HANDLE_VALUE) {
        const std::unique_ptr<void, decltype(&SetupDiDestroyDeviceInfoList)> cleanup {devices, SetupDiDestroyDeviceInfoList};
        for (DWORD index = 0;; ++index) {
          SP_DEVINFO_DATA device {.cbSize = sizeof(SP_DEVINFO_DATA)};
          if (!SetupDiEnumDeviceInfo(devices, index, &device)) {
            break;
          }
          if (!is_sidelantern_vdd_devnode(device.DevInst)) {
            continue;
          }
          ULONG node_status = 0;
          ULONG node_problem = 0;
          const CONFIGRET cr = CM_Get_DevNode_Status(&node_status, &node_problem, device.DevInst, 0);
          // Skip non-present phantom devnodes left behind by uninstalled/superseded installs.
          if (cr == CR_NO_SUCH_DEVNODE) {
            continue;
          }
          found = true;
          dev_status = node_status;
          dev_problem = node_problem;
          break;
        }
      }

      std::lock_guard guard {log_mutex};
      if (has_logged && last_found == found && last_status == dev_status && last_problem == dev_problem) {
        return;
      }
      has_logged = true;
      last_found = found;
      last_status = dev_status;
      last_problem = dev_problem;

      if (found) {
        BOOST_LOG(warning) << "SideLanternVDD interface unavailable (devnode status=0x"
                           << std::hex << dev_status << std::dec << ", problem=" << dev_problem << ").";
      }
    }

    /**
     * @brief Ping a SideLanternVDD session under its leaf lock, retrying transient errors and closing stale handles on fatal errors.
     * @param session Active driver session owning `handle`.
     * @param is_heartbeat True when invoked by the periodic watchdog thread (applies transient retry cap).
     * @return True when the session handle remains healthy (or a transient heartbeat retry is still allowed).
     */
    bool ping_sidelantern_vdd_session(active_sidelantern_vdd_t &session, const bool is_heartbeat) {
      bool should_continue = true;
      bool has_err = false;
      DWORD captured_err = 0;
      std::uint32_t fail_count = 0;
      bool closed_stale = false;

      {
        std::lock_guard handle_lock {session.handle_mutex};
        if (session.handle_stale.load(std::memory_order_acquire) || !session.handle.valid()) {
          return false;
        }
        SetLastError(ERROR_SUCCESS);
        if (SLVDD::PingDriver(session.handle.get())) {
          session.consecutive_ping_failures.store(0, std::memory_order_release);
          return true;
        }
        captured_err = GetLastError();
        has_err = true;
        fail_count = session.consecutive_ping_failures.fetch_add(1, std::memory_order_acq_rel) + 1;
        const bool fatal = is_fatal_vdd_io_error(captured_err) || fail_count >= kMaxConsecutiveVddPingFailures;
        if (fatal) {
          session.handle_stale.store(true, std::memory_order_release);
          // Close the stale handle immediately so sunshine.exe never blocks a Device Manager restart.
          session.handle.reset();
          closed_stale = true;
          should_continue = false;
        } else if (!is_heartbeat) {
          should_continue = false;
        }
      }

      if (has_err) {
        if (closed_stale) {
          BOOST_LOG(warning) << "SideLanternVDD watchdog ping failed fatally (error " << captured_err
                             << ", consecutive=" << fail_count << "); closed stale driver handle.";
        } else {
          BOOST_LOG(warning) << "SideLanternVDD watchdog ping failed (error " << captured_err
                             << ", consecutive=" << fail_count << '/' << kMaxConsecutiveVddPingFailures << "); retrying.";
        }
      }
      return should_continue;
    }

    /**
     * @brief Open a SideLanternVDD device handle and verify protocol compatibility (`Major == 1`).
     * @return Valid RAII DriverHandle when present and compatible, otherwise an invalid handle.
     */
    SLVDD::DriverHandle open_compatible_sidelantern_vdd() {
      auto handle = SLVDD::OpenDevice();
      if (!handle.valid()) {
        log_sidelantern_vdd_devnode_status_if_changed(false);
        return {};
      }
      SetLastError(ERROR_SUCCESS);
      SLVDD::SLVDD_GET_PROTOCOL_VERSION_OUT version_out = {};
      if (!SLVDD::GetProtocolVersion(handle.get(), version_out)) {
        const DWORD err = GetLastError();
        BOOST_LOG(warning) << "SideLanternVDD device opened but SLVDD_IOCTL_GET_PROTOCOL_VERSION failed (error "
                           << err << ").";
        return {};
      }
      if (version_out.Version.Major != 1 || !SLVDD::IsProtocolCompatible(version_out.Version)) {
        BOOST_LOG(warning) << "SideLanternVDD protocol version "
                           << static_cast<unsigned int>(version_out.Version.Major) << '.'
                           << static_cast<unsigned int>(version_out.Version.Minor) << '.'
                           << static_cast<unsigned int>(version_out.Version.Incremental)
                           << " is incompatible with host major version 1.";
        return {};
      }
      log_sidelantern_vdd_devnode_status_if_changed(true);
      return handle;
    }

    /** @brief Key used for the desktop manual SideLanternVDD toggle. */
    inline constexpr std::string_view MANUAL_VDD_CLIENT_KEY {"sidelantern-desktop-manual"};

    /**
     * @brief Report whether a compatible SideLanternVDD driver is currently installed and reachable.
     * @note Caller may hold `DD_DATA.mutex`.
     * @return True when an active session handle responds to ping or a compatible driver probe succeeds.
     */
    bool sidelantern_vdd_driver_ready() {
      for (const auto &[_, session] : DD_DATA.active_sidelantern_vdds) {
        if (session && !session->torn_down.load() && !session->handle_stale.load()) {
          if (ping_sidelantern_vdd_session(*session, false)) {
            return true;
          }
        }
      }
      auto probe = open_compatible_sidelantern_vdd();
      return probe.valid();
    }

    /**
     * @brief Release a COM interface pointer safely.
     * @tparam T COM interface type.
     * @param ptr Interface pointer to release.
     */
    template<typename T>
    void release_com(T *ptr) noexcept {
      if (ptr) {
        ptr->Release();
      }
    }

    /**
     * @brief Resolve the preferred hardware DXGI render adapter LUID for SideLanternVDD.
     *
     * Matches `adapter_name` case-insensitively when configured; otherwise selects the non-software
     * adapter with the largest dedicated video memory.
     *
     * @param adapter_name Optional configured `config::video.adapter_name`.
     * @return Adapter LUID when found, otherwise `std::nullopt`.
     */
    std::optional<LUID> resolve_preferred_render_adapter_luid(std::string_view adapter_name) {
      IDXGIFactory1 *raw_factory = nullptr;
      const HRESULT hr = CreateDXGIFactory1(IID_IDXGIFactory1, reinterpret_cast<void **>(&raw_factory));
      if (FAILED(hr) || !raw_factory) {
        return std::nullopt;
      }
      const std::unique_ptr<IDXGIFactory1, decltype(&release_com<IDXGIFactory1>)> factory {
        raw_factory,
        &release_com<IDXGIFactory1>
      };

      std::optional<LUID> matched_luid;
      std::optional<LUID> best_luid;
      SIZE_T best_vram = 0;

      for (UINT index = 0;; ++index) {
        IDXGIAdapter1 *raw_adapter = nullptr;
        if (factory->EnumAdapters1(index, &raw_adapter) == DXGI_ERROR_NOT_FOUND) {
          break;
        }
        if (!raw_adapter) {
          continue;
        }
        const std::unique_ptr<IDXGIAdapter1, decltype(&release_com<IDXGIAdapter1>)> adapter {
          raw_adapter,
          &release_com<IDXGIAdapter1>
        };
        DXGI_ADAPTER_DESC1 desc = {};
        if (FAILED(adapter->GetDesc1(&desc))) {
          continue;
        }
        if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) {
          continue;
        }
        if (!adapter_name.empty()) {
          const auto desc_utf8 = utf_utils::to_utf8(desc.Description);
          if (boost::iequals(desc_utf8, adapter_name)) {
            matched_luid = desc.AdapterLuid;
            break;
          }
        }
        if (!best_luid || desc.DedicatedVideoMemory > best_vram) {
          best_luid = desc.AdapterLuid;
          best_vram = desc.DedicatedVideoMemory;
        }
      }

      return matched_luid ? matched_luid : best_luid;
    }

    /**
     * @brief Compute the keep-alive ping interval from the driver's configured watchdog timeout.
     * @param device Open SideLanternVDD device handle.
     * @return Ping interval clamped to `[250ms, 1000ms]` (defaults to `1000ms`).
     */
    std::chrono::milliseconds sidelantern_vdd_ping_interval(HANDLE device) {
      SLVDD::SLVDD_GET_WATCHDOG_OUT watchdog = {};
      if (SLVDD::GetWatchdogTimeout(device, watchdog) && watchdog.Timeout > 0) {
        const auto ms = std::max<std::uint32_t>(watchdog.Timeout * 1000U / 3U, 250U);
        return std::chrono::milliseconds {std::min<std::uint32_t>(ms, 1000U)};
      }
      return std::chrono::milliseconds {1000};
    }

    /** @brief CCD identity resolved after waiting for a newly added SideLanternVDD target. */
    struct arrived_sidelantern_monitor_t {
      std::string device_id;  ///< Stable libdisplaydevice ID for the arrived virtual monitor.
      std::string display_name;  ///< Active GDI display name (may be empty if not yet active).
    };

    /**
     * @brief Poll CCD paths until the arrived `(AdapterLuid, TargetId)` appears as available.
     * @param api Windows DisplayConfig API layer.
     * @param added Output struct returned by `SLVDD::AddVirtualDisplay`.
     * @param timeout Maximum duration to wait.
     * @return Resolved CCD identity, or `std::nullopt` on timeout.
     */
    std::optional<arrived_sidelantern_monitor_t> wait_for_sidelantern_vdd_arrival(
      const WinApiLayer &api,
      const SLVDD::SLVDD_ADD_OUT &added,
      const std::chrono::milliseconds timeout = std::chrono::milliseconds {3000}
    ) {
      const auto deadline = std::chrono::steady_clock::now() + timeout;
      while (true) {
        if (const auto all_paths = api.queryDisplayConfig(QueryType::All)) {
          for (const auto &path : all_paths->m_paths) {
            if (!path.targetInfo.targetAvailable) {
              continue;
            }
            if (path.targetInfo.id != added.TargetId ||
                path.targetInfo.adapterId.LowPart != added.AdapterLuid.LowPart ||
                path.targetInfo.adapterId.HighPart != added.AdapterLuid.HighPart) {
              continue;
            }
            auto device_id = api.getDeviceId(path);
            if (device_id.empty()) {
              continue;
            }
            std::string display_name;
            wchar_t gdi_name[CCHDEVICENAME] = {};
            if (SLVDD::GetAddedDisplayName(added, gdi_name)) {
              display_name = utf_utils::to_utf8(gdi_name);
            } else {
              display_name = api.getDisplayName(path);
            }
            return arrived_sidelantern_monitor_t {
              .device_id = std::move(device_id),
              .display_name = std::move(display_name),
            };
          }
        }
        if (std::chrono::steady_clock::now() >= deadline) {
          return std::nullopt;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds {50});
      }
    }

    /**
     * @brief Enumerate display device IDs whose parent SetupAPI devnode matches @p predicate.
     * @param predicate Hardware ID matcher function.
     * @return Stable display IDs for matching available outputs.
     */
    StringSet enumerate_virtual_targets_matching(bool (*predicate)(DEVINST)) {
      StringSet targets;
      const WinApiLayer api;
      const auto paths = api.queryDisplayConfig(QueryType::All);
      const auto interfaces = SetupDiCreateDeviceInfoList(nullptr, nullptr);
      if (interfaces == INVALID_HANDLE_VALUE) {
        return targets;
      }
      const std::unique_ptr<void, decltype(&SetupDiDestroyDeviceInfoList)> cleanup {interfaces, SetupDiDestroyDeviceInfoList};
      if (!paths) {
        return targets;
      }

      for (const auto &path : paths->m_paths) {
        if (!path.targetInfo.targetAvailable) {
          continue;
        }
        const auto monitor_path = utf_utils::from_utf8(api.getMonitorDevicePath(path));
        SP_DEVICE_INTERFACE_DATA monitor {.cbSize = sizeof(SP_DEVICE_INTERFACE_DATA)};
        if (monitor_path.empty() || !SetupDiOpenDeviceInterfaceW(interfaces, monitor_path.c_str(), 0, &monitor)) {
          continue;
        }

        DWORD required_bytes {};
        SP_DEVINFO_DATA device {.cbSize = sizeof(SP_DEVINFO_DATA)};
        // SetupAPI can fill device info without copying the variable-length interface path.
        SetupDiGetDeviceInterfaceDetailW(interfaces, &monitor, nullptr, 0, &required_bytes, &device);
        DEVINST parent {};
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || required_bytes == 0 || CM_Get_Parent(&parent, device.DevInst, 0) != CR_SUCCESS) {
          continue;
        }

        if (predicate(parent)) {
          if (auto id = api.getDeviceId(path); !id.empty()) {
            targets.insert(std::move(id));
          }
        }
      }
      return targets;
    }

    /**
     * @brief Enumerate currently arrived SideLanternVDD CCD target device IDs.
     * @return Set of Windows stable display device IDs backed by SideLanternVDD.
     */
    StringSet enumerate_sidelantern_vdd_targets() {
      return enumerate_virtual_targets_matching(&is_sidelantern_vdd_devnode);
    }

    /**
     * @brief Check whether a previously arrived `(AdapterLuid, TargetId)` is still present and available in CCD.
     * @param api Windows DisplayConfig API layer.
     * @param added Output struct returned by `SLVDD::AddVirtualDisplay`.
     * @return True when a matching path with `targetAvailable == TRUE` still exists.
     */
    bool is_sidelantern_vdd_target_available(const WinApiLayer &api, const SLVDD::SLVDD_ADD_OUT &added) {
      const auto all_paths = api.queryDisplayConfig(QueryType::All);
      if (!all_paths) {
        return false;
      }
      return std::ranges::any_of(all_paths->m_paths, [&](const auto &path) {
        return path.targetInfo.targetAvailable == TRUE &&
               path.targetInfo.id == added.TargetId &&
               path.targetInfo.adapterId.LowPart == added.AdapterLuid.LowPart &&
               path.targetInfo.adapterId.HighPart == added.AdapterLuid.HighPart;
      });
    }

    /**
     * @brief Idempotently remove a SideLanternVDD monitor, stop/join its watchdog, and close its handle.
     *
     * Safe to invoke outside `DD_DATA.mutex` and concurrently from multiple teardown paths.
     *
     * @param session Active session handle (nullable).
     */
    void teardown_sidelantern_vdd_session(const std::shared_ptr<active_sidelantern_vdd_t> &session) {
      if (!session) {
        return;
      }
      std::lock_guard lifecycle_lock {session->lifecycle_mutex};
      if (session->torn_down.exchange(true)) {
        return;
      }
      run_dynamic_vdd_teardown(dynamic_vdd_teardown_ops_t {
        .restore_topology = {},
        .remove_virtual_display = [&] {
          std::lock_guard handle_lock {session->handle_mutex};
          if (session->handle.valid() && !session->handle_stale.load(std::memory_order_acquire)) {
            SetLastError(ERROR_SUCCESS);
            if (!SLVDD::RemoveVirtualDisplay(session->handle.get(), session->monitor_guid)) {
              const DWORD err = GetLastError();
              if (err != ERROR_NOT_FOUND) {
                BOOST_LOG(warning) << "SLVDD::RemoveVirtualDisplay failed (error " << err << ").";
              }
            }
          }
        },
        .stop_watchdog_and_close = [&] {
          // Stop and join BEFORE closing the handle so the heartbeat thread never touches a closed HANDLE.
          session->watchdog.stop();
          std::lock_guard handle_lock {session->handle_mutex};
          session->handle_stale.store(true, std::memory_order_release);
          session->handle.reset();
        },
      });
    }

    /**
     * @brief Queue deferred removal of @p session to execute once `try_revert_settings` restores physical displays.
     * @note The caller must hold `DD_DATA.mutex`.
     * @param session Active dynamic virtual monitor session whose removal must wait for physical recovery.
     */
    void schedule_deferred_sidelantern_vdd_removal_unlocked(std::shared_ptr<active_sidelantern_vdd_t> session) {
      if (!session || !DD_DATA.deferred_vdd_removal_state) {
        return;
      }
      DD_DATA.deferred_vdd_removal_state->set([session = std::move(session)] {
        teardown_sidelantern_vdd_session(session);
      });
    }

    /**
     * @brief Check whether removing a dynamic monitor in `DD_DATA.active_sidelantern_vdds` is currently safe.
     * @note The caller must hold `DD_DATA.mutex`.
     * @param device_id Real Windows CCD device ID of the virtual monitor.
     * @param allow_while_secondary_recovery True when removing a non-last `extend` monitor while an active `secondary` virtual display keeps the desktop lit.
     * @return True when removing @p device_id will not leave 0 active displays (and physical recovery is clear unless @p allow_while_secondary_recovery is true).
     */
    bool can_safely_remove_active_sidelantern_vdd_unlocked(std::string_view device_id, const bool allow_while_secondary_recovery = false) {
      const bool has_recovery = !allow_while_secondary_recovery && DD_DATA.secondary_recovery_state && DD_DATA.secondary_recovery_state->has_recovery();
      if (!DD_DATA.sm_instance) {
        return !has_recovery;
      }
      const auto devices = DD_DATA.sm_instance->execute([](auto &settings_iface) {
        return settings_iface.enumAvailableDevices();
      });
      return can_safely_remove_virtual_display(devices, device_id, has_recovery);
    }

    /**
     * @brief Collect the real CCD device IDs of active sibling dynamic SideLanternVDD monitors.
     * @note The caller must hold `DD_DATA.mutex`.
     * @param exclude_map_key Map key in `DD_DATA.active_sidelantern_vdds` to exclude.
     * @return Set of active sibling virtual display device IDs.
     */
    StringSet active_sibling_sidelantern_vdd_ids_unlocked(std::string_view exclude_map_key) {
      StringSet sibling_ids;
      for (const auto &[key, session] : DD_DATA.active_sidelantern_vdds) {
        if (key != exclude_map_key && session && !session->torn_down.load() && !session->device_id.empty()) {
          sibling_ids.insert(session->device_id);
        }
      }
      return sibling_ids;
    }

    /**
     * @brief Find an active, non-torn-down SideLanternVDD session by map key (or fallback to active secondary, manual, then any healthy session).
     * @note The caller must hold `DD_DATA.mutex`.
     * @param client_key Client key to look up, or empty to prefer an active secondary claim's session, then manual, then first healthy session.
     * @return Active session pointer, or nullptr if none matches.
     */
    std::shared_ptr<active_sidelantern_vdd_t> find_active_sidelantern_vdd_unlocked(std::string_view client_key = {}) {
      if (!client_key.empty()) {
        const auto it = DD_DATA.active_sidelantern_vdds.find(std::string {client_key});
        if (it != DD_DATA.active_sidelantern_vdds.end() && it->second && !it->second->torn_down.load()) {
          return it->second;
        }
        return {};
      }
      if (!DD_DATA.active_secondary_vdd_key.empty()) {
        if (const auto secondary = DD_DATA.active_sidelantern_vdds.find(DD_DATA.active_secondary_vdd_key);
            secondary != DD_DATA.active_sidelantern_vdds.end() && secondary->second && !secondary->second->torn_down.load()) {
          return secondary->second;
        }
      }
      if (const auto manual = DD_DATA.active_sidelantern_vdds.find(std::string {MANUAL_VDD_CLIENT_KEY});
          manual != DD_DATA.active_sidelantern_vdds.end() && manual->second && !manual->second->torn_down.load()) {
        return manual->second;
      }
      for (const auto &[_, session] : DD_DATA.active_sidelantern_vdds) {
        if (session && !session->torn_down.load()) {
          return session;
        }
      }
      return {};
    }

    /**
     * @brief Start the watchdog thread for an active SideLanternVDD session.
     * @param session Active driver session owning the open handle.
     */
    void start_sidelantern_vdd_watchdog(active_sidelantern_vdd_t &session) {
      std::chrono::milliseconds interval {1000};
      {
        std::lock_guard handle_lock {session.handle_mutex};
        if (session.handle.valid() && !session.handle_stale.load(std::memory_order_acquire)) {
          interval = sidelantern_vdd_ping_interval(session.handle.get());
        }
      }
      session.watchdog.start(
        [&session] {
          return ping_sidelantern_vdd_session(session, true);
        },
        interval
      );
    }

    void flush_pending_revert_unlocked(bool schedule_on_failure);

    /**
     * @brief Attach a dynamic SideLanternVDD monitor for @p client_id (or safely reuse a healthy matching one).
     *
     * Preserves sibling virtual displays belonging to other clients in `DD_DATA.active_sidelantern_vdds`.
     * Temporarily releases @p lock during blocking watchdog `join()` and the bounded 3s CCD arrival poll
     * so concurrent callers (`map_output_name`, `enumerate_devices`, status queries) are never stalled.
     *
     * @note @p lock must own `DD_DATA.mutex` on entry and will own `DD_DATA.mutex` on return.
     * @param lock Caller-owned unique lock over `DD_DATA.mutex`.
     * @param mode Normalized exact preferred display mode.
     * @param client_id Client identifier used as map key and for deterministic MonitorGuid derivation.
     * @param client_name Optional client name used for EDID product name.
     * @param owned_by_stream True when created for a streaming session claim.
     * @return Attached session handle, or nullptr on failure.
     */
    std::shared_ptr<active_sidelantern_vdd_t> attach_sidelantern_vdd_unlocked(
      std::unique_lock<std::mutex> &lock,
      const dynamic_vdd_mode_t &mode,
      std::string_view client_id,
      std::string_view client_name,
      const bool owned_by_stream
    ) {
      const auto map_key = normalize_vdd_map_key(client_id);
      const auto guid_bytes = derive_client_virtual_monitor_guid(client_id);
      const auto win_guid = to_win32_guid(guid_bytes);
      const auto serial = make_virtual_monitor_serial(guid_bytes);
      const auto edid_name = make_virtual_monitor_device_name(client_name);

      if (const auto existing_it = DD_DATA.active_sidelantern_vdds.find(map_key);
          existing_it != DD_DATA.active_sidelantern_vdds.end()) {
        auto existing = existing_it->second;
        if (existing && !existing->torn_down.load() && !existing->handle_stale.load()) {
          if (guids_equal(existing->monitor_guid, win_guid) && existing->mode == mode && !existing->device_id.empty()) {
            const WinApiLayer api;
            const bool ping_ok = ping_sidelantern_vdd_session(*existing, false);
            const bool target_ok = ping_ok && is_sidelantern_vdd_target_available(api, existing->add_out);
            if (target_ok) {
              if (!existing->watchdog.is_running()) {
                BOOST_LOG(warning) << "SideLanternVDD watchdog was not running for reused monitor "
                                   << format_virtual_monitor_guid(guid_bytes) << "; restarting heartbeat.";
                start_sidelantern_vdd_watchdog(*existing);
              }
              if (existing->watchdog.is_running()) {
                existing->owned_by_stream = existing->owned_by_stream || owned_by_stream;
                if (DD_DATA.deferred_vdd_removal_state && DD_DATA.active_sidelantern_vdds.size() <= 1) {
                  DD_DATA.deferred_vdd_removal_state->clear();
                }
                return existing;
              }
              BOOST_LOG(warning) << "SideLanternVDD watchdog failed to restart for reused monitor "
                                 << format_virtual_monitor_guid(guid_bytes) << "; recreating monitor.";
            } else {
              BOOST_LOG(warning) << "Existing SideLanternVDD monitor " << format_virtual_monitor_guid(guid_bytes)
                                 << " failed health check (ping_ok=" << ping_ok << ", target_ok=" << target_ok
                                 << "); recreating monitor.";
            }
          }

          // Before removing this client's mismatched or unhealthy monitor, verify desktop safety.
          const auto sibling_vdd_ids = active_sibling_sidelantern_vdd_ids_unlocked(map_key);
          const bool allow_with_recovery = !sibling_vdd_ids.empty() && is_secondary_display_claimed() && map_key != DD_DATA.active_secondary_vdd_key;
          if (!can_safely_remove_active_sidelantern_vdd_unlocked(existing->device_id, allow_with_recovery)) {
            if (!allow_with_recovery) {
              for (int attempt = 0; attempt < 3; ++attempt) {
                if (!sibling_vdd_ids.empty()) {
                  static_cast<void>(restore_physical_preserving_siblings_unlocked(sibling_vdd_ids));
                } else {
                  flush_pending_revert_unlocked(false);
                }
                if (can_safely_remove_active_sidelantern_vdd_unlocked(existing->device_id, false)) {
                  break;
                }
                if (attempt + 1 < 3) {
                  lock.unlock();
                  std::this_thread::sleep_for(std::chrono::milliseconds {100});
                  lock.lock();
                }
              }
            }
            if (!can_safely_remove_active_sidelantern_vdd_unlocked(existing->device_id, allow_with_recovery)) {
              BOOST_LOG(error) << "Refusing to remove existing SideLanternVDD monitor " << existing->device_id
                               << " because no other display is currently active or recovery is still pending.";
              return {};
            }
          }

          if (const auto curr = DD_DATA.active_sidelantern_vdds.find(map_key);
              curr != DD_DATA.active_sidelantern_vdds.end() && curr->second == existing) {
            DD_DATA.active_sidelantern_vdds.erase(curr);
          }
          if (DD_DATA.deferred_vdd_removal_state && DD_DATA.active_sidelantern_vdds.empty()) {
            DD_DATA.deferred_vdd_removal_state->clear();
          }
          lock.unlock();
          teardown_sidelantern_vdd_session(existing);
          lock.lock();
        } else {
          DD_DATA.active_sidelantern_vdds.erase(existing_it);
        }
      }

      const std::string adapter_name = config::video.adapter_name;
      lock.unlock();

      auto handle = open_compatible_sidelantern_vdd();
      if (!handle.valid()) {
        lock.lock();
        BOOST_LOG(error) << "SideLanternVDD driver is not available or incompatible.";
        return {};
      }

      if (const auto adapter_luid = resolve_preferred_render_adapter_luid(adapter_name)) {
        if (!SLVDD::SetRenderAdapter(handle.get(), *adapter_luid)) {
          BOOST_LOG(warning) << "SLVDD::SetRenderAdapter failed (error " << GetLastError()
                             << "); driver will fall back to automatic GPU selection.";
        }
      }

      auto session = std::make_shared<active_sidelantern_vdd_t>();
      session->handle = std::move(handle);
      session->monitor_guid = win_guid;
      session->mode = mode;
      session->owned_by_stream = owned_by_stream;

      if (!SLVDD::AddVirtualDisplay(
            session->handle.get(),
            mode.width,
            mode.height,
            mode.refresh_mhz,
            win_guid,
            edid_name.c_str(),
            serial.c_str(),
            session->add_out
          )) {
        const DWORD err = GetLastError();
        lock.lock();
        BOOST_LOG(error) << "SLVDD::AddVirtualDisplay failed for " << mode.width << 'x' << mode.height
                           << '@' << mode.refresh_mhz << "mHz (error " << err << ").";
        return {};
      }

      start_sidelantern_vdd_watchdog(*session);

      const WinApiLayer api;
      const auto arrived = wait_for_sidelantern_vdd_arrival(api, session->add_out);
      if (!arrived) {
        BOOST_LOG(error) << "Timed out waiting for SideLanternVDD target " << session->add_out.TargetId
                           << " (" << format_virtual_monitor_guid(guid_bytes) << ") to arrive in CCD.";
        teardown_sidelantern_vdd_session(session);
        lock.lock();
        return {};
      }

      session->device_id = arrived->device_id;
      session->display_name = arrived->display_name;
      BOOST_LOG(info) << "Attached dynamic SideLanternVDD monitor key=" << map_key
                      << ' ' << format_virtual_monitor_guid(guid_bytes)
                      << " (" << edid_name << ", " << serial << ") "
                      << mode.width << 'x' << mode.height << '@' << (mode.refresh_mhz / 1000.0)
                      << "Hz -> device_id=" << session->device_id
                      << (session->display_name.empty() ? std::string {} : " display=" + session->display_name) << '.';

      lock.lock();
      if (const auto race_it = DD_DATA.active_sidelantern_vdds.find(map_key);
          race_it != DD_DATA.active_sidelantern_vdds.end() && race_it->second && !race_it->second->torn_down.load()) {
        // Another caller populated this key while `DD_DATA.mutex` was released; tear down our
        // losing duplicate outside the lock so no SideLanternVDD session can leak.
        auto winner = race_it->second;
        lock.unlock();
        teardown_sidelantern_vdd_session(session);
        lock.lock();
        return winner;
      }
      if (DD_DATA.deferred_vdd_removal_state && DD_DATA.active_sidelantern_vdds.empty()) {
        DD_DATA.deferred_vdd_removal_state->clear();
      }
      DD_DATA.active_sidelantern_vdds[map_key] = session;
      return session;
    }

    /**
     * @brief Normalize an enumerated Windows device list for SideLanternVDD reporting.
     *
     * Maps the preferred (manual or first active) arrived SideLanternVDD CCD entry to
     * `SIDELANTERN_VDD_DEVICE_ID`, or appends a synthetic inactive `SIDELANTERN_VDD_DEVICE_ID`
     * entry when the driver is ready and idle.
     *
     * @param devices Raw enumerated Windows display devices.
     * @param real_device_id Out parameter receiving the underlying Windows CCD ID when present.
     * @return Normalized device list containing `SIDELANTERN_VDD_DEVICE_ID`.
     */
    EnumeratedDeviceList map_sidelantern_vdd_devices(
      EnumeratedDeviceList devices,
      std::string &real_device_id
    ) {
      real_device_id.clear();
      const auto vdd_targets = enumerate_sidelantern_vdd_targets();
      if (const auto tracked = find_active_sidelantern_vdd_unlocked(); tracked && !tracked->device_id.empty()) {
        auto it = std::ranges::find(devices, tracked->device_id, &EnumeratedDevice::m_device_id);
        if (it != devices.end()) {
          real_device_id = it->m_device_id;
          it->m_device_id = std::string {SIDELANTERN_VDD_DEVICE_ID};
          return devices;
        }
      }
      for (auto &device : devices) {
        if (!device.m_device_id.empty() && vdd_targets.contains(device.m_device_id)) {
          real_device_id = device.m_device_id;
          device.m_device_id = std::string {SIDELANTERN_VDD_DEVICE_ID};
          return devices;
        }
      }
      devices.push_back(EnumeratedDevice {
        .m_device_id = std::string {SIDELANTERN_VDD_DEVICE_ID},
        .m_display_name = {},
        .m_friendly_name = "SideLantern Virtual Display",
        .m_info = std::nullopt,
      });
      return devices;
    }

    /**
     * @brief Report whether a present MttVDD display adapter exists in Windows SetupAPI.
     * @return True when an MttVDD display adapter device node is currently present.
     */
    bool mttvdd_driver_present() {
      GUID display_class {0x4d36e968, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};
      const HDEVINFO devices = SetupDiGetClassDevsW(&display_class, nullptr, nullptr, DIGCF_PRESENT);
      if (devices == INVALID_HANDLE_VALUE) {
        return false;
      }
      const std::unique_ptr<void, decltype(&SetupDiDestroyDeviceInfoList)> cleanup {devices, SetupDiDestroyDeviceInfoList};
      for (DWORD index = 0;; ++index) {
        SP_DEVINFO_DATA device {.cbSize = sizeof(SP_DEVINFO_DATA)};
        if (!SetupDiEnumDeviceInfo(devices, index, &device)) {
          return false;
        }
        if (is_mttvdd_devnode(device.DevInst)) {
          return true;
        }
      }
    }

    /**
     * @brief Enumerate supported and current display modes for an active Windows display name.
     * @param display_name Windows GDI display name (for example `\\.\DISPLAY2`).
     * @param current_mode Receives the active mode when available.
     * @return Deduplicated sorted list of supported modes.
     */
    std::vector<virtual_display_mode_t> enumerate_windows_display_modes(
      const std::string &display_name,
      std::optional<virtual_display_mode_t> &current_mode
    ) {
      current_mode.reset();
      if (display_name.empty()) {
        return {};
      }
      const auto wide_name = utf_utils::from_utf8(display_name);
      if (wide_name.empty()) {
        return {};
      }

      DEVMODEW dev_mode {};
      dev_mode.dmSize = sizeof(DEVMODEW);
      if (EnumDisplaySettingsExW(wide_name.c_str(), ENUM_CURRENT_SETTINGS, &dev_mode, 0) && dev_mode.dmPelsWidth > 0 && dev_mode.dmPelsHeight > 0 && dev_mode.dmDisplayFrequency > 1) {
        current_mode = virtual_display_mode_t {
          static_cast<unsigned int>(dev_mode.dmPelsWidth),
          static_cast<unsigned int>(dev_mode.dmPelsHeight),
          static_cast<unsigned int>(dev_mode.dmDisplayFrequency),
        };
      }

      std::vector<virtual_display_mode_t> raw_modes;
      for (DWORD mode_index = 0;; ++mode_index) {
        DEVMODEW candidate {};
        candidate.dmSize = sizeof(DEVMODEW);
        if (!EnumDisplaySettingsExW(wide_name.c_str(), mode_index, &candidate, 0)) {
          break;
        }
        if (candidate.dmPelsWidth == 0 || candidate.dmPelsHeight == 0 || candidate.dmDisplayFrequency <= 1) {
          continue;
        }
        if (candidate.dmBitsPerPel != 0 && candidate.dmBitsPerPel < 32) {
          continue;
        }
        raw_modes.push_back(virtual_display_mode_t {
          static_cast<unsigned int>(candidate.dmPelsWidth),
          static_cast<unsigned int>(candidate.dmPelsHeight),
          static_cast<unsigned int>(candidate.dmDisplayFrequency),
        });
      }
      return normalize_virtual_display_modes(raw_modes);
    }

    /**
     * @brief Detach one active Windows display path directly while preserving all other active displays.
     * @param api Windows DisplayConfig API layer.
     * @param device_id Stable device ID of the display to detach.
     * @return True when Windows accepted the updated configuration and at least one other display remained active.
     */
    bool detach_windows_display_path(WinApiLayer &api, const std::string &device_id) {
      auto active_data = api.queryDisplayConfig(QueryType::Active);
      if (!active_data) {
        return false;
      }
      bool found_target = false;
      std::size_t remaining_active = 0;
      for (auto &path : active_data->m_paths) {
        if ((path.flags & DISPLAYCONFIG_PATH_ACTIVE) == 0) {
          continue;
        }
        if (api.getDeviceId(path) == device_id) {
          path.flags &= ~DISPLAYCONFIG_PATH_ACTIVE;
          found_target = true;
        } else {
          ++remaining_active;
        }
      }
      if (!found_target || remaining_active == 0) {
        return false;
      }
      constexpr UINT32 flags {
        SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES | SDC_VIRTUAL_MODE_AWARE
      };
      const LONG result = api.setDisplayConfig(std::move(active_data->m_paths), std::move(active_data->m_modes), flags);
      if (result != ERROR_SUCCESS) {
        BOOST_LOG(warning) << "Direct SetDisplayConfig detach for virtual display failed: " << api.getErrorString(result);
        return false;
      }
      return true;
    }

    /**
     * @brief Query the Windows virtual display status using an initialized WinDisplayDevice.
     *
     * Prefers SideLanternVDD when installed and protocol-compatible, reporting `ready` even
     * while idle (zero attached monitors). Falls back to legacy MttVDD when SideLanternVDD is absent.
     *
     * @param win_dd Windows display device wrapper.
     * @param configured_output Configured `output_name` used to disambiguate multiple targets.
     * @return Evaluated virtual display status including active modes when enabled.
     */
    virtual_display_status_t query_windows_virtual_display_status(
      const WinDisplayDevice &win_dd,
      std::string_view configured_output
    ) {
      if (sidelantern_vdd_driver_ready()) {
        std::string real_id;
        auto devices = map_sidelantern_vdd_devices(win_dd.enumAvailableDevices(), real_id);
        const StringSet targets {std::string {SIDELANTERN_VDD_DEVICE_ID}};
        auto status = evaluate_virtual_display_status(devices, targets, configured_output, {}, std::nullopt, true);
        if (status.enabled && status.controllable && !status.display_name.empty()) {
          std::optional<virtual_display_mode_t> current_mode;
          auto modes = enumerate_windows_display_modes(status.display_name, current_mode);
          status = evaluate_virtual_display_status(devices, targets, configured_output, modes, current_mode, true);
        }
        status.driver = std::string {SIDELANTERN_VDD_DRIVER_NAME};
        return status;
      }

      const auto devices = win_dd.enumAvailableDevices();
      const auto targets = enumerate_virtual_targets_matching(&is_mttvdd_devnode);
      const bool driver_detected = !targets.empty() || mttvdd_driver_present();
      auto status = evaluate_virtual_display_status(devices, targets, configured_output, {}, std::nullopt, driver_detected);
      if (status.enabled && status.controllable && !status.display_name.empty()) {
        std::optional<virtual_display_mode_t> current_mode;
        auto modes = enumerate_windows_display_modes(status.display_name, current_mode);
        status = evaluate_virtual_display_status(devices, targets, configured_output, modes, current_mode, driver_detected);
      }
      if (status.detected) {
        status.driver = std::string {MTTVDD_DRIVER_NAME};
      }
      return status;
    }

    /**
     * @brief Check whether a device ID is present anywhere in a Windows active topology.
     * @param topology Active topology groups.
     * @param device_id Stable display device ID.
     * @return True when `device_id` is active in `topology`.
     */
    bool topology_contains_device(const ActiveTopology &topology, const std::string &device_id) {
      return std::ranges::any_of(topology, [&](const auto &group) {
        return std::ranges::find(group, device_id) != group.end();
      });
    }

    /**
     * @brief Detach a single virtual display from the active Windows desktop.
     * @param api Windows DisplayConfig API layer.
     * @param win_dd Windows display device configured to persist manual user changes.
     * @param device_id Stable display device ID to detach.
     * @return True when the virtual display is no longer in the active topology.
     */
    bool detach_windows_virtual_display(WinApiLayer &api, WinDisplayDevice &win_dd, const std::string &device_id) {
      const auto current_topology = win_dd.getCurrentTopology();
      if (!win_dd.isTopologyValid(current_topology)) {
        return false;
      }
      ActiveTopology next_topology;
      next_topology.reserve(current_topology.size());
      for (const auto &group : current_topology) {
        if (std::ranges::find(group, device_id) == group.end()) {
          next_topology.push_back(group);
        }
      }
      if (next_topology.empty()) {
        return false;
      }
      if (win_dd.setTopology(next_topology)) {
        return true;
      }
      if (!detach_windows_display_path(api, device_id)) {
        return false;
      }
      const auto updated = win_dd.getCurrentTopology();
      return win_dd.isTopologyValid(updated) && !topology_contains_device(updated, device_id);
    }
#endif

    /**
     * @brief Construct a settings manager interface to manage display device settings.
     * @param persistence_filepath File location for saving persistent state.
     * @param video_config User's video related configuration.
     * @return An interface or nullptr if the OS does not support the interface.
     */
    std::unique_ptr<SettingsManagerInterface> make_settings_manager([[maybe_unused]] const std::filesystem::path &persistence_filepath, [[maybe_unused]] const config::video_t &video_config) {
      DD_DATA.persistence_watch.reset();
      DD_DATA.apply_virtual_resolution = {};
      DD_DATA.apply_virtual_mode = {};
      DD_DATA.enumerate_virtual_modes = {};
      DD_DATA.set_pending_single_display_mode = {};
      DD_DATA.get_virtual_hdr_state = {};
      DD_DATA.set_virtual_hdr_state = {};
      DD_DATA.get_current_topology = {};
      DD_DATA.try_restore_supplied_topology = {};
      DD_DATA.set_as_primary = {};
      DD_DATA.set_reverting_topology = {};
      DD_DATA.is_api_access_available = {};
#ifdef _WIN32
      auto api = std::make_shared<WinApiLayer>();
      auto inner = std::make_shared<WinDisplayDevice>(api, false);
      auto display_device = std::make_shared<virtual_resolution_display_device_t>(std::move(api), std::move(inner));
      DD_DATA.is_api_access_available = [display_device]() {
        return display_device->isApiAccessAvailable();
      };
      DD_DATA.apply_virtual_resolution = [display_device](const std::string &device_id, const Resolution &resolution) {
        return display_device->apply_resolution_direct(device_id, resolution);
      };
      DD_DATA.apply_virtual_mode = [display_device](const std::string &device_id, const Resolution &resolution, std::optional<unsigned int> refresh_rate) {
        return display_device->apply_virtual_mode_direct(device_id, resolution, refresh_rate);
      };
      DD_DATA.enumerate_virtual_modes = [display_device](const std::string &device_id, std::optional<virtual_display_mode_t> &current_mode) {
        return enumerate_windows_display_modes(display_device->getDisplayName(device_id), current_mode);
      };
      DD_DATA.set_pending_single_display_mode = [display_device](std::optional<std::pair<std::string, Resolution>> mode) {
        display_device->set_pending_single_display_mode(std::move(mode));
      };
      DD_DATA.get_virtual_hdr_state = [display_device](const std::string &device_id) -> std::optional<HdrState> {
        const auto states = display_device->getCurrentHdrStates({device_id});
        const auto it = states.find(device_id);
        return it != states.end() ? it->second : std::nullopt;
      };
      DD_DATA.set_virtual_hdr_state = [display_device](const std::string &device_id, const HdrState state) {
        return display_device->setHdrStates({{device_id, state}});
      };
      DD_DATA.get_current_topology = [display_device]() -> topology_groups_t {
        return display_device->getCurrentTopology();
      };
      DD_DATA.try_restore_supplied_topology = [display_device](const topology_groups_t &topology) {
        return display_device->restore_topology_with_fallback(topology);
      };
      DD_DATA.set_as_primary = [display_device](const std::string &device_id) {
        return display_device->setAsPrimary(device_id);
      };
      DD_DATA.set_reverting_topology = [display_device](const bool reverting) {
        display_device->set_reverting_topology(reverting);
      };
      return std::make_unique<SettingsManager>(
        std::move(display_device),
        std::make_shared<sunshine_audio_context_t>(),
        std::make_unique<PersistentState>(make_persistence_watch(persistence_filepath)),
        WinWorkarounds {
          .m_hdr_blank_delay = video_config.dd.wa.hdr_toggle_delay != std::chrono::milliseconds::zero() ? std::make_optional(video_config.dd.wa.hdr_toggle_delay) : std::nullopt
        }
      );
#elif defined(__APPLE__)
      return std::make_unique<MacSettingsManager>(
        std::make_shared<MacDisplayDevice>(std::make_shared<MacApiLayer>()),
        std::make_shared<sunshine_audio_context_t>(),
        std::make_unique<MacPersistentState>(make_persistence_watch(persistence_filepath)),
        MacWorkarounds {}
      );
#else
      return nullptr;
#endif
    }

    std::unique_ptr<DisplayPowerInterface> make_display_power() {
#ifdef __APPLE__
      return std::make_unique<MacDisplayPower>(std::make_shared<MacApiLayer>());
#else
      return nullptr;
#endif
    }

    /**
     * @brief Defines the "revert config" algorithms.
     */
    enum class revert_option_e {
      try_once,  ///< Try reverting once and then abort.
      try_indefinitely,  ///< Keep trying to revert indefinitely.
      try_indefinitely_with_delay  ///< Keep trying to revert indefinitely, but delay the first try by some amount of time.
    };

    /** @brief Read the current desktop resolution of a particular active display.
     * @param devices Display topology snapshot.
     * @param id Stable display ID.
     * @return Resolution if the display is still active and reports valid dimensions.
     */
    std::optional<Resolution> active_resolution(const EnumeratedDeviceList &devices, const std::string &id) {
      const auto it = std::ranges::find(devices, id, &EnumeratedDevice::m_device_id);
      if (it == devices.end() || !it->m_info) {
        return std::nullopt;
      }
      const auto &resolution = it->m_info->m_resolution;
      return resolution.m_width && resolution.m_height ? std::optional {resolution} : std::nullopt;
    }

    /** @brief Restore the virtual display's resolution, refresh rate, and HDR state if it stayed active after topology revert.
     * @param restore_virtual_mode Optional saved mode (with refresh rate) captured before stream auto-adaptation.
     * @param restore_virtual_hdr Optional saved HDR state captured before stream auto-adaptation.
     * @param restore_virtual_resolution Optional saved resolution captured when tracking manual changes.
     * @param apply_virtual_mode Direct virtual display mode applier supporting optional refresh rate.
     * @param apply_virtual_resolution Legacy resolution-only direct virtual display applier.
     * @param enumerate_virtual_modes Optional live mode enumeration callback for checking current refresh rate.
     * @param get_virtual_hdr_state Optional HDR state query callback.
     * @param set_virtual_hdr_state Optional HDR state setter callback.
     * @param settings_iface Settings manager used to query active displays.
     */
    void restore_active_virtual_resolution(
      const std::optional<windows_virtual_mode_restore_t> &restore_virtual_mode,
      const std::optional<windows_virtual_hdr_restore_t> &restore_virtual_hdr,
      const std::optional<std::pair<std::string, Resolution>> &restore_virtual_resolution,
      const apply_virtual_mode_fn_t &apply_virtual_mode,
      const apply_virtual_resolution_fn_t &apply_virtual_resolution,
      const enumerate_virtual_modes_fn_t &enumerate_virtual_modes,
      const get_virtual_hdr_state_fn_t &get_virtual_hdr_state,
      const set_virtual_hdr_state_fn_t &set_virtual_hdr_state,
      SettingsManagerInterface &settings_iface
    ) {
      if (restore_virtual_hdr && set_virtual_hdr_state) {
        const auto devices = settings_iface.enumAvailableDevices();
        const auto it = std::ranges::find(devices, restore_virtual_hdr->device_id, &EnumeratedDevice::m_device_id);
        if (it != devices.end() && it->m_info) {
          restore_virtual_hdr_state(*restore_virtual_hdr, get_virtual_hdr_state, set_virtual_hdr_state);
        }
      }

      if (!apply_virtual_mode && !apply_virtual_resolution) {
        return;
      }

      if (restore_virtual_mode) {
        const auto devices = settings_iface.enumAvailableDevices();
        const auto it = std::ranges::find(devices, restore_virtual_mode->device_id, &EnumeratedDevice::m_device_id);
        if (it == devices.end() || !it->m_info) {
          return;
        }
        std::optional<virtual_display_mode_t> live_current;
        if (enumerate_virtual_modes) {
          static_cast<void>(enumerate_virtual_modes(restore_virtual_mode->device_id, live_current));
        }
        const auto current_res = live_current ? Resolution {live_current->width, live_current->height} : it->m_info->m_resolution;
        const unsigned int current_fps = (live_current && live_current->refresh_rate > 1) ?
                                           live_current->refresh_rate :
                                           rounded_refresh_rate(it->m_info->m_refresh_rate);
        const bool res_differs = current_res != restore_virtual_mode->resolution;
        const bool fps_differs = restore_virtual_mode->refresh_rate && *restore_virtual_mode->refresh_rate > 1 &&
                                 current_fps != *restore_virtual_mode->refresh_rate;
        if (res_differs || fps_differs) {
          const bool ok = apply_virtual_mode ?
                            apply_virtual_mode(restore_virtual_mode->device_id, restore_virtual_mode->resolution, restore_virtual_mode->refresh_rate) :
                            apply_virtual_resolution(restore_virtual_mode->device_id, restore_virtual_mode->resolution);
          if (!ok) {
            BOOST_LOG(warning) << "Could not restore the virtual display mode after reverting the display layout.";
          }
        }
        return;
      }

      if (!restore_virtual_resolution) {
        return;
      }
      const auto current = active_resolution(settings_iface.enumAvailableDevices(), restore_virtual_resolution->first);
      if (current && *current != restore_virtual_resolution->second) {
        const bool ok = apply_virtual_mode ?
                          apply_virtual_mode(restore_virtual_resolution->first, restore_virtual_resolution->second, std::nullopt) :
                          apply_virtual_resolution(restore_virtual_resolution->first, restore_virtual_resolution->second);
        if (!ok) {
          BOOST_LOG(warning) << "Could not restore the virtual desktop resolution after reverting the display layout.";
        }
      }
    }

    /**
     * @brief Build the string set used by the revert retry loop to detect device additions/removals.
     * @param devices Enumerated display list.
     * @return Set of `"<id> - <friendly name>"` entries.
     */
    StringSet make_available_device_keys(const EnumeratedDeviceList &devices) {
      StringSet parsed_devices;
      std::transform(
        std::begin(devices),
        std::end(devices),
        std::inserter(parsed_devices, std::end(parsed_devices)),
        [](const auto &device) {
          return device.m_device_id + " - " + device.m_friendly_name;
        }
      );
      return parsed_devices;
    }

    /**
     * @brief Verify the active secondary recovery snapshot against live devices and attempt restoration when needed.
     * @param settings_iface Settings manager providing live device enumeration.
     * @param recovery_state Active secondary recovery snapshot container.
     * @param try_restore_supplied_topology Optional callback restoring a saved topology via `SDC_TOPOLOGY_SUPPLIED` + fallback.
     * @param set_as_primary Optional callback promoting an active display to primary.
     * @return Recovery verification outcome; the snapshot is cleared only when `original_primary_device_id` is verified active and primary.
     */
    recovery_check_e verify_and_restore_secondary_recovery(
      SettingsManagerInterface &settings_iface,
      const std::shared_ptr<secondary_recovery_state_t> &recovery_state,
      const try_restore_supplied_topology_fn_t &try_restore_supplied_topology,
      const set_as_primary_fn_t &set_as_primary
    ) {
      if (!recovery_state) {
        return recovery_check_e::no_recovery;
      }
      const auto recovery = recovery_state->get();
      if (!recovery) {
        return recovery_check_e::no_recovery;
      }

      auto devices = settings_iface.enumAvailableDevices();
      if (is_device_active_and_primary(devices, recovery->original_primary_device_id)) {
        BOOST_LOG(info) << "Verified original primary display " << recovery->original_primary_device_id
                        << " is active and primary; clearing secondary display recovery snapshot.";
        recovery_state->clear();
        return recovery_check_e::restored;
      }

      if (is_device_active(devices, recovery->original_primary_device_id)) {
        if (set_as_primary) {
          BOOST_LOG(info) << "Original primary display " << recovery->original_primary_device_id
                          << " is active but not primary; promoting it to primary.";
          static_cast<void>(set_as_primary(recovery->original_primary_device_id));
          devices = settings_iface.enumAvailableDevices();
          if (is_device_active_and_primary(devices, recovery->original_primary_device_id)) {
            recovery_state->clear();
            return recovery_check_e::restored;
          }
        }
        return recovery_check_e::retry;
      }

      if (!is_device_enumerated(devices, recovery->original_primary_device_id)) {
        BOOST_LOG(warning) << "Original primary display " << recovery->original_primary_device_id
                           << " from secondary recovery snapshot is currently absent; keeping recovery snapshot pending.";
        return recovery_check_e::waiting_for_missing_device;
      }

      if (try_restore_supplied_topology && !recovery->original_topology.empty()) {
        const auto target_topology = any_recovery_device_missing(devices, *recovery) ?
                                       build_available_recovery_topology(devices, *recovery) :
                                       recovery->original_topology;
        if (!target_topology.empty()) {
          BOOST_LOG(info) << "Original primary display " << recovery->original_primary_device_id
                          << " is enumerated but inactive; attempting to restore topology:\n"
                          << nlohmann::json(target_topology).dump(2);
          static_cast<void>(try_restore_supplied_topology(target_topology));
          devices = settings_iface.enumAvailableDevices();
        }
      }

      if (is_device_active(devices, recovery->original_primary_device_id) &&
          !is_device_active_and_primary(devices, recovery->original_primary_device_id) &&
          set_as_primary) {
        BOOST_LOG(info) << "Promoting restored display " << recovery->original_primary_device_id << " to primary.";
        static_cast<void>(set_as_primary(recovery->original_primary_device_id));
        devices = settings_iface.enumAvailableDevices();
      }

      if (is_device_active_and_primary(devices, recovery->original_primary_device_id)) {
        BOOST_LOG(info) << "Verified original primary display " << recovery->original_primary_device_id
                        << " restored as active primary; clearing secondary display recovery snapshot.";
        recovery_state->clear();
        return recovery_check_e::restored;
      }

      if (!is_device_enumerated(devices, recovery->original_primary_device_id)) {
        return recovery_check_e::waiting_for_missing_device;
      }
      return recovery_check_e::retry;
    }

    /**
     * @brief Attempt one scheduled revert, stopping when the saved layout is fully restored.
     * @param try_once Stop after a single revert regardless of the result.
     * @param tried_out_devices Device snapshot from the previous attempt. Updated only when waiting for a device change.
     * @param persistence_watch Observes whether a settings record is still stored.
     * @param recovery_state SideLantern secondary display recovery snapshot container.
     * @param restore_virtual_mode Optional virtual display mode (resolution and refresh rate) to restore after revert.
     * @param restore_virtual_hdr Optional virtual display HDR state to restore after revert.
     * @param restore_virtual_resolution Virtual display resolution to preserve if the virtual display remains active after revert.
     * @param apply_virtual_mode Direct virtual display mode applier supporting optional refresh rate.
     * @param apply_virtual_resolution Direct virtual display resolution applier.
     * @param enumerate_virtual_modes Optional live mode enumeration callback.
     * @param get_virtual_hdr_state Optional HDR state query callback.
     * @param set_virtual_hdr_state Optional HDR state setter callback.
     * @param try_restore_supplied_topology Optional callback restoring a saved topology via `SDC_TOPOLOGY_SUPPLIED` + fallback.
     * @param set_as_primary Optional callback promoting an active display to primary.
     * @param set_reverting_topology Optional callback marking the display device wrapper as reverting.
     * @param settings_iface Settings manager that performs the revert.
     * @param stop_token Token used to stop the scheduler once the revert is complete.
     */
    void try_revert_settings(
      const bool try_once,
      StringSet &tried_out_devices,
      const std::shared_ptr<watched_settings_persistence_t> &persistence_watch,
      const std::shared_ptr<secondary_recovery_state_t> &recovery_state,
      const std::shared_ptr<pending_virtual_restores_state_t> &pending_virtual_restores_state,
      const std::shared_ptr<deferred_vdd_removal_state_t> &deferred_vdd_removal_state,
      const std::optional<windows_virtual_mode_restore_t> &restore_virtual_mode,
      const std::optional<windows_virtual_hdr_restore_t> &restore_virtual_hdr,
      const std::optional<std::pair<std::string, Resolution>> &restore_virtual_resolution,
      const apply_virtual_mode_fn_t &apply_virtual_mode,
      const apply_virtual_resolution_fn_t &apply_virtual_resolution,
      const enumerate_virtual_modes_fn_t &enumerate_virtual_modes,
      const get_virtual_hdr_state_fn_t &get_virtual_hdr_state,
      const set_virtual_hdr_state_fn_t &set_virtual_hdr_state,
      const try_restore_supplied_topology_fn_t &try_restore_supplied_topology,
      const set_as_primary_fn_t &set_as_primary,
      const set_reverting_topology_fn_t &set_reverting_topology,
      SettingsManagerInterface &settings_iface,
      SchedulerStopToken &stop_token
    ) {
      struct reverting_guard_t {
        const set_reverting_topology_fn_t &setter;
        ~reverting_guard_t() {
          if (setter) {
            setter(false);
          }
        }
      } reverting_guard {set_reverting_topology};
      if (set_reverting_topology) {
        set_reverting_topology(true);
      }

      using enum SettingsManagerInterface::RevertResult;
      if (try_once) {
        const auto result {settings_iface.revertSettings()};
        const auto recovery_result {verify_and_restore_secondary_recovery(settings_iface, recovery_state, try_restore_supplied_topology, set_as_primary)};
        if (result == Ok || recovery_result == recovery_check_e::restored) {
          restore_active_virtual_resolution(restore_virtual_mode, restore_virtual_hdr, restore_virtual_resolution, apply_virtual_mode, apply_virtual_resolution, enumerate_virtual_modes, get_virtual_hdr_state, set_virtual_hdr_state, settings_iface);
          if (pending_virtual_restores_state) {
            pending_virtual_restores_state->clear();
          }
          if (deferred_vdd_removal_state) {
            deferred_vdd_removal_state->run_and_clear();
          }
        }
        stop_token.requestStop();
        return;
      }

      const auto devices {settings_iface.enumAvailableDevices()};
      auto available_devices {make_available_device_keys(devices)};
      if (available_devices == tried_out_devices) {
        BOOST_LOG(debug) << "Skipping reverting configuration, because no newly added/removed devices were detected since last check. Currently available devices:\n"
                         << toJson(available_devices);
        return;
      }

      const auto result {settings_iface.revertSettings()};
      if (result == ApiTemporarilyUnavailable) {
        // Do nothing and retry next time.
        return;
      }

      // A saved record after success means an unplugged display still has HDR, mode, or primary settings to restore.
      const bool restores_pending {persistence_watch && persistence_watch->has_pending_restores()};
      const auto recovery_result {verify_and_restore_secondary_recovery(settings_iface, recovery_state, try_restore_supplied_topology, set_as_primary)};
      const bool recovery_clear {recovery_result == recovery_check_e::no_recovery || recovery_result == recovery_check_e::restored};

      if (result == Ok && !restores_pending && recovery_clear) {
        restore_active_virtual_resolution(restore_virtual_mode, restore_virtual_hdr, restore_virtual_resolution, apply_virtual_mode, apply_virtual_resolution, enumerate_virtual_modes, get_virtual_hdr_state, set_virtual_hdr_state, settings_iface);
        if (pending_virtual_restores_state) {
          pending_virtual_restores_state->clear();
        }
        if (deferred_vdd_removal_state) {
          deferred_vdd_removal_state->run_and_clear();
        }
        stop_token.requestStop();
        return;
      }

      if (result == Ok && restores_pending && recovery_clear) {
        if (deferred_vdd_removal_state) {
          deferred_vdd_removal_state->run_and_clear();
        }
        // Try again only after a device is added or removed (redocking a display whose settings are still saved).
        BOOST_LOG(info) << "Recovered the available display layout, but settings for an unavailable display are still pending. Will retry once devices are added or removed. Currently available devices:\n"
                        << toJson(available_devices);
        tried_out_devices.swap(available_devices);
        return;
      }

      if (recovery_result == recovery_check_e::waiting_for_missing_device) {
        auto current_available {make_available_device_keys(settings_iface.enumAvailableDevices())};
        BOOST_LOG(warning) << "Waiting for missing display(s) from secondary recovery snapshot to return before retrying. Currently available devices:\n"
                           << toJson(current_available);
        tried_out_devices.swap(current_available);
        return;
      }

      // Keep retrying with bounded backoff when revert failed or the original primary is still enumerated but not yet restored.
      tried_out_devices.clear();
      BOOST_LOG(warning) << "Failed to revert display device configuration while original display(s) are still enumerated; will retry with bounded backoff. Currently available devices:\n"
                         << toJson(available_devices);
    }

    /** @brief Load the per-profile virtual desktop resolutions.
     * @param path Settings file location.
     * @return JSON object keyed by stable virtual display ID.
     */
    nlohmann::json load_virtual_resolutions(const std::filesystem::path &path) {
      std::ifstream file {path, std::ios::binary};
      if (file) {
        auto stored = nlohmann::json::parse(file, nullptr, false);
        if (stored.is_object()) {
          return stored;
        }
      }
      return nlohmann::json::object();
    }

    /** @brief Read a user-selected desktop resolution from the profile.
     * @param path Settings file location.
     * @param device_id Stable virtual display ID.
     * @return Saved resolution when valid.
     */
    std::optional<Resolution> load_virtual_resolution(const std::filesystem::path &path, const std::string &device_id) {
      const auto stored = load_virtual_resolutions(path);
      const auto it = stored.find(device_id);
      const auto valid_dimension = [](const auto &value) {
        return value.is_number_unsigned() && value.template get<std::uint64_t>() > 0 &&
               value.template get<std::uint64_t>() <= std::numeric_limits<unsigned int>::max();
      };
      if (it == stored.end() || !it->is_array() || it->size() != 2 || !valid_dimension((*it)[0]) || !valid_dimension((*it)[1])) {
        return std::nullopt;
      }
      return Resolution {(*it)[0].get<unsigned int>(), (*it)[1].get<unsigned int>()};
    }

    /** @brief Atomically update one virtual display's preferred resolution.
     * @param path Settings file location.
     * @param device_id Stable virtual display ID.
     * @param resolution Desktop resolution selected in Windows.
     */
    void store_virtual_resolution(const std::filesystem::path &path, const std::string &device_id, const Resolution &resolution) {
      auto stored = load_virtual_resolutions(path);
      stored[device_id] = {resolution.m_width, resolution.m_height};
      auto temporary = path;
      temporary += ".tmp";
      std::ofstream file {temporary, std::ios::binary | std::ios::trunc};
      file << stored.dump(2) << '\n';
      file.close();
      std::error_code error;
      if (file) {
        std::filesystem::rename(temporary, path, error);
        if (!error) {
          return;
        }
      }
      BOOST_LOG(warning) << "Could not remember the virtual desktop resolution at " << path;
      std::filesystem::remove(temporary, error);
    }

    /** @brief Remember changes to the virtual desktop before Windows restores the original layout.
     * @note The caller must hold DD_DATA.mutex.
     * @return The virtual display's latest active resolution, if one was being observed.
     */
    std::optional<std::pair<std::string, Resolution>> remember_virtual_resolution_unlocked() {
      const auto observed = std::exchange(DD_DATA.virtual_resolution, std::nullopt);
      if (!observed) {
        return std::nullopt;
      }
      std::optional<Resolution> current;
      try {
#ifdef __APPLE__
        if (observed->device_id == platf::macos::virtual_display::VIRTUAL_DISPLAY_ID) {
          if (const auto active_mode = platf::macos::virtual_display::status().current_mode) {
            current = Resolution {active_mode->width, active_mode->height};
          }
        } else if (DD_DATA.sm_instance) {
          current = DD_DATA.sm_instance->execute([&](auto &settings_iface) {
            return active_resolution(settings_iface.enumAvailableDevices(), observed->device_id);
          });
        }
#else
        if (DD_DATA.sm_instance) {
          current = DD_DATA.sm_instance->execute([&](auto &settings_iface) {
            return active_resolution(settings_iface.enumAvailableDevices(), observed->device_id);
          });
        }
#endif
        if (current && *current != observed->initial && !DD_DATA.virtual_resolution_file.empty()) {
          store_virtual_resolution(DD_DATA.virtual_resolution_file, observed->device_id, *current);
        }
      } catch (const std::exception &error) {
        BOOST_LOG(warning) << "Could not remember the virtual desktop resolution: " << error.what();
      }
      return std::pair {observed->device_id, current.value_or(observed->initial)};
    }

    /**
     * @brief Build the retry sleep schedule for background display reverts.
     * @return Bounded backoff intervals (`2s -> 5s -> 10s`), or the test override when configured.
     */
    std::vector<std::chrono::milliseconds> make_revert_sleep_durations() {
#ifdef SUNSHINE_TESTS
      if (DD_DATA.test_retry_interval) {
        return {*DD_DATA.test_retry_interval};
      }
#endif
      return {REVERT_BACKOFF_INTERVALS.begin(), REVERT_BACKOFF_INTERVALS.end()};
    }

    /**
     * @brief Safely query whether `DD_DATA.sm_instance` currently has a scheduled callback.
     * @note Executes inside `RetryScheduler::execute()` so `m_retry_function` is read under `RetryScheduler::m_mutex`.
     * @return True when a scheduled callback is active.
     */
    [[nodiscard]] bool is_sm_scheduled_unlocked() {
      if (!DD_DATA.sm_instance) {
        return false;
      }
      return DD_DATA.sm_instance->execute([](const auto &) {
        return DD_DATA.sm_instance->isScheduled();
      });
    }

    /**
     * @brief Reverts the configuration based on the provided option.
     * @param option Revert retry behavior.
     * @param restore_virtual_mode Optional saved mode (with refresh rate) to restore after reverting topology.
     * @param restore_virtual_hdr Optional saved HDR state to restore after reverting topology.
     * @param execution Override scheduler execution mode (`Immediate` or `ScheduledOnly`).
     * @note This function does not lock mutex.
     */
    void revert_configuration_unlocked(
      const revert_option_e option,
      const std::optional<windows_virtual_mode_restore_t> &restore_virtual_mode = std::nullopt,
      const std::optional<windows_virtual_hdr_restore_t> &restore_virtual_hdr = std::nullopt,
      const std::optional<SchedulerOptions::Execution> execution = std::nullopt
    ) {
      if (!DD_DATA.sm_instance) {
        // Platform is not supported, nothing to do.
        return;
      }

      if (option == revert_option_e::try_indefinitely_with_delay) {
        if (DD_DATA.immediate_revert_active && is_sm_scheduled_unlocked()) {
          BOOST_LOG(debug) << "Keeping active immediate display revert instead of replacing it with a delayed revert.";
          return;
        }
        const bool has_pending_work = (DD_DATA.persistence_watch && DD_DATA.persistence_watch->has_pending_restores()) ||
                                      (DD_DATA.secondary_recovery_state && DD_DATA.secondary_recovery_state->has_recovery()) ||
                                      DD_DATA.virtual_resolution.has_value();
        if (!has_pending_work && DD_DATA.config_revert_delay > std::chrono::milliseconds::zero()) {
          BOOST_LOG(debug) << "Skipping delayed display revert because no display settings are pending; stopping scheduler.";
          DD_DATA.immediate_revert_active = false;
          DD_DATA.sm_instance->stop();
          return;
        }
      }

      const auto restore_virtual_resolution = remember_virtual_resolution_unlocked();
      const auto merged_restores = DD_DATA.pending_virtual_restores_state->merge(
        restore_virtual_mode,
        restore_virtual_hdr,
        restore_virtual_resolution
      );

      // Note: by default the executor function is immediately executed in the calling thread. With delay, we want to avoid that.
      auto sleep_durations = make_revert_sleep_durations();
      SchedulerOptions scheduler_option {.m_sleep_durations = sleep_durations};
      if (option == revert_option_e::try_indefinitely_with_delay && DD_DATA.config_revert_delay > std::chrono::milliseconds::zero()) {
        scheduler_option.m_sleep_durations.insert(scheduler_option.m_sleep_durations.begin(), DD_DATA.config_revert_delay);
        scheduler_option.m_execution = SchedulerOptions::Execution::ScheduledOnly;
      }
      if (execution) {
        scheduler_option.m_execution = *execution;
      }

      const auto persistence_watch {DD_DATA.persistence_watch};
      const auto recovery_state {DD_DATA.secondary_recovery_state};
      const auto pending_virtual_restores_state {DD_DATA.pending_virtual_restores_state};
      const auto deferred_vdd_removal_state {DD_DATA.deferred_vdd_removal_state};
      const auto apply_virtual_mode {DD_DATA.apply_virtual_mode};
      const auto apply_virtual_resolution {DD_DATA.apply_virtual_resolution};
      const auto enumerate_virtual_modes {DD_DATA.enumerate_virtual_modes};
      const auto get_virtual_hdr_state {DD_DATA.get_virtual_hdr_state};
      const auto set_virtual_hdr_state {DD_DATA.set_virtual_hdr_state};
      const auto try_restore_supplied_topology {DD_DATA.try_restore_supplied_topology};
      const auto set_as_primary {DD_DATA.set_as_primary};
      const auto set_reverting_topology {DD_DATA.set_reverting_topology};
      DD_DATA.immediate_revert_active = (option == revert_option_e::try_indefinitely);
      DD_DATA.sm_instance->schedule(
        [try_once = (option == revert_option_e::try_once),
         tried_out_devices = StringSet {},
         persistence_watch,
         recovery_state,
         pending_virtual_restores_state,
         deferred_vdd_removal_state,
         merged_restores,
         apply_virtual_mode,
         apply_virtual_resolution,
         enumerate_virtual_modes,
         get_virtual_hdr_state,
         set_virtual_hdr_state,
         try_restore_supplied_topology,
         set_as_primary,
         set_reverting_topology](auto &settings_iface, auto &stop_token) mutable {
          try_revert_settings(
            try_once,
            tried_out_devices,
            persistence_watch,
            recovery_state,
            pending_virtual_restores_state,
            deferred_vdd_removal_state,
            merged_restores.mode,
            merged_restores.hdr,
            merged_restores.resolution,
            apply_virtual_mode,
            apply_virtual_resolution,
            enumerate_virtual_modes,
            get_virtual_hdr_state,
            set_virtual_hdr_state,
            try_restore_supplied_topology,
            set_as_primary,
            set_reverting_topology,
            settings_iface,
            stop_token
          );
        },
        scheduler_option
      );
      if (DD_DATA.immediate_revert_active && !is_sm_scheduled_unlocked()) {
        DD_DATA.immediate_revert_active = false;
      }
    }

    /**
     * @brief Perform one synchronous bounded revert attempt when recovery state is pending.
     * @note The caller must hold `DD_DATA.mutex`.
     * @param schedule_on_failure When true, ensure background retries remain scheduled if recovery is still pending.
     */
    void flush_pending_revert_unlocked(const bool schedule_on_failure) {
      if (!DD_DATA.sm_instance) {
        return;
      }
      const bool has_pending_restores = DD_DATA.persistence_watch && DD_DATA.persistence_watch->has_pending_restores();
      const bool has_recovery = DD_DATA.secondary_recovery_state && DD_DATA.secondary_recovery_state->has_recovery();
      const bool has_deferred_removal = DD_DATA.deferred_vdd_removal_state && DD_DATA.deferred_vdd_removal_state->has_pending();
      if (!has_pending_restores && !has_recovery && !has_deferred_removal) {
        return;
      }

      const auto persistence_watch {DD_DATA.persistence_watch};
      const auto recovery_state {DD_DATA.secondary_recovery_state};
      const auto pending_virtual_restores_state {DD_DATA.pending_virtual_restores_state};
      const auto deferred_vdd_removal_state {DD_DATA.deferred_vdd_removal_state};
      const auto pending_restores = pending_virtual_restores_state ? pending_virtual_restores_state->get() : pending_virtual_restores_t {};
      const auto apply_virtual_mode {DD_DATA.apply_virtual_mode};
      const auto apply_virtual_resolution {DD_DATA.apply_virtual_resolution};
      const auto enumerate_virtual_modes {DD_DATA.enumerate_virtual_modes};
      const auto get_virtual_hdr_state {DD_DATA.get_virtual_hdr_state};
      const auto set_virtual_hdr_state {DD_DATA.set_virtual_hdr_state};
      const auto try_restore_supplied_topology {DD_DATA.try_restore_supplied_topology};
      const auto set_as_primary {DD_DATA.set_as_primary};
      const auto set_reverting_topology {DD_DATA.set_reverting_topology};

      bool completed = false;
      DD_DATA.sm_instance->execute([&](auto &settings_iface, auto &stop_token) {
        StringSet fresh_tried;
        SchedulerStopToken local_stop {[] {}};
        try_revert_settings(
          false,
          fresh_tried,
          persistence_watch,
          recovery_state,
          pending_virtual_restores_state,
          deferred_vdd_removal_state,
          pending_restores.mode,
          pending_restores.hdr,
          pending_restores.resolution,
          apply_virtual_mode,
          apply_virtual_resolution,
          enumerate_virtual_modes,
          get_virtual_hdr_state,
          set_virtual_hdr_state,
          try_restore_supplied_topology,
          set_as_primary,
          set_reverting_topology,
          settings_iface,
          local_stop
        );
        completed = local_stop.stopRequested();
        if (completed) {
          stop_token.requestStop();
        }
      });

      if (completed) {
        DD_DATA.immediate_revert_active = false;
        return;
      }
      if (schedule_on_failure && !is_sm_scheduled_unlocked()) {
        revert_configuration_unlocked(revert_option_e::try_indefinitely, std::nullopt, std::nullopt, SchedulerOptions::Execution::ScheduledOnly);
      }
    }
  }  // namespace

  std::unique_ptr<platf::deinit_t> init(const std::filesystem::path &persistence_filepath, const config::video_t &video_config) {
    std::lock_guard lock {DD_DATA.mutex};
    // We can support re-init without any issues, however we should make sure to clean up first!
    revert_configuration_unlocked(revert_option_e::try_once);
    DD_DATA.config_revert_delay = video_config.dd.config_revert_delay;
    DD_DATA.virtual_resolution_file = persistence_filepath.parent_path() / "virtual_display_resolutions.json";
    DD_DATA.secondary_recovery_state->set_file(persistence_filepath.parent_path() / "secondary_display_recovery.json", true);
    DD_DATA.sm_instance = nullptr;

    // If we fail to create settings manager, this means platform is not supported, and
    // we will need to provided error-free pass-trough in other methods
    if (auto settings_manager {make_settings_manager(persistence_filepath, video_config)}) {
      DD_DATA.sm_instance = std::make_unique<RetryScheduler<SettingsManagerInterface>>(std::move(settings_manager));

      const auto available_devices {DD_DATA.sm_instance->execute([](auto &settings_iface) {
        return settings_iface.enumAvailableDevices();
      })};
      BOOST_LOG(info) << "Currently available display devices:\n"
                      << toJson(available_devices);

      // In case we have failed to revert configuration before shutting down, we should
      // do it now.
      revert_configuration_unlocked(revert_option_e::try_indefinitely);
    }

    class deinit_t: public platf::deinit_t {
    public:
      ~deinit_t() override {
        std::vector<std::shared_ptr<deferred_secondary_watcher_t>> watchers_to_stop;
        {
          std::lock_guard lock {DD_DATA.mutex};
          watchers_to_stop = take_active_deferred_watchers_unlocked();
        }
        // Cancel and join deferred unlock watchers before clearing sm_instance or acquiring DD_DATA.mutex again.
        for (const auto &watcher : watchers_to_stop) {
          watcher->stop();
        }

        std::shared_ptr<deferred_vdd_removal_state_t> deferred_removal;
#ifdef _WIN32
        std::vector<std::shared_ptr<active_sidelantern_vdd_t>> active_vdds;
#endif
        {
          std::lock_guard lock {DD_DATA.mutex};
          try {
            // This may throw if used incorrectly. At the moment this will not happen, however
            // in case some unforeseen changes are made that could raise an exception,
            // we definitely don't want this to happen in destructor. Especially in the
            // deinit_t where the outcome does not really matter.
            revert_configuration_unlocked(revert_option_e::try_once);
          } catch (std::exception &err) {
            BOOST_LOG(fatal) << err.what();
          }

          DD_DATA.sm_instance = nullptr;
          DD_DATA.immediate_revert_active = false;
          DD_DATA.pending_virtual_restores_state->clear();
          deferred_removal = DD_DATA.deferred_vdd_removal_state;
          DD_DATA.apply_virtual_resolution = {};
          DD_DATA.apply_virtual_mode = {};
          DD_DATA.enumerate_virtual_modes = {};
          DD_DATA.set_pending_single_display_mode = {};
          DD_DATA.get_virtual_hdr_state = {};
          DD_DATA.set_virtual_hdr_state = {};
          DD_DATA.get_current_topology = {};
          DD_DATA.try_restore_supplied_topology = {};
          DD_DATA.set_as_primary = {};
          DD_DATA.set_reverting_topology = {};
          DD_DATA.is_api_access_available = {};
#ifdef _WIN32
          active_vdds.reserve(DD_DATA.active_sidelantern_vdds.size());
          for (auto &[_, session] : DD_DATA.active_sidelantern_vdds) {
            active_vdds.push_back(std::move(session));
          }
          DD_DATA.active_sidelantern_vdds.clear();
          DD_DATA.active_secondary_vdd_key.clear();
#endif
        }
        // Drain deferred removal and stop/join the watchdogs outside DD_DATA.mutex to avoid lock inversion.
        if (deferred_removal) {
          deferred_removal->run_and_clear();
        }
#ifdef _WIN32
        for (const auto &session : active_vdds) {
          teardown_sidelantern_vdd_session(session);
        }
#endif
#ifdef __APPLE__
        platf::macos::secondary_display::deactivate_and_restore();
        platf::macos::virtual_display::disable_all();
#endif
      }
    };

    return std::make_unique<deinit_t>();
  }

  bool wake_display(const std::string &display_name, std::chrono::milliseconds timeout) {
    const auto display_power {make_display_power()};
    if (!display_power) {
      return false;
    }

    return display_power->wakeDisplay(display_name, timeout);
  }

  std::unique_ptr<DisplayPowerGuardInterface> keep_display_awake(const std::string &reason) {
    const auto display_power {make_display_power()};
    if (!display_power) {
      return nullptr;
    }

    return display_power->keepDisplayAwake(reason);
  }

  std::string map_output_name(const std::string &output_name) {
#ifdef __APPLE__
    if (const auto key = platf::macos::virtual_display::parse_instance_key(output_name)) {
      const auto active_id = platf::macos::virtual_display::active_display_id(*key);
      return active_id ? std::to_string(*active_id) : std::string {};
    }
#endif
    std::lock_guard lock {DD_DATA.mutex};
    if (const auto deferred_it = DD_DATA.active_deferred_states.find(output_name);
        deferred_it != DD_DATA.active_deferred_states.end()) {
      if (const auto state = deferred_it->second.lock()) {
        const auto phase = state->promotion_state.load(std::memory_order_acquire);
        if (phase == secondary_promotion_state_e::deferred_primary ||
            phase == secondary_promotion_state_e::promoting ||
            phase == secondary_promotion_state_e::fallback_primary) {
          if (DD_DATA.sm_instance) {
            const auto devices = DD_DATA.sm_instance->execute([](auto &settings_iface) {
              return settings_iface.enumAvailableDevices();
            });
            if (auto live_primary = find_active_primary_display_name(devices); !live_primary.empty()) {
              return live_primary;
            }
          }
          return state->primary_display_name;
        }
        if (phase == secondary_promotion_state_e::promoted) {
          const auto real_id = state->committed.device_id;
          if (!real_id.empty() && DD_DATA.sm_instance) {
            const auto mapped = DD_DATA.sm_instance->execute([&real_id](auto &settings_iface) {
              return settings_iface.getDisplayName(real_id);
            });
            if (!mapped.empty()) {
              return mapped;
            }
          }
          if (!state->committed.display_name.empty()) {
            return state->committed.display_name;
          }
        }
      }
    }
#ifdef _WIN32
    if (const auto key = parse_dynamic_vdd_key(output_name)) {
      if (const auto active = find_active_sidelantern_vdd_unlocked(*key); active && !active->device_id.empty()) {
        const auto real_id = active->device_id;
        if (DD_DATA.sm_instance) {
          const auto mapped = DD_DATA.sm_instance->execute([&real_id](auto &settings_iface) {
            return settings_iface.getDisplayName(real_id);
          });
          if (!mapped.empty()) {
            return mapped;
          }
        }
        if (!active->display_name.empty()) {
          return active->display_name;
        }
      }
      return {};
    }
#endif
    if (!DD_DATA.sm_instance) {
      // Fallback to giving back the output name if the platform is not supported.
      return output_name;
    }

    const auto mapped_name {DD_DATA.sm_instance->execute([&output_name](auto &settings_iface) {
      return settings_iface.getDisplayName(output_name);
    })};

#ifdef __APPLE__
    if (mapped_name.empty() && is_unsigned_integer(output_name)) {
      return output_name;
    }
#endif

    return mapped_name;
  }

  void configure_display(const config::video_t &video_config, const rtsp_stream::launch_session_t &session) {
    const auto result {parse_configuration(video_config, session)};
    if (const auto *parsed_config {std::get_if<SingleDisplayConfiguration>(&result)}; parsed_config) {
      configure_display(*parsed_config);
      return;
    }

    if (const auto *disabled {std::get_if<configuration_disabled_tag_t>(&result)}; disabled) {
      BOOST_LOG(info) << "Display device configuration is disabled. Reverting any active display device configuration.";
      revert_configuration();
      return;
    }

    BOOST_LOG(error) << "Failed to parse display device configuration. Display settings will not be changed.";
    // Error details should already be logged for failed_to_parse_tag_t case, and we also don't
    // want to revert active configuration in case we have any
  }

  void configure_display(const SingleDisplayConfiguration &config) {
    std::lock_guard lock {DD_DATA.mutex};
    if (!DD_DATA.sm_instance) {
      // Platform is not supported, nothing to do.
      return;
    }

    BOOST_LOG(info) << "Scheduling display device configuration:\n"
                    << toJson(config);

    DD_DATA.immediate_revert_active = false;
    DD_DATA.pending_virtual_restores_state->clear();
    DD_DATA.sm_instance->schedule([config](auto &settings_iface, auto &stop_token) {
      using enum SettingsManagerInterface::ApplyResult;

      // We only want to keep retrying in case of a transient errors.
      // In other cases, when we either fail or succeed we just want to stop...
      const auto result {apply_settings_timed(settings_iface, config, "applySettings(configure)")};
      if (result == Ok) {
        BOOST_LOG(info) << "Display device configuration applied successfully.";
      } else if (result == ApiTemporarilyUnavailable) {
        BOOST_LOG(warning) << "Display device configuration API is temporarily unavailable. Will retry.";
      } else {
        BOOST_LOG(error) << "Display device configuration failed with result: " << apply_result_name(result);
      }

      if (result != ApiTemporarilyUnavailable) {
        stop_token.requestStop();
      }
    },
                                  {.m_sleep_durations = {DEFAULT_RETRY_INTERVAL}});
  }

  void revert_configuration() {
    std::lock_guard lock {DD_DATA.mutex};
    revert_configuration_unlocked(revert_option_e::try_indefinitely_with_delay);
  }

  void flush_pending_revert() {
    if (stream_display_claimed()) {
      return;
    }
    std::lock_guard lock {DD_DATA.mutex};
    if (stream_display_claimed()) {
      return;
    }
    flush_pending_revert_unlocked(true);
  }

  bool has_secondary_recovery() {
    return DD_DATA.secondary_recovery_state && DD_DATA.secondary_recovery_state->has_recovery();
  }

  bool reset_persistence() {
    std::lock_guard lock {DD_DATA.mutex};
    DD_DATA.immediate_revert_active = false;
    if (DD_DATA.secondary_recovery_state) {
      DD_DATA.secondary_recovery_state->clear();
    }
    if (DD_DATA.pending_virtual_restores_state) {
      DD_DATA.pending_virtual_restores_state->clear();
    }
    if (!DD_DATA.sm_instance) {
      // Platform is not supported, assume success.
      return true;
    }

    return DD_DATA.sm_instance->execute([](auto &settings_iface, auto &stop_token) {
      // Whatever the outcome is we want to stop interfering with the user,
      // so any schedulers need to be stopped.
      stop_token.requestStop();
      return settings_iface.resetPersistence();
    });
  }

  EnumeratedDeviceList enumerate_devices() {
    std::lock_guard lock {DD_DATA.mutex};
    if (!DD_DATA.sm_instance) {
      // Platform is not supported.
      return {};
    }

    return DD_DATA.sm_instance->execute([](auto &settings_iface) {
      return settings_iface.enumAvailableDevices();
    });
  }

  StringSet enumerate_mttvdd_targets() {
    StringSet targets;
#ifdef _WIN32
    {
      std::lock_guard lock {DD_DATA.mutex};
      if (sidelantern_vdd_driver_ready()) {
        targets.emplace(SIDELANTERN_VDD_DEVICE_ID);
        return targets;
      }
    }
    targets = enumerate_virtual_targets_matching(&is_mttvdd_devnode);
#elif defined(__APPLE__)
    if (platf::macos::virtual_display::is_available()) {
      targets.emplace(platf::macos::virtual_display::VIRTUAL_DISPLAY_ID);
    }
#endif
    return targets;
  }

  StringSet active_virtual_display_device_ids() {
    StringSet ids;
#ifdef _WIN32
    std::lock_guard lock {DD_DATA.mutex};
    for (const auto &[_, session] : DD_DATA.active_sidelantern_vdds) {
      if (session && !session->torn_down.load() && !session->device_id.empty()) {
        ids.insert(session->device_id);
      }
    }
#endif
    return ids;
  }

  EnumeratedDeviceList enumerate_stream_devices() {
    auto devices = enumerate_devices();
#ifdef _WIN32
    std::lock_guard lock {DD_DATA.mutex};
    if (sidelantern_vdd_driver_ready()) {
      std::string real_id;
      devices = map_sidelantern_vdd_devices(std::move(devices), real_id);
    }
#elif defined(__APPLE__)
    if (const auto active_id = platf::macos::virtual_display::active_display_id()) {
      const auto display_name = std::to_string(*active_id);
      const auto it = std::ranges::find(devices, display_name, &EnumeratedDevice::m_display_name);
      if (it != devices.end()) {
        it->m_device_id = std::string {platf::macos::virtual_display::VIRTUAL_DISPLAY_ID};
      }
    } else if (platf::macos::virtual_display::is_available()) {
      devices.push_back(EnumeratedDevice {.m_device_id = std::string {platf::macos::virtual_display::VIRTUAL_DISPLAY_ID}, .m_display_name = {}, .m_friendly_name = "SideLantern Virtual Display", .m_info = std::nullopt});
    }
#endif
    return devices;
  }

  stream_display_t select_stream_display(stream_mode_e mode, const EnumeratedDeviceList &devices, std::string_view configured_output, const StringSet &virtual_targets, bool has_secondary_recovery, const StringSet &coexisting_virtual_targets) {
    const auto active = [](const auto &device) {
      return device.m_info && !device.m_device_id.empty() && !device.m_display_name.empty();
    };
    const auto valid_resolution = [](const EnumeratedDevice &device) -> std::optional<Resolution> {
      if (!device.m_info || device.m_info->m_resolution.m_width == 0 || device.m_info->m_resolution.m_height == 0) {
        return std::nullopt;
      }
      return device.m_info->m_resolution;
    };
    const auto primary = std::ranges::find_if(devices, [&](const auto &device) {
      return active(device) && device.m_info->m_primary;
    });
    if (mode == stream_mode_e::primary) {
      if (primary == devices.end()) {
        return {.reason = "primary_display_unavailable"};
      }
      const bool is_virtual = virtual_targets.contains(primary->m_device_id);
      const bool is_dynamic_vdd = primary->m_device_id == SIDELANTERN_VDD_DEVICE_ID;
      return {primary->m_device_id, primary->m_display_name, {}, false, is_virtual, valid_resolution(*primary), false, is_dynamic_vdd};
    }

    if (primary == devices.end()) {
      return {.reason = "secondary_display_unavailable"};
    }

    if (mode == stream_mode_e::secondary) {
      const auto active_count = std::ranges::count_if(devices, [](const auto &device) {
        return device.m_info.has_value();
      });
      if (active_count == 1) {
        const bool is_virtual_primary = virtual_targets.contains(primary->m_device_id);
        const bool matches_configured = !configured_output.empty() && primary->m_device_id == configured_output;
        const bool is_sole_virtual = virtual_targets.size() == 1 && is_virtual_primary;
        if ((matches_configured && (is_virtual_primary || has_secondary_recovery)) || is_sole_virtual) {
          const bool has_inactive_non_virtual = std::ranges::any_of(devices, [&](const auto &device) {
            return !device.m_device_id.empty() &&
                   !device.m_info &&
                   device.m_device_id != primary->m_device_id &&
                   !virtual_targets.contains(device.m_device_id);
          });
          if (has_secondary_recovery || has_inactive_non_virtual) {
            return {primary->m_device_id, primary->m_display_name, {}, false, is_virtual_primary, valid_resolution(*primary), true, primary->m_device_id == SIDELANTERN_VDD_DEVICE_ID};
          }
        }
      }
    }

    const auto eligible = [&](const auto &device) {
      return !device.m_device_id.empty() && (!device.m_info || (active(device) && !device.m_info->m_primary));
    };
    auto target = std::ranges::find_if(devices, [&](const auto &device) {
      return eligible(device) && device.m_device_id == configured_output;
    });
    if (target == devices.end()) {
      const auto automatic = [&](const auto &device) {
        return eligible(device) && virtual_targets.contains(device.m_device_id);
      };
      target = std::ranges::find_if(devices, automatic);
      if (target != devices.end() && std::ranges::find_if(std::next(target), devices.end(), automatic) != devices.end()) {
        return {.reason = "multiple_secondary_displays"};
      }
    }
    if (target == devices.end() || (target->m_info && std::ranges::any_of(devices, [&](const auto &device) {
                                      return &device != &*target && device.m_info && device.m_info->m_origin_point == target->m_info->m_origin_point;
                                    }))) {
      return {.reason = "secondary_display_unavailable"};
    }
    const auto needs_activation = !target->m_info;
    const auto non_coexisting_active_count = std::ranges::count_if(devices, [&](const auto &device) {
      return device.m_info.has_value() &&
             (device.m_device_id == target->m_device_id || !coexisting_virtual_targets.contains(device.m_device_id));
    });
    if (mode == stream_mode_e::secondary && non_coexisting_active_count != (needs_activation ? 1 : 2)) {
      return {.reason = "other_displays_active"};
    }
    return {target->m_device_id, target->m_display_name, {}, needs_activation, virtual_targets.contains(target->m_device_id), valid_resolution(*target), false, target->m_device_id == SIDELANTERN_VDD_DEVICE_ID};
  }

  virtual_display_backend_e select_virtual_display_backend(
    const bool sidelantern_vdd_ready,
    const bool mttvdd_present,
    const bool has_physical_secondary
  ) {
    if (sidelantern_vdd_ready) {
      return virtual_display_backend_e::sidelantern_vdd;
    }
    if (mttvdd_present) {
      return virtual_display_backend_e::mttvdd;
    }
    if (has_physical_secondary) {
      return virtual_display_backend_e::physical;
    }
    return virtual_display_backend_e::none;
  }

  std::array<std::uint8_t, 16> derive_client_virtual_monitor_guid(std::string_view client_id) {
    // Fixed RFC 4122 v5 namespace GUID: {6C47B1A8-7A2F-4F36-9B83-1D74C3A5E2B1}.
    static constexpr std::array<std::uint8_t, 16> k_namespace_bytes {
      0x6c, 0x47, 0xb1, 0xa8, 0x7a, 0x2f, 0x4f, 0x36,
      0x9b, 0x83, 0x1d, 0x74, 0xc3, 0xa5, 0xe2, 0xb1
    };
    static constexpr std::string_view k_fallback_client_id {"sidelantern-default"};

    const bool has_non_space = std::ranges::any_of(client_id, [](const char ch) {
      return !std::isspace(static_cast<unsigned char>(ch));
    });
    const std::string_view effective_id = has_non_space ? client_id : k_fallback_client_id;

    std::vector<std::uint8_t> input;
    input.reserve(k_namespace_bytes.size() + effective_id.size());
    input.insert(input.end(), k_namespace_bytes.begin(), k_namespace_bytes.end());
    input.insert(input.end(), effective_id.begin(), effective_id.end());

    std::array<unsigned char, 20> sha1_digest {};
    unsigned int digest_len = 0;
    if (EVP_Digest(input.data(), input.size(), sha1_digest.data(), &digest_len, EVP_sha1(), nullptr) != 1 || digest_len != sha1_digest.size()) {
      // Deterministic RFC 4122 v5 fallback if OpenSSL digest fails unexpectedly.
      std::array<std::uint8_t, 16> fallback = k_namespace_bytes;
      fallback[6] = static_cast<std::uint8_t>((fallback[6] & 0x0FU) | 0x50U);
      fallback[8] = static_cast<std::uint8_t>((fallback[8] & 0x3FU) | 0x80U);
      return fallback;
    }

    std::array<std::uint8_t, 16> guid {};
    std::copy_n(sha1_digest.begin(), guid.size(), guid.begin());
    guid[6] = static_cast<std::uint8_t>((guid[6] & 0x0FU) | 0x50U);  // RFC 4122 version 5 (SHA-1)
    guid[8] = static_cast<std::uint8_t>((guid[8] & 0x3FU) | 0x80U);  // RFC 4122 variant 1
    return guid;
  }

  std::string format_virtual_monitor_guid(const std::array<std::uint8_t, 16> &guid) {
    return std::format(
      "{{{:02X}{:02X}{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}{:02X}{:02X}{:02X}{:02X}}}",
      guid[0], guid[1], guid[2], guid[3],
      guid[4], guid[5],
      guid[6], guid[7],
      guid[8], guid[9],
      guid[10], guid[11], guid[12], guid[13], guid[14], guid[15]
    );
  }

  std::string make_virtual_monitor_serial(const std::array<std::uint8_t, 16> &guid) {
    return std::format("SLV{:02X}{:02X}{:02X}{:02X}{:02X}", guid[0], guid[1], guid[2], guid[3], guid[4]);
  }

  std::string make_virtual_monitor_device_name(std::string_view client_name) {
    std::string sanitized;
    sanitized.reserve(DYNAMIC_VDD_MAX_STRING_LEN);
    bool pending_space = false;
    for (const char ch : client_name) {
      const auto byte = static_cast<unsigned char>(ch);
      if (byte < 0x20U || byte > 0x7EU) {
        continue;
      }
      if (byte == ' ') {
        if (!sanitized.empty()) {
          pending_space = true;
        }
        continue;
      }
      if (pending_space) {
        if (sanitized.size() + 1U >= DYNAMIC_VDD_MAX_STRING_LEN) {
          break;
        }
        sanitized.push_back(' ');
        pending_space = false;
      }
      sanitized.push_back(static_cast<char>(byte));
      if (sanitized.size() >= DYNAMIC_VDD_MAX_STRING_LEN) {
        break;
      }
    }
    return sanitized.empty() ? std::string {"SideLantern"} : sanitized;
  }

  dynamic_vdd_mode_t normalize_dynamic_vdd_mode(const int req_w, const int req_h, const int req_fps) {
    std::uint64_t width = req_w > 0 ? static_cast<std::uint64_t>(req_w) : DYNAMIC_VDD_DEFAULT_WIDTH;
    std::uint64_t height = req_h > 0 ? static_cast<std::uint64_t>(req_h) : DYNAMIC_VDD_DEFAULT_HEIGHT;

    width = std::clamp<std::uint64_t>(width, DYNAMIC_VDD_MIN_DIMENSION, DYNAMIC_VDD_MAX_DIMENSION);
    height = std::clamp<std::uint64_t>(height, DYNAMIC_VDD_MIN_DIMENSION, DYNAMIC_VDD_MAX_DIMENSION);
    width &= ~1ULL;
    height &= ~1ULL;

    if (width * height > DYNAMIC_VDD_MAX_PIXELS) {
      const double scale = std::sqrt(static_cast<double>(DYNAMIC_VDD_MAX_PIXELS) / static_cast<double>(width * height));
      width = static_cast<std::uint64_t>(std::floor(static_cast<double>(width) * scale)) & ~1ULL;
      height = static_cast<std::uint64_t>(std::floor(static_cast<double>(height) * scale)) & ~1ULL;
      width = std::clamp<std::uint64_t>(width, DYNAMIC_VDD_MIN_DIMENSION, DYNAMIC_VDD_MAX_DIMENSION) & ~1ULL;
      height = std::clamp<std::uint64_t>(height, DYNAMIC_VDD_MIN_DIMENSION, DYNAMIC_VDD_MAX_DIMENSION) & ~1ULL;
      while (width * height > DYNAMIC_VDD_MAX_PIXELS) {
        if (width >= height && width > DYNAMIC_VDD_MIN_DIMENSION) {
          width -= 2;
        } else if (height > DYNAMIC_VDD_MIN_DIMENSION) {
          height -= 2;
        } else {
          break;
        }
      }
    }

    std::uint64_t refresh_mhz = DYNAMIC_VDD_DEFAULT_REFRESH_MHZ;
    if (req_fps > 0) {
      refresh_mhz = req_fps < 1000 ? static_cast<std::uint64_t>(req_fps) * 1000ULL : static_cast<std::uint64_t>(req_fps);
    }
    refresh_mhz = std::clamp<std::uint64_t>(refresh_mhz, DYNAMIC_VDD_MIN_REFRESH_MHZ, DYNAMIC_VDD_MAX_REFRESH_MHZ);

    return dynamic_vdd_mode_t {
      .width = static_cast<std::uint32_t>(width),
      .height = static_cast<std::uint32_t>(height),
      .refresh_mhz = static_cast<std::uint32_t>(refresh_mhz),
    };
  }

  void run_dynamic_vdd_teardown(const dynamic_vdd_teardown_ops_t &ops) {
    if (ops.restore_topology) {
      ops.restore_topology();
    }
    if (ops.remove_virtual_display) {
      ops.remove_virtual_display();
    }
    if (ops.stop_watchdog_and_close) {
      ops.stop_watchdog_and_close();
    }
  }

  bool can_safely_remove_virtual_display(
    const EnumeratedDeviceList &devices,
    std::string_view virtual_device_id,
    const bool has_secondary_recovery
  ) {
    if (has_secondary_recovery) {
      return false;
    }
    if (devices.empty() || virtual_device_id.empty()) {
      return true;
    }
    const bool virtual_active = is_device_active(devices, virtual_device_id);
    if (!virtual_active) {
      return true;
    }
    return std::ranges::any_of(devices, [&](const auto &device) {
      return device.m_info.has_value() && !device.m_device_id.empty() && device.m_device_id != virtual_device_id;
    });
  }

  dynamic_vdd_watchdog_t::~dynamic_vdd_watchdog_t() {
    stop();
  }

  void dynamic_vdd_watchdog_t::start(std::function<bool()> ping_fn, const std::chrono::milliseconds interval) {
    stop();
    if (!ping_fn || interval <= std::chrono::milliseconds::zero()) {
      return;
    }
    {
      std::lock_guard lock {mutex};
      stop_requested = false;
      running = true;
    }
    worker = std::thread([this, ping_fn = std::move(ping_fn), interval] {
      std::unique_lock lock {mutex};
      while (!cv.wait_for(lock, interval, [this] {
        return stop_requested;
      })) {
        lock.unlock();
        const bool ok = ping_fn();
        lock.lock();
        if (!ok || stop_requested) {
          break;
        }
      }
      running = false;
    });
  }

  void dynamic_vdd_watchdog_t::stop() {
    std::thread to_join;
    {
      std::lock_guard lock {mutex};
      stop_requested = true;
      cv.notify_all();
      to_join = std::move(worker);
    }
    if (to_join.joinable()) {
      to_join.join();
    }
    std::lock_guard lock {mutex};
    running = false;
  }

  bool dynamic_vdd_watchdog_t::is_running() const {
    std::lock_guard lock {mutex};
    return running;
  }

  namespace {
    /** @brief Process-wide registry of active stream display claims supporting concurrent multi-virtual-display sessions. */
    struct claim_registry_t {
      std::mutex mutex {};  ///< Guards claim counters and per-display active counts.
      std::size_t total {0};  ///< Total active claims across all display modes.
      std::size_t primary_count {0};  ///< Active `primary` claims.
      std::size_t secondary_count {0};  ///< Active `secondary` (dim-primary) claims.
      std::unordered_map<std::string, std::size_t> display_counts {};  ///< Active claim counts keyed by display ID.
    };

    claim_registry_t &claim_registry() {
      static auto *registry = new claim_registry_t();
      return *registry;
    }

    std::atomic<std::size_t> active_claim_count {0};  ///< Lock-free mirror of total active claims.
    std::atomic_bool primary_claim_flag {false};  ///< Lock-free mirror of `primary` claim ownership.
    std::atomic_bool secondary_claim_flag {false};  ///< Lock-free mirror of `secondary` claim ownership.

    /**
     * @brief Attempt to reserve a claim slot according to SideLantern multi-display concurrency rules.
     *
     * True physical conflict is strictly `primary` vs `secondary`:
     * - `primary` is blocked only when `secondary_count > 0`.
     * - `secondary` is blocked only when `primary_count > 0` (joining an active `secondary`
     *   reuses the existing shared claim via `rtsp_stream::current_secondary_capture_display()`).
     * - `extend` is never blocked by `primary_count` or `secondary_count`; only duplicate claims
     *   for the exact same keyed `device_id` are rejected.
     *
     * @param mode Requested stream mode.
     * @param device_id Selected display device ID (may be default or keyed per-client ID).
     * @return True if the slot was acquired and must be released by `release_claim_slot()`.
     */
    bool acquire_claim_slot(stream_mode_e mode, std::string_view device_id) {
      if (device_id.empty()) {
        return false;
      }
      auto &reg = claim_registry();
      std::lock_guard lock {reg.mutex};
      if (mode == stream_mode_e::secondary) {
        if (reg.primary_count > 0 || reg.secondary_count > 0 || reg.display_counts.contains(std::string {device_id})) {
          return false;
        }
        ++reg.secondary_count;
        secondary_claim_flag.store(true, std::memory_order_release);
      } else if (mode == stream_mode_e::primary) {
        if (reg.secondary_count > 0) {
          return false;
        }
        ++reg.primary_count;
        primary_claim_flag.store(true, std::memory_order_release);
      } else {
        // Keyed virtual displays coexist across distinct client keys (including alongside primary
        // or secondary), while rejecting duplicate claims for the exact same device ID.
        if (reg.display_counts.contains(std::string {device_id})) {
          return false;
        }
      }
      ++reg.display_counts[std::string {device_id}];
      ++reg.total;
      active_claim_count.store(reg.total, std::memory_order_release);
      return true;
    }

    /**
     * @brief Release a previously acquired claim slot.
     * @param mode Stream mode passed to `acquire_claim_slot()`.
     * @param device_id Display device ID passed to `acquire_claim_slot()`.
     */
    void release_claim_slot(stream_mode_e mode, std::string_view device_id) {
      auto &reg = claim_registry();
      std::lock_guard lock {reg.mutex};
      if (mode == stream_mode_e::secondary && reg.secondary_count > 0) {
        --reg.secondary_count;
        secondary_claim_flag.store(reg.secondary_count > 0, std::memory_order_release);
      } else if (mode == stream_mode_e::primary && reg.primary_count > 0) {
        --reg.primary_count;
        primary_claim_flag.store(reg.primary_count > 0, std::memory_order_release);
      }
      if (const auto it = reg.display_counts.find(std::string {device_id}); it != reg.display_counts.end()) {
        if (it->second <= 1) {
          reg.display_counts.erase(it);
        } else {
          --it->second;
        }
      }
      if (reg.total > 0) {
        --reg.total;
      }
      active_claim_count.store(reg.total, std::memory_order_release);
    }

    /** @brief Release the capture claim and restore only the resources owned by this claim. */
    class stream_display_claim_t final: public platf::deinit_t {
    public:
      std::string claim_key;  ///< Original target device ID registered in `claim_registry()`.
      std::string device_id;  ///< Stable display device ID owned by this claim (may be real CCD ID on Windows).
      std::string virtual_instance_key;  ///< Client instance key for keyed SideLanternVDD / CGVirtualDisplay instances.
      stream_mode_e stream_mode {stream_mode_e::primary};  ///< Requested SideLantern stream mode.
      bool is_virtual {false};  ///< True when this claim targets a managed virtual display.
      bool virtual_display_was_active {false};  ///< True when the virtual display was already active before launch.
      bool restore_layout {false};  ///< Whether applying the temporary layout was attempted.
      bool remember_resolution {false};  ///< Whether a virtual desktop resolution is tracked for this capture.
      bool destroy_macos_virtual_display {false};  ///< Whether a temporary macOS virtual display should be removed on release.
      bool is_sidelantern_vdd {false};  ///< True when backed by the dynamic on-demand SideLanternVDD driver.
      bool destroy_sidelantern_vdd {false};  ///< Whether this claim's dynamic SideLanternVDD monitor must be removed on release.
#ifdef _WIN32
      std::shared_ptr<active_sidelantern_vdd_t> vdd_session {};  ///< Exact SideLanternVDD session owned by this claim.
#endif
      bool restore_hdr_before_revert {false};  ///< Whether HDR must be restored before topology revert detaches a temporary virtual display.
      std::optional<windows_virtual_mode_restore_t> restore_windows_virtual_display_mode;  ///< Previous mode to restore when an existing Windows MttVDD display was resized for the stream.
      std::optional<windows_virtual_hdr_restore_t> restore_windows_virtual_display_hdr;  ///< Previous HDR state to restore when a Windows MttVDD display's HDR state was changed for the stream.
      std::shared_ptr<deferred_secondary_state_t> deferred_state {};  ///< Shared state for deferred lock-screen `secondary` promotion.
      std::shared_ptr<deferred_secondary_watcher_t> unlock_watcher {};  ///< Background unlock watcher stopped before claim teardown.
#ifdef SUNSHINE_TESTS
      std::shared_ptr<void> test_vdd_handle {};  ///< Simulated SideLanternVDD handle owned by this claim in unit tests.
#endif
#ifdef __APPLE__
      std::optional<platf::macos::virtual_display::mode_t> restore_macos_virtual_display_mode;  ///< Previous mode to restore when an existing macOS virtual display was resized for the stream.
      bool restore_macos_secondary_mirror {false};  ///< Whether macOS secondary display mirror and backlight dimming must be restored on release.
#endif

      /** @brief Restore the display configuration owned by this claim before releasing its claim slot. */
      ~stream_display_claim_t() override {
        // Always cancel and join any deferred unlock watcher strictly outside DD_DATA.mutex first.
        if (unlock_watcher) {
          unlock_watcher->stop();
        }
        if (deferred_state) {
          std::lock_guard lock {DD_DATA.mutex};
          if (const auto it = DD_DATA.active_deferred_states.find(claim_key);
              it != DD_DATA.active_deferred_states.end() && it->second.lock() == deferred_state) {
            DD_DATA.active_deferred_states.erase(it);
          }
          if (deferred_state->promotion_state.load(std::memory_order_acquire) == secondary_promotion_state_e::promoted) {
            const auto &committed = deferred_state->committed;
            device_id = committed.device_id;
            virtual_instance_key = committed.virtual_instance_key;
            is_virtual = committed.is_virtual;
            virtual_display_was_active = committed.virtual_display_was_active;
            restore_layout = committed.restore_layout;
            remember_resolution = committed.remember_resolution;
            is_sidelantern_vdd = committed.is_sidelantern_vdd;
            destroy_sidelantern_vdd = committed.destroy_sidelantern_vdd;
            restore_hdr_before_revert = committed.restore_hdr_before_revert;
            restore_windows_virtual_display_mode = committed.restore_windows_virtual_display_mode;
            restore_windows_virtual_display_hdr = committed.restore_windows_virtual_display_hdr;
#ifdef _WIN32
            vdd_session = committed.vdd_session;
#endif
#ifdef SUNSHINE_TESTS
            test_vdd_handle = committed.test_vdd_handle;
#endif
          } else {
            restore_layout = false;
            remember_resolution = false;
            destroy_sidelantern_vdd = false;
            restore_windows_virtual_display_mode.reset();
            restore_windows_virtual_display_hdr.reset();
          }
        }
#ifdef SUNSHINE_TESTS
        if (destroy_sidelantern_vdd && test_vdd_handle) {
          std::function<void(const std::string &, const std::shared_ptr<void> &)> test_teardown;
          std::function<StringSet()> test_siblings_fn;
          std::function<bool(const std::string &)> test_active_fn;
          bool safe_to_remove = true;
          {
            std::unique_lock lock {DD_DATA.mutex};
            test_teardown = DD_DATA.test_dynamic_vdd_hooks.teardown;
            test_siblings_fn = DD_DATA.test_dynamic_vdd_hooks.sibling_ids;
            test_active_fn = DD_DATA.test_dynamic_vdd_hooks.is_device_still_active;
            if (restore_windows_virtual_display_hdr && restore_hdr_before_revert) {
              restore_virtual_hdr_state(*restore_windows_virtual_display_hdr, DD_DATA.get_virtual_hdr_state, DD_DATA.set_virtual_hdr_state);
            }
            const auto sibling_vdd_ids = test_siblings_fn ? test_siblings_fn() : StringSet {};
            if (stream_mode == stream_mode_e::secondary && (!sibling_vdd_ids.empty() || restore_layout)) {
              for (int attempt = 0; attempt < 3; ++attempt) {
                if (!sibling_vdd_ids.empty()) {
                  if (restore_physical_preserving_siblings_unlocked(sibling_vdd_ids)) {
                    break;
                  }
                } else {
                  flush_pending_revert_unlocked(false);
                  if (!DD_DATA.secondary_recovery_state || !DD_DATA.secondary_recovery_state->has_recovery()) {
                    break;
                  }
                }
                if (attempt + 1 < 3) {
                  lock.unlock();
                  std::this_thread::sleep_for(std::chrono::milliseconds {20});
                  lock.lock();
                }
              }
            }
            if (stream_mode == stream_mode_e::secondary && DD_DATA.test_active_secondary_vdd_key == virtual_instance_key) {
              DD_DATA.test_active_secondary_vdd_key.clear();
            }
            const bool has_recovery = DD_DATA.secondary_recovery_state && DD_DATA.secondary_recovery_state->has_recovery();
            if (DD_DATA.sm_instance) {
              const auto devices = DD_DATA.sm_instance->execute([](auto &settings_iface) {
                return settings_iface.enumAvailableDevices();
              });
              safe_to_remove = can_safely_remove_virtual_display(devices, device_id, has_recovery);
            } else {
              safe_to_remove = !has_recovery;
            }
            if (test_active_fn && !test_active_fn(device_id)) {
              safe_to_remove = true;
            }
            if (!safe_to_remove && test_teardown) {
              auto dev_id = device_id;
              auto handle = test_vdd_handle;
              DD_DATA.deferred_vdd_removal_state->set([test_teardown, dev_id, handle] {
                test_teardown(dev_id, handle);
              });
              revert_configuration_unlocked(revert_option_e::try_indefinitely, restore_windows_virtual_display_mode, restore_windows_virtual_display_hdr, SchedulerOptions::Execution::ScheduledOnly);
            }
          }
          if (safe_to_remove && test_teardown) {
            test_teardown(device_id, test_vdd_handle);
          }
          if (!claim_key.empty()) {
            std::lock_guard lock {DD_DATA.mutex};
            if (const auto it = DD_DATA.active_stream_claims.find(claim_key);
                it != DD_DATA.active_stream_claims.end() && it->second.expired()) {
              DD_DATA.active_stream_claims.erase(it);
            }
          }
          release_claim_slot(stream_mode, claim_key);
          return;
        }
#endif
        const bool has_macos_restore =
#ifdef __APPLE__
          restore_macos_virtual_display_mode.has_value();
#else
          false;
#endif
        const bool has_macos_secondary_restore =
#ifdef __APPLE__
          restore_macos_secondary_mirror;
#else
          false;
#endif
        const bool has_windows_restore = restore_windows_virtual_display_mode.has_value();
        const bool has_windows_hdr_restore = restore_windows_virtual_display_hdr.has_value();
        if (restore_layout || remember_resolution || destroy_macos_virtual_display || destroy_sidelantern_vdd || has_macos_restore || has_macos_secondary_restore || has_windows_restore || has_windows_hdr_restore) {
#ifdef _WIN32
          if (destroy_sidelantern_vdd) {
            std::shared_ptr<active_sidelantern_vdd_t> vdd_to_stop;
            {
              std::unique_lock lock {DD_DATA.mutex};
              if (restore_windows_virtual_display_hdr && restore_hdr_before_revert) {
                restore_virtual_hdr_state(*restore_windows_virtual_display_hdr, DD_DATA.get_virtual_hdr_state, DD_DATA.set_virtual_hdr_state);
              }
              auto sibling_vdd_ids = active_sibling_sidelantern_vdd_ids_unlocked(virtual_instance_key);
              if (stream_mode == stream_mode_e::secondary && (!sibling_vdd_ids.empty() || restore_layout)) {
                for (int attempt = 0; attempt < 3; ++attempt) {
                  sibling_vdd_ids = active_sibling_sidelantern_vdd_ids_unlocked(virtual_instance_key);
                  if (!sibling_vdd_ids.empty()) {
                    // Re-enable physical primary while preserving sibling extend virtual displays.
                    if (restore_physical_preserving_siblings_unlocked(sibling_vdd_ids)) {
                      break;
                    }
                  } else {
                    flush_pending_revert_unlocked(false);
                    if (!DD_DATA.secondary_recovery_state || !DD_DATA.secondary_recovery_state->has_recovery()) {
                      break;
                    }
                  }
                  if (attempt + 1 < 3) {
                    lock.unlock();
                    std::this_thread::sleep_for(std::chrono::milliseconds {100});
                    lock.lock();
                  }
                }
              } else if (restore_layout && sibling_vdd_ids.empty()) {
                flush_pending_revert_unlocked(false);
              }
              sibling_vdd_ids = active_sibling_sidelantern_vdd_ids_unlocked(virtual_instance_key);
              const bool has_sibling_vdd = !sibling_vdd_ids.empty();
              if (stream_mode == stream_mode_e::secondary && DD_DATA.active_secondary_vdd_key == virtual_instance_key) {
                DD_DATA.active_secondary_vdd_key.clear();
              }
              const bool allow_with_secondary_recovery = stream_mode == stream_mode_e::extend &&
                                                         has_sibling_vdd &&
                                                         is_secondary_display_claimed();
              const bool safe_to_remove = can_safely_remove_active_sidelantern_vdd_unlocked(device_id, allow_with_secondary_recovery);
              const auto it = DD_DATA.active_sidelantern_vdds.find(virtual_instance_key);
              const bool owns_entry = it != DD_DATA.active_sidelantern_vdds.end() &&
                                      (!vdd_session || it->second == vdd_session);
              if (safe_to_remove) {
                if (owns_entry) {
                  vdd_to_stop = std::move(it->second);
                  DD_DATA.active_sidelantern_vdds.erase(it);
                }
                if (DD_DATA.active_sidelantern_vdds.empty()) {
                  if (DD_DATA.deferred_vdd_removal_state) {
                    DD_DATA.deferred_vdd_removal_state->clear();
                  }
                  if (DD_DATA.pending_virtual_restores_state) {
                    DD_DATA.pending_virtual_restores_state->clear();
                  }
                }
              } else {
                BOOST_LOG(warning) << "Physical display recovery is still pending after secondary SideLanternVDD session; deferring monitor removal until try_revert_settings restores physical displays.";
                if (owns_entry) {
                  schedule_deferred_sidelantern_vdd_removal_unlocked(it->second);
                }
                revert_configuration_unlocked(revert_option_e::try_indefinitely, restore_windows_virtual_display_mode, restore_windows_virtual_display_hdr, SchedulerOptions::Execution::ScheduledOnly);
              }
            }
            // Release DD_DATA.mutex before RemoveVirtualDisplay and watchdog thread join.
            teardown_sidelantern_vdd_session(vdd_to_stop);
            if (!claim_key.empty()) {
        std::lock_guard lock {DD_DATA.mutex};
        if (const auto it = DD_DATA.active_stream_claims.find(claim_key);
            it != DD_DATA.active_stream_claims.end() && it->second.expired()) {
          DD_DATA.active_stream_claims.erase(it);
        }
      }
      release_claim_slot(stream_mode, claim_key);
            return;
          }
#endif
          std::lock_guard lock {DD_DATA.mutex};
          if (restore_layout) {
            std::optional<windows_virtual_hdr_restore_t> post_revert_hdr_restore;
            if (restore_windows_virtual_display_hdr) {
              if (restore_hdr_before_revert) {
                restore_virtual_hdr_state(*restore_windows_virtual_display_hdr, DD_DATA.get_virtual_hdr_state, DD_DATA.set_virtual_hdr_state);
              } else {
                post_revert_hdr_restore = restore_windows_virtual_display_hdr;
              }
            }
            revert_configuration_unlocked(revert_option_e::try_indefinitely, restore_windows_virtual_display_mode, post_revert_hdr_restore);
          } else {
            if (remember_resolution) {
              remember_virtual_resolution_unlocked();
            }
            if (restore_windows_virtual_display_mode && (DD_DATA.apply_virtual_mode || DD_DATA.apply_virtual_resolution)) {
              const auto &restore = *restore_windows_virtual_display_mode;
              const bool ok = DD_DATA.apply_virtual_mode ?
                                DD_DATA.apply_virtual_mode(restore.device_id, restore.resolution, restore.refresh_rate) :
                                DD_DATA.apply_virtual_resolution(restore.device_id, restore.resolution);
              if (!ok) {
                BOOST_LOG(warning) << "Could not restore Windows virtual display mode to "
                                   << restore.resolution.m_width << 'x' << restore.resolution.m_height
                                   << (restore.refresh_rate ? std::format("@{}Hz", *restore.refresh_rate) : std::string {}) << '.';
              }
            }
            if (restore_windows_virtual_display_hdr) {
              restore_virtual_hdr_state(*restore_windows_virtual_display_hdr, DD_DATA.get_virtual_hdr_state, DD_DATA.set_virtual_hdr_state);
            }
          }
#ifdef __APPLE__
          if (restore_macos_secondary_mirror) {
            restore_macos_secondary_mirror = false;
            platf::macos::secondary_display::deactivate_and_restore();
          }
          if (destroy_macos_virtual_display) {
            platf::macos::virtual_display::disable(virtual_instance_key);
          } else if (restore_macos_virtual_display_mode && platf::macos::virtual_display::active_display_id(virtual_instance_key)) {
            if (!platf::macos::virtual_display::enable(virtual_instance_key, *restore_macos_virtual_display_mode)) {
              BOOST_LOG(warning) << "Could not restore macOS virtual display mode to "
                                 << restore_macos_virtual_display_mode->width << 'x'
                                 << restore_macos_virtual_display_mode->height << '@'
                                 << restore_macos_virtual_display_mode->refresh_rate << "Hz.";
            }
          }
#endif
        }
        if (!claim_key.empty()) {
        std::lock_guard lock {DD_DATA.mutex};
        if (const auto it = DD_DATA.active_stream_claims.find(claim_key);
            it != DD_DATA.active_stream_claims.end() && it->second.expired()) {
          DD_DATA.active_stream_claims.erase(it);
        }
      }
      release_claim_slot(stream_mode, claim_key);
      }
    };
  }  // namespace

  std::string dynamic_vdd_device_id(std::string_view client_key) {
    if (client_key.empty()) {
      return std::string {SIDELANTERN_VDD_DEVICE_ID};
    }
    return std::string {SIDELANTERN_VDD_DEVICE_ID_PREFIX} + std::string {client_key};
  }

  std::optional<std::string> parse_dynamic_vdd_key(std::string_view device_id) {
    if (device_id == SIDELANTERN_VDD_DEVICE_ID) {
      return std::string {};
    }
    if (device_id.starts_with(SIDELANTERN_VDD_DEVICE_ID_PREFIX)) {
      const auto suffix = device_id.substr(SIDELANTERN_VDD_DEVICE_ID_PREFIX.size());
      if (!suffix.empty()) {
        return std::string {suffix};
      }
    }
    return std::nullopt;
  }

  bool is_dynamic_vdd_device_id(std::string_view device_id) {
    return parse_dynamic_vdd_key(device_id).has_value();
  }

  bool supports_multi_virtual_display() {
#ifdef _WIN32
    std::lock_guard lock {DD_DATA.mutex};
    return sidelantern_vdd_driver_ready();
#elif defined(__APPLE__)
    return platf::macos::virtual_display::is_available();
#else
    return false;
#endif
  }

  std::string multi_virtual_display_id_for_client(std::string_view client_id) {
#ifdef _WIN32
    if (!supports_multi_virtual_display()) {
      return {};
    }
    return dynamic_vdd_device_id(client_id);
#elif defined(__APPLE__)
    if (!platf::macos::virtual_display::is_available()) {
      return {};
    }
    return platf::macos::virtual_display::instance_device_id(client_id);
#else
    (void) client_id;
    return {};
#endif
  }

  bool stream_display_claimed() {
    return active_claim_count.load(std::memory_order_acquire) > 0;
  }

  bool is_secondary_display_claimed() {
    return secondary_claim_flag.load(std::memory_order_acquire);
  }

  bool is_primary_display_claimed() {
    return primary_claim_flag.load(std::memory_order_acquire);
  }

  bool is_exclusive_secondary_claimed() {
    return is_secondary_display_claimed();
  }

  bool is_display_claimed(std::string_view device_id) {
    auto &reg = claim_registry();
    std::lock_guard lock {reg.mutex};
    return reg.display_counts.contains(std::string {device_id});
  }

  bool is_display_target_promoting(std::string_view device_id) {
    if (device_id.empty()) {
      return false;
    }
    std::lock_guard lock {DD_DATA.mutex};
    const auto it = DD_DATA.active_stream_claims.find(std::string {device_id});
    if (it == DD_DATA.active_stream_claims.end()) {
      return false;
    }
    const auto claim = it->second.lock();
    return claim &&
           claim->deferred_state &&
           claim->deferred_state->promotion_state.load(std::memory_order_acquire) == secondary_promotion_state_e::promoting;
  }

  bool is_deferred_secondary_target(std::string_view device_id) {
    if (device_id.empty()) {
      return false;
    }
    std::lock_guard lock {DD_DATA.mutex};
    const auto it = DD_DATA.active_stream_claims.find(std::string {device_id});
    if (it == DD_DATA.active_stream_claims.end()) {
      return false;
    }
    const auto claim = it->second.lock();
    return claim && claim->deferred_state != nullptr;
  }

  std::shared_ptr<void> register_capture_reinit_callback(
    std::string_view device_id,
    std::function<void()> callback
  ) {
    if (device_id.empty() || !callback) {
      return {};
    }
    const std::string key {device_id};
    std::uint64_t token = 0;
    {
      auto &reg = capture_reinit_registry();
      std::lock_guard lock {reg.mutex};
      token = reg.next_id++;
      reg.entries[key].emplace_back(token, std::move(callback));
    }
    return std::shared_ptr<void>(nullptr, [key, token](void *) {
      auto &reg = capture_reinit_registry();
      std::lock_guard lock {reg.mutex};
      if (const auto it = reg.entries.find(key); it != reg.entries.end()) {
        std::erase_if(it->second, [token](const auto &pair) {
          return pair.first == token;
        });
        if (it->second.empty()) {
          reg.entries.erase(it);
        }
      }
    });
  }

  namespace {
    /**
     * @brief Validate that a virtual display mode has positive dimensions and a valid refresh rate.
     * @param mode Display mode candidate.
     * @return True when width > 0, height > 0, and refresh_rate > 1.
     */
    bool is_valid_virtual_display_mode(const virtual_display_mode_t &mode) {
      return mode.width > 0 && mode.height > 0 && mode.refresh_rate > 1;
    }
  }  // namespace

  std::string_view virtual_display_state_name(const virtual_display_state_e state) {
    using enum virtual_display_state_e;

    switch (state) {
      case unavailable:
        return "unavailable";
      case ready:
        return "ready";
      case active:
        return "active";
      case multiple_targets:
        return "multiple_targets";
      case primary_or_sole:
        return "primary_or_sole";
      case mirrored:
        return "mirrored";
    }

    return "unavailable";
  }

  std::vector<virtual_display_mode_t> normalize_virtual_display_modes(const std::vector<virtual_display_mode_t> &raw_modes) {
    std::vector<virtual_display_mode_t> result;
    result.reserve(raw_modes.size());
    for (const auto &mode : raw_modes) {
      if (is_valid_virtual_display_mode(mode)) {
        result.push_back(mode);
      }
    }
    std::ranges::sort(result, [](const auto &lhs, const auto &rhs) {
      if (lhs.width != rhs.width) {
        return lhs.width < rhs.width;
      }
      if (lhs.height != rhs.height) {
        return lhs.height < rhs.height;
      }
      return lhs.refresh_rate < rhs.refresh_rate;
    });
    const auto duplicates = std::ranges::unique(result);
    result.erase(duplicates.begin(), duplicates.end());
    return result;
  }

  std::optional<virtual_display_mode_t> select_virtual_display_mode(
    const std::vector<virtual_display_mode_t> &supported_modes,
    const unsigned int width,
    const unsigned int height,
    const std::optional<unsigned int> refresh_rate
  ) {
    if (width == 0 || height == 0 || (refresh_rate && *refresh_rate <= 1)) {
      return std::nullopt;
    }

    const auto normalized = normalize_virtual_display_modes(supported_modes);
    std::optional<virtual_display_mode_t> best;
    for (const auto &mode : normalized) {
      if (mode.width != width || mode.height != height) {
        continue;
      }
      if (refresh_rate) {
        if (mode.refresh_rate == *refresh_rate) {
          return mode;
        }
      } else {
        best = mode;
      }
    }
    return best;
  }

  namespace {
    /**
     * @brief Compare two refresh rates against a requested frame rate.
     * @param lhs First candidate refresh rate in Hz.
     * @param rhs Second candidate refresh rate in Hz.
     * @param req_fps Requested frame rate in Hz (non-positive prefers highest refresh rate).
     * @return True when `lhs` is strictly preferred over `rhs`.
     */
    bool is_better_refresh_rate(const unsigned int lhs, const unsigned int rhs, const int req_fps) {
      if (req_fps <= 0) {
        return lhs > rhs;
      }
      const auto target_fps = static_cast<unsigned int>(req_fps);
      const auto rank = [&](const unsigned int fps) -> std::pair<int, unsigned int> {
        if (fps == target_fps) {
          return {0, 0};
        }
        if (fps > target_fps) {
          return {1, fps - target_fps};
        }
        return {2, target_fps - fps};
      };
      return rank(lhs) < rank(rhs);
    }

    /**
     * @brief Report whether two virtual display modes match for auto-resolution switching.
     * @param lhs Target mode to satisfy.
     * @param rhs Current mode reported by the display.
     * @return True when dimensions match and, if `lhs` specifies a refresh rate, `rhs` matches it.
     */
    bool virtual_display_modes_match(const virtual_display_mode_t &lhs, const virtual_display_mode_t &rhs) {
      if (lhs.width != rhs.width || lhs.height != rhs.height) {
        return false;
      }
      if (lhs.refresh_rate > 1) {
        return rhs.refresh_rate == lhs.refresh_rate;
      }
      return true;
    }

    /**
     * @brief Extract normalized even dimensions from a client stream request.
     * @param requested_mode Optional client-requested mode.
     * @return Even resolution when positive and valid, otherwise `std::nullopt`.
     */
    std::optional<Resolution> normalized_requested_resolution(const std::optional<stream_request_mode_t> &requested_mode) {
      if (!requested_mode || requested_mode->width <= 0 || requested_mode->height <= 0) {
        return std::nullopt;
      }
      const auto width = static_cast<unsigned int>(requested_mode->width) & ~1U;
      const auto height = static_cast<unsigned int>(requested_mode->height) & ~1U;
      if (width == 0 || height == 0) {
        return std::nullopt;
      }
      return Resolution {width, height};
    }

    /**
     * @brief Read the active resolution and rounded refresh rate of a display device.
     * @param devices Enumerated display topology snapshot.
     * @param id Stable display device ID.
     * @return Active mode when present with non-zero dimensions, otherwise `std::nullopt`.
     */
    std::optional<virtual_display_mode_t> active_mode(const EnumeratedDeviceList &devices, const std::string &id) {
      const auto it = std::ranges::find(devices, id, &EnumeratedDevice::m_device_id);
      if (it == devices.end() || !it->m_info) {
        return std::nullopt;
      }
      const auto &resolution = it->m_info->m_resolution;
      if (resolution.m_width == 0 || resolution.m_height == 0) {
        return std::nullopt;
      }
      return virtual_display_mode_t {
        resolution.m_width,
        resolution.m_height,
        rounded_refresh_rate(it->m_info->m_refresh_rate),
      };
    }

    /**
     * @brief Read the active HDR state of a display device from an enumerated snapshot.
     * @param devices Enumerated display topology snapshot.
     * @param id Stable display device ID.
     * @return HDR state when active and reported, otherwise `std::nullopt`.
     */
    std::optional<HdrState> active_hdr_state(const EnumeratedDeviceList &devices, const std::string &id) {
      const auto it = std::ranges::find(devices, id, &EnumeratedDevice::m_device_id);
      if (it == devices.end() || !it->m_info) {
        return std::nullopt;
      }
      return it->m_info->m_hdr_state;
    }

    /**
     * @brief Verify that the enumerated display topology satisfies the requested stream mode.
     * @param mode Requested stream mode (`extend` or `secondary`).
     * @param before Display topology snapshot captured before stream preparation.
     * @param devices Current display topology snapshot to validate.
     * @param target_device_id Stable ID of the target stream display.
     * @return True when the topology satisfies all invariants for `mode`.
     */
    bool is_stream_topology_prepared(
      const stream_mode_e mode,
      const EnumeratedDeviceList &before,
      const EnumeratedDeviceList &devices,
      const std::string &target_device_id,
      const StringSet &allowed_coexisting_ids = {}
    ) {
      if (mode == stream_mode_e::extend) {
        const auto prepared = select_stream_display(mode, devices, target_device_id);
        return prepared.reason.empty() &&
               !prepared.needs_activation &&
               std::ranges::all_of(before, [&](const auto &original) {
                 if (!original.m_info || original.m_device_id == target_device_id) {
                   return true;
                 }
                 const auto existing = std::ranges::find(devices, original.m_device_id, &EnumeratedDevice::m_device_id);
                 return existing != devices.end() && existing->m_info == original.m_info;
               });
      }
      if (!is_device_active(devices, target_device_id)) {
        return false;
      }
      const bool all_allowed = std::ranges::all_of(devices, [&](const auto &device) {
        return !device.m_info.has_value() ||
               device.m_device_id == target_device_id ||
               allowed_coexisting_ids.contains(device.m_device_id);
      });
      if (!all_allowed) {
        return false;
      }
      return std::ranges::all_of(allowed_coexisting_ids, [&](const auto &id) {
        return !is_device_active(before, id) || is_device_active(devices, id);
      });
    }

    /**
     * @brief Apply secondary-display topology while never falling back to `EnsureOnlyDisplay` when siblings exist.
     * @param target_device_id Real device ID of the secondary virtual display.
     * @param sibling_vdd_ids Active sibling extend virtual display IDs to preserve.
     * @param try_restore Optional supplied-topology applier callback.
     * @param apply_single_display Fallback single-display applier invoked only when @p sibling_vdd_ids is empty.
     * @return True when topology application succeeded.
     */
    [[maybe_unused]] bool apply_secondary_topology_preserving_siblings(
      const std::string &target_device_id,
      const StringSet &sibling_vdd_ids,
      const try_restore_supplied_topology_fn_t &try_restore,
      const std::function<bool()> &apply_single_display
    ) {
      if (!sibling_vdd_ids.empty()) {
        if (!try_restore) {
          BOOST_LOG(error) << "Refusing to apply secondary mode alongside active sibling extend virtual displays because supplied topology restoration is unavailable.";
          return false;
        }
        topology_groups_t desired_topology;
        desired_topology.push_back({target_device_id});
        for (const auto &sibling_id : sibling_vdd_ids) {
          if (sibling_id != target_device_id) {
            desired_topology.push_back({sibling_id});
          }
        }
        return try_restore(desired_topology);
      }
      return apply_single_display && apply_single_display();
    }

    /**
     * @brief Apply the client's requested HDR/SDR state to a Windows MttVDD virtual display on a best-effort basis.
     * @param device_id Stable virtual display device ID.
     * @param enable_hdr Client HDR request (`true` = HDR enabled, `false` = SDR / HDR disabled).
     * @param previous_hdr Optional HDR state captured before layout changes.
     * @param restore_out Receives the restore record when the HDR state was changed or differs from `previous_hdr`.
     * @return True when `set_virtual_hdr_state` was invoked and succeeded.
     */
    bool apply_virtual_hdr_for_stream(
      const std::string &device_id,
      const bool enable_hdr,
      const std::optional<HdrState> &previous_hdr,
      std::optional<windows_virtual_hdr_restore_t> &restore_out
    ) {
      const HdrState target_hdr = enable_hdr ? HdrState::Enabled : HdrState::Disabled;
      if (!DD_DATA.set_virtual_hdr_state) {
        if (enable_hdr) {
          BOOST_LOG(warning) << "Cannot enable HDR on virtual display " << device_id
                             << " because HDR control is unavailable; continuing in SDR.";
        }
        return false;
      }

      const auto current_hdr = DD_DATA.get_virtual_hdr_state ? DD_DATA.get_virtual_hdr_state(device_id) : std::nullopt;
      const auto effective_current = current_hdr.or_else([&] {
        return previous_hdr;
      });
      if (!effective_current) {
        if (enable_hdr) {
          BOOST_LOG(warning) << "Virtual display " << device_id
                             << " does not report HDR support (check HDRPlus in vdd_settings.xml); continuing in SDR.";
        }
        return false;
      }
      if (*effective_current == target_hdr) {
        if (previous_hdr && *previous_hdr != target_hdr) {
          restore_out = windows_virtual_hdr_restore_t {.device_id = device_id, .state = *previous_hdr};
        }
        return false;
      }
      if (DD_DATA.set_virtual_hdr_state(device_id, target_hdr)) {
        BOOST_LOG(info) << "Switched virtual display HDR state for " << device_id
                        << " from " << hdr_state_name(*effective_current)
                        << " to " << hdr_state_name(target_hdr) << '.';
        restore_out = windows_virtual_hdr_restore_t {
          .device_id = device_id,
          .state = previous_hdr.value_or(*effective_current),
        };
        return true;
      }
      BOOST_LOG(warning) << "Could not switch virtual display HDR state for " << device_id
                         << " to " << hdr_state_name(target_hdr)
                         << "; continuing with existing color mode.";
      return false;
    }

    /**
     * @brief Convert a `virtual_display_mode_t` to a `windows_virtual_mode_restore_t`.
     * @param device_id Stable virtual display device ID.
     * @param mode Previous active mode before stream adaptation.
     * @return Restore record capturing resolution and optional refresh rate.
     */
    windows_virtual_mode_restore_t make_windows_restore(const std::string &device_id, const virtual_display_mode_t &mode) {
      return {
        .device_id = device_id,
        .resolution = Resolution {mode.width, mode.height},
        .refresh_rate = mode.refresh_rate > 1 ? std::optional {mode.refresh_rate} : std::nullopt,
      };
    }

    /**
     * @brief Resolve the best virtual display mode for a client request using live mode enumeration when available.
     * @param device_id Stable virtual display device ID.
     * @param requested_mode Valid client-requested stream geometry.
     * @param live_current Receives the active live mode when enumeration is available.
     * @return Selected mode, or `std::nullopt` when no eligible mode is available.
     */
    std::optional<virtual_display_mode_t> resolve_requested_virtual_mode(
      const std::string &device_id,
      const stream_request_mode_t &requested_mode,
      std::optional<virtual_display_mode_t> &live_current
    ) {
      live_current.reset();
      if (!DD_DATA.enumerate_virtual_modes) {
        const auto norm_res = normalized_requested_resolution(requested_mode);
        if (!norm_res) {
          return std::nullopt;
        }
        return virtual_display_mode_t {
          norm_res->m_width,
          norm_res->m_height,
          requested_mode.fps > 1 ? static_cast<unsigned int>(requested_mode.fps) : 0U,
        };
      }
      const auto supported = DD_DATA.enumerate_virtual_modes(device_id, live_current);
      if (supported.empty()) {
        return std::nullopt;
      }
      return select_nearest_virtual_display_mode(supported, requested_mode.width, requested_mode.height, requested_mode.fps);
    }

    /**
     * @brief Apply a virtual display resolution and optional refresh rate directly when supported.
     * @param settings_iface Settings manager used only as a fallback when no direct applier is installed.
     * @param config Base configuration used for the fallback path.
     * @param device_id Stable virtual display device ID.
     * @param resolution Target resolution in pixels.
     * @param refresh_rate Optional target refresh rate in Hz.
     * @return True if the mode change succeeded.
     */
    bool apply_direct_virtual_mode(
      SettingsManagerInterface &settings_iface,
      SingleDisplayConfiguration config,
      const std::string &device_id,
      const Resolution &resolution,
      const std::optional<unsigned int> refresh_rate
    ) {
      if (DD_DATA.apply_virtual_mode) {
        return DD_DATA.apply_virtual_mode(device_id, resolution, refresh_rate);
      }
      if (DD_DATA.apply_virtual_resolution) {
        return DD_DATA.apply_virtual_resolution(device_id, resolution);
      }
      config.m_resolution = resolution;
      if (refresh_rate && *refresh_rate > 1) {
        config.m_refresh_rate = FloatingPoint {Rational {*refresh_rate, 1}};
      }
      return apply_settings_timed(settings_iface, config, "applySettings(direct_mode)") == SettingsManagerInterface::ApplyResult::Ok;
    }
  }  // namespace

  std::optional<virtual_display_mode_t> select_nearest_virtual_display_mode(
    const std::vector<virtual_display_mode_t> &supported_modes,
    const int req_w,
    const int req_h,
    const int req_fps
  ) {
    if (req_w <= 0 || req_h <= 0) {
      return std::nullopt;
    }
    const unsigned int norm_w = static_cast<unsigned int>(req_w) & ~1U;
    const unsigned int norm_h = static_cast<unsigned int>(req_h) & ~1U;
    if (norm_w == 0 || norm_h == 0) {
      return std::nullopt;
    }

    const auto normalized = normalize_virtual_display_modes(supported_modes);
    if (normalized.empty()) {
      return std::nullopt;
    }

    std::optional<virtual_display_mode_t> exact;
    for (const auto &mode : normalized) {
      if (mode.width != norm_w || mode.height != norm_h) {
        continue;
      }
      if (!exact || is_better_refresh_rate(mode.refresh_rate, exact->refresh_rate, req_fps)) {
        exact = mode;
      }
    }
    if (exact) {
      return exact;
    }

    constexpr double ASPECT_TOLERANCE = 0.03;
    constexpr double EPSILON = 1e-9;
    constexpr unsigned int MIN_FALLBACK_LONG_EDGE = 640;
    constexpr unsigned int MIN_FALLBACK_SHORT_EDGE = 360;

    const bool req_landscape = norm_w >= norm_h;
    const double req_aspect = static_cast<double>(norm_w) / static_cast<double>(norm_h);
    const double req_area = static_cast<double>(norm_w) * static_cast<double>(norm_h);

    struct score_t {
      double aspect_bucket {0.0};
      double scale_error {0.0};
      bool downscaled {false};
      double raw_aspect_error {0.0};
    };

    const auto score_mode = [&](const virtual_display_mode_t &mode) -> score_t {
      const double aspect = static_cast<double>(mode.width) / static_cast<double>(mode.height);
      const double area = static_cast<double>(mode.width) * static_cast<double>(mode.height);
      const double raw_aspect_error = std::abs(std::log(aspect / req_aspect));
      const double scale_log = std::log(area / req_area);
      return {
        .aspect_bucket = raw_aspect_error < ASPECT_TOLERANCE ? 0.0 : raw_aspect_error,
        .scale_error = std::abs(scale_log),
        .downscaled = scale_log < -EPSILON,
        .raw_aspect_error = raw_aspect_error,
      };
    };

    std::optional<virtual_display_mode_t> best;
    score_t best_score;
    for (const auto &mode : normalized) {
      const auto [short_edge, long_edge] = std::minmax(mode.width, mode.height);
      if (long_edge < MIN_FALLBACK_LONG_EDGE || short_edge < MIN_FALLBACK_SHORT_EDGE) {
        continue;
      }
      if ((mode.width >= mode.height) != req_landscape) {
        continue;
      }

      const auto candidate_score = score_mode(mode);
      if (!best) {
        best = mode;
        best_score = candidate_score;
        continue;
      }

      if (std::abs(candidate_score.aspect_bucket - best_score.aspect_bucket) > EPSILON) {
        if (candidate_score.aspect_bucket < best_score.aspect_bucket) {
          best = mode;
          best_score = candidate_score;
        }
        continue;
      }
      if (std::abs(candidate_score.scale_error - best_score.scale_error) > EPSILON) {
        if (candidate_score.scale_error < best_score.scale_error) {
          best = mode;
          best_score = candidate_score;
        }
        continue;
      }
      if (candidate_score.downscaled != best_score.downscaled) {
        if (!candidate_score.downscaled) {
          best = mode;
          best_score = candidate_score;
        }
        continue;
      }
      if (mode.width != best->width || mode.height != best->height) {
        if (std::abs(candidate_score.raw_aspect_error - best_score.raw_aspect_error) > EPSILON) {
          if (candidate_score.raw_aspect_error < best_score.raw_aspect_error) {
            best = mode;
            best_score = candidate_score;
          }
          continue;
        }
        if (is_better_refresh_rate(mode.refresh_rate, best->refresh_rate, req_fps)) {
          best = mode;
          best_score = candidate_score;
        }
        continue;
      }
      if (is_better_refresh_rate(mode.refresh_rate, best->refresh_rate, req_fps)) {
        best = mode;
        best_score = candidate_score;
      }
    }
    return best;
  }

  virtual_display_status_t evaluate_virtual_display_status(
    const EnumeratedDeviceList &devices,
    const StringSet &virtual_targets,
    std::string_view configured_output,
    const std::vector<virtual_display_mode_t> &supported_modes,
    std::optional<virtual_display_mode_t> current_mode,
    const bool driver_detected
  ) {
    virtual_display_status_t status;
    status.detected = driver_detected || !virtual_targets.empty();

    std::vector<const EnumeratedDevice *> matching;
    for (const auto &device : devices) {
      if (!device.m_device_id.empty() && virtual_targets.contains(device.m_device_id)) {
        matching.push_back(&device);
      }
    }

    if (matching.empty()) {
      status.state = virtual_display_state_e::unavailable;
      return status;
    }

    status.available = true;
    status.detected = true;

    const EnumeratedDevice *selected = nullptr;
    if (matching.size() == 1) {
      selected = matching.front();
    } else if (!configured_output.empty()) {
      const auto it = std::ranges::find_if(matching, [&](const EnumeratedDevice *device) {
        return boost::iequals(device->m_device_id, configured_output);
      });
      if (it != matching.end()) {
        selected = *it;
      }
    }

    if (!selected) {
      status.controllable = false;
      status.enabled = std::ranges::any_of(matching, [](const EnumeratedDevice *device) {
        return device->m_info.has_value();
      });
      status.state = virtual_display_state_e::multiple_targets;
      return status;
    }

    status.output_id = selected->m_device_id;

    const auto active_count = static_cast<std::size_t>(std::ranges::count_if(devices, [](const EnumeratedDevice &device) {
      return device.m_info.has_value();
    }));

    if (!selected->m_info) {
      status.enabled = false;
      if (active_count > 0) {
        status.controllable = true;
        status.state = virtual_display_state_e::ready;
      } else {
        status.controllable = false;
        status.state = virtual_display_state_e::unavailable;
      }
      return status;
    }

    status.enabled = true;
    status.display_name = selected->m_display_name;

    if (current_mode && is_valid_virtual_display_mode(*current_mode)) {
      status.current_mode = current_mode;
    } else {
      const auto derived_hz = rounded_refresh_rate(selected->m_info->m_refresh_rate);
      const virtual_display_mode_t derived {
        selected->m_info->m_resolution.m_width,
        selected->m_info->m_resolution.m_height,
        derived_hz,
      };
      if (is_valid_virtual_display_mode(derived)) {
        status.current_mode = derived;
      }
    }

    const bool mirrored = std::ranges::any_of(devices, [&](const EnumeratedDevice &device) {
      return &device != selected && device.m_info && device.m_info->m_origin_point == selected->m_info->m_origin_point;
    });
    if (mirrored) {
      status.controllable = false;
      status.state = virtual_display_state_e::mirrored;
      return status;
    }

    if (selected->m_info->m_primary || active_count <= 1) {
      status.controllable = false;
      status.state = virtual_display_state_e::primary_or_sole;
      return status;
    }

    status.controllable = true;
    status.state = virtual_display_state_e::active;
    status.modes = normalize_virtual_display_modes(supported_modes);
    return status;
  }

  virtual_display_status_t windows_virtual_display_status([[maybe_unused]] std::string_view configured_output) {
#ifdef _WIN32
    std::lock_guard lock {DD_DATA.mutex};
    const auto api = std::make_shared<WinApiLayer>();
    const WinDisplayDevice win_dd {api, false};
    return query_windows_virtual_display_status(win_dd, configured_output);
#else
    return {};
#endif
  }

  std::optional<virtual_display_apply_result_t> check_virtual_display_mutation_guard(
    const virtual_display_request_t &request,
    const virtual_display_status_t &status,
    std::string_view configured_output,
    const bool stream_active,
    std::string_view active_capture_output,
    const bool display_claimed,
    const bool has_pending_restores
  ) {
    if (display_claimed) {
      return virtual_display_apply_result_t {.ok = false, .http_status = 409, .error = "stream_active"};
    }

    if (stream_active) {
      if (has_pending_restores && (!status.enabled || !request.enabled)) {
        return virtual_display_apply_result_t {.ok = false, .http_status = 409, .error = "stream_active"};
      }
      if (!request.enabled) {
        const bool using_virtual = (!status.display_name.empty() &&
                                    (boost::iequals(active_capture_output, status.display_name) ||
                                     boost::iequals(configured_output, status.display_name))) ||
                                   (!status.output_id.empty() && boost::iequals(configured_output, status.output_id));
        if (using_virtual) {
          return virtual_display_apply_result_t {.ok = false, .http_status = 409, .error = "stream_active"};
        }
      }
      return std::nullopt;
    }

    if (has_pending_restores) {
      return virtual_display_apply_result_t {.ok = false, .http_status = 400, .error = "display_revert_pending"};
    }

    return std::nullopt;
  }

  virtual_display_apply_result_t set_windows_virtual_display(
    [[maybe_unused]] const virtual_display_request_t &request,
    [[maybe_unused]] std::string_view configured_output,
    [[maybe_unused]] const bool stream_active,
    [[maybe_unused]] std::string_view active_capture_output
  ) {
#ifdef _WIN32
    if (stream_display_claimed()) {
      return {.ok = false, .http_status = 409, .error = "stream_active"};
    }

    const bool mode_requested = request.width.has_value() || request.height.has_value() || request.refresh_rate.has_value();
    if (request.enabled && mode_requested) {
      if (!request.width || !request.height || *request.width == 0 || *request.height == 0 || (request.refresh_rate && *request.refresh_rate <= 1)) {
        return {.ok = false, .http_status = 400, .error = "invalid_mode"};
      }
    }

    std::unique_lock lock {DD_DATA.mutex};
    if (stream_display_claimed()) {
      return {.ok = false, .http_status = 409, .error = "stream_active"};
    }

    // Complete any delayed stream revert or pending secondary recovery before applying a manual
    // desktop UI change so it cannot run later and undo the user's explicit toggle.
    if (!stream_active) {
      flush_pending_revert_unlocked(false);
    }

    const bool pending_restores = (DD_DATA.persistence_watch && DD_DATA.persistence_watch->has_pending_restores()) ||
                                  (DD_DATA.secondary_recovery_state && DD_DATA.secondary_recovery_state->has_recovery());
    if (!stream_active && pending_restores) {
      return {.ok = false, .http_status = 400, .error = "display_revert_pending"};
    }

    const auto api = std::make_shared<WinApiLayer>();
    WinDisplayDevice win_dd {api, true};
    auto status = query_windows_virtual_display_status(win_dd, configured_output);

    if (const auto blocked = check_virtual_display_mutation_guard(request, status, configured_output, stream_active, active_capture_output, stream_display_claimed(), pending_restores)) {
      return *blocked;
    }

    if (status.driver == SIDELANTERN_VDD_DRIVER_NAME) {
      if (!request.enabled) {
        const auto manual_session = find_active_sidelantern_vdd_unlocked(MANUAL_VDD_CLIENT_KEY);
        if (!manual_session && !status.enabled) {
          return {.ok = true, .http_status = 200, .error = {}};
        }
        if (status.state == virtual_display_state_e::primary_or_sole) {
          return {.ok = false, .http_status = 400, .error = "primary_or_sole_display"};
        }
        std::string real_id;
        if (manual_session) {
          real_id = manual_session->device_id;
        }
        if (!DD_DATA.virtual_resolution_file.empty() && !real_id.empty()) {
          if (const auto resolution = active_resolution(win_dd.enumAvailableDevices(), real_id)) {
            store_virtual_resolution(DD_DATA.virtual_resolution_file, std::string {SIDELANTERN_VDD_DEVICE_ID}, *resolution);
          }
        }
        WinDisplayDevice temp_dd {api, false};
        if (!real_id.empty()) {
          const auto topology = temp_dd.getCurrentTopology();
          if (temp_dd.isTopologyValid(topology) && topology_contains_device(topology, real_id)) {
            static_cast<void>(detach_windows_virtual_display(*api, temp_dd, real_id));
          }
        }
        std::shared_ptr<active_sidelantern_vdd_t> session;
        if (const auto it = DD_DATA.active_sidelantern_vdds.find(std::string {MANUAL_VDD_CLIENT_KEY});
            it != DD_DATA.active_sidelantern_vdds.end()) {
          session = std::move(it->second);
          DD_DATA.active_sidelantern_vdds.erase(it);
        }
        if (DD_DATA.deferred_vdd_removal_state && DD_DATA.active_sidelantern_vdds.empty()) {
          DD_DATA.deferred_vdd_removal_state->clear();
        }
        lock.unlock();
        teardown_sidelantern_vdd_session(session);
        return {.ok = true, .http_status = 200, .error = {}};
      }

      if (status.state == virtual_display_state_e::mirrored) {
        return {.ok = false, .http_status = 400, .error = "mirrored_display"};
      }
      if (status.state == virtual_display_state_e::primary_or_sole) {
        return {.ok = false, .http_status = 400, .error = "primary_or_sole_display"};
      }

      int target_w = 0;
      int target_h = 0;
      int target_fps = 0;
      if (mode_requested) {
        target_w = static_cast<int>(*request.width);
        target_h = static_cast<int>(*request.height);
        target_fps = request.refresh_rate ? static_cast<int>(*request.refresh_rate) : 60;
      } else if (!DD_DATA.virtual_resolution_file.empty()) {
        if (const auto preferred = load_virtual_resolution(DD_DATA.virtual_resolution_file, std::string {SIDELANTERN_VDD_DEVICE_ID})) {
          target_w = static_cast<int>(preferred->m_width);
          target_h = static_cast<int>(preferred->m_height);
          target_fps = 60;
        }
      }
      const auto norm_mode = normalize_dynamic_vdd_mode(target_w, target_h, target_fps);
      const unsigned int target_hz = std::max(1U, (norm_mode.refresh_mhz + 500U) / 1000U);

      if (!status.enabled) {
        auto attached = attach_sidelantern_vdd_unlocked(lock, norm_mode, MANUAL_VDD_CLIENT_KEY, "SideLantern", false);
        if (!attached) {
          return {.ok = false, .http_status = 400, .error = "enable_failed"};
        }
        const std::string real_id = attached->device_id;
        WinDisplayDevice temp_dd {api, false};
        auto topology = temp_dd.getCurrentTopology();
        if (temp_dd.isTopologyValid(topology) && !topology_contains_device(topology, real_id)) {
          topology.push_back({real_id});
          if (!temp_dd.setTopology(topology)) {
            if (const auto it = DD_DATA.active_sidelantern_vdds.find(std::string {MANUAL_VDD_CLIENT_KEY});
                it != DD_DATA.active_sidelantern_vdds.end() && it->second == attached) {
              DD_DATA.active_sidelantern_vdds.erase(it);
            }
            if (DD_DATA.deferred_vdd_removal_state && DD_DATA.active_sidelantern_vdds.empty()) {
              DD_DATA.deferred_vdd_removal_state->clear();
            }
            lock.unlock();
            teardown_sidelantern_vdd_session(attached);
            return {.ok = false, .http_status = 400, .error = "enable_failed"};
          }
        }
        virtual_resolution_display_device_t wrapper {api, std::make_shared<WinDisplayDevice>(api, false)};
        if (!wrapper.apply_virtual_mode_direct(real_id, Resolution {norm_mode.width, norm_mode.height}, target_hz)) {
          BOOST_LOG(warning) << "SideLanternVDD manual toggle could not apply exact mode "
                             << norm_mode.width << 'x' << norm_mode.height << '@' << target_hz << "Hz.";
        }
        attached->display_name = temp_dd.getDisplayName(real_id);
        if (!DD_DATA.virtual_resolution_file.empty()) {
          store_virtual_resolution(DD_DATA.virtual_resolution_file, std::string {SIDELANTERN_VDD_DEVICE_ID}, Resolution {norm_mode.width, norm_mode.height});
        }
        return {.ok = true, .http_status = 200, .error = {}};
      }

      if (mode_requested) {
        std::string real_id;
        if (const auto manual_session = find_active_sidelantern_vdd_unlocked(MANUAL_VDD_CLIENT_KEY)) {
          real_id = manual_session->device_id;
        }
        if (real_id.empty()) {
          static_cast<void>(map_sidelantern_vdd_devices(win_dd.enumAvailableDevices(), real_id));
        }
        if (real_id.empty()) {
          return {.ok = false, .http_status = 400, .error = "mode_apply_failed"};
        }
        virtual_resolution_display_device_t wrapper {api, std::make_shared<WinDisplayDevice>(api, false)};
        if (!wrapper.apply_virtual_mode_direct(real_id, Resolution {norm_mode.width, norm_mode.height}, target_hz)) {
          return {.ok = false, .http_status = 400, .error = "mode_apply_failed"};
        }
        if (!DD_DATA.virtual_resolution_file.empty()) {
          store_virtual_resolution(DD_DATA.virtual_resolution_file, std::string {SIDELANTERN_VDD_DEVICE_ID}, Resolution {norm_mode.width, norm_mode.height});
        }
      }
      return {.ok = true, .http_status = 200, .error = {}};
    }

    if (!status.available) {
      return {.ok = false, .http_status = 400, .error = "virtual_display_unavailable"};
    }
    if (status.state == virtual_display_state_e::multiple_targets) {
      return {.ok = false, .http_status = 400, .error = "multiple_virtual_displays"};
    }
    if (status.state == virtual_display_state_e::mirrored) {
      return {.ok = false, .http_status = 400, .error = "mirrored_display"};
    }
    if (status.state == virtual_display_state_e::primary_or_sole) {
      return {.ok = false, .http_status = 400, .error = "primary_or_sole_display"};
    }
    if (!status.controllable || status.output_id.empty()) {
      return {.ok = false, .http_status = 400, .error = "virtual_display_unavailable"};
    }

    const std::string target_id = status.output_id;

    if (!request.enabled) {
      if (!status.enabled) {
        return {.ok = true, .http_status = 200, .error = {}};
      }
      if (!DD_DATA.virtual_resolution_file.empty()) {
        if (const auto resolution = active_resolution(win_dd.enumAvailableDevices(), target_id)) {
          store_virtual_resolution(DD_DATA.virtual_resolution_file, target_id, *resolution);
        }
      }
      if (!detach_windows_virtual_display(*api, win_dd, target_id)) {
        return {.ok = false, .http_status = 400, .error = "disable_failed"};
      }
      return {.ok = true, .http_status = 200, .error = {}};
    }

    bool newly_enabled = false;
    if (!status.enabled) {
      auto topology = win_dd.getCurrentTopology();
      if (!win_dd.isTopologyValid(topology)) {
        return {.ok = false, .http_status = 400, .error = "enable_failed"};
      }
      if (!topology_contains_device(topology, target_id)) {
        topology.push_back({target_id});
        if (!win_dd.setTopology(topology)) {
          return {.ok = false, .http_status = 400, .error = "enable_failed"};
        }
        newly_enabled = true;
      }
      status = query_windows_virtual_display_status(win_dd, configured_output);
      if (!status.enabled || !status.controllable || status.display_name.empty()) {
        if (newly_enabled) {
          static_cast<void>(detach_windows_virtual_display(*api, win_dd, target_id));
        }
        return {.ok = false, .http_status = 400, .error = "enable_failed"};
      }
    }

    const auto &supported_modes = status.modes;
    const auto &current_mode = status.current_mode;

    if (mode_requested) {
      const auto chosen = select_virtual_display_mode(supported_modes, *request.width, *request.height, request.refresh_rate);
      if (!chosen) {
        if (newly_enabled) {
          static_cast<void>(detach_windows_virtual_display(*api, win_dd, target_id));
        }
        return {.ok = false, .http_status = 400, .error = "unsupported_mode"};
      }
      const DeviceDisplayModeMap desired {{
        target_id,
        DisplayMode {
          Resolution {chosen->width, chosen->height},
          Rational {chosen->refresh_rate, 1},
        },
      }};
      if (!win_dd.setDisplayModes(desired)) {
        if (newly_enabled) {
          static_cast<void>(detach_windows_virtual_display(*api, win_dd, target_id));
        }
        return {.ok = false, .http_status = 400, .error = "mode_apply_failed"};
      }
      if (!DD_DATA.virtual_resolution_file.empty()) {
        store_virtual_resolution(DD_DATA.virtual_resolution_file, target_id, Resolution {chosen->width, chosen->height});
      }
    } else if (newly_enabled && !DD_DATA.virtual_resolution_file.empty()) {
      if (const auto preferred = load_virtual_resolution(DD_DATA.virtual_resolution_file, target_id)) {
        if (const auto chosen = select_virtual_display_mode(supported_modes, preferred->m_width, preferred->m_height, std::nullopt)) {
          if (!current_mode || *chosen != *current_mode) {
            const DeviceDisplayModeMap desired {{
              target_id,
              DisplayMode {
                Resolution {chosen->width, chosen->height},
                Rational {chosen->refresh_rate, 1},
              },
            }};
            if (!win_dd.setDisplayModes(desired)) {
              BOOST_LOG(warning) << "Saved virtual display resolution " << chosen->width << "x" << chosen->height
                                 << " could not be applied; keeping the Windows default mode.";
            }
          }
        }
      }
    }

    return {.ok = true, .http_status = 200, .error = {}};
#else
    return {.ok = false, .http_status = 400, .error = "unsupported"};
#endif
  }

  std::optional<virtual_display_apply_result_t> check_macos_virtual_display_mutation_guard(
    const std::optional<std::uint32_t> active_display_id,
    std::string_view configured_output,
    const bool stream_active,
    std::string_view active_capture_output,
    const bool display_claimed,
    const bool secondary_display_active
  ) {
    // Reject all mutations (disable, enable, or mode change) independently of active RTSP sessions
    // while display preparation / launch claim or a macOS secondary mirror session is active.
    if (display_claimed || secondary_display_active) {
      return virtual_display_apply_result_t {.ok = false, .http_status = 409, .error = "stream_active"};
    }

    if (stream_active && active_display_id && *active_display_id != 0) {
      const bool using_virtual = active_capture_output == std::to_string(*active_display_id) ||
                                 configured_output == "macos-virtual-sidelantern";
      if (using_virtual) {
        return virtual_display_apply_result_t {.ok = false, .http_status = 409, .error = "stream_active"};
      }
    }

    return std::nullopt;
  }

  virtual_display_apply_result_t set_macos_virtual_display(
    [[maybe_unused]] const virtual_display_request_t &request,
    [[maybe_unused]] std::string_view configured_output,
    [[maybe_unused]] const bool stream_active,
    [[maybe_unused]] std::string_view active_capture_output
  ) {
#ifdef __APPLE__
    // Fast-path reject before waiting on DD_DATA.mutex if stream preparation, claim, or secondary mode is active.
    if (stream_display_claimed() || platf::macos::secondary_display::is_active()) {
      return {.ok = false, .http_status = 409, .error = "stream_active"};
    }

    const bool mode_requested = request.width.has_value() || request.height.has_value() || request.refresh_rate.has_value();
    if (request.enabled && mode_requested && (!request.width || !request.height)) {
      return {.ok = false, .http_status = 400, .error = "Invalid virtual display mode"};
    }

    std::lock_guard lock {DD_DATA.mutex};
    const auto active_id = platf::macos::virtual_display::active_display_id();
    if (const auto blocked = check_macos_virtual_display_mutation_guard(
          active_id,
          configured_output,
          stream_active,
          active_capture_output,
          stream_display_claimed(),
          platf::macos::secondary_display::is_active()
        )) {
      return *blocked;
    }

    if (!request.enabled) {
      platf::macos::virtual_display::disable();
      return {.ok = true, .http_status = 200, .error = {}};
    }

    std::optional<platf::macos::virtual_display::mode_t> requested_mode;
    if (mode_requested) {
      requested_mode = platf::macos::virtual_display::mode_t {
        *request.width,
        *request.height,
        request.refresh_rate.value_or(platf::macos::virtual_display::DEFAULT_MODE.refresh_rate),
      };
    } else if (const auto existing = platf::macos::virtual_display::status().current_mode) {
      requested_mode = existing;
    }

    if (!platf::macos::virtual_display::enable(requested_mode)) {
      return {.ok = false, .http_status = 400, .error = "Failed to apply virtual display configuration"};
    }
    return {.ok = true, .http_status = 200, .error = {}};
#else
    return {.ok = false, .http_status = 400, .error = "unsupported"};
#endif
  }

  namespace {
    /**
     * @brief Report whether the lock-screen deferred `secondary` gate is active on this build/runtime.
     * @return True unconditionally on Windows, or when enabled via test hook in unit tests.
     */
    bool is_deferred_secondary_gate_enabled() {
#ifdef _WIN32
      return true;
#elif defined(SUNSHINE_TESTS)
      return DD_DATA.test_deferred_secondary_enabled;
#else
      return false;
#endif
    }

    /**
     * @brief Poll, settle, and retry timing values for deferred lock-screen watchers.
     */
    struct deferred_timing_values_t {
      std::chrono::milliseconds poll_interval {250};  ///< Delay between availability polls.
      std::chrono::milliseconds settle_duration {500};  ///< Sustained available window before promotion.
      std::chrono::milliseconds retry_backoff {250};  ///< Delay before retrying after `ApiTemporarilyUnavailable`.
    };

    /**
     * @brief Return active poll, settle, and retry timing for deferred lock-screen watchers.
     * @return Timing parameters (defaults in production, overridable in unit tests).
     */
    deferred_timing_values_t current_deferred_timing_unlocked() {
#ifdef SUNSHINE_TESTS
      if (DD_DATA.test_deferred_secondary_timing.poll_interval.count() > 0) {
        return {
          .poll_interval = DD_DATA.test_deferred_secondary_timing.poll_interval,
          .settle_duration = DD_DATA.test_deferred_secondary_timing.settle_duration,
          .retry_backoff = DD_DATA.test_deferred_secondary_timing.retry_backoff,
        };
      }
#endif
      return {};
    }

    /**
     * @brief Roll back a dynamic SideLanternVDD attach/topology attempt while preserving sibling virtual displays.
     * @note @p lock must own `DD_DATA.mutex` on entry and will own `DD_DATA.mutex` on return.
     * @param lock Caller-owned unique lock over `DD_DATA.mutex`.
     * @param mode Stream mode being prepared or promoted.
     * @param map_key Normalized dynamic VDD map key.
     * @param real_device_id Real CCD device ID of the attached virtual monitor.
     * @param extend_while_secondary True when this is an `extend` claim coexisting with `secondary`.
     * @param created_recovery_snapshot True when this attempt created `secondary_recovery_state`.
     * @param saved_original_primary_id Primary device ID saved in `secondary_recovery_state`.
     * @param fields Ownership fields to update/clear as rollback completes.
     */
    void rollback_dynamic_vdd_unlocked(
      std::unique_lock<std::mutex> &lock,
      const stream_mode_e mode,
      [[maybe_unused]] const std::string &map_key,
      [[maybe_unused]] const std::string &real_device_id,
      [[maybe_unused]] const bool extend_while_secondary,
      const bool created_recovery_snapshot,
      const std::string &saved_original_primary_id,
      secondary_claim_fields_t &fields
    ) {
      const auto current_siblings = [&]() -> StringSet {
        StringSet ids;
#ifdef _WIN32
        ids = active_sibling_sidelantern_vdd_ids_unlocked(map_key);
#endif
#ifdef SUNSHINE_TESTS
        if (DD_DATA.test_dynamic_vdd_hooks.sibling_ids) {
          const auto extra = DD_DATA.test_dynamic_vdd_hooks.sibling_ids();
          ids.insert(extra.begin(), extra.end());
        }
#endif
        return ids;
      };

      auto current_sibling_vdd_ids = current_siblings();
      if (fields.restore_layout && fields.restore_windows_virtual_display_hdr && fields.restore_hdr_before_revert) {
        restore_virtual_hdr_state(*fields.restore_windows_virtual_display_hdr, DD_DATA.get_virtual_hdr_state, DD_DATA.set_virtual_hdr_state);
      }
      if (fields.restore_layout && mode == stream_mode_e::secondary) {
        for (int attempt = 0; attempt < 3; ++attempt) {
          current_sibling_vdd_ids = current_siblings();
          if (!current_sibling_vdd_ids.empty()) {
            if (restore_physical_preserving_siblings_unlocked(current_sibling_vdd_ids)) {
              break;
            }
          } else {
            flush_pending_revert_unlocked(false);
#ifdef _WIN32
            if (can_safely_remove_active_sidelantern_vdd_unlocked(real_device_id, false)) {
              break;
            }
#else
            if (!DD_DATA.secondary_recovery_state || !DD_DATA.secondary_recovery_state->has_recovery()) {
              break;
            }
#endif
          }
          if (attempt + 1 < 3) {
            lock.unlock();
            std::this_thread::sleep_for(std::chrono::milliseconds {100});
            lock.lock();
          }
        }
      } else if (fields.restore_layout && current_sibling_vdd_ids.empty()) {
        flush_pending_revert_unlocked(false);
      }

      current_sibling_vdd_ids = current_siblings();
      if (created_recovery_snapshot && DD_DATA.secondary_recovery_state && DD_DATA.sm_instance) {
        const auto after_revert = DD_DATA.sm_instance->execute([](auto &settings_iface) {
          return settings_iface.enumAvailableDevices();
        });
        if (is_device_active_and_primary(after_revert, saved_original_primary_id)) {
          DD_DATA.secondary_recovery_state->clear();
        }
      }

#if defined(_WIN32) || defined(SUNSHINE_TESTS)
      const bool has_sibling_vdd = !current_sibling_vdd_ids.empty();
      const bool allow_with_secondary_recovery = extend_while_secondary && has_sibling_vdd;
#endif
#ifdef _WIN32
      if (mode == stream_mode_e::secondary && DD_DATA.active_secondary_vdd_key == map_key) {
        DD_DATA.active_secondary_vdd_key.clear();
      }
      if (fields.vdd_session) {
        const auto attached_vdd = fields.vdd_session;
        if (can_safely_remove_active_sidelantern_vdd_unlocked(real_device_id, allow_with_secondary_recovery)) {
          std::shared_ptr<active_sidelantern_vdd_t> vdd_to_stop;
          if (const auto it = DD_DATA.active_sidelantern_vdds.find(map_key);
              it != DD_DATA.active_sidelantern_vdds.end() && it->second == attached_vdd) {
            vdd_to_stop = std::move(it->second);
            DD_DATA.active_sidelantern_vdds.erase(it);
          }
          if (DD_DATA.deferred_vdd_removal_state && DD_DATA.active_sidelantern_vdds.empty()) {
            DD_DATA.deferred_vdd_removal_state->clear();
          }
          lock.unlock();
          teardown_sidelantern_vdd_session(vdd_to_stop);
          lock.lock();
        } else {
          BOOST_LOG(warning) << "Rollback could not immediately restore a physical display; deferring SideLanternVDD removal until try_revert_settings succeeds.";
          schedule_deferred_sidelantern_vdd_removal_unlocked(attached_vdd);
          revert_configuration_unlocked(revert_option_e::try_indefinitely, std::nullopt, fields.restore_windows_virtual_display_hdr, SchedulerOptions::Execution::ScheduledOnly);
        }
        fields.vdd_session.reset();
      }
#endif
#ifdef SUNSHINE_TESTS
      if (mode == stream_mode_e::secondary && DD_DATA.test_active_secondary_vdd_key == map_key) {
        DD_DATA.test_active_secondary_vdd_key.clear();
      }
      if (fields.test_vdd_handle) {
        const auto test_handle = fields.test_vdd_handle;
        const auto test_teardown = DD_DATA.test_dynamic_vdd_hooks.teardown;
        const bool has_recovery = !allow_with_secondary_recovery && DD_DATA.secondary_recovery_state && DD_DATA.secondary_recovery_state->has_recovery();
        bool safe_to_remove = !has_recovery;
        if (DD_DATA.sm_instance) {
          const auto devices = DD_DATA.sm_instance->execute([](auto &settings_iface) {
            return settings_iface.enumAvailableDevices();
          });
          safe_to_remove = can_safely_remove_virtual_display(devices, real_device_id, has_recovery);
        }
        if (DD_DATA.test_dynamic_vdd_hooks.is_device_still_active && !DD_DATA.test_dynamic_vdd_hooks.is_device_still_active(real_device_id)) {
          safe_to_remove = true;
        }
        if (safe_to_remove) {
          lock.unlock();
          if (test_teardown) {
            test_teardown(real_device_id, test_handle);
          }
          lock.lock();
        } else {
          DD_DATA.deferred_vdd_removal_state->set([test_teardown, real_device_id, test_handle] {
            if (test_teardown) {
              test_teardown(real_device_id, test_handle);
            }
          });
          revert_configuration_unlocked(revert_option_e::try_indefinitely, std::nullopt, fields.restore_windows_virtual_display_hdr, SchedulerOptions::Execution::ScheduledOnly);
        }
        fields.test_vdd_handle.reset();
      }
#endif
      fields.restore_layout = false;
      fields.destroy_sidelantern_vdd = false;
      fields.is_virtual = false;
      fields.is_sidelantern_vdd = false;
      fields.restore_windows_virtual_display_hdr.reset();
      fields.restore_hdr_before_revert = false;
    }

    /**
     * @brief Restore layout, mode, resolution, and HDR state for a failed or cancelled non-dynamic claim.
     * @note The caller must hold `DD_DATA.mutex`.
     * @param fields Ownership fields accumulated during preparation or promotion; cleared after rollback.
     * @param flush_immediately When true, run one synchronous `flush_pending_revert_unlocked(true)` attempt
     *        after merging pending virtual restores (used on deferred post-`execute()` cancellation).
     */
    void rollback_non_dynamic_secondary_fields_unlocked(
      secondary_claim_fields_t &fields,
      const bool flush_immediately
    ) {
      if (!fields.restore_layout &&
          !fields.remember_resolution &&
          !fields.restore_windows_virtual_display_mode &&
          !fields.restore_windows_virtual_display_hdr) {
        fields.is_virtual = false;
        fields.restore_hdr_before_revert = false;
        return;
      }

      if (fields.restore_layout) {
        std::optional<windows_virtual_hdr_restore_t> post_revert_hdr_restore;
        if (fields.restore_windows_virtual_display_hdr) {
          if (fields.restore_hdr_before_revert) {
            restore_virtual_hdr_state(*fields.restore_windows_virtual_display_hdr, DD_DATA.get_virtual_hdr_state, DD_DATA.set_virtual_hdr_state);
          } else {
            post_revert_hdr_restore = fields.restore_windows_virtual_display_hdr;
          }
        }
        if (flush_immediately) {
          if (DD_DATA.pending_virtual_restores_state) {
            static_cast<void>(DD_DATA.pending_virtual_restores_state->merge(
              fields.restore_windows_virtual_display_mode,
              post_revert_hdr_restore,
              std::nullopt
            ));
          }
          flush_pending_revert_unlocked(true);
        } else {
          revert_configuration_unlocked(
            revert_option_e::try_indefinitely,
            fields.restore_windows_virtual_display_mode,
            post_revert_hdr_restore
          );
        }
      } else {
        if (fields.remember_resolution) {
          remember_virtual_resolution_unlocked();
        }
        if (fields.restore_windows_virtual_display_mode && (DD_DATA.apply_virtual_mode || DD_DATA.apply_virtual_resolution)) {
          const auto &restore = *fields.restore_windows_virtual_display_mode;
          const bool ok = DD_DATA.apply_virtual_mode ?
                            DD_DATA.apply_virtual_mode(restore.device_id, restore.resolution, restore.refresh_rate) :
                            DD_DATA.apply_virtual_resolution(restore.device_id, restore.resolution);
          if (!ok) {
            BOOST_LOG(warning) << "Could not restore Windows virtual display mode to "
                               << restore.resolution.m_width << 'x' << restore.resolution.m_height
                               << (restore.refresh_rate ? std::format("@{}Hz", *restore.refresh_rate) : std::string {}) << '.';
          }
        }
        if (fields.restore_windows_virtual_display_hdr) {
          restore_virtual_hdr_state(*fields.restore_windows_virtual_display_hdr, DD_DATA.get_virtual_hdr_state, DD_DATA.set_virtual_hdr_state);
        }
      }

      fields.restore_layout = false;
      fields.remember_resolution = false;
      fields.is_virtual = false;
      fields.restore_windows_virtual_display_hdr.reset();
      fields.restore_windows_virtual_display_mode.reset();
      fields.restore_hdr_before_revert = false;
    }

    /**
     * @brief Single source of truth for attaching, configuring, verifying, and rolling back
     *        Windows dynamic SideLanternVDD and legacy MttVDD/physical stream displays.
     *
     * Used by both immediate `prepare_stream_display()` and the deferred lock-screen unlock watcher.
     *
     * @note @p lock must own `DD_DATA.mutex` on entry and will own `DD_DATA.mutex` on return.
     * @param lock Caller-owned unique lock over `DD_DATA.mutex`.
     * @param mode Requested stream mode (`extend` or `secondary`).
     * @param target Selected display target.
     * @param requested_mode Client-requested resolution, refresh rate, HDR, and client identity.
     * @param sync_resolution Whether virtual display resolution syncing is enabled.
     * @param fields Output ownership fields committed on `ok` (cleaned up on failure/cancel).
     * @param is_cancelled Optional cancellation predicate checked before every side-effecting step.
     * @return Promotion result distinguishing `ok`, `transient_unavailable`, `cancelled`, and `failed`.
     */
    secondary_promote_result_e promote_secondary_display_unlocked(
      std::unique_lock<std::mutex> &lock,
      const stream_mode_e mode,
      const stream_display_t &target,
      const std::optional<stream_request_mode_t> &requested_mode,
      const bool sync_resolution,
      secondary_claim_fields_t &fields,
      const std::function<bool()> &is_cancelled = {}
    ) {
      if (!DD_DATA.sm_instance) {
        return secondary_promote_result_e::failed;
      }
      const auto check_cancelled = [&] {
        return is_cancelled && is_cancelled();
      };
      if (check_cancelled()) {
        return secondary_promote_result_e::cancelled;
      }

#ifdef SUNSHINE_TESTS
      const bool use_test_dynamic_vdd = parse_dynamic_vdd_key(target.device_id).has_value() && static_cast<bool>(DD_DATA.test_dynamic_vdd_hooks.attach);
#else
      constexpr bool use_test_dynamic_vdd = false;
#endif
      const bool use_dynamic_vdd =
#ifdef _WIN32
        parse_dynamic_vdd_key(target.device_id).has_value() || use_test_dynamic_vdd;
#else
        use_test_dynamic_vdd;
#endif

      if (use_dynamic_vdd) {
        const auto parsed_vdd_key = parse_dynamic_vdd_key(target.device_id);
        if (mode != stream_mode_e::extend && mode != stream_mode_e::secondary) {
          return secondary_promote_result_e::failed;
        }

        const auto pre_arrival_devices = DD_DATA.sm_instance->execute([](auto &settings_iface) {
          return settings_iface.enumAvailableDevices();
        });

        int req_w = 0;
        int req_h = 0;
        int req_fps = 0;
        if (sync_resolution && requested_mode && requested_mode->width > 0 && requested_mode->height > 0) {
          req_w = requested_mode->width;
          req_h = requested_mode->height;
          req_fps = requested_mode->fps;
        } else if (!DD_DATA.virtual_resolution_file.empty()) {
          if (const auto preferred = load_virtual_resolution(DD_DATA.virtual_resolution_file, target.device_id)) {
            req_w = static_cast<int>(preferred->m_width);
            req_h = static_cast<int>(preferred->m_height);
            req_fps = (requested_mode && requested_mode->fps > 0) ? requested_mode->fps : 60;
          }
        }
        const auto norm_mode = normalize_dynamic_vdd_mode(req_w, req_h, req_fps);
        const Resolution target_res {norm_mode.width, norm_mode.height};
        const unsigned int target_hz = std::max(1U, (norm_mode.refresh_mhz + 500U) / 1000U);
        const std::optional<bool> requested_hdr = requested_mode ? requested_mode->enable_hdr : std::nullopt;
        const std::string_view client_id = !parsed_vdd_key->empty() ?
                                             std::string_view {*parsed_vdd_key} :
                                             (requested_mode ? std::string_view {requested_mode->client_id} : std::string_view {});
#if defined(_WIN32) || defined(SUNSHINE_TESTS)
        const std::string_view client_name = requested_mode ? std::string_view {requested_mode->client_name} : std::string_view {};
#endif
        const std::string map_key = normalize_vdd_map_key(client_id);

        if (check_cancelled()) {
          return secondary_promote_result_e::cancelled;
        }

        std::string real_device_id;
        std::string attached_display_name;
#ifdef SUNSHINE_TESTS
        if (use_test_dynamic_vdd) {
          const auto attach_fn = DD_DATA.test_dynamic_vdd_hooks.attach;
          const std::string client_id_copy {client_id};
          const std::string client_name_copy {client_name};
          lock.unlock();
          const auto attached = attach_fn ? attach_fn(norm_mode, client_id_copy, client_name_copy) : std::nullopt;
          lock.lock();
          if (!attached || attached->device_id.empty()) {
            return secondary_promote_result_e::failed;
          }
          real_device_id = attached->device_id;
          attached_display_name = attached->display_name;
          fields.test_vdd_handle = attached->handle;
        } else
#endif
        {
#ifdef _WIN32
          auto attached_vdd = attach_sidelantern_vdd_unlocked(lock, norm_mode, client_id, client_name, true);
          if (!attached_vdd) {
            return secondary_promote_result_e::failed;
          }
          real_device_id = attached_vdd->device_id;
          attached_display_name = attached_vdd->display_name;
          fields.vdd_session = attached_vdd;
#else
          return secondary_promote_result_e::failed;
#endif
        }

        fields.virtual_instance_key = map_key;
        fields.device_id = real_device_id;
        fields.display_name = attached_display_name;
        fields.is_virtual = true;
        fields.is_sidelantern_vdd = true;
        fields.destroy_sidelantern_vdd = true;
        if (mode == stream_mode_e::secondary) {
#ifdef SUNSHINE_TESTS
          if (use_test_dynamic_vdd) {
            DD_DATA.test_active_secondary_vdd_key = map_key;
          } else
#endif
          {
#ifdef _WIN32
            DD_DATA.active_secondary_vdd_key = map_key;
#endif
          }
        }

        const bool extend_while_secondary = mode == stream_mode_e::extend && is_secondary_display_claimed();
        // Cancel immediately after attach returns without touching topology or recovery state.
        if (check_cancelled()) {
          rollback_dynamic_vdd_unlocked(lock, mode, map_key, real_device_id, extend_while_secondary, false, {}, fields);
          return secondary_promote_result_e::cancelled;
        }
        if (!DD_DATA.sm_instance) {
          rollback_dynamic_vdd_unlocked(lock, mode, map_key, real_device_id, extend_while_secondary, false, {}, fields);
          return secondary_promote_result_e::failed;
        }

        StringSet sibling_vdd_ids;
#ifdef _WIN32
        sibling_vdd_ids = active_sibling_sidelantern_vdd_ids_unlocked(map_key);
#endif
#ifdef SUNSHINE_TESTS
        if (DD_DATA.test_dynamic_vdd_hooks.sibling_ids) {
          const auto extra = DD_DATA.test_dynamic_vdd_hooks.sibling_ids();
          sibling_vdd_ids.insert(extra.begin(), extra.end());
        }
#endif

        bool created_recovery_snapshot = false;
        std::string saved_original_primary_id;
        bool cancelled_during_exec = false;
        auto last_apply_result = SettingsManagerInterface::ApplyResult::Ok;

        const bool applied = DD_DATA.sm_instance->execute([&](auto &settings_iface, auto &stop_token) {
          if (check_cancelled()) {
            cancelled_during_exec = true;
            return false;
          }
          const auto post_arrival_devices = settings_iface.enumAvailableDevices();
          const bool needs_activation = !is_device_active(post_arrival_devices, real_device_id);
          const bool has_disallowed_active = std::ranges::any_of(post_arrival_devices, [&](const auto &device) {
            return device.m_info.has_value() &&
                   device.m_device_id != real_device_id &&
                   !sibling_vdd_ids.contains(device.m_device_id);
          });
          const bool sole_already = mode == stream_mode_e::secondary &&
                                    !needs_activation &&
                                    !has_disallowed_active;

          SingleDisplayConfiguration config;
          config.m_device_id = real_device_id;
          using enum SingleDisplayConfiguration::DevicePreparation;
          config.m_device_prep = mode == stream_mode_e::secondary ? EnsureOnlyDisplay : EnsureActive;

          const auto apply_stream_topology = [&](const std::optional<Resolution> &hint_res) {
            struct clear_hint_guard_t {
              const set_pending_single_display_mode_fn_t &setter;
              bool active {false};
              ~clear_hint_guard_t() {
                if (active && setter) {
                  setter(std::nullopt);
                }
              }
            } clear_hint_guard {DD_DATA.set_pending_single_display_mode};

            const auto apply_single = [&] {
              if (mode == stream_mode_e::secondary && hint_res && DD_DATA.set_pending_single_display_mode) {
                DD_DATA.set_pending_single_display_mode(std::pair {real_device_id, *hint_res});
                clear_hint_guard.active = true;
              }
              last_apply_result = apply_settings_timed(settings_iface, config, "applySettings(sidelantern_vdd)");
              return last_apply_result == SettingsManagerInterface::ApplyResult::Ok;
            };
            if (mode == stream_mode_e::secondary) {
              return apply_secondary_topology_preserving_siblings(
                real_device_id,
                sibling_vdd_ids,
                DD_DATA.try_restore_supplied_topology,
                apply_single
              );
            }
            return apply_single();
          };

          const std::optional<Resolution> hint_res = mode == stream_mode_e::secondary ? std::optional {target_res} : std::nullopt;
          if (check_cancelled()) {
            cancelled_during_exec = true;
            return false;
          }
          if (mode == stream_mode_e::secondary && DD_DATA.secondary_recovery_state && !DD_DATA.secondary_recovery_state->has_recovery()) {
            const auto filter_physical = [&](const EnumeratedDeviceList &src) {
              EnumeratedDeviceList physical_only;
              for (const auto &device : src) {
                if (device.m_info && !device.m_device_id.empty() &&
                    device.m_device_id != real_device_id &&
                    !sibling_vdd_ids.contains(device.m_device_id)) {
                  physical_only.push_back(device);
                }
              }
              return physical_only;
            };
            auto physical_snapshot = filter_physical(pre_arrival_devices);
            if (!std::ranges::any_of(physical_snapshot, [](const auto &device) {
                  return device.m_info && device.m_info->m_primary;
                })) {
              physical_snapshot = filter_physical(post_arrival_devices);
            }
            const auto primary_it = std::ranges::find_if(physical_snapshot, [](const auto &device) {
              return device.m_info && device.m_info->m_primary;
            });
            if (primary_it != physical_snapshot.end()) {
              auto original_topology = build_topology_from_devices(physical_snapshot);
              if (!original_topology.empty()) {
                saved_original_primary_id = primary_it->m_device_id;
                DD_DATA.secondary_recovery_state->store(secondary_display_recovery_t {
                  .original_topology = std::move(original_topology),
                  .original_primary_device_id = saved_original_primary_id,
                  .virtual_device_id = real_device_id,
                });
                created_recovery_snapshot = true;
              }
            }
          }

          if (needs_activation || mode == stream_mode_e::secondary) {
            if (!extend_while_secondary) {
              stop_token.requestStop();
              DD_DATA.immediate_revert_active = false;
#ifdef _WIN32
              if (DD_DATA.active_sidelantern_vdds.size() <= 1) {
                DD_DATA.pending_virtual_restores_state->clear();
              }
#else
              DD_DATA.pending_virtual_restores_state->clear();
#endif
              fields.restore_layout = true;
            }
            if (!sole_already && !apply_stream_topology(hint_res)) {
              return false;
            }
          }

          auto devices = settings_iface.enumAvailableDevices();
          const auto current_mode = active_mode(devices, real_device_id);
          const virtual_display_mode_t desired_mode {target_res.m_width, target_res.m_height, target_hz};
          if (!current_mode || !virtual_display_modes_match(desired_mode, *current_mode)) {
            if (!apply_direct_virtual_mode(settings_iface, config, real_device_id, target_res, target_hz)) {
              BOOST_LOG(warning) << "SideLanternVDD could not apply exact mode " << target_res.m_width << 'x'
                                 << target_res.m_height << '@' << target_hz << "Hz; continuing with driver-selected mode.";
            }
            devices = settings_iface.enumAvailableDevices();
          }

          if (requested_hdr) {
            const HdrState target_hdr = *requested_hdr ? HdrState::Enabled : HdrState::Disabled;
            for (int hdr_attempt = 0; hdr_attempt < 3; ++hdr_attempt) {
              const auto current_hdr = (DD_DATA.get_virtual_hdr_state ? DD_DATA.get_virtual_hdr_state(real_device_id) : std::nullopt).or_else([&] {
                return active_hdr_state(devices, real_device_id);
              });
              const bool hdr_toggled = apply_virtual_hdr_for_stream(real_device_id, *requested_hdr, current_hdr, fields.restore_windows_virtual_display_hdr);
              fields.restore_hdr_before_revert = fields.restore_windows_virtual_display_hdr.has_value();
              devices = settings_iface.enumAvailableDevices();
              if (!is_stream_topology_prepared(mode, post_arrival_devices, devices, real_device_id, sibling_vdd_ids)) {
                BOOST_LOG(info) << "SideLanternVDD topology bounced during HDR toggle (Win11 24H2 CCD bounce); re-applying topology and mode for "
                                << real_device_id << '.';
                if (!fields.restore_layout && !extend_while_secondary) {
                  stop_token.requestStop();
                  DD_DATA.immediate_revert_active = false;
#ifdef _WIN32
                  if (DD_DATA.active_sidelantern_vdds.size() <= 1) {
                    DD_DATA.pending_virtual_restores_state->clear();
                  }
#else
                  DD_DATA.pending_virtual_restores_state->clear();
#endif
                  fields.restore_layout = true;
                }
                if (!apply_stream_topology(hint_res)) {
                  return false;
                }
                static_cast<void>(apply_direct_virtual_mode(settings_iface, config, real_device_id, target_res, target_hz));
                devices = settings_iface.enumAvailableDevices();
              }
              const auto verified_hdr = (DD_DATA.get_virtual_hdr_state ? DD_DATA.get_virtual_hdr_state(real_device_id) : std::nullopt).or_else([&] {
                return active_hdr_state(devices, real_device_id);
              });
              if (!verified_hdr || *verified_hdr == target_hdr) {
                break;
              }
              if (!hdr_toggled && hdr_attempt == 0) {
                break;
              }
              if (hdr_attempt + 1 < 3) {
                std::this_thread::sleep_for(std::chrono::milliseconds {50});
              }
            }
          }

          if (!is_stream_topology_prepared(mode, post_arrival_devices, devices, real_device_id, sibling_vdd_ids)) {
            BOOST_LOG(error) << "SideLanternVDD failed post-configuration topology check for " << real_device_id << '.';
            return false;
          }
          const auto mapped_name = settings_iface.getDisplayName(real_device_id);
          if (!mapped_name.empty()) {
            fields.display_name = mapped_name;
#ifdef _WIN32
            if (fields.vdd_session) {
              fields.vdd_session->display_name = mapped_name;
            }
#endif
          }
          return true;
        });

        if (!applied) {
          rollback_dynamic_vdd_unlocked(lock, mode, map_key, real_device_id, extend_while_secondary, created_recovery_snapshot, saved_original_primary_id, fields);
          if (cancelled_during_exec || check_cancelled()) {
            return secondary_promote_result_e::cancelled;
          }
          if (last_apply_result == SettingsManagerInterface::ApplyResult::ApiTemporarilyUnavailable) {
            return secondary_promote_result_e::transient_unavailable;
          }
          return secondary_promote_result_e::failed;
        }
        return secondary_promote_result_e::ok;
      }

      bool cancelled_during_exec = false;
      auto last_apply_result = SettingsManagerInterface::ApplyResult::Ok;
      const bool applied = DD_DATA.sm_instance->execute([&](auto &settings_iface, auto &stop_token) {
        if (check_cancelled()) {
          cancelled_during_exec = true;
          return false;
        }
        const auto before = settings_iface.enumAvailableDevices();
        StringSet check_virtual_targets;
        if (target.is_mttvdd) {
          check_virtual_targets.insert(target.device_id);
        }
#ifdef _WIN32
        if (mode == stream_mode_e::secondary) {
          const auto detected = enumerate_mttvdd_targets();
          check_virtual_targets.insert(detected.begin(), detected.end());
        }
#endif
        const bool has_existing_recovery = DD_DATA.secondary_recovery_state && DD_DATA.secondary_recovery_state->has_recovery();
        const auto current = select_stream_display(mode, before, target.device_id, check_virtual_targets, has_existing_recovery);
        if (!current.reason.empty()) {
          return false;
        }
        const bool virtual_resolution_enabled = target.is_mttvdd && !DD_DATA.virtual_resolution_file.empty();
        const auto requested_res = target.is_mttvdd ? normalized_requested_resolution(requested_mode) : std::nullopt;
        const auto requested_hdr = (target.is_mttvdd && requested_mode) ? requested_mode->enable_hdr : std::nullopt;
        const bool auto_match_virtual = sync_resolution && target.is_mttvdd && requested_res.has_value();
        fields.is_virtual = target.is_mttvdd;
        fields.virtual_display_was_active = target.is_mttvdd && !current.needs_activation;
        const auto track_resolution = [&](const EnumeratedDeviceList &devices, const std::optional<Resolution> &override_initial = std::nullopt) {
          if (virtual_resolution_enabled) {
            if (const auto resolution = override_initial.or_else([&] {
                  return active_resolution(devices, target.device_id);
                })) {
              DD_DATA.virtual_resolution = virtual_resolution_observation_t {target.device_id, *resolution};
              fields.remember_resolution = true;
            }
          }
        };

        SingleDisplayConfiguration config;
        config.m_device_id = target.device_id;
        using enum SingleDisplayConfiguration::DevicePreparation;
        config.m_device_prep = mode == stream_mode_e::secondary ? EnsureOnlyDisplay : EnsureActive;

        const auto apply_stream_topology = [&](const std::optional<Resolution> &hint_res) {
          struct clear_hint_guard_t {
            const set_pending_single_display_mode_fn_t &setter;
            bool active {false};
            ~clear_hint_guard_t() {
              if (active && setter) {
                setter(std::nullopt);
              }
            }
          } clear_hint_guard {DD_DATA.set_pending_single_display_mode};

          if (mode == stream_mode_e::secondary && hint_res && DD_DATA.set_pending_single_display_mode) {
            DD_DATA.set_pending_single_display_mode(std::pair {target.device_id, *hint_res});
            clear_hint_guard.active = true;
          }
          last_apply_result = apply_settings_timed(settings_iface, config, "applySettings(stream)");
          return last_apply_result == SettingsManagerInterface::ApplyResult::Ok;
        };

        if (mode == stream_mode_e::extend && !current.needs_activation) {
          const auto original_mode = active_mode(before, target.device_id);
          const EnumeratedDeviceList *mode_devices = &before;
          EnumeratedDeviceList post_hdr_devices;
          bool topology_reapplied = false;
          if (requested_hdr) {
            const auto previous_hdr = (DD_DATA.get_virtual_hdr_state ? DD_DATA.get_virtual_hdr_state(target.device_id) : std::nullopt).or_else([&] {
              return active_hdr_state(before, target.device_id);
            });
            if (apply_virtual_hdr_for_stream(target.device_id, *requested_hdr, previous_hdr, fields.restore_windows_virtual_display_hdr)) {
              post_hdr_devices = settings_iface.enumAvailableDevices();
              if (!is_stream_topology_prepared(mode, before, post_hdr_devices, target.device_id)) {
                BOOST_LOG(info) << "Stream display topology was reverted after virtual display HDR toggle; re-applying stream topology for "
                                << target.device_id << ".";
                stop_token.requestStop();
                DD_DATA.immediate_revert_active = false;
                DD_DATA.pending_virtual_restores_state->clear();
                fields.restore_layout = true;
                fields.restore_hdr_before_revert = true;
                if (!apply_stream_topology(std::nullopt)) {
                  return false;
                }
                topology_reapplied = true;
                post_hdr_devices = settings_iface.enumAvailableDevices();
                if (!is_stream_topology_prepared(mode, before, post_hdr_devices, target.device_id)) {
                  return false;
                }
              }
              mode_devices = &post_hdr_devices;
            }
          }
          if (auto_match_virtual) {
            std::optional<virtual_display_mode_t> live_current;
            const auto chosen = resolve_requested_virtual_mode(target.device_id, *requested_mode, live_current);
            const auto current_mode = live_current.or_else([&] {
              return active_mode(*mode_devices, target.device_id);
            });
            const auto restore_mode = topology_reapplied && original_mode ? original_mode : current_mode;
            if (chosen && (!current_mode || !virtual_display_modes_match(*chosen, *current_mode))) {
              const Resolution target_res {chosen->width, chosen->height};
              const auto target_fps = chosen->refresh_rate > 1 ? std::optional {chosen->refresh_rate} : std::nullopt;
              if (apply_direct_virtual_mode(settings_iface, config, target.device_id, target_res, target_fps)) {
                if (restore_mode) {
                  fields.restore_windows_virtual_display_mode = make_windows_restore(target.device_id, *restore_mode);
                }
              } else {
                BOOST_LOG(warning) << "Could not resize active virtual display to " << target_res.m_width << "x" << target_res.m_height
                                   << (target_fps ? std::format("@{}Hz", *target_fps) : std::string {})
                                   << "; keeping existing mode.";
              }
            }
          } else {
            track_resolution(*mode_devices);
          }
          fields.display_name = settings_iface.getDisplayName(target.device_id);
          return true;
        }

        if (check_cancelled()) {
          cancelled_during_exec = true;
          return false;
        }
        stop_token.requestStop();
        DD_DATA.immediate_revert_active = false;
        DD_DATA.pending_virtual_restores_state->clear();
        fields.restore_layout = true;

        if (mode == stream_mode_e::secondary && current.already_sole) {
          // Never overwrite an existing recovery snapshot with [[V]]; if none exists on disk yet,
          // synthesize one from inactive non-virtual display(s) so exiting restores the physical monitor.
          if (DD_DATA.secondary_recovery_state && !DD_DATA.secondary_recovery_state->has_recovery()) {
            if (auto synthesized = synthesize_secondary_recovery(before, target.device_id, check_virtual_targets)) {
              BOOST_LOG(info) << "Synthesized secondary display recovery snapshot for already-sole virtual display "
                              << target.device_id << " -> primary " << synthesized->original_primary_device_id << '.';
              DD_DATA.secondary_recovery_state->store(std::move(*synthesized));
            }
          }
          const auto original_mode = active_mode(before, target.device_id);
          const EnumeratedDeviceList *mode_devices = &before;
          EnumeratedDeviceList post_hdr_devices;
          bool topology_reapplied = false;
          if (requested_hdr) {
            const auto previous_hdr = (DD_DATA.get_virtual_hdr_state ? DD_DATA.get_virtual_hdr_state(target.device_id) : std::nullopt).or_else([&] {
              return active_hdr_state(before, target.device_id);
            });
            const bool hdr_toggled = apply_virtual_hdr_for_stream(target.device_id, *requested_hdr, previous_hdr, fields.restore_windows_virtual_display_hdr);
            if (fields.restore_windows_virtual_display_hdr.has_value() && DD_DATA.secondary_recovery_state) {
              if (const auto recovery = DD_DATA.secondary_recovery_state->get()) {
                const bool virtual_in_recovery = std::ranges::any_of(recovery->original_topology, [&](const auto &group) {
                  return std::ranges::find(group, target.device_id) != group.end();
                });
                fields.restore_hdr_before_revert = !virtual_in_recovery;
              }
            }
            if (hdr_toggled) {
              post_hdr_devices = settings_iface.enumAvailableDevices();
              if (!is_stream_topology_prepared(mode, before, post_hdr_devices, target.device_id)) {
                BOOST_LOG(info) << "Stream display topology was reverted after virtual display HDR toggle; re-applying stream topology for "
                                << target.device_id << ".";
                std::optional<Resolution> recovery_hint;
                if (auto_match_virtual) {
                  std::optional<virtual_display_mode_t> pre_live_current;
                  const auto pre_chosen = resolve_requested_virtual_mode(target.device_id, *requested_mode, pre_live_current);
                  recovery_hint = pre_chosen ? std::optional {Resolution {pre_chosen->width, pre_chosen->height}} : requested_res;
                }
                if (!apply_stream_topology(recovery_hint)) {
                  return false;
                }
                topology_reapplied = true;
                post_hdr_devices = settings_iface.enumAvailableDevices();
                if (!is_stream_topology_prepared(mode, before, post_hdr_devices, target.device_id)) {
                  return false;
                }
              }
              mode_devices = &post_hdr_devices;
            }
          }
          if (auto_match_virtual) {
            std::optional<virtual_display_mode_t> live_current;
            const auto chosen = resolve_requested_virtual_mode(target.device_id, *requested_mode, live_current);
            const auto current_mode = live_current.or_else([&] {
              return active_mode(*mode_devices, target.device_id);
            });
            const auto restore_mode = topology_reapplied && original_mode ? original_mode : current_mode;
            if (chosen && (!current_mode || !virtual_display_modes_match(*chosen, *current_mode))) {
              const Resolution target_res {chosen->width, chosen->height};
              const auto target_fps = chosen->refresh_rate > 1 ? std::optional {chosen->refresh_rate} : std::nullopt;
              if (apply_direct_virtual_mode(settings_iface, config, target.device_id, target_res, target_fps) && restore_mode) {
                fields.restore_windows_virtual_display_mode = make_windows_restore(target.device_id, *restore_mode);
              }
            }
          }
          fields.display_name = settings_iface.getDisplayName(target.device_id);
          return true;
        }

        bool created_recovery_snapshot = false;
        std::string saved_original_primary_id;
        if (mode == stream_mode_e::secondary && DD_DATA.secondary_recovery_state && !DD_DATA.secondary_recovery_state->has_recovery()) {
          const auto primary_it = std::ranges::find_if(before, [](const auto &device) {
            return device.m_info && !device.m_device_id.empty() && device.m_info->m_primary;
          });
          if (primary_it != before.end()) {
            topology_groups_t original_topology;
            if (DD_DATA.get_current_topology) {
              original_topology = DD_DATA.get_current_topology();
            }
            if (original_topology.empty()) {
              original_topology = build_topology_from_devices(before);
            }
            if (!original_topology.empty()) {
              saved_original_primary_id = primary_it->m_device_id;
              DD_DATA.secondary_recovery_state->store(secondary_display_recovery_t {
                .original_topology = std::move(original_topology),
                .original_primary_device_id = saved_original_primary_id,
                .virtual_device_id = target.device_id,
              });
              created_recovery_snapshot = true;
            }
          }
        }

        std::optional<HdrState> previous_hdr;
        if (requested_hdr && !current.needs_activation) {
          previous_hdr = (DD_DATA.get_virtual_hdr_state ? DD_DATA.get_virtual_hdr_state(target.device_id) : std::nullopt).or_else([&] {
            return active_hdr_state(before, target.device_id);
          });
        }

        std::optional<virtual_display_mode_t> previous_active_mode;
        std::optional<Resolution> hint_resolution;
        std::optional<Resolution> saved_preferred;
        if (auto_match_virtual) {
          if (!current.needs_activation) {
            std::optional<virtual_display_mode_t> pre_live_current;
            const auto pre_chosen = resolve_requested_virtual_mode(target.device_id, *requested_mode, pre_live_current);
            previous_active_mode = pre_live_current.or_else([&] {
              return active_mode(before, target.device_id);
            });
            if (pre_chosen) {
              hint_resolution = Resolution {pre_chosen->width, pre_chosen->height};
            } else {
              hint_resolution = requested_res;
            }
          } else {
            hint_resolution = requested_res;
            if (virtual_resolution_enabled) {
              saved_preferred = load_virtual_resolution(DD_DATA.virtual_resolution_file, target.device_id);
            }
          }
        } else if (virtual_resolution_enabled) {
          saved_preferred = active_resolution(before, target.device_id);
          if (!saved_preferred) {
            saved_preferred = load_virtual_resolution(DD_DATA.virtual_resolution_file, target.device_id);
          }
          hint_resolution = saved_preferred;
        }

        const auto cleanup_recovery_if_primary_active = [&] {
          if (created_recovery_snapshot && DD_DATA.secondary_recovery_state &&
              is_device_active_and_primary(settings_iface.enumAvailableDevices(), saved_original_primary_id)) {
            DD_DATA.secondary_recovery_state->clear();
          }
        };

        if (!apply_stream_topology(hint_resolution)) {
          cleanup_recovery_if_primary_active();
          return false;
        }

        auto devices = settings_iface.enumAvailableDevices();
        if (requested_hdr) {
          const auto post_previous_hdr = previous_hdr.or_else([&] {
            return active_hdr_state(devices, target.device_id);
          });
          const bool hdr_toggled = apply_virtual_hdr_for_stream(target.device_id, *requested_hdr, post_previous_hdr, fields.restore_windows_virtual_display_hdr);
          fields.restore_hdr_before_revert = current.needs_activation && fields.restore_windows_virtual_display_hdr.has_value();
          if (hdr_toggled) {
            devices = settings_iface.enumAvailableDevices();
            if (!is_stream_topology_prepared(mode, before, devices, target.device_id)) {
              BOOST_LOG(info) << "Stream display topology was reverted after virtual display HDR toggle; re-applying stream topology for "
                              << target.device_id << ".";
              if (!apply_stream_topology(hint_resolution)) {
                cleanup_recovery_if_primary_active();
                return false;
              }
              devices = settings_iface.enumAvailableDevices();
            }
          }
        }

        std::optional<Resolution> applied_resolution;
        if (auto_match_virtual) {
          std::optional<virtual_display_mode_t> live_current;
          const auto chosen = resolve_requested_virtual_mode(target.device_id, *requested_mode, live_current);
          const auto post_mode = live_current.or_else([&] {
            return active_mode(devices, target.device_id);
          });
          if (chosen) {
            const Resolution target_res {chosen->width, chosen->height};
            const auto target_fps = chosen->refresh_rate > 1 ? std::optional {chosen->refresh_rate} : std::nullopt;
            if (!post_mode || !virtual_display_modes_match(*chosen, *post_mode)) {
              if (apply_direct_virtual_mode(settings_iface, config, target.device_id, target_res, target_fps)) {
                applied_resolution = target_res;
              } else {
                BOOST_LOG(warning) << "Virtual desktop mode " << target_res.m_width << "x" << target_res.m_height
                                   << (target_fps ? std::format("@{}Hz", *target_fps) : std::string {})
                                   << " is unavailable. Continuing with the Windows-selected mode.";
              }
              devices = settings_iface.enumAvailableDevices();
            } else {
              applied_resolution = target_res;
            }
          } else if (current.needs_activation && saved_preferred && saved_preferred != active_resolution(devices, target.device_id)) {
            if (apply_direct_virtual_mode(settings_iface, config, target.device_id, *saved_preferred, std::nullopt)) {
              applied_resolution = saved_preferred;
            } else {
              BOOST_LOG(warning) << "Virtual desktop resolution is unavailable. Continuing with the Windows-selected mode.";
            }
            devices = settings_iface.enumAvailableDevices();
          }
          if (!current.needs_activation && previous_active_mode) {
            fields.restore_windows_virtual_display_mode = make_windows_restore(target.device_id, *previous_active_mode);
          }
        } else if (saved_preferred && saved_preferred != active_resolution(devices, target.device_id)) {
          // Apply the virtual display's desktop resolution directly so SettingsManager does not record
          // Windows' fallback mode (e.g. 1366x768) as an original mode to revert to when the stream ends.
          if (apply_direct_virtual_mode(settings_iface, config, target.device_id, *saved_preferred, std::nullopt)) {
            applied_resolution = saved_preferred;
          } else {
            BOOST_LOG(warning) << "Virtual desktop resolution is unavailable. Continuing with the Windows-selected mode.";
          }
          devices = settings_iface.enumAvailableDevices();
        }
        if (!is_stream_topology_prepared(mode, before, devices, target.device_id)) {
          cleanup_recovery_if_primary_active();
          return false;
        }
        // Do not overwrite virtual_display_resolutions.json when auto-adapting an already-active MttVDD.
        if (!(auto_match_virtual && !current.needs_activation)) {
          track_resolution(devices, applied_resolution);
        }
        fields.display_name = settings_iface.getDisplayName(target.device_id);
        return true;
      });

      if (!applied) {
        rollback_non_dynamic_secondary_fields_unlocked(fields, false);
        if (cancelled_during_exec || check_cancelled()) {
          return secondary_promote_result_e::cancelled;
        }
        if (last_apply_result == SettingsManagerInterface::ApplyResult::ApiTemporarilyUnavailable) {
          return secondary_promote_result_e::transient_unavailable;
        }
        return secondary_promote_result_e::failed;
      }
      return secondary_promote_result_e::ok;
    }

    /**
     * @brief Copy ownership fields produced by `promote_secondary_display_unlocked()` onto a claim.
     * @param claim Destination claim.
     * @param fields Committed ownership fields.
     */
    void apply_secondary_fields_to_claim(stream_display_claim_t &claim, secondary_claim_fields_t &fields) {
      if (!fields.device_id.empty()) {
        claim.device_id = fields.device_id;
      }
      claim.virtual_instance_key = std::move(fields.virtual_instance_key);
      claim.is_virtual = fields.is_virtual;
      claim.virtual_display_was_active = fields.virtual_display_was_active;
      claim.restore_layout = fields.restore_layout;
      claim.remember_resolution = fields.remember_resolution;
      claim.is_sidelantern_vdd = fields.is_sidelantern_vdd;
      claim.destroy_sidelantern_vdd = fields.destroy_sidelantern_vdd;
      claim.restore_hdr_before_revert = fields.restore_hdr_before_revert;
      claim.restore_windows_virtual_display_mode = std::move(fields.restore_windows_virtual_display_mode);
      claim.restore_windows_virtual_display_hdr = std::move(fields.restore_windows_virtual_display_hdr);
#ifdef _WIN32
      claim.vdd_session = std::move(fields.vdd_session);
#endif
#ifdef SUNSHINE_TESTS
      claim.test_vdd_handle = std::move(fields.test_vdd_handle);
#endif
    }

    /**
     * @brief Start the background unlock watcher for a deferred lock-screen `secondary` claim.
     * @note The caller must hold `DD_DATA.mutex`.
     * @param state Shared promotion state (never holds a strong ref to `stream_display_claim_t`).
     * @param watcher Watcher instance owned by the claim.
     */
    void start_deferred_secondary_watcher_unlocked(
      const std::shared_ptr<deferred_secondary_state_t> &state,
      const std::shared_ptr<deferred_secondary_watcher_t> &watcher
    ) {
      const auto timing = current_deferred_timing_unlocked();
      std::erase_if(DD_DATA.active_deferred_watchers, [](const auto &weak) {
        return weak.expired();
      });
      DD_DATA.active_deferred_watchers.push_back(watcher);
      watcher->start([state, timing](deferred_secondary_watcher_t &self) {
        std::optional<std::chrono::steady_clock::time_point> available_since;
        while (!self.is_cancelled()) {
          bool api_available = false;
          bool has_sm = false;
          is_api_access_available_fn_t check_api;
          {
            std::lock_guard lock {DD_DATA.mutex};
            if (DD_DATA.sm_instance) {
              has_sm = true;
              check_api = DD_DATA.is_api_access_available;
            }
          }
          if (!has_sm) {
            return;
          }
          // Probe display API availability strictly outside DD_DATA.mutex.
          api_available = check_api ? check_api() : true;
          if (!api_available) {
            available_since.reset();
            if (self.wait_or_stop(timing.poll_interval)) {
              return;
            }
            continue;
          }

          const auto now = std::chrono::steady_clock::now();
          if (!available_since) {
            available_since = now;
          }
          if (now - *available_since < timing.settle_duration) {
            if (self.wait_or_stop(timing.poll_interval)) {
              return;
            }
            continue;
          }

          secondary_claim_fields_t staged {};
          secondary_promote_result_e promo_result = secondary_promote_result_e::failed;
          std::string promoted_device_id;
          {
            std::unique_lock lock {DD_DATA.mutex};
            if (self.is_cancelled() || !DD_DATA.sm_instance) {
              return;
            }
            state->promotion_state.store(secondary_promotion_state_e::promoting, std::memory_order_release);
            promo_result = promote_secondary_display_unlocked(
              lock,
              stream_mode_e::secondary,
              state->target,
              state->requested_mode,
              state->sync_resolution,
              staged,
              [&self] {
                return self.is_cancelled();
              }
            );
            if (promo_result == secondary_promote_result_e::ok) {
              if (self.is_cancelled()) {
                // Cancelled between execute() return and commit: roll back without publishing promoted state.
                if (staged.is_sidelantern_vdd) {
                  if (!staged.device_id.empty()) {
                    rollback_dynamic_vdd_unlocked(
                      lock,
                      stream_mode_e::secondary,
                      staged.virtual_instance_key,
                      staged.device_id,
                      false,
                      false,
                      {},
                      staged
                    );
                  }
                } else {
                  rollback_non_dynamic_secondary_fields_unlocked(staged, true);
                }
                state->promotion_state.store(secondary_promotion_state_e::fallback_primary, std::memory_order_release);
                return;
              }
              promoted_device_id = staged.device_id;
              state->committed = std::move(staged);
              state->promotion_state.store(secondary_promotion_state_e::promoted, std::memory_order_release);
            } else if (promo_result == secondary_promote_result_e::transient_unavailable) {
              state->promotion_state.store(secondary_promotion_state_e::deferred_primary, std::memory_order_release);
            } else if (promo_result == secondary_promote_result_e::cancelled || promo_result == secondary_promote_result_e::failed) {
              state->promotion_state.store(secondary_promotion_state_e::fallback_primary, std::memory_order_release);
            }
          }

          if (promo_result == secondary_promote_result_e::ok) {
            BOOST_LOG(info) << "Deferred secondary display promoted after unlock for " << state->claim_key
                            << " -> " << promoted_device_id << '.';
            fire_capture_reinit_callbacks(state->claim_key);
            return;
          }
          if (promo_result == secondary_promote_result_e::cancelled) {
            return;
          }
          if (promo_result == secondary_promote_result_e::transient_unavailable) {
            BOOST_LOG(warning) << "Deferred secondary promotion hit ApiTemporarilyUnavailable for "
                               << state->claim_key << "; retrying after backoff.";
            available_since.reset();
            if (self.wait_or_stop(timing.retry_backoff)) {
              return;
            }
            continue;
          }
          BOOST_LOG(warning) << "Deferred secondary promotion failed permanently for "
                             << state->claim_key << "; remaining on physical primary.";
          return;
        }
      });
    }
  }  // namespace

  std::shared_ptr<platf::deinit_t> prepare_stream_display(
    stream_mode_e mode,
    const stream_display_t &target,
    std::optional<stream_request_mode_t> requested_mode
  ) {
    if (mode == stream_mode_e::primary) {
      flush_pending_revert();
    }
    if (!acquire_claim_slot(mode, target.device_id)) {
      return {};
    }
    auto claim = std::make_shared<stream_display_claim_t>();
    claim->claim_key = target.device_id;
    claim->device_id = target.device_id;
    claim->stream_mode = mode;
    if (mode == stream_mode_e::primary) {
      std::lock_guard lock {DD_DATA.mutex};
      DD_DATA.active_stream_claims[claim->claim_key] = claim;
      return claim;
    }

    const bool sync_resolution = config::video.virtual_display_sync_resolution.load();
    std::unique_lock lock {DD_DATA.mutex};
#ifdef __APPLE__
    if (const auto macos_key = platf::macos::virtual_display::parse_instance_key(target.device_id)) {
      if (mode != stream_mode_e::extend && mode != stream_mode_e::secondary) {
        return {};
      }
      const std::string instance_key = *macos_key;
      claim->virtual_instance_key = instance_key;
      if (mode == stream_mode_e::secondary) {
        // Ensure physical displays are awake before creating or mirroring onto the virtual display.
        (void) platf::macos::lock_screen::wake_display_and_wait();
      }
      claim->is_virtual = true;
      const auto client_mode = (sync_resolution && requested_mode) ?
                                 platf::macos::virtual_display::sanitize_requested_mode(requested_mode->width, requested_mode->height, requested_mode->fps) :
                                 std::nullopt;
      auto active_id = platf::macos::virtual_display::active_display_id(instance_key);
      claim->virtual_display_was_active = active_id.has_value();
      const auto wait_for_virtual_display_visible = [&](std::uint32_t display_id) -> bool {
        if (!DD_DATA.sm_instance) {
          return true;
        }
        const auto expected_name = std::to_string(display_id);
        for (int attempt = 0; attempt < 40; ++attempt) {
          const auto current_devices = DD_DATA.sm_instance->execute([](auto &settings_iface) {
            return settings_iface.enumAvailableDevices();
          });
          const bool visible = std::ranges::any_of(current_devices, [&](const auto &device) {
            return device.m_info.has_value() && device.m_display_name == expected_name;
          });
          if (visible) {
            return true;
          }
          std::this_thread::sleep_for(std::chrono::milliseconds {50});
        }
        return false;
      };
      if (!active_id) {
        std::optional<platf::macos::virtual_display::mode_t> preferred_mode;
        if (!DD_DATA.virtual_resolution_file.empty()) {
          if (const auto preferred = load_virtual_resolution(DD_DATA.virtual_resolution_file, target.device_id)) {
            preferred_mode = platf::macos::virtual_display::mode_t {
              preferred->m_width,
              preferred->m_height,
              platf::macos::virtual_display::DEFAULT_MODE.refresh_rate
            };
          }
        }
        const auto target_mode = platf::macos::virtual_display::resolve_extend_mode(
          (sync_resolution && requested_mode) ? requested_mode->width : 0,
          (sync_resolution && requested_mode) ? requested_mode->height : 0,
          (sync_resolution && requested_mode) ? requested_mode->fps : 0,
          preferred_mode
        );
        bool enabled = platf::macos::virtual_display::enable(instance_key, target_mode);
        if (!enabled && preferred_mode && *preferred_mode != target_mode) {
          enabled = platf::macos::virtual_display::enable(instance_key, *preferred_mode);
        }
        if (!enabled && target_mode != platf::macos::virtual_display::DEFAULT_MODE) {
          enabled = platf::macos::virtual_display::enable(instance_key, platf::macos::virtual_display::DEFAULT_MODE);
        }
        if (!enabled) {
          return {};
        }
        active_id = platf::macos::virtual_display::active_display_id(instance_key);
        if (!active_id) {
          return {};
        }
        if (!wait_for_virtual_display_visible(*active_id)) {
          platf::macos::virtual_display::disable(instance_key);
          return {};
        }
        claim->destroy_macos_virtual_display = true;
      } else if (client_mode) {
        const auto previous_id = *active_id;
        const auto previous_mode = platf::macos::virtual_display::status(instance_key).current_mode;
        if (!previous_mode || *previous_mode != *client_mode) {
          if (platf::macos::virtual_display::enable(instance_key, *client_mode)) {
            claim->restore_macos_virtual_display_mode = previous_mode;
            active_id = platf::macos::virtual_display::active_display_id(instance_key);
            if (!active_id) {
              return {};
            }
            if (*active_id != previous_id && !wait_for_virtual_display_visible(*active_id)) {
              claim->restore_macos_virtual_display_mode.reset();
              if (previous_mode) {
                (void) platf::macos::virtual_display::enable(instance_key, *previous_mode);
              }
              return {};
            }
          } else {
            active_id = platf::macos::virtual_display::active_display_id(instance_key);
            if (!active_id) {
              BOOST_LOG(warning) << "macOS virtual display was torn down during failed mode resize to "
                                 << client_mode->width << 'x' << client_mode->height << '@'
                                 << client_mode->refresh_rate << "Hz; attempting to restore previous mode.";
              if (previous_mode && platf::macos::virtual_display::enable(instance_key, *previous_mode)) {
                active_id = platf::macos::virtual_display::active_display_id(instance_key);
                if (active_id && !wait_for_virtual_display_visible(*active_id)) {
                  active_id.reset();
                }
              }
              if (!active_id) {
                return {};
              }
            } else {
              BOOST_LOG(warning) << "Could not resize active macOS virtual display to client mode "
                                 << client_mode->width << 'x' << client_mode->height << '@'
                                 << client_mode->refresh_rate << "Hz; keeping existing mode.";
            }
          }
        }
      }
      if (mode == stream_mode_e::secondary) {
        const auto rollback_macos_virtual = [&] {
          // Roll back under DD_DATA.mutex and clear claim flags so teardown finishes atomically before returning.
          if (claim->restore_macos_secondary_mirror) {
            claim->restore_macos_secondary_mirror = false;
            platf::macos::secondary_display::deactivate_and_restore();
          }
          if (claim->destroy_macos_virtual_display) {
            claim->destroy_macos_virtual_display = false;
            platf::macos::virtual_display::disable(instance_key);
          } else if (claim->restore_macos_virtual_display_mode) {
            const auto restore_mode = *claim->restore_macos_virtual_display_mode;
            claim->restore_macos_virtual_display_mode.reset();
            (void) platf::macos::virtual_display::enable(instance_key, restore_mode);
          }
        };
        if (!platf::macos::secondary_display::activate_secondary_mirror_and_dim(*active_id)) {
          BOOST_LOG(error) << "Failed to activate macOS secondary display mirror and dim for virtual display "
                           << *active_id << '.';
          rollback_macos_virtual();
          return {};
        }
        claim->restore_macos_secondary_mirror = true;
        const auto mirrored_id = platf::macos::virtual_display::active_display_id(instance_key);
        const auto mirrored_status = platf::macos::virtual_display::status(instance_key);
        bool capture_target_ok = mirrored_id.has_value() && *mirrored_id == *active_id && mirrored_status.enabled &&
                                 mirrored_status.current_mode.has_value() &&
                                 mirrored_status.current_mode->width > 0 && mirrored_status.current_mode->height > 0;
        if (capture_target_ok && DD_DATA.sm_instance) {
          const auto expected_name = std::to_string(*mirrored_id);
          const auto current_devices = DD_DATA.sm_instance->execute([](auto &settings_iface) {
            return settings_iface.enumAvailableDevices();
          });
          // While mirrored, CGDisplayCopyDisplayMode may return nullptr so libdisplaydevice omits m_info;
          // accept a matching display name once active status and pixel dimensions are verified above.
          capture_target_ok = std::ranges::any_of(current_devices, [&](const auto &device) {
            return device.m_display_name == expected_name;
          });
        }
        if (!capture_target_ok) {
          BOOST_LOG(error) << "macOS virtual display " << *active_id
                           << " failed post-mirror verification; rolling back.";
          rollback_macos_virtual();
          return {};
        }
      }
      if (!DD_DATA.virtual_resolution_file.empty() && !claim->restore_macos_virtual_display_mode.has_value()) {
        if (const auto current_mode = platf::macos::virtual_display::status(instance_key).current_mode) {
          DD_DATA.virtual_resolution = virtual_resolution_observation_t {
            target.device_id,
            Resolution {current_mode->width, current_mode->height}
          };
          claim->remember_resolution = true;
        }
      }
      DD_DATA.active_stream_claims[claim->claim_key] = claim;
      return claim;
    }
#endif
    if (!DD_DATA.sm_instance) {
      return {};
    }

    // Pre-attach lock-screen gate: on Windows (or enabled unit tests), if secondary is requested
    // while display config API access is denied (Winlogon secure desktop), fall back cleanly to
    // streaming the physical primary with zero SideLanternVDD attached and watch for unlock.
    if (mode == stream_mode_e::secondary && is_deferred_secondary_gate_enabled()) {
      const auto check_api = DD_DATA.is_api_access_available;
      bool api_available = true;
      if (check_api) {
        lock.unlock();
        api_available = check_api();
        lock.lock();
      }
      if (!DD_DATA.sm_instance) {
        return {};
      }
      if (!api_available) {
        const auto devices = DD_DATA.sm_instance->execute([](auto &settings_iface) {
          return settings_iface.enumAvailableDevices();
        });
        const auto primary_it = std::ranges::find_if(devices, [](const auto &device) {
          return device.m_info && device.m_info->m_primary && !device.m_display_name.empty();
        });
        if (primary_it == devices.end()) {
          BOOST_LOG(warning) << "Deferred secondary lock-screen fallback unavailable: no active primary display found.";
          return {};
        }

        auto state = std::make_shared<deferred_secondary_state_t>();
        state->promotion_state.store(secondary_promotion_state_e::deferred_primary, std::memory_order_release);
        state->claim_key = claim->claim_key;
        state->primary_device_id = primary_it->m_device_id;
        state->primary_display_name = primary_it->m_display_name;
        state->target = target;
        state->requested_mode = requested_mode;
        state->sync_resolution = sync_resolution;

        auto watcher = std::make_shared<deferred_secondary_watcher_t>();
        claim->deferred_state = state;
        claim->unlock_watcher = watcher;
        claim->is_virtual = false;
        claim->restore_layout = false;
        claim->destroy_sidelantern_vdd = false;

        DD_DATA.active_stream_claims[claim->claim_key] = claim;
        DD_DATA.active_deferred_states[claim->claim_key] = state;
        start_deferred_secondary_watcher_unlocked(state, watcher);
        BOOST_LOG(info) << "Display API unavailable on lock screen for secondary target " << target.device_id
                        << "; streaming primary " << state->primary_display_name << " until unlock.";
        return claim;
      }
    }

    secondary_claim_fields_t fields {};
    fields.device_id = target.device_id;
    const auto result = promote_secondary_display_unlocked(lock, mode, target, requested_mode, sync_resolution, fields);
    if (result != secondary_promote_result_e::ok) {
      return {};
    }
    apply_secondary_fields_to_claim(*claim, fields);
    DD_DATA.active_stream_claims[claim->claim_key] = claim;
    return claim;
  }

  bool sync_active_virtual_display_mode(const int width, const int height, const int fps, std::string_view display_id) {
    if (!config::video.virtual_display_sync_resolution.load() || width <= 0 || height <= 0) {
      return false;
    }

    // Hold the promoted claim outside the mutex scope so destruction never re-enters DD_DATA.mutex while held.
    std::shared_ptr<stream_display_claim_t> claim;
    std::string target_device_id;
    bool virtual_display_was_active = false;
    bool has_restore_mode = false;
    bool using_deferred_state = false;
    {
      std::lock_guard lock {DD_DATA.mutex};
      std::erase_if(DD_DATA.active_stream_claims, [](const auto &entry) {
        return entry.second.expired();
      });
      if (!display_id.empty()) {
        if (const auto it = DD_DATA.active_stream_claims.find(std::string {display_id});
            it != DD_DATA.active_stream_claims.end()) {
          claim = it->second.lock();
        }
      } else if (DD_DATA.active_stream_claims.size() == 1) {
        claim = DD_DATA.active_stream_claims.begin()->second.lock();
      }
      if (!claim) {
        return false;
      }
      if (claim->deferred_state) {
        if (claim->deferred_state->promotion_state.load(std::memory_order_acquire) != secondary_promotion_state_e::promoted) {
          return false;
        }
        const auto &committed = claim->deferred_state->committed;
        if (!committed.is_virtual || committed.device_id.empty()) {
          return false;
        }
        target_device_id = committed.device_id;
        virtual_display_was_active = committed.virtual_display_was_active;
        has_restore_mode = committed.restore_windows_virtual_display_mode.has_value();
        using_deferred_state = true;
      } else {
        if (!claim->is_virtual || claim->device_id.empty()) {
          return false;
        }
        target_device_id = claim->device_id;
        virtual_display_was_active = claim->virtual_display_was_active;
        has_restore_mode = claim->restore_windows_virtual_display_mode.has_value();
      }
    }

#ifdef __APPLE__
    if (const auto macos_key = platf::macos::virtual_display::parse_instance_key(target_device_id)) {
      std::lock_guard lock {DD_DATA.mutex};
      const std::string &instance_key = !claim->virtual_instance_key.empty() ? claim->virtual_instance_key : *macos_key;
      if (!platf::macos::virtual_display::active_display_id(instance_key)) {
        return false;
      }
      const auto client_mode = platf::macos::virtual_display::sanitize_requested_mode(width, height, fps);
      if (!client_mode) {
        BOOST_LOG(warning) << "Skipping mid-stream macOS virtual display sync for invalid mode "
                           << width << 'x' << height << '@' << fps << "Hz.";
        return false;
      }
      const auto previous_mode = platf::macos::virtual_display::status(instance_key).current_mode;
      if (previous_mode && *previous_mode == *client_mode) {
        return true;
      }
      if (!platf::macos::virtual_display::update_mode(instance_key, *client_mode)) {
        BOOST_LOG(warning) << "Could not sync active macOS virtual display to "
                           << client_mode->width << 'x' << client_mode->height << '@'
                           << client_mode->refresh_rate << "Hz; keeping existing mode.";
        return false;
      }
      if (!claim->destroy_macos_virtual_display && !claim->restore_macos_virtual_display_mode && previous_mode) {
        claim->restore_macos_virtual_display_mode = previous_mode;
      }
      if (DD_DATA.virtual_resolution && DD_DATA.virtual_resolution->device_id == target_device_id) {
        DD_DATA.virtual_resolution->initial = Resolution {client_mode->width, client_mode->height};
      }
      if (claim->stream_mode == stream_mode_e::secondary) {
        platf::macos::secondary_display::reapply_dim_if_active();
      }
      BOOST_LOG(info) << "Synced active macOS virtual display to "
                      << client_mode->width << 'x' << client_mode->height << '@'
                      << client_mode->refresh_rate << "Hz.";
      return true;
    }
#endif

    std::lock_guard lock {DD_DATA.mutex};
    if (!DD_DATA.sm_instance) {
      return false;
    }
    const stream_request_mode_t req_mode {
      .width = width,
      .height = height,
      .fps = fps,
      .enable_hdr = std::nullopt,
    };
    return DD_DATA.sm_instance->execute([&](auto &settings_iface) {
      std::optional<virtual_display_mode_t> live_current;
      const auto chosen = resolve_requested_virtual_mode(target_device_id, req_mode, live_current);
      if (!chosen) {
        BOOST_LOG(warning) << "Could not resolve a matching virtual display mode for mid-stream sync "
                           << width << 'x' << height << '@' << fps << "Hz; keeping existing mode.";
        return false;
      }
      const auto previous_mode = live_current.or_else([&] {
        return active_mode(settings_iface.enumAvailableDevices(), target_device_id);
      });
      if (previous_mode && virtual_display_modes_match(*chosen, *previous_mode)) {
        return true;
      }

      SingleDisplayConfiguration config;
      config.m_device_id = target_device_id;
      using enum SingleDisplayConfiguration::DevicePreparation;
      config.m_device_prep = claim->stream_mode == stream_mode_e::secondary ? EnsureOnlyDisplay : EnsureActive;
      const Resolution target_res {chosen->width, chosen->height};
      const auto target_fps = chosen->refresh_rate > 1 ? std::optional {chosen->refresh_rate} : std::nullopt;
      if (!apply_direct_virtual_mode(settings_iface, config, target_device_id, target_res, target_fps)) {
        BOOST_LOG(warning) << "Could not sync active virtual display to "
                           << target_res.m_width << 'x' << target_res.m_height
                           << (target_fps ? std::format("@{}Hz", *target_fps) : std::string {})
                           << "; keeping existing mode.";
        return false;
      }
      if (virtual_display_was_active && !has_restore_mode && previous_mode) {
        auto restore = make_windows_restore(target_device_id, *previous_mode);
        if (using_deferred_state && claim->deferred_state) {
          claim->deferred_state->committed.restore_windows_virtual_display_mode = std::move(restore);
        } else {
          claim->restore_windows_virtual_display_mode = std::move(restore);
        }
      }
      if (DD_DATA.virtual_resolution && DD_DATA.virtual_resolution->device_id == target_device_id) {
        DD_DATA.virtual_resolution->initial = target_res;
      }
      BOOST_LOG(info) << "Synced active virtual display to "
                      << target_res.m_width << 'x' << target_res.m_height
                      << (target_fps ? std::format("@{}Hz", *target_fps) : std::string {}) << '.';
      return true;
    });
  }

  bool evaluate_windows_display_api_availability(
    const std::function<long()> &probe_database_current,
    const std::function<active_display_config_probe_t()> &probe_active_supplied
  ) {
#ifdef _WIN32
    static_assert(ERROR_SUCCESS == 0L && ERROR_ACCESS_DENIED == 5L);
    constexpr long status_success = ERROR_SUCCESS;
    constexpr long status_access_denied = ERROR_ACCESS_DENIED;
#else
    constexpr long status_success = 0L;
    constexpr long status_access_denied = 5L;
#endif
    const long db_rc = probe_database_current ? probe_database_current() : status_access_denied;
    if (db_rc == status_success) {
      return true;
    }
    if (db_rc == status_access_denied) {
      BOOST_LOG(warning) << "Windows display config API unavailable (SDC_USE_DATABASE_CURRENT returned ERROR_ACCESS_DENIED="
                         << db_rc << "; likely lock screen / secure desktop).";
      return false;
    }

    const auto fallback = probe_active_supplied ?
                            probe_active_supplied() :
                            active_display_config_probe_t {.query_status = status_access_denied};
    if (fallback.query_status == status_success && fallback.has_active_paths && fallback.validate_status == status_success) {
      BOOST_LOG(info) << "Windows display config API available via supplied active topology fallback (SDC_USE_DATABASE_CURRENT returned "
                      << db_rc << ").";
      return true;
    }

    BOOST_LOG(warning) << "Windows display config API unavailable (SDC_USE_DATABASE_CURRENT=" << db_rc
                       << ", query_active=" << fallback.query_status
                       << ", has_active_paths=" << fallback.has_active_paths
                       << ", SDC_USE_SUPPLIED_DISPLAY_CONFIG=" << fallback.validate_status << ").";
    return false;
  }

  std::variant<failed_to_parse_tag_t, configuration_disabled_tag_t, SingleDisplayConfiguration> parse_configuration(const config::video_t &video_config, const rtsp_stream::launch_session_t &session) {
    const auto device_prep {parse_device_prep_option(video_config)};
    if (!device_prep) {
      return configuration_disabled_tag_t {};
    }

    SingleDisplayConfiguration config;
    config.m_device_id = video_config.output_name;
    config.m_device_prep = *device_prep;

    const auto hdr_state {parse_hdr_option(video_config, session)};
#ifdef __APPLE__
    if (hdr_state) {
      BOOST_LOG(info) << "Ignoring HDR display device request on macOS because macOS HDR changes are not supported by libdisplaydevice.";
    }
#else
    config.m_hdr_state = hdr_state;
#endif

#ifdef __APPLE__
    if (config.m_device_prep != SingleDisplayConfiguration::DevicePreparation::VerifyOnly) {
      BOOST_LOG(warning) << "macOS libdisplaydevice currently supports only VerifyOnly display preparation. The requested preparation mode will fail.";
    }
#endif

    if (!parse_resolution_option(video_config, session, config)) {
      // Error already logged
      return failed_to_parse_tag_t {};
    }

    if (!parse_refresh_rate_option(video_config, session, config)) {
      // Error already logged
      return failed_to_parse_tag_t {};
    }

    if (!remap_display_mode_if_needed(video_config, session, config)) {
      // Error already logged
      return failed_to_parse_tag_t {};
    }

    return config;
  }

#ifdef SUNSHINE_TESTS
  namespace {
    /**
     * @brief In-memory persistence used by revert tests.
     */
    class memory_settings_persistence_t: public SettingsPersistenceInterface {
    public:
      /**
       * @copydoc SettingsPersistenceInterface::store
       */
      [[nodiscard]] bool store(const std::vector<std::uint8_t> &data) override {
        stored = data;
        return true;
      }

      /**
       * @copydoc SettingsPersistenceInterface::load
       */
      [[nodiscard]] std::optional<std::vector<std::uint8_t>> load() const override {
        return stored;
      }

      /**
       * @copydoc SettingsPersistenceInterface::clear
       */
      [[nodiscard]] bool clear() override {
        stored.clear();
        return true;
      }

    private:
      std::vector<std::uint8_t> stored;  ///< Last stored record, or empty after a clear.
    };
  }  // namespace

  std::shared_ptr<SettingsPersistenceInterface> test_make_watched_persistence() {
    return std::make_shared<watched_settings_persistence_t>(std::make_shared<memory_settings_persistence_t>());
  }

  void test_install_settings_manager(
    std::unique_ptr<SettingsManagerInterface> manager,
    const std::shared_ptr<SettingsPersistenceInterface> &persistence,
    const std::filesystem::path &resolution_file,
    std::function<bool(const std::string &, const Resolution &)> apply_virtual_resolution
  ) {
    std::lock_guard lock {DD_DATA.mutex};
    DD_DATA.sm_instance.reset();
    DD_DATA.persistence_watch = std::dynamic_pointer_cast<watched_settings_persistence_t>(persistence);
    DD_DATA.virtual_resolution_file = resolution_file;
    DD_DATA.apply_virtual_resolution = std::move(apply_virtual_resolution);
    DD_DATA.apply_virtual_mode = {};
    DD_DATA.enumerate_virtual_modes = {};
    DD_DATA.set_pending_single_display_mode = {};
    DD_DATA.get_virtual_hdr_state = {};
    DD_DATA.set_virtual_hdr_state = {};
    DD_DATA.get_current_topology = {};
    DD_DATA.try_restore_supplied_topology = {};
    DD_DATA.set_as_primary = {};
    DD_DATA.set_reverting_topology = {};
    DD_DATA.is_api_access_available = {};
    DD_DATA.immediate_revert_active = false;
    if (!manager || !DD_DATA.persistence_watch) {
      return;
    }

    DD_DATA.sm_instance = std::make_unique<RetryScheduler<SettingsManagerInterface>>(std::move(manager));
  }

  void test_set_virtual_display_hooks(
    std::function<std::vector<virtual_display_mode_t>(const std::string &, std::optional<virtual_display_mode_t> &)> enumerate_virtual_modes,
    std::function<bool(const std::string &, const Resolution &, std::optional<unsigned int>)> apply_virtual_mode,
    std::function<void(std::optional<std::pair<std::string, Resolution>>)> set_pending_single_display_mode
  ) {
    std::lock_guard lock {DD_DATA.mutex};
    DD_DATA.enumerate_virtual_modes = std::move(enumerate_virtual_modes);
    DD_DATA.apply_virtual_mode = std::move(apply_virtual_mode);
    DD_DATA.set_pending_single_display_mode = std::move(set_pending_single_display_mode);
  }

  void test_set_virtual_display_hdr_hooks(
    std::function<std::optional<HdrState>(const std::string &)> get_virtual_hdr_state,
    std::function<bool(const std::string &, HdrState)> set_virtual_hdr_state
  ) {
    std::lock_guard lock {DD_DATA.mutex};
    DD_DATA.get_virtual_hdr_state = std::move(get_virtual_hdr_state);
    DD_DATA.set_virtual_hdr_state = std::move(set_virtual_hdr_state);
  }

  void test_set_revert_hooks(
    std::function<bool(const std::vector<std::vector<std::string>> &)> try_restore_supplied_topology,
    std::function<bool(const std::string &)> set_as_primary
  ) {
    std::lock_guard lock {DD_DATA.mutex};
    DD_DATA.try_restore_supplied_topology = std::move(try_restore_supplied_topology);
    DD_DATA.set_as_primary = std::move(set_as_primary);
  }

  void test_set_secondary_recovery_file(const std::filesystem::path &recovery_file) {
    std::lock_guard lock {DD_DATA.mutex};
    DD_DATA.secondary_recovery_state->set_file(recovery_file, true);
  }

  bool test_has_secondary_recovery() {
    return has_secondary_recovery();
  }

  void test_set_deferred_vdd_removal(std::function<void()> callback) {
    std::lock_guard lock {DD_DATA.mutex};
    if (DD_DATA.deferred_vdd_removal_state) {
      DD_DATA.deferred_vdd_removal_state->set(std::move(callback));
    }
  }

  bool test_has_deferred_vdd_removal() {
    std::lock_guard lock {DD_DATA.mutex};
    return DD_DATA.deferred_vdd_removal_state && DD_DATA.deferred_vdd_removal_state->has_pending();
  }

  void test_set_retry_interval(const std::chrono::milliseconds interval) {
    std::lock_guard lock {DD_DATA.mutex};
    DD_DATA.test_retry_interval = interval;
  }

  void test_set_config_revert_delay(const std::chrono::milliseconds delay) {
    std::lock_guard lock {DD_DATA.mutex};
    DD_DATA.config_revert_delay = delay;
  }

  bool test_revert_retry_is_scheduled() {
    std::lock_guard lock {DD_DATA.mutex};
    return is_sm_scheduled_unlocked();
  }

  bool test_apply_secondary_topology_preserving_siblings(
    const std::string &target_device_id,
    const StringSet &sibling_vdd_ids,
    const std::function<bool(const std::vector<std::vector<std::string>> &)> &try_restore,
    const std::function<bool()> &apply_single_display
  ) {
    return apply_secondary_topology_preserving_siblings(target_device_id, sibling_vdd_ids, try_restore, apply_single_display);
  }

  bool test_is_stream_topology_prepared(
    stream_mode_e mode,
    const EnumeratedDeviceList &before,
    const EnumeratedDeviceList &devices,
    const std::string &target_device_id,
    const StringSet &allowed_coexisting_ids
  ) {
    return is_stream_topology_prepared(mode, before, devices, target_device_id, allowed_coexisting_ids);
  }

  void test_set_deferred_secondary_enabled(const bool enabled) {
    std::lock_guard lock {DD_DATA.mutex};
    DD_DATA.test_deferred_secondary_enabled = enabled;
  }

  void test_set_api_access_available_hook(std::function<bool()> hook) {
    std::lock_guard lock {DD_DATA.mutex};
    DD_DATA.is_api_access_available = std::move(hook);
  }

  void test_set_deferred_secondary_timing(const deferred_secondary_timing_t timing) {
    std::lock_guard lock {DD_DATA.mutex};
    DD_DATA.test_deferred_secondary_timing = timing;
  }

  void test_set_dynamic_vdd_hooks(test_dynamic_vdd_hooks_t hooks) {
    std::lock_guard lock {DD_DATA.mutex};
    DD_DATA.test_dynamic_vdd_hooks = std::move(hooks);
  }

  std::string test_claim_promotion_state(const std::string_view device_id) {
    std::lock_guard lock {DD_DATA.mutex};
    const auto it = DD_DATA.active_stream_claims.find(std::string {device_id});
    if (it == DD_DATA.active_stream_claims.end()) {
      return {};
    }
    const auto claim = it->second.lock();
    if (!claim || !claim->deferred_state) {
      return {};
    }
    return std::string {secondary_promotion_state_name(claim->deferred_state->promotion_state.load(std::memory_order_acquire))};
  }

  bool test_verify_concurrent_watcher_stop() {
    deferred_secondary_watcher_t watcher;
    std::atomic_bool worker_started {false};
    std::atomic_bool worker_exited {false};
    std::atomic_bool stop1_saw_exited {false};
    std::atomic_bool stop2_saw_exited {false};
    std::mutex gate_mutex;
    std::condition_variable gate_cv;
    bool release_worker = false;

    watcher.start([&](deferred_secondary_watcher_t &) {
      worker_started.store(true, std::memory_order_release);
      std::unique_lock lock {gate_mutex};
      gate_cv.wait(lock, [&] {
        return release_worker;
      });
      std::this_thread::sleep_for(std::chrono::milliseconds {40});
      worker_exited.store(true, std::memory_order_release);
    });

    while (!worker_started.load(std::memory_order_acquire)) {
      std::this_thread::sleep_for(std::chrono::milliseconds {1});
    }

    std::thread stopper1 {[&] {
      watcher.stop();
      stop1_saw_exited.store(worker_exited.load(std::memory_order_acquire), std::memory_order_release);
    }};
    std::thread stopper2 {[&] {
      watcher.stop();
      stop2_saw_exited.store(worker_exited.load(std::memory_order_acquire), std::memory_order_release);
    }};

    std::this_thread::sleep_for(std::chrono::milliseconds {30});
    {
      std::lock_guard lock {gate_mutex};
      release_worker = true;
    }
    gate_cv.notify_all();
    stopper1.join();
    stopper2.join();
    return stop1_saw_exited.load(std::memory_order_acquire) && stop2_saw_exited.load(std::memory_order_acquire);
  }

  void test_reset_display_device() {
    std::vector<std::shared_ptr<deferred_secondary_watcher_t>> watchers_to_stop;
    {
      std::lock_guard lock {DD_DATA.mutex};
      watchers_to_stop = take_active_deferred_watchers_unlocked();
    }
    for (const auto &watcher : watchers_to_stop) {
      watcher->stop();
    }

    std::shared_ptr<deferred_vdd_removal_state_t> deferred_removal;
#ifdef _WIN32
    std::vector<std::shared_ptr<active_sidelantern_vdd_t>> active_vdds;
#endif
    {
      std::lock_guard lock {DD_DATA.mutex};
      if (DD_DATA.sm_instance) {
        DD_DATA.sm_instance->stop();
      }
      DD_DATA.sm_instance.reset();
      DD_DATA.persistence_watch.reset();
      DD_DATA.secondary_recovery_state->set_file({}, false);
      DD_DATA.pending_virtual_restores_state->clear();
      deferred_removal = DD_DATA.deferred_vdd_removal_state;
      DD_DATA.active_stream_claims.clear();
      DD_DATA.active_deferred_states.clear();
      DD_DATA.immediate_revert_active = false;
      DD_DATA.config_revert_delay = std::chrono::milliseconds {0};
      DD_DATA.virtual_resolution_file.clear();
      DD_DATA.virtual_resolution.reset();
      DD_DATA.apply_virtual_resolution = {};
      DD_DATA.apply_virtual_mode = {};
      DD_DATA.enumerate_virtual_modes = {};
      DD_DATA.set_pending_single_display_mode = {};
      DD_DATA.get_virtual_hdr_state = {};
      DD_DATA.set_virtual_hdr_state = {};
      DD_DATA.get_current_topology = {};
      DD_DATA.try_restore_supplied_topology = {};
      DD_DATA.set_as_primary = {};
      DD_DATA.set_reverting_topology = {};
      DD_DATA.is_api_access_available = {};
#ifdef _WIN32
      active_vdds.reserve(DD_DATA.active_sidelantern_vdds.size());
      for (auto &[_, session] : DD_DATA.active_sidelantern_vdds) {
        active_vdds.push_back(std::move(session));
      }
      DD_DATA.active_sidelantern_vdds.clear();
      DD_DATA.active_secondary_vdd_key.clear();
#endif
      DD_DATA.test_retry_interval.reset();
      DD_DATA.test_deferred_secondary_enabled = false;
      DD_DATA.test_deferred_secondary_timing = {};
      DD_DATA.test_dynamic_vdd_hooks = {};
      DD_DATA.test_active_secondary_vdd_key.clear();
    }
    if (deferred_removal) {
      deferred_removal->clear();
    }
    {
      auto &reg = capture_reinit_registry();
      std::lock_guard lock {reg.mutex};
      reg.entries.clear();
    }
#ifdef _WIN32
    for (const auto &session : active_vdds) {
      teardown_sidelantern_vdd_session(session);
    }
#endif
  }
#endif
}  // namespace display_device
