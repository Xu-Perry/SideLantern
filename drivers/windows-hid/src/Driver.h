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

  /** @brief Per-device WDF context shared by control and slot nodes. */
  struct DEVICE_CONTEXT {
    WDFDEVICE device {nullptr};  ///< Owning WDF device handle.
    bool isControlNode {false};  ///< True for `Root\SideLantern\HID`; false for `SWD\SideLantern\HID_Slot`.

    // Slot-only synchronization and lifecycle state.
    WDFWAITLOCK stateLock {nullptr};  ///< Serializes VHF creation/deletion and feature cache updates.
    WDFSPINLOCK ioLock {nullptr};  ///< Guards `outputRing`, `ringHead`, `ringCount`, and `ownerFile`.
    WDFFILEOBJECT ownerFile {nullptr};  ///< Exclusive owning file object for automatic orphan cleanup.

    WDFIOTARGET localTarget {nullptr};  ///< Open local I/O target supplying the handle to `VhfCreate`.
    VHFHANDLE vhfHandle {nullptr};  ///< Active 1:1 Virtual HID Framework device handle.
    bool vhfStarted {false};  ///< True once `VhfStart` has succeeded.
    bool destroying {false};  ///< True while `DestroyVhfLocked` or failed-start cleanup executes unlocked.
    SLHID::SLHID_PROFILE activeProfile {SLHID::SLHID_PROFILE_UNKNOWN};  ///< Active controller profile.
    uint32_t maxInputBytes {0};  ///< Effective input report limit for this slot.
    uint32_t maxOutputBytes {0};  ///< Effective output report limit for this slot.

    WDFQUEUE outputReadQueue {nullptr};  ///< Manual queue holding pending `SLHID_IOCTL_READ_OUTPUT_REPORT` requests.
    SLHID::SLHID_OUTPUT_REPORT_EVENT outputRing[kOutputRingCapacity] {};  ///< Bounded ring for bursts with no pending read.
    uint32_t ringHead {0};  ///< Next pop index in `outputRing`.
    uint32_t ringCount {0};  ///< Valid entries currently stored in `outputRing`.

    FeatureReportEntry featureCache[SLHID_MAX_FEATURE_REPORTS] {};  ///< Per-slot cached Feature Report responses.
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

}  // namespace SideLantern::Hid

/** @brief Unqualified context alias required by WDF macro token pasting (`_WDF_##type`). */
using SLHID_DEVICE_CONTEXT = SideLantern::Hid::DEVICE_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(SLHID_DEVICE_CONTEXT, GetDeviceContext);

extern "C" {
  DRIVER_INITIALIZE DriverEntry;
  EVT_WDF_DRIVER_DEVICE_ADD SideLanternHid_EvtDeviceAdd;
  EVT_WDF_OBJECT_CONTEXT_CLEANUP SideLanternHid_EvtDriverContextCleanup;
}
