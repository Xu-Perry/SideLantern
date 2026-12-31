/**
 * @file drivers/windows-hid/src/ControlDevice.cpp
 * @brief Root-enumerated SideLanternHID control node (`Root\SideLantern\HID`).
 *
 * Exposes `\DosDevices\SideLanternHID` (`\\.\SideLanternHID`) and
 * `SLHID_CTRL_INTERFACE_GUID` for driver health checks, protocol version
 * negotiation, capability discovery, and active slot telemetry. Owns zero
 * VHF handles.
 */

// local includes
#include "Driver.h"

namespace SideLantern::Hid {

  NTSTATUS ControlDevice_Initialize(_In_ WDFDEVICE device, _Inout_ DEVICE_CONTEXT * /*context*/) {
    // Primary UMDF 2 discovery mechanism (matches SideLanternVDD).
    NTSTATUS status = WdfDeviceCreateDeviceInterface(device, &SLHID::SLHID_CTRL_INTERFACE_GUID, nullptr);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    // Best-effort global symbolic link convenience (`\\.\SideLanternHID` requires `\Global\` in UMDF 2).
    UNICODE_STRING symLink;
    RtlInitUnicodeString(&symLink, SLHID::SLHID_CTRL_SYMLINK_W);
    const NTSTATUS symStatus = WdfDeviceCreateSymbolicLink(device, &symLink);
    if (!NT_SUCCESS(symStatus)) {
      RecordLastError(symStatus);
    }

    WDF_IO_QUEUE_CONFIG queueConfig;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchParallel);
    queueConfig.EvtIoDeviceControl = ControlDevice_EvtIoDeviceControl;

    WDFQUEUE queue = nullptr;
    status = WdfIoQueueCreate(device, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, &queue);
    return status;
  }

  void ControlDevice_EvtIoDeviceControl(
    _In_ WDFQUEUE /*queue*/,
    _In_ WDFREQUEST request,
    _In_ size_t outputBufferLength,
    _In_ size_t /*inputBufferLength*/,
    _In_ ULONG ioControlCode
  ) {
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    size_t bytesReturned = 0;

    switch (ioControlCode) {
      case SLHID_IOCTL_GET_PROTOCOL_VERSION: {
        if (outputBufferLength < sizeof(SLHID::SLHID_GET_PROTOCOL_VERSION_OUT)) {
          status = STATUS_BUFFER_TOO_SMALL;
          break;
        }
        SLHID::SLHID_GET_PROTOCOL_VERSION_OUT *out = nullptr;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out), reinterpret_cast<PVOID *>(&out), nullptr);
        if (!NT_SUCCESS(status)) {
          break;
        }
        out->Version = SLHID::SLHID_CURRENT_PROTOCOL_VERSION;
        bytesReturned = sizeof(*out);
        status = STATUS_SUCCESS;
        break;
      }

      case SLHID_IOCTL_GET_CAPABILITIES: {
        if (outputBufferLength < sizeof(SLHID::SLHID_CAPABILITIES_OUT)) {
          status = STATUS_BUFFER_TOO_SMALL;
          break;
        }
        SLHID::SLHID_CAPABILITIES_OUT *out = nullptr;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out), reinterpret_cast<PVOID *>(&out), nullptr);
        if (!NT_SUCCESS(status)) {
          break;
        }
        out->ProfileMask = SLHID_CAPS_PHASE1;
        out->MaxReportBytes = SLHID_MAX_REPORT_BYTES;
        out->MaxSlots = SLHID_MAX_SLOTS;
        out->Flags = 0;
        bytesReturned = sizeof(*out);
        status = STATUS_SUCCESS;
        break;
      }

      case SLHID_IOCTL_GET_STATUS: {
        if (outputBufferLength < sizeof(SLHID::SLHID_STATUS_OUT)) {
          status = STATUS_BUFFER_TOO_SMALL;
          break;
        }
        SLHID::SLHID_STATUS_OUT *out = nullptr;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out), reinterpret_cast<PVOID *>(&out), nullptr);
        if (!NT_SUCCESS(status)) {
          break;
        }
        out->ActiveSlots = GetActiveSlotCount();
        out->DriverState = 1;
        out->LastError = static_cast<UINT32>(GetLastError());
        out->Reserved = 0;
        bytesReturned = sizeof(*out);
        status = STATUS_SUCCESS;
        break;
      }

      default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    if (!NT_SUCCESS(status) && status != STATUS_INVALID_DEVICE_REQUEST) {
      RecordLastError(status);
    }
    WdfRequestCompleteWithInformation(request, status, bytesReturned);
  }

}  // namespace SideLantern::Hid
