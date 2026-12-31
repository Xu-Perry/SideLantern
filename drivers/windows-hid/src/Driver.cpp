/**
 * @file drivers/windows-hid/src/Driver.cpp
 * @brief UMDF 2 DriverEntry and dual-node dispatch (`Root\SideLantern\HID` vs `SWD\SideLantern\HID_Slot`).
 */

// local includes
#include "Driver.h"

namespace {
  volatile LONG g_activeSlots = 0;
  volatile LONG g_lastError = STATUS_SUCCESS;

  /**
   * @brief Determine whether a newly added WDF device matches the control node HWID.
   *
   * @param deviceInit Device initialization structure passed to `EvtDeviceAdd`.
   * @return True when the device's primary Hardware ID matches `Root\SideLantern\HID`.
   */
  bool IsControlHardwareId(_In_ PWDFDEVICE_INIT deviceInit) {
    WDFMEMORY memory = nullptr;
    NTSTATUS status = WdfFdoInitAllocAndQueryProperty(
      deviceInit,
      DevicePropertyHardwareID,
      PagedPool,
      WDF_NO_OBJECT_ATTRIBUTES,
      &memory
    );
    if (!NT_SUCCESS(status) || !memory) {
      return false;
    }

    size_t bufferSize = 0;
    const wchar_t *hwids = static_cast<const wchar_t *>(WdfMemoryGetBuffer(memory, &bufferSize));
    bool isControl = false;
    const size_t ctrlLen = wcslen(SLHID::SLHID_CTRL_HARDWARE_ID_W);
    if (hwids && bufferSize >= sizeof(wchar_t) * 2) {
      const size_t maxChars = bufferSize / sizeof(wchar_t);
      size_t pos = 0;
      while (pos < maxChars && hwids[pos] != L'\0') {
        const size_t remaining = maxChars - pos;
        const size_t len = wcsnlen(&hwids[pos], remaining);
        if (len == ctrlLen && _wcsnicmp(&hwids[pos], SLHID::SLHID_CTRL_HARDWARE_ID_W, ctrlLen) == 0) {
          isControl = true;
          break;
        }
        pos += len + 1;
      }
    }

    WdfObjectDelete(memory);
    return isControl;
  }
}  // namespace

namespace SideLantern::Hid {

  void IncrementActiveSlots() noexcept {
    InterlockedIncrement(&g_activeSlots);
  }

  void DecrementActiveSlots() noexcept {
    const LONG val = InterlockedDecrement(&g_activeSlots);
    if (val < 0) {
      InterlockedExchange(&g_activeSlots, 0);
    }
  }

  uint32_t GetActiveSlotCount() noexcept {
    const LONG val = InterlockedCompareExchange(&g_activeSlots, 0, 0);
    return val > 0 ? static_cast<uint32_t>(val) : 0U;
  }

  void RecordLastError(NTSTATUS status) noexcept {
    InterlockedExchange(&g_lastError, static_cast<LONG>(status));
  }

  NTSTATUS GetLastError() noexcept {
    return static_cast<NTSTATUS>(InterlockedCompareExchange(&g_lastError, 0, 0));
  }

}  // namespace SideLantern::Hid

extern "C" NTSTATUS DriverEntry(
  _In_ PDRIVER_OBJECT driverObject,
  _In_ PUNICODE_STRING registryPath
) {
  WDF_OBJECT_ATTRIBUTES attributes;
  WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
  attributes.EvtCleanupCallback = SideLanternHid_EvtDriverContextCleanup;

  WDF_DRIVER_CONFIG config;
  WDF_DRIVER_CONFIG_INIT(&config, SideLanternHid_EvtDeviceAdd);

  NTSTATUS status = WdfDriverCreate(
    driverObject,
    registryPath,
    &attributes,
    &config,
    WDF_NO_HANDLE
  );
  if (!NT_SUCCESS(status)) {
    SideLantern::Hid::RecordLastError(status);
  }
  return status;
}

extern "C" void SideLanternHid_EvtDriverContextCleanup(_In_ WDFOBJECT /*driverObject*/) {
}

extern "C" NTSTATUS SideLanternHid_EvtDeviceAdd(
  _In_ WDFDRIVER /*driver*/,
  _Inout_ PWDFDEVICE_INIT deviceInit
) {
  const bool isControl = IsControlHardwareId(deviceInit);

  // Enforce exclusive owner cleanup on dynamic slot nodes.
  if (!isControl) {
    WDF_FILEOBJECT_CONFIG fileConfig;
    WDF_FILEOBJECT_CONFIG_INIT(
      &fileConfig,
      SideLantern::Hid::SlotDevice_EvtFileCreate,
      SideLantern::Hid::SlotDevice_EvtFileClose,
      SideLantern::Hid::SlotDevice_EvtFileCleanup
    );
    WdfDeviceInitSetFileObjectConfig(deviceInit, &fileConfig, WDF_NO_OBJECT_ATTRIBUTES);

    WDF_PNPPOWER_EVENT_CALLBACKS pnpCallbacks;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpCallbacks);
    pnpCallbacks.EvtDeviceReleaseHardware = SideLantern::Hid::SlotDevice_EvtReleaseHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(deviceInit, &pnpCallbacks);
  }

  WDF_OBJECT_ATTRIBUTES deviceAttributes;
  WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&deviceAttributes, SLHID_DEVICE_CONTEXT);

  WDFDEVICE device = nullptr;
  NTSTATUS status = WdfDeviceCreate(&deviceInit, &deviceAttributes, &device);
  if (!NT_SUCCESS(status)) {
    SideLantern::Hid::RecordLastError(status);
    return status;
  }

  auto *context = GetDeviceContext(device);
  context->device = device;
  context->isControlNode = isControl;

  if (isControl) {
    status = SideLantern::Hid::ControlDevice_Initialize(device, context);
  } else {
    status = SideLantern::Hid::SlotDevice_Initialize(device, context);
  }

  if (!NT_SUCCESS(status)) {
    SideLantern::Hid::RecordLastError(status);
  }
  return status;
}
