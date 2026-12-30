//! Linux/SteamOS helpers for XDG paths, Gamescope detection, WebKitGTK workarounds,
//! AppImage sidecar resolution, and `xdg-open` integration.
//!
//! Pure helper functions stay un-gated so macOS/Windows CI and local developer runs
//! can unit-test every path and environment rule without a Linux host.

use std::path::{Path, PathBuf};

/// Environment variable set by Gamescope when hosting a Wayland session (Steam Deck Gaming Mode).
pub const ENV_GAMESCOPE_WAYLAND_DISPLAY: &str = "GAMESCOPE_WAYLAND_DISPLAY";
/// Environment variable set by Steam when running on Steam Deck hardware.
pub const ENV_STEAM_DECK: &str = "SteamDeck";
/// Environment variable set by Steam Gamepad UI (Big Picture / Gaming Mode).
pub const ENV_STEAM_GAMEPAD_UI: &str = "SteamGamepadUI";
/// Environment variable set by Steam Tenfoot (Big Picture) mode.
pub const ENV_STEAM_TENFOOT: &str = "SteamTenfoot";
/// Test override forcing handheld mode detection on desktop hosts.
pub const ENV_TEST_HANDHELD: &str = "SIDELANTERN_HANDHELD";
/// Test override forcing client-only mode on macOS/Windows hosts.
pub const ENV_TEST_CLIENT_ONLY: &str = "SIDELANTERN_CLIENT_ONLY";
/// Opt-out override allowing WebKitGTK DMA-BUF rendering even under Gamescope.
pub const ENV_FORCE_WEBKIT_DMABUF: &str = "SIDELANTERN_FORCE_WEBKIT_DMABUF";
/// WebKitGTK environment flag disabling the DMA-BUF renderer to avoid blank screens on Gamescope.
pub const ENV_WEBKIT_DISABLE_DMABUF: &str = "WEBKIT_DISABLE_DMABUF_RENDERER";
/// AppImage runtime mount directory containing bundled `usr/lib/SideLantern` and `usr/bin`.
pub const ENV_APPDIR: &str = "APPDIR";

/// Resolves the XDG user data directory: `$XDG_DATA_HOME/SideLantern`,
/// falling back to `$HOME/.local/share/SideLantern` (and `./SideLantern` if neither is set).
///
/// Relative `XDG_DATA_HOME` or `HOME` values are ignored per the XDG Base Directory Specification.
/// Checks POSIX absoluteness (`starts_with('/')`) so unit tests behave identically on Windows.
pub fn resolve_xdg_user_data_dir(xdg_data_home: Option<&str>, home: Option<&str>) -> PathBuf {
    if let Some(dir) = xdg_data_home
        .map(str::trim)
        .filter(|s| !s.is_empty() && s.starts_with('/'))
    {
        return PathBuf::from(dir).join("SideLantern");
    }
    if let Some(home_dir) = home
        .map(str::trim)
        .filter(|s| !s.is_empty() && s.starts_with('/'))
    {
        return PathBuf::from(home_dir)
            .join(".local")
            .join("share")
            .join("SideLantern");
    }
    PathBuf::from(".").join("SideLantern")
}

/// Default Linux user data directory inside XDG data home (never next to read-only AppImage binaries).
#[cfg(any(target_os = "linux", not(any(target_os = "macos", target_os = "windows"))))]
pub fn default_user_data_dir() -> PathBuf {
    let xdg_data_home = std::env::var("XDG_DATA_HOME").ok();
    let home = std::env::var("HOME").ok();
    resolve_xdg_user_data_dir(xdg_data_home.as_deref(), home.as_deref())
}

/// Pure helper returning `true` when `GAMESCOPE_WAYLAND_DISPLAY` is set and non-empty.
pub fn is_gamescope_session_from_env(gamescope_wayland_display: Option<&str>) -> bool {
    gamescope_wayland_display.is_some_and(|s| !s.trim().is_empty())
}

/// Returns `true` when running inside a Gamescope Wayland session.
pub fn is_gamescope_session() -> bool {
    let display = std::env::var(ENV_GAMESCOPE_WAYLAND_DISPLAY).ok();
    is_gamescope_session_from_env(display.as_deref())
}

