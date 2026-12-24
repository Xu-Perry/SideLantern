# Mobile Stream Radial Control Hub Design Spec

**Date:** 2026-12-24  
**Scope:** iOS (`clients/ios/`) primary implementation; cross-platform architecture for Android touch follow-up (Android TV retains a simple TV sidebar).

---

## 1. Motivation & Design Goals

During active remote desktop or game streaming on touch devices (iPhone, iPad, foldable `iPhone Duo`, and Android phones/tablets), two legacy UI elements create visual clutter and friction:

1. **Heavy In-Stream Settings Sidebar**: Tapping the floating gear button opens a full-height or 68%-height opaque catch-all panel with a vertical tab rail, blocking half the stream even for single-action tasks like toggling the soft keyboard, toggling stats, rotating the screen, switching a gamepad preset, or muting the microphone.
2. **Permanent Top Floating Mic HUD Pill**: A persistently visible pill (`Standby` / `Live` / `Muted`) sits near the top of the video area throughout the entire session, competing with game HUDs and stats overlays.

The **Mobile Stream Radial Control Hub (Dual-Ring Form A)** replaces both with:
- A sleek `44×44pt` dark-glass circular floating hub snapped to the left or right edge, carrying an integrated `9pt` corner microphone status badge (hidden when Off/Idle), which **morph-hides while the radial wheel is open** so two floating spheres never appear simultaneously.
- A **Dual-Ring Form A radial wheel** (6 clean inner slots + dynamic outer satellite arcs on `Gamepad`, `Display`, `Controls`, `Mic` — **no catch-all Settings page**), operated by a **3-way zero-conflict gesture model** (Tap / Long-Press & Slide / Immediate Edge Drag).
- **1.8s ephemeral micro-toasts** on meaningful microphone, gamepad, stats, and auto-rotate state transitions.
- **6 dedicated domain micro-cards** — full-bleed inside the lower operations half (`8pt` inset, never crossing the hinge) on half-folded `iPhone Duo` portrait, and generously centered in full safe bounds on unfolded/landscape/standard iPhone & iPad — each focused strictly on one concern.
- **App-internal CoreMotion gravity auto-rotation** bypassing iOS Control Center orientation lock, with flat-surface deadzone, hysteresis, debounce, and manual-override friendliness.

---

## 2. Floating Hub, Morph-Hide Rule & Integrated Mic Status Badge

### 2.1 Visual Language (Dark-Glass Palette)
Aligned with SideLantern's translucent dark-glass virtual gamepad aesthetic (`SLVirtualGamepadArt`):
- **Size & Shape**: `44×44pt` circle (`cornerRadius = 22pt`), subtle drop shadow (`alpha 0.36`, `radius 8pt`, `offset (0, 3)`).
- **Material**: `UIVisualEffectView` (`UIBlurEffectStyleSystemUltraThinMaterialDark` on iOS; translucent dark surface on Android) layered with `rgba(16, 22, 20, 0.62)` tint and a crisp `0.75pt` white-22% hairline border.
- **Opacity States**:
  - **Idle**: `alpha = 0.42` (fades smoothly 1.6s after interaction ends)
  - **Active** (touching, dragging, or card open): `alpha = 1.0`
- **Morph-Hide While Radial Wheel Is Open (`radialPresented`)**:
  - The moment the radial wheel starts presenting (via tap OR long-press slide), `StreamSettingsButton` enters `radialPresented = YES`: its visual body, mic badge, and shadow smoothly fade/scale out (`0.12s`) and `pointInside:withEvent:` returns `NO` for new touches — **without calling `cancelActiveGesture` or setting `hidden = YES`**, keeping any in-flight long-press & slide touch stream 100% intact until finger-up.
  - Once the radial wheel completes morphing back toward the anchor point (`onDismissAnimationCompleted`), `radialPresented = NO` smoothly restores the hub (`0.18s`). Two floating spheres are never visible simultaneously.
- **Edge Snapping & Persistence**: Always snaps smoothly to the left or right edge of `movementBounds` (inset `32pt` for the `44pt` circle + `10pt` edge clearance) and persists `{edge, verticalPosition}` across sessions.

