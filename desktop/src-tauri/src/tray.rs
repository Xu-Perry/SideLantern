//! System tray lifecycle, main window destroy/recreate management, and macOS activation policy hooks.

use tauri::image::Image;
use tauri::menu::{Menu, MenuItem, PredefinedMenuItem};
use tauri::tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent};
use tauri::{AppHandle, Manager, WebviewUrl, WebviewWindowBuilder};

use crate::commands::SharedState;
use crate::i18n;
use crate::quit_guard::{
    evaluate_quit_guard, quit_step_timeout, run_teardown_steps, QuitDecision, TeardownStep,
    DEFAULT_SESSION_REFRESH_TIMEOUT_MS,
};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

static HAS_TRAY: AtomicBool = AtomicBool::new(false);

/// Returns `true` when a system tray icon was successfully created for this session.
pub fn has_tray() -> bool {
    HAS_TRAY.load(Ordering::SeqCst)
}

/// Records whether a system tray icon is available for this session.
pub fn set_has_tray(available: bool) {
    HAS_TRAY.store(available, Ordering::SeqCst);
}

/// Returns `true` when closing the main window should hide/destroy it to the tray
/// rather than quitting the application.
pub fn should_close_to_tray(has_tray: bool, is_gamescope: bool) -> bool {
    has_tray && !is_gamescope
}

/// Returns `true` when minimizing the main window should destroy it to release WebView memory.
pub fn should_destroy_on_minimize(has_tray: bool, is_gamescope: bool) -> bool {
    has_tray && !is_gamescope
}

/// Returns `true` when `RunEvent::ExitRequested` (with `code.is_none()`) should prevent exit
/// to keep a tray-owned background process alive.
pub fn should_prevent_exit_without_windows(
    has_tray: bool,
    is_gamescope: bool,
    shutting_down: bool,
) -> bool {
    !shutting_down && has_tray && !is_gamescope
}

/// Returns `true` when the runtime can safely stay alive in the tray without a visible window.
pub fn can_live_in_tray() -> bool {
    should_close_to_tray(has_tray(), crate::platform_linux::is_gamescope_session())
}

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

/// Backoff delays (ms) between bounded Windows tray rebuild attempts.
pub const TRAY_RETRY_DELAYS_MS: &[u64] = &[500, 1_500, 4_000, 8_000];
/// Minimum cooldown (ms) between separate tray recovery sequences.
pub const TRAY_REBUILD_COOLDOWN_MS: u64 = 1_500;

/// Pure state machine serializing, debouncing, and bounding tray recovery attempts.
#[derive(Debug, Default)]
pub struct TrayRecoveryState {
    /// Whether a rebuild loop is currently running.
    pub in_progress: bool,
    /// Timestamp (ms) of the last recovery start, used to enforce cooldown.
    pub last_attempt_ms: Option<u64>,
    /// Monotonic identifier of the active recovery sequence.
    pub recovery_seq: u64,
    /// Monotonic generation used to collapse bursts of wake/display/taskbar events.
    pub debounce_gen: u64,
}

impl TrayRecoveryState {
    /// Advances the debounce generation and returns the new token.
    pub fn bump_debounce(&mut self) -> u64 {
        self.debounce_gen = self.debounce_gen.wrapping_add(1);
        self.debounce_gen
    }

    /// Returns `true` when `gen` is still the latest scheduled debounce token.
    pub fn is_latest_debounce(&self, gen: u64) -> bool {
        self.debounce_gen == gen
    }

    /// Attempts to start a recovery sequence, enforcing single-flight and cooldown guards.
    pub fn try_begin_recovery(&mut self, now_ms: u64, cooldown_ms: u64) -> Option<u64> {
        if self.in_progress {
            return None;
        }
        if let Some(prev) = self.last_attempt_ms {
            if now_ms >= prev && now_ms - prev < cooldown_ms {
                return None;
            }
        }
        self.in_progress = true;
        self.last_attempt_ms = Some(now_ms);
        self.recovery_seq = self.recovery_seq.wrapping_add(1);
        Some(self.recovery_seq)
    }