/// Pure helper detecting Steam Deck / handheld / Big Picture environments from env values.
pub fn detect_handheld_environment_from_env(
    steam_deck: Option<&str>,
    gamescope_wayland_display: Option<&str>,
    steam_gamepad_ui: Option<&str>,
    steam_tenfoot: Option<&str>,
    test_override: Option<&str>,
) -> bool {
    let is_one = |val: Option<&str>| val.map(str::trim) == Some("1");
    is_one(steam_deck)
        || is_gamescope_session_from_env(gamescope_wayland_display)
        || is_one(steam_gamepad_ui)
        || is_one(steam_tenfoot)
        || is_one(test_override)
}

/// Returns `true` when Steam Deck / Gamescope / Gamepad UI / test handheld mode is active.
pub fn detect_handheld_environment() -> bool {
    let steam_deck = std::env::var(ENV_STEAM_DECK).ok();
    let gamescope = std::env::var(ENV_GAMESCOPE_WAYLAND_DISPLAY).ok();
    let gamepad_ui = std::env::var(ENV_STEAM_GAMEPAD_UI).ok();
    let tenfoot = std::env::var(ENV_STEAM_TENFOOT).ok();
    let test_override = std::env::var(ENV_TEST_HANDHELD).ok();
    detect_handheld_environment_from_env(
        steam_deck.as_deref(),
        gamescope.as_deref(),
        gamepad_ui.as_deref(),
        tenfoot.as_deref(),
        test_override.as_deref(),
    )
}

/// Pure helper determining whether client-only mode is active.
pub fn resolve_client_only_from_env(is_linux: bool, test_override: Option<&str>) -> bool {
    is_linux || test_override.map(str::trim) == Some("1")
}

/// Returns `true` on Linux or when `SIDELANTERN_CLIENT_ONLY=1` is set for testing.
pub fn is_client_only() -> bool {
    let test_override = std::env::var(ENV_TEST_CLIENT_ONLY).ok();
    resolve_client_only_from_env(cfg!(target_os = "linux"), test_override.as_deref())
}

/// Pure helper deciding whether to set `WEBKIT_DISABLE_DMABUF_RENDERER=1` at startup.
///
/// Triggers only under Gamescope when neither `SIDELANTERN_FORCE_WEBKIT_DMABUF=1`
/// nor an explicit `WEBKIT_DISABLE_DMABUF_RENDERER` value is already set.
pub fn should_disable_webkit_dmabuf(
    gamescope_wayland_display: Option<&str>,
    force_dmabuf: Option<&str>,
    existing_disable_dmabuf: Option<&str>,
) -> bool {
    is_gamescope_session_from_env(gamescope_wayland_display)
        && force_dmabuf.map(str::trim) != Some("1")
        && existing_disable_dmabuf.is_none()
}

/// Applies the WebKitGTK DMA-BUF blank-screen workaround before creating the Tauri builder.
///
/// Must be called early on the main thread before spawning threads or initializing WebKit.
#[cfg(target_os = "linux")]
pub fn apply_gamescope_webkit_workarounds() {
    let gamescope = std::env::var(ENV_GAMESCOPE_WAYLAND_DISPLAY).ok();
    let force_dmabuf = std::env::var(ENV_FORCE_WEBKIT_DMABUF).ok();
    let existing = std::env::var_os(ENV_WEBKIT_DISABLE_DMABUF).map(|_| "");
    if should_disable_webkit_dmabuf(gamescope.as_deref(), force_dmabuf.as_deref(), existing) {
        std::env::set_var(ENV_WEBKIT_DISABLE_DMABUF, "1");
    }
}

/// No-op on non-Linux platforms.
#[cfg(not(target_os = "linux"))]
pub fn apply_gamescope_webkit_workarounds() {}

/// Returns ordered AppImage `$APPDIR` candidate paths for a bundled sidecar executable.
///
/// Checks `$APPDIR/usr/lib/SideLantern/<subdir>/<exe_name>` followed by `$APPDIR/usr/bin/<exe_name>`.
pub fn resolve_appdir_sidecar_candidates(
    appdir: Option<&str>,
    subdir: &str,
    exe_name: &str,
) -> Vec<PathBuf> {
    let Some(dir) = appdir.map(str::trim).filter(|s| !s.is_empty()) else {
        return Vec::new();
    };
    let root = PathBuf::from(dir);
    let mut candidates = Vec::with_capacity(2);
    if !subdir.trim().is_empty() {
        candidates.push(
            root.join("usr")
                .join("lib")
                .join("SideLantern")
                .join(subdir.trim())
                .join(exe_name),
        );
    }
    candidates.push(root.join("usr").join("bin").join(exe_name));
    candidates
}

