# Item 190: Windows Cold-Boot Pre-Login Streaming

**Status:** Approved architecture / PR implementation
**Date:** 2026-12-28
**Platform scope:** Windows x64 (macOS & unpackaged dev builds unchanged)

## 1. Goal

Allow a Windows PC running SideLantern to come online automatically after a cold boot and stream the Windows login/lock screen (LogonUI / Winlogon Secure Desktop) **without** configuring Windows auto-login or saving the user's password — matching the experience of locking/sleeping after login.

## 2. Architecture Decisions

1. **Option A — Machine-level state in `C:\ProgramData\SideLantern`:**
   - All host engine config/identity/pairing state (`host\config\`), overlay state (`tailscale\`, `easytier\`), and service policy (`service-config.json`) live under `C:\ProgramData\SideLantern` (resolved via `Environment.SpecialFolder.CommonApplicationData`).
   - Client-only UI state (`client\`, `client-state.json`, `preferences.json`, `logs\desktop.log`) and **per-user DPAPI `host\management.dpapi`** remain in `%LOCALAPPDATA%\SideLantern`.
   - `sunshine.exe` never reads `management.dpapi`; it only reads `sl-management.json` (`{ username, salt, password }`). `SideLanternService` never needs the plaintext management password and never uses `CRYPTPROTECT_LOCAL_MACHINE`.
2. **Product default — unified Windows startup (`preLoginEnabled` + `launchAtLogin`):**
   - `preLoginEnabled` defaults to `true` whenever `allowRemoteControl == true` in `service-config.json`.
   - Windows unifies `preLoginEnabled` and `launchAtLogin` under a single toggle in **App Settings (应用设置)**: **「开机自启」 / "Launch at startup"** (no separate pre-login row in Host Settings).
   - Toggling `set_launch_at_login(enabled)` on packaged Windows atomically coordinates `SideLanternService` `host.set_policy({ preLoginEnabled })`, `preferences.json` (`launchAtLogin` + `preLoginEnabled`), and `HKCU\SOFTWARE\Microsoft\Windows\CurrentVersion\Run\SideLantern`, rolling back prior state if either step fails. On startup `attach()`, `launchAtLogin` and `HKCU\Run` are reconciled against the authoritative service `policy.preLoginEnabled` (best-effort for the registry sync so startup never fails).
   - macOS keeps its existing **「登录 macOS 时启动」 / "Launch at macOS sign-in"** label and hint unchanged.
   - When `preLoginEnabled == false`, the service does not auto-start host or overlays at cold boot; it behaves on-demand only while the owner's desktop app is attached.
3. **Service startup type — `start= auto` with network dependencies:**
   - Registered as `LocalSystem` with `start= auto` (not `delayed-auto`, avoiding Windows' ~2-minute delay) and `depend= RpcSs/Tcpip/NDIS/AFD`.
   - Uses bounded internal retry/backoff waiting for active console session (`WTSGetActiveConsoleSessionId() != 0xFFFFFFFF`), network, and GPU readiness.
   - Configured with bounded SCM failure recovery (`sc.exe failure`).
   - `OnStart` dispatches startup work to a background thread so SCM marks the service running immediately; `OnStop` calls `RequestAdditionalTime(25000)` and stops `tsnet`, `easytier`, and `host` in parallel.
4. **Optional `preventSleep` toggle (default `false`, Windows + macOS):**
   - **App Settings (应用设置)** toggle placed directly below the startup toggle: **「防止系统自动睡眠（仅息屏）」 / "Prevent automatic sleep (display may still sleep)"**.
   - **Windows:** When `allowRemoteControl == true` (and host is eligible to run, including pre-login) AND `preventSleep == true`, `SideLanternService` holds `PowerRequestSystemRequired` via Win32 `PowerCreateRequest` / `PowerSetRequest` (never `PowerRequestDisplayRequired`, so displays still turn off). Released immediately when disabled or on `OnStop()`.
   - **macOS:** Manages `/usr/bin/caffeinate -i -w <self_pid>` (idle system sleep only; display may still sleep; auto-exits if SideLantern crashes).
5. **Deferred follow-ups (tracked separately):**
   - `SendSAS` (`Ctrl+Alt+Del`) support — deferred unless FUXI cold-boot testing shows `libvirtualhid` cannot unlock a policy-enforced SAS lock screen.
   - Least-privilege Session 0 service account for `tsnet` / `easytier` — deferred to a follow-up hardening PR.

## 3. Directory Layout & ACL Invariants

```text
C:\ProgramData\SideLantern\                D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)
  service-config.json                      Canonical machine-level host policy
  host\
    config\                                Passed via SIDELANTERN_ENGINE_CONFIG_DIR
      sunshine.conf
      sunshine_state.json
      apps.json
      sl-management.json
      sunshine.log
      credentials\
        cakey.pem
        cacert.pem
    logs\
      engine-console.log
  tailscale\
    config.json                            { enabled, listenPort }
    tailscaled.state                       Node key material (protected by SY/BA DACL)
    certs\...
  easytier\
    config.json                            { enabled, networkName, networkSecret, customPeers, listenPort }
    instance_id
  logs\                                    D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FR;;;<ownerSid>)
    service.log
    tsnet.log
    easytier.log
