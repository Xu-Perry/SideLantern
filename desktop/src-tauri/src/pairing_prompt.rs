//! Inbound pairing prompt coordinator, popup `WebviewWindow` lifecycle, and attention cues.
//!
//! Mirrors `desktop/lib/pairing-prompt-controller.cjs` and the pairing popup management
//! in `desktop/main.cjs`.

use crate::commands::{EVENT_OPEN_PAIRING_PROMPT, EVENT_PAIRING_STATE};
use crate::host_controller::HostState;
use crate::tray::{MAIN_WINDOW_LABEL, PAIRING_WINDOW_LABEL};
use serde_json::{json, Value};
use std::collections::BTreeSet;
use std::sync::{Arc, Mutex};
use std::time::{Duration, SystemTime, UNIX_EPOCH};
use tauri::{AppHandle, Emitter, Manager, WebviewUrl, WebviewWindowBuilder};

pub const DEFAULT_NOTIFICATION_COOLDOWN_MS: u64 = 3_000;
/// Polling interval matching `desktop/main.cjs` (`setInterval(..., 1500)`).
pub const PAIRING_POLL_INTERVAL_MS: u64 = 1_500;
/// Pairing popup logical width matching Electron (`desktop/main.cjs`).
pub const PAIRING_POPUP_WIDTH: f64 = 400.0;
/// Pairing popup logical height matching Electron (`desktop/main.cjs`).
pub const PAIRING_POPUP_HEIGHT: f64 = 368.0;
/// Hold delay after approving the last pairing request so success feedback stays visible.
pub const PAIRING_POPUP_HOLD_SUCCESS_MS: u64 = 900;
/// Hold delay after a failed PIN submission so error feedback stays visible.
pub const PAIRING_POPUP_HOLD_ERROR_MS: u64 = 4_000;

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

/// Computes top-right (macOS) or bottom-right (Windows/other) logical popup position.
pub fn popup_position_for_work_area(
    work_x: f64,
    work_y: f64,
    work_width: f64,
    work_height: f64,
    is_macos: bool,
) -> (f64, f64) {
    let x = (work_x + work_width - PAIRING_POPUP_WIDTH - 16.0).round();
    let y = if is_macos {
        (work_y + 16.0).round()
    } else {
        (work_y + work_height - PAIRING_POPUP_HEIGHT - 16.0).round()
    };
    (x, y)
}

/// Tracks in-flight popup PIN approvals and feedback hold delays (matching `desktop/main.cjs`).
#[derive(Debug, Default)]
pub struct PairingPopupGuard {
    approving_count: usize,
    hold_until_ms: u64,
    close_timer_seq: u64,
}

/// Decision returned by [`PairingPopupGuard::evaluate_close`].
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PopupCloseDecision {
    CloseNow,
    Defer { remaining_ms: u64, seq: u64 },
    SuppressApproving,
}

impl PairingPopupGuard {
    /// Marks a pairing approval request as started.
    pub fn begin_approve(&mut self) {
        self.approving_count += 1;
    }

    /// Marks an approval attempt as succeeded and extends hold when queue is empty.
    pub fn finish_approve_success(&mut self, queue_empty: bool, current_ms: u64) -> bool {
        if queue_empty {
            self.hold_until_ms = self
                .hold_until_ms
                .max(current_ms.saturating_add(PAIRING_POPUP_HOLD_SUCCESS_MS));
        }
        self.approving_count = self.approving_count.saturating_sub(1);
        self.approving_count == 0 && queue_empty
    }

    /// Marks an approval attempt as failed and keeps the popup open so the user can see the error.
    pub fn finish_approve_error(&mut self, queue_empty: bool, current_ms: u64) -> bool {
        self.hold_until_ms = self
            .hold_until_ms
            .max(current_ms.saturating_add(PAIRING_POPUP_HOLD_ERROR_MS));
        self.approving_count = self.approving_count.saturating_sub(1);
        self.approving_count == 0 && queue_empty
    }

