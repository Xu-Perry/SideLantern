# DualSense Adaptive Triggers Cross-Platform Protocol & Implementation Spec (Phase 2)

- **Date:** 2027-01-01
- **Status:** Stage 1 + Stage 2 Implemented (Windows Host, Android USB, Desktop SDL3 Player, iOS/tvOS GameController; pending CI & physical E2E)
- **Scope:** Cross-platform wire protocol (`0x5503`), Windows `SideLanternHID` host extraction/dedup/rebind replay, Android JNI + USB `DualSenseController` passthrough, Desktop native SDL3 player (`player/`), and iOS/tvOS `GCDualSenseAdaptiveTrigger` translation.
- **Related Spec:** [`2026-12-31-sidelantern-hid-driver.md`](./2026-12-31-sidelantern-hid-driver.md)

---

## 1. Goals, Scope & Explicit Non-Goals

### Goals
1. **Zero `moonlight-common-c` fork & full open interoperability**: Reuse the upstream Sunshine / `moonlight-common-c` ENet control-channel extension opcode `0x5503` (`IDX_SET_ADAPTIVE_TRIGGERS` / `ConnListenerSetAdaptiveTriggers`), which is already present in `src/stream.cpp` and in all three client `moonlight-common-c` submodules (`third-party/`, `clients/android/`, `clients/ios/`).
2. **Zero `SideLanternHID.dll` driver ABI change**: `SLHID_OUTPUT_REPORT_EVENT` already carries the complete 48-byte DualSense USB Output Report `0x02` from VHF to `sunshine.exe`, and `decode_output_report()` already extracts both 11-byte trigger blocks.
3. **Strict stock Moonlight backward compatibility**:
   - Upstream Moonlight clients that do not register `setAdaptiveTriggers` invoke `fakeClSetAdaptiveTriggers` (no-op); older clients without `0x5503` discard unknown control packets without disconnecting.
   - SideLantern clients work identically against SideLantern hosts and upstream Sunshine/Apollo hosts emitting `0x5503`.
4. **Zero new ports & full overlay parity**: Rides over the existing AES-GCM encrypted ENet control stream (LAN, Tailscale `tsnet`, EasyTier, custom `basePort`).
5. **No stuck triggers**: Guaranteed hardware reset to mode `0x05` (Off) on stream teardown, USB controller stop, and USB initialization.

### Explicit Non-Goals (Owner Decision 2027-01-01)
- **No Sony DualSense USB audio device emulation**: Controller speaker, 3.5 mm headset jack, built-in microphone, and Audio Haptics (HD rumble over USB audio channels 3–4) are intentionally out of scope. Games fall back to standard main-channel audio and standard motor rumble automatically.
- **No Android Bluetooth adaptive triggers**: Android's `InputDevice` / `Gamepad` framework does not expose raw HID Output Report writes or an adaptive trigger API over Bluetooth. On Android, adaptive triggers are supported exclusively over **wired USB-C** via `UsbDriverService` + `DualSenseController`.
- **Stage 1 scope**: Deliver Host (`SideLanternHID` + Sunshine) and Android USB end-to-end first; Desktop (`player/` SDL3) and iOS (`GCDualSenseAdaptiveTrigger`) follow in Stage 2 using this exact wire protocol.

---

## 2. Wire Protocol Specification (`0x5503`)

### 2.1 Transport & Framing
- **Channel**: Existing ENet control stream (encrypted via `0x0001` AES-GCM envelope when `APP_VERSION >= 7.1.431`, which Sunshine always advertises).
- **Control Header (`control_header_v2`)**:
  - `type`: `0x5503` (`uint16_le`, `IDX_SET_ADAPTIVE_TRIGGERS`)
  - `payloadLength`: `25` (`uint16_le`, `sizeof(control_adaptive_triggers_t) - 4`)

### 2.2 Binary Payload Layout (29 Bytes Total Plaintext)

All multi-byte integers are little-endian (`#pragma pack(push, 1)`).

