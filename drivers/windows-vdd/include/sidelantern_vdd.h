/**
 * @file drivers/windows-vdd/include/sidelantern_vdd.h
 * @brief Leak-free C++ RAII client helpers for communicating with SideLanternVDD.
 */
#pragma once

// standard includes
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

// platform includes
#include <windows.h>
#include <cfgmgr32.h>
#include <setupapi.h>

// local includes
#include "sidelantern_vdd_ioctl.h"

#ifdef _MSC_VER
  #pragma comment(lib, "cfgmgr32.lib")
  #pragma comment(lib, "setupapi.lib")
#endif

namespace SLVDD {
  /**
   * @brief Move-only RAII wrapper for a SideLanternVDD device handle.
   */
  class DriverHandle {
  public:
    /** @brief Construct an empty invalid handle. */
    DriverHandle() noexcept = default;

    /**
     * @brief Take ownership of an existing Win32 handle.
     * @param handle Handle returned by CreateFileW, or INVALID_HANDLE_VALUE.
     */
    explicit DriverHandle(HANDLE handle) noexcept :
        m_handle(handle) {
    }

    /** @brief Close the owned handle if valid. */
    ~DriverHandle() noexcept {
      reset();
    }

    DriverHandle(const DriverHandle &) = delete;
    DriverHandle &operator=(const DriverHandle &) = delete;

    /** @brief Move-construct ownership from another handle. */
    DriverHandle(DriverHandle &&other) noexcept :
        m_handle(other.release()) {
    }

    /** @brief Move-assign ownership from another handle. */
    DriverHandle &operator=(DriverHandle &&other) noexcept {
      if (this != &other) {
        reset(other.release());
      }
      return *this;
    }

    /** @brief Report whether the wrapped handle is open and valid. */
    [[nodiscard]] bool valid() const noexcept {
      return m_handle != nullptr && m_handle != INVALID_HANDLE_VALUE;
    }

    /** @brief Return the raw Win32 handle without transferring ownership. */
    [[nodiscard]] HANDLE get() const noexcept {
      return m_handle;
    }

    /** @brief Transfer ownership of the raw Win32 handle to the caller. */
    [[nodiscard]] HANDLE release() noexcept {
      HANDLE old = m_handle;
      m_handle = INVALID_HANDLE_VALUE;
      return old;
    }

    /**
     * @brief Close any currently owned handle and adopt @p next.
     * @param next Replacement handle value.
     */
    void reset(HANDLE next = INVALID_HANDLE_VALUE) noexcept {
      if (valid()) {
        CloseHandle(m_handle);
      }
      m_handle = next;
    }

  private:
    HANDLE m_handle {INVALID_HANDLE_VALUE};  ///< Owned Win32 device handle.
  };

  /**
   * @brief Copy a nullable C string into a fixed-size NUL-terminated buffer.
   * @tparam N Fixed destination array size (including NUL terminator).
   * @param dst Destination buffer.
   * @param src Optional source string (null treated as empty).
   */
  template<size_t N>
  inline void CopyBoundedString(char (&dst)[N], const char *src) noexcept {
    static_assert(N > 0, "Destination buffer must be non-empty.");
    std::memset(dst, 0, N);
    if (!src) {
      return;
    }
    const size_t max_chars = N - 1;
    const size_t len = strnlen(src, max_chars);
    if (len > 0) {
      std::memcpy(dst, src, len);
    }
    dst[len] = '\0';
  }

  /**
   * @brief Open the first present SideLanternVDD device interface synchronously.
   * @param interface_guid Device interface GUID to open (defaults to SLVDD_INTERFACE_GUID).
   * @return RAII DriverHandle (invalid on failure; call GetLastError() for details).
   */
  [[nodiscard]] inline DriverHandle OpenDevice(const GUID &interface_guid = SLVDD_INTERFACE_GUID) {
    HDEVINFO device_info_set = SetupDiGetClassDevsW(
      &interface_guid,
      nullptr,
      nullptr,
      DIGCF_PRESENT | DIGCF_DEVICEINTERFACE
    );
    if (device_info_set == INVALID_HANDLE_VALUE) {
      return {};
    }

    DriverHandle result;
    SP_DEVICE_INTERFACE_DATA interface_data = {};
    interface_data.cbSize = sizeof(interface_data);

    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(device_info_set, nullptr, &interface_guid, i, &interface_data); ++i) {
      DWORD required_bytes = 0;
      SetupDiGetDeviceInterfaceDetailW(device_info_set, &interface_data, nullptr, 0, &required_bytes, nullptr);
      if (required_bytes < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) {
        continue;
      }

      std::vector<uint8_t> detail_buffer(required_bytes);
      auto *detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(detail_buffer.data());
      detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);