    /// Clears holds and invalidates any pending deferred close timer.
    pub fn force_dismiss(&mut self) {
        self.hold_until_ms = 0;
        self.close_timer_seq = self.close_timer_seq.wrapping_add(1);
    }

    /// Evaluates whether the popup window should close now, defer, or wait for approval completion.
    pub fn evaluate_close(&mut self, force: bool, current_ms: u64) -> PopupCloseDecision {
        self.close_timer_seq = self.close_timer_seq.wrapping_add(1);
        if force {
            self.hold_until_ms = 0;
            return PopupCloseDecision::CloseNow;
        }
        if self.approving_count > 0 {
            return PopupCloseDecision::SuppressApproving;
        }
        if self.hold_until_ms > current_ms {
            return PopupCloseDecision::Defer {
                remaining_ms: self.hold_until_ms - current_ms,
                seq: self.close_timer_seq,
            };
        }
        self.hold_until_ms = 0;
        PopupCloseDecision::CloseNow
    }

    /// Returns `true` if a deferred close token is still current and ready to close.
    pub fn should_execute_deferred_close(&mut self, seq: u64) -> bool {
        if self.close_timer_seq != seq || self.approving_count > 0 {
            return false;
        }
        self.hold_until_ms = 0;
        true
    }

    pub fn approving_count(&self) -> usize {
        self.approving_count
    }
}

/// Formats localized native notification `(title, body)` matching `desktop/main.cjs`.
pub fn format_pairing_notification_text(
    language: &str,
    pairing: &Value,
    total_count: usize,
) -> (String, String) {
    let device = pairing
        .get("name")
        .and_then(Value::as_str)
        .filter(|s| !s.is_empty())
        .unwrap_or_else(|| crate::i18n::translate(language, "moonlightDevice"));
    let title = crate::i18n::translate(language, "pairingNotificationTitle").to_owned();
    let body = if total_count > 1 {
        let count_str = total_count.to_string();
        crate::i18n::translate_with(
            language,
            "pairingNotificationBodyMultiple",
            &[("device", device), ("count", &count_str)],
        )
    } else {
        let source = crate::i18n::format_pairing_source(pairing, language);
        crate::i18n::translate_with(
            language,
            "pairingNotificationBody",
            &[("device", device), ("source", &source.label)],
        )
    };
    (title, body)
}

/// Computes a stable signature for tray menu updates from pending pairings.
pub fn pairing_signature(pairings: &[Value]) -> String {
    if pairings.is_empty() {
        return String::new();
    }
    pairings
        .iter()
        .map(|p| {
            let id = p.get("id").and_then(Value::as_str).unwrap_or("");
            let name = p.get("name").and_then(Value::as_str).unwrap_or("");
            let addr = p.get("address").and_then(Value::as_str).unwrap_or("");
            let via = if p.get("viaOverlay").and_then(Value::as_bool) == Some(true) {
                "1"
            } else {
                "0"
            };
            let prov = p
                .get("overlayProvider")
                .and_then(Value::as_str)
                .unwrap_or("");
            format!("{id}:{name}:{addr}:{via}:{prov}")
        })
        .collect::<Vec<_>>()
        .join("|")
}

/// Actions emitted by [`PairingPromptStateMachine::sync`] or `open_prompt`.
#[derive(Debug, Clone, PartialEq)]
pub enum PromptAction {
    OpenPopup {
        pairings: Vec<Value>,
        focus_pairing_id: String,
        steal_focus: bool,
    },
    PushPopupState {
        pairings: Vec<Value>,
    },
    ClosePopup,
    NotifyMainWindowPairing {
        pairing: Value,
    },
    OpenMainWindowPairing {
        pairing_id: Option<String>,
    },
    RequestAttention {
        popup_open: bool,
    },
    ShowNotification {
        pairing: Value,
        new_count: usize,
        total_count: usize,
    },
    UpdateTray {
        pairings: Vec<Value>,
    },
}

