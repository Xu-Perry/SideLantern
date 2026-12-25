# Cross-Platform In-App Updater Spec

Date: 2026-12-25
Branch: `Xu-Perry/feat-in-app-updater-spec-metadata`
Status: Phase 1 (Spec & Metadata Contract)

## 1. Goals & Non-Goals

Provide a zero-backend, lightweight in-app updater shared across SideLantern clients and desktop apps, driven by a single versioned metadata file hosted with the official website.

### Goals

- **Single source of truth**: `website/releases.json` drives both the website download page (`website/releases.js` generated via `scripts/sync-website-releases.mjs`) and in-app update checks so they never drift.
- **Independent per-platform releases**: Desktop (`macos-arm64`, `windows-x64`) and mobile (`android-apk`, `ios-testflight`) carry their own `version`, `tag`, `publishedAt`, and release notes (for example, desktop on `v0.0.5-rc.7` while mobile is on `v0.0.5-rc.8`).
- **Strict verification**: HTTPS-only metadata and downloads, redirect-chain host/path allowlisting, bounded metadata size, and streaming SHA-256 verification before handing off to an installer.
- **Non-disruptive UX**: Silent throttled checks, version ignore, manual check override, plain user-facing `zh`/`en` notes, and hard guards against interrupting active streams.

### Non-Goals

- No backend update server, telemetry, or differential binary patching.
- No silent in-place replacement of the running macOS `.app` bundle (avoids TCC permission invalidation and running helper-process breakage).
- No in-place APK self-update on Android `root` or `.debug` builds.

## 2. Single-Source Metadata (`website/releases.json`)

Hosted at `https://sidelantern.com/releases.json` (primary) and optionally mirrored to `https://dl.sidelantern.com/releases.json` (fallback; Cloudflare R2 WAF already permits `/releases.json`).

### 2.1 Top-Level Schema

```json
{
  "schemaVersion": 1,
  "updatedAt": "2026-12-25T03:23:25Z",
  "latestTag": "v0.0.5-rc.8",
  "releaseDate": "2026-12-25",
  "repoUrl": "https://github.com/Xu-Perry/SideLantern",
  "checksumsUrl": "https://dl.sidelantern.com/v0.0.5-rc.8/SHA256SUMS.txt",
  "platforms": {
    "macos-arm64": { "...": "..." },
    "windows-x64": { "...": "..." },
    "ios-testflight": { "...": "..." },
    "android-apk": { "...": "..." }
  }
}
```

| Field | Type | Rules |
| --- | --- | --- |
| `schemaVersion` | integer | Must be `1`. Clients ignore responses with unknown future major schema versions. |
| `updatedAt` | string | ISO-8601 UTC timestamp of the most recent metadata update. |
| `latestTag` | string | Most recent published Git tag (e.g. `"v0.0.5-rc.8"`), used for website header/links. |
| `releaseDate` | string | `YYYY-MM-DD` display date for the website download section. |
| `repoUrl` | string | Official repository URL (`https://github.com/Xu-Perry/SideLantern`). |
| `checksumsUrl` | string | HTTPS allowlisted `SHA256SUMS.txt` URL for `latestTag`. |
| `platforms` | object | Map containing `macos-arm64`, `windows-x64`, `android-apk`, and `ios-testflight`. |

### 2.2 Per-Platform Fields

#### Common Fields (All Platforms)

| Field | Type | Rules |
| --- | --- | --- |
| `version` | string | SemVer without leading `v` (e.g. `"0.0.5-rc.7"`, `"0.0.5-rc.8"`, `"0.0.5"`). |
| `channel` | string | `"prerelease"` or `"stable"`. |
| `tag` | string | GitHub Release tag (e.g. `"v0.0.5-rc.7"`). |
| `publishedAt` | string | ISO-8601 UTC publication timestamp from GitHub Release. |
| `notes` | object | `{ "zh": string[], "en": string[] }`. Non-empty arrays of plain, user-facing bullet lines (no internal jargon or commit hashes). |
| `website` | object | Display strings consumed exclusively by `scripts/sync-website-releases.mjs` to generate `website/releases.js` deterministically (`key`, `name`, `badgeZh`, `badgeEn`, `requirementZh`, `requirementEn`, `size`, `noteZh`, `noteEn`, plus iOS `filename`, `secondaryLabelZh`, `secondaryLabelEn`). |

