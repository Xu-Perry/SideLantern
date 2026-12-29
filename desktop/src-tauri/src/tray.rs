//! System tray lifecycle, main window destroy/recreate management, and macOS activation policy hooks.

use tauri::image::Image;
use tauri::menu::{Menu, MenuItem, PredefinedMenuItem};
use tauri::tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent};
use tauri::{AppHandle, Manager, WebviewUrl, WebviewWindowBuilder};

use crate::commands::SharedState;
use crate::i18n;
use crate::quit_guard::{
    evaluate_quit_guard, run_teardown_steps, QuitDecision, TeardownStep,
    DEFAULT_FORCE_STEP_TIMEOUT_MS, DEFAULT_SESSION_REFRESH_TIMEOUT_MS,
};
use std::sync::atomic::Ordering;
use std::sync::Arc;
use std::time::Duration;

/// Window label for the primary desktop UI.
pub const MAIN_WINDOW_LABEL: &str = "main";
/// Window label for the always-on-top pairing popup.
pub const PAIRING_WINDOW_LABEL: &str = "pairing-popup";
/// Tray icon identifier.
pub const TRAY_ID: &str = "sidelantern-tray";

const MENU_OPEN_ID: &str = "tray-open";
const MENU_EXIT_ID: &str = "tray-exit";
const MENU_PAIRING_PREFIX: &str = "tray-pairing:";
const MAX_TRAY_PAIRINGS: usize = 5;
#[cfg(target_os = "macos")]
pub const APP_MENU_QUIT_ID: &str = "app-menu-quit";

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

/// Returns the current language preference and hosting state for tray menu labels.
fn current_tray_context(app: &AppHandle) -> (String, bool, Vec<serde_json::Value>) {
    app.try_state::<SharedState>()
        .and_then(|state| {
            state.inner.lock().ok().map(|guard| {
                let pairings = if guard.host_state.phase == "running" {
                    guard.host_state.pairings.clone()
                } else {
                    Vec::new()
                };
                (
                    guard.preferences.language.clone(),
                    guard.client_store.get_state().allow_remote_control,
                    pairings,
                )
            })
        })
        .unwrap_or_else(|| ("zh-CN".to_owned(), false, Vec::new()))
}

/// Formats tray tooltip matching `desktop/main.cjs`.
pub fn format_tray_tooltip(language: &str, pending_count: usize, hosting: bool) -> String {
    if pending_count > 0 {
        let count_str = pending_count.to_string();
        i18n::translate_with(language, "trayPairingTooltip", &[("count", &count_str)])
    } else if hosting {
        "SideLantern · Host Ready".to_owned()
    } else {
        "SideLantern".to_owned()
    }
}

/// Builds the localized tray context menu including up to 5 pending pairing items.
fn build_tray_menu(
    app: &AppHandle,
    language: &str,
    pairings: &[serde_json::Value],
) -> tauri::Result<Menu<tauri::Wry>> {
    let menu = Menu::new(app)?;
    let visible_pairings = pairings.iter().take(MAX_TRAY_PAIRINGS);
    let mut added_pairing = false;
    for pairing in visible_pairings {
        let Some(id) = pairing.get("id").and_then(serde_json::Value::as_str) else {
            continue;
        };
        let device = pairing
            .get("name")
            .and_then(serde_json::Value::as_str)
            .filter(|s| !s.is_empty())
            .unwrap_or_else(|| i18n::translate(language, "moonlightDevice"));
        let source = i18n::format_pairing_source(pairing, language);
        let label = i18n::translate_with(
            language,
            "trayPairingItem",
            &[("device", device), ("source", &source.label)],
        );
        let item_id = format!("{MENU_PAIRING_PREFIX}{id}");
        let item = MenuItem::with_id(app, item_id, label, true, None::<&str>)?;
        menu.append(&item)?;
        added_pairing = true;
    }
    if added_pairing {
        let sep = PredefinedMenuItem::separator(app)?;
        menu.append(&sep)?;
    }

    let open_item = MenuItem::with_id(
        app,
        MENU_OPEN_ID,
        i18n::translate(language, "trayOpen"),
        true,
        None::<&str>,
    )?;
    let separator = PredefinedMenuItem::separator(app)?;
    let exit_item = MenuItem::with_id(
        app,
        MENU_EXIT_ID,
        i18n::translate(language, "trayExit"),
        true,
        None::<&str>,
    )?;
    menu.append(&open_item)?;
    menu.append(&separator)?;
    menu.append(&exit_item)?;
    Ok(menu)
}