| Byte Offset | Size | Field | Type | Description |
| --- | --- | --- | --- | --- |
| `0..1` | 2 | `header.type` | `uint16_le` | `0x5503` (Set Adaptive Triggers) |
| `2..3` | 2 | `header.payloadLength` | `uint16_le` | `25` |
| `4..5` | 2 | `id` | `uint16_le` | Client-relative controller index (`0..15`) |
| `6` | 1 | `event_flags` | `uint8` | Bitmask of triggers updated by this packet: `0x04` = Right (`R2`), `0x08` = Left (`L2`) |
| `7` | 1 | `type_left` | `uint8` | Left trigger (`L2`) DualSense effect mode byte (valid when `event_flags & 0x08`) |
| `8` | 1 | `type_right` | `uint8` | Right trigger (`R2`) DualSense effect mode byte (valid when `event_flags & 0x04`) |
| `9..18` | 10 | `left[10]` | `uint8[10]` | Left trigger (`L2`) 10-byte effect parameters (`DS_EFFECT_PAYLOAD_SIZE = 10`) |
| `19..28` | 10 | `right[10]` | `uint8[10]` | Right trigger (`R2`) 10-byte effect parameters (`DS_EFFECT_PAYLOAD_SIZE = 10`) |

### 2.3 Critical Left/Right Ordering Invariant

> **Warning:** DualSense USB/BT HID Output Reports place **Right (`R2`) first** and **Left (`L2`) second**, whereas the Moonlight `0x5503` wire packet and `ConnListenerSetAdaptiveTriggers` callback place **Left (`L2`) first** and **Right (`R2`) second**.

| Trigger | `event_flags` / `valid_flag0` Bit | DualSense USB Report `0x02` Bytes | DualSense BT Report `0x31` Bytes | Moonlight `0x5503` Fields |
| --- | --- | --- | --- | --- |
| **Right (`R2`)** | `0x04` (`DS_EFFECT_RIGHT_TRIGGER`) | `buf[11]` (mode), `buf[12..21]` (10 params) | `buf[13]` (mode), `buf[14..23]` (10 params) | `type_right`, `right[0..9]` |
| **Left (`L2`)** | `0x08` (`DS_EFFECT_LEFT_TRIGGER`) | `buf[22]` (mode), `buf[23..32]` (10 params) | `buf[24]` (mode), `buf[25..34]` (10 params) | `type_left`, `left[0..9]` |

- When only one bit is set in `event_flags`, the receiver **MUST** update only that trigger and leave the other trigger's active effect untouched.
- Receivers **MUST** mask `event_flags` with `0x04 | 0x08` (`0x0C`) and ignore packets where `(event_flags & 0x0C) == 0`.
- Unselected side fields on the wire are zero-filled by the sender.

### 2.4 DualSense Effect Mode Reference

The 11-byte per-trigger block (`[type, param[0..9]]`) is passed through verbatim from the Windows game to the physical DualSense controller (zero lossy translation on USB/SDL3 clients):

| Mode Byte | Effect | Notes |
| --- | --- | --- |
| `0x00` | No-op / Unchanged | Does not actively retract a latched motor on some firmware; do not use for teardown reset. |
| `0x05` | **Off (Reset)** | Actively releases trigger motor back to neutral rest position. Used on teardown/init reset. |
| `0x01` | Continuous Resistance | `param[0]` = start position (`0..255`), `param[1]` = force (`0..255`). |
| `0x02` | Section Resistance | `param[0]` = start, `param[1]` = end, `param[2]` = force. |
| `0x21` | Feedback (10-zone) | 10-zone resistance curve encoded in `param[0..5]`. |
| `0x22` | Bow | Snap-back resistance with start/end/force/snap-force. |
| `0x23` | Galloping | Dual-pulse rhythmic trigger effect. |
| `0x25` | Weapon (Semi-auto) | Resistance zone with crisp release break-point (`param[0..2]`). |
| `0x26` | Vibration (10-zone) | Frequency (`param[0]`) + 10-zone amplitude curve. |
| `0x27` | Machine | Dual-amplitude reciprocating vibration effect. |

### 2.5 Extensibility Alignment
Other DualSense/Xbox HID feedback channels that do not require USB audio already have dedicated Sunshine control opcodes in `src/stream.cpp`:
- `0x5500`: Trigger rumble (`IDX_RUMBLE_TRIGGER_DATA`, for Xbox impulse triggers)
- `0x5502`: RGB lightbar (`IDX_SET_RGB_LED`, already active on Host + Android)
- `0x5504`: Player indicator LEDs (`IDX_SET_PLAYER_LEDS`)

---

## 3. Host Engine Design (`src/platform/windows/` & `src/stream.cpp`)

### 3.1 Activation Conditions
Adaptive triggers flow automatically when:
1. Windows Host is using `SideLanternHID` (`gamepad_driver = "sidelantern_hid"`).
2. The allocated virtual slot profile is `profile_e::dualsense`, which occurs when:
   - `gamepad = "auto"` and the client reports `LI_CTYPE_PS` (which Android `DualSenseController` reports), **or**
   - `gamepad = "ds5"` / `"dualsense"`.

