//! Outbound `sidelantern-player` process supervision and launch network planning.
//!
//! Mirrors `desktop/lib/player-controller.cjs`. Session secrets (`riKeyHex`) are
//! strictly passed via stdin JSON, never via command-line arguments.

use crate::client_store::is_overlay_route;
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::net::Ipv4Addr;
use std::path::{Path, PathBuf};
use std::process::Stdio;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::Duration;
use tokio::io::{AsyncBufReadExt, AsyncReadExt, AsyncWriteExt, BufReader};
use tokio::process::Command;
use tokio::sync::{mpsc, oneshot, watch, Mutex};

static HIDDEN_FOR_PLAYER: AtomicBool = AtomicBool::new(false);

/// Generation-guarded state tracking whether the main window was destroyed to the tray
/// specifically for an active player session (macOS/Windows).
#[derive(Debug, Default)]
struct TrayHandoffState {
    destroyed_for_player: bool,
    generation: u64,
}

impl TrayHandoffState {
    const fn new() -> Self {
        Self {
            destroyed_for_player: false,
            generation: 0,
        }
    }

    /// Starts a pending destroy-to-tray transition and returns its generation token.
    fn begin_destroy(&mut self) -> u64 {
        self.generation = self.generation.wrapping_add(1);
        self.generation
    }

    /// Marks the main window as destroyed for the player if `gen` is still current.
    fn commit_destroy(&mut self, gen: u64) -> bool {
        if self.generation != gen {
            return false;
        }
        self.destroyed_for_player = true;
        true
    }

    /// Invalidates any pending destroy transition and atomically consumes the restore flag.
    fn take_restore(&mut self) -> bool {
        self.generation = self.generation.wrapping_add(1);
        std::mem::take(&mut self.destroyed_for_player)
    }

    /// Clears the restore flag and invalidates any pending destroy transition (e.g., manual tray open).
    fn clear_destroyed(&mut self) {
        self.generation = self.generation.wrapping_add(1);
        self.destroyed_for_player = false;
    }

    fn is_destroyed(&self) -> bool {
        self.destroyed_for_player
    }
}

static TRAY_HANDOFF_STATE: std::sync::Mutex<TrayHandoffState> =
    std::sync::Mutex::new(TrayHandoffState::new());

/// Window visibility transition requested for player focus and WebView memory handoff.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WindowHandoffAction {
    /// Leave main window state unchanged.
    None,
    /// Temporarily hide the main window (without destroying it) so the player owns focus.
    HideForPlayer,
    /// Restore and focus the main window after the player exits back to idle/error.
    RestoreAfterPlayer,
    /// Destroy the main window to the tray once streaming starts to free WebView memory.
    DestroyToTrayForPlayer,
    /// Recreate and focus the main window from the tray after streaming ends or errors out.
    RestoreFromTrayAfterPlayer,
}

/// Returns `true` when `phase` represents an active connecting or streaming player session.
pub fn is_phase_active(phase: &str) -> bool {
    phase == "connecting" || phase == "streaming"
}

/// Returns `true` while the main window is temporarily hidden for an active player session.
pub fn is_hidden_for_player() -> bool {
    HIDDEN_FOR_PLAYER.load(Ordering::SeqCst)
}

/// Returns `true` when this controller destroyed the main window to the tray for an active stream.
pub fn is_destroyed_for_player() -> bool {
    TRAY_HANDOFF_STATE
        .lock()
        .map(|st| st.is_destroyed())
        .unwrap_or(false)
}

/// Clears the destroy-to-tray restore flag and cancels any pending destroy transition.
///
/// Called when the user manually reopens the main window from the tray while streaming so
/// stream teardown will not redundantly steal focus.
pub fn clear_destroyed_for_player() {
    if let Ok(mut st) = TRAY_HANDOFF_STATE.lock() {
        st.clear_destroyed();
    }
}

/// Returns `true` when a player state callback should assemble and emit `EVENT_STATE`.
///
/// Always emits on phase transitions. Skips stats-only ticks (unchanged phase) while the main
/// window is hidden or destroyed to avoid background snapshot building and hidden WebView work.
pub fn should_emit_player_state_event(
    prev_phase: &str,
    next_phase: &str,
    main_window_visible: bool,
) -> bool {
    prev_phase != next_phase || main_window_visible
}

/// Pure helper determining main-window handoff behavior across player phase transitions.
///
/// - On Linux or Gamescope sessions, never destroys the main window (which would trigger app exit
///   when no tray exists or inside Gamescope); hides on active start and restores on exit/error.
/// - On macOS and Windows with an active tray icon, destroys the main window only after the
///   player reaches `"streaming"` (keeping `"connecting"` failures visible) and restores it when
///   leaving `"streaming"` to an inactive phase (`"idle"` or `"error"`).
/// - On macOS and Windows without a tray icon, never destroys or hides the main window.
pub fn compute_window_handoff_action(
    is_linux: bool,
    is_gamescope: bool,
    has_tray: bool,
    prev_phase: &str,
    next_phase: &str,
) -> WindowHandoffAction {
    let prev_active = is_phase_active(prev_phase);
    let next_active = is_phase_active(next_phase);
    if is_linux || is_gamescope {
        return if !prev_active && next_active {
            WindowHandoffAction::HideForPlayer
        } else if prev_active && !next_active {
            WindowHandoffAction::RestoreAfterPlayer
        } else {
            WindowHandoffAction::None
        };
    }
    if !has_tray {
        return WindowHandoffAction::None;
    }
    if prev_phase != "streaming" && next_phase == "streaming" {
        WindowHandoffAction::DestroyToTrayForPlayer
    } else if prev_phase == "streaming" && !next_active {
        WindowHandoffAction::RestoreFromTrayAfterPlayer
    } else {
        WindowHandoffAction::None
    }
}

