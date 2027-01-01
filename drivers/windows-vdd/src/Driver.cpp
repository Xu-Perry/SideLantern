/**
 * @file drivers/windows-vdd/src/Driver.cpp
 * @brief UMDF 2 / IddCx 1.10 implementation for SideLanternVDD.
 */

// local includes
#include "Driver.h"
#include "AdapterOption.h"
#include "edid.h"
#include "sidelantern_vdd_ioctl.h"

// standard includes
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <list>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <vector>

using namespace SideLantern::IndirectDisp;
using namespace Microsoft::WRL;
using namespace SLVDD;

struct IndirectDeviceContextWrapper {
  IndirectDeviceContext *pContext {nullptr};

  void Cleanup() {
    delete pContext;
    pContext = nullptr;
  }
};

struct IndirectMonitorContextWrapper {
  IndirectMonitorContext *pContext {nullptr};

  void Cleanup() {
    delete pContext;
    pContext = nullptr;
  }
};

WDF_DECLARE_CONTEXT_TYPE(IndirectDeviceContextWrapper);
WDF_DECLARE_CONTEXT_TYPE(IndirectMonitorContextWrapper);

namespace {
  struct ActiveStopGuard {
    std::mutex &mutex;
    std::condition_variable &cv;
    size_t &active_stops;

    ~ActiveStopGuard() {
      std::lock_guard<std::mutex> lock(mutex);
      --active_stops;
      cv.notify_all();
    }
  };
  std::mutex g_adapter_mutex;
  std::wstring g_configured_gpu_name;
  LUID g_preferred_adapter_luid {};
  bool g_preferred_adapter_changed {false};
  UINT g_preferred_adapter_attempts {0};
  constexpr UINT kMaxPreferredAdapterAttempts = 2;

  std::mutex g_monitor_mutex;
  std::queue<UINT> g_free_connector_slots;
  std::list<std::shared_ptr<MonitorEntry>> g_monitor_entries;

  bool g_is_hdr_supported {false};
  bool g_test_mode {false};

  std::atomic<DWORD> g_watchdog_timeout {15};  ///< Watchdog timeout in seconds (0 disables).
  std::atomic<DWORD> g_watchdog_countdown {0};  ///< Remaining seconds before auto-departure.
  std::mutex g_watchdog_mutex;
  std::condition_variable g_watchdog_cv;
  bool g_watchdog_stop {false};
  std::thread g_watchdog_thread;
  std::shared_ptr<std::atomic<bool>> g_watchdog_done;
  constexpr auto kStopWatchdogTimeout = std::chrono::seconds(10);

  DWORD g_max_virtual_monitor_count {10};
  IDDCX_BITS_PER_COMPONENT g_sdr_bits {IDDCX_BITS_PER_COMPONENT_8};
  IDDCX_BITS_PER_COMPONENT g_hdr_bits {IDDCX_BITS_PER_COMPONENT_10};

  constexpr DWORD kMinMonitorCount = 1;
  constexpr DWORD kMaxMonitorCount = 16;
  constexpr DWORD kMaxWatchdogSeconds = 300;
  constexpr size_t kScaleFactorCount = 5;

  constexpr UINT kModeScaleFactors[kScaleFactorCount] = {
    100,
    50,
    75,
    125,
    150,
  };

  // Curated base modes (60 entries). With <= 10 dynamic preferred-scaled modes, total stays <= 70
  // (safely below Windows 11 IddCx's ~96 target-mode ceiling).
  constexpr VirtualMonitorMode kDefaultModes[] = {
    {800, 600, 30000},
    {800, 600, 59940},
    {800, 600, 60000},
    {800, 600, 72000},
    {800, 600, 90000},
    {800, 600, 120000},
    {800, 600, 144000},
    {800, 600, 160000},
    {800, 600, 165000},
    {800, 600, 240000},
    {1280, 720, 30000},
    {1280, 720, 59940},
    {1280, 720, 60000},
    {1280, 720, 72000},
    {1280, 720, 90000},
    {1280, 720, 120000},
    {1280, 720, 144000},
    {1280, 720, 160000},
    {1280, 720, 165000},
    {1280, 720, 240000},
    {1366, 768, 30000},
    {1366, 768, 59940},
    {1366, 768, 60000},
    {1366, 768, 72000},
    {1366, 768, 90000},
    {1366, 768, 120000},
    {1366, 768, 144000},
    {1366, 768, 160000},
    {1366, 768, 165000},
    {1366, 768, 240000},
    {1920, 1080, 30000},
    {1920, 1080, 59940},
    {1920, 1080, 60000},
    {1920, 1080, 72000},
    {1920, 1080, 90000},
    {1920, 1080, 120000},
    {1920, 1080, 144000},
    {1920, 1080, 160000},
    {1920, 1080, 165000},
    {1920, 1080, 240000},
    {2560, 1440, 30000},
    {2560, 1440, 59940},
    {2560, 1440, 60000},
    {2560, 1440, 72000},
    {2560, 1440, 90000},
    {2560, 1440, 120000},
    {2560, 1440, 144000},
    {2560, 1440, 160000},
    {2560, 1440, 165000},
    {2560, 1440, 240000},
    {3840, 2160, 30000},
    {3840, 2160, 59940},
    {3840, 2160, 60000},
    {3840, 2160, 72000},
    {3840, 2160, 90000},
    {3840, 2160, 120000},
    {3840, 2160, 144000},
    {3840, 2160, 160000},
    {3840, 2160, 165000},
    {3840, 2160, 240000},
  };

  /** @brief Free an EDID buffer only when it was heap-allocated (never free g_slvdd_edid_base). */
  void FreeEdidIfHeap(uint8_t *edid_data) noexcept {
    if (edid_data != nullptr && edid_data != g_slvdd_edid_base) {
      std::free(edid_data);
    }
  }

  /** @brief Reset the watchdog countdown after receiving a valid recognized IOCTL. */
  void ResetWatchdogCountdown() noexcept {
    const DWORD timeout = g_watchdog_timeout.load();
    if (timeout > 0) {
      g_watchdog_countdown.store(timeout);
    }
  }

  /** @brief Clamp a scaled dimension to valid even bounds supported by IddCx. */
  DWORD ClampEvenDimension(DWORD value) noexcept {
    value = std::clamp<DWORD>(value, SLVDD_MIN_DIMENSION, SLVDD_MAX_DIMENSION);
    value &= ~1U;
    return value < SLVDD_MIN_DIMENSION ? SLVDD_MIN_DIMENSION : value;
  }

  /** @brief Clamp a scaled (width, height) pair so it stays within SLVDD_MAX_DIMENSION and SLVDD_MAX_PIXELS. */
  void ClampScaledResolution(DWORD base_w, DWORD base_h, UINT scale_pct, DWORD &out_w, DWORD &out_h) noexcept {
    double w = static_cast<double>(base_w) * static_cast<double>(scale_pct) / 100.0;
    double h = static_cast<double>(base_h) * static_cast<double>(scale_pct) / 100.0;

    const double max_dim = static_cast<double>(SLVDD_MAX_DIMENSION);
    if (w > max_dim || h > max_dim) {
      const double dim_ratio = std::min(max_dim / w, max_dim / h);
      w *= dim_ratio;
      h *= dim_ratio;
    }

    const double pixels = w * h;
    const double max_pixels = static_cast<double>(SLVDD_MAX_PIXELS);
    if (pixels > max_pixels) {
      const double px_ratio = std::sqrt(max_pixels / pixels);
      w *= px_ratio;
      h *= px_ratio;
    }

    out_w = ClampEvenDimension(static_cast<DWORD>(w));
    out_h = ClampEvenDimension(static_cast<DWORD>(h));
  }

  /** @brief Clamp refresh rate in millihertz to the supported [24Hz, 500Hz] range. */
  DWORD ClampRefreshMhz(DWORD vsync_mhz) noexcept {
    return std::clamp<DWORD>(vsync_mhz, SLVDD_MIN_REFRESH_MHZ, SLVDD_MAX_REFRESH_MHZ);
  }

  /** @brief Validate requested dynamic monitor geometry and refresh rate. */
  bool IsValidAddMode(UINT32 width, UINT32 height, UINT32 refresh_mhz) noexcept {
    if (width < SLVDD_MIN_DIMENSION || width > SLVDD_MAX_DIMENSION) {
      return false;
    }
    if (height < SLVDD_MIN_DIMENSION || height > SLVDD_MAX_DIMENSION) {
      return false;
    }
    if (static_cast<UINT64>(width) * static_cast<UINT64>(height) > SLVDD_MAX_PIXELS) {
      return false;
    }
    return refresh_mhz >= SLVDD_MIN_REFRESH_MHZ && refresh_mhz <= SLVDD_MAX_REFRESH_MHZ;
  }

  /** @brief Compute fractional refresh-rate multiplier (e.g., 59.94/60) for a preferred mode. */
  float ComputeVsyncMultiplier(const VirtualMonitorMode *preferred_mode) noexcept {
    if (!preferred_mode || preferred_mode->VSync == 0) {
      return 1.0f;
    }
    const float fps = static_cast<float>(preferred_mode->VSync) / 1000.0f;
    const float rounded = std::round(fps);
    if (rounded <= 0.0f) {
      return 1.0f;
    }
    const float multiplier = fps / rounded;
    return multiplier > 1.0f ? 1.0f : multiplier;
  }

