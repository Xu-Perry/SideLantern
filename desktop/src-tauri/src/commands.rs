//! Typed IPC command registry mirroring the live Electron preload contract (66 endpoints).
//!
//! Phase 2.0 implements stateful stubs for `get_state`, `update_get_state`,
//! `set_preferences`, `copy_text`, `pairing_get_state`, and `pairing_dismiss`,
//! and returns descriptive Phase 2.0 errors for commands wired in Phases 2.1/2.2.

use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::sync::Mutex;
use tauri::State;

use crate::i18n;

/// Default Sunshine streaming base port.
pub const DEFAULT_HOST_PORT: u16 = 47989;

/// Event emitted to the main window when full application state changes.
pub const EVENT_STATE: &str = "side-lantern:state";
/// Event emitted to the main window when updater state changes.
pub const EVENT_UPDATE_STATE: &str = "side-lantern:update-state";
/// Event emitted to the main window to open or focus a pairing prompt.
pub const EVENT_OPEN_PAIRING_PROMPT: &str = "side-lantern:open-pairing-prompt";
/// Event emitted to the pairing popup window when its queue state changes.
pub const EVENT_PAIRING_STATE: &str = "side-lantern-pairing:state";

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

/// User preferences persisted across sessions.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct Preferences {
    pub theme: String,
    pub language: String,
    pub launch_at_login: bool,
    pub pairing_popup_enabled: bool,
    pub remote_only_mode: bool,
}

impl Default for Preferences {
    fn default() -> Self {
        Self {
            theme: "system".to_owned(),
            language: "zh-CN".to_owned(),
            launch_at_login: false,
            pairing_popup_enabled: true,
            remote_only_mode: false,
        }
    }
}

/// Partial update accepted by `set_preferences`.
#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PreferencesPatch {
    pub theme: Option<String>,
    pub language: Option<String>,
    pub launch_at_login: Option<bool>,
    pub pairing_popup_enabled: Option<bool>,
    pub remote_only_mode: Option<bool>,
}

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
            supported: true,
            banner_dismissed: false,
        }
    }
}

/// Snapshot returned to the main window (`window.sideLantern.getState`).
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct AppState {
    pub phase: String,
    pub error: Option<String>,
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
    pub sessions: Vec<Value>,
    pub devices: Vec<Value>,
    pub player: Value,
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

/// In-memory runtime state held inside Tauri managed state during Phase 2.0.
#[derive(Debug, Default)]
pub struct RuntimeState {
    pub preferences: Preferences,
    pub update: UpdateState,
    pub last_copied_text: Option<String>,
    pub focus_nonce: u64,
}

impl RuntimeState {
    /// Builds an `AppState` snapshot matching the Electron renderer contract.
    pub fn snapshot(&self) -> AppState {
        AppState {
            phase: "stopped".to_owned(),
            error: None,
            mac_app_path: String::new(),
            preferences: self.preferences.clone(),
            remote_only_mode: self.preferences.remote_only_mode,
            display: json!({
                "available": false,
                "detected": false,
                "enabled": false
            }),
            virtual_mic: json!({
                "supported": false,
                "installed": false,
                "bundled": false
            }),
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
            allow_remote_control: false,
            migrated_from_legacy_host: false,
            client_settings: json!({}),
            recent_host_id: None,
            remote_devices: Vec::new(),
            pairings: Vec::new(),
            sessions: Vec::new(),
            devices: Vec::new(),
            player: json!({ "phase": "idle" }),
            platform: node_platform_name().to_owned(),
            hostname: "SideLantern".to_owned(),
            local_device_name: "SideLantern".to_owned(),
            address: String::new(),
            host_port: DEFAULT_HOST_PORT,
            default_host_port: DEFAULT_HOST_PORT,
            management_port: DEFAULT_HOST_PORT + 1,
            version: env!("CARGO_PKG_VERSION").to_owned(),
            update: self.update.clone(),
        }
    }

    /// Builds a `PairingPopupState` snapshot matching the pairing popup contract.
    pub fn pairing_snapshot(&self) -> PairingPopupState {
        PairingPopupState {
            phase: "stopped".to_owned(),
            pairings: Vec::new(),
            focus_pairing_id: None,
            focus_nonce: self.focus_nonce,
            language: self.preferences.language.clone(),
            theme: self.preferences.theme.clone(),
            platform: node_platform_name().to_owned(),
        }
    }

    /// Applies a validated preferences patch and returns the updated state snapshot.
    pub fn apply_preferences_patch(&mut self, patch: PreferencesPatch) -> AppState {
        if let Some(theme) = patch.theme {
            if matches!(theme.as_str(), "system" | "light" | "dark") {
                self.preferences.theme = theme;
            }
        }
        if let Some(language) = patch.language {
            self.preferences.language = i18n::normalize_language(&language).to_owned();
        }
        if let Some(launch_at_login) = patch.launch_at_login {
            self.preferences.launch_at_login = launch_at_login;
        }
        if let Some(pairing_popup_enabled) = patch.pairing_popup_enabled {
            self.preferences.pairing_popup_enabled = pairing_popup_enabled;
        }
        if let Some(remote_only_mode) = patch.remote_only_mode {
            self.preferences.remote_only_mode = remote_only_mode;
        }
        self.snapshot()
    }

    /// Validates and records clipboard copy payload (matching Electron's 512 KiB guard).
    pub fn copy_text_stub(&mut self, value: String) -> Result<bool, String> {
        if value.is_empty() || value.len() > 512 * 1024 {
            return Err("Invalid clipboard payload.".to_owned());
        }
        self.last_copied_text = Some(value);
        Ok(true)
    }
}

/// Thread-safe wrapper managed by Tauri.
#[derive(Debug, Default)]
pub struct SharedState(pub Mutex<RuntimeState>);

fn node_platform_name() -> &'static str {
    if cfg!(target_os = "macos") {
        "darwin"
    } else if cfg!(target_os = "windows") {
        "win32"
    } else {
        std::env::consts::OS
    }
}

