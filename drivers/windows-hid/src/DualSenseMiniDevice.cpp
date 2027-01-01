/**
 * @file drivers/windows-hid/src/DualSenseMiniDevice.cpp
 * @brief UMDF 2 `mshidumdf` HID minidriver for virtual DualSense (`SWD\SideLantern\HID_DualSense`).
 *
 * Unlike inbox `vhf.sys`, a UMDF 2 HID minidriver sitting beneath `mshidumdf.sys` handles
 * `IOCTL_HID_GET_STRING` directly, allowing native titles (such as Sony `libScePad` / RE Engine)
 * to read authentic DualSense Manufacturer, Product, and Serial Number strings while remaining
 * 100% user-mode with zero kernel binaries.
 */

// standard includes
#include <stdio.h>
#include <string.h>

// local includes
#include "Driver.h"
#include "HidDescriptors.h"

namespace SideLantern::Hid {

  namespace {

    constexpr wchar_t kDualSenseManufacturer[] = L"Sony Interactive Entertainment";
    constexpr wchar_t kDualSenseProduct[] = L"DualSense Wireless Controller";

    SRWLOCK g_miniRegistryLock = SRWLOCK_INIT;
    DEVICE_CONTEXT *g_miniSlots[SLHID_MAX_SLOTS] {};

    bool IsZeroGuid(const GUID &guid) noexcept {
      constexpr GUID kZero {};
      return memcmp(&guid, &kZero, sizeof(GUID)) == 0;
    }

    bool GuidsEqual(const GUID &a, const GUID &b) noexcept {
      return memcmp(&a, &b, sizeof(GUID)) == 0;
    }

    bool ParseGuidString(const wchar_t *text, GUID &outGuid) noexcept {
      if (!text) {
        return false;
      }
      unsigned long d1 = 0;
      unsigned int d2 = 0;
      unsigned int d3 = 0;
      unsigned int d4[8] {};
      const int parsed = swscanf_s(
        text,
        L"{%8lx-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x}",
        &d1,
        &d2,
        &d3,
        &d4[0],
        &d4[1],
        &d4[2],
        &d4[3],
        &d4[4],
        &d4[5],
        &d4[6],
        &d4[7]
      );
      if (parsed != 11) {
        return false;
      }
      outGuid.Data1 = d1;
      outGuid.Data2 = static_cast<unsigned short>(d2);
      outGuid.Data3 = static_cast<unsigned short>(d3);
      for (int i = 0; i < 8; ++i) {
        outGuid.Data4[i] = static_cast<unsigned char>(d4[i]);
      }
      return true;
    }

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

    void WriteLe16(uint8_t *dst, uint16_t value) noexcept {
      dst[0] = static_cast<uint8_t>(value & 0xFFU);
      dst[1] = static_cast<uint8_t>((value >> 8) & 0xFFU);
    }

    void WriteLe32(uint8_t *dst, uint32_t value) noexcept {
      dst[0] = static_cast<uint8_t>(value & 0xFFU);
      dst[1] = static_cast<uint8_t>((value >> 8) & 0xFFU);
      dst[2] = static_cast<uint8_t>((value >> 16) & 0xFFU);
      dst[3] = static_cast<uint8_t>((value >> 24) & 0xFFU);
    }

    void FormatSerialMac(const uint8_t mac[SLHID_MAC_BYTES], wchar_t (&out)[24]) noexcept {
      swprintf_s(
        out,
        L"%02X%02X%02X%02X%02X%02X",
        static_cast<unsigned>(mac[0]),
        static_cast<unsigned>(mac[1]),
        static_cast<unsigned>(mac[2]),
        static_cast<unsigned>(mac[3]),
        static_cast<unsigned>(mac[4]),
        static_cast<unsigned>(mac[5])
      );
    }

