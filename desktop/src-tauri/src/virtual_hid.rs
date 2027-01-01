//! Windows SideLanternHID virtual gamepad driver status probing and toggle orchestration.

use crate::sunshine_config::parse_sunshine_directive;
use serde::{Deserialize, Serialize};
use std::fs;
use std::future::Future;
use std::path::{Path, PathBuf};

/// Legacy kernel-mode default virtual gamepad driver identifier.
pub const GAMEPAD_DRIVER_VIGEMBUS: &str = "vigembus";

/// Next-gen UMDF 2 + inbox VHF virtual gamepad driver identifier.
pub const GAMEPAD_DRIVER_SIDELANTERN_HID: &str = "sidelantern_hid";

/// Canonical `sunshine.conf` `gamepad` emulation mode values accepted on Windows.
pub const GAMEPAD_MODE_AUTO: &str = "auto";
pub const GAMEPAD_MODE_X360: &str = "x360";
pub const GAMEPAD_MODE_XONE: &str = "xone";
pub const GAMEPAD_MODE_XSERIES: &str = "xseries";
pub const GAMEPAD_MODE_DS4: &str = "ds4";
pub const GAMEPAD_MODE_DS5: &str = "ds5";
pub const GAMEPAD_MODE_SWITCH: &str = "switch";

fn default_gamepad_mode() -> String {
    GAMEPAD_MODE_AUTO.to_owned()
}

/// Control-node device interface GUID exposed by `SideLanternHID.dll`:
/// `{6A3C2E81-5D4B-4F19-9E72-1C8B4A0D3F56}`.
#[cfg(any(target_os = "windows", test))]
pub const CONTROL_INTERFACE_GUID_BYTES: [u8; 16] = [
    0x81, 0x2e, 0x3c, 0x6a, // Data1 LE: 0x6a3c2e81
    0x4b, 0x5d,             // Data2 LE: 0x5d4b
    0x19, 0x4f,             // Data3 LE: 0x4f19
    0x9e, 0x72, 0x1c, 0x8b, 0x4a, 0x0d, 0x3f, 0x56,
];

/// Fallback control-node symbolic link exposed by `SideLanternHID.dll`.
#[cfg(any(target_os = "windows", test))]
pub const CONTROL_DEVICE_PATH: &str = r"\\.\SideLanternHID";

/// Exit codes returned by `SetupSupport.exe hid-status`.
pub const EXIT_HID_INSTALLED: i32 = 0;
pub const EXIT_HID_MISSING: i32 = 10;
pub const EXIT_HID_NEEDS_REPAIR: i32 = 21;
pub const EXIT_HID_NEEDS_REBOOT: i32 = 3010;

/// Status snapshot exposed to the Desktop renderer for `#host-gamepad-driver-card`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct GamepadDriverStatus {
    pub supported: bool,
    pub installed: bool,
    pub needs_reboot: bool,
    pub active_driver: String,
    pub fallback_active: bool,
    #[serde(default = "default_gamepad_mode")]
    pub gamepad_mode: String,
}

impl GamepadDriverStatus {
    /// Returns the canonical unsupported status reported on macOS and Linux.
    pub fn unsupported() -> Self {
        Self {
            supported: false,
            installed: false,
            needs_reboot: false,
            active_driver: GAMEPAD_DRIVER_VIGEMBUS.to_owned(),
            fallback_active: false,
            gamepad_mode: GAMEPAD_MODE_AUTO.to_owned(),
        }
    }
}

/// Validates a requested `gamepad` emulation mode value and returns its canonical Sunshine token.
pub fn parse_gamepad_mode(raw: &str) -> Result<&'static str, String> {
    match raw.trim().to_ascii_lowercase().as_str() {
        GAMEPAD_MODE_AUTO => Ok(GAMEPAD_MODE_AUTO),
        GAMEPAD_MODE_X360 => Ok(GAMEPAD_MODE_X360),
        GAMEPAD_MODE_XONE => Ok(GAMEPAD_MODE_XONE),
        GAMEPAD_MODE_XSERIES => Ok(GAMEPAD_MODE_XSERIES),
        GAMEPAD_MODE_DS4 => Ok(GAMEPAD_MODE_DS4),
        GAMEPAD_MODE_DS5 => Ok(GAMEPAD_MODE_DS5),
        GAMEPAD_MODE_SWITCH => Ok(GAMEPAD_MODE_SWITCH),
        _ => Err(format!("Unsupported gamepad value: {raw}")),
    }
}

/// Normalizes an arbitrary `gamepad` config value to a canonical token, defaulting to `"auto"`.
pub fn normalize_gamepad_mode(raw: &str) -> &'static str {
    parse_gamepad_mode(raw).unwrap_or(GAMEPAD_MODE_AUTO)
}

/// Reads the configured `gamepad` emulation mode from `sunshine.conf`, defaulting to `"auto"`.
pub fn read_configured_gamepad_mode(config_path: &Path) -> String {
    let Ok(content) = fs::read_to_string(config_path) else {
        return GAMEPAD_MODE_AUTO.to_owned();
    };
    for line in content.lines() {
        if let Some(directive) = parse_sunshine_directive(line) {
            if directive.key == "gamepad" {
                return normalize_gamepad_mode(&directive.value).to_owned();
            }
        }
    }
    GAMEPAD_MODE_AUTO.to_owned()
}

