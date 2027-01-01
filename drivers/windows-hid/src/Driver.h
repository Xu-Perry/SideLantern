/**
 * @file drivers/windows-hid/src/Driver.h
 * @brief UMDF 2 + VHF driver declarations for SideLanternHID.
 */
#pragma once

#define NOMINMAX

// standard includes
#include <stdint.h>

// platform includes
#ifndef WIN32_NO_STATUS
  #define WIN32_NO_STATUS
#endif
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <wudfwdm.h>
#include <wdf.h>
#include <hidport.h>
#include <vhf.h>

// local includes
#include "Trace.h"
#include "sidelantern_hid_ioctl.h"

namespace SideLantern::Hid {

  /** @brief Cached HID Feature Report entry stored per slot node. */
  struct FeatureReportEntry {
    bool valid {false};  ///< True once populated with data.
    uint8_t reportId {0};  ///< Feature Report ID.
    uint32_t length {0};  ///< Byte length including Report ID.
    uint8_t data[SLHID_MAX_FEATURE_BYTES] {};  ///< Cached response bytes.
  };

  /** @brief Fixed-capacity ring buffer for output reports when no overlapped read is queued. */
  static constexpr uint32_t kOutputRingCapacity = 16;

  /** @brief Device node role within SideLanternHID.dll. */
  enum class NodeKind : uint8_t {
    Control = 0,  ///< `Root\SideLantern\HID` control & DualSense sideband node.
    VhfSlot = 1,  ///< `SWD\SideLantern\HID_Slot` VHF lower-filter slot node.
    DualSenseMini = 2,  ///< `SWD\SideLantern\HID_DualSense` UMDF 2 `mshidumdf` HID minidriver node.
  };

  /** @brief Per-device WDF context shared by control and slot nodes. */
  struct DEVICE_CONTEXT {
    WDFDEVICE device {nullptr};  ///< Owning WDF device handle.
    NodeKind nodeKind {NodeKind::VhfSlot};  ///< Node role assigned in `EvtDeviceAdd`.
    bool isControlNode {false};  ///< True for `Root\SideLantern\HID`; false for slot nodes.

    // Slot-only synchronization and lifecycle state.
    WDFWAITLOCK stateLock {nullptr};  ///< Serializes VHF/mini creation/deletion and feature cache updates.
    WDFSPINLOCK ioLock {nullptr};  ///< Guards `outputRing`, `ringHead`, `ringCount`, `ownerFile`, and `lastInputReport`.
    WDFFILEOBJECT ownerFile {nullptr};  ///< Exclusive owning file object for automatic orphan cleanup.

    WDFIOTARGET localTarget {nullptr};  ///< Open local I/O target supplying the handle to `VhfCreate`.
    VHFHANDLE vhfHandle {nullptr};  ///< Active 1:1 Virtual HID Framework device handle.
    bool vhfStarted {false};  ///< True once `VhfStart` has succeeded.
    bool destroying {false};  ///< True while `DestroyVhfLocked` or failed-start cleanup executes unlocked.
    SLHID::SLHID_PROFILE activeProfile {SLHID::SLHID_PROFILE_UNKNOWN};  ///< Active controller profile.
    uint32_t maxInputBytes {0};  ///< Effective input report limit for this slot.
    uint32_t maxOutputBytes {0};  ///< Effective output report limit for this slot.

    // DualSense `mshidumdf` HID minidriver state.
    GUID containerGuid {};  ///< PnP ContainerID matching `SwDeviceCreate` for sideband binding.
    HID_DESCRIPTOR hidDescriptor {};  ///< Standard 9-byte HID descriptor for `IOCTL_HID_GET_DEVICE_DESCRIPTOR`.
    HID_DEVICE_ATTRIBUTES hidAttributes {};  ///< VID/PID/Version for `IOCTL_HID_GET_DEVICE_ATTRIBUTES`.
    wchar_t serialString[24] {};  ///< NUL-terminated 12-hex MAC serial string for `IOCTL_HID_GET_STRING`.
    WDFQUEUE hidReadQueue {nullptr};  ///< Manual queue holding pending `IOCTL_HID_READ_REPORT` requests from `hidclass`.
    uint8_t lastInputReport[SLHID_MAX_REPORT_BYTES] {};  ///< Most recent DualSense input report for `GET_INPUT_REPORT`.
    uint32_t lastInputLength {0};  ///< Valid byte length in `lastInputReport`.
    bool miniBound {false};  ///< True while a control handle owns this `DualSenseMini` slot.

    WDFQUEUE outputReadQueue {nullptr};  ///< Manual queue holding pending `SLHID_IOCTL_READ_OUTPUT_REPORT` requests.
    SLHID::SLHID_OUTPUT_REPORT_EVENT outputRing[kOutputRingCapacity] {};  ///< Bounded ring for bursts with no pending read.
    uint32_t ringHead {0};  ///< Next pop index in `outputRing`.
    uint32_t ringCount {0};  ///< Valid entries currently stored in `outputRing`.

    FeatureReportEntry featureCache[SLHID_MAX_FEATURE_REPORTS] {};  ///< Per-slot cached Feature Report responses.
  };

  /** @brief Per-file-object context on `Root\SideLantern\HID` for optional DualSense sideband binding. */
  struct CONTROL_FILE_CONTEXT {
    bool hasBoundMini {false};  ///< True when this handle owns a `DualSenseMini` slot.
    GUID boundContainerGuid {};  ///< ContainerID of the bound `DualSenseMini` slot.
  };