/// Pure, testable pairing prompt state machine.
pub struct PairingPromptStateMachine {
    seen_ids: BTreeSet<String>,
    last_tray_sig: String,
    last_pairings: Vec<Value>,
    last_notification_at: Option<u64>,
    notification_cooldown_ms: u64,
    disposed: bool,
}

impl Default for PairingPromptStateMachine {
    fn default() -> Self {
        Self::new(DEFAULT_NOTIFICATION_COOLDOWN_MS)
    }
}

impl PairingPromptStateMachine {
    pub fn new(notification_cooldown_ms: u64) -> Self {
        Self {
            seen_ids: BTreeSet::new(),
            last_tray_sig: String::new(),
            last_pairings: Vec::new(),
            last_notification_at: None,
            notification_cooldown_ms,
            disposed: false,
        }
    }

    pub fn seen_count(&self) -> usize {
        self.seen_ids.len()
    }

    pub fn pending_pairings(&self) -> &[Value] {
        &self.last_pairings
    }

    fn maybe_tray_update(&mut self, pairings: &[Value], actions: &mut Vec<PromptAction>) {
        let sig = pairing_signature(pairings);
        if sig != self.last_tray_sig {
            self.last_tray_sig = sig;
            actions.push(PromptAction::UpdateTray {
                pairings: pairings.to_vec(),
            });
        }
    }

    /// Synchronizes state with the latest `HostState` and returns actions to execute.
    pub fn sync(
        &mut self,
        host_state: &HostState,
        main_window_focused: bool,
        popup_enabled: bool,
        popup_open: bool,
        current_ms: u64,
    ) -> Vec<PromptAction> {
        let mut actions = Vec::new();
        if self.disposed {
            return actions;
        }
        let pairings: Vec<Value> = if host_state.phase == "running" {
            host_state.pairings.clone()
        } else {
            Vec::new()
        };
        self.last_pairings = pairings.clone();

        if pairings.is_empty() {
            self.seen_ids.clear();
            if popup_open {
                actions.push(PromptAction::ClosePopup);
            }
            self.maybe_tray_update(&[], &mut actions);
            return actions;
        }

        let active_ids: BTreeSet<String> = pairings
            .iter()
            .filter_map(|p| p.get("id").and_then(Value::as_str).map(str::to_owned))
            .collect();
        self.seen_ids.retain(|id| active_ids.contains(id));

        let mut new_pairings = Vec::new();
        for p in &pairings {
            if let Some(id) = p.get("id").and_then(Value::as_str) {
                if self.seen_ids.insert(id.to_owned()) {
                    new_pairings.push(p.clone());
                }
            }
        }

        self.maybe_tray_update(&pairings, &mut actions);

        if popup_open {
            actions.push(PromptAction::PushPopupState {
                pairings: pairings.clone(),
            });
        }

        if new_pairings.is_empty() {
            return actions;
        }

        if main_window_focused {
            actions.push(PromptAction::NotifyMainWindowPairing {
                pairing: new_pairings[0].clone(),
            });
            return actions;
        }

        let has_active_sessions = host_state
            .sessions
            .as_ref()
            .is_some_and(|s| !s.is_empty());

        if popup_enabled && !popup_open {
            let focus_id = new_pairings[0]
                .get("id")
                .and_then(Value::as_str)
                .unwrap_or("")
                .to_owned();
            actions.push(PromptAction::OpenPopup {
                pairings,
                focus_pairing_id: focus_id,
                steal_focus: !has_active_sessions,
            });
        }

        actions.push(PromptAction::RequestAttention {
            popup_open: popup_enabled,
        });

        let should_notify = match self.last_notification_at {
            None => true,
            Some(last) => current_ms.saturating_sub(last) >= self.notification_cooldown_ms,
        };
        if should_notify {
            self.last_notification_at = Some(current_ms);
            actions.push(PromptAction::ShowNotification {
                pairing: new_pairings[0].clone(),
                new_count: new_pairings.len(),
                total_count: self.last_pairings.len(),
            });
        }

        actions
    }