    /// Clears the in-flight flag when `seq` matches the active recovery sequence.
    pub fn finish_recovery(&mut self, seq: u64) {
        if self.recovery_seq == seq {
            self.in_progress = false;
        }
    }

    /// Returns the retry backoff delay (ms) for zero-based `attempt_index`.
    pub fn next_retry_delay_ms(attempt_index: usize) -> Option<u64> {
        TRAY_RETRY_DELAYS_MS.get(attempt_index).copied()
    }
}

/// Managed Tauri state wrapper for [`TrayRecoveryState`].
#[derive(Default)]
pub struct TrayRecoveryHandle(pub Mutex<TrayRecoveryState>);

fn log_desktop(app: &AppHandle, line: &str) {
    if let Some(state) = app.try_state::<SharedState>() {
        if let Ok(guard) = state.inner.lock() {
            guard.diagnostics.append("desktop", line);
        }
    }
}

#[cfg(target_os = "windows")]
fn now_epoch_ms() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

#[cfg(target_os = "windows")]
fn is_app_quitting(app: &AppHandle) -> bool {
    crate::managed_process::global_registry().is_shutting_down()
        || app
            .try_state::<SharedState>()
            .is_some_and(|st| st.quit_in_progress.load(Ordering::SeqCst))
}

/// Evaluates Windows tray health from handle presence, `NIM_MODIFY` tooltip probe, and optional
/// `Shell_NotifyIconGetRect` result. `rect_result == Ok(None)` is treated as healthy because
/// Windows 10/11 returns `S_FALSE` for valid icons parked inside the notification overflow flyout.
pub fn evaluate_tray_health(
    has_handle: bool,
    set_tooltip_result: Result<(), String>,
    rect_result: Result<Option<()>, String>,
) -> Result<(), String> {
    if !has_handle {
        return Err("tray icon handle missing".to_owned());
    }
    if let Err(err) = set_tooltip_result {
        return Err(format!("set_tooltip failed: {err}"));
    }
    if let Err(err) = rect_result {
        return Err(format!("tray rect error: {err}"));
    }
    Ok(())
}

/// Checks whether the Windows system tray icon handle exists and responds to `NIM_MODIFY`.
#[cfg(target_os = "windows")]
pub fn check_tray_health(app: &AppHandle) -> Result<(), String> {
    let Some(tray) = app.tray_by_id(TRAY_ID) else {
        return evaluate_tray_health(false, Ok(()), Ok(None));
    };
    let (language, hosting, pairings) = current_tray_context(app);
    let tooltip = format_tray_tooltip(&language, pairings.len(), hosting);
    let tooltip_res = tray.set_tooltip(Some(&tooltip)).map_err(|e| e.to_string());
    let rect_res = tray
        .rect()
        .map(|opt| opt.map(|_| ()))
        .map_err(|e| e.to_string());
    evaluate_tray_health(true, tooltip_res, rect_res)
}

/// Removes and recreates the tray icon on the current (main) thread.
pub fn rebuild_tray_now(app: &AppHandle) -> tauri::Result<()> {
    let _ = app.remove_tray_by_id(TRAY_ID);
    setup_tray(app)
}