fn not_implemented(command: &str) -> String {
    format!("Command `{command}` is scaffolded in Phase 2.0 and will be implemented in Phase 2.1/2.2.")
}

fn lock_state<'a>(state: &'a State<'_, SharedState>) -> Result<std::sync::MutexGuard<'a, RuntimeState>, String> {
    state.0.lock().map_err(|_| "Application state lock poisoned.".to_owned())
}

#[tauri::command]
pub fn get_state(state: State<'_, SharedState>) -> Result<AppState, String> {
    Ok(lock_state(&state)?.snapshot())
}

#[tauri::command]
pub fn start_host() -> Result<AppState, String> {
    Err(not_implemented("start_host"))
}

#[tauri::command]
pub fn stop_host() -> Result<AppState, String> {
    Err(not_implemented("stop_host"))
}

#[tauri::command]
pub fn restart_host() -> Result<AppState, String> {
    Err(not_implemented("restart_host"))
}

#[tauri::command]
pub fn set_allow_remote_control(_value: Option<bool>) -> Result<AppState, String> {
    Err(not_implemented("set_allow_remote_control"))
}

#[tauri::command]
pub fn reveal_app_in_finder() -> Result<bool, String> {
    Err(not_implemented("reveal_app_in_finder"))
}

#[tauri::command]
pub fn start_app_drag() -> Result<(), String> {
    Err(not_implemented("start_app_drag"))
}

#[tauri::command]
pub fn save_settings(_value: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("save_settings"))
}

#[tauri::command]
pub fn set_host_port(_value: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("set_host_port"))
}

#[tauri::command]
pub fn set_remote_only_mode(_value: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("set_remote_only_mode"))
}

#[tauri::command]
pub fn apply_virtual_display(_value: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("apply_virtual_display"))
}

#[tauri::command]
pub fn install_virtual_mic() -> Result<AppState, String> {
    Err(not_implemented("install_virtual_mic"))
}

#[tauri::command]
pub fn uninstall_virtual_mic() -> Result<AppState, String> {
    Err(not_implemented("uninstall_virtual_mic"))
}

#[tauri::command]
pub fn set_remote_access_enabled(_value: Option<bool>) -> Result<AppState, String> {
    Err(not_implemented("set_remote_access_enabled"))
}

#[tauri::command]
pub fn set_remote_access_listen_port(_value: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("set_remote_access_listen_port"))
}

#[tauri::command]
pub fn login_remote_access() -> Result<AppState, String> {
    Err(not_implemented("login_remote_access"))
}

#[tauri::command]
pub fn logout_remote_access() -> Result<AppState, String> {
    Err(not_implemented("logout_remote_access"))
}

#[tauri::command]
pub fn easytier_set_enabled(_value: Option<bool>) -> Result<AppState, String> {
    Err(not_implemented("easytier_set_enabled"))
}

#[tauri::command]
pub fn easytier_get_invite() -> Result<String, String> {
    Err(not_implemented("easytier_get_invite"))
}