    /// Explicitly opens a pairing prompt for `pairing_id` (or the first pending request).
    pub fn open_prompt(&self, pairing_id: Option<&str>, popup_enabled: bool) -> Vec<PromptAction> {
        if self.disposed {
            return Vec::new();
        }
        let target_id = pairing_id
            .map(str::to_owned)
            .or_else(|| {
                self.last_pairings
                    .first()
                    .and_then(|p| p.get("id"))
                    .and_then(Value::as_str)
                    .map(str::to_owned)
            });
        if popup_enabled && !self.last_pairings.is_empty() {
            return vec![PromptAction::OpenPopup {
                pairings: self.last_pairings.clone(),
                focus_pairing_id: target_id.unwrap_or_default(),
                steal_focus: true,
            }];
        }
        vec![PromptAction::OpenMainWindowPairing {
            pairing_id: target_id,
        }]
    }

    /// Clears state and requests closing the popup window.
    pub fn dispose(&mut self, popup_open: bool) -> Vec<PromptAction> {
        self.disposed = true;
        self.seen_ids.clear();
        self.last_pairings.clear();
        let mut actions = Vec::new();
        if popup_open {
            actions.push(PromptAction::ClosePopup);
        }
        self.maybe_tray_update(&[], &mut actions);
        actions
    }
}

/// Checks whether the main window is currently open and visible.
pub fn is_main_window_visible(app: &AppHandle) -> bool {
    app.get_webview_window(MAIN_WINDOW_LABEL)
        .and_then(|w| w.is_visible().ok())
        .unwrap_or(false)
}

/// Checks whether the main window is currently open and focused.
pub fn is_main_window_focused(app: &AppHandle) -> bool {
    app.get_webview_window(MAIN_WINDOW_LABEL)
        .and_then(|w| w.is_focused().ok())
        .unwrap_or(false)
}

/// Checks whether the pairing popup window is currently open.
pub fn is_pairing_popup_open(app: &AppHandle) -> bool {
    app.get_webview_window(PAIRING_WINDOW_LABEL).is_some()
}

/// Opens (or focuses) the standalone always-on-top pairing popup `WebviewWindow`.
///
/// Always dispatches AppKit/WebView2 window creation onto the OS main thread so it is safe
/// when triggered from the background 1500ms pairing poll loop.
pub fn open_pairing_popup_window(
    app: &AppHandle,
    steal_focus: bool,
    popup_state: &Value,
    language: &str,
) -> tauri::Result<()> {
    let app_handle = app.clone();
    let popup_payload = popup_state.clone();
    let title = crate::i18n::translate(language, "pairingPopupTitle").to_owned();
    app.run_on_main_thread(move || {
        if let Some(window) = app_handle.get_webview_window(PAIRING_WINDOW_LABEL) {
            let _ = window.show();
            #[cfg(target_os = "macos")]
            let _ = window.set_visible_on_all_workspaces(true);
            if steal_focus {
                let _ = window.set_focus();
            }
            let _ = app_handle.emit(EVENT_PAIRING_STATE, &popup_payload);
            return;
        }
        let mut builder = WebviewWindowBuilder::new(
            &app_handle,
            PAIRING_WINDOW_LABEL,
            WebviewUrl::App("pairing-popup.html".into()),
        )
        .title(&title)
        .inner_size(PAIRING_POPUP_WIDTH, PAIRING_POPUP_HEIGHT)
        .resizable(false)
        .minimizable(false)
        .maximizable(false)
        .always_on_top(true)
        .visible(true)
        .focused(steal_focus);

        if let Ok(Some(monitor)) = app_handle.primary_monitor() {
            let scale = monitor.scale_factor().max(1.0);
            let work = monitor.work_area();
            let (x, y) = popup_position_for_work_area(
                f64::from(work.position.x) / scale,
                f64::from(work.position.y) / scale,
                f64::from(work.size.width) / scale,
                f64::from(work.size.height) / scale,
                cfg!(target_os = "macos"),
            );
            builder = builder.position(x, y);
        }

        if let Ok(window) = builder.build() {
            let _ = window.set_always_on_top(true);
            #[cfg(target_os = "macos")]
            let _ = window.set_visible_on_all_workspaces(true);
            if steal_focus {
                let _ = window.set_focus();
            }
            let _ = app_handle.emit(EVENT_PAIRING_STATE, &popup_payload);
        }
    })
}