/// Computes the handoff action and ensures a previously destroyed main window is still restored
/// when streaming exits even if tray availability changed mid-stream.
pub fn resolve_window_handoff_action(
    is_linux: bool,
    is_gamescope: bool,
    has_tray: bool,
    was_destroyed_for_player: bool,
    prev_phase: &str,
    next_phase: &str,
) -> WindowHandoffAction {
    let action = compute_window_handoff_action(is_linux, is_gamescope, has_tray, prev_phase, next_phase);
    if action == WindowHandoffAction::None
        && !is_linux
        && !is_gamescope
        && was_destroyed_for_player
        && prev_phase == "streaming"
        && !is_phase_active(next_phase)
    {
        WindowHandoffAction::RestoreFromTrayAfterPlayer
    } else {
        action
    }
}

/// Applies a [`WindowHandoffAction`] to the main Tauri window on the UI thread.
pub fn apply_window_handoff(app: &tauri::AppHandle, action: WindowHandoffAction) {
    use tauri::Manager;
    match action {
        WindowHandoffAction::None => {}
        WindowHandoffAction::HideForPlayer => {
            HIDDEN_FOR_PLAYER.store(true, Ordering::SeqCst);
            let app_clone = app.clone();
            let _ = app.run_on_main_thread(move || {
                if let Some(window) = app_clone.get_webview_window(crate::tray::MAIN_WINDOW_LABEL) {
                    let _ = window.hide();
                }
            });
        }
        WindowHandoffAction::RestoreAfterPlayer => {
            HIDDEN_FOR_PLAYER.store(false, Ordering::SeqCst);
            if crate::managed_process::global_registry().is_shutting_down() {
                return;
            }
            let app_clone = app.clone();
            let _ = app.run_on_main_thread(move || {
                if crate::managed_process::global_registry().is_shutting_down() {
                    return;
                }
                if let Some(window) = app_clone.get_webview_window(crate::tray::MAIN_WINDOW_LABEL) {
                    let _ = window.unminimize();
                    let _ = window.show();
                    let _ = window.set_focus();
                }
            });
        }
        WindowHandoffAction::DestroyToTrayForPlayer => {
            if crate::managed_process::global_registry().is_shutting_down() {
                return;
            }
            let gen = match TRAY_HANDOFF_STATE.lock() {
                Ok(mut st) => st.begin_destroy(),
                Err(_) => return,
            };
            let app_clone = app.clone();
            let _ = app.run_on_main_thread(move || {
                if crate::managed_process::global_registry().is_shutting_down()
                    || !crate::tray::can_live_in_tray()
                    || app_clone
                        .get_webview_window(crate::tray::MAIN_WINDOW_LABEL)
                        .is_none()
                {
                    return;
                }
                let committed = TRAY_HANDOFF_STATE
                    .lock()
                    .map(|mut st| st.commit_destroy(gen))
                    .unwrap_or(false);
                if !committed {
                    return;
                }
                crate::tray::destroy_main_window_to_tray(&app_clone);
            });
        }
        WindowHandoffAction::RestoreFromTrayAfterPlayer => {
            let should_restore = TRAY_HANDOFF_STATE
                .lock()
                .map(|mut st| st.take_restore())
                .unwrap_or(false);
            if !should_restore || crate::managed_process::global_registry().is_shutting_down() {
                return;
            }
            let app_clone = app.clone();
            let _ = app.run_on_main_thread(move || {
                if crate::managed_process::global_registry().is_shutting_down() {
                    return;
                }
                let _ = crate::tray::show_main_window(&app_clone);
            });
        }
    }
}

/// Safe bitrate cap applied to relayed overlay streams (6 Mbps).
pub const RELAY_SAFE_BITRATE_KBPS: u32 = 6000;
/// Maximum time to wait for an overlay connection to upgrade to direct P2P.
pub const DIRECT_WAIT_TIMEOUT_MS: u64 = 1500;
/// Default RTP packet size on LAN connections.
pub const LAN_PACKET_SIZE: u32 = 1392;
/// Safe RTP packet size on remote/overlay connections.
pub const REMOTE_PACKET_SIZE: u32 = 1024;
/// Grace period waiting for the player to exit after `{ "type": "stop" }`.
pub const STOP_GRACE_MS: u64 = 3000;
/// Grace period waiting for SIGTERM before SIGKILL.
pub const KILL_GRACE_MS: u64 = 2000;

/// Returns `true` when `address` is a loopback hostname or IP.
pub fn is_loopback_address(address: &str) -> bool {
    let lower = address.trim().to_ascii_lowercase();
    if lower.is_empty() {
        return false;
    }
    if lower == "localhost" || lower == "::1" || lower == "[::1]" {
        return true;
    }
    lower
        .parse::<Ipv4Addr>()
        .map(|ip| ip.octets()[0] == 127)
        .unwrap_or(false)
}

/// Returns `true` when `address` falls in Tailscale's CGNAT or ULA ranges.
pub fn is_tailscale_address(address: &str) -> bool {
    let lower = address.trim().to_ascii_lowercase();
    if lower.starts_with("fd7a:115c:a1e0:") || lower.starts_with("[fd7a:115c:a1e0:") {
        return true;
    }
    lower
        .parse::<Ipv4Addr>()
        .map(|ip| {
            let o = ip.octets();
            o[0] == 100 && (64..=127).contains(&o[1])
        })
        .unwrap_or(false)
}

/// Returns `true` when `address` is an RFC 1918 or link-local IPv4 LAN address.
pub fn is_rfc1918_lan_address(address: &str) -> bool {
    address
        .trim()
        .parse::<Ipv4Addr>()
        .map(|ip| {
            let o = ip.octets();
            o[0] == 10
                || (o[0] == 172 && (16..=31).contains(&o[1]))
                || (o[0] == 192 && o[1] == 168)
                || (o[0] == 169 && o[1] == 254)
        })
        .unwrap_or(false)
}