#[tauri::command]
pub fn easytier_import_invite(_token: Option<String>) -> Result<AppState, String> {
    Err(not_implemented("easytier_import_invite"))
}

#[tauri::command]
pub fn easytier_regenerate() -> Result<AppState, String> {
    Err(not_implemented("easytier_regenerate"))
}

#[tauri::command]
pub fn easytier_set_peers(_peers: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("easytier_set_peers"))
}

#[tauri::command]
pub fn easytier_set_listen_port(_port: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("easytier_set_listen_port"))
}

#[tauri::command]
pub fn probe_tailscale_host(_value: Option<Value>) -> Result<Value, String> {
    Err(not_implemented("probe_tailscale_host"))
}

#[tauri::command]
pub fn warmup_remote_devices() -> Result<bool, String> {
    Err(not_implemented("warmup_remote_devices"))
}

#[tauri::command]
pub fn refresh_remote_devices() -> Result<AppState, String> {
    Err(not_implemented("refresh_remote_devices"))
}

#[tauri::command]
pub fn add_remote_host(_value: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("add_remote_host"))
}

#[tauri::command]
pub fn remove_remote_host(_id: Option<String>) -> Result<AppState, String> {
    Err(not_implemented("remove_remote_host"))
}

#[tauri::command]
pub fn pair_remote_host(_value: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("pair_remote_host"))
}

#[tauri::command]
pub fn cancel_remote_pairing() -> Result<AppState, String> {
    Err(not_implemented("cancel_remote_pairing"))
}

#[tauri::command]
pub fn unpair_remote_host(_id: Option<String>) -> Result<AppState, String> {
    Err(not_implemented("unpair_remote_host"))
}

#[tauri::command]
pub fn get_remote_host_details(_id: Option<String>) -> Result<Value, String> {
    Err(not_implemented("get_remote_host_details"))
}

#[tauri::command]
pub fn start_remote_stream(_value: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("start_remote_stream"))
}

#[tauri::command]
pub fn stop_remote_stream(_value: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("stop_remote_stream"))
}

#[tauri::command]
pub fn set_client_stream_settings(_value: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("set_client_stream_settings"))
}

#[tauri::command]
pub fn copy_text(state: State<'_, SharedState>, value: Option<String>) -> Result<bool, String> {
    let text = value.ok_or_else(|| "Invalid clipboard payload.".to_owned())?;
    lock_state(&state)?.copy_text_stub(text)
}

#[tauri::command]
pub fn set_preferences(
    state: State<'_, SharedState>,
    value: Option<PreferencesPatch>,
) -> Result<AppState, String> {
    Ok(lock_state(&state)?.apply_preferences_patch(value.unwrap_or_default()))
}

#[tauri::command]
pub fn approve_pairing(_value: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("approve_pairing"))
}

#[tauri::command]
pub fn cancel_pairing(_id: Option<String>) -> Result<AppState, String> {
    Err(not_implemented("cancel_pairing"))
}

#[tauri::command]
pub fn unpair(_id: Option<String>) -> Result<AppState, String> {
    Err(not_implemented("unpair"))
}

#[tauri::command]
pub fn request_permission(_id: Option<String>) -> Result<AppState, String> {
    Err(not_implemented("request_permission"))
}

#[tauri::command]
pub fn open_permission_settings(_id: Option<String>) -> Result<AppState, String> {
    Err(not_implemented("open_permission_settings"))
}

#[tauri::command]
pub fn get_applications() -> Result<Vec<Value>, String> {
    Err(not_implemented("get_applications"))
}

#[tauri::command]
pub fn save_application(_input: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("save_application"))
}

#[tauri::command]
pub fn delete_application(_input: Option<Value>) -> Result<AppState, String> {
    Err(not_implemented("delete_application"))
}

#[tauri::command]
pub fn open_logs() -> Result<bool, String> {
    Err(not_implemented("open_logs"))
}

#[tauri::command]
pub fn get_logs(_options: Option<Value>) -> Result<Value, String> {
    Err(not_implemented("get_logs"))
}

#[tauri::command]
pub fn export_logs() -> Result<Value, String> {
    Err(not_implemented("export_logs"))
}

#[tauri::command]
pub fn pick_cover_image(_current: Option<String>) -> Result<Option<String>, String> {
    Err(not_implemented("pick_cover_image"))
}

#[tauri::command]
pub fn update_get_state(state: State<'_, SharedState>) -> Result<UpdateState, String> {
    Ok(lock_state(&state)?.update.clone())
}