#### Binary Platforms (`macos-arm64`, `windows-x64`, `android-apk`)

| Field | Type | Rules |
| --- | --- | --- |
| `filename` | string | Safe basename only (no `/`, `\`, or `..`). |
| `url` | string | Primary download URL: `https://dl.sidelantern.com/<tag>/<filename>`. |
| `fallbackUrl` | string | Fallback URL: `https://github.com/Xu-Perry/SideLantern/releases/download/<tag>/<filename>`. |
| `sha256` | string | 64 lowercase hexadecimal characters matching `SHA256SUMS.txt` and GitHub asset digest. |
| `sizeBytes` | integer | Exact positive byte count of the artifact. |
| `minOs` | string | Minimum OS version for desktop platforms (`"15.0"` for macOS, `"10.0.19041"` for Windows). |
| `minSdk` | integer | Android only: minimum Android API level (currently `21`). |
| `versionCode` | integer | Android only: monotonic positive integer matching `defaultConfig.versionCode` (currently `329`). |

#### iOS Platform (`ios-testflight`)

| Field | Type | Rules |
| --- | --- | --- |
| `version` | string | `MARKETING_VERSION` / `CFBundleShortVersionString` (currently `"0.0.5"`). |
| `displayVersion` | string | User-facing release version matching the tag (currently `"0.0.5-rc.8"`). |
| `buildNumber` | integer | Monotonic positive integer matching `CURRENT_PROJECT_VERSION` / `CFBundleVersion` (currently `11`). |
| `minOs` | string | Minimum iOS/iPadOS version (`"15.0"`). |
| `testflightUrl` | string | Public TestFlight invite link (`https://testflight.apple.com/join/...`). |
| `unsignedIpaUrl` | string | Primary unsigned IPA URL on `dl.sidelantern.com`. |
| `unsignedIpaFallbackUrl` | string | Fallback unsigned IPA URL on GitHub Releases. |
| `unsignedIpaSha256` | string | 64 lowercase hex SHA-256 digest of the unsigned IPA. |
| `unsignedIpaSizeBytes` | integer | Exact positive byte count of the unsigned IPA. |

### 2.3 Website Generator (`scripts/sync-website-releases.mjs`)

- Zero external npm dependencies (plain Node ESM).
- Validates `website/releases.json`:
  - Schema version (`1`), ISO-8601 UTC timestamps, valid calendar `releaseDate`, exact `repoUrl`, and `checksumsUrl` matching `/<latestTag>/SHA256SUMS.txt`.
  - Exact supported `platforms` keys only (`macos-arm64`, `windows-x64`, `ios-testflight`, `android-apk`); unknown keys are rejected.
  - `tag === "v" + version` for binary platforms and `tag === "v" + displayVersion` for `ios-testflight`, with `channel` matching whether that version carries a prerelease suffix (`-` -> `"prerelease"`, otherwise `"stable"`).
  - Allowlisted HTTPS URLs with exact `/<tag>/<filename>` paths (no trailing slash, no extra segments, no `..`), including strict `.ipa` filename matching across `unsignedIpaUrl` and `unsignedIpaFallbackUrl`.
  - Single-segment alphanumeric TestFlight invite links (`https://testflight.apple.com/join/<alnum>`).
  - Lowercase 64-hex SHA-256 digests, positive integers, non-empty `zh`/`en` notes, and website display metadata.
- Deterministically generates `website/releases.js` preserving 100% compatibility with `window.SIDELANTERN_RELEASE` consumed by `website/app.js` and `website/index.html`:
  - `platforms["macos-arm64"]` -> `platforms.macos`
  - `platforms["windows-x64"]` -> `platforms.windows`
  - `platforms["ios-testflight"]` -> `platforms.ios`
  - `platforms["android-apk"]` -> `platforms.android`
- Supports `--check` mode, which exits non-zero if `website/releases.json` fails validation or `website/releases.js` differs from the generated output. Unknown CLI flags exit non-zero with usage instructions instead of writing files.

### 2.4 HTTP Caching & CORS (`website/_headers`)

```text
/releases.json
  Cache-Control: public, max-age=300
  Content-Type: application/json; charset=utf-8
  Access-Control-Allow-Origin: *
```

A 5-minute CDN cache balances freshness after releases with minimal origin load.

## 3. Version Comparison & Channel Rules

### 3.1 SemVer & `-rc.N` Comparison (Desktop & Display Fallback)

1. Strip an optional leading `v`/`V` and ignore any `+build` suffix.
2. Parse `major.minor.patch` as non-negative integers and optional `-prerelease` dot-separated identifiers.
3. Compare `major`, `minor`, and `patch` numerically.
4. Prerelease precedence (standard SemVer 2.0.0):
   - A release **without** prerelease identifiers is always newer than one **with** prerelease identifiers (`0.0.5 > 0.0.5-rc.99`).
   - Compare prerelease identifiers left-to-right:
     - Numeric identifiers compare numerically (`0.0.5-rc.10 > 0.0.5-rc.9`).
     - Non-numeric identifiers compare lexicographically by ASCII order.
     - Numeric identifiers have lower precedence than non-numeric identifiers.
     - If all shared identifiers match, the longer prerelease array is newer.

### 3.2 Channel Policy

- For desktop and Android builds, the current channel is derived from the running app's version string (contains `-` prerelease tag -> `"prerelease"`, otherwise `"stable"`):
  - **Prerelease builds (`-rc`)**: track both `"prerelease"` and `"stable"` candidates (whichever is strictly newer).
  - **Stable builds**: track `"stable"` candidates only (unless a future user opt-in preference is added).
- This `-rc` channel filter does **not** apply to iOS TestFlight checks (see Section 3.4), because App Store Connect / Xcode `CFBundleShortVersionString` omits the `-rc.N` suffix.

### 3.3 Android Version & Build Guards

- Primary comparison: `remote.versionCode > BuildConfig.VERSION_CODE` (integer), gated by the channel policy above.
- Skip in-place APK download/install when:
  - `BuildConfig.ROOT_BUILD` is `true` (`productFlavors.root`, `applicationId "com.sidelantern.root"`), or
  - `BuildConfig.APPLICATION_ID.endsWith(".debug")` (`buildTypes.debug`, `applicationIdSuffix ".debug"`).
  In these builds, surface update availability with an informational notice or external link to `https://sidelantern.com/#download` rather than attempting an APK signature-mismatch install.

### 3.4 iOS Lightweight Check (Optional)

- iOS `CFBundleShortVersionString` is `"0.0.5"` (no `-rc.N` suffix). Accordingly, iOS TestFlight update checks **must not** filter out `prerelease` entries based on `-rc.` in `CFBundleShortVersionString`.
- Instead, compare `remote.buildNumber > Int(CFBundleVersion)` and accept both `"prerelease"` and `"stable"` TestFlight entries (using `displayVersion` when presenting the version label).
- Prompt the user to open `remote.testflightUrl` in TestFlight; never attempt in-app binary installation.
- **tvOS** skips the TestFlight URL prompt.

## 4. Security & Download Verification

### 4.1 Metadata Fetching

- Primary URL: `https://sidelantern.com/releases.json`
- Optional fallback URL: `https://dl.sidelantern.com/releases.json`
- HTTPS only; reject redirects to non-HTTPS or non-allowlisted hosts.
- Enforce metadata response size limit: **`<= 256 KiB` (`262144` bytes)**; abort and discard immediately if exceeded.
- Timeout: `10s` connect/read timeout per endpoint.
- Validate `schemaVersion === 1` and all fields for the current platform before displaying any prompt or starting a download.

### 4.2 Download URL & Redirect-Chain Allowlist

The initial URL **and every HTTP redirect target** must satisfy all of the following:

- Scheme is strictly `https:`.
- No embedded userinfo (`username:password@`) and no non-default port.
- Host and path match one of:
  - `dl.sidelantern.com` with pathname starting with `/v` (or exact `/releases.json` when fetching fallback metadata)
  - `github.com` with pathname starting with `/Xu-Perry/SideLantern/releases/download/`
  - `objects.githubusercontent.com`
  - `release-assets.githubusercontent.com`
- No path traversal segments (`..`).

If `url` fails due to network/HTTP error, clients may retry once with `fallbackUrl` (subject to the same allowlist). Redirects must be validated per hop (`redirect: 'manual'` or custom interceptor/network authenticator) — never blindly follow arbitrary 3xx `Location` headers.

### 4.3 Integrity, Size & Cancellation

- Stream downloads directly to a temporary `.part` file inside the platform updates directory.
- Track received byte count during streaming; abort and delete the `.part` file immediately if received bytes exceed `remote.sizeBytes` or if final byte count differs from `remote.sizeBytes`.
- Compute SHA-256 incrementally while streaming (or immediately over the completed `.part` file before finalizing).
- Compare lowercase hex digest against `remote.sha256` using constant-time or exact equality after strict regex validation:
  - **Mismatch**: delete `.part` file immediately, never launch or rename it, show a clear verification-failure error with **Retry** and **Open Official Download Page** (`https://sidelantern.com/#download`).
  - **Match**: atomically rename `.part` to the target `<filename>`.
- Enforce an idle/stall timeout (e.g. `30s` with no bytes received) and support immediate user cancellation via `AbortController` (Desktop) / `Call.cancel()` (Android), removing the `.part` file on cancel.

## 5. Desktop Implementation Design (`desktop/`, macOS & Windows)

Verified against current `master` (`desktop/package.json` version `0.0.5-rc.7`).

### 5.1 Main-Process Architecture

- Implement `desktop/lib/update-manager.cjs` running exclusively in the Electron main process.
- Use Electron's `net.fetch` (add `net` to the `require('electron')` destructuring in `desktop/main.cjs`) so metadata and artifact downloads inherit OS proxy settings.
- Renderer CSP in `desktop/renderer/index.html` remains strictly network-free (`default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; base-uri 'none'; form-action 'none'`).
- Running in the main process ensures checks and active downloads survive window minimize-to-tray (`view.on('minimize', () => view.close())`).
- Disable actual installer launch / update nagging when `!app.isPackaged` (or expose a safe read-only check state in dev/smoke runs).

### 5.2 Persistent State

- Store updater state in a dedicated `<userData>/update-state.json` file (for example: `lastCheckedAt`, `ignoredVersion`).
- Do **not** add updater fields into `preferences.json` / `desktop/lib/preferences.cjs`, whose `validatePreferences` whitelist rejects unknown shapes and is tightly coupled to settings IPC.

### 5.3 Active Stream Guard

Before quitting to run an installer or showing an intrusive update prompt, check **both**:

1. **Inbound host sessions**: `getActiveHostSessionCount` / `quitGuard` in `desktop/lib/quit-guard.cjs` (`host.getState().sessions` / `host.refresh()`).
2. **Outbound player session**: `isPlayerActive()` in `desktop/main.cjs` (`player.getState().phase === 'connecting' || player.getState().phase === 'streaming'`).

Never show a modal update dialog while either side is active; keep the update passive (settings badge / status line) until streams end.

### 5.4 Platform Install Flows

- **Windows (`win32`)**:
  - Save verified installer to `%LOCALAPPDATA%\SideLantern\updates\<filename>` (matches `app.getPath('userData')` configured in `desktop/main.cjs` when `installed && process.platform === 'win32'`).
  - Launch the NSIS installer with `shell.openPath(installerPath)` — **never** bare `child_process.spawn`, because `desktop/installer/SideLantern.nsi` declares `RequestExecutionLevel admin` and `spawn` fails with `EACCES` / elevation error without UAC shell execution.
  - Trigger graceful app shutdown via `requestQuit` so the installer can upgrade in place and relaunch SideLantern using `SetupSupport.exe launch-app` on completion.
- **macOS (`darwin`)**:
  - Save verified notarized `.dmg` to `<userData>/updates/<filename>`.
  - Open it via `shell.openPath(dmgPath)` to mount in Finder.
  - Display a clear in-app instruction dialog ("Drag SideLantern to Applications to replace the old version, then reopen it") with a one-click **Quit SideLantern** button.
  - **Never** overwrite the running `.app` bundle in place (preserves macOS TCC permissions and avoids corrupting running helper processes: `sunshine`, `side-lantern-tsnet`, `side-lantern-easytier`, `sidelantern-player`).

### 5.5 Packaging & Startup Cleanup

- `desktop/installer/build.ps1` line 154 copies `main.cjs`, `preload.cjs`, `pairing-popup-preload.cjs`, `package.json`, `lib/`, and `assets/` recursively, and line 159 lists `renderer/` files explicitly (`index.html`, `styles.css`, `i18n.js`, `app.js`, `pairing-popup.html`, `pairing-popup.css`, `pairing-popup.js`, `chevron-light.svg`, `chevron-dark.svg`). Any new renderer JS/CSS file added in Phase 2 **must** be added to that array in `desktop/installer/build.ps1`.
- On app startup, prune stale `.part` files and previously downloaded installers under `<userData>/updates/` (e.g. versions `<= app.getVersion()` or files older than 7 days).

## 6. Android & Android TV Implementation Design (`clients/android/`)

Verified against current `master` (`minSdk 21`, `targetSdk 36`, `versionCode 329`, `versionName "0.0.5-rc.8"`).

### 6.1 Networking & Storage

- Use a dedicated proxy-aware `OkHttpClient` (system proxy enabled, redirect validation via OkHttp `Interceptor` with `followRedirects(false)` or manual hop loop checking the allowlist on every redirect).
- Do **not** reuse `NvHTTP`'s `OkHttpClient` instances (`clients/android/app/src/main/java/com/limelight/nvstream/http/NvHTTP.java`), which explicitly force `.proxy(Proxy.NO_PROXY)`.
- Store downloaded APKs under `files/SideLanternTransfers/updates/` so they fall cleanly under the existing `SideLanternFileProvider` root (`files/SideLanternTransfers/`).
- Prune stale `.apk` and `.part` files inside `files/SideLanternTransfers/updates/` on startup.

### 6.2 Provider, Manifest & Backup Exclusions

- `clients/android/app/src/main/java/com/limelight/files/SideLanternFileProvider.java`: in `getType(Uri)`, explicitly return `"application/vnd.android.package-archive"` for `.apk` files (matching the existing `.log` special case) so stripped Android TV ROMs always resolve the installer MIME type.
- `clients/android/app/src/main/AndroidManifest.xml`: add `<uses-permission android:name="android.permission.REQUEST_INSTALL_PACKAGES" />`.
- Backup exclusions (next to existing `SideLanternTransfers/diagnostics` entries):
  - `clients/android/app/src/main/res/xml/backup_rules.xml`: add `<exclude domain="file" path="SideLanternTransfers/updates"/>`.
  - `clients/android/app/src/main/res/xml/backup_rules_s.xml`: add `<exclude domain="file" path="SideLanternTransfers/updates"/>` in **both** `<cloud-backup>` and `<device-transfer>`.

### 6.3 Permission & Install Flow

- On API 26+ (`Build.VERSION_CODES.O`), check `getPackageManager().canRequestPackageInstalls()`:
  - If `false`, explain why permission is needed and open `new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + getPackageName()))`.
  - Wrap `startActivity` in `try/catch (ActivityNotFoundException | SecurityException)` with a clear fallback instruction (many Android TV boxes omit this Settings screen).
- Once permitted (or on API 21–25), build an `Intent(Intent.ACTION_VIEW)` with:
  - Data URI from `SideLanternFileProvider.getUriForFile(context, apkFile)`
  - Type `"application/vnd.android.package-archive"`
  - Flags `Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK`
  - Wrap `startActivity` in `try/catch` and fall back to a clear error/browser link if no package installer handles the intent.

### 6.4 Lifecycle & TV UX

- Trigger the silent automatic check from `PcView` cold start (4s delay, 24h throttle, ignore-version respected).
- Never check, download prompt, or open dialogs while `Game` streaming activity is active.
- Present update prompts and progress dialogs with `AlertDialog` styled and focus-managed via `TvFocusHelper` (matching `PcView.java`) so D-pad navigation works cleanly on Android TV.
- Add a manual **Check for Updates** entry in `AppSettingsActivity` that bypasses both the 24h throttle and `ignoredVersion`.

## 7. UX, Platform Placements & Anti-Nagging Rules

### 7.1 Owner-Confirmed UI Placements

- **Desktop (macOS / Windows)**: Settings **About & Updates** card, plus a dismissible lightweight top banner and Settings sidebar badge on silent discovery.
- **Android / Android TV**: Top-right `[⋯]` overflow menu and About dialog **Check for Updates** entry, plus a silent startup prompt on `PcView` (never in `Game`; dialogs use `AlertDialog` + `TvFocusHelper`).
- **iOS / iPadOS**: Top-right `[⋯]` menu and About dialog **Check for Updates** entry, plus a silent startup prompt on the host list opening `testflightUrl` (tvOS skips the TestFlight URL prompt).

### 7.2 Anti-Nagging & Feedback Rules

- **Cold-start delay**: run automatic check `4s` after startup so launch remains fast.
- **24-hour throttle**: skip automatic checks when `now - lastCheckedAt < 24 * 60 * 60 * 1000`.
- **Ignore version**: if the user selects "Ignore this version", persist `ignoredVersion` and suppress automatic prompts for that exact version (a newer version automatically clears suppression).
- **Manual check override**: clicking "Check for Updates" in Settings/About ignores both the 24h throttle and `ignoredVersion`, always reporting either an available update, "You're up to date", or a clear error.
- **Progress & cancel**: show live download progress (percent, downloaded / total MB) and a working **Cancel** button.
- **Plain release notes**: show concise localized `notes.zh` or `notes.en` bullets written for end users.
- **Error recovery**: on network timeout, size mismatch, or SHA-256 failure, offer **Retry** and **Open Download Page** (`https://sidelantern.com/#download`).

## 8. Release Workflow Integration

For every SideLantern release (desktop-only, mobile-only, or full):

1. Update only the released platform entries inside `website/releases.json` (plus top-level `updatedAt`, `latestTag`, `releaseDate`, and `checksumsUrl` when `latestTag` advances).
2. Populate exact `sha256` (lowercase 64 hex) and `sizeBytes` from `SHA256SUMS.txt` and GitHub Release asset metadata.
3. Fill plain user-facing `notes.zh` and `notes.en` arrays.
4. Run `node scripts/sync-website-releases.mjs` and commit both `website/releases.json` and `website/releases.js` (bump `./releases.js?v=` in `website/index.html` whenever `website/releases.js` changes).
5. Run `node scripts/sync-website-releases.mjs --check` to verify schema validity and sync parity.
6. Optionally mirror `website/releases.json` to Cloudflare R2 (`https://dl.sidelantern.com/releases.json`) as the fallback metadata endpoint.

## 9. Phased Delivery Plan

- **Phase 1 (this change)**: Spec (`docs/superpowers/specs/2026-12-25-in-app-updater.md`), `website/releases.json`, `scripts/sync-website-releases.mjs`, `website/_headers`, and Node unit tests.
- **Phase 2**: Desktop updater (`desktop/lib/update-manager.cjs`, IPC wiring, `update-state.json`, Settings/About UI, `build.ps1` registration, tests).
- **Phase 3**: Android & Android TV updater (proxy-aware `OkHttpClient`, `SideLanternFileProvider` `.apk` MIME, manifest & backup exclusions, `PcView`/`AppSettingsActivity` UI with `TvFocusHelper`, tests).
- **Phase 4 (optional)**: iOS TestFlight update check and prompt.