```

`ProtectedDataPath` enforces on every create/verify:
- Fixed local NTFS volume outside `%WINDIR%`.
- No reparse points (junctions, symlinks, mount points) on any segment from drive root to target.
- Owner must be `Administrators`, `SYSTEM`, or `TrustedInstaller`.
- No non-admin/non-SYSTEM write, delete, `WRITE_DAC`, `WRITE_OWNER`, or generic-write ACEs.
- Existing directories are hardened via an open no-follow handle (`FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT`) + `SetSecurityInfo` (matching `ProtectedInstallPath.cs`).

## 4. Persistent Control Pipe (`\\.\pipe\SideLantern.Control.v1`)

- Security: `PIPE_REJECT_REMOTE_CLIENTS`, `FILE_FLAG_FIRST_PIPE_INSTANCE`, `maxInstances = 1`, DACL allowing only `SYSTEM`, `Administrators`, and the registered `OwnerSid`.
- Peer validation on every connect: kernel `GetNamedPipeClientProcessId`, `GetNamedPipeClientSessionId != 0`, `QueryFullProcessImageName == <InstallDir>\SideLantern.exe`, process token user SID `== OwnerSid`.
- Framing: newline-delimited JSON (NDJSON), bounded to 256 KB per command line on the server.
- Sequential reconnects: disconnecting `SideLantern.exe` **never** stops `SideLanternService`, `sunshine.exe`, `side-lantern-tsnet.exe`, or `side-lantern-easytier.exe` (when `preLoginEnabled == true`). On disconnect, the service sends `clear_target` to both overlay helpers to tear down ephemeral outbound `127.0.0.1:0` forwarders and wipe any in-flight `riKeyHex`.
- Methods: `attach`, `host.set_policy`, `host.set_management_creds`, `host.start`, `host.stop`, `host.restart`, `overlay.set_enabled`, `overlay.set_listen_port`, `overlay.login`, `overlay.logout`, `easytier.set_config`, `easytier.regenerate`, `overlay.refresh_peers`, `overlay.probe_host`, `overlay.warmup`, `overlay.wait_direct`, `overlay.select_target`, `overlay.set_target_rtsp_key`, `overlay.clear_target`, `logs.tail`.
- Events: `snapshot`, `host.state`, `policy`, `tailscale.event`, `easytier.event`.

## 5. Session 0 / Session 1 Lifecycle

- **Session 1 (`sunshine.exe`):**
  - Launched only when `allowRemoteControl == true` AND (`preLoginEnabled == true` OR owner desktop is attached).
  - Uses duplicated `LocalSystem` primary token with `TokenSessionId = WTSGetActiveConsoleSessionId()`.
  - Never requires `WTSQueryUserToken()` (works before any user logs in).
  - Sets `SIDELANTERN_ENGINE_CONFIG_DIR = C:\ProgramData\SideLantern\host\config` and removes `ProgramData` (preserving NVIDIA `nvprefs` opt-out).
  - Runs `SyncFirewallRules(port)` before launching.
  - Restarts **only** when `WTS_CONSOLE_CONNECT` reports a new active console session ID differing from the running engine's session ID. Lock, unlock, logoff, and console/remote disconnect do **not** tear down the host.
- **Session 0 (`side-lantern-tsnet.exe`, `side-lantern-easytier.exe`):**
  - Launched only when enabled (`tailscale.enabled == true`, or `easytier.enabled == true && customPeers.Count > 0`) AND (`preLoginEnabled == true` OR owner desktop is attached).
  - Supervised via anonymous stdin/stdout/stderr pipes and per-child kill-on-close job objects with bounded restart backoff.
  - `stateDir`, `hostname`, `basePort`, `hostingEnabled`, and `disableUpnp` are strictly injected by `SideLanternService`.
  - OAuth `auth_url` events are forwarded over the pipe to Tauri; the service never launches browsers from Session 0.

## 6. Upgrade Migration from `v0.0.6-rc.3`

During elevated `SetupSupport.exe install`:
1. Resolve `OwnerSid` profile path via `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList\<OwnerSid>\ProfileImagePath` (safe even under UAC over-the-shoulder admin elevation).
2. Create and verify `C:\ProgramData\SideLantern` via `ProtectedDataPath`.
3. If `service-config.json` does not exist yet, perform an idempotent, reparse-safe migration from `<Profile>\AppData\Local\SideLantern`:
   - Open every source file/directory with `FILE_FLAG_OPEN_REPARSE_POINT` and reject reparse points.
   - Strict allowlist of filenames and bounded file sizes.
   - Sanitize `sunshine.conf` directives against an allowlist (dropping unknown/path-override keys and validating strict dotted-quad IPv4 / colon IPv6 `bind_address`).
   - Sanitize `apps.json` by stripping all executable command fields (`cmd`, `prep-cmd`, `detached`, `working-dir`, `output`, `env`, `elevated`, `auto-detach`) so user-writable profiles cannot inject `LocalSystem` commands, while always ensuring a safe Desktop entry.
   - Copy `sunshine_state.json`, `sl-management.json`, `credentials\{cakey.pem,cacert.pem}`, `tailscale\{config.json,tailscaled.state,certs\*}`, `easytier\{config.json,instance_id}` using single-read pinned handles verified with `GetFinalPathNameByHandleW`.
   - Initialize `service-config.json` with `allowRemoteControl` (from `client-state.json`, defaulting to `true` when `sunshine_state.json` exists), `preLoginEnabled: true`, `hostPort`, `remoteOnlyMode`, `remoteOnlyPreviousBindAddress`.
4. Leave original `%LOCALAPPDATA%\SideLantern` files intact as backup so `management.dpapi`, client identity, saved hosts, and rollback remain valid with **zero re-pairing** and **zero Tailscale re-login**.
5. Normal uninstall preserves `C:\ProgramData\SideLantern` so reinstall retains pairings and overlay identity.

## 7. Security Threat Model

- **Binary hijacking:** All executed binaries are hardcoded under `ProtectedInstallPath.Verify(InstallDirectory)`; IPC never accepts paths or arbitrary flags.
- **Symlink / config injection LPE:** `C:\ProgramData\SideLantern` is writable only by `SYSTEM`/`Administrators`. Migration validates no reparse points via open handles and sanitizes `sunshine.conf`.
- **Credential/secret handling:** `management.dpapi` stays per-user DPAPI; `sl-management.json` holds only salted reversed-SHA256 hash; logs never print `riKeyHex`, `networkSecret`, or password hashes.
- **URL opening:** Service never calls `ShellExecute`; Tauri validates `auth_url` against `https://*.tailscale.com`.
- **IPC spoofing:** Kernel peer PID, image path, interactive session (`!= 0`), and owner SID checks on every connection.