#[tauri::command]
pub fn update_check() -> Result<UpdateState, String> {
    Err(not_implemented("update_check"))
}

#[tauri::command]
pub fn update_download() -> Result<UpdateState, String> {
    Err(not_implemented("update_download"))
}

#[tauri::command]
pub fn update_cancel() -> Result<UpdateState, String> {
    Err(not_implemented("update_cancel"))
}

#[tauri::command]
pub fn update_ignore(_version: Option<String>) -> Result<UpdateState, String> {
    Err(not_implemented("update_ignore"))
}

#[tauri::command]
pub fn update_dismiss_banner() -> Result<UpdateState, String> {
    Err(not_implemented("update_dismiss_banner"))
}

#[tauri::command]
pub fn update_install() -> Result<UpdateState, String> {
    Err(not_implemented("update_install"))
}

#[tauri::command]
pub fn update_quit_for_install() -> Result<UpdateState, String> {
    Err(not_implemented("update_quit_for_install"))
}

#[tauri::command]
pub fn update_open_download_page() -> Result<UpdateState, String> {
    Err(not_implemented("update_open_download_page"))
}

#[tauri::command]
pub fn pairing_get_state(state: State<'_, SharedState>) -> Result<PairingPopupState, String> {
    Ok(lock_state(&state)?.pairing_snapshot())
}

#[tauri::command]
pub fn pairing_approve_pairing(_value: Option<Value>) -> Result<PairingPopupState, String> {
    Err(not_implemented("pairing_approve_pairing"))
}

#[tauri::command]
pub fn pairing_cancel_pairing(_id: Option<String>) -> Result<PairingPopupState, String> {
    Err(not_implemented("pairing_cancel_pairing"))
}

#[tauri::command]
pub fn pairing_dismiss() -> Result<Value, String> {
    Ok(json!({ "dismissed": true }))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeSet;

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
        assert_eq!(main_unique.len() + 3, 61, "58 commands + 3 events = 61 window.sideLantern members");
        assert_eq!(pairing_unique.len() + 1, 5, "4 commands + 1 event = 5 window.sideLanternPairing members");
        assert_eq!(EVENT_STATE, "side-lantern:state");
        assert_eq!(EVENT_UPDATE_STATE, "side-lantern:update-state");
        assert_eq!(EVENT_OPEN_PAIRING_PROMPT, "side-lantern:open-pairing-prompt");
        assert_eq!(EVENT_PAIRING_STATE, "side-lantern-pairing:state");
    }

    #[test]
    fn preferences_patch_updates_state_and_normalizes_language() {
        let mut runtime = RuntimeState::default();
        let updated = runtime.apply_preferences_patch(PreferencesPatch {
            theme: Some("dark".to_owned()),
            language: Some("fr-FR".to_owned()),
            launch_at_login: Some(true),
            pairing_popup_enabled: Some(false),
            remote_only_mode: Some(true),
        });
        assert_eq!(updated.preferences.theme, "dark");
        assert_eq!(updated.preferences.language, "en");
        assert!(updated.preferences.launch_at_login);
        assert!(!updated.preferences.pairing_popup_enabled);
        assert!(updated.preferences.remote_only_mode);
        assert!(updated.remote_only_mode);

        let ignored = runtime.apply_preferences_patch(PreferencesPatch {
            theme: Some("invalid-theme".to_owned()),
            ..Default::default()
        });
        assert_eq!(ignored.preferences.theme, "dark");
        assert_eq!(ignored.host_port, DEFAULT_HOST_PORT);
        assert_eq!(ignored.management_port, DEFAULT_HOST_PORT + 1);
    }

    #[test]
    fn copy_text_stub_validates_bounds() {
        let mut runtime = RuntimeState::default();
        assert!(runtime.copy_text_stub(String::new()).is_err());
        assert!(runtime.copy_text_stub("a".repeat(512 * 1024 + 1)).is_err());
        assert_eq!(runtime.copy_text_stub("hello".to_owned()).unwrap(), true);
        assert_eq!(runtime.last_copied_text.as_deref(), Some("hello"));
    }

    #[test]
    fn pairing_snapshot_reflects_preferences() {
        let mut runtime = RuntimeState::default();
        runtime.preferences.language = "en".to_owned();
        runtime.preferences.theme = "light".to_owned();
        let snap = runtime.pairing_snapshot();
        assert_eq!(snap.language, "en");
        assert_eq!(snap.theme, "light");
        assert!(snap.pairings.is_empty());
    }
}