  /** @brief Build the deduplicated mode list for a monitor, returning the preferred mode index. */
  std::vector<VirtualMonitorMode> BuildMonitorModeList(
    const VirtualMonitorMode *preferred_mode,
    UINT &out_preferred_idx
  ) {
    const float vsync_multiplier = ComputeVsyncMultiplier(preferred_mode);
    std::vector<VirtualMonitorMode> modes;
    modes.reserve(ARRAYSIZE(kDefaultModes) + kScaleFactorCount * 2);

    auto contains_mode = [&modes](DWORD width, DWORD height, DWORD vsync) {
      return std::any_of(modes.begin(), modes.end(), [width, height, vsync](const VirtualMonitorMode &m) {
        return m.Width == width && m.Height == height && m.VSync == vsync;
      });
    };

    for (const auto &base : kDefaultModes) {
      DWORD vsync_target = base.VSync;
      if (vsync_multiplier != 1.0f && (vsync_target % 1000) == 0) {
        vsync_target = static_cast<DWORD>(vsync_target * vsync_multiplier);
      }
      if (!contains_mode(base.Width, base.Height, vsync_target)) {
        modes.push_back(VirtualMonitorMode {base.Width, base.Height, vsync_target});
      }
    }

    out_preferred_idx = modes.size() > 1 ? 1U : 0U;

    if (!preferred_mode || preferred_mode->Width == 0 || preferred_mode->Height == 0 || preferred_mode->VSync == 0) {
      return modes;
    }

    const DWORD base_vsync = ClampRefreshMhz(preferred_mode->VSync);
    const DWORD doubled_vsync = ClampRefreshMhz(base_vsync * 2);
    bool preferred_recorded = false;

    for (size_t idx = 0; idx < kScaleFactorCount; ++idx) {
      DWORD scaled_w = 0;
      DWORD scaled_h = 0;
      ClampScaledResolution(preferred_mode->Width, preferred_mode->Height, kModeScaleFactors[idx], scaled_w, scaled_h);

      auto existing_it = std::find_if(modes.begin(), modes.end(), [scaled_w, scaled_h, base_vsync](const VirtualMonitorMode &m) {
        return m.Width == scaled_w && m.Height == scaled_h && m.VSync == base_vsync;
      });
      if (existing_it == modes.end()) {
        modes.push_back(VirtualMonitorMode {scaled_w, scaled_h, base_vsync});
        if (!preferred_recorded) {
          out_preferred_idx = static_cast<UINT>(modes.size() - 1);
          preferred_recorded = true;
        }
      } else if (!preferred_recorded) {
        out_preferred_idx = static_cast<UINT>(std::distance(modes.begin(), existing_it));
        preferred_recorded = true;
      }

      if (doubled_vsync != base_vsync && !contains_mode(scaled_w, scaled_h, doubled_vsync)) {
        modes.push_back(VirtualMonitorMode {scaled_w, scaled_h, doubled_vsync});
      }
    }

    return modes;
  }

  /** @brief Populate DISPLAYCONFIG_VIDEO_SIGNAL_INFO for a monitor or target mode. */
  void FillSignalInfo(
    DISPLAYCONFIG_VIDEO_SIGNAL_INFO &mode,
    DWORD width,
    DWORD height,
    DWORD vsync,
    bool is_monitor_mode
  ) noexcept {
    mode.totalSize.cx = mode.activeSize.cx = width;
    mode.totalSize.cy = mode.activeSize.cy = height;
    mode.AdditionalSignalInfo.vSyncFreqDivider = is_monitor_mode ? 0 : 1;
    mode.AdditionalSignalInfo.videoStandard = 255;

    DWORD denominator = 1000;
    if (g_is_hdr_supported) {
      if (vsync < 1000) {
        vsync *= 1000;
      }
    } else {
      vsync = (vsync % 1000 > 500) ? (vsync / 1000) + 1 : (vsync / 1000);
      denominator = 1;
    }

    mode.vSyncFreq.Numerator = vsync;
    mode.vSyncFreq.Denominator = denominator;
    mode.hSyncFreq.Numerator = vsync * height;
    mode.hSyncFreq.Denominator = denominator;
    mode.scanLineOrdering = DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE;
    mode.pixelRate = (static_cast<UINT64>(vsync) * static_cast<UINT64>(width) * static_cast<UINT64>(height)) / denominator;
  }

  IDDCX_MONITOR_MODE CreateIddCxMonitorMode(
    DWORD width,
    DWORD height,
    DWORD vsync,
    IDDCX_MONITOR_MODE_ORIGIN origin = IDDCX_MONITOR_MODE_ORIGIN_DRIVER
  ) noexcept {
    IDDCX_MONITOR_MODE mode = {};
    mode.Size = sizeof(mode);
    mode.Origin = origin;
    FillSignalInfo(mode.MonitorVideoSignalInfo, width, height, vsync, true);
    return mode;
  }

  IDDCX_MONITOR_MODE2 CreateIddCxMonitorMode2(
    DWORD width,
    DWORD height,
    DWORD vsync,
    IDDCX_MONITOR_MODE_ORIGIN origin = IDDCX_MONITOR_MODE_ORIGIN_DRIVER
  ) noexcept {
    IDDCX_MONITOR_MODE2 mode = {};
    mode.Size = sizeof(mode);
    mode.Origin = origin;
    mode.BitsPerComponent.Rgb = g_sdr_bits | g_hdr_bits;
    FillSignalInfo(mode.MonitorVideoSignalInfo, width, height, vsync, true);
    return mode;
  }

  IDDCX_TARGET_MODE CreateIddCxTargetMode(DWORD width, DWORD height, DWORD vsync) noexcept {
    IDDCX_TARGET_MODE mode = {};
    mode.Size = sizeof(mode);
    FillSignalInfo(mode.TargetVideoSignalInfo.targetVideoSignalInfo, width, height, vsync, false);
    return mode;
  }

  IDDCX_TARGET_MODE2 CreateIddCxTargetMode2(DWORD width, DWORD height, DWORD vsync) noexcept {
    IDDCX_TARGET_MODE2 mode = {};
    mode.Size = sizeof(mode);
    mode.BitsPerComponent.Rgb = g_sdr_bits | g_hdr_bits;
    FillSignalInfo(mode.TargetVideoSignalInfo.targetVideoSignalInfo, width, height, vsync, false);
    return mode;
  }

  /** @brief Copy preferred mode by matching EDID data across both PendingArrival and Active entries. */
  bool LookupPreferredModeByEdid(
    const void *edid_data,
    size_t edid_size,
    VirtualMonitorMode &out_preferred
  ) {
    if (!edid_data || edid_size != sizeof(g_slvdd_edid_base)) {
      return false;
    }

    std::lock_guard<std::mutex> lock(g_monitor_mutex);
    for (const auto &entry : g_monitor_entries) {
      if (entry->pEdidData && std::memcmp(edid_data, entry->pEdidData, sizeof(g_slvdd_edid_base)) == 0) {
        if (entry->preferredMode.Width > 0 && entry->preferredMode.Height > 0 && entry->preferredMode.VSync > 0) {
          out_preferred = entry->preferredMode;
          return true;
        }
        return false;
      }
    }
    return false;
  }

  /** @brief Remove a monitor entry from g_monitor_entries and return its connector slot if not already returned. */
  void ReleaseMonitorEntryLocked(const std::shared_ptr<MonitorEntry> &entry) {
    if (!entry) {
      return;
    }
    g_monitor_entries.remove(entry);
    entry->pEdidData = nullptr;
    entry->monitorHandle = nullptr;
    if (!entry->slotReturned) {
      g_free_connector_slots.push(entry->connectorId);
      entry->slotReturned = true;
    }
  }

