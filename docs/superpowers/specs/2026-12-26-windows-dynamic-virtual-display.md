# SideLantern Windows Dynamic Virtual Display Driver (`SideLanternVDD`)

Status: Stage 1 (PR A) — Driver, Protocol, Spec & CI Signing Pipeline
Target Platform: Windows 10/11 x64 (`macOS`, `iOS`, `Android` require **zero** changes)
Driver Base: MIT / CC0 `SudoMaker/SudoVDA` (Microsoft `IddSampleDriver` MS-PL base)
Related Docs: [2026-11-20-side-lantern-wireless-display.md](2026-11-20-side-lantern-wireless-display.md)

---

## 1. Goals & Non-Goals

### Goals
1. Replace the static, XML-configured third-party `MttVDD` driver (`C:\VirtualDisplayDriver\vdd_settings.xml`, ~96 mode ceiling) with SideLantern's own on-demand dynamic UMDF/IddCx virtual display driver **`SideLanternVDD`**.
2. Create virtual monitors on demand per streaming session with the client's exact requested resolution, aspect ratio (including portrait phone/tablet resolutions), and refresh rate (60/90/120/144/160/165/240Hz, plus dynamic preferred modes up to 7680×4320 pixel budget).
3. Achieve zero naming, registry, hardware ID, service, or device-interface collision with `SudoMaker/SudoVDA` (Apollo) or `MttVDD` (VirtualDrivers).
4. Automatically clean up stale virtual monitors via a driver-side watchdog if `sunshine.exe` crashes or disconnects uncleanly.
5. Keep all code-signing private keys out of Git, using a strict Code-Signing-only certificate (`1.3.6.1.5.5.7.3.3` EKU, **no** `serverAuth` EKU) stored in GitHub Actions Secrets, with ephemeral throwaway certs on PR CI / forks.
6. Provide a safe, low-friction upgrade migration path from existing `ROOT\MTTVDD\0000` installations strictly inside the NSIS installer wizard (never inside the Desktop app main UI).

### Non-Goals (Stage 1 / PR A)
- PR A does **not** modify Sunshine C++ (`src/`), Tauri Rust (`desktop/src-tauri/`), or the existing Windows NSIS / MttVDD installer (`desktop/installer/`). Those integrations land in **Stage 2 (PR B)**.
- PR A does **not** change any wire protocol or app code on iOS, Android, or macOS.
- WHQL / EV attestation signing is out of scope for v1; PR A uses a dedicated Code-Signing-only self-signed certificate pinned by thumbprint during installation and removed cleanly on uninstall.

---

## 2. Driver Identity & Collision Isolation

| Attribute | `SideLanternVDD` Value | Legacy `MttVDD` | Upstream `SudoVDA` |
|---|---|---|---|
| Hardware ID (primary) | `Root\SideLantern\VDD` | `Root\MttVDD` | `Root\SudoMaker\SudoVDA` |
| Hardware ID (fallback) | `SideLanternVDD` | `MttVDD` | `SudoVDA` |
| INF / DLL / Catalog | `SideLanternVDD.inf` / `SideLanternVDD.dll` / `sidelanternvdd.cat` | `MttVDD.inf` / `MttVDD.dll` / `mttvdd.cat` | `SudoVDA.inf` / `SudoVDA.dll` / `sudovda.cat` |
| Display Class GUID | `{4D36E968-E325-11CE-BFC1-08002BE10318}` (Windows Display class) | same | same |
| **Device Interface GUID** | **`{2AB007D3-A178-4CB8-8587-6D9CBC838490}`** | N/A | `{E5BCC234-1E0C-418A-A0D4-EF8B7501414D}` |
| WUDF Service / Group | `SideLanternVDD` / `SideLanternVDDGroup` | `MttVDD` | `SudoVDA` / `SudoVDAGroup` |
| Provider / Device Name | `SideLantern` / `SideLantern Virtual Display Adapter` | `VirtualDrivers` / `Virtual Display Driver` | `SudoMaker` / `SudoMaker Virtual Display Adapter` |
| Registry Config Key | `HKLM\SOFTWARE\SideLantern\VDD` | `HKLM\SOFTWARE\MikeTheTech\VirtualDisplayDriver` | `HKLM\SOFTWARE\SudoMaker\SudoVDA` |
| EDID Product Name | `SideLantern` | N/A | `SudoMakerVDD` |
| UMDF / IddCx Target | UMDF `2.25`, `UmdfExtensions = IddCx0102`, compiled against IddCx `1.10` headers | UMDF 2.x | UMDF `2.25`, `IddCx0102` / `1.10` |
| Security Descriptor | `D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;AU)` | N/A | `D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;WD)` |