/// Schedules a non-blocking, debounced tray health check and bounded rebuild on Windows.
/// No-op on non-Windows platforms.
pub fn schedule_tray_recovery(app: &AppHandle, reason: &'static str, initial_delay_ms: u64) {
    #[cfg(target_os = "windows")]
    {
        if is_app_quitting(app) {
            return;
        }
        let debounce_gen = if initial_delay_ms > 0 {
            let Some(handle) = app.try_state::<TrayRecoveryHandle>() else {
                return;
            };
            let Ok(mut st) = handle.0.lock() else {
                return;
            };
            Some(st.bump_debounce())
        } else {
            None
        };

        let app_clone = app.clone();
        tauri::async_runtime::spawn(async move {
            if initial_delay_ms > 0 {
                tokio::time::sleep(Duration::from_millis(initial_delay_ms)).await;
                if let Some(expected_gen) = debounce_gen {
                    let is_latest = app_clone
                        .try_state::<TrayRecoveryHandle>()
                        .and_then(|h| h.0.lock().ok().map(|s| s.is_latest_debounce(expected_gen)))
                        .unwrap_or(false);
                    if !is_latest {
                        return;
                    }
                }
            }
            if is_app_quitting(&app_clone) {
                return;
            }
            let seq = {
                let Some(handle) = app_clone.try_state::<TrayRecoveryHandle>() else {
                    return;
                };
                let Ok(mut st) = handle.0.lock() else {
                    return;
                };
                st.try_begin_recovery(now_epoch_ms(), TRAY_REBUILD_COOLDOWN_MS)
            };
            let Some(seq) = seq else {
                return;
            };

            let finish = |app_ref: &AppHandle, s: u64| {
                if let Some(handle) = app_ref.try_state::<TrayRecoveryHandle>() {
                    if let Ok(mut st) = handle.0.lock() {
                        st.finish_recovery(s);
                    }
                }
            };

            match check_tray_health(&app_clone) {
                Ok(()) => {
                    finish(&app_clone, seq);
                    return;
                }
                Err(err) => {
                    log_desktop(
                        &app_clone,
                        &format!("tray unhealthy (reason={reason}, err={err}); starting bounded rebuild"),
                    );
                }
            }

            let total_attempts = TRAY_RETRY_DELAYS_MS.len();
            for (idx, delay_ms) in TRAY_RETRY_DELAYS_MS.iter().copied().enumerate() {
                if is_app_quitting(&app_clone) {
                    finish(&app_clone, seq);
                    return;
                }
                let attempt = idx + 1;
                let (tx, rx) = tokio::sync::oneshot::channel::<Result<(), String>>();
                let rebuild_app = app_clone.clone();
                let dispatched = app_clone.run_on_main_thread(move || {
                    let res = rebuild_tray_now(&rebuild_app).map_err(|e| e.to_string());
                    let _ = tx.send(res);
                });
                let build_res = match dispatched {
                    Ok(()) => rx
                        .await
                        .unwrap_or_else(|_| Err("rebuild channel dropped".to_owned())),
                    Err(e) => Err(format!("main-thread dispatch failed: {e}")),
                };
                match build_res {
                    Ok(()) => match check_tray_health(&app_clone) {
                        Ok(()) => {
                            log_desktop(
                                &app_clone,
                                &format!("tray rebuilt successfully (reason={reason}, attempt={attempt}/{total_attempts})"),
                            );
                            finish(&app_clone, seq);
                            return;
                        }
                        Err(health_err) => {
                            log_desktop(
                                &app_clone,
                                &format!("tray rebuild still unhealthy (reason={reason}, attempt={attempt}/{total_attempts}, err={health_err})"),
                            );
                        }
                    },
                    Err(err) => {
                        log_desktop(
                            &app_clone,
                            &format!("tray rebuild failed (reason={reason}, attempt={attempt}/{total_attempts}, err={err})"),
                        );
                    }
                }
                if idx + 1 < total_attempts {
                    tokio::time::sleep(Duration::from_millis(delay_ms)).await;
                }
            }

            log_desktop(
                &app_clone,
                &format!("tray rebuild exhausted retries (reason={reason}, attempts={total_attempts})"),
            );
            finish(&app_clone, seq);
        });
    }
    #[cfg(not(target_os = "windows"))]
    let _ = (app, reason, initial_delay_ms);
}

