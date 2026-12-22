# SideLantern Mobile Native-Feel Trackpad & Host Trackpad Preferences

- **Date**: 2026-12-22
- **Status**: Implementing
- **Scope**: Host Engine (`src/`, macOS / Windows / Linux), iOS / iPadOS Client (`clients/ios/`), Android Client (`clients/android/`).

---

## 1. Goals & Principles

1. **Native-feel mobile trackpad**: Replace rigid raw-delta touch tracking with a responsive, precision-tuned mobile trackpad supporting pointer acceleration, long-press and double-tap-hold dragging, high-resolution 2-finger vertical/horizontal scrolling with release inertia, pinch-to-zoom, 3-finger middle-click, and macOS/Windows system gestures.
2. **Host preference discovery without protocol breakage**: Advertise the host's live trackpad preferences (`HostTrackpadThreeFingerDrag` and `HostNaturalScroll`) via backward-compatible XML tags on `/serverinfo` so mobile clients default to matching the user's host ergonomics out of the box.
3. **Graceful macOS touch-mode behavior**: macOS hosts do not support native multi-touch digitization. SideLantern mobile clients automatically hide `Native Multi-Touch` in the in-stream sidebar for macOS hosts and fall back to **Trackpad** for the session without mutating the user's saved global touch preference.
4. **Zero regressions for stock Moonlight & older hosts**: Unknown `/serverinfo` XML tags are silently ignored by stock Moonlight clients, and SideLantern mobile clients apply deterministic defaults when connected to upstream Sunshine or older SideLantern hosts that omit the new tags.

---

## 2. Host `/serverinfo` Protocol Contract

### 2.1 XML Tags

`GET /serverinfo` (served over both HTTP and paired HTTPS in `src/nvhttp.cpp`) includes the following tags under `<root>` alongside the existing `<HostPlatform>` tag:

| XML Tag | Values | Description |
| --- | --- | --- |
| `<HostPlatform>` | `macos` \| `windows` \| `linux` | Existing canonical host operating system identifier. |
| `<HostTrackpadThreeFingerDrag>` | `1` \| `0` | `1` when the host has macOS Three Finger Drag enabled; `0` otherwise. |
| `<HostNaturalScroll>` | `1` \| `0` | `1` when the host has macOS Natural Scrolling enabled; `0` otherwise. |

Example `<root>` excerpt:

```xml
<root status_code="200">
  ...
  <HostPlatform>macos</HostPlatform>
  <HostTrackpadThreeFingerDrag>1</HostTrackpadThreeFingerDrag>
  <HostNaturalScroll>1</HostNaturalScroll>
</root>
```

### 2.2 Host Preference Resolution

#### macOS (`__APPLE__`)
Read dynamically on `/serverinfo` via CoreFoundation (`CFPreferencesAppSynchronize` + `CFPreferencesCopyAppValue`, accepting `CFBoolean` or non-zero `CFNumber`) so changes made in System Settings take effect without restarting the host:

- **`three_finger_drag`**: `true` if `TrackpadThreeFingerDrag` is truthy in **either**:
  - `com.apple.AppleMultitouchTrackpad` (built-in trackpad), **or**
  - `com.apple.driver.AppleBluetoothMultitouch.trackpad` (Magic Trackpad / Bluetooth trackpad).
  - Defaults to `false` when unset in both domains.
