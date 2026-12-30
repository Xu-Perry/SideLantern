//! User preferences validation, host port resolution, and atomic JSON persistence.
//!
//! Mirrors `desktop/lib/preferences.cjs`.

use crate::i18n;
use ring::rand::{SecureRandom, SystemRandom};
use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::fs;
use std::io::Write;
use std::path::{Path, PathBuf};

/// Default Sunshine streaming base port for installed builds.
pub const DEFAULT_HOST_PORT: u16 = 47989;
/// Default streaming base port for unpackaged/coexistence test builds.
pub const COEXIST_HOST_PORT: u16 = 48989;
/// Minimum allowed Sunshine base port.
pub const MIN_HOST_PORT: u16 = 1029;
/// Maximum allowed Sunshine base port.
pub const MAX_HOST_PORT: u16 = 65514;
/// Port separation required between dev/test instances and the default port.
pub const DEV_PORT_ISOLATION_RADIUS: i32 = 32;
/// Reserved LAN discovery UDP port.
pub const DISCOVERY_PORT: u16 = 47980;
/// Ports reserved for LAN discovery (`DISCOVERY_PORT - 21`, `DISCOVERY_PORT`, `DISCOVERY_PORT + 5`).
pub const RESERVED_HOST_PORTS: [u16; 3] = [
    DISCOVERY_PORT - 21,
    DISCOVERY_PORT,
    DISCOVERY_PORT + 5,
];

/// Returns `true` when `port` collides with a reserved discovery port.
pub fn is_reserved_host_port(port: u16) -> bool {
    RESERVED_HOST_PORTS.contains(&port)
}

/// Returns `true` when `port` is within the valid Sunshine range and not reserved.
pub fn is_valid_host_port(port: u16) -> bool {
    (MIN_HOST_PORT..=MAX_HOST_PORT).contains(&port) && !is_reserved_host_port(port)
}

/// Parses a numeric or string port value and validates range, reserved ports, and dev isolation.
pub fn validate_host_port_value(
    raw: &Value,
    installed: bool,
    language: &str,
) -> Result<u16, String> {
    let parsed: Option<i64> = match raw {
        Value::Number(n) => n.as_i64(),
        Value::String(s) => {
            let trimmed = s.trim();
            if trimmed.is_empty() {
                None
            } else {
                trimmed.parse::<i64>().ok()
            }
        }
        _ => None,
    };

    let Some(numeric) = parsed else {
        return Err(i18n::translate(language, "hostPortRangeInvalid").to_owned());
    };
    if numeric < i64::from(MIN_HOST_PORT) || numeric > i64::from(MAX_HOST_PORT) {
        return Err(i18n::translate(language, "hostPortRangeInvalid").to_owned());
    }
    let port = numeric as u16;
    if is_reserved_host_port(port) {
        let port_str = DISCOVERY_PORT.to_string();
        return Err(i18n::translate_with(
            language,
            "hostPortReservedDiscovery",
            &[("port", &port_str)],
        ));
    }
    if !installed && (i32::from(port) - i32::from(DEFAULT_HOST_PORT)).abs() < DEV_PORT_ISOLATION_RADIUS
    {
        return Err("测试实例需要一组与 Sunshine 默认端口（47989）独立的端口。".to_owned());
    }
    Ok(port)
}

/// Validates a typed integer host port.
pub fn validate_host_port(port: u16, installed: bool, language: &str) -> Result<u16, String> {
    validate_host_port_value(&Value::from(port), installed, language)
}

/// Resolves the active host port from preferences, install mode, and optional env override.
pub fn resolve_active_host_port(
    installed: bool,
    preferences: Option<&Preferences>,
    env_test_port: Option<&str>,
) -> u16 {
    if let Some(preferred) = preferences.and_then(|p| p.host_port) {
        if is_valid_host_port(preferred)
            && (installed
                || (i32::from(preferred) - i32::from(DEFAULT_HOST_PORT)).abs()
                    >= DEV_PORT_ISOLATION_RADIUS)
        {
            return preferred;
        }
    }
    if installed {
        return DEFAULT_HOST_PORT;
    }
    let fallback = env_test_port
        .and_then(|s| s.trim().parse::<u16>().ok())
        .unwrap_or(COEXIST_HOST_PORT);
    if is_valid_host_port(fallback) {
        fallback
    } else {
        COEXIST_HOST_PORT
    }
}