/// Validates a requested `gamepad_driver` value and returns its canonical identifier.
pub fn parse_gamepad_driver(raw: &str) -> Result<&'static str, String> {
    let normalized = raw.trim().to_ascii_lowercase();
    match normalized.as_str() {
        GAMEPAD_DRIVER_VIGEMBUS => Ok(GAMEPAD_DRIVER_VIGEMBUS),
        GAMEPAD_DRIVER_SIDELANTERN_HID => Ok(GAMEPAD_DRIVER_SIDELANTERN_HID),
        _ => Err(format!("Unsupported gamepad_driver value: {raw}")),
    }
}

/// Normalizes an arbitrary config value to `"sidelantern_hid"` or default `"vigembus"`.
pub fn normalize_gamepad_driver(raw: &str) -> &'static str {
    if raw.trim().eq_ignore_ascii_case(GAMEPAD_DRIVER_SIDELANTERN_HID) {
        GAMEPAD_DRIVER_SIDELANTERN_HID
    } else {
        GAMEPAD_DRIVER_VIGEMBUS
    }
}

/// Reads the configured `gamepad_driver` value from `sunshine.conf`, defaulting to `"vigembus"`.
pub fn read_configured_gamepad_driver(config_path: &Path) -> String {
    let Ok(content) = fs::read_to_string(config_path) else {
        return GAMEPAD_DRIVER_VIGEMBUS.to_owned();
    };
    let mut configured = None;
    for line in content.lines() {
        if let Some(directive) = parse_sunshine_directive(line) {
            if directive.key == "gamepad_driver" {
                configured = Some(directive.value);
                break;
            }
        }
    }
    match configured {
        Some(value) => normalize_gamepad_driver(&value).to_owned(),
        None => GAMEPAD_DRIVER_VIGEMBUS.to_owned(),
    }
}

/// Builds a [`GamepadDriverStatus`] from platform support and probe results.
pub fn status_from_probe(
    is_windows: bool,
    installed: bool,
    needs_reboot: bool,
    configured_driver: &str,
) -> GamepadDriverStatus {
    status_from_probe_with_mode(
        is_windows,
        installed,
        needs_reboot,
        configured_driver,
        GAMEPAD_MODE_AUTO,
    )
}

/// Builds a [`GamepadDriverStatus`] including the configured `gamepad` emulation mode.
pub fn status_from_probe_with_mode(
    is_windows: bool,
    installed: bool,
    needs_reboot: bool,
    configured_driver: &str,
    configured_mode: &str,
) -> GamepadDriverStatus {
    if !is_windows {
        return GamepadDriverStatus::unsupported();
    }
    let desired = normalize_gamepad_driver(configured_driver);
    let fallback_active = desired == GAMEPAD_DRIVER_SIDELANTERN_HID && !installed;
    let active_driver = if desired == GAMEPAD_DRIVER_SIDELANTERN_HID && installed {
        GAMEPAD_DRIVER_SIDELANTERN_HID
    } else {
        GAMEPAD_DRIVER_VIGEMBUS
    };
    GamepadDriverStatus {
        supported: true,
        installed,
        needs_reboot,
        active_driver: active_driver.to_owned(),
        fallback_active,
        gamepad_mode: normalize_gamepad_mode(configured_mode).to_owned(),
    }
}

/// Maps `SetupSupport.exe hid-status` exit codes to `(installed, needs_reboot)`.
pub fn interpret_setup_support_exit_code(code: Option<i32>) -> Option<(bool, bool)> {
    match code {
        Some(EXIT_HID_INSTALLED) => Some((true, false)),
        Some(EXIT_HID_NEEDS_REBOOT) => Some((true, true)),
        Some(EXIT_HID_MISSING) | Some(EXIT_HID_NEEDS_REPAIR) => Some((false, false)),
        _ => None,
    }
}

/// Locates `SetupSupport.exe` relative to Tauri's `resource_dir` or the running executable.
pub fn resolve_setup_support_path(resource_dir: Option<&Path>) -> Option<PathBuf> {
    if let Some(dir) = resource_dir {
        for candidate in [dir.join("SetupSupport.exe"), dir.join("resources").join("SetupSupport.exe")] {
            if candidate.is_file() {
                return Some(candidate);
            }
        }
    }
    if let Ok(exe) = std::env::current_exe() {
        if let Some(parent) = exe.parent() {
            let candidate = parent.join("resources").join("SetupSupport.exe");
            if candidate.is_file() {
                return Some(candidate);
            }
        }
    }
    None
}

#[cfg(target_os = "windows")]
fn probe_via_setup_support(exe_path: &Path) -> Option<(bool, bool)> {
    let mut cmd = std::process::Command::new(exe_path);
    cmd.arg("hid-status");
    crate::platform_windows::hide_std_window(&mut cmd);
    let output = cmd.output().ok()?;
    interpret_setup_support_exit_code(output.status.code())
}

