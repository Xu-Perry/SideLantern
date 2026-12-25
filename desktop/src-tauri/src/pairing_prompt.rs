//! Inbound pairing prompt coordinator, popup `WebviewWindow` lifecycle, and attention cues.
//!
//! Mirrors `desktop/lib/pairing-prompt-controller.cjs` and the pairing popup management
//! in `desktop/main.cjs`.

use crate::commands::{EVENT_OPEN_PAIRING_PROMPT, EVENT_PAIRING_STATE};
use crate::host_controller::HostState;
use crate::tray::{MAIN_WINDOW_LABEL, PAIRING_WINDOW_LABEL};
use serde_json::{json, Value};
use std::collections::BTreeSet;
use std::time::{SystemTime, UNIX_EPOCH};
use tauri::{AppHandle, Emitter, Manager, WebviewUrl, WebviewWindowBuilder};

pub const DEFAULT_NOTIFICATION_COOLDOWN_MS: u64 = 3_000;

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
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
pub fn open_pairing_popup_window(
    app: &AppHandle,
    steal_focus: bool,
    popup_state: &Value,
) -> tauri::Result<()> {
    if let Some(window) = app.get_webview_window(PAIRING_WINDOW_LABEL) {
        let _ = window.show();
        if steal_focus {
            let _ = window.set_focus();
        }
        let _ = app.emit(EVENT_PAIRING_STATE, popup_state);
        return Ok(());
    }
    let _window = WebviewWindowBuilder::new(
        app,
        PAIRING_WINDOW_LABEL,
        WebviewUrl::App("pairing-popup.html".into()),
    )
    .title("SideLantern Pairing")
    .inner_size(380.0, 290.0)
    .resizable(false)
    .always_on_top(true)
    .visible(true)
    .focused(steal_focus)
    .build()?;
    let _ = app.emit(EVENT_PAIRING_STATE, popup_state);
    Ok(())
}

/// Closes/destroys the pairing popup window if open.
pub fn close_pairing_popup_window(app: &AppHandle) {
    if let Some(window) = app.get_webview_window(PAIRING_WINDOW_LABEL) {
        let _ = window.destroy();
    }
}

/// Requests OS attention (Dock bounce on macOS, taskbar flash on Windows).
pub fn request_os_attention(app: &AppHandle, critical: bool) {
    #[cfg(target_os = "macos")]
    {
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
) {
    for action in actions {
        match action {
            PromptAction::OpenPopup { steal_focus, .. } => {
                let _ = open_pairing_popup_window(app, steal_focus, popup_state);
            }
            PromptAction::PushPopupState { .. } => {
                let _ = app.emit(EVENT_PAIRING_STATE, popup_state);
            }
            PromptAction::ClosePopup => {
                close_pairing_popup_window(app);
            }
            PromptAction::NotifyMainWindowPairing { pairing } => {
                let pairing_id = pairing.get("id").and_then(Value::as_str).unwrap_or("");
                let _ = app.emit(
                    EVENT_OPEN_PAIRING_PROMPT,
                    json!({ "pairingId": pairing_id, "forceFocus": false }),
                );
            }
            PromptAction::OpenMainWindowPairing { pairing_id } => {
                let _ = crate::tray::show_main_window(app);
                let _ = app.emit(
                    EVENT_OPEN_PAIRING_PROMPT,
                    json!({ "pairingId": pairing_id, "forceFocus": true }),
                );
            }
            PromptAction::RequestAttention { popup_open } => {
                request_os_attention(app, !popup_open);
            }
            PromptAction::ShowNotification { pairing, .. } => {
                let name = pairing
                    .get("name")
                    .and_then(Value::as_str)
                    .filter(|s| !s.is_empty())
                    .unwrap_or("New Device");
                let title = crate::i18n::translate(language, "pairingTitle");
                let body = crate::i18n::translate_with(
                    language,
                    "pairingNotificationBody",
                    &[("name", name)],
                );
                show_pairing_notification(title, &body);
            }
            PromptAction::UpdateTray { .. } => {}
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
}
