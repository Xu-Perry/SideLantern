# Unified Mesh Listen Port Strategy Spec

Date: 2026-12-24
Branch: `Xu-Perry/feat-mesh-listen-port-phase1`

## 1. Goals & Product Decisions

Unify underlay P2P listening port selection across both mesh engines (**Tailscale** and **EasyTier**) and both device classes (**Desktop** and **Mobile**) so users get predictable firewall/NAT-forwarding ports without out-of-the-box conflicts:

- **Fixed default port per engine and device class** — avoids official Tailscale (`41641`) and EasyTier (`11010`/`11011`), and offsets desktop vs mobile by `1` so a PC + phone on the same Wi-Fi/router do not collide out of the box.
- **Automatic fallback to OS ephemeral port `0` on conflict** — networking never fails to start just because the default or configured port is occupied.
- **Optional user-configured custom listen port** — blank/`0`/omitted uses the platform default; valid custom range is `1024..=65535`.
- **Observable runtime state** — every engine reports the active bound port and a boolean fallback flag so desktop (and mobile in Phase 2) UI can display the active port and clearly warn users when fallback occurred.

Phase 1 covers this spec, the four native engines (`tsnet`, `tsnet-mobile`, `easytier`, `easytier-mobile`), and the Desktop Electron control plane/UI. Mobile app integration (`clients/ios/`, `clients/android/`) is Phase 2 after mobile native archives are rebuilt.

## 2. Default Ports & Validation Rules

| Engine | Platform | Protocol | Default Port | Valid Custom Range |
| --- | --- | --- | --- | --- |
| Tailscale (`tsnet`) | Desktop | UDP | `41642` | `1024..=65535` |
| Tailscale (`tsnet-mobile`) | Mobile | UDP | `41643` | `1024..=65535` |
| EasyTier (`easytier`) | Desktop | UDP + TCP | `11012` | `1024..=65535` |
| EasyTier (`easytier-mobile`) | Mobile | UDP + TCP | `11013` | `1024..=65535` |

### Custom Port Rules

- `0`, omitted, `null`, or empty string (`""`) selects the platform default port above.
- Valid custom range is **`1024..=65535`** (inclusive).
- Out-of-range values (`< 0`, `1..=1023`, `> 65535`) and non-integer values are rejected at API/config validation boundaries with a descriptive error.
- These listen ports are underlay mesh transport ports and are independent of the GameStream `basePort` (`47989`, derived `basePort-5..basePort+21`).

## 3. Conflict Probe & Fallback Semantics

1. **Resolve target port**: Validate the configured port (or resolve `0` to the platform default).
2. **Pre-start availability probe**:
   - **Tailscale**: Probe `udp4` bind on `:<port>`.
   - **EasyTier**: Probe both `udp` (`0.0.0.0:<port>`) and `tcp` (`0.0.0.0:<port>`) on the same port number. If either protocol is unavailable, treat the port as occupied.
3. **Fallback on conflict**:
   - If the pre-start probe fails, configure the mesh stack to bind port `0` (OS ephemeral) and mark fallback as `true`.
   - **TOCTOU guard**: If startup bind still fails due to a race between probing and binding:
     - **Tailscale (`magicsock`)**: `magicsock` itself handles internal fallback when binding fails; after startup and on status refreshes, read back `magicsock.LocalPort()`. If the bound port is nonzero and differs from the requested fixed port, mark fallback as `true`.
     - **EasyTier**: If `create_native_instance` / `instance.start()` fails with a listener bind error while using a fixed port, retry once with `udp://0.0.0.0:0` + `tcp://0.0.0.0:0` and mark fallback as `true`. Additionally, if `GlobalCtxEvent::ListenerAddFailed` reports a bind failure for the fixed-port listener after async startup, trigger a one-time fallback restart to `0.0.0.0:0` with fallback `true`.
4. **Actual port reporting**:
   - Always expose the active bound port when obtainable from the stack:
     - **Tailscale**: `srv.Sys().MagicSock.GetOK().LocalPort()`
     - **EasyTier**: `node.listeners` (preferring `udp` with nonzero port, falling back to `tcp` with nonzero port, ignoring `ring://`)
   - If fallback occurred and the OS-assigned port is not yet obtainable from the stack, report `0` alongside fallback `true`.

## 4. Per-Engine Wire & API Contracts

### 4.1 Desktop Tailscale (`desktop/native/tsnet/`)

Replaces the previous 8-port hostname-hash picker (`41642-41649`).

