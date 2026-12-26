//! Windows-native helpers for file reveal, shell open, and user data path resolution.

#[cfg(target_os = "windows")]
use std::path::Path;
#[cfg(any(not(target_os = "macos"), test))]
use std::path::PathBuf;

/// Windows process creation flag (`CREATE_NO_WINDOW`) suppressing transient console windows.
pub const CREATE_NO_WINDOW: u32 = 0x0800_0000;

/// Applies `CREATE_NO_WINDOW` to a `std::process::Command` on Windows (no-op elsewhere).
pub fn hide_std_window(cmd: &mut std::process::Command) -> &mut std::process::Command {
    #[cfg(target_os = "windows")]
    {
        use std::os::windows::process::CommandExt;
        cmd.creation_flags(CREATE_NO_WINDOW);
    }
    #[cfg(not(target_os = "windows"))]
    let _ = cmd;
    cmd
}

/// Applies `CREATE_NO_WINDOW` to a `tokio::process::Command` on Windows (no-op elsewhere).
pub fn hide_tokio_window(cmd: &mut tokio::process::Command) -> &mut tokio::process::Command {
    #[cfg(target_os = "windows")]
    {
        cmd.creation_flags(CREATE_NO_WINDOW);
    }
    #[cfg(not(target_os = "windows"))]
    let _ = cmd;
    cmd
}

/// Reveals `target` selected in Windows Explorer.
#[cfg(target_os = "windows")]
pub fn reveal_in_explorer(target: &Path) -> Result<bool, String> {
    let status = std::process::Command::new("explorer.exe")
        .arg(format!("/select,{}", target.display()))
        .status()
        .map_err(|e| format!("Failed to launch Explorer: {e}"))?;
    Ok(status.success())
}

/// Opens a directory or file using Windows Explorer.
#[cfg(target_os = "windows")]
pub fn open_path(target: &Path) -> Result<bool, String> {
    let status = std::process::Command::new("explorer.exe")
        .arg(target)
        .status()
        .map_err(|e| format!("Failed to open path: {e}"))?;
    Ok(status.success())
}

/// Resolves the Windows user data directory matching Electron `desktop/main.cjs`:
/// prefers `%LOCALAPPDATA%\SideLantern` (falling back to `%APPDATA%\SideLantern`, then `.\SideLantern`).
#[cfg(any(target_os = "windows", test))]
pub fn resolve_windows_user_data_dir(
    local_appdata: Option<&str>,
    appdata: Option<&str>,
) -> PathBuf {
    let base = local_appdata
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .or_else(|| appdata.map(str::trim).filter(|s| !s.is_empty()))
        .unwrap_or(".");
    PathBuf::from(base).join("SideLantern")
}

/// Default Windows user data directory (`%LOCALAPPDATA%\SideLantern`, with `%APPDATA%` fallback).
#[cfg(target_os = "windows")]
pub fn default_user_data_dir() -> PathBuf {
    let local_appdata = std::env::var("LOCALAPPDATA").ok();
    let appdata = std::env::var("APPDATA").ok();
    resolve_windows_user_data_dir(local_appdata.as_deref(), appdata.as_deref())
}

/// Non-Windows fallback helper returning the default user data directory on Linux/other Unix.
#[cfg(not(any(target_os = "macos", target_os = "windows")))]
pub fn default_user_data_dir() -> PathBuf {
    let home = std::env::var("HOME").unwrap_or_else(|_| ".".to_owned());
    PathBuf::from(home).join(".config").join("SideLantern")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn windows_user_data_dir_prefers_localappdata_over_appdata() {
        assert_eq!(
            resolve_windows_user_data_dir(
                Some(r"C:\Users\alice\AppData\Local"),
                Some(r"C:\Users\alice\AppData\Roaming"),
            ),
            PathBuf::from(r"C:\Users\alice\AppData\Local").join("SideLantern")
        );
        assert_eq!(
            resolve_windows_user_data_dir(Some("   "), Some(r"C:\Users\alice\AppData\Roaming")),
            PathBuf::from(r"C:\Users\alice\AppData\Roaming").join("SideLantern")
        );
        assert_eq!(
            resolve_windows_user_data_dir(None, Some(r"C:\Users\alice\AppData\Roaming")),
            PathBuf::from(r"C:\Users\alice\AppData\Roaming").join("SideLantern")
        );
        assert_eq!(
            resolve_windows_user_data_dir(None, None),
            PathBuf::from(".").join("SideLantern")
        );
    }

    #[test]
    fn hide_window_helpers_use_create_no_window_flag() {
        assert_eq!(CREATE_NO_WINDOW, 0x0800_0000);
        let mut std_cmd = std::process::Command::new("stub");
        hide_std_window(&mut std_cmd);
        let mut tokio_cmd = tokio::process::Command::new("stub");
        hide_tokio_window(&mut tokio_cmd);
    }

    #[test]
    fn background_windows_command_sites_suppress_console_windows() {
        let checks = [
            (
                "player_controller.rs",
                include_str!("player_controller.rs"),
                "hide_tokio_window",
            ),
            (
                "windows_service.rs",
                include_str!("windows_service.rs"),
                "hide_tokio_window",
            ),
            (
                "virtual_display.rs",
                include_str!("virtual_display.rs"),
                "hide_std_window",
            ),
            (
                "virtual_mic.rs",
                include_str!("virtual_mic.rs"),
                "hide_std_window",
            ),
            ("engine.rs", include_str!("engine.rs"), "hide_tokio_window"),
            (
                "easytier.rs",
                include_str!("easytier.rs"),
                "hide_tokio_window",
            ),
            (
                "tailscale.rs",
                include_str!("tailscale.rs"),
                "hide_tokio_window",
            ),
            (
                "update_manager.rs",
                include_str!("update_manager.rs"),
                "hide_std_window",
            ),
            (
                "commands.rs",
                include_str!("commands.rs"),
                "hide_std_window",
            ),
        ];
        for (name, source, expected) in checks {
            assert!(
                source.contains(expected),
                "expected {name} to suppress Windows console windows via {expected}"
            );
        }
    }
}