    void SeedDefaultDualSenseFeatures(_Inout_ DEVICE_CONTEXT *context, const uint8_t mac[SLHID_MAC_BYTES]) noexcept {
      memset(context->featureCache, 0, sizeof(context->featureCache));

      // Feature 0x05: Identity IMU calibration (41 bytes).
      auto &cal = context->featureCache[0];
      cal.valid = true;
      cal.reportId = 0x05;
      cal.length = 41;
      cal.data[0] = 0x05;
      WriteLe16(&cal.data[7], 0x2000U);
      WriteLe16(&cal.data[9], 0xE000U);
      WriteLe16(&cal.data[11], 0x2000U);
      WriteLe16(&cal.data[13], 0xE000U);
      WriteLe16(&cal.data[15], 0x2000U);
      WriteLe16(&cal.data[17], 0xE000U);
      WriteLe16(&cal.data[19], 0x0258U);
      WriteLe16(&cal.data[21], 0x0258U);
      WriteLe16(&cal.data[23], 0x2000U);
      WriteLe16(&cal.data[25], 0xE000U);
      WriteLe16(&cal.data[27], 0x2000U);
      WriteLe16(&cal.data[29], 0xE000U);
      WriteLe16(&cal.data[31], 0x2000U);
      WriteLe16(&cal.data[33], 0xE000U);

      // Feature 0x09: Pairing info / MAC (20 bytes, reversed byte order per DualSense convention).
      auto &pairing = context->featureCache[1];
      pairing.valid = true;
      pairing.reportId = 0x09;
      pairing.length = 20;
      pairing.data[0] = 0x09;
      for (uint32_t i = 0; i < SLHID_MAC_BYTES; ++i) {
        pairing.data[1 + i] = mac[SLHID_MAC_BYTES - 1 - i];
      }

      // Feature 0x20: Firmware version info (64 bytes, standard DualSense BDM-020/030 USB layout).
      auto &fw = context->featureCache[2];
      fw.valid = true;
      fw.reportId = 0x20;
      fw.length = 64;
      fw.data[0] = 0x20;
      static constexpr char kBuildDate[11] = {'O', 'c', 't', ' ', '2', '8', ' ', '2', '0', '2', '4'};
      static constexpr char kBuildTime[8] = {'1', '2', ':', '0', '0', ':', '0', '0'};
      memcpy(&fw.data[1], kBuildDate, sizeof(kBuildDate));
      memcpy(&fw.data[12], kBuildTime, sizeof(kBuildTime));
      WriteLe16(&fw.data[20], 0x0001U);
      WriteLe16(&fw.data[22], 0x0004U);
      WriteLe32(&fw.data[24], 0x00000400U);
      WriteLe32(&fw.data[28], 0x00050000U);
      WriteLe16(&fw.data[44], 0x0520U);
      WriteLe32(&fw.data[48], 0x00010000U);
      WriteLe32(&fw.data[52], 0x00010000U);
      WriteLe32(&fw.data[56], 0x00010000U);
    }

    NTSTATUS CopyToRequestOutput(_In_ WDFREQUEST request, _In_reads_bytes_(length) const void *src, size_t length) {
      WDFMEMORY memory = nullptr;
      NTSTATUS status = WdfRequestRetrieveOutputMemory(request, &memory);
      if (!NT_SUCCESS(status)) {
        return status;
      }
      size_t outLen = 0;
      WdfMemoryGetBuffer(memory, &outLen);
      if (outLen < length) {
        return STATUS_INVALID_BUFFER_SIZE;
      }
      status = WdfMemoryCopyFromBuffer(memory, 0, const_cast<void *>(src), length);
      if (!NT_SUCCESS(status)) {
        return status;
      }
      WdfRequestSetInformation(request, length);
      return STATUS_SUCCESS;
    }

    NTSTATUS ExtractHidXferToRead(_In_ WDFREQUEST request, _Out_ HID_XFER_PACKET *packet) {
      WDFMEMORY inMem = nullptr;
      NTSTATUS status = WdfRequestRetrieveInputMemory(request, &inMem);
      if (!NT_SUCCESS(status)) {
        return status;
      }
      size_t inLen = 0;
      PVOID inBuf = WdfMemoryGetBuffer(inMem, &inLen);
      if (!inBuf || inLen < sizeof(UCHAR)) {
        return STATUS_INVALID_BUFFER_SIZE;
      }
      packet->reportId = *static_cast<PUCHAR>(inBuf);

      WDFMEMORY outMem = nullptr;
      status = WdfRequestRetrieveOutputMemory(request, &outMem);
      if (!NT_SUCCESS(status)) {
        return status;
      }
      size_t outLen = 0;
      PVOID outBuf = WdfMemoryGetBuffer(outMem, &outLen);
      if (!outBuf || outLen == 0) {
        return STATUS_INVALID_BUFFER_SIZE;
      }
      packet->reportBuffer = static_cast<PUCHAR>(outBuf);
      packet->reportBufferLen = static_cast<ULONG>(outLen);
      return STATUS_SUCCESS;
    }