  /** @brief Load SideLanternVDD configuration values from HKLM\SOFTWARE\SideLantern\VDD. */
  void LoadSettings() {
    HKEY hkey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SLVDD_REGISTRY_PATH_W, 0, KEY_READ | KEY_WOW64_64KEY, &hkey) != ERROR_SUCCESS) {
      return;
    }

    wchar_t gpu_name[128] = {};
    DWORD type = 0;
    DWORD buffer_size = sizeof(gpu_name) - sizeof(wchar_t);
    if (RegQueryValueExW(hkey, L"gpuName", nullptr, &type, reinterpret_cast<LPBYTE>(gpu_name), &buffer_size) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
      gpu_name[ARRAYSIZE(gpu_name) - 1] = L'\0';
      if (gpu_name[0] != L'\0') {
        // Defer CreateDXGIFactory1 out of DriverEntry into AdapterInitFinished to avoid loader/DXGI stalls.
        std::lock_guard<std::mutex> lock(g_adapter_mutex);
        g_configured_gpu_name = gpu_name;
      }
    }

    DWORD dword_val = 0;
    buffer_size = sizeof(dword_val);
    if (RegQueryValueExW(hkey, L"testMode", nullptr, &type, reinterpret_cast<LPBYTE>(&dword_val), &buffer_size) == ERROR_SUCCESS &&
        type == REG_DWORD) {
      g_test_mode = (dword_val != 0);
    }

    buffer_size = sizeof(dword_val);
    if (RegQueryValueExW(hkey, L"watchdog", nullptr, &type, reinterpret_cast<LPBYTE>(&dword_val), &buffer_size) == ERROR_SUCCESS &&
        type == REG_DWORD) {
      g_watchdog_timeout.store(std::min<DWORD>(dword_val, kMaxWatchdogSeconds));
    }

    buffer_size = sizeof(dword_val);
    if (RegQueryValueExW(hkey, L"maxMonitors", nullptr, &type, reinterpret_cast<LPBYTE>(&dword_val), &buffer_size) == ERROR_SUCCESS &&
        type == REG_DWORD) {
      g_max_virtual_monitor_count = std::clamp<DWORD>(dword_val, kMinMonitorCount, kMaxMonitorCount);
    }

    buffer_size = sizeof(dword_val);
    if (RegQueryValueExW(hkey, L"sdrBits", nullptr, &type, reinterpret_cast<LPBYTE>(&dword_val), &buffer_size) == ERROR_SUCCESS &&
        type == REG_DWORD && dword_val == 10) {
      g_sdr_bits = IDDCX_BITS_PER_COMPONENT_10;
    }

    buffer_size = sizeof(dword_val);
    if (RegQueryValueExW(hkey, L"hdrBits", nullptr, &type, reinterpret_cast<LPBYTE>(&dword_val), &buffer_size) == ERROR_SUCCESS &&
        type == REG_DWORD && dword_val == 12) {
      g_hdr_bits = IDDCX_BITS_PER_COMPONENT_12;
    }

    RegCloseKey(hkey);
  }

  /** @brief Resolve any configured gpuName from registry outside DriverEntry. */
  void ResolveConfiguredRenderAdapter() {
    std::wstring gpu_name;
    {
      std::lock_guard<std::mutex> lock(g_adapter_mutex);
      if (g_configured_gpu_name.empty()) {
        return;
      }
      gpu_name = std::move(g_configured_gpu_name);
      g_configured_gpu_name.clear();
    }

    AdapterOption adapter_opt;
    adapter_opt.SelectGPU(gpu_name);
    if (adapter_opt.hasTargetAdapter) {
      std::lock_guard<std::mutex> lock(g_adapter_mutex);
      g_preferred_adapter_luid = adapter_opt.adapterLuid;
      g_preferred_adapter_changed = true;
      g_preferred_adapter_attempts = 0;
    }
  }

  /** @brief Depart all active virtual monitors safely after quiescing each monitor's swap-chain. */
  void DisconnectAllMonitors() {
    std::vector<std::pair<std::shared_ptr<MonitorEntry>, IDDCX_MONITOR>> to_depart;
    {
      std::lock_guard<std::mutex> lock(g_monitor_mutex);
      for (const auto &entry : g_monitor_entries) {
        if (entry->state == MonitorEntryState::Active && entry->monitorHandle != nullptr) {
          entry->state = MonitorEntryState::Departing;
          WdfObjectReference(static_cast<WDFOBJECT>(entry->monitorHandle));
          to_depart.emplace_back(entry, entry->monitorHandle);
        }
      }
    }

    for (const auto &[entry, monitor_handle] : to_depart) {
      auto *wrapper = WdfObjectGet_IndirectMonitorContextWrapper(monitor_handle);
      if (wrapper && wrapper->pContext) {
        // Quiesce and delete the swap-chain before IddCxMonitorDeparture to prevent IddCx teardown races.
        wrapper->pContext->PrepareForDeparture();
      }

      const NTSTATUS status = IddCxMonitorDeparture(monitor_handle);
      if (!NT_SUCCESS(status) && wrapper && wrapper->pContext) {
        wrapper->pContext->CancelDeparture();
      }

      {
        std::lock_guard<std::mutex> lock(g_monitor_mutex);
        if (NT_SUCCESS(status)) {
          ReleaseMonitorEntryLocked(entry);
        } else {
          auto it = std::find(g_monitor_entries.begin(), g_monitor_entries.end(), entry);
          if (it != g_monitor_entries.end() && entry->state == MonitorEntryState::Departing) {
            entry->state = MonitorEntryState::Active;
          }
        }
      }

      WdfObjectDereference(static_cast<WDFOBJECT>(monitor_handle));
    }
  }

  /** @brief Start the watchdog thread if watchdogTimeout is non-zero and not already running. */
  void StartWatchdog() {
    const DWORD timeout = g_watchdog_timeout.load();
    if (timeout == 0) {
      return;
    }

    std::lock_guard<std::mutex> lock(g_watchdog_mutex);
    if (g_watchdog_thread.joinable()) {
      return;
    }
    g_watchdog_stop = false;
    g_watchdog_countdown.store(timeout);
    auto done = std::make_shared<std::atomic<bool>>(false);
    g_watchdog_done = done;

    g_watchdog_thread = std::thread([done] {
      try {
        std::unique_lock<std::mutex> lock(g_watchdog_mutex);
        while (!g_watchdog_stop) {
          g_watchdog_cv.wait_for(lock, std::chrono::seconds(1), [] {
            return g_watchdog_stop;
          });
          if (g_watchdog_stop) {
            break;
          }

          const DWORD timeout_now = g_watchdog_timeout.load();
          if (timeout_now == 0) {
            break;
          }

          bool has_active_monitors = false;
          {
            std::lock_guard<std::mutex> monitor_lock(g_monitor_mutex);
            has_active_monitors = std::any_of(g_monitor_entries.begin(), g_monitor_entries.end(), [](const auto &entry) {
              return entry->state == MonitorEntryState::Active;
            });
          }
          if (!has_active_monitors) {
            g_watchdog_countdown.store(timeout_now);
            continue;
          }

          DWORD current = g_watchdog_countdown.load();
          if (current > 0) {
            if (g_watchdog_countdown.compare_exchange_strong(current, current - 1) && current == 1) {
              lock.unlock();
              DisconnectAllMonitors();
              lock.lock();
              g_watchdog_countdown.store(g_watchdog_timeout.load());
            }
          }
        }
        lock.unlock();
        DisconnectAllMonitors();
      } catch (...) {
      }
      {
        std::lock_guard<std::mutex> lock(g_watchdog_mutex);
        done->store(true, std::memory_order_release);
      }
      g_watchdog_cv.notify_all();
    });
  }

  /** @brief Idempotently signal and bound-wait the watchdog thread without disabling g_watchdog_timeout. */
  void StopWatchdog() {
    std::thread thread_to_join;
    std::shared_ptr<std::atomic<bool>> done;
    {
      std::lock_guard<std::mutex> lock(g_watchdog_mutex);
      g_watchdog_stop = true;
      if (g_watchdog_thread.joinable()) {
        thread_to_join = std::move(g_watchdog_thread);
        done = g_watchdog_done;
      }
    }
    g_watchdog_cv.notify_all();

    if (thread_to_join.joinable()) {
      bool finished = true;
      if (done) {
        std::unique_lock<std::mutex> lock(g_watchdog_mutex);
        finished = g_watchdog_cv.wait_for(lock, kStopWatchdogTimeout, [&done] {
          return done->load(std::memory_order_acquire);
        });
      }
      if (finished) {
        thread_to_join.join();
      } else {
        // Avoid exceeding UMDF's ~60s teardown timeout if IddCx stalled inside DisconnectAllMonitors.
        thread_to_join.detach();
      }
    } else {
      DisconnectAllMonitors();
    }
  }
}  // namespace

extern "C" DRIVER_INITIALIZE DriverEntry;

EVT_WDF_DRIVER_UNLOAD SideLanternVDDDriverUnload;
EVT_WDF_DRIVER_DEVICE_ADD SideLanternVDDDeviceAdd;
EVT_WDF_DEVICE_D0_ENTRY SideLanternVDDDeviceD0Entry;
EVT_WDF_DEVICE_SELF_MANAGED_IO_CLEANUP SideLanternVDDDeviceSelfManagedIoCleanup;

EVT_IDD_CX_ADAPTER_INIT_FINISHED SideLanternVDDAdapterInitFinished;
EVT_IDD_CX_ADAPTER_COMMIT_MODES SideLanternVDDAdapterCommitModes;

EVT_IDD_CX_PARSE_MONITOR_DESCRIPTION SideLanternVDDParseMonitorDescription;
EVT_IDD_CX_MONITOR_GET_DEFAULT_DESCRIPTION_MODES SideLanternVDDMonitorGetDefaultModes;
EVT_IDD_CX_MONITOR_QUERY_TARGET_MODES SideLanternVDDMonitorQueryModes;

EVT_IDD_CX_MONITOR_ASSIGN_SWAPCHAIN SideLanternVDDMonitorAssignSwapChain;
EVT_IDD_CX_MONITOR_UNASSIGN_SWAPCHAIN SideLanternVDDMonitorUnassignSwapChain;

EVT_IDD_CX_ADAPTER_QUERY_TARGET_INFO SideLanternVDDAdapterQueryTargetInfo;
EVT_IDD_CX_MONITOR_SET_DEFAULT_HDR_METADATA SideLanternVDDMonitorSetDefaultHdrMetadata;
EVT_IDD_CX_PARSE_MONITOR_DESCRIPTION2 SideLanternVDDParseMonitorDescription2;
EVT_IDD_CX_MONITOR_QUERY_TARGET_MODES2 SideLanternVDDMonitorQueryModes2;
EVT_IDD_CX_ADAPTER_COMMIT_MODES2 SideLanternVDDAdapterCommitModes2;

EVT_IDD_CX_MONITOR_SET_GAMMA_RAMP SideLanternVDDMonitorSetGammaRamp;

VOID SideLanternVDDIoDeviceControl(
  _In_ WDFDEVICE device,
  _In_ WDFREQUEST request,
  _In_ size_t output_buffer_length,
  _In_ size_t input_buffer_length,
  _In_ ULONG io_control_code
);

extern "C" BOOL WINAPI DllMain(
  _In_ HINSTANCE instance,
  _In_ UINT reason,
  _In_opt_ LPVOID reserved
) {
  UNREFERENCED_PARAMETER(instance);
  UNREFERENCED_PARAMETER(reason);
  UNREFERENCED_PARAMETER(reserved);
  return TRUE;
}

_Use_decl_annotations_
extern "C" NTSTATUS DriverEntry(
  PDRIVER_OBJECT driver_object,
  PUNICODE_STRING registry_path
) {
  try {
    LoadSettings();

    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);

    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, SideLanternVDDDeviceAdd);
    config.EvtDriverUnload = SideLanternVDDDriverUnload;

    const NTSTATUS status = WdfDriverCreate(driver_object, registry_path, &attributes, &config, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    return status;
  } catch (...) {
    return STATUS_UNSUCCESSFUL;
  }
}