### 2.2 Integrated `9pt` Mic Status Corner Badge
Replaces the permanent top floating mic HUD pill completely:
- **Geometry**: `9pt` colored status dot framed by a `1.5pt` dark cutout ring (`12pt` outer diameter), anchored cleanly on the hub's upper-inner rim (top-left corner when snapped to the right edge; top-right corner when snapped to the left edge) so it never clips off screen edges.
- **State Mapping**:
  - **Hidden**: Mic snapshot is `nil`, unsupported, host-disabled, local mode `Off`, or `Idle` (Standby).
  - **Live Capturing (`snap.capturing`)**: Emerald `#34D399` with a subtle breathing pulse animation (`1.45s` ease-out).
  - **Muted (`snap.muted` / `SLMicUiStateMuted`)**: Warm amber (`#F59E0B`).
  - **Error / Driver Missing (`SLMicUiStateError` / `SLMicUiStateDriverMissing`)**: Coral red (`#F87171`).

### 2.3 Ephemeral `1.8s` Micro-Toast
No permanent mic pill is ever rendered over the video stream. Meaningful transitions emit a compact dark-glass micro-toast near the top safe area for **`1.8s`** before fading out:
- Mic transitions: `"Mic Live"` / `"麦克风已开启"`, `"Mic Muted"` / `"麦克风已静音"`, `"Host Mic Unavailable"` / `"主机麦克风未就绪"`, `"Mic Unavailable"` / `"麦克风不可用"`, `"Mic Standby"` / `"麦克风待机中"` (preserving `"mic.toast.first_auto"` on first auto-demand).
- Instant toggles: Virtual Gamepad On/Off, Performance Stats On/Off, Gravity Auto-Rotate On/Off (`"重力自动旋屏：已开启/已关闭"`).

---

## 3. 3-Way Zero-Conflict Gesture Model

All touch discrimination on the `44×44pt` floating hub is handled by a single deterministic state machine (`Idle → Pending → Dragging | RadialSlide`):

| Gesture | Trigger Condition | Behavior |
|---|---|---|
| **1. Tap** | Release within `< 220ms` AND displacement `< 10pt` | Morph-hides floating hub and opens the Dual-Ring wheel in **persistent tap/drag mode**. |
| **2. Immediate Edge Drag** | Finger displacement reaches `>= 10pt` **before** `220ms` | Cancels long-press timer immediately. Smoothly drags hub inside `movementBounds` and snaps to nearest left/right edge on release. **Zero accidental radial pop-up.** |
| **3. Long-Press & Slide** | Finger stays within `< 10pt` for `>= 220ms` | Fires medium impact haptic, morph-hides hub while preserving the active touch stream, opens wheel, and forwards continuous pointer updates (`onUpdateRadialSlide`). Sliding into an inner slot fans out its outer satellite arc immediately; releasing on inner slot runs its primary action, or pushing outward into the outer arc locks onto and triggers any satellite in one fluid gesture. |

---

## 4. Dual-Ring Form A Architecture, Geometry & Interaction

### 4.1 Inner Ring (6 Clean Slots Clockwise from Top `-90°`) + Dynamic Outer Satellite Arcs
Center hub remains a pure minimalist `44×44pt` dark-glass circle displaying **ONLY a crisp `×` (`xmark`) glyph — NO center text label**.

| Index | Angle | Inner Slot | Primary Action (Inner Slide-Release / 2nd Tap) | Outer Satellite Arc |
|---|---|---|---|---|
| `0` | `-90°` (Top) | **Keyboard** (`键盘`, `keyboard`) | Pure instant toggle: soft keyboard + compose bar + shortcut bar | *(None — pure action)* |
| `1` | `-30°` (Top-Right) | **Gamepad** (`手柄`, `gamecontroller.fill`) | Toggle virtual gamepad On/Off | 3 satellites: **`显/隐`** (Toggle On/Off, emerald active), **`预设`** (Gamepad Presets Micro-Card), **`布局`** (`OnScreenControlsEditorView`) |
| `2` | `+30°` (Bottom-Right) | **Display** (`画面`, `display`) | Open Display / Video Micro-Card | 4 satellites: **`画质`** (Display / Video Micro-Card), **`性能`** (Toggle Stats HUD, emerald active), **`旋屏`** (Manual Rotate Screen), **`自动`** (Toggle Gravity Auto-Rotate, emerald active) |
| `3` | `+90°` (Bottom) | **Disconnect** (`断开`, `power`, coral `#F87171`) | Disconnect confirmation alert (`exitStream`) | *(None — pure action)* |
| `4` | `+150°` (Bottom-Left) | **Controls** (`操控`, `command`) | Open Shortcuts Micro-Card | 4 satellites: **`快捷键`** (Shortcuts Micro-Card), **`触控`** (Touch & Trackpad Micro-Card), **`桌面`** (Instant Show Desktop `Win+D`/`Cmd+F3`), **`剪贴板`** (Clipboard Micro-Card) |
| `5` | `-150°` (Top-Left) | **Mic** (`麦克风`, live color-coded icon) | Instant Mute / Unmute / Start toggle + `1.8s` micro-toast | 2 satellites: **`静音`/`开麦`** (Live state-aware Mute/Unmute/Start toggle), **`麦设置`** (Microphone Micro-Card) |