### 3.2 Extraction, Per-Side Deduplication & Rebind Replay
PC games frequently rewrite the entire 48-byte DualSense Output Report `0x02` at 60–250 Hz with `valid_flag0 = 0x0F` even when only rumble intensities changed and trigger parameters are identical.

In `src/platform/windows/sidelantern_hid_reports.{h,cpp}` (pure cross-platform C++ covered by `test_win_sidelantern_hid`):
1. `decode_output_report()` extracts `has_right_trigger_effect` (`eff[10..20]`) and `has_left_trigger_effect` (`eff[21..31]`) for both USB Report `0x02` and BT Report `0x31`.
2. `rumble_led_dedup_t::filter_adaptive_triggers(evt)` compares each side independently against its last forwarded 11-byte block (`m_last_left_trigger`, `m_last_right_trigger`):
   - Emits `DS_EFFECT_LEFT_TRIGGER` (`0x08`) only if `has_left_trigger_effect` is true and the 11 bytes changed (or first update).
   - Emits `DS_EFFECT_RIGHT_TRIGGER` (`0x04`) only if `has_right_trigger_effect` is true and the 11 bytes changed (or first update).
   - Returns an empty `adaptive_trigger_update_t` (`event_flags == 0`) when neither side changed, avoiding redundant ENet packets and USB write contention.
3. `make_adaptive_triggers_feedback(client_idx, update)` constructs `platf::gamepad_feedback_msg_t::make_adaptive_triggers(...)`, splitting each 11-byte block into `type = block[0]` and `payload = block[1..10]`.
4. **Rebind Replay**: On `sidelantern_hid_t::rebind_gamepad()`, snapshot any cached trigger state via `snapshot_adaptive_triggers()` before `dedup.reset()`. If non-empty and the rebound `feedback_queue` is valid, restore the cached trigger state into `dedup` and immediately emit one `set_adaptive_triggers` message so a client reconnecting mid-game regains the active trigger feel without waiting for the game to change weapon/state.

### 3.3 `src/platform/windows/sidelantern_hid_client.cpp` & `src/stream.cpp`
- In `sidelantern_hid_t::output_reader_loop()`: run `filter_adaptive_triggers(decoded)` under `state_mutex`, and raise `make_adaptive_triggers_feedback(client_idx, trigger_update)` on `fb_queue` outside the lock alongside rumble and RGB LED feedback.
- In `src/stream.cpp`: `send_feedback_msg()` already serializes `set_adaptive_triggers` into `control_adaptive_triggers_t` (`0x5503`); add a `BOOST_LOG(verbose)` line matching rumble/LED logging for diagnostics.

---

## 4. Android Client Design (Stage 1)

### 4.1 Native JNI Bridge (`clients/android/app/src/main/jni/moonlight-core/callbacks.c`)
- Lookup static method `MoonBridge.bridgeClSetAdaptiveTriggers(SBBB[B[B)V` during `MoonBridge_init`.
- Register `.setAdaptiveTriggers = BridgeClSetAdaptiveTriggers` in `BridgeConnListenerCallbacks`.
- Inside `BridgeClSetAdaptiveTriggers(uint16_t controllerNumber, uint8_t eventFlags, uint8_t typeLeft, uint8_t typeRight, uint8_t *left, uint8_t *right)`:
  - Allocate `jbyteArray leftArray` and `jbyteArray rightArray` of length `DS_EFFECT_PAYLOAD_SIZE` (`10`), copying bytes when the C pointer is non-null.
  - Cast integer arguments to `(jshort)` / `(jbyte)` to satisfy Android CheckJNI for unsigned values `>= 128` (e.g. `0x80..0xFF`).
  - Invoke `CallStaticVoidMethod`.
  - **Mandatory**: Call `(*env)->DeleteLocalRef(env, leftArray)` and `(*env)->DeleteLocalRef(env, rightArray)` unconditionally after the call! `BridgeClSetAdaptiveTriggers` executes on `moonlight-common-c`'s persistent native `asyncCallbackThread`, so leaking local refs would crash the process with JNI local reference table overflow after ~256 trigger updates.

