//! Typed IPC command registry mirroring the live Electron preload contract (66 endpoints).
//!
//! All 66 endpoints (61 main window + 5 pairing popup) are fully implemented in Phase 2.2.

use crate::client_identity::{load_or_create_client_identity, ClientIdentity};
use crate::client_store::{
    is_overlay_route, parse_resolution, resolve_stream_bitrate_kbps, ClientStore, PairDetails,
};
use crate::clipboard_sync::ClipboardSyncController;
use crate::cover_image::{
    ensure_png_cover, MAX_COVER_EDGE_PX, MAX_DIRECT_PNG_BYTES, MAX_SOURCE_BYTES,
};
use crate::diagnostics_log::{build_diagnostics_summary, DiagnosticsLog, DEFAULT_MAX_LOG_BYTES};
use crate::easytier::{resolve_easytier_binary, EasyTierController};
use crate::engine::{ensure_ports_available, EngineHandle};
use crate::gamestream_client::{
    fetch_app_list, fetch_server_info, fetch_stream_modes, pair_host, rewrite_rtsp_for_loopback,
    start_or_resume_stream_session, unpair_host, GameStreamEndpoint, LaunchOptions,
};
use crate::host_controller::{
    HostController, HostError, HostOpener, HostSession, HostState, PortConflict, RecoveryState,
};
use crate::host_port::{apply_host_port_change, HostPortHooks};
use crate::lan_discovery::{LanDiscovery, DEFAULT_SERVICE};
use crate::network_router::NetworkRouter;
use crate::pairing_prompt::{
    close_pairing_popup_with_guard, current_timestamp_ms, execute_prompt_actions,
    is_main_window_focused, is_main_window_visible, is_pairing_popup_open, PairingPopupGuard,
    PairingPromptStateMachine, PromptAction,
};
use crate::player_controller::{resolve_launch_network_plan, PlayerController, PlayerState};
use crate::preferences::{
    merge_and_validate_patch, resolve_active_host_port, resolve_pairing_popup_enabled,
    resolve_pre_login_enabled, resolve_prevent_sleep, resolve_remote_only_mode,
    resolve_remote_only_previous_bind_address, Preferences, PreferencesPatch, PreferencesStore,
    DEFAULT_HOST_PORT,
};
use crate::remote_devices::{merge_remote_devices, RemoteDevice};
use crate::remote_error::{format_remote_error, RemoteErrorInfo};
use crate::sunshine_config::{
    apply_remote_only_mode_change, sync_gamepad_driver, sync_gamepad_mode, sync_profile_port,
    sync_remote_only_config,
    RemoteOnlyHooks, SyncRemoteOnlyResult,
};
use crate::profile::{default_secret_storage, prepare_profile, PreparedProfile, SecretStorage};
use crate::sunshine_api::SunshineClient;
use crate::tailscale::{is_allowed_auth_url, resolve_tsnet_binary, TailscaleController};
use crate::update_manager::{UpdateActionResult, UpdateManager, UpdateState};
#[cfg(any(target_os = "windows", test))]
use crate::virtual_display::is_sidelantern_vdd_driver;
use crate::virtual_display::{
    format_mac_status, format_windows_managed_status, is_device_uuid_braced,
    is_windows_display_name, merge_windows_managed_with_probe, supported_modes, ProbeResult,
};
#[cfg(any(target_os = "windows", test))]
use crate::virtual_hid::{parse_gamepad_driver, parse_gamepad_mode};
use crate::virtual_hid::{
    apply_gamepad_driver_change, apply_gamepad_mode_change,
    get_gamepad_driver_status as probe_gamepad_driver_status, read_configured_gamepad_driver,
    read_configured_gamepad_mode, resolve_setup_support_path, status_from_probe_with_mode,
    GamepadDriverHooks, GamepadDriverStatus, GamepadModeHooks, GAMEPAD_DRIVER_SIDELANTERN_HID,
    GAMEPAD_DRIVER_VIGEMBUS,
};
use crate::windows_service::{ControlClient, ServiceSession};
use crate::virtual_mic::{get_virtual_mic_status, DEFAULT_INSTALL_PATH};
#[cfg(not(target_os = "windows"))]
use crate::virtual_mic::{install_mac_driver, uninstall_mac_driver, SystemVirtualMicOps};
use crate::{i18n, platform_macos};
use chrono::Utc;
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use std::sync::atomic::AtomicBool;
use std::sync::{Arc, Mutex};
use tauri::{AppHandle, Emitter, Manager, State};
use tokio::sync::watch;

/// Event emitted to the main window when full application state changes.
pub const EVENT_STATE: &str = "side-lantern:state";
/// Event emitted to the main window when updater state changes.
pub const EVENT_UPDATE_STATE: &str = "side-lantern:update-state";
/// Event emitted to the main window to open or focus a pairing prompt.
pub const EVENT_OPEN_PAIRING_PROMPT: &str = "side-lantern:open-pairing-prompt";
/// Event emitted to the pairing popup window when its queue state changes.
pub const EVENT_PAIRING_STATE: &str = "side-lantern-pairing:state";
/// Maximum clipboard payload length in UTF-16 code units (matching Electron JS `length`).
pub const MAX_CLIPBOARD_UTF16_UNITS: usize = 512 * 1024;

/// Full list of Tauri commands registered for the main window (`window.sideLantern`).
pub const MAIN_COMMAND_NAMES: &[&str] = &[
    "get_state",
    "start_host",
    "stop_host",
    "restart_host",
    "set_allow_remote_control",
    "set_launch_at_login",
    "set_prevent_sleep",
    "reveal_app_in_finder",
    "start_app_drag",
    "save_settings",
    "set_host_port",
    "set_remote_only_mode",
    "apply_virtual_display",
    "restart_virtual_display",
    "install_virtual_mic",
    "uninstall_virtual_mic",
    "get_gamepad_driver_status",
    "apply_gamepad_driver",
    "apply_gamepad_mode",
    "set_remote_access_enabled",
    "set_remote_access_listen_port",
    "login_remote_access",
    "logout_remote_access",
    "easytier_set_enabled",
    "easytier_get_invite",
    "easytier_import_invite",
    "easytier_regenerate",
    "easytier_set_peers",
    "easytier_set_listen_port",
    "probe_tailscale_host",
    "warmup_remote_devices",
    "refresh_remote_devices",
    "add_remote_host",
    "remove_remote_host",
    "pair_remote_host",
    "cancel_remote_pairing",
    "unpair_remote_host",
    "get_remote_host_details",
    "start_remote_stream",
    "stop_remote_stream",
    "set_client_stream_settings",
    "copy_text",
    "set_preferences",
    "approve_pairing",
    "cancel_pairing",
    "unpair",
    "request_permission",
    "open_permission_settings",
    "get_applications",
    "save_application",
    "delete_application",
    "open_logs",
    "get_logs",
    "export_logs",
    "pick_cover_image",
    "update_get_state",
    "update_check",
    "update_download",
    "update_cancel",
    "update_ignore",
    "update_dismiss_banner",
    "update_install",
    "update_quit_for_install",
    "update_open_download_page",
];

/// Full list of Tauri commands registered for the pairing popup (`window.sideLanternPairing`).
pub const PAIRING_COMMAND_NAMES: &[&str] = &[
    "pairing_get_state",
    "pairing_approve_pairing",
    "pairing_cancel_pairing",
    "pairing_dismiss",
];

/// Error returned by host-only commands when running in client-only mode (Linux / Steam Deck).
pub const CLIENT_ONLY_HOST_ERROR: &str =
    "Host mode is not supported in client-only builds (Linux / Steam Deck).";

/// Snapshot returned to the main window (`window.sideLantern.getState`).
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct AppState {
    pub phase: String,
    pub error: Option<String>,
    pub port_conflict: Option<PortConflict>,
    pub recovery: Option<RecoveryState>,
    pub legacy_pairing: bool,
    pub settings: Value,
    pub output_id: String,
    pub permissions: Option<Vec<Value>>,
    pub mac_app_path: String,
    pub preferences: Preferences,
    pub remote_only_mode: bool,
    pub pre_login_enabled: bool,
    pub prevent_sleep: bool,
    #[serde(default)]
    pub client_only: bool,
    #[serde(default)]
    pub handheld_detected: bool,
    pub display: Value,
    pub virtual_mic: Value,
    #[serde(default = "GamepadDriverStatus::unsupported")]
    pub gamepad_driver: GamepadDriverStatus,
    pub remote_access: Value,
    pub easytier: Value,
    pub allow_remote_control: bool,
    pub migrated_from_legacy_host: bool,
    pub client_settings: Value,
    pub recent_host_id: Option<String>,
    pub remote_devices: Vec<Value>,
    pub pairings: Vec<Value>,
    pub sessions: Option<Vec<Value>>,
    pub devices: Vec<Value>,
    pub player: PlayerState,
    pub platform: String,
    pub hostname: String,
    pub local_device_name: String,
    pub address: String,
    pub host_port: u16,
    pub default_host_port: u16,
    pub management_port: u16,
    pub version: String,
    pub update: UpdateState,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub pending_pairing_prompt: Option<Value>,
}

/// Snapshot returned to the pairing popup (`window.sideLanternPairing.getState`).
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PairingPopupState {
    pub phase: String,
    pub pairings: Vec<Value>,
    pub focus_pairing_id: Option<String>,
    pub focus_nonce: u64,
    pub language: String,
    pub theme: String,
    pub platform: String,
}

const ENGINE_STARTUP_TIMEOUT: std::time::Duration = std::time::Duration::from_secs(20);
const DISPLAY_REFRESH_INTERVAL: std::time::Duration = std::time::Duration::from_secs(8);

enum ManagedEngineBackend {
    #[cfg_attr(target_os = "windows", allow(dead_code))]
    Direct(EngineHandle),
    #[cfg_attr(not(target_os = "windows"), allow(dead_code))]
    Service(ServiceSession),
    #[allow(dead_code)]
    ControlPipe(Arc<ControlClient>),
}

/// Decides whether canceling a Windows `ControlPipe` session should send `host.stop`.
///
/// On app/tray shutdown (`shutting_down == true`), persistent `SideLanternService` must stay
/// online, so callers must NOT send `host.stop`. On explicit user UI Stop (`shutting_down == false`),
/// callers MUST send `host.stop` so the service does not keep launching Sunshine in the background.
fn should_stop_control_pipe_host(cancelled: bool, shutting_down: bool) -> bool {
    cancelled && !shutting_down
}

impl ManagedEngineBackend {
    async fn stop(&self) -> Result<(), String> {
        self.stop_with_registry(crate::managed_process::global_registry())
            .await
    }

    async fn stop_with_registry(
        &self,
        registry: &crate::managed_process::ManagedProcessRegistry,
    ) -> Result<(), String> {
        match self {
            Self::Direct(handle) => handle.stop().await,
            Self::Service(session) => session.stop().await,
            Self::ControlPipe(client) => {
                // Preserve persistent Windows SideLanternService across desktop tray quit.
                if !should_stop_control_pipe_host(true, registry.is_shutting_down()) {
                    return Ok(());
                }
                client
                    .call("host.stop", json!({}))
                    .await
                    .map(|_| ())
            }
        }
    }
}

struct ManagedHostSession {
    api: Arc<SunshineClient>,
    initial_settings: Value,
    initial_output_id: String,
    backend: ManagedEngineBackend,
}

impl HostSession for ManagedHostSession {
    fn initial_settings(&self) -> Value {
        self.initial_settings.clone()
    }
    fn initial_output_id(&self) -> String {
        self.initial_output_id.clone()
    }
    fn get_devices(&self) -> crate::host_controller::BoxFuture<'_, Result<Vec<Value>, String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.get_devices().await })
    }
    fn get_pairings(
        &self,
    ) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.get_pairings().await })
    }
    fn get_sessions(
        &self,
    ) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.get_sessions().await })
    }
    fn get_permissions(
        &self,
    ) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.get_permissions().await })
    }
    fn get_displays(
        &self,
    ) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.get_displays().await })
    }
    fn get_virtual_display(
        &self,
    ) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.get_virtual_display().await })
    }
    fn set_virtual_display(
        &self,
        payload: Value,
    ) -> crate::host_controller::BoxFuture<'_, Result<Value, String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.set_virtual_display(&payload).await })
    }
    fn get_virtual_mic(
        &self,
    ) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.get_virtual_mic().await })
    }
    fn install_virtual_mic(
        &self,
    ) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.install_virtual_mic().await })
    }
    fn set_remote_access(
        &self,
        payload: Value,
    ) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.set_remote_access(&payload).await })
    }
    fn get_applications(
        &self,
    ) -> crate::host_controller::BoxFuture<'_, Result<Vec<Value>, String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.get_applications().await })
    }
    fn save_application(
        &self,
        input: Value,
    ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.save_application(&input).await })
    }
    fn delete_application(
        &self,
        input: Value,
    ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.delete_application(&input).await })
    }
    fn save_settings(
        &self,
        settings: Value,
        output_id: Option<String>,
    ) -> crate::host_controller::BoxFuture<'_, Result<Value, String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.save_settings(&settings, output_id.as_deref()).await })
    }
    fn approve_pairing(
        &self,
        payload: Value,
    ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.approve_pairing(&payload).await })
    }
    fn cancel_pairing(
        &self,
        id: String,
    ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.cancel_pairing(&id).await })
    }
    fn unpair(&self, id: String) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.unpair(&id).await })
    }
    fn request_permission(
        &self,
        id: String,
    ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
        let api = Arc::clone(&self.api);
        Box::pin(async move { api.request_permission(&id).await })
    }
    fn supports_restart_inplace(&self) -> bool {
        matches!(&self.backend, ManagedEngineBackend::ControlPipe(_))
    }
    fn restart_inplace(
        &self,
    ) -> crate::host_controller::BoxFuture<'_, Option<Result<(), String>>> {
        match &self.backend {
            ManagedEngineBackend::ControlPipe(client) => {
                let client = Arc::clone(client);
                Box::pin(async move { Some(client.host_restart().await) })
            }
            _ => Box::pin(async { None }),
        }
    }
    fn stop(&self) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
        Box::pin(async move { self.backend.stop().await })
    }
}

#[cfg(any(target_os = "windows", test))]
pub(crate) fn map_overlay_command_to_rpc(
    provider: &str,
    payload: &Value,
) -> Option<(String, Value)> {
    let cmd_type = payload
        .get("type")
        .or_else(|| payload.get("cmd"))
        .and_then(Value::as_str)?;
    let mut params = payload.as_object().cloned().unwrap_or_default();
    params.remove("type");
    params.remove("cmd");
    let method = match cmd_type {
        "broker_set_enabled" => {
            params.insert("provider".to_owned(), json!(provider));
            "overlay.set_enabled"
        }
        "broker_set_listen_port" => {
            params.insert("provider".to_owned(), json!(provider));
            "overlay.set_listen_port"
        }
        "broker_set_config" => "easytier.set_config",
        "broker_regenerate" => "easytier.regenerate",
        "login" => {
            params.insert("provider".to_owned(), json!(provider));
            "overlay.login"
        }
        "logout" => {
            params.insert("provider".to_owned(), json!(provider));
            "overlay.logout"
        }
        "refresh_peers" => {
            params.insert("provider".to_owned(), json!(provider));
            "overlay.refresh_peers"
        }
        "probe_host" => {
            params.insert("provider".to_owned(), json!(provider));
            "overlay.probe_host"
        }
        "warmup" | "warmup_peers" => {
            params.insert("provider".to_owned(), json!(provider));
            "overlay.warmup"
        }
        "wait_direct" | "wait_for_direct" => {
            params.insert("provider".to_owned(), json!(provider));
            "overlay.wait_direct"
        }
        "select_target" => {
            params.insert("provider".to_owned(), json!(provider));
            "overlay.select_target"
        }
        "set_target_rtsp_key" => {
            params.insert("provider".to_owned(), json!(provider));
            "overlay.set_target_rtsp_key"
        }
        "clear_target" => {
            params.insert("provider".to_owned(), json!(provider));
            "overlay.clear_target"
        }
        "set_hosting" => return None,
        _ => return None,
    };
    Some((method.to_owned(), Value::Object(params)))
}

#[cfg(target_os = "windows")]
fn make_overlay_broker(
    provider: &'static str,
    client: Arc<ControlClient>,
) -> crate::tailscale::OverlayBrokerSender {
    Arc::new(move |payload| {
        if !client.is_connected() {
            return false;
        }
        let Some((method, params)) = map_overlay_command_to_rpc(provider, payload) else {
            return true;
        };
        let c = Arc::clone(&client);
        spawn_async_safe(async move {
            let _ = c.call(&method, params).await;
        });
        true
    })
}

#[cfg(target_os = "windows")]
fn make_overlay_broker_rpc(client: Arc<ControlClient>) -> crate::tailscale::OverlayBrokerRpc {
    Arc::new(move |method, params| {
        let c = Arc::clone(&client);
        Box::pin(async move { c.call(&method, params).await })
    })
}

#[cfg(any(target_os = "windows", test))]
fn apply_service_vdd_status_to_runtime(data: &Value, inner: &Arc<Mutex<RuntimeState>>) {
    let raw_state = data.get("vddState").and_then(Value::as_str);
    let raw_code = data
        .get("vddProblemCode")
        .and_then(Value::as_u64)
        .map(|v| v as u32);
    if raw_state.is_none() && raw_code.is_none() {
        return;
    }
    let Ok(mut g) = inner.lock() else {
        return;
    };
    if let Some(state) = raw_state {
        g.service_vdd_state = Some(state.to_owned());
    }
    if raw_code.is_some() {
        g.service_vdd_problem_code = raw_code;
    }
    if matches!(g.service_vdd_state.as_deref(), Some("disabled" | "problem")) {
        let state = g
            .service_vdd_state
            .as_deref()
            .unwrap_or("problem")
            .to_owned();
        let code = g
            .service_vdd_problem_code
            .unwrap_or(if state == "disabled" { 22 } else { 0 });
        g.display = json!({
            "available": false,
            "controllable": false,
            "detected": true,
            "installed": true,
            "driverPresent": true,
            "driver": "sidelantern-vdd",
            "driverState": state,
            "driverProblemCode": code,
            "enabled": false,
            "modes": [],
            "outputs": [],
            "reason": crate::virtual_display::format_unhealthy_vdd_reason(&state, Some(code)),
        });
    } else if g.service_vdd_state.as_deref() == Some("ready") {
        let was_unhealthy = g
            .display
            .get("driverState")
            .and_then(Value::as_str)
            .is_some_and(|s| matches!(s, "disabled" | "problem"));
        if was_unhealthy {
            g.next_display_refresh = None;
            g.display = json!({
                "available": true,
                "controllable": false,
                "detected": true,
                "installed": true,
                "driverPresent": true,
                "driver": "sidelantern-vdd",
                "driverState": "ready",
                "driverProblemCode": 0,
                "enabled": false,
                "modes": [],
                "outputs": [],
                "reason": "SideLantern 虚拟显示驱动已就绪，支持无线副屏的客户端连接时会按需自动创建虚拟屏。",
            });
        }
    }
}

#[cfg(any(target_os = "windows", test))]
pub(crate) fn apply_service_event_to_controllers(
    event_name: &str,
    data: &Value,
    inner: &Arc<Mutex<RuntimeState>>,
    host: &Arc<HostController>,
    tailscale: &Arc<TailscaleController>,
    easytier: &Arc<crate::easytier::EasyTierController>,
    app_handle: &Arc<Mutex<Option<AppHandle>>>,
) {
    match event_name {
        "client.disconnected" => {
            if let Ok(diag) = inner.lock().map(|g| Arc::clone(&g.diagnostics)) {
                diag.append(
                    "desktop",
                    "SideLanternService control pipe disconnected; waiting to reconnect",
                );
            }
            return;
        }
        "client.reconnected" => {
            if let Ok(diag) = inner.lock().map(|g| Arc::clone(&g.diagnostics)) {
                diag.append("desktop", "reconnected to SideLanternService control pipe");
            }
            return;
        }
        "snapshot" => {
            if let Some(policy) = data.get("policy") {
                apply_service_policy_to_runtime(policy, inner);
            }
            if let Some(ts) = data.get("tailscale") {
                tailscale.apply_broker_snapshot(ts);
            }
            if let Some(et) = data.get("easytier") {
                easytier.apply_broker_snapshot(et);
            }
            apply_service_vdd_status_to_runtime(data, inner);
            if let Some(host_data) = data.get("host") {
                let phase = host_data.get("phase").and_then(Value::as_str);
                let err = host_data.get("error").and_then(Value::as_str).map(|s| {
                    if s.is_empty() {
                        None
                    } else {
                        Some(s.to_owned())
                    }
                });
                let effect = host.apply_service_host_state(phase, err);
                if effect.needs_reattach {
                    if let Ok(handle) = tokio::runtime::Handle::try_current() {
                        let host_ref = Arc::clone(host);
                        handle.spawn(async move {
                            let _ = host_ref.reattach_if_desired().await;
                        });
                    }
                }
            }
        }
        "vdd.status" => {
            apply_service_vdd_status_to_runtime(data, inner);
        }
        "policy" => {
            apply_service_policy_to_runtime(data, inner);
        }
        "tailscale.event" => {
            tailscale.handle_event_value(data);
        }
        "easytier.event" => {
            easytier.handle_event_value(data);
        }
        "host.state" => {
            let phase = data.get("phase").and_then(Value::as_str);
            let err = data.get("error").and_then(Value::as_str).map(|s| {
                if s.is_empty() {
                    None
                } else {
                    Some(s.to_owned())
                }
            });
            // Route through HostController so active transitions ("starting"/"stopping")
            // remain authoritative and RuntimeState.host_state never diverges. HostController's
            // on_change callback updates RuntimeState.host_state and emits EVENT_STATE.
            let effect = host.apply_service_host_state(phase, err);
            if effect.needs_reattach {
                if let Ok(handle) = tokio::runtime::Handle::try_current() {
                    let host_ref = Arc::clone(host);
                    handle.spawn(async move {
                        let _ = host_ref.reattach_if_desired().await;
                    });
                }
            }
            return;
        }
        _ => return,
    }
    if let Some(app) = app_handle.lock().ok().and_then(|g| g.clone()) {
        if let Some(st) = app.try_state::<SharedState>() {
            let _ = app.emit(EVENT_STATE, &st.build_snapshot());
        }
    }
}

#[cfg(any(target_os = "windows", test))]
fn authoritative_gamepad_driver_conf_path(local_conf_path: &Path) -> PathBuf {
    #[cfg(target_os = "windows")]
    {
        if let Ok(program_data) = std::env::var("ProgramData") {
            let trimmed = program_data.trim();
            if !trimmed.is_empty() {
                let svc_conf = PathBuf::from(trimmed)
                    .join("SideLantern")
                    .join("host")
                    .join("config")
                    .join("sunshine.conf");
                if svc_conf.is_file() && std::fs::File::open(&svc_conf).is_ok() {
                    return svc_conf;
                }
            }
        }
    }
    local_conf_path.to_path_buf()
}

#[cfg(any(target_os = "windows", test))]
fn apply_service_policy_gamepad_driver(
    g: &mut RuntimeState,
    driver: &str,
    is_windows: bool,
) {
    g.service_gamepad_driver = Some(driver.to_owned());
    let conf_path = g.sunshine_config_path();
    let _ = sync_gamepad_driver(&conf_path, driver);
    let current_mode = g
        .service_gamepad_mode
        .clone()
        .unwrap_or_else(|| g.gamepad_driver.gamepad_mode.clone());
    g.gamepad_driver = status_from_probe_with_mode(
        is_windows,
        g.gamepad_driver.installed,
        g.gamepad_driver.needs_reboot,
        driver,
        &current_mode,
    );
}

#[cfg(any(target_os = "windows", test))]
fn apply_service_policy_gamepad_mode(
    g: &mut RuntimeState,
    mode: &str,
    is_windows: bool,
) {
    g.service_gamepad_mode = Some(mode.to_owned());
    let conf_path = g.sunshine_config_path();
    let _ = sync_gamepad_mode(&conf_path, mode);
    let current_driver = g
        .service_gamepad_driver
        .clone()
        .unwrap_or_else(|| g.gamepad_driver.active_driver.clone());
    g.gamepad_driver = status_from_probe_with_mode(
        is_windows,
        g.gamepad_driver.installed,
        g.gamepad_driver.needs_reboot,
        &current_driver,
        mode,
    );
}

#[cfg(any(target_os = "windows", test))]
fn apply_service_policy_to_runtime(policy: &Value, inner: &Arc<Mutex<RuntimeState>>) {
    let Ok(mut g) = inner.lock() else {
        return;
    };
    if let Some(allow) = policy.get("allowRemoteControl").and_then(Value::as_bool) {
        if g.client_store.get_state().allow_remote_control != allow {
            let _ = g.client_store.set_allow_remote_control(allow);
        }
    }
    if let Some(raw_driver) = policy.get("gamepadDriver").and_then(Value::as_str) {
        if let Ok(driver) = parse_gamepad_driver(raw_driver) {
            apply_service_policy_gamepad_driver(&mut g, driver, cfg!(target_os = "windows"));
        }
    }
    if let Some(raw_mode) = policy.get("gamepad").and_then(Value::as_str) {
        if let Ok(mode) = parse_gamepad_mode(raw_mode) {
            apply_service_policy_gamepad_mode(&mut g, mode, cfg!(target_os = "windows"));
        }
    }
    let pre_login = policy.get("preLoginEnabled").and_then(Value::as_bool);
    let prevent_sleep = policy.get("preventSleep").and_then(Value::as_bool);
    let remote_only = policy.get("remoteOnlyMode").and_then(Value::as_bool);
    let host_port = policy
        .get("hostPort")
        .and_then(Value::as_u64)
        .and_then(|p| u16::try_from(p).ok());
    if let Some(port) = host_port {
        g.host_port = port;
    }
    let changed = pre_login.is_some_and(|v| {
        g.preferences.pre_login_enabled != v || g.preferences.launch_at_login != v
    }) || prevent_sleep.is_some_and(|v| g.preferences.prevent_sleep != v)
        || remote_only.is_some_and(|v| g.preferences.remote_only_mode != v)
        || host_port.is_some_and(|p| g.preferences.host_port != Some(p));
    if changed {
        let _ = g.apply_preferences_patch(PreferencesPatch {
            launch_at_login: pre_login,
            pre_login_enabled: pre_login,
            prevent_sleep,
            remote_only_mode: remote_only,
            host_port,
            ..Default::default()
        });
    }
}

struct DefaultHostOpener {
    inner: Arc<Mutex<RuntimeState>>,
    resource_dir: Arc<Mutex<Option<PathBuf>>>,
    storage: Arc<dyn SecretStorage>,
    diagnostics: Arc<DiagnosticsLog>,
    #[cfg_attr(not(target_os = "windows"), allow(dead_code))]
    service_client: Arc<tokio::sync::Mutex<Option<Arc<ControlClient>>>>,
}

impl DefaultHostOpener {
    fn prepare_launch_profile(
        &self,
        platform: &str,
    ) -> Result<(PreparedProfile, u16, bool), HostError> {
        let (data_dir, port, installed, remote_only, saved_bind, has_pending_remote_only) = self
            .inner
            .lock()
            .map(|g| {
                let (remote_only, saved_bind, is_pending) = match g.pending_remote_only.as_ref() {
                    Some((_, pending)) => (
                        pending.enabled,
                        pending.restore_bind_address.clone(),
                        true,
                    ),
                    None => (
                        resolve_remote_only_mode(Some(&g.preferences)),
                        resolve_remote_only_previous_bind_address(Some(&g.preferences)),
                        false,
                    ),
                };
                (
                    g.data_dir.clone(),
                    g.host_port,
                    g.installed,
                    remote_only,
                    saved_bind,
                    is_pending,
                )
            })
            .map_err(|_| HostError::message("Application state lock poisoned."))?;

        let res_dir = self.resource_dir.lock().ok().and_then(|g| g.clone());
        let source_dir = resolve_sunshine_source_dir(res_dir.as_deref(), platform).ok_or_else(
            || HostError::message("未找到内置的 Sunshine 串流引擎目录，请重新安装或构建 SideLantern。"),
        )?;

        let target_dir = data_dir.join("host");
        std::fs::create_dir_all(&target_dir)
            .map_err(|e| HostError::message(format!("无法创建主机配置目录：{e}")))?;
        let profile = prepare_profile(
            &source_dir,
            &target_dir,
            port,
            self.storage.as_ref(),
            installed,
            platform,
        )
        .map_err(HostError::message)?;

        let sync = sync_remote_only_config(&profile.config, remote_only, &saved_bind)
            .map_err(HostError::message)?;
        if !has_pending_remote_only
            && remote_only
            && !sync.previous_bind_address.is_empty()
            && saved_bind.is_empty()
        {
            if let Ok(mut g) = self.inner.lock() {
                let _ = g.apply_preferences_patch(PreferencesPatch {
                    remote_only_previous_bind_address: Some(sync.previous_bind_address),
                    ..Default::default()
                });
            }
        }
        Ok((profile, port, installed))
    }
}

#[cfg(not(target_os = "windows"))]
async fn probe_sunshine_ready(
    profile: &PreparedProfile,
    management_port: u16,
) -> Result<(Arc<SunshineClient>, (Value, String)), String> {
    let mut cached_client = None;
    probe_sunshine_ready_cached(profile, management_port, &mut cached_client).await
}

async fn sync_management_creds_to_service(
    service_client: &tokio::sync::Mutex<Option<Arc<ControlClient>>>,
    creds_path: &Path,
) -> Result<(), String> {
    let Some(client) = service_client.lock().await.clone() else {
        return Ok(());
    };
    if let Ok(raw_creds) = std::fs::read_to_string(creds_path) {
        if let Ok(creds_val) = serde_json::from_str::<Value>(&raw_creds) {
            if let (Some(u), Some(s), Some(p)) = (
                creds_val.get("username").and_then(Value::as_str),
                creds_val.get("salt").and_then(Value::as_str),
                creds_val.get("password").and_then(Value::as_str),
            ) {
                client.set_management_creds(u, s, p).await?;
            }
        }
    }
    Ok(())
}

/// Returns `true` when `path` can be opened and read as a non-empty certificate file.
///
/// Using a real read rather than `Path::is_file()` ensures Windows ACL denials on
/// `C:\ProgramData\SideLantern\host\config\credentials\cacert.pem` trigger fallback
/// to `host.get_cert` instead of looping on `ERROR_ACCESS_DENIED`.
#[cfg(any(target_os = "windows", test))]
fn is_readable_cert_file(path: &Path) -> bool {
    std::fs::read(path)
        .map(|bytes| !bytes.is_empty())
        .unwrap_or(false)
}

/// Bounds a single startup `get_cert()` + probe iteration to `remaining` so slow calls
/// cannot overrun `ENGINE_STARTUP_TIMEOUT`.
#[cfg(any(target_os = "windows", test))]
async fn probe_sunshine_ready_bounded(
    profile: &PreparedProfile,
    management_port: u16,
    cached_client: &mut Option<(Vec<u8>, Arc<SunshineClient>)>,
    remaining: std::time::Duration,
) -> Result<(Arc<SunshineClient>, (Value, String)), String> {
    if remaining.is_zero() {
        return Err("Timed out waiting for Sunshine readiness.".to_owned());
    }
    match tokio::time::timeout(
        remaining,
        probe_sunshine_ready_cached(profile, management_port, cached_client),
    )
    .await
    {
        Ok(res) => res,
        Err(_) => Err("Timed out waiting for Sunshine readiness.".to_owned()),
    }
}

async fn probe_sunshine_ready_cached(
    profile: &PreparedProfile,
    management_port: u16,
    cached_client: &mut Option<(Vec<u8>, Arc<SunshineClient>)>,
) -> Result<(Arc<SunshineClient>, (Value, String)), String> {
    let cert_pem = std::fs::read(&profile.certificate)
        .map_err(|e| format!("Waiting for Sunshine certificate: {e}"))?;
    let api = match cached_client.as_ref() {
        Some((cached_pem, client)) if *cached_pem == cert_pem => Arc::clone(client),
        _ => {
            let fresh = Arc::new(SunshineClient::new(
                management_port,
                &profile.username,
                &profile.password,
                &cert_pem,
            )?);
            *cached_client = Some((cert_pem, Arc::clone(&fresh)));
            fresh
        }
    };
    api.ping().await?;
    let settings = api.get_settings().await?;
    let output_id = api.get_output().await.unwrap_or_default();
    Ok((api, (settings, output_id)))
}

impl DefaultHostOpener {
    fn open_inner(
        &self,
        cancel_rx: tokio::sync::watch::Receiver<u64>,
        cancel_gen: u64,
    ) -> crate::host_controller::BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>> {
        let platform = node_platform_name();
        let prepared = self.prepare_launch_profile(platform);
        let diagnostics = Arc::clone(&self.diagnostics);
        Box::pin(async move {
            let (profile, port, _installed) = prepared?;
            let mgmt_port = port.saturating_add(1);
            diagnostics.append(
                "desktop",
                &format!("starting Sunshine engine (platform={platform}, port={port})"),
            );

            if *cancel_rx.borrow() != cancel_gen
                || crate::managed_process::global_registry().is_shutting_down()
            {
                return Err(HostError::message("串流主机启动已取消。"));
            }

            #[cfg(target_os = "windows")]
            {
                let open_started = std::time::Instant::now();
                let maybe_client = self.service_client.lock().await.clone();
                if let Some(client) = maybe_client {
                    // Sync per-user management credential hash (never plaintext password) so
                    // Sunshine's ProgramData sl-management.json always matches management.dpapi.
                    // Propagate errors instead of silently continuing with mismatched creds.
                    if let Ok(raw_creds) = std::fs::read_to_string(&profile.credentials) {
                        if let Ok(creds_val) = serde_json::from_str::<Value>(&raw_creds) {
                            if let (Some(u), Some(s), Some(p)) = (
                                creds_val.get("username").and_then(Value::as_str),
                                creds_val.get("salt").and_then(Value::as_str),
                                creds_val.get("password").and_then(Value::as_str),
                            ) {
                                let creds_inst = std::time::Instant::now();
                                match client.set_management_creds(u, s, p).await {
                                    Ok(()) => diagnostics.append(
                                        "desktop",
                                        &format!(
                                            "open_inner: set_management_creds ok ({}ms)",
                                            creds_inst.elapsed().as_millis()
                                        ),
                                    ),
                                    Err(err) => {
                                        diagnostics.append(
                                            "desktop",
                                            &format!(
                                                "open_inner: set_management_creds failed ({}ms): {err}",
                                                creds_inst.elapsed().as_millis()
                                            ),
                                        );
                                        return Err(HostError::message(err));
                                    }
                                }
                            }
                        }
                    }
                    let start_rpc_inst = std::time::Instant::now();
                    match client.call("host.start", json!({})).await {
                        Ok(_) => diagnostics.append(
                            "desktop",
                            &format!(
                                "open_inner: host.start ok ({}ms)",
                                start_rpc_inst.elapsed().as_millis()
                            ),
                        ),
                        Err(err) => {
                            diagnostics.append(
                                "desktop",
                                &format!(
                                    "open_inner: host.start failed ({}ms): {err}",
                                    start_rpc_inst.elapsed().as_millis()
                                ),
                            );
                            return Err(HostError::message(err));
                        }
                    }
                    let deadline = tokio::time::Instant::now() + ENGINE_STARTUP_TIMEOUT;
                    let mut last_err = String::new();
                    let mut logged_first_err = false;
                    let mut attempts: u32 = 0;
                    let mut cached_client = None;
                    let mut effective_profile = profile.clone();
                    let machine_cert = std::env::var("ProgramData")
                        .ok()
                        .map(|pd| {
                            PathBuf::from(pd)
                                .join("SideLantern")
                                .join("host")
                                .join("config")
                                .join("credentials")
                                .join("cacert.pem")
                        })
                        .filter(|p| is_readable_cert_file(p));
                    let mut temp_cert_path: Option<PathBuf> = None;
                    let cert_source = if let Some(cert_path) = machine_cert {
                        effective_profile.certificate = cert_path;
                        "programdata"
                    } else if let Ok(cert_pem) = client.get_cert().await {
                        let fallback_cert = profile.root.join("service-cacert.pem");
                        if std::fs::write(&fallback_cert, cert_pem.as_bytes()).is_ok() {
                            effective_profile.certificate = fallback_cert.clone();
                            temp_cert_path = Some(fallback_cert);
                            "service-get-cert"
                        } else {
                            "local"
                        }
                    } else {
                        "local"
                    };
                    diagnostics.append(
                        "desktop",
                        &format!("open_inner: cert source={cert_source}"),
                    );
                    while tokio::time::Instant::now() < deadline {
                        let remaining =
                            deadline.saturating_duration_since(tokio::time::Instant::now());
                        if remaining.is_zero() {
                            break;
                        }
                        let cancelled = *cancel_rx.borrow() != cancel_gen;
                        let shutting_down =
                            crate::managed_process::global_registry().is_shutting_down();
                        if cancelled || shutting_down {
                            if should_stop_control_pipe_host(cancelled, shutting_down) {
                                let _ = client.call("host.stop", json!({})).await;
                            }
                            return Err(HostError::message("串流主机启动已取消。"));
                        }
                        if !is_readable_cert_file(&effective_profile.certificate) {
                            if let Ok(Ok(cert_pem)) =
                                tokio::time::timeout(remaining, client.get_cert()).await
                            {
                                let fallback_cert = profile.root.join("service-cacert.pem");
                                if std::fs::write(&fallback_cert, cert_pem.as_bytes()).is_ok() {
                                    effective_profile.certificate = fallback_cert.clone();
                                    temp_cert_path = Some(fallback_cert);
                                    diagnostics.append(
                                        "desktop",
                                        "open_inner: cert source=service-get-cert (retry)",
                                    );
                                }
                            }
                        }
                        let probe_remaining =
                            deadline.saturating_duration_since(tokio::time::Instant::now());
                        if probe_remaining.is_zero() {
                            break;
                        }
                        attempts = attempts.saturating_add(1);
                        match probe_sunshine_ready_bounded(
                            &effective_profile,
                            mgmt_port,
                            &mut cached_client,
                            probe_remaining,
                        )
                        .await
                        {
                            Ok((api, (initial_settings, initial_output_id))) => {
                                let _ = temp_cert_path;
                                let cancelled = *cancel_rx.borrow() != cancel_gen;
                                let shutting_down =
                                    crate::managed_process::global_registry().is_shutting_down();
                                if cancelled || shutting_down {
                                    if should_stop_control_pipe_host(cancelled, shutting_down) {
                                        let _ = client.call("host.stop", json!({})).await;
                                    }
                                    return Err(HostError::message("串流主机启动已取消。"));
                                }
                                diagnostics.append(
                                    "desktop",
                                    &format!(
                                        "Sunshine engine ready (elapsed={}ms, attempts={attempts}, cert={cert_source})",
                                        open_started.elapsed().as_millis()
                                    ),
                                );
                                return Ok(Arc::new(ManagedHostSession {
                                    api,
                                    initial_settings,
                                    initial_output_id,
                                    backend: ManagedEngineBackend::ControlPipe(client),
                                }) as Arc<dyn HostSession>);
                            }
                            Err(err) => {
                                if !logged_first_err {
                                    diagnostics.append(
                                        "desktop",
                                        &format!(
                                            "open_inner: first probe error (attempt={attempts}, elapsed={}ms): {err}",
                                            open_started.elapsed().as_millis()
                                        ),
                                    );
                                    logged_first_err = true;
                                }
                                last_err = err;
                                let sleep_for = std::time::Duration::from_millis(150).min(
                                    deadline.saturating_duration_since(tokio::time::Instant::now()),
                                );
                                if !sleep_for.is_zero() {
                                    tokio::time::sleep(sleep_for).await;
                                }
                            }
                        }
                    }
                    diagnostics.append(
                        "desktop",
                        &format!(
                            "open_inner: timed out (elapsed={}ms, attempts={attempts}): {last_err}",
                            open_started.elapsed().as_millis()
                        ),
                    );
                    return Err(HostError::message(if last_err.is_empty() {
                        "串流引擎未就绪。请查看引擎日志。".to_owned()
                    } else {
                        format!("串流引擎未就绪。请查看引擎日志。（{last_err}）")
                    }));
                }

                let service = crate::windows_service::launch_service_engine(
                    port,
                    ENGINE_STARTUP_TIMEOUT,
                )
                .await
                .map_err(|err| HostError {
                    message: err.message,
                    code: Some(err.code),
                    service_error_code: err.service_error_code,
                    port_conflict: None,
                    non_recoverable: false,
                })?;

                let deadline = tokio::time::Instant::now() + ENGINE_STARTUP_TIMEOUT;
                let mut last_err = String::new();
                let mut cached_client = None;
                while tokio::time::Instant::now() < deadline {
                    let remaining =
                        deadline.saturating_duration_since(tokio::time::Instant::now());
                    if remaining.is_zero() {
                        break;
                    }
                    if *cancel_rx.borrow() != cancel_gen
                        || crate::managed_process::global_registry().is_shutting_down()
                    {
                        let _ = service.stop().await;
                        return Err(HostError::message("串流主机启动已取消。"));
                    }
                    match probe_sunshine_ready_bounded(
                        &profile,
                        mgmt_port,
                        &mut cached_client,
                        remaining,
                    )
                    .await
                    {
                        Ok((api, (initial_settings, initial_output_id))) => {
                            return Ok(Arc::new(ManagedHostSession {
                                api,
                                initial_settings,
                                initial_output_id,
                                backend: ManagedEngineBackend::Service(service),
                            }) as Arc<dyn HostSession>);
                        }
                        Err(err) => {
                            last_err = err;
                            let sleep_for = std::time::Duration::from_millis(150).min(
                                deadline.saturating_duration_since(tokio::time::Instant::now()),
                            );
                            if !sleep_for.is_zero() {
                                tokio::time::sleep(sleep_for).await;
                            }
                        }
                    }
                }
                let _ = service.stop().await;
                return Err(HostError::message(if last_err.is_empty() {
                    "串流引擎未就绪。请查看引擎日志。".to_owned()
                } else {
                    format!("串流引擎未就绪。请查看引擎日志。（{last_err}）")
                }));
            }

            #[cfg(not(target_os = "windows"))]
            {
                #[cfg(target_os = "macos")]
                {
                    let reclaim_root = profile.root.clone();
                    let reclaim_exe = profile.executable.clone();
                    let diag_reclaim = Arc::clone(&diagnostics);
                    let _ = tokio::task::spawn_blocking(move || {
                        crate::managed_process::reclaim_stale_managed_engine(
                            &reclaim_root,
                            Some(&reclaim_exe),
                            &move |line| diag_reclaim.append("desktop", line),
                        );
                    })
                    .await;
                }

                if *cancel_rx.borrow() != cancel_gen
                    || crate::managed_process::global_registry().is_shutting_down()
                {
                    return Err(HostError::message("串流主机启动已取消。"));
                }

                if let Err(err) = ensure_ports_available(port) {
                    return Err(HostError {
                        message: err.message,
                        code: Some(err.code),
                        service_error_code: None,
                        port_conflict: Some(PortConflict {
                            port: err.conflict_port,
                            protocol: err.conflict_protocol,
                            base_port: err.conflict_base_port,
                            system_code: err.system_code,
                        }),
                        non_recoverable: true,
                    });
                }

                if *cancel_rx.borrow() != cancel_gen
                    || crate::managed_process::global_registry().is_shutting_down()
                {
                    return Err(HostError::message("串流主机启动已取消。"));
                }

                let engine = crate::engine::launch_engine(&profile, port, platform, None)
                    .map_err(HostError::message)?;
                match crate::engine::wait_for_engine_cancellable(
                    &engine,
                    ENGINE_STARTUP_TIMEOUT,
                    cancel_rx,
                    cancel_gen,
                    || probe_sunshine_ready(&profile, mgmt_port),
                )
                .await
                {
                    Ok((api, (initial_settings, initial_output_id))) => Ok(Arc::new(
                        ManagedHostSession {
                            api,
                            initial_settings,
                            initial_output_id,
                            backend: ManagedEngineBackend::Direct(engine),
                        },
                    ) as Arc<dyn HostSession>),
                    Err(err) => {
                        let _ = engine.stop().await;
                        Err(HostError::message(err))
                    }
                }
            }
        })
    }
}

impl HostOpener for DefaultHostOpener {
    fn open(
        &self,
    ) -> crate::host_controller::BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>> {
        let (_tx, rx) = tokio::sync::watch::channel(0u64);
        self.open_inner(rx, 0)
    }

    fn open_cancellable(
        &self,
        cancel_rx: tokio::sync::watch::Receiver<u64>,
        cancel_gen: u64,
    ) -> crate::host_controller::BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>> {
        self.open_inner(cancel_rx, cancel_gen)
    }
}

/// Resolves the Sunshine engine source directory suitable for [`prepare_profile`].
pub fn resolve_sunshine_source_dir(resource_dir: Option<&Path>, platform: &str) -> Option<PathBuf> {
    let is_windows = platform == "win32";
    let is_valid = |dir: &Path| -> bool {
        if is_windows {
            dir.join("sunshine.exe").is_file() && dir.join("assets").join("apps.json").is_file()
        } else {
            (dir.join("MacOS").join("Sunshine").is_file()
                && dir.join("Resources").join("assets").is_dir())
                || (dir.join("Contents").join("MacOS").join("Sunshine").is_file()
                    && dir.join("Contents").join("Resources").join("assets").is_dir())
                || (dir.join("sunshine").is_file() && dir.join("assets").is_dir())
        }
    };
    let mut candidates = Vec::new();
    if let Some(res) = resource_dir {
        for root in resource_roots_for_platform(res, is_windows) {
            candidates.push(root.join("engine"));
            candidates.push(root);
        }
    }
    if let Ok(env_path) = std::env::var("SIDELANTERN_SUNSHINE_BIN") {
        let bin = PathBuf::from(env_path.trim());
        if !bin.as_os_str().is_empty() {
            for ancestor in bin.ancestors().skip(1).take(3) {
                candidates.push(ancestor.to_path_buf());
            }
        }
    }
    candidates.into_iter().find(|p| is_valid(p))
}

/// Resolves `ProbeVirtualDisplay.exe` from Tauri resources on Windows or env override.
pub fn resolve_probe_binary(resource_dir: Option<&Path>) -> Option<PathBuf> {
    let mut candidates = Vec::new();
    if let Some(res) = resource_dir {
        for root in resource_roots_for_platform(res, true) {
            candidates.push(root.join("ProbeVirtualDisplay.exe"));
        }
    }
    if let Ok(env_path) = std::env::var("SIDELANTERN_PROBE_BIN") {
        if !env_path.trim().is_empty() {
            candidates.push(PathBuf::from(env_path));
        }
    }
    candidates.into_iter().find(|p| p.is_file())
}

fn format_windows_probe_status(
    probe: &ProbeResult,
    engine_outputs: Option<&[Value]>,
    engine_stopped: bool,
) -> Value {
    if probe.is_unhealthy_driver() {
        let state = probe.state.as_deref().unwrap_or("problem");
        let code = probe
            .problem_code
            .unwrap_or(if state == "disabled" { 22 } else { 0 });
        return json!({
            "available": false,
            "controllable": false,
            "detected": true,
            "installed": true,
            "driverPresent": true,
            "driver": "sidelantern-vdd",
            "driverState": state,
            "driverProblemCode": code,
            "enabled": false,
            "modes": [],
            "outputs": [],
            "reason": crate::virtual_display::format_unhealthy_vdd_reason(state, Some(code)),
        });
    }
    if !probe.detected {
        return json!({
            "available": false,
            "controllable": false,
            "detected": false,
            "enabled": false,
            "modes": [],
            "outputs": [],
            "reason": "未检测到 MttVDD 虚拟显示驱动。"
        });
    }

    let outputs: Vec<Value> = probe
        .outputs
        .iter()
        .map(|o| {
            let modes = supported_modes(&o.modes);
            let mut entry = json!({
                "windowsName": o.windows_name,
                "modes": modes,
            });
            if let Some(ref m) = o.mode {
                if m.is_valid() {
                    entry.as_object_mut().unwrap().insert(
                        "mode".to_owned(),
                        serde_json::to_value(m).unwrap_or(Value::Null),
                    );
                }
            }
            if is_windows_display_name(&o.windows_name) {
                if let Some(items) = engine_outputs {
                    let mut matches = std::collections::BTreeSet::new();
                    for item in items {
                        let Some(dname) = item.get("display_name").and_then(Value::as_str) else {
                            continue;
                        };
                        let Some(did) = item.get("device_id").and_then(Value::as_str) else {
                            continue;
                        };
                        if dname.eq_ignore_ascii_case(&o.windows_name) && is_device_uuid_braced(did)
                        {
                            matches.insert(did.to_ascii_lowercase());
                        }
                    }
                    if matches.len() == 1 {
                        if let Some(id) = matches.into_iter().next() {
                            entry
                                .as_object_mut()
                                .unwrap()
                                .insert("outputId".to_owned(), Value::String(id));
                        }
                    }
                }
            }
            entry
        })
        .collect();

    let single_output = (outputs.len() == 1).then(|| &outputs[0]);
    let modes = single_output
        .and_then(|o| o.get("modes"))
        .cloned()
        .unwrap_or_else(|| json!([]));
    let is_sidelantern = probe
        .driver
        .as_deref()
        .is_some_and(crate::virtual_display::is_sidelantern_vdd_driver);
    let reason = if is_sidelantern {
        if engine_stopped {
            "已检测到 SideLantern 虚拟显示驱动，启动服务后可按需创建虚拟屏。"
        } else {
            "SideLantern 虚拟显示驱动已就绪，支持无线副屏的客户端连接时会按需自动创建虚拟屏。"
        }
    } else if engine_stopped {
        "已检测到 MttVDD 虚拟显示驱动，启动服务后可在此启停和调整分辨率。"
    } else if !outputs.is_empty() {
        "已检测到共享虚拟显示器。请在 Windows 或驱动控制面板中启停和修改模式。"
    } else {
        "驱动已安装。支持无线副屏的客户端连接时会尝试自动启用虚拟屏。如果驱动尚未提供虚拟屏，请在驱动控制面板中启用一个。"
    };
    let mut out = json!({
        "available": is_sidelantern,
        "controllable": false,
        "detected": true,
        "enabled": !outputs.is_empty(),
        "modes": modes,
        "outputs": outputs,
        "reason": reason,
    });
    if is_sidelantern {
        let map = out.as_object_mut().unwrap();
        map.insert("installed".to_owned(), Value::Bool(true));
        map.insert("driverPresent".to_owned(), Value::Bool(true));
        map.insert(
            "driver".to_owned(),
            Value::String("sidelantern-vdd".to_owned()),
        );
    } else if let Some(ref drv) = probe.driver {
        out.as_object_mut()
            .unwrap()
            .insert("driver".to_owned(), Value::String(drv.clone()));
    }
    if let Some(output_id) = single_output
        .and_then(|o| o.get("outputId"))
        .and_then(Value::as_str)
    {
        if !output_id.is_empty() {
            out.as_object_mut()
                .unwrap()
                .insert("outputId".to_owned(), Value::String(output_id.to_owned()));
        }
    }
    out
}

/// Formats virtual display status for the active platform (`darwin` or `win32`).
pub fn format_virtual_display_status(
    platform: &str,
    managed: Option<&Value>,
    probe_result: Option<&ProbeResult>,
) -> Value {
    format_virtual_display_status_detailed(platform, managed, probe_result, None, false)
}

/// Formats virtual display status with optional engine display mappings and stopped state.
///
/// Mirrors the JSON shape returned by Electron's `desktop/lib/virtual-display.cjs`:
/// `{ available, controllable, detected, enabled, modes, outputs, reason, outputId?, syncResolution? }`.
pub fn format_virtual_display_status_detailed(
    platform: &str,
    managed: Option<&Value>,
    probe_result: Option<&ProbeResult>,
    engine_outputs: Option<&[Value]>,
    engine_stopped: bool,
) -> Value {
    if platform == "win32" {
        if let Some(m) = managed {
            return format_windows_managed_status(m);
        }
        if let Some(probe) = probe_result {
            return format_windows_probe_status(probe, engine_outputs, engine_stopped);
        }
        return format_windows_managed_status(&json!({
            "available": false,
            "detected": false,
        }));
    }
    format_mac_status(managed)
}

fn format_windows_probe_error() -> Value {
    json!({
        "available": false,
        "controllable": false,
        "detected": false,
        "enabled": false,
        "modes": [],
        "outputs": [],
        "reason": "无法读取 Windows 虚拟显示器状态。"
    })
}

/// Caches a Windows `ProbeVirtualDisplay.exe` result and updates `display` when no live managed
/// virtual display status is active. Returns `true` when `display` changed.
#[cfg(any(target_os = "windows", test))]
fn apply_windows_probe_result(inner: &Arc<Mutex<RuntimeState>>, probe: ProbeResult) -> bool {
    let Ok(mut g) = inner.lock() else {
        return false;
    };
    g.last_windows_probe = Some(probe.clone());
    let host_running = g.host_state.phase == "running";
    let has_managed_display = g
        .display
        .get("available")
        .and_then(Value::as_bool)
        .unwrap_or(false);
    let probe_is_sidelantern = probe.detected
        && probe
            .driver
            .as_deref()
            .is_some_and(is_sidelantern_vdd_driver);
    let probe_is_unhealthy = probe.is_unhealthy_driver();
    if host_running && has_managed_display && !probe_is_unhealthy {
        return false;
    }
    let next = if host_running && (probe_is_sidelantern || probe_is_unhealthy) {
        let merged = merge_windows_managed_with_probe(&g.display, Some(&probe));
        format_windows_managed_status(&merged)
    } else {
        format_virtual_display_status_detailed(
            "win32",
            None,
            Some(&probe),
            None,
            !host_running,
        )
    };
    if g.display != next {
        g.display = next;
        true
    } else {
        false
    }
}

/// Determines whether the executable is running inside an installed/packaged layout.
pub fn detect_is_packaged_at(exe_path: &Path, is_release_build: bool, platform: &str) -> bool {
    detect_is_packaged_at_with_appdir(exe_path, is_release_build, platform, None)
}

/// Determines whether the executable is running inside an installed/packaged layout,
/// accounting for an optional Linux AppImage `$APPDIR` mount path.
pub fn detect_is_packaged_at_with_appdir(
    exe_path: &Path,
    is_release_build: bool,
    platform: &str,
    appdir: Option<&str>,
) -> bool {
    if !is_release_build {
        return false;
    }
    match platform {
        "darwin" => exe_path
            .parent()
            .and_then(|macos| macos.file_name().zip(macos.parent()))
            .and_then(|(macos_name, contents)| (macos_name == "MacOS").then_some(contents))
            .and_then(|contents| contents.file_name().zip(contents.parent()))
            .is_some_and(|(contents_name, app)| {
                contents_name == "Contents"
                    && app.extension().and_then(|e| e.to_str()) == Some("app")
            }),
        "win32" => exe_path.parent().is_some_and(|dir| {
            let resources = dir.join("resources");
            resources.is_dir()
                && (resources.join("SideLanternService.exe").is_file()
                    || resources.join("engine").join("sunshine.exe").is_file())
        }),
        "linux" => crate::platform_linux::is_appimage_packaged_at(exe_path, appdir),
        _ => false,
    }
}

/// Detects whether the current running binary is packaged/installed.
pub fn is_packaged() -> bool {
    let appdir = std::env::var(crate::platform_linux::ENV_APPDIR).ok();
    std::env::current_exe().ok().is_some_and(|exe| {
        detect_is_packaged_at_with_appdir(
            &exe,
            cfg!(not(debug_assertions)),
            node_platform_name(),
            appdir.as_deref(),
        )
    })
}

/// Returns candidate resource roots for `resource_dir`.
///
/// On Windows, Tauri v2 reports `<InstallDir>` as `resource_dir()` while the NSIS installer
/// places runtime payloads under `<InstallDir>\resources\`.
pub fn resource_roots_for_platform(resource_dir: &Path, is_windows: bool) -> Vec<PathBuf> {
    let mut roots = Vec::with_capacity(if is_windows { 2 } else { 1 });
    if is_windows {
        roots.push(resource_dir.join("resources"));
    }
    roots.push(resource_dir.to_path_buf());
    roots
}

/// Resolves the bundled `Sunshine` engine executable from Tauri resources or env override.
pub fn resolve_sunshine_binary(resource_dir: Option<&Path>) -> Option<PathBuf> {
    let exe_name = if cfg!(target_os = "windows") {
        "sunshine.exe"
    } else {
        "Sunshine"
    };
    let mut candidates = Vec::new();
    if let Some(res) = resource_dir {
        for root in resource_roots_for_platform(res, cfg!(target_os = "windows")) {
            if cfg!(target_os = "macos") {
                candidates.push(root.join("engine").join("MacOS").join(exe_name));
                candidates.push(root.join("engine").join("MacOS").join("sunshine"));
            }
            candidates.push(root.join("engine").join(exe_name));
            candidates.push(root.join(exe_name));
        }
    }
    if let Ok(env_path) = std::env::var("SIDELANTERN_SUNSHINE_BIN") {
        if !env_path.trim().is_empty() {
            candidates.push(PathBuf::from(env_path));
        }
    }
    candidates.into_iter().find(|p| p.is_file())
}

/// Metadata about the active outbound remote stream for clipboard sync & teardown.
#[derive(Debug, Clone)]
pub struct ActiveRemoteSession {
    pub host_id: String,
    pub endpoint: GameStreamEndpoint,
    pub is_overlay: bool,
    pub provider_id: String,
}

/// Effective remote-only mode override active while an atomic toggle restarts the host.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PendingRemoteOnlyConfig {
    pub enabled: bool,
    pub restore_bind_address: String,
}

/// In-memory + persisted core runtime state held inside Tauri managed state.
pub struct RuntimeState {
    pub data_dir: PathBuf,
    pub preferences_store: PreferencesStore,
    pub preferences: Preferences,
    pub pending_remote_only: Option<(u64, PendingRemoteOnlyConfig)>,
    pub pending_remote_only_seq: u64,
    pub client_store: ClientStore,
    pub client_identity: Option<ClientIdentity>,
    pub diagnostics: Arc<DiagnosticsLog>,
    pub host_state: HostState,
    pub player_state: PlayerState,
    pub host_port: u16,
    pub display: Value,
    pub next_display_refresh: Option<std::time::Instant>,
    pub last_windows_probe: Option<ProbeResult>,
    pub service_vdd_state: Option<String>,
    pub service_vdd_problem_code: Option<u32>,
    pub virtual_mic: Value,
    pub virtual_mic_needs_reboot: bool,
    pub gamepad_driver: GamepadDriverStatus,
    pub service_gamepad_driver: Option<String>,
    pub service_gamepad_mode: Option<String>,
    pub last_copied_text: Option<String>,
    pub focus_pairing_id: Option<String>,
    pub focus_nonce: u64,
    pub pending_main_pairing_prompt: Option<Value>,
    pub installed: bool,
    pub client_only: bool,
    pub handheld_detected: bool,
    pub remote_access_json: Value,
    pub easytier_json: Value,
    pub remote_devices_override: Option<Vec<Value>>,
    pub update_override: Option<UpdateState>,
    pub active_remote_session: Option<ActiveRemoteSession>,
}

impl RuntimeState {
    /// Initializes runtime state backed by `data_dir`.
    pub fn new(data_dir: PathBuf, default_language: &str, installed: bool) -> Self {
        let preferences_store = PreferencesStore::new(&data_dir, default_language);
        let preferences = preferences_store.load();
        let handheld_detected = crate::platform_linux::detect_handheld_environment();
        let mut client_store = ClientStore::new(&data_dir);
        let _ = client_store.load_with_handheld(handheld_detected);
        let diagnostics = Arc::new(DiagnosticsLog::new(&data_dir, DEFAULT_MAX_LOG_BYTES));
        let host_port = resolve_active_host_port(installed, Some(&preferences), None);
        let display = format_virtual_display_status(node_platform_name(), None, None);
        let virtual_mic = get_virtual_mic_status(
            node_platform_name(),
            None,
            Path::new("."),
            Path::new(DEFAULT_INSTALL_PATH),
            false,
        );
        let local_conf_path = data_dir.join("host").join("config").join("sunshine.conf");
        #[cfg(any(target_os = "windows", test))]
        let probe_conf_path = authoritative_gamepad_driver_conf_path(&local_conf_path);
        #[cfg(not(any(target_os = "windows", test)))]
        let probe_conf_path = local_conf_path;
        let gamepad_driver = probe_gamepad_driver_status(
            &probe_conf_path,
            resolve_setup_support_path(None).as_deref(),
            false,
        );
        let player_state = PlayerState {
            available: false,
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
        };

        Self {
            data_dir,
            preferences_store,
            preferences,
            pending_remote_only: None,
            pending_remote_only_seq: 0,
            client_store,
            client_identity: None,
            diagnostics,
            host_state: HostState::default(),
            player_state,
            host_port,
            display,
            next_display_refresh: None,
            last_windows_probe: None,
            service_vdd_state: None,
            service_vdd_problem_code: None,
            virtual_mic,
            virtual_mic_needs_reboot: false,
            gamepad_driver,
            service_gamepad_driver: None,
            service_gamepad_mode: None,
            last_copied_text: None,
            focus_pairing_id: None,
            focus_nonce: 0,
            pending_main_pairing_prompt: None,
            installed,
            client_only: crate::platform_linux::is_client_only(),
            handheld_detected,
            remote_access_json: json!({
                "available": false,
                "enabled": false,
                "phase": "stopped",
                "displayAddress": "",
                "peers": []
            }),
            easytier_json: json!({
                "available": false,
                "enabled": false,
                "phase": "stopped",
                "displayAddress": "",
                "peers": []
            }),
            remote_devices_override: None,
            update_override: None,
            active_remote_session: None,
        }
    }

    fn next_pending_remote_only_token(&mut self) -> u64 {
        self.pending_remote_only_seq = self.pending_remote_only_seq.wrapping_add(1);
        self.pending_remote_only_seq
    }

    fn set_pending_remote_only(&mut self, token: u64, enabled: bool, restore_bind_address: &str) {
        self.pending_remote_only = Some((
            token,
            PendingRemoteOnlyConfig {
                enabled,
                restore_bind_address: restore_bind_address.to_owned(),
            },
        ));
    }

    fn clear_pending_remote_only(&mut self, token: u64) {
        if self
            .pending_remote_only
            .as_ref()
            .is_some_and(|(active_token, _)| *active_token == token)
        {
            self.pending_remote_only = None;
        }
    }

    fn sunshine_config_path(&self) -> PathBuf {
        self.data_dir
            .join("host")
            .join("config")
            .join("sunshine.conf")
    }

    /// Loads or creates the persisted client mTLS identity and caches it in memory.
    pub fn ensure_identity(&mut self) -> Result<ClientIdentity, String> {
        if let Some(ref id) = self.client_identity {
            return Ok(id.clone());
        }
        let fresh = load_or_create_client_identity(&self.data_dir)?;
        self.client_identity = Some(fresh.clone());
        Ok(fresh)
    }

    /// Builds an `AppState` snapshot matching the Electron renderer contract.
    pub fn snapshot(&self) -> AppState {
        let client_state = self.client_store.get_state();
        let remote_devices: Vec<Value> = self
            .remote_devices_override
            .clone()
            .unwrap_or_else(|| {
                client_state
                    .hosts
                    .iter()
                    .filter_map(|h| serde_json::to_value(h).ok())
                    .collect()
            });
        let client_settings =
            serde_json::to_value(&client_state.stream_settings).unwrap_or_else(|_| json!({}));

        let permissions = self
            .host_state
            .permissions
            .clone()
            .or_else(platform_macos::local_permissions_snapshot);

        AppState {
            phase: self.host_state.phase.clone(),
            error: self.host_state.error.clone(),
            port_conflict: self.host_state.port_conflict.clone(),
            recovery: self.host_state.recovery.clone(),
            legacy_pairing: self.host_state.legacy_pairing,
            settings: self.host_state.settings.clone(),
            output_id: self.host_state.output_id.clone(),
            permissions,
            mac_app_path: platform_macos::get_mac_app_bundle_path(),
            preferences: self.preferences.clone(),
            remote_only_mode: resolve_remote_only_mode(Some(&self.preferences)),
            pre_login_enabled: resolve_pre_login_enabled(Some(&self.preferences)),
            prevent_sleep: resolve_prevent_sleep(Some(&self.preferences)),
            client_only: self.client_only,
            handheld_detected: self.handheld_detected,
            display: self.display.clone(),
            virtual_mic: self.virtual_mic.clone(),
            gamepad_driver: self.gamepad_driver.clone(),
            remote_access: self.remote_access_json.clone(),
            easytier: self.easytier_json.clone(),
            allow_remote_control: client_state.allow_remote_control,
            migrated_from_legacy_host: client_state.migrated_from_legacy_host,
            client_settings,
            recent_host_id: client_state.recent_host_id,
            remote_devices,
            pairings: self.host_state.pairings.clone(),
            sessions: self.host_state.sessions.clone(),
            devices: self.host_state.devices.clone(),
            player: self.player_state.clone(),
            platform: node_platform_name().to_owned(),
            hostname: local_hostname(),
            local_device_name: local_hostname(),
            address: String::new(),
            host_port: self.host_port,
            default_host_port: DEFAULT_HOST_PORT,
            management_port: self.host_port.saturating_add(1),
            version: env!("CARGO_PKG_VERSION").to_owned(),
            update: self.update_override.clone().unwrap_or_default(),
            pending_pairing_prompt: None,
        }
    }

    /// Builds a `PairingPopupState` snapshot matching the pairing popup contract.
    pub fn pairing_snapshot(&self) -> PairingPopupState {
        let focus_pairing_id = self
            .focus_pairing_id
            .clone()
            .filter(|id| {
                self.host_state
                    .pairings
                    .iter()
                    .any(|p| p.get("id").and_then(Value::as_str) == Some(id.as_str()))
            })
            .or_else(|| {
                self.host_state
                    .pairings
                    .first()
                    .and_then(|p| p.get("id"))
                    .and_then(Value::as_str)
                    .map(str::to_owned)
            });
        PairingPopupState {
            phase: self.host_state.phase.clone(),
            pairings: self.host_state.pairings.clone(),
            focus_pairing_id,
            focus_nonce: self.focus_nonce,
            language: self.preferences.language.clone(),
            theme: self.preferences.theme.clone(),
            platform: node_platform_name().to_owned(),
        }
    }

    /// Applies a validated preferences patch, persists it atomically, and returns the updated snapshot.
    pub fn apply_preferences_patch(&mut self, patch: PreferencesPatch) -> Result<AppState, String> {
        let default_lang = i18n::normalize_language(&self.preferences.language).to_owned();
        let updated = merge_and_validate_patch(&self.preferences, patch, &default_lang)?;
        let saved = self.preferences_store.save(&updated)?;
        self.preferences = saved;
        if let Some(port) = self.preferences.host_port {
            self.host_port = port;
        }
        Ok(self.snapshot())
    }

    /// Validates clipboard payload length in UTF-16 code units (matching Electron JS `length`).
    pub fn validate_clipboard_text(value: &str) -> Result<(), String> {
        let utf16_len = value.encode_utf16().count();
        if utf16_len == 0 || utf16_len > MAX_CLIPBOARD_UTF16_UNITS {
            return Err("Invalid clipboard payload.".to_owned());
        }
        Ok(())
    }

    /// Records a validated clipboard write without touching OS clipboard (for unit tests).
    #[cfg(test)]
    pub fn copy_text_in_memory(&mut self, value: String) -> Result<bool, String> {
        Self::validate_clipboard_text(&value)?;
        self.last_copied_text = Some(value);
        Ok(true)
    }
}

fn local_hostname() -> String {
    std::env::var("HOSTNAME")
        .or_else(|_| std::env::var("COMPUTERNAME"))
        .ok()
        .map(|s| s.trim().trim_end_matches(".local").to_owned())
        .filter(|s| !s.is_empty())
        .unwrap_or_else(|| "SideLantern".to_owned())
}

fn open_external_url(url: &str) -> Result<(), String> {
    if !is_allowed_auth_url(url) && !url.starts_with("https://sidelantern.com") {
        return Err("Refused to open untrusted external URL.".to_owned());
    }
    #[cfg(target_os = "macos")]
    {
        std::process::Command::new("/usr/bin/open")
            .arg(url)
            .spawn()
            .map_err(|e| e.to_string())?;
        return Ok(());
    }
    #[cfg(target_os = "windows")]
    {
        let mut cmd = std::process::Command::new("cmd");
        crate::platform_windows::hide_std_window(&mut cmd);
        cmd.args(["/C", "start", "", url])
            .spawn()
            .map_err(|e| e.to_string())?;
        return Ok(());
    }
    #[cfg(target_os = "linux")]
    {
        return crate::platform_linux::open_external_url(url);
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows", target_os = "linux")))]
    {
        let _ = url;
        Ok(())
    }
}

/// Spawns a blocking task on the current Tokio runtime if active, falling back to
/// `tauri::async_runtime::spawn_blocking` when called synchronously from `.setup()`.
#[cfg(any(target_os = "windows", test))]
fn spawn_blocking_safe<F>(task: F)
where
    F: FnOnce() + Send + 'static,
{
    if let Ok(handle) = tokio::runtime::Handle::try_current() {
        handle.spawn_blocking(task);
    } else {
        tauri::async_runtime::spawn_blocking(task);
    }
}

/// Spawns an async task on the current Tokio runtime if active, falling back to
/// `tauri::async_runtime::spawn` when called synchronously from `.setup()`.
fn spawn_async_safe<F>(task: F)
where
    F: std::future::Future<Output = ()> + Send + 'static,
{
    if let Ok(handle) = tokio::runtime::Handle::try_current() {
        handle.spawn(task);
    } else {
        tauri::async_runtime::spawn(task);
    }
}

/// Public wrapper around [`spawn_async_safe`] for sibling modules (e.g. `pairing_prompt`).
pub fn spawn_async_safe_pub<F>(task: F)
where
    F: std::future::Future<Output = ()> + Send + 'static,
{
    spawn_async_safe(task);
}

/// Thread-safe wrapper managed by Tauri.
pub struct SharedState {
    pub inner: Arc<Mutex<RuntimeState>>,
    pub host: Arc<HostController>,
    pub player: Arc<PlayerController>,
    pub lan_discovery: Arc<LanDiscovery>,
    pub network_router: Arc<NetworkRouter>,
    pub clipboard_sync: Arc<ClipboardSyncController>,
    pub updater: Arc<UpdateManager>,
    pub pairing_prompt: Arc<Mutex<PairingPromptStateMachine>>,
    pub pairing_popup_guard: Arc<Mutex<PairingPopupGuard>>,
    pub active_pair_abort: Arc<Mutex<Option<(u64, watch::Sender<bool>)>>>,
    pub pair_abort_seq: Arc<std::sync::atomic::AtomicU64>,
    pub resource_dir: Arc<Mutex<Option<PathBuf>>>,
    pub display_refresh_lock: Arc<tokio::sync::Mutex<()>>,
    pub service_client: Arc<tokio::sync::Mutex<Option<Arc<ControlClient>>>>,
    pub sleep_guard: Arc<platform_macos::CaffeinateGuard>,
    pub app_handle: Arc<Mutex<Option<AppHandle>>>,
    pub quit_in_progress: AtomicBool,
}

impl SharedState {
    /// Creates managed state rooted at `data_dir`.
    pub fn new(data_dir: PathBuf, default_language: &str, installed: bool) -> Self {
        let runtime = RuntimeState::new(data_dir.clone(), default_language, installed);
        let initial_host_port = runtime.host_port;
        let initial_remote_only = resolve_remote_only_mode(Some(&runtime.preferences));
        let diagnostics = Arc::clone(&runtime.diagnostics);
        let inner = Arc::new(Mutex::new(runtime));
        let app_handle: Arc<Mutex<Option<AppHandle>>> = Arc::new(Mutex::new(None));
        let pairing_prompt = Arc::new(Mutex::new(PairingPromptStateMachine::default()));
        let pairing_popup_guard = Arc::new(Mutex::new(PairingPopupGuard::default()));

        let hostname = local_hostname();
        let ts_bin = resolve_tsnet_binary(None);
        let et_bin = resolve_easytier_binary(None);

        let diag_ts = Arc::clone(&diagnostics);
        let inner_ts = Arc::clone(&inner);
        let app_ts = Arc::clone(&app_handle);
        let last_ts_sync = Arc::new(Mutex::new((String::new(), String::new(), String::new())));
        let tailscale = Arc::new(TailscaleController::new(
            ts_bin,
            data_dir.join("tailscale"),
            hostname.clone(),
            initial_host_port,
            Arc::new(open_external_url),
            Arc::new(move |ts_state| {
                if let Ok(mut g) = inner_ts.lock() {
                    g.remote_access_json = serde_json::to_value(ts_state).unwrap_or_else(|_| json!({}));
                }
                let sync_key = (
                    ts_state.phase.clone(),
                    ts_state.ip.clone(),
                    ts_state.dns_name.clone(),
                );
                let sync_changed = last_ts_sync
                    .lock()
                    .map(|mut prev| {
                        if *prev != sync_key {
                            *prev = sync_key;
                            true
                        } else {
                            false
                        }
                    })
                    .unwrap_or(false);
                if let Some(app) = app_ts.lock().ok().and_then(|g| g.clone()) {
                    if let Some(st) = app.try_state::<SharedState>() {
                        if sync_changed {
                            let payload = st.network_router.get_remote_access_payload();
                            let host_ref = Arc::clone(&st.host);
                            spawn_async_safe(async move {
                                let _ = host_ref.set_remote_access(payload).await;
                            });
                        }
                        let _ = app.emit(EVENT_STATE, &st.build_snapshot());
                    }
                }
            }),
            Arc::new(move |line| diag_ts.append("tsnet", line)),
        ));

        let diag_et = Arc::clone(&diagnostics);
        let inner_et = Arc::clone(&inner);
        let app_et = Arc::clone(&app_handle);
        let last_et_sync = Arc::new(Mutex::new((String::new(), String::new(), String::new())));
        let easytier = Arc::new(EasyTierController::new(
            et_bin,
            data_dir.join("easytier"),
            hostname,
            initial_host_port,
            initial_remote_only,
            Arc::new(move |et_state| {
                if let Ok(mut g) = inner_et.lock() {
                    g.easytier_json = serde_json::to_value(et_state).unwrap_or_else(|_| json!({}));
                }
                let sync_key = (
                    et_state.phase.clone(),
                    et_state.ip.clone(),
                    et_state.cidr.clone(),
                );
                let sync_changed = last_et_sync
                    .lock()
                    .map(|mut prev| {
                        if *prev != sync_key {
                            *prev = sync_key;
                            true
                        } else {
                            false
                        }
                    })
                    .unwrap_or(false);
                if let Some(app) = app_et.lock().ok().and_then(|g| g.clone()) {
                    if let Some(st) = app.try_state::<SharedState>() {
                        if sync_changed {
                            let payload = st.network_router.get_remote_access_payload();
                            let host_ref = Arc::clone(&st.host);
                            spawn_async_safe(async move {
                                let _ = host_ref.set_remote_access(payload).await;
                            });
                        }
                        let _ = app.emit(EVENT_STATE, &st.build_snapshot());
                    }
                }
            }),
            Arc::new(move |line| diag_et.append("easytier", line)),
        ));

        let network_router = Arc::new(NetworkRouter::new(tailscale, easytier));

        let diag_lan = Arc::clone(&diagnostics);
        let app_lan = Arc::clone(&app_handle);
        let lan_discovery = Arc::new(
            LanDiscovery::new(
                DEFAULT_SERVICE,
                Arc::new(move |_| {
                    if let Some(app) = app_lan.lock().ok().and_then(|g| g.clone()) {
                        if let Some(st) = app.try_state::<SharedState>() {
                            let _ = app.emit(EVENT_STATE, &st.build_snapshot());
                        }
                    }
                }),
            )
            .with_logger(Arc::new(move |line| diag_lan.append("desktop", line))),
        );

        let diag_cb = Arc::clone(&diagnostics);
        let clipboard_sync = Arc::new(ClipboardSyncController::new(Arc::new(move |line| {
            diag_cb.append("desktop", line);
        })));

        let diag_upd = Arc::clone(&diagnostics);
        let inner_upd = Arc::clone(&inner);
        let app_upd = Arc::clone(&app_handle);
        let updater = Arc::new(UpdateManager::new(
            &data_dir,
            installed,
            Arc::new(move |upd_state| {
                if let Ok(mut g) = inner_upd.lock() {
                    g.update_override = Some(upd_state.clone());
                }
                if let Some(app) = app_upd.lock().ok().and_then(|g| g.clone()) {
                    let _ = app.emit(EVENT_UPDATE_STATE, upd_state);
                }
            }),
            Arc::new(move |line| diag_upd.append("desktop", line)),
        ));
        if let Ok(mut g) = inner.lock() {
            g.update_override = Some(updater.get_state());
            g.remote_access_json =
                serde_json::to_value(network_router.tailscale.get_state()).unwrap_or_else(|_| json!({}));
            g.easytier_json =
                serde_json::to_value(network_router.easytier.get_state()).unwrap_or_else(|_| json!({}));
        }

        let diag_host = Arc::clone(&diagnostics);
        let diag_host_cb = Arc::clone(&diagnostics);
        let inner_host = Arc::clone(&inner);
        let app_host = Arc::clone(&app_handle);
        let prompt_host = Arc::clone(&pairing_prompt);
        let guard_host = Arc::clone(&pairing_popup_guard);
        let resource_dir: Arc<Mutex<Option<PathBuf>>> = Arc::new(Mutex::new(None));
        let service_client: Arc<tokio::sync::Mutex<Option<Arc<ControlClient>>>> =
            Arc::new(tokio::sync::Mutex::new(None));
        let host = Arc::new(HostController::new(
            Arc::new(DefaultHostOpener {
                inner: Arc::clone(&inner),
                resource_dir: Arc::clone(&resource_dir),
                storage: Arc::from(default_secret_storage()),
                diagnostics: Arc::clone(&diagnostics),
                service_client: Arc::clone(&service_client),
            }),
            Arc::new(move |host_state| {
                let cb_inst = std::time::Instant::now();
                let (prev_phase, popup_enabled, language) = if let Ok(mut g) = inner_host.lock() {
                    let prev = std::mem::replace(&mut g.host_state, host_state.clone()).phase;
                    if host_state.phase != "running" || host_state.pairings.is_empty() {
                        g.focus_pairing_id = None;
                    }
                    let enabled = resolve_pairing_popup_enabled(Some(&g.preferences));
                    let lang = g.preferences.language.clone();
                    (prev, enabled, lang)
                } else {
                    (String::new(), true, "zh-CN".to_owned())
                };
                if let Some(app) = app_host.lock().ok().and_then(|g| g.clone()) {
                    let focused = is_main_window_focused(&app);
                    let open = is_pairing_popup_open(&app);
                    let actions = prompt_host
                        .lock()
                        .map(|mut pm| {
                            pm.sync(host_state, focused, popup_enabled, open, current_timestamp_ms())
                        })
                        .unwrap_or_default();
                    let main_window_existed = app.get_webview_window(crate::tray::MAIN_WINDOW_LABEL).is_some();
                    let popup_val = apply_focus_and_snapshot_popup(
                        &inner_host,
                        &actions,
                        !main_window_existed,
                    );
                    // Emit EVENT_STATE before OS tray/popup side effects so a slow Windows
                    // Shell_NotifyIconW (os error 1460) can never delay UI phase transitions.
                    if let Some(st) = app.try_state::<SharedState>() {
                        let _ = app.emit(EVENT_STATE, &st.build_snapshot());
                    }
                    let emit_ms = cb_inst.elapsed().as_millis();
                    if !actions.is_empty() {
                        execute_prompt_actions(
                            &app,
                            actions,
                            &popup_val,
                            &language,
                            Some(&guard_host),
                        );
                    }
                    if prev_phase != host_state.phase {
                        diag_host_cb.append(
                            "desktop",
                            &format!(
                                "host on_change phase={} (emit={}ms, total={}ms)",
                                host_state.phase,
                                emit_ms,
                                cb_inst.elapsed().as_millis()
                            ),
                        );
                    }
                } else if prev_phase != host_state.phase {
                    diag_host_cb.append(
                        "desktop",
                        &format!(
                            "host on_change phase={} (no_app, total={}ms)",
                            host_state.phase,
                            cb_inst.elapsed().as_millis()
                        ),
                    );
                }
            }),
            Arc::new(move |line| diag_host.append("desktop", line)),
        ));

        let diag_player = Arc::clone(&diagnostics);
        let diag_player_cb = Arc::clone(&diagnostics);
        let inner_player = Arc::clone(&inner);
        let app_player = Arc::clone(&app_handle);
        let cb_player = Arc::clone(&clipboard_sync);
        let player = Arc::new(PlayerController::new(
            resolve_player_binary(None).unwrap_or_default(),
            Arc::new(move |player_state| {
                let cb_inst = std::time::Instant::now();
                let (prev_phase, active_sess, cb_enabled, identity_opt) =
                    if let Ok(mut g) = inner_player.lock() {
                        let prev = std::mem::replace(
                            &mut g.player_state,
                            player_state.clone(),
                        )
                        .phase;
                        let enabled = g.client_store.get_state().stream_settings.clipboard_sync;
                        (
                            prev,
                            g.active_remote_session.clone(),
                            enabled,
                            g.client_identity.clone(),
                        )
                    } else {
                        ("idle".to_owned(), None, false, None)
                    };
                let handoff_action = crate::player_controller::resolve_window_handoff_action(
                    cfg!(target_os = "linux"),
                    crate::platform_linux::is_gamescope_session(),
                    crate::tray::has_tray(),
                    crate::player_controller::is_destroyed_for_player(),
                    &prev_phase,
                    &player_state.phase,
                );
                if player_state.phase == "streaming" && cb_enabled {
                    if let (Some(sess), Some(id)) = (active_sess, identity_opt) {
                        let key = format!("{}|{}|{}", sess.host_id, sess.endpoint.host, sess.endpoint.https_port);
                        let cb_ref = Arc::clone(&cb_player);
                        tauri::async_runtime::spawn(async move {
                            cb_ref.start(key, sess.endpoint, id).await;
                        });
                    }
                } else if player_state.phase != "streaming" {
                    let cb_ref = Arc::clone(&cb_player);
                    let reason = if player_state.phase == "idle" {
                        "stream_stopped"
                    } else {
                        "stream_inactive"
                    };
                    tauri::async_runtime::spawn(async move {
                        cb_ref.stop(reason).await;
                    });
                }
                if let Some(app) = app_player.lock().ok().and_then(|g| g.clone()) {
                    crate::player_controller::apply_window_handoff(&app, handoff_action);
                    if crate::player_controller::should_emit_player_state_event(
                        &prev_phase,
                        &player_state.phase,
                        is_main_window_visible(&app),
                    ) {
                        if let Some(st) = app.try_state::<SharedState>() {
                            let _ = app.emit(EVENT_STATE, &st.build_snapshot());
                        }
                    }
                }
                if prev_phase != player_state.phase {
                    diag_player_cb.append(
                        "desktop",
                        &format!(
                            "player on_change phase={} (emit_done={}ms)",
                            player_state.phase,
                            cb_inst.elapsed().as_millis()
                        ),
                    );
                }
            }),
            Arc::new(move |line| diag_player.append("player", line)),
        ));

        Self {
            inner,
            host,
            player,
            lan_discovery,
            network_router,
            clipboard_sync,
            updater,
            pairing_prompt,
            pairing_popup_guard,
            active_pair_abort: Arc::new(Mutex::new(None)),
            pair_abort_seq: Arc::new(std::sync::atomic::AtomicU64::new(0)),
            resource_dir,
            display_refresh_lock: Arc::new(tokio::sync::Mutex::new(())),
            service_client,
            sleep_guard: Arc::new(platform_macos::CaffeinateGuard::new()),
            app_handle,
            quit_in_progress: AtomicBool::new(false),
        }
    }

    /// Binds the live Tauri `AppHandle` and propagates `resource_dir` into bundled
    /// helper resolvers (`player`, `tailscale`, `easytier`, and `virtual_mic`).
    pub fn attach_app_handle(&self, handle: AppHandle, resource_dir: Option<PathBuf>) {
        if let Ok(mut g) = self.app_handle.lock() {
            *g = Some(handle);
        }
        self.apply_resource_dir(resource_dir);
    }

    /// Propagates a resolved `resource_dir` into bundled helper resolvers and virtual mic status.
    pub fn apply_resource_dir(&self, resource_dir: Option<PathBuf>) {
        if let Ok(mut g) = self.resource_dir.lock() {
            *g = resource_dir.clone();
        }
        let res_ref = resource_dir.as_deref();
        if let Some(ts_bin) = resolve_tsnet_binary(res_ref) {
            self.network_router.tailscale.set_binary_path(Some(ts_bin));
        }
        if let Some(et_bin) = resolve_easytier_binary(res_ref) {
            self.network_router.easytier.set_binary_path(Some(et_bin));
        }
        if let Some(player_bin) = resolve_player_binary(res_ref) {
            let player_ref = Arc::clone(&self.player);
            if let Ok(rt) = tokio::runtime::Handle::try_current() {
                rt.spawn(async move {
                    player_ref.set_binary_path(player_bin).await;
                });
            } else {
                tauri::async_runtime::spawn(async move {
                    player_ref.set_binary_path(player_bin).await;
                });
            }
        }
        if let Ok(mut g) = self.inner.lock() {
            let needs_reboot = g.virtual_mic_needs_reboot;
            g.virtual_mic = get_virtual_mic_status(
                node_platform_name(),
                res_ref,
                Path::new("."),
                Path::new(DEFAULT_INSTALL_PATH),
                needs_reboot,
            );
            let local_conf_path = g.sunshine_config_path();
            #[cfg(any(target_os = "windows", test))]
            let conf_path = authoritative_gamepad_driver_conf_path(&local_conf_path);
            #[cfg(not(any(target_os = "windows", test)))]
            let conf_path = local_conf_path;
            let probed = probe_gamepad_driver_status(
                &conf_path,
                resolve_setup_support_path(res_ref).as_deref(),
                false,
            );
            let effective_driver = g
                .service_gamepad_driver
                .as_deref()
                .unwrap_or(&probed.active_driver);
            let effective_mode = g
                .service_gamepad_mode
                .as_deref()
                .unwrap_or(&probed.gamepad_mode);
            g.gamepad_driver = status_from_probe_with_mode(
                probed.supported,
                probed.installed,
                probed.needs_reboot,
                effective_driver,
                effective_mode,
            );
        }
        #[cfg(target_os = "windows")]
        if let Some(probe_exe) = resolve_probe_binary(res_ref) {
            let inner_ref = Arc::clone(&self.inner);
            let app_ref = Arc::clone(&self.app_handle);
            let diag_ref = self.inner.lock().ok().map(|g| Arc::clone(&g.diagnostics));
            spawn_blocking_safe(move || {
                match crate::virtual_display::run_windows_probe(&probe_exe) {
                    Ok(probe) => {
                        if apply_windows_probe_result(&inner_ref, probe) {
                            if let Some(app) = app_ref.lock().ok().and_then(|g| g.clone()) {
                                if let Some(st) = app.try_state::<SharedState>() {
                                    let _ = app.emit(EVENT_STATE, &st.build_snapshot());
                                }
                            }
                        }
                    }
                    Err(err) => {
                        if let Some(diag) = diag_ref {
                            diag.append("desktop", &format!("ProbeVirtualDisplay failed: {err}"));
                        }
                    }
                }
            });
        }
    }

    /// Computes the merged list of remote devices across saved hosts, LAN mDNS, and mesh peers.
    pub fn merged_remote_devices(&self) -> Vec<RemoteDevice> {
        let (saved_hosts, local_port) = {
            let Ok(g) = self.inner.lock() else {
                return Vec::new();
            };
            (g.client_store.get_state().hosts, g.host_port)
        };
        let lan_hosts = self.lan_discovery.get_hosts();
        let groups = self.network_router.get_provider_peer_groups();
        merge_remote_devices(&saved_hosts, &lan_hosts, &groups, &[], local_port)
    }

    /// Builds a complete `AppState` snapshot including live overlay state & merged devices.
    pub fn build_snapshot(&self) -> AppState {
        let merged_devices: Vec<Value> = self
            .merged_remote_devices()
            .into_iter()
            .filter_map(|d| serde_json::to_value(d).ok())
            .collect();
        let remote_access = serde_json::to_value(self.network_router.tailscale.get_state())
            .unwrap_or_else(|_| json!({}));
        let easytier = serde_json::to_value(self.network_router.easytier.get_state())
            .unwrap_or_else(|_| json!({}));
        let update = self.updater.get_state();

        let Ok(mut g) = self.inner.lock() else {
            return RuntimeState::new(default_user_data_dir(), "zh-CN", false).snapshot();
        };
        g.remote_access_json = remote_access;
        g.easytier_json = easytier;
        g.remote_devices_override = Some(merged_devices);
        g.update_override = Some(update);
        g.snapshot()
    }

    fn find_remote_device(&self, id: &str) -> Result<RemoteDevice, String> {
        self.merged_remote_devices()
            .into_iter()
            .find(|d| d.id == id)
            .ok_or_else(|| "找不到指定的远程设备。".to_owned())
    }

    async fn resolve_endpoint_for_device(
        &self,
        device: &RemoteDevice,
    ) -> Result<GameStreamEndpoint, String> {
        let is_overlay = is_overlay_route(&device.route);
        if !is_overlay {
            return Ok(GameStreamEndpoint {
                host: device.address.clone(),
                http_port: device.port,
                https_port: device.https_port,
                host_header: String::new(),
                server_cert_pem: device.server_cert_pem.clone(),
                is_overlay: false,
                provider_id: String::new(),
                local_rtsp_port: 0,
            });
        }
        let provider_id = if !device.provider_id.is_empty() {
            device.provider_id.as_str()
        } else {
            self.network_router
                .resolve_provider_for_address(&device.address)
                .unwrap_or("tailscale")
        };
        let target = self
            .network_router
            .select_target(provider_id, &device.address, device.port, None)
            .await?;
        let local_ports = target.local_ports.as_ref();
        let http_port = local_ports
            .and_then(|p| p.get("http"))
            .and_then(Value::as_u64)
            .unwrap_or(u64::from(device.port)) as u16;
        let https_port = local_ports
            .and_then(|p| p.get("https"))
            .and_then(Value::as_u64)
            .unwrap_or(u64::from(device.https_port)) as u16;
        let rtsp_port = local_ports
            .and_then(|p| p.get("rtsp"))
            .and_then(Value::as_u64)
            .unwrap_or(0) as u16;
        Ok(GameStreamEndpoint {
            host: "127.0.0.1".to_owned(),
            http_port,
            https_port,
            host_header: format!("{}:{}", device.address, device.port),
            server_cert_pem: device.server_cert_pem.clone(),
            is_overlay: true,
            provider_id: provider_id.to_owned(),
            local_rtsp_port: rtsp_port,
        })
    }

    async fn warmup_known_overlay_hosts(&self, reason: &str) {
        let saved = self
            .inner
            .lock()
            .map(|g| g.client_store.get_state().hosts)
            .unwrap_or_default();
        let mut ts_ips = Vec::new();
        let mut et_ips = Vec::new();
        for host in saved {
            if !is_overlay_route(&host.route) {
                continue;
            }
            let pid = if !host.provider_id.is_empty() {
                host.provider_id.as_str()
            } else {
                self.network_router
                    .resolve_provider_for_address(&host.address)
                    .unwrap_or("")
            };
            match pid {
                "tailscale" => ts_ips.push(host.address),
                "easytier" => et_ips.push(host.address),
                _ => {}
            }
        }
        if !ts_ips.is_empty() {
            let _ = self.network_router.warmup_peers("tailscale", &ts_ips).await;
        }
        if !et_ips.is_empty() {
            let _ = self.network_router.warmup_peers("easytier", &et_ips).await;
        }
        if let Ok(g) = self.inner.lock() {
            if !ts_ips.is_empty() || !et_ips.is_empty() {
                g.diagnostics.append(
                    "desktop",
                    &format!(
                        "warmup overlay hosts ({reason}): ts={} et={}",
                        ts_ips.len(),
                        et_ips.len()
                    ),
                );
            }
        }
    }

    async fn sync_remote_access_to_engine(&self) {
        let payload = self.network_router.get_remote_access_payload();
        let _ = self.host.set_remote_access(payload).await;
    }

    /// Refreshes virtual display state from the running engine (with Windows probe fallback).
    ///
    /// Mirrors Electron's `refreshDisplay(force)`: throttles unforced polls to 8 seconds,
    /// skips unforced refreshes when the main window is hidden, and returns `true` only when
    /// `display` actually changed so callers do not spam `EVENT_STATE`.
    pub async fn refresh_display(&self, force: bool) -> bool {
        let window_visible = force
            || self
                .app_handle
                .lock()
                .ok()
                .and_then(|g| g.clone())
                .is_some_and(|app| is_main_window_visible(&app));
        refresh_display_impl(
            &self.inner,
            &self.host,
            &self.resource_dir,
            &self.display_refresh_lock,
            node_platform_name(),
            force,
            window_visible,
        )
        .await
    }

    /// Returns `true` when running in client-only mode (Linux or `SIDELANTERN_CLIENT_ONLY=1`).
    pub fn is_client_only(&self) -> bool {
        self.inner.lock().map(|g| g.client_only).unwrap_or(false)
    }

    /// Rejects host-only mutations with a clear error in client-only mode.
    pub fn ensure_host_supported(&self) -> Result<(), String> {
        if self.is_client_only() {
            Err(CLIENT_ONLY_HOST_ERROR.to_owned())
        } else {
            Ok(())
        }
    }

    /// Runs asynchronous startup parity tasks matching `desktop/main.cjs` `boot()`:
    /// logs startup metadata, eagerly loads client identity, applies persisted
    /// `allowRemoteControl` + `hostPort` to overlay hosting before `network_router.load()`,
    /// restores enabled overlays, and auto-starts the host engine when `allowRemoteControl` is `true`
    /// and `client_only` is `false`.
    pub async fn run_startup_services(&self) {
        let (allow_remote_control, host_port, client_only, diagnostics) = {
            let Ok(mut g) = self.inner.lock() else {
                return;
            };
            let allow = g.client_store.get_state().allow_remote_control;
            let port = g.host_port;
            let inst = g.installed;
            let client_only = g.client_only;
            let diag = Arc::clone(&g.diagnostics);
            diag.append(
                "desktop",
                &format!(
                    "startup version={} platform={} arch={} packaged={} clientOnly={} handheld={} port={} allowRemoteControl={}",
                    env!("CARGO_PKG_VERSION"),
                    node_platform_name(),
                    std::env::consts::ARCH,
                    inst,
                    client_only,
                    g.handheld_detected,
                    port,
                    allow
                ),
            );
            if let Err(err) = g.ensure_identity() {
                diag.append("desktop", &format!("client identity init failed: {err}"));
            }
            (allow, port, client_only, diag)
        };

        if client_only {
            self.network_router.set_hosting(false, host_port).await;
            diagnostics.append(
                "desktop",
                "client-only mode active; skipping host engine auto-start",
            );
            self.network_router.load().await;
            return;
        }

        self.network_router
            .set_hosting(allow_remote_control, host_port)
            .await;

        #[cfg(target_os = "windows")]
        let (allow_remote_control, host_port) = {
            let mut effective_allow = allow_remote_control;
            let mut effective_port = host_port;
            let is_installed = self
                .inner
                .lock()
                .map(|g| g.installed)
                .unwrap_or(false);
            if is_installed {
                let diag_svc = Arc::clone(&diagnostics);
                let ts_ref = Arc::clone(&self.network_router.tailscale);
                let et_ref = Arc::clone(&self.network_router.easytier);
                let inner_ref = Arc::clone(&self.inner);
                let host_ref = Arc::clone(&self.host);
                let app_ref = Arc::clone(&self.app_handle);
                match ControlClient::connect_windows(
                    std::time::Duration::from_secs(10),
                    move |event_name, data| {
                        apply_service_event_to_controllers(
                            event_name,
                            data,
                            &inner_ref,
                            &host_ref,
                            &ts_ref,
                            &et_ref,
                            &app_ref,
                        );
                    },
                )
                .await
                {
                    Ok(client) => {
                        let client_arc = Arc::new(client);
                        *self.service_client.lock().await = Some(Arc::clone(&client_arc));
                        self.network_router.tailscale.set_broker_with_rpc(
                            Some(make_overlay_broker("tailscale", Arc::clone(&client_arc))),
                            Some(make_overlay_broker_rpc(Arc::clone(&client_arc))),
                        );
                        self.network_router.easytier.set_broker_with_rpc(
                            Some(make_overlay_broker("easytier", Arc::clone(&client_arc))),
                            Some(make_overlay_broker_rpc(Arc::clone(&client_arc))),
                        );
                        if let Ok(snap) = client_arc.attach().await {
                            // Apply authoritative service policy synchronously before deciding startup actions.
                            if let Some(policy) = snap.get("policy") {
                                apply_service_policy_to_runtime(policy, &self.inner);
                                if let Some(allow) =
                                    policy.get("allowRemoteControl").and_then(Value::as_bool)
                                {
                                    effective_allow = allow;
                                }
                                if let Some(port) = policy
                                    .get("hostPort")
                                    .and_then(Value::as_u64)
                                    .and_then(|p| u16::try_from(p).ok())
                                {
                                    effective_port = port;
                                }
                                if let Some(pre_login_enabled) = policy
                                    .get("preLoginEnabled")
                                    .and_then(Value::as_bool)
                                {
                                    if let Ok(exe) = std::env::current_exe() {
                                        if let Err(err) =
                                            crate::platform_windows::sync_launch_at_login_registry(
                                                pre_login_enabled,
                                                &exe,
                                            )
                                        {
                                            diag_svc.append(
                                                "desktop",
                                                &format!(
                                                    "startup launchAtLogin registry reconcile failed: {err}"
                                                ),
                                            );
                                        }
                                    }
                                }
                            }
                            if let Some(ts_snap) = snap.get("tailscale") {
                                self.network_router.tailscale.apply_broker_snapshot(ts_snap);
                            }
                            if let Some(et_snap) = snap.get("easytier") {
                                self.network_router.easytier.apply_broker_snapshot(et_snap);
                            }
                        }
                        self.network_router
                            .set_hosting(effective_allow, effective_port)
                            .await;
                        diag_svc.append("desktop", "attached to SideLanternService control pipe");
                    }
                    Err(err) => {
                        diag_svc.append(
                            "desktop",
                            &format!("control pipe attach failed, falling back: {err}"),
                        );
                    }
                }
            }
            (effective_allow, effective_port)
        };
        #[cfg(not(target_os = "windows"))]
        {
            let (prevent_sleep, host_dir) = self
                .inner
                .lock()
                .map(|g| (resolve_prevent_sleep(Some(&g.preferences)), g.data_dir.join("host")))
                .unwrap_or_else(|_| (false, PathBuf::new()));
            #[cfg(target_os = "macos")]
            if !host_dir.as_os_str().is_empty() {
                let expected_exe = self
                    .resource_dir
                    .lock()
                    .ok()
                    .and_then(|g| g.clone())
                    .and_then(|res| resolve_sunshine_source_dir(Some(&res), node_platform_name()))
                    .map(|src| {
                        let c1 = src.join("MacOS").join("Sunshine");
                        if c1.is_file() {
                            return c1;
                        }
                        let c2 = src.join("Contents").join("MacOS").join("Sunshine");
                        if c2.is_file() {
                            return c2;
                        }
                        src.join("sunshine")
                    });
                let reclaim_dir = host_dir.clone();
                let diag_reclaim = Arc::clone(&diagnostics);
                let _ = tokio::task::spawn_blocking(move || {
                    crate::managed_process::reclaim_stale_managed_engine(
                        &reclaim_dir,
                        expected_exe.as_deref(),
                        &move |line| diag_reclaim.append("desktop", line),
                    );
                })
                .await;
            }
            let _ = host_dir;
            let _ = self
                .sleep_guard
                .set_active(allow_remote_control && prevent_sleep);
        }

        let router = Arc::clone(&self.network_router);
        let overlay_task = async move {
            router.load().await;
        };

        if allow_remote_control {
            let host = Arc::clone(&self.host);
            let inner = Arc::clone(&self.inner);
            let diag_host = Arc::clone(&diagnostics);
            let router_for_host = Arc::clone(&self.network_router);
            let host_task = async move {
                match host.start().await {
                    Ok(st) => {
                        if let Ok(mut g) = inner.lock() {
                            g.host_state = st;
                        }
                        let payload = router_for_host.get_remote_access_payload();
                        let _ = host.set_remote_access(payload).await;
                    }
                    Err(err) => {
                        diag_host.append("desktop", &format!("auto-start host failed: {err}"));
                    }
                }
            };
            tokio::join!(overlay_task, host_task);
            self.sync_remote_access_to_engine().await;
            self.refresh_display(true).await;
        } else {
            overlay_task.await;
            self.refresh_display(true).await;
        }
    }

    /// Sends a policy patch to `SideLanternService` when attached to the control pipe.
    pub async fn sync_service_policy(&self, patch: Value) -> Result<(), String> {
        let maybe_client = self.service_client.lock().await.clone();
        if let Some(client) = maybe_client {
            client.set_policy(patch).await?;
        }
        Ok(())
    }

    /// Updates the unified startup toggle (`launchAtLogin` on all platforms, coordinated with
    /// `SideLanternService` `preLoginEnabled` and `HKCU\...\Run` on packaged Windows).
    pub async fn set_launch_at_login_core(&self, enabled: bool) -> Result<AppState, String> {
        let is_windows = cfg!(target_os = "windows");
        self.set_launch_at_login_with_sync(enabled, is_windows, |target| {
            #[cfg(target_os = "windows")]
            {
                let exe = std::env::current_exe()
                    .map_err(|e| format!("Failed to locate executable: {e}"))?;
                crate::platform_windows::sync_launch_at_login_registry(target, &exe)
            }
            #[cfg(not(target_os = "windows"))]
            {
                let _ = target;
                Ok(())
            }
        })
        .await
    }

    /// Coordinates local `preferences.json`, `SideLanternService` `preLoginEnabled`, and the
    /// per-user Windows `HKCU\...\Run` entry, rolling back prior state if either step fails.
    pub(crate) async fn set_launch_at_login_with_sync<F>(
        &self,
        enabled: bool,
        is_windows: bool,
        sync_registry: F,
    ) -> Result<AppState, String>
    where
        F: FnOnce(bool) -> Result<(), String>,
    {
        let (prev_launch, prev_pre_login, installed, diagnostics) = {
            let mut guard = self
                .inner
                .lock()
                .map_err(|_| "Application state lock poisoned.".to_owned())?;
            let prev_launch = guard.preferences.launch_at_login;
            let prev_pre_login = guard.preferences.pre_login_enabled;
            let installed = guard.installed;
            let diagnostics = Arc::clone(&guard.diagnostics);
            let patch = if is_windows {
                PreferencesPatch {
                    launch_at_login: Some(enabled),
                    pre_login_enabled: Some(enabled),
                    ..Default::default()
                }
            } else {
                PreferencesPatch {
                    launch_at_login: Some(enabled),
                    ..Default::default()
                }
            };
            let _ = guard.apply_preferences_patch(patch)?;
            diagnostics.append(
                "desktop",
                &format!(
                    "launchAtLogin -> {enabled} (windows={is_windows}, installed={installed})"
                ),
            );
            (prev_launch, prev_pre_login, installed, diagnostics)
        };

        if !is_windows {
            return Ok(self.build_snapshot());
        }

        let has_service = self.service_client.lock().await.is_some();
        if has_service {
            if let Err(err) = self
                .sync_service_policy(json!({ "preLoginEnabled": enabled }))
                .await
            {
                if let Ok(mut guard) = self.inner.lock() {
                    let _ = guard.apply_preferences_patch(PreferencesPatch {
                        launch_at_login: Some(prev_launch),
                        pre_login_enabled: Some(prev_pre_login),
                        ..Default::default()
                    });
                }
                return Err(err);
            }
        }

        if installed {
            if let Err(err) = sync_registry(enabled) {
                if has_service {
                    if let Err(rb_err) = self
                        .sync_service_policy(json!({ "preLoginEnabled": prev_pre_login }))
                        .await
                    {
                        diagnostics.append(
                            "desktop",
                            &format!(
                                "failed to roll back preLoginEnabled after registry error: {rb_err}"
                            ),
                        );
                    }
                }
                if let Ok(mut guard) = self.inner.lock() {
                    let _ = guard.apply_preferences_patch(PreferencesPatch {
                        launch_at_login: Some(prev_launch),
                        pre_login_enabled: Some(prev_pre_login),
                        ..Default::default()
                    });
                }
                return Err(err);
            }
        }

        Ok(self.build_snapshot())
    }

    /// Updates `preventSleep` (system-only sleep prevention while hosting; display may still sleep)
    /// and syncs it to `SideLanternService` (Windows) or `caffeinate` (macOS), rolling back on failure.
    pub async fn set_prevent_sleep_core(&self, enabled: bool) -> Result<AppState, String> {
        self.ensure_host_supported()?;
        let (prev, allow_remote) = {
            let mut guard = self
                .inner
                .lock()
                .map_err(|_| "Application state lock poisoned.".to_owned())?;
            let prev = guard.preferences.prevent_sleep;
            let allow = guard.client_store.get_state().allow_remote_control;
            let _ = guard.apply_preferences_patch(PreferencesPatch {
                prevent_sleep: Some(enabled),
                ..Default::default()
            })?;
            guard
                .diagnostics
                .append("desktop", &format!("preventSleep -> {enabled}"));
            (prev, allow)
        };
        if let Err(err) = self
            .sync_service_policy(json!({ "preventSleep": enabled }))
            .await
        {
            if let Ok(mut guard) = self.inner.lock() {
                let _ = guard.apply_preferences_patch(PreferencesPatch {
                    prevent_sleep: Some(prev),
                    ..Default::default()
                });
            }
            return Err(err);
        }
        if let Err(err) = self.sleep_guard.set_active(allow_remote && enabled) {
            if let Ok(mut guard) = self.inner.lock() {
                let _ = guard.apply_preferences_patch(PreferencesPatch {
                    prevent_sleep: Some(prev),
                    ..Default::default()
                });
            }
            return Err(err);
        }
        Ok(self.build_snapshot())
    }

    /// Starts the host engine, syncing management credentials and `allowRemoteControl=true`
    /// policy to `SideLanternService` with rollback on failure.
    pub async fn start_host_core(&self) -> Result<AppState, String> {
        self.ensure_host_supported()?;
        let (prev_allow, host_port, prevent_sleep, creds_path, diagnostics) = {
            let mut guard = self
                .inner
                .lock()
                .map_err(|_| "Application state lock poisoned.".to_owned())?;
            let prev = guard.client_store.get_state().allow_remote_control;
            let ps = resolve_prevent_sleep(Some(&guard.preferences));
            let creds = guard
                .data_dir
                .join("host")
                .join("config")
                .join("sl-management.json");
            let diag = Arc::clone(&guard.diagnostics);
            diag.append("desktop", "host start requested");
            guard.client_store.set_allow_remote_control(true)?;
            (prev, guard.host_port, ps, creds, diag)
        };
        if let Err(err) = sync_management_creds_to_service(&self.service_client, &creds_path).await {
            diagnostics.append("desktop", &format!("host start creds sync failed: {err}"));
            if let Ok(mut guard) = self.inner.lock() {
                let _ = guard.client_store.set_allow_remote_control(prev_allow);
            }
            return Err(err);
        }
        if let Err(err) = self
            .sync_service_policy(json!({ "allowRemoteControl": true }))
            .await
        {
            diagnostics.append("desktop", &format!("host start policy sync failed: {err}"));
            if let Ok(mut guard) = self.inner.lock() {
                let _ = guard.client_store.set_allow_remote_control(prev_allow);
            }
            return Err(err);
        }
        let _ = self.sleep_guard.set_active(prevent_sleep);
        self.network_router.set_hosting(true, host_port).await;
        let host_state = match self.host.start().await {
            Ok(st) => st,
            Err(err) => {
                diagnostics.append("desktop", &format!("host start failed: {err}"));
                if let Ok(mut guard) = self.inner.lock() {
                    let _ = guard.client_store.set_allow_remote_control(prev_allow);
                }
                let _ = self
                    .sync_service_policy(json!({ "allowRemoteControl": prev_allow }))
                    .await;
                let _ = self.sleep_guard.set_active(prev_allow && prevent_sleep);
                self.network_router.set_hosting(prev_allow, host_port).await;
                return Err(err);
            }
        };
        if let Ok(mut guard) = self.inner.lock() {
            guard.host_state = host_state;
            guard.diagnostics.append("desktop", "host started");
        }
        self.sync_remote_access_to_engine().await;
        self.refresh_display(true).await;
        Ok(self.build_snapshot())
    }

    /// Stops the host engine and syncs `allowRemoteControl=false` policy to `SideLanternService`,
    /// rolling back prior state if either step fails.
    pub async fn stop_host_core(&self) -> Result<AppState, String> {
        self.ensure_host_supported()?;
        let (prev_allow, host_port, prevent_sleep, diagnostics) = {
            let mut guard = self
                .inner
                .lock()
                .map_err(|_| "Application state lock poisoned.".to_owned())?;
            let prev = guard.client_store.get_state().allow_remote_control;
            let ps = resolve_prevent_sleep(Some(&guard.preferences));
            let diag = Arc::clone(&guard.diagnostics);
            diag.append("desktop", "host stop requested");
            guard.client_store.set_allow_remote_control(false)?;
            (prev, guard.host_port, ps, diag)
        };
        if let Err(err) = self
            .sync_service_policy(json!({ "allowRemoteControl": false }))
            .await
        {
            diagnostics.append("desktop", &format!("host stop policy sync failed: {err}"));
            if let Ok(mut guard) = self.inner.lock() {
                let _ = guard.client_store.set_allow_remote_control(prev_allow);
            }
            return Err(err);
        }
        let _ = self.sleep_guard.set_active(false);
        let host_state = match self.host.stop().await {
            Ok(st) => st,
            Err(err) => {
                diagnostics.append("desktop", &format!("host stop failed: {err}"));
                if let Ok(mut guard) = self.inner.lock() {
                    let _ = guard.client_store.set_allow_remote_control(prev_allow);
                }
                let _ = self
                    .sync_service_policy(json!({ "allowRemoteControl": prev_allow }))
                    .await;
                let _ = self.sleep_guard.set_active(prev_allow && prevent_sleep);
                return Err(err);
            }
        };
        self.network_router.set_hosting(false, host_port).await;
        if let Ok(mut guard) = self.inner.lock() {
            guard.host_state = host_state;
            guard.diagnostics.append("desktop", "host stopped");
        }
        self.refresh_display(true).await;
        Ok(self.build_snapshot())
    }

    /// Restarts the host engine, routing Windows service mode through `restart_with_inplace()`
    /// so `HostController`'s session, generation counters, and phase stay synchronized.
    pub async fn restart_host_core(&self) -> Result<AppState, String> {
        self.ensure_host_supported()?;
        let diagnostics = self.inner.lock().ok().map(|g| Arc::clone(&g.diagnostics));
        if let Some(ref diag) = diagnostics {
            diag.append("desktop", "host restart requested");
        }
        let maybe_client = self.service_client.lock().await.clone();
        let host_state = if let Some(client) = maybe_client {
            self.host
                .restart_with_inplace(move || async move { client.host_restart().await })
                .await
        } else {
            self.host.restart().await
        };
        let host_state = match host_state {
            Ok(st) => st,
            Err(err) => {
                if let Some(ref diag) = diagnostics {
                    diag.append("desktop", &format!("host restart failed: {err}"));
                }
                return Err(err);
            }
        };
        if let Ok(mut guard) = self.inner.lock() {
            guard.host_state = host_state;
            guard.diagnostics.append("desktop", "host restarted");
        }
        self.sync_remote_access_to_engine().await;
        self.refresh_display(true).await;
        Ok(self.build_snapshot())
    }

    /// Updates `allowRemoteControl`, syncs management creds (before enabling), service policy,
    /// overlay hosting, sleep guard, and host engine — rolling back on failure.
    pub async fn set_allow_remote_control_core(&self, enabled: bool) -> Result<AppState, String> {
        self.ensure_host_supported()?;
        let (prev_allow, host_port, prevent_sleep, creds_path) = {
            let mut guard = self
                .inner
                .lock()
                .map_err(|_| "Application state lock poisoned.".to_owned())?;
            let prev = guard.client_store.get_state().allow_remote_control;
            let ps = resolve_prevent_sleep(Some(&guard.preferences));
            let creds = guard
                .data_dir
                .join("host")
                .join("config")
                .join("sl-management.json");
            guard.diagnostics.append(
                "desktop",
                &format!("allowRemoteControl -> {enabled}"),
            );
            guard.client_store.set_allow_remote_control(enabled)?;
            (prev, guard.host_port, ps, creds)
        };
        // P1-7: Push management credential hash BEFORE flipping allowRemoteControl=true
        // so Sunshine never boots with stale/mismatched sl-management.json.
        if enabled {
            if let Err(err) =
                sync_management_creds_to_service(&self.service_client, &creds_path).await
            {
                if let Ok(mut guard) = self.inner.lock() {
                    let _ = guard.client_store.set_allow_remote_control(prev_allow);
                }
                return Err(err);
            }
        }
        if let Err(err) = self
            .sync_service_policy(json!({ "allowRemoteControl": enabled }))
            .await
        {
            if let Ok(mut guard) = self.inner.lock() {
                let _ = guard.client_store.set_allow_remote_control(prev_allow);
            }
            return Err(err);
        }
        let _ = self.sleep_guard.set_active(enabled && prevent_sleep);
        self.network_router.set_hosting(enabled, host_port).await;
        if enabled {
            if self.host.get_state().await.phase != "running" {
                let host_state = self.host.start().await?;
                if let Ok(mut guard) = self.inner.lock() {
                    guard.host_state = host_state;
                }
                self.sync_remote_access_to_engine().await;
            } else {
                self.sync_remote_access_to_engine().await;
            }
            self.refresh_display(true).await;
        } else if self.host.get_state().await.phase != "stopped"
            || self.host.is_desired_running().await
        {
            let host_state = self.host.stop().await?;
            if let Ok(mut guard) = self.inner.lock() {
                guard.host_state = host_state;
            }
            self.refresh_display(true).await;
        }
        Ok(self.build_snapshot())
    }

    /// Toggles Host remote-only mode atomically, syncing `sunshine.conf`, restarting the host
    /// engine with the effective pending target, updating EasyTier UPnP, and persisting preferences.
    pub async fn set_remote_only_mode_core(&self, enabled: bool) -> Result<AppState, String> {
        self.ensure_host_supported()?;
        let (current_enabled, saved_bind, language, conf_path, pending_token) = {
            let mut guard = self
                .inner
                .lock()
                .map_err(|_| "Application state lock poisoned.".to_owned())?;
            (
                resolve_remote_only_mode(Some(&guard.preferences)),
                resolve_remote_only_previous_bind_address(Some(&guard.preferences)),
                guard.preferences.language.clone(),
                guard.sunshine_config_path(),
                guard.next_pending_remote_only_token(),
            )
        };
        let initial_phase = self.host.get_state().await.phase;
        let player_active = self.player.is_player_active().await;
        let hooks = AppRemoteOnlyHooks {
            inner: Arc::clone(&self.inner),
            host: Arc::clone(&self.host),
            network_router: Arc::clone(&self.network_router),
            resource_dir: Arc::clone(&self.resource_dir),
            display_refresh_lock: Arc::clone(&self.display_refresh_lock),
            service_client: Arc::clone(&self.service_client),
            conf_path,
            initial_phase,
            player_active,
            language,
            pending_token,
        };
        apply_remote_only_mode_change(&hooks, enabled, current_enabled, &saved_bind).await?;
        drop(hooks);
        Ok(self.build_snapshot())
    }

    /// Probes the current Windows `SideLanternHID` driver status and refreshes the snapshot cache.
    pub fn get_gamepad_driver_status_core(&self) -> Result<GamepadDriverStatus, String> {
        let res_dir = self
            .resource_dir
            .lock()
            .ok()
            .and_then(|g| g.clone());
        let mut guard = self
            .inner
            .lock()
            .map_err(|_| "Application state lock poisoned.".to_owned())?;
        let local_conf_path = guard.sunshine_config_path();
        #[cfg(any(target_os = "windows", test))]
        let conf_path = authoritative_gamepad_driver_conf_path(&local_conf_path);
        #[cfg(not(any(target_os = "windows", test)))]
        let conf_path = local_conf_path;
        let setup_exe = resolve_setup_support_path(res_dir.as_deref());
        let probed = probe_gamepad_driver_status(&conf_path, setup_exe.as_deref(), false);
        let status = status_from_probe_with_mode(
            probed.supported,
            probed.installed,
            probed.needs_reboot,
            guard
                .service_gamepad_driver
                .as_deref()
                .unwrap_or(&probed.active_driver),
            guard
                .service_gamepad_mode
                .as_deref()
                .unwrap_or(&probed.gamepad_mode),
        );
        guard.gamepad_driver = status.clone();
        Ok(status)
    }

    /// Applies a `gamepad_driver` change (`"vigembus"` or `"sidelantern_hid"`) with validation,
    /// host restart when running with zero active sessions, and `sunshine.conf` rollback on error.
    pub async fn apply_gamepad_driver_core(&self, raw_driver: &str) -> Result<AppState, String> {
        self.ensure_host_supported()?;
        let (language, conf_path, previous_driver) = {
            let guard = self
                .inner
                .lock()
                .map_err(|_| "Application state lock poisoned.".to_owned())?;
            let path = guard.sunshine_config_path();
            let prev = guard.service_gamepad_driver.clone().unwrap_or_else(|| {
                #[cfg(any(target_os = "windows", test))]
                let auth_path = authoritative_gamepad_driver_conf_path(&path);
                #[cfg(not(any(target_os = "windows", test)))]
                let auth_path = path.clone();
                read_configured_gamepad_driver(&auth_path)
            });
            (guard.preferences.language.clone(), path, prev)
        };
        let res_dir = self
            .resource_dir
            .lock()
            .ok()
            .and_then(|g| g.clone());
        let initial_phase = self.host.get_state().await.phase;
        let hooks = AppGamepadDriverHooks {
            inner: Arc::clone(&self.inner),
            host: Arc::clone(&self.host),
            network_router: Arc::clone(&self.network_router),
            resource_dir: Arc::clone(&self.resource_dir),
            display_refresh_lock: Arc::clone(&self.display_refresh_lock),
            service_client: Arc::clone(&self.service_client),
            conf_path,
            setup_support_path: resolve_setup_support_path(res_dir.as_deref()),
            initial_phase: initial_phase.clone(),
            language,
        };
        let applied = match apply_gamepad_driver_change(&hooks, raw_driver, &previous_driver).await {
            Ok(res) => res,
            Err(err) => {
                if let Ok(guard) = self.inner.lock() {
                    guard.diagnostics.append(
                        "desktop",
                        &format!(
                            "apply_gamepad_driver({raw_driver}) failed (host_phase={initial_phase}, snapshot_phase={}): {err}",
                            guard.host_state.phase
                        ),
                    );
                }
                return Err(err);
            }
        };
        if let Ok(mut guard) = self.inner.lock() {
            if guard.service_gamepad_driver.is_some() {
                guard.service_gamepad_driver = Some(applied.driver.clone());
            }
            guard.gamepad_driver = applied.status;
        }
        Ok(self.build_snapshot())
    }

    /// Applies a `gamepad` emulation mode change (`auto`, `x360`, `xone`, `xseries`, `ds4`,
    /// `ds5`, `switch`) when `SideLanternHID` is active, with a single clean restart and rollback.
    pub async fn apply_gamepad_mode_core(&self, raw_mode: &str) -> Result<AppState, String> {
        self.ensure_host_supported()?;
        let op_started = std::time::Instant::now();
        let (language, conf_path, previous_mode, diagnostics) = {
            let guard = self
                .inner
                .lock()
                .map_err(|_| "Application state lock poisoned.".to_owned())?;
            let path = guard.sunshine_config_path();
            let prev = guard.service_gamepad_mode.clone().unwrap_or_else(|| {
                #[cfg(any(target_os = "windows", test))]
                let auth_path = authoritative_gamepad_driver_conf_path(&path);
                #[cfg(not(any(target_os = "windows", test)))]
                let auth_path = path.clone();
                read_configured_gamepad_mode(&auth_path)
            });
            (
                guard.preferences.language.clone(),
                path,
                prev,
                Arc::clone(&guard.diagnostics),
            )
        };
        let res_dir = self
            .resource_dir
            .lock()
            .ok()
            .and_then(|g| g.clone());
        let initial_phase = self.host.get_state().await.phase;
        diagnostics.append(
            "desktop",
            &format!("apply_gamepad_mode({raw_mode}) start (host_phase={initial_phase}, prev={previous_mode})"),
        );
        let hooks = AppGamepadModeHooks {
            inner: Arc::clone(&self.inner),
            host: Arc::clone(&self.host),
            network_router: Arc::clone(&self.network_router),
            resource_dir: Arc::clone(&self.resource_dir),
            display_refresh_lock: Arc::clone(&self.display_refresh_lock),
            service_client: Arc::clone(&self.service_client),
            diagnostics: Arc::clone(&diagnostics),
            conf_path,
            setup_support_path: resolve_setup_support_path(res_dir.as_deref()),
            initial_phase: initial_phase.clone(),
            language,
        };
        let applied = match apply_gamepad_mode_change(&hooks, raw_mode, &previous_mode).await {
            Ok(res) => res,
            Err(err) => {
                if let Ok(guard) = self.inner.lock() {
                    guard.diagnostics.append(
                        "desktop",
                        &format!(
                            "apply_gamepad_mode({raw_mode}) failed (host_phase={initial_phase}, snapshot_phase={}, elapsed={}ms): {err}",
                            guard.host_state.phase,
                            op_started.elapsed().as_millis()
                        ),
                    );
                }
                return Err(err);
            }
        };
        diagnostics.append(
            "desktop",
            &format!(
                "apply_gamepad_mode({raw_mode}) ok (elapsed={}ms, restarted={})",
                op_started.elapsed().as_millis(),
                applied.restarted
            ),
        );
        if let Ok(mut guard) = self.inner.lock() {
            if guard.service_gamepad_mode.is_some() {
                guard.service_gamepad_mode = Some(applied.mode.clone());
            }
            guard.gamepad_driver = applied.status;
        }
        Ok(self.build_snapshot())
    }

    #[cfg(test)]
    fn new_with_opener_for_test(
        data_dir: PathBuf,
        default_language: &str,
        installed: bool,
        opener: Arc<dyn HostOpener>,
    ) -> Self {
        let mut shared = Self::new(data_dir, default_language, installed);
        let inner_host = Arc::clone(&shared.inner);
        let diag_host = shared
            .inner
            .lock()
            .map(|g| Arc::clone(&g.diagnostics))
            .unwrap();
        shared.host = Arc::new(HostController::new(
            opener,
            Arc::new(move |host_state| {
                if let Ok(mut g) = inner_host.lock() {
                    g.host_state = host_state.clone();
                }
            }),
            Arc::new(move |line| diag_host.append("desktop", line)),
        ));
        shared
    }

    /// Explicitly opens a pairing prompt (e.g. from a tray menu item click).
    pub fn open_pairing_prompt(&self, app: &AppHandle, pairing_id: Option<&str>) {
        let (popup_enabled, language) = self
            .inner
            .lock()
            .map(|g| {
                (
                    resolve_pairing_popup_enabled(Some(&g.preferences)),
                    g.preferences.language.clone(),
                )
            })
            .unwrap_or_else(|_| (true, "zh-CN".to_owned()));
        let actions = self
            .pairing_prompt
            .lock()
            .map(|pm| pm.open_prompt(pairing_id, popup_enabled))
            .unwrap_or_default();
        if actions.is_empty() {
            return;
        }
        let main_window_existed = app.get_webview_window(crate::tray::MAIN_WINDOW_LABEL).is_some();
        let popup_val = apply_focus_and_snapshot_popup(
            &self.inner,
            &actions,
            !main_window_existed,
        );
        execute_prompt_actions(
            app,
            actions,
            &popup_val,
            &language,
            Some(&self.pairing_popup_guard),
        );
    }

    /// Runs one tick of the 1500ms background poll loop matching `desktop/main.cjs`.
    pub async fn run_polling_tick(&self, app: &AppHandle) {
        if self.quit_in_progress.load(std::sync::atomic::Ordering::SeqCst) {
            return;
        }
        if is_main_window_visible(app) {
            let _ = self.host.refresh().await;
            if self.refresh_display(false).await {
                emit_state(app, &self.build_snapshot());
            }
        } else if self.host.get_state().await.phase == "running" {
            let _ = self.host.refresh_pairings().await;
        }
        self.trigger_periodic_update_check(app);
    }

    /// Triggers a throttled silent update check when the app/window returns from background or tray.
    ///
    /// Fast-paths through [`UpdateManager::try_begin_resume_check`] so rapid alt-tabbing does no
    /// async locking, stream probing, or task spawning.
    pub fn trigger_resume_update_check(&self, app: &AppHandle) {
        if self.quit_in_progress.load(std::sync::atomic::Ordering::SeqCst) {
            return;
        }
        if !self.updater.try_begin_resume_check() {
            return;
        }
        self.spawn_silent_update_check(app);
    }

    /// Triggers a low-frequency periodic silent check so a tray-resident app picks up updates
    /// after >24h without needing a cold restart.
    pub fn trigger_periodic_update_check(&self, app: &AppHandle) {
        if self.quit_in_progress.load(std::sync::atomic::Ordering::SeqCst) {
            return;
        }
        if !self.updater.try_begin_periodic_check() {
            return;
        }
        self.spawn_silent_update_check(app);
    }

    fn spawn_silent_update_check(&self, app: &AppHandle) {
        let app_handle = app.clone();
        tauri::async_runtime::spawn(async move {
            let Some(st) = app_handle.try_state::<SharedState>() else {
                return;
            };
            if st
                .quit_in_progress
                .load(std::sync::atomic::Ordering::SeqCst)
            {
                return;
            }
            let active = st.is_any_stream_active().await;
            let _ = st.updater.check_for_updates(false, active).await;
        });
    }

    async fn is_any_stream_active(&self) -> bool {
        let player_active = self.player.is_player_active().await;
        if player_active {
            return true;
        }
        let host_state = self.host.get_state().await;
        host_state.phase == "running" && host_state.sessions.is_some_and(|s| !s.is_empty())
    }
}

fn resolve_player_binary(resource_dir: Option<&Path>) -> Option<PathBuf> {
    let exe_name = if cfg!(target_os = "windows") {
        "sidelantern-player.exe"
    } else {
        "sidelantern-player"
    };
    let mut candidates = Vec::new();
    if let Some(res) = resource_dir {
        for root in resource_roots_for_platform(res, cfg!(target_os = "windows")) {
            candidates.push(root.join("player").join(exe_name));
        }
    }
    if let Ok(env_bin) = std::env::var("SIDELANTERN_PLAYER_BIN") {
        if !env_bin.trim().is_empty() {
            candidates.push(PathBuf::from(env_bin));
        }
    }
    let appdir = std::env::var(crate::platform_linux::ENV_APPDIR).ok();
    candidates.extend(crate::platform_linux::resolve_appdir_sidecar_candidates(
        appdir.as_deref(),
        "player",
        exe_name,
    ));
    candidates.push(PathBuf::from("cmake-build-player").join(exe_name));
    candidates.push(PathBuf::from("..").join("cmake-build-player").join(exe_name));
    candidates.into_iter().find(|p| p.is_file())
}

async fn refresh_display_impl(
    inner: &Arc<Mutex<RuntimeState>>,
    host: &Arc<HostController>,
    resource_dir: &Arc<Mutex<Option<PathBuf>>>,
    refresh_lock: &Arc<tokio::sync::Mutex<()>>,
    platform: &str,
    force: bool,
    window_visible: bool,
) -> bool {
    if !force && !window_visible {
        return false;
    }
    let _guard = refresh_lock.lock().await;
    if !force {
        let should_skip = inner
            .lock()
            .ok()
            .and_then(|g| g.next_display_refresh)
            .is_some_and(|next| std::time::Instant::now() < next);
        if should_skip {
            return false;
        }
    }
    if let Ok(mut g) = inner.lock() {
        g.next_display_refresh = Some(std::time::Instant::now() + DISPLAY_REFRESH_INTERVAL);
    }

    let host_running = host.get_state().await.phase == "running";
    let managed = if host_running {
        host.get_virtual_display().await.ok().flatten()
    } else {
        None
    };

    let next = if platform == "darwin" {
        format_mac_status(managed.as_ref())
    } else if platform == "win32" {
        let needs_probe = managed.as_ref().is_none_or(|m| {
            m.get("available").and_then(Value::as_bool) != Some(true)
                || m.get("driver")
                    .and_then(Value::as_str)
                    .map(str::trim)
                    .unwrap_or("")
                    .is_empty()
        });
        let (probe, probe_err) = if needs_probe {
            let res_dir = resource_dir.lock().ok().and_then(|g| g.clone());
            #[cfg(target_os = "windows")]
            let (mut found, err) = {
                let mut err = false;
                let mut found: Option<ProbeResult> = None;
                if let Some(probe_exe) = resolve_probe_binary(res_dir.as_deref()) {
                    match tokio::task::spawn_blocking(move || {
                        crate::virtual_display::run_windows_probe(&probe_exe)
                    })
                    .await
                    {
                        Ok(Ok(p)) => {
                            if let Ok(mut g) = inner.lock() {
                                g.last_windows_probe = Some(p.clone());
                            }
                            found = Some(p);
                        }
                        Ok(Err(e)) => {
                            if let Ok(g) = inner.lock() {
                                g.diagnostics
                                    .append("desktop", &format!("ProbeVirtualDisplay failed: {e}"));
                            }
                            err = true;
                        }
                        Err(e) => {
                            if let Ok(g) = inner.lock() {
                                g.diagnostics.append(
                                    "desktop",
                                    &format!("ProbeVirtualDisplay task failed: {e}"),
                                );
                            }
                            err = true;
                        }
                    }
                }
                (found, err)
            };
            #[cfg(not(target_os = "windows"))]
            let (mut found, err): (Option<ProbeResult>, bool) = {
                let _ = res_dir;
                (None, false)
            };

            if found.is_none() && !err {
                found = inner.lock().ok().and_then(|g| g.last_windows_probe.clone());
            }
            (found, err)
        } else {
            (None, false)
        };

        if let Some(ref m) = managed {
            let merged = merge_windows_managed_with_probe(m, probe.as_ref());
            format_windows_managed_status(&merged)
        } else if probe_err {
            format_windows_probe_error()
        } else {
            let engine_outputs = if host_running
                && probe.as_ref().is_some_and(|p| p.detected && !p.outputs.is_empty())
            {
                host.get_displays().await.ok().flatten()
            } else {
                None
            };
            format_virtual_display_status_detailed(
                "win32",
                None,
                probe.as_ref(),
                engine_outputs.as_deref(),
                !host_running,
            )
        }
    } else {
        format_virtual_display_status_detailed(platform, managed.as_ref(), None, None, !host_running)
    };

    let Ok(mut g) = inner.lock() else {
        return false;
    };
    let next = if platform == "win32"
        && matches!(g.service_vdd_state.as_deref(), Some("disabled" | "problem"))
    {
        let state = g
            .service_vdd_state
            .as_deref()
            .unwrap_or("problem")
            .to_owned();
        let code = g
            .service_vdd_problem_code
            .unwrap_or(if state == "disabled" { 22 } else { 0 });
        json!({
            "available": false,
            "controllable": false,
            "detected": true,
            "installed": true,
            "driverPresent": true,
            "driver": "sidelantern-vdd",
            "driverState": state,
            "driverProblemCode": code,
            "enabled": false,
            "modes": [],
            "outputs": [],
            "reason": crate::virtual_display::format_unhealthy_vdd_reason(&state, Some(code)),
        })
    } else {
        next
    };
    if g.display != next {
        g.display = next;
        true
    } else {
        false
    }
}

struct AppHostPortHooks {
    inner: Arc<Mutex<RuntimeState>>,
    host: Arc<HostController>,
    network_router: Arc<NetworkRouter>,
    resource_dir: Arc<Mutex<Option<PathBuf>>>,
    display_refresh_lock: Arc<tokio::sync::Mutex<()>>,
    service_client: Arc<tokio::sync::Mutex<Option<Arc<ControlClient>>>>,
    conf_path: PathBuf,
    initial_phase: String,
    language: String,
}

impl HostPortHooks for AppHostPortHooks {
    fn host_phase(&self) -> String {
        self.initial_phase.clone()
    }
    async fn refresh_active_session_count(&self) -> Result<usize, String> {
        let refreshed = self.host.refresh().await?;
        let mut guard = self
            .inner
            .lock()
            .map_err(|_| "Application state lock poisoned.".to_owned())?;
        guard.host_state = refreshed.clone();
        refreshed
            .sessions
            .map(|list| list.len())
            .ok_or_else(|| self.translate("hostPortChangeCheck"))
    }
    async fn ensure_ports_available(&self, port: u16) -> Result<(), String> {
        tokio::task::spawn_blocking(move || ensure_ports_available(port).map_err(|e| e.to_string()))
            .await
            .map_err(|e| e.to_string())?
    }
    async fn persist_port(&self, port: u16) -> Result<(), String> {
        let mut guard = self
            .inner
            .lock()
            .map_err(|_| "Application state lock poisoned.".to_owned())?;
        guard
            .apply_preferences_patch(PreferencesPatch {
                host_port: Some(port),
                ..Default::default()
            })
            .map(|_| ())
    }
    fn on_applied(&self, port: u16) {
        if let Ok(mut guard) = self.inner.lock() {
            guard.host_port = port;
        }
    }
    async fn sync_config_port(&self, port: u16) -> Result<(), String> {
        let maybe_client = self.service_client.lock().await.clone();
        if let Some(client) = maybe_client {
            client.set_policy(json!({ "hostPort": port })).await?;
        }
        if !self.conf_path.exists() {
            return Ok(());
        }
        sync_profile_port(&self.conf_path, port).map(|_| ())
    }
    async fn update_tailscale_hosting(&self, allow: bool, port: u16) -> Result<(), String> {
        self.network_router.set_hosting(allow, port).await;
        Ok(())
    }
    async fn stop_host(&self) -> Result<(), String> {
        let st = self.host.stop().await?;
        if let Ok(mut guard) = self.inner.lock() {
            guard.host_state = st;
        }
        Ok(())
    }
    async fn start_host(&self) -> Result<(), String> {
        let st = self.host.start().await?;
        if let Ok(mut guard) = self.inner.lock() {
            guard.host_state = st;
        }
        Ok(())
    }
    async fn sync_remote_access(&self) -> Result<(), String> {
        let payload = self.network_router.get_remote_access_payload();
        let _ = self.host.set_remote_access(payload).await;
        Ok(())
    }
    async fn refresh_display(&self, force: bool) -> Result<(), String> {
        refresh_display_impl(
            &self.inner,
            &self.host,
            &self.resource_dir,
            &self.display_refresh_lock,
            node_platform_name(),
            force,
            true,
        )
        .await;
        Ok(())
    }
    fn translate(&self, key: &str) -> String {
        i18n::translate(&self.language, key).to_owned()
    }
}

struct AppRemoteOnlyHooks {
    inner: Arc<Mutex<RuntimeState>>,
    host: Arc<HostController>,
    network_router: Arc<NetworkRouter>,
    resource_dir: Arc<Mutex<Option<PathBuf>>>,
    display_refresh_lock: Arc<tokio::sync::Mutex<()>>,
    service_client: Arc<tokio::sync::Mutex<Option<Arc<ControlClient>>>>,
    conf_path: PathBuf,
    initial_phase: String,
    player_active: bool,
    language: String,
    pending_token: u64,
}

impl Drop for AppRemoteOnlyHooks {
    fn drop(&mut self) {
        if let Ok(mut guard) = self.inner.lock() {
            guard.clear_pending_remote_only(self.pending_token);
        }
    }
}

impl RemoteOnlyHooks for AppRemoteOnlyHooks {
    fn host_phase(&self) -> String {
        self.initial_phase.clone()
    }
    fn is_player_active(&self) -> bool {
        self.player_active
    }
    fn will_restart_easytier(&self, enabled: bool) -> bool {
        self.network_router
            .easytier
            .will_restart_for_disable_upnp(enabled)
    }
    async fn refresh_active_session_count(&self) -> Result<usize, String> {
        let refreshed = self.host.refresh().await?;
        let mut guard = self
            .inner
            .lock()
            .map_err(|_| "Application state lock poisoned.".to_owned())?;
        guard.host_state = refreshed.clone();
        refreshed
            .sessions
            .map(|list| list.len())
            .ok_or_else(|| self.translate("remoteOnlyChangeCheck"))
    }
    async fn sync_config_mode(
        &self,
        enabled: bool,
        restore_bind_address: &str,
    ) -> Result<SyncRemoteOnlyResult, String> {
        let local = sync_remote_only_config(&self.conf_path, enabled, restore_bind_address)?;
        let effective_prev = if !local.previous_bind_address.is_empty() {
            local.previous_bind_address.as_str()
        } else {
            restore_bind_address
        };
        let maybe_client = self.service_client.lock().await.clone();
        if let Some(client) = maybe_client {
            client
                .set_policy(json!({
                    "remoteOnlyMode": enabled,
                    "remoteOnlyPreviousBindAddress": effective_prev,
                }))
                .await?;
        }
        Ok(local)
    }
    fn set_pending_mode(&self, enabled: bool, restore_bind_address: &str) {
        if let Ok(mut guard) = self.inner.lock() {
            guard.set_pending_remote_only(self.pending_token, enabled, restore_bind_address);
        }
    }
    fn clear_pending_mode(&self) {
        if let Ok(mut guard) = self.inner.lock() {
            guard.clear_pending_remote_only(self.pending_token);
        }
    }
    async fn stop_host(&self) -> Result<(), String> {
        let st = self.host.stop().await?;
        if let Ok(mut guard) = self.inner.lock() {
            guard.host_state = st;
        }
        Ok(())
    }
    async fn start_host(&self) -> Result<(), String> {
        let st = self.host.start().await?;
        if let Ok(mut guard) = self.inner.lock() {
            guard.host_state = st;
        }
        Ok(())
    }
    async fn update_easytier_disable_upnp(&self, enabled: bool) -> Result<(), String> {
        self.network_router.easytier.set_disable_upnp(enabled).await?;
        Ok(())
    }
    async fn sync_remote_access(&self) -> Result<(), String> {
        let payload = self.network_router.get_remote_access_payload();
        let _ = self.host.set_remote_access(payload).await;
        Ok(())
    }
    async fn refresh_display(&self, force: bool) -> Result<(), String> {
        refresh_display_impl(
            &self.inner,
            &self.host,
            &self.resource_dir,
            &self.display_refresh_lock,
            node_platform_name(),
            force,
            true,
        )
        .await;
        Ok(())
    }
    async fn persist_mode(
        &self,
        enabled: bool,
        previous_bind_address: &str,
    ) -> Result<(), String> {
        let mut guard = self
            .inner
            .lock()
            .map_err(|_| "Application state lock poisoned.".to_owned())?;
        guard
            .apply_preferences_patch(PreferencesPatch {
                remote_only_mode: Some(enabled),
                remote_only_previous_bind_address: Some(previous_bind_address.to_owned()),
                ..Default::default()
            })
            .map(|_| ())
    }
    fn translate(&self, key: &str) -> String {
        i18n::translate(&self.language, key).to_owned()
    }
}

struct AppGamepadDriverHooks {
    inner: Arc<Mutex<RuntimeState>>,
    host: Arc<HostController>,
    network_router: Arc<NetworkRouter>,
    resource_dir: Arc<Mutex<Option<PathBuf>>>,
    display_refresh_lock: Arc<tokio::sync::Mutex<()>>,
    service_client: Arc<tokio::sync::Mutex<Option<Arc<ControlClient>>>>,
    conf_path: PathBuf,
    setup_support_path: Option<PathBuf>,
    initial_phase: String,
    language: String,
}

impl GamepadDriverHooks for AppGamepadDriverHooks {
    fn host_phase(&self) -> String {
        self.initial_phase.clone()
    }
    async fn refresh_active_session_count(&self) -> Result<usize, String> {
        let refreshed = self.host.refresh().await?;
        let mut guard = self
            .inner
            .lock()
            .map_err(|_| "Application state lock poisoned.".to_owned())?;
        guard.host_state = refreshed.clone();
        refreshed
            .sessions
            .map(|list| list.len())
            .ok_or_else(|| self.translate("gamepadDriverChangeCheck"))
    }
    fn probe_status(&self) -> GamepadDriverStatus {
        #[cfg(any(target_os = "windows", test))]
        let auth_conf = authoritative_gamepad_driver_conf_path(&self.conf_path);
        #[cfg(not(any(target_os = "windows", test)))]
        let auth_conf = self.conf_path.clone();
        let probed = probe_gamepad_driver_status(&auth_conf, self.setup_support_path.as_deref(), false);
        let (override_driver, override_mode) = self
            .inner
            .lock()
            .ok()
            .map(|g| (g.service_gamepad_driver.clone(), g.service_gamepad_mode.clone()))
            .unwrap_or((None, None));
        status_from_probe_with_mode(
            probed.supported,
            probed.installed,
            probed.needs_reboot,
            override_driver
                .as_deref()
                .unwrap_or(&probed.active_driver),
            override_mode
                .as_deref()
                .unwrap_or(&probed.gamepad_mode),
        )
    }
    async fn sync_driver_config(&self, driver: &str) -> Result<bool, String> {
        let changed = sync_gamepad_driver(&self.conf_path, driver)?;
        let maybe_client = self.service_client.lock().await.clone();
        if let Some(client) = maybe_client {
            client
                .set_policy(json!({ "gamepadDriver": driver }))
                .await?;
        }
        Ok(changed)
    }
    async fn stop_host(&self) -> Result<(), String> {
        let st = self.host.stop().await?;
        if let Ok(mut guard) = self.inner.lock() {
            guard.host_state = st;
        }
        Ok(())
    }
    async fn start_host(&self) -> Result<(), String> {
        let st = self.host.start().await?;
        if let Ok(mut guard) = self.inner.lock() {
            guard.host_state = st;
        }
        Ok(())
    }
    async fn sync_remote_access(&self) -> Result<(), String> {
        let payload = self.network_router.get_remote_access_payload();
        let _ = self.host.set_remote_access(payload).await;
        Ok(())
    }
    async fn refresh_display(&self, force: bool) -> Result<(), String> {
        refresh_display_impl(
            &self.inner,
            &self.host,
            &self.resource_dir,
            &self.display_refresh_lock,
            node_platform_name(),
            force,
            true,
        )
        .await;
        Ok(())
    }
    fn translate(&self, key: &str) -> String {
        i18n::translate(&self.language, key).to_owned()
    }
}

struct AppGamepadModeHooks {
    inner: Arc<Mutex<RuntimeState>>,
    host: Arc<HostController>,
    network_router: Arc<NetworkRouter>,
    resource_dir: Arc<Mutex<Option<PathBuf>>>,
    display_refresh_lock: Arc<tokio::sync::Mutex<()>>,
    service_client: Arc<tokio::sync::Mutex<Option<Arc<ControlClient>>>>,
    diagnostics: Arc<DiagnosticsLog>,
    conf_path: PathBuf,
    setup_support_path: Option<PathBuf>,
    initial_phase: String,
    language: String,
}

impl GamepadModeHooks for AppGamepadModeHooks {
    fn host_phase(&self) -> String {
        self.initial_phase.clone()
    }
    async fn refresh_active_session_count(&self) -> Result<usize, String> {
        let refreshed = self.host.refresh().await?;
        let mut guard = self
            .inner
            .lock()
            .map_err(|_| "Application state lock poisoned.".to_owned())?;
        guard.host_state = refreshed.clone();
        refreshed
            .sessions
            .map(|list| list.len())
            .ok_or_else(|| self.translate("gamepadModeChangeCheck"))
    }
    fn probe_status(&self) -> GamepadDriverStatus {
        #[cfg(any(target_os = "windows", test))]
        let auth_conf = authoritative_gamepad_driver_conf_path(&self.conf_path);
        #[cfg(not(any(target_os = "windows", test)))]
        let auth_conf = self.conf_path.clone();
        let probed = probe_gamepad_driver_status(&auth_conf, self.setup_support_path.as_deref(), false);
        let (override_driver, override_mode) = self
            .inner
            .lock()
            .ok()
            .map(|g| (g.service_gamepad_driver.clone(), g.service_gamepad_mode.clone()))
            .unwrap_or((None, None));
        status_from_probe_with_mode(
            probed.supported,
            probed.installed,
            probed.needs_reboot,
            override_driver
                .as_deref()
                .unwrap_or(&probed.active_driver),
            override_mode
                .as_deref()
                .unwrap_or(&probed.gamepad_mode),
        )
    }
    async fn sync_mode_config(&self, mode: &str, defer_restart: bool) -> Result<bool, String> {
        let inst = std::time::Instant::now();
        let maybe_client = self.service_client.lock().await.clone();
        let res = if let Some(client) = maybe_client {
            client
                .set_policy(json!({
                    "gamepad": mode,
                    "deferRestart": defer_restart,
                }))
                .await?;
            sync_gamepad_mode(&self.conf_path, mode)
        } else {
            sync_gamepad_mode(&self.conf_path, mode)
        };
        self.diagnostics.append(
            "desktop",
            &format!(
                "apply_gamepad_mode: sync_mode_config({mode}, defer={defer_restart}) done ({}ms, ok={})",
                inst.elapsed().as_millis(),
                res.is_ok()
            ),
        );
        res
    }
    async fn restart_host(&self) -> Result<(), String> {
        let inst = std::time::Instant::now();
        let maybe_client = self.service_client.lock().await.clone();
        let res = if let Some(client) = maybe_client {
            self.host
                .restart_with_inplace(move || async move { client.host_restart().await })
                .await
        } else {
            self.host.restart().await
        };
        self.diagnostics.append(
            "desktop",
            &format!(
                "apply_gamepad_mode: restart_host done ({}ms, ok={})",
                inst.elapsed().as_millis(),
                res.is_ok()
            ),
        );
        let st = res?;
        if let Ok(mut guard) = self.inner.lock() {
            guard.host_state = st;
        }
        Ok(())
    }
    async fn sync_remote_access(&self) -> Result<(), String> {
        let inst = std::time::Instant::now();
        let payload = self.network_router.get_remote_access_payload();
        let _ = self.host.set_remote_access(payload).await;
        self.diagnostics.append(
            "desktop",
            &format!(
                "apply_gamepad_mode: sync_remote_access done ({}ms)",
                inst.elapsed().as_millis()
            ),
        );
        Ok(())
    }
    async fn refresh_display(&self, force: bool) -> Result<(), String> {
        let inst = std::time::Instant::now();
        refresh_display_impl(
            &self.inner,
            &self.host,
            &self.resource_dir,
            &self.display_refresh_lock,
            node_platform_name(),
            force,
            true,
        )
        .await;
        self.diagnostics.append(
            "desktop",
            &format!(
                "apply_gamepad_mode: refresh_display({force}) done ({}ms)",
                inst.elapsed().as_millis()
            ),
        );
        Ok(())
    }
    fn translate(&self, key: &str) -> String {
        i18n::translate(&self.language, key).to_owned()
    }
}

impl Default for SharedState {
    fn default() -> Self {
        let data_dir = default_user_data_dir();
        Self::new(data_dir, "zh-CN", is_packaged())
    }
}

fn default_user_data_dir() -> PathBuf {
    #[cfg(target_os = "macos")]
    {
        platform_macos::default_user_data_dir()
    }
    #[cfg(target_os = "windows")]
    {
        crate::platform_windows::default_user_data_dir()
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        crate::platform_linux::default_user_data_dir()
    }
}

fn node_platform_name() -> &'static str {
    if cfg!(target_os = "macos") {
        "darwin"
    } else if cfg!(target_os = "windows") {
        "win32"
    } else {
        std::env::consts::OS
    }
}

fn lock_state<'a>(
    state: &'a State<'_, SharedState>,
) -> Result<std::sync::MutexGuard<'a, RuntimeState>, String> {
    state
        .inner
        .lock()
        .map_err(|_| "Application state lock poisoned.".to_owned())
}

fn emit_state(app: &tauri::AppHandle, snapshot: &AppState) {
    let _ = app.emit(EVENT_STATE, snapshot);
}

fn format_action_err(
    raw: &str,
    code: Option<&str>,
    status_code: u16,
    host_name: &str,
    host_address: &str,
    is_overlay: bool,
    language: &str,
) -> String {
    let mut info = RemoteErrorInfo::from_message(raw).with_status(status_code);
    if let Some(c) = code {
        info = info.with_code(c);
    }
    format_remote_error(&info, host_name, host_address, is_overlay, language)
}

fn apply_focus_and_snapshot_popup(
    inner: &Arc<Mutex<RuntimeState>>,
    actions: &[PromptAction],
    main_window_recreating: bool,
) -> Value {
    let mut requested_popup_focus: Option<String> = None;
    let mut requested_main_prompt: Option<Option<String>> = None;
    for action in actions {
        match action {
            PromptAction::OpenPopup {
                focus_pairing_id, ..
            } => {
                requested_popup_focus = Some(focus_pairing_id.clone());
            }
            PromptAction::OpenMainWindowPairing { pairing_id } => {
                requested_main_prompt = Some(pairing_id.clone());
            }
            _ => {}
        }
    }
    let Ok(mut g) = inner.lock() else {
        return json!({});
    };
    if let Some(focus_id) = requested_popup_focus {
        g.focus_pairing_id = if focus_id.is_empty() {
            None
        } else {
            Some(focus_id)
        };
        g.focus_nonce = g.focus_nonce.wrapping_add(1);
    }
    if let Some(pairing_id_opt) = requested_main_prompt {
        let effective_id = pairing_id_opt
            .filter(|id| !id.is_empty())
            .or_else(|| {
                g.host_state
                    .pairings
                    .first()
                    .and_then(|p| p.get("id"))
                    .and_then(Value::as_str)
                    .map(str::to_owned)
            });
        g.focus_pairing_id = effective_id.clone();
        g.focus_nonce = g.focus_nonce.wrapping_add(1);
        if main_window_recreating {
            g.pending_main_pairing_prompt = Some(json!({
                "pairingId": effective_id,
                "forceFocus": true
            }));
        }
    }
    serde_json::to_value(g.pairing_snapshot()).unwrap_or_else(|_| json!({}))
}

fn take_pending_main_pairing_prompt(inner: &Arc<Mutex<RuntimeState>>) -> Option<Value> {
    inner
        .lock()
        .ok()
        .and_then(|mut g| g.pending_main_pairing_prompt.take())
}

#[tauri::command]
pub async fn get_state(state: State<'_, SharedState>) -> Result<AppState, String> {
    if state.host.get_state().await.phase == "running" {
        let _ = state.host.refresh().await;
    }
    state.refresh_display(true).await;
    let mut snapshot = state.build_snapshot();
    snapshot.pending_pairing_prompt = take_pending_main_pairing_prompt(&state.inner);
    Ok(snapshot)
}

#[tauri::command]
pub async fn start_host(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    let snapshot = state.start_host_core().await?;
    emit_state(&app, &snapshot);
    crate::tray::refresh_tray_menu(&app);
    Ok(snapshot)
}

#[tauri::command]
pub async fn stop_host(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    let snapshot = state.stop_host_core().await?;
    emit_state(&app, &snapshot);
    crate::tray::refresh_tray_menu(&app);
    Ok(snapshot)
}

#[tauri::command]
pub async fn restart_host(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    let snapshot = state.restart_host_core().await?;
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn set_allow_remote_control(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<bool>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let snapshot = state
        .set_allow_remote_control_core(value.unwrap_or(false))
        .await?;
    emit_state(&app, &snapshot);
    crate::tray::refresh_tray_menu(&app);
    Ok(snapshot)
}

#[tauri::command]
pub async fn set_launch_at_login(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<bool>,
) -> Result<AppState, String> {
    let enabled = value.ok_or_else(|| "Missing launchAtLogin value.".to_owned())?;
    let snapshot = state.set_launch_at_login_core(enabled).await?;
    emit_state(&app, &snapshot);
    crate::tray::refresh_tray_menu(&app);
    Ok(snapshot)
}

#[tauri::command]
pub async fn set_prevent_sleep(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<bool>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let enabled = value.ok_or_else(|| "Missing preventSleep value.".to_owned())?;
    let snapshot = state.set_prevent_sleep_core(enabled).await?;
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub fn reveal_app_in_finder() -> Result<bool, String> {
    #[cfg(target_os = "macos")]
    {
        let bundle = platform_macos::get_mac_app_bundle_path();
        if bundle.is_empty() {
            return Ok(false);
        }
        return platform_macos::reveal_in_finder(Path::new(&bundle));
    }
    #[cfg(target_os = "windows")]
    {
        let exe = std::env::current_exe().map_err(|e| e.to_string())?;
        return crate::platform_windows::reveal_in_explorer(&exe);
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        Ok(false)
    }
}

#[tauri::command]
pub fn start_app_drag(window: tauri::WebviewWindow) -> Result<(), String> {
    #[cfg(target_os = "macos")]
    {
        platform_macos::start_app_drag(&window)
    }
    #[cfg(not(target_os = "macos"))]
    {
        let _ = window;
        Ok(())
    }
}

#[tauri::command]
pub async fn save_settings(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let payload = value.ok_or_else(|| "串流设置无效。".to_owned())?;
    let source = payload.get("source").and_then(Value::as_str);
    let output_id = match source {
        None => None,
        Some("primary") => Some(String::new()),
        Some("virtual") => {
            state.refresh_display(true).await;
            let guard = lock_state(&state)?;
            let id = guard
                .display
                .get("outputId")
                .and_then(Value::as_str)
                .filter(|s| !s.is_empty())
                .map(str::to_owned)
                .ok_or_else(|| "虚拟显示器当前不可用于串流。".to_owned())?;
            Some(id)
        }
        Some(_) => return Err("串流来源无效。".to_owned()),
    };
    let host_state = state.host.save_settings(payload, output_id).await?;
    {
        let mut guard = lock_state(&state)?;
        guard.host_state = host_state;
    }
    state.refresh_display(true).await;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn set_host_port(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let raw = match value.as_ref() {
        Some(Value::Object(map)) => map.get("port").cloned().unwrap_or(Value::Null),
        Some(v) => v.clone(),
        None => Value::Null,
    };
    let (current_port, installed, allow_remote_control, language, conf_path) = {
        let guard = lock_state(&state)?;
        (
            guard.host_port,
            guard.installed,
            guard.client_store.get_state().allow_remote_control,
            guard.preferences.language.clone(),
            guard.sunshine_config_path(),
        )
    };
    let initial_phase = state.host.get_state().await.phase;
    let hooks = AppHostPortHooks {
        inner: Arc::clone(&state.inner),
        host: Arc::clone(&state.host),
        network_router: Arc::clone(&state.network_router),
        resource_dir: Arc::clone(&state.resource_dir),
        display_refresh_lock: Arc::clone(&state.display_refresh_lock),
        service_client: Arc::clone(&state.service_client),
        conf_path,
        initial_phase,
        language: language.clone(),
    };
    apply_host_port_change(
        &hooks,
        &raw,
        current_port,
        installed,
        allow_remote_control,
        &language,
    )
    .await?;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn set_remote_only_mode(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let enabled = match value.as_ref() {
        Some(Value::Bool(b)) => *b,
        Some(Value::Object(map)) => map.get("enabled").and_then(Value::as_bool).unwrap_or(false),
        _ => false,
    };
    let snapshot = state.set_remote_only_mode_core(enabled).await?;
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn apply_virtual_display(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let payload = value.ok_or_else(|| "虚拟显示器开关参数无效。".to_owned())?;
    let updated = state.host.set_virtual_display(payload).await?;
    {
        let mut guard = lock_state(&state)?;
        guard.display = format_virtual_display_status(node_platform_name(), Some(&updated), None);
    }
    // Re-read authoritative status when available (matching Electron's apply + refreshDisplay(true)).
    if let Ok(Some(fresh)) = state.host.get_virtual_display().await {
        let mut guard = lock_state(&state)?;
        guard.display = format_virtual_display_status(node_platform_name(), Some(&fresh), None);
    }
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[cfg(any(target_os = "windows", test))]
fn encode_powershell_utf16le_base64(script: &str) -> String {
    use base64::Engine as _;
    let mut bytes = Vec::with_capacity(script.len() * 2);
    for unit in script.encode_utf16() {
        bytes.extend_from_slice(&unit.to_le_bytes());
    }
    base64::engine::general_purpose::STANDARD.encode(bytes)
}

#[cfg(any(target_os = "windows", test))]
fn build_elevated_vdd_restart_command(powershell_exe: &str) -> String {
    let inner_script = concat!(
        "$ErrorActionPreference = 'Stop'; ",
        "$devs = @(Get-PnpDevice | Where-Object { ",
        "$_.InstanceId -like 'ROOT\\SIDELANTERNVDD\\*' -or $_.HardwareID -contains 'Root\\SideLantern\\VDD' ",
        "}); ",
        "if ($devs.Count -eq 0) { exit 2 }; ",
        "foreach ($d in $devs) { ",
        "if ($d.Status -ne 'Error') { ",
        "Disable-PnpDevice -InstanceId $d.InstanceId -Confirm:$false -ErrorAction SilentlyContinue | Out-Null; ",
        "Start-Sleep -Milliseconds 300 ",
        "}; ",
        "Enable-PnpDevice -InstanceId $d.InstanceId -Confirm:$false -ErrorAction Stop | Out-Null ",
        "}"
    );
    let encoded = encode_powershell_utf16le_base64(inner_script);
    let escaped_ps = powershell_exe.replace('\'', "''");
    format!(
        "$p = Start-Process -Verb RunAs -Wait -PassThru -WindowStyle Hidden -FilePath '{escaped_ps}' -ArgumentList '-NoProfile','-NonInteractive','-EncodedCommand','{encoded}'; exit $p.ExitCode"
    )
}

#[tauri::command]
pub async fn restart_virtual_display(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    #[cfg(target_os = "windows")]
    {
        let maybe_client = state.service_client.lock().await.clone();
        if let Some(client) = maybe_client {
            let res = client.restart_virtual_display().await?;
            apply_service_vdd_status_to_runtime(&res, &state.inner);
        } else {
            let sys_root = std::env::var("SystemRoot").unwrap_or_else(|_| r"C:\Windows".to_owned());
            let ps = format!(r"{sys_root}\System32\WindowsPowerShell\v1.0\powershell.exe");
            let script = build_elevated_vdd_restart_command(&ps);
            let output = tokio::task::spawn_blocking(move || {
                let mut cmd = std::process::Command::new(ps);
                crate::platform_windows::hide_std_window(&mut cmd);
                cmd.args(["-NoProfile", "-NonInteractive", "-Command", &script])
                    .output()
            })
            .await
            .map_err(|e| format!("Failed to restart SideLanternVDD: {e}"))?
            .map_err(|e| format!("Failed to elevate SideLanternVDD restart: {e}"))?;
            if !output.status.success() {
                return Err("无法重启虚拟显示驱动（请以管理员权限重试）。".to_owned());
            }
            if let Ok(mut g) = state.inner.lock() {
                g.service_vdd_state = None;
                g.service_vdd_problem_code = None;
            }
        }
    }
    state.refresh_display(true).await;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn get_gamepad_driver_status(
    state: State<'_, SharedState>,
) -> Result<GamepadDriverStatus, String> {
    state.get_gamepad_driver_status_core()
}

#[tauri::command]
pub async fn apply_gamepad_driver(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let target = match value.as_ref() {
        Some(Value::String(s)) => s.as_str(),
        Some(Value::Bool(enabled)) => {
            if *enabled {
                GAMEPAD_DRIVER_SIDELANTERN_HID
            } else {
                GAMEPAD_DRIVER_VIGEMBUS
            }
        }
        Some(Value::Object(map)) => {
            if let Some(driver) = map.get("driver").and_then(Value::as_str) {
                driver
            } else if let Some(enabled) = map.get("enabled").and_then(Value::as_bool) {
                if enabled {
                    GAMEPAD_DRIVER_SIDELANTERN_HID
                } else {
                    GAMEPAD_DRIVER_VIGEMBUS
                }
            } else {
                return Err("Invalid gamepad driver request.".to_owned());
            }
        }
        _ => return Err("Invalid gamepad driver request.".to_owned()),
    };
    let snapshot = state.apply_gamepad_driver_core(target).await?;
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn apply_gamepad_mode(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let target = match value.as_ref() {
        Some(Value::String(s)) => s.as_str(),
        Some(Value::Object(map)) => map
            .get("mode")
            .or_else(|| map.get("gamepad"))
            .and_then(Value::as_str)
            .ok_or_else(|| "Invalid gamepad emulation mode request.".to_owned())?,
        _ => return Err("Invalid gamepad emulation mode request.".to_owned()),
    };
    let snapshot = state.apply_gamepad_mode_core(target).await?;
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn install_virtual_mic(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let resource_dir = app.path().resource_dir().ok();
    let repo_root = PathBuf::from(".");
    let (needs_reboot, status) =
        tokio::task::spawn_blocking(move || -> Result<(bool, Value), String> {
            #[cfg(target_os = "windows")]
            {
                let status = get_virtual_mic_status(
                    "win32",
                    resource_dir.as_deref(),
                    &repo_root,
                    Path::new(""),
                    false,
                );
                let inf_path = status
                    .get("driverInfPath")
                    .and_then(Value::as_str)
                    .unwrap_or("");
                if inf_path.is_empty() {
                    return Err(
                        "Windows 主机麦克风转发目前仅支持已安装 Steam 的电脑。".to_owned(),
                    );
                }
                let reboot = crate::virtual_mic::install_windows_steam_driver(inf_path)?;
                let updated = get_virtual_mic_status(
                    "win32",
                    resource_dir.as_deref(),
                    &repo_root,
                    Path::new(""),
                    reboot,
                );
                return Ok((reboot, updated));
            }
            #[cfg(not(target_os = "windows"))]
            {
                let bundled = crate::virtual_mic::resolve_bundled_driver_path(
                    resource_dir.as_deref(),
                    &repo_root,
                )
                .ok_or_else(|| {
                    "未找到内置的 SideLanternMic.driver 驱动包，请重新安装或构建 SideLantern。"
                        .to_owned()
                })?;
                let (restarted, ready) = install_mac_driver(
                    &bundled,
                    Path::new(DEFAULT_INSTALL_PATH),
                    &SystemVirtualMicOps,
                )?;
                let reboot = !(restarted && ready);
                let updated = get_virtual_mic_status(
                    node_platform_name(),
                    resource_dir.as_deref(),
                    &repo_root,
                    Path::new(DEFAULT_INSTALL_PATH),
                    reboot,
                );
                Ok((reboot, updated))
            }
        })
        .await
        .map_err(|e| format!("Virtual mic install task failed: {e}"))??;

    {
        let mut guard = lock_state(&state)?;
        guard.virtual_mic_needs_reboot = needs_reboot;
        guard.virtual_mic = status;
    }
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn uninstall_virtual_mic(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let resource_dir = app.path().resource_dir().ok();
    let repo_root = PathBuf::from(".");
    let (needs_reboot, status) =
        tokio::task::spawn_blocking(move || -> Result<(bool, Value), String> {
            #[cfg(target_os = "windows")]
            {
                let _ = (resource_dir, repo_root);
                return Err("Windows 端复用 Steam 自带驱动，无需手动卸载。".to_owned());
            }
            #[cfg(not(target_os = "windows"))]
            {
                let (restarted, removed) = uninstall_mac_driver(
                    Path::new(DEFAULT_INSTALL_PATH),
                    &SystemVirtualMicOps,
                )?;
                let reboot = !(restarted && removed);
                let updated = get_virtual_mic_status(
                    node_platform_name(),
                    resource_dir.as_deref(),
                    &repo_root,
                    Path::new(DEFAULT_INSTALL_PATH),
                    reboot,
                );
                Ok((reboot, updated))
            }
        })
        .await
        .map_err(|e| format!("Virtual mic uninstall task failed: {e}"))??;

    {
        let mut guard = lock_state(&state)?;
        guard.virtual_mic_needs_reboot = needs_reboot;
        guard.virtual_mic = status;
    }
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn set_remote_access_enabled(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<bool>,
) -> Result<AppState, String> {
    state
        .network_router
        .tailscale
        .set_enabled(value.unwrap_or(false))
        .await?;
    state.sync_remote_access_to_engine().await;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn set_remote_access_listen_port(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    state
        .network_router
        .tailscale
        .set_listen_port(value.as_ref())
        .await?;
    state.sync_remote_access_to_engine().await;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn login_remote_access(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    state.network_router.tailscale.login().await?;
    state.sync_remote_access_to_engine().await;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn logout_remote_access(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    state.network_router.tailscale.logout().await;
    state.sync_remote_access_to_engine().await;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn easytier_set_enabled(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<bool>,
) -> Result<AppState, String> {
    state
        .network_router
        .easytier
        .set_enabled(value.unwrap_or(false))
        .await?;
    state.sync_remote_access_to_engine().await;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn easytier_get_invite(state: State<'_, SharedState>) -> Result<String, String> {
    state.network_router.easytier.get_invite_token().await
}

#[tauri::command]
pub async fn easytier_import_invite(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    token: Option<String>,
) -> Result<AppState, String> {
    state
        .network_router
        .easytier
        .import_invite_token(token.as_deref().unwrap_or(""))
        .await?;
    state.sync_remote_access_to_engine().await;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn easytier_regenerate(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    state
        .network_router
        .easytier
        .regenerate_credentials()
        .await?;
    state.sync_remote_access_to_engine().await;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn easytier_set_peers(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    peers: Option<Value>,
) -> Result<AppState, String> {
    state
        .network_router
        .easytier
        .set_custom_peers(peers.as_ref())
        .await?;
    state.sync_remote_access_to_engine().await;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn easytier_set_listen_port(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    port: Option<Value>,
) -> Result<AppState, String> {
    state
        .network_router
        .easytier
        .set_listen_port(port.as_ref())
        .await?;
    state.sync_remote_access_to_engine().await;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn probe_tailscale_host(
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<Value, String> {
    let payload = value.unwrap_or_else(|| json!({}));
    let target_ip = payload
        .get("targetIp")
        .and_then(Value::as_str)
        .unwrap_or("");
    let base_port = payload
        .get("basePort")
        .and_then(Value::as_u64)
        .unwrap_or(u64::from(DEFAULT_HOST_PORT)) as u16;
    let timeout_ms = payload
        .get("timeoutMs")
        .and_then(Value::as_u64)
        .unwrap_or(3000);
    let host_name = payload
        .get("hostName")
        .and_then(Value::as_str)
        .unwrap_or("");
    let provider_id = payload
        .get("providerId")
        .and_then(Value::as_str)
        .filter(|s| !s.is_empty())
        .or_else(|| state.network_router.resolve_provider_for_address(target_ip))
        .unwrap_or("tailscale");

    let mut res = state
        .network_router
        .probe_host(provider_id, target_ip, base_port, timeout_ms)
        .await;
    if !res.ok && !res.error.is_empty() {
        let lang = lock_state(&state)?.preferences.language.clone();
        let formatted = format_action_err(&res.error, None, 0, host_name, target_ip, true, &lang);
        if !formatted.is_empty() {
            res.error = formatted;
        }
    }
    serde_json::to_value(res).map_err(|e| e.to_string())
}

#[tauri::command]
pub async fn warmup_remote_devices(state: State<'_, SharedState>) -> Result<bool, String> {
    state.warmup_known_overlay_hosts("open-devices-view").await;
    Ok(true)
}

#[tauri::command]
pub async fn refresh_remote_devices(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    state.lan_discovery.refresh();
    state.network_router.refresh_peers().await;
    state.warmup_known_overlay_hosts("refresh-devices").await;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn add_remote_host(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    let raw = value.ok_or_else(|| "无效的远程设备信息。".to_owned())?;
    let address = raw
        .get("address")
        .and_then(Value::as_str)
        .unwrap_or("")
        .trim()
        .to_owned();
    let custom_port = raw
        .get("port")
        .and_then(Value::as_u64)
        .filter(|&p| (1..=65535).contains(&p))
        .unwrap_or(u64::from(DEFAULT_HOST_PORT)) as u16;
    let matched_provider = state.network_router.resolve_provider_for_address(&address);
    let provider_running = matched_provider
        .is_some_and(|pid| state.network_router.is_provider_running(pid));
    let route = if provider_running {
        if matched_provider == Some("tailscale") {
            "tailscale"
        } else {
            "remote"
        }
    } else {
        "manual"
    };
    let provider_id = if provider_running {
        matched_provider.unwrap_or("")
    } else {
        ""
    };
    let identity = lock_state(&state)?.ensure_identity().ok();
    let mut probed_info = None;
    let mut used_overlay = false;
    if let Some(ref id) = identity {
        if provider_running && !state.player.is_player_active().await {
            let temp_dev = RemoteDevice {
                id: String::new(),
                name: address.clone(),
                address: address.clone(),
                port: custom_port,
                https_port: custom_port.saturating_sub(5),
                route: route.to_owned(),
                provider_id: provider_id.to_owned(),
                platform: String::new(),
                unique_id: String::new(),
                paired: false,
                manual: true,
                online: true,
                side_lantern_host: false,
                connection_mode: String::new(),
                direct_ip_family: String::new(),
                rtt_ms: 0,
                dns_name: String::new(),
                last_connected_at: 0,
                server_cert_pem: String::new(),
            };
            if let Ok(ep) = state.resolve_endpoint_for_device(&temp_dev).await {
                used_overlay = ep.is_overlay;
                probed_info = fetch_server_info(&ep, Some(id), 3000, false, None)
                    .await
                    .ok();
            }
        } else if !provider_running {
            let ep = GameStreamEndpoint {
                host: address.clone(),
                http_port: custom_port,
                https_port: custom_port.saturating_sub(5),
                ..Default::default()
            };
            probed_info = fetch_server_info(&ep, Some(id), 3000, false, None)
                .await
                .ok();
        }
    }
    if used_overlay && !state.player.is_player_active().await {
        state.network_router.clear_target(Some(provider_id)).await;
    }

    let explicit_name = raw
        .get("name")
        .and_then(Value::as_str)
        .map(str::trim)
        .unwrap_or("");
    let final_name = if !explicit_name.is_empty() {
        explicit_name.to_owned()
    } else if let Some(ref info) = probed_info {
        if !info.hostname.is_empty() {
            info.hostname.clone()
        } else {
            address.clone()
        }
    } else {
        address.clone()
    };

    let upsert_payload = json!({
        "name": final_name,
        "address": address,
        "port": custom_port,
        "httpsPort": probed_info.as_ref().map(|i| i.https_port).filter(|&p| p > 0).unwrap_or(custom_port.saturating_sub(5)),
        "route": route,
        "providerId": provider_id,
        "uniqueId": probed_info.as_ref().map(|i| i.unique_id.as_str()).unwrap_or(""),
        "platform": probed_info.as_ref().map(|i| i.host_platform.as_str()).unwrap_or(""),
        "paired": probed_info.as_ref().is_some_and(|i| i.pair_status),
        "manual": true,
    });
    lock_state(&state)?.client_store.upsert_host(&upsert_payload)?;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub fn remove_remote_host(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    id: Option<String>,
) -> Result<AppState, String> {
    let host_id = id.ok_or_else(|| "无效的设备标识。".to_owned())?;
    lock_state(&state)?.client_store.remove_host(&host_id)?;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn pair_remote_host(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    let payload = value.ok_or_else(|| "无效的配对参数。".to_owned())?;
    let host_id = payload
        .get("hostId")
        .and_then(Value::as_str)
        .unwrap_or("");
    let pin = payload
        .get("pin")
        .and_then(Value::as_str)
        .unwrap_or("")
        .trim()
        .to_owned();
    let device = state.find_remote_device(host_id)?;
    let (identity, language, saved_id) = {
        let mut guard = lock_state(&state)?;
        let identity = guard.ensure_identity()?;
        let lang = guard.preferences.language.clone();
        let saved = guard.client_store.upsert_host(&json!({
            "id": device.id,
            "name": device.name,
            "address": device.address,
            "port": device.port,
            "httpsPort": device.https_port,
            "route": device.route,
            "providerId": device.provider_id,
            "uniqueId": device.unique_id,
            "platform": device.platform,
            "manual": device.manual,
        }))?;
        (identity, lang, saved.id)
    };

    let (abort_tx, abort_rx) = watch::channel(false);
    let pair_token = state
        .pair_abort_seq
        .fetch_add(1, std::sync::atomic::Ordering::SeqCst)
        + 1;
    if let Ok(mut g) = state.active_pair_abort.lock() {
        if let Some((_, prev)) = g.replace((pair_token, abort_tx)) {
            let _ = prev.send(true);
        }
    }

    let endpoint = match state.resolve_endpoint_for_device(&device).await {
        Ok(ep) => ep,
        Err(err) => {
            if let Ok(mut g) = state.active_pair_abort.lock() {
                if g.as_ref().is_some_and(|(tok, _)| *tok == pair_token) {
                    *g = None;
                }
            }
            return Err(format_action_err(
                &err,
                None,
                0,
                &device.name,
                &device.address,
                is_overlay_route(&device.route),
                &language,
            ));
        }
    };
    let is_overlay = endpoint.is_overlay;
    let provider_id = endpoint.provider_id.clone();

    let pair_result: Result<_, crate::gamestream_client::GameStreamError> = async {
        let info = fetch_server_info(&endpoint, Some(&identity), 5000, false, Some(abort_rx.clone()))
            .await
            .ok();
        let mut pair_ep = endpoint.clone();
        if let Some(ref i) = info {
            if i.https_port > 0 && !pair_ep.is_overlay {
                pair_ep.https_port = i.https_port;
            }
        }
        // Check if already paired with a verified host matching uniqueId.
        if let Some(ref i) = info {
            if i.pair_status && !i.unique_id.is_empty() {
                let uid_lower = i.unique_id.trim().to_ascii_lowercase();
                let existing_cert = lock_state(&state).ok().and_then(|g| {
                    g.client_store
                        .get_state()
                        .hosts
                        .into_iter()
                        .find(|h| {
                            h.paired
                                && !h.server_cert_pem.is_empty()
                                && h.unique_id.trim().to_ascii_lowercase() == uid_lower
                        })
                        .map(|h| h.server_cert_pem)
                });
                if let Some(cert_pem) = existing_cert {
                    let mut pinned_ep = pair_ep.clone();
                    pinned_ep.server_cert_pem = cert_pem.clone();
                    if let Ok(verified) =
                        fetch_server_info(&pinned_ep, Some(&identity), 5000, true, Some(abort_rx.clone()))
                            .await
                    {
                        if verified.pair_status
                            && verified.unique_id.trim().to_ascii_lowercase() == uid_lower
                        {
                            return Ok((cert_pem, Some(verified)));
                        }
                    }
                }
            }
        }
        let cert_pem = pair_host(
            &pair_ep,
            &identity,
            &pin,
            &local_hostname(),
            10_000,
            300_000,
            Some(abort_rx),
        )
        .await?;
        Ok((cert_pem, info))
    }
    .await;

    if let Ok(mut g) = state.active_pair_abort.lock() {
        if g.as_ref().is_some_and(|(tok, _)| *tok == pair_token) {
            *g = None;
        }
    }
    if is_overlay && !state.player.is_player_active().await {
        state.network_router.clear_target(Some(&provider_id)).await;
    }

    match pair_result {
        Ok((cert_pem, info)) => {
            lock_state(&state)?.client_store.mark_host_paired(
                &saved_id,
                PairDetails {
                    server_cert_pem: cert_pem,
                    unique_id: info
                        .as_ref()
                        .map(|i| i.unique_id.clone())
                        .filter(|s| !s.is_empty())
                        .unwrap_or_else(|| device.unique_id.clone()),
                    hostname: info
                        .as_ref()
                        .map(|i| i.hostname.clone())
                        .unwrap_or_default(),
                    platform: info
                        .as_ref()
                        .map(|i| i.host_platform.clone())
                        .unwrap_or_default(),
                    https_port: info
                        .as_ref()
                        .map(|i| i.https_port)
                        .filter(|&p| p > 0)
                        .or(Some(device.https_port)),
                },
            )?;
            let snapshot = state.build_snapshot();
            emit_state(&app, &snapshot);
            Ok(snapshot)
        }
        Err(err) => Err(format_action_err(
            &err.message,
            err.code.as_deref(),
            err.status_code,
            &device.name,
            &device.address,
            is_overlay,
            &language,
        )),
    }
}

#[tauri::command]
pub fn cancel_remote_pairing(state: State<'_, SharedState>) -> Result<AppState, String> {
    if let Ok(mut g) = state.active_pair_abort.lock() {
        if let Some((_, tx)) = g.take() {
            let _ = tx.send(true);
        }
    }
    Ok(state.build_snapshot())
}

#[tauri::command]
pub async fn unpair_remote_host(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    id: Option<String>,
) -> Result<AppState, String> {
    let host_id = id.ok_or_else(|| "无效的设备标识。".to_owned())?;
    let device_opt = state.find_remote_device(&host_id).ok();
    let identity_opt = lock_state(&state)?.ensure_identity().ok();
    if let (Some(device), Some(identity)) = (device_opt, identity_opt) {
        if let Ok(ep) = state.resolve_endpoint_for_device(&device).await {
            let _ = unpair_host(&ep, &identity, 5000).await;
            if ep.is_overlay && !state.player.is_player_active().await {
                state.network_router.clear_target(Some(&ep.provider_id)).await;
            }
        }
    }
    lock_state(&state)?.client_store.mark_host_unpaired(&host_id)?;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn get_remote_host_details(
    state: State<'_, SharedState>,
    id: Option<String>,
) -> Result<Value, String> {
    let host_id = id.ok_or_else(|| "无效的设备标识。".to_owned())?;
    let device = state.find_remote_device(&host_id)?;
    let (identity, language) = {
        let mut guard = lock_state(&state)?;
        (guard.ensure_identity()?, guard.preferences.language.clone())
    };
    let endpoint = state.resolve_endpoint_for_device(&device).await.map_err(|e| {
        format_action_err(
            &e,
            None,
            0,
            &device.name,
            &device.address,
            is_overlay_route(&device.route),
            &language,
        )
    })?;
    let is_overlay = endpoint.is_overlay;
    let provider_id = endpoint.provider_id.clone();

    let result = async {
        let server_info = fetch_server_info(&endpoint, Some(&identity), 6000, false, None).await?;
        let mut active_ep = endpoint.clone();
        if server_info.https_port > 0 && !active_ep.is_overlay {
            active_ep.https_port = server_info.https_port;
        }
        let (apps_res, modes) = tokio::join!(
            fetch_app_list(&active_ep, &identity, 8000, None),
            fetch_stream_modes(&active_ep, &identity, 5000, None)
        );
        let apps = apps_res?;
        Ok::<_, crate::gamestream_client::GameStreamError>(json!({
            "device": device,
            "serverInfo": server_info,
            "apps": apps,
            "streamModes": modes,
        }))
    }
    .await;

    if is_overlay && !state.player.is_player_active().await {
        state.network_router.clear_target(Some(&provider_id)).await;
    }

    result.map_err(|err| {
        format_action_err(
            &err.message,
            err.code.as_deref(),
            err.status_code,
            &device.name,
            &device.address,
            is_overlay,
            &language,
        )
    })
}

/// Resolves whether `sidelantern-player` should launch fullscreen.
///
/// Gamescope (SteamOS Game Mode) always launches fullscreen edge-to-edge so the compositor
/// does not leave 4-sided black borders around a smaller windowed surface.
pub(crate) fn resolve_launch_fullscreen(window_mode: &str, is_gamescope: bool) -> bool {
    window_mode == "fullscreen" || is_gamescope
}

#[tauri::command]
pub async fn start_remote_stream(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    let payload = value.ok_or_else(|| "无效的串流参数。".to_owned())?;
    let host_id = payload
        .get("hostId")
        .and_then(Value::as_str)
        .unwrap_or("");
    let device = state.find_remote_device(host_id)?;
    let (identity, client_settings, language) = {
        let mut guard = lock_state(&state)?;
        (
            guard.ensure_identity()?,
            guard.client_store.get_state().stream_settings,
            guard.preferences.language.clone(),
        )
    };
    let res = parse_resolution(&client_settings.resolution);
    let is_overlay = is_overlay_route(&device.route);
    let provider_id = if is_overlay {
        if !device.provider_id.is_empty() {
            device.provider_id.clone()
        } else {
            state
                .network_router
                .resolve_provider_for_address(&device.address)
                .unwrap_or("tailscale")
                .to_owned()
        }
    } else {
        String::new()
    };
    let configured_bitrate = resolve_stream_bitrate_kbps(&client_settings, &device.route);
    let initial_mode = if is_overlay && device.connection_mode != "direct" {
        state
            .network_router
            .wait_for_direct(&provider_id, &device.address, 1500)
            .await
            .connection_mode
    } else {
        device.connection_mode.clone()
    };
    let plan = resolve_launch_network_plan(
        &device.route,
        &device.address,
        &initial_mode,
        configured_bitrate,
    );

    let endpoint = state.resolve_endpoint_for_device(&device).await.map_err(|e| {
        format_action_err(&e, None, 0, &device.name, &device.address, is_overlay, &language)
    })?;
    if endpoint.server_cert_pem.trim().is_empty() {
        if endpoint.is_overlay {
            state
                .network_router
                .clear_target(Some(&endpoint.provider_id))
                .await;
        }
        return Err("请先完成设备配对，再开始串流。".to_owned());
    }
    let server_info = match fetch_server_info(&endpoint, Some(&identity), 6000, false, None).await {
        Ok(info) => info,
        Err(e) => {
            if endpoint.is_overlay {
                state
                    .network_router
                    .clear_target(Some(&endpoint.provider_id))
                    .await;
            }
            return Err(format_action_err(
                &e.message,
                e.code.as_deref(),
                e.status_code,
                &device.name,
                &device.address,
                is_overlay,
                &language,
            ));
        }
    };
    let mut active_ep = endpoint.clone();
    if server_info.https_port > 0 && !active_ep.is_overlay {
        active_ep.https_port = server_info.https_port;
    }
    let modes = fetch_stream_modes(&active_ep, &identity, 4000, None).await;
    let display_mode = payload
        .get("displayMode")
        .and_then(Value::as_str)
        .map(str::to_owned)
        .unwrap_or_else(|| client_settings.display_mode.clone());
    let launch_opts = LaunchOptions {
        app_id: payload.get("appId").and_then(Value::as_i64),
        app_title: payload.get("appTitle").and_then(Value::as_str).map(str::to_owned),
        width: res.width,
        height: res.height,
        fps: client_settings.fps,
        bitrate_kbps: plan.effective_bitrate_kbps,
        host_audio: client_settings.host_audio,
        hdr: client_settings.hdr,
        sops: false,
        display_mode: Some(display_mode),
        use_sidelantern_mode: modes.supported,
        manual_video: modes.manual_video_version > 0,
        surround_audio_info: 196_610,
    };
    let started = match start_or_resume_stream_session(&active_ep, &identity, &server_info, &launch_opts).await {
        Ok(plan) => plan,
        Err(e) => {
            if active_ep.is_overlay {
                state
                    .network_router
                    .clear_target(Some(&active_ep.provider_id))
                    .await;
            }
            return Err(format_action_err(
                &e.message,
                e.code.as_deref(),
                e.status_code,
                &device.name,
                &device.address,
                is_overlay,
                &language,
            ));
        }
    };

    let rtsp_url = if active_ep.is_overlay && active_ep.local_rtsp_port > 0 {
        rewrite_rtsp_for_loopback(&started.session.session_url, active_ep.local_rtsp_port)
    } else {
        started.session.session_url.clone()
    };
    if active_ep.is_overlay && !started.session.ri_key_hex.is_empty() {
        if let Err(err) = state
            .network_router
            .set_target_rtsp_key(&started.session.ri_key_hex, Some(&active_ep.provider_id))
            .await
        {
            state
                .network_router
                .clear_target(Some(&active_ep.provider_id))
                .await;
            return Err(err);
        }
    }

    let saved_id = {
        let mut guard = lock_state(&state)?;
        let saved = guard.client_store.upsert_host(&json!({
            "id": device.id,
            "name": device.name,
            "address": device.address,
            "port": device.port,
            "httpsPort": if server_info.https_port > 0 { server_info.https_port } else { device.https_port },
            "route": device.route,
            "providerId": active_ep.provider_id,
            "uniqueId": if !server_info.unique_id.is_empty() { server_info.unique_id } else { device.unique_id },
            "platform": if !server_info.host_platform.is_empty() { server_info.host_platform } else { device.platform },
            "paired": true,
            "serverCertPem": device.server_cert_pem,
            "manual": device.manual,
        }))?;
        guard.client_store.mark_recent_host(&saved.id)?;
        guard.active_remote_session = Some(ActiveRemoteSession {
            host_id: saved.id.clone(),
            endpoint: active_ep.clone(),
            is_overlay: active_ep.is_overlay,
            provider_id: active_ep.provider_id.clone(),
        });
        saved.id
    };

    let player_res = state
        .player
        .start(&json!({
            "hostId": saved_id,
            "hostName": device.name,
            "appTitle": started.app_title,
            "hostAddress": active_ep.host,
            "httpPort": active_ep.http_port,
            "httpsPort": active_ep.https_port,
            "rtspSessionUrl": rtsp_url,
            "appVersion": server_info.app_version,
            "gfeVersion": server_info.gfe_version,
            "serverCodecModeSupport": server_info.server_codec_mode_support,
            "width": res.width,
            "height": res.height,
            "fps": client_settings.fps,
            "bitrateKbps": plan.effective_bitrate_kbps,
            "route": if active_ep.is_overlay { device.route } else { plan.route },
            "packetSize": plan.packet_size,
            "relayMode": plan.relay_mode,
            "relayBitrateCapped": plan.relay_bitrate_capped,
            "codec": client_settings.codec,
            "hdr": client_settings.hdr,
            "riKeyHex": started.session.ri_key_hex,
            "riKeyId": started.session.ri_key_id,
            "captureSystemKeys": client_settings.capture_system_keys,
            "showStatsOverlay": client_settings.show_stats_overlay,
            "mouseMode": client_settings.mouse_mode,
            "fullscreen": resolve_launch_fullscreen(
                &client_settings.window_mode,
                crate::platform_linux::is_gamescope_session(),
            ),
            "title": if started.app_title.is_empty() { device.name.clone() } else { format!("{} · {}", device.name, started.app_title) },
            "hostHeader": active_ep.host_header,
            "clientCertPem": identity.cert_pem,
            "clientKeyPem": identity.key_pem,
            "serverCertPem": active_ep.server_cert_pem,
            "micMode": client_settings.mic_mode,
            "language": language,
        }))
        .await;
    if let Err(err) = player_res {
        if active_ep.is_overlay {
            state
                .network_router
                .clear_target(Some(&active_ep.provider_id))
                .await;
        }
        if let Ok(mut g) = lock_state(&state) {
            g.active_remote_session = None;
        }
        return Err(err);
    }

    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn stop_remote_stream(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    let cancel_remote = value
        .as_ref()
        .and_then(|v| v.get("cancelRemote"))
        .and_then(Value::as_bool)
        .unwrap_or(false);
    state.clipboard_sync.stop("stream_stopped").await;
    let active_sess = lock_state(&state)?.active_remote_session.take();
    let player_state = state.player.stop().await;
    if let Some(sess) = active_sess {
        if cancel_remote {
            let id_opt = lock_state(&state)?.ensure_identity().ok();
            if let Some(id) = id_opt {
                let _ = crate::gamestream_client::cancel_app(&sess.endpoint, &id, 5000).await;
            }
        }
        if sess.is_overlay {
            state
                .network_router
                .clear_target(Some(&sess.provider_id))
                .await;
        }
    }
    {
        let mut guard = lock_state(&state)?;
        guard.player_state = player_state;
    }
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn set_client_stream_settings(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    let patch = value.ok_or_else(|| "无效的串流设置。".to_owned())?;
    let active = state.player.is_player_active().await;
    if let Some(capture) = patch.get("captureSystemKeys").and_then(Value::as_bool) {
        if active {
            let _ = state.player.set_capture_keys(capture).await;
        }
    }
    if let Some(overlay) = patch.get("showStatsOverlay").and_then(Value::as_bool) {
        if active {
            let _ = state.player.set_stats_overlay(overlay).await;
        }
    }
    if let Some(mic_mode) = patch.get("micMode").and_then(Value::as_str) {
        if active {
            state.player.set_mic_mode(mic_mode).await;
        }
    }
    let cb_toggle = patch.get("clipboardSync").and_then(Value::as_bool);
    {
        let mut guard = lock_state(&state)?;
        guard.client_store.update_stream_settings(&patch)?;
    }
    if let Some(enabled) = cb_toggle {
        if !enabled {
            state.clipboard_sync.stop("client_toggle_off").await;
        } else if state.player.get_state().await.phase == "streaming" {
            let (sess, id) = {
                let mut g = lock_state(&state)?;
                (g.active_remote_session.clone(), g.ensure_identity().ok())
            };
            if let (Some(sess), Some(id)) = (sess, id) {
                let key = format!("{}|{}|{}", sess.host_id, sess.endpoint.host, sess.endpoint.https_port);
                state.clipboard_sync.start(key, sess.endpoint, id).await;
            }
        }
    }
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub fn copy_text(state: State<'_, SharedState>, value: Option<String>) -> Result<bool, String> {
    let text = value.ok_or_else(|| "Invalid clipboard payload.".to_owned())?;
    RuntimeState::validate_clipboard_text(&text)?;
    let mut clipboard =
        arboard::Clipboard::new().map_err(|e| format!("无法访问系统剪贴板：{e}"))?;
    clipboard
        .set_text(text.clone())
        .map_err(|e| format!("无法写入系统剪贴板：{e}"))?;
    lock_state(&state)?.last_copied_text = Some(text);
    Ok(true)
}

#[tauri::command]
pub async fn set_preferences(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<PreferencesPatch>,
) -> Result<AppState, String> {
    let mut patch = value.unwrap_or_default();
    let requested_launch = patch.launch_at_login.take();
    let (popup, launch_change) = {
        let mut guard = lock_state(&state)?;
        let prev_launch = guard.preferences.launch_at_login;
        let _ = guard.apply_preferences_patch(patch)?;
        let change = requested_launch.filter(|&next| next != prev_launch);
        (guard.pairing_snapshot(), change)
    };
    let snapshot = if let Some(enabled) = launch_change {
        state.set_launch_at_login_core(enabled).await?
    } else {
        state.build_snapshot()
    };
    emit_state(&app, &snapshot);
    let _ = app.emit(EVENT_PAIRING_STATE, &popup);
    crate::tray::refresh_tray_menu(&app);
    Ok(snapshot)
}

#[tauri::command]
pub async fn approve_pairing(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let payload = value.ok_or_else(|| "需要选择有效的配对请求。".to_owned())?;
    let host_state = state.host.approve_pairing(payload).await?;
    {
        let mut guard = lock_state(&state)?;
        guard.host_state = host_state;
    }
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn cancel_pairing(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    id: Option<String>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let pairing_id = id.ok_or_else(|| "需要选择有效的配对请求。".to_owned())?;
    let host_state = state.host.cancel_pairing(pairing_id).await?;
    {
        let mut guard = lock_state(&state)?;
        guard.host_state = host_state;
    }
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn unpair(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    id: Option<String>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let device_id = id.ok_or_else(|| "设备标识无效。".to_owned())?;
    let host_state = state.host.unpair(device_id).await?;
    {
        let mut guard = lock_state(&state)?;
        guard.host_state = host_state;
    }
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn request_permission(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    id: Option<String>,
) -> Result<AppState, String> {
    let perm_id = id.ok_or_else(|| "Invalid permission ID".to_owned())?;
    #[cfg(target_os = "macos")]
    {
        if state.host.get_state().await.phase == "running" {
            let host_state = state.host.request_permission(perm_id).await?;
            {
                let mut guard = lock_state(&state)?;
                guard.host_state = host_state;
            }
            let snapshot = state.build_snapshot();
            emit_state(&app, &snapshot);
            return Ok(snapshot);
        }
        if perm_id == "input" {
            let _ = platform_macos::is_accessibility_trusted(true);
        }
        platform_macos::open_permission_settings(&perm_id)?;
    }
    #[cfg(not(target_os = "macos"))]
    let _ = (app, perm_id);
    Ok(state.build_snapshot())
}

#[tauri::command]
pub fn open_permission_settings(
    state: State<'_, SharedState>,
    id: Option<String>,
) -> Result<AppState, String> {
    let perm_id = id.ok_or_else(|| "Invalid permission ID".to_owned())?;
    #[cfg(target_os = "macos")]
    {
        platform_macos::open_permission_settings(&perm_id)?;
    }
    #[cfg(not(target_os = "macos"))]
    {
        let _ = perm_id;
    }
    Ok(state.build_snapshot())
}

#[tauri::command]
pub async fn get_applications(state: State<'_, SharedState>) -> Result<Vec<Value>, String> {
    state.ensure_host_supported()?;
    state.host.get_applications().await
}

#[tauri::command]
pub async fn save_application(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    input: Option<Value>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let payload = input.ok_or_else(|| "串流应用设置无效。".to_owned())?;
    state.host.save_application(payload).await?;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn delete_application(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    input: Option<Value>,
) -> Result<AppState, String> {
    state.ensure_host_supported()?;
    let payload = input.ok_or_else(|| "串流应用标识无效。".to_owned())?;
    state.host.delete_application(payload).await?;
    let snapshot = state.build_snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub fn open_logs(state: State<'_, SharedState>) -> Result<bool, String> {
    let dir = lock_state(&state)?.diagnostics.logs_directory().to_path_buf();
    std::fs::create_dir_all(&dir).map_err(|e| format!("Failed to create logs directory: {e}"))?;
    #[cfg(target_os = "macos")]
    {
        return platform_macos::open_path(&dir);
    }
    #[cfg(target_os = "windows")]
    {
        return crate::platform_windows::open_path(&dir);
    }
    #[cfg(target_os = "linux")]
    {
        return crate::platform_linux::open_path(&dir);
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows", target_os = "linux")))]
    {
        Ok(false)
    }
}

#[tauri::command]
pub async fn get_logs(state: State<'_, SharedState>, options: Option<Value>) -> Result<Value, String> {
    let source = options
        .as_ref()
        .and_then(|o| o.get("source"))
        .and_then(Value::as_str);
    let max_lines = options
        .as_ref()
        .and_then(|o| o.get("maxLines"))
        .and_then(Value::as_u64)
        .map(|n| n as usize);
    let mut snapshot = lock_state(&state)?.diagnostics.read_logs(source, max_lines);
    let maybe_client = state.service_client.lock().await.clone();
    if let Some(client) = maybe_client {
        let limit = max_lines.unwrap_or(200).clamp(1, 500);
        let svc_sources: &[(&str, &str)] = match source {
            Some("sunshine") => &[("sunshine", "sunshine"), ("engine-console", "sunshine")],
            Some("tsnet") => &[("tsnet", "tsnet")],
            Some("easytier") => &[("easytier", "easytier")],
            Some("service") => &[("service", "desktop")],
            Some("all") | None => &[
                ("service", "desktop"),
                ("tsnet", "tsnet"),
                ("easytier", "easytier"),
                ("sunshine", "sunshine"),
                ("engine-console", "sunshine"),
            ],
            _ => &[],
        };
        for &(svc_key, target_source) in svc_sources {
            if let Ok(lines) = client.logs_tail(svc_key, limit).await {
                for text in lines {
                    snapshot.entries.push(crate::diagnostics_log::LogEntry {
                        source: target_source.to_owned(),
                        text,
                    });
                }
            }
        }
        if snapshot.entries.len() > limit {
            let drop_count = snapshot.entries.len() - limit;
            snapshot.entries.drain(0..drop_count);
        }
    }
    serde_json::to_value(snapshot).map_err(|e| e.to_string())
}

#[tauri::command]
pub async fn export_logs(state: State<'_, SharedState>) -> Result<Value, String> {
    let live_snapshot = state.build_snapshot();
    let (language, diag, packaged) = {
        let guard = lock_state(&state)?;
        (
            guard.preferences.language.clone(),
            Arc::clone(&guard.diagnostics),
            guard.installed,
        )
    };
    let snapshot_val = serde_json::to_value(&live_snapshot).unwrap_or_else(|_| json!({}));
    let stamp = Utc::now().format("%Y-%m-%d_%H-%M-%S").to_string();
    let default_name = format!("SideLantern-diagnostics-{stamp}.txt");
    let chosen = rfd::FileDialog::new()
        .set_title(i18n::translate(&language, "logsExportTitle"))
        .set_file_name(&default_name)
        .add_filter("Diagnostic Report", &["txt"])
        .save_file();
    let Some(target_file) = chosen else {
        return Ok(json!({ "canceled": true }));
    };
    let summary = build_diagnostics_summary(
        &snapshot_val,
        &json!({
            "appVersion": env!("CARGO_PKG_VERSION"),
            "platform": node_platform_name(),
            "arch": std::env::consts::ARCH,
            "packaged": packaged,
        }),
    );
    let written = diag.export_diagnostic_bundle(&target_file, &summary, 400)?;
    let maybe_client = state.service_client.lock().await.clone();
    if let Some(client) = maybe_client {
        let mut extra = String::new();
        for key in ["service", "tsnet", "easytier", "sunshine", "engine-console"] {
            if let Ok(lines) = client.logs_tail(key, 200).await {
                if !lines.is_empty() {
                    extra.push_str(&format!("\n===== Service log: {key} =====\n"));
                    for line in lines {
                        extra.push_str(&line);
                        extra.push('\n');
                    }
                }
            }
        }
        if !extra.is_empty() {
            if let Ok(mut file) = std::fs::OpenOptions::new().append(true).open(&target_file) {
                use std::io::Write;
                let _ = file.write_all(extra.as_bytes());
            }
        }
    }
    diag.append(
        "desktop",
        &format!("exported diagnostic bundle ({} bytes)", written.bytes),
    );
    Ok(json!({
        "canceled": false,
        "filePath": written.file_path,
        "bytes": written.bytes,
    }))
}

#[tauri::command]
pub fn pick_cover_image(
    state: State<'_, SharedState>,
    current: Option<String>,
) -> Result<Option<String>, String> {
    let covers_dir = lock_state(&state)?.data_dir.join("covers");
    let mut dialog = rfd::FileDialog::new()
        .set_title("选择封面图片")
        .add_filter("PNG 图片", &["png"])
        .add_filter("其他图片（自动转换为 PNG）", &["jpg", "jpeg", "bmp", "gif"]);
    if let Some(prev) = current.as_deref() {
        let prev_path = Path::new(prev);
        if prev_path.is_absolute() && prev_path.exists() {
            if let Some(parent) = prev_path.parent() {
                dialog = dialog.set_directory(parent);
            }
        }
    }
    let Some(picked) = dialog.pick_file() else {
        return Ok(None);
    };
    let resolved = ensure_png_cover(
        &picked,
        &covers_dir,
        MAX_SOURCE_BYTES,
        MAX_COVER_EDGE_PX,
        MAX_DIRECT_PNG_BYTES,
    )?;
    Ok(Some(resolved.display().to_string()))
}

#[tauri::command]
pub fn update_get_state(state: State<'_, SharedState>) -> Result<UpdateState, String> {
    Ok(state.updater.get_state())
}

#[tauri::command]
pub async fn update_check(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<UpdateState, String> {
    let active = state.is_any_stream_active().await;
    let st = state.updater.check_for_updates(true, active).await;
    let _ = app.emit(EVENT_UPDATE_STATE, &st);
    Ok(st)
}

#[tauri::command]
pub async fn update_download(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<UpdateState, String> {
    let updater = Arc::clone(&state.updater);
    let app_clone = app.clone();
    tauri::async_runtime::spawn(async move {
        let st = updater.start_download().await;
        let _ = app_clone.emit(EVENT_UPDATE_STATE, &st);
    });
    Ok(state.updater.get_state())
}

#[tauri::command]
pub async fn update_cancel(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<UpdateState, String> {
    let st = state.updater.cancel_download().await;
    let _ = app.emit(EVENT_UPDATE_STATE, &st);
    Ok(st)
}

#[tauri::command]
pub fn update_ignore(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    version: Option<String>,
) -> Result<UpdateState, String> {
    let st = state.updater.ignore_version(version.as_deref());
    let _ = app.emit(EVENT_UPDATE_STATE, &st);
    Ok(st)
}

#[tauri::command]
pub fn update_dismiss_banner(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<UpdateState, String> {
    let st = state.updater.dismiss_banner();
    let _ = app.emit(EVENT_UPDATE_STATE, &st);
    Ok(st)
}

#[tauri::command]
pub async fn update_install(
    #[cfg_attr(not(target_os = "windows"), allow(unused_variables))] app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<UpdateActionResult, String> {
    let active = state.is_any_stream_active().await;
    let (installer_path, _) = match state.updater.prepare_install(active) {
        Ok(pair) => pair,
        Err(st) => {
            let reason = if st.stream_active {
                "stream_active"
            } else if !st.packaged {
                "dev_mode"
            } else if st
                .error
                .as_ref()
                .is_some_and(|e| e.code == "install_failed")
            {
                "missing_file"
            } else {
                "not_ready"
            };
            return Ok(UpdateActionResult {
                ok: false,
                action: None,
                reason: Some(reason.to_owned()),
                state: st,
            });
        }
    };

    #[cfg(target_os = "macos")]
    {
        platform_macos::open_path(&installer_path)?;
        let st = state.updater.mark_dmg_opened();
        return Ok(UpdateActionResult {
            ok: true,
            action: Some("mounted_dmg".to_owned()),
            reason: None,
            state: st,
        });
    }
    #[cfg(target_os = "windows")]
    {
        crate::platform_windows::open_path(&installer_path)?;
        let st = state.updater.mark_installing();
        crate::tray::request_app_quit(app, "updater", false);
        return Ok(UpdateActionResult {
            ok: true,
            action: Some("launched_installer".to_owned()),
            reason: None,
            state: st,
        });
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        let _ = (app, installer_path);
        Ok(UpdateActionResult {
            ok: false,
            action: None,
            reason: Some("unsupported".to_owned()),
            state: state.updater.get_state(),
        })
    }
}

#[tauri::command]
pub async fn update_quit_for_install(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<UpdateActionResult, String> {
    if state.is_any_stream_active().await {
        let st = state.updater.set_stream_active(true);
        return Ok(UpdateActionResult {
            ok: false,
            action: None,
            reason: Some("stream_active".to_owned()),
            state: st,
        });
    }
    let st = state.updater.set_stream_active(false);
    crate::tray::request_app_quit(app, "updater", false);
    Ok(UpdateActionResult {
        ok: true,
        action: Some("quitting".to_owned()),
        reason: None,
        state: st,
    })
}

#[tauri::command]
pub fn update_open_download_page(state: State<'_, SharedState>) -> Result<bool, String> {
    state.updater.open_download_page()
}

#[tauri::command]
pub fn pairing_get_state(state: State<'_, SharedState>) -> Result<PairingPopupState, String> {
    Ok(lock_state(&state)?.pairing_snapshot())
}

#[tauri::command]
pub async fn pairing_approve_pairing(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<PairingPopupState, String> {
    state.ensure_host_supported()?;
    let payload = value.ok_or_else(|| "需要选择有效的配对请求。".to_owned())?;
    if let Ok(mut g) = state.pairing_popup_guard.lock() {
        g.begin_approve();
    }
    let result = state.host.approve_pairing(payload).await;
    match result {
        Ok(host_state) => {
            let queue_empty = host_state.pairings.is_empty();
            let popup_snap = {
                let mut guard = lock_state(&state)?;
                guard.host_state = host_state;
                guard.pairing_snapshot()
            };
            let should_close = state
                .pairing_popup_guard
                .lock()
                .map(|mut g| g.finish_approve_success(queue_empty, current_timestamp_ms()))
                .unwrap_or(queue_empty);
            let main_snap = state.build_snapshot();
            emit_state(&app, &main_snap);
            let _ = app.emit(EVENT_PAIRING_STATE, &popup_snap);
            if should_close && is_pairing_popup_open(&app) {
                close_pairing_popup_with_guard(&app, &state.pairing_popup_guard, false);
            }
            Ok(popup_snap)
        }
        Err(err) => {
            let queue_empty = state.host.get_state().await.pairings.is_empty();
            let should_close = state
                .pairing_popup_guard
                .lock()
                .map(|mut g| g.finish_approve_error(queue_empty, current_timestamp_ms()))
                .unwrap_or(false);
            if should_close && is_pairing_popup_open(&app) {
                close_pairing_popup_with_guard(&app, &state.pairing_popup_guard, false);
            }
            Err(err)
        }
    }
}

#[tauri::command]
pub async fn pairing_cancel_pairing(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    id: Option<String>,
) -> Result<PairingPopupState, String> {
    state.ensure_host_supported()?;
    let pairing_id = id.ok_or_else(|| "需要选择有效的配对请求。".to_owned())?;
    let host_state = state.host.cancel_pairing(pairing_id).await?;
    let popup_snap = {
        let mut guard = lock_state(&state)?;
        guard.host_state = host_state;
        guard.pairing_snapshot()
    };
    let main_snap = state.build_snapshot();
    emit_state(&app, &main_snap);
    let _ = app.emit(EVENT_PAIRING_STATE, &popup_snap);
    Ok(popup_snap)
}

#[tauri::command]
pub fn pairing_dismiss(app: tauri::AppHandle, state: State<'_, SharedState>) -> Result<Value, String> {
    if let Ok(mut g) = state.pairing_popup_guard.lock() {
        g.force_dismiss();
    }
    if let Ok(mut g) = state.inner.lock() {
        g.focus_pairing_id = None;
    }
    close_pairing_popup_with_guard(&app, &state.pairing_popup_guard, true);
    Ok(json!({ "dismissed": true }))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::preferences::PermissionGuide;
    use std::collections::BTreeSet;
    use std::time::{SystemTime, UNIX_EPOCH};

    fn temp_runtime(label: &str) -> (PathBuf, RuntimeState) {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-cmd-test-{label}-{nanos}"));
        std::fs::create_dir_all(&dir).unwrap();
        let rt = RuntimeState::new(dir.clone(), "zh-CN", false);
        (dir, rt)
    }

    #[test]
    fn command_registry_matches_live_66_endpoint_contract() {
        let main_unique: BTreeSet<&str> = MAIN_COMMAND_NAMES.iter().copied().collect();
        let pairing_unique: BTreeSet<&str> = PAIRING_COMMAND_NAMES.iter().copied().collect();
        assert_eq!(main_unique.len(), 64, "expected 64 unique main window commands");
        assert_eq!(pairing_unique.len(), 4, "expected 4 unique pairing popup commands");
        assert!(
            main_unique.is_disjoint(&pairing_unique),
            "main and pairing command names must not collide"
        );
        assert!(main_unique.contains("set_remote_only_mode"));
        assert!(main_unique.contains("set_launch_at_login"));
        assert!(main_unique.contains("set_prevent_sleep"));
        assert!(main_unique.contains("get_gamepad_driver_status"));
        assert!(main_unique.contains("apply_gamepad_driver"));
        assert!(main_unique.contains("apply_gamepad_mode"));
        assert!(main_unique.contains("restart_virtual_display"));
        assert_eq!(main_unique.len() + 3, 67);
        assert_eq!(pairing_unique.len() + 1, 5);
    }

    #[test]
    fn preferences_patch_persists_permission_guide_and_normalizes_language() {
        let (dir, mut runtime) = temp_runtime("prefs");
        let updated = runtime
            .apply_preferences_patch(PreferencesPatch {
                theme: Some("dark".to_owned()),
                language: Some("fr-FR".to_owned()),
                launch_at_login: Some(true),
                permission_guide: Some(PermissionGuide {
                    step: 4,
                    complete: true,
                }),
                pairing_popup_enabled: Some(false),
                remote_only_mode: Some(true),
                ..Default::default()
            })
            .unwrap();
        assert_eq!(updated.preferences.theme, "dark");
        assert_eq!(updated.preferences.language, "en");
        assert_eq!(
            updated.preferences.permission_guide,
            Some(PermissionGuide {
                step: 4,
                complete: true
            })
        );
        assert!(updated.preferences.launch_at_login);
        assert!(!updated.preferences.pairing_popup_enabled);
        assert!(updated.remote_only_mode);

        let err = runtime.apply_preferences_patch(PreferencesPatch {
            theme: Some("invalid-theme".to_owned()),
            ..Default::default()
        });
        assert!(err.is_err());
        assert_eq!(runtime.preferences.theme, "dark");

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn copy_text_validates_utf16_bounds() {
        let (dir, mut runtime) = temp_runtime("clip");
        assert!(runtime.copy_text_in_memory(String::new()).is_err());
        // 300_000 4-byte emoji = 600_000 UTF-16 code units (> 512 KiB JS string length limit).
        let huge = "😀".repeat(300_000);
        assert!(runtime.copy_text_in_memory(huge).is_err());
        assert!(runtime.copy_text_in_memory("hello".to_owned()).unwrap());
        assert_eq!(runtime.last_copied_text.as_deref(), Some("hello"));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn shared_state_exports_diagnostics_with_live_overlay_peers_and_updater_supported() {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-shared-diag-{nanos}"));
        std::fs::create_dir_all(&dir).unwrap();
        let shared = SharedState::new(dir.clone(), "en", false);
        shared.network_router.tailscale.set_enabled_for_test(true);
        shared.network_router.tailscale.handle_event_line(
            r#"{"type":"status","phase":"running","ip":"100.64.0.5"}"#,
        );
        shared.network_router.tailscale.handle_event_line(
            r#"{"type":"peers","peers":[{"id":"p1","hostname":"host-sl-server","ip":"100.64.0.9","os":"macos","online":true,"sideLanternHost":true,"basePort":47989,"connectionMode":"direct"}]}"#,
        );
        let snap = shared.build_snapshot();
        assert_eq!(snap.remote_access["peers"].as_array().unwrap().len(), 1);
        assert_eq!(snap.remote_devices.len(), 1);
        if cfg!(all(target_os = "macos", target_arch = "aarch64"))
            || cfg!(all(target_os = "windows", target_arch = "x86_64"))
        {
            assert!(snap.update.supported);
        }
        let summary = build_diagnostics_summary(
            &serde_json::to_value(&snap).unwrap(),
            &json!({ "appVersion": "0.0.5-rc.9", "platform": "darwin", "arch": "arm64", "packaged": false }),
        );
        assert_eq!(summary["tailscalePeerCount"].as_u64(), Some(1));
        assert_eq!(summary["tailscalePeers"].as_array().unwrap().len(), 1);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[tokio::test]
    async fn apply_resource_dir_wires_bundled_helpers_and_player() {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-resdir-test-{nanos}"));
        let res_dir = dir.join("Resources");
        let engine_dir = if cfg!(target_os = "macos") {
            res_dir.join("engine").join("MacOS")
        } else {
            res_dir.join("engine")
        };
        let player_dir = res_dir.join("player");
        std::fs::create_dir_all(&engine_dir).unwrap();
        std::fs::create_dir_all(&player_dir).unwrap();
        let ts_name = if cfg!(target_os = "windows") {
            "side-lantern-tsnet.exe"
        } else {
            "side-lantern-tsnet"
        };
        let et_name = if cfg!(target_os = "windows") {
            "side-lantern-easytier.exe"
        } else {
            "side-lantern-easytier"
        };
        let pl_name = if cfg!(target_os = "windows") {
            "sidelantern-player.exe"
        } else {
            "sidelantern-player"
        };
        let sun_name = if cfg!(target_os = "windows") {
            "sunshine.exe"
        } else {
            "Sunshine"
        };
        std::fs::write(engine_dir.join(ts_name), b"ts").unwrap();
        std::fs::write(engine_dir.join(et_name), b"et").unwrap();
        std::fs::write(engine_dir.join(sun_name), b"sun").unwrap();
        std::fs::write(player_dir.join(pl_name), b"pl").unwrap();

        let shared = SharedState::new(dir.clone(), "en", true);
        shared.apply_resource_dir(Some(res_dir.clone()));
        tokio::time::sleep(std::time::Duration::from_millis(30)).await;

        assert_eq!(shared.resource_dir.lock().unwrap().as_deref(), Some(res_dir.as_path()));
        assert_eq!(
            resolve_sunshine_binary(Some(&res_dir)),
            Some(engine_dir.join(sun_name))
        );
        assert!(shared.network_router.tailscale.get_state().available);
        assert!(shared.network_router.easytier.get_state().available);
        assert!(shared.player.get_state().await.available);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn resource_roots_include_windows_resources_subdir_first() {
        let base = Path::new("/install/SideLantern");
        let win_roots = resource_roots_for_platform(base, true);
        assert_eq!(win_roots, vec![base.join("resources"), base.to_path_buf()]);
        let mac_roots = resource_roots_for_platform(base, false);
        assert_eq!(mac_roots, vec![base.to_path_buf()]);
    }

    #[test]
    fn detects_packaged_mode_and_defaults_to_47989_when_installed() {
        let mac_exe = Path::new("/Applications/SideLantern.app/Contents/MacOS/SideLantern");
        assert!(detect_is_packaged_at(mac_exe, true, "darwin"));
        assert!(!detect_is_packaged_at(mac_exe, false, "darwin"));
        assert!(!detect_is_packaged_at(
            Path::new("/repo/desktop/src-tauri/target/release/side-lantern"),
            true,
            "darwin"
        ));

        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let win_dir = std::env::temp_dir().join(format!("sl-win-pkg-test-{nanos}"));
        let win_res = win_dir.join("resources");
        std::fs::create_dir_all(win_res.join("engine")).unwrap();
        let win_exe = win_dir.join("SideLantern.exe");
        std::fs::write(&win_exe, b"pe").unwrap();
        assert!(!detect_is_packaged_at(&win_exe, true, "win32"));
        std::fs::write(win_res.join("engine").join("sunshine.exe"), b"sun").unwrap();
        assert!(detect_is_packaged_at(&win_exe, true, "win32"));
        assert!(!detect_is_packaged_at(&win_exe, false, "win32"));
        assert!(!detect_is_packaged_at(&win_exe, true, "linux"));

        let installed_state = RuntimeState::new(win_dir.join("data-inst"), "en", true);
        assert!(installed_state.installed);
        assert_eq!(installed_state.host_port, 47989);
        assert_eq!(installed_state.snapshot().management_port, 47990);

        let dev_state = RuntimeState::new(win_dir.join("data-dev"), "en", false);
        assert!(!dev_state.installed);
        assert_eq!(dev_state.host_port, 48989);
        let _ = std::fs::remove_dir_all(&win_dir);
    }

    #[test]
    fn resolves_probe_binary_and_formats_virtual_display_per_platform() {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let base = std::env::temp_dir().join(format!("sl-probe-test-{nanos}"));
        let nested = base.join("resources");
        std::fs::create_dir_all(&nested).unwrap();
        let root_probe = base.join("ProbeVirtualDisplay.exe");
        let nested_probe = nested.join("ProbeVirtualDisplay.exe");
        std::fs::write(&root_probe, b"root").unwrap();
        assert_eq!(resolve_probe_binary(Some(&base)), Some(root_probe.clone()));
        std::fs::write(&nested_probe, b"nested").unwrap();
        assert_eq!(resolve_probe_binary(Some(&base)), Some(nested_probe));

        let probe = ProbeResult {
            detected: true,
            driver: None,
            outputs: vec![crate::virtual_display::ProbeOutput {
                windows_name: r"\\.\DISPLAY2".to_owned(),
                mode: Some(crate::virtual_display::DisplayMode {
                    width: 1920,
                    height: 1080,
                    refresh_rate: 60,
                }),
                modes: vec![crate::virtual_display::DisplayMode {
                    width: 1920,
                    height: 1080,
                    refresh_rate: 60,
                }],
            }],
            ..Default::default()
        };
        let win_probe_status = format_virtual_display_status("win32", None, Some(&probe));
        assert_eq!(win_probe_status["detected"], true);
        assert_eq!(win_probe_status["enabled"], true);
        assert_eq!(win_probe_status["controllable"], false);
        assert_eq!(win_probe_status["outputs"][0]["windowsName"], r"\\.\DISPLAY2");

        let win_absent = format_virtual_display_status("win32", None, None);
        assert_eq!(win_absent["available"], false);
        assert_eq!(win_absent["detected"], false);

        let mac_default = format_virtual_display_status("darwin", None, None);
        assert_eq!(mac_default["available"], false);
        assert!(mac_default["reason"].as_str().unwrap_or("").contains("macOS"));
        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn default_host_opener_prepares_profile_rotates_secret_and_errors_when_missing() {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-opener-test-{nanos}"));
        let data_dir = dir.join("data");
        std::fs::create_dir_all(&data_dir).unwrap();
        let shared = SharedState::new(data_dir.clone(), "en", true);

        let opener = DefaultHostOpener {
            inner: Arc::clone(&shared.inner),
            resource_dir: Arc::clone(&shared.resource_dir),
            storage: Arc::new(crate::profile::MacLocalSecretStorage),
            diagnostics: Arc::new(DiagnosticsLog::new(&data_dir, DEFAULT_MAX_LOG_BYTES)),
            service_client: Arc::clone(&shared.service_client),
        };

        // Missing source directory fails cleanly without panicking.
        let err = opener.open().await.err().unwrap();
        assert!(!err.message.is_empty());

        // Set up a valid staged engine layout and legacy undecryptable secret + preserved files.
        let res_dir = dir.join("Resources");
        let engine_dir = res_dir.join("engine");
        if cfg!(target_os = "windows") {
            std::fs::create_dir_all(engine_dir.join("assets")).unwrap();
            std::fs::write(engine_dir.join("sunshine.exe"), b"stub").unwrap();
            std::fs::write(engine_dir.join("assets").join("apps.json"), b"{\"apps\":[]}").unwrap();
        } else {
            std::fs::create_dir_all(engine_dir.join("MacOS")).unwrap();
            std::fs::create_dir_all(engine_dir.join("Resources").join("assets")).unwrap();
            std::fs::write(engine_dir.join("MacOS").join("Sunshine"), b"stub").unwrap();
            std::fs::write(
                engine_dir.join("Resources").join("assets").join("apps.json"),
                b"{\"apps\":[]}",
            )
            .unwrap();
        }
        *shared.resource_dir.lock().unwrap() = Some(res_dir.clone());
        let host_cfg = data_dir.join("host").join("config");
        std::fs::create_dir_all(&host_cfg).unwrap();
        std::fs::write(host_cfg.join("apps.json"), b"{\"apps\":[{\"name\":\"Keep\"}]}").unwrap();
        std::fs::write(host_cfg.join("sunshine_state.json"), b"{\"root\":{\"uniqueid\":\"abc\"}}").unwrap();
        let secret_name = if cfg!(target_os = "windows") {
            "management.dpapi"
        } else {
            "management.secret"
        };
        std::fs::write(data_dir.join("host").join(secret_name), b"legacy-oscrypt-blob").unwrap();

        let (profile, port, installed) = opener
            .prepare_launch_profile(node_platform_name())
            .unwrap();
        assert!(installed);
        assert_eq!(port, 47989);
        assert!(profile.credentials.is_file());
        let preserved_apps = std::fs::read_to_string(host_cfg.join("apps.json")).unwrap();
        assert!(preserved_apps.contains("Keep"));
        let preserved_state =
            std::fs::read_to_string(host_cfg.join("sunshine_state.json")).unwrap();
        assert!(preserved_state.contains("abc"));
        let rotated_secret = std::fs::read(data_dir.join("host").join(secret_name)).unwrap();
        assert_ne!(rotated_secret, b"legacy-oscrypt-blob");
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn spawn_blocking_safe_runs_outside_tokio_runtime() {
        assert!(tokio::runtime::Handle::try_current().is_err());
        let (tx, rx) = std::sync::mpsc::channel();
        spawn_blocking_safe(move || {
            tx.send(42u32).unwrap();
        });
        assert_eq!(rx.recv_timeout(std::time::Duration::from_secs(5)).unwrap(), 42);
    }

    #[test]
    fn spawn_async_safe_runs_outside_tokio_runtime() {
        assert!(tokio::runtime::Handle::try_current().is_err());
        let (tx, rx) = std::sync::mpsc::channel();
        spawn_async_safe(async move {
            tx.send(99u32).unwrap();
        });
        assert_eq!(rx.recv_timeout(std::time::Duration::from_secs(5)).unwrap(), 99);
    }

    #[cfg(not(target_os = "linux"))]
    struct StubStartupSession {
        stopped: Arc<std::sync::atomic::AtomicBool>,
        remote_access_calls: Arc<std::sync::atomic::AtomicUsize>,
    }

    #[cfg(not(target_os = "linux"))]
    impl HostSession for StubStartupSession {
        fn initial_settings(&self) -> Value {
            json!({})
        }
        fn initial_output_id(&self) -> String {
            String::new()
        }
        fn get_devices(
            &self,
        ) -> crate::host_controller::BoxFuture<'_, Result<Vec<Value>, String>> {
            Box::pin(async { Ok(vec![]) })
        }
        fn get_pairings(
            &self,
        ) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
            Box::pin(async { Ok(Some(vec![])) })
        }
        fn get_sessions(
            &self,
        ) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
            Box::pin(async { Ok(Some(vec![])) })
        }
        fn get_permissions(
            &self,
        ) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
            Box::pin(async { Ok(Some(vec![])) })
        }
        fn get_displays(
            &self,
        ) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
            Box::pin(async { Ok(Some(vec![])) })
        }
        fn get_virtual_display(
            &self,
        ) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
            Box::pin(async { Ok(None) })
        }
        fn set_virtual_display(
            &self,
            _payload: Value,
        ) -> crate::host_controller::BoxFuture<'_, Result<Value, String>> {
            Box::pin(async { Ok(json!({})) })
        }
        fn get_virtual_mic(
            &self,
        ) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
            Box::pin(async { Ok(None) })
        }
        fn install_virtual_mic(
            &self,
        ) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
            Box::pin(async { Ok(None) })
        }
        fn set_remote_access(
            &self,
            _payload: Value,
        ) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
            let calls = Arc::clone(&self.remote_access_calls);
            Box::pin(async move {
                calls.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
                Ok(None)
            })
        }
        fn get_applications(
            &self,
        ) -> crate::host_controller::BoxFuture<'_, Result<Vec<Value>, String>> {
            Box::pin(async { Ok(vec![]) })
        }
        fn save_application(
            &self,
            _input: Value,
        ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
            Box::pin(async { Ok(()) })
        }
        fn delete_application(
            &self,
            _input: Value,
        ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
            Box::pin(async { Ok(()) })
        }
        fn save_settings(
            &self,
            settings: Value,
            _output_id: Option<String>,
        ) -> crate::host_controller::BoxFuture<'_, Result<Value, String>> {
            Box::pin(async move { Ok(settings) })
        }
        fn approve_pairing(
            &self,
            _payload: Value,
        ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
            Box::pin(async { Ok(()) })
        }
        fn cancel_pairing(
            &self,
            _id: String,
        ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
            Box::pin(async { Ok(()) })
        }
        fn unpair(
            &self,
            _id: String,
        ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
            Box::pin(async { Ok(()) })
        }
        fn request_permission(
            &self,
            _id: String,
        ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
            Box::pin(async { Ok(()) })
        }
        fn stop(&self) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
            let stopped = Arc::clone(&self.stopped);
            Box::pin(async move {
                stopped.store(true, std::sync::atomic::Ordering::SeqCst);
                Ok(())
            })
        }
    }

    #[cfg(not(target_os = "linux"))]
    struct StubStartupOpener {
        open_calls: Arc<std::sync::atomic::AtomicUsize>,
        stopped: Arc<std::sync::atomic::AtomicBool>,
        remote_access_calls: Arc<std::sync::atomic::AtomicUsize>,
    }

    #[cfg(not(target_os = "linux"))]
    impl HostOpener for StubStartupOpener {
        fn open(
            &self,
        ) -> crate::host_controller::BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>>
        {
            let open_calls = Arc::clone(&self.open_calls);
            let stopped = Arc::clone(&self.stopped);
            let remote_access_calls = Arc::clone(&self.remote_access_calls);
            Box::pin(async move {
                open_calls.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
                Ok(Arc::new(StubStartupSession {
                    stopped,
                    remote_access_calls,
                }) as Arc<dyn HostSession>)
            })
        }
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn startup_auto_starts_host_only_when_allow_remote_control_is_enabled() {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let base = std::env::temp_dir().join(format!("sl-startup-test-{nanos}"));

        // Case 1: allowRemoteControl = true -> starts host, sets overlay hosting true, inits identity.
        let enabled_dir = base.join("enabled");
        std::fs::create_dir_all(&enabled_dir).unwrap();
        std::fs::write(
            enabled_dir.join("client-state.json"),
            r#"{"allowRemoteControl":true,"migratedFromLegacyHost":true,"hosts":[]}"#,
        )
        .unwrap();
        let opens_on = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let stopped_on = Arc::new(std::sync::atomic::AtomicBool::new(false));
        let sync_on = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let shared_on = SharedState::new_with_opener_for_test(
            enabled_dir.clone(),
            "en",
            true,
            Arc::new(StubStartupOpener {
                open_calls: Arc::clone(&opens_on),
                stopped: Arc::clone(&stopped_on),
                remote_access_calls: Arc::clone(&sync_on),
            }),
        );
        shared_on.run_startup_services().await;
        assert_eq!(opens_on.load(std::sync::atomic::Ordering::SeqCst), 1);
        assert_eq!(shared_on.host.get_state().await.phase, "running");
        assert!(sync_on.load(std::sync::atomic::Ordering::SeqCst) >= 1);
        assert!(shared_on.network_router.tailscale.get_state().hosting_enabled);
        assert!(shared_on.network_router.easytier.get_state().hosting_enabled);
        assert!(enabled_dir.join("client").join("client.pem").is_file());
        let desktop_log = std::fs::read_to_string(enabled_dir.join("logs").join("desktop.log"))
            .unwrap_or_default();
        assert!(desktop_log.contains("allowRemoteControl=true"));

        // Toggling allowRemoteControl off stops the host and disables overlay hosting.
        let after_off = shared_on.set_allow_remote_control_core(false).await.unwrap();
        assert!(!after_off.allow_remote_control);
        assert_eq!(after_off.phase, "stopped");
        assert!(stopped_on.load(std::sync::atomic::Ordering::SeqCst));
        assert!(!shared_on.network_router.tailscale.get_state().hosting_enabled);
        assert!(!shared_on.network_router.easytier.get_state().hosting_enabled);

        // Toggling allowRemoteControl back on starts the host again.
        let after_on = shared_on.set_allow_remote_control_core(true).await.unwrap();
        assert!(after_on.allow_remote_control);
        assert_eq!(after_on.phase, "running");
        assert_eq!(opens_on.load(std::sync::atomic::Ordering::SeqCst), 2);
        assert!(shared_on.network_router.tailscale.get_state().hosting_enabled);

        // Case 2: allowRemoteControl = false -> does NOT start host, sets overlay hosting false.
        let disabled_dir = base.join("disabled");
        std::fs::create_dir_all(&disabled_dir).unwrap();
        std::fs::write(
            disabled_dir.join("client-state.json"),
            r#"{"allowRemoteControl":false,"hosts":[]}"#,
        )
        .unwrap();
        let opens_off = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let stopped_off = Arc::new(std::sync::atomic::AtomicBool::new(false));
        let sync_off = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let shared_off = SharedState::new_with_opener_for_test(
            disabled_dir.clone(),
            "en",
            true,
            Arc::new(StubStartupOpener {
                open_calls: Arc::clone(&opens_off),
                stopped: Arc::clone(&stopped_off),
                remote_access_calls: Arc::clone(&sync_off),
            }),
        );
        shared_off.run_startup_services().await;
        assert_eq!(opens_off.load(std::sync::atomic::Ordering::SeqCst), 0);
        assert_eq!(shared_off.host.get_state().await.phase, "stopped");
        assert!(!shared_off.network_router.tailscale.get_state().hosting_enabled);
        assert!(!shared_off.network_router.easytier.get_state().hosting_enabled);

        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(not(target_os = "linux"))]
    struct PrepareProfileTestOpener {
        opener: Arc<DefaultHostOpener>,
        launch_confs: Arc<Mutex<Vec<String>>>,
        fail_next_start: Arc<std::sync::atomic::AtomicBool>,
    }

    #[cfg(not(target_os = "linux"))]
    impl HostOpener for PrepareProfileTestOpener {
        fn open(
            &self,
        ) -> crate::host_controller::BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>>
        {
            let opener = Arc::clone(&self.opener);
            let launch_confs = Arc::clone(&self.launch_confs);
            let fail_next_start = Arc::clone(&self.fail_next_start);
            Box::pin(async move {
                let (profile, _port, _installed) = opener
                    .prepare_launch_profile(node_platform_name())?;
                let content = std::fs::read_to_string(&profile.config).unwrap_or_default();
                launch_confs.lock().unwrap().push(content);
                if fail_next_start.swap(false, std::sync::atomic::Ordering::SeqCst) {
                    return Err(HostError::message("simulated start failure"));
                }
                Ok(Arc::new(StubStartupSession {
                    stopped: Arc::new(std::sync::atomic::AtomicBool::new(false)),
                    remote_access_calls: Arc::new(std::sync::atomic::AtomicUsize::new(0)),
                }) as Arc<dyn HostSession>)
            })
        }
    }

    #[cfg(not(target_os = "linux"))]
    fn setup_staged_engine(root: &Path) -> PathBuf {
        let res_dir = root.join("Resources");
        let engine_dir = res_dir.join("engine");
        if cfg!(target_os = "windows") {
            std::fs::create_dir_all(engine_dir.join("assets")).unwrap();
            std::fs::write(engine_dir.join("sunshine.exe"), b"stub").unwrap();
            std::fs::write(engine_dir.join("assets").join("apps.json"), b"{\"apps\":[]}").unwrap();
        } else {
            std::fs::create_dir_all(engine_dir.join("MacOS")).unwrap();
            std::fs::create_dir_all(engine_dir.join("Resources").join("assets")).unwrap();
            std::fs::write(engine_dir.join("MacOS").join("Sunshine"), b"stub").unwrap();
            std::fs::write(
                engine_dir.join("Resources").join("assets").join("apps.json"),
                b"{\"apps\":[]}",
            )
            .unwrap();
        }
        res_dir
    }

    #[cfg(not(target_os = "linux"))]
    fn setup_shared_with_prepare_opener(
        base: &Path,
        initial_conf: &str,
    ) -> (
        SharedState,
        PathBuf,
        Arc<Mutex<Vec<String>>>,
        Arc<std::sync::atomic::AtomicBool>,
    ) {
        let data_dir = base.join("data");
        let conf_path = data_dir.join("host").join("config").join("sunshine.conf");
        std::fs::create_dir_all(conf_path.parent().unwrap()).unwrap();
        std::fs::write(&conf_path, initial_conf).unwrap();
        let res_dir = setup_staged_engine(base);
        let launch_confs = Arc::new(Mutex::new(Vec::new()));
        let fail_next_start = Arc::new(std::sync::atomic::AtomicBool::new(false));
        let mut shared = SharedState::new(data_dir.clone(), "en", true);
        *shared.resource_dir.lock().unwrap() = Some(res_dir);
        let default_opener = Arc::new(DefaultHostOpener {
            inner: Arc::clone(&shared.inner),
            resource_dir: Arc::clone(&shared.resource_dir),
            storage: Arc::new(crate::profile::MacLocalSecretStorage),
            diagnostics: Arc::new(DiagnosticsLog::new(&data_dir, DEFAULT_MAX_LOG_BYTES)),
            service_client: Arc::clone(&shared.service_client),
        });
        let test_opener = Arc::new(PrepareProfileTestOpener {
            opener: default_opener,
            launch_confs: Arc::clone(&launch_confs),
            fail_next_start: Arc::clone(&fail_next_start),
        });
        let inner_host = Arc::clone(&shared.inner);
        let diag_host = shared
            .inner
            .lock()
            .map(|g| Arc::clone(&g.diagnostics))
            .unwrap();
        shared.host = Arc::new(HostController::new(
            test_opener,
            Arc::new(move |host_state| {
                if let Ok(mut g) = inner_host.lock() {
                    g.host_state = host_state.clone();
                }
            }),
            Arc::new(move |line| diag_host.append("desktop", line)),
        ));
        (shared, conf_path, launch_confs, fail_next_start)
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn live_remote_only_toggles_do_not_revert_sunshine_conf_during_restart() {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let base = std::env::temp_dir().join(format!("sl-ro-live-{nanos}"));
        let (shared, conf_path, launch_confs, _fail_start) =
            setup_shared_with_prepare_opener(&base, "port = 47989\nlan_discovery = enabled\n");

        // Start running in remoteOnlyMode = false.
        shared.host.start().await.unwrap();
        let initial_launch = launch_confs.lock().unwrap().last().unwrap().clone();
        assert!(!initial_launch.contains("bind_address = 127.0.0.1"));
        assert!(initial_launch.contains("lan_discovery = enabled"));

        // Toggle false -> true while running: launch config MUST stay locked to loopback.
        let on_state = shared.set_remote_only_mode_core(true).await.unwrap();
        assert!(on_state.remote_only_mode);
        let on_launch = launch_confs.lock().unwrap().last().unwrap().clone();
        assert!(on_launch.contains("bind_address = 127.0.0.1"));
        assert!(on_launch.contains("lan_discovery = disabled"));
        let on_disk = std::fs::read_to_string(&conf_path).unwrap();
        assert!(on_disk.contains("bind_address = 127.0.0.1"));
        assert!(on_disk.contains("lan_discovery = disabled"));
        assert!(shared.inner.lock().unwrap().pending_remote_only.is_none());
        let prefs_on = shared.inner.lock().unwrap().preferences_store.load();
        assert!(prefs_on.remote_only_mode);

        // Toggle true -> false while running (FUXI case, no custom bind address):
        // launch config MUST remove loopback bind_address and re-enable lan_discovery.
        let off_state = shared.set_remote_only_mode_core(false).await.unwrap();
        assert!(!off_state.remote_only_mode);
        let off_launch = launch_confs.lock().unwrap().last().unwrap().clone();
        assert!(!off_launch.contains("bind_address = 127.0.0.1"));
        assert!(off_launch.contains("lan_discovery = enabled"));
        let off_disk = std::fs::read_to_string(&conf_path).unwrap();
        assert!(!off_disk.contains("bind_address = 127.0.0.1"));
        assert!(off_disk.contains("lan_discovery = enabled"));
        assert!(shared.inner.lock().unwrap().pending_remote_only.is_none());
        let prefs_off = shared.inner.lock().unwrap().preferences_store.load();
        assert!(!prefs_off.remote_only_mode);

        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn live_remote_only_toggle_restores_custom_bind_address_and_clears_saved_value() {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let base = std::env::temp_dir().join(format!("sl-ro-custom-{nanos}"));
        let (shared, conf_path, launch_confs, _fail_start) = setup_shared_with_prepare_opener(
            &base,
            "port = 47989\nbind_address = 192.168.1.9\nlan_discovery = enabled\n",
        );

        shared.host.start().await.unwrap();

        let on_state = shared.set_remote_only_mode_core(true).await.unwrap();
        assert!(on_state.remote_only_mode);
        assert_eq!(
            on_state.preferences.remote_only_previous_bind_address.as_deref(),
            Some("192.168.1.9")
        );
        let on_launch = launch_confs.lock().unwrap().last().unwrap().clone();
        assert!(on_launch.contains("bind_address = 127.0.0.1"));
        assert!(on_launch.contains("lan_discovery = disabled"));

        let off_state = shared.set_remote_only_mode_core(false).await.unwrap();
        assert!(!off_state.remote_only_mode);
        assert!(off_state.preferences.remote_only_previous_bind_address.is_none());
        let off_launch = launch_confs.lock().unwrap().last().unwrap().clone();
        assert!(off_launch.contains("bind_address = 192.168.1.9"));
        assert!(!off_launch.contains("bind_address = 127.0.0.1"));
        assert!(off_launch.contains("lan_discovery = enabled"));
        let off_disk = std::fs::read_to_string(&conf_path).unwrap();
        assert!(off_disk.contains("bind_address = 192.168.1.9"));
        assert!(off_disk.contains("lan_discovery = enabled"));
        assert!(shared.inner.lock().unwrap().pending_remote_only.is_none());

        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn live_remote_only_toggle_rolls_back_config_and_prefs_on_start_failure() {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let base = std::env::temp_dir().join(format!("sl-ro-start-fail-{nanos}"));
        let (shared, conf_path, launch_confs, fail_next_start) = setup_shared_with_prepare_opener(
            &base,
            "port = 47989\nbind_address = 192.168.1.9\nlan_discovery = enabled\n",
        );

        shared.host.start().await.unwrap();
        launch_confs.lock().unwrap().clear();

        // Fail the toggle's first start_host(); rollback must restore custom bind and restart.
        fail_next_start.store(true, std::sync::atomic::Ordering::SeqCst);
        let err = shared.set_remote_only_mode_core(true).await.unwrap_err();
        assert!(err.contains("simulated start failure"));

        let launches = launch_confs.lock().unwrap().clone();
        assert_eq!(launches.len(), 2);
        // Attempt launched with target mode (loopback + disabled).
        assert!(launches[0].contains("bind_address = 127.0.0.1"));
        assert!(launches[0].contains("lan_discovery = disabled"));
        // Rollback launched with restored previous mode (custom bind + enabled).
        assert!(launches[1].contains("bind_address = 192.168.1.9"));
        assert!(launches[1].contains("lan_discovery = enabled"));

        let disk_conf = std::fs::read_to_string(&conf_path).unwrap();
        assert!(disk_conf.contains("bind_address = 192.168.1.9"));
        assert!(disk_conf.contains("lan_discovery = enabled"));
        {
            let g = shared.inner.lock().unwrap();
            assert!(!resolve_remote_only_mode(Some(&g.preferences)));
            assert!(g.preferences.remote_only_previous_bind_address.is_none());
            assert!(g.pending_remote_only.is_none());
            assert!(!g.preferences_store.load().remote_only_mode);
        }
        assert_eq!(shared.host.get_state().await.phase, "running");

        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn live_remote_only_toggle_rolls_back_config_and_prefs_on_persist_failure() {
        struct FailingPersistHooks(AppRemoteOnlyHooks);

        impl RemoteOnlyHooks for FailingPersistHooks {
            fn host_phase(&self) -> String {
                self.0.host_phase()
            }
            fn is_player_active(&self) -> bool {
                self.0.is_player_active()
            }
            fn will_restart_easytier(&self, enabled: bool) -> bool {
                self.0.will_restart_easytier(enabled)
            }
            async fn refresh_active_session_count(&self) -> Result<usize, String> {
                self.0.refresh_active_session_count().await
            }
            async fn sync_config_mode(
                &self,
                enabled: bool,
                restore_bind_address: &str,
            ) -> Result<SyncRemoteOnlyResult, String> {
                self.0.sync_config_mode(enabled, restore_bind_address).await
            }
            fn set_pending_mode(&self, enabled: bool, restore_bind_address: &str) {
                self.0.set_pending_mode(enabled, restore_bind_address);
            }
            fn clear_pending_mode(&self) {
                self.0.clear_pending_mode();
            }
            async fn stop_host(&self) -> Result<(), String> {
                self.0.stop_host().await
            }
            async fn start_host(&self) -> Result<(), String> {
                self.0.start_host().await
            }
            async fn update_easytier_disable_upnp(&self, enabled: bool) -> Result<(), String> {
                self.0.update_easytier_disable_upnp(enabled).await
            }
            async fn sync_remote_access(&self) -> Result<(), String> {
                self.0.sync_remote_access().await
            }
            async fn refresh_display(&self, force: bool) -> Result<(), String> {
                self.0.refresh_display(force).await
            }
            async fn persist_mode(&self, _enabled: bool, _prev: &str) -> Result<(), String> {
                Err("simulated persist failure".to_owned())
            }
            fn translate(&self, key: &str) -> String {
                self.0.translate(key)
            }
        }

        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let base = std::env::temp_dir().join(format!("sl-ro-persist-fail-{nanos}"));
        let (shared, conf_path, launch_confs, _fail_start) = setup_shared_with_prepare_opener(
            &base,
            "port = 47989\nbind_address = 127.0.0.1\nlan_discovery = disabled\n",
        );
        shared
            .inner
            .lock()
            .unwrap()
            .apply_preferences_patch(PreferencesPatch {
                remote_only_mode: Some(true),
                remote_only_previous_bind_address: Some("10.0.0.8".to_owned()),
                ..Default::default()
            })
            .unwrap();

        shared.host.start().await.unwrap();
        launch_confs.lock().unwrap().clear();

        let pending_token = shared.inner.lock().unwrap().next_pending_remote_only_token();
        let hooks = FailingPersistHooks(AppRemoteOnlyHooks {
            inner: Arc::clone(&shared.inner),
            host: Arc::clone(&shared.host),
            network_router: Arc::clone(&shared.network_router),
            resource_dir: Arc::clone(&shared.resource_dir),
            display_refresh_lock: Arc::clone(&shared.display_refresh_lock),
            service_client: Arc::clone(&shared.service_client),
            conf_path: conf_path.clone(),
            initial_phase: "running".to_owned(),
            player_active: false,
            language: "en".to_owned(),
            pending_token,
        });
        let err = apply_remote_only_mode_change(&hooks, false, true, "10.0.0.8")
            .await
            .unwrap_err();
        assert_eq!(err, "simulated persist failure");
        drop(hooks);

        let launches = launch_confs.lock().unwrap().clone();
        assert_eq!(launches.len(), 2);
        // Attempt launched with target mode (custom bind restored + enabled).
        assert!(launches[0].contains("bind_address = 10.0.0.8"));
        assert!(launches[0].contains("lan_discovery = enabled"));
        // Rollback launched with previous mode (loopback + disabled).
        assert!(launches[1].contains("bind_address = 127.0.0.1"));
        assert!(launches[1].contains("lan_discovery = disabled"));

        let disk_conf = std::fs::read_to_string(&conf_path).unwrap();
        assert!(disk_conf.contains("bind_address = 127.0.0.1"));
        assert!(disk_conf.contains("lan_discovery = disabled"));
        let g = shared.inner.lock().unwrap();
        assert!(resolve_remote_only_mode(Some(&g.preferences)));
        assert_eq!(
            g.preferences.remote_only_previous_bind_address.as_deref(),
            Some("10.0.0.8")
        );
        assert!(g.pending_remote_only.is_none());
        let persisted = g.preferences_store.load();
        assert!(persisted.remote_only_mode);
        assert_eq!(
            persisted.remote_only_previous_bind_address.as_deref(),
            Some("10.0.0.8")
        );

        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn normal_startup_self_heals_stale_loopback_sunshine_conf_when_remote_only_is_false() {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let base = std::env::temp_dir().join(format!("sl-ro-heal-{nanos}"));
        let (shared, conf_path, launch_confs, _fail_start) = setup_shared_with_prepare_opener(
            &base,
            "port = 47989\nbind_address = 127.0.0.1\nlan_discovery = disabled\n",
        );

        // Persisted preference is remoteOnlyMode = false, while sunshine.conf is stuck on loopback.
        shared.host.start().await.unwrap();
        let healed_launch = launch_confs.lock().unwrap().last().unwrap().clone();
        assert!(!healed_launch.contains("bind_address = 127.0.0.1"));
        assert!(healed_launch.contains("lan_discovery = enabled"));
        let healed_disk = std::fs::read_to_string(&conf_path).unwrap();
        assert!(!healed_disk.contains("bind_address = 127.0.0.1"));
        assert!(healed_disk.contains("lan_discovery = enabled"));

        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn pairing_snapshot_preserves_requested_focus_and_increments_nonce() {
        let (base, mut rt) = temp_runtime("pairing-focus");
        let p1 = json!({ "id": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "name": "iPad" });
        let p2 = json!({ "id": "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", "name": "Phone" });
        rt.host_state.phase = "running".to_owned();
        rt.host_state.pairings = vec![p1.clone(), p2.clone()];

        let inner = Arc::new(Mutex::new(rt));
        let actions = vec![PromptAction::OpenPopup {
            pairings: vec![p1, p2],
            focus_pairing_id: "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb".to_owned(),
            steal_focus: true,
        }];
        let snap1 = apply_focus_and_snapshot_popup(&inner, &actions, false);
        assert_eq!(
            snap1.get("focusPairingId").and_then(Value::as_str),
            Some("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb")
        );
        assert_eq!(snap1.get("focusNonce").and_then(Value::as_u64), Some(1));

        // Second OpenPopup increments nonce again.
        let snap2 = apply_focus_and_snapshot_popup(&inner, &actions, false);
        assert_eq!(snap2.get("focusNonce").and_then(Value::as_u64), Some(2));

        // Removing the focused pairing falls back cleanly to the remaining first item.
        {
            let mut g = inner.lock().unwrap();
            g.host_state.pairings.retain(|p| {
                p.get("id").and_then(Value::as_str) != Some("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb")
            });
            let fallback = g.pairing_snapshot();
            assert_eq!(
                fallback.focus_pairing_id.as_deref(),
                Some("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa")
            );
        }

        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn open_main_window_pairing_queues_handoff_when_recreating_window() {
        let (base, mut rt) = temp_runtime("pairing-main-recreate");
        let p1 = json!({ "id": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "name": "iPad" });
        rt.host_state.phase = "running".to_owned();
        rt.host_state.pairings = vec![p1];
        let inner = Arc::new(Mutex::new(rt));

        // Main window closed to tray -> recreating queues pending prompt + bumps focusNonce.
        let recreate_actions = vec![PromptAction::OpenMainWindowPairing {
            pairing_id: Some("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa".to_owned()),
        }];
        let snap = apply_focus_and_snapshot_popup(&inner, &recreate_actions, true);
        assert_eq!(
            snap.get("focusPairingId").and_then(Value::as_str),
            Some("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa")
        );
        assert_eq!(snap.get("focusNonce").and_then(Value::as_u64), Some(1));

        // Freshly recreated main window's initial get_state() receives and clears the handoff once.
        let first_handoff = take_pending_main_pairing_prompt(&inner);
        assert_eq!(
            first_handoff,
            Some(json!({
                "pairingId": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                "forceFocus": true
            }))
        );
        assert_eq!(take_pending_main_pairing_prompt(&inner), None);

        // Already-open main window emits directly without queuing a stale handoff.
        let snap2 = apply_focus_and_snapshot_popup(&inner, &recreate_actions, false);
        assert_eq!(snap2.get("focusNonce").and_then(Value::as_u64), Some(2));
        assert_eq!(take_pending_main_pairing_prompt(&inner), None);

        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn format_virtual_display_status_matches_electron_windows_and_mac_shapes() {
        let win_id_upper = "{5EB52002-659F-5729-BDD8-9CDC4EFD1BF5}";
        let win_id_lower = "{5eb52002-659f-5729-bdd8-9cdc4efd1bf5}";
        let win_other = "{4d845f49-cfdb-59e3-9da4-529ceb2a8293}";

        let win_managed = json!({
            "available": true,
            "controllable": true,
            "detected": true,
            "enabled": true,
            "state": "active",
            "outputId": win_id_upper,
            "displayName": r"\\.\DISPLAY5",
            "mode": { "width": 2560, "height": 1440, "refreshRate": 120 },
            "modes": [
                { "width": 2560, "height": 1440, "refreshRate": 120 },
                { "width": 1920, "height": 1080, "refreshRate": 60 }
            ],
            "syncResolution": true
        });
        let win_status = format_virtual_display_status_detailed(
            "win32",
            Some(&win_managed),
            None,
            None,
            false,
        );
        assert_eq!(win_status["available"], true);
        assert_eq!(win_status["controllable"], true);
        assert_eq!(win_status["detected"], true);
        assert_eq!(win_status["enabled"], true);
        assert_eq!(win_status["outputId"], win_id_lower);
        assert_eq!(win_status["syncResolution"], true);
        assert_eq!(win_status["outputs"][0]["windowsName"], r"\\.\DISPLAY5");
        assert_eq!(win_status["outputs"][0]["outputId"], win_id_lower);
        assert_eq!(win_status["modes"][0]["width"], 1920);
        assert_eq!(win_status["modes"][1]["width"], 2560);
        assert!(win_status["reason"].as_str().unwrap().contains("已启用"));

        let win_driver_only = format_virtual_display_status_detailed(
            "win32",
            Some(&json!({ "available": false, "detected": true })),
            None,
            None,
            false,
        );
        assert_eq!(win_driver_only["available"], false);
        assert_eq!(win_driver_only["detected"], true);
        assert!(win_driver_only["reason"].as_str().unwrap().contains("驱动已安装"));

        let win_driver_missing = format_virtual_display_status_detailed(
            "win32",
            Some(&json!({ "available": false, "detected": false })),
            None,
            None,
            false,
        );
        assert_eq!(win_driver_missing["detected"], false);
        assert!(win_driver_missing["reason"].as_str().unwrap().contains("未检测到"));

        // Probe fallback with host stopped reports start-service guidance.
        let probe_idle = ProbeResult {
            detected: true,
            driver: Some("mttvdd".to_owned()),
            outputs: vec![],
            ..Default::default()
        };
        let stopped_status =
            format_virtual_display_status_detailed("win32", None, Some(&probe_idle), None, true);
        assert_eq!(stopped_status["detected"], true);
        assert_eq!(stopped_status["enabled"], false);
        assert_eq!(stopped_status["controllable"], false);
        assert!(stopped_status["reason"].as_str().unwrap().contains("启动服务后"));

        // Probe fallback with running legacy engine matches outputId case-insensitively.
        let mode_1080 = crate::virtual_display::DisplayMode {
            width: 1920,
            height: 1080,
            refresh_rate: 60,
        };
        let probe_single = ProbeResult {
            detected: true,
            driver: Some("mttvdd".to_owned()),
            outputs: vec![crate::virtual_display::ProbeOutput {
                windows_name: r"\\.\DISPLAY2".to_owned(),
                mode: Some(mode_1080.clone()),
                modes: vec![mode_1080.clone()],
            }],
            ..Default::default()
        };
        let engine_outputs = vec![
            json!({ "display_name": r"\\.\DISPLAY1", "device_id": win_other }),
            json!({ "display_name": r"\\.\display2", "device_id": win_id_upper }),
        ];
        let legacy_single = format_virtual_display_status_detailed(
            "win32",
            None,
            Some(&probe_single),
            Some(&engine_outputs),
            false,
        );
        assert_eq!(legacy_single["outputId"], win_id_lower);
        assert_eq!(legacy_single["outputs"][0]["outputId"], win_id_lower);
        assert_eq!(legacy_single["modes"].as_array().unwrap().len(), 1);
        assert!(legacy_single["reason"].as_str().unwrap().contains("共享虚拟显示器"));

        // Multiple probe outputs leave top-level outputId unset and modes empty.
        let probe_multi = ProbeResult {
            detected: true,
            driver: Some("mttvdd".to_owned()),
            outputs: vec![
                crate::virtual_display::ProbeOutput {
                    windows_name: r"\\.\DISPLAY2".to_owned(),
                    mode: None,
                    modes: vec![mode_1080.clone()],
                },
                crate::virtual_display::ProbeOutput {
                    windows_name: r"\\.\DISPLAY3".to_owned(),
                    mode: None,
                    modes: vec![mode_1080],
                },
            ],
            ..Default::default()
        };
        let legacy_multi = format_virtual_display_status_detailed(
            "win32",
            None,
            Some(&probe_multi),
            Some(&[
                json!({ "display_name": r"\\.\DISPLAY2", "device_id": win_id_lower }),
                json!({ "display_name": r"\\.\DISPLAY3", "device_id": win_other }),
            ]),
            false,
        );
        assert!(legacy_multi.get("outputId").is_none());
        assert!(legacy_multi["modes"].as_array().unwrap().is_empty());
        assert_eq!(legacy_multi["outputs"][0]["outputId"], win_id_lower);
        assert_eq!(legacy_multi["outputs"][1]["outputId"], win_other);

        let probe_err = format_windows_probe_error();
        assert_eq!(probe_err["detected"], false);
        assert_eq!(probe_err["reason"], "无法读取 Windows 虚拟显示器状态。");

        let mac_enabled = format_virtual_display_status_detailed(
            "darwin",
            Some(&json!({
                "available": true,
                "controllable": true,
                "enabled": true,
                "outputId": "macos-virtual-sidelantern",
                "displayName": "2",
                "modes": [{ "width": 1920, "height": 1080, "refreshRate": 60 }]
            })),
            None,
            None,
            false,
        );
        assert_eq!(mac_enabled["available"], true);
        assert_eq!(mac_enabled["controllable"], true);
        assert_eq!(mac_enabled["outputId"], "macos-virtual-sidelantern");
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn refresh_display_tracks_managed_state_change_detection_and_throttling() {
        struct DisplayStubSession {
            managed: Arc<Mutex<Option<Value>>>,
            displays: Arc<Mutex<Option<Vec<Value>>>>,
            vd_calls: Arc<std::sync::atomic::AtomicUsize>,
            displays_calls: Arc<std::sync::atomic::AtomicUsize>,
        }

        impl HostSession for DisplayStubSession {
            fn initial_settings(&self) -> Value {
                json!({})
            }
            fn initial_output_id(&self) -> String {
                String::new()
            }
            fn get_devices(
                &self,
            ) -> crate::host_controller::BoxFuture<'_, Result<Vec<Value>, String>> {
                Box::pin(async { Ok(vec![]) })
            }
            fn get_pairings(
                &self,
            ) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(vec![])) })
            }
            fn get_sessions(
                &self,
            ) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(vec![])) })
            }
            fn get_permissions(
                &self,
            ) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(vec![])) })
            }
            fn get_displays(
                &self,
            ) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                let displays = Arc::clone(&self.displays);
                let calls = Arc::clone(&self.displays_calls);
                Box::pin(async move {
                    calls.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
                    Ok(displays.lock().unwrap().clone())
                })
            }
            fn get_virtual_display(
                &self,
            ) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                let managed = Arc::clone(&self.managed);
                let calls = Arc::clone(&self.vd_calls);
                Box::pin(async move {
                    calls.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
                    Ok(managed.lock().unwrap().clone())
                })
            }
            fn set_virtual_display(
                &self,
                payload: Value,
            ) -> crate::host_controller::BoxFuture<'_, Result<Value, String>> {
                Box::pin(async move { Ok(payload) })
            }
            fn get_virtual_mic(
                &self,
            ) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn install_virtual_mic(
                &self,
            ) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn set_remote_access(
                &self,
                _payload: Value,
            ) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn get_applications(
                &self,
            ) -> crate::host_controller::BoxFuture<'_, Result<Vec<Value>, String>> {
                Box::pin(async { Ok(vec![]) })
            }
            fn save_application(
                &self,
                _input: Value,
            ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn delete_application(
                &self,
                _input: Value,
            ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn save_settings(
                &self,
                settings: Value,
                _output_id: Option<String>,
            ) -> crate::host_controller::BoxFuture<'_, Result<Value, String>> {
                Box::pin(async move { Ok(settings) })
            }
            fn approve_pairing(
                &self,
                _payload: Value,
            ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn cancel_pairing(
                &self,
                _id: String,
            ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn unpair(
                &self,
                _id: String,
            ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn request_permission(
                &self,
                _id: String,
            ) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn stop(&self) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
        }

        struct DisplayStubOpener(Arc<DisplayStubSession>);
        impl HostOpener for DisplayStubOpener {
            fn open(
                &self,
            ) -> crate::host_controller::BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>>
            {
                let sess = Arc::clone(&self.0);
                Box::pin(async move { Ok(sess as Arc<dyn HostSession>) })
            }
        }

        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-vd-refresh-{nanos}"));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(
            dir.join("client-state.json"),
            r#"{"allowRemoteControl":true,"hosts":[]}"#,
        )
        .unwrap();

        let managed = Arc::new(Mutex::new(Some(json!({
            "available": true,
            "controllable": true,
            "detected": true,
            "enabled": true,
            "outputId": "macos-virtual-sidelantern",
            "displayName": "2",
            "modes": [{ "width": 1920, "height": 1080, "refreshRate": 60 }]
        }))));
        let displays = Arc::new(Mutex::new(Some(vec![json!({
            "display_name": r"\\.\DISPLAY2",
            "device_id": "{5EB52002-659F-5729-BDD8-9CDC4EFD1BF5}"
        })])));
        let vd_calls = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let displays_calls = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let shared = SharedState::new_with_opener_for_test(
            dir.clone(),
            "en",
            true,
            Arc::new(DisplayStubOpener(Arc::new(DisplayStubSession {
                managed: Arc::clone(&managed),
                displays: Arc::clone(&displays),
                vd_calls: Arc::clone(&vd_calls),
                displays_calls: Arc::clone(&displays_calls),
            }))),
        );

        // run_startup_services populates display from get_virtual_display().
        shared.run_startup_services().await;
        assert_eq!(vd_calls.load(std::sync::atomic::Ordering::SeqCst), 1);
        let initial_display = shared.inner.lock().unwrap().display.clone();
        assert_eq!(initial_display["available"], true);
        assert_eq!(initial_display["controllable"], true);
        assert_eq!(initial_display["enabled"], true);

        // Unforced refresh inside 8s throttle skips engine call and reports unchanged.
        let throttled = refresh_display_impl(
            &shared.inner,
            &shared.host,
            &shared.resource_dir,
            &shared.display_refresh_lock,
            node_platform_name(),
            false,
            true,
        )
        .await;
        assert!(!throttled);
        assert_eq!(vd_calls.load(std::sync::atomic::Ordering::SeqCst), 1);

        // Forced refresh with identical payload does not report change (no EVENT_STATE spam).
        assert!(!shared.refresh_display(true).await);
        assert_eq!(vd_calls.load(std::sync::atomic::Ordering::SeqCst), 2);

        // AppHostPortHooks::refresh_display actually refreshes display state.
        *managed.lock().unwrap() = Some(json!({
            "available": true,
            "controllable": true,
            "detected": true,
            "enabled": false,
            "outputId": "macos-virtual-sidelantern",
            "displayName": "",
            "modes": []
        }));
        let port_hooks = AppHostPortHooks {
            inner: Arc::clone(&shared.inner),
            host: Arc::clone(&shared.host),
            network_router: Arc::clone(&shared.network_router),
            resource_dir: Arc::clone(&shared.resource_dir),
            display_refresh_lock: Arc::clone(&shared.display_refresh_lock),
            service_client: Arc::clone(&shared.service_client),
            conf_path: dir.join("sunshine.conf"),
            initial_phase: "running".to_owned(),
            language: "en".to_owned(),
        };
        port_hooks.refresh_display(true).await.unwrap();
        assert_eq!(shared.inner.lock().unwrap().display["enabled"], false);
        assert_eq!(vd_calls.load(std::sync::atomic::Ordering::SeqCst), 3);

        // AppRemoteOnlyHooks::refresh_display actually refreshes display state.
        *managed.lock().unwrap() = Some(json!({
            "available": true,
            "controllable": true,
            "detected": true,
            "enabled": true,
            "outputId": "macos-virtual-sidelantern",
            "displayName": "2",
            "modes": [],
            "syncResolution": false
        }));
        let ro_hooks = AppRemoteOnlyHooks {
            inner: Arc::clone(&shared.inner),
            host: Arc::clone(&shared.host),
            network_router: Arc::clone(&shared.network_router),
            resource_dir: Arc::clone(&shared.resource_dir),
            display_refresh_lock: Arc::clone(&shared.display_refresh_lock),
            service_client: Arc::clone(&shared.service_client),
            conf_path: dir.join("sunshine.conf"),
            initial_phase: "running".to_owned(),
            player_active: false,
            language: "en".to_owned(),
            pending_token: 0,
        };
        ro_hooks.refresh_display(true).await.unwrap();
        assert_eq!(shared.inner.lock().unwrap().display["enabled"], true);
        assert_eq!(shared.inner.lock().unwrap().display["syncResolution"], false);
        assert_eq!(vd_calls.load(std::sync::atomic::Ordering::SeqCst), 4);

        // Windows legacy fallback uses cached probe + host.get_displays() when managed is None.
        *managed.lock().unwrap() = None;
        shared.inner.lock().unwrap().last_windows_probe = Some(ProbeResult {
            detected: true,
            driver: Some("mttvdd".to_owned()),
            outputs: vec![crate::virtual_display::ProbeOutput {
                windows_name: r"\\.\DISPLAY2".to_owned(),
                mode: Some(crate::virtual_display::DisplayMode {
                    width: 1920,
                    height: 1080,
                    refresh_rate: 60,
                }),
                modes: vec![crate::virtual_display::DisplayMode {
                    width: 1920,
                    height: 1080,
                    refresh_rate: 60,
                }],
            }],
            ..Default::default()
        });
        let changed = refresh_display_impl(
            &shared.inner,
            &shared.host,
            &shared.resource_dir,
            &shared.display_refresh_lock,
            "win32",
            true,
            true,
        )
        .await;
        assert!(changed);
        assert_eq!(displays_calls.load(std::sync::atomic::Ordering::SeqCst), 1);
        let win_fallback = shared.inner.lock().unwrap().display.clone();
        assert_eq!(win_fallback["detected"], true);
        assert_eq!(win_fallback["enabled"], true);
        assert_eq!(
            win_fallback["outputId"],
            "{5eb52002-659f-5729-bdd8-9cdc4efd1bf5}"
        );

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn apply_windows_probe_result_preserves_driver_presence_without_clobbering_managed_display() {
        let (base, rt) = temp_runtime("vd-probe-preserve");
        let inner = Arc::new(Mutex::new(rt));
        let probe = ProbeResult {
            detected: true,
            driver: Some("mttvdd".to_owned()),
            outputs: vec![],
            ..Default::default()
        };

        // Host stopped: records probe and sets start-service reason.
        assert!(apply_windows_probe_result(&inner, probe.clone()));
        {
            let g = inner.lock().unwrap();
            assert_eq!(g.display["detected"], true);
            assert!(g.display["reason"].as_str().unwrap().contains("启动服务后"));
            assert!(g.last_windows_probe.is_some());
        }
        // Repeating the identical probe returns false (no redundant emit).
        assert!(!apply_windows_probe_result(&inner, probe.clone()));

        // Host running WITHOUT managed display (e.g. legacy engine or before first refresh):
        // probe MUST NOT be silently dropped!
        {
            let mut g = inner.lock().unwrap();
            g.host_state.phase = "running".to_owned();
            g.display = format_virtual_display_status_detailed("win32", None, None, None, false);
        }
        assert!(apply_windows_probe_result(&inner, probe.clone()));
        assert_eq!(inner.lock().unwrap().display["detected"], true);
        assert!(inner.lock().unwrap().display["reason"]
            .as_str()
            .unwrap()
            .contains("驱动已安装"));

        // Host running WITH live managed display (available=true): probe must NOT downgrade it.
        let managed = format_virtual_display_status_detailed(
            "win32",
            Some(&json!({
                "available": true,
                "controllable": true,
                "detected": true,
                "enabled": true,
                "state": "active",
                "outputId": "{5eb52002-659f-5729-bdd8-9cdc4efd1bf5}",
                "displayName": r"\\.\DISPLAY5"
            })),
            None,
            None,
            false,
        );
        inner.lock().unwrap().display = managed.clone();
        assert!(!apply_windows_probe_result(&inner, probe));
        assert_eq!(inner.lock().unwrap().display, managed);

        // SideLanternVDD is available even when idle with 0 active virtual monitors (host stopped).
        let slvdd_probe = ProbeResult {
            detected: true,
            driver: Some("sidelantern-vdd".to_owned()),
            installed: true,
            state: Some("ready".to_owned()),
            problem_code: Some(0),
            outputs: vec![],
        };
        let disabled_probe = ProbeResult {
            detected: false,
            driver: Some("sidelantern-vdd".to_owned()),
            installed: true,
            state: Some("disabled".to_owned()),
            problem_code: Some(22),
            outputs: vec![],
        };
        assert!(apply_windows_probe_result(&inner, disabled_probe));
        {
            let g = inner.lock().unwrap();
            assert_eq!(g.display["available"], false);
            assert_eq!(g.display["installed"], true);
            assert_eq!(g.display["driverState"], "disabled");
            assert_eq!(g.display["driverProblemCode"], 22);
        }

        // Service transition disabled -> ready clears unhealthy UI state and next_display_refresh.
        {
            let mut g = inner.lock().unwrap();
            g.next_display_refresh = Some(std::time::Instant::now() + std::time::Duration::from_secs(60));
        }
        apply_service_vdd_status_to_runtime(
            &json!({ "vddState": "disabled", "vddProblemCode": 22 }),
            &inner,
        );
        assert_eq!(inner.lock().unwrap().display["driverState"], "disabled");
        assert_eq!(inner.lock().unwrap().display["available"], false);

        apply_service_vdd_status_to_runtime(
            &json!({ "vddState": "ready", "vddProblemCode": 0 }),
            &inner,
        );
        {
            let g = inner.lock().unwrap();
            assert_eq!(g.service_vdd_state.as_deref(), Some("ready"));
            assert_eq!(g.service_vdd_problem_code, Some(0));
            assert_eq!(g.display["available"], true);
            assert_eq!(g.display["driverState"], "ready");
            assert_eq!(g.display["driverProblemCode"], 0);
            assert!(g.next_display_refresh.is_none());
        }

        // Verify elevated fallback script passes exit code via -PassThru and uses -EncodedCommand.
        let elevated_cmd = build_elevated_vdd_restart_command(r"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe");
        assert!(elevated_cmd.contains("-PassThru"));
        assert!(elevated_cmd.contains("exit $p.ExitCode"));
        assert!(elevated_cmd.contains("-EncodedCommand"));
        assert!(!elevated_cmd.contains("/deviceid"));
        let slvdd_status =
            format_virtual_display_status_detailed("win32", None, Some(&slvdd_probe), None, true);
        assert_eq!(slvdd_status["available"], true);
        assert_eq!(slvdd_status["installed"], true);
        assert_eq!(slvdd_status["driverPresent"], true);
        assert_eq!(slvdd_status["driver"], "sidelantern-vdd");
        assert_eq!(slvdd_status["detected"], true);
        assert_eq!(slvdd_status["enabled"], false);

        // Host running with unavailable display gets upgraded by SideLanternVDD probe result.
        {
            let mut g = inner.lock().unwrap();
            g.host_state.phase = "running".to_owned();
            g.display = format_virtual_display_status_detailed("win32", None, None, None, false);
        }
        assert!(apply_windows_probe_result(&inner, slvdd_probe));
        {
            let g = inner.lock().unwrap();
            assert_eq!(g.display["available"], true);
            assert_eq!(g.display["installed"], true);
            assert_eq!(g.display["driverPresent"], true);
            assert_eq!(g.display["driver"], "sidelantern-vdd");
            assert_eq!(g.display["detected"], true);
            assert_eq!(g.display["enabled"], false);
            assert!(g.display["reason"]
                .as_str()
                .unwrap()
                .contains("SideLantern 虚拟显示驱动已就绪"));
        }

        let _ = std::fs::remove_dir_all(&base);
    }

    fn item190_temp_dir(label: &str) -> PathBuf {
        let nanos = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-item190-{label}-{nanos}"));
        std::fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[tokio::test]
    async fn windows_unified_launch_at_login_syncs_service_and_registry_and_rolls_back_both() {
        let base = item190_temp_dir("unified-launch-at-login");
        let shared = SharedState::new(base.clone(), "zh-CN", true);
        let initial = shared.build_snapshot();
        assert!(initial.pre_login_enabled);
        assert!(!initial.preferences.launch_at_login);

        let (client_io, server_io) = tokio::io::duplex(4096);
        let client = Arc::new(ControlClient::connect_stream(client_io, |_, _| {}));
        *shared.service_client.lock().await = Some(Arc::clone(&client));

        let server = tokio::spawn(async move {
            use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};
            let (reader, mut writer) = tokio::io::split(server_io);
            let mut lines = BufReader::new(reader);
            // 1. true, 2. false, 3. true succeed.
            for expected in [true, false, true] {
                let mut line = String::new();
                lines.read_line(&mut line).await.unwrap();
                let parsed: Value = serde_json::from_str(line.trim()).unwrap();
                assert_eq!(parsed["method"], "host.set_policy");
                assert_eq!(parsed["params"]["preLoginEnabled"], expected);
                let id = parsed["id"].as_str().unwrap();
                let resp = json!({ "id": id, "ok": true, "result": { "preLoginEnabled": expected } });
                writer
                    .write_all(format!("{resp}\n").as_bytes())
                    .await
                    .unwrap();
            }
            // 4. Service IPC failure during false toggle.
            let mut line = String::new();
            lines.read_line(&mut line).await.unwrap();
            let parsed: Value = serde_json::from_str(line.trim()).unwrap();
            assert_eq!(parsed["params"]["preLoginEnabled"], false);
            let id = parsed["id"].as_str().unwrap();
            let resp = json!({
                "id": id,
                "ok": false,
                "error": { "code": "FAILED", "message": "simulated service failure" }
            });
            writer
                .write_all(format!("{resp}\n").as_bytes())
                .await
                .unwrap();

            // 5. Service IPC succeeds (false), registry fails -> rollback sends true.
            let mut line = String::new();
            lines.read_line(&mut line).await.unwrap();
            let parsed: Value = serde_json::from_str(line.trim()).unwrap();
            assert_eq!(parsed["params"]["preLoginEnabled"], false);
            let id = parsed["id"].as_str().unwrap();
            let resp = json!({ "id": id, "ok": true, "result": { "preLoginEnabled": false } });
            writer
                .write_all(format!("{resp}\n").as_bytes())
                .await
                .unwrap();

            let mut rb_line = String::new();
            lines.read_line(&mut rb_line).await.unwrap();
            let rb_parsed: Value = serde_json::from_str(rb_line.trim()).unwrap();
            assert_eq!(rb_parsed["method"], "host.set_policy");
            assert_eq!(rb_parsed["params"]["preLoginEnabled"], true);
            let rb_id = rb_parsed["id"].as_str().unwrap();
            let rb_resp = json!({ "id": rb_id, "ok": true, "result": { "preLoginEnabled": true } });
            writer
                .write_all(format!("{rb_resp}\n").as_bytes())
                .await
                .unwrap();
        });

        let reg_calls = std::cell::RefCell::new(Vec::<bool>::new());

        let on = shared
            .set_launch_at_login_with_sync(true, true, |v| {
                reg_calls.borrow_mut().push(v);
                Ok(())
            })
            .await
            .unwrap();
        assert!(on.preferences.launch_at_login);
        assert!(on.pre_login_enabled);
        assert!(on.preferences.pre_login_enabled);

        let off = shared
            .set_launch_at_login_with_sync(false, true, |v| {
                reg_calls.borrow_mut().push(v);
                Ok(())
            })
            .await
            .unwrap();
        assert!(!off.preferences.launch_at_login);
        assert!(!off.pre_login_enabled);
        assert!(!off.preferences.pre_login_enabled);

        let on_again = shared
            .set_launch_at_login_with_sync(true, true, |v| {
                reg_calls.borrow_mut().push(v);
                Ok(())
            })
            .await
            .unwrap();
        assert!(on_again.preferences.launch_at_login);
        assert!(on_again.pre_login_enabled);
        assert_eq!(*reg_calls.borrow(), vec![true, false, true]);

        // Service failure must roll back local prefs without touching registry.
        let svc_err = shared
            .set_launch_at_login_with_sync(false, true, |v| {
                reg_calls.borrow_mut().push(v);
                Ok(())
            })
            .await
            .unwrap_err();
        assert!(svc_err.contains("simulated service failure"));
        let after_svc_err = shared.build_snapshot();
        assert!(after_svc_err.preferences.launch_at_login);
        assert!(after_svc_err.pre_login_enabled);
        assert_eq!(*reg_calls.borrow(), vec![true, false, true]);

        // Registry failure after service IPC success must roll back BOTH service and local prefs.
        let reg_err = shared
            .set_launch_at_login_with_sync(false, true, |v| {
                reg_calls.borrow_mut().push(v);
                Err("registry access denied".to_owned())
            })
            .await
            .unwrap_err();
        assert!(reg_err.contains("registry access denied"));
        let after_reg_err = shared.build_snapshot();
        assert!(after_reg_err.preferences.launch_at_login);
        assert!(after_reg_err.pre_login_enabled);
        assert!(after_reg_err.preferences.pre_login_enabled);
        assert_eq!(*reg_calls.borrow(), vec![true, false, true, false]);

        let persisted = PreferencesStore::new(&base, "zh-CN").load();
        assert!(persisted.launch_at_login);
        assert!(persisted.pre_login_enabled);

        server.await.unwrap();
        client.close().await;
        let _ = std::fs::remove_dir_all(&base);
    }

    #[tokio::test]
    async fn macos_launch_at_login_updates_prefs_without_service_or_registry() {
        let base = item190_temp_dir("macos-launch-at-login");
        let shared = SharedState::new(base.clone(), "en", true);
        assert!(!shared.build_snapshot().preferences.launch_at_login);
        assert!(shared.build_snapshot().pre_login_enabled);

        let reg_called = std::cell::Cell::new(false);
        let on = shared
            .set_launch_at_login_with_sync(true, false, |_| {
                reg_called.set(true);
                Err("must not run on macOS".to_owned())
            })
            .await
            .unwrap();
        assert!(on.preferences.launch_at_login);
        assert!(on.pre_login_enabled);
        assert!(!reg_called.get());

        let off = shared
            .set_launch_at_login_with_sync(false, false, |_| {
                reg_called.set(true);
                Err("must not run on macOS".to_owned())
            })
            .await
            .unwrap();
        assert!(!off.preferences.launch_at_login);
        assert!(off.pre_login_enabled);
        assert!(!reg_called.get());

        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn allow_remote_control_rolls_back_when_service_policy_fails() {
        let base = item190_temp_dir("allow-remote-rollback");
        let shared = SharedState::new(base.clone(), "zh-CN", true);
        let (client_io, server_io) = tokio::io::duplex(4096);
        let client = Arc::new(ControlClient::connect_stream(client_io, |_, _| {}));
        *shared.service_client.lock().await = Some(Arc::clone(&client));

        let server = tokio::spawn(async move {
            use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};
            let (reader, mut writer) = tokio::io::split(server_io);
            let mut lines = BufReader::new(reader);
            let mut line = String::new();
            lines.read_line(&mut line).await.unwrap();
            let parsed: Value = serde_json::from_str(line.trim()).unwrap();
            assert_eq!(parsed["method"], "host.set_policy");
            assert_eq!(parsed["params"]["allowRemoteControl"], true);
            let id = parsed["id"].as_str().unwrap();
            let resp = json!({
                "id": id,
                "ok": false,
                "error": { "code": "DENIED", "message": "policy write denied" }
            });
            writer
                .write_all(format!("{resp}\n").as_bytes())
                .await
                .unwrap();
        });

        assert!(!shared.build_snapshot().allow_remote_control);
        let err = shared.set_allow_remote_control_core(true).await.unwrap_err();
        assert!(err.contains("policy write denied"));
        assert!(!shared.build_snapshot().allow_remote_control);

        server.await.unwrap();
        client.close().await;
        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn maps_overlay_commands_and_hydrates_broker_snapshot_events() {
        let (m, p) = map_overlay_command_to_rpc(
            "tailscale",
            &json!({ "type": "select_target", "targetIp": "100.64.0.9", "basePort": 47989 }),
        )
        .unwrap();
        assert_eq!(m, "overlay.select_target");
        assert_eq!(p["provider"], "tailscale");
        assert_eq!(p["targetIp"], "100.64.0.9");

        let (m, p) = map_overlay_command_to_rpc(
            "easytier",
            &json!({ "type": "broker_set_config", "customPeers": ["tcp://1.2.3.4:11010"] }),
        )
        .unwrap();
        assert_eq!(m, "easytier.set_config");
        assert_eq!(p["customPeers"][0], "tcp://1.2.3.4:11010");

        let (m, p) = map_overlay_command_to_rpc(
            "tailscale",
            &json!({ "type": "warmup_peers", "targetIps": ["100.64.0.9"] }),
        )
        .unwrap();
        assert_eq!(m, "overlay.warmup");
        assert_eq!(p["targetIps"][0], "100.64.0.9");

        let (m, p) = map_overlay_command_to_rpc(
            "easytier",
            &json!({ "type": "wait_for_direct", "targetIp": "10.126.126.2", "timeoutMs": 1500 }),
        )
        .unwrap();
        assert_eq!(m, "overlay.wait_direct");
        assert_eq!(p["provider"], "easytier");
        assert_eq!(p["timeoutMs"], 1500);

        assert!(map_overlay_command_to_rpc("tailscale", &json!({ "type": "set_hosting" })).is_none());

        let base = item190_temp_dir("broker-snapshot");
        let shared = SharedState::new(base.clone(), "en", true);
        let snap = json!({
            "policy": {
                "allowRemoteControl": true,
                "preLoginEnabled": false,
                "hostPort": 49000,
                "remoteOnlyMode": true
            },
            "tailscale": {
                "available": true,
                "enabled": true,
                "listenPort": 41645,
                "phase": "running",
                "lastStatus": { "type": "status", "phase": "running", "ip": "100.64.0.10" }
            },
            "easytier": {
                "available": true,
                "enabled": true,
                "customPeers": ["tcp://example.com:11010"],
                "phase": "starting"
            }
        });
        apply_service_event_to_controllers(
            "snapshot",
            &snap,
            &shared.inner,
            &shared.host,
            &shared.network_router.tailscale,
            &shared.network_router.easytier,
            &shared.app_handle,
        );
        let state = shared.build_snapshot();
        assert!(state.allow_remote_control);
        assert!(!state.pre_login_enabled);
        assert!(!state.preferences.launch_at_login);
        assert_eq!(state.host_port, 49000);
        assert!(state.remote_only_mode);
        assert_eq!(shared.network_router.tailscale.get_state().ip, "100.64.0.10");
        assert_eq!(shared.network_router.easytier.get_state().enabled, true);
        assert_eq!(
            shared.network_router.easytier.get_state().custom_peers,
            vec!["tcp://example.com:11010"]
        );

        // Policy event with preLoginEnabled: true reconciles launch_at_login ON (e.g. upgraded host).
        apply_service_event_to_controllers(
            "policy",
            &json!({ "preLoginEnabled": true }),
            &shared.inner,
            &shared.host,
            &shared.network_router.tailscale,
            &shared.network_router.easytier,
            &shared.app_handle,
        );
        let reconciled = shared.build_snapshot();
        assert!(reconciled.pre_login_enabled);
        assert!(reconciled.preferences.launch_at_login);

        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn prevent_sleep_defaults_false_toggles_both_ways_and_rolls_back_on_error() {
        let base = item190_temp_dir("prevent-sleep");
        let shared = SharedState::new(base.clone(), "en", true);
        assert!(!shared.build_snapshot().prevent_sleep);
        assert!(!shared.build_snapshot().preferences.prevent_sleep);

        let (client_io, server_io) = tokio::io::duplex(4096);
        let client = Arc::new(ControlClient::connect_stream(client_io, |_, _| {}));
        *shared.service_client.lock().await = Some(Arc::clone(&client));

        let server = tokio::spawn(async move {
            use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};
            let (reader, mut writer) = tokio::io::split(server_io);
            let mut lines = BufReader::new(reader);
            for expected in [true, false] {
                let mut line = String::new();
                lines.read_line(&mut line).await.unwrap();
                let parsed: Value = serde_json::from_str(line.trim()).unwrap();
                assert_eq!(parsed["method"], "host.set_policy");
                assert_eq!(parsed["params"]["preventSleep"], expected);
                let id = parsed["id"].as_str().unwrap();
                let resp = json!({ "id": id, "ok": true, "result": { "preventSleep": expected } });
                writer
                    .write_all(format!("{resp}\n").as_bytes())
                    .await
                    .unwrap();
            }
            let mut line = String::new();
            lines.read_line(&mut line).await.unwrap();
            let parsed: Value = serde_json::from_str(line.trim()).unwrap();
            let id = parsed["id"].as_str().unwrap();
            let resp = json!({
                "id": id,
                "ok": false,
                "error": { "code": "FAILED", "message": "sleep ipc error" }
            });
            writer
                .write_all(format!("{resp}\n").as_bytes())
                .await
                .unwrap();
        });

        let on = shared.set_prevent_sleep_core(true).await.unwrap();
        assert!(on.prevent_sleep);
        assert!(on.preferences.prevent_sleep);

        let off = shared.set_prevent_sleep_core(false).await.unwrap();
        assert!(!off.prevent_sleep);
        assert!(!off.preferences.prevent_sleep);

        let err = shared.set_prevent_sleep_core(true).await.unwrap_err();
        assert!(err.contains("sleep ipc error"));
        assert!(!shared.build_snapshot().prevent_sleep);

        shared.sleep_guard.stop();
        server.await.unwrap();
        client.close().await;
        let _ = std::fs::remove_dir_all(&base);
    }

    #[tokio::test]
    async fn brokered_easytier_invite_and_tailscale_login_use_service_rpc() {
        let base = item190_temp_dir("broker-rpc");
        let shared = SharedState::new(base.clone(), "en", true);
        let calls = Arc::new(Mutex::new(Vec::<(String, Value)>::new()));
        let calls_et = Arc::clone(&calls);
        shared.network_router.easytier.set_broker_with_rpc(
            Some(Arc::new(|_| true)),
            Some(Arc::new(move |method, params| {
                calls_et.lock().unwrap().push((method.clone(), params));
                Box::pin(async move {
                    if method == "easytier.get_invite" {
                        Ok(json!({ "token": "sl-et://v1/testtoken" }))
                    } else {
                        Ok(json!({ "enabled": true, "customPeers": ["tcp://1.2.3.4:11010"] }))
                    }
                })
            })),
        );
        let token = shared
            .network_router
            .easytier
            .get_invite_token()
            .await
            .unwrap();
        assert_eq!(token, "sl-et://v1/testtoken");
        assert!(calls.lock().unwrap().iter().any(|(m, _)| m == "easytier.get_invite"));

        let calls_ts = Arc::clone(&calls);
        let opened_urls = Arc::new(Mutex::new(Vec::<String>::new()));
        let opened_cb = Arc::clone(&opened_urls);
        let ts_ctrl = Arc::new(TailscaleController::new(
            None,
            base.join("tailscale-broker-test"),
            "test-host".to_owned(),
            47989,
            Arc::new(move |url| {
                opened_cb.lock().unwrap().push(url.to_owned());
                Ok(())
            }),
            Arc::new(|_| {}),
            Arc::new(|_| {}),
        ));
        ts_ctrl.apply_broker_snapshot(&json!({
            "available": true,
            "enabled": true,
            "phase": "needs_login"
        }));
        let ts_ref = Arc::clone(&ts_ctrl);
        ts_ctrl.set_broker_with_rpc(
            Some(Arc::new(|_| true)),
            Some(Arc::new(move |method, params| {
                calls_ts.lock().unwrap().push((method.clone(), params));
                let ts_ev = Arc::clone(&ts_ref);
                Box::pin(async move {
                    if method == "overlay.login" {
                        ts_ev.handle_event_value(&json!({
                            "type": "auth_url",
                            "url": "https://login.tailscale.com/a/test123"
                        }));
                    }
                    Ok(json!({ "enabled": true }))
                })
            })),
        );
        let ts_state = ts_ctrl.login().await.unwrap();
        assert_eq!(ts_state.auth_url, "https://login.tailscale.com/a/test123");
        assert_eq!(
            *opened_urls.lock().unwrap(),
            vec!["https://login.tailscale.com/a/test123".to_owned()]
        );
        assert!(calls.lock().unwrap().iter().any(|(m, _)| m == "overlay.login"));

        let _ = std::fs::remove_dir_all(&base);
    }

    #[tokio::test]
    async fn control_pipe_stop_respects_shutdown_vs_explicit_stop() {
        use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};

        assert!(should_stop_control_pipe_host(true, false));
        assert!(!should_stop_control_pipe_host(true, true));
        assert!(!should_stop_control_pipe_host(false, true));
        assert!(!should_stop_control_pipe_host(false, false));

        let (client_io, server_io) = tokio::io::duplex(4096);
        let received_methods = Arc::new(Mutex::new(Vec::<String>::new()));
        let methods_server = Arc::clone(&received_methods);
        let server_task = tokio::spawn(async move {
            let (read_half, mut write_half) = tokio::io::split(server_io);
            let mut lines = BufReader::new(read_half).lines();
            while let Ok(Some(line)) = lines.next_line().await {
                let req: Value = serde_json::from_str(&line).unwrap();
                let id = req.get("id").cloned().unwrap_or(Value::Null);
                let method = req
                    .get("method")
                    .and_then(Value::as_str)
                    .unwrap_or("")
                    .to_owned();
                methods_server.lock().unwrap().push(method);
                let reply = format!("{}\n", json!({ "type": "res", "id": id, "ok": true, "result": {} }));
                let _ = write_half.write_all(reply.as_bytes()).await;
            }
        });

        let client = Arc::new(ControlClient::connect_stream(client_io, |_, _| {}));
        let backend = ManagedEngineBackend::ControlPipe(Arc::clone(&client));

        // App/tray shutdown MUST NOT send host.stop to persistent SideLanternService.
        let shutdown_reg = crate::managed_process::ManagedProcessRegistry::new();
        shutdown_reg.begin_shutdown();
        backend.stop_with_registry(&shutdown_reg).await.unwrap();
        assert!(received_methods.lock().unwrap().is_empty());

        // Explicit user UI Stop (not shutting down) MUST send host.stop.
        let active_reg = crate::managed_process::ManagedProcessRegistry::new();
        backend.stop_with_registry(&active_reg).await.unwrap();
        assert_eq!(*received_methods.lock().unwrap(), vec!["host.stop".to_owned()]);

        client.close().await;
        let _ = server_task.await;
    }

    #[tokio::test]
    async fn client_only_mode_exposes_contract_rejects_host_ops_and_skips_autostart() {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-client-only-test-{nanos}"));
        std::fs::create_dir_all(&dir).unwrap();

        let shared = SharedState::new(dir.clone(), "en", false);
        {
            let mut g = shared.inner.lock().unwrap();
            g.client_only = true;
            g.handheld_detected = true;
            g.client_store.set_allow_remote_control(true).unwrap();
        }

        let snap = shared.build_snapshot();
        let json_snap = serde_json::to_value(&snap).unwrap();
        assert_eq!(json_snap.get("clientOnly").and_then(Value::as_bool), Some(true));
        assert_eq!(
            json_snap.get("handheldDetected").and_then(Value::as_bool),
            Some(true)
        );
        assert_eq!(
            json_snap
                .get("preferences")
                .and_then(|p| p.get("handheldMode"))
                .and_then(Value::as_str),
            Some("auto")
        );

        assert_eq!(
            shared.ensure_host_supported().unwrap_err(),
            CLIENT_ONLY_HOST_ERROR
        );
        assert_eq!(
            shared.set_allow_remote_control_core(false).await.unwrap_err(),
            CLIENT_ONLY_HOST_ERROR
        );
        assert_eq!(
            shared.set_remote_only_mode_core(true).await.unwrap_err(),
            CLIENT_ONLY_HOST_ERROR
        );
        assert_eq!(
            shared.set_prevent_sleep_core(true).await.unwrap_err(),
            CLIENT_ONLY_HOST_ERROR
        );
        assert!(!shared.sleep_guard.is_active());

        // Startup must NOT auto-start the host engine even with allowRemoteControl=true.
        shared.run_startup_services().await;
        assert_eq!(shared.host.get_state().await.phase, "stopped");

        // AppImage $APPDIR packaged layout detection works when appdir is provided.
        let appdir = dir.join("mount_appdir");
        std::fs::create_dir_all(appdir.join("usr").join("lib").join("SideLantern")).unwrap();
        let exe = appdir.join("usr").join("bin").join("side-lantern");
        assert!(!detect_is_packaged_at(&exe, true, "linux"));
        assert!(detect_is_packaged_at_with_appdir(
            &exe,
            true,
            "linux",
            Some(appdir.to_str().unwrap())
        ));
        assert!(!detect_is_packaged_at_with_appdir(
            &exe,
            false,
            "linux",
            Some(appdir.to_str().unwrap())
        ));

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn resolve_launch_fullscreen_forces_fullscreen_in_gamescope() {
        assert!(!resolve_launch_fullscreen("windowed", false));
        assert!(resolve_launch_fullscreen("fullscreen", false));
        assert!(resolve_launch_fullscreen("windowed", true));
        assert!(resolve_launch_fullscreen("fullscreen", true));
    }

    #[test]
    fn runtime_state_uses_host_config_sunshine_conf_for_gamepad_driver() {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-hid-rt-conf-{nanos}"));
        let stale_path = dir.join("host").join("sunshine.conf");
        let real_path = dir.join("host").join("config").join("sunshine.conf");
        std::fs::create_dir_all(real_path.parent().unwrap()).unwrap();
        std::fs::write(&stale_path, "gamepad_driver = sidelantern_hid\n").unwrap();
        std::fs::write(&real_path, "gamepad_driver = vigembus\n").unwrap();

        let rt = RuntimeState::new(dir.clone(), "en", true);
        assert_eq!(rt.sunshine_config_path(), real_path);
        assert_ne!(rt.sunshine_config_path(), stale_path);
        assert_eq!(read_configured_gamepad_driver(&rt.sunshine_config_path()), GAMEPAD_DRIVER_VIGEMBUS);

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn apply_service_policy_hydrates_and_mirrors_gamepad_driver() {
        let (dir, rt) = temp_runtime("svc-hid-policy");
        let inner = Arc::new(Mutex::new(rt));

        apply_service_policy_to_runtime(
            &json!({ "gamepadDriver": "sidelantern_hid" }),
            &inner,
        );
        {
            let g = inner.lock().unwrap();
            assert_eq!(g.service_gamepad_driver.as_deref(), Some(GAMEPAD_DRIVER_SIDELANTERN_HID));
            assert_eq!(
                read_configured_gamepad_driver(&g.sunshine_config_path()),
                GAMEPAD_DRIVER_SIDELANTERN_HID
            );
        }

        // Verify status mapping transitions vigembus <-> sidelantern_hid when running on Windows.
        {
            let mut g = inner.lock().unwrap();
            g.gamepad_driver.installed = true;
            apply_service_policy_gamepad_driver(&mut g, GAMEPAD_DRIVER_SIDELANTERN_HID, true);
            assert!(g.gamepad_driver.supported);
            assert_eq!(g.gamepad_driver.active_driver, GAMEPAD_DRIVER_SIDELANTERN_HID);
            assert!(!g.gamepad_driver.fallback_active);

            g.gamepad_driver.installed = false;
            apply_service_policy_gamepad_driver(&mut g, GAMEPAD_DRIVER_SIDELANTERN_HID, true);
            assert_eq!(g.gamepad_driver.active_driver, GAMEPAD_DRIVER_VIGEMBUS);
            assert!(g.gamepad_driver.fallback_active);

            apply_service_policy_gamepad_driver(&mut g, GAMEPAD_DRIVER_VIGEMBUS, true);
            assert_eq!(g.gamepad_driver.active_driver, GAMEPAD_DRIVER_VIGEMBUS);
            assert!(!g.gamepad_driver.fallback_active);
            assert_eq!(
                read_configured_gamepad_driver(&g.sunshine_config_path()),
                GAMEPAD_DRIVER_VIGEMBUS
            );
        }

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn app_gamepad_driver_hooks_syncs_and_rolls_back_on_start_failure() {
        struct WindowsInstalledProbeHooks(AppGamepadDriverHooks);

        impl GamepadDriverHooks for WindowsInstalledProbeHooks {
            fn host_phase(&self) -> String {
                self.0.host_phase()
            }
            async fn refresh_active_session_count(&self) -> Result<usize, String> {
                self.0.refresh_active_session_count().await
            }
            fn probe_status(&self) -> GamepadDriverStatus {
                let (driver, mode) = self
                    .0
                    .inner
                    .lock()
                    .ok()
                    .map(|g| (g.service_gamepad_driver.clone(), g.service_gamepad_mode.clone()))
                    .unwrap_or((None, None));
                let driver = driver.unwrap_or_else(|| read_configured_gamepad_driver(&self.0.conf_path));
                let mode = mode.unwrap_or_else(|| read_configured_gamepad_mode(&self.0.conf_path));
                status_from_probe_with_mode(true, true, false, &driver, &mode)
            }
            async fn sync_driver_config(&self, driver: &str) -> Result<bool, String> {
                self.0.sync_driver_config(driver).await
            }
            async fn stop_host(&self) -> Result<(), String> {
                self.0.stop_host().await
            }
            async fn start_host(&self) -> Result<(), String> {
                self.0.start_host().await
            }
            async fn sync_remote_access(&self) -> Result<(), String> {
                self.0.sync_remote_access().await
            }
            async fn refresh_display(&self, force: bool) -> Result<(), String> {
                self.0.refresh_display(force).await
            }
            fn translate(&self, key: &str) -> String {
                self.0.translate(key)
            }
        }

        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let base = std::env::temp_dir().join(format!("sl-hid-hooks-{nanos}"));
        let (shared, conf_path, _launch_confs, fail_start) = setup_shared_with_prepare_opener(
            &base,
            "port = 47989\ngamepad_driver = vigembus\n",
        );

        shared.host.start().await.unwrap();
        let hooks = WindowsInstalledProbeHooks(AppGamepadDriverHooks {
            inner: Arc::clone(&shared.inner),
            host: Arc::clone(&shared.host),
            network_router: Arc::clone(&shared.network_router),
            resource_dir: Arc::clone(&shared.resource_dir),
            display_refresh_lock: Arc::clone(&shared.display_refresh_lock),
            service_client: Arc::clone(&shared.service_client),
            conf_path: conf_path.clone(),
            setup_support_path: None,
            initial_phase: "running".to_owned(),
            language: "en".to_owned(),
        });

        // Happy path: switches vigembus -> sidelantern_hid.
        let ok = apply_gamepad_driver_change(&hooks, GAMEPAD_DRIVER_SIDELANTERN_HID, GAMEPAD_DRIVER_VIGEMBUS)
            .await
            .unwrap();
        assert_eq!(ok.driver, GAMEPAD_DRIVER_SIDELANTERN_HID);
        assert_eq!(read_configured_gamepad_driver(&conf_path), GAMEPAD_DRIVER_SIDELANTERN_HID);

        // Start failure while switching back rolls config back to sidelantern_hid.
        fail_start.store(true, std::sync::atomic::Ordering::SeqCst);
        assert!(
            apply_gamepad_driver_change(&hooks, GAMEPAD_DRIVER_VIGEMBUS, GAMEPAD_DRIVER_SIDELANTERN_HID)
                .await
                .is_err()
        );
        assert_eq!(read_configured_gamepad_driver(&conf_path), GAMEPAD_DRIVER_SIDELANTERN_HID);

        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn apply_service_policy_hydrates_and_preserves_gamepad_mode() {
        let (dir, rt) = temp_runtime("svc-hid-mode-policy");
        let inner = Arc::new(Mutex::new(rt));

        apply_service_policy_to_runtime(
            &json!({ "gamepadDriver": "sidelantern_hid", "gamepad": "ds4" }),
            &inner,
        );
        {
            let g = inner.lock().unwrap();
            assert_eq!(g.service_gamepad_driver.as_deref(), Some(GAMEPAD_DRIVER_SIDELANTERN_HID));
            assert_eq!(g.service_gamepad_mode.as_deref(), Some("ds4"));
            assert_eq!(read_configured_gamepad_driver(&g.sunshine_config_path()), GAMEPAD_DRIVER_SIDELANTERN_HID);
            assert_eq!(read_configured_gamepad_mode(&g.sunshine_config_path()), "ds4");
        }

        // Switching driver back to vigembus and back to sidelantern_hid keeps gamepad mode intact.
        {
            let mut g = inner.lock().unwrap();
            g.gamepad_driver.installed = true;
            apply_service_policy_gamepad_driver(&mut g, GAMEPAD_DRIVER_VIGEMBUS, true);
            assert_eq!(g.gamepad_driver.active_driver, GAMEPAD_DRIVER_VIGEMBUS);
            assert_eq!(g.gamepad_driver.gamepad_mode, "ds4");
            assert_eq!(read_configured_gamepad_mode(&g.sunshine_config_path()), "ds4");

            apply_service_policy_gamepad_driver(&mut g, GAMEPAD_DRIVER_SIDELANTERN_HID, true);
            assert_eq!(g.gamepad_driver.active_driver, GAMEPAD_DRIVER_SIDELANTERN_HID);
            assert_eq!(g.gamepad_driver.gamepad_mode, "ds4");
        }

        // Invalid gamepad token in policy is ignored without clobbering existing mode.
        apply_service_policy_to_runtime(&json!({ "gamepad": "bogus" }), &inner);
        {
            let g = inner.lock().unwrap();
            assert_eq!(g.service_gamepad_mode.as_deref(), Some("ds4"));
            assert_eq!(read_configured_gamepad_mode(&g.sunshine_config_path()), "ds4");
        }

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn app_gamepad_mode_hooks_uses_single_service_restart_and_rolls_back() {
        use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};

        struct WindowsModeProbeHooks(AppGamepadModeHooks);

        impl GamepadModeHooks for WindowsModeProbeHooks {
            fn host_phase(&self) -> String {
                self.0.host_phase()
            }
            async fn refresh_active_session_count(&self) -> Result<usize, String> {
                self.0.refresh_active_session_count().await
            }
            fn probe_status(&self) -> GamepadDriverStatus {
                let (driver, mode) = self
                    .0
                    .inner
                    .lock()
                    .ok()
                    .map(|g| (g.service_gamepad_driver.clone(), g.service_gamepad_mode.clone()))
                    .unwrap_or((None, None));
                let driver = driver.unwrap_or_else(|| read_configured_gamepad_driver(&self.0.conf_path));
                let mode = mode.unwrap_or_else(|| read_configured_gamepad_mode(&self.0.conf_path));
                status_from_probe_with_mode(true, true, false, &driver, &mode)
            }
            async fn sync_mode_config(&self, mode: &str, defer_restart: bool) -> Result<bool, String> {
                self.0.sync_mode_config(mode, defer_restart).await
            }
            async fn restart_host(&self) -> Result<(), String> {
                self.0.restart_host().await
            }
            async fn sync_remote_access(&self) -> Result<(), String> {
                self.0.sync_remote_access().await
            }
            async fn refresh_display(&self, force: bool) -> Result<(), String> {
                self.0.refresh_display(force).await
            }
            fn translate(&self, key: &str) -> String {
                self.0.translate(key)
            }
        }

        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let base = std::env::temp_dir().join(format!("sl-hid-mode-hooks-{nanos}"));
        let (shared, conf_path, _launch_confs, fail_start) = setup_shared_with_prepare_opener(
            &base,
            "port = 47989\ngamepad_driver = sidelantern_hid\ngamepad = auto\n",
        );

        let (client_io, server_io) = tokio::io::duplex(4096);
        let rpc_log: Arc<Mutex<Vec<(String, Value)>>> = Arc::new(Mutex::new(Vec::new()));
        let rpc_log_srv = Arc::clone(&rpc_log);
        let server_task = tokio::spawn(async move {
            let (read_half, mut write_half) = tokio::io::split(server_io);
            let mut lines = BufReader::new(read_half).lines();
            while let Ok(Some(line)) = lines.next_line().await {
                let req: Value = serde_json::from_str(&line).unwrap();
                let id = req.get("id").and_then(Value::as_str).unwrap().to_owned();
                let method = req.get("method").and_then(Value::as_str).unwrap().to_owned();
                let params = req.get("params").cloned().unwrap_or(json!({}));
                rpc_log_srv.lock().unwrap().push((method, params));
                let reply = format!(
                    "{}\n",
                    json!({ "type": "response", "id": id, "ok": true, "result": {} })
                );
                let _ = write_half.write_all(reply.as_bytes()).await;
            }
        });
        let client = Arc::new(ControlClient::connect_stream(client_io, |_, _| {}));
        *shared.service_client.lock().await = Some(client);

        shared.host.start().await.unwrap();
        let diagnostics = Arc::clone(&shared.inner.lock().unwrap().diagnostics);
        let hooks = WindowsModeProbeHooks(AppGamepadModeHooks {
            inner: Arc::clone(&shared.inner),
            host: Arc::clone(&shared.host),
            network_router: Arc::clone(&shared.network_router),
            resource_dir: Arc::clone(&shared.resource_dir),
            display_refresh_lock: Arc::clone(&shared.display_refresh_lock),
            service_client: Arc::clone(&shared.service_client),
            diagnostics,
            conf_path: conf_path.clone(),
            setup_support_path: None,
            initial_phase: "running".to_owned(),
            language: "en".to_owned(),
        });

        let ok = apply_gamepad_mode_change(&hooks, "ds4", "auto").await.unwrap();
        assert_eq!(ok.mode, "ds4");
        assert!(ok.restarted);
        assert_eq!(read_configured_gamepad_mode(&conf_path), "ds4");
        {
            let recorded = rpc_log.lock().unwrap().clone();
            assert_eq!(recorded.len(), 2, "expected set_policy(deferRestart=true) + single host.restart");
            assert_eq!(recorded[0].0, "host.set_policy");
            assert_eq!(recorded[0].1, json!({ "gamepad": "ds4", "deferRestart": true }));
            assert_eq!(recorded[1].0, "host.restart");
        }

        // Start failure rolls back both service policy and sunshine.conf cleanly.
        fail_start.store(true, std::sync::atomic::Ordering::SeqCst);
        assert!(apply_gamepad_mode_change(&hooks, "xone", "ds4").await.is_err());
        assert_eq!(read_configured_gamepad_mode(&conf_path), "ds4");
        {
            let recorded = rpc_log.lock().unwrap().clone();
            assert_eq!(recorded.len(), 6);
            assert_eq!(recorded[2].0, "host.set_policy");
            assert_eq!(recorded[2].1, json!({ "gamepad": "xone", "deferRestart": true }));
            assert_eq!(recorded[3].0, "host.restart");
            assert_eq!(recorded[4].0, "host.set_policy");
            assert_eq!(recorded[4].1, json!({ "gamepad": "ds4", "deferRestart": true }));
            assert_eq!(recorded[5].0, "host.restart");
        }

        *shared.service_client.lock().await = None;
        server_task.abort();
        let _ = std::fs::remove_dir_all(&base);
    }

    #[tokio::test]
    async fn service_host_state_never_diverges_from_host_controller_during_transitions() {
        struct GatedOpener {
            entered: Arc<tokio::sync::Notify>,
            release: Arc<tokio::sync::Notify>,
            stop_entered: Arc<tokio::sync::Notify>,
            stop_release: Arc<tokio::sync::Notify>,
        }
        struct GatedSession {
            stop_entered: Arc<tokio::sync::Notify>,
            stop_release: Arc<tokio::sync::Notify>,
        }
        impl HostSession for GatedSession {
            fn initial_settings(&self) -> Value {
                json!({})
            }
            fn initial_output_id(&self) -> String {
                String::new()
            }
            fn get_devices(&self) -> crate::host_controller::BoxFuture<'_, Result<Vec<Value>, String>> {
                Box::pin(async { Ok(Vec::new()) })
            }
            fn get_pairings(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(vec![json!({ "id": "p1" })])) })
            }
            fn get_sessions(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(vec![json!({ "id": "s1" })])) })
            }
            fn get_permissions(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn get_displays(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn get_virtual_display(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn set_virtual_display(&self, _p: Value) -> crate::host_controller::BoxFuture<'_, Result<Value, String>> {
                Box::pin(async { Ok(json!({})) })
            }
            fn get_virtual_mic(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn install_virtual_mic(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn set_remote_access(&self, _p: Value) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn get_applications(&self) -> crate::host_controller::BoxFuture<'_, Result<Vec<Value>, String>> {
                Box::pin(async { Ok(Vec::new()) })
            }
            fn save_application(&self, _i: Value) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn delete_application(&self, _i: Value) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn save_settings(&self, s: Value, _o: Option<String>) -> crate::host_controller::BoxFuture<'_, Result<Value, String>> {
                Box::pin(async move { Ok(s) })
            }
            fn approve_pairing(&self, _p: Value) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn cancel_pairing(&self, _id: String) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn unpair(&self, _id: String) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn request_permission(&self, _id: String) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn stop(&self) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                let stop_entered = Arc::clone(&self.stop_entered);
                let stop_release = Arc::clone(&self.stop_release);
                Box::pin(async move {
                    stop_entered.notify_one();
                    stop_release.notified().await;
                    Ok(())
                })
            }
        }
        impl HostOpener for GatedOpener {
            fn open(&self) -> crate::host_controller::BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>> {
                let (_tx, rx) = tokio::sync::watch::channel(0u64);
                self.open_cancellable(rx, 0)
            }
            fn open_cancellable(
                &self,
                _cancel_rx: tokio::sync::watch::Receiver<u64>,
                _cancel_gen: u64,
            ) -> crate::host_controller::BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>> {
                let entered = Arc::clone(&self.entered);
                let release = Arc::clone(&self.release);
                let stop_entered = Arc::clone(&self.stop_entered);
                let stop_release = Arc::clone(&self.stop_release);
                Box::pin(async move {
                    entered.notify_one();
                    release.notified().await;
                    Ok(Arc::new(GatedSession {
                        stop_entered,
                        stop_release,
                    }) as Arc<dyn HostSession>)
                })
            }
        }

        let base = item190_temp_dir("host-phase-sync");
        let entered = Arc::new(tokio::sync::Notify::new());
        let release = Arc::new(tokio::sync::Notify::new());
        let stop_entered = Arc::new(tokio::sync::Notify::new());
        let stop_release = Arc::new(tokio::sync::Notify::new());
        let shared = Arc::new(SharedState::new_with_opener_for_test(
            base.clone(),
            "en",
            true,
            Arc::new(GatedOpener {
                entered: Arc::clone(&entered),
                release: Arc::clone(&release),
                stop_entered: Arc::clone(&stop_entered),
                stop_release: Arc::clone(&stop_release),
            }),
        ));

        // Before start, host.state=running without an active session must NOT flip snapshot.phase.
        apply_service_event_to_controllers(
            "host.state",
            &json!({ "phase": "running", "error": "" }),
            &shared.inner,
            &shared.host,
            &shared.network_router.tailscale,
            &shared.network_router.easytier,
            &shared.app_handle,
        );
        assert_eq!(shared.build_snapshot().phase, "stopped");
        assert_eq!(shared.host.get_state().await.phase, "stopped");

        // During starting, service host.state=running must NOT unlock snapshot.phase prematurely.
        let sh_start = Arc::clone(&shared);
        let start_task = tokio::spawn(async move { sh_start.host.start().await.unwrap() });
        entered.notified().await;
        assert_eq!(shared.host.get_state().await.phase, "starting");
        assert_eq!(shared.build_snapshot().phase, "starting");
        apply_service_event_to_controllers(
            "host.state",
            &json!({ "phase": "running", "error": "" }),
            &shared.inner,
            &shared.host,
            &shared.network_router.tailscale,
            &shared.network_router.easytier,
            &shared.app_handle,
        );
        assert_eq!(shared.host.get_state().await.phase, "starting");
        assert_eq!(shared.build_snapshot().phase, "starting");

        release.notify_one();
        let started = start_task.await.unwrap();
        assert_eq!(started.phase, "running");
        assert_eq!(shared.build_snapshot().phase, "running");
        assert_eq!(shared.build_snapshot().pairings.len(), 1);

        // During stopping, service host.state=running must NOT unlock snapshot.phase prematurely.
        let sh_stop = Arc::clone(&shared);
        let stop_task = tokio::spawn(async move { sh_stop.host.stop().await.unwrap() });
        stop_entered.notified().await;
        assert_eq!(shared.host.get_state().await.phase, "stopping");
        assert_eq!(shared.build_snapshot().phase, "stopping");
        apply_service_event_to_controllers(
            "host.state",
            &json!({ "phase": "running", "error": "" }),
            &shared.inner,
            &shared.host,
            &shared.network_router.tailscale,
            &shared.network_router.easytier,
            &shared.app_handle,
        );
        assert_eq!(shared.host.get_state().await.phase, "stopping");
        assert_eq!(shared.build_snapshot().phase, "stopping");

        stop_release.notify_one();
        let stopped = stop_task.await.unwrap();
        assert_eq!(stopped.phase, "stopped");
        assert_eq!(shared.build_snapshot().phase, "stopped");

        // Outside transitions, service host.state=error syncs both HostController and snapshot
        // and clears stale pairings/sessions.
        let sh_restart = Arc::clone(&shared);
        let restart_task = tokio::spawn(async move { sh_restart.host.start().await.unwrap() });
        entered.notified().await;
        release.notify_one();
        let _ = restart_task.await.unwrap();
        assert_eq!(shared.build_snapshot().phase, "running");
        assert_eq!(shared.build_snapshot().pairings.len(), 1);

        apply_service_event_to_controllers(
            "host.state",
            &json!({ "phase": "error", "error": "engine crashed" }),
            &shared.inner,
            &shared.host,
            &shared.network_router.tailscale,
            &shared.network_router.easytier,
            &shared.app_handle,
        );
        assert_eq!(shared.host.get_state().await.phase, "error");
        assert_eq!(shared.build_snapshot().phase, "error");
        assert_eq!(shared.build_snapshot().error.as_deref(), Some("engine crashed"));
        assert!(shared.build_snapshot().pairings.is_empty());
        assert!(shared.build_snapshot().sessions.is_none());

        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn start_stop_and_restart_host_sync_policy_rollback_and_use_inplace_restart() {
        use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};

        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let base = std::env::temp_dir().join(format!("sl-host-lifecycle-sync-{nanos}"));
        let (shared, _conf_path, _launch_confs, fail_start) =
            setup_shared_with_prepare_opener(&base, "port = 47989\n");

        let (client_io, server_io) = tokio::io::duplex(4096);
        let rpc_log: Arc<Mutex<Vec<(String, Value)>>> = Arc::new(Mutex::new(Vec::new()));
        let fail_policy = Arc::new(std::sync::atomic::AtomicBool::new(false));
        let rpc_log_srv = Arc::clone(&rpc_log);
        let fail_policy_srv = Arc::clone(&fail_policy);
        let server_task = tokio::spawn(async move {
            let (read_half, mut write_half) = tokio::io::split(server_io);
            let mut lines = BufReader::new(read_half).lines();
            while let Ok(Some(line)) = lines.next_line().await {
                let req: Value = serde_json::from_str(&line).unwrap();
                let id = req.get("id").and_then(Value::as_str).unwrap().to_owned();
                let method = req.get("method").and_then(Value::as_str).unwrap().to_owned();
                let params = req.get("params").cloned().unwrap_or(json!({}));
                rpc_log_srv.lock().unwrap().push((method.clone(), params));
                let ok = !(method == "host.set_policy"
                    && fail_policy_srv.load(std::sync::atomic::Ordering::SeqCst));
                let reply = if ok {
                    json!({ "type": "response", "id": id, "ok": true, "result": {} })
                } else {
                    json!({ "type": "response", "id": id, "ok": false, "error": { "message": "policy failed" } })
                };
                let _ = write_half.write_all(format!("{reply}\n").as_bytes()).await;
            }
        });
        let client = Arc::new(ControlClient::connect_stream(client_io, |_, _| {}));
        *shared.service_client.lock().await = Some(client);

        // start_host_core syncs allowRemoteControl=true and transitions to running.
        let started = shared.start_host_core().await.unwrap();
        assert_eq!(started.phase, "running");
        assert!(started.allow_remote_control);

        // restart_host_core uses restart_with_inplace (host.restart RPC) and returns running.
        let restarted = shared.restart_host_core().await.unwrap();
        assert_eq!(restarted.phase, "running");
        assert_eq!(shared.host.get_state().await.phase, "running");

        // stop_host_core policy failure rolls back allow_remote_control to true.
        fail_policy.store(true, std::sync::atomic::Ordering::SeqCst);
        assert!(shared.stop_host_core().await.is_err());
        assert!(shared.build_snapshot().allow_remote_control);
        assert_eq!(shared.build_snapshot().phase, "running");
        fail_policy.store(false, std::sync::atomic::Ordering::SeqCst);

        // stop_host_core success syncs allowRemoteControl=false and transitions to stopped.
        let stopped = shared.stop_host_core().await.unwrap();
        assert_eq!(stopped.phase, "stopped");
        assert!(!stopped.allow_remote_control);

        // start_host_core failure rolls back both local allow_remote_control and service policy.
        fail_start.store(true, std::sync::atomic::Ordering::SeqCst);
        assert!(shared.start_host_core().await.is_err());
        assert!(!shared.build_snapshot().allow_remote_control);

        let recorded = rpc_log.lock().unwrap().clone();
        assert_eq!(recorded.len(), 7, "recorded={recorded:?}");
        assert_eq!(recorded[0], ("host.set_policy".to_owned(), json!({ "allowRemoteControl": true })));
        assert_eq!(recorded[1], ("host.restart".to_owned(), json!({})));
        assert_eq!(recorded[2], ("host.set_policy".to_owned(), json!({ "allowRemoteControl": false })));
        assert_eq!(recorded[3], ("host.set_policy".to_owned(), json!({ "allowRemoteControl": false })));
        assert_eq!(recorded[4].0, "host.set_management_creds");
        assert_eq!(recorded[5], ("host.set_policy".to_owned(), json!({ "allowRemoteControl": true })));
        assert_eq!(recorded[6], ("host.set_policy".to_owned(), json!({ "allowRemoteControl": false })));

        *shared.service_client.lock().await = None;
        server_task.abort();
        let _ = std::fs::remove_dir_all(&base);
    }

    #[tokio::test]
    async fn probe_sunshine_ready_bounded_respects_zero_remaining_deadline() {
        let base = item190_temp_dir("probe-bounded");
        let profile = PreparedProfile {
            root: base.clone(),
            executable: base.join("sunshine"),
            working_directory: base.clone(),
            config_directory: base.clone(),
            config: base.join("sunshine.conf"),
            credentials: base.join("sl-management.json"),
            certificate: base.join("cacert.pem"),
            log_directory: base.clone(),
            console_log: base.join("engine-console.log"),
            termination_helper: None,
            username: "u".to_owned(),
            password: "p".to_owned(),
        };
        let mut cache = None;
        let err = probe_sunshine_ready_bounded(
            &profile,
            47990,
            &mut cache,
            std::time::Duration::ZERO,
        )
        .await
        .err()
        .unwrap();
        assert!(err.contains("Timed out"));
        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn is_readable_cert_file_rejects_missing_empty_dir_and_unreadable() {
        let base = item190_temp_dir("readable-cert");
        let missing = base.join("missing.pem");
        assert!(!is_readable_cert_file(&missing));
        assert!(!is_readable_cert_file(&base));

        let empty = base.join("empty.pem");
        std::fs::write(&empty, b"").unwrap();
        assert!(!is_readable_cert_file(&empty));

        let valid = base.join("valid.pem");
        std::fs::write(&valid, b"-----BEGIN CERTIFICATE-----\nABC\n-----END CERTIFICATE-----\n")
            .unwrap();
        assert!(is_readable_cert_file(&valid));

        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            let unreadable = base.join("unreadable.pem");
            std::fs::write(&unreadable, b"-----BEGIN CERTIFICATE-----\nABC\n").unwrap();
            let mut perms = std::fs::metadata(&unreadable).unwrap().permissions();
            perms.set_mode(0o000);
            std::fs::set_permissions(&unreadable, perms).unwrap();
            // Root ignores 0o000 mode bits in some containers, so assert only when non-root.
            if unsafe { libc::geteuid() } != 0 {
                assert!(unreadable.is_file());
                assert!(!is_readable_cert_file(&unreadable));
            }
            let mut restore = std::fs::metadata(&unreadable).unwrap().permissions();
            restore.set_mode(0o600);
            let _ = std::fs::set_permissions(&unreadable, restore);
        }

        let _ = std::fs::remove_dir_all(&base);
    }

    #[tokio::test]
    async fn restart_with_inplace_and_save_settings_stay_starting_against_service_events() {
        struct SimpleInplaceSession {
            entered: Arc<tokio::sync::Notify>,
            release: Arc<tokio::sync::Notify>,
        }
        impl HostSession for SimpleInplaceSession {
            fn initial_settings(&self) -> Value {
                json!({})
            }
            fn initial_output_id(&self) -> String {
                String::new()
            }
            fn get_devices(&self) -> crate::host_controller::BoxFuture<'_, Result<Vec<Value>, String>> {
                Box::pin(async { Ok(Vec::new()) })
            }
            fn get_pairings(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(Vec::new())) })
            }
            fn get_sessions(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(Vec::new())) })
            }
            fn get_permissions(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn get_displays(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn get_virtual_display(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn set_virtual_display(&self, _p: Value) -> crate::host_controller::BoxFuture<'_, Result<Value, String>> {
                Box::pin(async { Ok(json!({})) })
            }
            fn get_virtual_mic(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn install_virtual_mic(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn set_remote_access(&self, _p: Value) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn get_applications(&self) -> crate::host_controller::BoxFuture<'_, Result<Vec<Value>, String>> {
                Box::pin(async { Ok(Vec::new()) })
            }
            fn save_application(&self, _i: Value) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn delete_application(&self, _i: Value) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn save_settings(&self, s: Value, _o: Option<String>) -> crate::host_controller::BoxFuture<'_, Result<Value, String>> {
                Box::pin(async move { Ok(s) })
            }
            fn approve_pairing(&self, _p: Value) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn cancel_pairing(&self, _id: String) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn unpair(&self, _id: String) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn request_permission(&self, _id: String) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn supports_restart_inplace(&self) -> bool {
                true
            }
            fn restart_inplace(&self) -> crate::host_controller::BoxFuture<'_, Option<Result<(), String>>> {
                let entered = Arc::clone(&self.entered);
                let release = Arc::clone(&self.release);
                Box::pin(async move {
                    entered.notify_one();
                    release.notified().await;
                    Some(Ok(()))
                })
            }
            fn stop(&self) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
        }
        struct SimpleInplaceOpener {
            entered: Arc<tokio::sync::Notify>,
            release: Arc<tokio::sync::Notify>,
        }
        impl HostOpener for SimpleInplaceOpener {
            fn open(&self) -> crate::host_controller::BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>> {
                let entered = Arc::clone(&self.entered);
                let release = Arc::clone(&self.release);
                Box::pin(async move {
                    Ok(Arc::new(SimpleInplaceSession { entered, release }) as Arc<dyn HostSession>)
                })
            }
        }

        let base = item190_temp_dir("inplace-restart-phase");
        let entered = Arc::new(tokio::sync::Notify::new());
        let release = Arc::new(tokio::sync::Notify::new());
        let shared = Arc::new(SharedState::new_with_opener_for_test(
            base.clone(),
            "en",
            true,
            Arc::new(SimpleInplaceOpener {
                entered: Arc::clone(&entered),
                release: Arc::clone(&release),
            }),
        ));

        let started = shared.host.start().await.unwrap();
        assert_eq!(started.phase, "running");

        // Case 1: restart_with_inplace ignores both stopped and running events while executing.
        let r_entered = Arc::new(tokio::sync::Notify::new());
        let r_release = Arc::new(tokio::sync::Notify::new());
        let r_entered_cb = Arc::clone(&r_entered);
        let r_release_cb = Arc::clone(&r_release);
        let sh_restart = Arc::clone(&shared);
        let restart_task = tokio::spawn(async move {
            sh_restart
                .host
                .restart_with_inplace(move || async move {
                    r_entered_cb.notify_one();
                    r_release_cb.notified().await;
                    Ok(())
                })
                .await
                .unwrap()
        });
        r_entered.notified().await;
        assert_eq!(shared.host.get_state().await.phase, "starting");
        assert_eq!(shared.build_snapshot().phase, "starting");
        for ev_phase in ["stopped", "running"] {
            apply_service_event_to_controllers(
                "host.state",
                &json!({ "phase": ev_phase, "error": "" }),
                &shared.inner,
                &shared.host,
                &shared.network_router.tailscale,
                &shared.network_router.easytier,
                &shared.app_handle,
            );
            assert_eq!(shared.host.get_state().await.phase, "starting");
            assert_eq!(shared.build_snapshot().phase, "starting");
        }
        r_release.notify_one();
        assert_eq!(restart_task.await.unwrap().phase, "running");
        assert_eq!(shared.build_snapshot().phase, "running");

        // Case 2: save_settings inplace restart also stays in "starting" while executing.
        let sh_save = Arc::clone(&shared);
        let save_task = tokio::spawn(async move {
            sh_save.host.save_settings(json!({}), None).await.unwrap()
        });
        entered.notified().await;
        assert_eq!(shared.host.get_state().await.phase, "starting");
        assert_eq!(shared.build_snapshot().phase, "starting");
        for ev_phase in ["stopped", "running"] {
            apply_service_event_to_controllers(
                "host.state",
                &json!({ "phase": ev_phase, "error": "" }),
                &shared.inner,
                &shared.host,
                &shared.network_router.tailscale,
                &shared.network_router.easytier,
                &shared.app_handle,
            );
            assert_eq!(shared.host.get_state().await.phase, "starting");
            assert_eq!(shared.build_snapshot().phase, "starting");
        }
        release.notify_one();
        assert_eq!(save_task.await.unwrap().phase, "running");
        assert_eq!(shared.build_snapshot().phase, "running");

        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn service_auto_recovery_reattaches_only_when_desired_running_is_true() {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let base = std::env::temp_dir().join(format!("sl-service-reattach-{nanos}"));
        let (shared, _conf_path, launch_confs, _fail_start) =
            setup_shared_with_prepare_opener(&base, "port = 47989\n");

        shared.host.start().await.unwrap();
        assert_eq!(shared.build_snapshot().phase, "running");
        assert_eq!(launch_confs.lock().unwrap().len(), 1);

        // Service parks in waiting_for_session (e.g. lock screen / RDP disconnect); desired_running stays true.
        apply_service_event_to_controllers(
            "host.state",
            &json!({ "phase": "waiting_for_session", "error": "" }),
            &shared.inner,
            &shared.host,
            &shared.network_router.tailscale,
            &shared.network_router.easytier,
            &shared.app_handle,
        );
        assert_eq!(shared.host.get_state().await.phase, "waiting_for_session");
        assert_eq!(shared.build_snapshot().phase, "waiting_for_session");
        assert!(shared.host.is_desired_running().await);

        // Service recovers and reports running -> auto re-attach runs asynchronously and returns to running.
        apply_service_event_to_controllers(
            "host.state",
            &json!({ "phase": "running", "error": "" }),
            &shared.inner,
            &shared.host,
            &shared.network_router.tailscale,
            &shared.network_router.easytier,
            &shared.app_handle,
        );
        let deadline = tokio::time::Instant::now() + std::time::Duration::from_secs(2);
        while tokio::time::Instant::now() < deadline {
            if shared.host.get_state().await.phase == "running" {
                break;
            }
            tokio::time::sleep(std::time::Duration::from_millis(10)).await;
        }
        assert_eq!(shared.host.get_state().await.phase, "running");
        assert_eq!(shared.build_snapshot().phase, "running");
        assert_eq!(launch_confs.lock().unwrap().len(), 2);

        // After an explicit user stop (desired_running == false), host.state=running must NOT re-attach.
        shared.host.stop().await.unwrap();
        assert_eq!(shared.build_snapshot().phase, "stopped");
        assert!(!shared.host.is_desired_running().await);

        apply_service_event_to_controllers(
            "host.state",
            &json!({ "phase": "running", "error": "" }),
            &shared.inner,
            &shared.host,
            &shared.network_router.tailscale,
            &shared.network_router.easytier,
            &shared.app_handle,
        );
        tokio::time::sleep(std::time::Duration::from_millis(50)).await;
        assert_eq!(shared.host.get_state().await.phase, "stopped");
        assert_eq!(shared.build_snapshot().phase, "stopped");
        assert_eq!(launch_confs.lock().unwrap().len(), 2);

        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn restart_host_and_gamepad_mode_do_not_deadlock_when_opener_locks_service_client() {
        use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};

        struct ServiceLockingSession;
        impl HostSession for ServiceLockingSession {
            fn initial_settings(&self) -> Value {
                json!({})
            }
            fn initial_output_id(&self) -> String {
                String::new()
            }
            fn get_devices(&self) -> crate::host_controller::BoxFuture<'_, Result<Vec<Value>, String>> {
                Box::pin(async { Ok(Vec::new()) })
            }
            fn get_pairings(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(Vec::new())) })
            }
            fn get_sessions(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(Vec::new())) })
            }
            fn get_permissions(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn get_displays(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn get_virtual_display(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn set_virtual_display(&self, _p: Value) -> crate::host_controller::BoxFuture<'_, Result<Value, String>> {
                Box::pin(async { Ok(json!({})) })
            }
            fn get_virtual_mic(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn install_virtual_mic(&self) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn set_remote_access(&self, _p: Value) -> crate::host_controller::BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn get_applications(&self) -> crate::host_controller::BoxFuture<'_, Result<Vec<Value>, String>> {
                Box::pin(async { Ok(Vec::new()) })
            }
            fn save_application(&self, _input: Value) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn delete_application(&self, _input: Value) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn save_settings(
                &self,
                _p: Value,
                _output_id: Option<String>,
            ) -> crate::host_controller::BoxFuture<'_, Result<Value, String>> {
                Box::pin(async { Ok(json!({})) })
            }
            fn approve_pairing(&self, _payload: Value) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn cancel_pairing(&self, _id: String) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn unpair(&self, _uuid: String) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn request_permission(&self, _id: String) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn stop(&self) -> crate::host_controller::BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
        }

        type ServiceClientSlot = Arc<tokio::sync::Mutex<Option<Arc<ControlClient>>>>;
        struct ServiceLockingOpener {
            service_client_ref: Arc<Mutex<Option<ServiceClientSlot>>>,
        }
        impl HostOpener for ServiceLockingOpener {
            fn open(&self) -> crate::host_controller::BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>> {
                let slot = self.service_client_ref.lock().unwrap().clone();
                Box::pin(async move {
                    // Mirror real Windows DefaultHostOpener::open_inner locking service_client.
                    if let Some(slot) = slot {
                        let maybe_client = slot.lock().await.clone();
                        if let Some(client) = maybe_client {
                            client
                                .call("host.start", json!({}))
                                .await
                                .map_err(HostError::message)?;
                        }
                    }
                    Ok(Arc::new(ServiceLockingSession) as Arc<dyn HostSession>)
                })
            }
        }

        struct WindowsLockModeHooks(AppGamepadModeHooks);
        impl GamepadModeHooks for WindowsLockModeHooks {
            fn host_phase(&self) -> String {
                self.0.host_phase()
            }
            async fn refresh_active_session_count(&self) -> Result<usize, String> {
                self.0.refresh_active_session_count().await
            }
            fn probe_status(&self) -> GamepadDriverStatus {
                let mode = read_configured_gamepad_mode(&self.0.conf_path);
                status_from_probe_with_mode(true, true, false, GAMEPAD_DRIVER_SIDELANTERN_HID, &mode)
            }
            async fn sync_mode_config(&self, mode: &str, defer_restart: bool) -> Result<bool, String> {
                self.0.sync_mode_config(mode, defer_restart).await
            }
            async fn restart_host(&self) -> Result<(), String> {
                self.0.restart_host().await
            }
            async fn sync_remote_access(&self) -> Result<(), String> {
                self.0.sync_remote_access().await
            }
            async fn refresh_display(&self, force: bool) -> Result<(), String> {
                self.0.refresh_display(force).await
            }
            fn translate(&self, key: &str) -> String {
                self.0.translate(key)
            }
        }

        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let base = std::env::temp_dir().join(format!("sl-service-lock-deadlock-{nanos}"));
        let conf_dir = base.join("host").join("config");
        std::fs::create_dir_all(&conf_dir).unwrap();
        let conf_path = conf_dir.join("sunshine.conf");
        std::fs::write(
            &conf_path,
            "port = 47989\ngamepad_driver = sidelantern_hid\ngamepad = auto\n",
        )
        .unwrap();

        let service_client_ref: Arc<Mutex<Option<ServiceClientSlot>>> = Arc::new(Mutex::new(None));
        let shared = SharedState::new_with_opener_for_test(
            base.clone(),
            "en",
            true,
            Arc::new(ServiceLockingOpener {
                service_client_ref: Arc::clone(&service_client_ref),
            }),
        );
        *service_client_ref.lock().unwrap() = Some(Arc::clone(&shared.service_client));

        let (client_io, server_io) = tokio::io::duplex(4096);
        let methods: Arc<Mutex<Vec<String>>> = Arc::new(Mutex::new(Vec::new()));
        let methods_srv = Arc::clone(&methods);
        let server_task = tokio::spawn(async move {
            let (read_half, mut write_half) = tokio::io::split(server_io);
            let mut lines = BufReader::new(read_half).lines();
            while let Ok(Some(line)) = lines.next_line().await {
                let req: Value = serde_json::from_str(&line).unwrap();
                let id = req["id"].as_str().unwrap().to_owned();
                let method = req["method"].as_str().unwrap().to_owned();
                methods_srv.lock().unwrap().push(method);
                let reply = format!("{}\n", json!({ "id": id, "ok": true, "result": {} }));
                let _ = write_half.write_all(reply.as_bytes()).await;
            }
        });
        let client = Arc::new(ControlClient::connect_stream(client_io, |_, _| {}));
        *shared.service_client.lock().await = Some(client);

        shared.host.start().await.unwrap();
        let diagnostics = Arc::clone(&shared.inner.lock().unwrap().diagnostics);
        let hooks = WindowsLockModeHooks(AppGamepadModeHooks {
            inner: Arc::clone(&shared.inner),
            host: Arc::clone(&shared.host),
            network_router: Arc::clone(&shared.network_router),
            resource_dir: Arc::clone(&shared.resource_dir),
            display_refresh_lock: Arc::clone(&shared.display_refresh_lock),
            service_client: Arc::clone(&shared.service_client),
            diagnostics,
            conf_path: conf_path.clone(),
            setup_support_path: None,
            initial_phase: "running".to_owned(),
            language: "en".to_owned(),
        });

        // Before dropping the MutexGuard out of the `if let` scrutinee, both calls below
        // self-deadlocked indefinitely when open_inner re-locked `service_client`.
        let mode_res = tokio::time::timeout(
            std::time::Duration::from_secs(2),
            apply_gamepad_mode_change(&hooks, "xone", "auto"),
        )
        .await
        .expect("apply_gamepad_mode_change must not self-deadlock on service_client")
        .unwrap();
        assert_eq!(mode_res.mode, "xone");
        assert!(mode_res.restarted);

        let restart_res = tokio::time::timeout(
            std::time::Duration::from_secs(2),
            shared.restart_host_core(),
        )
        .await
        .expect("restart_host_core must not self-deadlock on service_client")
        .unwrap();
        assert_eq!(restart_res.phase, "running");

        let recorded = methods.lock().unwrap().clone();
        assert_eq!(
            recorded,
            vec![
                "host.start",
                "host.set_policy",
                "host.restart",
                "host.start",
                "host.restart",
                "host.start",
            ]
        );

        *shared.service_client.lock().await = None;
        server_task.abort();
        let _ = std::fs::remove_dir_all(&base);
    }
}
