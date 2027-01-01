/**
 * @file drivers/windows-hid/include/sidelantern_hid_ioctl.h
 * @brief Clean-room shared C/C++ IOCTL protocol definitions for SideLanternHID.
 */
#pragma once

// standard includes
#include <stdint.h>

// platform includes
#include <windows.h>
#include <winioctl.h>

#ifdef __cplusplus
namespace SLHID {
#endif

/** @brief Query driver capabilities and limits (control or slot node). */
#define SLHID_IOCTL_GET_CAPABILITIES CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
/** @brief Initialize and start the slot node's single VHF virtual HID device. */
#define SLHID_IOCTL_CREATE_DEVICE CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
/** @brief Submit one raw HID input report to the slot's virtual HID device. */
#define SLHID_IOCTL_SUBMIT_INPUT_REPORT CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_ANY_ACCESS)
/** @brief Inverted-call overlapped read returning the next raw HID output report. */
#define SLHID_IOCTL_READ_OUTPUT_REPORT CTL_CODE(FILE_DEVICE_UNKNOWN, 0x803, METHOD_BUFFERED, FILE_ANY_ACCESS)
/** @brief Update a cached per-slot HID feature report response. */
#define SLHID_IOCTL_SET_FEATURE_REPORT CTL_CODE(FILE_DEVICE_UNKNOWN, 0x804, METHOD_BUFFERED, FILE_ANY_ACCESS)
/** @brief Stop and delete the slot node's VHF virtual HID device. */
#define SLHID_IOCTL_DESTROY_DEVICE CTL_CODE(FILE_DEVICE_UNKNOWN, 0x805, METHOD_BUFFERED, FILE_ANY_ACCESS)
/** @brief Query active slot telemetry and last driver error (control node). */
#define SLHID_IOCTL_GET_STATUS CTL_CODE(FILE_DEVICE_UNKNOWN, 0x806, METHOD_BUFFERED, FILE_ANY_ACCESS)
/** @brief Query the driver's IOCTL protocol version for compatibility checking. */
#define SLHID_IOCTL_GET_PROTOCOL_VERSION CTL_CODE(FILE_DEVICE_UNKNOWN, 0x8FF, METHOD_BUFFERED, FILE_ANY_ACCESS)

/** @brief Maximum raw HID input or output report size in bytes (including Report ID). */
#define SLHID_MAX_REPORT_BYTES 128U
/** @brief Maximum raw HID feature report size in bytes (including Report ID). */
#define SLHID_MAX_FEATURE_BYTES 128U
/** @brief Maximum cached feature report entries per virtual gamepad slot. */
#define SLHID_MAX_FEATURE_REPORTS 16U
/** @brief Maximum concurrent dynamic virtual gamepad slots advertised to host clients. */
#define SLHID_MAX_SLOTS 16U
/** @brief Number of bytes in a Bluetooth/controller MAC address. */
#define SLHID_MAC_BYTES 6U

/** @brief Capability flag: Xbox Series BT HID profile (`045E:0B13`). */
#define SLHID_CAP_XBOX_ONE (1U << 0)
/** @brief Capability flag: DualShock 4 USB HID profile (`054C:09CC`). */
#define SLHID_CAP_DS4 (1U << 1)
/** @brief Capability flag: DualSense USB HID profile (`054C:0CE6`). */
#define SLHID_CAP_DUALSENSE (1U << 2)
/** @brief Capability flag: Nintendo Switch Pro HID profile (`057E:2009`). */
#define SLHID_CAP_SWITCH_PRO (1U << 3)
/** @brief Combined capability bitmask implemented in Phase 1. */
#define SLHID_CAPS_PHASE1 (SLHID_CAP_XBOX_ONE | SLHID_CAP_DS4 | SLHID_CAP_DUALSENSE | SLHID_CAP_SWITCH_PRO)

/** @brief Virtual gamepad profile identifiers passed to `SLHID_IOCTL_CREATE_DEVICE`. */
typedef enum _SLHID_PROFILE {
  SLHID_PROFILE_UNKNOWN = 0,  ///< Invalid/uninitialized profile.
  SLHID_PROFILE_XBOX_ONE = 1,  ///< Xbox Series BT HID profile (`045E:0B13`, `xinputhid.sys`).
  SLHID_PROFILE_DS4 = 2,  ///< Sony DualShock 4 USB HID profile (`054C:09CC`).
  SLHID_PROFILE_DUALSENSE = 3,  ///< Sony DualSense USB HID profile (`054C:0CE6`).
  SLHID_PROFILE_SWITCH_PRO = 4,  ///< Nintendo Switch Pro HID profile (`057E:2009`).
} SLHID_PROFILE;

/**
 * @brief Fixed-layout version identifier for the SideLanternHID IOCTL contract.
 */
typedef struct _SLHID_PROTOCOL_VERSION {
  uint8_t Major;  ///< Breaking protocol revision; must match between client and driver.
  uint8_t Minor;  ///< Additive backward-compatible revision; client Minor must be <= driver Minor.
  uint8_t Patch;  ///< Patch revision without ABI changes.
  uint8_t Reserved;  ///< Reserved alignment byte (must be 0 for release builds).
} SLHID_PROTOCOL_VERSION, *PSLHID_PROTOCOL_VERSION;

/** @brief Protocol version implemented by these headers and the bundled driver. */
static const SLHID_PROTOCOL_VERSION SLHID_CURRENT_PROTOCOL_VERSION = {1, 0, 0, 0};

/** @brief Control node Hardware ID registered by SideLanternHID.inf. */
static const char SLHID_CTRL_HARDWARE_ID[] = "Root\\SideLantern\\HID";
/** @brief Wide-character Control node Hardware ID registered by SideLanternHID.inf. */
static const wchar_t SLHID_CTRL_HARDWARE_ID_W[] = L"Root\\SideLantern\\HID";
/** @brief Dynamic slot node Hardware ID registered by SideLanternHID.inf (VHF). */
static const char SLHID_SLOT_HARDWARE_ID[] = "SWD\\SideLantern\\HID_Slot";
/** @brief Wide-character dynamic slot node Hardware ID registered by SideLanternHID.inf (VHF). */
static const wchar_t SLHID_SLOT_HARDWARE_ID_W[] = L"SWD\\SideLantern\\HID_Slot";
/** @brief Dynamic DualSense slot node Hardware ID registered by SideLanternHID.inf (UMDF 2 mshidumdf). */
static const char SLHID_DUALSENSE_SLOT_HARDWARE_ID[] = "SWD\\SideLantern\\HID_DualSense";
/** @brief Wide-character dynamic DualSense slot node Hardware ID registered by SideLanternHID.inf (UMDF 2 mshidumdf). */
static const wchar_t SLHID_DUALSENSE_SLOT_HARDWARE_ID_W[] = L"SWD\\SideLantern\\HID_DualSense";
/** @brief Control node NT global symbolic link path (UMDF 2 requires `\Global\`). */
static const wchar_t SLHID_CTRL_SYMLINK_W[] = L"\\DosDevices\\Global\\SideLanternHID";
/** @brief Control node Win32 device path. */
static const wchar_t SLHID_CTRL_DEVICE_PATH_W[] = L"\\\\.\\SideLanternHID";
/** @brief Registry configuration path under HKLM. */
static const wchar_t SLHID_REGISTRY_PATH_W[] = L"SOFTWARE\\SideLantern\\HID";

/** @brief Standard Windows HIDClass setup class GUID: {745A17A0-74D3-11D0-B6FE-00A0C90F57DA}. */
static const GUID SLHID_CLASS_GUID = {
  0x745a17a0,
  0x74d3,
  0x11d0,
  {0xb6, 0xfe, 0x00, 0xa0, 0xc9, 0x0f, 0x57, 0xda}
};

/** @brief Unique SideLanternHID control interface GUID: {6A3C2E81-5D4B-4F19-9E72-1C8B4A0D3F56}. */
static const GUID SLHID_CTRL_INTERFACE_GUID = {
  0x6a3c2e81,
  0x5d4b,
  0x4f19,
  {0x9e, 0x72, 0x1c, 0x8b, 0x4a, 0x0d, 0x3f, 0x56}
};

/** @brief Unique SideLanternHID per-slot interface GUID: {B84D71F2-9E03-4C5A-8216-7F3E5D9A2C41}. */
static const GUID SLHID_SLOT_INTERFACE_GUID = {
  0xb84d71f2,
  0x9e03,
  0x4c5a,
  {0x82, 0x16, 0x7f, 0x3e, 0x5d, 0x9a, 0x2c, 0x41}
};

/** @brief Output payload for `SLHID_IOCTL_GET_PROTOCOL_VERSION`. */
typedef struct _SLHID_GET_PROTOCOL_VERSION_OUT {
  SLHID_PROTOCOL_VERSION Version;  ///< Driver IOCTL protocol version.
} SLHID_GET_PROTOCOL_VERSION_OUT, *PSLHID_GET_PROTOCOL_VERSION_OUT;

/** @brief Output payload for `SLHID_IOCTL_GET_CAPABILITIES`. */
typedef struct _SLHID_CAPABILITIES_OUT {
  UINT32 ProfileMask;  ///< Bitmask of supported `SLHID_CAP_*` profiles.
  UINT32 MaxReportBytes;  ///< Maximum supported input/output report length in bytes.
  UINT32 MaxSlots;  ///< Maximum concurrent virtual gamepad slots.
  UINT32 Flags;  ///< Reserved capability flags (0 in Phase 1).
} SLHID_CAPABILITIES_OUT, *PSLHID_CAPABILITIES_OUT;

/** @brief Output payload for `SLHID_IOCTL_GET_STATUS` (control node). */
typedef struct _SLHID_STATUS_OUT {
  UINT32 ActiveSlots;  ///< Currently active virtual gamepad slots.
  UINT32 DriverState;  ///< Driver readiness state (1 = ready).
  UINT32 LastError;  ///< Last NTSTATUS error recorded by a slot or control operation.
  UINT32 Reserved;  ///< Reserved for alignment.
} SLHID_STATUS_OUT, *PSLHID_STATUS_OUT;

/** @brief Input payload for `SLHID_IOCTL_CREATE_DEVICE`. */
typedef struct _SLHID_CREATE_DEVICE_PARAMS {
  UINT32 Profile;  ///< Requested `SLHID_PROFILE` value.
  UINT16 VendorId;  ///< Optional override USB/BT Vendor ID (0 uses profile default).
  UINT16 ProductId;  ///< Optional override USB/BT Product ID (0 uses profile default).
  UINT16 VersionNumber;  ///< Optional override BCD device version (0 uses profile default).
  UINT8 SerialMac[SLHID_MAC_BYTES];  ///< Optional 6-byte MAC address for DS4/DualSense/Switch Pro.
  GUID ContainerGuid;  ///< Deterministic container GUID identifying this virtual controller slot.
} SLHID_CREATE_DEVICE_PARAMS, *PSLHID_CREATE_DEVICE_PARAMS;

/** @brief Output payload for `SLHID_IOCTL_CREATE_DEVICE`. */
typedef struct _SLHID_CREATE_DEVICE_OUT {
  UINT32 ActiveProfile;  ///< Active `SLHID_PROFILE` instantiated on the slot.
  UINT16 VendorId;  ///< Effective Vendor ID presented via VHF.
  UINT16 ProductId;  ///< Effective Product ID presented via VHF.
  UINT32 MaxInputBytes;  ///< Maximum input report size accepted by this slot.
  UINT32 MaxOutputBytes;  ///< Maximum output report size delivered by this slot.
} SLHID_CREATE_DEVICE_OUT, *PSLHID_CREATE_DEVICE_OUT;

/** @brief Input payload for `SLHID_IOCTL_SUBMIT_INPUT_REPORT`. */
typedef struct _SLHID_INPUT_REPORT {
  UINT32 Length;  ///< Number of valid bytes in `Data` (`1..SLHID_MAX_REPORT_BYTES`).
  UINT8 Data[SLHID_MAX_REPORT_BYTES];  ///< Raw HID input report bytes starting with Report ID.
} SLHID_INPUT_REPORT, *PSLHID_INPUT_REPORT;

/**
 * @brief Output payload completed by `SLHID_IOCTL_READ_OUTPUT_REPORT`.
 *
 * Carries the unmodified HID Output Report delivered to VHF so Phase 1 parses
 * rumble/LEDs and Phase 2 can inspect DualSense adaptive trigger bytes
 * (Report ID `0x02`, offsets 11..21 right trigger and 22..32 left trigger)
 * without changing the driver ABI.
 */
typedef struct _SLHID_OUTPUT_REPORT_EVENT {
  UINT8 ReportId;  ///< HID Output Report ID.
  UINT8 Reserved[3];  ///< Alignment padding.
  UINT32 Length;  ///< Number of valid bytes in `Data` (`0..SLHID_MAX_REPORT_BYTES`).
  UINT64 Timestamp100ns;  ///< Monotonic host timestamp in 100-nanosecond intervals.
  UINT8 Data[SLHID_MAX_REPORT_BYTES];  ///< Raw HID output report bytes (including Report ID when present).
} SLHID_OUTPUT_REPORT_EVENT, *PSLHID_OUTPUT_REPORT_EVENT;

/** @brief Input payload for `SLHID_IOCTL_SET_FEATURE_REPORT`. */
typedef struct _SLHID_FEATURE_REPORT {
  UINT8 ReportId;  ///< Feature Report ID to cache.
  UINT8 Reserved[3];  ///< Alignment padding.
  UINT32 Length;  ///< Number of valid bytes in `Data` (`1..SLHID_MAX_FEATURE_BYTES`).
  UINT8 Data[SLHID_MAX_FEATURE_BYTES];  ///< Raw HID feature report bytes starting with Report ID.
} SLHID_FEATURE_REPORT, *PSLHID_FEATURE_REPORT;

#ifdef __cplusplus
}  // namespace SLHID
#endif