/// Resolves the RTP packet size based on route classification and explicit override.
pub fn resolve_packet_size(route: &str, host_address: &str, explicit_packet_size: u32) -> u32 {
    let normalized = route.trim().to_ascii_lowercase();
    let is_remote = if is_overlay_route(&normalized) {
        true
    } else if normalized == "lan" || normalized == "local" {
        false
    } else {
        is_loopback_address(host_address)
            || is_tailscale_address(host_address)
            || !is_rfc1918_lan_address(host_address)
    };
    if is_remote {
        if explicit_packet_size > 0 && explicit_packet_size <= REMOTE_PACKET_SIZE {
            explicit_packet_size
        } else {
            REMOTE_PACKET_SIZE
        }
    } else if explicit_packet_size > 0 {
        explicit_packet_size
    } else {
        LAN_PACKET_SIZE
    }
}

/// Resolved network plan passed into the player launch command.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LaunchNetworkPlan {
    pub route: String,
    pub connection_mode: String,
    pub effective_bitrate_kbps: u32,
    pub relay_mode: bool,
    pub relay_bitrate_capped: bool,
    pub packet_size: u32,
}

/// Computes effective bitrate (with relay cap) and packet size before spawning the player.
pub fn resolve_launch_network_plan(
    route: &str,
    target_ip: &str,
    initial_connection_mode: &str,
    configured_bitrate_kbps: u32,
) -> LaunchNetworkPlan {
    let normalized_route = route.trim().to_ascii_lowercase();
    let is_overlay = is_overlay_route(&normalized_route);
    let connection_mode = initial_connection_mode.trim().to_ascii_lowercase();
    let relay_mode = is_overlay && connection_mode == "relay";
    let effective_bitrate_kbps = if relay_mode {
        configured_bitrate_kbps.min(RELAY_SAFE_BITRATE_KBPS)
    } else {
        configured_bitrate_kbps
    };
    let relay_bitrate_capped = relay_mode && effective_bitrate_kbps < configured_bitrate_kbps;
    let resolved_route = if normalized_route.is_empty() {
        "auto".to_owned()
    } else {
        normalized_route
    };
    LaunchNetworkPlan {
        packet_size: resolve_packet_size(&resolved_route, target_ip, 0),
        route: resolved_route,
        connection_mode,
        effective_bitrate_kbps,
        relay_mode,
        relay_bitrate_capped,
    }
}

/// Live stream telemetry reported by `sidelantern-player`.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct PlayerStats {
    pub fps: f64,
    pub decoded_fps: f64,
    pub rtt_ms: f64,
    pub width: u32,
    pub height: u32,
}

/// Snapshot exposed inside `AppState.player`.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct PlayerState {
    pub available: bool,
    pub phase: String,
    pub host_id: Option<String>,
    pub host_name: String,
    pub app_title: String,
    pub message: String,
    pub error: Option<String>,
    pub stats: Option<PlayerStats>,
    pub hdr: bool,
    pub capture_system_keys: bool,
    pub show_stats_overlay: bool,
    pub relay_mode: bool,
    pub relay_bitrate_capped: bool,
}

impl PlayerState {
    fn idle(available: bool) -> Self {
        Self {
            available,
            phase: "idle".to_owned(),
            host_id: None,
            host_name: String::new(),
            app_title: String::new(),
            message: String::new(),
            error: None,
            stats: None,
            hdr: false,
            capture_system_keys: false,
            show_stats_overlay: false,
            relay_mode: false,
            relay_bitrate_capped: false,
        }
    }
}

struct ActivePlayer {
    cmd_tx: mpsc::UnboundedSender<String>,
    stop_tx: Option<oneshot::Sender<()>>,
    exited_rx: watch::Receiver<bool>,
}

/// Normalizes a UI language tag to the `--lang` value accepted by `sidelantern-player`.
pub(crate) fn normalize_player_lang(raw: &str) -> &'static str {
    let lower = raw.trim().to_ascii_lowercase();
    if lower.starts_with("en") {
        "en"
    } else {
        "zh-CN"
    }
}

/// Builds the `sidelantern-player --ipc-stdio --lang <zh-CN|en>` command with `CREATE_NO_WINDOW` on Windows.
///
/// Suppresses the console host window for the console-subsystem player binary while preserving
/// stdin/stdout/stderr pipes and leaving the SDL3 streaming window unaffected.
pub(crate) fn build_player_command(binary_path: &Path, lang: &str) -> Command {
    let mut cmd = Command::new(binary_path);
    crate::platform_windows::hide_tokio_window(&mut cmd);
    cmd.arg("--ipc-stdio")
        .arg("--lang")
        .arg(normalize_player_lang(lang))
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    cmd
}

/// Resolved launch parameters passed into [`build_start_command`].
pub(crate) struct PlayerStartParams<'a> {
    pub host_address: &'a str,
    pub rtsp_url: &'a str,
    pub ri_key_hex: &'a str,
    pub route: &'a str,
    pub packet_size: u32,
    pub hdr: bool,
    pub capture_keys: bool,
    pub stats_overlay: bool,
    pub mic_mode: &'a str,
}