#[cfg(target_os = "windows")]
fn probe_via_control_interface() -> bool {
    use windows_sys::Win32::Foundation::FreeLibrary;
    use windows_sys::Win32::System::LibraryLoader::{GetProcAddress, LoadLibraryW};

    type CmGetSizeFn = unsafe extern "system" fn(*mut u32, *const [u8; 16], *const u16, u32) -> u32;
    type CmGetListFn = unsafe extern "system" fn(*const [u8; 16], *const u16, *mut u16, u32, u32) -> u32;
    const CR_SUCCESS: u32 = 0;
    const CM_GET_DEVICE_INTERFACE_LIST_PRESENT: u32 = 0;

    let dll: Vec<u16> = "cfgmgr32.dll\0".encode_utf16().collect();
    unsafe {
        let module = LoadLibraryW(dll.as_ptr());
        if module.is_null() {
            return false;
        }
        let found = (|| -> bool {
            let Some(size_sym) = GetProcAddress(module, b"CM_Get_Device_Interface_List_SizeW\0".as_ptr()) else {
                return false;
            };
            let Some(list_sym) = GetProcAddress(module, b"CM_Get_Device_Interface_ListW\0".as_ptr()) else {
                return false;
            };
            let get_size: CmGetSizeFn = std::mem::transmute(size_sym);
            let get_list: CmGetListFn = std::mem::transmute(list_sym);
            let mut needed: u32 = 0;
            if get_size(
                &mut needed,
                &CONTROL_INTERFACE_GUID_BYTES,
                std::ptr::null(),
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT,
            ) != CR_SUCCESS
                || needed <= 1
            {
                return false;
            }
            let mut buf: Vec<u16> = vec![0; needed as usize];
            get_list(
                &CONTROL_INTERFACE_GUID_BYTES,
                std::ptr::null(),
                buf.as_mut_ptr(),
                needed,
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT,
            ) == CR_SUCCESS
                && buf.first().copied().unwrap_or(0) != 0
        })();
        let _ = FreeLibrary(module);
        found
    }
}

#[cfg(target_os = "windows")]
fn probe_via_device_path() -> bool {
    if probe_via_control_interface() {
        return true;
    }
    match fs::OpenOptions::new().read(true).open(CONTROL_DEVICE_PATH) {
        Ok(_) => true,
        // SDDL restricts \\.\SideLanternHID to SYSTEM/Administrators, so ACCESS_DENIED (5)
        // from an unelevated Desktop process proves the control node is present and active.
        Err(err) => err.raw_os_error() == Some(5),
    }
}

/// Queries the current `SideLanternHID` installation and active driver status.
///
/// Always returns `{ supported: false, activeDriver: "vigembus" }` on macOS and Linux.
pub fn get_gamepad_driver_status(
    config_path: &Path,
    setup_support_path: Option<&Path>,
    needs_reboot_override: bool,
) -> GamepadDriverStatus {
    #[cfg(target_os = "windows")]
    {
        let (installed, probe_reboot) = setup_support_path
            .and_then(probe_via_setup_support)
            .unwrap_or_else(|| (probe_via_device_path(), false));
        let configured = read_configured_gamepad_driver(config_path);
        let configured_mode = read_configured_gamepad_mode(config_path);
        status_from_probe_with_mode(
            true,
            installed,
            probe_reboot || needs_reboot_override,
            &configured,
            &configured_mode,
        )
    }
    #[cfg(not(target_os = "windows"))]
    {
        let _ = (config_path, setup_support_path, needs_reboot_override);
        GamepadDriverStatus::unsupported()
    }
}

/// Dependencies required to validate, persist, restart, and roll back a `gamepad_driver` change.
pub trait GamepadDriverHooks {
    fn host_phase(&self) -> String;
    fn refresh_active_session_count(&self) -> impl Future<Output = Result<usize, String>> + Send;
    fn probe_status(&self) -> GamepadDriverStatus;
    fn sync_driver_config(&self, driver: &str) -> impl Future<Output = Result<bool, String>> + Send;
    fn stop_host(&self) -> impl Future<Output = Result<(), String>> + Send;
    fn start_host(&self) -> impl Future<Output = Result<(), String>> + Send;
    fn sync_remote_access(&self) -> impl Future<Output = Result<(), String>> + Send;
    fn refresh_display(&self, force: bool) -> impl Future<Output = Result<(), String>> + Send;
    fn translate(&self, key: &str) -> String;
}

/// Outcome of [`apply_gamepad_driver_change`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ApplyGamepadDriverResult {
    pub driver: String,
    pub restarted: bool,
    pub status: GamepadDriverStatus,
}

/// Applies a `gamepad_driver` toggle with installation validation, session guard,
/// host restart when running with zero active sessions, and `sunshine.conf` rollback on error.
pub async fn apply_gamepad_driver_change<H: GamepadDriverHooks>(
    hooks: &H,
    raw_target_driver: &str,
    previous_driver: &str,
) -> Result<ApplyGamepadDriverResult, String> {
    let target = parse_gamepad_driver(raw_target_driver)?;
    let rollback_driver = normalize_gamepad_driver(previous_driver);

    let probe = hooks.probe_status();
    if !probe.supported {
        return Err(hooks.translate("gamepadDriverUnsupported"));
    }

    let phase = hooks.host_phase();
    if phase == "starting" || phase == "stopping" {
        return Err(hooks.translate("gamepadDriverChangeTransition"));
    }

    if target == GAMEPAD_DRIVER_SIDELANTERN_HID && !probe.installed {
        return Err(hooks.translate("gamepadDriverNotInstalled"));
    }

    let was_running = phase == "running";
    if was_running {
        match hooks.refresh_active_session_count().await {
            Ok(0) => {}
            Ok(_) => return Err(hooks.translate("gamepadDriverChangeBusy")),
            Err(_) => return Err(hooks.translate("gamepadDriverChangeCheck")),
        }
    }

    hooks.sync_driver_config(target).await?;

    let mut host_stopped = false;
    let mut host_restarted = false;
    let restart_attempt = async {
        if was_running {
            hooks.stop_host().await?;
            host_stopped = true;
            hooks.start_host().await?;
            host_stopped = false;
            host_restarted = true;
            hooks.sync_remote_access().await?;
            hooks.refresh_display(true).await?;
        }
        Ok::<(), String>(())
    }
    .await;

    if let Err(err) = restart_attempt {
        let _ = hooks.sync_driver_config(rollback_driver).await;
        if was_running && (host_stopped || host_restarted) {
            if host_restarted {
                let _ = hooks.stop_host().await;
            }
            if hooks.start_host().await.is_ok() {
                let _ = hooks.sync_remote_access().await;
                let _ = hooks.refresh_display(true).await;
            }
        }
        return Err(err);
    }

    let updated_status = status_from_probe_with_mode(
        true,
        probe.installed,
        probe.needs_reboot,
        target,
        &probe.gamepad_mode,
    );
    Ok(ApplyGamepadDriverResult {
        driver: target.to_owned(),
        restarted: host_restarted,
        status: updated_status,
    })
}

