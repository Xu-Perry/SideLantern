# SideLantern Desktop: Tauri v2 Migration Specification

- **Date:** 2026-12-25
- **Status:** Approved architecture (Phase 2.0 scaffold)
- **Target Branch Baseline:** `origin/master` (`985477984`, includes PR #98 `setRemoteOnlyMode`)
- **Platforms:** macOS 15.0+ (`arm64` / `x64`), Windows 10/11 (`x64`)

## 1. Goals and Non-Goals

### Goals
1. **Unpacked bundle size `< 100 MiB` on macOS** by combining Phase 1A bundle slimming (PR #99), Phase 1B FFmpeg trimming, and Phase 2 (replacing Electron/Chromium with Tauri v2 / WKWebView on macOS and WebView2 on Windows).
2. **Preserve all user-facing behavior and renderer business logic** by keeping `desktop/renderer/` vanilla HTML/CSS/JS unchanged in business logic and reusing the existing `desktop/installer/macos/build.sh` and `desktop/installer/build.ps1` + `SideLantern.nsi` installers.
3. **Zero Chromium OSCrypt complexity on Windows upgrade** by triggering the existing `ROTATE_SECRET` rotation flow when upgrading from Electron `safeStorage` to Tauri v2, preserving paired clients and streaming apps seamlessly.
4. **Preserve strict process isolation** by keeping `side-lantern-easytier` and `side-lantern-tsnet` as separate helper executables (never linking `panic = "abort"` EasyTier into the Tauri main binary).
5. **Non-breaking coexistence** through Phase 2.2: Electron (`desktop/main.cjs`, `desktop/preload.cjs`, `desktop/pairing-popup-preload.cjs`, and `cd desktop && npm test`) continues running and passing 100% until Phase 2.3 cutover.

### Non-Goals
- Rewriting `desktop/renderer/app.js` or `desktop/renderer/pairing-popup.js` in a frontend framework.
- Merging `side-lantern-easytier`, `side-lantern-tsnet`, `Sunshine`, or `sidelantern-player` into the Tauri host process.
- Changing the GameStream protocol, Sunshine engine config layout, or mobile clients.
- Dropping macOS `sl-local-v1:` compatibility or breaking existing Windows `SideLanternService.exe` / `SetupSupport.exe` installer hardening.

## 2. Unpacked Size Budget (macOS `arm64` `SideLantern.app`)

Baseline and Phase 1A figures are measured from PR #99 (`build(desktop): slim macOS and Windows bundles (Phase 1A)`). Phase 1B and Phase 2 targets reflect planned reductions to reach `< 100 MiB` unpacked.

| Stage / Component | Baseline | After Phase 1A (PR #99) | After Phase 1B (FFmpeg Trim) | After Phase 2 (Tauri v2) |
| --- | ---: | ---: | ---: | ---: |
| Electron runtime (`Electron Framework`, helpers, `.pak`/`.lproj`) | ~275 MiB | ~245 MiB | ~245 MiB | 0 MiB (replaced) |
| Tauri v2 binary + embedded renderer (`SideLantern`) | 0 MiB | 0 MiB | 0 MiB | ~12–16 MiB |
| `Sunshine` engine + relocated dylibs | ~70 MiB | ~48 MiB | ~28–34 MiB | ~28–34 MiB |
| `sidelantern-player` + relocated dylibs (shared OpenSSL) | ~25 MiB | ~19 MiB | ~12–16 MiB | ~12–16 MiB |
| `side-lantern-tsnet` (Go helper, isolated) | ~18 MiB | ~18 MiB | ~18 MiB | ~15–18 MiB |
| `side-lantern-easytier` (Rust helper, isolated) | ~12 MiB | ~12 MiB | ~12 MiB | ~10–12 MiB |
| **Total unpacked `SideLantern.app`** | **400.37 MiB** | **342.50 MiB** | **~315–325 MiB** | **~77–96 MiB (`< 100 MiB`)** |
| **Compressed `.dmg` (`ULMO` / LZMA)** | **189 MB (`UDZO`)** | **123.37 MB (117.65 MiB)** | **~110–115 MB** | **~30–40 MB** |

> **Note:** Phase 1B trims unused FFmpeg muxers/demuxers/codecs/filters in both `Sunshine` and `sidelantern-player`. Combined with replacing Electron (~245 MiB remaining after locale pruning), the final unpacked `.app` comfortably clears the `< 100 MiB` budget while keeping both network helpers isolated.

## 3. Complete IPC Contract (66 Live Endpoints)

> **Live count correction:** Prior planning referenced 65 endpoints (`60 + 5`). Since PR #98 (`setRemoteOnlyMode`) merged to `origin/master`, the live contract in `desktop/preload.cjs` and `desktop/pairing-popup-preload.cjs` has **66 endpoints**:
> - `window.sideLantern`: **61** properties (`57` invoke commands, `1` fire-and-forget command `startAppDrag`, `3` push event subscriptions).
> - `window.sideLanternPairing`: **5** properties (`4` invoke commands, `1` push event subscription).

In Electron, renderer scripts call `ipcRenderer.invoke('side-lantern:<action>', input)`. In Tauri v2, `desktop/renderer/tauri-bridge.js` translates every call directly to `window.__TAURI_INTERNALS__.invoke('<rust_cmd>', args)` (no `withGlobalTauri` required) and only activates when `window.__TAURI_INTERNALS__` is present and Electron has not already injected `window.sideLantern` / `window.sideLanternPairing`.

### 3.1 `window.sideLantern` (Main Window — 61 Endpoints)

| # | JS Method | Electron Channel | Tauri Command | Kind | Arguments | Return / Payload |
| ---: | --- | --- | --- | --- | --- | --- |
| 1 | `getState()` | `side-lantern:getState` | `get_state` | invoke | none | `AppState` |
| 2 | `start()` | `side-lantern:start` | `start_host` | invoke | none | `AppState` |
| 3 | `stop()` | `side-lantern:stop` | `stop_host` | invoke | none | `AppState` |
| 4 | `restartHost()` | `side-lantern:restartHost` | `restart_host` | invoke | none | `AppState` |
| 5 | `setAllowRemoteControl(value)` | `side-lantern:setAllowRemoteControl` | `set_allow_remote_control` | invoke | `{ value: boolean }` | `AppState` |
| 6 | `revealAppInFinder()` | `side-lantern:revealAppInFinder` | `reveal_app_in_finder` | invoke | none | `boolean` |
| 7 | `startAppDrag()` | `side-lantern:startAppDrag` | `start_app_drag` | send | none | `void` (initiates native macOS `.app` drag) |
| 8 | `saveSettings(value)` | `side-lantern:saveSettings` | `save_settings` | invoke | `{ value: HostSettingsPatch }` | `AppState` |
| 9 | `setHostPort(value)` | `side-lantern:setHostPort` | `set_host_port` | invoke | `{ value: number \| { port: number } }` | `AppState` |
| 10 | `setRemoteOnlyMode(value)` | `side-lantern:setRemoteOnlyMode` | `set_remote_only_mode` | invoke | `{ value: boolean \| { enabled: boolean } }` | `AppState` |
| 11 | `applyVirtualDisplay(value)` | `side-lantern:applyVirtualDisplay` | `apply_virtual_display` | invoke | `{ value: VirtualDisplayPatch }` | `AppState` |
| 12 | `installVirtualMic()` | `side-lantern:installVirtualMic` | `install_virtual_mic` | invoke | none | `AppState` |
| 13 | `uninstallVirtualMic()` | `side-lantern:uninstallVirtualMic` | `uninstall_virtual_mic` | invoke | none | `AppState` |
| 14 | `setRemoteAccessEnabled(value)` | `side-lantern:setRemoteAccessEnabled` | `set_remote_access_enabled` | invoke | `{ value: boolean }` | `AppState` |
| 15 | `setRemoteAccessListenPort(value)` | `side-lantern:setRemoteAccessListenPort` | `set_remote_access_listen_port` | invoke | `{ value: number \| string \| null }` | `AppState` |
| 16 | `loginRemoteAccess()` | `side-lantern:loginRemoteAccess` | `login_remote_access` | invoke | none | `AppState` |
| 17 | `logoutRemoteAccess()` | `side-lantern:logoutRemoteAccess` | `logout_remote_access` | invoke | none | `AppState` |
| 18 | `setEasyTierEnabled(value)` | `side-lantern:easytier:set-enabled` | `easytier_set_enabled` | invoke | `{ value: boolean }` | `AppState` |
| 19 | `getEasyTierInvite()` | `side-lantern:easytier:get-invite` | `easytier_get_invite` | invoke | none | `string` (`sl-et://v1/...`) |
| 20 | `importEasyTierInvite(token)` | `side-lantern:easytier:import-invite` | `easytier_import_invite` | invoke | `{ token: string }` | `AppState` |
| 21 | `regenerateEasyTier()` | `side-lantern:easytier:regenerate` | `easytier_regenerate` | invoke | none | `AppState` |
| 22 | `setEasyTierPeers(peers)` | `side-lantern:easytier:set-peers` | `easytier_set_peers` | invoke | `{ peers: string \| string[] }` | `AppState` |
| 23 | `setEasyTierListenPort(port)` | `side-lantern:easytier:set-listen-port` | `easytier_set_listen_port` | invoke | `{ port: number \| string \| null }` | `AppState` |
| 24 | `probeTailscaleHost(value)` | `side-lantern:probeTailscaleHost` | `probe_tailscale_host` | invoke | `{ value: ProbeHostRequest }` | `ProbeResult` |
| 25 | `warmupRemoteDevices()` | `side-lantern:warmupRemoteDevices` | `warmup_remote_devices` | invoke | none | `boolean` |
| 26 | `refreshRemoteDevices()` | `side-lantern:refreshRemoteDevices` | `refresh_remote_devices` | invoke | none | `AppState` |
| 27 | `addRemoteHost(value)` | `side-lantern:addRemoteHost` | `add_remote_host` | invoke | `{ value: { name?, address, port? } }` | `AppState` |
| 28 | `removeRemoteHost(id)` | `side-lantern:removeRemoteHost` | `remove_remote_host` | invoke | `{ id: string }` | `AppState` |
| 29 | `pairRemoteHost(value)` | `side-lantern:pairRemoteHost` | `pair_remote_host` | invoke | `{ value: { hostId, pin } }` | `AppState` |
| 30 | `cancelRemotePairing()` | `side-lantern:cancelRemotePairing` | `cancel_remote_pairing` | invoke | none | `AppState` |
| 31 | `unpairRemoteHost(id)` | `side-lantern:unpairRemoteHost` | `unpair_remote_host` | invoke | `{ id: string }` | `AppState` |
| 32 | `getRemoteHostDetails(id)` | `side-lantern:getRemoteHostDetails` | `get_remote_host_details` | invoke | `{ id: string }` | `{ device, serverInfo, apps, streamModes }` |
| 33 | `startRemoteStream(value)` | `side-lantern:startRemoteStream` | `start_remote_stream` | invoke | `{ value: { hostId, appId?, appTitle?, displayMode? } }` | `AppState` |
| 34 | `stopRemoteStream(value)` | `side-lantern:stopRemoteStream` | `stop_remote_stream` | invoke | `{ value?: { cancelRemote?: boolean } }` | `AppState` |
| 35 | `setClientStreamSettings(value)` | `side-lantern:setClientStreamSettings` | `set_client_stream_settings` | invoke | `{ value: ClientStreamSettingsPatch }` | `AppState` |
| 36 | `copyText(value)` | `side-lantern:copyText` | `copy_text` | invoke | `{ value: string }` (non-empty, `<= 512 KiB`) | `boolean` |
| 37 | `setPreferences(value)` | `side-lantern:setPreferences` | `set_preferences` | invoke | `{ value: PreferencesPatch }` | `AppState` |
| 38 | `approvePairing(value)` | `side-lantern:approvePairing` | `approve_pairing` | invoke | `{ value: { id?, name, pin } }` | `AppState` |
| 39 | `cancelPairing(id)` | `side-lantern:cancelPairing` | `cancel_pairing` | invoke | `{ id: string }` | `AppState` |
| 40 | `unpair(id)` | `side-lantern:unpair` | `unpair` | invoke | `{ id: string }` | `AppState` |
| 41 | `requestPermission(id)` | `side-lantern:requestPermission` | `request_permission` | invoke | `{ id: string }` | `AppState` |
| 42 | `openPermissionSettings(id)` | `side-lantern:openPermissionSettings` | `open_permission_settings` | invoke | `{ id: string }` | `AppState` |
| 43 | `getApplications()` | `side-lantern:getApplications` | `get_applications` | invoke | none | `Application[]` |
| 44 | `saveApplication(input)` | `side-lantern:saveApplication` | `save_application` | invoke | `{ input: ApplicationInput }` | `AppState \| Application[]` |
| 45 | `deleteApplication(input)` | `side-lantern:deleteApplication` | `delete_application` | invoke | `{ input: ApplicationRef }` | `AppState \| Application[]` |
| 46 | `openLogs()` | `side-lantern:openLogs` | `open_logs` | invoke | none | `boolean` |
| 47 | `getLogs(options)` | `side-lantern:getLogs` | `get_logs` | invoke | `{ options?: { source?, maxLines? } }` | `LogSnapshot` |
| 48 | `exportLogs()` | `side-lantern:exportLogs` | `export_logs` | invoke | none | `ExportResult` |
| 49 | `pickCoverImage(current)` | `side-lantern:pickCoverImage` | `pick_cover_image` | invoke | `{ current?: string }` | `string \| null` |
| 50 | `getUpdateState()` | `side-lantern:update:getState` | `update_get_state` | invoke | none | `UpdateState` |
| 51 | `checkForUpdates()` | `side-lantern:update:check` | `update_check` | invoke | none | `UpdateState` |
| 52 | `downloadUpdate()` | `side-lantern:update:download` | `update_download` | invoke | none | `UpdateState` |
| 53 | `cancelUpdateDownload()` | `side-lantern:update:cancel` | `update_cancel` | invoke | none | `UpdateState` |
| 54 | `ignoreUpdateVersion(version)` | `side-lantern:update:ignore` | `update_ignore` | invoke | `{ version: string }` | `UpdateState` |
| 55 | `dismissUpdateBanner()` | `side-lantern:update:dismissBanner` | `update_dismiss_banner` | invoke | none | `UpdateState` |
| 56 | `installUpdate()` | `side-lantern:update:install` | `update_install` | invoke | none | `UpdateState` |
| 57 | `quitForUpdateInstall()` | `side-lantern:update:quitForInstall` | `update_quit_for_install` | invoke | none | `UpdateState` |
| 58 | `openUpdateDownloadPage()` | `side-lantern:update:openDownloadPage` | `update_open_download_page` | invoke | none | `UpdateState \| boolean` |
| 59 | `onUpdateState(callback)` | `side-lantern:update-state` | event `side-lantern:update-state` | event | `(updateState) => void` | returns synchronous `unlisten()` |
| 60 | `onState(callback)` | `side-lantern:state` | event `side-lantern:state` | event | `(state) => void` | returns synchronous `unlisten()` |
| 61 | `onOpenPairingPrompt(callback)` | `side-lantern:open-pairing-prompt` | event `side-lantern:open-pairing-prompt` | event | `({ pairingId, forceFocus }) => void` | returns synchronous `unlisten()` |

### 3.2 `window.sideLanternPairing` (Pairing Popup Window — 5 Endpoints)

| # | JS Method | Electron Channel | Tauri Command | Kind | Arguments | Return / Payload |
| ---: | --- | --- | --- | --- | --- | --- |
| 1 | `getState()` | `side-lantern-pairing:getState` | `pairing_get_state` | invoke | none | `PairingPopupState` |
| 2 | `approvePairing(value)` | `side-lantern-pairing:approvePairing` | `pairing_approve_pairing` | invoke | `{ value: { id?, name?, pin } }` | `PairingPopupState` |
| 3 | `cancelPairing(id)` | `side-lantern-pairing:cancelPairing` | `pairing_cancel_pairing` | invoke | `{ id: string }` | `PairingPopupState` |
| 4 | `dismiss()` | `side-lantern-pairing:dismiss` | `pairing_dismiss` | invoke | none | `{ dismissed: true }` |
| 5 | `onState(callback)` | `side-lantern-pairing:state` | event `side-lantern-pairing:state` | event | `(popupState) => void` | returns synchronous `unlisten()` |

### 3.3 Event Unlisten Contract
`desktop/renderer/app.js` and `desktop/renderer/pairing-popup.js` expect `onState`, `onUpdateState`, and `onOpenPairingPrompt` to return a synchronous cleanup function `unlisten()`. Because Tauri v2 `plugin:event|listen` resolves its `eventId` asynchronously, `tauri-bridge.js` tracks `disposed` state, invokes `plugin:event|unlisten` immediately once `eventId` arrives if already disposed, and calls `internals.unregisterCallback` when available.

### 3.4 CSP Hardening
Both `desktop/renderer/index.html` and `desktop/renderer/pairing-popup.html` add `connect-src 'self' ipc: http://ipc.localhost` so Tauri IPC works on both macOS WKWebView (`ipc:`) and Windows WebView2 (`http://ipc.localhost`), while keeping external network requests strictly blocked (`default-src 'none'` on `index.html`, `default-src 'self'` on `pairing-popup.html`, `base-uri 'none'`, `form-action 'none'`).

## 4. Single-Source i18n Contract

- **Canonical source:** `desktop/renderer/i18n-strings.json` — flat JSON object mapping each message key (593 keys) to a 2-element tuple `[english, zhCN]`.
- **Rust backend:** `desktop/src-tauri/src/i18n.rs` embeds the JSON directly at compile time via `include_str!("../../renderer/i18n-strings.json")` and exposes `normalize_language`, `translate`, and `translate_with` (placeholder `{name}` replacement matching JS behavior).
- **JS renderer / Electron Node CJS / `vm` tests:** `desktop/renderer/i18n.js` retains the inline `messages` object synchronized with `i18n-strings.json` (zero `fetch()`, zero `require()` dependency inside `vm.createContext({ document, window })`, zero CSP loosening).
- **Parity guarantee:** `desktop/test/tauri-bridge.test.cjs` asserts exact key-set and tuple equality between `desktop/renderer/i18n-strings.json` and `desktop/renderer/i18n.js` (mirroring the repo's `website/releases.json` + `website/releases.js` convention).

## 5. Platform Architecture

### 5.1 macOS (`MACOSX_DEPLOYMENT_TARGET=15.0`)
- **Bundle identifier:** `com.sidelantern.desktop` (preserved for TCC permissions, user data path, and Keychain/preferences continuity).
- **Activation policy:**
  - Starts as `ActivationPolicy::Accessory` when launched with `--tray` (no Dock icon, no auto-opened main window).
  - Switches to `ActivationPolicy::Regular` when opening/showing the main window.
  - Returns to `ActivationPolicy::Accessory` when the main window is closed/destroyed and the tray owns the app lifetime.
- **Tray-owned minimize-destroy-recreate lifecycle:** Minimizing or closing the main window destroys the WebView window to release WKWebView memory while keeping the tray icon, host controller, and isolated helpers running; reopening recreates the main window and rehydrates state from `get_state`.
- **TCC permissions FFI:** Direct CoreGraphics / ApplicationServices / AVFoundation checks (`CGPreflightScreenCaptureAccess`, `AXIsProcessTrustedWithOptions`, etc.) replace Electron's `systemPreferences`.
- **Native `startAppDrag`:** Replaces Electron `webContents.startDrag` with AppKit `NSDraggingSession` carrying the resolved `.app` bundle URL and app icon into System Settings permission lists.
- **Tighter entitlements (no JIT / no unsigned executable memory):** Remove `com.apple.security.cs.allow-jit` and `com.apple.security.cs.allow-unsigned-executable-memory` from the Tauri main app entitlements plist (WKWebView runs in its own system XPC process). Retain `com.apple.security.device.audio-input`, `com.apple.security.network.client`, and `com.apple.security.network.server`.
- **Secret storage:** Read and write existing `sl-local-v1:` UTF-8 prefixed secrets directly (no Chromium OSCrypt dependency).

### 5.2 Windows (`x64`)
- **WebView2 Evergreen check in NSIS:** `desktop/installer/SideLantern.nsi` checks the WebView2 Evergreen Runtime registry key (`{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}` in HKLM/HKCU 32-bit/64-bit views) during Phase 2.3 and launches the official bootstrapper/guidance if absent.
- **Secret migration (`ROTATE_SECRET`):** When upgrading from Electron `safeStorage` (`OSCrypt`) to Tauri v2, undecryptable legacy secret blobs return `ROTATE_SECRET`, triggering the existing secret-rotation path to generate fresh management credentials without losing paired clients or streaming apps (zero Chromium OSCrypt code).
- **Named pipe preservation:** Continue communicating with `SideLanternService.exe` over `\\.\pipe\SideLantern.Host.v1` using the identical framing and greeting/session validation protocol.
- **Installer & helper preservation:** Reuse `desktop/installer/build.ps1`, `SideLantern.nsi`, `SetupSupport.exe`, `SideLanternService.exe`, `ProbeVirtualDisplay.exe`, ViGEmBus, and MttVDD checks. Only swap the Electron payload (`electron.exe`, `.pak`, `.dll`, `resources/app`) for the Tauri executable and embedded frontend payload in Phase 2.3.

### 5.3 Isolated Helper Processes
- `side-lantern-easytier` (Rust, `panic = "abort"`) and `side-lantern-tsnet` (Go) remain standalone child processes managed over their existing stdio/control protocols.
- `Sunshine` engine and `sidelantern-player` remain standalone processes managed identically to Electron.
- `desktop/native/easytier/Cargo.toml` is NOT modified or linked into `desktop/src-tauri/Cargo.toml`.

## 6. Phased Milestones & Verification Gates

| Phase | Scope | Exit Gate |
| --- | --- | --- |
| **2.0 (This PR)** | Spec, `i18n-strings.json` + parity check, `tauri-bridge.js`, CSP update, standalone `desktop/src-tauri/` crate scaffold (`cargo test` + stubbed 66-endpoint registry, tray lifecycle, i18n loader, minimal capabilities). | `MACOSX_DEPLOYMENT_TARGET=15.0 cargo test` passes; `cd desktop && npm test` passes 100% (including new `tauri-bridge.test.cjs`); Electron unchanged. |
| **2.1** | Rust backend core modules: config/preferences/client-store, `sl-local-v1:` + `ROTATE_SECRET` secret handling, diagnostics log, Sunshine API client, GameStream client, mDNS LAN discovery, helper supervisors (`easytier`, `tsnet`, `player`), macOS `ActivationPolicy` + `startAppDrag` + TCC FFI, Windows named pipe client (`\\.\pipe\SideLantern.Host.v1`). | Rust unit/integration tests pass; Tauri dev app reaches parity with Electron on main window and pairing popup smoke tests. |
| **2.2** | Updater (`update_*`), clipboard sync, virtual display/mic wrappers, single-instance handoff (`--tray`, `--export-profile`, `--import-profile`), power monitor suspend/resume/unlock recovery, quit guard with active-stream confirmation. | Full macOS + Windows smoke parity (`macos-smoke.sh` / `windows-smoke.ps1` adapted for Tauri), Electron still present as fallback. |
| **2.3** | Cutover: update `desktop/installer/macos/build.sh` (drop Electron, drop JIT entitlements, keep Phase 1A/1B guards) and `desktop/installer/build.ps1` + `SideLantern.nsi` (add WebView2 Evergreen check, swap payload to Tauri binary), verify `< 100 MiB` unpacked `.app`, remove Electron dependencies after release sign-off. | Signed macOS `.dmg` with unpacked `.app < 100 MiB`; signed Windows setup tested for clean install and Electron->Tauri in-place upgrade (`ROTATE_SECRET` preserves paired clients & apps). |