/// Immediately destroys the pairing popup window if open.
pub fn close_pairing_popup_window(app: &AppHandle) {
    let app_handle = app.clone();
    let _ = app.run_on_main_thread(move || {
        if let Some(window) = app_handle.get_webview_window(PAIRING_WINDOW_LABEL) {
            let _ = window.destroy();
        }
    });
}

/// Closes the pairing popup respecting in-flight approval and feedback hold delays.
pub fn close_pairing_popup_with_guard(
    app: &AppHandle,
    guard: &Arc<Mutex<PairingPopupGuard>>,
    force: bool,
) {
    let decision = guard
        .lock()
        .map(|mut g| g.evaluate_close(force, now_ms()))
        .unwrap_or(PopupCloseDecision::CloseNow);
    match decision {
        PopupCloseDecision::CloseNow => close_pairing_popup_window(app),
        PopupCloseDecision::SuppressApproving => {}
        PopupCloseDecision::Defer { remaining_ms, seq } => {
            let app_clone = app.clone();
            let guard_clone = Arc::clone(guard);
            crate::commands::spawn_async_safe_pub(async move {
                tokio::time::sleep(Duration::from_millis(remaining_ms)).await;
                let should_close = guard_clone
                    .lock()
                    .map(|mut g| g.should_execute_deferred_close(seq))
                    .unwrap_or(false);
                if !should_close {
                    return;
                }
                let queue_empty = app_clone
                    .try_state::<crate::commands::SharedState>()
                    .and_then(|st| st.inner.lock().ok().map(|g| g.host_state.pairings.is_empty()))
                    .unwrap_or(true);
                if queue_empty {
                    close_pairing_popup_window(&app_clone);
                }
            });
        }
    }
}