### 4.2 Dual-Ring Clamping, Angular Edge-Avoidance & Hit-Testing
- **Nominal Dimensions**:
  - Inner glass disc: `238pt` diameter (`innerRadius = 119pt`), inner slot orbit `75pt`, inner separator ring `~32.7pt` (`0.275 × innerRadius`, `~10.7pt` halo around the `44×44pt` center hub).
  - Outer satellite arc: orbit `151pt`, `40×40pt` dark-glass pill circles + label (`satelliteHalfExtent = 26pt`, total reach `177pt`), spacing `28.5°–32°`.
  - Scales proportionally (`0.76x–1.0x`) on compact viewports (iPhone landscape, `iPhone Duo` hinged split).
- **Dual-Ring Center Clamping**:
  ```c
  CGPoint SLRadialMenuClampCenterForDualRing(CGPoint anchor,
                                             CGRect bounds,
                                             CGFloat innerWheelRadius,
                                             CGFloat outerArcReach,
                                             CGFloat margin);
  ```
  Ensures BOTH the inner wheel and expanded outer satellite reach stay inside `safeBounds` (`margin = 14pt`).
- **Bounds-Aware Outer Arc Fanning**:
  ```c
  NSInteger SLRadialMenuOuterSlotAngles(CGFloat centerAngleRad,
                                        NSInteger count,
                                        CGFloat spacingRad,
                                        CGPoint wheelCenter,
                                        CGFloat outerRadius,
                                        CGFloat satelliteHalfExtent,
                                        CGRect safeBounds,
                                        CGFloat margin,
                                        CGFloat *outAngles);
  ```
  Computes a symmetric fan around `centerAngleRad`; if any satellite would clip outside `safeBounds` (e.g. tight split viewport), automatically searches the smallest angular shift that keeps all satellites strictly inside `safeBounds`.
- **Radial Zone Hit-Testing**:
  - `< 30pt`: Center cancel (`×`).
  - `30pt .. innerBoundary (~119pt)`: Inner ring (`SLRadialMenuSlotIndexForVector`).
  - `innerBoundary .. outerMaxReach (~229pt)`: Outer satellite arc (`SLRadialMenuOuterSlotIndexForPoint`), glowing hovered satellite emerald + `1.15x` scale + selection haptic.
- **Unified Tap + Slide Behavior**:
  - **Tap Mode**: Tapping a pure inner slot executes and closes immediately. Tapping an expandable inner slot fans out its outer arc (`15ms` spring stagger) and highlights it in emerald; tapping any outer satellite executes and closes; tapping the same highlighted inner slot a second time executes its primary action and closes.
  - **Slide Mode**: Moving into an expandable inner slot fans out its outer arc right away; releasing on the inner slot executes its primary action; pushing outward into the outer arc locks onto and triggers the hovered satellite on release.

---

## 5. Dedicated Domain Micro-Cards & Adaptive Presentation

No catch-all Settings card is shown during streaming (`SettingsViewController` remains intact solely for pre-stream device settings).

### 5.1 Adaptive Sizing (Half-Folded `iPhone Duo` vs Fullscreen / Standard Devices)
- **Half-folded separate-controls mode (`_separateControls == YES`, e.g. `iPhone Duo` portrait)**:
  - Both the scrim and the card remain strictly inside `_workspace.operationsFrame` so the upper video display stays 100% pure, bright, and unobstructed and the card never folds across the physical hinge.
  - The card fills nearly the entire lower operations surface (`8pt` inset on all sides, no tiny width cap or `76%` height shrinkage) so every slider, picker, and preset row is spacious and comfortable to operate.
- **Fullscreen / Landscape / Standard iPhone & iPad (`_separateControls == NO`)**:
  - Presented in full `safeAreaLayoutGuide` bounds: width `MIN(420pt, safeW - 24pt)` (`~92%` width), max height `MIN(560pt, safeH - 32pt)` (`~80%` height), centered cleanly with smooth keyboard avoidance via `SLKeyboardFrameTracker`.