> **Why `AU` instead of `WD`?**
> Granting `GRGW` (Generic Read / Generic Write) to `AU` (Authenticated Users) instead of `WD` (Everyone) prevents unauthenticated/anonymous/guest tokens from opening the driver while still allowing standard-user `sunshine.exe` running in Session 1 to call `CreateFileW` and `DeviceIoControl`.

> **Why `UmdfExtensions = IddCx0102` with `IDDCX_VERSION_MINOR = 10`?**
> Matches Microsoft's `IddSampleDriver` pattern: `IddCx0102` registers the minimum OS extension so the INF loads cleanly on Windows 10 21H2/22H2 and Windows 11 23H2/24H2+, while runtime feature detection (`IDD_IS_FIELD_AVAILABLE` / `IDD_IS_FUNCTION_AVAILABLE`) enables IddCx 1.10 FP16/HDR10 capabilities on Windows 11 24H2+.

---

## 3. Registry Configuration Schema

Path: `HKLM\SOFTWARE\SideLantern\VDD` (always accessed with `KEY_READ | KEY_WOW64_64KEY` to avoid WOW64 redirection).

| Value Name | Type | Default | Semantics |
|---|---|---|---|
| `gpuName` | `REG_SZ` | unset (auto) | Preferred GPU `DXGI_ADAPTER_DESC::Description` (case-insensitive match). When unset or not found, selects the non-software DXGI adapter with the largest `DedicatedVideoMemory`. |
| `maxMonitors` | `REG_DWORD` | `10` | Maximum concurrent virtual monitors (clamped to `[1, 16]`). |
| `watchdog` | `REG_DWORD` | `3` | Seconds without a keep-alive IOCTL before all virtual monitors are automatically departed. `0` disables the watchdog. Clamped to `[0, 300]`. |
| `sdrBits` | `REG_DWORD` | `8` | Bits per component in SDR mode (`8` or `10`; other values ignored). |
| `hdrBits` | `REG_DWORD` | `10` | Bits per component in HDR mode (`10` or `12`; other values ignored). Default `10` aligns with NVENC HEVC Main10 / AV1 10-bit PQ streaming. |
| `testMode` | `REG_DWORD` | `0` | Diagnostic only. When `1`, creates 3 test monitors on adapter init. Must remain `0` in production. |
| `InstalledBySideLantern` | `REG_DWORD` | `1` (set by installer) | Ownership marker written by Stage 2 installer so the uninstaller only removes a SideLantern-managed driver instance. |
| `CertThumbprint` | `REG_SZ` | (set by installer) | Uppercase SHA-1 thumbprint of the pinned Code-Signing cert installed into `LocalMachine\Root` and `LocalMachine\TrustedPublisher`. |
| `DriverVersion` | `REG_SZ` | (set by installer) | Installed package version (e.g., `1.0.0`). |

Changes to driver parameters take effect after device restart (`pnputil /restart-device`) or reboot.

---

## 4. IOCTL Protocol Contract

Canonical headers:
- `drivers/windows-vdd/include/sidelantern_vdd_ioctl.h` (C/C++ ABI structs & IOCTL codes)
- `drivers/windows-vdd/include/sidelantern_vdd.h` (C++ RAII client wrapper)

