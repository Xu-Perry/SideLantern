//! Tauri v2 desktop host scaffold for SideLantern (Phase 2.0).

pub mod commands;
pub mod i18n;
pub mod tray;

use commands::SharedState;
use tauri::Manager;

/// Builds and runs the Tauri v2 application shell.
///
/// The main window is intentionally not declared in `tauri.conf.json` so
/// launching with `--tray` starts headless with only the tray icon active.
pub fn run() {
    let args: Vec<String> = std::env::args().collect();
    let start_in_tray = tray::should_start_in_tray(&args);

    let builder = tauri::Builder::default()
        .plugin(tauri_plugin_single_instance::init(|app, argv, _cwd| {
            if !tray::requests_migration(&argv) {
                let _ = tray::show_main_window(app);
            }
        }))
        .manage(SharedState::default())
        .invoke_handler(tauri::generate_handler![
            commands::get_state,
            commands::start_host,
            commands::stop_host,
            commands::restart_host,
            commands::set_allow_remote_control,
            commands::reveal_app_in_finder,
            commands::start_app_drag,
            commands::save_settings,
            commands::set_host_port,
            commands::set_remote_only_mode,
            commands::apply_virtual_display,
            commands::install_virtual_mic,
            commands::uninstall_virtual_mic,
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
            tray::setup_tray(handle)?;
            if !start_in_tray {
                tray::show_main_window(handle)?;
            }
            Ok(())
        })
        .on_window_event(|window, event| {
            if let tauri::WindowEvent::CloseRequested { .. } | tauri::WindowEvent::Destroyed = event {
                if window.label() == tray::MAIN_WINDOW_LABEL {
                    let handle = window.app_handle().clone();
                    if matches!(event, tauri::WindowEvent::Destroyed) {
                        tray::on_main_window_destroyed(&handle);
                    }
                }
            }
        });

    let app = builder
        .build(tauri::generate_context!())
        .expect("failed to build SideLantern Tauri application");

    app.run(|_app_handle, event| {
        if let tauri::RunEvent::ExitRequested { api, code, .. } = event {
            if code.is_none() {
                // Keep the tray-owned process alive when the last window is destroyed.
                api.prevent_exit();
            }
        }
    });
}