    NTSTATUS ExtractHidXferToWrite(_In_ WDFREQUEST request, _Out_ HID_XFER_PACKET *packet) {
      WDFMEMORY outMem = nullptr;
      NTSTATUS status = WdfRequestRetrieveOutputMemory(request, &outMem);
      if (!NT_SUCCESS(status)) {
        return status;
      }
      size_t outLen = 0;
      WdfMemoryGetBuffer(outMem, &outLen);
      packet->reportId = static_cast<UCHAR>(outLen);

      WDFMEMORY inMem = nullptr;
      status = WdfRequestRetrieveInputMemory(request, &inMem);
      if (!NT_SUCCESS(status)) {
        return status;
      }
      size_t inLen = 0;
      PVOID inBuf = WdfMemoryGetBuffer(inMem, &inLen);
      if (!inBuf || inLen == 0) {
        return STATUS_INVALID_BUFFER_SIZE;
      }
      packet->reportBuffer = static_cast<PUCHAR>(inBuf);
      packet->reportBufferLen = static_cast<ULONG>(inLen);
      return STATUS_SUCCESS;
    }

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

    void CancelManualQueue(_In_opt_ WDFQUEUE queue) {
      if (!queue) {
        return;
      }
      for (;;) {
        WDFREQUEST pending = nullptr;
        NTSTATUS status = WdfIoQueueRetrieveNextRequest(queue, &pending);
        if (!NT_SUCCESS(status) || !pending) {
          break;
        }
        WdfRequestCompleteWithInformation(pending, STATUS_CANCELLED, 0);
      }
    }

    void PushInputReportLocked(_Inout_ DEVICE_CONTEXT *context, _In_reads_bytes_(length) const uint8_t *data, uint32_t length) {
      WDFREQUEST pendingRead = nullptr;
      WdfSpinLockAcquire(context->ioLock);
      const uint32_t copyLen = length > SLHID_MAX_REPORT_BYTES ? SLHID_MAX_REPORT_BYTES : length;
      memcpy(context->lastInputReport, data, copyLen);
      context->lastInputLength = copyLen;
      if (context->hidReadQueue) {
        static_cast<void>(WdfIoQueueRetrieveNextRequest(context->hidReadQueue, &pendingRead));
      }
      WdfSpinLockRelease(context->ioLock);

      if (pendingRead) {
        NTSTATUS status = CopyToRequestOutput(pendingRead, data, copyLen);
        WdfRequestComplete(pendingRead, status);
      }
    }

    void SubmitNeutralMiniReport(_Inout_ DEVICE_CONTEXT *context) {
      uint8_t buffer[SLHID_MAX_REPORT_BYTES] {};
      uint32_t length = 0;
      if (BuildNeutralInputReport(SLHID::SLHID_PROFILE_DUALSENSE, buffer, &length) && length > 0) {
        PushInputReportLocked(context, buffer, length);
      }
    }

    void DeliverOutputReportToHost(_Inout_ DEVICE_CONTEXT *context, uint8_t reportId, const uint8_t *data, uint32_t length) {
      SLHID::SLHID_OUTPUT_REPORT_EVENT evt {};
      evt.ReportId = reportId;
      evt.Timestamp100ns = QueryMonotonic100ns();
      const uint32_t copyLen = length > SLHID_MAX_REPORT_BYTES ? SLHID_MAX_REPORT_BYTES : length;
      evt.Length = copyLen;
      if (copyLen > 0) {
        memcpy(evt.Data, data, copyLen);
      }

      WDFREQUEST pending = nullptr;
      WdfSpinLockAcquire(context->ioLock);
      WDFFILEOBJECT owner = context->ownerFile;
      if (owner) {
        pending = ControlDevice_PopMiniOutputRead(owner);
      }
      if (!pending) {
        if (context->ringCount == kOutputRingCapacity) {
          context->ringHead = (context->ringHead + 1) % kOutputRingCapacity;
          context->ringCount--;
        }
        const uint32_t tail = (context->ringHead + context->ringCount) % kOutputRingCapacity;
        context->outputRing[tail] = evt;
        context->ringCount++;
      }
      WdfSpinLockRelease(context->ioLock);

      if (pending) {
        CompleteOutputReadRequest(pending, evt);
      }
    }