All IOCTLs use `FILE_DEVICE_UNKNOWN`, `METHOD_BUFFERED`, `FILE_ANY_ACCESS`.

| IOCTL | Function Code | Input Struct | Output Struct | Resets Watchdog? |
|---|---|---|---|---|
| `SLVDD_IOCTL_ADD_VIRTUAL_DISPLAY` | `0x800` | `SLVDD_ADD_PARAMS` | `SLVDD_ADD_OUT` | Yes |
| `SLVDD_IOCTL_REMOVE_VIRTUAL_DISPLAY` | `0x801` | `SLVDD_REMOVE_PARAMS` | *(none)* | Yes |
| `SLVDD_IOCTL_SET_RENDER_ADAPTER` | `0x802` | `SLVDD_SET_RENDER_ADAPTER_PARAMS` | *(none)* | Yes |
| `SLVDD_IOCTL_GET_WATCHDOG` | `0x803` | *(none)* | `SLVDD_GET_WATCHDOG_OUT` | **No** |
| `SLVDD_IOCTL_DRIVER_PING` | `0x888` | *(none)* | *(none)* | Yes |
| `SLVDD_IOCTL_GET_PROTOCOL_VERSION` | `0x8FF` | *(none)* | `SLVDD_GET_PROTOCOL_VERSION_OUT` | Yes |

### Protocol Version
```c
typedef struct _SLVDD_PROTOCOL_VERSION {
  uint8_t Major;
  uint8_t Minor;
  uint8_t Incremental;
  uint8_t TestBuild; // 0 = release, 1 = test build (fixed ABI vs C++ bool)
} SLVDD_PROTOCOL_VERSION;

static const SLVDD_PROTOCOL_VERSION SLVDD_CURRENT_PROTOCOL_VERSION = { 1, 0, 0, 0 };
```
Compatibility rule:
- Client and driver `Major` must match exactly.
- Client `Minor <= Driver.Minor` (newer drivers remain backward-compatible with older clients via additive IOCTLs).

### Structs & Validation Rules
- `SLVDD_ADD_PARAMS`: `Width` (`UINT32`), `Height` (`UINT32`), `RefreshRate` (`UINT32`, Hz or mHz — values `< 1000` are multiplied by `1000`), `MonitorGuid` (`GUID`), `DeviceName[14]` (`CHAR`, always null-bounded via `strnlen`), `SerialNumber[14]` (`CHAR`, always null-bounded via `strnlen`).
- Dimension validation: `Width >= 320 && Height >= 320 && Width <= 7680 && Height <= 7680 && (UINT64)Width * Height <= 7680ULL * 4320ULL`. This supports landscape up to 8K (`7680×4320`) **and** portrait phones/tablets (`1170×2532`, `1668×2388`, etc.).
- Refresh validation: normalized mHz must be in `[24000, 500000]` (24Hz–500Hz).
- Idempotency: calling `ADD` with an already-active `MonitorGuid` returns `STATUS_SUCCESS` with the existing `AdapterLuid` and `TargetId`.
- `SLVDD_ADD_OUT`: `AdapterLuid` (`LUID`), `TargetId` (`UINT32`).
- `SLVDD_REMOVE_PARAMS`: `MonitorGuid` (`GUID`). Returns `STATUS_NOT_FOUND` if absent.
- `SLVDD_SET_RENDER_ADAPTER_PARAMS`: `AdapterLuid` (`LUID`). Schedules swap-chain rebind via `IddCxAdapterSetRenderAdapter` (and returns `STATUS_GRAPHICS_INDIRECT_DISPLAY_ABANDON_SWAPCHAIN` on the next `AssignSwapChain` if the OS had bound the wrong adapter).
- `SLVDD_GET_WATCHDOG_OUT`: `Timeout` (`UINT32` seconds), `Countdown` (`UINT32` seconds remaining).

