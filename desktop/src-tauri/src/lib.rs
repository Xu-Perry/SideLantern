//! Tauri v2 desktop host core control plane for SideLantern (Phase 2.2).

pub mod client_identity;
pub mod client_store;
pub mod clipboard_sync;
pub mod commands;
pub mod cover_image;
pub mod diagnostics_log;
pub mod easytier;
pub mod engine;
pub mod gamestream_client;
pub mod host_controller;
pub mod host_port;
pub mod i18n;
pub mod lan_discovery;
pub mod managed_process;
pub mod network_router;
pub mod pairing_prompt;
pub mod platform_linux;
pub mod platform_macos;
pub mod platform_windows;
pub mod player_controller;
pub mod preferences;
pub mod profile;
pub mod quit_guard;
pub mod remote_devices;
pub mod remote_error;
pub mod sunshine_api;
pub mod sunshine_config;
pub mod tailscale;
pub mod tray;
pub mod update_manager;
pub mod virtual_display;
pub mod virtual_hid;
pub mod virtual_mic;
pub mod windows_service;
pub mod windows_watcher;

use commands::SharedState;
use std::path::PathBuf;
use std::time::Duration;
use tauri::{Emitter, Manager};

/// Resolves the platform user data directory (`%LOCALAPPDATA%\SideLantern` on Windows,
/// `$XDG_DATA_HOME/SideLantern` or `$HOME/.local/share/SideLantern` on Linux).
pub(crate) fn platform_user_data_dir() -> PathBuf {
    #[cfg(target_os = "macos")]
    {
        platform_macos::default_user_data_dir()
    }
    #[cfg(target_os = "windows")]
    {
        platform_windows::default_user_data_dir()
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        platform_linux::default_user_data_dir()
    }
}

/// Synchronously appends a single line to `desktop.log` without touching `SharedState` locks.
/// Safe to invoke from panic hooks and fallback exit paths where state may be missing or poisoned.
pub(crate) fn log_panic_or_exit_line(line: &str) {
    diagnostics_log::DiagnosticsLog::new(
        platform_user_data_dir(),
        diagnostics_log::DEFAULT_MAX_LOG_BYTES,
    )
    .append("desktop", line);
}

fn extract_panic_payload(info: &std::panic::PanicHookInfo<'_>) -> String {
    if let Some(s) = info.payload().downcast_ref::<&str>() {
        (*s).to_owned()
    } else if let Some(s) = info.payload().downcast_ref::<String>() {
        s.clone()
    } else {
        "<non-string panic payload>".to_owned()
    }
}

fn install_panic_hook() {
    let prev = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |info| {
        let current_thread = std::thread::current();
        let thread_name = current_thread.name().unwrap_or("unnamed");
        let location = info.location().map(|loc| (loc.file(), loc.line()));
        let payload = extract_panic_payload(info);
        let line = diagnostics_log::format_panic_log_line(thread_name, location, &payload);
        log_panic_or_exit_line(&line);
        prev(info);
    }));
}

fn log_exit_event(app_handle: &tauri::AppHandle, line: &str) {
    if let Some(state) = app_handle.try_state::<SharedState>() {
        if let Ok(guard) = state.inner.try_lock() {
            guard.diagnostics.append("desktop", line);
            return;
        }
    }
    log_panic_or_exit_line(line);
}