/// Dependencies required to validate, persist, restart (single clean cycle), and roll back
/// a `gamepad` emulation mode change when `SideLanternHID` is active.
pub trait GamepadModeHooks {
    fn host_phase(&self) -> String;
    fn refresh_active_session_count(&self) -> impl Future<Output = Result<usize, String>> + Send;
    fn probe_status(&self) -> GamepadDriverStatus;
    /// Persists the `gamepad` value. When `defer_restart` is `true`, service mode writes policy
    /// and `sunshine.conf` without triggering an asynchronous background restart, so
    /// [`Self::restart_host`] performs exactly one deterministic restart cycle.
    fn sync_mode_config(
        &self,
        mode: &str,
        defer_restart: bool,
    ) -> impl Future<Output = Result<bool, String>> + Send;
    fn restart_host(&self) -> impl Future<Output = Result<(), String>> + Send;
    fn sync_remote_access(&self) -> impl Future<Output = Result<(), String>> + Send;
    fn refresh_display(&self, force: bool) -> impl Future<Output = Result<(), String>> + Send;
    fn translate(&self, key: &str) -> String;
}

/// Outcome of [`apply_gamepad_mode_change`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ApplyGamepadModeResult {
    pub mode: String,
    pub restarted: bool,
    pub status: GamepadDriverStatus,
}