      if (!SetupDiGetDeviceInterfaceDetailW(device_info_set, &interface_data, detail, required_bytes, nullptr, nullptr)) {
        continue;
      }

      // Open synchronously so DeviceIoControl(..., nullptr) is well-defined.
      HANDLE raw = CreateFileW(
        detail->DevicePath,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
      );
      if (raw != nullptr && raw != INVALID_HANDLE_VALUE) {
        result.reset(raw);
        break;
      }
    }

    SetupDiDestroyDeviceInfoList(device_info_set);
    return result;
  }

  /**
   * @brief Request creation (or idempotent lookup) of a dynamic virtual monitor.
   * @param device Open SideLanternVDD device handle.
   * @param width Preferred width in pixels.
   * @param height Preferred height in pixels.
   * @param refresh_rate Preferred refresh rate in Hz (< 1000) or millihertz (>= 1000).
   * @param monitor_guid Deterministic container GUID for this virtual monitor.
   * @param device_name Optional ASCII EDID product name (truncated to 13 bytes).
   * @param serial_number Optional ASCII EDID serial string (truncated to 13 bytes).
   * @param output Receives AdapterLuid and TargetId of the arrived monitor.
   * @return True when the driver succeeded and returned a complete output struct.
   */
  [[nodiscard]] inline bool AddVirtualDisplay(
    HANDLE device,
    UINT32 width,
    UINT32 height,
    UINT32 refresh_rate,
    const GUID &monitor_guid,
    const char *device_name,
    const char *serial_number,
    SLVDD_ADD_OUT &output
  ) noexcept {
    SLVDD_ADD_PARAMS params = {};
    params.Width = width;
    params.Height = height;
    params.RefreshRate = refresh_rate;
    params.MonitorGuid = monitor_guid;
    CopyBoundedString(params.DeviceName, device_name);
    CopyBoundedString(params.SerialNumber, serial_number);

    DWORD bytes_returned = 0;
    const BOOL ok = DeviceIoControl(
      device,
      SLVDD_IOCTL_ADD_VIRTUAL_DISPLAY,
      &params,
      static_cast<DWORD>(sizeof(params)),
      &output,
      static_cast<DWORD>(sizeof(output)),
      &bytes_returned,
      nullptr
    );
    return ok != FALSE && bytes_returned >= sizeof(output);
  }

  /**
   * @brief Remove a dynamic virtual monitor by its container GUID.
   * @param device Open SideLanternVDD device handle.
   * @param monitor_guid Container GUID passed when creating the monitor.
   * @return True when the driver removed the monitor.
   */
  [[nodiscard]] inline bool RemoveVirtualDisplay(HANDLE device, const GUID &monitor_guid) noexcept {
    SLVDD_REMOVE_PARAMS params = {};
    params.MonitorGuid = monitor_guid;

    DWORD bytes_returned = 0;
    const BOOL ok = DeviceIoControl(
      device,
      SLVDD_IOCTL_REMOVE_VIRTUAL_DISPLAY,
      &params,
      static_cast<DWORD>(sizeof(params)),
      nullptr,
      0,
      &bytes_returned,
      nullptr
    );
    return ok != FALSE;
  }

  /**
   * @brief Set the preferred DXGI render adapter LUID for indirect composition.
   * @param device Open SideLanternVDD device handle.
   * @param adapter_luid LUID of the target hardware GPU.
   * @return True when the driver accepted the adapter preference.
   */
  [[nodiscard]] inline bool SetRenderAdapter(HANDLE device, const LUID &adapter_luid) noexcept {
    SLVDD_SET_RENDER_ADAPTER_PARAMS params = {};
    params.AdapterLuid = adapter_luid;

    DWORD bytes_returned = 0;
    const BOOL ok = DeviceIoControl(
      device,
      SLVDD_IOCTL_SET_RENDER_ADAPTER,
      &params,
      static_cast<DWORD>(sizeof(params)),
      nullptr,
      0,
      &bytes_returned,
      nullptr
    );
    return ok != FALSE;
  }

  /**
   * @brief Query the watchdog timeout and countdown without resetting the countdown.
   * @param device Open SideLanternVDD device handle.
   * @param output Receives timeout and countdown in seconds.
   * @return True when the driver returned a complete watchdog struct.
   */
  [[nodiscard]] inline bool GetWatchdogTimeout(HANDLE device, SLVDD_GET_WATCHDOG_OUT &output) noexcept {
    DWORD bytes_returned = 0;
    const BOOL ok = DeviceIoControl(
      device,
      SLVDD_IOCTL_GET_WATCHDOG,
      nullptr,
      0,
      &output,
      static_cast<DWORD>(sizeof(output)),
      &bytes_returned,
      nullptr
    );
    return ok != FALSE && bytes_returned >= sizeof(output);
  }

  /**
   * @brief Query the driver's IOCTL protocol version.
   * @param device Open SideLanternVDD device handle.
   * @param output Receives the driver protocol version struct.
   * @return True when the driver returned a complete version struct.
   */
  [[nodiscard]] inline bool GetProtocolVersion(HANDLE device, SLVDD_GET_PROTOCOL_VERSION_OUT &output) noexcept {
    DWORD bytes_returned = 0;
    const BOOL ok = DeviceIoControl(
      device,
      SLVDD_IOCTL_GET_PROTOCOL_VERSION,
      nullptr,
      0,
      &output,
      static_cast<DWORD>(sizeof(output)),
      &bytes_returned,
      nullptr
    );
    return ok != FALSE && bytes_returned >= sizeof(output);
  }

  /**
   * @brief Check whether a driver protocol version is compatible with this client header.
   * @param driver_version Version reported by SLVDD_IOCTL_GET_PROTOCOL_VERSION.
   * @return True when Major matches and client Minor <= driver Minor.
   */
  [[nodiscard]] inline bool IsProtocolCompatible(const SLVDD_PROTOCOL_VERSION &driver_version) noexcept {
    return SLVDD_CURRENT_PROTOCOL_VERSION.Major == driver_version.Major &&
           SLVDD_CURRENT_PROTOCOL_VERSION.Minor <= driver_version.Minor;
  }

  /**
   * @brief Query the open driver handle and verify protocol compatibility.
   * @param device Open SideLanternVDD device handle.
   * @return True if version query succeeded and is compatible.
   */
  [[nodiscard]] inline bool CheckProtocolCompatible(HANDLE device) noexcept {
    SLVDD_GET_PROTOCOL_VERSION_OUT out = {};
    return GetProtocolVersion(device, out) && IsProtocolCompatible(out.Version);
  }

  /**
   * @brief Send a watchdog keep-alive ping to the driver.
   * @param device Open SideLanternVDD device handle.
   * @return True when the ping IOCTL succeeded.
   */
  [[nodiscard]] inline bool PingDriver(HANDLE device) noexcept {
    DWORD bytes_returned = 0;
    const BOOL ok = DeviceIoControl(
      device,
      SLVDD_IOCTL_DRIVER_PING,
      nullptr,
      0,
      nullptr,
      0,
      &bytes_returned,
      nullptr
    );
    return ok != FALSE;
  }

  /**
   * @brief Resolve the active GDI display name (e.g., `\\\\.\\DISPLAY5`) for an arrived virtual monitor.
   *
   * Matches BOTH AdapterLuid and TargetId to avoid collisions across multi-GPU systems, and retries
   * QueryDisplayConfig on ERROR_INSUFFICIENT_BUFFER.
   *
   * @param added_display Output returned by AddVirtualDisplay.
   * @param device_name Caller-supplied buffer of at least CCHDEVICENAME wchar_t elements.
   * @return True when a matching active CCD path was found and copied into @p device_name.
   */
  [[nodiscard]] inline bool GetAddedDisplayName(
    const SLVDD_ADD_OUT &added_display,
    wchar_t (&device_name)[CCHDEVICENAME]
  ) {
    for (int attempt = 0; attempt < 3; ++attempt) {
      UINT32 path_count = 0;
      UINT32 mode_count = 0;
      if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS) {
        return false;
      }

      std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
      std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
      const LONG query_rc = QueryDisplayConfig(
        QDC_ONLY_ACTIVE_PATHS,
        &path_count,
        paths.data(),
        &mode_count,
        modes.data(),
        nullptr
      );
      if (query_rc == ERROR_INSUFFICIENT_BUFFER) {
        continue;
      }
      if (query_rc != ERROR_SUCCESS) {
        return false;
      }

      paths.resize(path_count);
      auto it = std::find_if(paths.begin(), paths.end(), [&added_display](const DISPLAYCONFIG_PATH_INFO &path) {
        return path.targetInfo.id == added_display.TargetId &&
               path.targetInfo.adapterId.LowPart == added_display.AdapterLuid.LowPart &&
               path.targetInfo.adapterId.HighPart == added_display.AdapterLuid.HighPart;
      });
      if (it == paths.end()) {
        return false;
      }

      DISPLAYCONFIG_SOURCE_DEVICE_NAME source_name = {};
      source_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
      source_name.header.size = sizeof(source_name);
      source_name.header.adapterId = it->sourceInfo.adapterId;
      source_name.header.id = it->sourceInfo.id;
      if (DisplayConfigGetDeviceInfo(&source_name.header) != ERROR_SUCCESS) {
        return false;
      }

      wcscpy_s(device_name, CCHDEVICENAME, source_name.viewGdiDeviceName);
      return true;
    }

    return false;
  }
}  // namespace SLVDD
