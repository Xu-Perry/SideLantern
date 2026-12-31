# SideLanternHID Phase 1 — Clean-Room Architecture & Technical Specification

- **Date:** 2026-12-31
- **Branch:** `Xu-Perry/feat-sidelantern-hid-phase1`
- **Status:** Stage 1 Spec (Implementation-Ready)
- **Scope:** Windows x64 user-mode virtual gamepad driver (UMDF 2 + Microsoft inbox VHF), zero-broker host client, ViGEmBus safe fallback, Windows-only Host Settings opt-in toggle, NSIS packaging, and CI wiring.

## 0. Strict Clean-Room License Declaration

This specification and all future files under `drivers/windows-hid/` and `src/platform/windows/sidelantern_hid_*` are **100% clean-room**.

- **Zero material** (code, HID report descriptors, IOCTL layouts, calibration constants, or protocol tables) is derived from or copied from `LicenseRef-LizardByte-SAL-1.0` files in `third-party/libvirtualhid/src/platform/windows/driver/` or `third-party/libvirtualhid/src/platform/windows/broker/`.
- Design inputs are strictly limited to:
  1. Microsoft public WDK documentation for UMDF 2, VHF (`vhf.h` / `VhfUm.lib`), and Software Device API (`SwDeviceCreate`).
  2. This repository's own UMDF 2 driver architecture and signing pipeline in [`drivers/windows-vdd/`](../../../drivers/windows-vdd/).
  3. Public USB HID 1.11 / HUT 1.4 specifications.
  4. Open-source MIT/GPL references (Linux `drivers/hid/hid-playstation.c`, SDL3 HID controller mappings, Moonlight `moonlight-common-c` protocol).
  5. Public architectural patterns for Windows VHF virtual gamepads (`Nonary/libvirtualgamepad`, `Rubylight/Rubylight`).

## 1. Goals & Non-Goals

### Phase 1 Goals
- Ship a signed, user-mode (`WUDFHost.exe`) virtual gamepad driver (`SideLanternHID.dll`) using Microsoft's inbox Virtual HID Framework (`vhf.sys` / `VhfUm.dll`) — zero custom kernel-mode drivers.
- Achieve full functional parity with ViGEmBus (Xbox via XInput + DualShock 4 with gyro/accel/2-finger touchpad/RGB/battery/rumble), **plus** native DualSense (Phase 1 parity) and Nintendo Switch Pro controller emulation.
- Reserve a clean Phase 2 Output Report hook point for DualSense adaptive triggers and extended haptics.
- Operate **zero-broker**: no new background daemon or Windows service. Orphan cleanup relies strictly on OS-enforced handle lifetime (`SWDeviceLifetimeHandle` + `EvtFileCleanup` / `EvtFileClose`).
- Keep **ViGEmBus as default and untouched safe fallback** (`gamepad_driver = "vigembus"`). `SideLanternHID` is opt-in via `gamepad_driver = "sidelantern_hid"`.
- Zero behavioral or UI impact on macOS or Linux.

### Phase 1 Non-Goals
- Replacing `SideLanternVDD`, ViGEmBus, or `libvirtualhid` on macOS/Linux.
- Virtual keyboard, mouse, pen, or touchscreen over `SideLanternHID` (handled by existing Windows mechanisms).
- DualSense adaptive trigger DSP/audio-haptics streaming (hook point reserved for Phase 2).
- Default-enabling `SideLanternHID` on fresh installs (deferred until Win10/Win11 game compatibility matrix is validated in the field).
- ARM64 Windows installer packaging (keep `.vcxproj` ARM64-ready like `SideLanternVDD`, ship x64 first).

## 2. WDK NuGet Verification & INF Design

### 2.1 Existing WDK NuGet Packages
[`drivers/windows-vdd/packages.config`](../../../drivers/windows-vdd/packages.config) pins:

| Package ID | Version |
| --- | --- |
| `Microsoft.Windows.SDK.CPP` | `10.0.26100.6584` |
| `Microsoft.Windows.SDK.CPP.x64` | `10.0.26100.6584` |
| `Microsoft.Windows.WDK.x64` | `10.0.26100.6584` |

WDK 10.0.26100 distributes user-mode VHF artifacts:
- Header: `vhf.h` (under `c\Include\10.0.26100.0\um\vhf.h` or `shared\vhf.h`)
- Import library: `VhfUm.lib` (under `c\Lib\10.0.26100.0\um\x64\VhfUm.lib`)
- Runtime binary: `VhfUm.dll` and `vhf.sys` are **OS inbox components** on Windows 10/11 — **MUST NOT** be bundled or redistributed in the driver package.

> **Verification Gate 0 (Mandatory in `drivers/windows-hid/scripts/build-driver.ps1`):** Because this spec was authored on macOS without restoring the Windows NuGet `.nupkg` locally, the driver build script **MUST** assert exact paths for both `vhf.h` and `x64\VhfUm.lib` inside `drivers/windows-hid/packages/Microsoft.Windows.WDK.x64.10.0.26100.6584/` (or Windows Kits fallback) before invoking MSBuild, and fail loudly if absent.