- **`natural_scroll`**: Read `com.apple.swipescrolldirection` from `kCFPreferencesAnyApplication` (`.GlobalPreferences`).
  - Defaults to `true` when unset (matching macOS's built-in default).

#### Windows & Linux (`!__APPLE__`)
- Always emits `<HostTrackpadThreeFingerDrag>0</HostTrackpadThreeFingerDrag>` and `<HostNaturalScroll>0</HostNaturalScroll>`.

### 2.3 Backward Compatibility & Missing-Tag Defaults

- **Stock Moonlight → SideLantern Host**: Stock Moonlight XML parsers ignore unrecognized tags in `/serverinfo` and continue functioning unchanged.
- **SideLantern Mobile Client → Upstream Sunshine / Older Host**:
  - Missing `<HostTrackpadThreeFingerDrag>` → treat as `false` (`0`, resolving `follow_host` to `system_gestures`).
  - Missing `<HostNaturalScroll>` → treat as `true` when `hostPlatform == "macos"`, and `false` otherwise.
  - Missing `<HostPlatform>` → treat as unknown (do not apply macOS-specific restrictions).

---

## 3. Mobile Touch Mode Rules for macOS Hosts

macOS does not expose a native multi-touch digitizer equivalent to Windows `PointerTouchInfo`. Mobile clients enforce the following rules whenever `hostPlatform == "macos"`:

1. **In-stream sidebar**: Hide the `Native Multi-Touch` option when `hostPlatform == "macos"`. Only compatible modes (e.g., Trackpad, Direct Touch / Relative Mouse modes) are presented in the active session sidebar.
2. **Automatic per-session fallback (non-destructive)**:
   - If the user's saved global touch mode is `Native Multi-Touch` and they connect to a macOS host, the client falls back to **Trackpad** mode for that session only.
   - The saved global preference MUST NOT be overwritten, so subsequent connections to Windows hosts continue using `Native Multi-Touch`.
   - On fallback, show a brief, non-blocking toast:
     - **Chinese (`zh`)**: `macOS 主机不支持原生多点触控，已自动切换为触控板模式`
     - **English (`en`)**: `Native Multi-Touch is not supported on macOS; switched to Trackpad mode.`
3. **Global Settings**:
   - Retain `Native Multi-Touch` as a selectable option in Global Settings.
   - Display a descriptive subtitle clarifying that `Native Multi-Touch` is Windows-only and automatically falls back to Trackpad on macOS hosts.

---

## 4. Mobile Trackpad Gesture Matrix

All gestures operate over standard Moonlight input packets (`LiSendMouseMoveEvent`, `LiSendMouseButtonEvent`, `LiSendHighResScrollEvent`, `LiSendHighResHScrollEvent`, `LiSendKeyboardEvent`) with zero custom host-side input packets required.

### 4.1 Pointer Acceleration Curve & Pointer Speed

- **Low-speed precision**: Slow micro-movements apply a dampened sub-linear gain (`< 1.0x`) so users can accurately target small UI elements, window edges, and text cursors on high-DPI desktops without jitter.
- **Fast-swipe boost**: High-velocity finger movements smoothly ramp through a super-linear boost curve so a single thumb or index-finger flick crosses a 2K/4K desktop cleanly.
- **Configurable pointer speed (`pointer_speed`)**: The user-configured multiplier (`0.5` .. `2.5`, step `0.1`, default `1.0`) is multiplied directly into the trackpad pointer delta scaling after velocity-adaptive acceleration and before sub-pixel fractional accumulation. It scales both single-finger cursor moves and drag movements (including long-press drag, double-tap-and-hold drag, and 3-finger drag) while keeping two-finger scroll speed and inertia unaffected.
- **Sub-pixel accumulation**: Fractional `dx`/`dy` remainders are accumulated across frames before rounding to `int16_t` relative mouse deltas, preventing slow drags from stalling at `0`. Remainders reset when the gesture ends or pointer direction reverses abruptly.

### 4.2 Complete Gesture Table

| Fingers | Gesture | Behavior | Wire Events |
| --- | --- | --- | --- |
| **1** | Move | Accelerated relative pointer movement | `LiSendMouseMoveEvent(dx, dy)` |
| **1** | Tap | Left click | `BUTTON_LEFT` press → release |
| **1** | Long-press & drag | Hold ~350 ms within a relaxed ~10 pt/dp deadzone → subtle haptic feedback → engage left-button drag until lift | `BUTTON_LEFT` press, relative move(s), `BUTTON_LEFT` release |
| **1** | Double-tap & hold | Second tap held down engages left-button drag until lift; quick second tap releases as standard double-click | `BUTTON_LEFT` press, relative move(s), `BUTTON_LEFT` release |
| **2** | Drag (vertical + horizontal) | High-resolution 2D scrolling respecting effective natural scroll setting, followed by smooth release inertia/momentum (immediately cancelled on next touch down) | `LiSendHighResScrollEvent(dy)` / `LiSendHighResHScrollEvent(dx)` (120 units = 1 wheel detent) |
| **2** | Tap | Right click | `BUTTON_RIGHT` press → release |
| **2** | Pinch in / out | Host-aware zoom | **macOS**: `Cmd + =` (zoom in) / `Cmd + -` (zoom out) at discrete scale steps with hysteresis<br>**Windows / Linux**: hold `Ctrl` + vertical scroll events, release `Ctrl` on gesture end |
| **3** | Tap | Middle click | `BUTTON_MIDDLE` press → release |
| **3** | Move (when effective 3-finger mode is `three_finger_drag`) | Left-button drag | `BUTTON_LEFT` press on start → accelerated relative move → `BUTTON_LEFT` release on lift/cancel |
| **3** | Swipe (when effective 3-finger mode is `system_gestures`) | Host system gestures (see §4.3) | Host-specific keyboard shortcut chord |
| **4** | Swipe (when effective 3-finger mode is `three_finger_drag`) | Host system gestures (see §4.3) | Host-specific keyboard shortcut chord |

### 4.3 System Gesture Key Bindings

Triggered by **3-finger swipes** when effective mode is `system_gestures`, or by **4-finger swipes** when effective mode is `three_finger_drag`:

| Swipe Direction | macOS Host (`hostPlatform == "macos"`) | Windows Host (`hostPlatform == "windows"`) |
| --- | --- | --- |
| **Left / Right** | Switch Space (`Ctrl + Left` / `Ctrl + Right`) | Switch Virtual Desktop (`Ctrl + Win + Left` / `Ctrl + Win + Right`) |
| **Up** | Mission Control (`Ctrl + Up`) | Task View (`Win + Tab`) |
| **Down** | App Exposé (`Ctrl + Down`) | Show Desktop (`Win + D`) |

*(Linux / unknown hosts default to the Windows shortcut bindings unless overridden in future work.)*

### 4.4 Wire Constants Reference

Moonlight protocol keycodes (Windows Virtual-Key codes) and mouse buttons used by trackpad gestures:

- Mouse buttons: `BUTTON_LEFT = 0x01`, `BUTTON_MIDDLE = 0x02`, `BUTTON_RIGHT = 0x03`.
- Keyboard modifiers & keys:
  - `VK_CONTROL = 0x11` (or `VK_LCONTROL = 0xA2`)
  - `VK_LWIN = 0x5B` (maps to `Cmd` on macOS hosts, `Win` on Windows hosts)
  - `VK_TAB = 0x09`
  - `VK_LEFT = 0x25`, `VK_UP = 0x26`, `VK_RIGHT = 0x27`, `VK_DOWN = 0x28`
  - `VK_D = 0x44`
  - `VK_OEM_PLUS = 0xBB` (`=`), `VK_OEM_MINUS = 0xBD` (`-`)

### 4.5 Scroll Polarity & Inertia Rules

- **Natural scroll (`true`)**: Content follows finger movement (dragging fingers upward reveals lower content; dragging fingers left reveals content to the right).
- **Traditional scroll (`false`)**: Viewport moves in the wheel direction (opposite of natural scroll).
- **Inertia / momentum**:
  - Starts on 2-finger lift when release velocity exceeds a minimum threshold.
  - Decays smoothly per display frame (`CADisplayLink` on iOS / `Choreographer` on Android) until velocity drops below stop threshold.
  - Immediately cancelled on any new finger touch down, pinch start, mode switch, stream disconnect, or app backgrounding.

### 4.6 Gesture Disambiguation & Stuck-Input Safety

- Any active left-button drag (long-press, double-tap-hold, or 3-finger drag) MUST emit `BUTTON_LEFT` `RELEASE` on touch cancel, finger-count teardown, stream disconnect, or app backgrounding so the remote cursor never remains stuck pressed.
- Any active pinch zoom holding `Ctrl` on Windows/Linux MUST emit `Ctrl` key-up on gesture end, cancel, disconnect, or backgrounding.
- System swipe gestures fire once per swipe gesture once displacement crosses the swipe threshold along the dominant axis, preventing repeated triggers within a single swipe.

---

## 5. Mobile Trackpad Settings

Both iOS and Android expose three persisted user preferences (accessible in Global Settings and live in the in-stream settings sidebar while in Trackpad mode):

### 5.1 Pointer Speed (`pointer_speed`)

| Property | Specification |
| --- | --- |
| **Range** | `0.5` .. `2.5` (clamped on load, save, and engine application) |
| **Step** | `0.1` (`0.5x`, `0.6x`, …, `1.0x`, …, `2.5x`) |
| **Default** | `1.0` (`1.0x`) |
| **Scope** | Multiplied into trackpad pointer delta scaling for single-finger cursor movement and all drag movements (long-press drag, double-tap-and-hold drag, and 3-finger drag). Two-finger scrolling and scroll inertia are unaffected. |
| **Persistence** | iOS: `NSUserDefaults` key `SideLantern.trackpadPointerSpeed` (double). Android: `SharedPreferences` key `seekbar_trackpad_pointer_speed_percent` (int `50..250`, default `100`). |
| **Live updates** | Changing the slider mid-stream updates the active trackpad engine immediately without restarting the stream. |

### 5.2 Three-Finger Gesture Mode (`three_finger_gesture_mode`)

| Value | Label | Behavior |
| --- | --- | --- |
| `follow_host` *(default)* | Follow Host | Uses `three_finger_drag` if `<HostTrackpadThreeFingerDrag>1</HostTrackpadThreeFingerDrag>`; otherwise `system_gestures`. |
| `three_finger_drag` | Three-Finger Drag | Always uses 3-finger move for left-button drag and 4-finger swipes for system gestures. |
| `system_gestures` | System Gestures | Always uses 3-finger swipes for system gestures. |

### 5.3 Natural Scroll (`natural_scroll_mode`)

| Value | Label | Behavior |
| --- | --- | --- |
| `follow_host` *(default)* | Follow Host | Uses host `<HostNaturalScroll>` (`1` → natural, `0` → traditional); if absent, defaults to natural on macOS and traditional on Windows/Linux. |
| `natural` | Natural | Always uses natural scroll polarity. |
| `traditional` | Traditional | Always uses traditional scroll polarity. |

### 5.4 Removal of 3-Finger Keyboard Toggle

- Stock Moonlight's 3-finger tap to toggle the soft keyboard is removed across **all** touch modes (Trackpad, Touchscreen, and Native Multi-Touch) on both iOS and Android so it never conflicts with multi-finger trackpad or touch gestures.
- The soft keyboard is summoned solely via the Settings/sidebar UI (with a long-press radial quick menu on the floating Settings button planned as a follow-up).

---

## 6. Verification Plan

1. **Host (`src/`, `tests/unit/`)**:
   - Unit tests verifying `platf::macos::resolve_trackpad_preferences` across all unset/override combinations (built-in trackpad, Bluetooth trackpad, natural scroll unset default `true` vs explicit `false`/`true`).
   - Unit tests verifying `/serverinfo` emits `<HostTrackpadThreeFingerDrag>` and `<HostNaturalScroll>` with valid `0`/`1` values matching host preferences while remaining fully backward-compatible with stock Moonlight XML fields.
   - Zero warnings on macOS, Windows x64, and Linux builds; `clang-format --dry-run --Werror` clean.
2. **iOS / iPadOS (`clients/ios/`)**:
   - Unit tests for `/serverinfo` XML parsing of `HostTrackpadThreeFingerDrag` & `HostNaturalScroll` (including missing-tag fallbacks), macOS touch-mode fallback without clobbering saved preference, pointer acceleration curve, gesture state machine (long-press drag, double-tap-hold, 2-finger scroll + inertia, pinch, 3-finger tap/drag/swipes, 4-finger swipes), and preference resolution (`follow_host` / overrides).
3. **Android (`clients/android/`)**:
   - JVM unit tests covering identical `/serverinfo` XML parsing, macOS touch-mode fallback & sidebar visibility, pointer acceleration, gesture recognition & stuck-button cleanup, and preference resolution.