  /** @brief Increment global active slot counter (called when a slot starts VHF). */
  void IncrementActiveSlots() noexcept;
  /** @brief Decrement global active slot counter (called when a slot deletes VHF). */
  void DecrementActiveSlots() noexcept;
  /** @brief Read current active slot count for control node status telemetry. */
  uint32_t GetActiveSlotCount() noexcept;
  /** @brief Record last NTSTATUS error for control node status telemetry. */
  void RecordLastError(NTSTATUS status) noexcept;
  /** @brief Read last recorded NTSTATUS error. */
  NTSTATUS GetLastError() noexcept;

  /**
   * @brief Initialize a `Root\SideLantern\HID` control node.
   * @param device Newly created WDF device object.
   * @param context Device context.
   * @return `STATUS_SUCCESS` on success.
   */
  NTSTATUS ControlDevice_Initialize(_In_ WDFDEVICE device, _Inout_ DEVICE_CONTEXT *context);

  /**
   * @brief Handle IOCTLs targeting the control node.
   */
  EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL ControlDevice_EvtIoDeviceControl;
  EVT_WDF_FILE_CLEANUP ControlDevice_EvtFileCleanup;
  EVT_WDF_FILE_CLOSE ControlDevice_EvtFileClose;

  /**
   * @brief Initialize a `SWD\SideLantern\HID_Slot` virtual gamepad slot node.
   * @param device Newly created WDF device object.
   * @param context Device context.
   * @return `STATUS_SUCCESS` on success.
   */
  NTSTATUS SlotDevice_Initialize(_In_ WDFDEVICE device, _Inout_ DEVICE_CONTEXT *context);

  /**
   * @brief Tear down slot VHF state and cancel pending overlapped output reads.
   * @param context Device context.
   */
  void SlotDevice_Teardown(_Inout_ DEVICE_CONTEXT *context);

  EVT_WDF_DEVICE_FILE_CREATE SlotDevice_EvtFileCreate;
  EVT_WDF_FILE_CLEANUP SlotDevice_EvtFileCleanup;
  EVT_WDF_FILE_CLOSE SlotDevice_EvtFileClose;
  EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL SlotDevice_EvtIoDeviceControl;
  EVT_WDF_DEVICE_RELEASE_HARDWARE SlotDevice_EvtReleaseHardware;

  /** @brief Forward or retrieve pending output-read requests on ControlDevice's own manual queue. */
  NTSTATUS ControlDevice_ForwardMiniOutputRead(_In_ WDFREQUEST request);
  /** @brief Pop one pending output-read request belonging to `ownerFile` from ControlDevice's manual queue. */
  WDFREQUEST ControlDevice_PopMiniOutputRead(_In_opt_ WDFFILEOBJECT ownerFile);
  /** @brief Cancel all pending output-read requests belonging to `ownerFile` on ControlDevice's manual queue. */
  void ControlDevice_CancelMiniOutputReads(_In_opt_ WDFFILEOBJECT ownerFile);

  /** @brief Initialize a `SWD\SideLantern\HID_DualSense` UMDF 2 `mshidumdf` HID minidriver node. */
  NTSTATUS DualSenseMini_Initialize(_In_ WDFDEVICE device, _Inout_ DEVICE_CONTEXT *context);

  EVT_WDF_DEVICE_RELEASE_HARDWARE DualSenseMini_EvtReleaseHardware;
  EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL DualSenseMini_EvtIoDeviceControl;

  /** @brief Bind an exclusive control file handle to a registered `DualSenseMini` slot by ContainerGuid. */
  NTSTATUS DualSenseMini_BindFromControl(
    _In_ WDFFILEOBJECT ownerFile,
    const SLHID::SLHID_CREATE_DEVICE_PARAMS &params,
    SLHID::SLHID_CREATE_DEVICE_OUT &outInfo
  );
  /** @brief Unbind a `DualSenseMini` slot owned by `ownerFile` and reset neutral input + pending output reads. */
  void DualSenseMini_UnbindFromControl(_In_ WDFFILEOBJECT ownerFile, const GUID &containerGuid);
  /** @brief Submit a 64-byte DualSense input report to a bound `DualSenseMini` slot. */
  NTSTATUS DualSenseMini_SubmitInputReport(
    _In_ WDFFILEOBJECT ownerFile,
    const GUID &containerGuid,
    const SLHID::SLHID_INPUT_REPORT &report
  );
  /** @brief Update a cached HID Feature Report on a bound `DualSenseMini` slot. */
  NTSTATUS DualSenseMini_SetFeatureReport(
    _In_ WDFFILEOBJECT ownerFile,
    const GUID &containerGuid,
    const SLHID::SLHID_FEATURE_REPORT &feature
  );
  /** @brief Complete or queue an overlapped `SLHID_IOCTL_READ_OUTPUT_REPORT` on a bound `DualSenseMini` slot. */
  NTSTATUS DualSenseMini_HandleReadOutputReport(
    _In_ WDFFILEOBJECT ownerFile,
    const GUID &containerGuid,
    _In_ WDFREQUEST request,
    _Out_ bool *completedOrQueued
  );

}  // namespace SideLantern::Hid

/** @brief Unqualified context alias required by WDF macro token pasting (`_WDF_##type`). */
using SLHID_DEVICE_CONTEXT = SideLantern::Hid::DEVICE_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(SLHID_DEVICE_CONTEXT, GetDeviceContext);

using SLHID_CONTROL_FILE_CONTEXT = SideLantern::Hid::CONTROL_FILE_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(SLHID_CONTROL_FILE_CONTEXT, GetControlFileContext);

extern "C" {
  DRIVER_INITIALIZE DriverEntry;
  EVT_WDF_DRIVER_DEVICE_ADD SideLanternHid_EvtDeviceAdd;
  EVT_WDF_OBJECT_CONTEXT_CLEANUP SideLanternHid_EvtDriverContextCleanup;
}