    DEVICE_CONTEXT *FindMiniSlotLocked(const GUID &containerGuid) noexcept {
      if (IsZeroGuid(containerGuid)) {
        return nullptr;
      }
      for (uint32_t i = 0; i < SLHID_MAX_SLOTS; ++i) {
        if (g_miniSlots[i] && GuidsEqual(g_miniSlots[i]->containerGuid, containerGuid)) {
          return g_miniSlots[i];
        }
      }
      return nullptr;
    }

    NTSTATUS HandleGetString(_In_ DEVICE_CONTEXT *context, _In_ WDFREQUEST request) {
      WDFMEMORY inMem = nullptr;
      NTSTATUS status = WdfRequestRetrieveInputMemory(request, &inMem);
      if (!NT_SUCCESS(status)) {
        return status;
      }
      size_t inLen = 0;
      PVOID inBuf = WdfMemoryGetBuffer(inMem, &inLen);
      if (!inBuf || inLen < sizeof(ULONG)) {
        return STATUS_INVALID_BUFFER_SIZE;
      }
      const ULONG stringId = (*static_cast<PULONG>(inBuf)) & 0xFFFFUL;

      switch (stringId) {
        case HID_STRING_ID_IMANUFACTURER:
          return CopyToRequestOutput(request, kDualSenseManufacturer, sizeof(kDualSenseManufacturer));
        case HID_STRING_ID_IPRODUCT:
          return CopyToRequestOutput(request, kDualSenseProduct, sizeof(kDualSenseProduct));
        case HID_STRING_ID_ISERIALNUMBER: {
          wchar_t serialCopy[24] {};
          WdfWaitLockAcquire(context->stateLock, nullptr);
          memcpy(serialCopy, context->serialString, sizeof(serialCopy));
          WdfWaitLockRelease(context->stateLock);
          const size_t bytes = (wcsnlen(serialCopy, 23) + 1) * sizeof(wchar_t);
          return CopyToRequestOutput(request, serialCopy, bytes);
        }
        default:
          return STATUS_INVALID_PARAMETER;
      }
    }

  }  // namespace

  NTSTATUS DualSenseMini_Initialize(_In_ WDFDEVICE device, _Inout_ DEVICE_CONTEXT *context) {
    NTSTATUS status = WdfWaitLockCreate(WDF_NO_OBJECT_ATTRIBUTES, &context->stateLock);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    status = WdfSpinLockCreate(WDF_NO_OBJECT_ATTRIBUTES, &context->ioLock);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    ProfileDefaults defaults {};
    if (!GetProfileDefaults(SLHID::SLHID_PROFILE_DUALSENSE, defaults)) {
      return STATUS_INVALID_DEVICE_STATE;
    }

    wchar_t containerStr[64] {};
    ULONG retLen = 0;
    status = WdfDeviceQueryProperty(
      device,
      DevicePropertyContainerID,
      sizeof(containerStr),
      containerStr,
      &retLen
    );
    memset(&context->containerGuid, 0, sizeof(GUID));
    if (NT_SUCCESS(status) && retLen >= sizeof(wchar_t) * 38) {
      containerStr[63] = L'\0';
      static_cast<void>(ParseGuidString(containerStr, context->containerGuid));
    }

    context->activeProfile = SLHID::SLHID_PROFILE_DUALSENSE;
    context->maxInputBytes = defaults.maxInputBytes;
    context->maxOutputBytes = defaults.maxOutputBytes;

    context->hidDescriptor.bLength = sizeof(HID_DESCRIPTOR);
    context->hidDescriptor.bDescriptorType = HID_HID_DESCRIPTOR_TYPE;
    context->hidDescriptor.bcdHID = 0x0111;
    context->hidDescriptor.bCountry = 0;
    context->hidDescriptor.bNumDescriptors = 1;
    context->hidDescriptor.DescriptorList[0].bReportType = HID_REPORT_DESCRIPTOR_TYPE;
    context->hidDescriptor.DescriptorList[0].wReportLength = defaults.reportDescriptorLength;

    context->hidAttributes.Size = sizeof(HID_DEVICE_ATTRIBUTES);
    context->hidAttributes.VendorID = defaults.vendorId;
    context->hidAttributes.ProductID = defaults.productId;
    context->hidAttributes.VersionNumber = defaults.versionNumber;

    const uint8_t defaultMac[SLHID_MAC_BYTES] = {0x02, 0x00, 0x53, 0x4C, 0x00, 0x01};
    FormatSerialMac(defaultMac, context->serialString);
    SeedDefaultDualSenseFeatures(context, defaultMac);
    BuildNeutralInputReport(SLHID::SLHID_PROFILE_DUALSENSE, context->lastInputReport, &context->lastInputLength);

    WDF_IO_QUEUE_CONFIG defaultQueueConfig;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&defaultQueueConfig, WdfIoQueueDispatchParallel);
    defaultQueueConfig.EvtIoDeviceControl = DualSenseMini_EvtIoDeviceControl;