/// Resolves an existing bundled sidecar binary under `$APPDIR` if present.
pub fn resolve_appdir_sidecar(subdir: &str, exe_name: &str) -> Option<PathBuf> {
    let appdir = std::env::var(ENV_APPDIR).ok();
    resolve_appdir_sidecar_candidates(appdir.as_deref(), subdir, exe_name)
        .into_iter()
        .find(|p| p.is_file())
}

/// Pure helper determining whether a Linux release executable runs inside an AppImage `$APPDIR`.
pub fn is_appimage_packaged_at(exe_path: &Path, appdir: Option<&str>) -> bool {
    let Some(dir) = appdir.map(str::trim).filter(|s| !s.is_empty()) else {
        return false;
    };
    let appdir_path = Path::new(dir);
    // Reject root `/` so a leaked `APPDIR=/` never classifies unrelated binaries as packaged.
    if appdir_path.parent().is_none() {
        return false;
    }
    exe_path.starts_with(appdir_path)
}

/// Validates whether `raw_url` is an allowed `https://sidelantern.com` URL.
pub fn is_allowed_sidelantern_url(raw_url: &str) -> bool {
    url::Url::parse(raw_url).is_ok_and(|parsed| {
        parsed.scheme() == "https"
            && parsed
                .host_str()
                .is_some_and(|h| h.eq_ignore_ascii_case("sidelantern.com"))
    })
}

/// Opens an external OAuth or SideLantern documentation URL on Linux via `xdg-open`.
#[cfg(target_os = "linux")]
pub fn open_external_url(raw_url: &str) -> Result<(), String> {
    if !crate::tailscale::is_allowed_auth_url(raw_url) && !is_allowed_sidelantern_url(raw_url) {
        return Err("Refused to open untrusted external URL.".to_owned());
    }
    std::process::Command::new("xdg-open")
        .arg("--")
        .arg(raw_url)
        .stdin(std::process::Stdio::null())
        .stdout(std::process::Stdio::null())
        .stderr(std::process::Stdio::null())
        .spawn()
        .map_err(|e| format!("Failed to launch xdg-open: {e}"))?;
    Ok(())
}