_Use_decl_annotations_
void SideLanternVDDDriverUnload(_In_ WDFDRIVER driver) {
  UNREFERENCED_PARAMETER(driver);
  try {
    // Idempotent safety net; primary teardown runs earlier in EvtDeviceSelfManagedIoCleanup.
    StopWatchdog();
  } catch (...) {
  }
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDDeviceAdd(WDFDRIVER driver, PWDFDEVICE_INIT device_init) {
  UNREFERENCED_PARAMETER(driver);
  try {

  WDF_PNPPOWER_EVENT_CALLBACKS pnp_power_callbacks;
  WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp_power_callbacks);
  pnp_power_callbacks.EvtDeviceD0Entry = SideLanternVDDDeviceD0Entry;
  pnp_power_callbacks.EvtDeviceSelfManagedIoCleanup = SideLanternVDDDeviceSelfManagedIoCleanup;
  WdfDeviceInitSetPnpPowerEventCallbacks(device_init, &pnp_power_callbacks);

  IDD_CX_CLIENT_CONFIG idd_config;
  IDD_CX_CLIENT_CONFIG_INIT(&idd_config);

  idd_config.EvtIddCxDeviceIoControl = SideLanternVDDIoDeviceControl;
  idd_config.EvtIddCxAdapterInitFinished = SideLanternVDDAdapterInitFinished;
  idd_config.EvtIddCxMonitorGetDefaultDescriptionModes = SideLanternVDDMonitorGetDefaultModes;
  idd_config.EvtIddCxMonitorAssignSwapChain = SideLanternVDDMonitorAssignSwapChain;
  idd_config.EvtIddCxMonitorUnassignSwapChain = SideLanternVDDMonitorUnassignSwapChain;

  if (IDD_IS_FIELD_AVAILABLE(IDD_CX_CLIENT_CONFIG, EvtIddCxAdapterQueryTargetInfo)) {
    g_is_hdr_supported = true;
    idd_config.EvtIddCxAdapterQueryTargetInfo = SideLanternVDDAdapterQueryTargetInfo;
    idd_config.EvtIddCxMonitorSetDefaultHdrMetaData = SideLanternVDDMonitorSetDefaultHdrMetadata;
    idd_config.EvtIddCxParseMonitorDescription2 = SideLanternVDDParseMonitorDescription2;
    idd_config.EvtIddCxMonitorQueryTargetModes2 = SideLanternVDDMonitorQueryModes2;
    idd_config.EvtIddCxAdapterCommitModes2 = SideLanternVDDAdapterCommitModes2;
    idd_config.EvtIddCxMonitorSetGammaRamp = SideLanternVDDMonitorSetGammaRamp;
  } else {
    g_is_hdr_supported = false;
    idd_config.EvtIddCxParseMonitorDescription = SideLanternVDDParseMonitorDescription;
    idd_config.EvtIddCxMonitorQueryTargetModes = SideLanternVDDMonitorQueryModes;
    idd_config.EvtIddCxAdapterCommitModes = SideLanternVDDAdapterCommitModes;
  }

  NTSTATUS status = IddCxDeviceInitConfig(device_init, &idd_config);
  if (!NT_SUCCESS(status)) {
    return status;
  }

  WDF_OBJECT_ATTRIBUTES attr;
  WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, IndirectDeviceContextWrapper);
  attr.EvtCleanupCallback = [](WDFOBJECT object) {
    auto *wrapper = WdfObjectGet_IndirectDeviceContextWrapper(object);
    if (wrapper) {
      wrapper->Cleanup();
    }
  };

  WDFDEVICE device = nullptr;
  status = WdfDeviceCreate(&device_init, &attr, &device);
  if (!NT_SUCCESS(status)) {
    return status;
  }

  status = WdfDeviceCreateDeviceInterface(device, &SLVDD_INTERFACE_GUID, nullptr);
  if (!NT_SUCCESS(status)) {
    return status;
  }

  status = IddCxDeviceInitialize(device);
  if (!NT_SUCCESS(status)) {
    return status;
  }

  auto *device_ctx = new (std::nothrow) IndirectDeviceContext(device);
  if (!device_ctx) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  auto *wrapper = WdfObjectGet_IndirectDeviceContextWrapper(device);
  wrapper->pContext = device_ctx;
  StartWatchdog();
  return STATUS_SUCCESS;
  } catch (...) {
    return STATUS_UNSUCCESSFUL;
  }
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDDeviceD0Entry(WDFDEVICE device, WDF_POWER_DEVICE_STATE previous_state) {
  UNREFERENCED_PARAMETER(previous_state);
  try {
    auto *wrapper = WdfObjectGet_IndirectDeviceContextWrapper(device);
    if (wrapper && wrapper->pContext) {
      wrapper->pContext->InitAdapter();
    }
    return STATUS_SUCCESS;
  } catch (...) {
    return STATUS_UNSUCCESSFUL;
  }
}

_Use_decl_annotations_
void SideLanternVDDDeviceSelfManagedIoCleanup(WDFDEVICE device) {
  UNREFERENCED_PARAMETER(device);
  try {
    // Depart monitors and stop the watchdog before the WDF device/adapter objects are torn down.
    StopWatchdog();
  } catch (...) {
  }
}

Direct3DDevice::Direct3DDevice(LUID adapter_luid) :
    AdapterLuid(adapter_luid) {
}

Direct3DDevice::Direct3DDevice() = default;

HRESULT Direct3DDevice::Init() {
  HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&DxgiFactory));
  if (FAILED(hr)) {
    return hr;
  }

  hr = DxgiFactory->EnumAdapterByLuid(AdapterLuid, IID_PPV_ARGS(&Adapter));
  if (FAILED(hr)) {
    return hr;
  }

  return D3D11CreateDevice(
    Adapter.Get(),
    D3D_DRIVER_TYPE_UNKNOWN,
    nullptr,
    D3D11_CREATE_DEVICE_BGRA_SUPPORT,
    nullptr,
    0,
    D3D11_SDK_VERSION,
    &Device,
    nullptr,
    &DeviceContext
  );
}

SwapChainProcessor::SwapChainProcessor(
  IDDCX_SWAPCHAIN swap_chain,
  std::shared_ptr<Direct3DDevice> device,
  HANDLE new_frame_event
) :
    m_hSwapChain(swap_chain),
    m_Device(std::move(device)),
    m_hAvailableBufferEvent(new_frame_event) {
  m_hTerminateEvent.Attach(CreateEventW(nullptr, TRUE, FALSE, nullptr));
  if (m_hTerminateEvent.IsValid()) {
    m_hThread.Attach(CreateThread(nullptr, 0, RunThread, this, 0, nullptr));
  }
}

bool SwapChainProcessor::IsStarted() const noexcept {
  return m_hThread.IsValid();
}

void SwapChainProcessor::DetachSwapChainWithoutDelete() noexcept {
  m_hSwapChain.store(nullptr, std::memory_order_release);
}

bool SwapChainProcessor::IsTerminateRequested() const noexcept {
  if (m_terminateRequested.load(std::memory_order_acquire)) {
    return true;
  }
  return m_hTerminateEvent.IsValid() && WaitForSingleObject(m_hTerminateEvent.Get(), 0) == WAIT_OBJECT_0;
}

void SwapChainProcessor::DeleteSwapChainOnce() noexcept {
  IDDCX_SWAPCHAIN swap_chain = m_hSwapChain.exchange(nullptr, std::memory_order_acq_rel);
  if (swap_chain != nullptr) {
    WdfObjectDelete(static_cast<WDFOBJECT>(swap_chain));
  }
}

SwapChainProcessor::~SwapChainProcessor() {
  m_terminateRequested.store(true, std::memory_order_release);
  if (m_hTerminateEvent.IsValid()) {
    SetEvent(m_hTerminateEvent.Get());
  }
  if (m_hThread.IsValid()) {
    WaitForSingleObject(m_hThread.Get(), INFINITE);
  }
  // Delete the swap-chain strictly on this thread once the worker has exited (or never started).
  DeleteSwapChainOnce();
}

DWORD CALLBACK SwapChainProcessor::RunThread(LPVOID argument) {
  try {
    reinterpret_cast<SwapChainProcessor *>(argument)->Run();
  } catch (...) {
  }
  return 0;
}

void SwapChainProcessor::Run() {
  DWORD av_task = 0;
  HANDLE av_task_handle = AvSetMmThreadCharacteristicsW(L"DisplayPostProcessing", &av_task);

  RunCore();

  // Only delete m_hSwapChain on the worker thread for self-initiated error exits;
  // when termination was requested, ~SwapChainProcessor() deletes it after WaitForSingleObject.
  if (!m_terminateRequested.load(std::memory_order_acquire)) {
    DeleteSwapChainOnce();
  }

  if (av_task_handle != nullptr) {
    AvRevertMmThreadCharacteristics(av_task_handle);
  }
}

