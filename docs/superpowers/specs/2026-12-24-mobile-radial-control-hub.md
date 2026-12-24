# Mobile Stream Radial Control Hub Design Spec

**Date:** 2026-12-24  
**Scope:** iOS (`clients/ios/`) primary implementation; cross-platform architecture for Android touch follow-up (Android TV retains a simple TV sidebar).

---

## 1. Motivation & Design Goals

During active remote desktop or game streaming on touch devices (iPhone, iPad, foldable `iPhone Duo`, and Android phones/tablets), two legacy UI elements create visual clutter and friction:

1. **Heavy In-Stream Settings Sidebar**: Tapping the floating gear button opens a full-height or 68%-height opaque panel with a vertical tab rail, blocking half the stream even for single-action tasks like toggling the soft keyboard, switching a gamepad preset, or muting the microphone.
2. **Permanent Top Floating Mic HUD Pill**: A persistently visible pill (`Standby` / `Live` / `Muted`) sits near the top of the video area throughout the entire session, competing with game HUDs and stats overlays.

The **Mobile Stream Radial Control Hub** replaces both with:
- A sleek `44×44pt` dark-glass circular floating hub snapped to the left or right edge, carrying an integrated `9pt` corner microphone status badge (hidden when Off/Idle).
- A **6-slot 360° radial wheel** that auto-glides inward from the edge-snapped hub, operated by a **3-way zero-conflict gesture model** (Tap / Long-Press & Slide / Immediate Edge Drag).
- **1.8s ephemeral micro-toasts** on meaningful microphone state transitions.
- **Compact centered dark-glass floating cards** for focused multi-control surfaces (Virtual Gamepad, Shortcuts & Clipboard, Stream Settings).

---

## 2. Floating Hub & Integrated Mic Status Badge

### 2.1 Visual Language (Dark-Glass Palette)
Aligned with SideLantern's translucent dark-glass virtual gamepad aesthetic (`SLVirtualGamepadArt`):
- **Size & Shape**: `44×44pt` circle (`cornerRadius = 22pt`), subtle drop shadow (`alpha 0.35`, `radius 8pt`, `offset (0, 3)`).
- **Material**: `UIVisualEffectView` (`UIBlurEffectStyleSystemUltraThinMaterialDark` on iOS; translucent dark surface on Android) layered with `rgba(16, 22, 20, 0.62)` tint and a crisp `0.75pt` white-22% hairline border.
- **Opacity States**:
  - **Idle**: `alpha = 0.42` (fades smoothly 1.6s after interaction ends)
  - **Active** (touching, dragging, radial menu open, or floating card open): `alpha = 1.0`
- **Edge Snapping & Persistence**: Always snaps smoothly to the left or right edge of `movementBounds` (inset `32pt` for the `44pt` circle + `10pt` edge clearance) and persists `{edge, verticalPosition}` across sessions.

### 2.2 Integrated `9pt` Mic Status Corner Badge
Replaces the permanent top floating mic HUD pill completely:
- **Geometry**: `9pt` colored status dot framed by a `1.5pt` dark cutout ring (`12pt` outer diameter), anchored cleanly on the hub's upper-inner rim (top-left corner when snapped to the right edge; top-right corner when snapped to the left edge) so it never clips off screen edges.
- **State Mapping**:
  - **Hidden**: Mic snapshot is `nil`, unsupported, host-disabled, local mode `Off`, or `Idle` (Standby).
  - **Live Capturing (`snap.capturing`)**: Emerald `#34D399` with a subtle breathing pulse animation (`opacity 1.0 ↔ 0.55`, `scale 1.0 ↔ 1.18`, `1.4s` ease-in-out).
  - **Muted (`snap.muted` / `SLMicUiStateMuted`)**: Warm amber/orange (`#F59E0B` / `systemOrange`).
  - **Error / Driver Missing (`SLMicUiStateError` / `SLMicUiStateDriverMissing`)**: Coral red (`#F87171` / `systemRed`).

### 2.3 Ephemeral `1.8s` Micro-Toast
No permanent mic pill is ever rendered over the video stream. Instead, meaningful state transitions emit a compact dark-glass micro-toast near the top safe area for **`1.8s`** before fading out:
- Enters Live Capturing → `"Mic Live"` / `"麦克风已开启"` (preserving the existing first-auto-demand banner when `firstAutoBanner == YES`)
- Enters Muted → `"Mic Muted"` / `"麦克风已静音"`
- Enters Driver Missing → `"Host Mic Unavailable"` / `"主机麦克风未就绪"`
- Enters Error → `"Mic Unavailable"` / `"麦克风不可用"`
- Manual tap on Mic slot when Off/Unavailable → concise `1.8s` status toast so the tap always gives immediate feedback.

---

## 3. 3-Way Zero-Conflict Gesture Model