/// Maps an ordered list of system preferred locales to `"zh-CN"` or `"en"`.
pub fn language_from_system(preferred_languages: &[impl AsRef<str>]) -> &'static str {
    for language in preferred_languages {
        let lower = language.as_ref().to_lowercase();
        let prefix = lower.split(['-', '_']).next().unwrap_or("");
        if prefix == "zh" {
            return "zh-CN";
        }
        if prefix == "en" {
            return "en";
        }
    }
    "en"
}

/// Persisted progress state for the macOS permission onboarding guide.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct PermissionGuide {
    pub step: u8,
    pub complete: bool,
}

impl PermissionGuide {
    /// Validates step range (`0..=4`) and completion invariant (`complete => step == 4`).
    pub fn is_valid(&self) -> bool {
        self.step <= 4 && (!self.complete || self.step == 4)
    }
}

/// Valid values for `Preferences::handheld_mode`.
pub const VALID_HANDHELD_MODES: &[&str] = &["auto", "on", "off"];

/// User preferences persisted in `preferences.json`.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct Preferences {
    pub theme: String,
    #[serde(default)]
    pub language: String,
    pub launch_at_login: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub permission_guide: Option<PermissionGuide>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub host_port: Option<u16>,
    #[serde(default = "default_true")]
    pub pairing_popup_enabled: bool,
    #[serde(default)]
    pub remote_only_mode: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub remote_only_previous_bind_address: Option<String>,
    #[serde(default = "default_true")]
    pub pre_login_enabled: bool,
    #[serde(default)]
    pub prevent_sleep: bool,
    #[serde(default = "default_handheld_mode")]
    pub handheld_mode: String,
}

fn default_true() -> bool {
    true
}

fn default_handheld_mode() -> String {
    "auto".to_owned()
}

impl Default for Preferences {
    fn default() -> Self {
        Self {
            theme: "system".to_owned(),
            language: "zh-CN".to_owned(),
            launch_at_login: false,
            permission_guide: None,
            host_port: None,
            pairing_popup_enabled: true,
            remote_only_mode: false,
            remote_only_previous_bind_address: None,
            pre_login_enabled: true,
            prevent_sleep: false,
            handheld_mode: default_handheld_mode(),
        }
    }
}

/// Partial update accepted by `set_preferences`.
#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct PreferencesPatch {
    pub theme: Option<String>,
    pub language: Option<String>,
    pub launch_at_login: Option<bool>,
    pub permission_guide: Option<PermissionGuide>,
    pub host_port: Option<u16>,
    pub pairing_popup_enabled: Option<bool>,
    pub remote_only_mode: Option<bool>,
    pub remote_only_previous_bind_address: Option<String>,
    pub pre_login_enabled: Option<bool>,
    pub prevent_sleep: Option<bool>,
    pub handheld_mode: Option<String>,
}

/// Validates a complete `Preferences` struct, matching `desktop/lib/preferences.cjs`.
pub fn validate_preferences(value: &Preferences, default_language: &str) -> Result<Preferences, String> {
    let language = if value.language.is_empty() {
        default_language
    } else {
        value.language.as_str()
    };
    if !matches!(value.theme.as_str(), "system" | "light" | "dark")
        || !matches!(language, "zh-CN" | "en")
    {
        return Err("无效的应用设置。".to_owned());
    }
    let permission_guide = match &value.permission_guide {
        Some(guide) => {
            if !guide.is_valid() {
                return Err("无效的应用设置。".to_owned());
            }
            Some(guide.clone())
        }
        None => None,
    };
    let host_port = match value.host_port {
        Some(port) => {
            if !is_valid_host_port(port) {
                return Err("无效的应用设置。".to_owned());
            }
            Some(port)
        }
        None => None,
    };
    let remote_only_previous_bind_address = value
        .remote_only_previous_bind_address
        .as_deref()
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .map(str::to_owned);

    let handheld_mode = {
        let normalized = value.handheld_mode.trim().to_ascii_lowercase();
        if !VALID_HANDHELD_MODES.contains(&normalized.as_str()) {
            return Err("无效的应用设置。".to_owned());
        }
        normalized
    };

    Ok(Preferences {
        theme: value.theme.clone(),
        language: language.to_owned(),
        launch_at_login: value.launch_at_login,
        permission_guide,
        host_port,
        pairing_popup_enabled: value.pairing_popup_enabled,
        remote_only_mode: value.remote_only_mode,
        remote_only_previous_bind_address,
        pre_login_enabled: value.pre_login_enabled,
        prevent_sleep: value.prevent_sleep,
        handheld_mode,
    })
}

