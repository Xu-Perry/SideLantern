# SideLantern Virtual Gamepad Custom Macro Buttons

- **Date**: 2026-12-23
- **Status**: Implementing
- **Scope**: iOS / iPadOS Client (`clients/ios/`), Android Client (`clients/android/`). No host protocol or CoreData schema changes.

---

## 1. Goals & Motivation

Modern action RPGs and console-ported PC games (for example, Path of Exile 2's `L2 + X/A/B/Y` secondary skill bar or multi-button combo rotations) frequently require holding a shoulder/trigger modifier while tapping face buttons, or executing timed multi-button sequences. On mobile touchscreens, multi-finger claw grips are awkward and error-prone.

Custom Macro Buttons extend SideLantern's customizable Virtual Gamepad Layout with user-defined on-screen macro buttons:

1. **Chord Macros**: Press and hold a simultaneous combination of buttons (e.g. `L2 + X`) with optional modifier-lead timing so games that require the modifier to register before the primary button work reliably.
2. **Sequence Macros**: Execute an ordered multi-step sequence of single buttons or combos with per-step hold and inter-step delay durations, optional repeat-while-held looping, and re-tap interruption.
3. **Zero CoreData / Host Protocol Risk**: Persist macros inside the existing `VirtualGamepadProfile` JSON (`NSUserDefaults` on iOS, `SharedPreferences` on Android) with full backward compatibility for existing v1 layouts.
4. **Source Button Decluttering**: Optionally hide the native on-screen buttons referenced by a macro on save without deleting them from the profile, so players can restore them anytime in the layout editor.
5. **Safe Concurrency & Teardown**: Ref-count active macro inputs and merge them cleanly with native virtual gamepad inputs, guaranteeing no shared button is prematurely released and no button is ever stuck on cancel, disconnect, backgrounding, or entering the layout editor.

---

## 2. Backward-Compatible JSON Schema

Macros are stored in an optional `macros` array inside each orientation profile (`profiles.landscape` and `profiles.portrait`) of the existing `version: 1` `VirtualGamepadLayout` JSON document.

- Existing v1 JSON payloads that omit `macros` load cleanly with `macros = []`.
- Each orientation profile (`landscape`, `portrait`) maintains its own independent `macros` list (maximum **12** macros per profile; additional entries beyond 12 are ignored on load and rejected on add).
- Layout schema `version` remains `1`.

### 2.1 Profile Example

```json
{
  "version": 1,
  "profiles": {
    "landscape": {
      "globalOpacity": 0.85,
      "preset": "custom",
      "elements": { "...": "..." },
      "macros": [
        {
          "id": "5b1c2d3e-4f5a-6b7c-8d9e-0f1a2b3c4d5e",
          "label": "副技能1",
          "mode": "chord",
          "chordInputs": ["l2", "x"],
          "modifierLeadMs": 40,
          "steps": [],
          "repeatWhileHeld": false,
          "hideSourceButtons": true,
          "cx": 0.72,
          "cy": 0.42,
          "scale": 1.0,
          "opacity": null,
          "visible": true
        },
        {
          "id": "9a8b7c6d-5e4f-3a2b-1c0d-9e8f7a6b5c4d",
          "label": "连招",
          "mode": "sequence",
          "chordInputs": [],
          "modifierLeadMs": 40,
          "steps": [
            { "inputs": ["l2", "b"], "holdMs": 60, "delayAfterMs": 100 },
            { "inputs": ["x"], "holdMs": 60, "delayAfterMs": 100 }
          ],
          "repeatWhileHeld": false,
          "hideSourceButtons": false,
          "cx": 0.62,
          "cy": 0.42,
          "scale": 1.0,
          "opacity": 0.9,
          "visible": true
        }
      ]
    },
    "portrait": {
      "globalOpacity": 0.85,
      "preset": "default",
      "elements": { "...": "..." },
      "macros": []
    }
  }
}
```

### 2.2 Macro Button Fields

| Field | Type | Constraints / Default | Description |
| --- | --- | --- | --- |
| `id` | `string` | Non-empty unique ID; auto-generated UUID if absent/blank | Stable identifier for runtime touch tracking, sequence interruption, and editor selection. |
| `label` | `string` | Trimmed, **1–8** characters; fallback `"Macro"` | Visible caption rendered on the macro button. |
| `mode` | `string` | `"chord"` \| `"sequence"`; default `"chord"` | Execution mode. |
| `chordInputs` | `string[]` | Canonical tokens, deduplicated preserving order | Tokens pressed together when `mode == "chord"`. |
| `modifierLeadMs` | `integer` | Clamped **`0..100`**, default **`40`** | Configurable lead/trail delay in ms when an input set mixes modifier and non-modifier tokens (`0` = simultaneous). Existing saved/imported macros with values in `0..100` (e.g. legacy `20ms` or `0ms`) preserve their exact stored value; newly created macros default to `40ms`. |
| `steps` | `Step[]` | Up to **12** steps; extra entries truncated | Ordered sequence steps when `mode == "sequence"`. |
| `repeatWhileHeld` | `boolean` | Default `false` | When `true` in `"sequence"` mode, loops from step 0 while the button remains held. |
| `hideSourceButtons` | `boolean` | Default `false` | When `true`, saving in the editor sets `visible = false` on referenced native elements. |
| `cx` | `number` | Clamped `0.0..1.0`, default `0.5` | Normalized horizontal center inside safe control area. |
| `cy` | `number` | Clamped `0.0..1.0`, default `0.5` | Normalized vertical center inside safe control area. |
| `scale` | `number` | Clamped `0.6..1.8`, default `1.0` | Size multiplier matching native layout elements. |
| `opacity` | `number \| null` | Clamped `0.05..1.0`, or `null` to inherit `globalOpacity` | Per-macro opacity override. |
| `visible` | `boolean` | Default `true` | Visibility toggle; hidden macros are excluded from rendering and hit-testing. |

### 2.3 Sequence Step Fields

| Field | Type | Constraints / Default | Description |
| --- | --- | --- | --- |
| `inputs` | `string[]` | Canonical tokens, deduplicated preserving order | One or more tokens pressed for this step (supports single buttons or combos). |
| `holdMs` | `integer` | Clamped **`20..2000`**, default **`60`** | Duration the full step input set remains pressed. |
| `delayAfterMs` | `integer` | Clamped **`0..3000`**, default **`100`** | Wait duration after all tokens in the step are released before starting the next step (or next loop). |

Malformed entries (non-object macros, non-numeric or boolean numbers, unknown tokens) are sanitized gracefully without discarding the rest of the profile.

### 2.4 Custom Named Presets (`customPresets` & `activeCustomPresetId`)

To support per-game virtual gamepad layouts (e.g. `"PoE 2"`, `"Monster Hunter"`, `"Default"`) with independent native button layouts, hidden controls, and custom macro sets, the `version: 1` `VirtualGamepadLayout` / `VirtualGamepadLayoutDocument` JSON document adds two optional top-level fields:

```json
{
  "version": 1,
  "profiles": {
    "landscape": { "...": "..." },
    "portrait": { "...": "..." }
  },
  "activeCustomPresetId": "preset_a1b2c3d4",
  "customPresets": [
    {
      "id": "preset_a1b2c3d4",
      "name": "PoE 2",
      "landscape": { "...": "..." },
      "portrait": { "...": "..." }
    }
  ]
}
```

| Field | Type | Constraints / Default | Description |
| --- | --- | --- | --- |
| `activeCustomPresetId` | `string \| null` | Nullable; default `null` | ID of the currently active named preset, or `null` when using an unnamed layout or built-in template. Cleared to `null` on load if it does not match any entry in `customPresets`. |
| `customPresets` | `CustomPreset[]` | Maximum **12** entries; default `[]` | User-saved named presets persisted in the existing `NSUserDefaults` / `SharedPreferences` layout blob. |
| `customPresets[].id` | `string` | Unique non-empty trimmed string (e.g. `"preset_<uuid8>"`) | Stable identifier; auto-generated if absent/blank on load; duplicate IDs skipped preserving first occurrence. |
| `customPresets[].name` | `string` | Trimmed, **1–24** characters (CJK IME safe); fallback `"Preset"` | Display name shown in the editor preset menu, profile badge, and in-stream sidebar quick switcher. |
| `customPresets[].landscape` | `VirtualGamepadProfile` | Deep snapshot (elements + macros) | Saved landscape profile for this preset. |
| `customPresets[].portrait` | `VirtualGamepadProfile` | Deep snapshot (elements + macros) | Saved portrait profile for this preset. |

- **Backward Compatibility**: Existing saved layouts omitting `customPresets` and `activeCustomPresetId` load cleanly with `customPresets = []` and `activeCustomPresetId = null`.
- **Built-in Templates vs. Reset**: Applying a built-in template (`default`, `compact`, `fps_action`/`fps`, `minimal`) preserves existing `macros` on that orientation's profile and clears `activeCustomPresetId = null`. Explicit profile Reset restores the default template and clears macros on that orientation.
- **Immediate Preset Persistence & Unsaved-Changes Guard**: Saving, updating, or deleting a named custom preset from the layout editor persists `customPresets` immediately to the layout store so saved presets are never lost if the user cancels the editor. Canceling the editor with unsaved active-layout changes prompts a 3-way confirmation (**Save & Exit** / **Discard** / **Keep Editing**).

### 2.5 Cross-Platform `.slgamepad` Preset File Format (Export / Import)

Custom presets can be shared across iOS and Android devices as UTF-8 JSON files with the `.slgamepad` extension (maximum file size **256 KiB** / `262,144` bytes):

```json
{
  "format": "sidelantern-gamepad-preset",
  "version": 1,
  "name": "PoE 2",
  "exportedAt": "2026-12-23T12:00:00Z",
  "landscape": { "...VirtualGamepadProfile JSON..." },
  "portrait": { "...VirtualGamepadProfile JSON..." }
}
```

| Field | Type | Constraints | Description |
| --- | --- | --- | --- |
| `format` | `string` | MUST equal `"sidelantern-gamepad-preset"` | File magic identifier distinguishing SideLantern preset files from arbitrary JSON. |
| `version` | `integer` | MUST equal `1` (reject `version > 1` or non-integer) | Envelope schema version for forward-compatible validation. |
| `name` | `string` | Trimmed, **1–24** chars (fallback `"Preset"`) | Preset display name. |
| `exportedAt` | `string` | Optional ISO-8601 UTC timestamp (`YYYY-MM-DDTHH:MM:SSZ`) | Export timestamp metadata. |
| `landscape` | `object` | `VirtualGamepadProfile` JSON (elements, macros, opacity, hidden flags) | Landscape orientation profile. At least one of `landscape` or `portrait` MUST be a JSON object. |
| `portrait` | `object` | `VirtualGamepadProfile` JSON (elements, macros, opacity, hidden flags) | Portrait orientation profile. If one orientation is omitted, defaults are used for that orientation. |

- **Validation**: Importers MUST reject payloads exceeding 256 KiB, invalid JSON, missing/wrong `format != "sidelantern-gamepad-preset"`, unsupported `version > 1` (or invalid version), or missing both `landscape` and `portrait` objects, surfacing a clear localized error message.
- **Deduplication on Import**: If `customPresets` already contains a preset with the same `name`, append ` (2)`, ` (3)`, etc. (clamped within 24 characters) and assign a fresh unique `id` (`preset_<uuid8>`).
- **Editor-First Import Flow & Cap Handling**: Importing a `.slgamepad` file loads its `landscape` and `portrait` profiles (including all macros, per-button opacities down to `0.05`, and hidden buttons) directly into the active layout editor draft so users migrating between screen sizes (e.g., phone → tablet) can immediately preview/adjust positions and tap **Save**. If `customPresets` has fewer than 12 entries, the deduplicated preset is also persisted to `customPresets`; if already at the 12-preset cap, the profiles still load into the editor draft and the user is notified clearly.

---

## 3. Canonical Input Tokens & Element Mapping

### 3.1 Canonical Tokens (17)

| Category | Canonical Tokens | Modifier? | Layout Element Key | Default Display Name |
| --- | --- | --- | --- | --- |
| Face buttons | `a`, `b`, `x`, `y` | No | `a`, `b`, `x`, `y` | `A`, `B`, `X`, `Y` (swapped `A↔B`, `X↔Y` when `swapABXY` is enabled) |
| Bumpers & Triggers | `l1`, `r1`, `l2`, `r2` | **Yes** | `l1`, `r1`, `l2`, `r2` | `LB`, `RB`, `LT`, `RT` |
| Stick Clicks | `l3`, `r3` | No | `l3`, `r3` | `L3`, `R3` |
| System | `start`, `select`, `guide` | No | `start`, `select`, `guide` | `Start`, `Select`, `Guide` |
| D-Pad | `dpad_up`, `dpad_down`, `dpad_left`, `dpad_right` | No | `dpad` | `↑`, `↓`, `←`, `→` |

### 3.2 `swapABXY` Semantics

When `swapABXY` is enabled:
- Display names swap `a ↔ b` (`B` / `A`) and `x ↔ y` (`Y` / `X`).
- Runtime emission swaps `a ↔ b` (`B_FLAG` / `A_FLAG`) and `x ↔ y` (`Y_FLAG` / `X_FLAG`) so the emitted Limelight button flag matches the displayed button label and the physical face-button position on screen.

### 3.3 Hide Source Buttons Helper

`hideSourceElementsForMacro(macro, profile)`:
- Collects all referenced canonical tokens (`chordInputs` for `"chord"`, union of all `step.inputs` for `"sequence"`).
- Maps each token to its canonical layout element key (`dpad_up/down/left/right → dpad`, all other tokens 1:1).
- Sets `element.visible = false` on each matching element in `profile.elements` without deleting the element entry, allowing one-tap restoration from the editor's hidden controls bar.

---

## 4. Execution Semantics

### 4.1 Modifier-Lead Timing

Given an input set `S` and `lead = clamp(modifierLeadMs, 0, 100)`:
- Partition `S` into modifier tokens `M = S ∩ {l1, r1, l2, r2}` and primary tokens `P = S \ M`.
- **Mixed set (`M ≠ ∅` and `P ≠ ∅` and `lead > 0`)**:
  - **Press**: Acquire `M` at `t = 0`; schedule acquisition of `P` at `t = +lead`.
  - **Release**: Release `P` first (subject to Chord Mode's `60ms` minimum hold floor in §4.2), then schedule release of `M` at `+lead`.
- **Homogeneous set (`M == ∅` or `P == ∅`) or `lead == 0`**:
  - **Press**: Acquire all tokens in `S` immediately at `t = 0`.
  - **Release**: Release all tokens in `S` together (subject to Chord Mode's `60ms` minimum hold floor in §4.2).

Example (`l2 + x`, `modifierLeadMs = 40`):
- Touch down at `t = 0`: `LT = 255` (`l2` down).
- At `t = 40ms`: `X_FLAG` set (`x` down while `LT = 255`).
- Touch up at `t = 120ms`: `X_FLAG` cleared (`x` up while `LT = 255`).
- At `t = 160ms`: `LT = 0` (`l2` up).

### 4.2 Chord Mode

Chord macros enforce a **`60ms` minimum primary hold floor** (`CHORD_MIN_PRIMARY_HOLD_MS = 60`, ~3–4 frames at 60 fps) so quick taps never drop the primary button before a game polls controller state:
- **Press**:
  - **Seamless rapid re-tap during modifier-release tail**: If the previous run for the same `macro.id` has already released its primaries and is solely waiting in its trailing `modifierLeadMs` timer (`inModifierReleaseTail == true`) AND every required modifier token in the new press is already held (by the previous run or another active macro ref-count), cancel the trailing timer inside a batched update so modifiers stay continuously held with zero release flicker and press `P` **immediately** (`0ms` redundant modifier-lead wait, setting `primariesPressed = true` and `primariesPressedAtMs = now`). The new run still retains `modifierLeadMs` for its own trailing release.
  - Otherwise, if a previous execution exists for the same `macro.id`, cancel it and release its held tokens before acquiring the new press (batched so shared modifiers stay seamlessly held without flicker), then execute Press per §4.1.
- **Release**:
  - **Before `modifierLeadMs` elapses (quick tap `< lead`)**: Do **not** cancel the pending `P` press timer; mark `releasePending = true`. When the lead timer fires, acquire `P`, hold `P` for `60ms`, then release `P` and trail `M` by `modifierLeadMs`.
  - **After `P` pressed, held `< 60ms`**: Defer `P` release by `60 - (nowMs - primariesPressedAtMs)` ms, then trail `M` by `modifierLeadMs` (if lead is active).
  - **After `P` pressed, held `>= 60ms`**: Release `P` immediately on lift (zero added latency), then trail `M` by `modifierLeadMs` (if lead is active).
  - **No-lead chords (`modifierLeadMs == 0` or homogeneous set)**: Apply the same `60ms` minimum hold floor on ultra-quick taps (`< 60ms`) and release immediately when held `>= 60ms`.
- **Cancel (`cancelAll()` / `cancelMacro()`)**: Immediately invalidate any pending press/release timer and release all tokens currently held by this macro instance with zero stuck buttons.

### 4.3 Sequence Mode

- **Press**:
  - If the same `macro.id` is already executing a sequence, **cancel and stop** it immediately (re-tap to interrupt) and release every token currently held by that sequence. Do not restart.
  - Otherwise, filter `steps` to those containing at least one valid canonical token. If non-empty, mark the sequence active with `isHeld = true` and start step `0`.
- **Per-Step Lifecycle** (step `i` with `inputs`, `holdMs`, `delayAfterMs`):
  1. Press `inputs` using §4.1 modifier-lead (`lead = (M ≠ ∅ && P ≠ ∅) ? modifierLeadMs : 0`).
  2. Once all tokens of step `i` are down (`t + lead`), hold for `holdMs`.
  3. Release `inputs` using §4.1 modifier-lead (`P` up at `t + lead + holdMs`, `M` up at `t + lead + holdMs + lead`).
  4. Once all tokens of step `i` are released:
     - If `repeatWhileHeld == true` and `isHeld == false`: stop cleanly and finish the sequence.
     - Else if `i + 1 < N`: wait `delayAfterMs`, then start step `i + 1`.
     - Else (`i == N - 1`):
       - If `repeatWhileHeld == true` and `isHeld == true`: wait `delayAfterMs`, re-verify `isHeld == true`, and loop from step `0`.
       - Else: finish the sequence cleanly.
- **Release**:
  - Mark `isHeld = false`.
  - If `repeatWhileHeld == true` and the sequence is currently waiting in `delayAfterMs` (between steps or before looping), cancel the delay timer and finish immediately. Otherwise let the in-flight step complete its release cleanly so no button is ever stuck.
  - If `repeatWhileHeld == false`, releasing the finger allows the one-shot sequence to complete remaining steps naturally (still interruptible by re-tap or `cancelAll`).

---

## 5. Ref-Counted State Merging & Lifecycle Teardown

### 5.1 Ref-Counted Merging

The macro engine maintains:
- Per-token macro reference counts `macroRefCount[token] >= 0` (incremented only when a macro instance acquires a token, decremented only for tokens recorded in that instance's own `heldTokens` set).
- Native virtual controller button bitmask (`nativeButtonFlags`) and trigger values (`nativeLeftTrigger`, `nativeRightTrigger` in `0..255`).

Effective output sent to the Limelight controller:
- `effectiveButtonFlags = nativeButtonFlags | macroButtonFlags`
- `effectiveLeftTrigger = max(nativeLeftTrigger, macroRefCount["l2"] > 0 ? 255 : 0)`
- `effectiveRightTrigger = max(nativeRightTrigger, macroRefCount["r2"] > 0 ? 255 : 0)`

This guarantees:
- Two concurrent macros sharing a modifier (e.g., `l2 + x` and `l2 + y`) keep `l2` held until both release it.
- Pressing and releasing a macro containing `l2` while the user holds the native `L2` button never clears `LT`.
- Pressing and releasing a native button while a macro holds the same button never clears the macro's hold.

### 5.2 Mandatory `cancelAll()` Teardown

`cancelAll()` immediately invalidates every pending macro timer, releases every macro-held token (`macroRefCount -> 0`), clears active sequence indicators, and emits the updated merged output state.

Clients MUST invoke `cancelAll()` on:
- Touch cancellation (`touchesCancelled` / `ACTION_CANCEL`)
- Hiding or disabling on-screen controls (`OnScreenControlsLevelOff`)
- Entering the virtual gamepad layout editor
- App resigning active / entering background
- Stream disconnect, reconnection, or view teardown / `dealloc`

---

## 6. Touch Isolation & UI Guidelines

- **Touch Isolation**: All visible macro button frames (and their dead-zone padding) MUST participate in on-screen control hit-testing (`shouldClaimPoint:`, `isPointOnInteractiveControl:`, `ownsTouch:`, `nonControlTouchesFromEvent:` on iOS; equivalent touch routing on Android) so touching a macro button never leaks into trackpad or touchscreen cursor input.
- **Visual Distinction**: Macro buttons render as high-contrast dark translucent pills/circles with a subtle emerald accent border (`#34D399`), pressed highlight feedback, and an active border pulse while a sequence is running.
- **Layout Editor**: Macro buttons support direct selection, dragging within safe bounds, scaling, opacity adjustment (`5%–100%`, auto-focusing the selected button's per-button opacity with a one-tap **Inherit / 跟随全局** reset when overridden, and returning to Global when deselected), hiding/restoring, creation (`+ Macro`), editing (`Edit Macro`), deletion (`Delete Macro`), and `.slgamepad` preset export/import.
