---
name: worker-dev-conventions
description: SideLantern development workflow, git/PR hygiene, build/cache rules, per-module verification commands, end-to-end testing rules, and hard platform invariants for implementation workers.
---

# SideLantern Worker Dev Conventions

Follow root [AGENTS.md](../../../AGENTS.md) for Sunshine C++ formatting, Doxygen comments, GoogleTest conventions (`tests/tests_common.h`, include groups), and PR attribution. This skill adds SideLantern's repo-wide workflow and platform rules.

## Git & PR Hygiene

- Commit author MUST be `Xu-Perry <xuanyue.pan@icloud.com>` (e.g. `git commit --author="Xu-Perry <xuanyue.pan@icloud.com>"`).
- Write concise commit messages (short imperative subject; no sprawling essays).
- Never merge your own PR; leave it open for Blind CR and CI.
- Run `git diff --check origin/master...HEAD` before pushing to catch whitespace errors and conflict markers.
- When opening a PR, follow the template/attribution rules in `AGENTS.md`.

## Build & Cache Discipline

- CMake: always pass `-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache`.
- Submodules in a worktree: pass `--reference ~/dev/side-lantern` when running `git submodule update --init`.
- Keep the working tree clean: never leave `npm`, `cargo`, test, or build artifacts as untracked files in `git status`.

## Per-Module Local Verification Commands

Run the verification matching every module you touch:

- **Host / Sunshine C++ (`src/`, `tests/`)**: build and run `test_sunshine`, add Doxygen comments for new/changed APIs, and run `uv run --locked lb-update-clang-format`.
- **SDL3 Player (`player/`)**: build `sidelantern-player` and run `test_sidelantern_player`.
- **Desktop JS / Contracts (`desktop/`)**: `cd desktop && npm test` (covers strict C# 5.0 syntax checks, EN/ZH i18n parity, and bridge/preload parity).
- **Desktop Tauri v2 Rust (`desktop/src-tauri/`)**: `cd desktop/src-tauri && cargo test`.
- **Go `tsnet` / `tsnet-mobile` (`desktop/native/tsnet`, `desktop/native/tsnet-mobile`)**: `go test -race ./...`.
- **Rust `easytier` (`desktop/native/easytier`, `desktop/native/easytier-mobile`)**: `cargo test`.
- **iOS (`clients/ios/`)**: daily UI/Preview verification via `/Users/bytedance/.local/bin/simrun --headless`. Use Xcode 27 `DeviceHub.app` only for full CoreData/HID edge-swipe tests. Do not cold-build tvOS on every round; verify tvOS once before marking the PR ready.
- **Android (`clients/android/`)**: `cd clients/android && ./gradlew testNonRootDebugUnitTest` (plus `assembleNonRootDebug` when build/packaging changes).
- **Website (`website/`)**: regenerate `website/releases.js` via `node scripts/sync-website-releases.mjs` (never hand-edit), bump `?v=` in `website/index.html` whenever `app.js` / `styles.css` / `releases.js` change, and maintain 100% EN/ZH i18n parity.

## Real End-to-End Test Rule

- For toggles or settings involving `config write -> process/service restart -> persistence/rollback`, tests MUST exercise the real call chain across `off -> on`, `on -> off`, and rollback on failure — never mock away the entire chain.

## Hard Platform Invariants

- **Moonlight compatibility**: preserve backward compatibility with upstream Moonlight clients.
- **Localization boundary**: Sunshine's own upstream locale files stay `en`-only per `AGENTS.md`; SideLantern's Desktop UI (`desktop/renderer/`), Android client (`clients/android/`), and `website/` MUST maintain 100% EN/ZH key parity.
- **Windows paths**: Desktop `userData` MUST stay `%LOCALAPPDATA%\SideLantern` (never `%APPDATA%`); protected host service data lives in `C:\ProgramData\SideLantern`.
- **Tauri v2 `.setup()`**: never call bare `tokio::spawn` or `tokio::task::spawn_blocking` inside synchronous Tauri `.setup()`; always use `tauri::async_runtime`.
- **Windows child processes**: every spawned helper (`sunshine`, `tsnet`, `easytier`, `sidelantern-player`) MUST set `CREATE_NO_WINDOW` (`0x0800_0000`).
- **iOS**: `IPHONEOS_DEPLOYMENT_TARGET` MUST remain explicit `15.0` (do not regress to `$(RECOMMENDED_IPHONEOS_DEPLOYMENT_TARGET)` on targets pinned to `15.0`); never break CoreData `Limelight.xcdatamodeld` schema compatibility; `HttpManager` MUST keep `connectionProxyDictionary = @{}` to bypass system proxies.
- **Networking (`tsnet`)**: pure-user-space `tsnet` / `tsnet-mobile` MUST call `netns.SetEnabled(false)` for Fake-IP / TUN VPN compatibility.
