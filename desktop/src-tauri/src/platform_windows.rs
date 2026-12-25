//! Windows-native helpers for file reveal, shell open, and user data path resolution.

#[cfg(target_os = "windows")]
use std::path::Path;
#[cfg(not(target_os = "macos"))]
use std::path::PathBuf;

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

/// Default Windows user data directory (`%APPDATA%\SideLantern`).
#[cfg(target_os = "windows")]
pub fn default_user_data_dir() -> PathBuf {
    let appdata = std::env::var("APPDATA").unwrap_or_else(|_| ".".to_owned());
    PathBuf::from(appdata).join("SideLantern")
}

/// Non-Windows fallback helper returning the default user data directory on Linux/other Unix.
#[cfg(not(any(target_os = "macos", target_os = "windows")))]
pub fn default_user_data_dir() -> PathBuf {
    let home = std::env::var("HOME").unwrap_or_else(|_| ".".to_owned());
    PathBuf::from(home).join(".config").join("SideLantern")
}