/// Merges a `PreferencesPatch` onto `base` and validates the resulting preferences.
pub fn merge_and_validate_patch(
    base: &Preferences,
    patch: PreferencesPatch,
    default_language: &str,
) -> Result<Preferences, String> {
    let mut candidate = base.clone();
    if let Some(theme) = patch.theme {
        candidate.theme = theme;
    }
    if let Some(language) = patch.language {
        candidate.language = i18n::normalize_language(&language).to_owned();
    }
    if let Some(launch_at_login) = patch.launch_at_login {
        candidate.launch_at_login = launch_at_login;
    }
    if let Some(guide) = patch.permission_guide {
        candidate.permission_guide = Some(guide);
    }
    if let Some(host_port) = patch.host_port {
        candidate.host_port = Some(host_port);
    }
    if let Some(pairing_popup_enabled) = patch.pairing_popup_enabled {
        candidate.pairing_popup_enabled = pairing_popup_enabled;
    }
    if let Some(remote_only_mode) = patch.remote_only_mode {
        candidate.remote_only_mode = remote_only_mode;
    }
    if let Some(prev_bind) = patch.remote_only_previous_bind_address {
        let trimmed = prev_bind.trim();
        candidate.remote_only_previous_bind_address = if trimmed.is_empty() {
            None
        } else {
            Some(trimmed.to_owned())
        };
    }
    if let Some(pre_login_enabled) = patch.pre_login_enabled {
        candidate.pre_login_enabled = pre_login_enabled;
    }
    if let Some(prevent_sleep) = patch.prevent_sleep {
        candidate.prevent_sleep = prevent_sleep;
    }
    if let Some(handheld_mode) = patch.handheld_mode {
        candidate.handheld_mode = handheld_mode;
    }
    validate_preferences(&candidate, default_language)
}

/// Returns whether the pairing popup is enabled (defaults to `true`).
pub fn resolve_pairing_popup_enabled(preferences: Option<&Preferences>) -> bool {
    preferences.map(|p| p.pairing_popup_enabled).unwrap_or(true)
}

/// Returns whether Host remote-only mode is enabled.
pub fn resolve_remote_only_mode(preferences: Option<&Preferences>) -> bool {
    preferences.map(|p| p.remote_only_mode).unwrap_or(false)
}

/// Returns whether automatic system sleep prevention while hosting is enabled (defaults to `false`).
pub fn resolve_prevent_sleep(preferences: Option<&Preferences>) -> bool {
    preferences.map(|p| p.prevent_sleep).unwrap_or(false)
}

/// Returns whether Windows cold-boot pre-login streaming is enabled (defaults to `true`).
pub fn resolve_pre_login_enabled(preferences: Option<&Preferences>) -> bool {
    preferences.map(|p| p.pre_login_enabled).unwrap_or(true)
}

/// Returns the saved pre-remote-only custom bind address, trimmed.
pub fn resolve_remote_only_previous_bind_address(preferences: Option<&Preferences>) -> String {
    preferences
        .and_then(|p| p.remote_only_previous_bind_address.as_deref())
        .map(str::trim)
        .unwrap_or("")
        .to_owned()
}

/// Writes `content` to `path` atomically using a random temp file in the same directory.
pub(crate) fn write_file_atomic(path: &Path, content: &[u8]) -> Result<(), String> {
    if let Some(parent) = path.parent() {
        if !parent.as_os_str().is_empty() {
            fs::create_dir_all(parent)
                .map_err(|e| format!("Failed to create directory {}: {e}", parent.display()))?;
        }
    }
    let mut nonce = [0u8; 8];
    SystemRandom::new()
        .fill(&mut nonce)
        .map_err(|_| "Failed to generate random temp suffix.".to_owned())?;
    let mut tmp_name = path
        .file_name()
        .map(|n| n.to_os_string())
        .unwrap_or_default();
    tmp_name.push(format!(".{}.tmp", hex::encode(nonce)));
    let tmp_path = path.with_file_name(tmp_name);

    let write_res = (|| -> std::io::Result<()> {
        let mut opts = fs::OpenOptions::new();
        opts.write(true).create_new(true);
        #[cfg(unix)]
        {
            use std::os::unix::fs::OpenOptionsExt;
            opts.mode(0o600);
        }
        let mut file = opts.open(&tmp_path)?;
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            let _ = file.set_permissions(fs::Permissions::from_mode(0o600));
        }
        file.write_all(content)?;
        file.sync_all()?;
        Ok(())
    })();

    if let Err(err) = write_res {
        let _ = fs::remove_file(&tmp_path);
        return Err(format!("Failed to write temp file {}: {err}", tmp_path.display()));
    }

    if let Err(err) = fs::rename(&tmp_path, path) {
        let _ = fs::remove_file(&tmp_path);
        return Err(format!("Failed to rename {} to {}: {err}", tmp_path.display(), path.display()));
    }
    Ok(())
}