void SwapChainProcessor::RunCore() {
  if (IsTerminateRequested()) {
    return;
  }

  ComPtr<IDXGIDevice> dxgi_device;
  HRESULT hr = m_Device->Device.As(&dxgi_device);
  if (FAILED(hr) || IsTerminateRequested()) {
    return;
  }

  IDDCX_SWAPCHAIN swap_chain = m_hSwapChain.load(std::memory_order_acquire);
  if (swap_chain == nullptr) {
    return;
  }

  IDARG_IN_SWAPCHAINSETDEVICE set_device = {};
  set_device.pDevice = dxgi_device.Get();
  hr = IddCxSwapChainSetDevice(swap_chain, &set_device);
  if (FAILED(hr)) {
    return;
  }

  for (;;) {
    if (IsTerminateRequested()) {
      break;
    }

    swap_chain = m_hSwapChain.load(std::memory_order_acquire);
    if (swap_chain == nullptr) {
      break;
    }

    ComPtr<IDXGIResource> acquired_buffer;
    IDXGIResource *surface = nullptr;

    if (IDD_IS_FUNCTION_AVAILABLE(IddCxSwapChainReleaseAndAcquireBuffer2)) {
      IDARG_IN_RELEASEANDACQUIREBUFFER2 in_args = {};
      in_args.Size = sizeof(in_args);
      IDARG_OUT_RELEASEANDACQUIREBUFFER2 out_args = {};
      hr = IddCxSwapChainReleaseAndAcquireBuffer2(swap_chain, &in_args, &out_args);
      surface = out_args.MetaData.pSurface;
    } else {
      IDARG_OUT_RELEASEANDACQUIREBUFFER out_args = {};
      hr = IddCxSwapChainReleaseAndAcquireBuffer(swap_chain, &out_args);
      surface = out_args.MetaData.pSurface;
    }

    if (hr == E_PENDING) {
      if (IsTerminateRequested()) {
        break;
      }
      HANDLE wait_handles[] = {
        m_hAvailableBufferEvent,
        m_hTerminateEvent.Get()
      };
      const DWORD wait_result = WaitForMultipleObjects(ARRAYSIZE(wait_handles), wait_handles, FALSE, INFINITE);
      if (wait_result == WAIT_OBJECT_0 && !IsTerminateRequested()) {
        continue;
      }
      break;
    }

    if (SUCCEEDED(hr)) {
      acquired_buffer.Attach(surface);
      acquired_buffer.Reset();

      if (IsTerminateRequested()) {
        break;
      }

      hr = IddCxSwapChainFinishedProcessingFrame(swap_chain);
      if (FAILED(hr)) {
        break;
      }
    } else {
      break;
    }
  }
}

IndirectDeviceContext::IndirectDeviceContext(_In_ WDFDEVICE wdf_device) :
    m_WdfDevice(wdf_device) {
  std::lock_guard<std::mutex> lock(g_monitor_mutex);
  while (!g_free_connector_slots.empty()) {
    g_free_connector_slots.pop();
  }
  g_monitor_entries.clear();
  for (UINT i = 0; i < g_max_virtual_monitor_count; ++i) {
    g_free_connector_slots.push(i);
  }
}

IndirectDeviceContext::~IndirectDeviceContext() = default;

void IndirectDeviceContext::InitAdapter() {
  // EvtDeviceD0Entry fires again on sleep/resume (D3 -> D0); initialize the adapter only once.
  if (m_Adapter.load(std::memory_order_acquire) != nullptr) {
    return;
  }

  IDDCX_ADAPTER_CAPS adapter_caps = {};
  adapter_caps.Size = sizeof(adapter_caps);

  if (IDD_IS_FUNCTION_AVAILABLE(IddCxSwapChainReleaseAndAcquireBuffer2)) {
    adapter_caps.Flags = IDDCX_ADAPTER_FLAGS_CAN_PROCESS_FP16;
  }

  adapter_caps.MaxMonitorsSupported = g_max_virtual_monitor_count;
  adapter_caps.EndPointDiagnostics.Size = sizeof(adapter_caps.EndPointDiagnostics);
  adapter_caps.EndPointDiagnostics.GammaSupport = IDDCX_FEATURE_IMPLEMENTATION_NONE;
  adapter_caps.EndPointDiagnostics.TransmissionType = IDDCX_TRANSMISSION_TYPE_WIRED_OTHER;

  adapter_caps.EndPointDiagnostics.pEndPointFriendlyName = L"SideLantern Virtual Display Adapter";
  adapter_caps.EndPointDiagnostics.pEndPointManufacturerName = L"SideLantern";
  adapter_caps.EndPointDiagnostics.pEndPointModelName = L"SideLanternVDD";

  IDDCX_ENDPOINT_VERSION version = {};
  version.Size = sizeof(version);
  version.MajorVer = 1;
  adapter_caps.EndPointDiagnostics.pFirmwareVersion = &version;
  adapter_caps.EndPointDiagnostics.pHardwareVersion = &version;

  WDF_OBJECT_ATTRIBUTES attr;
  WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, IndirectDeviceContextWrapper);

  IDARG_IN_ADAPTER_INIT adapter_init = {};
  adapter_init.WdfDevice = m_WdfDevice;
  adapter_init.pCaps = &adapter_caps;
  adapter_init.ObjectAttributes = &attr;

  IDARG_OUT_ADAPTER_INIT adapter_init_out = {};
  const NTSTATUS status = IddCxAdapterInitAsync(&adapter_init, &adapter_init_out);
  if (NT_SUCCESS(status)) {
    m_Adapter.store(adapter_init_out.AdapterObject, std::memory_order_release);
    auto *wrapper = WdfObjectGet_IndirectDeviceContextWrapper(adapter_init_out.AdapterObject);
    wrapper->pContext = this;
  }
}

void IndirectDeviceContext::SetRenderAdapter(const LUID &adapter_luid) {
  IDDCX_ADAPTER adapter = m_Adapter.load(std::memory_order_acquire);
  if (adapter == nullptr) {
    return;
  }
  IDARG_IN_ADAPTERSETRENDERADAPTER in_args = {};
  in_args.PreferredRenderAdapter = adapter_luid;
  IddCxAdapterSetRenderAdapter(adapter, &in_args);
}

NTSTATUS IndirectDeviceContext::CreateMonitor(
  const GUID &container_id,
  const VirtualMonitorMode &preferred_mode,
  uint8_t *edid_data,
  LUID &out_adapter_luid,
  UINT &out_target_id
) {
  IDDCX_ADAPTER adapter = m_Adapter.load(std::memory_order_acquire);
  if (adapter == nullptr) {
    FreeEdidIfHeap(edid_data);
    return STATUS_DEVICE_NOT_READY;
  }

  // Phase 1: Reserve connector slot and register PendingArrival entry so ParseMonitorDescription*
  // can look up preferredMode synchronously during IddCxMonitorArrival without deadlocking.
  std::shared_ptr<MonitorEntry> entry;
  UINT connector_index = 0;
  {
    std::lock_guard<std::mutex> lock(g_monitor_mutex);
    for (const auto &existing : g_monitor_entries) {
      if (IsEqualGUID(existing->monitorGuid, container_id)) {
        if (existing->state == MonitorEntryState::Active) {
          out_adapter_luid = existing->adapterLuid;
          out_target_id = existing->targetId;
          FreeEdidIfHeap(edid_data);
          return STATUS_SUCCESS;
        }
        FreeEdidIfHeap(edid_data);
        return STATUS_DEVICE_BUSY;
      }
    }

    if (g_free_connector_slots.empty()) {
      FreeEdidIfHeap(edid_data);
      return STATUS_TOO_MANY_NODES;
    }

    connector_index = g_free_connector_slots.front();
    g_free_connector_slots.pop();

    entry = std::make_shared<MonitorEntry>();
    entry->connectorId = connector_index;
    entry->monitorGuid = container_id;
    entry->pEdidData = edid_data;
    entry->preferredMode = preferred_mode;
    entry->state = MonitorEntryState::PendingArrival;
    g_monitor_entries.push_back(entry);
  }

  auto rollback_pending = [&entry, edid_data]() {
    std::lock_guard<std::mutex> lock(g_monitor_mutex);
    ReleaseMonitorEntryLocked(entry);
    FreeEdidIfHeap(edid_data);
  };

  // Phase 2: Invoke IddCxMonitorCreate and IddCxMonitorArrival strictly unlocked.
  WDF_OBJECT_ATTRIBUTES attr;
  WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, IndirectMonitorContextWrapper);
  attr.EvtCleanupCallback = [](WDFOBJECT object) {
    auto *wrapper = WdfObjectGet_IndirectMonitorContextWrapper(object);
    if (wrapper) {
      wrapper->Cleanup();
    }
  };

  IDDCX_MONITOR_INFO monitor_info = {};
  monitor_info.Size = sizeof(monitor_info);
  monitor_info.MonitorType = DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI;
  monitor_info.ConnectorIndex = connector_index;
  monitor_info.MonitorDescription.Size = sizeof(monitor_info.MonitorDescription);
  monitor_info.MonitorDescription.Type = IDDCX_MONITOR_DESCRIPTION_TYPE_EDID;
  monitor_info.MonitorDescription.DataSize = sizeof(g_slvdd_edid_base);
  monitor_info.MonitorDescription.pData = edid_data;
  monitor_info.MonitorContainerId = container_id;

  IDARG_IN_MONITORCREATE monitor_create = {};
  monitor_create.ObjectAttributes = &attr;
  monitor_create.pMonitorInfo = &monitor_info;

  IDARG_OUT_MONITORCREATE monitor_create_out = {};
  NTSTATUS status = IddCxMonitorCreate(adapter, &monitor_create, &monitor_create_out);
  if (!NT_SUCCESS(status)) {
    rollback_pending();
    return status;
  }

  auto *ctx = new (std::nothrow) IndirectMonitorContext(monitor_create_out.MonitorObject, entry);
  if (!ctx) {
    rollback_pending();
    WdfObjectDelete(monitor_create_out.MonitorObject);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  // Ownership of edid_data transfers to ctx.
  ctx->pEdidData = edid_data;
  ctx->preferredMode = preferred_mode;
  ctx->m_Adapter = adapter;
  auto *wrapper = WdfObjectGet_IndirectMonitorContextWrapper(monitor_create_out.MonitorObject);
  wrapper->pContext = ctx;

  IDARG_OUT_MONITORARRIVAL arrival_out = {};
  status = IddCxMonitorArrival(monitor_create_out.MonitorObject, &arrival_out);
  if (!NT_SUCCESS(status)) {
    // ReleaseMonitorEntryLocked is idempotent; do not dereference ctx in case WDF already cleaned it up.
    {
      std::lock_guard<std::mutex> lock(g_monitor_mutex);
      ReleaseMonitorEntryLocked(entry);
    }
    WdfObjectDelete(monitor_create_out.MonitorObject);
    return status;
  }

  // Phase 3: Finalize entry as Active.
  {
    std::lock_guard<std::mutex> lock(g_monitor_mutex);
    entry->monitorHandle = monitor_create_out.MonitorObject;
    entry->adapterLuid = arrival_out.OsAdapterLuid;
    entry->targetId = arrival_out.OsTargetId;
    entry->state = MonitorEntryState::Active;
  }

  out_adapter_luid = arrival_out.OsAdapterLuid;
  out_target_id = arrival_out.OsTargetId;
  return STATUS_SUCCESS;
}