### 4.2 Java Dispatch Chain
1. **`MoonBridge.java`**:
   - Export `DS_EFFECT_PAYLOAD_SIZE = 10`, `DS_EFFECT_RIGHT_TRIGGER = 0x04`, `DS_EFFECT_LEFT_TRIGGER = 0x08`.
   - Add `bridgeClSetAdaptiveTriggers(...)` forwarding to `connectionListener.setAdaptiveTriggers(...)`.
2. **`NvConnectionListener.java`**:
   - Add `void setAdaptiveTriggers(short controllerNumber, byte eventFlags, byte typeLeft, byte typeRight, byte[] left, byte[] right);`.
3. **`Game.java`**:
   - Implement `setAdaptiveTriggers(...)` delegating to `controllerHandler.handleSetAdaptiveTriggers(...)`.
   - Forward inside `GenerationConnectionListener.setAdaptiveTriggers(...)` guarded by `if (isCurrent())`.
4. **`ControllerHandler.java`**:
   - Add `handleSetAdaptiveTriggers(...)`: ignore if `stopped`, snapshot matching `AbstractController` instances for `controllerNumber` under `synchronized (inputLock)`, and invoke `device.setAdaptiveTriggers(...)` outside `inputLock` so USB transfers never block input event processing.
   - In `UsbDeviceContext.destroy()`: invoke `device.resetAdaptiveTriggers()` to release any active trigger effect when the stream ends or controller detaches.
5. **`AbstractController.java`**:
   - Add default no-op methods `setAdaptiveTriggers(byte eventFlags, byte typeLeft, byte typeRight, byte[] left, byte[] right)` and `resetAdaptiveTriggers()` so Xbox, DS4, and Switch Pro USB drivers remain unaffected.

### 4.3 `DualSenseController.java` USB HID Output Report `0x02`
- **Constants**:
  - `VALID_FLAG0_RIGHT_TRIGGER_MOTOR_ENABLE = 0x04`
  - `VALID_FLAG0_LEFT_TRIGGER_MOTOR_ENABLE = 0x08`
  - `RIGHT_TRIGGER_EFFECT_OFFSET = 11`
  - `LEFT_TRIGGER_EFFECT_OFFSET = 22`
  - `TRIGGER_EFFECT_MODE_OFF = 0x05`
- **Pure static `buildAdaptiveTriggerReport(eventFlags, typeLeft, typeRight, left, right)`**:
  - Masks `flags = eventFlags & 0x0C`; returns `null` if `flags == 0`.
  - Allocates 48-byte Report `0x02` (`buf[0] = 0x02`, `buf[1] = (byte) flags`).
  - Does **not** set rumble (`0x01`/`0x02`/`valid_flag2`) or lightbar (`valid_flag1`) bits so DualSense firmware preserves active rumble and LED state.
  - Copies `typeRight` to `buf[11]` and up to 10 bytes of `right` to `buf[12..21]` when `(flags & 0x04) != 0`.
  - Copies `typeLeft` to `buf[22]` and up to 10 bytes of `left` to `buf[23..32]` when `(flags & 0x08) != 0`.
- **Pure static `buildStopReport(useEnhancedRumble)`**:
  - Combines zeroed rumble (`buildRumbleReport(0, 0, useEnhancedRumble)`) + `buf[1] |= 0x0C` + `buf[11] = 0x05` + `buf[22] = 0x05` into one atomic 48-byte report.
- **Lifecycle safety**:
  - `doInit()`: best-effort trigger reset (`0x05` on both sides) to clear any residual state from prior apps.
  - `setAdaptiveTriggers()`: sends `buildAdaptiveTriggerReport(...)` under `outputLock` and tracks per-side active flags (`leftTriggerActive`, `rightTriggerActive`).
  - `resetAdaptiveTriggers()`: if either side is active and driver is not stopped, sends an Off (`0x05`) report for both sides and clears active flags.
  - `sendStopRumble()`: sends `buildStopReport(useEnhancedRumble)` so stopping the USB driver always clears both rumble and adaptive triggers in one transfer.

### 4.4 Android 12+ USB Driver Claiming Note
On Android 12+, the Linux kernel `hid-playstation` driver recognizes DualSense as a system `InputDevice`. By default, `UsbDriverService.shouldClaimDevice()` defers to the kernel driver unless the user enables **"Override native USB gamepad support" (`bindAllUsb`)** in Android settings (along with **"USB driver"**). Users on Android 12+ who want wired DualSense adaptive triggers should enable both options so `DualSenseController` claims the USB HID interface directly.

---

## 5. Stage 2 Design (Desktop `player/` & iOS/tvOS `clients/ios/`)

