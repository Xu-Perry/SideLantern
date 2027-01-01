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

  namespace {
    SRWLOCK g_controlQueueLock = SRWLOCK_INIT;
    WDFQUEUE g_controlMiniOutputQueue = nullptr;
  }  // namespace

  NTSTATUS ControlDevice_ForwardMiniOutputRead(_In_ WDFREQUEST request) {
    AcquireSRWLockShared(&g_controlQueueLock);
    WDFQUEUE queue = g_controlMiniOutputQueue;
    NTSTATUS status = queue ? WdfRequestForwardToIoQueue(request, queue) : STATUS_DEVICE_NOT_READY;
    ReleaseSRWLockShared(&g_controlQueueLock);
    return status;
  }

  WDFREQUEST ControlDevice_PopMiniOutputRead(_In_opt_ WDFFILEOBJECT ownerFile) {
    if (!ownerFile) {
      return nullptr;
    }
    WDFREQUEST matched = nullptr;
    AcquireSRWLockShared(&g_controlQueueLock);
    WDFQUEUE queue = g_controlMiniOutputQueue;
    if (queue) {
      WDFREQUEST prev = nullptr;
      for (;;) {
        WDFREQUEST found = nullptr;
        NTSTATUS st = WdfIoQueueFindRequest(queue, prev, ownerFile, nullptr, &found);
        if (prev) {
          WdfObjectDereference(prev);
          prev = nullptr;
        }
        if (!NT_SUCCESS(st) || !found) {
          break;
        }
        st = WdfIoQueueRetrieveFoundRequest(queue, found, &matched);
        WdfObjectDereference(found);
        if (NT_SUCCESS(st) && matched) {
          break;
        }
        if (st == STATUS_NOT_FOUND) {
          continue;
        }
        break;
      }
    }
    ReleaseSRWLockShared(&g_controlQueueLock);
    return matched;
  }

  void ControlDevice_CancelMiniOutputReads(_In_opt_ WDFFILEOBJECT ownerFile) {
    if (!ownerFile) {
      return;
    }
    for (;;) {
      WDFREQUEST pending = ControlDevice_PopMiniOutputRead(ownerFile);
      if (!pending) {
        break;
      }
      WdfRequestCompleteWithInformation(pending, STATUS_CANCELLED, 0);
    }
  }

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
    if (!NT_SUCCESS(status)) {
      return status;
    }

    WDF_IO_QUEUE_CONFIG manualOutConfig;
    WDF_IO_QUEUE_CONFIG_INIT(&manualOutConfig, WdfIoQueueDispatchManual);
    WDFQUEUE miniOutQueue = nullptr;
    status = WdfIoQueueCreate(device, &manualOutConfig, WDF_NO_OBJECT_ATTRIBUTES, &miniOutQueue);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    AcquireSRWLockExclusive(&g_controlQueueLock);
    g_controlMiniOutputQueue = miniOutQueue;
    ReleaseSRWLockExclusive(&g_controlQueueLock);
    return STATUS_SUCCESS;
  }

  VOID ControlDevice_EvtFileCleanup(_In_ WDFFILEOBJECT fileObject) {
    auto *fileCtx = GetControlFileContext(fileObject);
    if (fileCtx && fileCtx->hasBoundMini) {
      DualSenseMini_UnbindFromControl(fileObject, fileCtx->boundContainerGuid);
      fileCtx->hasBoundMini = false;
      memset(&fileCtx->boundContainerGuid, 0, sizeof(GUID));
    }
  }

  VOID ControlDevice_EvtFileClose(_In_ WDFFILEOBJECT fileObject) {
    ControlDevice_EvtFileCleanup(fileObject);
  }

  void ControlDevice_EvtIoDeviceControl(
    _In_ WDFQUEUE /*queue*/,
    _In_ WDFREQUEST request,
    _In_ size_t outputBufferLength,
    _In_ size_t inputBufferLength,
    _In_ ULONG ioControlCode
  ) {
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    size_t bytesReturned = 0;
    WDFFILEOBJECT fileObject = WdfRequestGetFileObject(request);
    auto *fileCtx = fileObject ? GetControlFileContext(fileObject) : nullptr;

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

      case SLHID_IOCTL_CREATE_DEVICE: {
        if (!fileObject || !fileCtx) {
          status = STATUS_INVALID_HANDLE;
          break;
        }
        if (inputBufferLength < sizeof(SLHID::SLHID_CREATE_DEVICE_PARAMS) ||
            outputBufferLength < sizeof(SLHID::SLHID_CREATE_DEVICE_OUT)) {
          status = STATUS_BUFFER_TOO_SMALL;
          break;
        }
        SLHID::SLHID_CREATE_DEVICE_PARAMS *in = nullptr;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(*in), reinterpret_cast<PVOID *>(&in), nullptr);
        if (!NT_SUCCESS(status)) {
          break;
        }
        SLHID::SLHID_CREATE_DEVICE_OUT *out = nullptr;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out), reinterpret_cast<PVOID *>(&out), nullptr);
        if (!NT_SUCCESS(status)) {
          break;
        }
        status = DualSenseMini_BindFromControl(fileObject, *in, *out);
        if (NT_SUCCESS(status)) {
          fileCtx->hasBoundMini = true;
          fileCtx->boundContainerGuid = in->ContainerGuid;
          bytesReturned = sizeof(*out);
        }
        break;
      }

      case SLHID_IOCTL_SUBMIT_INPUT_REPORT: {
        if (!fileObject || !fileCtx || !fileCtx->hasBoundMini) {
          status = STATUS_DEVICE_NOT_READY;
          break;
        }
        if (inputBufferLength < sizeof(SLHID::SLHID_INPUT_REPORT)) {
          status = STATUS_BUFFER_TOO_SMALL;
          break;
        }
        SLHID::SLHID_INPUT_REPORT *in = nullptr;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(*in), reinterpret_cast<PVOID *>(&in), nullptr);
        if (!NT_SUCCESS(status)) {
          break;
        }
        status = DualSenseMini_SubmitInputReport(fileObject, fileCtx->boundContainerGuid, *in);
        break;
      }

      case SLHID_IOCTL_READ_OUTPUT_REPORT: {
        if (!fileObject || !fileCtx || !fileCtx->hasBoundMini) {
          status = STATUS_DEVICE_NOT_READY;
          break;
        }
        if (outputBufferLength < sizeof(SLHID::SLHID_OUTPUT_REPORT_EVENT)) {
          status = STATUS_BUFFER_TOO_SMALL;
          break;
        }
        bool completedOrQueued = false;
        status = DualSenseMini_HandleReadOutputReport(
          fileObject,
          fileCtx->boundContainerGuid,
          request,
          &completedOrQueued
        );
        if (completedOrQueued) {
          return;
        }
        break;
      }

      case SLHID_IOCTL_SET_FEATURE_REPORT: {
        if (!fileObject || !fileCtx || !fileCtx->hasBoundMini) {
          status = STATUS_DEVICE_NOT_READY;
          break;
        }
        if (inputBufferLength < sizeof(SLHID::SLHID_FEATURE_REPORT)) {
          status = STATUS_BUFFER_TOO_SMALL;
          break;
        }
        SLHID::SLHID_FEATURE_REPORT *in = nullptr;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(*in), reinterpret_cast<PVOID *>(&in), nullptr);
        if (!NT_SUCCESS(status)) {
          break;
        }
        status = DualSenseMini_SetFeatureReport(fileObject, fileCtx->boundContainerGuid, *in);
        break;
      }

      case SLHID_IOCTL_DESTROY_DEVICE: {
        if (fileObject && fileCtx && fileCtx->hasBoundMini) {
          DualSenseMini_UnbindFromControl(fileObject, fileCtx->boundContainerGuid);
          fileCtx->hasBoundMini = false;
          memset(&fileCtx->boundContainerGuid, 0, sizeof(GUID));
        }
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
