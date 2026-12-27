# Multi-Virtual-Display Engine & Mobile UX Spec

**Date:** 2026-12-27
**Status:** Accepted
**Scope:** Host Engine (Windows `SideLanternVDD`, macOS `CGVirtualDisplay`, Capture Pool, RTSP/HTTPS) & Mobile UX Contract (iOS / Android)

## 1. Goals

- Allow multiple concurrent paired clients to stream independent displays on capable hosts:
  - Multiple `extend` virtual displays simultaneously (one deterministic virtual display per client).
  - Concurrent `primary` + one or more `extend` virtual displays (e.g., local player on host monitor while a tablet uses an extended monitor).
  - Multiple co-op clients sharing the `primary` display capture without mutating host resolution/HDR.
- Keep `secondary` (dim-primary) vs `primary` strictly mutually exclusive (the sole true physical conflict); `secondary` supports sharing across clients and coexists with independent `extend` virtual displays.
- Preserve 100% backward compatibility with vanilla Moonlight clients and older SideLantern clients.

## 2. Host Capability & `/sidelantern/v1/stream-modes` XML v1 Contract

All changes are **strictly additive**:

- Keep `version="1"`, `status_code="200"`, all existing root attributes (`join_current`, `manual_video_version`, `clipboard_version`, `clipboard_enabled`, `mic_version`, `mic_enabled`, `mic_driver_ready`, `mic_auto_trigger`), and the exact 3 `<mode id="primary|secondary|extend" .../>` children.
- Add root attributes:
  - `multi_virtual_display="1|0"` — `1` when Windows `SideLanternVDD` is installed/ready or macOS `CGVirtualDisplay` is available at runtime; `0` otherwise (including legacy single-display MttVDD hosts).
  - `active_sessions="<uint>"` — total active RTSP streaming sessions (including active connecting sessions).
  - `primary_active="1|0"` — `1` when at least one active session is streaming the physical `primary` display or a legacy session with omitted `sidelantern_mode`.
  - `primary_viewers="<csv>"` — comma-separated paired client names watching `primary`, capped to 128 characters, empty when `primary_active="0"`.
  - `secondary_active="1|0"` — `1` when at least one active session is streaming `secondary` (dim-primary).
  - `secondary_viewers="<csv>"` — comma-separated paired client names watching `secondary`, capped to 128 characters, empty when `secondary_active="0"`.

### Mode Availability on `multi_virtual_display="1"` Hosts

True physical conflict is strictly **`primary` ↔ `secondary`**:

| Active State | `extend` | `primary` | `secondary` |
| --- | --- | --- | --- |
| Idle (`active_sessions=0`) | `available="1"`, `is_virtual="1"` | `available="1"` | `available="1"` (when primary exists) |
| `primary` active | `available="1"`, `is_virtual="1"` | `available="1"` (joins existing primary) | `available="0"`, `reason="capture_busy"` |
| `extend` active (no primary/secondary) | `available="1"`, `is_virtual="1"` | `available="1"` | `available="1"`, `is_virtual="1"` (disables physical displays only; keeps sibling `extend` displays alive) |
| `secondary` active | `available="1"`, `is_virtual="1"` (coexists; physical primary stays off) | `available="0"`, `reason="capture_busy"` | `available="1"`, `is_virtual="1"` (shares existing `secondary` capture & claim) |

On `multi_virtual_display="0"` hosts, existing `join_current="1"` single-capture semantics remain unchanged.

## 3. `/launch` & `/resume` Join Policy Contract

Additive query parameter:

```text
sidelantern_join_policy=<default|join|takeover>
```

Duplicate or unknown values are rejected with HTTP `400` and `sidelantern_reason="unknown_join_policy"`.

### Behavior by `sidelantern_mode`

- **`sidelantern_mode=extend` on `multi_virtual_display="1"` hosts**:
  - **Never** force-joins another client's display (`join_current`).
  - Attaches or reuses **this** client's own deterministic virtual display keyed by `client_id` (`client_uuid`, falling back to Moonlight `uniqueid`).
  - Runs an independent capture thread, display handle, and encoder pipeline even when `/resume` is called while another client is streaming `primary`, `secondary`, or another `extend` display.
  - When `secondary` is active, extends alongside the active `secondary` virtual display without re-enabling the physical primary or touching `secondary` recovery state.