## 8. FUXI Cold-Boot Acceptance Checklist

1. Upgrade from `v0.0.6-rc.3`: zero re-pairing, zero Tailscale re-login, EasyTier config intact, `management.dpapi` works after login.
2. Cold boot with no user logged in: within 30–60s, `SideLanternService`, `sunshine.exe` (Session 1, `LocalSystem`), and enabled `tsnet`/`easytier` (Session 0) are running.
3. Connect pre-login over LAN, Tailscale, and EasyTier; stream Winlogon/lock screen (physical monitor and headless `SideLanternVDD`).
4. Verify mouse click/drag and keyboard PIN/password unlock via `libvirtualhid` on LogonUI (note whether `Ctrl+Alt+Del` SAS policy requires follow-up `SendSAS`).
5. Unlock Windows: Session 1 stream continues cleanly without tunnel drop; launching `SideLantern.exe` attaches and displays live host, overlay peers, pairings, and logs.
6. Dual-role coexistence: use Windows as client to stream from a Mac over Tailscale/EasyTier while hosting; exit tray app and verify outbound forwarders clear while host/tunnels stay online.
7. Sign out and test Fast User Switching: login screen remains reachable; session ID change respawns `sunshine.exe` without dropping `tsnet`/`easytier`.
8. Disable toggles (`allowRemoteControl`, `preLoginEnabled`, `tailscale.enabled`, `easytier.enabled`) and reboot: verify disabled components stay stopped.
9. Verify `icacls C:\ProgramData\SideLantern` blocks writes from standard users; verify upgrade/uninstall clean stop and state preservation.