/// Refreshes the system tray tooltip and context menu with pending pairings and localized labels.
pub fn update_tray_menu(app: &AppHandle, pairings: &[serde_json::Value]) {
    let Some(tray) = app.tray_by_id(TRAY_ID) else {
        return;
    };
    let (language, hosting, _) = current_tray_context(app);
    let tooltip = format_tray_tooltip(&language, pairings.len(), hosting);
    let _ = tray.set_tooltip(Some(&tooltip));
    if let Ok(menu) = build_tray_menu(app, &language, pairings) {
        let _ = tray.set_menu(Some(menu));
    }
}

/// Refreshes the system tray menu using the current runtime state snapshot.
pub fn refresh_tray_menu(app: &AppHandle) {
    let (_, _, pairings) = current_tray_context(app);
    update_tray_menu(app, &pairings);
}

/// Creates the system tray icon and localized context menu.
pub fn setup_tray(app: &AppHandle) -> tauri::Result<()> {
    let (language, hosting, pairings) = current_tray_context(app);
    let menu = build_tray_menu(app, &language, &pairings)?;
    let tooltip = format_tray_tooltip(&language, pairings.len(), hosting);

    let icon = Image::from_bytes(TRAY_ICON_BYTES)?;
    let builder = TrayIconBuilder::with_id(TRAY_ID)
        .tooltip(&tooltip)
        .menu(&menu)
        .show_menu_on_left_click(false)
        .on_menu_event(|app, event| {
            let id = event.id().as_ref();
            if id == MENU_OPEN_ID {
                let _ = show_main_window(app);
            } else if id == MENU_EXIT_ID {
                request_app_quit(app.clone(), "tray", false);
            } else if let Some(pairing_id) = id.strip_prefix(MENU_PAIRING_PREFIX) {
                if let Some(state) = app.try_state::<SharedState>() {
                    state.open_pairing_prompt(app, Some(pairing_id));
                }
            }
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
    let shown = if let Some(window) = app.get_webview_window(MAIN_WINDOW_LABEL) {
        let _ = window.unminimize();
        window.show()?;
        window.set_focus()?;
        Ok(())
    } else {
        WebviewWindowBuilder::new(app, MAIN_WINDOW_LABEL, WebviewUrl::App("index.html".into()))
            .title("SideLantern")
            .inner_size(1120.0, 800.0)
            .min_inner_size(680.0, 560.0)
            .resizable(true)
            .visible(true)
            .focused(true)
            .build()
            .map(|_| ())
    };
    if shown.is_ok() {
        if let Some(state) = app.try_state::<SharedState>() {
            state.trigger_resume_update_check(app);
        }
    }
    shown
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

/// Installs a macOS application menu whose Quit (`Cmd+Q`) item routes through
/// [`request_app_quit`] instead of calling `NSApplication::terminate:` directly.
#[cfg(target_os = "macos")]
pub fn setup_app_menu(app: &AppHandle) -> tauri::Result<()> {
    use tauri::menu::{AboutMetadata, Submenu};

    let pkg_info = app.package_info();
    let config = app.config();
    let about_metadata = AboutMetadata {
        name: Some(pkg_info.name.clone()),
        version: Some(pkg_info.version.to_string()),
        copyright: config.bundle.copyright.clone(),
        authors: config.bundle.publisher.clone().map(|p| vec![p]),
        ..Default::default()
    };

    let quit_label = format!("Quit {}", pkg_info.name);
    let quit_item = MenuItem::with_id(app, APP_MENU_QUIT_ID, quit_label, true, Some("CmdOrCtrl+Q"))?;
    let app_submenu = Submenu::with_items(
        app,
        pkg_info.name.clone(),
        true,
        &[
            &PredefinedMenuItem::about(app, None, Some(about_metadata))?,
            &PredefinedMenuItem::separator(app)?,
            &PredefinedMenuItem::services(app, None)?,
            &PredefinedMenuItem::separator(app)?,
            &PredefinedMenuItem::hide(app, None)?,
            &PredefinedMenuItem::hide_others(app, None)?,
            &PredefinedMenuItem::separator(app)?,
            &quit_item,
        ],
    )?;
    let file_submenu = Submenu::with_items(
        app,
        "File",
        true,
        &[&PredefinedMenuItem::close_window(app, None)?],
    )?;
    let edit_submenu = Submenu::with_items(
        app,
        "Edit",
        true,
        &[
            &PredefinedMenuItem::undo(app, None)?,
            &PredefinedMenuItem::redo(app, None)?,
            &PredefinedMenuItem::separator(app)?,
            &PredefinedMenuItem::cut(app, None)?,
            &PredefinedMenuItem::copy(app, None)?,
            &PredefinedMenuItem::paste(app, None)?,
            &PredefinedMenuItem::select_all(app, None)?,
        ],
    )?;
    let view_submenu = Submenu::with_items(
        app,
        "View",
        true,
        &[&PredefinedMenuItem::fullscreen(app, None)?],
    )?;
    let window_submenu = Submenu::with_items(
        app,
        "Window",
        true,
        &[
            &PredefinedMenuItem::minimize(app, None)?,
            &PredefinedMenuItem::maximize(app, None)?,
            &PredefinedMenuItem::separator(app)?,
            &PredefinedMenuItem::close_window(app, None)?,
        ],
    )?;
    let help_submenu = Submenu::with_items(app, "Help", true, &[])?;

    let menu = Menu::with_items(
        app,
        &[
            &app_submenu,
            &file_submenu,
            &edit_submenu,
            &view_submenu,
            &window_submenu,
            &help_submenu,
        ],
    )?;
    app.set_menu(menu)?;
    app.on_menu_event(|app, event| {
        if event.id().as_ref() == APP_MENU_QUIT_ID {
            request_app_quit(app.clone(), "app-menu", false);
        }
    });
    Ok(())
}

/// Evaluates `quit_guard` (inbound host sessions + outbound player) and runs ordered teardown
/// (`player` -> `host` -> `diagnosticsLog`) before exiting the process.
pub fn request_app_quit(app: AppHandle, source: &'static str, force: bool) {
    let Some(state) = app.try_state::<SharedState>() else {
        crate::managed_process::global_registry().begin_shutdown();
        app.exit(0);
        return;
    };
    if force {
        state.quit_in_progress.store(true, Ordering::SeqCst);
    } else if state.quit_in_progress.swap(true, Ordering::SeqCst) {
        return;
    }
    let host = Arc::clone(&state.host);
    let player = Arc::clone(&state.player);
    let inner = Arc::clone(&state.inner);
    let quit_flag_state = app.clone();

    tauri::async_runtime::spawn(async move {
        let (language, diagnostics) = {
            let Ok(guard) = inner.lock() else {
                app.exit(0);
                return;
            };
            (
                guard.preferences.language.clone(),
                Arc::clone(&guard.diagnostics),
            )
        };
        diagnostics.append(
            "desktop",
            &format!("quit requested (source={source}, force={force})"),
        );

        let host_sessions = if host.get_state().await.phase == "running" {
            match tokio::time::timeout(
                Duration::from_millis(DEFAULT_SESSION_REFRESH_TIMEOUT_MS),
                host.refresh(),
            )
            .await
            {
                Ok(Ok(refreshed)) => refreshed.sessions.map(|s| s.len()).unwrap_or(0),
                _ => host
                    .get_state()
                    .await
                    .sessions
                    .map(|s| s.len())
                    .unwrap_or(0),
            }
        } else {
            0
        };
        let player_active = player.is_player_active().await;

        let decision = if force || (host_sessions == 0 && !player_active) {
            QuitDecision::Proceed
        } else {
            let dialog = crate::quit_guard::build_quit_dialog_options(
                &language,
                host_sessions,
                player_active,
            );
            let quit_label = dialog.quit_anyway_label.clone();
            let keep_label = dialog.keep_running_label.clone();
            let (tx, rx) = tokio::sync::oneshot::channel::<bool>();
            let title = dialog.title.clone();
            let description = format!("{}\n\n{}", dialog.message, dialog.detail);
            let dispatch = app.run_on_main_thread(move || {
                let res = rfd::MessageDialog::new()
                    .set_level(rfd::MessageLevel::Warning)
                    .set_title(&title)
                    .set_description(description)
                    .set_buttons(rfd::MessageButtons::OkCancelCustom(
                        quit_label.clone(),
                        keep_label,
                    ))
                    .show();
                let confirmed = match res {
                    rfd::MessageDialogResult::Ok => true,
                    rfd::MessageDialogResult::Custom(label) => label == quit_label,
                    _ => false,
                };
                let _ = tx.send(confirmed);
            });
            let confirmed = if dispatch.is_ok() {
                rx.await.unwrap_or(false)
            } else {
                false
            };
            evaluate_quit_guard(force, &language, host_sessions, player_active, |_| confirmed)
                .await
        };

        if let QuitDecision::Canceled {
            host_sessions,
            player_active,
        } = decision
        {
            diagnostics.append(
                "desktop",
                &format!(
                    "quit canceled (host_sessions={host_sessions}, player_active={player_active}, source={source})"
                ),
            );
            if let Some(st) = quit_flag_state.try_state::<SharedState>() {
                st.quit_in_progress.store(false, Ordering::SeqCst);
            }
            return;
        }

        // Mark shutdown and cancel any in-flight host startup before acquiring op_lock inside teardown.
        crate::managed_process::global_registry().begin_shutdown();
        host.cancel_startup();

        let log_diag = Arc::clone(&diagnostics);
        let log_fn = move |line: &str| log_diag.append("desktop", line);
        let player_step = Arc::clone(&player);
        let host_step = Arc::clone(&host);
        let clipboard_step = app
            .try_state::<SharedState>()
            .map(|st| Arc::clone(&st.clipboard_sync));
        let router_step = app
            .try_state::<SharedState>()
            .map(|st| Arc::clone(&st.network_router));
        let lan_step = app
            .try_state::<SharedState>()
            .map(|st| Arc::clone(&st.lan_discovery));
        let service_step = app
            .try_state::<SharedState>()
            .map(|st| Arc::clone(&st.service_client));
        let sleep_step = app
            .try_state::<SharedState>()
            .map(|st| Arc::clone(&st.sleep_guard));
        let steps = vec![
            TeardownStep {
                name: "clipboardSync",
                run: Box::new(move || {
                    Box::pin(async move {
                        if let Some(sg) = sleep_step {
                            sg.stop();
                        }
                        if let Some(cb) = clipboard_step {
                            cb.stop("app_quit").await;
                        }
                        Ok(())
                    })
                }),
            },
            TeardownStep {
                name: "player",
                run: Box::new(move || {
                    Box::pin(async move {
                        let _ = player_step.stop().await;
                        Ok(())
                    })
                }),
            },
            TeardownStep {
                name: "host",
                run: Box::new(move || {
                    Box::pin(async move {
                        // On persistent Windows service mode, detaching the pipe keeps the host
                        // and overlay tunnels online when preLoginEnabled is true.
                        let has_service = match service_step.as_ref() {
                            Some(slot) => slot.lock().await.is_some(),
                            None => false,
                        };
                        if has_service {
                            if let Some(slot) = service_step {
                                if let Some(client) = slot.lock().await.take() {
                                    client.close().await;
                                }
                            }
                        } else {
                            let _ = host_step.stop().await;
                        }
                        Ok(())
                    })
                }),
            },
            TeardownStep {
                name: "helpers",
                run: Box::new(move || {
                    Box::pin(async move {
                        if let Some(lan) = lan_step {
                            lan.stop();
                        }
                        if let Some(router) = router_step {
                            router.teardown().await;
                        }
                        Ok(())
                    })
                }),
            },
        ];

        let timeout = force.then(|| Duration::from_millis(DEFAULT_FORCE_STEP_TIMEOUT_MS));
        let _ = run_teardown_steps(steps, timeout, &log_fn).await;
        app.exit(0);
    });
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

    #[test]
    fn formats_tray_tooltip_for_pending_pairings_and_hosting_state() {
        assert_eq!(format_tray_tooltip("en", 0, false), "SideLantern");
        assert_eq!(
            format_tray_tooltip("en", 0, true),
            "SideLantern · Host Ready"
        );
        assert_eq!(
            format_tray_tooltip("en", 2, true),
            "SideLantern · 2 pairing request(s)"
        );
        assert_eq!(
            format_tray_tooltip("zh-CN", 1, false),
            "SideLantern · 1 个待处理配对请求"
        );
    }
}