    WDFQUEUE defaultQueue = nullptr;
    status = WdfIoQueueCreate(device, &defaultQueueConfig, WDF_NO_OBJECT_ATTRIBUTES, &defaultQueue);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    WDF_IO_QUEUE_CONFIG manualReadConfig;
    WDF_IO_QUEUE_CONFIG_INIT(&manualReadConfig, WdfIoQueueDispatchManual);
    status = WdfIoQueueCreate(device, &manualReadConfig, WDF_NO_OBJECT_ATTRIBUTES, &context->hidReadQueue);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    AcquireSRWLockExclusive(&g_miniRegistryLock);
    for (uint32_t i = 0; i < SLHID_MAX_SLOTS; ++i) {
      if (g_miniSlots[i] == nullptr) {
        g_miniSlots[i] = context;
        break;
      }
    }
    ReleaseSRWLockExclusive(&g_miniRegistryLock);

    return STATUS_SUCCESS;
  }

  NTSTATUS DualSenseMini_EvtReleaseHardware(
    _In_ WDFDEVICE device,
    _In_ WDFCMRESLIST /*resourcesTranslated*/
  ) {
    auto *context = GetDeviceContext(device);
    if (!context) {
      return STATUS_SUCCESS;
    }

    bool wasBound = false;
    WDFFILEOBJECT prevOwner = nullptr;
    AcquireSRWLockExclusive(&g_miniRegistryLock);
    for (uint32_t i = 0; i < SLHID_MAX_SLOTS; ++i) {
      if (g_miniSlots[i] == context) {
        g_miniSlots[i] = nullptr;
      }
    }
    if (context->miniBound) {
      WdfSpinLockAcquire(context->ioLock);
      prevOwner = context->ownerFile;
      context->ownerFile = nullptr;
      WdfSpinLockRelease(context->ioLock);
      context->miniBound = false;
      wasBound = true;
    }
    ReleaseSRWLockExclusive(&g_miniRegistryLock);

    if (prevOwner) {
      ControlDevice_CancelMiniOutputReads(prevOwner);
    }
    if (wasBound) {
      DecrementActiveSlots();
    }

    CancelManualQueue(context->hidReadQueue);
    return STATUS_SUCCESS;
  }

  void DualSenseMini_EvtIoDeviceControl(
    _In_ WDFQUEUE queue,
    _In_ WDFREQUEST request,
    _In_ size_t /*outputBufferLength*/,
    _In_ size_t /*inputBufferLength*/,
    _In_ ULONG ioControlCode
  ) {
    WDFDEVICE device = WdfIoQueueGetDevice(queue);
    auto *context = GetDeviceContext(device);
    NTSTATUS status = STATUS_NOT_IMPLEMENTED;
    bool completeRequest = true;

    switch (ioControlCode) {
      case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        status = CopyToRequestOutput(request, &context->hidDescriptor, sizeof(context->hidDescriptor));
        break;

      case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        status = CopyToRequestOutput(request, &context->hidAttributes, sizeof(context->hidAttributes));
        break;

      case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        status = CopyToRequestOutput(request, kDualSenseReportDescriptor, sizeof(kDualSenseReportDescriptor));
        break;

      case IOCTL_HID_GET_STRING:
        status = HandleGetString(context, request);
        break;

      case IOCTL_HID_READ_REPORT:
        status = WdfRequestForwardToIoQueue(request, context->hidReadQueue);
        if (NT_SUCCESS(status)) {
          completeRequest = false;
        }
        break;

      case IOCTL_HID_WRITE_REPORT:
      case IOCTL_UMDF_HID_SET_OUTPUT_REPORT: {
        HID_XFER_PACKET packet {};
        status = ExtractHidXferToWrite(request, &packet);
        if (NT_SUCCESS(status)) {
          DeliverOutputReportToHost(context, packet.reportId, packet.reportBuffer, packet.reportBufferLen);
          WdfRequestSetInformation(request, packet.reportBufferLen);
        }
        break;
      }

      case IOCTL_UMDF_HID_GET_FEATURE: {
        HID_XFER_PACKET packet {};
        status = ExtractHidXferToRead(request, &packet);
        if (NT_SUCCESS(status)) {
          status = STATUS_NOT_SUPPORTED;
          WdfWaitLockAcquire(context->stateLock, nullptr);
          for (uint32_t i = 0; i < SLHID_MAX_FEATURE_REPORTS; ++i) {
            const auto &entry = context->featureCache[i];
            if (entry.valid && entry.reportId == packet.reportId) {
              const uint32_t copyLen = entry.length < packet.reportBufferLen
                ? entry.length
                : packet.reportBufferLen;
              memcpy(packet.reportBuffer, entry.data, copyLen);
              WdfRequestSetInformation(request, copyLen);
              status = STATUS_SUCCESS;
              break;
            }
          }
          WdfWaitLockRelease(context->stateLock);
        }
        break;
      }

      case IOCTL_UMDF_HID_SET_FEATURE: {
        HID_XFER_PACKET packet {};
        status = ExtractHidXferToWrite(request, &packet);
        if (NT_SUCCESS(status)) {
          WdfRequestSetInformation(request, packet.reportBufferLen);
        }
        break;
      }

      case IOCTL_UMDF_HID_GET_INPUT_REPORT: {
        HID_XFER_PACKET packet {};
        status = ExtractHidXferToRead(request, &packet);
        if (NT_SUCCESS(status)) {
          uint8_t snapshot[SLHID_MAX_REPORT_BYTES] {};
          uint32_t snapLen = 0;
          WdfSpinLockAcquire(context->ioLock);
          snapLen = context->lastInputLength;
          if (snapLen > 0) {
            memcpy(snapshot, context->lastInputReport, snapLen);
          }
          WdfSpinLockRelease(context->ioLock);
          if (snapLen == 0) {
            status = STATUS_DEVICE_NOT_READY;
          } else {
            const uint32_t copyLen = snapLen < packet.reportBufferLen ? snapLen : packet.reportBufferLen;
            memcpy(packet.reportBuffer, snapshot, copyLen);
            WdfRequestSetInformation(request, copyLen);
            status = STATUS_SUCCESS;
          }
        }
        break;
      }

      case IOCTL_HID_GET_INDEXED_STRING:
      case IOCTL_HID_SEND_IDLE_NOTIFICATION_REQUEST:
      case IOCTL_HID_ACTIVATE_DEVICE:
      case IOCTL_HID_DEACTIVATE_DEVICE:
      case IOCTL_GET_PHYSICAL_DESCRIPTOR:
      default:
        status = STATUS_NOT_IMPLEMENTED;
        break;
    }

    if (completeRequest) {
      WdfRequestComplete(request, status);
    }
  }

  NTSTATUS DualSenseMini_BindFromControl(
    _In_ WDFFILEOBJECT ownerFile,
    const SLHID::SLHID_CREATE_DEVICE_PARAMS &params,
    SLHID::SLHID_CREATE_DEVICE_OUT &outInfo
  ) {
    if (params.Profile != static_cast<UINT32>(SLHID::SLHID_PROFILE_DUALSENSE) || IsZeroGuid(params.ContainerGuid)) {
      return STATUS_INVALID_PARAMETER;
    }

    AcquireSRWLockExclusive(&g_miniRegistryLock);
    DEVICE_CONTEXT *slot = FindMiniSlotLocked(params.ContainerGuid);
    if (!slot) {
      ReleaseSRWLockExclusive(&g_miniRegistryLock);
      return STATUS_NOT_FOUND;
    }
    if (slot->miniBound && slot->ownerFile != ownerFile) {
      ReleaseSRWLockExclusive(&g_miniRegistryLock);
      return STATUS_OBJECT_NAME_COLLISION;
    }

    const bool newlyBound = !slot->miniBound;
    slot->miniBound = true;
    WdfSpinLockAcquire(slot->ioLock);
    slot->ownerFile = ownerFile;
    WdfSpinLockRelease(slot->ioLock);

    WdfWaitLockAcquire(slot->stateLock, nullptr);
    bool hasMac = false;
    for (uint32_t i = 0; i < SLHID_MAC_BYTES; ++i) {
      if (params.SerialMac[i] != 0) {
        hasMac = true;
        break;
      }
    }
    if (hasMac) {
      FormatSerialMac(params.SerialMac, slot->serialString);
      // Refresh Feature 0x09 MAC bytes immediately.
      for (uint32_t i = 0; i < SLHID_MAX_FEATURE_REPORTS; ++i) {
        if (slot->featureCache[i].valid && slot->featureCache[i].reportId == 0x09 && slot->featureCache[i].length >= 7) {
          for (uint32_t b = 0; b < SLHID_MAC_BYTES; ++b) {
            slot->featureCache[i].data[1 + b] = params.SerialMac[SLHID_MAC_BYTES - 1 - b];
          }
          break;
        }
      }
    }
    if (params.VendorId != 0) {
      slot->hidAttributes.VendorID = params.VendorId;
    }
    if (params.ProductId != 0) {
      slot->hidAttributes.ProductID = params.ProductId;
    }
    if (params.VersionNumber != 0) {
      slot->hidAttributes.VersionNumber = params.VersionNumber;
    }
    outInfo.ActiveProfile = static_cast<UINT32>(SLHID::SLHID_PROFILE_DUALSENSE);
    outInfo.VendorId = slot->hidAttributes.VendorID;
    outInfo.ProductId = slot->hidAttributes.ProductID;
    outInfo.MaxInputBytes = slot->maxInputBytes;
    outInfo.MaxOutputBytes = slot->maxOutputBytes;
    WdfWaitLockRelease(slot->stateLock);

    if (newlyBound) {
      IncrementActiveSlots();
    }
    SubmitNeutralMiniReport(slot);
    ReleaseSRWLockExclusive(&g_miniRegistryLock);
    return STATUS_SUCCESS;
  }

  void DualSenseMini_UnbindFromControl(_In_ WDFFILEOBJECT ownerFile, const GUID &containerGuid) {
    bool didUnbind = false;
    AcquireSRWLockExclusive(&g_miniRegistryLock);
    DEVICE_CONTEXT *slot = FindMiniSlotLocked(containerGuid);
    if (slot && slot->miniBound && slot->ownerFile == ownerFile) {
      SubmitNeutralMiniReport(slot);
      WdfSpinLockAcquire(slot->ioLock);
      slot->ringHead = 0;
      slot->ringCount = 0;
      slot->ownerFile = nullptr;
      WdfSpinLockRelease(slot->ioLock);
      slot->miniBound = false;
      didUnbind = true;
    }
    ReleaseSRWLockExclusive(&g_miniRegistryLock);

    if (didUnbind) {
      ControlDevice_CancelMiniOutputReads(ownerFile);
      DecrementActiveSlots();
    }
  }

  NTSTATUS DualSenseMini_SubmitInputReport(
    _In_ WDFFILEOBJECT ownerFile,
    const GUID &containerGuid,
    const SLHID::SLHID_INPUT_REPORT &report
  ) {
    if (report.Length == 0 || report.Length > SLHID_MAX_REPORT_BYTES) {
      return STATUS_INVALID_PARAMETER;
    }

    AcquireSRWLockShared(&g_miniRegistryLock);
    DEVICE_CONTEXT *slot = FindMiniSlotLocked(containerGuid);
    if (!slot || !slot->miniBound || slot->ownerFile != ownerFile) {
      ReleaseSRWLockShared(&g_miniRegistryLock);
      return STATUS_DEVICE_NOT_READY;
    }
    PushInputReportLocked(slot, report.Data, report.Length);
    ReleaseSRWLockShared(&g_miniRegistryLock);
    return STATUS_SUCCESS;
  }

  NTSTATUS DualSenseMini_SetFeatureReport(
    _In_ WDFFILEOBJECT ownerFile,
    const GUID &containerGuid,
    const SLHID::SLHID_FEATURE_REPORT &feature
  ) {
    if (feature.Length == 0 || feature.Length > SLHID_MAX_FEATURE_BYTES) {
      return STATUS_INVALID_PARAMETER;
    }

    AcquireSRWLockShared(&g_miniRegistryLock);
    DEVICE_CONTEXT *slot = FindMiniSlotLocked(containerGuid);
    if (!slot || !slot->miniBound || slot->ownerFile != ownerFile) {
      ReleaseSRWLockShared(&g_miniRegistryLock);
      return STATUS_DEVICE_NOT_READY;
    }

    WdfWaitLockAcquire(slot->stateLock, nullptr);
    int targetIdx = -1;
    for (uint32_t i = 0; i < SLHID_MAX_FEATURE_REPORTS; ++i) {
      if (slot->featureCache[i].valid && slot->featureCache[i].reportId == feature.ReportId) {
        targetIdx = static_cast<int>(i);
        break;
      }
      if (!slot->featureCache[i].valid && targetIdx < 0) {
        targetIdx = static_cast<int>(i);
      }
    }
    NTSTATUS status = STATUS_INSUFFICIENT_RESOURCES;
    if (targetIdx >= 0) {
      auto &entry = slot->featureCache[targetIdx];
      entry.valid = true;
      entry.reportId = feature.ReportId;
      entry.length = feature.Length;
      memcpy(entry.data, feature.Data, feature.Length);
      status = STATUS_SUCCESS;
    }
    WdfWaitLockRelease(slot->stateLock);
    ReleaseSRWLockShared(&g_miniRegistryLock);
    return status;
  }

  NTSTATUS DualSenseMini_HandleReadOutputReport(
    _In_ WDFFILEOBJECT ownerFile,
    const GUID &containerGuid,
    _In_ WDFREQUEST request,
    _Out_ bool *completedOrQueued
  ) {
    *completedOrQueued = false;

    AcquireSRWLockShared(&g_miniRegistryLock);
    DEVICE_CONTEXT *slot = FindMiniSlotLocked(containerGuid);
    if (!slot || !slot->miniBound || slot->ownerFile != ownerFile) {
      ReleaseSRWLockShared(&g_miniRegistryLock);
      return STATUS_DEVICE_NOT_READY;
    }

    SLHID::SLHID_OUTPUT_REPORT_EVENT queued {};
    bool haveQueued = false;
    NTSTATUS status = STATUS_SUCCESS;
    WdfSpinLockAcquire(slot->ioLock);
    if (slot->ringCount > 0) {
      queued = slot->outputRing[slot->ringHead];
      slot->ringHead = (slot->ringHead + 1) % kOutputRingCapacity;
      slot->ringCount--;
      haveQueued = true;
    } else {
      status = ControlDevice_ForwardMiniOutputRead(request);
    }
    WdfSpinLockRelease(slot->ioLock);
    ReleaseSRWLockShared(&g_miniRegistryLock);

    if (haveQueued) {
      CompleteOutputReadRequest(request, queued);
      *completedOrQueued = true;
      return STATUS_SUCCESS;
    }
    if (NT_SUCCESS(status)) {
      *completedOrQueued = true;
      return STATUS_SUCCESS;
    }
    return status;
  }

}  // namespace SideLantern::Hid