void IndirectDeviceContext::CreateTestMonitor() {
  UINT idx_val = 0;
  {
    std::lock_guard<std::mutex> lock(g_monitor_mutex);
    if (g_free_connector_slots.empty()) {
      return;
    }
    idx_val = g_free_connector_slots.front();
  }

  const std::string serial_str = "SLVTEST" + std::to_string(idx_val);
  const std::string display_name = "SLVDD #" + std::to_string(idx_val);
  GUID container_id = {};
  CoCreateGuid(&container_id);

  uint8_t *edid_data = GenerateEdid(
    container_id.Data1,
    serial_str.c_str(),
    serial_str.size(),
    display_name.c_str(),
    display_name.size()
  );

  const VirtualMonitorMode mode {1920, 1080, 60000};
  LUID adapter_luid {};
  UINT target_id = 0;
  CreateMonitor(container_id, mode, edid_data, adapter_luid, target_id);
}

IndirectMonitorContext::IndirectMonitorContext(_In_ IDDCX_MONITOR monitor, std::shared_ptr<MonitorEntry> entry) :
    m_Monitor(monitor),
    m_entry(std::move(entry)) {
}

IndirectMonitorContext::~IndirectMonitorContext() {
  PrepareForDeparture();
  if (m_entry) {
    std::lock_guard<std::mutex> lock(g_monitor_mutex);
    ReleaseMonitorEntryLocked(m_entry);
    m_entry.reset();
  }
  FreeEdidIfHeap(pEdidData);
  pEdidData = nullptr;
}

IDDCX_MONITOR IndirectMonitorContext::GetMonitor() const noexcept {
  return m_Monitor;
}

void IndirectMonitorContext::PrepareForDeparture() {
  std::unique_ptr<SwapChainProcessor> to_stop;
  {
    std::lock_guard<std::mutex> lock(m_swapchainMutex);
    m_departing = true;
    to_stop = std::move(m_ProcessingThread);
    if (to_stop) {
      ++m_activeStops;
    }
  }
  if (to_stop) {
    ActiveStopGuard guard {m_swapchainMutex, m_swapchainCv, m_activeStops};
    // Destroy outside m_swapchainMutex so the worker exits and swap-chain deletes before IddCxMonitorDeparture.
    to_stop.reset();
  }
  // Wait for any concurrent UnassignSwapChain/AssignSwapChain stop executing outside m_swapchainMutex.
  std::unique_lock<std::mutex> lock(m_swapchainMutex);
  m_swapchainCv.wait(lock, [this] {
    return m_activeStops == 0;
  });
}

void IndirectMonitorContext::CancelDeparture() {
  std::lock_guard<std::mutex> lock(m_swapchainMutex);
  m_departing = false;
}

NTSTATUS IndirectMonitorContext::AssignSwapChain(
  const IDDCX_MONITOR &monitor_object,
  const IDDCX_SWAPCHAIN &swap_chain,
  const LUID &render_adapter,
  const HANDLE &new_frame_event
) {
  std::unique_ptr<SwapChainProcessor> old_processor;
  {
    std::lock_guard<std::mutex> lock(m_swapchainMutex);
    if (m_departing) {
      // Per IddCx 1.4+ contract, abandon without deleting swap_chain while departing.
      return STATUS_GRAPHICS_INDIRECT_DISPLAY_ABANDON_SWAPCHAIN;
    }
    old_processor = std::move(m_ProcessingThread);
    if (old_processor) {
      ++m_activeStops;
    }
  }
  if (old_processor) {
    ActiveStopGuard guard {m_swapchainMutex, m_swapchainCv, m_activeStops};
    old_processor.reset();
  }

  auto device = std::make_shared<Direct3DDevice>(render_adapter);
  if (FAILED(device->Init())) {
    // Per IddCx 1.4+ contract, return ABANDON_SWAPCHAIN without deleting swap_chain on init failure.
    return STATUS_GRAPHICS_INDIRECT_DISPLAY_ABANDON_SWAPCHAIN;
  }

  {
    std::lock_guard<std::mutex> lock(m_swapchainMutex);
    if (m_departing) {
      return STATUS_GRAPHICS_INDIRECT_DISPLAY_ABANDON_SWAPCHAIN;
    }
    auto next_processor = std::make_unique<SwapChainProcessor>(swap_chain, std::move(device), new_frame_event);
    if (!next_processor->IsStarted()) {
      // Do not delete swap_chain when returning ABANDON_SWAPCHAIN (IddCx 1.4+ contract).
      next_processor->DetachSwapChainWithoutDelete();
      return STATUS_GRAPHICS_INDIRECT_DISPLAY_ABANDON_SWAPCHAIN;
    }
    m_ProcessingThread = std::move(next_processor);
  }

  if (!m_hCursorEvent.IsValid()) {
    // Unnamed per-monitor event avoids cross-monitor collisions and handle leaks.
    m_hCursorEvent.Attach(CreateEventW(nullptr, FALSE, FALSE, nullptr));
  }
  if (!m_hCursorEvent.IsValid()) {
    return STATUS_SUCCESS;
  }

  IDDCX_CURSOR_CAPS cursor_info = {};
  cursor_info.Size = sizeof(cursor_info);
  cursor_info.ColorXorCursorSupport = IDDCX_XOR_CURSOR_SUPPORT_FULL;
  cursor_info.AlphaCursorSupport = TRUE;
  cursor_info.MaxX = 128;
  cursor_info.MaxY = 128;

  IDARG_IN_SETUP_HWCURSOR hw_cursor = {};
  hw_cursor.CursorInfo = cursor_info;
  hw_cursor.hNewCursorDataAvailable = m_hCursorEvent.Get();

  IddCxMonitorSetupHardwareCursor(monitor_object, &hw_cursor);
  return STATUS_SUCCESS;
}