/// Applies a `gamepad` emulation mode change with validation, active-driver gating,
/// session guard, single clean restart when running, and rollback on error.
pub async fn apply_gamepad_mode_change<H: GamepadModeHooks>(
    hooks: &H,
    raw_target_mode: &str,
    previous_mode: &str,
) -> Result<ApplyGamepadModeResult, String> {
    let target = parse_gamepad_mode(raw_target_mode)?;
    let rollback_mode = normalize_gamepad_mode(previous_mode);

    let probe = hooks.probe_status();
    if !probe.supported {
        return Err(hooks.translate("gamepadDriverUnsupported"));
    }

    if probe.active_driver != GAMEPAD_DRIVER_SIDELANTERN_HID {
        return Err(hooks.translate("gamepadModeRequiresNextGen"));
    }

    let phase = hooks.host_phase();
    if phase == "starting" || phase == "stopping" {
        return Err(hooks.translate("gamepadModeChangeTransition"));
    }

    let was_running = phase == "running";
    if was_running {
        match hooks.refresh_active_session_count().await {
            Ok(0) => {}
            Ok(_) => return Err(hooks.translate("gamepadModeChangeBusy")),
            Err(_) => return Err(hooks.translate("gamepadModeChangeCheck")),
        }
    }

    hooks.sync_mode_config(target, was_running).await?;

    let mut host_restarted = false;
    let restart_attempt = async {
        if was_running {
            hooks.restart_host().await?;
            host_restarted = true;
            hooks.sync_remote_access().await?;
            hooks.refresh_display(true).await?;
        }
        Ok::<(), String>(())
    }
    .await;

    if let Err(err) = restart_attempt {
        let _ = hooks.sync_mode_config(rollback_mode, was_running).await;
        if was_running && hooks.restart_host().await.is_ok() {
            let _ = hooks.sync_remote_access().await;
            let _ = hooks.refresh_display(true).await;
        }
        return Err(err);
    }

    let updated_status = status_from_probe_with_mode(
        true,
        probe.installed,
        probe.needs_reboot,
        &probe.active_driver,
        target,
    );
    Ok(ApplyGamepadModeResult {
        mode: target.to_owned(),
        restarted: host_restarted,
        status: updated_status,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::sunshine_config::sync_gamepad_driver;
    use std::path::PathBuf;
    use std::sync::Mutex;
    use std::time::{SystemTime, UNIX_EPOCH};

    fn temp_conf(label: &str, content: &str) -> PathBuf {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let path = std::env::temp_dir().join(format!("sl-hid-{label}-{nanos}.conf"));
        fs::write(&path, content).unwrap();
        path
    }

    #[test]
    fn non_windows_status_is_always_unsupported() {
        let status = status_from_probe(false, true, true, GAMEPAD_DRIVER_SIDELANTERN_HID);
        assert_eq!(
            status,
            GamepadDriverStatus {
                supported: false,
                installed: false,
                needs_reboot: false,
                active_driver: "vigembus".to_owned(),
                fallback_active: false,
                gamepad_mode: "auto".to_owned(),
            }
        );

        #[cfg(not(target_os = "windows"))]
        {
            let conf = temp_conf("nonwin", "gamepad_driver = sidelantern_hid\n");
            assert!(!get_gamepad_driver_status(&conf, None, true).supported);
            assert_eq!(get_gamepad_driver_status(&conf, None, true).active_driver, "vigembus");
            let _ = fs::remove_file(&conf);
        }
    }

    #[test]
    fn windows_status_handles_installed_missing_and_fallback() {
        let active = status_from_probe(true, true, false, GAMEPAD_DRIVER_SIDELANTERN_HID);
        assert!(active.supported);
        assert!(active.installed);
        assert!(!active.needs_reboot);
        assert_eq!(active.active_driver, GAMEPAD_DRIVER_SIDELANTERN_HID);
        assert!(!active.fallback_active);

        let fallback = status_from_probe(true, false, false, GAMEPAD_DRIVER_SIDELANTERN_HID);
        assert!(fallback.supported);
        assert!(!fallback.installed);
        assert_eq!(fallback.active_driver, GAMEPAD_DRIVER_VIGEMBUS);
        assert!(fallback.fallback_active);

        let reboot = status_from_probe(true, true, true, GAMEPAD_DRIVER_VIGEMBUS);
        assert!(reboot.needs_reboot);
        assert_eq!(reboot.active_driver, GAMEPAD_DRIVER_VIGEMBUS);
        assert!(!reboot.fallback_active);
    }

    #[test]
    fn interprets_setup_support_exit_codes() {
        assert_eq!(interpret_setup_support_exit_code(Some(0)), Some((true, false)));
        assert_eq!(interpret_setup_support_exit_code(Some(3010)), Some((true, true)));
        assert_eq!(interpret_setup_support_exit_code(Some(10)), Some((false, false)));
        assert_eq!(interpret_setup_support_exit_code(Some(21)), Some((false, false)));
        assert_eq!(interpret_setup_support_exit_code(Some(1)), None);
        assert_eq!(interpret_setup_support_exit_code(None), None);
    }

    #[test]
    fn reads_and_normalizes_configured_driver() {
        let path = temp_conf("read", "# comment\ngamepad_driver = sidelantern_hid # nextgen\n");
        assert_eq!(read_configured_gamepad_driver(&path), GAMEPAD_DRIVER_SIDELANTERN_HID);
        let _ = fs::remove_file(&path);

        let fallback_path = temp_conf("read-default", "port = 47989\n");
        assert_eq!(read_configured_gamepad_driver(&fallback_path), GAMEPAD_DRIVER_VIGEMBUS);
        let _ = fs::remove_file(&fallback_path);

        assert_eq!(normalize_gamepad_driver("SIDELANTERN_HID"), GAMEPAD_DRIVER_SIDELANTERN_HID);
        assert_eq!(normalize_gamepad_driver("unknown"), GAMEPAD_DRIVER_VIGEMBUS);
        assert!(parse_gamepad_driver("invalid").is_err());
    }

    struct FakeHidHooks {
        phase: String,
        status: GamepadDriverStatus,
        sessions: Result<usize, String>,
        conf_path: PathBuf,
        fail_first_start: Mutex<bool>,
        log: Mutex<Vec<String>>,
    }

    impl GamepadDriverHooks for FakeHidHooks {
        fn host_phase(&self) -> String {
            self.phase.clone()
        }
        async fn refresh_active_session_count(&self) -> Result<usize, String> {
            self.sessions.clone()
        }
        fn probe_status(&self) -> GamepadDriverStatus {
            self.status.clone()
        }
        async fn sync_driver_config(&self, driver: &str) -> Result<bool, String> {
            self.log.lock().unwrap().push(format!("sync:{driver}"));
            sync_gamepad_driver(&self.conf_path, driver)
        }
        async fn stop_host(&self) -> Result<(), String> {
            self.log.lock().unwrap().push("stop".to_owned());
            Ok(())
        }
        async fn start_host(&self) -> Result<(), String> {
            let mut fail = self.fail_first_start.lock().unwrap();
            if *fail {
                *fail = false;
                self.log.lock().unwrap().push("start:fail".to_owned());
                return Err("engine crashed".to_owned());
            }
            self.log.lock().unwrap().push("start:ok".to_owned());
            Ok(())
        }
        async fn sync_remote_access(&self) -> Result<(), String> {
            self.log.lock().unwrap().push("sync_remote".to_owned());
            Ok(())
        }
        async fn refresh_display(&self, _force: bool) -> Result<(), String> {
            self.log.lock().unwrap().push("refresh_display".to_owned());
            Ok(())
        }
        fn translate(&self, key: &str) -> String {
            key.to_owned()
        }
    }

    #[tokio::test]
    async fn toggles_off_to_on_and_on_to_off_with_real_config_file() {
        let conf = temp_conf("toggle", "# keep comment\nport = 47989\ngamepad_driver = vigembus\n");
        let hooks = FakeHidHooks {
            phase: "running".to_owned(),
            status: status_from_probe(true, true, false, GAMEPAD_DRIVER_VIGEMBUS),
            sessions: Ok(0),
            conf_path: conf.clone(),
            fail_first_start: Mutex::new(false),
            log: Mutex::new(Vec::new()),
        };

        let on = apply_gamepad_driver_change(
            &hooks,
            GAMEPAD_DRIVER_SIDELANTERN_HID,
            GAMEPAD_DRIVER_VIGEMBUS,
        )
        .await
        .unwrap();
        assert_eq!(on.driver, GAMEPAD_DRIVER_SIDELANTERN_HID);
        assert!(on.restarted);
        assert_eq!(on.status.active_driver, GAMEPAD_DRIVER_SIDELANTERN_HID);
        assert_eq!(read_configured_gamepad_driver(&conf), GAMEPAD_DRIVER_SIDELANTERN_HID);
        assert!(fs::read_to_string(&conf).unwrap().contains("# keep comment\n"));

        let off = apply_gamepad_driver_change(
            &hooks,
            GAMEPAD_DRIVER_VIGEMBUS,
            GAMEPAD_DRIVER_SIDELANTERN_HID,
        )
        .await
        .unwrap();
        assert_eq!(off.driver, GAMEPAD_DRIVER_VIGEMBUS);
        assert!(off.restarted);
        assert_eq!(off.status.active_driver, GAMEPAD_DRIVER_VIGEMBUS);
        assert_eq!(read_configured_gamepad_driver(&conf), GAMEPAD_DRIVER_VIGEMBUS);

        let _ = fs::remove_file(&conf);
    }

    #[tokio::test]
    async fn rolls_back_config_and_restarts_previous_driver_when_restart_fails() {
        let conf = temp_conf("rollback", "gamepad_driver = vigembus\n");
        let hooks = FakeHidHooks {
            phase: "running".to_owned(),
            status: status_from_probe(true, true, false, GAMEPAD_DRIVER_VIGEMBUS),
            sessions: Ok(0),
            conf_path: conf.clone(),
            fail_first_start: Mutex::new(true),
            log: Mutex::new(Vec::new()),
        };

        let err = apply_gamepad_driver_change(
            &hooks,
            GAMEPAD_DRIVER_SIDELANTERN_HID,
            GAMEPAD_DRIVER_VIGEMBUS,
        )
        .await
        .unwrap_err();
        assert_eq!(err, "engine crashed");
        assert_eq!(read_configured_gamepad_driver(&conf), GAMEPAD_DRIVER_VIGEMBUS);
        let events = hooks.log.lock().unwrap().clone();
        assert_eq!(
            events,
            vec![
                "sync:sidelantern_hid",
                "stop",
                "start:fail",
                "sync:vigembus",
                "start:ok",
                "sync_remote",
                "refresh_display",
            ]
        );

        let _ = fs::remove_file(&conf);
    }

    #[tokio::test]
    async fn rejects_turning_on_when_driver_missing_or_unsupported_or_busy() {
        let conf = temp_conf("reject", "gamepad_driver = vigembus\n");

        let missing = FakeHidHooks {
            phase: "stopped".to_owned(),
            status: status_from_probe(true, false, false, GAMEPAD_DRIVER_VIGEMBUS),
            sessions: Ok(0),
            conf_path: conf.clone(),
            fail_first_start: Mutex::new(false),
            log: Mutex::new(Vec::new()),
        };
        assert_eq!(
            apply_gamepad_driver_change(
                &missing,
                GAMEPAD_DRIVER_SIDELANTERN_HID,
                GAMEPAD_DRIVER_VIGEMBUS,
            )
            .await
            .unwrap_err(),
            "gamepadDriverNotInstalled"
        );
        assert_eq!(read_configured_gamepad_driver(&conf), GAMEPAD_DRIVER_VIGEMBUS);

        let unsupported = FakeHidHooks {
            phase: "stopped".to_owned(),
            status: GamepadDriverStatus::unsupported(),
            sessions: Ok(0),
            conf_path: conf.clone(),
            fail_first_start: Mutex::new(false),
            log: Mutex::new(Vec::new()),
        };
        assert_eq!(
            apply_gamepad_driver_change(
                &unsupported,
                GAMEPAD_DRIVER_SIDELANTERN_HID,
                GAMEPAD_DRIVER_VIGEMBUS,
            )
            .await
            .unwrap_err(),
            "gamepadDriverUnsupported"
        );

        let busy = FakeHidHooks {
            phase: "running".to_owned(),
            status: status_from_probe(true, true, false, GAMEPAD_DRIVER_VIGEMBUS),
            sessions: Ok(1),
            conf_path: conf.clone(),
            fail_first_start: Mutex::new(false),
            log: Mutex::new(Vec::new()),
        };
        assert_eq!(
            apply_gamepad_driver_change(
                &busy,
                GAMEPAD_DRIVER_SIDELANTERN_HID,
                GAMEPAD_DRIVER_VIGEMBUS,
            )
            .await
            .unwrap_err(),
            "gamepadDriverChangeBusy"
        );

        let transitioning = FakeHidHooks {
            phase: "starting".to_owned(),
            status: status_from_probe(true, true, false, GAMEPAD_DRIVER_VIGEMBUS),
            sessions: Ok(0),
            conf_path: conf.clone(),
            fail_first_start: Mutex::new(false),
            log: Mutex::new(Vec::new()),
        };
        assert_eq!(
            apply_gamepad_driver_change(
                &transitioning,
                GAMEPAD_DRIVER_SIDELANTERN_HID,
                GAMEPAD_DRIVER_VIGEMBUS,
            )
            .await
            .unwrap_err(),
            "gamepadDriverChangeTransition"
        );

        let _ = fs::remove_file(&conf);
    }

    #[tokio::test]
    async fn allows_turning_off_even_when_driver_is_uninstalled() {
        let conf = temp_conf("fallback-off", "gamepad_driver = sidelantern_hid\n");
        let hooks = FakeHidHooks {
            phase: "stopped".to_owned(),
            status: status_from_probe(true, false, false, GAMEPAD_DRIVER_SIDELANTERN_HID),
            sessions: Ok(0),
            conf_path: conf.clone(),
            fail_first_start: Mutex::new(false),
            log: Mutex::new(Vec::new()),
        };
        let res = apply_gamepad_driver_change(
            &hooks,
            GAMEPAD_DRIVER_VIGEMBUS,
            GAMEPAD_DRIVER_SIDELANTERN_HID,
        )
        .await
        .unwrap();
        assert!(!res.restarted);
        assert_eq!(res.driver, GAMEPAD_DRIVER_VIGEMBUS);
        assert_eq!(read_configured_gamepad_driver(&conf), GAMEPAD_DRIVER_VIGEMBUS);
        let _ = fs::remove_file(&conf);
    }

    #[test]
    fn reads_and_validates_gamepad_mode_tokens() {
        for (raw, expected) in [
            ("auto", GAMEPAD_MODE_AUTO),
            ("AUTO", GAMEPAD_MODE_AUTO),
            (" x360 ", GAMEPAD_MODE_X360),
            ("xone", GAMEPAD_MODE_XONE),
            ("xseries", GAMEPAD_MODE_XSERIES),
            ("DS4", GAMEPAD_MODE_DS4),
            ("ds5", GAMEPAD_MODE_DS5),
            ("Switch", GAMEPAD_MODE_SWITCH),
        ] {
            assert_eq!(parse_gamepad_mode(raw).unwrap(), expected);
            assert_eq!(normalize_gamepad_mode(raw), expected);
        }
        for bad in ["", "bogus", "generic", "dualsense", "xbox"] {
            assert!(parse_gamepad_mode(bad).is_err(), "should reject {bad}");
            assert_eq!(normalize_gamepad_mode(bad), GAMEPAD_MODE_AUTO);
        }

        let path = temp_conf("mode-read", "# comment\ngamepad = ds4 # PS4\ngamepad = switch\n");
        assert_eq!(read_configured_gamepad_mode(&path), GAMEPAD_MODE_DS4);
        let _ = fs::remove_file(&path);

        let fallback = temp_conf("mode-default", "port = 47989\n");
        assert_eq!(read_configured_gamepad_mode(&fallback), GAMEPAD_MODE_AUTO);
        let _ = fs::remove_file(&fallback);
    }

    struct FakeModeHooks {
        phase: String,
        status: GamepadDriverStatus,
        sessions: Result<usize, String>,
        conf_path: PathBuf,
        fail_first_restart: Mutex<bool>,
        log: Mutex<Vec<String>>,
    }

    impl GamepadModeHooks for FakeModeHooks {
        fn host_phase(&self) -> String {
            self.phase.clone()
        }
        async fn refresh_active_session_count(&self) -> Result<usize, String> {
            self.sessions.clone()
        }
        fn probe_status(&self) -> GamepadDriverStatus {
            self.status.clone()
        }
        async fn sync_mode_config(&self, mode: &str, defer_restart: bool) -> Result<bool, String> {
            self.log
                .lock()
                .unwrap()
                .push(format!("sync:{mode}:defer={defer_restart}"));
            crate::sunshine_config::sync_gamepad_mode(&self.conf_path, mode)
        }
        async fn restart_host(&self) -> Result<(), String> {
            let mut fail = self.fail_first_restart.lock().unwrap();
            if *fail {
                *fail = false;
                self.log.lock().unwrap().push("restart:fail".to_owned());
                return Err("restart crashed".to_owned());
            }
            self.log.lock().unwrap().push("restart:ok".to_owned());
            Ok(())
        }
        async fn sync_remote_access(&self) -> Result<(), String> {
            self.log.lock().unwrap().push("sync_remote".to_owned());
            Ok(())
        }
        async fn refresh_display(&self, _force: bool) -> Result<(), String> {
            self.log.lock().unwrap().push("refresh_display".to_owned());
            Ok(())
        }
        fn translate(&self, key: &str) -> String {
            key.to_owned()
        }
    }

    #[tokio::test]
    async fn cycles_gamepad_mode_with_real_config_and_single_restart() {
        let conf = temp_conf(
            "mode-cycle",
            "# keep comment\nport = 47989\ngamepad_driver = sidelantern_hid\ngamepad = auto\n",
        );
        let sequence = [
            (GAMEPAD_MODE_AUTO, GAMEPAD_MODE_DS4),
            (GAMEPAD_MODE_DS4, GAMEPAD_MODE_XONE),
            (GAMEPAD_MODE_XONE, GAMEPAD_MODE_DS5),
            (GAMEPAD_MODE_DS5, GAMEPAD_MODE_SWITCH),
            (GAMEPAD_MODE_SWITCH, GAMEPAD_MODE_AUTO),
        ];
        for (prev, next) in sequence {
            let hooks = FakeModeHooks {
                phase: "running".to_owned(),
                status: status_from_probe_with_mode(
                    true,
                    true,
                    false,
                    GAMEPAD_DRIVER_SIDELANTERN_HID,
                    prev,
                ),
                sessions: Ok(0),
                conf_path: conf.clone(),
                fail_first_restart: Mutex::new(false),
                log: Mutex::new(Vec::new()),
            };
            let res = apply_gamepad_mode_change(&hooks, next, prev).await.unwrap();
            assert_eq!(res.mode, next);
            assert!(res.restarted);
            assert_eq!(res.status.gamepad_mode, next);
            assert_eq!(read_configured_gamepad_mode(&conf), next);
            assert_eq!(
                read_configured_gamepad_driver(&conf),
                GAMEPAD_DRIVER_SIDELANTERN_HID
            );
            assert_eq!(
                hooks.log.lock().unwrap().clone(),
                vec![
                    format!("sync:{next}:defer=true"),
                    "restart:ok".to_owned(),
                    "sync_remote".to_owned(),
                    "refresh_display".to_owned(),
                ]
            );
        }
        assert!(fs::read_to_string(&conf).unwrap().contains("# keep comment\n"));
        let _ = fs::remove_file(&conf);
    }

    #[tokio::test]
    async fn rolls_back_gamepad_mode_on_restart_failure_and_guards_invalid_states() {
        let conf = temp_conf(
            "mode-rollback",
            "gamepad_driver = sidelantern_hid\ngamepad = ds4\n",
        );
        let hooks = FakeModeHooks {
            phase: "running".to_owned(),
            status: status_from_probe_with_mode(
                true,
                true,
                false,
                GAMEPAD_DRIVER_SIDELANTERN_HID,
                GAMEPAD_MODE_DS4,
            ),
            sessions: Ok(0),
            conf_path: conf.clone(),
            fail_first_restart: Mutex::new(true),
            log: Mutex::new(Vec::new()),
        };
        let err = apply_gamepad_mode_change(&hooks, GAMEPAD_MODE_XONE, GAMEPAD_MODE_DS4)
            .await
            .unwrap_err();
        assert_eq!(err, "restart crashed");
        assert_eq!(read_configured_gamepad_mode(&conf), GAMEPAD_MODE_DS4);
        assert_eq!(
            hooks.log.lock().unwrap().clone(),
            vec![
                "sync:xone:defer=true",
                "restart:fail",
                "sync:ds4:defer=true",
                "restart:ok",
                "sync_remote",
                "refresh_display",
            ]
        );

        // Rejects invalid token without touching config.
        assert!(apply_gamepad_mode_change(&hooks, "bogus", GAMEPAD_MODE_DS4).await.is_err());
        assert_eq!(read_configured_gamepad_mode(&conf), GAMEPAD_MODE_DS4);

        // Rejects when ViGEmBus is active.
        let vigem = FakeModeHooks {
            phase: "stopped".to_owned(),
            status: status_from_probe_with_mode(true, true, false, GAMEPAD_DRIVER_VIGEMBUS, GAMEPAD_MODE_DS4),
            sessions: Ok(0),
            conf_path: conf.clone(),
            fail_first_restart: Mutex::new(false),
            log: Mutex::new(Vec::new()),
        };
        assert_eq!(
            apply_gamepad_mode_change(&vigem, GAMEPAD_MODE_XONE, GAMEPAD_MODE_DS4)
                .await
                .unwrap_err(),
            "gamepadModeRequiresNextGen"
        );

        // Rejects on non-Windows.
        let nonwin = FakeModeHooks {
            phase: "stopped".to_owned(),
            status: GamepadDriverStatus::unsupported(),
            sessions: Ok(0),
            conf_path: conf.clone(),
            fail_first_restart: Mutex::new(false),
            log: Mutex::new(Vec::new()),
        };
        assert_eq!(
            apply_gamepad_mode_change(&nonwin, GAMEPAD_MODE_DS4, GAMEPAD_MODE_AUTO)
                .await
                .unwrap_err(),
            "gamepadDriverUnsupported"
        );

        // Rejects while streaming session is active.
        let busy = FakeModeHooks {
            phase: "running".to_owned(),
            status: status_from_probe_with_mode(true, true, false, GAMEPAD_DRIVER_SIDELANTERN_HID, GAMEPAD_MODE_DS4),
            sessions: Ok(1),
            conf_path: conf.clone(),
            fail_first_restart: Mutex::new(false),
            log: Mutex::new(Vec::new()),
        };
        assert_eq!(
            apply_gamepad_mode_change(&busy, GAMEPAD_MODE_SWITCH, GAMEPAD_MODE_DS4)
                .await
                .unwrap_err(),
            "gamepadModeChangeBusy"
        );

        // Rejects during host transition.
        let transitioning = FakeModeHooks {
            phase: "starting".to_owned(),
            status: status_from_probe_with_mode(true, true, false, GAMEPAD_DRIVER_SIDELANTERN_HID, GAMEPAD_MODE_DS4),
            sessions: Ok(0),
            conf_path: conf.clone(),
            fail_first_restart: Mutex::new(false),
            log: Mutex::new(Vec::new()),
        };
        assert_eq!(
            apply_gamepad_mode_change(&transitioning, GAMEPAD_MODE_SWITCH, GAMEPAD_MODE_DS4)
                .await
                .unwrap_err(),
            "gamepadModeChangeTransition"
        );

        let _ = fs::remove_file(&conf);
    }

    #[tokio::test]
    async fn driver_toggle_preserves_gamepad_mode() {
        let conf = temp_conf(
            "driver-preserves-mode",
            "gamepad_driver = sidelantern_hid\ngamepad = ds4\n",
        );
        let hooks = FakeHidHooks {
            phase: "stopped".to_owned(),
            status: status_from_probe_with_mode(
                true,
                true,
                false,
                GAMEPAD_DRIVER_SIDELANTERN_HID,
                GAMEPAD_MODE_DS4,
            ),
            sessions: Ok(0),
            conf_path: conf.clone(),
            fail_first_start: Mutex::new(false),
            log: Mutex::new(Vec::new()),
        };
        let off = apply_gamepad_driver_change(
            &hooks,
            GAMEPAD_DRIVER_VIGEMBUS,
            GAMEPAD_DRIVER_SIDELANTERN_HID,
        )
        .await
        .unwrap();
        assert_eq!(off.driver, GAMEPAD_DRIVER_VIGEMBUS);
        assert_eq!(off.status.gamepad_mode, GAMEPAD_MODE_DS4);
        assert_eq!(read_configured_gamepad_mode(&conf), GAMEPAD_MODE_DS4);

        let on = apply_gamepad_driver_change(
            &hooks,
            GAMEPAD_DRIVER_SIDELANTERN_HID,
            GAMEPAD_DRIVER_VIGEMBUS,
        )
        .await
        .unwrap();
        assert_eq!(on.driver, GAMEPAD_DRIVER_SIDELANTERN_HID);
        assert_eq!(on.status.gamepad_mode, GAMEPAD_MODE_DS4);
        assert_eq!(read_configured_gamepad_mode(&conf), GAMEPAD_MODE_DS4);
        let _ = fs::remove_file(&conf);
    }
}