/// Refreshes the system tray tooltip and context menu with pending pairings and localized labels.
pub fn update_tray_menu(app: &AppHandle, pairings: &[serde_json::Value]) {
    let Some(tray) = app.tray_by_id(TRAY_ID) else {
        if has_tray() {
            schedule_tray_recovery(app, "update_tray_menu_missing", 0);
        }
        return;
    };
    let (language, hosting, _) = current_tray_context(app);
    let tooltip = format_tray_tooltip(&language, pairings.len(), hosting);
    if let Err(err) = tray.set_tooltip(Some(&tooltip)) {
        log_desktop(app, &format!("tray set_tooltip failed: {err}"));
        schedule_tray_recovery(app, "set_tooltip_failed", 0);
    }
    match build_tray_menu(app, &language, pairings) {
        Ok(menu) => {
            if let Err(err) = tray.set_menu(Some(menu)) {
                log_desktop(app, &format!("tray set_menu failed: {err}"));
                schedule_tray_recovery(app, "set_menu_failed", 0);
            }
        }
        Err(err) => {
            log_desktop(app, &format!("tray build_menu failed: {err}"));
        }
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

    match builder.build(app) {
        Ok(_) => {
            set_has_tray(true);
            Ok(())
        }
        Err(err) => {
            set_has_tray(false);
            Err(err)
        }
    }
}

/// Creates the system tray icon in best-effort mode for Linux / Gamescope sessions where
/// no StatusNotifierHost / SNI tray may exist. Never aborts startup on failure.
pub fn setup_tray_best_effort(app: &AppHandle) -> bool {
    match setup_tray(app) {
        Ok(()) => true,
        Err(err) => {
            set_has_tray(false);
            log_desktop(
                app,
                &format!("system tray unavailable, continuing without tray: {err}"),
            );
            false
        }
    }
}

/// Shows and focuses the main window, recreating it if previously destroyed on minimize/close.
pub fn show_main_window(app: &AppHandle) -> tauri::Result<()> {
    apply_activation_policy(app, true);
    let in_gamescope = crate::platform_linux::is_gamescope_session();
    let shown = if let Some(window) = app.get_webview_window(MAIN_WINDOW_LABEL) {
        let _ = window.unminimize();
        window.show()?;
        if in_gamescope {
            let _ = window.set_fullscreen(true);
        }
        window.set_focus()?;
        Ok(())
    } else {
        let mut builder =
            WebviewWindowBuilder::new(app, MAIN_WINDOW_LABEL, WebviewUrl::App("index.html".into()))
                .title("SideLantern")
                .inner_size(1120.0, 800.0)
                .min_inner_size(680.0, 560.0)
                .resizable(true)
                .visible(true)
                .focused(true);
        if in_gamescope {
            builder = builder.fullscreen(true);
        }
        builder.build().map(|_| ())
    };
    if shown.is_ok() {
        crate::player_controller::clear_destroyed_for_player();
        schedule_tray_recovery(app, "show_main_window", 0);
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
        let line = format!("quit requested (source={source}, force={force}, reason=missing_state)");
        crate::log_panic_or_exit_line(&line);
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
                let line = format!(
                    "quit requested (source={source}, force={force}, reason=poisoned_state)"
                );
                crate::log_panic_or_exit_line(&line);
                crate::managed_process::global_registry().begin_shutdown();
                app.exit(0);
                return;
            };
            (
                guard.preferences.language.clone(),
                Arc::clone(&guard.diagnostics),
            )
        };
        let quit_started = std::time::Instant::now();
        diagnostics.append(
            "desktop",
            &format!("quit requested (source={source}, force={force})"),
        );

        let phase_inst = std::time::Instant::now();
        let host_phase = host.get_state().await.phase;
        diagnostics.append(
            "desktop",
            &format!(
                "quit phase: host.get_state done ({}ms, phase={host_phase})",
                phase_inst.elapsed().as_millis()
            ),
        );
        let host_sessions = if host_phase == "running" {
            let refresh_inst = std::time::Instant::now();
            let sessions = match tokio::time::timeout(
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
            };
            diagnostics.append(
                "desktop",
                &format!(
                    "quit phase: host.refresh done ({}ms, sessions={sessions})",
                    refresh_inst.elapsed().as_millis()
                ),
            );
            sessions
        } else {
            0
        };
        let player_inst = std::time::Instant::now();
        let player_active = player.is_player_active().await;
        diagnostics.append(
            "desktop",
            &format!(
                "quit phase: player.is_player_active done ({}ms, active={player_active})",
                player_inst.elapsed().as_millis()
            ),
        );

        let decision = if force || (host_sessions == 0 && !player_active) {
            QuitDecision::Proceed
        } else {
            let dialog_inst = std::time::Instant::now();
            diagnostics.append("desktop", "quit phase: dialog start");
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
            diagnostics.append(
                "desktop",
                &format!(
                    "quit phase: dialog done ({}ms, confirmed={confirmed})",
                    dialog_inst.elapsed().as_millis()
                ),
            );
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
        let cb_diag = Arc::clone(&diagnostics);
        let pl_diag = Arc::clone(&diagnostics);
        let host_diag = Arc::clone(&diagnostics);
        let helper_diag = Arc::clone(&diagnostics);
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
                        let inst = std::time::Instant::now();
                        cb_diag.append("desktop", "quit step clipboardSync start");
                        if let Some(sg) = sleep_step {
                            sg.stop();
                        }
                        if let Some(cb) = clipboard_step {
                            cb.stop("app_quit").await;
                        }
                        cb_diag.append(
                            "desktop",
                            &format!("quit step clipboardSync done ({}ms)", inst.elapsed().as_millis()),
                        );
                        Ok(())
                    })
                }),
            },
            TeardownStep {
                name: "player",
                run: Box::new(move || {
                    Box::pin(async move {
                        let inst = std::time::Instant::now();
                        pl_diag.append("desktop", "quit step player start");
                        let _ = player_step.stop().await;
                        pl_diag.append(
                            "desktop",
                            &format!("quit step player done ({}ms)", inst.elapsed().as_millis()),
                        );
                        Ok(())
                    })
                }),
            },
            TeardownStep {
                name: "host",
                run: Box::new(move || {
                    Box::pin(async move {
                        let inst = std::time::Instant::now();
                        // On persistent Windows service mode, detaching the pipe keeps the host
                        // and overlay tunnels online when preLoginEnabled is true.
                        let has_service = match service_step.as_ref() {
                            Some(slot) => slot.lock().await.is_some(),
                            None => false,
                        };
                        host_diag.append(
                            "desktop",
                            &format!("quit step host start (has_service={has_service})"),
                        );
                        if has_service {
                            if let Some(slot) = service_step {
                                let maybe_client = slot.lock().await.take();
                                if let Some(client) = maybe_client {
                                    client.close().await;
                                    host_diag.append(
                                        "desktop",
                                        &format!(
                                            "quit step host client.close done ({}ms)",
                                            inst.elapsed().as_millis()
                                        ),
                                    );
                                }
                            }
                        } else {
                            let _ = host_step.stop().await;
                            host_diag.append(
                                "desktop",
                                &format!("quit step host stop done ({}ms)", inst.elapsed().as_millis()),
                            );
                        }
                        Ok(())
                    })
                }),
            },
            TeardownStep {
                name: "helpers",
                run: Box::new(move || {
                    Box::pin(async move {
                        let inst = std::time::Instant::now();
                        helper_diag.append("desktop", "quit step helpers start");
                        if let Some(lan) = lan_step {
                            lan.stop();
                        }
                        if let Some(router) = router_step {
                            router.teardown().await;
                        }
                        helper_diag.append(
                            "desktop",
                            &format!("quit step helpers done ({}ms)", inst.elapsed().as_millis()),
                        );
                        Ok(())
                    })
                }),
            },
        ];

        let timeout = Some(quit_step_timeout(force));
        let _ = run_teardown_steps(steps, timeout, &log_fn).await;
        diagnostics.append(
            "desktop",
            &format!(
                "quit phase: calling app.exit(0) (total={}ms)",
                quit_started.elapsed().as_millis()
            ),
        );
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

    #[test]
    fn serializes_debounces_and_bounds_tray_recovery_state() {
        let mut st = TrayRecoveryState::default();
        let g1 = st.bump_debounce();
        assert!(st.is_latest_debounce(g1));
        let g2 = st.bump_debounce();
        assert!(!st.is_latest_debounce(g1));
        assert!(st.is_latest_debounce(g2));

        let seq1 = st.try_begin_recovery(10_000, TRAY_REBUILD_COOLDOWN_MS).unwrap();
        assert_eq!(st.try_begin_recovery(10_100, TRAY_REBUILD_COOLDOWN_MS), None);
        // Stale sequence must not release the active lock.
        st.finish_recovery(seq1.wrapping_add(99));
        assert!(st.in_progress);

        st.finish_recovery(seq1);
        assert!(!st.in_progress);
        // Still inside cooldown window.
        assert_eq!(st.try_begin_recovery(11_000, TRAY_REBUILD_COOLDOWN_MS), None);
        let seq2 = st.try_begin_recovery(11_500, TRAY_REBUILD_COOLDOWN_MS).unwrap();
        assert_ne!(seq1, seq2);
        st.finish_recovery(seq2);

        assert_eq!(TrayRecoveryState::next_retry_delay_ms(0), Some(500));
        assert_eq!(TrayRecoveryState::next_retry_delay_ms(1), Some(1_500));
        assert_eq!(TrayRecoveryState::next_retry_delay_ms(2), Some(4_000));
        assert_eq!(TrayRecoveryState::next_retry_delay_ms(3), Some(8_000));
        assert_eq!(TrayRecoveryState::next_retry_delay_ms(4), None);
    }

    #[test]
    fn evaluates_overflow_tray_icon_as_healthy_and_missing_icon_as_unhealthy() {
        // Visible icon with rect.
        assert_eq!(evaluate_tray_health(true, Ok(()), Ok(Some(()))), Ok(()));
        // Valid icon parked in Windows 10/11 overflow flyout (Shell_NotifyIconGetRect -> S_FALSE / None).
        assert_eq!(evaluate_tray_health(true, Ok(()), Ok(None)), Ok(()));
        // Missing Tauri tray handle.
        assert!(evaluate_tray_health(false, Ok(()), Ok(None))
            .unwrap_err()
            .contains("missing"));
        // Explorer lost the icon (Shell_NotifyIconW(NIM_MODIFY) failed).
        assert!(
            evaluate_tray_health(true, Err("shell error".to_owned()), Ok(None))
                .unwrap_err()
                .contains("set_tooltip failed")
        );
        // IPC/main-thread error querying rect.
        assert!(
            evaluate_tray_health(true, Ok(()), Err("dispatch failed".to_owned()))
                .unwrap_err()
                .contains("tray rect error")
        );
    }

    #[test]
    fn disables_close_and_minimize_to_tray_without_tray_or_in_gamescope() {
        // Desktop session with a working tray keeps close/minimize-to-tray behavior.
        assert!(should_close_to_tray(true, false));
        assert!(should_destroy_on_minimize(true, false));
        assert!(should_prevent_exit_without_windows(true, false, false));
        assert!(!should_prevent_exit_without_windows(true, false, true));

        // Missing tray must quit cleanly and never destroy-on-minimize or prevent exit.
        assert!(!should_close_to_tray(false, false));
        assert!(!should_destroy_on_minimize(false, false));
        assert!(!should_prevent_exit_without_windows(false, false, false));

        // Gamescope must always quit cleanly even if a tray exists.
        assert!(!should_close_to_tray(true, true));
        assert!(!should_destroy_on_minimize(true, true));
        assert!(!should_prevent_exit_without_windows(true, true, false));
        assert!(!should_close_to_tray(false, true));
        assert!(!should_destroy_on_minimize(false, true));
        assert!(!should_prevent_exit_without_windows(false, true, false));
    }
}