/// File-backed preferences store inside `userData`.
#[derive(Debug, Clone)]
pub struct PreferencesStore {
    file_path: PathBuf,
    default_language: String,
}

impl PreferencesStore {
    /// Creates a store rooted at `<data_dir>/preferences.json`.
    pub fn new(data_dir: impl Into<PathBuf>, default_language: impl Into<String>) -> Self {
        Self {
            file_path: data_dir.into().join("preferences.json"),
            default_language: i18n::normalize_language(&default_language.into()).to_owned(),
        }
    }

    /// Returns the path to `preferences.json`.
    pub fn file_path(&self) -> &Path {
        &self.file_path
    }

    /// Loads preferences from disk, falling back to safe defaults if missing or invalid.
    pub fn load(&self) -> Preferences {
        let fallback = Preferences {
            language: self.default_language.clone(),
            ..Preferences::default()
        };
        let Ok(raw) = fs::read_to_string(&self.file_path) else {
            return fallback;
        };
        let Ok(parsed) = serde_json::from_str::<Preferences>(&raw) else {
            return fallback;
        };
        validate_preferences(&parsed, &self.default_language).unwrap_or(fallback)
    }

    /// Atomically persists validated preferences to disk.
    pub fn save(&self, preferences: &Preferences) -> Result<Preferences, String> {
        let validated = validate_preferences(preferences, &self.default_language)?;
        let json = serde_json::to_vec_pretty(&validated)
            .map_err(|e| format!("Failed to serialize preferences: {e}"))?;
        write_file_atomic(&self.file_path, &json)?;
        Ok(validated)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{SystemTime, UNIX_EPOCH};

    fn temp_dir(label: &str) -> PathBuf {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-prefs-test-{label}-{nanos}"));
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn validates_host_ports_and_reserved_discovery_ports() {
        assert!(is_valid_host_port(DEFAULT_HOST_PORT));
        assert!(is_valid_host_port(COEXIST_HOST_PORT));
        assert!(!is_valid_host_port(DISCOVERY_PORT));
        assert!(!is_valid_host_port(DISCOVERY_PORT - 21));
        assert!(!is_valid_host_port(DISCOVERY_PORT + 5));
        assert!(!is_valid_host_port(1028));
        assert!(!is_valid_host_port(65515));

        assert_eq!(
            validate_host_port_value(&Value::from("48989"), false, "en").unwrap(),
            48989
        );
        assert!(validate_host_port(47989, false, "en").is_err());
        assert_eq!(validate_host_port(47989, true, "en").unwrap(), 47989);
        assert!(validate_host_port(47980, true, "en").is_err());
        assert!(validate_host_port_value(&Value::from(""), true, "en").is_err());
    }

    #[test]
    fn resolves_active_host_port_and_system_language() {
        let prefs = Preferences {
            host_port: Some(50000),
            ..Preferences::default()
        };
        assert_eq!(resolve_active_host_port(true, Some(&prefs), None), 50000);
        assert_eq!(resolve_active_host_port(false, None, Some("49989")), 49989);
        assert_eq!(resolve_active_host_port(false, None, Some("47980")), COEXIST_HOST_PORT);
        assert_eq!(resolve_active_host_port(true, None, None), DEFAULT_HOST_PORT);

        let dev_too_close = Preferences {
            host_port: Some(47990),
            ..Preferences::default()
        };
        assert_eq!(resolve_active_host_port(false, Some(&dev_too_close), None), COEXIST_HOST_PORT);

        assert_eq!(language_from_system(&["zh_TW", "en-US"]), "zh-CN");
        assert_eq!(language_from_system(&["fr-FR", "en-GB"]), "en");
        assert_eq!(language_from_system(&["ja-JP"]), "en");
    }

    #[test]
    fn validates_permission_guide_and_roundtrips_store() {
        let dir = temp_dir("store");
        let store = PreferencesStore::new(&dir, "zh-CN");
        let initial = store.load();
        assert_eq!(initial.language, "zh-CN");
        assert!(resolve_pairing_popup_enabled(Some(&initial)));
        assert!(!resolve_remote_only_mode(Some(&initial)));

        let invalid_guide = PreferencesPatch {
            permission_guide: Some(PermissionGuide {
                step: 2,
                complete: true,
            }),
            ..Default::default()
        };
        assert!(merge_and_validate_patch(&initial, invalid_guide, "zh-CN").is_err());

        let patched = merge_and_validate_patch(
            &initial,
            PreferencesPatch {
                theme: Some("dark".to_owned()),
                language: Some("en".to_owned()),
                permission_guide: Some(PermissionGuide {
                    step: 4,
                    complete: true,
                }),
                host_port: Some(51000),
                remote_only_mode: Some(true),
                remote_only_previous_bind_address: Some("  192.168.1.50  ".to_owned()),
                ..Default::default()
            },
            "zh-CN",
        )
        .unwrap();
        store.save(&patched).unwrap();

        let reloaded = store.load();
        assert_eq!(reloaded, patched);
        assert_eq!(
            resolve_remote_only_previous_bind_address(Some(&reloaded)),
            "192.168.1.50"
        );
        assert_eq!(
            reloaded.permission_guide,
            Some(PermissionGuide {
                step: 4,
                complete: true
            })
        );

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn loads_real_world_electron_preferences_json_without_data_loss() {
        let dir = temp_dir("electron-compat");
        let store = PreferencesStore::new(&dir, "en");

        let full_electron_json = r#"{
  "theme": "dark",
  "launchAtLogin": true,
  "language": "zh-CN",
  "permissionGuide": { "step": 4, "complete": true },
  "hostPort": 49100,
  "pairingPopupEnabled": false,
  "remoteOnlyMode": true,
  "remoteOnlyPreviousBindAddress": "192.168.10.5",
  "futureUnknownField": "ignored"
}"#;
        fs::write(store.file_path(), full_electron_json).unwrap();
        let loaded = store.load();
        assert_eq!(loaded.theme, "dark");
        assert!(loaded.launch_at_login);
        assert_eq!(loaded.language, "zh-CN");
        assert_eq!(
            loaded.permission_guide,
            Some(PermissionGuide {
                step: 4,
                complete: true
            })
        );
        assert_eq!(loaded.host_port, Some(49100));
        assert!(!loaded.pairing_popup_enabled);
        assert!(loaded.remote_only_mode);
        assert_eq!(
            loaded.remote_only_previous_bind_address.as_deref(),
            Some("192.168.10.5")
        );

        // Older Electron preferences.json omitting language and newer optional flags.
        let minimal_electron_json = r#"{
  "theme": "light",
  "launchAtLogin": true,
  "hostPort": 47989
}"#;
        fs::write(store.file_path(), minimal_electron_json).unwrap();
        let loaded_minimal = store.load();
        assert_eq!(loaded_minimal.theme, "light");
        assert!(loaded_minimal.launch_at_login);
        assert_eq!(loaded_minimal.language, "en");
        assert_eq!(loaded_minimal.host_port, Some(47989));
        assert!(loaded_minimal.pairing_popup_enabled);
        assert!(!loaded_minimal.remote_only_mode);
        assert_eq!(loaded_minimal.handheld_mode, "auto");

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn validates_and_roundtrips_handheld_mode_preference() {
        let dir = temp_dir("handheld-mode");
        let store = PreferencesStore::new(&dir, "en");
        let initial = store.load();
        assert_eq!(initial.handheld_mode, "auto");

        for (raw, expected) in [("auto", "auto"), ("ON", "on"), (" off ", "off")] {
            let patched = merge_and_validate_patch(
                &initial,
                PreferencesPatch {
                    handheld_mode: Some(raw.to_owned()),
                    ..Default::default()
                },
                "en",
            )
            .unwrap();
            assert_eq!(patched.handheld_mode, expected);
            let saved = store.save(&patched).unwrap();
            assert_eq!(saved.handheld_mode, expected);
            let json_val: Value =
                serde_json::from_str(&fs::read_to_string(store.file_path()).unwrap()).unwrap();
            assert_eq!(
                json_val.get("handheldMode").and_then(Value::as_str),
                Some(expected)
            );
            assert_eq!(store.load().handheld_mode, expected);
        }

        for invalid in ["", "   ", "steamdeck", "enabled"] {
            assert!(
                merge_and_validate_patch(
                    &initial,
                    PreferencesPatch {
                        handheld_mode: Some(invalid.to_owned()),
                        ..Default::default()
                    },
                    "en",
                )
                .is_err(),
                "expected invalid handheldMode {invalid:?} to fail validation"
            );
        }

        let _ = fs::remove_dir_all(&dir);
    }
}