/// Requests OS attention (Dock bounce on macOS when Dock icon is visible, taskbar flash on Windows).
pub fn request_os_attention(app: &AppHandle, critical: bool) {
    #[cfg(target_os = "macos")]
    {
        // Only bounce Dock if main window exists (preserve tray-only Dock-hide behavior).
        if app.get_webview_window(MAIN_WINDOW_LABEL).is_none() {
            return;
        }
        let _ = app.run_on_main_thread(move || {
            use objc2::MainThreadMarker;
            use objc2_app_kit::{NSApplication, NSRequestUserAttentionType};
            if let Some(mtm) = MainThreadMarker::new() {
                let ns_app = NSApplication::sharedApplication(mtm);
                let kind = if critical {
                    NSRequestUserAttentionType::CriticalRequest
                } else {
                    NSRequestUserAttentionType::InformationalRequest
                };
                ns_app.requestUserAttention(kind);
            }
        });
    }
    #[cfg(target_os = "windows")]
    {
        if let Some(window) = app
            .get_webview_window(PAIRING_WINDOW_LABEL)
            .or_else(|| app.get_webview_window(MAIN_WINDOW_LABEL))
        {
            let kind = if critical {
                tauri::UserAttentionType::Critical
            } else {
                tauri::UserAttentionType::Informational
            };
            let _ = window.request_user_attention(Some(kind));
        }
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    let _ = (app, critical);
}

/// Displays a native OS notification for an incoming pairing request.
pub fn show_pairing_notification(title: &str, body: &str) {
    #[cfg(target_os = "macos")]
    {
        let esc = |s: &str| s.replace('\\', "\\\\").replace('"', "\\\"");
        let script = format!(
            "display notification \"{}\" with title \"{}\"",
            esc(body),
            esc(title)
        );
        let _ = std::process::Command::new("/usr/bin/osascript")
            .args(["-e", &script])
            .spawn();
    }
    #[cfg(not(target_os = "macos"))]
    let _ = (title, body);
}

/// Executes a batch of [`PromptAction`]s against the live Tauri `AppHandle`.
pub fn execute_prompt_actions(
    app: &AppHandle,
    actions: Vec<PromptAction>,
    popup_state: &Value,
    language: &str,
    popup_guard: Option<&Arc<Mutex<PairingPopupGuard>>>,
) {
    for action in actions {
        match action {
            PromptAction::OpenPopup { steal_focus, .. } => {
                let _ = open_pairing_popup_window(app, steal_focus, popup_state, language);
            }
            PromptAction::PushPopupState { .. } => {
                let _ = app.emit(EVENT_PAIRING_STATE, popup_state);
            }
            PromptAction::ClosePopup => {
                if let Some(guard) = popup_guard {
                    close_pairing_popup_with_guard(app, guard, false);
                } else {
                    close_pairing_popup_window(app);
                }
            }
            PromptAction::NotifyMainWindowPairing { pairing } => {
                let pairing_id = pairing.get("id").and_then(Value::as_str).unwrap_or("");
                let _ = app.emit(
                    EVENT_OPEN_PAIRING_PROMPT,
                    json!({ "pairingId": pairing_id, "forceFocus": false }),
                );
            }
            PromptAction::OpenMainWindowPairing { pairing_id } => {
                let existed = app.get_webview_window(MAIN_WINDOW_LABEL).is_some();
                let _ = crate::tray::show_main_window(app);
                if existed {
                    let _ = app.emit(
                        EVENT_OPEN_PAIRING_PROMPT,
                        json!({ "pairingId": pairing_id, "forceFocus": true }),
                    );
                }
            }
            PromptAction::RequestAttention { popup_open } => {
                request_os_attention(app, !popup_open);
            }
            PromptAction::ShowNotification {
                pairing,
                total_count,
                ..
            } => {
                let (title, body) = format_pairing_notification_text(language, &pairing, total_count);
                show_pairing_notification(&title, &body);
            }
            PromptAction::UpdateTray { pairings } => {
                crate::tray::update_tray_menu(app, &pairings);
            }
        }
    }
}

/// Returns current epoch timestamp in ms for prompt synchronization.
pub fn current_timestamp_ms() -> u64 {
    now_ms()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn running_with_pairings(pairings: Vec<Value>, sessions: Option<Vec<Value>>) -> HostState {
        HostState {
            phase: "running".to_owned(),
            pairings,
            sessions,
            ..HostState::default()
        }
    }

    #[test]
    fn opens_popup_notifies_and_respects_cooldown_and_focus() {
        let mut sm = PairingPromptStateMachine::new(3000);
        let p1 = json!({ "id": "p-1", "name": "iPad", "address": "192.168.1.20" });

        // First unseen pairing while unfocused opens popup, requests attention, notifies.
        let actions = sm.sync(&running_with_pairings(vec![p1.clone()], None), false, true, false, 1000);
        assert!(actions.iter().any(|a| matches!(a, PromptAction::OpenPopup { steal_focus: true, .. })));
        assert!(actions.iter().any(|a| matches!(a, PromptAction::RequestAttention { popup_open: true })));
        assert!(actions.iter().any(|a| matches!(a, PromptAction::ShowNotification { .. })));
        assert_eq!(sm.seen_count(), 1);

        // Same pairing again emits no duplicate popup or notification.
        let repeat = sm.sync(&running_with_pairings(vec![p1.clone()], None), false, true, true, 1500);
        assert!(!repeat.iter().any(|a| matches!(a, PromptAction::OpenPopup { .. })));
        assert!(!repeat.iter().any(|a| matches!(a, PromptAction::ShowNotification { .. })));

        // Second pairing within cooldown does NOT emit another notification, and active session prevents focus steal.
        let p2 = json!({ "id": "p-2", "name": "Phone", "address": "192.168.1.21" });
        let cooldown = sm.sync(
            &running_with_pairings(vec![p1, p2], Some(vec![json!({ "id": "s1" })])),
            false,
            true,
            false,
            2000,
        );
        assert!(cooldown.iter().any(|a| matches!(a, PromptAction::OpenPopup { steal_focus: false, .. })));
        assert!(!cooldown.iter().any(|a| matches!(a, PromptAction::ShowNotification { .. })));

        // Clearing pairings closes popup and clears seen set.
        let cleared = sm.sync(&running_with_pairings(vec![], None), false, true, true, 5000);
        assert!(cleared.iter().any(|a| matches!(a, PromptAction::ClosePopup)));
        assert_eq!(sm.seen_count(), 0);
    }

    #[test]
    fn routes_to_main_window_when_focused_or_popup_disabled() {
        let mut sm = PairingPromptStateMachine::new(3000);
        let p1 = json!({ "id": "p-1", "name": "MacBook" });
        let actions = sm.sync(&running_with_pairings(vec![p1], None), true, true, false, 1000);
        assert!(actions.iter().any(|a| matches!(a, PromptAction::NotifyMainWindowPairing { .. })));
        assert!(!actions.iter().any(|a| matches!(a, PromptAction::OpenPopup { .. })));

        let manual = sm.open_prompt(Some("p-1"), false);
        assert!(manual.iter().any(|a| matches!(a, PromptAction::OpenMainWindowPairing { .. })));
    }

    #[test]
    fn popup_guard_suppresses_close_during_approval_and_holds_for_feedback() {
        let mut guard = PairingPopupGuard::default();
        guard.begin_approve();
        assert_eq!(guard.approving_count(), 1);
        assert_eq!(
            guard.evaluate_close(false, 1_000),
            PopupCloseDecision::SuppressApproving
        );

        // Success on last item arms a 900ms hold so success feedback renders before close.
        assert!(guard.finish_approve_success(true, 1_000));
        match guard.evaluate_close(false, 1_200) {
            PopupCloseDecision::Defer { remaining_ms, seq } => {
                assert_eq!(remaining_ms, 700);
                assert!(guard.should_execute_deferred_close(seq));
            }
            other => panic!("expected Defer, got {other:?}"),
        }

        // Error arms a 4000ms hold and force_dismiss overrides immediately.
        guard.begin_approve();
        assert!(guard.finish_approve_error(true, 2_000));
        match guard.evaluate_close(false, 2_500) {
            PopupCloseDecision::Defer { remaining_ms, .. } => assert_eq!(remaining_ms, 3_500),
            other => panic!("expected Defer, got {other:?}"),
        }
        guard.force_dismiss();
        assert_eq!(
            guard.evaluate_close(true, 2_500),
            PopupCloseDecision::CloseNow
        );
    }

    #[test]
    fn formats_notification_text_with_real_i18n_keys() {
        let p = json!({ "name": "iPad", "address": "192.168.1.55" });
        let (title_en, body_en) = format_pairing_notification_text("en", &p, 1);
        assert_eq!(title_en, "SideLantern Pairing Request");
        assert!(body_en.contains("iPad") && body_en.contains("LAN · 192.168.1.55"));
        assert!(!body_en.contains("{device}") && !body_en.contains("{source}"));

        let (title_zh, body_multi) = format_pairing_notification_text("zh-CN", &p, 3);
        assert_eq!(title_zh, "SideLantern 配对请求");
        assert!(body_multi.contains("iPad") && body_multi.contains("3"));
        assert!(!body_multi.contains("{count}"));
    }

    #[test]
    fn positions_popup_top_right_on_macos_and_bottom_right_on_windows() {
        assert_eq!(
            popup_position_for_work_area(0.0, 25.0, 1440.0, 875.0, true),
            (1024.0, 41.0)
        );
        assert_eq!(
            popup_position_for_work_area(0.0, 0.0, 1920.0, 1040.0, false),
            (1504.0, 656.0)
        );
    }
}
