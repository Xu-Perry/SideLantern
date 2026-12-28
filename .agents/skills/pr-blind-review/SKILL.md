---
name: pr-blind-review
description: Strict read-only code review discipline, blocking severity bar (P0/P1 vs P2/Nit), and module-specific high-risk security and compatibility checklists for SideLantern PRs.
---

# SideLantern PR Blind Review

Follow the `Code Review Rules` section in root [AGENTS.md](../../../AGENTS.md) alongside the SideLantern-specific rules below.

## Strict Read-Only Discipline

- Never modify tracked files during a review.
- Never leave untracked files behind (from builds, tests, scratch scripts, or editors).
- Verify `git status --short` is completely clean before delivering your review.

## Verdict, Severity & Scope

- Verdict MUST be exactly `APPROVE` or `REQUEST_CHANGES`.
- **ONLY P0 / P1 issues block merge (`REQUEST_CHANGES`)**: security vulnerabilities / LPE, data loss or corruption, crashes or deadlocks, real functional or backward-compatibility regressions, and Windows/macOS CI compile errors.
- Keep **P2 / Nit** observations clearly separated in their own non-blocking section.
- Maximum **2 review rounds** per PR; focus on concrete, actionable issues with triggering condition, impact, and practical fix.

## Module-Specific High-Risk Checklists

Inspect **only** the sections matching files changed in the PR:

### 1. Windows Service & Installer (`desktop/native/**/*.cs`, `desktop/installer/*`)

- **Strict C# 5.0 (`.NET Framework 4.x csc.exe /warn:4 /warnaserror+`)**:
  - Reject any C# 6+ syntax: `?.`, `$""` string interpolation, `nameof`, `out var`, expression-bodied members (`=>`), auto-property initializers.
  - Ensure `System.TimeoutException` vs `System.ServiceProcess.TimeoutException` is explicitly qualified where both namespaces are imported.
  - Zero unused variables, fields, or `using` directives (`/warnaserror+` fails the Windows build).
- **`LocalSystem` LPE & Config Hardening**:
  - Ownership laundering: `AssertExistingTreeTrusted` MUST run before any ACL rewrite or self-heal (`EnsureLayout` / `Verify`).
  - Reparse point / symlink / junction TOCTOU checks on user-writable paths before privileged file operations.
  - `apps.json` sanitization: command-execution fields (`cmd`, `prep-cmd`, `detached`, `working-dir`, `output`, `env`, `elevated`, `auto-detach`) MUST be stripped from apps, while top-level `"env": {}` is preserved.
  - `sunshine.conf` sanitization: check `AllowedSunshineKeys` completeness for new settings vs exclusion of dangerous keys (`global_prep_cmd`, `file_apps`, `credentials_file`).
  - `sl-management.json`: NEVER delete or blank it out in a way that leaves `config::sunshine.username` empty (which bypasses `/api/password` auth).
- **Privilege & Firewall Compatibility**:
  - Built-in Administrator (`RID -500`) and UAC-off (`EnableLUA=0`) environments must work without elevation loops or false failures.
  - Firewall rules must match SideLantern ownership metadata and clean up properly on uninstall/update.

### 2. Desktop Tauri v2 (`desktop/src-tauri/`, `desktop/renderer/`)

- Real bidirectional toggle & rollback paths (`off -> on`, `on -> off`, rollback on failure) with real tests (not mocked end-to-end).
- No stale session/process state left behind when host/sidecar restart fails.
- Inside synchronous Tauri `.setup()`, use `tauri::async_runtime` — NEVER bare `tokio::spawn` or `spawn_blocking`.
- Windows `userData` path remains `%LOCALAPPDATA%\SideLantern` (never `%APPDATA%`); spawned child processes set `CREATE_NO_WINDOW`.
- EN/ZH i18n key parity in renderer strings and Pine Green visual theme consistency.

### 3. C++ Host & SDL3 Player (`src/`, `player/`)

- Upstream Moonlight client backward compatibility preserved.
- Mutex lock ordering and shutdown teardown ordering (stop callbacks/hooks before blocking teardown to prevent deadlocks).
- Windows `SideLanternVDD` / macOS `CGVirtualDisplay` multi-display handling and screen-off / sleep recovery.
- VideoToolbox HEVC: `MaxKeyFrameInterval < 2048` (avoids POC wrap) and `kVTEncodeInfo_FrameDropped` handled non-fatally.
- Windows 11 24H2 HDR CCD display topology changes use `save_to_database = false` where temporary virtual/stream topology shouldn't pollute user monitor DB.
- Verify Sunshine test rules from `AGENTS.md`: `tests/tests_common.h` used instead of direct `<gtest/gtest.h>`, proper include grouping, Doxygen comments present.

### 4. iOS & Android (`clients/ios/`, `clients/android/`)

- **iOS**: explicit `IPHONEOS_DEPLOYMENT_TARGET = 15.0`; CoreData `Limelight.xcdatamodeld` schema untouched/compatible; do not use `keyboardLayoutGuide` in dynamic subviews on iOS 18 (use `SLKeyboardFrameTracker`); `AVAudioEngine` starts only after SDL2 audio init/settle; `HttpManager` disables system proxy (`connectionProxyDictionary = @{}`).
- **Android**: `testNonRootDebugUnitTest` passes/updated; EN/ZH i18n parity; Android TV D-pad focus navigation intact.

### 5. Website (`website/`)

- `website/releases.js` MUST NOT be hand-edited (must match `website/releases.json` via `node scripts/sync-website-releases.mjs`).
- `website/index.html` bumps `?v=` query parameters whenever `app.js`, `styles.css`, or `releases.js` change.
- 100% EN/ZH i18n key parity.
