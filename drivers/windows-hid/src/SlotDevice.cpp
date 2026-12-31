/**
 * @file drivers/windows-hid/src/SlotDevice.cpp
 * @brief Dynamic per-slot UMDF 2 + VHF virtual gamepad device (`SWD\SideLantern\HID_Slot`).
 *
 * Enforces strict 1:1 `WDFDEVICE` to `VHFHANDLE` mapping, exclusive single-owner
 * `WDFFILEOBJECT` lifetime, automatic orphan cleanup on `EvtFileCleanup` /
 * `EvtFileClose`, inverted-call overlapped Output Report delivery (preserving
 * raw bytes for Phase 2 adaptive triggers), and cached Feature Report replies.
 */

// standard includes
#include <string.h>

// local includes
#include "Driver.h"
#include "HidDescriptors.h"

namespace SideLantern::Hid {

  namespace {

    /** @brief Return monotonic host timestamp in 100-nanosecond intervals without overflow. */
    uint64_t QueryMonotonic100ns() noexcept {
      LARGE_INTEGER counter {};
      LARGE_INTEGER freq {};
      if (!QueryPerformanceCounter(&counter) || !QueryPerformanceFrequency(&freq) ||
          counter.QuadPart < 0 || freq.QuadPart <= 0) {
        return 0;
      }
      const uint64_t ticks = static_cast<uint64_t>(counter.QuadPart);
      const uint64_t hz = static_cast<uint64_t>(freq.QuadPart);
      const uint64_t q = ticks / hz;
      const uint64_t r = ticks % hz;
      return (q * 10000000ULL) + ((r * 10000000ULL) / hz);
    }