### Hardening Fixes Over Upstream `SudoVDA`
1. Fixed missing `break;` statements in `IOCTL_GET_WATCHDOG` and `IOCTL_GET_PROTOCOL_VERSION` switch cases (upstream fell through and corrupted output).
2. Guarded all `monitorCtxList` / `freeConnectorSlots` reads and writes under `monitorListOp` (upstream had TOCTOU races in `ADD`, `ParseMonitorDescription*`, and watchdog thread).
3. Made `watchdogTimeout`, `watchdogCountdown`, and `stopWatchdog` atomic/CV-synchronized for instant, UB-free shutdown in `EvtDriverUnload` (and checked `joinable()`).
4. Fixed `ParseMonitorDescription2` duplicate refresh-rate bug (`vsync` instead of `vsync * 2`) and skipped adding `0×0` target modes when `preferredMode.Width == 0`.
5. Fixed `IddCxMonitorArrival` failure leak (delete monitor object and restore connector slot on arrival failure).
6. Replaced hardcoded global named event `"arbitraryMouseEventName"` with a per-monitor unnamed `Wrappers::Event` (fixes cross-monitor cursor event collision and handle leak).
7. Fixed `AdapterOption.h` missing `<vector>`, missing `inline`, `using namespace std;` header pollution, and skipped software adapters (`DXGI_ADAPTER_FLAG_SOFTWARE`).
8. Fixed `sidelantern_vdd.h` client wrapper: RAII `DriverHandle`, zero `detail` buffer leaks on `break`, removed UB `FILE_FLAG_OVERLAPPED` with synchronous `DeviceIoControl`, null-safe bounded `DeviceName`/`SerialNumber` copying, `bytesReturned` validation, `AdapterLuid + TargetId` matching in `GetAddedDisplayName`, and `ERROR_INSUFFICIENT_BUFFER` retry loop on `QueryDisplayConfig`.

---

## 5. Mode Generation, HDR & Windows 11 24H2 Pitfalls