- **`sidelantern_mode=primary` (or legacy omitted mode)**:
  - When `primary_active="1"`:
    - `takeover`: terminates **only** sessions currently on `primary` (never touching independent `extend` virtual display sessions), then starts the new session on `primary`.
    - `default` / `join`: joins the existing `primary` capture (via `current_primary_capture_display()`, never joining an `extend` display) without mutating host resolution or HDR (preserving local co-op sessions).
  - Rejected with HTTP `503` `capture_busy` when a `secondary` session is active.
- **`sidelantern_mode=secondary`** (dim-primary virtual display):
  - Rejected with HTTP `503` `capture_busy` only when `primary_active="1"` (or on `multi_virtual_display="0"` hosts when any session is active).
  - When `extend` virtual displays are already active, attaches `secondary` and turns off **only** physical displays while keeping sibling `extend` virtual displays active; when the last `secondary` claim releases while `extend` claims remain, physical displays are re-enabled without tearing down sibling `extend` monitors.
  - When another `secondary` session is already active:
    - `takeover`: terminates **only** `secondary` sessions (never touching sibling `extend` sessions).
    - `default` / `join`: shares the existing active `secondary` virtual display and `display_claim` `shared_ptr` (independent encoder + gamepads, no resolution/HDR change; physical primary restores only when the last viewer leaves).

## 4. Host Engine Architecture

### 4.1 Multi-Instance Virtual Displays
- **Windows `SideLanternVDD`**: keyed map (`client_key -> shared_ptr<active_sidelantern_vdd_t>`) with per-display active claims. Each client derives a deterministic RFC 4122 UUID v5 `MonitorGuid`, EDID serial, and sanitized EDID name, and retains an independent driver handle and watchdog heartbeat. Adding display #2 extends CCD alongside display #1; releasing display #1 removes only its `TargetId` and never reverts host topology until the last claim releases. Physical-display safety checks guard every removal. Desktop `/api/virtual-display` uses a dedicated `"sidelantern-desktop-manual"` key; legacy MttVDD keeps single-display fallback.
- **macOS `CGVirtualDisplay`**: keyed map of `CGVirtualDisplay` instances (`key -> display_instance_t`) with deterministic per-key serial numbers so macOS preserves arrangement and scaling per client. Keyed device IDs use `macos-virtual-sidelantern:<key>` while the empty key preserves `macos-virtual-sidelantern` for manual toggle and backward compatibility. `disable(key)` tears down only that instance. `secondary_display` remains strictly single-session and exclusive.

### 4.2 Per-Display Capture Pool
- Capture threads are pooled by resolved capture `output_name` (empty normalized to a default primary key):
  - Sessions sharing an `output_name` share one capture thread and one display capture instance, fanning frames out to each session's encoder.
  - Sessions targeting different `output_name` values run completely independent capture threads, display handles, and encoders.
  - Releasing the last subscriber for an `output_name` tears down only that pool entry; sibling capture pools keep running undisturbed.
- On macOS, when more than one subscriber shares an `SCCapture` / `AVVideo` stream, newly joining `vt_encoder` sessions must not reconfigure the shared capture stream's resolution, frame rate, or pixel format; each encoder scales independently via `scale_pixel_buffer`.

### 4.3 Multi-Pending RTSP Launch Queue & Targeted Takeover
- RTSP uses a bounded queue of pending launch tickets (keyed by `launch_session->id`, each with its own `ping_timeout` expiry) so concurrent clients launching within the same second never collide with HTTP/RTSP `409 Conflict`.
- Each active session retains `(stream_mode, required_display_id, output_name, client_identity)` to power `active_session_summary()` and `terminate_primary_sessions()`.

## 5. Mobile UI Option A Summary

The mobile host detail screen (iOS & Android) adopts the Option A layout when connected to a SideLantern host:

1. **Virtual Display Hero Card** — primary 1-tap connect with zero popups, plus a top-right pill toggle between **Extended** (`extend`) and **Dim Primary** (`secondary`, disabled/explained when `capture_busy`).
2. **Primary Display Compact Row** — positioned directly below the hero card for 1-tap connect; shows a **conflict-only 3-choice sheet** when `primary_active="1"` (Join Co-op / Take Over Primary / Use Virtual Display Instead).
3. **2-Column Utility Strip** — clean side-by-side **File Transfer** and **All Apps** actions.
4. **Per-App Launch Target Preference** — remembers each app's preferred display mode with long-press override.
5. **Vanilla Host Fallback** — hides SideLantern-only virtual-display controls when `/sidelantern/v1/stream-modes` is unavailable and falls back to standard Moonlight launch behavior.
