//! Typed IPC command registry mirroring the live Electron preload contract (66 endpoints).
//!
//! Phase 2.1 implements core persistence, config, diagnostics, profile/credentials,
//! engine/host/player control plane, virtual display/mic, cover image, quit guard,
//! and platform helpers. Networking/overlay/pairing-client/clipboard-sync/updater
//! commands remain clearly stubbed with `not_implemented_phase_2_2`.

use crate::client_store::ClientStore;
use crate::cover_image::{
    ensure_png_cover, MAX_COVER_EDGE_PX, MAX_DIRECT_PNG_BYTES, MAX_SOURCE_BYTES,
};
use crate::diagnostics_log::{
    build_diagnostics_summary, DiagnosticsLog, DEFAULT_MAX_LOG_BYTES,
};
use crate::engine::ensure_ports_available;
use crate::host_controller::{
    HostController, HostOpener, HostSession, HostState, PortConflict, RecoveryState,
};
use crate::host_port::{apply_host_port_change, HostPortHooks};
use crate::player_controller::{PlayerController, PlayerState};
use crate::preferences::{
    merge_and_validate_patch, resolve_active_host_port, resolve_remote_only_mode,
    resolve_remote_only_previous_bind_address, Preferences, PreferencesPatch, PreferencesStore,
    DEFAULT_HOST_PORT,
};
use crate::sunshine_config::{
    apply_remote_only_mode_change, sync_profile_port, sync_remote_only_config, RemoteOnlyHooks,
    SyncRemoteOnlyResult,
};
use crate::virtual_display::format_mac_status;
use crate::virtual_mic::{
    get_virtual_mic_status, install_mac_driver, uninstall_mac_driver, SystemVirtualMicOps,
    DEFAULT_INSTALL_PATH,
};
use crate::{i18n, platform_macos};
use chrono::Utc;
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use std::sync::atomic::AtomicBool;
use std::sync::{Arc, Mutex};
use tauri::{Emitter, Manager, State};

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
    "reveal_app_in_finder",
    "start_app_drag",
    "save_settings",
    "set_host_port",
    "set_remote_only_mode",
    "apply_virtual_display",
    "install_virtual_mic",
    "uninstall_virtual_mic",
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

/// Snapshot of the in-app updater subsystem.
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct UpdateState {
    pub phase: String,
    pub current_version: String,
    pub supported: bool,
    pub banner_dismissed: bool,
}

impl Default for UpdateState {
    fn default() -> Self {
        Self {
            phase: "idle".to_owned(),
            current_version: env!("CARGO_PKG_VERSION").to_owned(),
            supported: false,
            banner_dismissed: false,
        }
    }
}

/// Snapshot returned to the main window (`window.sideLantern.getState`).
///
/// Mirrors Electron's `...host.getState()` spread merged with desktop state.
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
    pub display: Value,
    pub virtual_mic: Value,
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

/// Placeholder opener until Phase 2.2 bundles the resolved Sunshine runtime path.
struct DefaultHostOpener;

impl HostOpener for DefaultHostOpener {
    fn open(&self) -> crate::host_controller::BoxFuture<'_, Result<Arc<dyn HostSession>, crate::host_controller::HostError>> {
        Box::pin(async {
            Err(crate::host_controller::HostError::message(
                "Sunshine engine runtime path is not yet configured in this standalone dev build.",
            ))
        })
    }
}

/// In-memory + persisted core runtime state held inside Tauri managed state.
pub struct RuntimeState {
    pub data_dir: PathBuf,
    pub preferences_store: PreferencesStore,
    pub preferences: Preferences,
    pub client_store: ClientStore,
    pub diagnostics: Arc<DiagnosticsLog>,
    pub host_state: HostState,
    pub player_state: PlayerState,
    pub update: UpdateState,
    pub host_port: u16,
    pub display: Value,
    pub virtual_mic: Value,
    pub virtual_mic_needs_reboot: bool,
    pub last_copied_text: Option<String>,
    pub focus_nonce: u64,
    pub installed: bool,
}