### 2.2 Critical UMDF 2 + VHF Cardinality Rule
In UMDF 2, `VhfCreate` binds to the calling `WDFDEVICE`'s local I/O target file handle obtained via:

```cpp
WDFIOTARGET ioTarget = nullptr;
WDF_IO_TARGET_OPEN_PARAMS openParams;
WdfIoTargetCreate(wdfDevice, WDF_NO_OBJECT_ATTRIBUTES, &ioTarget);
WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_FILE(&openParams, nullptr);
WdfIoTargetOpen(ioTarget, &openParams);

HANDLE targetFileHandle = WdfIoTargetWdmGetTargetFileHandle(ioTarget);
VHF_CONFIG_INIT(&vhfConfig, targetFileHandle, reportDescLen, reportDesc);
```

Because `VhfUm.dll` routes reports over that single device's local I/O target, **1 `WDFDEVICE` MUST map 1:1 to 1 `VHFHANDLE`**. Multiplexing multiple `VHFHANDLE`s onto a single root-enumerated `WDFDEVICE` breaks local target routing and cleanup synchronization.

### 2.3 Recommended Two-Node Single-Binary Architecture
Use **one** UMDF 2 driver binary (`SideLanternHID.dll`) and **one** INF (`SideLanternHID.inf`) matching **two** Hardware IDs:

1. **Control Node (`Root\SideLantern\HID`)** — created once at driver install time (mirrors `Root\SideLantern\VDD`).
   - Exposes symbolic link `\DosDevices\SideLanternHID` (`\\.\SideLanternHID`) and control interface GUID `SLHID_CTRL_INTERFACE_GUID`.
   - Owns **zero** `VHFHANDLE`s.
   - Answers driver-health probes, protocol version (`SLHID_IOCTL_GET_PROTOCOL_VERSION`), capabilities, and active slot telemetry (used by `sunshine.exe`, `SetupSupport.exe`, and Desktop UI status badge).