/// Builds the NDJSON `start` command delivered exclusively over stdin to `sidelantern-player`.
///
/// Forwards optional mTLS microphone credentials (`hostHeader`, `clientCertPem`, `clientKeyPem`,
/// `serverCertPem`) only when non-empty to match Electron's `player-controller.cjs` contract.
/// Callers must never log the returned JSON payload because it contains `riKeyHex` and `clientKeyPem`.
pub(crate) fn build_start_command(options: &Value, params: PlayerStartParams<'_>) -> Value {
    let mut start_cmd = json!({
        "type": "start",
        "hostAddress": params.host_address,
        "httpPort": options.get("httpPort").and_then(Value::as_u64).unwrap_or(47989),
        "httpsPort": options.get("httpsPort").and_then(Value::as_u64).unwrap_or(47984),
        "rtspSessionUrl": params.rtsp_url,
        "appVersion": options.get("appVersion").and_then(Value::as_str).unwrap_or("7.1.431.-1"),
        "gfeVersion": options.get("gfeVersion").and_then(Value::as_str).unwrap_or("3.23.0.74"),
        "serverCodecModeSupport": options.get("serverCodecModeSupport").and_then(Value::as_u64).unwrap_or(0),
        "width": options.get("width").and_then(Value::as_u64).unwrap_or(1920),
        "height": options.get("height").and_then(Value::as_u64).unwrap_or(1080),
        "fps": options.get("fps").and_then(Value::as_u64).unwrap_or(60),
        "bitrateKbps": options.get("bitrateKbps").and_then(Value::as_u64).unwrap_or(20000),
        "codec": options.get("codec").and_then(Value::as_str).unwrap_or("auto"),
        "hdr": params.hdr,
        "riKeyHex": params.ri_key_hex,
        "riKeyId": options.get("riKeyId").and_then(Value::as_u64).unwrap_or(0),
        "route": params.route,
        "packetSize": params.packet_size,
        "captureSystemKeys": params.capture_keys,
        "showStatsOverlay": params.stats_overlay,
        "mouseMode": if options.get("mouseMode").and_then(Value::as_str) == Some("absolute") { "absolute" } else { "relative" },
        "fullscreen": options.get("fullscreen").and_then(Value::as_bool).unwrap_or(false),
        "title": options.get("title").or_else(|| options.get("hostName")).and_then(Value::as_str).unwrap_or("SideLantern"),
        "micMode": params.mic_mode,
    });
    if let Some(obj) = start_cmd.as_object_mut() {
        for key in ["hostHeader", "clientCertPem", "clientKeyPem", "serverCertPem"] {
            if let Some(val) = options
                .get(key)
                .and_then(Value::as_str)
                .filter(|s| !s.is_empty())
            {
                obj.insert(key.to_owned(), Value::String(val.to_owned()));
            }
        }
    }
    start_cmd
}

/// Supervises the standalone `sidelantern-player --ipc-stdio` executable.
pub struct PlayerController {
    binary_path: std::sync::Mutex<PathBuf>,
    state: Arc<Mutex<PlayerState>>,
    active: Arc<Mutex<Option<ActivePlayer>>>,
    op_lock: Mutex<()>,
    on_change: Arc<dyn Fn(&PlayerState) + Send + Sync>,
    on_log: Arc<dyn Fn(&str) + Send + Sync>,
}

impl PlayerController {
    /// Creates a controller pointing at `binary_path`.
    pub fn new(
        binary_path: impl Into<PathBuf>,
        on_change: Arc<dyn Fn(&PlayerState) + Send + Sync>,
        on_log: Arc<dyn Fn(&str) + Send + Sync>,
    ) -> Self {
        let path = binary_path.into();
        let available = !path.as_os_str().is_empty() && path.exists();
        Self {
            binary_path: std::sync::Mutex::new(path),
            state: Arc::new(Mutex::new(PlayerState::idle(available))),
            active: Arc::new(Mutex::new(None)),
            op_lock: Mutex::new(()),
            on_change,
            on_log,
        }
    }

    /// Updates the resolved player executable path (e.g. once Tauri `resource_dir` is known).
    pub async fn set_binary_path(&self, path: impl Into<PathBuf>) {
        let next = path.into();
        let available = !next.as_os_str().is_empty() && next.exists();
        if let Ok(mut guard) = self.binary_path.lock() {
            *guard = next;
        }
        let mut s = self.state.lock().await;
        s.available = available;
        let snap = s.clone();
        drop(s);
        (self.on_change)(&snap);
    }

    fn current_binary_path(&self) -> PathBuf {
        self.binary_path
            .lock()
            .map(|g| g.clone())
            .unwrap_or_default()
    }

    fn is_available(&self) -> bool {
        let path = self.current_binary_path();
        !path.as_os_str().is_empty() && path.exists()
    }

    /// Returns a cloned snapshot of player state.
    pub async fn get_state(&self) -> PlayerState {
        let mut s = self.state.lock().await.clone();
        s.available = self.is_available();
        s
    }

    /// Returns `true` when an outbound stream is connecting or actively streaming.
    pub async fn is_player_active(&self) -> bool {
        let phase = self.state.lock().await.phase.clone();
        phase == "connecting" || phase == "streaming"
    }

    async fn send_json(&self, payload: Value) -> bool {
        let line = match serde_json::to_string(&payload) {
            Ok(s) => s,
            Err(_) => return false,
        };
        let guard = self.active.lock().await;
        if let Some(ref proc) = *guard {
            return proc.cmd_tx.send(line).is_ok();
        }
        false
    }

