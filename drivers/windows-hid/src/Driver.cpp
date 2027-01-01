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
   * @brief Determine the SideLanternHID node role from the device's Hardware IDs.
   *
   * @param deviceInit Device initialization structure passed to `EvtDeviceAdd`.
   * @return Resolved `NodeKind` (`Control`, `DualSenseMini`, or `VhfSlot`).
   */
  SideLantern::Hid::NodeKind ResolveNodeKind(_In_ PWDFDEVICE_INIT deviceInit) {
    WDFMEMORY memory = nullptr;
    NTSTATUS status = WdfFdoInitAllocAndQueryProperty(
      deviceInit,
      DevicePropertyHardwareID,
      PagedPool,
      WDF_NO_OBJECT_ATTRIBUTES,
      &memory
    );
    if (!NT_SUCCESS(status) || !memory) {
      return SideLantern::Hid::NodeKind::VhfSlot;
    }

    size_t bufferSize = 0;
    const wchar_t *hwids = static_cast<const wchar_t *>(WdfMemoryGetBuffer(memory, &bufferSize));
    auto kind = SideLantern::Hid::NodeKind::VhfSlot;
    const size_t ctrlLen = wcslen(SLHID::SLHID_CTRL_HARDWARE_ID_W);
    const size_t dsLen = wcslen(SLHID::SLHID_DUALSENSE_SLOT_HARDWARE_ID_W);
    if (hwids && bufferSize >= sizeof(wchar_t) * 2) {
      const size_t maxChars = bufferSize / sizeof(wchar_t);
      size_t pos = 0;
      while (pos < maxChars && hwids[pos] != L'\0') {
        const size_t remaining = maxChars - pos;
        const size_t len = wcsnlen(&hwids[pos], remaining);
        if (len == ctrlLen && _wcsnicmp(&hwids[pos], SLHID::SLHID_CTRL_HARDWARE_ID_W, ctrlLen) == 0) {
          kind = SideLantern::Hid::NodeKind::Control;
          break;
        }
        if (len == dsLen && _wcsnicmp(&hwids[pos], SLHID::SLHID_DUALSENSE_SLOT_HARDWARE_ID_W, dsLen) == 0) {
          kind = SideLantern::Hid::NodeKind::DualSenseMini;
          break;
        }
        pos += len + 1;
      }
    }

    WdfObjectDelete(memory);
    return kind;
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
  const auto kind = ResolveNodeKind(deviceInit);

  if (kind == SideLantern::Hid::NodeKind::Control) {
    WDF_OBJECT_ATTRIBUTES fileAttributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&fileAttributes, SLHID_CONTROL_FILE_CONTEXT);
    WDF_FILEOBJECT_CONFIG fileConfig;
    WDF_FILEOBJECT_CONFIG_INIT(
      &fileConfig,
      WDF_NO_EVENT_CALLBACK,
      SideLantern::Hid::ControlDevice_EvtFileClose,
      SideLantern::Hid::ControlDevice_EvtFileCleanup
    );
    WdfDeviceInitSetFileObjectConfig(deviceInit, &fileConfig, &fileAttributes);
  } else if (kind == SideLantern::Hid::NodeKind::VhfSlot) {
    // Enforce exclusive owner cleanup on dynamic VHF slot nodes.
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
  } else {
    // DualSense `mshidumdf` lower-filter HID minidriver node.
    WdfFdoInitSetFilter(deviceInit);

    WDF_PNPPOWER_EVENT_CALLBACKS pnpCallbacks;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpCallbacks);
    pnpCallbacks.EvtDeviceReleaseHardware = SideLantern::Hid::DualSenseMini_EvtReleaseHardware;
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
  context->nodeKind = kind;
  context->isControlNode = (kind == SideLantern::Hid::NodeKind::Control);

  if (kind == SideLantern::Hid::NodeKind::Control) {
    status = SideLantern::Hid::ControlDevice_Initialize(device, context);
  } else if (kind == SideLantern::Hid::NodeKind::DualSenseMini) {
    status = SideLantern::Hid::DualSenseMini_Initialize(device, context);
  } else {
    status = SideLantern::Hid::SlotDevice_Initialize(device, context);
  }

  if (!NT_SUCCESS(status)) {
    SideLantern::Hid::RecordLastError(status);
  }
  return status;
}
