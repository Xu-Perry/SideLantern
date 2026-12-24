# Mobile Stream Loading Animation — Beacon Lantern (Scheme A)

**Date:** 2026-12-24  
**Scope:** Cross-platform visual & lifecycle contract for iOS (`clients/ios/`, iPhone / iPad / tvOS) and Android (`clients/android/`, implemented separately in a parallel PR).

---

## 1. Motivation & Design Goals

Legacy Moonlight mobile clients display a flat gray background (`#555555`), a generic system spinner, and hardcoded English status/tip text (`Starting <appName>...`, `<StageName> in progress...`, `stream.exit_tip` / tvOS remote tip) while entering a stream. This causes:

1. A jarring gray flash on push/present before video decoding initializes.
2. Cluttered, inconsistent text strings across locales and platforms.
3. Unbranded waiting UI that does not match SideLantern's translucent dark-forest glass identity.

**Scheme A — Beacon Lantern (提灯聚光)** replaces the legacy waiting screen with a pure visual, zero-text, GPU-accelerated optical lantern animation shared 1:1 across iOS and Android.

### Explicit Non-Goals
- Do **not** alter `LoadingFrameViewController` (used for non-stream main-screen loading).
- Do **not** modify `Limelight.xcdatamodeld` (CoreData schema).
- Do **not** change `IPHONEOS_DEPLOYMENT_TARGET` (remains `15.0`).
- Do **not** touch `clients/android/` from the iOS PR (implemented in parallel).

---

## 2. Visual Contract (1:1 Cross-Platform Parity)

### 2.1 Zero-Text Policy
- Remove legacy stage label (`_stageLabel`), tip label (`_tipLabel`), and system spinner (`_spinner`) from the stream entry loading state.
- Display **only** the centered optical lantern animation over the dark-forest veil.

### 2.2 Full-Screen Dark-Forest Veil (Zero `#555555` Flash) & Tier 2 Resume Scrim
- **Initial Stream Entry (`translucentScrim = NO`)**:
  - The stream view controller root background is set immediately to **`#070A09`** before the view renders:
    - Storyboards (`iPhone.storyboard`, `iPad.storyboard`, `Moonlight TV/Base.lproj/Main.storyboard`) set `streamFrame` root view `backgroundColor` to `#070A09` (`sRGB (7, 10, 9)`).
    - `StreamFrameViewController.viewDidLoad` sets `self.view.backgroundColor = #070A09`.
  - The loading overlay veil fills the entire viewport with an opaque centered radial gradient:
    - Center (`0%`): **`#0D1613`** (`rgb(13, 22, 19)`)
    - Outer (`72%` radius → `100%`): **`#070A09`** (`rgb(7, 10, 9)`)
- **Tier 2 Background Auto-Resume Reconnecting (`translucentScrim = YES`)**:
  - Reuses the **exact same `148 × 148` 5-layer Beacon Lantern stage** (no shrink, no card box, no spinner, no `"Reconnecting…"` text).
  - Switches the veil to a semi-transparent radial scrim (`_veilView.backgroundColor = clearColor`) so the frozen last video frame softly remains visible underneath:
    - Center (`0%`): **`rgba(10, 16, 14, 0.50)`**
    - Outer (`72%` radius → `100%`): **`rgba(7, 10, 9, 0.70)`**
  - On successful resume (`videoContentShownForGeneration:`), the overlay runs the exact same `0.28s` bloom-and-fade reveal (`scale 1.0 → 1.36`, `alpha 1.0 → 0.0`) back into live video.
  - Only when reconnection **fails** is the beacon dismissed immediately and replaced by the existing Retry / Exit error recovery card (`_resumeOverlayView`).

### 2.3 Five-Layer Centered Optical Stage (`148 × 148 pt/dp`)
All layers are centered inside a logical `148 × 148` stage that adapts smoothly to portrait, landscape, rotation, Split View, foldable displays, and tvOS (scaling down proportionally only if the host bounds are smaller than the stage). On iOS/tvOS every layer runs purely on CoreAnimation GPU compositing (`CAGradientLayer`, `CAShapeLayer`, `CAAnimation`) for locked 60/120 Hz ProMotion playback with minimal CPU load.

| Layer | Dimensions | Appearance & Colors | Animation |
|---|---|---|---|
| **1. Center Breathing Glow** | `112 × 112` | Radial gradient: `rgba(52,211,153,0.34)` @ `0%` → `rgba(255,226,158,0.10)` @ `38%` → `rgba(52,211,153,0)` @ `70%` | Full cycle `2.4s`, ease-in-out, `scale 0.92 ↔ 1.16`, `opacity 0.70 ↔ 1.0` |
| **2. Dual Staggered Optical Ripples** | Base `66 × 66`, stroke `1.5` | 2 circular ring layers, `rgba(52,211,153,0.65)`, no fill | Period `2.4s`, phase offset `1.2s`, easing `cubic-bezier(0.18, 0.85, 0.32, 1.0)`, `scale 0.75 → 2.05`, `opacity 0.78 → 0.0` |
| **3. Outer Sweeping Dual Light Arcs** | `112 × 112`, radius `52` | Base track ring: `1.0` stroke `rgba(255,255,255,0.06)`. Primary arc: ~`65°`, `2.2` round-cap stroke, `#34D399` alpha `0 → 0.95`. Secondary arc (opposite `180°`): ~`65°`, `1.6` round-cap stroke, `#34D399` alpha `0 → 0.52`. | Clockwise linear rotation, `3.2s` per revolution |
| **4. Inner Counter-Rotating Faint Arc** | `84 × 84`, radius `38` | Single ~`60°` round-cap arc, `1.4` stroke, `rgba(235,250,233,0.50)` | Counter-clockwise linear rotation, `2.2s` per revolution |
| **5. Center Lantern Core** | `48 × 48` | Glass disc + warm wick glow + minimalist SideLantern glyph (below) | Core disc breathes full cycle `2.4s`, ease-in-out, `scale 0.98 ↔ 1.04` |