2. **Dynamic Per-Slot Gamepad Node (`SWD\SideLantern\HID_Slot`)** — created on demand via **`SwDeviceCreate`** from `sunshine.exe` (which runs under `SideLanternService.exe`'s duplicated `SYSTEM` token in `consoleSessionId`; see [`desktop/native/service/SideLanternService.cs:1075-1077`](../../../desktop/native/service/SideLanternService.cs)).
   - One `HSWDEVICE` = one `WDFDEVICE` = one `WUDFHost` device instance = **one `VHFHANDLE`**.
   - Exposes per-slot device interface GUID `SLHID_SLOT_INTERFACE_GUID` (no symbolic link collision across up to 16 concurrent slots).
   - Default `SwDeviceCreate` lifetime is **`SWDeviceLifetimeHandle`**: Windows PnP automatically unplugs the virtual gamepad the instant `sunshine.exe` closes `HSWDEVICE` **or crashes**.

Why `SwDeviceCreate` in `sunshine.exe` (not inside `WUDFHost.exe`)?
- `WUDFHost.exe` executes as `LOCAL SERVICE` by default and lacks `SwDeviceCreate` privileges.
- `SideLanternService.exe` already spawns `sunshine.exe` with the duplicated `SYSTEM` token (`CreateProcessAsUser`), so `sunshine.exe` holds full `SwDeviceCreate` rights without any extra broker service.
- Note: for standalone unelevated dev launches of `sunshine.exe`, `SwDeviceCreate` returns `ERROR_ACCESS_DENIED`; the host cleanly falls back to ViGEmBus and logs a single warning.

### 2.4 Exact INF Directives (`drivers/windows-hid/src/SideLanternHID.inf`)

| Directive | Value | Rationale |
| --- | --- | --- |
| `Class` / `ClassGUID` | `HIDClass` / `{745a17a0-74d3-11d0-b6fe-00a0c90f57da}` | Standard Windows HID class (required for `vhf.sys` lower filter). Control node may alternatively use `System` (`{4d36e97d-e325-11ce-bfc1-08002be10318}`) if separating device-manager grouping. |
| `PnpLockdown` | `1` | Matches `SideLanternVDD.inf`; blocks tampering with driver files. |
| `LowerFilters` (slot node only) | `HKR,, "LowerFilters", 0x00010008, "vhf"` | Appends Microsoft inbox `vhf.sys` below `WUDFRd` on each virtual gamepad PDO. Do **not** attach `vhf` to the control node. |
| `UmdfService` / `UmdfServiceOrder` | `SideLanternHID` | Single UMDF 2 binary servicing both install sections. |
| `UmdfLibraryVersion` | `$UMDFVERSION$` (stamped `-u 2.25.0`) | Matches `SideLanternVDD.inf` for Windows 10 2004+ / Windows 11 compatibility. |
| `UmdfKernelModeClientPolicy` | `AllowKernelModeClients` | **Required** so `vhf.sys` / `hidclass.sys` kernel I/O passes through `WUDFRd.sys`. |
| `UmdfFileObjectPolicy` | `AllowNullAndUnknownFileObjects` | **Required** for `vhf.sys` / HID class requests that carry null/unknown file objects. |
| `DeviceCharacteristics` | `HKR,, "DeviceCharacteristics", 0x00010001, 0x00000100` | `FILE_DEVICE_SECURE_OPEN` — enforces device SDDL on all namespace opens beneath the device object. |
| `Security` (SDDL) | `HKR,, "Security",, "D:P(A;;GA;;;SY)(A;;GA;;;BA)"` | Strictly restricts `\\.\SideLanternHID` and per-slot interfaces to **`SYSTEM` (`SY`) and `Administrators` (`BA`)**. Stricter than `SideLanternVDD.inf` (which grants `AU`); prevents unprivileged malware in Session 1 from injecting fake controller input. |
| `WUDF\DeviceGroupId` | `SideLanternHIDGroup` | Isolates `SideLanternHID` into its own `WUDFHost.exe` process so a crash cannot affect `SideLanternVDD`. |
| `AddService = WUDFRd` | `0x000001fa` (`SPSVCINST_ASSOCSERVICE`) | Standard UMDF reflector registration, matching `SideLanternVDD.inf`. |

## 3. Critical XInput & Game Compatibility Design

### 3.1 Why Pure VHF Cannot Emulate Xbox 360 (`XUSB`)
- Physical Xbox 360 controllers expose a **proprietary USB `XUSB` interface** (`USB\MS_COMP_XUSB10`) driven by `xusb22.sys` — **not** a standard HID descriptor.
- Pure VHF creates HID child PDOs under `hidclass.sys`; it **cannot** synthesize a raw `XUSB` USB bus PDO (which is why ViGEmBus required a custom kernel-mode bus driver).

### 3.2 Phase 1 Xbox Strategy: Xbox Series / One Bluetooth HID + `xinputhid.sys`
Modern Xbox One S / Xbox Series X|S wireless controllers **are** real HID gamepads when connected over Bluetooth/HOGP:
- Microsoft's inbox **`xinputhid.sys`** filter driver (`xinputhid.inf`) maps compliant HID gamepads into **XInput 1.3 / 1.4**, **`Windows.Gaming.Input`**, **DirectInput**, **RawInput**, and **Steam Input**.
- When `SideLanternHID` calls `VhfCreate` for an Xbox slot, it populates `VHF_CONFIG`:
  - `VendorID = 0x045E` (Microsoft)
  - `ProductID = 0x0B13` (Xbox Series X|S Wireless Controller BT) — with `0x02FD` (Xbox One S BT) configurable for A/B testing
  - `VersionNumber = 0x0509` (or matching firmware revision)
  - `HardwareIDs` multi-SZ specifying the matching HID hardware IDs (including standard `HID_DEVICE_SYSTEM_GAME` compatible ID)
  - Clean-room **USB HUT 1.4** compliant gamepad HID report descriptor matching the public Xbox Series BT layout (16-bit LX/LY/RX/RY axes, 10-bit LT/RT triggers, 4-bit hat D-pad, standard buttons + View/Menu/Share/Guide, 4-motor rumble Output Report `0x03`: LT impulse, RT impulse, left heavy, right light, duration, loop).

### 3.3 Compatibility Matrix (Phase 1 Target)

| Virtual Profile | VID:PID | XInput 1.3 / 1.4 | DirectInput / RawInput | `Windows.Gaming.Input` | Steam Input | Gyro / Accel | 2-Finger Touchpad | RGB LED | Battery | Rumble |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| **Xbox Series BT** (`xbox` / `xbox_one` / `x360` alias) | `045E:0B13` | Yes (via `xinputhid.sys`) | Yes | Yes | Yes | No | No | No | Yes (stub/report) | Yes (2→4 motor map) |
| **DualShock 4** (`ds4`) | `054C:09CC` | Via Steam/wrapper | Yes (native) | No | Yes (native) | Yes (100 Hz) | Yes (1920×943) | Yes | Yes | Yes |
| **DualSense** (`dualsense`) | `054C:0CE6` | Via Steam/wrapper | Yes (native) | No | Yes (native) | Yes (100 Hz) | Yes (1920×1080) | Yes | Yes | Yes (+ Phase 2 trigger hook) |
| **Switch Pro** (`switch_pro`) | `057E:2009` | Via Steam/wrapper | Yes (native) | No | Yes (native) | Yes (6-axis) | No | No (player LEDs) | Yes | Yes (HD→RUMBLE map) |

> **Important Note on Legacy `gamepad = x360` Config:** When `gamepad_driver = "sidelantern_hid"` and the user has `gamepad = "x360"` (or `auto` resolving to Xbox), Phase 1 transparently maps it to the **Xbox Series BT HID** profile so existing Moonlight clients and user configs work seamlessly without breakage.

### 3.4 Mandatory Gate 1 Verification Caveats (`xinputhid.sys`)
Before merging Phase 1 to production or making it default, validate these **four concrete Windows behaviors** on **both Windows 10 22H2 and Windows 11 23H2/24H2**:

1. **`xinputhid.sys` Auto-Attachment:** Verify in Device Manager (`Get-PnpDevice`) that the VHF child PDO receives `xinputhid.sys` as its upper filter and exposes `&IG_00` / enumerates via `XInputGetState(0..3)` for **both** XInput 1.4 (`xinput1_4.dll`) and XInput 1.3 (`xinput1_3.dll`) + `XInputSetState` rumble.
   - *Contingency:* If Windows does **not** automatically bind `xinputhid.inf` to a VHF child with `VHF_CONFIG.HardwareIDs` on a given OS build (because `xinputhid.inf` restricts some entries to `BTHLEDEVICE`/`BTHENUM`), add a dedicated INF matching section in `SideLanternHID.inf` using `Include = xinputhid.inf` / `Needs = ...` (or `UpperFilters = xinputhid` via `AddReg`) strictly on the Xbox HID child hardware ID.
2. **Windows 10 `xinputhid.sys` / `GameInputSvc` Focus & Handle Quirks:** Test rapid connect/disconnect cycles (100×) and alt-tabbing / unfocused game windows on Win10 22H2 for handle leaks, stuck rumble, or blocked background input. If Win10 exhibits `xinputhid.sys` bugs, log an OS-version warning and recommend ViGEmBus on affected builds.
3. **DS4 / DualSense Feature Reports:** SDL3, Steam Input, and games query Feature Reports (calibration, MAC address, firmware version, pairing info) on open. `SideLanternHID.dll` must answer `EvtVhfAsyncOperationGetFeature` immediately from static/configured per-slot data (with optional MAC randomization reusing `config::input.virtualhid_randomize_mac`).
4. **Rumble / LED Report Pacing:** Coalesce duplicate rumble/LED output reports in the host client (mirroring existing `last_rumble` / `last_rgb_led` deduplication in [`src/platform/windows/input.cpp:413-444`](../../../src/platform/windows/input.cpp)) and drop stale queued output reports to avoid backlog spikes.

## 4. Zero-Broker Lifecycle & IOCTL Protocol

### 4.1 Architecture Diagram

```mermaid
flowchart LR
  Sunshine["sunshine.exe (SYSTEM token, Session 1)"] -->|"1. SwDeviceCreate(HSWDEVICE)"| PnP["Windows PnP"]
  PnP -->|"2. Enumerates SWD\\SideLantern\\HID_Slot"| Slot["SideLanternHID.dll (UMDF2, WUDFHost.exe)"]
  Slot -->|"3. VhfCreate(1:1 WDFDEVICE)"| VHF["vhf.sys (inbox lower filter)"]
  VHF --> HID["hidclass.sys -> xinputhid.sys / RawInput / DirectInput / Steam"]
  Sunshine -->|"4. IOCTLs over SLHID_SLOT_INTERFACE_GUID"| Slot
  Slot -->|"5. Overlapped READ_OUTPUT_REPORT"| Sunshine
  Sunshine -.->|"Probe & version over \\\\.\\SideLanternHID"| Ctrl["SideLanternHID.dll Control Node (Root\\SideLantern\\HID)"]
```

### 4.2 Shared Header (`drivers/windows-hid/include/sidelantern_hid_ioctl.h`)
All IOCTLs use `METHOD_BUFFERED` and `FILE_ANY_ACCESS` (access control is strictly enforced by device SDDL `D:P(A;;GA;;;SY)(A;;GA;;;BA)` + `FILE_DEVICE_SECURE_OPEN`):

| IOCTL | Function Code | Direction | Purpose |
| --- | --- | --- | --- |
| `SLHID_IOCTL_GET_PROTOCOL_VERSION` | `0x8FF` | Out | Returns `SLHID_PROTOCOL_VERSION {Major=1, Minor=0, Patch=0, Reserved=0}` (same semver check rule as `SLVDD`: `client.Major == driver.Major && client.Minor <= driver.Minor`). |
| `SLHID_IOCTL_GET_CAPABILITIES` | `0x800` | Out | Bitmask of supported profiles (`XBOX_ONE`, `DS4`, `DUALSENSE`, `SWITCH_PRO`), `maxReportBytes` (`128`), `maxSlots` (`16`). |
| `SLHID_IOCTL_CREATE_DEVICE` | `0x801` | In/Out | Initializes the slot's single `VHFHANDLE` with requested `Profile`, `VendorId`, `ProductId`, `VersionNumber`, optional 6-byte `SerialMac`, and calls `VhfStart`. Fails with `STATUS_ALREADY_EXISTS` if already created on this `WDFDEVICE`. |
| `SLHID_IOCTL_SUBMIT_INPUT_REPORT` | `0x802` | In | Submits a bounded raw HID Input Report (`Length <= 128`) via `VhfReadReportSubmit`. Uses VHF default buffering in Phase 1 (low complexity) with lock-free latest-report fallback option if queue latency exceeds 1 ms. |
| `SLHID_IOCTL_READ_OUTPUT_REPORT` | `0x803` | Out (Overlapped) | Inverted-call manual `WDFQUEUE` (`WdfIoQueueDispatchManual`). Completed when `EvtVhfAsyncOperationWriteReport` fires (rumble, player LED, RGB lightbar, **and Phase 2 adaptive triggers**). Returns `ReportId`, `Length`, `Timestamp100ns`, `Data[128]`. |
| `SLHID_IOCTL_SET_FEATURE_REPORT` | `0x804` | In | Updates the slot's cached response buffer for a given Feature Report ID (e.g., calibration/MAC/battery) served synchronously by `EvtVhfAsyncOperationGetFeature`. |
| `SLHID_IOCTL_DESTROY_DEVICE` | `0x805` | In | Cleanly cancels pending output reads, submits neutral input report, and calls `VhfDelete(hVhf, TRUE)`. |
| `SLHID_IOCTL_GET_STATUS` | `0x806` | Out | Control node only: active slot count, driver state, last error code. |

### 4.3 Automatic Orphan Cleanup (Zero Broker!)
No separate broker service is needed because **two independent OS guarantees** clean up every controller on exit or crash:
1. **`EvtFileCleanup` / `EvtFileClose` on the slot `WDFDEVICE`:** The owning `HANDLE` created by `CreateFileW(slotDevicePath, ...)` is bound to the slot's `WDFFILEOBJECT`. On `EvtFileCleanup`, the driver immediately:
   - Cancels/completes all pending `SLHID_IOCTL_READ_OUTPUT_REPORT` requests with `STATUS_CANCELLED`.
   - Submits a neutral HID input report (no stuck buttons/triggers/sticks).
   - Marks the slot unowned and calls `VhfDelete(hVhf, TRUE)` so games see a clean disconnect within milliseconds.
2. **`SWDeviceLifetimeHandle` on `HSWDEVICE`:** If `sunshine.exe` crashes (`TerminateProcess` / segfault), the kernel closes both the slot file handle AND `HSWDEVICE`. PnP triggers surprise removal -> `EvtDeviceReleaseHardware` destroys any remaining `VHFHANDLE`.
3. **Exclusive Open Enforcement:** Track a single active owner `WDFFILEOBJECT` per slot (return `STATUS_ACCESS_DENIED` / `STATUS_SHARING_VIOLATION` on a second concurrent writer).

### 4.4 Phase 2 Adaptive Trigger & Extended Haptics Hook Point
`SLHID_OUTPUT_REPORT_EVENT` carries the raw unmodified HID Output Report payload (`ReportId` + up to 128 bytes).
- In **Phase 1**, `SideLanternHidBackend` parses rumble (Xbox report `0x03`, DS4 report `0x05`, DualSense report `0x02`, Switch Pro report `0x01`/`0x10`) and lightbar RGB / player LEDs, emitting existing `gamepad_feedback_msg_t` messages.
- In **Phase 2**, a registered `on_raw_output_report(slot, report_id, span)` hook inside `SideLanternHidBackend` inspects DualSense report `0x02` bytes `11–21` (right trigger) and `22–32` (left trigger) without **any** driver binary or IOCTL ABI change.

## 5. Host Engine Integration (`src/platform/windows/`)

### 5.1 Configuration Key Design
Extend [`src/config.h:43-46`](../../../src/config.h) and [`src/config.cpp:2083-2095`](../../../src/config.cpp):
- Add `inline constexpr std::string_view GAMEPAD_DRIVER_SIDELANTERN_HID = "sidelantern_hid";`
- Accept `GAMEPAD_DRIVER_SIDELANTERN_HID` in `string_restricted_f(vars, "gamepad_driver", ...)`.
- Scope the ViGEmBus-only profile clamping at [`src/config.cpp:2091`](../../../src/config.cpp) strictly to `GAMEPAD_DRIVER_VIGEMBUS` so `dualsense` / `switch_pro` / `xbox_one` are preserved when `sidelantern_hid` is selected.
- **Default stays `"vigembus"`** in [`desktop/src-tauri/src/profile.rs:600`](../../../desktop/src-tauri/src/profile.rs) and [`desktop/lib/profile.cjs:188`](../../../desktop/lib/profile.cjs).
- `gamepad_driver` is **already** allowlisted in [`desktop/native/DataMigration.cs:42`](../../../desktop/native/DataMigration.cs) (`AllowedSunshineKeys`), so service-side config migration requires no allowlist expansion.

### 5.2 New Files & Backend Architecture
- **`src/platform/windows/sidelantern_hid_client.{h,cpp}`**
  - Clean RAII C++ wrapper (mirrors [`drivers/windows-vdd/include/sidelantern_vdd.h`](../../../drivers/windows-vdd/include/sidelantern_vdd.h)):
    - `probe()` — opens `\\.\SideLanternHID`, checks `SLHID_IOCTL_GET_PROTOCOL_VERSION` (Major match, Minor compatible).
    - `create_slot(config)` — calls `SwDeviceCreate` (`SWD\SideLantern\HID_Slot`), awaits callback with bounded timeout (5 s), locates `SLHID_SLOT_INTERFACE_GUID`, opens overlapped `HANDLE`, sends `SLHID_IOCTL_CREATE_DEVICE`, starts overlapped output-report reader thread.
    - `submit_input_report(span)` / `set_feature_report(id, span)` / `destroy_slot()`.
  - Clean-room pure report encoders (`src/platform/windows/sidelantern_hid_reports.{h,cpp}`) with **no Windows driver dependencies** so they compile and reach ~100% unit-test coverage in `test_sunshine` on Windows (and optionally cross-checked on macOS/Linux):
    - `encode_xbox_one_report`, `encode_ds4_report`, `encode_dualsense_report`, `encode_switch_pro_report`
    - `parse_xbox_one_output`, `parse_ds4_output`, `parse_dualsense_output`, `parse_switch_pro_output` (with Phase 2 trigger-effect pass-through callback).
- **`src/platform/windows/input.cpp`** integration:
  - Add `std::unique_ptr<sidelantern_hid_t> slhid;` to `input_raw_t` ([`input.cpp:522`](../../../src/platform/windows/input.cpp)).
  - Startup selection order:
    1. `gamepad_driver == "none"` → disable all gamepads.
    2. `gamepad_driver == "sidelantern_hid"` → probe `SideLanternHID`. If unavailable, protocol-incompatible, or `SwDeviceCreate` fails (e.g., unelevated dev launch), **log a warning and fall back to `vigembus`**.
    3. `gamepad_driver == "vigembus"` → existing ViGEmBus path untouched.
    4. `gamepad_driver == "virtualhid"` / `"all"` → existing `libvirtualhid` + ViGEmBus paths untouched.
  - Dispatch `alloc_gamepad`, `rebind_gamepad`, `free_gamepad`, `gamepad_update`, `gamepad_touch`, `gamepad_motion`, `gamepad_battery` to `raw->slhid` when slot is owned by `SideLanternHID`.
  - Update `supported_gamepads()`, `get_capabilities()`, and `ds4_back_as_touchpad_click` check ([`input.cpp:928`](../../../src/platform/windows/input.cpp)) so DS4/DualSense touchpad and motion extensions are advertised when `gamepad_driver == "sidelantern_hid"` even without a `libvirtualhid` license.
  - For DS4 & DualSense: request client motion events at 100 Hz on allocation/rebind (same as existing ViGEmBus DS4 path).
  - For DS4: keep the 100 ms timestamp-refresh repeat task (matching [`input.cpp:960-994`](../../../src/platform/windows/input.cpp)).
  - Reuse shared `vigem::scale_rumble` semantics (or helper) for consistent 8-bit → 16-bit rumble feedback.

## 6. Desktop UI, NSIS Installer & CI Plan

### 6.1 Windows-Only Host Settings Toggle
Follow the exact platform-gated pattern of `#host-virtual-mic-card` (macOS-only, [`desktop/renderer/index.html:595`](../../../desktop/renderer/index.html), [`desktop/renderer/app.js:1537-1601`](../../../desktop/renderer/app.js)):

- **Location:** Host Settings panel (`data-host-panel="settings"`), new card `#host-gamepad-driver-card` below `#host-encoding-card`, `hidden` on macOS/Linux.
- **Controls:**
  - Title (`gamepadDriverTitle`):
    - ZH: `启用新一代虚拟手柄驱动`
    - EN: `Use next-gen virtual gamepad driver`
  - Benefit subtitle (`gamepadDriverHelp`):
    - ZH: `使用 SideLanternHID（基于 Windows 原生 VHF 用户态框架），原生支持 DualSense 与 Switch Pro 手柄、免内核驱动且更稳定；驱动不可用时自动回退到 ViGEmBus。`
    - EN: `Uses SideLanternHID (Windows inbox VHF user-mode framework) for native DualSense and Switch Pro support without custom kernel drivers. Automatically falls back to ViGEmBus if unavailable.`
  - Status badge (`#gamepad-driver-badge`): `已安装` / `未安装` / `需要重启` / `不可用（已回退 ViGEmBus）` (matching EN strings).
  - Switch (`#gamepad-driver-nextgen`): off = `"vigembus"`, on = `"sidelantern_hid"` (disabled if driver not installed).
  - Inline feedback (`#gamepad-driver-feedback`).
- **Localization parity:** Add all new keys to **both** [`desktop/renderer/i18n.js`](../../../desktop/renderer/i18n.js) and [`desktop/renderer/i18n-strings.json`](../../../desktop/renderer/i18n-strings.json) (100% EN/ZH parity enforced by `npm test`).
- **Tauri v2 Rust backend:**
  - New module `desktop/src-tauri/src/virtual_hid.rs`: probes `\\.\SideLanternHID` (or registry + `SetupDi` / `pnputil` status) on Windows, returns `{ supported: bool, installed: bool, needsReboot: bool, activeDriver: "vigembus" | "sidelantern_hid" }` (returns `{ supported: false }` on macOS/Linux).
  - Update [`desktop/src-tauri/src/sunshine_config.rs`](../../../desktop/src-tauri/src/sunshine_config.rs) with `sync_gamepad_driver(config_path, driver)` (atomic edit preserving comments/line endings, mirroring `sync_profile_port`).
  - Wire `apply_gamepad_driver` Tauri command in [`desktop/src-tauri/src/commands.rs`](../../../desktop/src-tauri/src/commands.rs) + [`desktop/src-tauri/src/lib.rs`](../../../desktop/src-tauri/src/lib.rs) + [`desktop/renderer/tauri-bridge.js`](../../../desktop/renderer/tauri-bridge.js): validates driver installed when turning on → writes `sunshine.conf` → restarts host if running and 0 active sessions → **rolls back `sunshine.conf` on failure** (following [`host_port.rs`](../../../desktop/src-tauri/src/host_port.rs) and `worker-dev-conventions` E2E test rule across `off -> on`, `on -> off`, and rollback).

### 6.2 NSIS Installer & Certificate Reuse
Mirror the proven [`SideLanternVDD`](../../../desktop/installer/InstallVirtualDisplay.cs) pipeline:
- **Certificate reuse:** Reuse existing repository secrets `WINDOWS_VDD_CERT_PFX_B64` and `WINDOWS_VDD_CERT_PASSWORD` (strict Code-Signing-only EKU `1.3.6.1.5.5.7.3.3`, no Server Auth EKU, `BasicConstraints CA=false`).
  - *Note:* `PinnedReleaseCertThumbprint` in [`InstallVirtualDisplay.cs:39`](../../../desktop/installer/InstallVirtualDisplay.cs) is currently `""`. Verify the real secret's thumbprint (referenced externally as `4BD9B995...`) before optionally pinning both `InstallVirtualDisplay.cs` and `InstallVirtualHid.cs`.
- **New `desktop/installer/InstallVirtualHid.cs`** (compiled into `SetupSupport.exe` in [`desktop/installer/build.ps1:276`](../../../desktop/installer/build.ps1)):
  - Verifies `manifest.json` SHA-256 digests, `hardwareId == "Root\\SideLantern\\HID"`, and strict Code-Signing EKU on `SideLanternHID.cer`.
  - Imports `SideLanternHID.cer` to `LocalMachine\Root` and `LocalMachine\TrustedPublisher` (deduped by thumbprint; safe when `SideLanternVDD.cer` already imported it).
  - Installs/updates via `SetupDiCreateDeviceInfo` + `UpdateDriverForPlugAndPlayDevicesW` (or `pnputil /add-driver ... /install`), cleans up stale OEM INFs via `SetupUninstallOEMInfW`.
  - Uninstalls active `SWD\SideLantern\HID_Slot` instances + `Root\SideLantern\HID` via `DiUninstallDevice` + removes OEM INF.
  - Exposes CLI verbs in [`desktop/installer/SetupSupport.cs:1068-1074`](../../../desktop/installer/SetupSupport.cs): `hid-status`, `hid-install`, `hid-uninstall` (matching exit codes `0` = installed, `10` = missing, `21` = disabled/repair, `3010` = reboot required).
- **[`desktop/installer/SideLantern.nsi`](../../../desktop/installer/SideLantern.nsi):**
  - Add optional `!ifdef HID_PACKAGE` section `Virtual gamepad driver (SideLanternHID)` installing to `$INSTDIR\resources\hid-driver\` and running `SetupSupport.exe hid-install`.
  - Call `SetupSupport.exe hid-uninstall` in `Section "Uninstall"` and clean `$INSTDIR\resources\hid-driver\`.
  - Keep `ViGemComponent` (`ViGEmBus_1.22.0_x64_x86_arm64.exe`) **completely untouched** as default & safe fallback.
- **[`desktop/installer/build.ps1`](../../../desktop/installer/build.ps1):**
  - Add `-VirtualHidArchive`, `-VirtualHidSha256`, `-VirtualHidDirectory`, `-AllowEphemeralHidCert`, and `Assert-SideLanternHidPackage`.

### 6.3 CI Workflow Plan
1. **[`.github/workflows/build-windows-installer.yml`](../../../.github/workflows/build-windows-installer.yml):**
   - Add `build_hid` job parallel to `build_vdd` (same `windows-2022` runner, same `WINDOWS_VDD_CERT_PFX_B64` / `WINDOWS_VDD_CERT_PASSWORD` secrets, sharing the WDK NuGet cache via matching `packages.config` hash).
   - Gate 0 step asserts `vhf.h` and `x64\VhfUm.lib` exist in restored NuGet packages before MSBuild.
   - Uploads `sidelantern-hid-x64-installer` (`SideLanternHID-x64.zip` + `SHA256SUMS-sidelantern-hid.txt`).
   - Make `build_windows_installer` depend on `[build_vdd, build_hid]` and pass `-VirtualHidArchive`.
   - Keep `build_windows_installer` compatible with `hid_release_tag` / `hid_archive_sha256` inputs (optional mirror of `vdd_release_tag`).
2. **[`.github/workflows/ci.yml`](../../../.github/workflows/ci.yml):**
   - Add `drivers/windows-hid/**` to `windows_cpp` change filter.
   - `windows-build` continues building `sunshine` (`-Werror`) including `sidelantern_hid_client.cpp` and `sidelantern_hid_reports.cpp`.
   - Add `desktop/test/windows-hid-driver-contract.test.cjs` mirroring `desktop/test/windows-vdd-driver-contract.test.cjs` (runs automatically inside `desktop-tests` via `npm test`).

## 7. Modular Execution Workstreams (Single PR)

All workstreams land cleanly in parallel on branch `Xu-Perry/feat-sidelantern-hid-phase1` and merge into **one single PR**:

| Workstream | Ownership | Deliverables | Local Verification |
| --- | --- | --- | --- |
| **WS1: UMDF 2 + VHF Driver** | `drivers/windows-hid/**` | `packages.config`, `Directory.Build.{props,targets}`, `SideLanternHID.sln`, `SideLanternHID.vcxproj`, `SideLanternHID.inf`, `include/sidelantern_hid_ioctl.h`, `src/Driver.{h,cpp}`, `src/ControlDevice.cpp`, `src/SlotDevice.cpp`, `scripts/build-driver.ps1` (with Gate 0 `vhf.h`/`VhfUm.lib` assertion). | MSBuild Release\|x64 + `stampinf` + `inf2cat` + Authenticode verify; Gate 1 Win10/Win11 `xinputhid` test checklist. |
| **WS2: Host C++ Client & Backend** | `src/platform/windows/sidelantern_hid_{reports,client}.{h,cpp}`, `src/platform/windows/input.cpp`, `src/config.{h,cpp}`, `cmake/compile_definitions/windows.cmake`, `tests/unit/test_win_sidelantern_hid.cpp` | Clean-room report encoders/decoders (Xbox One BT, DS4, DualSense, Switch Pro + Phase 2 trigger hook), `SwDeviceCreate` + overlapped IOCTL client, ViGEmBus fallback, Doxygen comments, unit tests. | Windows `test_sunshine` + `uv run --locked lb-update-clang-format` + macOS `windows_cpp`/host build unaffected. |
| **WS3: Installer & Cert Support** | `desktop/installer/InstallVirtualHid.cs`, `SetupSupport.cs`, `SideLantern.nsi`, `build.ps1` | Signed package verification, shared cert import (`Root`+`TrustedPublisher`), `hid-status`/`hid-install`/`hid-uninstall`, NSIS optional component & clean uninstall. | `csc.exe` compile + `SetupFirewallTest.exe` + `makensis` dry-run / contract test. |
| **WS4: Desktop UI & Tauri Wiring** | `desktop/src-tauri/src/{virtual_hid,sunshine_config,commands,lib}.rs`, `desktop/renderer/{index.html,app.js,i18n.js,i18n-strings.json,tauri-bridge.js}` | Windows-only `#host-gamepad-driver-card`, EN/ZH i18n parity, atomic config sync + host restart + rollback on failure, E2E toggle tests (`off→on`, `on→off`, failure rollback). | `cd desktop && npm test` + `cd desktop/src-tauri && cargo test`. |
| **WS5: CI & Contract Tests** | `.github/workflows/{build-windows-installer,ci}.yml`, `desktop/test/windows-hid-driver-contract.test.cjs` | `build_hid` job, WDK cache sharing, artifact plumbing, `windows_cpp` filter, contract test asserting SDDL/INF/clean-room/signing invariants. | `npm test` + YAML lint + full CI run on PR. |

## 8. Acceptance Criteria & Hardware Validation Checklist

Before closing Phase 1 PR (after Blind CR + CI green):
- [ ] Clean-room audit confirms zero SAL-1.0 code/descriptors/tables referenced or copied.
- [ ] Gate 0 passes: `vhf.h` and `x64\VhfUm.lib` verified inside `Microsoft.Windows.WDK.x64.10.0.26100.6584`, `VhfUm.dll` not redistributed.
- [ ] `SideLanternHID.dll` + `sidelanternhid.cat` signed with strict Code-Signing-only cert (CA=false, EKU=`1.3.6.1.5.5.7.3.3` only).
- [ ] `\\.\SideLanternHID` and per-slot interfaces reject opens from non-admin/non-SYSTEM users (SDDL `D:P(A;;GA;;;SY)(A;;GA;;;BA)`).
- [ ] Gate 1 on **Windows 10 22H2** and **Windows 11 23H2/24H2**:
  - Xbox Series BT slot attaches `xinputhid.sys`, works in `XInputGetState`/`XInputSetState` (1.3 & 1.4), DirectInput, RawInput, `Windows.Gaming.Input`, Steam Input.
  - DS4 slot passes gyro, accel, 2-finger touchpad, RGB LED, battery, and rumble.
  - DualSense & Switch Pro slots enumerate cleanly in SDL3 / Steam Input with buttons, sticks, triggers, motion, and rumble.
  - Force-killing `sunshine.exe` removes all virtual gamepads within ~2 s with zero stuck inputs and zero broker process.
- [ ] ViGEmBus fallback works when `SideLanternHID` is uninstalled, disabled, or `sunshine.exe` runs unelevated.
- [ ] macOS & Linux Desktop UI show zero trace of the Windows-only toggle; `npm test`, `cargo test`, and `test_sunshine` pass.