/// Opens a local directory or file on Linux via `xdg-open`.
#[cfg(target_os = "linux")]
pub fn open_path(target: &Path) -> Result<bool, String> {
    std::process::Command::new("xdg-open")
        .arg("--")
        .arg(target)
        .stdin(std::process::Stdio::null())
        .stdout(std::process::Stdio::null())
        .stderr(std::process::Stdio::null())
        .spawn()
        .map(|_| true)
        .map_err(|e| format!("Failed to open path via xdg-open: {e}"))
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
        let dir = std::env::temp_dir().join(format!("sl-linux-test-{label}-{nanos}"));
        std::fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn resolves_xdg_user_data_dir_with_fallbacks() {
        assert_eq!(
            resolve_xdg_user_data_dir(Some("/var/custom-data"), Some("/home/deck")),
            PathBuf::from("/var/custom-data").join("SideLantern")
        );
        assert_eq!(
            resolve_xdg_user_data_dir(Some("  "), Some("/home/deck")),
            PathBuf::from("/home/deck")
                .join(".local")
                .join("share")
                .join("SideLantern")
        );
        assert_eq!(
            resolve_xdg_user_data_dir(Some("relative/path"), Some("/home/deck")),
            PathBuf::from("/home/deck")
                .join(".local")
                .join("share")
                .join("SideLantern")
        );
        assert_eq!(
            resolve_xdg_user_data_dir(None, Some("/home/deck")),
            PathBuf::from("/home/deck")
                .join(".local")
                .join("share")
                .join("SideLantern")
        );
        assert_eq!(
            resolve_xdg_user_data_dir(None, Some("relative/home")),
            PathBuf::from(".").join("SideLantern")
        );
        assert_eq!(
            resolve_xdg_user_data_dir(None, None),
            PathBuf::from(".").join("SideLantern")
        );
    }

    #[test]
    fn detects_gamescope_and_handheld_environments() {
        assert!(!is_gamescope_session_from_env(None));
        assert!(!is_gamescope_session_from_env(Some("   ")));
        assert!(is_gamescope_session_from_env(Some("gamescope-0")));

        assert!(!detect_handheld_environment_from_env(
            None, None, None, None, None
        ));
        assert!(!detect_handheld_environment_from_env(
            Some("0"),
            Some("  "),
            Some("0"),
            Some("0"),
            Some("0")
        ));
        assert!(detect_handheld_environment_from_env(
            Some("1"), None, None, None, None
        ));
        assert!(detect_handheld_environment_from_env(
            None,
            Some("gamescope-0"),
            None,
            None,
            None
        ));
        assert!(detect_handheld_environment_from_env(
            None, None, Some("1"), None, None
        ));
        assert!(detect_handheld_environment_from_env(
            None, None, None, Some("1"), None
        ));
        assert!(detect_handheld_environment_from_env(
            None, None, None, None, Some("1")
        ));
    }

    #[test]
    fn resolves_client_only_and_webkit_dmabuf_workaround() {
        assert!(resolve_client_only_from_env(true, None));
        assert!(!resolve_client_only_from_env(false, None));
        assert!(!resolve_client_only_from_env(false, Some("0")));
        assert!(resolve_client_only_from_env(false, Some("1")));

        assert!(!should_disable_webkit_dmabuf(None, None, None));
        assert!(!should_disable_webkit_dmabuf(Some(""), None, None));
        assert!(should_disable_webkit_dmabuf(Some("gamescope-0"), None, None));
        assert!(should_disable_webkit_dmabuf(
            Some("gamescope-0"),
            Some("0"),
            None
        ));
        assert!(!should_disable_webkit_dmabuf(
            Some("gamescope-0"),
            Some("1"),
            None
        ));
        assert!(!should_disable_webkit_dmabuf(
            Some("gamescope-0"),
            None,
            Some("0")
        ));
    }

    #[test]
    fn resolves_appdir_sidecar_candidates_and_packaged_layout() {
        assert!(resolve_appdir_sidecar_candidates(None, "player", "sidelantern-player").is_empty());
        assert!(
            resolve_appdir_sidecar_candidates(Some("   "), "engine", "side-lantern-tsnet")
                .is_empty()
        );
        let player = resolve_appdir_sidecar_candidates(
            Some("/tmp/.mount_SideLaXYZ"),
            "player",
            "sidelantern-player",
        );
        assert_eq!(
            player,
            vec![
                PathBuf::from("/tmp/.mount_SideLaXYZ/usr/lib/SideLantern/player/sidelantern-player"),
                PathBuf::from("/tmp/.mount_SideLaXYZ/usr/bin/sidelantern-player"),
            ]
        );
        let engine = resolve_appdir_sidecar_candidates(
            Some("/tmp/.mount_SideLaXYZ"),
            "engine",
            "side-lantern-easytier",
        );
        assert_eq!(
            engine,
            vec![
                PathBuf::from(
                    "/tmp/.mount_SideLaXYZ/usr/lib/SideLantern/engine/side-lantern-easytier"
                ),
                PathBuf::from("/tmp/.mount_SideLaXYZ/usr/bin/side-lantern-easytier"),
            ]
        );

        let dir = temp_dir("appdir");
        let bin = dir.join("usr").join("bin").join("side-lantern");
        assert!(!is_appimage_packaged_at(&bin, None));
        assert!(is_appimage_packaged_at(&bin, Some(dir.to_str().unwrap())));

        std::fs::create_dir_all(dir.join("usr").join("lib").join("SideLantern")).unwrap();
        let unrelated_exe = Path::new("/opt/other/side-lantern");
        assert!(!is_appimage_packaged_at(
            unrelated_exe,
            Some(dir.to_str().unwrap())
        ));
        assert!(!is_appimage_packaged_at(unrelated_exe, Some("/")));
        assert!(!is_appimage_packaged_at(unrelated_exe, Some("///")));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn validates_sidelantern_external_urls() {
        assert!(is_allowed_sidelantern_url("https://sidelantern.com"));
        assert!(is_allowed_sidelantern_url("https://sidelantern.com/#download"));
        assert!(!is_allowed_sidelantern_url("http://sidelantern.com"));
        assert!(!is_allowed_sidelantern_url("https://sidelantern.com.evil.example/"));
    }
}