#### Layer 5 Sub-Components
1. **Glass Disc (`48 × 48`)**:
   - Radial gradient centered slightly above midpoint (`50%, 44%`): `rgba(36,87,66,0.72)` → `rgba(14,22,19,0.92)`.
   - `1.0` border stroke `rgba(52,211,153,0.36)`.
   - Outer emerald ambient glow (`#34D399`, soft radius `12`, opacity `0.28`).
2. **Warm Wick Glow (`9 × 9`)**:
   - Centered inside the hollow lantern window.
   - Radial gradient: `#FFF7D6` (`0%`) → `#34D399` (`68%`) → transparent (`100%`).
   - Full cycle `1.6s`, ease-in-out, `scale 0.85 ↔ 1.25`, `opacity 0.75 ↔ 1.0`.
3. **Minimalist Vector Lantern (`26 × 26`)**:
   - Defined in a `32 × 32` coordinate space, scaled uniformly into `26 × 26`, centered in the `48 × 48` disc.
   - Filled with `#EBFAE9` using `even-odd` fill rule:
     - Top cap: `M13,7 L19,7 L19,11 L13,11 Z`
     - Hollow body outer: `M10,11 L22,11 L22,21 L10,21 Z`
     - Hollow body cutout: `M13,13 L19,13 L19,19 L13,19 Z`
     - Base: `M9,22 L23,22 L23,25 L9,25 Z`
   - Combined bounding box in `32 × 32` space: `x ∈ [9, 23]` (width `14`), `y ∈ [7, 25]` (height `18`), centered at `(16, 16)`.

---

## 3. Lifecycle & Transition State Machine

```text
Active ──(first frame reveal)──► Revealing ──(0.28s complete)──► Dismissed
  │                                  │
  └───(dismissImmediately)───────────┴───(dismissImmediately)──► Dismissed
```

### 3.1 First-Frame Reveal ("Bloom + Fade")
- Triggered only when the first decoded video frame is ready (`videoContentShownForGeneration:` on iOS, explicitly dispatched to the main queue).
- Root view background switches from `#070A09` to `#000000`.
- Over **`0.28s`** with easing **`cubic-bezier(0.22, 1.0, 0.36, 1.0)`**:
  - Stage scales **`1.0 → 1.36`** and fades **`alpha 1.0 → 0.0`**.
  - Veil fades **`alpha 1.0 → 0.0`** in sync.
- On completion (guarded by a monotonic transition token), all animations are removed, the overlay is hidden and detached from the superview, and state transitions to `Dismissed` (**0% ongoing CPU/GPU overhead** during streaming).

### 3.2 Idempotent Immediate Dismissal
- `dismissImmediately` cancels any in-flight reveal transition, strips all layer animations, hides and detaches the overlay, and sets state to `Dismissed`.
- Invoked before presenting errors (`launchFailed:`, `stageFailed:`, `connectionTerminated:`), when leaving the stream (`returnToMainFrame`, `willMoveToParentViewController:nil`, `viewDidDisappear:` on exit/dismissal), and in `dealloc`.
- Also invoked immediately in Simulator `--sidelantern-stream-preview` mode so layout previews expose the simulated video canvas and on-screen controls directly.

### 3.3 Background / Foreground Resilience
- All repeating `CAAnimation` instances set `removedOnCompletion = NO`.
- On `UIApplicationWillEnterForegroundNotification` (only when `state == Active`, `!hidden`, `window != nil`, and `!_animationsPaused`) and `applicationDidBecomeActive:`, repeating animations are re-attached so the lantern never freezes as a static frame after backgrounding.

### 3.4 Input & Gesture Transparency
- The loading overlay has `userInteractionEnabled = NO` so it never intercepts:
  - Left-edge swipe-to-exit (`_exitSwipeRecognizer`) on iPhone/iPad (both initial entry and Tier 2 auto-resume).
  - Apple TV Remote Play/Pause and double-tap Menu exit recognizers on tvOS.
- While loading (`Active`), the overlay sits above the video surface, floating hub, controls surface, and stats HUD (`_overlayView` on both iOS and tvOS) so zero stray controls or text appear over the beacon. During Tier 2 reconnection it replaces the legacy reconnecting card; on reconnection failure, `dismissImmediately` clears the beacon before the Retry / Exit `_resumeOverlayView` error card is presented.

---

## 4. iOS Implementation Reference

- Overlay view: `clients/ios/Limelight/ViewControllers/SLStreamLoadingOverlayView.{h,m}`
- Host controller: `clients/ios/Limelight/ViewControllers/StreamFrameViewController.m`
- Storyboards: `clients/ios/iPhone.storyboard`, `clients/ios/iPad.storyboard`, `clients/ios/Moonlight TV/Base.lproj/Main.storyboard`
- Unit checks: `clients/ios/Tests/StreamLoadingBeaconCheck.m` + `clients/ios/BuildScripts/check-stream-loading.sh`