    /// Launches `sidelantern-player --ipc-stdio` with secrets delivered exclusively over stdin.
    pub async fn start(&self, options: &Value) -> Result<PlayerState, String> {
        let _guard = self.op_lock.lock().await;
        if !self.is_available() {
            let msg = "原生播放器（sidelantern-player）尚未安装或构建。".to_owned();
            let mut s = self.state.lock().await;
            s.available = false;
            s.phase = "error".to_owned();
            s.error = Some(msg.clone());
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
            return Err(msg);
        }

        let host_address = options
            .get("hostAddress")
            .and_then(Value::as_str)
            .filter(|s| !s.is_empty())
            .ok_or_else(|| "缺少播放器启动参数（hostAddress / rtspSessionUrl / riKeyHex）。".to_owned())?;
        let rtsp_url = options
            .get("rtspSessionUrl")
            .and_then(Value::as_str)
            .filter(|s| !s.is_empty())
            .ok_or_else(|| "缺少播放器启动参数（hostAddress / rtspSessionUrl / riKeyHex）。".to_owned())?;
        let ri_key_hex = options
            .get("riKeyHex")
            .and_then(Value::as_str)
            .filter(|s| !s.is_empty())
            .ok_or_else(|| "缺少播放器启动参数（hostAddress / rtspSessionUrl / riKeyHex）。".to_owned())?;

        self.stop_locked().await;

        let route = options
            .get("route")
            .and_then(Value::as_str)
            .map(|s| s.trim().to_ascii_lowercase())
            .filter(|s| !s.is_empty())
            .unwrap_or_else(|| "auto".to_owned());
        let packet_size = resolve_packet_size(
            &route,
            host_address,
            options.get("packetSize").and_then(Value::as_u64).unwrap_or(0) as u32,
        );
        let hdr = options.get("hdr").and_then(Value::as_bool).unwrap_or(false);
        let capture_keys = options
            .get("captureSystemKeys")
            .and_then(Value::as_bool)
            .unwrap_or(false);
        let stats_overlay = options
            .get("showStatsOverlay")
            .and_then(Value::as_bool)
            .unwrap_or(false);
        let relay_mode = options
            .get("relayMode")
            .and_then(Value::as_bool)
            .unwrap_or(false);
        let relay_capped = options
            .get("relayBitrateCapped")
            .and_then(Value::as_bool)
            .unwrap_or(false);
        let mic_mode = options
            .get("micMode")
            .and_then(Value::as_str)
            .filter(|m| matches!(*m, "auto" | "manual" | "off"))
            .unwrap_or("auto");

        // Never log riKeyHex or pass it via argv.
        (self.on_log)(&format!(
            "[lifecycle] start host={host_address}:{} route={route} packetSize={packet_size}",
            options.get("httpPort").and_then(Value::as_u64).unwrap_or(47989)
        ));

        let registry = crate::managed_process::global_registry();
        if registry.is_shutting_down() {
            return Err("应用正在退出，已取消启动播放器。".to_owned());
        }
        let lang = options
            .get("language")
            .and_then(Value::as_str)
            .unwrap_or("zh-CN");
        let player_bin = self.current_binary_path();
        let mut child = build_player_command(&player_bin, lang)
            .spawn()
            .map_err(|e| format!("无法启动播放器：{e}"))?;
        let child_pid = child.id();
        let child_instance_id = child_pid.map(|pid| {
            registry
                .register(
                    pid,
                    crate::managed_process::ManagedChildKind::Player,
                    Some(player_bin),
                    None,
                )
                .instance_id
        });
        if let (Some(pid), Some(instance_id)) = (child_pid, child_instance_id) {
            if registry.is_shutting_down() {
                let _ = child.start_kill();
                registry.unregister(pid, instance_id);
                return Err("应用正在退出，已取消启动播放器。".to_owned());
            }
        }

        let mut stdin = child.stdin.take();
        let stdout = child.stdout.take();
        let stderr = child.stderr.take();
        let (cmd_tx, mut cmd_rx) = mpsc::unbounded_channel::<String>();
        let (stop_tx, mut stop_rx) = oneshot::channel::<()>();
        let (exited_tx, exited_rx) = watch::channel(false);

        let writer_task = tokio::spawn(async move {
            let Some(ref mut w) = stdin else {
                return;
            };
            while let Some(line) = cmd_rx.recv().await {
                if w.write_all(line.as_bytes()).await.is_err() {
                    break;
                }
                if w.write_all(b"\n").await.is_err() {
                    break;
                }
                let _ = w.flush().await;
            }
        });

        let state_ref = Arc::clone(&self.state);
        let on_change = Arc::clone(&self.on_change);
        let on_log = Arc::clone(&self.on_log);
        let stdout_task = tokio::spawn(async move {
            let Some(out) = stdout else {
                return;
            };
            let mut lines = BufReader::new(out).lines();
            while let Ok(Some(line)) = lines.next_line().await {
                let Ok(event) = serde_json::from_str::<Value>(line.trim()) else {
                    continue;
                };
                match event.get("type").and_then(Value::as_str) {
                    Some("state") => {
                        let phase = event
                            .get("phase")
                            .and_then(Value::as_str)
                            .unwrap_or("connecting");
                        let msg = event.get("message").and_then(Value::as_str).unwrap_or("");
                        let mut s = state_ref.lock().await;
                        match phase {
                            "streaming" => {
                                s.phase = "streaming".to_owned();
                                s.message = msg.to_owned();
                                s.error = None;
                            }
                            "stopped" => {
                                let available = s.available;
                                *s = PlayerState::idle(available);
                                s.message = msg.to_owned();
                            }
                            other => {
                                s.phase = other.to_owned();
                                s.message = msg.to_owned();
                            }
                        }
                        let snap = s.clone();
                        drop(s);
                        on_change(&snap);
                    }
                    Some("error") => {
                        let msg = event
                            .get("message")
                            .and_then(Value::as_str)
                            .or_else(|| event.get("code").and_then(Value::as_str))
                            .unwrap_or("播放器发生未知错误。");
                        on_log(&format!("[lifecycle] error message={msg}"));
                        let mut s = state_ref.lock().await;
                        s.phase = "error".to_owned();
                        s.error = Some(msg.to_owned());
                        let snap = s.clone();
                        drop(s);
                        on_change(&snap);
                    }
                    Some("stats") => {
                        let mut s = state_ref.lock().await;
                        s.stats = Some(PlayerStats {
                            fps: event.get("fps").and_then(Value::as_f64).unwrap_or(0.0),
                            decoded_fps: event
                                .get("decodedFps")
                                .and_then(Value::as_f64)
                                .unwrap_or(0.0),
                            rtt_ms: event.get("rttMs").and_then(Value::as_f64).unwrap_or(0.0),
                            width: event.get("width").and_then(Value::as_u64).unwrap_or(0) as u32,
                            height: event.get("height").and_then(Value::as_u64).unwrap_or(0) as u32,
                        });
                        let snap = s.clone();
                        drop(s);
                        on_change(&snap);
                    }
                    _ => {}
                }
            }
        });

        let log_stderr = Arc::clone(&self.on_log);
        let stderr_task = tokio::spawn(async move {
            let Some(mut err) = stderr else {
                return;
            };
            let mut buf = [0u8; 4096];
            loop {
                match err.read(&mut buf).await {
                    Ok(0) | Err(_) => break,
                    Ok(n) => {
                        let text = String::from_utf8_lossy(&buf[..n]);
                        log_stderr(&text);
                    }
                }
            }
        });

        let active_ref = Arc::clone(&self.active);
        let exit_state = Arc::clone(&self.state);
        let exit_change = Arc::clone(&self.on_change);
        let exit_log = Arc::clone(&self.on_log);
        let cmd_tx_clone = cmd_tx.clone();
        tokio::spawn(async move {
            let status = tokio::select! {
                res = child.wait() => res,
                _ = &mut stop_rx => {
                    let _ = cmd_tx_clone.send(r#"{"type":"stop"}"#.to_owned());
                    match tokio::time::timeout(Duration::from_millis(STOP_GRACE_MS), child.wait()).await {
                        Ok(res) => res,
                        Err(_) => {
                            let _ = child.kill().await;
                            child.wait().await
                        }
                    }
                }
            };
            if let (Some(pid), Some(instance_id)) = (child_pid, child_instance_id) {
                crate::managed_process::global_registry().unregister(pid, instance_id);
            }
            let _ = tokio::time::timeout(Duration::from_millis(250), async {
                let _ = tokio::join!(stdout_task, stderr_task);
            })
            .await;
            writer_task.abort();
            let code_str = match &status {
                Ok(s) => s
                    .code()
                    .map(|c| c.to_string())
                    .unwrap_or_else(|| "signal".to_owned()),
                Err(e) => e.to_string(),
            };
            exit_log(&format!("[lifecycle] exit status={code_str}"));
            *active_ref.lock().await = None;
            let mut s = exit_state.lock().await;
            let available = s.available;
            let keep_err = s.phase == "error" && s.error.is_some();
            if status.as_ref().is_ok_and(|st| st.success()) || keep_err {
                if !keep_err {
                    *s = PlayerState::idle(available);
                }
            } else {
                *s = PlayerState::idle(available);
                s.phase = "error".to_owned();
                s.error = Some(format!("播放器异常退出（{code_str}）。"));
            }
            let snap = s.clone();
            drop(s);
            exit_change(&snap);
            let _ = exited_tx.send(true);
        });

        let start_cmd = build_start_command(
            options,
            PlayerStartParams {
                host_address,
                rtsp_url,
                ri_key_hex,
                route: &route,
                packet_size,
                hdr,
                capture_keys,
                stats_overlay,
                mic_mode,
            },
        );
        let _ = cmd_tx.send(start_cmd.to_string());

        *self.active.lock().await = Some(ActivePlayer {
            cmd_tx,
            stop_tx: Some(stop_tx),
            exited_rx,
        });

        let snap = {
            let mut s = self.state.lock().await;
            s.available = true;
            s.phase = "connecting".to_owned();
            s.host_id = options.get("hostId").and_then(Value::as_str).map(str::to_owned);
            s.host_name = options
                .get("hostName")
                .or_else(|| options.get("title"))
                .and_then(Value::as_str)
                .unwrap_or("")
                .to_owned();
            s.app_title = options
                .get("appTitle")
                .and_then(Value::as_str)
                .unwrap_or("")
                .to_owned();
            s.message = String::new();
            s.error = None;
            s.stats = None;
            s.hdr = hdr;
            s.capture_system_keys = capture_keys;
            s.show_stats_overlay = stats_overlay;
            s.relay_mode = relay_mode;
            s.relay_bitrate_capped = relay_capped;
            s.clone()
        };
        (self.on_change)(&snap);
        Ok(snap)
    }

    async fn stop_locked(&self) {
        let mut rx = None;
        let active_player = self.active.lock().await.take();
        if let Some(mut active) = active_player {
            if let Some(tx) = active.stop_tx.take() {
                let _ = tx.send(());
            }
            rx = Some(active.exited_rx);
        }
        if let Some(mut exited) = rx {
            let _ = tokio::time::timeout(
                Duration::from_millis(STOP_GRACE_MS + KILL_GRACE_MS + 1000),
                async move {
                    while !*exited.borrow() {
                        if exited.changed().await.is_err() {
                            break;
                        }
                    }
                },
            )
            .await;
        }
        let available = self.is_available();
        let snap = {
            let mut s = self.state.lock().await;
            *s = PlayerState::idle(available);
            s.clone()
        };
        (self.on_change)(&snap);
    }

    /// Stops the active player session cleanly.
    pub async fn stop(&self) -> PlayerState {
        let _guard = self.op_lock.lock().await;
        self.stop_locked().await;
        self.get_state().await
    }

    /// Toggles system-key capture on the running player.
    pub async fn set_capture_keys(&self, enabled: bool) -> PlayerState {
        let snap = {
            let mut s = self.state.lock().await;
            s.capture_system_keys = enabled;
            s.clone()
        };
        let _ = self
            .send_json(json!({ "type": "set_capture_keys", "enabled": enabled }))
            .await;
        (self.on_change)(&snap);
        snap
    }

    /// Toggles the performance stats overlay on the running player.
    pub async fn set_stats_overlay(&self, enabled: bool) -> PlayerState {
        let snap = {
            let mut s = self.state.lock().await;
            s.show_stats_overlay = enabled;
            s.clone()
        };
        let _ = self
            .send_json(json!({ "type": "set_stats_overlay", "enabled": enabled }))
            .await;
        (self.on_change)(&snap);
        snap
    }

    /// Updates microphone forwarding mode on the running player.
    pub async fn set_mic_mode(&self, mode: &str) {
        let normalized = if matches!(mode, "auto" | "manual" | "off") {
            mode
        } else {
            "auto"
        };
        let _ = self
            .send_json(json!({ "type": "set_mic_mode", "mode": normalized }))
            .await;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn resolves_packet_sizes_and_relay_bitrate_cap() {
        assert_eq!(resolve_packet_size("lan", "192.168.1.50", 0), LAN_PACKET_SIZE);
        assert_eq!(resolve_packet_size("tailscale", "100.64.0.2", 0), REMOTE_PACKET_SIZE);
        assert_eq!(resolve_packet_size("auto", "127.0.0.1", 0), REMOTE_PACKET_SIZE);
        assert_eq!(resolve_packet_size("tailscale", "100.64.0.2", 1200), REMOTE_PACKET_SIZE);

        let relay = resolve_launch_network_plan("mesh:easytier", "10.126.126.2", "relay", 30000);
        assert!(relay.relay_mode);
        assert!(relay.relay_bitrate_capped);
        assert_eq!(relay.effective_bitrate_kbps, RELAY_SAFE_BITRATE_KBPS);
        assert_eq!(relay.packet_size, REMOTE_PACKET_SIZE);

        let direct = resolve_launch_network_plan("lan", "192.168.1.50", "direct", 50000);
        assert!(!direct.relay_mode);
        assert_eq!(direct.effective_bitrate_kbps, 50000);
        assert_eq!(direct.packet_size, LAN_PACKET_SIZE);
    }

    #[tokio::test]
    async fn player_controller_errors_when_binary_missing() {
        let ctrl = PlayerController::new(
            "/nonexistent/sidelantern-player",
            Arc::new(|_| {}),
            Arc::new(|_| {}),
        );
        assert!(!ctrl.is_player_active().await);
        assert!(!ctrl.get_state().await.available);
        assert!(ctrl.start(&json!({})).await.is_err());
    }

    #[test]
    fn build_player_command_configures_ipc_stdio_and_lang() {
        let path = Path::new("/tmp/sidelantern-player");
        let cmd_zh = build_player_command(path, "zh-CN");
        assert_eq!(cmd_zh.as_std().get_program(), path.as_os_str());
        let args_zh: Vec<_> = cmd_zh.as_std().get_args().collect();
        assert_eq!(
            args_zh,
            [
                std::ffi::OsStr::new("--ipc-stdio"),
                std::ffi::OsStr::new("--lang"),
                std::ffi::OsStr::new("zh-CN"),
            ]
        );

        let cmd_en = build_player_command(path, "en-US");
        let args_en: Vec<_> = cmd_en.as_std().get_args().collect();
        assert_eq!(
            args_en,
            [
                std::ffi::OsStr::new("--ipc-stdio"),
                std::ffi::OsStr::new("--lang"),
                std::ffi::OsStr::new("en"),
            ]
        );
    }

    #[test]
    fn build_start_command_forwards_non_empty_mic_mtls_fields() {
        let with_creds = json!({
            "hostHeader": "100.64.0.5:47984",
            "clientCertPem": "CLIENT_CERT_PEM",
            "clientKeyPem": "CLIENT_KEY_PEM",
            "serverCertPem": "SERVER_CERT_PEM",
        });
        let cmd = build_start_command(
            &with_creds,
            PlayerStartParams {
                host_address: "127.0.0.1",
                rtsp_url: "rtsp://127.0.0.1:48010",
                ri_key_hex: "0123456789ABCDEF0123456789ABCDEF",
                route: "tailscale",
                packet_size: REMOTE_PACKET_SIZE,
                hdr: false,
                capture_keys: false,
                stats_overlay: false,
                mic_mode: "auto",
            },
        );
        assert_eq!(cmd.get("hostHeader").and_then(Value::as_str), Some("100.64.0.5:47984"));
        assert_eq!(cmd.get("clientCertPem").and_then(Value::as_str), Some("CLIENT_CERT_PEM"));
        assert_eq!(cmd.get("clientKeyPem").and_then(Value::as_str), Some("CLIENT_KEY_PEM"));
        assert_eq!(cmd.get("serverCertPem").and_then(Value::as_str), Some("SERVER_CERT_PEM"));
        assert_eq!(cmd.get("micMode").and_then(Value::as_str), Some("auto"));

        let without_creds = json!({
            "hostHeader": "",
            "clientCertPem": "",
            "serverCertPem": "",
        });
        let cmd_empty = build_start_command(
            &without_creds,
            PlayerStartParams {
                host_address: "192.168.1.10",
                rtsp_url: "rtsp://192.168.1.10:48010",
                ri_key_hex: "0123456789ABCDEF0123456789ABCDEF",
                route: "lan",
                packet_size: LAN_PACKET_SIZE,
                hdr: false,
                capture_keys: false,
                stats_overlay: false,
                mic_mode: "off",
            },
        );
        assert!(cmd_empty.get("hostHeader").is_none());
        assert!(cmd_empty.get("clientCertPem").is_none());
        assert!(cmd_empty.get("clientKeyPem").is_none());
        assert!(cmd_empty.get("serverCertPem").is_none());
        assert_eq!(cmd_empty.get("micMode").and_then(Value::as_str), Some("off"));
    }

    #[test]
    fn computes_macos_windows_tray_handoff_transitions() {
        // With tray on macOS/Windows: stay visible while connecting, destroy only on streaming,
        // and restore when leaving streaming to idle/error.
        assert_eq!(
            compute_window_handoff_action(false, false, true, "idle", "connecting"),
            WindowHandoffAction::None
        );
        assert_eq!(
            compute_window_handoff_action(false, false, true, "connecting", "streaming"),
            WindowHandoffAction::DestroyToTrayForPlayer
        );
        assert_eq!(
            compute_window_handoff_action(false, false, true, "idle", "streaming"),
            WindowHandoffAction::DestroyToTrayForPlayer
        );
        assert_eq!(
            compute_window_handoff_action(false, false, true, "streaming", "streaming"),
            WindowHandoffAction::None
        );
        assert_eq!(
            compute_window_handoff_action(false, false, true, "streaming", "idle"),
            WindowHandoffAction::RestoreFromTrayAfterPlayer
        );
        assert_eq!(
            compute_window_handoff_action(false, false, true, "streaming", "error"),
            WindowHandoffAction::RestoreFromTrayAfterPlayer
        );
        // Connecting failures must leave the main window visible so the user sees the error.
        assert_eq!(
            compute_window_handoff_action(false, false, true, "connecting", "error"),
            WindowHandoffAction::None
        );
        assert_eq!(
            compute_window_handoff_action(false, false, true, "connecting", "idle"),
            WindowHandoffAction::None
        );
        assert_eq!(
            compute_window_handoff_action(false, false, true, "idle", "error"),
            WindowHandoffAction::None
        );
        assert_eq!(
            compute_window_handoff_action(false, false, true, "error", "streaming"),
            WindowHandoffAction::DestroyToTrayForPlayer
        );
        assert_eq!(
            compute_window_handoff_action(false, false, true, "streaming", "connecting"),
            WindowHandoffAction::None
        );
    }

    #[test]
    fn disables_destroy_to_tray_without_tray_and_recovers_if_previously_destroyed() {
        let phases = ["idle", "connecting", "streaming", "error"];
        for prev in phases {
            for next in phases {
                let action = compute_window_handoff_action(false, false, false, prev, next);
                assert_eq!(
                    action,
                    WindowHandoffAction::None,
                    "unexpected action for {prev}->{next} without tray"
                );
            }
        }
        // If tray availability drops mid-stream after the window was already destroyed for the
        // player, resolve_window_handoff_action still restores it when streaming ends/errors.
        assert_eq!(
            resolve_window_handoff_action(false, false, false, true, "streaming", "idle"),
            WindowHandoffAction::RestoreFromTrayAfterPlayer
        );
        assert_eq!(
            resolve_window_handoff_action(false, false, false, true, "streaming", "error"),
            WindowHandoffAction::RestoreFromTrayAfterPlayer
        );
        assert_eq!(
            resolve_window_handoff_action(false, false, false, false, "streaming", "idle"),
            WindowHandoffAction::None
        );
        assert_eq!(
            resolve_window_handoff_action(false, false, false, true, "idle", "streaming"),
            WindowHandoffAction::None
        );
    }

    #[test]
    fn preserves_linux_and_gamescope_hide_restore_handoff_transitions() {
        for has_tray in [false, true] {
            for (is_linux, is_gamescope) in [(true, false), (false, true), (true, true)] {
                assert_eq!(
                    compute_window_handoff_action(is_linux, is_gamescope, has_tray, "idle", "connecting"),
                    WindowHandoffAction::HideForPlayer
                );
                assert_eq!(
                    compute_window_handoff_action(is_linux, is_gamescope, has_tray, "connecting", "streaming"),
                    WindowHandoffAction::None
                );
                assert_eq!(
                    compute_window_handoff_action(is_linux, is_gamescope, has_tray, "streaming", "idle"),
                    WindowHandoffAction::RestoreAfterPlayer
                );
                assert_eq!(
                    compute_window_handoff_action(is_linux, is_gamescope, has_tray, "connecting", "error"),
                    WindowHandoffAction::RestoreAfterPlayer
                );
                assert_eq!(
                    compute_window_handoff_action(is_linux, is_gamescope, has_tray, "idle", "error"),
                    WindowHandoffAction::None
                );
            }
        }
    }

    #[test]
    fn guards_tray_handoff_state_against_races_and_manual_reopen() {
        let mut st = TrayHandoffState::new();
        assert!(!st.is_destroyed());

        // Normal destroy -> restore cycle consumes the flag once.
        let gen1 = st.begin_destroy();
        assert!(st.commit_destroy(gen1));
        assert!(st.is_destroyed());
        assert!(st.take_restore());
        assert!(!st.is_destroyed());
        assert!(!st.take_restore());

        // Restore arriving before a queued destroy commits cancels the destroy.
        let gen2 = st.begin_destroy();
        assert!(!st.take_restore());
        assert!(!st.commit_destroy(gen2));
        assert!(!st.is_destroyed());

        // Manual reopen from tray clears flag and cancels any pending destroy.
        let gen3 = st.begin_destroy();
        st.clear_destroyed();
        assert!(!st.commit_destroy(gen3));
        assert!(!st.is_destroyed());

        let gen4 = st.begin_destroy();
        assert!(st.commit_destroy(gen4));
        st.clear_destroyed();
        assert!(!st.take_restore());
    }

    #[test]
    fn emits_player_state_events_only_on_phase_change_or_visible_window() {
        // Phase transitions always emit regardless of window visibility.
        assert!(should_emit_player_state_event("idle", "connecting", false));
        assert!(should_emit_player_state_event("connecting", "streaming", false));
        assert!(should_emit_player_state_event("streaming", "idle", false));
        assert!(should_emit_player_state_event("streaming", "error", false));
        assert!(should_emit_player_state_event("idle", "connecting", true));

        // Stats-only ticks (unchanged phase) emit only when the main window is visible.
        assert!(should_emit_player_state_event("streaming", "streaming", true));
        assert!(!should_emit_player_state_event("streaming", "streaming", false));
        assert!(!should_emit_player_state_event("connecting", "connecting", false));
        assert!(!should_emit_player_state_event("idle", "idle", false));
    }
}
