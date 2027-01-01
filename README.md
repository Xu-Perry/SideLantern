# SideLantern

English | [简体中文](README.zh-CN.md) | [Website & Downloads](https://sidelantern.com/)

Open-source remote desktop, game streaming, and wireless secondary display software for **Windows**, **macOS**, **Steam Deck / Linux**, **iOS / iPadOS**, and **Android / Android TV**.

SideLantern builds on [Sunshine](https://github.com/LizardByte/Sunshine) and [Moonlight](https://moonlight-stream.org), and remains compatible with standard Moonlight clients. It exists to package the pieces people usually install and wire up separately: a single Windows/macOS app that acts as both host and client, a portable Steam Deck / Linux client with Big-Picture gamepad mode, bundled virtual display setup, optional built-in Tailscale and EasyTier, cross-platform mic forwarding, clipboard sync, file transfer, and updated mobile trackpad gestures.

## Supported Platforms

| Platform | Role | Distribution | Highlights |
| --- | --- | --- | --- |
| **Windows (x64)** | Host + Client | Installer (`.exe`) | Built-in SideLanternVDD virtual display & SideLanternHID virtual gamepad, D3D11VA HDR10 decode, file transfer server |
| **macOS (Apple Silicon, 15.0+)** | Host + Client | Notarized `.dmg` | Native `CGVirtualDisplay` (HiDPI / Virtual Only), VideoToolbox AV1/HDR10 decode |
| **Steam Deck / Linux (`x86_64`)** | Client-only | Portable AppImage (`.zip`) | Zero-install, Big-Picture gamepad UI, VA-API hardware decode, built-in Tailscale & EasyTier |
| **iOS / iPadOS (15.0+)** | Client-only | TestFlight / unsigned `.ipa` | Velocity trackpad gestures, 3-mode switcher, built-in Tailscale & EasyTier |
| **Android / Android TV (5.0+)** | Client-only | Signed `.apk` | Single APK for phone, tablet & Leanback TV, built-in Tailscale & EasyTier |

## Downloads

Pre-built installers are hosted at [sidelantern.com](https://sidelantern.com/) (Cloudflare R2) and mirrored on [GitHub Releases](https://github.com/Xu-Perry/SideLantern/releases) with SHA-256 checksums. iOS / iPadOS builds are available via [TestFlight](https://testflight.apple.com/join/xTmRE2n1) or as an unsigned IPA.

---

## Features

- **Dual-role desktop app (Windows & macOS)**: One installer runs both the Sunshine-based host engine and a lightweight C++ **SDL3** player (`sidelantern-player`, no Qt). Supports VideoToolbox (including M3/M4 AV1) and D3D11VA hardware decoding, native 10-bit `P010` HDR10, custom even resolutions, separate **LAN vs. Remote** bitrates, and a 6-line live HUD (`Ctrl+Alt+Shift+S`).
- **Steam Deck / Linux handheld & desktop client (`x86_64` AppImage)**: Client-only portable AppImage bundling the Tauri v2 control plane, native **SDL3** player with VA-API + EGL DMA-BUF hardware decode, built-in Tailscale/EasyTier, and Big-Picture gamepad mode. Extract the `.zip` in Desktop Mode to run with zero install, or add it to Steam Game Mode via right-click "Add to Steam" / `./add-to-steam.sh --register-steam`.
- **Virtual displays**:
  - **Windows**: Built-in **SideLanternVDD** dynamic virtual display driver (installed automatically by default) with on-demand per-client virtual displays and dynamic resolution, refresh rate, and HDR matching.
  - **macOS**: Native **`CGVirtualDisplay`** support for Wireless Display and Virtual Only modes (mirrors windows and Spaces onto the virtual display and dims the built-in MacBook backlight to 0, with brightness recovery after sleep or a crash), plus native Retina HiDPI scaling.
  - **Per-device virtual displays**: Each Wireless Display client gets its own dynamically created virtual display matched to its screen resolution and aspect ratio, with independent encoding and independent mid-stream resolution switching; displays are removed automatically on disconnect.
- **Built-in Windows virtual gamepad driver (`SideLanternHID`)**:
  - **Pure user-mode architecture**: Clean-room open-source **UMDF 2 + Microsoft inbox VHF** virtual gamepad driver bundled and installed automatically by default with the Windows installer (no custom third-party kernel driver required, signed with the official code-signing certificate).
  - **Opt-in switch with ViGEmBus fallback**: Legacy `ViGEmBus` remains an optional installer component and default fallback. Enable **Host Settings → Use next-gen virtual gamepad driver** to switch to `SideLanternHID` (automatically falls back to `ViGEmBus` if unavailable).
  - **Multi-controller emulation modes**: When `SideLanternHID` is enabled, **Host Settings → Virtual gamepad emulation** lets you choose **Auto (Match client controller)**, **Xbox (One / Series)**, **DualShock 4 (PS4)**, **DualSense (PS5)**, or **Switch Pro**, with standard rumble, gyro/accelerometer motion controls, PlayStation touchpad, lightbar LED, and battery reporting. (For games whose native DualSense mode requires USB Audio Haptics for vibration, switching emulation mode to **DualShock 4** keeps PlayStation layout, gyro, and touchpad while restoring standard rumble.)
- **Mobile trackpad & Android TV (iOS / iPadOS & Android)**: Velocity-based pointer acceleration, configurable pointer speed, long-press and double-tap drag, 2-finger horizontal and vertical scroll with inertia and pinch zoom, and 3-/4-finger gestures following macOS host preferences. The same Android APK also adapts to Android TV (Leanback banner, D-pad focus, and quick sidebar).
- **Cross-platform mic forwarding**: On-demand capture activates only while a host app is recording and releases afterward, preserving Bluetooth A2DP stereo audio on AirPods and other headphones. Useful for voice chat, meetings, or dictating to AI coding tools remotely. Uses Opus 48 kHz with AEC and auto-ducking over the existing mTLS tunnel (no extra ports). Host side uses a notarized input-only CoreAudio virtual mic on macOS and reuses `Steam Streaming Microphone` on Windows.
- **Clipboard sync & file transfer**: Bidirectional text clipboard sync (with a host-side toggle) across platforms, plus mobile-to-Windows directory browsing and bidirectional file transfer over certificate-pinned HTTPS using paired device certificates.
- **Optional built-in Tailscale & EasyTier**: Embedded userspace Tailscale (`UDP 41642–41649`, deterministic port hashed per hostname) and EasyTier (bring your own node) on desktop and mobile, with no system VPN daemon required. LAN discovery and external VPNs continue to work normally.
- **Wake & lock-screen streaming**: Wakes sleeping displays on launch and streams the Windows or macOS lock screen directly so you can unlock from the client keyboard.
- **Moonlight & Sunshine coexistence**: Works with standard Moonlight clients. Host settings include a custom host base port so SideLantern can coexist with an existing upstream Sunshine installation.
- **Diagnostics & localization**: Redacted rotating logs (`desktop`, `player`, `tsnet`, `sunshine`) viewable and exportable in-app, English and Simplified Chinese UI, and light/dark themes.

---

## Multi-Device & Multi-Virtual-Display Combinations

SideLantern supports multiple paired devices streaming from one host at the same time. The concurrency matrix below covers every supported combination:

| Combination | Concurrent behavior |
| --- | --- |
| **Wireless Display + Wireless Display** | Each device gets its own dynamically created virtual display matched to its screen resolution and aspect ratio, with independent encoding and independent mid-stream resolution switching. Streams do not interfere with each other, and each virtual display is removed automatically on disconnect. |
| **Wireless Display + Primary** | Coexist cleanly: one device streams an independent virtual display while another device streams or uses the host physical primary display. |
| **Primary + Primary — shared screen** | Multiple devices share the host physical primary screen together with a single capture, independent encoders, and separate 1P/2P virtual gamepads for local co-op (for example, *It Takes Two*). When another device connects, it gets a 3-choice prompt: **Join together** / **Switch to Wireless Display** / **Take over**. |
| **Virtual Only + Virtual Only — shared screen** | Symmetric to Primary + Primary: keeps the host physical screen dimmed/off while multiple devices share the virtual display together, with the same 3-choice prompt. |
| **Virtual Only + Wireless Display** | Coexist in either connect/disconnect order: the host physical primary stays dimmed for Virtual Only viewer(s) while additional devices get independent Wireless Displays. Disconnecting Virtual Only restores the host physical screen without interrupting sibling Wireless Displays. |
| **Primary ↔ Virtual Only — sole physical conflict** | Cannot run simultaneously because Virtual Only turns off/dims the host physical primary screen. The second device is automatically guided to switch to a Wireless Display instead. |

**Virtual display backends**: Windows uses the built-in **SideLanternVDD** dynamic virtual display driver; macOS uses native **`CGVirtualDisplay`**.

**Display modes & mobile entry**: On mobile (iOS / iPadOS & Android), the device detail page uses a single **Enter Desktop** entry with a top-right 3-mode switcher — **Wireless Display**, **Virtual Only**, or **Primary**. The selected mode is remembered per host, and Quick Launch apps follow the selected mode.

---

## Recommended Streaming Settings

Recommended baseline settings per client platform for the best balance of visual clarity, frame smoothness, and input latency:

| Client Platform | Video Codec | Frame Pacing | Frame Rate & Hardware Tips |
| --- | --- | --- | --- |
| **macOS (Apple Silicon)** | **LAN**: HEVC<br>**WAN (low bitrate)**: AV1 (M3+) / HEVC (M1/M2) | **Not needed** (direct low-latency zero-copy pipeline; VSync off by default) | Match display refresh rate (`120Hz` → `120fps`, `60Hz` → `60fps`); M1/M2 lack AV1 hardware decode. |
| **Windows (Desktop client)** | **LAN**: HEVC<br>**WAN (low bitrate)**: AV1 (RTX 30+ / RX 6000+ / Intel 11th Gen+) / HEVC (others) | **Not needed** (direct low-latency zero-copy pipeline; VSync off by default, DWM/VRR) | Match display refresh rate; **G-Sync / FreeSync** recommended. |
| **Steam Deck (Linux)** | **LAN**: HEVC<br>**WAN**: HEVC | **Not needed** (VA-API zero-copy + Gamescope pacing) | **OLED `90fps` / LCD `60fps`**; avoid AV1 (Steam Deck AMD Van Gogh lacks AV1 hardware decode). |
| **iOS / iPadOS** | **LAN**: HEVC<br>**WAN (low bitrate)**: AV1 (iPhone 15 Pro+ / M3+ iPad) / HEVC (M1/M2 and older) | **Prefer Smoothness** (1-frame jitter buffer, ~8 ms at 120Hz, eliminates cursor micro-stutter; only consider **Prefer Lowest Latency** when running 60fps on 120Hz for competitive play) | Match display refresh rate (`120fps` on ProMotion / `60fps`); M1/M2 iPads lack AV1 hardware decode. |
| **Android Phone / Tablet** | **LAN**: HEVC (or Auto)<br>**WAN (low bitrate)**: AV1 (Snapdragon 8 Gen 2+ / Dimensity 9000+) / HEVC (others) | **Balanced with FPS limit** (best for gaming / matching screen Hz) or **Prefer Lowest Latency** (desktop mouse work / competitive FPS / lower stream FPS on high-Hz screen); avoid **Prefer Smoothness** (adds 2–3 frames of latency) | Match screen refresh rate (`60` / `90` / `120fps`). |
| **Android TV / Smart TV** | **LAN**: HEVC (or Auto)<br>**WAN**: HEVC | **Balanced with FPS limit** (or **Balanced**) | Enable **TV Game Mode**; avoid AV1 (most TV chips cap AV1 hardware decode at `4K60`, while HEVC reaches `120fps` with lower latency). |

**Quick rules:**

- **LAN**: Default to **HEVC** across all platforms — virtually identical image quality at high bitrates, broadest `120fps` hardware decode support, and lower decode latency.
- **WAN low bitrate (< 25 Mbps)**: Use **AV1** only when the client supports hardware AV1 decode at your target FPS; otherwise use **HEVC**.
- **Frame pacing**: **Desktop & Steam Deck** need no tuning; **iOS / iPadOS** should use **Prefer Smoothness**; **Android** should use **Balanced with FPS limit** when matching screen Hz, and **Prefer Lowest Latency** for desktop mouse work or lower stream FPS on high-Hz displays.

---

## Current Status & Limitations

- **macOS requirements**: Requires Apple Silicon (`arm64`) and **macOS 15.0+**. Intel Macs are not supported.
- **macOS host remote gamepads**: Keyboard and mouse forwarding work out of the box once Accessibility permission is granted. Because Apple restricts virtual HID device creation (`IOHIDUserDevice`), remote gamepad input is not bundled on macOS hosts. If you need gamepad input when streaming games from a macOS host, optionally install LizardByte's separately distributed, paid-license [VirtualHIDBroker](https://github.com/LizardByte/libvirtualhid/releases/latest), grant it Accessibility / Device Control permission in System Settings, activate its license via `VirtualHIDControl.app`, and restart the SideLantern host. Windows hosts support virtual gamepads natively via the built-in open-source **SideLanternHID** driver (with `ViGEmBus` as fallback) without VirtualHIDBroker.
- **Windows `SideLanternHID` scope**: Standard rumble, gyro/accelerometer motion, PlayStation touchpad, lightbar LED, and Xbox / DS4 / DualSense / Switch Pro emulation are supported today. DualSense adaptive triggers and Xbox impulse triggers are planned for a follow-up phase, and DualSense USB Audio Haptics is not emulated (use **DualShock 4** or **Xbox** emulation mode if a game relies on USB audio haptics for rumble).
- **File transfer scope**: Currently works between **iOS / Android clients and a Windows host** only. macOS host and desktop client file transfer is not implemented yet.
- **Windows virtual mic**: Reuses `Steam Streaming Microphone`, so Steam must be installed on the Windows host for mic forwarding.
- **iOS distribution**: Distributed through TestFlight (plus an unsigned IPA), not the App Store yet.

---

## Monorepo Structure

| Path | Component | Description |
| --- | --- | --- |
| `src/`, `CMakeLists.txt` | **Host Engine** | Native Windows (x64, SideLanternVDD virtual display & SideLanternHID virtual gamepad) and macOS (ScreenCaptureKit, VideoToolbox, CGVirtualDisplay virtual display) streaming host engine. |
| `drivers/windows-vdd/` | **Windows Virtual Display Driver** | Built-in **SideLanternVDD** UMDF 2 / IddCx dynamic virtual display driver for per-client Wireless Display and Virtual Only modes. |
| `drivers/windows-hid/` | **Windows Virtual Gamepad Driver** | Clean-room open-source **SideLanternHID** UMDF 2 + Microsoft inbox VHF virtual gamepad driver supporting Xbox, DualShock 4, DualSense, and Switch Pro emulation. |
| `desktop/` | **Desktop App** | Electron control plane managing dual-role Host + Client workflows, LAN mDNS discovery, pairing, displays, permissions, and diagnostic logs. |
| `player/` | **Desktop Native Player** | Lightweight C++ **SDL3** client (`sidelantern-player`) with VideoToolbox / D3D11VA hardware decode, native 10-bit `P010` HDR10, custom resolution, and 6-line live HUD (`Ctrl+Alt+Shift+S`). |
| `desktop/native/tsnet/` | **Desktop Embedded Tailscale** | Bidirectional userspace Go `tsnet` helper (`UDP 41642–41649` deterministic per-host port, 4 MiB netstack UDP buffers, inbound 6-port forwarding + outbound loopback proxy). |
| `desktop/native/tsnet-mobile/` | **Mobile Embedded Tailscale** | Shared Go `gomobile` library built into `TsnetMobile.xcframework` (iOS) and `tsnet-mobile.aar` (Android). |
| `clients/ios/` | **iOS / iPadOS Client** | Moonlight-based iOS/iPadOS client (`Moonlight.xcodeproj`), auto-fetching `TsnetMobile.xcframework` on first build. |
| `clients/android/` | **Android Client** | Moonlight-based Android client (Gradle), auto-fetching `tsnet-mobile.aar` at build time. |
| `docs/superpowers/specs/` | **Architecture & Specs** | Cross-platform protocol, state-machine, and feature specifications. |

---

## Public-Network Tailscale P2P (Direct) Requirements & Limitations

Embedded Tailscale allows remote streaming across the public Internet without exposing Sunshine's management or streaming ports directly. Getting a low-latency **P2P (`DIRECT`)** connection (instead of falling back to a Tailscale **DERP relay**) depends on the following network conditions and upload bandwidth limits:

### 1. NAT Traversal & Direct (`DIRECT`) Conditions

- **At least one side must not be behind a strict Symmetric NAT** and must allow outbound UDP. If **both** sides are behind strict Symmetric NAT or UDP-blocking corporate firewalls (for example, a restricted office Wi-Fi plus cellular CGNAT), Tailscale falls back to a **DERP relay**, which raises latency and limits throughput (typically only usable at **5–15 Mbps**).
- **Recommended host router setup**:
  - Enable **UPnP / NAT-PMP** on the host's home router, **or** configure a manual UDP port forward to the host machine for **`UDP 41642–41649`**.
  - SideLantern's desktop `side-lantern-tsnet` avoids official Tailscale's port `41641` and selects a deterministic port in **`UDP 41642–41649`** hashed from the machine hostname (falling back to the next free port in that range if occupied). Forwarding this small range on the host router significantly improves P2P `DIRECT` success rates from cellular (4G/5G) and restrictive office networks.
  - Prefer **Full Cone NAT (NAT1)** on the home router if configurable.
- **Firewall rules**:
  - The Windows installer creates an inbound allow rule (`SideLantern-Tsnet-In-UDP`) for `side-lantern-tsnet.exe` on **`UDP 41642–41649`**. If you use third-party antivirus/firewalls or an enterprise firewall, allow `UDP 41642–41649` accordingly.
  - For local LAN host discovery, the Windows installer creates `SideLantern-Desktop-In-UDP-5353` for `SideLantern.exe` (`UDP 5353`) on Domain/Private profiles from the local subnet only, plus an explicit Public-profile block rule so Windows does not show a first-launch firewall alert while keeping LAN discovery disabled on untrusted Public networks.
- **Account, warmup & link status badges**:
  - Both host and client must be signed into the same Tailnet (or permitted via Tailscale ACLs). New connections may briefly start over DERP and upgrade to `DIRECT` within a few seconds once hole punching completes.
  - The desktop UI shows live link status badges (**`Direct (IPv6)`**, **`Direct (IPv4)`**, or **`DERP Relay`**) so you can see whether the stream punched through over IPv6, IPv4, or fell back to DERP.

### 2. Public IPv6 P2P Direct (Without Public IPv4)

- **Public IPv4 is not required for P2P `DIRECT`**. Most modern home broadband and 4G/5G cellular networks assign native **public IPv6 unicast** addresses to each device without symmetric NAT.
- Even when **IPv4 is behind carrier-grade NAT (CGNAT)** on both ends, enabling IPv6 on the home router/ISP (and keeping the router's IPv6 firewall permissive for outbound/stateful UDP hole punching or `UDP 41642–41649`) often achieves **`Direct (IPv6)`** P2P between host and client.
- Corporate or campus networks that provide IPv6 or NAT66 egress can usually establish **`Direct (IPv6)`** P2P to a phone's native 4G/5G public IPv6 endpoint without touching IPv4 NAT, provided outbound UDP is allowed (symmetric NAT66 paired with a strict inbound-blocking cellular IPv6 firewall may still fall back to DERP).
- **How to verify**: Check the Tailscale summary card or remote device badge in the desktop app. Once connected over IPv6, it shows **`Direct (IPv6)`** (and `tsnet.log` records `mode=direct family=ipv6`).

### 3. Broadband Upload Bandwidth & Bitrate Ceiling

- **The bottleneck is the host's public upload bandwidth**, not its download bandwidth and not the client's download speed.
- Sunshine video streaming adds roughly **20% FEC (Forward Error Correction)** plus **WireGuard / UDP / IP encapsulation overhead** (~25% total wire overhead above the configured video bitrate). Setting `80 Mbps` pushes roughly `100 Mbps` of physical upload traffic.
- Exceeding the host ISP's upload cap triggers ISP/router token-bucket policing (often in 100 ms windows), causing simultaneous video and audio packet drops and IDR freeze loops even when ping RTT is very low (e.g., 5 ms).
- **Recommended Remote (Tailscale) Bitrate ≈ Host measured upload speed × 70%**:
  - Host upload **30 Mbps** → set **18–22 Mbps**
  - Host upload **50 Mbps** → set **30–35 Mbps**
  - Host upload **100 Mbps** → set **65–75 Mbps**
  - **DERP relay fallback** → **5–15 Mbps**
- **Tip**: Set **LAN bitrate** and **Remote (Tailscale) bitrate** separately under **Client settings**; SideLantern applies the matching bitrate per route. Using **AV1** or **HEVC** hardware encoding gives much better clarity than H.264 under 30–40 Mbps public upload limits.

---

## Building from Source

Clone with submodules (required for host, player, iOS, and Android builds):

```bash
git clone --recursive https://github.com/Xu-Perry/SideLantern.git
```

- **Desktop app & player development**: See [desktop/README.md](desktop/README.md).
- **Windows installer**: See [desktop/installer/README.md](desktop/installer/README.md).
- **macOS app & DMG**: See [desktop/installer/macos/README.md](desktop/installer/macos/README.md).
- **iOS / iPadOS client**: Open `clients/ios/Moonlight.xcodeproj` in Xcode (see [clients/ios/README.md](clients/ios/README.md); `TsnetMobile.xcframework` is fetched automatically on build).
- **Android client**: Open `clients/android/` in Android Studio or run `cd clients/android && ./gradlew assembleNonRootDebug` (see [clients/android/README.md](clients/android/README.md)).
- **Mobile `tsnet` library**: Built from `desktop/native/tsnet-mobile/` via `./build.sh [ios|android|all]`; prebuilt archives are published under [GitHub Releases](https://github.com/Xu-Perry/SideLantern/releases).

> By default, SideLantern uses the same streaming ports as upstream Sunshine (`47984–48010`). To coexist with an existing Sunshine instance on the same machine, set a custom host base port in **Host Settings** (for example `48989`), or stop the existing Sunshine service first.

---

## Contributing

Pull requests, bug reports, fixes, documentation, localization, and cross-platform testing are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md) ([简体中文](CONTRIBUTING.zh-CN.md)) for the monorepo layout, module build/test commands, compatibility guidelines, and pull request conventions.

---

## Upstream & License

Derived from [LizardByte/Sunshine](https://github.com/LizardByte/Sunshine), [moonlight-stream/moonlight-ios](https://github.com/moonlight-stream/moonlight-ios), and [moonlight-stream/moonlight-android](https://github.com/moonlight-stream/moonlight-android), licensed under the **GNU General Public License v3.0**. See [LICENSE](LICENSE).

Windows virtual display driver components derive in part from [SudoMaker/SudoVDA](https://github.com/SudoMaker/SudoVDA) and [Microsoft's Windows Indirect Display Driver sample](https://github.com/microsoft/Windows-driver-samples/tree/master/video/IndirectDisplay); see [drivers/windows-vdd/NOTICE.txt](drivers/windows-vdd/NOTICE.txt) and [drivers/windows-vdd/LICENSE.txt](drivers/windows-vdd/LICENSE.txt).

The Windows virtual gamepad driver (**SideLanternHID**) in [drivers/windows-hid/](drivers/windows-hid/) is a clean-room UMDF 2 + Microsoft inbox VHF implementation licensed under **GPL-3.0-or-later**.
