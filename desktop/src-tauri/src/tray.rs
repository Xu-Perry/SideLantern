//! System tray lifecycle, main window destroy/recreate management, and macOS activation policy hooks.

use tauri::image::Image;
use tauri::menu::{Menu, MenuItem, PredefinedMenuItem};
use tauri::tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent};
use tauri::{AppHandle, Manager, WebviewUrl, WebviewWindowBuilder};

use crate::commands::SharedState;
use crate::i18n;

/// Window label for the primary desktop UI.
pub const MAIN_WINDOW_LABEL: &str = "main";
/// Window label for the always-on-top pairing popup.
pub const PAIRING_WINDOW_LABEL: &str = "pairing-popup";
/// Tray icon identifier.
pub const TRAY_ID: &str = "sidelantern-tray";

const MENU_OPEN_ID: &str = "tray-open";
const MENU_EXIT_ID: &str = "tray-exit";

#[cfg(target_os = "macos")]
const TRAY_ICON_BYTES: &[u8] = include_bytes!("../../assets/trayTemplate.png");
#[cfg(not(target_os = "macos"))]
const TRAY_ICON_BYTES: &[u8] = include_bytes!("../../assets/tray.png");

/// Returns `true` when CLI arguments request headless tray-only startup.
pub fn should_start_in_tray(args: &[String]) -> bool {
    args.iter().any(|arg| arg == "--tray")
}

/// Returns `true` when CLI arguments request a profile migration operation.
pub fn requests_migration(args: &[String]) -> bool {
    args.iter()
        .any(|arg| arg == "--export-profile" || arg == "--import-profile")
}

/// Applies the appropriate macOS `ActivationPolicy` (`Regular` when a main window is open, `Accessory` when tray-only).
pub fn apply_activation_policy(app: &AppHandle, show_dock_icon: bool) {
    #[cfg(target_os = "macos")]
    {
        let policy = if show_dock_icon {
            tauri::ActivationPolicy::Regular
        } else {
            tauri::ActivationPolicy::Accessory
        };
        let _ = app.set_activation_policy(policy);
    }
    #[cfg(not(target_os = "macos"))]
    let _ = (app, show_dock_icon);
}

/// Returns the current language preference for tray menu labels.
fn current_language(app: &AppHandle) -> String {
    app.try_state::<SharedState>()
        .and_then(|state| {
            state
                .inner
                .lock()
                .ok()
                .map(|guard| guard.preferences.language.clone())
        })
        .unwrap_or_else(|| "zh-CN".to_owned())
}

/// Creates the system tray icon and localized context menu.
pub fn setup_tray(app: &AppHandle) -> tauri::Result<()> {
    let language = current_language(app);
    let open_item = MenuItem::with_id(
        app,
        MENU_OPEN_ID,
        i18n::translate(&language, "trayOpen"),
        true,
        None::<&str>,
    )?;
    let separator = PredefinedMenuItem::separator(app)?;
    let exit_item = MenuItem::with_id(
        app,
        MENU_EXIT_ID,
        i18n::translate(&language, "trayExit"),
        true,
        None::<&str>,
    )?;
    let menu = Menu::with_items(app, &[&open_item, &separator, &exit_item])?;

    let icon = Image::from_bytes(TRAY_ICON_BYTES)?;
    let builder = TrayIconBuilder::with_id(TRAY_ID)
        .tooltip("SideLantern")
        .menu(&menu)
        .show_menu_on_left_click(false)
        .on_menu_event(|app, event| match event.id().as_ref() {
            MENU_OPEN_ID => {
                let _ = show_main_window(app);
            }
            MENU_EXIT_ID => {
                app.exit(0);
            }
            _ => {}
        })
        .on_tray_icon_event(|tray, event| {
            if let TrayIconEvent::Click {
                button: MouseButton::Left,
                button_state: MouseButtonState::Up,
                ..
            } = event
            {
                let _ = show_main_window(tray.app_handle());
            }
        });

    #[cfg(target_os = "macos")]
    let builder = builder.icon_templated(icon);
    #[cfg(not(target_os = "macos"))]
    let builder = builder.icon(icon);

    builder.build(app)?;
    Ok(())
}

/// Shows and focuses the main window, recreating it if previously destroyed on minimize/close.
pub fn show_main_window(app: &AppHandle) -> tauri::Result<()> {
    apply_activation_policy(app, true);
    if let Some(window) = app.get_webview_window(MAIN_WINDOW_LABEL) {
        let _ = window.unminimize();
        window.show()?;
        window.set_focus()?;
        return Ok(());
    }

    WebviewWindowBuilder::new(app, MAIN_WINDOW_LABEL, WebviewUrl::App("index.html".into()))
        .title("SideLantern")
        .inner_size(1120.0, 800.0)
        .min_inner_size(680.0, 560.0)
        .resizable(true)
        .visible(true)
        .focused(true)
        .build()?;
    Ok(())
}

/// Restores tray-only Dock visibility when the main window is destroyed.
pub fn on_main_window_destroyed(app: &AppHandle) {
    apply_activation_policy(app, false);
}

/// Destroys the main window on minimize/close to release WebView memory while keeping tray alive.
pub fn destroy_main_window_to_tray(app: &AppHandle) {
    if let Some(window) = app.get_webview_window(MAIN_WINDOW_LABEL) {
        let _ = window.destroy();
    }
    on_main_window_destroyed(app);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn detects_tray_and_migration_flags() {
        assert!(!should_start_in_tray(&["side-lantern".to_owned()]));
        assert!(should_start_in_tray(&[
            "side-lantern".to_owned(),
            "--tray".to_owned()
        ]));

        assert!(!requests_migration(&[
            "side-lantern".to_owned(),
            "--tray".to_owned()
        ]));
        assert!(requests_migration(&[
            "side-lantern".to_owned(),
            "--export-profile".to_owned()
        ]));
        assert!(requests_migration(&[
            "side-lantern".to_owned(),
            "--import-profile".to_owned()
        ]));
    }
}