- Dark-glass shell: `cornerRadius = 22pt`, `SystemUltraThinMaterialDark` blur + `rgba(14, 20, 18, 0.72)` tint + `0.75pt` white-20% border + ambient shadow.

### 5.2 The 6 Domain Micro-Cards
1. **Display / Video (`画面设置`)**: Live status banner, Resolution pull-down picker (`360p`–`4K` + Safe Area + Full Screen), Frame Rate segmented picker (`30`/`60`/`90`/`120` FPS), Bitrate slider (`0.5–150 Mbps`) wired to `ManualVideoController` (gracefully read-only with stream summary when live hot-switch is unavailable).
2. **Touch & Trackpad (`触控手感`)**: Touch Mode (`Touchpad` / `Touchscreen` / `Native Multi-Touch` — **Native Multi-Touch hidden on macOS hosts**), Pointer Speed (`0.5x–2.5x` slider), Scroll Direction (`Follow Host` / `Natural` / `Traditional`), Three-Finger Gesture (`Follow Host` / `Three-Finger Drag` / `System Gestures`) — persists immediately and calls `applyLiveSettings`.
3. **Gamepad Presets (`手柄预设`)**: Virtual Gamepad On/Off toggle, crisp selectable vertical preset rows (custom named presets + built-in templates, active highlighted in emerald with checkmark), and primary emerald `"Edit Layout & Macros"` button.
4. **Microphone (`麦克风`)**: Header status badge, Mode selector (`Off` / `Auto on Demand` / `Manual On`), Quick Mute/Unmute/Start action button, Keep Bluetooth A2DP switch, and live status caption.
5. **Clipboard (`剪贴板`)**: Bidirectional Auto-Sync switch + prominent `"Send Clipboard to Host"` button + inline live status feedback.
6. **Shortcuts (`快捷键`)**: Cleanly embeds `KeyboardShortcutsViewController` full-bleed with generous full-root height and keyboard avoidance.

---

## 6. App-Internal Gravity Auto-Rotation Bypassing OS Orientation Lock (`CoreMotion`)

- Implemented in self-contained `SLGravityOrientationMonitor.h/.m` (`#if !TARGET_OS_TV`, linked against `CoreMotion.framework`).
- Polls `CMMotionManager` accelerometer at `10Hz` (`accelerometerUpdateInterval = 0.1`, graceful no-op on Simulator).
- **Pure Math (`SLGravityTargetOrientationForAcceleration`)**:
  - Flat-on-table / lying-face-up deadzone: `fabs(z) > 0.75` preserves `current` orientation.
  - Hysteresis: `fabs(x) > 0.65 && fabs(y) < 0.45` selects `LandscapeRight` (`x < 0`) or `LandscapeLeft` (`x > 0`); `y < -0.65 && fabs(x) < 0.45` selects `Portrait`; upside-down portrait is ignored on notched iPhones.
- **Debounce**: New candidate orientation must hold steady for `0.45s` before updating `_lockedOrientationMask` via `requestGeometryUpdateWithPreferences:` + `setNeedsUpdateOfSupportedInterfaceOrientations`.
- **Persistence**: `NSUserDefaults` key `"SideLantern.Stream.GravityAutoRotate"` (defaults to **`YES`**), toggled directly via the `自动` satellite under `🖥️ 画面`.
- **Manual Override Friendliness**: Tapping manual `旋屏` locks the toggled orientation and suppresses gravity snap-back until the device physically rotates to a different steady orientation first.
- **Lifecycle Safety**: Active only during foreground streaming; pauses on `applicationWillResignActive:`, backgrounding, resume overlay, layout editor, stream exit, and stops cleanly in `dealloc`.

---

## 7. Cross-Platform Parity Notes (Future Android Follow-Up)
- Android touch devices (`Game.java` / Compose or View overlay) will mirror the exact Dual-Ring Form A layout (`-90°` Keyboard, `-30°` Gamepad, `+30°` Display, `+90°` Disconnect, `+150°` Controls, `-150°` Mic), floating-hub morph-hide rule, 6 dedicated domain micro-cards in full root bounds, and sensor-driven auto-rotation bypassing system orientation lock.
- Android TV (`isTelevision`) bypasses the touch radial wheel and retains a simple remote/D-pad-navigable sidebar.
