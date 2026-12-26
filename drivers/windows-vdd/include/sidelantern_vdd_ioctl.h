/**
 * @file drivers/windows-vdd/include/sidelantern_vdd_ioctl.h
 * @brief Shared C/C++ IOCTL protocol definitions for SideLanternVDD.
 */
#pragma once

// standard includes
#include <stdbool.h>
#include <stdint.h>

// platform includes
#include <windows.h>
#include <winioctl.h>

#ifdef __cplusplus
namespace SLVDD {
#endif

/** @brief Create and attach a dynamic virtual monitor with the requested preferred mode. */
#define SLVDD_IOCTL_ADD_VIRTUAL_DISPLAY CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
/** @brief Detach and remove a dynamic virtual monitor by its container GUID. */
#define SLVDD_IOCTL_REMOVE_VIRTUAL_DISPLAY CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
/** @brief Hint which DXGI render adapter LUID should drive virtual monitor swap chains. */
#define SLVDD_IOCTL_SET_RENDER_ADAPTER CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_ANY_ACCESS)
/** @brief Query the configured watchdog timeout and remaining countdown (does not reset watchdog). */
#define SLVDD_IOCTL_GET_WATCHDOG CTL_CODE(FILE_DEVICE_UNKNOWN, 0x803, METHOD_BUFFERED, FILE_ANY_ACCESS)
/** @brief Reset the watchdog countdown without altering monitor topology. */
#define SLVDD_IOCTL_DRIVER_PING CTL_CODE(FILE_DEVICE_UNKNOWN, 0x888, METHOD_BUFFERED, FILE_ANY_ACCESS)
/** @brief Query the driver's IOCTL protocol version for compatibility checking. */
#define SLVDD_IOCTL_GET_PROTOCOL_VERSION CTL_CODE(FILE_DEVICE_UNKNOWN, 0x8FF, METHOD_BUFFERED, FILE_ANY_ACCESS)

/** @brief Minimum and maximum accepted virtual monitor dimensions and refresh rates. */
#define SLVDD_MIN_DIMENSION 320U
#define SLVDD_MAX_DIMENSION 7680U
#define SLVDD_MAX_PIXELS (7680ULL * 4320ULL)
#define SLVDD_MIN_REFRESH_MHZ 24000U
#define SLVDD_MAX_REFRESH_MHZ 500000U
#define SLVDD_STRING_FIELD_LEN 14U

/**
 * @brief Version identifier for the SideLanternVDD IOCTL contract.
 *
 * Uses uint8_t for TestBuild to keep a fixed C/C++ ABI layout.
 */
typedef struct _SLVDD_PROTOCOL_VERSION {
  uint8_t Major;  ///< Breaking protocol revision; must match between client and driver.
  uint8_t Minor;  ///< Additive backward-compatible revision; client Minor must be <= driver Minor.
  uint8_t Incremental;  ///< Patch revision for bug fixes without ABI changes.
  uint8_t TestBuild;  ///< Non-zero for experimental test builds; 0 for release builds.
} SLVDD_PROTOCOL_VERSION, *PSLVDD_PROTOCOL_VERSION;

/** @brief Protocol version implemented by these headers and the bundled driver. */
static const SLVDD_PROTOCOL_VERSION SLVDD_CURRENT_PROTOCOL_VERSION = {1, 0, 0, 0};

/** @brief Primary Hardware ID registered by SideLanternVDD.inf. */
static const char SLVDD_HARDWARE_ID[] = "Root\\SideLantern\\VDD";
/** @brief Wide-character Primary Hardware ID registered by SideLanternVDD.inf. */
static const wchar_t SLVDD_HARDWARE_ID_W[] = L"Root\\SideLantern\\VDD";
/** @brief Registry configuration path under HKLM. */
static const wchar_t SLVDD_REGISTRY_PATH_W[] = L"SOFTWARE\\SideLantern\\VDD";

/** @brief Standard Windows Display device setup class GUID: {4D36E968-E325-11CE-BFC1-08002BE10318}. */
static const GUID SLVDD_CLASS_GUID = {
  0x4d36e968,
  0xe325,
  0x11ce,
  {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}
};

/** @brief Unique SideLanternVDD device interface GUID: {2AB007D3-A178-4CB8-8587-6D9CBC838490}. */
static const GUID SLVDD_INTERFACE_GUID = {
  0x2ab007d3,
  0xa178,
  0x4cb8,
  {0x85, 0x87, 0x6d, 0x9c, 0xbc, 0x83, 0x84, 0x90}
};

/** @brief Input payload for SLVDD_IOCTL_ADD_VIRTUAL_DISPLAY. */
typedef struct _SLVDD_ADD_PARAMS {
  UINT32 Width;  ///< Preferred horizontal resolution in pixels.
  UINT32 Height;  ///< Preferred vertical resolution in pixels.
  UINT32 RefreshRate;  ///< Preferred refresh rate in Hz (< 1000) or millihertz (>= 1000).
  GUID MonitorGuid;  ///< Deterministic container GUID identifying the virtual monitor.
  CHAR DeviceName[SLVDD_STRING_FIELD_LEN];  ///< Optional ASCII EDID product name (max 13 chars + NUL).
  CHAR SerialNumber[SLVDD_STRING_FIELD_LEN];  ///< Optional ASCII EDID serial string (max 13 chars + NUL).
} SLVDD_ADD_PARAMS, *PSLVDD_ADD_PARAMS;

/** @brief Output payload for SLVDD_IOCTL_ADD_VIRTUAL_DISPLAY. */
typedef struct _SLVDD_ADD_OUT {
  LUID AdapterLuid;  ///< OS graphics adapter LUID assigned to the arrived virtual monitor.
  UINT32 TargetId;  ///< CCD target identifier on AdapterLuid for the arrived virtual monitor.
} SLVDD_ADD_OUT, *PSLVDD_ADD_OUT;

/** @brief Input payload for SLVDD_IOCTL_REMOVE_VIRTUAL_DISPLAY. */
typedef struct _SLVDD_REMOVE_PARAMS {
  GUID MonitorGuid;  ///< Container GUID of the virtual monitor to remove.
} SLVDD_REMOVE_PARAMS, *PSLVDD_REMOVE_PARAMS;

/** @brief Input payload for SLVDD_IOCTL_SET_RENDER_ADAPTER. */
typedef struct _SLVDD_SET_RENDER_ADAPTER_PARAMS {
  LUID AdapterLuid;  ///< Preferred DXGI render adapter LUID for indirect composition.
} SLVDD_SET_RENDER_ADAPTER_PARAMS, *PSLVDD_SET_RENDER_ADAPTER_PARAMS;

/** @brief Output payload for SLVDD_IOCTL_GET_WATCHDOG. */
typedef struct _SLVDD_GET_WATCHDOG_OUT {
  UINT32 Timeout;  ///< Configured watchdog timeout in seconds (0 means disabled).
  UINT32 Countdown;  ///< Remaining seconds until watchdog departs active monitors.
} SLVDD_GET_WATCHDOG_OUT, *PSLVDD_GET_WATCHDOG_OUT;

/** @brief Output payload for SLVDD_IOCTL_GET_PROTOCOL_VERSION. */
typedef struct _SLVDD_GET_PROTOCOL_VERSION_OUT {
  SLVDD_PROTOCOL_VERSION Version;  ///< Driver IOCTL protocol version.
} SLVDD_GET_PROTOCOL_VERSION_OUT, *PSLVDD_GET_PROTOCOL_VERSION_OUT;

#ifdef __cplusplus
}  // namespace SLVDD
#endif