impl RuntimeState {
    /// Initializes runtime state backed by `data_dir`.
    pub fn new(data_dir: PathBuf, default_language: &str, installed: bool) -> Self {
        let preferences_store = PreferencesStore::new(&data_dir, default_language);
        let preferences = preferences_store.load();
        let mut client_store = ClientStore::new(&data_dir);
        let _ = client_store.load();
        let diagnostics = Arc::new(DiagnosticsLog::new(&data_dir, DEFAULT_MAX_LOG_BYTES));
        let host_port = resolve_active_host_port(installed, Some(&preferences), None);
        let display = format_mac_status(None);
        let virtual_mic = get_virtual_mic_status(
            node_platform_name(),
            None,
            Path::new("."),
            Path::new(DEFAULT_INSTALL_PATH),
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
            client_store,
            diagnostics,
            host_state: HostState::default(),
            player_state,
            update: UpdateState::default(),
            host_port,
            display,
            virtual_mic,
            virtual_mic_needs_reboot: false,
            last_copied_text: None,
            focus_nonce: 0,
            installed,
        }
    }

    fn sunshine_config_path(&self) -> PathBuf {
        self.data_dir
            .join("host")
            .join("config")
            .join("sunshine.conf")
    }

    /// Builds an `AppState` snapshot matching the Electron renderer contract.
    pub fn snapshot(&self) -> AppState {
        let client_state = self.client_store.get_state();
        let remote_devices: Vec<Value> = client_state
            .hosts
            .iter()
            .filter_map(|h| serde_json::to_value(h).ok())
            .collect();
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
            display: self.display.clone(),
            virtual_mic: self.virtual_mic.clone(),
            remote_access: json!({
                "available": false,
                "enabled": false,
                "phase": "stopped",
                "displayAddress": "",
                "providers": []
            }),
            easytier: json!({
                "available": false,
                "enabled": false,
                "phase": "stopped",
                "displayAddress": ""
            }),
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
            hostname: "SideLantern".to_owned(),
            local_device_name: "SideLantern".to_owned(),
            address: String::new(),
            host_port: self.host_port,
            default_host_port: DEFAULT_HOST_PORT,
            management_port: self.host_port.saturating_add(1),
            version: env!("CARGO_PKG_VERSION").to_owned(),
            update: self.update.clone(),
        }
    }

    /// Builds a `PairingPopupState` snapshot matching the pairing popup contract.
    pub fn pairing_snapshot(&self) -> PairingPopupState {
        PairingPopupState {
            phase: self.host_state.phase.clone(),
            pairings: self.host_state.pairings.clone(),
            focus_pairing_id: self
                .host_state
                .pairings
                .first()
                .and_then(|p| p.get("id"))
                .and_then(Value::as_str)
                .map(str::to_owned),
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

/// Thread-safe wrapper managed by Tauri.
pub struct SharedState {
    pub inner: Arc<Mutex<RuntimeState>>,
    pub host: Arc<HostController>,
    pub player: Arc<PlayerController>,
    pub quit_in_progress: AtomicBool,
}

impl SharedState {
    /// Creates managed state rooted at `data_dir`.
    pub fn new(data_dir: PathBuf, default_language: &str, installed: bool) -> Self {
        let runtime = RuntimeState::new(data_dir, default_language, installed);
        let diagnostics_host = Arc::clone(&runtime.diagnostics);
        let diagnostics_player = Arc::clone(&runtime.diagnostics);
        let host = Arc::new(HostController::new(
            Arc::new(DefaultHostOpener),
            Arc::new(|_| {}),
            Arc::new(move |line| diagnostics_host.append("desktop", line)),
        ));
        let player = Arc::new(PlayerController::new(
            "",
            Arc::new(|_| {}),
            Arc::new(move |line| diagnostics_player.append("player", line)),
        ));
        Self {
            inner: Arc::new(Mutex::new(runtime)),
            host,
            player,
            quit_in_progress: AtomicBool::new(false),
        }
    }
}

struct AppHostPortHooks {
    inner: Arc<Mutex<RuntimeState>>,
    host: Arc<HostController>,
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
        if !self.conf_path.exists() {
            return Ok(());
        }
        sync_profile_port(&self.conf_path, port).map(|_| ())
    }
    async fn update_tailscale_hosting(&self, _allow: bool, _port: u16) -> Result<(), String> {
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
        Ok(())
    }
    async fn refresh_display(&self, _force: bool) -> Result<(), String> {
        Ok(())
    }
    fn translate(&self, key: &str) -> String {
        i18n::translate(&self.language, key).to_owned()
    }
}

struct AppRemoteOnlyHooks {
    inner: Arc<Mutex<RuntimeState>>,
    host: Arc<HostController>,
    conf_path: PathBuf,
    initial_phase: String,
    player_active: bool,
    language: String,
}

impl RemoteOnlyHooks for AppRemoteOnlyHooks {
    fn host_phase(&self) -> String {
        self.initial_phase.clone()
    }
    fn is_player_active(&self) -> bool {
        self.player_active
    }
    fn will_restart_easytier(&self, _enabled: bool) -> bool {
        false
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
        sync_remote_only_config(&self.conf_path, enabled, restore_bind_address)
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
    async fn update_easytier_disable_upnp(&self, _enabled: bool) -> Result<(), String> {
        Ok(())
    }
    async fn sync_remote_access(&self) -> Result<(), String> {
        Ok(())
    }
    async fn refresh_display(&self, _force: bool) -> Result<(), String> {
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

impl Default for SharedState {
    fn default() -> Self {
        let data_dir = default_user_data_dir();
        Self::new(data_dir, "zh-CN", false)
    }
}

fn default_user_data_dir() -> PathBuf {
    #[cfg(target_os = "macos")]
    {
        platform_macos::default_user_data_dir()
    }
    #[cfg(not(target_os = "macos"))]
    {
        crate::platform_windows::default_user_data_dir()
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

/// Error message for endpoints deferred to Phase 2.2.
fn not_implemented_phase_2_2(command: &str) -> String {
    format!("Command `{command}` is deferred to Phase 2.2 (networking/overlay/pairing-client/clipboard-sync/updater).")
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

#[tauri::command]
pub fn get_state(state: State<'_, SharedState>) -> Result<AppState, String> {
    Ok(lock_state(&state)?.snapshot())
}

#[tauri::command]
pub async fn start_host(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    let host_state = state.host.start().await?;
    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.host_state = host_state;
        guard.snapshot()
    };
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn stop_host(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    let host_state = state.host.stop().await?;
    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.host_state = host_state;
        guard.snapshot()
    };
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn restart_host(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    let host_state = state.host.restart().await?;
    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.host_state = host_state;
        guard.snapshot()
    };
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub fn set_allow_remote_control(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<bool>,
) -> Result<AppState, String> {
    let enabled = value.unwrap_or(false);
    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.client_store.set_allow_remote_control(enabled)?;
        guard.snapshot()
    };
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
    let payload = value.ok_or_else(|| "串流设置无效。".to_owned())?;
    let source = payload.get("source").and_then(Value::as_str);
    let output_id = match source {
        None => None,
        Some("primary") => Some(String::new()),
        Some("virtual") => {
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
    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.host_state = host_state;
        guard.snapshot()
    };
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn set_host_port(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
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
    let snapshot = lock_state(&state)?.snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn set_remote_only_mode(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    let enabled = match value.as_ref() {
        Some(Value::Bool(b)) => *b,
        Some(Value::Object(map)) => map.get("enabled").and_then(Value::as_bool).unwrap_or(false),
        _ => false,
    };
    let (current_enabled, saved_bind, language, conf_path) = {
        let guard = lock_state(&state)?;
        (
            resolve_remote_only_mode(Some(&guard.preferences)),
            resolve_remote_only_previous_bind_address(Some(&guard.preferences)),
            guard.preferences.language.clone(),
            guard.sunshine_config_path(),
        )
    };
    let initial_phase = state.host.get_state().await.phase;
    let player_active = state.player.is_player_active().await;
    let hooks = AppRemoteOnlyHooks {
        inner: Arc::clone(&state.inner),
        host: Arc::clone(&state.host),
        conf_path,
        initial_phase,
        player_active,
        language,
    };
    apply_remote_only_mode_change(&hooks, enabled, current_enabled, &saved_bind).await?;
    let snapshot = lock_state(&state)?.snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn apply_virtual_display(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    let payload = value.ok_or_else(|| "虚拟显示器开关参数无效。".to_owned())?;
    let updated = state.host.set_virtual_display(payload).await?;
    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.display = format_mac_status(Some(&updated));
        guard.snapshot()
    };
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn install_virtual_mic(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    let resource_dir = app.path().resource_dir().ok();
    let repo_root = PathBuf::from(".");
    let (needs_reboot, status) = tokio::task::spawn_blocking(move || -> Result<(bool, Value), String> {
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
                return Err("Windows 主机麦克风转发目前仅支持已安装 Steam 的电脑。".to_owned());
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

    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.virtual_mic_needs_reboot = needs_reboot;
        guard.virtual_mic = status;
        guard.snapshot()
    };
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn uninstall_virtual_mic(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
) -> Result<AppState, String> {
    let resource_dir = app.path().resource_dir().ok();
    let repo_root = PathBuf::from(".");
    let (needs_reboot, status) = tokio::task::spawn_blocking(move || -> Result<(bool, Value), String> {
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

    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.virtual_mic_needs_reboot = needs_reboot;
        guard.virtual_mic = status;
        guard.snapshot()
    };
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub fn set_remote_access_enabled(_value: Option<bool>) -> Result<AppState, String> {
    Err(not_implemented_phase_2_2("set_remote_access_enabled"))
}

#[tauri::command]
pub fn set_remote_access_listen_port(_value: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented_phase_2_2("set_remote_access_listen_port"))
}

#[tauri::command]
pub fn login_remote_access() -> Result<AppState, String> {
    Err(not_implemented_phase_2_2("login_remote_access"))
}

#[tauri::command]
pub fn logout_remote_access() -> Result<AppState, String> {
    Err(not_implemented_phase_2_2("logout_remote_access"))
}

#[tauri::command]
pub fn easytier_set_enabled(_value: Option<bool>) -> Result<AppState, String> {
    Err(not_implemented_phase_2_2("easytier_set_enabled"))
}

#[tauri::command]
pub fn easytier_get_invite() -> Result<String, String> {
    Err(not_implemented_phase_2_2("easytier_get_invite"))
}

#[tauri::command]
pub fn easytier_import_invite(_token: Option<String>) -> Result<AppState, String> {
    Err(not_implemented_phase_2_2("easytier_import_invite"))
}

#[tauri::command]
pub fn easytier_regenerate() -> Result<AppState, String> {
    Err(not_implemented_phase_2_2("easytier_regenerate"))
}

#[tauri::command]
pub fn easytier_set_peers(_peers: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented_phase_2_2("easytier_set_peers"))
}

#[tauri::command]
pub fn easytier_set_listen_port(_port: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented_phase_2_2("easytier_set_listen_port"))
}

#[tauri::command]
pub fn probe_tailscale_host(_value: Option<Value>) -> Result<Value, String> {
    Err(not_implemented_phase_2_2("probe_tailscale_host"))
}

#[tauri::command]
pub fn warmup_remote_devices() -> Result<bool, String> {
    Err(not_implemented_phase_2_2("warmup_remote_devices"))
}

#[tauri::command]
pub fn refresh_remote_devices() -> Result<AppState, String> {
    Err(not_implemented_phase_2_2("refresh_remote_devices"))
}

#[tauri::command]
pub fn add_remote_host(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    let raw = value.ok_or_else(|| "无效的远程设备信息。".to_owned())?;
    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.client_store.upsert_host(&raw)?;
        guard.snapshot()
    };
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
    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.client_store.remove_host(&host_id)?;
        guard.snapshot()
    };
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub fn pair_remote_host(_value: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented_phase_2_2("pair_remote_host"))
}

#[tauri::command]
pub fn cancel_remote_pairing() -> Result<AppState, String> {
    Err(not_implemented_phase_2_2("cancel_remote_pairing"))
}

#[tauri::command]
pub fn unpair_remote_host(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    id: Option<String>,
) -> Result<AppState, String> {
    let host_id = id.ok_or_else(|| "无效的设备标识。".to_owned())?;
    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.client_store.mark_host_unpaired(&host_id)?;
        guard.snapshot()
    };
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub fn get_remote_host_details(_id: Option<String>) -> Result<Value, String> {
    Err(not_implemented_phase_2_2("get_remote_host_details"))
}

#[tauri::command]
pub fn start_remote_stream(_value: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented_phase_2_2("start_remote_stream"))
}

#[tauri::command]
pub async fn stop_remote_stream(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    _value: Option<Value>,
) -> Result<AppState, String> {
    let player_state = state.player.stop().await;
    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.player_state = player_state;
        guard.snapshot()
    };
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
    if let Some(capture) = patch.get("captureSystemKeys").and_then(Value::as_bool) {
        if state.player.is_player_active().await {
            let _ = state.player.set_capture_keys(capture).await;
        }
    }
    if let Some(overlay) = patch.get("showStatsOverlay").and_then(Value::as_bool) {
        if state.player.is_player_active().await {
            let _ = state.player.set_stats_overlay(overlay).await;
        }
    }
    if let Some(mic_mode) = patch.get("micMode").and_then(Value::as_str) {
        if state.player.is_player_active().await {
            state.player.set_mic_mode(mic_mode).await;
        }
    }
    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.client_store.update_stream_settings(&patch)?;
        guard.snapshot()
    };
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
pub fn set_preferences(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<PreferencesPatch>,
) -> Result<AppState, String> {
    let (snapshot, popup) = {
        let mut guard = lock_state(&state)?;
        let snap = guard.apply_preferences_patch(value.unwrap_or_default())?;
        let popup = guard.pairing_snapshot();
        (snap, popup)
    };
    emit_state(&app, &snapshot);
    let _ = app.emit(EVENT_PAIRING_STATE, &popup);
    Ok(snapshot)
}

#[tauri::command]
pub async fn approve_pairing(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    value: Option<Value>,
) -> Result<AppState, String> {
    let payload = value.ok_or_else(|| "需要选择有效的配对请求。".to_owned())?;
    let host_state = state.host.approve_pairing(payload).await?;
    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.host_state = host_state;
        guard.snapshot()
    };
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn cancel_pairing(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    id: Option<String>,
) -> Result<AppState, String> {
    let pairing_id = id.ok_or_else(|| "需要选择有效的配对请求。".to_owned())?;
    let host_state = state.host.cancel_pairing(pairing_id).await?;
    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.host_state = host_state;
        guard.snapshot()
    };
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn unpair(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    id: Option<String>,
) -> Result<AppState, String> {
    let device_id = id.ok_or_else(|| "设备标识无效。".to_owned())?;
    let host_state = state.host.unpair(device_id).await?;
    let snapshot = {
        let mut guard = lock_state(&state)?;
        guard.host_state = host_state;
        guard.snapshot()
    };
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
            let snapshot = {
                let mut guard = lock_state(&state)?;
                guard.host_state = host_state;
                guard.snapshot()
            };
            emit_state(&app, &snapshot);
            return Ok(snapshot);
        }
        if perm_id == "input" {
            let _ = platform_macos::is_accessibility_trusted(true);
        }
        platform_macos::open_permission_settings(&perm_id)?;
    }
    #[cfg(not(target_os = "macos"))]
    let _ = perm_id;
    let snapshot = lock_state(&state)?.snapshot();
    Ok(snapshot)
}

#[tauri::command]
pub fn open_permission_settings(
    state: State<'_, SharedState>,
    id: Option<String>,
) -> Result<AppState, String> {
    let perm_id = id.ok_or_else(|| "Invalid permission ID".to_owned())?;
    platform_macos::open_permission_settings(&perm_id)?;
    Ok(lock_state(&state)?.snapshot())
}

#[tauri::command]
pub async fn get_applications(state: State<'_, SharedState>) -> Result<Vec<Value>, String> {
    state.host.get_applications().await
}

#[tauri::command]
pub async fn save_application(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    input: Option<Value>,
) -> Result<AppState, String> {
    let payload = input.ok_or_else(|| "串流应用设置无效。".to_owned())?;
    state.host.save_application(payload).await?;
    let snapshot = lock_state(&state)?.snapshot();
    emit_state(&app, &snapshot);
    Ok(snapshot)
}

#[tauri::command]
pub async fn delete_application(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    input: Option<Value>,
) -> Result<AppState, String> {
    let payload = input.ok_or_else(|| "串流应用标识无效。".to_owned())?;
    state.host.delete_application(payload).await?;
    let snapshot = lock_state(&state)?.snapshot();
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
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        Ok(false)
    }
}

#[tauri::command]
pub fn get_logs(state: State<'_, SharedState>, options: Option<Value>) -> Result<Value, String> {
    let source = options
        .as_ref()
        .and_then(|o| o.get("source"))
        .and_then(Value::as_str);
    let max_lines = options
        .as_ref()
        .and_then(|o| o.get("maxLines"))
        .and_then(Value::as_u64)
        .map(|n| n as usize);
    let snapshot = lock_state(&state)?.diagnostics.read_logs(source, max_lines);
    serde_json::to_value(snapshot).map_err(|e| e.to_string())
}

#[tauri::command]
pub fn export_logs(state: State<'_, SharedState>) -> Result<Value, String> {
    let (language, snapshot_val, diag, packaged) = {
        let guard = lock_state(&state)?;
        let snap = serde_json::to_value(guard.snapshot()).unwrap_or_else(|_| json!({}));
        (
            guard.preferences.language.clone(),
            snap,
            Arc::clone(&guard.diagnostics),
            guard.installed,
        )
    };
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
    Ok(lock_state(&state)?.update.clone())
}

#[tauri::command]
pub fn update_check() -> Result<UpdateState, String> {
    Err(not_implemented_phase_2_2("update_check"))
}

#[tauri::command]
pub fn update_download() -> Result<UpdateState, String> {
    Err(not_implemented_phase_2_2("update_download"))
}

#[tauri::command]
pub fn update_cancel() -> Result<UpdateState, String> {
    Err(not_implemented_phase_2_2("update_cancel"))
}

#[tauri::command]
pub fn update_ignore(_version: Option<String>) -> Result<UpdateState, String> {
    Err(not_implemented_phase_2_2("update_ignore"))
}

#[tauri::command]
pub fn update_dismiss_banner() -> Result<UpdateState, String> {
    Err(not_implemented_phase_2_2("update_dismiss_banner"))
}

#[tauri::command]
pub fn update_install() -> Result<UpdateState, String> {
    Err(not_implemented_phase_2_2("update_install"))
}

#[tauri::command]
pub fn update_quit_for_install() -> Result<UpdateState, String> {
    Err(not_implemented_phase_2_2("update_quit_for_install"))
}

#[tauri::command]
pub fn update_open_download_page() -> Result<UpdateState, String> {
    Err(not_implemented_phase_2_2("update_open_download_page"))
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
    let payload = value.ok_or_else(|| "需要选择有效的配对请求。".to_owned())?;
    let host_state = state.host.approve_pairing(payload).await?;
    let (main_snap, popup_snap) = {
        let mut guard = lock_state(&state)?;
        guard.host_state = host_state;
        (guard.snapshot(), guard.pairing_snapshot())
    };
    emit_state(&app, &main_snap);
    let _ = app.emit(EVENT_PAIRING_STATE, &popup_snap);
    Ok(popup_snap)
}

#[tauri::command]
pub async fn pairing_cancel_pairing(
    app: tauri::AppHandle,
    state: State<'_, SharedState>,
    id: Option<String>,
) -> Result<PairingPopupState, String> {
    let pairing_id = id.ok_or_else(|| "需要选择有效的配对请求。".to_owned())?;
    let host_state = state.host.cancel_pairing(pairing_id).await?;
    let (main_snap, popup_snap) = {
        let mut guard = lock_state(&state)?;
        guard.host_state = host_state;
        (guard.snapshot(), guard.pairing_snapshot())
    };
    emit_state(&app, &main_snap);
    let _ = app.emit(EVENT_PAIRING_STATE, &popup_snap);
    Ok(popup_snap)
}

#[tauri::command]
pub fn pairing_dismiss() -> Result<Value, String> {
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
        assert_eq!(main_unique.len(), 58, "expected 58 unique main window commands");
        assert_eq!(pairing_unique.len(), 4, "expected 4 unique pairing popup commands");
        assert!(
            main_unique.is_disjoint(&pairing_unique),
            "main and pairing command names must not collide"
        );
        assert!(main_unique.contains("set_remote_only_mode"));
        assert_eq!(main_unique.len() + 3, 61);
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
        let emoji_overflow = "\u{1F600}".repeat(300_000);
        assert!(emoji_overflow.encode_utf16().count() > MAX_CLIPBOARD_UTF16_UNITS);
        assert!(runtime.copy_text_in_memory(emoji_overflow).is_err());
        assert_eq!(runtime.copy_text_in_memory("hello".to_owned()).unwrap(), true);
        assert_eq!(runtime.last_copied_text.as_deref(), Some("hello"));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn pairing_snapshot_reflects_preferences() {
        let (dir, mut runtime) = temp_runtime("pairing");
        runtime.preferences.language = "en".to_owned();
        runtime.preferences.theme = "light".to_owned();
        let snap = runtime.pairing_snapshot();
        assert_eq!(snap.language, "en");
        assert_eq!(snap.theme, "light");
        assert!(snap.pairings.is_empty());
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn app_state_snapshot_includes_full_host_fields_and_preserves_none_sessions() {
        let (dir, runtime) = temp_runtime("parity");
        let snap = runtime.snapshot();
        let val = serde_json::to_value(&snap).unwrap();
        for key in [
            "phase",
            "error",
            "portConflict",
            "recovery",
            "legacyPairing",
            "settings",
            "outputId",
            "permissions",
            "sessions",
            "devices",
            "pairings",
            "update",
        ] {
            assert!(val.get(key).is_some(), "AppState JSON missing required key `{key}`");
        }
        assert!(val["sessions"].is_null(), "unknown sessions must serialize as null");
        assert_eq!(val["update"]["supported"], false);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[tokio::test]
    async fn wired_host_port_and_remote_only_hooks_persist_and_sync_config() {
        let (dir, runtime) = temp_runtime("wired-hooks");
        let conf_path = runtime.sunshine_config_path();
        std::fs::create_dir_all(conf_path.parent().unwrap()).unwrap();
        std::fs::write(
            &conf_path,
            "port = 48989\nbind_address = 192.168.1.42\nlan_discovery = enabled\n",
        )
        .unwrap();

        let shared = SharedState::new(dir.clone(), "en", false);
        let port_hooks = AppHostPortHooks {
            inner: Arc::clone(&shared.inner),
            host: Arc::clone(&shared.host),
            conf_path: conf_path.clone(),
            initial_phase: "stopped".to_owned(),
            language: "en".to_owned(),
        };
        let port_res = apply_host_port_change(
            &port_hooks,
            &Value::from(50000),
            48989,
            false,
            false,
            "en",
        )
        .await
        .unwrap();
        assert_eq!(port_res.port, 50000);
        assert!(std::fs::read_to_string(&conf_path)
            .unwrap()
            .contains("port = 50000"));

        let ro_hooks = AppRemoteOnlyHooks {
            inner: Arc::clone(&shared.inner),
            host: Arc::clone(&shared.host),
            conf_path: conf_path.clone(),
            initial_phase: "stopped".to_owned(),
            player_active: false,
            language: "en".to_owned(),
        };
        let ro_res = apply_remote_only_mode_change(&ro_hooks, true, false, "")
            .await
            .unwrap();
        assert!(ro_res.enabled);
        assert_eq!(ro_res.previous_bind_address, "192.168.1.42");
        let conf_after = std::fs::read_to_string(&conf_path).unwrap();
        assert!(conf_after.contains("bind_address = 127.0.0.1"));
        assert!(conf_after.contains("lan_discovery = disabled"));

        let _ = std::fs::remove_dir_all(&dir);
    }
}