### Target Mode Budget
Windows 11 IddCx enforces an effective target-mode cap (~96 modes; exceeding it caused `MttVDD` `IddCxMonitorArrival` failures in PR #113).
`SideLanternVDD` keeps total modes strictly **<= 70**:
- Curated base table `kDefaultModes`: 6 common resolutions (`800×600`, `1280×720`, `1366×768`, `1920×1080`, `2560×1440`, `3840×2160`) × 10 curated refresh rates (`30, 59.94, 60, 72, 90, 120, 144, 160, 165, 240` Hz) = **60 base modes**.
- Dynamic per-monitor preferred mode scales: `{100%, 50%, 75%, 125%, 150%}` (even-aligned, clamped to `SLVDD_MAX_DIMENSION` and `SLVDD_MAX_PIXELS`, and deduplicated) × `{vsync, vsync*2}` (capped at `500Hz`) = **≤ 10 dynamic modes**.
- `PreferredMonitorModeIdx` points directly to the client's exact requested `{Width, Height, RefreshRate}` so arbitrary client geometries work without pre-configuration.

### HDR10 & Win11 24H2 CCD Bounce Preservation
- `isHDRSupported` is enabled when `IDD_IS_FIELD_AVAILABLE(IDD_CX_CLIENT_CONFIG, EvtIddCxAdapterQueryTargetInfo)` is true (IddCx 1.10 / Win11 24H2; older OSes fall back to SDR callbacks cleanly).
- Default `sdrBits = 8`, `hdrBits = 10` (matches NVENC HEVC Main10 / AV1 10-bit PQ streaming with zero unnecessary 12-bit dithering overhead).
- `IDDCX_ADAPTER_FLAGS_CAN_PROCESS_FP16` is advertised when `IddCxSwapChainReleaseAndAcquireBuffer2` is available.
- **Stage 2 Host Pitfall — CCD Bounce Resets HDR:** On Windows 11 24H2, applying a display topology change (`SetDisplayConfig` to activate `extend` or isolate `secondary`) or changing mode can trigger a CCD bounce that resets Advanced Color (HDR) back to SDR even after `DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE` returned `ERROR_SUCCESS`. Stage 2 MUST:
  1. Wait for the `DISPLAYCONFIG` path to appear via `AdapterLuid + TargetId` matching after `IOCTL_ADD_VIRTUAL_DISPLAY`.
  2. Apply resolution/topology first, settle briefly, then set HDR state via `DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE`.
  3. Verify active color space via `IDXGIOutput6::GetDesc1().ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020`, retrying up to 3 times if a CCD bounce reverted it.
- **Stage 2 Host Pitfall — DXGI Adapter LUID:** Always match monitors by **both** `AdapterLuid` and `TargetId` (never `TargetId` alone), and call `IOCTL_SET_RENDER_ADAPTER` with the encoding GPU's `LUID` so D3D11/NVENC/AMF/QSV capture happens zero-copy on the same GPU.

---

## 6. Session Lifecycle, Deterministic `MonitorGuid`, and Watchdog

### Deterministic Per-Client `MonitorGuid`
Stage 2 derives a deterministic UUID v5 (SHA-1 over namespace GUID + client `uniqueid`) for each paired Moonlight client so Windows remembers per-device DPI scaling, HDR preference, and desktop arrangement across reconnects:
- Namespace GUID (fixed for SideLanternVDD): `{6C47B1A8-7A2F-4F36-9B83-1D74C3A5E2B1}`
- Input bytes: UTF-8 `client_uniqueid` (from Moonlight/GameStream pairing identity; falls back to fixed default GUID only when no `uniqueid` is present).
- Serial string (`CHAR[14]`): `"SLV"` + first 10 hex chars of `MonitorGuid` (null-terminated).
- Device name (`CHAR[14]`): sanitized ASCII client name truncated to 13 bytes (fallback `"SideLantern"`).

### Watchdog Semantics
- Default driver timeout: **3 seconds**.
- Stage 2 host spawns a ping thread sending `SLVDD_IOCTL_DRIVER_PING` every `max(Timeout * 1000 / 3, 250)` ms (1s at default 3s timeout) while the driver handle is open and at least one virtual monitor exists.
- If `sunshine.exe` crashes or hangs without calling `REMOVE_VIRTUAL_DISPLAY`, the watchdog fires after 3 seconds and calls `IddCxMonitorDeparture` on all active virtual monitors, preventing orphaned ghost displays.
- On clean session teardown (last client sharing the claim disconnects or stream preparation fails), Stage 2 explicitly calls `SLVDD_IOCTL_REMOVE_VIRTUAL_DISPLAY(MonitorGuid)` and restores the pre-stream topology.

---

## 7. Cross-Layer Stream Mode Behavior (Stage 2 Contract)

All 3 modes remain 100% compatible with existing iOS / Android / macOS clients (`GET /sidelantern/v1/stream-modes`, `/launch?sidelantern_mode=...`):

| Mode | `SideLanternVDD` Installed | `SideLanternVDD` Absent (Fallback) |
|---|---|---|
| `primary` | Captures current primary display; does **not** create a virtual monitor. | Same. |
| `secondary` | Calls `ADD_VIRTUAL_DISPLAY` with requested `(w, h, fps)` (or saved default if omitted), waits for CCD path, saves `secondary_display_recovery.json`, isolates virtual display as sole primary, applies HDR if requested. On teardown: restores original physical monitors, then calls `REMOVE_VIRTUAL_DISPLAY`. | Falls back to existing `MttVDD` detection path if `ROOT\MTTVDD` is present; otherwise returns `secondary_display_unavailable`. |
| `extend` | Calls `ADD_VIRTUAL_DISPLAY` with requested `(w, h, fps)`, attaches to existing extended layout without disturbing physical monitors, applies HDR if requested. On teardown: calls `REMOVE_VIRTUAL_DISPLAY`. | Falls back to existing `MttVDD` detection path if `ROOT\MTTVDD` is present; otherwise returns `secondary_display_unavailable`. |

### Desktop UI `/api/virtual-display` Status Contract
Zero breaking changes to macOS or existing clients:
- When `SideLanternVDD` is installed:
  - `available: true`, `detected: true`, `controllable: true`
  - `state`: `"ready"` (when idle, driver loaded and ready for on-demand creation) or `"active"` (when a virtual monitor is currently attached)
  - `driver`: `"sidelanternvdd"` *(additive optional field for Stage 2 UI)*
  - Manual toggle from Desktop UI creates/removes a default virtual display (`1920×1080@60` or last saved mode) so users can still inspect or test the virtual screen manually.
- When `SideLanternVDD` is absent and `MttVDD` is present: keeps existing `MttVDD` behavior untouched.
- When neither driver is installed: `available: false`, `detected: false`, `controllable: false`.

---

## 8. Certificate Strategy & Security

1. **Strict Code-Signing-only EKU:**
   - Allowed EKU: **`1.3.6.1.5.5.7.3.3` (Code Signing)** ONLY.
   - Forbidden EKU: **`1.3.6.1.5.5.7.3.1` (Server Authentication / TLS)** MUST be absent.
   - Key usage: `DigitalSignature` only (end-entity certificate with `BasicConstraints CA=false`, critical — no `CertSign`/`CRLSign`, preventing subordinate issuance and matching Windows `WinVerifyTrust` Authenticode leaf-signer rules).
   - Algorithm: RSA 3072-bit (or 4096-bit) with SHA-256 signature and RFC 3161 timestamp (`http://timestamp.digicert.com`).
2. **Zero Private Keys in Git:**
   - Maintainer runs `drivers/windows-vdd/scripts/generate-signing-cert.ps1` once offline and uploads base64 `.pfx` + password to GitHub Actions Secrets:
     - `WINDOWS_VDD_CERT_PFX_B64`
     - `WINDOWS_VDD_CERT_PASSWORD`
   - When secrets are absent (PR CI, forks, local dev), `build-windows-vdd.yml` generates an ephemeral throwaway Code-Signing-only cert in `$RUNNER_TEMP` so the entire `compile -> stampinf -> inf2cat -> signtool sign -> signtool verify -> EKU audit` pipeline is exercised on every PR.
3. **CI Verification Gate:**
   - `signtool verify /pa /v` (or `/kp` fallback note: self-signed cert is verified by importing its `.cer` into temporary validation check with `/all /v /tw` and checking exact signer thumbprint matches `manifest.json`).
   - PowerShell X.509 EKU check fails the job if `1.3.6.1.5.5.7.3.3` is missing OR if `1.3.6.1.5.5.7.3.1` (`serverAuth`) is present.
4. **Thumbprint Pinning (Stage 2 `SetupSupport.cs`):**
   - Stage 2 pins the exact official `SideLanternVDD.cer` SHA-1 thumbprint and package SHA-256 hashes (matching the `ViGemSha256` / `VddSettingsSha256` pattern in `SetupSupport.cs`).
   - Before calling `UpdateDriverForPlugAndPlayDevices`, Stage 2 installs the pinned `.cer` into `LocalMachine\Root` and `LocalMachine\TrustedPublisher`, recording the thumbprint under `HKLM\SOFTWARE\SideLantern\VDD\CertThumbprint`.

---

## 9. Release Distribution Model (Matches `tsnet-mobile` Pattern)

To keep `.github/workflows/build-windows-installer.yml` fast without requiring WDK NuGet restore on every installer build:
- `.github/workflows/build-windows-vdd.yml` supports `workflow_dispatch` with optional `release_tag` (e.g., `sidelantern-vdd-v1.0.0`).
- Publishes versioned asset `sidelantern-vdd-vX.Y.Z-x64.zip` + `SHA256SUMS-sidelantern-vdd.txt` containing:
  - `SideLanternVDD.dll`
  - `SideLanternVDD.inf`
  - `sidelanternvdd.cat`
  - `SideLanternVDD.cer` (public cert only, NO private key)
  - `LICENSE.txt`
  - `NOTICE.txt`
  - `manifest.json` (version, protocol version, cert thumbprint, per-file SHA-256, build timestamp, git commit)
- Stage 2 `build-windows-installer.yml` downloads and caches the pinned `sidelantern-vdd-vX.Y.Z-x64.zip`, verifying its SHA-256 before embedding it into the NSIS installer.

---

## 10. Legacy `MttVDD` Migration & Uninstall Policy (Stage 2 NSIS Wizard)

**Owner-approved rule:** Never show a migration banner or prompt in the SideLantern Desktop main UI. All migration happens strictly inside the NSIS installer wizard during install/upgrade.

### Historical Bundled `vdd_settings.xml` SHA-256 Allowlist
Audited via `git rev-list HEAD -- desktop/installer/vdd_settings.xml`:

| SHA-256 (uppercase) | Commit | Date | Summary |
|---|---|---|---|
| `E0B46B12F0E8DDD2EF395A058C04EE9257564E6EB6EB3FC5DA940403101CECAE` | `270427874` | 2026-12-26 | `fix(windows,desktop): cap MttVDD modes at 90, self-heal XML, and restore Tauri VD parity (#113)` |
| `A04A450AC87E18A4434C9AF509FCFCAD59F8B2EBFCDE2B76DDBB0C21A39CAA58` | `b31c3f985` | 2026-12-20 | `fix(display): auto-match virtual display refresh rate and HDR to client request` |
| `1AF13E8DBA2D246DE4FBE5250D73F475AE2393F1C07828BE94C46C7580A3A44A` | `6041ca5c8` | 2026-12-20 | `feat(display): auto-match virtual display resolution to client request` |
| `99D5E8A9B8A0D2741F6281C988F7A87E1EAEE738FF8D3A7C14363D915094A6C5` | `acd55bd24` | 2026-12-14 | `feat(windows): default MttVDD OOB setup and controllable desktop virtual display (#13)` |

### Migration Decision Matrix
1. **No `ROOT\MTTVDD\0000` present:** Install `SideLanternVDD` normally.
2. **`ROOT\MTTVDD\0000` present, `C:\VirtualDisplayDriver\vdd_settings.xml` matches ANY SHA-256 above, AND standalone `Virtual Driver Control` is NOT installed:**
   - **Silently uninstall `MttVDD`** (`pnputil /remove-device` + remove driver store OEM INF matching `MttVDD.inf`) during upgrade before installing `SideLanternVDD`.
3. **`ROOT\MTTVDD\0000` present with user-edited XML, missing XML, unknown hash, OR standalone `Virtual Driver Control` installed:**
   - Show an explicit opt-in checkbox page in the NSIS installer wizard:
     `"检测到旧版虚拟显示器驱动 MttVDD，是否一并卸载？"` (unchecked by default).
   - Uninstall `MttVDD` only if the user checks the box.

### Clean Uninstall of `SideLanternVDD`
1. Verify `HKLM\SOFTWARE\SideLantern\VDD\InstalledBySideLantern == 1`.
2. Remove `Root\SideLantern\VDD` device instance(s) via `pnputil /remove-device`.
3. Delete matching OEM INF package from the Windows Driver Store (`pnputil /delete-driver oemXX.inf /uninstall /force`).
4. Remove the recorded `CertThumbprint` from `LocalMachine\Root` and `LocalMachine\TrustedPublisher` (strictly matching thumbprint — never remove unrelated certificates).
5. Delete `HKLM\SOFTWARE\SideLantern\VDD`.