/// Builds and runs the Tauri v2 application shell.
///
/// Supports `--tray` headless startup, `--export-profile` / `--import-profile` CLI migration,
/// tray-owned window destroy/recreate lifecycle, isolated helper supervisors, cold-start updater
/// checks, and macOS Dock `Reopen`.
pub fn run() {
    platform_linux::apply_gamescope_webkit_workarounds();
    install_panic_hook();
    let args: Vec<String> = std::env::args().collect();
    if tray::requests_migration(&args) {
        let data_dir = platform_user_data_dir();
        let storage = match profile::default_backup_storage() {
            Ok(s) => s,
            Err(err) => {
                eprintln!("Backup storage unavailable: {err}");
                std::process::exit(1);
            }
        };
        match profile::handle_migration_cli(&args, &data_dir.join("host"), storage.as_ref()) {
            Ok(Some(msg)) => {
                println!("{msg}");
                return;
            }
            Ok(None) => {}
            Err(err) => {
                eprintln!("{err}");
                std::process::exit(1);
            }
        }
    }

    let start_in_tray = tray::should_start_in_tray(&args);

    let builder = tauri::Builder::default()
        .plugin(tauri_plugin_single_instance::init(|app, argv, _cwd| {
            if !tray::requests_migration(&argv) {
                let _ = tray::show_main_window(app);
            }
        }))
        .manage(SharedState::default())
        .manage(tray::TrayRecoveryHandle::default())
        .manage(windows_watcher::WindowsWatcherHandle::default())
        .invoke_handler(tauri::generate_handler![
            commands::get_state,
            commands::start_host,
            commands::stop_host,
            commands::restart_host,
            commands::set_allow_remote_control,
            commands::set_launch_at_login,
            commands::set_prevent_sleep,
            commands::reveal_app_in_finder,
            commands::start_app_drag,
            commands::save_settings,
            commands::set_host_port,
            commands::set_remote_only_mode,
            commands::apply_virtual_display,
            commands::restart_virtual_display,
            commands::install_virtual_mic,
            commands::uninstall_virtual_mic,
            commands::get_gamepad_driver_status,
            commands::apply_gamepad_driver,
            commands::apply_gamepad_mode,
            commands::set_remote_access_enabled,
            commands::set_remote_access_listen_port,
            commands::login_remote_access,
            commands::logout_remote_access,
            commands::easytier_set_enabled,
            commands::easytier_get_invite,
            commands::easytier_import_invite,
            commands::easytier_regenerate,
            commands::easytier_set_peers,
            commands::easytier_set_listen_port,
            commands::probe_tailscale_host,
            commands::warmup_remote_devices,
            commands::refresh_remote_devices,
            commands::add_remote_host,
            commands::remove_remote_host,
            commands::pair_remote_host,
            commands::cancel_remote_pairing,
            commands::unpair_remote_host,
            commands::get_remote_host_details,
            commands::start_remote_stream,
            commands::stop_remote_stream,
            commands::set_client_stream_settings,
            commands::copy_text,
            commands::set_preferences,
            commands::approve_pairing,
            commands::cancel_pairing,
            commands::unpair,
            commands::request_permission,
            commands::open_permission_settings,
            commands::get_applications,
            commands::save_application,
            commands::delete_application,
            commands::open_logs,
            commands::get_logs,
            commands::export_logs,
            commands::pick_cover_image,
            commands::update_get_state,
            commands::update_check,
            commands::update_download,
            commands::update_cancel,
            commands::update_ignore,
            commands::update_dismiss_banner,
            commands::update_install,
            commands::update_quit_for_install,
            commands::update_open_download_page,
            commands::pairing_get_state,
            commands::pairing_approve_pairing,
            commands::pairing_cancel_pairing,
            commands::pairing_dismiss,
        ])
        .setup(move |app| {
            let handle = app.handle();
            tray::apply_activation_policy(handle, !start_in_tray);
            #[cfg(target_os = "macos")]
            tray::setup_app_menu(handle)?;
            #[cfg(target_os = "linux")]
            let _ = tray::setup_tray_best_effort(handle);
            #[cfg(not(target_os = "linux"))]
            tray::setup_tray(handle)?;
            tray::schedule_tray_recovery(handle, "startup_verify", 0);
            if !start_in_tray || !tray::can_live_in_tray() {
                tray::show_main_window(handle)?;
            }

            {
                let watcher_app = handle.clone();
                let debounce_state = std::sync::Mutex::new((None::<u64>, None::<u64>));
                if let Some(watcher) = windows_watcher::WindowsBroadcastWatcher::start(move |event| {
                    let now_ms = std::time::SystemTime::now()
                        .duration_since(std::time::UNIX_EPOCH)
                        .map(|d| d.as_millis() as u64)
                        .unwrap_or(0);
                    let should_log = match &event {
                        windows_watcher::BroadcastEvent::DisplayChange { .. } => debounce_state
                            .lock()
                            .map(|mut g| {
                                if windows_watcher::should_log_debounced(
                                    g.0,
                                    now_ms,
                                    windows_watcher::BROADCAST_DEBOUNCE_MS,
                                ) {
                                    g.0 = Some(now_ms);
                                    true
                                } else {
                                    false
                                }
                            })
                            .unwrap_or(true),
                        windows_watcher::BroadcastEvent::TaskbarCreated => debounce_state
                            .lock()
                            .map(|mut g| {
                                if windows_watcher::should_log_debounced(
                                    g.1,
                                    now_ms,
                                    windows_watcher::BROADCAST_DEBOUNCE_MS,
                                ) {
                                    g.1 = Some(now_ms);
                                    true
                                } else {
                                    false
                                }
                            })
                            .unwrap_or(true),
                        _ => true,
                    };
                    if should_log {
                        let line = windows_watcher::format_broadcast_log(&event);
                        match event {
                            windows_watcher::BroadcastEvent::QueryEndSession { .. }
                            | windows_watcher::BroadcastEvent::EndSession { .. } => {
                                // Never block OS shutdown or Restart Manager on SharedState locks.
                                log_panic_or_exit_line(&line);
                            }
                            _ => log_exit_event(&watcher_app, &line),
                        }
                    }
                    match event {
                        windows_watcher::BroadcastEvent::PowerResume { .. } => {
                            tray::schedule_tray_recovery(
                                &watcher_app,
                                "power_resume",
                                windows_watcher::BROADCAST_DEBOUNCE_MS,
                            );
                        }
                        windows_watcher::BroadcastEvent::DisplayChange { .. } => {
                            tray::schedule_tray_recovery(
                                &watcher_app,
                                "display_change",
                                windows_watcher::BROADCAST_DEBOUNCE_MS,
                            );
                        }
                        windows_watcher::BroadcastEvent::TaskbarCreated => {
                            tray::schedule_tray_recovery(
                                &watcher_app,
                                "taskbar_created",
                                windows_watcher::BROADCAST_DEBOUNCE_MS,
                            );
                        }
                        _ => {}
                    }
                }) {
                    if let Some(slot) = handle.try_state::<windows_watcher::WindowsWatcherHandle>() {
                        slot.set(watcher);
                    }
                }
            }

            if let Some(state) = handle.try_state::<SharedState>() {
                let resource_dir = handle.path().resource_dir().ok();
                state.attach_app_handle(handle.clone(), resource_dir);
                state.lan_discovery.start();
                state.updater.init_cleanup();

                let startup_handle = handle.clone();
                tauri::async_runtime::spawn(async move {
                    if let Some(st) = startup_handle.try_state::<SharedState>() {
                        st.run_startup_services().await;
                        let snapshot = st.build_snapshot();
                        let _ = startup_handle.emit(commands::EVENT_STATE, &snapshot);
                        tray::refresh_tray_menu(&startup_handle);
                    }
                });

                let poll_handle = handle.clone();
                tauri::async_runtime::spawn(async move {
                    let mut interval = tokio::time::interval(Duration::from_millis(
                        pairing_prompt::PAIRING_POLL_INTERVAL_MS,
                    ));
                    interval.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);
                    // Skip the immediate first tick so cold startup finishes without racing.
                    interval.tick().await;
                    loop {
                        interval.tick().await;
                        let Some(st) = poll_handle.try_state::<SharedState>() else {
                            break;
                        };
                        if st
                            .quit_in_progress
                            .load(std::sync::atomic::Ordering::SeqCst)
                        {
                            break;
                        }
                        st.run_polling_tick(&poll_handle).await;
                    }
                });

                let emit_handle = handle.clone();
                tauri::async_runtime::spawn(async move {
                    tokio::time::sleep(Duration::from_millis(update_manager::COLD_START_DELAY_MS))
                        .await;
                    let Some(st) = emit_handle.try_state::<SharedState>() else {
                        return;
                    };
                    if st
                        .quit_in_progress
                        .load(std::sync::atomic::Ordering::SeqCst)
                    {
                        return;
                    }
                    let host_active = st
                        .host
                        .get_state()
                        .await
                        .sessions
                        .is_some_and(|s| !s.is_empty());
                    let player_active = st.player.is_player_active().await;
                    let _ = st
                        .updater
                        .check_for_updates(false, host_active || player_active)
                        .await;
                });
            }
            Ok(())
        })
        .on_window_event(|window, event| match event {
            tauri::WindowEvent::CloseRequested { api, .. } => {
                if window.label() == tray::MAIN_WINDOW_LABEL {
                    api.prevent_close();
                    if tray::should_close_to_tray(
                        tray::has_tray(),
                        platform_linux::is_gamescope_session(),
                    ) {
                        tray::destroy_main_window_to_tray(window.app_handle());
                    } else {
                        tray::request_app_quit(window.app_handle().clone(), "window-close", false);
                    }
                }
            }
            tauri::WindowEvent::Focused(true) => {
                if window.label() == tray::MAIN_WINDOW_LABEL {
                    if let Some(state) = window.try_state::<SharedState>() {
                        state.trigger_resume_update_check(window.app_handle());
                    }
                }
            }
            tauri::WindowEvent::Resized(_) => {
                if window.label() == tray::MAIN_WINDOW_LABEL
                    && window.is_minimized().unwrap_or(false)
                    && !player_controller::is_hidden_for_player()
                    && tray::should_destroy_on_minimize(
                        tray::has_tray(),
                        platform_linux::is_gamescope_session(),
                    )
                {
                    tray::destroy_main_window_to_tray(window.app_handle());
                }
            }
            tauri::WindowEvent::Destroyed => {
                if window.label() == tray::MAIN_WINDOW_LABEL {
                    tray::on_main_window_destroyed(window.app_handle());
                }
            }
            _ => {}
        });

    let app = builder
        .build(tauri::generate_context!())
        .expect("failed to build SideLantern Tauri application");

    app.run(|app_handle, event| match event {
        #[cfg(target_os = "macos")]
        tauri::RunEvent::Reopen { .. } => {
            if !managed_process::global_registry().is_shutting_down() {
                let _ = tray::show_main_window(app_handle);
            }
        }
        tauri::RunEvent::ExitRequested { api, code, .. } => {
            let shutting_down = managed_process::global_registry().is_shutting_down();
            let has_tray = tray::has_tray();
            let is_gamescope = platform_linux::is_gamescope_session();
            let prevent = code.is_none()
                && tray::should_prevent_exit_without_windows(has_tray, is_gamescope, shutting_down);
            log_exit_event(
                app_handle,
                &format!(
                    "RunEvent::ExitRequested (code={code:?}, shutting_down={shutting_down}, has_tray={has_tray}, gamescope={is_gamescope}, prevented={prevent})"
                ),
            );
            if prevent {
                // Keep the tray-owned process alive when the last window is destroyed.
                api.prevent_exit();
            }
        }
        tauri::RunEvent::Exit => {
            log_exit_event(app_handle, "RunEvent::Exit");
            // Bounded, deadlock-free synchronous final cleanup for Cmd+Q, Dock Quit, and
            // any exit path where async teardown did not complete. Never touches Tokio locks.
            managed_process::global_registry().begin_shutdown();
            if let Some(slot) = app_handle.try_state::<windows_watcher::WindowsWatcherHandle>() {
                slot.stop();
            }
            if let Some(state) = app_handle.try_state::<SharedState>() {
                state.sleep_guard.stop();
            }
            let _ = managed_process::global_registry().shutdown_all_sync(
                managed_process::DEFAULT_EXIT_TERM_WAIT,
                managed_process::DEFAULT_EXIT_KILL_WAIT,
            );
        }
        _ => {}
    });
}