    /**
     * @brief Complete one pending `SLHID_IOCTL_READ_OUTPUT_REPORT` request with an event payload.
     *
     * @param request Pending request popped from `outputReadQueue`.
     * @param evt Output report event to copy.
     */
    void CompleteOutputReadRequest(_In_ WDFREQUEST request, const SLHID::SLHID_OUTPUT_REPORT_EVENT &evt) {
      SLHID::SLHID_OUTPUT_REPORT_EVENT *out = nullptr;
      NTSTATUS status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out), reinterpret_cast<PVOID *>(&out), nullptr);
      if (!NT_SUCCESS(status)) {
        WdfRequestCompleteWithInformation(request, status, 0);
        return;
      }
      *out = evt;
      WdfRequestCompleteWithInformation(request, STATUS_SUCCESS, sizeof(*out));
    }

    /**
     * @brief Drain all pending overlapped output read requests with `STATUS_CANCELLED`.
     */
    void CancelPendingOutputReads(_Inout_ DEVICE_CONTEXT *context) {
      if (!context->outputReadQueue) {
        return;
      }
      for (;;) {
        WDFREQUEST pending = nullptr;
        if (context->ioLock) {
          WdfSpinLockAcquire(context->ioLock);
        }
        NTSTATUS status = WdfIoQueueRetrieveNextRequest(context->outputReadQueue, &pending);
        if (!NT_SUCCESS(status) || !pending) {
          context->ringHead = 0;
          context->ringCount = 0;
          if (context->ioLock) {
            WdfSpinLockRelease(context->ioLock);
          }
          break;
        }
        if (context->ioLock) {
          WdfSpinLockRelease(context->ioLock);
        }
        WdfRequestCompleteWithInformation(pending, STATUS_CANCELLED, 0);
      }
    }

    /**
     * @brief Submit a best-effort neutral input report to clear any latched controls.
     */
    void SubmitNeutralReport(_In_ DEVICE_CONTEXT *context) {
      if (!context->vhfHandle || !context->vhfStarted) {
        return;
      }
      uint8_t buffer[SLHID_MAX_REPORT_BYTES] {};
      uint32_t length = 0;
      if (!BuildNeutralInputReport(context->activeProfile, buffer, &length) || length == 0) {
        return;
      }
      HID_XFER_PACKET packet {};
      packet.reportId = buffer[0];
      packet.reportBuffer = buffer;
      packet.reportBufferLen = length;
      static_cast<void>(VhfReadReportSubmit(context->vhfHandle, &packet));
    }

    /**
     * @brief Deliver a raw HID Output Report received from VHF to the host client.
     */
    VOID EvtVhfAsyncWriteReport(
      _In_ PVOID vhfClientContext,
      _In_ VHFOPERATIONHANDLE vhfOperationHandle,
      _In_opt_ PVOID /*operationContext*/,
      _In_ PHID_XFER_PACKET hidTransferPacket
    ) {
      auto *context = static_cast<DEVICE_CONTEXT *>(vhfClientContext);
      if (!context || !context->vhfHandle) {
        VhfAsyncOperationComplete(vhfOperationHandle, STATUS_CANCELLED);
        return;
      }

      if (hidTransferPacket && hidTransferPacket->reportBuffer) {
        SLHID::SLHID_OUTPUT_REPORT_EVENT evt {};
        evt.ReportId = hidTransferPacket->reportId;
        evt.Timestamp100ns = QueryMonotonic100ns();
        const uint32_t copyLen = hidTransferPacket->reportBufferLen > SLHID_MAX_REPORT_BYTES
          ? SLHID_MAX_REPORT_BYTES
          : hidTransferPacket->reportBufferLen;
        evt.Length = copyLen;
        if (copyLen > 0) {
          memcpy(evt.Data, hidTransferPacket->reportBuffer, copyLen);
        }

        WDFREQUEST pending = nullptr;
        if (context->ioLock) {
          // Coordinate queue retrieve and ring push under ioLock to prevent missed wakeups.
          WdfSpinLockAcquire(context->ioLock);
          if (context->outputReadQueue &&
              NT_SUCCESS(WdfIoQueueRetrieveNextRequest(context->outputReadQueue, &pending)) &&
              pending) {
            // Complete outside ioLock below.
          } else {
            if (context->ringCount == kOutputRingCapacity) {
              // Drop oldest report so VHF is never stalled and freshest feedback wins.
              context->ringHead = (context->ringHead + 1) % kOutputRingCapacity;
              context->ringCount--;
            }
            const uint32_t tail = (context->ringHead + context->ringCount) % kOutputRingCapacity;
            context->outputRing[tail] = evt;
            context->ringCount++;
          }
          WdfSpinLockRelease(context->ioLock);
        }
        if (pending) {
          CompleteOutputReadRequest(pending, evt);
        }
      }

      VhfAsyncOperationComplete(vhfOperationHandle, STATUS_SUCCESS);
    }

    /**
     * @brief Serve a cached Feature Report response synchronously to VHF.
     */
    VOID EvtVhfAsyncGetFeature(
      _In_ PVOID vhfClientContext,
      _In_ VHFOPERATIONHANDLE vhfOperationHandle,
      _In_opt_ PVOID /*operationContext*/,
      _In_ PHID_XFER_PACKET hidTransferPacket
    ) {
      auto *context = static_cast<DEVICE_CONTEXT *>(vhfClientContext);
      NTSTATUS completionStatus = STATUS_NOT_SUPPORTED;

      if (context && hidTransferPacket && hidTransferPacket->reportBuffer && hidTransferPacket->reportBufferLen > 0) {
        WdfWaitLockAcquire(context->stateLock, nullptr);
        for (uint32_t i = 0; i < SLHID_MAX_FEATURE_REPORTS; ++i) {
          const auto &entry = context->featureCache[i];
          if (entry.valid && entry.reportId == hidTransferPacket->reportId) {
            const uint32_t copyLen = entry.length < hidTransferPacket->reportBufferLen
              ? entry.length
              : hidTransferPacket->reportBufferLen;
            memcpy(hidTransferPacket->reportBuffer, entry.data, copyLen);
            hidTransferPacket->reportBufferLen = copyLen;
            completionStatus = STATUS_SUCCESS;
            break;
          }
        }
        WdfWaitLockRelease(context->stateLock);
      }

      VhfAsyncOperationComplete(vhfOperationHandle, completionStatus);
    }

    /**
     * @brief Acknowledge Set Feature requests cleanly without blocking VHF.
     */
    VOID EvtVhfAsyncSetFeature(
      _In_ PVOID /*vhfClientContext*/,
      _In_ VHFOPERATIONHANDLE vhfOperationHandle,
      _In_opt_ PVOID /*operationContext*/,
      _In_ PHID_XFER_PACKET /*hidTransferPacket*/
    ) {
      VhfAsyncOperationComplete(vhfOperationHandle, STATUS_SUCCESS);
    }

    /**
     * @brief VHF asynchronous deletion completion callback.
     */
    VOID EvtVhfCleanup(_In_ PVOID /*vhfClientContext*/) {
      // Deletion is waited synchronously via VhfDelete(handle, TRUE).
    }

    /**
     * @brief Destroy VHF handle and release local I/O target (caller must hold `stateLock`).
     */
    void DestroyVhfLocked(_Inout_ DEVICE_CONTEXT *context) {
      if (context->destroying) {
        return;
      }
      context->destroying = true;

      if (context->vhfHandle) {
        SubmitNeutralReport(context);
        VHFHANDLE handleToDelete = context->vhfHandle;
        context->vhfHandle = nullptr;
        context->vhfStarted = false;
        // Drop lock during waitable VhfDelete so GetFeature callbacks cannot deadlock.
        WdfWaitLockRelease(context->stateLock);
        VhfDelete(handleToDelete, TRUE);
        WdfWaitLockAcquire(context->stateLock, nullptr);
        DecrementActiveSlots();
      }

      if (context->localTarget) {
        WdfIoTargetClose(context->localTarget);
        WdfObjectDelete(context->localTarget);
        context->localTarget = nullptr;
      }

      context->activeProfile = SLHID::SLHID_PROFILE_UNKNOWN;
      context->maxInputBytes = 0;
      context->maxOutputBytes = 0;
      memset(context->featureCache, 0, sizeof(context->featureCache));
      context->destroying = false;
    }

    /**
     * @brief Create and start the slot's single VHF virtual HID device.
     */
    NTSTATUS CreateSlotVhf(
      _Inout_ DEVICE_CONTEXT *context,
      const SLHID::SLHID_CREATE_DEVICE_PARAMS &params,
      SLHID::SLHID_CREATE_DEVICE_OUT &outInfo
    ) {
      ProfileDefaults defaults {};
      const auto profile = static_cast<SLHID::SLHID_PROFILE>(params.Profile);
      if (!GetProfileDefaults(profile, defaults)) {
        return STATUS_INVALID_PARAMETER;
      }

      WdfWaitLockAcquire(context->stateLock, nullptr);
      if (context->destroying) {
        WdfWaitLockRelease(context->stateLock);
        return STATUS_DELETE_PENDING;
      }
      if (context->vhfHandle) {
        WdfWaitLockRelease(context->stateLock);
        return STATUS_OBJECT_NAME_COLLISION;
      }

      WDFIOTARGET localTarget = nullptr;
      NTSTATUS status = WdfIoTargetCreate(context->device, WDF_NO_OBJECT_ATTRIBUTES, &localTarget);
      if (!NT_SUCCESS(status)) {
        WdfWaitLockRelease(context->stateLock);
        return status;
      }

      WDF_IO_TARGET_OPEN_PARAMS openParams;
      WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_FILE(&openParams, nullptr);
      status = WdfIoTargetOpen(localTarget, &openParams);
      if (!NT_SUCCESS(status)) {
        WdfObjectDelete(localTarget);
        WdfWaitLockRelease(context->stateLock);
        return status;
      }

      HANDLE targetFileHandle = WdfIoTargetWdmGetTargetFileHandle(localTarget);
      if (!targetFileHandle || targetFileHandle == INVALID_HANDLE_VALUE) {
        WdfIoTargetClose(localTarget);
        WdfObjectDelete(localTarget);
        WdfWaitLockRelease(context->stateLock);
        return STATUS_INVALID_HANDLE;
      }

      const uint16_t effectiveVid = params.VendorId != 0 ? params.VendorId : defaults.vendorId;
      const uint16_t effectivePid = params.ProductId != 0 ? params.ProductId : defaults.productId;
      const uint16_t effectiveVer = params.VersionNumber != 0 ? params.VersionNumber : defaults.versionNumber;

      VHF_CONFIG vhfConfig;
      VHF_CONFIG_INIT(
        &vhfConfig,
        targetFileHandle,
        defaults.reportDescriptorLength,
        const_cast<PUCHAR>(defaults.reportDescriptor)
      );
      vhfConfig.VhfClientContext = context;
      vhfConfig.VendorID = effectiveVid;
      vhfConfig.ProductID = effectivePid;
      vhfConfig.VersionNumber = effectiveVer;
      vhfConfig.HardwareIDs = const_cast<PWSTR>(defaults.hardwareIds);
      vhfConfig.HardwareIDsLength = static_cast<USHORT>(defaults.hardwareIdsBytes);
      constexpr GUID kZeroGuid {};
      if (memcmp(&params.ContainerGuid, &kZeroGuid, sizeof(GUID)) != 0) {
        vhfConfig.ContainerID = params.ContainerGuid;
      }
      vhfConfig.EvtVhfAsyncOperationWriteReport = EvtVhfAsyncWriteReport;
      vhfConfig.EvtVhfAsyncOperationGetFeature = EvtVhfAsyncGetFeature;
      vhfConfig.EvtVhfAsyncOperationSetFeature = EvtVhfAsyncSetFeature;
      vhfConfig.EvtVhfCleanup = EvtVhfCleanup;

      VHFHANDLE vhfHandle = nullptr;
      status = VhfCreate(&vhfConfig, &vhfHandle);
      if (!NT_SUCCESS(status)) {
        WdfIoTargetClose(localTarget);
        WdfObjectDelete(localTarget);
        WdfWaitLockRelease(context->stateLock);
        return status;
      }

      context->localTarget = localTarget;
      context->vhfHandle = vhfHandle;
      context->activeProfile = profile;
      context->maxInputBytes = defaults.maxInputBytes;
      context->maxOutputBytes = defaults.maxOutputBytes;

      status = VhfStart(vhfHandle);
      if (!NT_SUCCESS(status)) {
        context->vhfHandle = nullptr;
        context->localTarget = nullptr;
        context->activeProfile = SLHID::SLHID_PROFILE_UNKNOWN;
        context->maxInputBytes = 0;
        context->maxOutputBytes = 0;
        context->destroying = true;
        WdfWaitLockRelease(context->stateLock);
        VhfDelete(vhfHandle, TRUE);
        WdfIoTargetClose(localTarget);
        WdfObjectDelete(localTarget);
        WdfWaitLockAcquire(context->stateLock, nullptr);
        context->destroying = false;
        WdfWaitLockRelease(context->stateLock);
        return status;
      }

      context->vhfStarted = true;
      IncrementActiveSlots();
      SubmitNeutralReport(context);
      WdfWaitLockRelease(context->stateLock);

      outInfo.ActiveProfile = params.Profile;
      outInfo.VendorId = effectiveVid;
      outInfo.ProductId = effectivePid;
      outInfo.MaxInputBytes = defaults.maxInputBytes;
      outInfo.MaxOutputBytes = defaults.maxOutputBytes;
      return STATUS_SUCCESS;
    }

  }  // namespace

  NTSTATUS SlotDevice_Initialize(_In_ WDFDEVICE device, _Inout_ DEVICE_CONTEXT *context) {
    NTSTATUS status = WdfWaitLockCreate(WDF_NO_OBJECT_ATTRIBUTES, &context->stateLock);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    status = WdfSpinLockCreate(WDF_NO_OBJECT_ATTRIBUTES, &context->ioLock);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    status = WdfDeviceCreateDeviceInterface(device, &SLHID::SLHID_SLOT_INTERFACE_GUID, nullptr);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    WDF_IO_QUEUE_CONFIG defaultQueueConfig;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&defaultQueueConfig, WdfIoQueueDispatchParallel);
    defaultQueueConfig.EvtIoDeviceControl = SlotDevice_EvtIoDeviceControl;

    WDFQUEUE defaultQueue = nullptr;
    status = WdfIoQueueCreate(device, &defaultQueueConfig, WDF_NO_OBJECT_ATTRIBUTES, &defaultQueue);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    WDF_IO_QUEUE_CONFIG manualQueueConfig;
    WDF_IO_QUEUE_CONFIG_INIT(&manualQueueConfig, WdfIoQueueDispatchManual);
    status = WdfIoQueueCreate(device, &manualQueueConfig, WDF_NO_OBJECT_ATTRIBUTES, &context->outputReadQueue);
    return status;
  }

  void SlotDevice_Teardown(_Inout_ DEVICE_CONTEXT *context) {
    if (!context || context->isControlNode) {
      return;
    }

    CancelPendingOutputReads(context);

    if (context->stateLock) {
      WdfWaitLockAcquire(context->stateLock, nullptr);
      DestroyVhfLocked(context);
      WdfWaitLockRelease(context->stateLock);
    }
  }

  VOID SlotDevice_EvtFileCreate(
    _In_ WDFDEVICE device,
    _In_ WDFREQUEST request,
    _In_ WDFFILEOBJECT fileObject
  ) {
    auto *context = GetDeviceContext(device);
    NTSTATUS status = STATUS_SUCCESS;

    // Enforce single exclusive owner handle per dynamic gamepad slot.
    WdfSpinLockAcquire(context->ioLock);
    if (context->ownerFile != nullptr && context->ownerFile != fileObject) {
      status = STATUS_SHARING_VIOLATION;
    } else {
      context->ownerFile = fileObject;
    }
    WdfSpinLockRelease(context->ioLock);

    WdfRequestComplete(request, status);
  }

  VOID SlotDevice_EvtFileCleanup(_In_ WDFFILEOBJECT fileObject) {
    WDFDEVICE device = WdfFileObjectGetDevice(fileObject);
    if (!device) {
      return;
    }
    auto *context = GetDeviceContext(device);

    bool isOwner = false;
    WdfSpinLockAcquire(context->ioLock);
    if (context->ownerFile == fileObject) {
      isOwner = true;
    }
    WdfSpinLockRelease(context->ioLock);

    if (isOwner) {
      SlotDevice_Teardown(context);
    }
  }

  VOID SlotDevice_EvtFileClose(_In_ WDFFILEOBJECT fileObject) {
    WDFDEVICE device = WdfFileObjectGetDevice(fileObject);
    if (!device) {
      return;
    }
    auto *context = GetDeviceContext(device);

    bool isOwner = false;
    WdfSpinLockAcquire(context->ioLock);
    if (context->ownerFile == fileObject) {
      context->ownerFile = nullptr;
      isOwner = true;
    }
    WdfSpinLockRelease(context->ioLock);

    if (isOwner) {
      SlotDevice_Teardown(context);
    }
  }

  NTSTATUS SlotDevice_EvtReleaseHardware(
    _In_ WDFDEVICE device,
    _In_ WDFCMRESLIST /*resourcesTranslated*/
  ) {
    auto *context = GetDeviceContext(device);
    SlotDevice_Teardown(context);
    return STATUS_SUCCESS;
  }

  void SlotDevice_EvtIoDeviceControl(
    _In_ WDFQUEUE queue,
    _In_ WDFREQUEST request,
    _In_ size_t outputBufferLength,
    _In_ size_t inputBufferLength,
    _In_ ULONG ioControlCode
  ) {
    WDFDEVICE device = WdfIoQueueGetDevice(queue);
    auto *context = GetDeviceContext(device);

    // Enforce strict exclusive-owner authorization on slot mutation and output-read IOCTLs.
    const bool isReadOnlyInfo =
      ioControlCode == SLHID_IOCTL_GET_PROTOCOL_VERSION ||
      ioControlCode == SLHID_IOCTL_GET_CAPABILITIES;
    WDFFILEOBJECT caller = WdfRequestGetFileObject(request);
    WdfSpinLockAcquire(context->ioLock);
    const bool authorized = isReadOnlyInfo
      ? (context->ownerFile == nullptr || caller == context->ownerFile)
      : (caller != nullptr && caller == context->ownerFile);
    WdfSpinLockRelease(context->ioLock);
    if (!authorized) {
      WdfRequestCompleteWithInformation(request, STATUS_ACCESS_DENIED, 0);
      return;
    }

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

      case SLHID_IOCTL_CREATE_DEVICE: {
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
        status = CreateSlotVhf(context, *in, *out);
        if (NT_SUCCESS(status)) {
          bytesReturned = sizeof(*out);
        }
        break;
      }

      case SLHID_IOCTL_SUBMIT_INPUT_REPORT: {
        if (inputBufferLength < sizeof(SLHID::SLHID_INPUT_REPORT)) {
          status = STATUS_BUFFER_TOO_SMALL;
          break;
        }
        SLHID::SLHID_INPUT_REPORT *in = nullptr;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(*in), reinterpret_cast<PVOID *>(&in), nullptr);
        if (!NT_SUCCESS(status)) {
          break;
        }
        if (in->Length == 0 || in->Length > SLHID_MAX_REPORT_BYTES) {
          status = STATUS_INVALID_PARAMETER;
          break;
        }
        WdfWaitLockAcquire(context->stateLock, nullptr);
        if (!context->vhfHandle || !context->vhfStarted) {
          WdfWaitLockRelease(context->stateLock);
          status = STATUS_DEVICE_NOT_READY;
          break;
        }
        HID_XFER_PACKET packet {};
        packet.reportId = in->Data[0];
        packet.reportBuffer = in->Data;
        packet.reportBufferLen = in->Length;
        status = VhfReadReportSubmit(context->vhfHandle, &packet);
        WdfWaitLockRelease(context->stateLock);
        break;
      }

      case SLHID_IOCTL_READ_OUTPUT_REPORT: {
        if (outputBufferLength < sizeof(SLHID::SLHID_OUTPUT_REPORT_EVENT)) {
          status = STATUS_BUFFER_TOO_SMALL;
          break;
        }
        SLHID::SLHID_OUTPUT_REPORT_EVENT queued {};
        bool haveQueued = false;
        WdfSpinLockAcquire(context->ioLock);
        if (context->ringCount > 0) {
          queued = context->outputRing[context->ringHead];
          context->ringHead = (context->ringHead + 1) % kOutputRingCapacity;
          context->ringCount--;
          haveQueued = true;
        } else {
          // Forward under ioLock so EvtVhfAsyncWriteReport cannot miss this waiter.
          status = WdfRequestForwardToIoQueue(request, context->outputReadQueue);
        }
        WdfSpinLockRelease(context->ioLock);

        if (haveQueued) {
          CompleteOutputReadRequest(request, queued);
          return;
        }
        if (NT_SUCCESS(status)) {
          // Request stays pending until EvtVhfAsyncWriteReport or teardown completes it.
          return;
        }
        break;
      }

      case SLHID_IOCTL_SET_FEATURE_REPORT: {
        if (inputBufferLength < sizeof(SLHID::SLHID_FEATURE_REPORT)) {
          status = STATUS_BUFFER_TOO_SMALL;
          break;
        }
        SLHID::SLHID_FEATURE_REPORT *in = nullptr;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(*in), reinterpret_cast<PVOID *>(&in), nullptr);
        if (!NT_SUCCESS(status)) {
          break;
        }
        if (in->Length == 0 || in->Length > SLHID_MAX_FEATURE_BYTES) {
          status = STATUS_INVALID_PARAMETER;
          break;
        }
        WdfWaitLockAcquire(context->stateLock, nullptr);
        int targetIdx = -1;
        for (uint32_t i = 0; i < SLHID_MAX_FEATURE_REPORTS; ++i) {
          if (context->featureCache[i].valid && context->featureCache[i].reportId == in->ReportId) {
            targetIdx = static_cast<int>(i);
            break;
          }
          if (!context->featureCache[i].valid && targetIdx < 0) {
            targetIdx = static_cast<int>(i);
          }
        }
        if (targetIdx < 0) {
          WdfWaitLockRelease(context->stateLock);
          status = STATUS_INSUFFICIENT_RESOURCES;
          break;
        }
        auto &slot = context->featureCache[targetIdx];
        slot.valid = true;
        slot.reportId = in->ReportId;
        slot.length = in->Length;
        memcpy(slot.data, in->Data, in->Length);
        WdfWaitLockRelease(context->stateLock);
        status = STATUS_SUCCESS;
        break;
      }

      case SLHID_IOCTL_DESTROY_DEVICE: {
        SlotDevice_Teardown(context);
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