All touch discrimination on the `44×44pt` floating hub is handled by a single deterministic state machine (`Idle → Pending → Dragging | RadialSlide`):

| Gesture | Trigger Condition | Behavior |
|---|---|---|
| **1. Tap** | Release within `< 220ms` AND displacement `< 10pt` | Opens the 6-slot radial wheel in **persistent tap/drag mode**. User can tap any slot, drag across slots, or tap center `×` / scrim to dismiss. |
| **2. Immediate Edge Drag** | Finger displacement reaches `>= 10pt` **before** `220ms` | Cancels the long-press timer immediately. Smoothly drags the floating hub inside `movementBounds` and snaps to the nearest left/right edge on release, saving edge & vertical position. **Zero accidental radial pop-up.** |
| **3. Long-Press & Slide** | Finger stays within `< 10pt` for `>= 220ms` | Fires medium impact haptic, opens the radial wheel immediately, and continuously forwards pointer movement (`onUpdateRadialSlide`) while held. Releasing over a slot triggers it and dismisses the wheel in **one fluid ~0.3s hold-slide-release motion**; releasing inside the center deadzone or outside max reach cancels cleanly. |

---

## 4. 6-Slot 360° Radial Wheel Geometry & Hit-Testing

### 4.1 Auto-Inward Glide & Clamping
Because the floating hub rests near the left or right edge, expanding a `~236pt` wheel directly around `anchorCenter` would clip half the slots off-screen.

- **Nominal Wheel Dimensions**:
  - Outer glass disc diameter: `236pt` (`wheelRadius = 118pt`)
  - Slot center orbit radius: `80pt` (each slot has a `44×44pt` icon disc + `10.5pt` short label directly underneath)
  - Center hub: `44×44pt` circle
- **Compact Split-Screen Adaptation (`iPhone Duo` hinged workspace / small viewports)**:
  - `maxFitDiameter = MIN(safeBounds.width, safeBounds.height) - 32pt`
  - `outerDiameter = clamp(maxFitDiameter, 188pt, 236pt)`
  - Orbit radius scales proportionally (`round(80pt * outerDiameter / 236pt)`).
- **Center Clamping Function**:
  ```c
  CGPoint SLRadialMenuClampCenter(CGPoint anchor, CGRect bounds, CGFloat wheelRadius, CGFloat margin);
  ```
  - Computes `extent = wheelRadius + margin` (`margin = 16pt`).
  - Clamps `x` into `[minX + extent, maxX - extent]` (or `midX` if `bounds.width <= 2 * extent`).
  - Clamps `y` into `[minY + extent, maxY - extent]` (or `midY` if `bounds.height <= 2 * extent`).
- **Spring Glide Animation**:
  - On open: wheel starts at `anchorCenter`, `scale = 0.35`, `alpha = 0`, and spring-glides (`duration = 0.26s`, `damping = 0.82`) to `resolvedCenter` while the dark scrim (`black 24%`) fades in.
  - On dismiss: glides back toward `anchorCenter` (`scale = 0.45`, `alpha = 0`, `duration = 0.16s`).

### 4.2 Pure Minimalist Center Hub & Active Selection Feedback
- **Center Hub (`44×44pt`)**: Dark-glass circle displaying **ONLY a crisp `×` (`xmark`) glyph — NO center text label**. Brightens slightly when the pointer returns to the center cancel deadzone.
- **Dynamic 60° Emerald Active Arc**: A `3.0pt` glowing `#34D399` arc along the outer rim rotates smoothly via shortest angular path to track the hovered slot, and hides when no slot is hovered (`hoveredSlot == -1`).
- **Motion & Contrast Feedback**:
  - Hovered slot springs to `scale = 1.15` with accent border glow + `UISelectionFeedbackGenerator` tick.
  - Non-hovered slots dim smoothly to `alpha = 0.58`.
  - When finger returns to center deadzone, all slots restore to `scale = 1.0`, `alpha = 1.0`, and the active arc disappears.

### 4.3 Slot Arrangement (Clockwise from Top `-90°`)

| Index | Angle | Slot | SF Symbol / Icon | Accent & Live State | Action |
|---|---|---|---|---|---|
| `0` | `-90°` (Top) | **Keyboard** (`键盘`) | `keyboard` | Emerald `#34D399` when soft keyboard visible | Closes wheel & immediately toggles soft keyboard + compose bar + shortcut bar |
| `1` | `-30°` (Top-Right) | **Gamepad** (`手柄`) | `gamecontroller.fill` | Emerald `#34D399` when virtual gamepad active | Opens **Gamepad Mini Card** |
| `2` | `+30°` (Bottom-Right) | **Settings** (`设置`) | `slider.horizontal.3` | Neutral crisp white | Opens **Stream Settings Card** |
| `3` | `+90°` (Bottom) | **Disconnect** (`断开`) | `power` | Warm coral `#F87171` | Presents confirmation alert (`"Disconnect current stream?"` / `"断开当前串流？"`) before calling `exitStream` |
| `4` | `+150°` (Bottom-Left) | **Shortcuts** (`快捷`) | `command` | Neutral crisp white | Opens **Shortcuts & Clipboard Card** |
| `5` | `-150°` (Top-Left) | **Mic** (`麦克风`) | Dynamic (`mic.fill` / `mic.slash.fill` / `exclamationmark.triangle.fill` / `mic`) | Emerald (Live), Amber (Muted), Coral (Error/DriverMissing), Dim White (Standby/Off) | Immediately toggles mute/manual capture, updates floating hub badge, and emits `1.8s` micro-toast |