void IndirectMonitorContext::UnassignSwapChain() {
  std::unique_ptr<SwapChainProcessor> to_stop;
  {
    std::lock_guard<std::mutex> lock(m_swapchainMutex);
    to_stop = std::move(m_ProcessingThread);
    if (to_stop) {
      ++m_activeStops;
    }
  }
  if (to_stop) {
    ActiveStopGuard guard {m_swapchainMutex, m_swapchainCv, m_activeStops};
    to_stop.reset();
  }
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDAdapterInitFinished(IDDCX_ADAPTER adapter_object, const IDARG_IN_ADAPTER_INIT_FINISHED *in_args) {
  try {
    if (NT_SUCCESS(in_args->AdapterInitStatus)) {
      ResolveConfiguredRenderAdapter();

      LUID adapter_luid {};
      bool should_set = false;
      {
        std::lock_guard<std::mutex> lock(g_adapter_mutex);
        if (g_preferred_adapter_changed) {
          adapter_luid = g_preferred_adapter_luid;
          g_preferred_adapter_changed = false;
          g_preferred_adapter_attempts = 0;
          should_set = true;
        }
      }
      if (should_set) {
        IDARG_IN_ADAPTERSETRENDERADAPTER set_args = {};
        set_args.PreferredRenderAdapter = adapter_luid;
        IddCxAdapterSetRenderAdapter(adapter_object, &set_args);
      }

      if (g_test_mode) {
        auto *wrapper = WdfObjectGet_IndirectDeviceContextWrapper(adapter_object);
        if (wrapper && wrapper->pContext) {
          for (size_t i = 0; i < 3; ++i) {
            wrapper->pContext->CreateTestMonitor();
          }
        }
      }
    }

    return in_args->AdapterInitStatus;
  } catch (...) {
    return STATUS_UNSUCCESSFUL;
  }
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDAdapterCommitModes(IDDCX_ADAPTER adapter_object, const IDARG_IN_COMMITMODES *in_args) {
  UNREFERENCED_PARAMETER(adapter_object);
  UNREFERENCED_PARAMETER(in_args);
  return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDAdapterCommitModes2(IDDCX_ADAPTER adapter_object, const IDARG_IN_COMMITMODES2 *in_args) {
  UNREFERENCED_PARAMETER(adapter_object);
  UNREFERENCED_PARAMETER(in_args);
  return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDParseMonitorDescription(
  const IDARG_IN_PARSEMONITORDESCRIPTION *in_args,
  IDARG_OUT_PARSEMONITORDESCRIPTION *out_args
) {
  try {
    if (in_args->MonitorDescription.DataSize != sizeof(g_slvdd_edid_base)) {
      return STATUS_INVALID_PARAMETER;
    }

    VirtualMonitorMode preferred {};
    const bool has_preferred = LookupPreferredModeByEdid(
      in_args->MonitorDescription.pData,
      in_args->MonitorDescription.DataSize,
      preferred
    );

    UINT preferred_idx = 0;
    const std::vector<VirtualMonitorMode> modes = BuildMonitorModeList(has_preferred ? &preferred : nullptr, preferred_idx);
    out_args->MonitorModeBufferOutputCount = static_cast<UINT>(modes.size());
    out_args->PreferredMonitorModeIdx = preferred_idx;

    if (in_args->MonitorModeBufferInputCount < out_args->MonitorModeBufferOutputCount) {
      return in_args->MonitorModeBufferInputCount > 0 ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
    }

    for (size_t i = 0; i < modes.size(); ++i) {
      in_args->pMonitorModes[i] = CreateIddCxMonitorMode(
        modes[i].Width,
        modes[i].Height,
        modes[i].VSync,
        IDDCX_MONITOR_MODE_ORIGIN_MONITORDESCRIPTOR
      );
    }
    return STATUS_SUCCESS;
  } catch (...) {
    return STATUS_UNSUCCESSFUL;
  }
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDParseMonitorDescription2(
  const IDARG_IN_PARSEMONITORDESCRIPTION2 *in_args,
  IDARG_OUT_PARSEMONITORDESCRIPTION *out_args
) {
  try {
    if (in_args->MonitorDescription.DataSize != sizeof(g_slvdd_edid_base)) {
      return STATUS_INVALID_PARAMETER;
    }

    VirtualMonitorMode preferred {};
    const bool has_preferred = LookupPreferredModeByEdid(
      in_args->MonitorDescription.pData,
      in_args->MonitorDescription.DataSize,
      preferred
    );

    UINT preferred_idx = 0;
    const std::vector<VirtualMonitorMode> modes = BuildMonitorModeList(has_preferred ? &preferred : nullptr, preferred_idx);
    out_args->MonitorModeBufferOutputCount = static_cast<UINT>(modes.size());
    out_args->PreferredMonitorModeIdx = preferred_idx;

    if (in_args->MonitorModeBufferInputCount < out_args->MonitorModeBufferOutputCount) {
      return in_args->MonitorModeBufferInputCount > 0 ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
    }

    for (size_t i = 0; i < modes.size(); ++i) {
      in_args->pMonitorModes[i] = CreateIddCxMonitorMode2(
        modes[i].Width,
        modes[i].Height,
        modes[i].VSync,
        IDDCX_MONITOR_MODE_ORIGIN_MONITORDESCRIPTOR
      );
    }
    return STATUS_SUCCESS;
  } catch (...) {
    return STATUS_UNSUCCESSFUL;
  }
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDMonitorGetDefaultModes(
  IDDCX_MONITOR monitor_object,
  const IDARG_IN_GETDEFAULTDESCRIPTIONMODES *in_args,
  IDARG_OUT_GETDEFAULTDESCRIPTIONMODES *out_args
) {
  UNREFERENCED_PARAMETER(monitor_object);

  const UINT base_count = static_cast<UINT>(ARRAYSIZE(kDefaultModes));
  out_args->DefaultMonitorModeBufferOutputCount = base_count;
  out_args->PreferredMonitorModeIdx = 1;

  if (in_args->DefaultMonitorModeBufferInputCount == 0) {
    return STATUS_SUCCESS;
  }
  if (in_args->DefaultMonitorModeBufferInputCount < base_count) {
    return STATUS_BUFFER_TOO_SMALL;
  }

  for (UINT i = 0; i < base_count; ++i) {
    in_args->pDefaultMonitorModes[i] = CreateIddCxMonitorMode(
      kDefaultModes[i].Width,
      kDefaultModes[i].Height,
      kDefaultModes[i].VSync,
      IDDCX_MONITOR_MODE_ORIGIN_DRIVER
    );
  }
  return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDMonitorQueryModes(
  IDDCX_MONITOR monitor_object,
  const IDARG_IN_QUERYTARGETMODES *in_args,
  IDARG_OUT_QUERYTARGETMODES *out_args
) {
  try {
    auto *wrapper = WdfObjectGet_IndirectMonitorContextWrapper(monitor_object);
    const VirtualMonitorMode preferred = (wrapper && wrapper->pContext) ? wrapper->pContext->preferredMode : VirtualMonitorMode {};
    const bool has_preferred = preferred.Width > 0 && preferred.Height > 0 && preferred.VSync > 0;

    UINT preferred_idx = 0;
    const std::vector<VirtualMonitorMode> modes = BuildMonitorModeList(has_preferred ? &preferred : nullptr, preferred_idx);
    out_args->TargetModeBufferOutputCount = static_cast<UINT>(modes.size());

    if (in_args->TargetModeBufferInputCount < out_args->TargetModeBufferOutputCount) {
      return in_args->TargetModeBufferInputCount == 0 ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
    }

    for (size_t i = 0; i < modes.size(); ++i) {
      in_args->pTargetModes[i] = CreateIddCxTargetMode(modes[i].Width, modes[i].Height, modes[i].VSync);
    }
    return STATUS_SUCCESS;
  } catch (...) {
    return STATUS_UNSUCCESSFUL;
  }
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDMonitorQueryModes2(
  IDDCX_MONITOR monitor_object,
  const IDARG_IN_QUERYTARGETMODES2 *in_args,
  IDARG_OUT_QUERYTARGETMODES *out_args
) {
  try {
    auto *wrapper = WdfObjectGet_IndirectMonitorContextWrapper(monitor_object);
    const VirtualMonitorMode preferred = (wrapper && wrapper->pContext) ? wrapper->pContext->preferredMode : VirtualMonitorMode {};
    const bool has_preferred = preferred.Width > 0 && preferred.Height > 0 && preferred.VSync > 0;

    UINT preferred_idx = 0;
    const std::vector<VirtualMonitorMode> modes = BuildMonitorModeList(has_preferred ? &preferred : nullptr, preferred_idx);
    out_args->TargetModeBufferOutputCount = static_cast<UINT>(modes.size());

    if (in_args->TargetModeBufferInputCount < out_args->TargetModeBufferOutputCount) {
      return in_args->TargetModeBufferInputCount == 0 ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
    }

    for (size_t i = 0; i < modes.size(); ++i) {
      in_args->pTargetModes[i] = CreateIddCxTargetMode2(modes[i].Width, modes[i].Height, modes[i].VSync);
    }
    return STATUS_SUCCESS;
  } catch (...) {
    return STATUS_UNSUCCESSFUL;
  }
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDMonitorAssignSwapChain(IDDCX_MONITOR monitor_object, const IDARG_IN_SETSWAPCHAIN *in_args) {
  try {
    auto *wrapper = WdfObjectGet_IndirectMonitorContextWrapper(monitor_object);
    if (!wrapper || !wrapper->pContext) {
      // Per IddCx 1.4+ contract, return STATUS_GRAPHICS_INDIRECT_DISPLAY_ABANDON_SWAPCHAIN without deleting hSwapChain.
      return STATUS_GRAPHICS_INDIRECT_DISPLAY_ABANDON_SWAPCHAIN;
    }

    LUID preferred_luid {};
    bool retry_preferred = false;
    {
      std::lock_guard<std::mutex> lock(g_adapter_mutex);
      if (g_preferred_adapter_changed) {
        if (std::memcmp(&in_args->RenderAdapterLuid, &g_preferred_adapter_luid, sizeof(LUID)) != 0) {
          if (g_preferred_adapter_attempts < kMaxPreferredAdapterAttempts) {
            preferred_luid = g_preferred_adapter_luid;
            ++g_preferred_adapter_attempts;
            retry_preferred = true;
          } else {
            // Bound retries so an unavailable GPU LUID cannot loop ABANDON_SWAPCHAIN forever.
            g_preferred_adapter_changed = false;
            g_preferred_adapter_attempts = 0;
          }
        } else {
          g_preferred_adapter_changed = false;
          g_preferred_adapter_attempts = 0;
        }
      }
    }

    if (retry_preferred) {
      IDDCX_ADAPTER adapter = wrapper->pContext->m_Adapter;
      if (adapter != nullptr) {
        IDARG_IN_ADAPTERSETRENDERADAPTER set_args = {};
        set_args.PreferredRenderAdapter = preferred_luid;
        // Never hold g_adapter_mutex across IddCxAdapterSetRenderAdapter.
        IddCxAdapterSetRenderAdapter(adapter, &set_args);
      }
      return STATUS_GRAPHICS_INDIRECT_DISPLAY_ABANDON_SWAPCHAIN;
    }

    return wrapper->pContext->AssignSwapChain(
      monitor_object,
      in_args->hSwapChain,
      in_args->RenderAdapterLuid,
      in_args->hNextSurfaceAvailable
    );
  } catch (...) {
    return STATUS_GRAPHICS_INDIRECT_DISPLAY_ABANDON_SWAPCHAIN;
  }
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDMonitorUnassignSwapChain(IDDCX_MONITOR monitor_object) {
  try {
    auto *wrapper = WdfObjectGet_IndirectMonitorContextWrapper(monitor_object);
    if (wrapper && wrapper->pContext) {
      wrapper->pContext->UnassignSwapChain();
    }
    return STATUS_SUCCESS;
  } catch (...) {
    return STATUS_UNSUCCESSFUL;
  }
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDAdapterQueryTargetInfo(
  IDDCX_ADAPTER adapter_object,
  IDARG_IN_QUERYTARGET_INFO *in_args,
  IDARG_OUT_QUERYTARGET_INFO *out_args
) {
  UNREFERENCED_PARAMETER(adapter_object);
  UNREFERENCED_PARAMETER(in_args);

  out_args->TargetCaps = IDDCX_TARGET_CAPS_HIGH_COLOR_SPACE | IDDCX_TARGET_CAPS_WIDE_COLOR_SPACE;
  out_args->DitheringSupport.Rgb = g_hdr_bits;
  return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDMonitorSetDefaultHdrMetadata(
  IDDCX_MONITOR monitor_object,
  const IDARG_IN_MONITOR_SET_DEFAULT_HDR_METADATA *in_args
) {
  UNREFERENCED_PARAMETER(monitor_object);
  UNREFERENCED_PARAMETER(in_args);
  return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS SideLanternVDDMonitorSetGammaRamp(
  IDDCX_MONITOR monitor_object,
  const IDARG_IN_SET_GAMMARAMP *in_args
) {
  UNREFERENCED_PARAMETER(monitor_object);
  UNREFERENCED_PARAMETER(in_args);
  return STATUS_SUCCESS;
}

VOID SideLanternVDDIoDeviceControl(
  _In_ WDFDEVICE device,
  _In_ WDFREQUEST request,
  _In_ size_t output_buffer_length,
  _In_ size_t input_buffer_length,
  _In_ ULONG io_control_code
) {
  NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
  size_t bytes_returned = 0;

  try {
  switch (io_control_code) {
    case SLVDD_IOCTL_ADD_VIRTUAL_DISPLAY: {
      if (input_buffer_length < sizeof(SLVDD_ADD_PARAMS) || output_buffer_length < sizeof(SLVDD_ADD_OUT)) {
        status = STATUS_BUFFER_TOO_SMALL;
        break;
      }

      PSLVDD_ADD_PARAMS params = nullptr;
      PSLVDD_ADD_OUT output = nullptr;
      status = WdfRequestRetrieveInputBuffer(request, sizeof(SLVDD_ADD_PARAMS), reinterpret_cast<PVOID *>(&params), nullptr);
      if (!NT_SUCCESS(status)) {
        break;
      }
      status = WdfRequestRetrieveOutputBuffer(request, sizeof(SLVDD_ADD_OUT), reinterpret_cast<PVOID *>(&output), nullptr);
      if (!NT_SUCCESS(status)) {
        break;
      }

      ResetWatchdogCountdown();

      UINT32 refresh_mhz = params->RefreshRate;
      if (refresh_mhz > 0 && refresh_mhz < 1000) {
        refresh_mhz *= 1000;
      }
      if (!IsValidAddMode(params->Width, params->Height, refresh_mhz)) {
        status = STATUS_INVALID_PARAMETER;
        break;
      }

      auto *wrapper = WdfObjectGet_IndirectDeviceContextWrapper(device);
      if (!wrapper || !wrapper->pContext) {
        status = STATUS_DEVICE_NOT_READY;
        break;
      }

      uint8_t *edid_data = GenerateEdid(
        params->MonitorGuid.Data1,
        params->SerialNumber,
        sizeof(params->SerialNumber),
        params->DeviceName,
        sizeof(params->DeviceName)
      );

      const VirtualMonitorMode preferred_mode {params->Width, params->Height, refresh_mhz};
      LUID adapter_luid {};
      UINT target_id = 0;
      status = wrapper->pContext->CreateMonitor(params->MonitorGuid, preferred_mode, edid_data, adapter_luid, target_id);
      if (!NT_SUCCESS(status)) {
        break;
      }

      output->AdapterLuid = adapter_luid;
      output->TargetId = target_id;
      bytes_returned = sizeof(SLVDD_ADD_OUT);
      status = STATUS_SUCCESS;
      break;
    }

    case SLVDD_IOCTL_REMOVE_VIRTUAL_DISPLAY: {
      if (input_buffer_length < sizeof(SLVDD_REMOVE_PARAMS)) {
        status = STATUS_BUFFER_TOO_SMALL;
        break;
      }

      PSLVDD_REMOVE_PARAMS params = nullptr;
      status = WdfRequestRetrieveInputBuffer(request, sizeof(SLVDD_REMOVE_PARAMS), reinterpret_cast<PVOID *>(&params), nullptr);
      if (!NT_SUCCESS(status)) {
        break;
      }

      ResetWatchdogCountdown();

      std::shared_ptr<MonitorEntry> target_entry;
      IDDCX_MONITOR monitor_to_depart = nullptr;
      {
        std::lock_guard<std::mutex> lock(g_monitor_mutex);
        for (const auto &entry : g_monitor_entries) {
          if (IsEqualGUID(entry->monitorGuid, params->MonitorGuid)) {
            if (entry->state != MonitorEntryState::Active || entry->monitorHandle == nullptr) {
              status = STATUS_DEVICE_BUSY;
              break;
            }
            entry->state = MonitorEntryState::Departing;
            target_entry = entry;
            monitor_to_depart = entry->monitorHandle;
            WdfObjectReference(static_cast<WDFOBJECT>(monitor_to_depart));
            break;
          }
        }
      }

      if (status == STATUS_DEVICE_BUSY) {
        break;
      }
      if (!target_entry || monitor_to_depart == nullptr) {
        status = STATUS_NOT_FOUND;
        break;
      }

      auto *monitor_wrapper = WdfObjectGet_IndirectMonitorContextWrapper(monitor_to_depart);
      if (monitor_wrapper && monitor_wrapper->pContext) {
        monitor_wrapper->pContext->PrepareForDeparture();
      }

      status = IddCxMonitorDeparture(monitor_to_depart);
      if (!NT_SUCCESS(status) && monitor_wrapper && monitor_wrapper->pContext) {
        monitor_wrapper->pContext->CancelDeparture();
      }

      {
        std::lock_guard<std::mutex> lock(g_monitor_mutex);
        if (NT_SUCCESS(status)) {
          ReleaseMonitorEntryLocked(target_entry);
        } else {
          auto it = std::find(g_monitor_entries.begin(), g_monitor_entries.end(), target_entry);
          if (it != g_monitor_entries.end() && target_entry->state == MonitorEntryState::Departing) {
            target_entry->state = MonitorEntryState::Active;
          }
        }
      }
      WdfObjectDereference(static_cast<WDFOBJECT>(monitor_to_depart));
      break;
    }

    case SLVDD_IOCTL_SET_RENDER_ADAPTER: {
      if (input_buffer_length < sizeof(SLVDD_SET_RENDER_ADAPTER_PARAMS)) {
        status = STATUS_BUFFER_TOO_SMALL;
        break;
      }

      PSLVDD_SET_RENDER_ADAPTER_PARAMS params = nullptr;
      status = WdfRequestRetrieveInputBuffer(
        request,
        sizeof(SLVDD_SET_RENDER_ADAPTER_PARAMS),
        reinterpret_cast<PVOID *>(&params),
        nullptr
      );
      if (!NT_SUCCESS(status)) {
        break;
      }

      auto *wrapper = WdfObjectGet_IndirectDeviceContextWrapper(device);
      if (!wrapper || !wrapper->pContext) {
        status = STATUS_DEVICE_NOT_READY;
        break;
      }

      ResetWatchdogCountdown();

      {
        std::lock_guard<std::mutex> lock(g_adapter_mutex);
        g_preferred_adapter_luid = params->AdapterLuid;
        g_preferred_adapter_changed = true;
        g_preferred_adapter_attempts = 0;
      }
      wrapper->pContext->SetRenderAdapter(params->AdapterLuid);
      status = STATUS_SUCCESS;
      break;
    }

    case SLVDD_IOCTL_GET_WATCHDOG: {
      if (output_buffer_length < sizeof(SLVDD_GET_WATCHDOG_OUT)) {
        status = STATUS_BUFFER_TOO_SMALL;
        break;
      }

      PSLVDD_GET_WATCHDOG_OUT output = nullptr;
      status = WdfRequestRetrieveOutputBuffer(
        request,
        sizeof(SLVDD_GET_WATCHDOG_OUT),
        reinterpret_cast<PVOID *>(&output),
        nullptr
      );
      if (!NT_SUCCESS(status)) {
        break;
      }

      output->Timeout = g_watchdog_timeout.load();
      output->Countdown = g_watchdog_countdown.load();
      bytes_returned = sizeof(SLVDD_GET_WATCHDOG_OUT);
      status = STATUS_SUCCESS;
      break;
    }

    case SLVDD_IOCTL_DRIVER_PING: {
      ResetWatchdogCountdown();
      status = STATUS_SUCCESS;
      break;
    }

    case SLVDD_IOCTL_GET_PROTOCOL_VERSION: {
      if (output_buffer_length < sizeof(SLVDD_GET_PROTOCOL_VERSION_OUT)) {
        status = STATUS_BUFFER_TOO_SMALL;
        break;
      }

      PSLVDD_GET_PROTOCOL_VERSION_OUT output = nullptr;
      status = WdfRequestRetrieveOutputBuffer(
        request,
        sizeof(SLVDD_GET_PROTOCOL_VERSION_OUT),
        reinterpret_cast<PVOID *>(&output),
        nullptr
      );
      if (!NT_SUCCESS(status)) {
        break;
      }

      ResetWatchdogCountdown();

      output->Version = SLVDD_CURRENT_PROTOCOL_VERSION;
      bytes_returned = sizeof(SLVDD_GET_PROTOCOL_VERSION_OUT);
      status = STATUS_SUCCESS;
      break;
    }

    default:
      status = STATUS_INVALID_DEVICE_REQUEST;
      break;
  }
  } catch (...) {
    status = STATUS_UNSUCCESSFUL;
    bytes_returned = 0;
  }

  WdfRequestCompleteWithInformation(request, status, bytes_returned);
}