- NDJSON `start` command:
  - `wgPort` (`int`, optional, `omitempty`): `0`/omitted = default `41642`; custom `1024..=65535`.
- NDJSON `status` event:
  - `wgPort` (`uint16`, `omitempty`): active bound UDP port (`0` if unavailable/stopped).
  - `wgPortFallback` (`bool`, `omitempty`): `true` when fallback to ephemeral port `0` occurred.

### 4.2 Mobile Tailscale (`desktop/native/tsnet-mobile/`)

Preserves the existing `NewClient(stateDir string, hostname string, listener EventListener) (*Client, error)` signature.

- Gomobile-compatible method on `*Client` (uses only `int`/`error`, no `uint16`):
  - `SetListenPort(port int) error`: callable before `Start()`. `0` resets to default `41643`; rejects `< 0`, `1..=1023`, and `> 65535`.
- `State` struct / JSON payload:
  - `listenPort` (`int`): active bound UDP port (`0` when stopped or not yet obtainable on fallback).
  - `listenPortFallback` (`bool`): `true` when fallback to ephemeral port `0` occurred.

### 4.3 Desktop EasyTier (`desktop/native/easytier/`)

- NDJSON `start` command:
  - `listenPort` (`Option<u16>`, optional, camelCase): `None`/`Some(0)` = default `11012`; custom `1024..=65535`.
  - When explicit `listeners` are provided, `listeners` override takes precedence (no fixed-port probe/fallback).
- NDJSON `state` event:
  - `listenPort` (`Option<u16>`, optional, omitted when `None`): active bound listener port.
  - `listenPortFallback` (`Option<bool>`, optional, omitted when `None`): `true` when fallback to `0.0.0.0:0` occurred.

### 4.4 Mobile EasyTier (`desktop/native/easytier-mobile/`)

- `StartConfig` JSON:
  - `listenPort` (`u16`, `#[serde(default)]`): `0`/omitted = default `11013`; custom `1024..=65535`.
- `MobileState` JSON:
  - `listenPort` (`u16`, `#[serde(default)]`): active bound listener port.
  - `listenPortFallback` (`bool`, `#[serde(default)]`): `true` when fallback to `0.0.0.0:0` occurred.
- Mobile-specific flags (including `disable_upnp = true`) remain unchanged.

## 5. Desktop Electron Control Plane & UI (`desktop/`)

- **Persistence**:
  - Tailscale: `listenPort` stored in `tailscale/config.json` (`0`/omitted = default `41642`).
  - EasyTier: `listenPort` stored in `easytier/config.json` (`0`/omitted = default `11012`).
- **Controller State**:
  - Tailscale state exposes `customListenPort` (saved config, `0` = default), `wgPort` (active bound UDP port), and `wgPortFallback` (`bool`).
  - EasyTier state exposes `customListenPort` (saved config, `0` = default), `listenPort` (active bound port), and `listenPortFallback` (`bool`).
- **IPC**:
  - `setRemoteAccessListenPort` / `window.sideLantern.setRemoteAccessListenPort(port)`
  - `easytier:set-listen-port` / `window.sideLantern.setEasyTierListenPort(port)`
  - Both validate `0` / empty or `1024..=65535`, persist to `config.json`, and restart the helper if currently running/enabled.
- **UI & i18n (`en` and `zh-CN`)**:
  - Tailscale summary card & Host Remote Access card display the active UDP port and show a clear fallback notice when `wgPortFallback` is `true`.
  - EasyTier summary card & Host EasyTier card display the active `UDP/TCP` port and show a clear fallback notice when `listenPortFallback` is `true`.
  - Both cards provide a custom listen port input (placeholder showing `41642` / `11012`; clearing resets to default) and apply changes cleanly with inline validation/feedback.

## 6. Backward Compatibility

- All new JSON/IPC fields are optional with `0`/`false`/default semantics so existing callers continue operating unchanged.
- Existing `tsnet-mobile` `NewClient` signature and `easytier` explicit `listeners` override are preserved.
- Original Moonlight clients remain 100% compatible (underlay mesh ports are completely transparent to GameStream/Moonlight).

## 7. Phase 2 Follow-up

After mobile native archives (`tsnet-mobile` xcframework/AAR and `easytier-mobile` staticlib/cdylib) are rebuilt, Phase 2 will integrate `listenPort`, `listenPortFallback`, and custom listen port settings into `clients/ios/` and `clients/android/`.