### 4.4 Deterministic Angular Hit-Testing
```c
NSInteger SLRadialMenuSlotIndexForVector(CGVector delta,
                                         CGFloat deadzoneRadius,
                                         CGFloat maxReachRadius,
                                         NSInteger slotCount);
```
- Returns `-1` if `slotCount <= 0`, non-finite input, `hypot(dx, dy) < deadzoneRadius` (`30pt`), or (`maxReachRadius > 0 && hypot(dx, dy) > maxReachRadius` (`210pt`)).
- Computes `angle = atan2(dy, dx)` in screen coordinates (`-π/2` = top), shifts by `+π/2 + sector/2` where `sector = 2π / slotCount`, wraps cleanly into `[0, 2π)` via `fmod`, and returns `floor(shifted / sector) % slotCount`.

---

## 5. Compact Centered Dark-Glass Floating Cards

Replaces the heavy edge-anchored sidebar during streaming on touch devices. (Android TV continues to use a D-pad-friendly TV sidebar in the future Android follow-up.)

### 5.1 Shared Card Shell
- Centered over the active interaction area (full viewport in normal streaming, or the lower `operationsFrame` on foldable `iPhone Duo` hinged workspace).
- Dark-glass rounded container: `cornerRadius = 22pt`, `SystemUltraThinMaterialDark` blur + `rgba(14, 20, 18, 0.68)` tint + `0.75pt` white-20% hairline border + soft ambient shadow.
- Dimensions: `maxWidth = 370pt` (`>= 16pt` horizontal inset), `maxHeight = 76%` of container bounds (adapting cleanly to compact hinged heights and active software keyboards via `SLKeyboardFrameTracker`).
- Dismissible by tapping outside scrim or tapping the top-right `×` button.

### 5.2 Card Contents
1. **Gamepad Mini Card** (`~240–280pt` compact height):
   - Title `"Virtual Gamepad"` / `"虚拟手柄"` + close `×`
   - Prominent **Show / Hide Virtual Gamepad** switch synced with `OnScreenControls` & saved preference (automatically ensures Touchpad/Relative touch mode when switched ON so controls appear immediately).
   - **Horizontal scrollable preset pills**: built-in presets (`Default`, `Compact`, `FPS / Action`, `Minimal`) plus user custom named presets from `VirtualGamepadLayoutStore`, active preset highlighted in `#34D399` emerald; one tap switches immediately.
   - Primary emerald button **"Edit Gamepad Layout & Macros"** / **"编辑手柄布局与宏"** launching `OnScreenControlsEditorView` directly.
2. **Shortcuts & Clipboard Card**:
   - Title `"Shortcuts & Clipboard"` / `"快捷与剪贴板"` + close `×`
   - Top quick-action bar: **"Show Desktop"** (`macwindow`) + **"Send Clipboard"** (`doc.on.clipboard`) + **Clipboard Auto-Sync** toggle + inline status feedback.
   - Embedded `KeyboardShortcutsViewController` preserving all built-in shortcuts, custom shortcuts, and add/edit/delete workflows.
3. **Stream Settings Card**:
   - Title `"Stream Settings"` / `"串流设置"` + top-right **Rotate Screen** (`rotate.right`) button + close `×`.
   - Embedded in-stream `SettingsViewController` preserving 100% of live manual video (resolution/FPS/bitrate), touch mode & trackpad controls, stats HUD toggle, microphone forwarding settings, and clipboard sync bindings.

---

## 6. Cross-Platform Parity Notes (Future Android Follow-Up)
- Android touch devices (`Game.java` / Compose or View overlay) will adopt the exact same 6-slot clock ordering (`-90°` Keyboard, `-30°` Gamepad, `+30°` Settings, `+90°` Disconnect, `+150°` Shortcuts, `-150°` Mic), `220ms` / `10dp` 3-way gesture thresholds, `30dp` deadzone / `210dp` max reach, `#34D399` active arc, `×`-only center hub, `9dp` mic corner badge, `1.8s` micro-toast, and 3 dark-glass floating cards.
- Android TV (`isTelevision`) bypasses the touch radial wheel and retains a simple remote/D-pad-navigable sidebar.