Implemented alongside Stage 1 using the same `0x5503` wire protocol:

- **Desktop Native Player (`player/` — macOS / Windows / Linux/Steam Deck)**:
  - `GamepadMetadata::has_adaptive_triggers` is enabled for `SDL_GAMEPAD_TYPE_PS5` (DualSense & DualSense Edge).
  - `GamepadFeedbackQueue` tracks left and right trigger state independently so back-to-back single-side updates coalesce cleanly and replay on controller arrival.
  - `build_dualsense_adaptive_trigger_effect()` packs the 47-byte SDL3 `DS5EffectsState_t` payload (right trigger at bytes `10..20`, left trigger at bytes `21..31`, rumble and LED enable flags left `0` so firmware preserves active rumble and lightbar state) and dispatches via `SDL_SendGamepadEffect(pad, effect, 47)` on the SDL main thread.
  - Works over both USB and Bluetooth across macOS/Windows/Linux because SDL3 wraps USB Report `0x02` or BT Report `0x31` + CRC-32 automatically.
  - Guaranteed Off (`0x05`) reset on controller removal, connection stop, and SDL session shutdown whenever either trigger is active.
- **iOS / iPadOS / tvOS (`clients/ios/`)**:
  - `Connection.m` registers `ClSetAdaptiveTriggers`, copying the 10-byte `left`/`right` buffers into `NSData` synchronously before crossing queues, routed through `SLStreamAttemptCallbackProxy` generation fencing -> `StreamFrameViewController` -> `ControllerSupport`.
  - `SLDecodeDualSenseAdaptiveTriggerEffect()` in `ControllerSupport.h` translates DualSense modes (`0x00`/`0x05` Off, `0x01` Continuous, `0x02` Section, `0x06` Legacy Vibration, `0x21` 10-zone Feedback, `0x22` Bow, `0x23` Galloping, `0x25` Weapon, `0x26` 10-zone Vibration, `0x27` Machine) into normalized Apple `GCDualSenseAdaptiveTrigger` commands, using native 10-zone positional APIs on iOS/tvOS 15.4+ with automatic scalar fallbacks for iOS/tvOS 15.0–15.3 and strict `endPosition > startPosition` guards for Weapon mode.
  - Automatically releases triggers (`setModeOff`) on disconnect, stream cleanup, and iOS background entry (restoring cached effects upon returning to foreground during Tier 1 grace).

---

## 6. Verification Plan (Stage 1)

1. **Host C++ Unit Tests (`test_sunshine --gtest_filter=WinSideLanternHidTest.*`)**:
   - Verify `decode_output_report` for DualSense USB `0x02` and BT `0x31` (left-only, right-only, both, truncated, rumble+trigger combined).
   - Verify `filter_adaptive_triggers` per-side deduplication (suppress identical repeats, forward only the changed side when one side changes, allow reset back to `0x05`).
   - Verify `make_adaptive_triggers_feedback` strictly maps left/right without swapping (`type_left` from `left_trigger_effect[0]`, `type_right` from `right_trigger_effect[0]`, `left[0..9]` from `[1..10]`, `right[0..9]` from `[1..10]`).
   - Verify `snapshot_adaptive_triggers` + `reset` + `restore_adaptive_triggers` rebind replay flow.
2. **Android JVM Unit Tests & NDK Build**:
   - `./gradlew testNonRootDebugUnitTest` covering `DualSenseControllerTest` (left-only, right-only, both, flag masking/no-op, null/short/oversized param arrays, `buildResetTriggersReport` and `buildStopReport` legacy & enhanced, non-clobbering of rumble/LED flags).
   - `./gradlew assembleNonRootDebug` verifying NDK compilation of `callbacks.c` against `moonlight-common-c` (`Limelight.h`) and full APK packaging.
3. **Real Hardware E2E Verification (Pending Windows + Android Physical Test)**:
   - Windows host running `SideLanternHID` (`gamepad_driver = "sidelantern_hid"`, `gamepad = "auto"` or `"ds5"`).
   - Android phone connected to PS5 DualSense via USB-C with "USB driver" + "Override native USB gamepad support" enabled.
   - Test with an adaptive-trigger-aware PC game (e.g., *Marvel's Spider-Man Remastered*, *Ratchet & Clank: Rift Apart*, *Cyberpunk 2077*, or *DualSenseX* / *DSX* trigger test) verifying L2/R2 effects, coexistence with rumble & RGB lightbar, and automatic trigger release upon exiting stream.
