//! Host lifecycle state machine, polling, recovery backoff, and active-stream guard.
//!
//! Mirrors `desktop/lib/host-controller.cjs`.

use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::future::Future;
use std::pin::Pin;
use std::sync::Arc;
use std::time::{SystemTime, UNIX_EPOCH};
use tokio::sync::{watch, Mutex};

/// Default automatic recovery backoff schedule (milliseconds).
pub const DEFAULT_RECOVERY_DELAYS_MS: &[u64] = &[3000, 10000, 30000, 30000, 30000];
/// Healthy uptime window after which the recovery counter resets.
pub const DEFAULT_STABILITY_WINDOW_MS: u64 = 30000;
/// Calm polling interval while parked in `waiting_for_session`.
pub const DEFAULT_SESSION_POLL_MS: u64 = 60000;
/// Localized error displayed when Windows reports an inactive desktop session (code 5).
pub const INACTIVE_SESSION_ERROR_MESSAGE: &str =
    "当前 Windows 会话暂未激活，将在会话恢复或解锁后自动重启串流主机。";

/// Default host encoding settings snapshot.
pub fn default_host_settings() -> Value {
    json!({
        "encoder": "auto",
        "encodingQualityPreset": "auto",
        "maxBitrateMbps": 0,
        "hevc": "auto",
        "av1": "auto",
        "audio": true,
        "adaptiveStreaming": true,
        "clipboardSync": true,
        "micForwarding": true
    })
}

/// Port conflict metadata exposed in host state.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct PortConflict {
    pub port: u16,
    pub protocol: String,
    pub base_port: u16,
    pub system_code: String,
}

/// Auto-recovery state exposed to the renderer UI.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct RecoveryState {
    pub status: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub attempt: Option<usize>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub attempts: Option<usize>,
    pub max_attempts: usize,
    pub next_attempt_at: Option<u64>,
    pub reason: String,
}

/// Structured host lifecycle error distinguishing non-recoverable and inactive-session states.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct HostError {
    pub message: String,
    pub code: Option<String>,
    pub service_error_code: Option<u32>,
    pub port_conflict: Option<PortConflict>,
    pub non_recoverable: bool,
}

impl HostError {
    pub fn message(msg: impl Into<String>) -> Self {
        Self {
            message: msg.into(),
            code: None,
            service_error_code: None,
            port_conflict: None,
            non_recoverable: false,
        }
    }

    pub fn is_non_recoverable(&self) -> bool {
        self.non_recoverable
            || self.port_conflict.is_some()
            || self.code.as_deref() == Some("PORT_CONFLICT")
    }

    pub fn is_inactive_session(&self) -> bool {
        self.service_error_code == Some(5)
            || (self.code.as_deref() == Some("SIDE_LANTERN_SERVICE_REJECTED")
                && self.service_error_code == Some(5))
            || self
                .message
                .contains("SideLantern service rejected the desktop (5)")
    }
}

impl From<String> for HostError {
    fn from(message: String) -> Self {
        Self::message(message)
    }
}

impl std::fmt::Display for HostError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.message)
    }
}

/// Boxed async result helper for object-safe host backend traits.
pub type BoxFuture<'a, T> = Pin<Box<dyn Future<Output = T> + Send + 'a>>;

/// Active engine session abstraction used by [`HostController`].
pub trait HostSession: Send + Sync {
    fn initial_settings(&self) -> Value;
    fn initial_output_id(&self) -> String;
    fn get_devices(&self) -> BoxFuture<'_, Result<Vec<Value>, String>>;
    fn get_pairings(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>>;
    fn get_sessions(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>>;
    fn get_permissions(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>>;
    fn get_displays(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>>;
    fn get_virtual_display(&self) -> BoxFuture<'_, Result<Option<Value>, String>>;
    fn set_virtual_display(&self, payload: Value) -> BoxFuture<'_, Result<Value, String>>;
    fn get_virtual_mic(&self) -> BoxFuture<'_, Result<Option<Value>, String>>;
    fn install_virtual_mic(&self) -> BoxFuture<'_, Result<Option<Value>, String>>;
    fn set_remote_access(&self, payload: Value) -> BoxFuture<'_, Result<Option<Value>, String>>;
    fn get_applications(&self) -> BoxFuture<'_, Result<Vec<Value>, String>>;
    fn save_application(&self, input: Value) -> BoxFuture<'_, Result<(), String>>;
    fn delete_application(&self, input: Value) -> BoxFuture<'_, Result<(), String>>;
    fn save_settings(
        &self,
        settings: Value,
        output_id: Option<String>,
    ) -> BoxFuture<'_, Result<Value, String>>;
    fn approve_pairing(&self, payload: Value) -> BoxFuture<'_, Result<(), String>>;
    fn cancel_pairing(&self, id: String) -> BoxFuture<'_, Result<(), String>>;
    fn unpair(&self, id: String) -> BoxFuture<'_, Result<(), String>>;
    fn request_permission(&self, id: String) -> BoxFuture<'_, Result<(), String>>;
    /// Returns `true` when this session supports atomic in-place engine restart without
    /// falling back to `stop_internal()` + `start_internal()`.
    fn supports_restart_inplace(&self) -> bool {
        false
    }
    /// Requests an atomic in-place engine restart (for backends such as Windows `SideLanternService`).
    /// Returns `None` when the caller should fall back to `stop_internal()` + `start_internal()`.
    fn restart_inplace(&self) -> BoxFuture<'_, Option<Result<(), String>>> {
        Box::pin(async { None })
    }
    fn stop(&self) -> BoxFuture<'_, Result<(), String>>;
}

/// Factory opening a fresh [`HostSession`].
pub trait HostOpener: Send + Sync {
    fn open(&self) -> BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>>;

    /// Opens a fresh [`HostSession`], aborting promptly if `cancel_rx` advances past `cancel_gen`.
    fn open_cancellable(
        &self,
        _cancel_rx: watch::Receiver<u64>,
        _cancel_gen: u64,
    ) -> BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>> {
        self.open()
    }
}

/// Host controller state snapshot.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct HostState {
    pub phase: String,
    pub error: Option<String>,
    pub port_conflict: Option<PortConflict>,
    pub recovery: Option<RecoveryState>,
    pub devices: Vec<Value>,
    pub pairings: Vec<Value>,
    pub legacy_pairing: bool,
    pub sessions: Option<Vec<Value>>,
    pub permissions: Option<Vec<Value>>,
    pub settings: Value,
    pub output_id: String,
}

impl Default for HostState {
    fn default() -> Self {
        Self {
            phase: "stopped".to_owned(),
            error: None,
            port_conflict: None,
            recovery: None,
            devices: Vec::new(),
            pairings: Vec::new(),
            legacy_pairing: false,
            sessions: None,
            permissions: None,
            settings: default_host_settings(),
            output_id: String::new(),
        }
    }
}

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

struct Inner {
    state: HostState,
    current: Option<Arc<dyn HostSession>>,
    session_gen: u64,
    mutation_gen: u64,
    desired_running: bool,
    recovery_attempts: usize,
    backoff_schedule: Vec<u64>,
}

struct InFlightGuard {
    slot: Arc<std::sync::Mutex<Option<(u64, u64)>>>,
    key: (u64, u64),
}

impl Drop for InFlightGuard {
    fn drop(&mut self) {
        if let Ok(mut guard) = self.slot.lock() {
            if *guard == Some(self.key) {
                *guard = None;
            }
        }
    }
}

/// Thread-safe Sunshine host lifecycle controller with serialized operations and recovery state.
pub struct HostController {
    opener: Arc<dyn HostOpener>,
    inner: std::sync::Mutex<Inner>,
    op_lock: Mutex<()>,
    cancel_tx: watch::Sender<u64>,
    active_full_refresh: Arc<std::sync::Mutex<Option<(u64, u64)>>>,
    active_pairings_refresh: Arc<std::sync::Mutex<Option<(u64, u64)>>>,
    on_change: Arc<dyn Fn(&HostState) + Send + Sync>,
    on_log: Arc<dyn Fn(&str) + Send + Sync>,
}

/// Outcome of applying an external Windows service `host.state` event to [`HostController`].
#[derive(Debug, Clone, PartialEq)]
pub struct ServiceHostStateEffect {
    /// Updated snapshot when state changed and `on_change` was invoked.
    pub state: Option<HostState>,
    /// `true` when the service reported `"running"` while `desired_running == true` and no
    /// live `HostSession` is attached, so the caller should schedule [`HostController::reattach_if_desired`].
    pub needs_reattach: bool,
}

impl HostController {
    /// Creates a new controller backed by `opener`.
    pub fn new(
        opener: Arc<dyn HostOpener>,
        on_change: Arc<dyn Fn(&HostState) + Send + Sync>,
        on_log: Arc<dyn Fn(&str) + Send + Sync>,
    ) -> Self {
        let (cancel_tx, _cancel_rx) = watch::channel(0u64);
        Self {
            opener,
            inner: std::sync::Mutex::new(Inner {
                state: HostState::default(),
                current: None,
                session_gen: 0,
                mutation_gen: 0,
                desired_running: false,
                recovery_attempts: 0,
                backoff_schedule: DEFAULT_RECOVERY_DELAYS_MS.to_vec(),
            }),
            op_lock: Mutex::new(()),
            cancel_tx,
            active_full_refresh: Arc::new(std::sync::Mutex::new(None)),
            active_pairings_refresh: Arc::new(std::sync::Mutex::new(None)),
            on_change,
            on_log,
        }
    }

    fn lock_inner(&self) -> std::sync::MutexGuard<'_, Inner> {
        self.inner.lock().unwrap_or_else(|e| e.into_inner())
    }

    /// Cancels any in-flight `opener.open_cancellable()` without waiting for `op_lock`.
    pub fn cancel_startup(&self) {
        let next = self.cancel_tx.borrow().wrapping_add(1);
        let _ = self.cancel_tx.send(next);
    }

    /// Returns a cloned snapshot of the current host state.
    pub async fn get_state(&self) -> HostState {
        self.lock_inner().state.clone()
    }

    /// Returns whether the host should automatically recover after unexpected exits.
    pub async fn is_desired_running(&self) -> bool {
        self.lock_inner().desired_running
    }

    /// Synchronizes an external Windows service `host.state` event into `HostController`
    /// without overriding an active local transition (`starting`/`stopping`) or claiming
    /// `running` before a live `HostSession` is attached.
    ///
    /// Returns a [`ServiceHostStateEffect`] indicating whether state changed and whether
    /// an automatic re-attach should be scheduled after service recovery.
    pub fn apply_service_host_state(
        &self,
        phase: Option<&str>,
        error: Option<Option<String>>,
    ) -> ServiceHostStateEffect {
        let (snap, needs_reattach, ignored_msg) = {
            let mut inner = self.lock_inner();
            let current_phase = inner.state.phase.as_str();
            if current_phase == "starting" || current_phase == "stopping" {
                let msg = format!(
                    "[service-state] ignored host.state phase={phase:?} while host controller is {current_phase}"
                );
                (None, false, Some(msg))
            } else if phase == Some("running") && inner.current.is_none() {
                let reattach = inner.desired_running;
                let msg = format!(
                    "[service-state] deferred host.state phase=Some(\"running\") without active session (current={current_phase}, reattach={reattach})"
                );
                (None, reattach, Some(msg))
            } else {
                let prev = inner.state.clone();
                if let Some(next_phase) = phase {
                    if next_phase == "stopped"
                        || next_phase == "error"
                        || next_phase == "waiting_for_session"
                    {
                        let reset_session =
                            inner.state.phase != next_phase || inner.current.is_some();
                        if reset_session {
                            inner.current = None;
                            inner.session_gen = inner.session_gen.wrapping_add(1);
                            inner.mutation_gen = inner.mutation_gen.wrapping_add(1);
                            inner.state.pairings.clear();
                            inner.state.sessions = None;
                            inner.state.permissions = None;
                            inner.state.legacy_pairing = false;
                        }
                        inner.state.phase = next_phase.to_owned();
                    } else if next_phase == "running" {
                        inner.state.phase = next_phase.to_owned();
                    }
                }
                if let Some(next_err) = error {
                    inner.state.error = next_err;
                }
                if inner.state != prev {
                    (Some(inner.state.clone()), false, None)
                } else {
                    (None, false, None)
                }
            }
        };
        if let Some(msg) = ignored_msg {
            (self.on_log)(&msg);
        }
        if let Some(ref snapshot) = snap {
            (self.on_change)(snapshot);
        }
        ServiceHostStateEffect {
            state: snap,
            needs_reattach,
        }
    }

    /// Re-attaches to an already-running service host under `op_lock` only when
    /// `desired_running` is still `true` and no live `HostSession` is attached.
    ///
    /// Re-checking under `op_lock` ensures a concurrent user `stop()` can never be
    /// overwritten by a queued re-attach task.
    pub async fn reattach_if_desired(&self) -> Result<Option<HostState>, String> {
        let _guard = self.op_lock.lock().await;
        let should_attach = {
            let inner = self.lock_inner();
            inner.desired_running && inner.current.is_none() && inner.state.phase != "running"
        };
        if !should_attach {
            return Ok(None);
        }
        self.start_internal().await.map(Some)
    }

    /// Computes and records the next recovery state after an unexpected failure.
    pub async fn record_unexpected_failure(&self, error: &HostError, reason: &str) -> HostState {
        let mut inner = self.lock_inner();
        inner.current = None;
        inner.session_gen = inner.session_gen.wrapping_add(1);
        inner.mutation_gen = inner.mutation_gen.wrapping_add(1);
        // Clear stale runtime state so UI/quit-guard never see dead pairings/sessions after a crash.
        inner.state.pairings.clear();
        inner.state.sessions = None;
        inner.state.permissions = None;
        inner.state.legacy_pairing = false;
        if error.is_non_recoverable() {
            inner.desired_running = false;
            inner.recovery_attempts = 0;
            inner.state.phase = "error".to_owned();
            inner.state.error = Some(error.message.clone());
            inner.state.port_conflict = error.port_conflict.clone();
            inner.state.recovery = None;
        } else if error.is_inactive_session() && inner.desired_running {
            inner.state.phase = "error".to_owned();
            inner.state.error = Some(INACTIVE_SESSION_ERROR_MESSAGE.to_owned());
            inner.state.port_conflict = None;
            inner.state.recovery = Some(RecoveryState {
                status: "waiting_for_session".to_owned(),
                attempt: None,
                attempts: Some(inner.recovery_attempts),
                max_attempts: inner.backoff_schedule.len(),
                next_attempt_at: Some(now_ms() + DEFAULT_SESSION_POLL_MS),
                reason: "inactive_session".to_owned(),
            });
            (self.on_log)("[host-recovery] session inactive; parked in waiting_for_session");
        } else if !inner.desired_running {
            inner.state.phase = "error".to_owned();
            inner.state.error = Some(error.message.clone());
            inner.state.recovery = None;
        } else if inner.recovery_attempts >= inner.backoff_schedule.len() {
            inner.state.phase = "error".to_owned();
            inner.state.error = Some(error.message.clone());
            inner.state.recovery = Some(RecoveryState {
                status: "exhausted".to_owned(),
                attempt: None,
                attempts: Some(inner.recovery_attempts),
                max_attempts: inner.backoff_schedule.len(),
                next_attempt_at: None,
                reason: reason.to_owned(),
            });
        } else {
            let next_attempt = inner.recovery_attempts + 1;
            inner.recovery_attempts = next_attempt;
            let delay_ms = inner.backoff_schedule[next_attempt - 1];
            inner.state.phase = "error".to_owned();
            inner.state.error = Some(error.message.clone());
            inner.state.recovery = Some(RecoveryState {
                status: "scheduled".to_owned(),
                attempt: Some(next_attempt),
                attempts: None,
                max_attempts: inner.backoff_schedule.len(),
                next_attempt_at: Some(now_ms() + delay_ms),
                reason: reason.to_owned(),
            });
            (self.on_log)(&format!(
                "[host-recovery] scheduled attempt {next_attempt}/{} in {delay_ms}ms",
                inner.backoff_schedule.len()
            ));
        }
        let snapshot = inner.state.clone();
        drop(inner);
        (self.on_change)(&snapshot);
        snapshot
    }

    async fn emit_state(&self, snapshot: &HostState) {
        (self.on_change)(snapshot);
    }

    async fn start_internal(&self) -> Result<HostState, String> {
        let starting_snap = {
            let mut inner = self.lock_inner();
            if inner.state.phase == "running" {
                return Ok(inner.state.clone());
            }
            if inner.current.is_some() {
                return Err("上一个测试引擎仍在退出。".to_owned());
            }
            inner.state.phase = "starting".to_owned();
            inner.state.error = None;
            inner.state.port_conflict = None;
            inner.state.recovery = None;
            inner.state.clone()
        };
        self.emit_state(&starting_snap).await;

        let cancel_rx = self.cancel_tx.subscribe();
        let cancel_gen = *cancel_rx.borrow();
        let start_inst = std::time::Instant::now();
        match self.opener.open_cancellable(cancel_rx, cancel_gen).await {
            Ok(session) => {
                if *self.cancel_tx.borrow() != cancel_gen {
                    let _ = session.stop().await;
                    let snap = {
                        let mut inner = self.lock_inner();
                        inner.desired_running = false;
                        inner.state.phase = "stopped".to_owned();
                        inner.state.error = None;
                        inner.state.port_conflict = None;
                        inner.state.recovery = None;
                        inner.state.clone()
                    };
                    self.emit_state(&snap).await;
                    return Err("串流主机启动已取消。".to_owned());
                }
                let snap = {
                    let mut inner = self.lock_inner();
                    inner.desired_running = true;
                    inner.recovery_attempts = 0;
                    inner.state.phase = "running".to_owned();
                    inner.state.error = None;
                    inner.state.port_conflict = None;
                    inner.state.recovery = None;
                    inner.state.settings = session.initial_settings();
                    inner.state.output_id = session.initial_output_id();
                    inner.current = Some(session);
                    inner.session_gen = inner.session_gen.wrapping_add(1);
                    inner.mutation_gen = inner.mutation_gen.wrapping_add(1);
                    inner.state.clone()
                };
                (self.on_log)(&format!(
                    "host start_internal: phase=running emit_state start (open={}ms)",
                    start_inst.elapsed().as_millis()
                ));
                let emit_inst = std::time::Instant::now();
                self.emit_state(&snap).await;
                (self.on_log)(&format!(
                    "host start_internal: emit_state done ({}ms), refresh start",
                    emit_inst.elapsed().as_millis()
                ));
                let refresh_inst = std::time::Instant::now();
                let res = self.refresh().await;
                (self.on_log)(&format!(
                    "host start_internal: refresh done ({}ms, ok={})",
                    refresh_inst.elapsed().as_millis(),
                    res.is_ok()
                ));
                res
            }
            Err(err) => {
                (self.on_log)(&format!(
                    "host start_internal: phase=error (open={}ms): {}",
                    start_inst.elapsed().as_millis(),
                    err.message
                ));
                let snap = {
                    let mut inner = self.lock_inner();
                    if err.is_non_recoverable() {
                        inner.desired_running = false;
                        inner.recovery_attempts = 0;
                    }
                    inner.state.phase = "error".to_owned();
                    inner.state.error = Some(err.message.clone());
                    inner.state.port_conflict = err.port_conflict.clone();
                    inner.state.recovery = None;
                    inner.state.clone()
                };
                self.emit_state(&snap).await;
                Err(err.message)
            }
        }
    }

    async fn stop_internal(&self) -> Result<HostState, String> {
        let (session, stopping_snap) = {
            let mut inner = self.lock_inner();
            inner.desired_running = false;
            inner.recovery_attempts = 0;
            let sess = inner.current.clone();
            if sess.is_some() {
                inner.session_gen = inner.session_gen.wrapping_add(1);
                inner.mutation_gen = inner.mutation_gen.wrapping_add(1);
                inner.state.phase = "stopping".to_owned();
                inner.state.error = None;
                inner.state.port_conflict = None;
                inner.state.recovery = None;
                inner.state.pairings.clear();
                inner.state.sessions = None;
                inner.state.permissions = None;
                inner.state.legacy_pairing = false;
                (sess, Some(inner.state.clone()))
            } else {
                (None, None)
            }
        };
        if let Some(snap) = stopping_snap {
            self.emit_state(&snap).await;
        }

        if let Some(sess) = session {
            if let Err(err) = sess.stop().await {
                let snap = {
                    let mut inner = self.lock_inner();
                    inner.state.phase = "error".to_owned();
                    inner.state.error = Some(err.clone());
                    inner.state.port_conflict = None;
                    inner.state.recovery = None;
                    inner.state.clone()
                };
                self.emit_state(&snap).await;
                return Err(err);
            }
        }

        let snap = {
            let mut inner = self.lock_inner();
            inner.current = None;
            inner.session_gen = inner.session_gen.wrapping_add(1);
            inner.mutation_gen = inner.mutation_gen.wrapping_add(1);
            inner.state.phase = "stopped".to_owned();
            inner.state.error = None;
            inner.state.port_conflict = None;
            inner.state.recovery = None;
            inner.state.pairings.clear();
            inner.state.sessions = None;
            inner.state.permissions = None;
            inner.state.legacy_pairing = false;
            inner.state.clone()
        };
        self.emit_state(&snap).await;
        Ok(snap)
    }

    /// Starts the Sunshine host engine and performs an initial status refresh.
    pub async fn start(&self) -> Result<HostState, String> {
        let _guard = self.op_lock.lock().await;
        self.start_internal().await
    }

    /// Stops the Sunshine host engine cleanly, canceling any in-flight startup immediately.
    pub async fn stop(&self) -> Result<HostState, String> {
        self.cancel_startup();
        let _guard = self.op_lock.lock().await;
        self.stop_internal().await
    }

    /// Restarts the Sunshine host engine cleanly.
    pub async fn restart(&self) -> Result<HostState, String> {
        let _guard = self.op_lock.lock().await;
        self.stop_internal().await?;
        self.start_internal().await
    }

    fn begin_inplace_restart_transition(&self) -> HostState {
        let mut inner = self.lock_inner();
        inner.current = None;
        inner.session_gen = inner.session_gen.wrapping_add(1);
        inner.mutation_gen = inner.mutation_gen.wrapping_add(1);
        inner.state.phase = "starting".to_owned();
        inner.state.error = None;
        inner.state.port_conflict = None;
        inner.state.recovery = None;
        inner.state.pairings.clear();
        inner.state.sessions = None;
        inner.state.permissions = None;
        inner.state.legacy_pairing = false;
        inner.state.clone()
    }

    /// Performs a single atomic service-coordinated restart and re-attach under `op_lock`.
    ///
    /// Transitions to `"starting"` before awaiting `inplace_restart` so concurrent service
    /// `host.state` events (`"stopped"` / premature `"running"`) never flash or unlock the UI.
    pub async fn restart_with_inplace<F, Fut>(&self, inplace_restart: F) -> Result<HostState, String>
    where
        F: FnOnce() -> Fut,
        Fut: std::future::Future<Output = Result<(), String>>,
    {
        let _guard = self.op_lock.lock().await;
        let starting_snap = self.begin_inplace_restart_transition();
        self.emit_state(&starting_snap).await;
        match inplace_restart().await {
            Ok(()) => self.start_internal().await,
            Err(err) => {
                let snap = {
                    let mut inner = self.lock_inner();
                    inner.current = None;
                    inner.session_gen = inner.session_gen.wrapping_add(1);
                    inner.mutation_gen = inner.mutation_gen.wrapping_add(1);
                    inner.state.phase = "error".to_owned();
                    inner.state.error = Some(err.clone());
                    inner.state.port_conflict = None;
                    inner.state.recovery = None;
                    inner.state.pairings.clear();
                    inner.state.sessions = None;
                    inner.state.permissions = None;
                    inner.state.legacy_pairing = false;
                    inner.state.clone()
                };
                self.emit_state(&snap).await;
                Err(err)
            }
        }
    }

    /// Refreshes devices, pairings, active sessions, and permissions from the running engine.
    ///
    /// Coalesces overlapping full refreshes for the same `(session_gen, mutation_gen)` and
    /// discards stale results if the session changed or a pairing/client mutation completed
    /// while the HTTP calls were in flight (mirroring `desktop/lib/host-controller.cjs`).
    pub async fn refresh(&self) -> Result<HostState, String> {
        let (session, start_session_gen, start_mutation_gen, fallback_state) = {
            let inner = self.lock_inner();
            if inner.state.phase != "running" {
                return Ok(inner.state.clone());
            }
            (
                inner.current.clone(),
                inner.session_gen,
                inner.mutation_gen,
                inner.state.clone(),
            )
        };
        let Some(sess) = session else {
            return Ok(fallback_state);
        };
        let key = (start_session_gen, start_mutation_gen);
        let _in_flight_guard = {
            let mut slot = self
                .active_full_refresh
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            if *slot == Some(key) {
                return Ok(fallback_state);
            }
            *slot = Some(key);
            InFlightGuard {
                slot: Arc::clone(&self.active_full_refresh),
                key,
            }
        };

        let (dev_res, pair_res, sess_res, perm_res) = tokio::join!(
            sess.get_devices(),
            sess.get_pairings(),
            sess.get_sessions(),
            sess.get_permissions()
        );
        let (snap, changed) = {
            let mut inner = self.lock_inner();
            let prev = inner.state.clone();
            if inner.state.phase == "running"
                && inner.session_gen == start_session_gen
                && inner.mutation_gen == start_mutation_gen
            {
                match (dev_res, pair_res, sess_res) {
                    (Ok(devices), Ok(pairings), Ok(sessions)) => {
                        inner.state.devices = devices;
                        inner.state.legacy_pairing = pairings.is_none();
                        inner.state.pairings = pairings.unwrap_or_default();
                        inner.state.sessions = sessions;
                        inner.state.permissions = perm_res.ok().flatten();
                        inner.state.error = None;
                    }
                    (Err(e), _, _) | (_, Err(e), _) | (_, _, Err(e)) => {
                        inner.state.sessions = None;
                        inner.state.permissions = None;
                        inner.state.error = Some(e);
                    }
                }
            }
            let changed = inner.state != prev;
            (inner.state.clone(), changed)
        };
        if changed {
            self.emit_state(&snap).await;
        }
        Ok(snap)
    }

    /// Quietly refreshes pending pairing requests (used for tray/popup polling).
    ///
    /// Skips when a full `refresh()` or another `refresh_pairings()` is already in flight for
    /// the same `(session_gen, mutation_gen)`, and discards stale results superseded by a
    /// session restart/stop or pairing mutation.
    pub async fn refresh_pairings(&self) -> HostState {
        let (session, start_session_gen, start_mutation_gen, fallback_state) = {
            let inner = self.lock_inner();
            if inner.state.phase != "running" {
                return inner.state.clone();
            }
            (
                inner.current.clone(),
                inner.session_gen,
                inner.mutation_gen,
                inner.state.clone(),
            )
        };
        let Some(sess) = session else {
            return fallback_state;
        };
        let key = (start_session_gen, start_mutation_gen);
        {
            let full_slot = self
                .active_full_refresh
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            if *full_slot == Some(key) {
                return fallback_state;
            }
        }
        let _in_flight_guard = {
            let mut slot = self
                .active_pairings_refresh
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            if *slot == Some(key) {
                return fallback_state;
            }
            *slot = Some(key);
            InFlightGuard {
                slot: Arc::clone(&self.active_pairings_refresh),
                key,
            }
        };

        if let Ok(requests) = sess.get_pairings().await {
            let sessions = if requests.as_ref().is_some_and(|r| !r.is_empty()) {
                sess.get_sessions().await.ok()
            } else {
                None
            };
            let (snap, changed) = {
                let mut inner = self.lock_inner();
                let prev = inner.state.clone();
                if inner.state.phase == "running"
                    && inner.session_gen == start_session_gen
                    && inner.mutation_gen == start_mutation_gen
                {
                    inner.state.legacy_pairing = requests.is_none();
                    inner.state.pairings = requests.unwrap_or_default();
                    if let Some(s) = sessions {
                        inner.state.sessions = s;
                    }
                }
                let changed = inner.state != prev;
                (inner.state.clone(), changed)
            };
            if changed {
                self.emit_state(&snap).await;
            }
            return snap;
        }
        self.get_state().await
    }

    async fn require_session_with_gen(&self) -> Result<(Arc<dyn HostSession>, u64), String> {
        let inner = self.lock_inner();
        if inner.state.phase != "running" {
            return Err("请先启动串流主机。".to_owned());
        }
        let sess = inner
            .current
            .clone()
            .ok_or_else(|| "请先启动串流主机。".to_owned())?;
        Ok((sess, inner.session_gen))
    }

    async fn bump_mutation_if_session(&self, session_gen: u64) {
        let mut inner = self.lock_inner();
        if inner.session_gen == session_gen && inner.state.phase == "running" {
            inner.mutation_gen = inner.mutation_gen.wrapping_add(1);
        }
    }

    async fn require_session(&self) -> Result<Arc<dyn HostSession>, String> {
        self.require_session_with_gen().await.map(|(sess, _)| sess)
    }

    /// Saves host stream settings and restarts the engine (guards display switching while streaming).
    pub async fn save_settings(
        &self,
        settings: Value,
        output_id: Option<String>,
    ) -> Result<HostState, String> {
        let _guard = self.op_lock.lock().await;
        let sess = self.require_session().await?;
        if output_id.is_some() {
            let sessions = sess.get_sessions().await?;
            match sessions {
                Some(list) if list.is_empty() => {}
                _ => return Err("请先结束当前串流，再切换显示器。".to_owned()),
            }
        }
        sess.save_settings(settings, output_id).await?;
        let supports_inplace = sess.supports_restart_inplace();
        if supports_inplace {
            let starting_snap = self.begin_inplace_restart_transition();
            self.emit_state(&starting_snap).await;
        }
        match sess.restart_inplace().await {
            Some(Ok(())) => {
                if !supports_inplace {
                    let _ = self.begin_inplace_restart_transition();
                }
                self.start_internal().await
            }
            Some(Err(err)) => {
                let snap = {
                    let mut inner = self.lock_inner();
                    inner.current = None;
                    inner.session_gen = inner.session_gen.wrapping_add(1);
                    inner.mutation_gen = inner.mutation_gen.wrapping_add(1);
                    inner.state.phase = "error".to_owned();
                    inner.state.error = Some(err.clone());
                    inner.state.port_conflict = None;
                    inner.state.recovery = None;
                    inner.state.pairings.clear();
                    inner.state.sessions = None;
                    inner.state.permissions = None;
                    inner.state.legacy_pairing = false;
                    inner.state.clone()
                };
                self.emit_state(&snap).await;
                Err(err)
            }
            None => {
                self.stop_internal().await?;
                self.start_internal().await
            }
        }
    }

    pub async fn get_applications(&self) -> Result<Vec<Value>, String> {
        self.require_session().await?.get_applications().await
    }

    pub async fn save_application(&self, input: Value) -> Result<(), String> {
        self.require_session().await?.save_application(input).await
    }

    pub async fn delete_application(&self, input: Value) -> Result<(), String> {
        self.require_session().await?.delete_application(input).await
    }

    pub async fn approve_pairing(&self, payload: Value) -> Result<HostState, String> {
        let _guard = self.op_lock.lock().await;
        let (sess, session_gen) = self.require_session_with_gen().await?;
        sess.approve_pairing(payload).await?;
        self.bump_mutation_if_session(session_gen).await;
        self.refresh().await
    }

    pub async fn cancel_pairing(&self, id: String) -> Result<HostState, String> {
        let _guard = self.op_lock.lock().await;
        let (sess, session_gen) = self.require_session_with_gen().await?;
        sess.cancel_pairing(id).await?;
        self.bump_mutation_if_session(session_gen).await;
        self.refresh().await
    }

    pub async fn unpair(&self, id: String) -> Result<HostState, String> {
        let _guard = self.op_lock.lock().await;
        let (sess, session_gen) = self.require_session_with_gen().await?;
        sess.unpair(id).await?;
        self.bump_mutation_if_session(session_gen).await;
        self.refresh().await
    }

    pub async fn request_permission(&self, id: String) -> Result<HostState, String> {
        let _guard = self.op_lock.lock().await;
        let (sess, session_gen) = self.require_session_with_gen().await?;
        sess.request_permission(id).await?;
        self.bump_mutation_if_session(session_gen).await;
        self.refresh().await
    }

    pub async fn get_displays(&self) -> Result<Option<Vec<Value>>, String> {
        let sess = {
            let inner = self.lock_inner();
            inner.current.clone()
        };
        let Some(sess) = sess else {
            return Ok(None);
        };
        sess.get_displays().await
    }

    pub async fn get_virtual_display(&self) -> Result<Option<Value>, String> {
        let sess = {
            let inner = self.lock_inner();
            inner.current.clone()
        };
        let Some(sess) = sess else {
            return Ok(None);
        };
        sess.get_virtual_display().await
    }

    pub async fn set_virtual_display(&self, payload: Value) -> Result<Value, String> {
        let _guard = self.op_lock.lock().await;
        self.require_session().await?.set_virtual_display(payload).await
    }

    pub async fn get_virtual_mic(&self) -> Result<Option<Value>, String> {
        let sess = {
            let inner = self.lock_inner();
            inner.current.clone()
        };
        let Some(sess) = sess else {
            return Ok(None);
        };
        sess.get_virtual_mic().await
    }

    pub async fn install_virtual_mic(&self) -> Result<Option<Value>, String> {
        let _guard = self.op_lock.lock().await;
        self.require_session().await?.install_virtual_mic().await
    }

    pub async fn set_remote_access(&self, payload: Value) -> Result<Option<Value>, String> {
        let sess = {
            let inner = self.lock_inner();
            if inner.state.phase != "running" {
                return Ok(None);
            }
            inner.current.clone()
        };
        let Some(sess) = sess else {
            return Ok(None);
        };
        sess.set_remote_access(payload).await
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};

    struct MockSession {
        sessions: Mutex<Vec<Value>>,
        stopped: AtomicBool,
    }

    impl HostSession for MockSession {
        fn initial_settings(&self) -> Value {
            default_host_settings()
        }
        fn initial_output_id(&self) -> String {
            String::new()
        }
        fn get_devices(&self) -> BoxFuture<'_, Result<Vec<Value>, String>> {
            Box::pin(async { Ok(vec![json!({ "id": "dev-1", "name": "iPad" })]) })
        }
        fn get_pairings(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
            Box::pin(async { Ok(Some(vec![])) })
        }
        fn get_sessions(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
            Box::pin(async { Ok(Some(self.sessions.lock().await.clone())) })
        }
        fn get_permissions(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
            Box::pin(async { Ok(Some(vec![])) })
        }
        fn get_displays(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
            Box::pin(async { Ok(Some(vec![])) })
        }
        fn get_virtual_display(&self) -> BoxFuture<'_, Result<Option<Value>, String>> {
            Box::pin(async { Ok(None) })
        }
        fn set_virtual_display(&self, _p: Value) -> BoxFuture<'_, Result<Value, String>> {
            Box::pin(async { Ok(json!({ "enabled": true })) })
        }
        fn get_virtual_mic(&self) -> BoxFuture<'_, Result<Option<Value>, String>> {
            Box::pin(async { Ok(None) })
        }
        fn install_virtual_mic(&self) -> BoxFuture<'_, Result<Option<Value>, String>> {
            Box::pin(async { Ok(None) })
        }
        fn set_remote_access(&self, _p: Value) -> BoxFuture<'_, Result<Option<Value>, String>> {
            Box::pin(async { Ok(None) })
        }
        fn get_applications(&self) -> BoxFuture<'_, Result<Vec<Value>, String>> {
            Box::pin(async { Ok(vec![]) })
        }
        fn save_application(&self, _i: Value) -> BoxFuture<'_, Result<(), String>> {
            Box::pin(async { Ok(()) })
        }
        fn delete_application(&self, _i: Value) -> BoxFuture<'_, Result<(), String>> {
            Box::pin(async { Ok(()) })
        }
        fn save_settings(
            &self,
            _s: Value,
            _o: Option<String>,
        ) -> BoxFuture<'_, Result<Value, String>> {
            Box::pin(async { Ok(default_host_settings()) })
        }
        fn approve_pairing(&self, _p: Value) -> BoxFuture<'_, Result<(), String>> {
            Box::pin(async { Ok(()) })
        }
        fn cancel_pairing(&self, _id: String) -> BoxFuture<'_, Result<(), String>> {
            Box::pin(async { Ok(()) })
        }
        fn unpair(&self, _id: String) -> BoxFuture<'_, Result<(), String>> {
            Box::pin(async { Ok(()) })
        }
        fn request_permission(&self, _id: String) -> BoxFuture<'_, Result<(), String>> {
            Box::pin(async { Ok(()) })
        }
        fn stop(&self) -> BoxFuture<'_, Result<(), String>> {
            self.stopped.store(true, Ordering::Relaxed);
            Box::pin(async { Ok(()) })
        }
    }

    struct MockOpener {
        session: Arc<MockSession>,
    }

    impl HostOpener for MockOpener {
        fn open(&self) -> BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>> {
            let s = self.session.clone();
            Box::pin(async move { Ok(s as Arc<dyn HostSession>) })
        }
    }

    #[tokio::test]
    async fn transitions_lifecycle_guards_display_switch_and_parks_inactive_session() {
        let session = Arc::new(MockSession {
            sessions: Mutex::new(vec![json!({ "deviceId": "dev-1" })]),
            stopped: AtomicBool::new(false),
        });
        let opener = Arc::new(MockOpener {
            session: Arc::clone(&session),
        });
        let controller = HostController::new(opener, Arc::new(|_| {}), Arc::new(|_| {}));

        let running = controller.start().await.unwrap();
        assert_eq!(running.phase, "running");
        assert_eq!(running.devices.len(), 1);
        assert!(controller.is_desired_running().await);

        // Switching display while streaming must fail.
        assert!(controller
            .save_settings(default_host_settings(), Some("macos-virtual-sidelantern".to_owned()))
            .await
            .is_err());

        // Inactive Windows service error 5 parks in waiting_for_session without consuming attempts.
        let parked = controller
            .record_unexpected_failure(
                &HostError {
                    message: "SideLantern service rejected the desktop (5)".to_owned(),
                    code: Some("SIDE_LANTERN_SERVICE_REJECTED".to_owned()),
                    service_error_code: Some(5),
                    port_conflict: None,
                    non_recoverable: false,
                },
                "engine_exit",
            )
            .await;
        assert_eq!(parked.recovery.unwrap().status, "waiting_for_session");

        // Port conflict is non-recoverable and disables desired_running.
        let conflict = controller
            .record_unexpected_failure(
                &HostError {
                    message: "conflict".to_owned(),
                    code: Some("PORT_CONFLICT".to_owned()),
                    service_error_code: None,
                    port_conflict: Some(PortConflict {
                        port: 47989,
                        protocol: "TCP".to_owned(),
                        base_port: 47989,
                        system_code: "EADDRINUSE".to_owned(),
                    }),
                    non_recoverable: false,
                },
                "port",
            )
            .await;
        assert!(conflict.recovery.is_none());
        assert!(conflict.pairings.is_empty());
        assert!(conflict.sessions.is_none());
        assert!(!controller.is_desired_running().await);

        let stopped = controller.stop().await.unwrap();
        assert_eq!(stopped.phase, "stopped");
    }

    #[tokio::test]
    async fn refresh_pairings_skips_unchanged_emit_and_emits_on_new_pairing() {
        use std::sync::atomic::AtomicUsize;

        struct PairingPollSession {
            pairings: Mutex<Vec<Value>>,
            session_calls: AtomicUsize,
        }

        impl HostSession for PairingPollSession {
            fn initial_settings(&self) -> Value {
                default_host_settings()
            }
            fn initial_output_id(&self) -> String {
                String::new()
            }
            fn get_devices(&self) -> BoxFuture<'_, Result<Vec<Value>, String>> {
                Box::pin(async { Ok(vec![]) })
            }
            fn get_pairings(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(self.pairings.lock().await.clone())) })
            }
            fn get_sessions(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                self.session_calls.fetch_add(1, Ordering::Relaxed);
                Box::pin(async { Ok(Some(vec![])) })
            }
            fn get_permissions(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(vec![])) })
            }
            fn get_displays(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(vec![])) })
            }
            fn get_virtual_display(&self) -> BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn set_virtual_display(&self, _p: Value) -> BoxFuture<'_, Result<Value, String>> {
                Box::pin(async { Ok(json!({})) })
            }
            fn get_virtual_mic(&self) -> BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn install_virtual_mic(&self) -> BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn set_remote_access(&self, _p: Value) -> BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn get_applications(&self) -> BoxFuture<'_, Result<Vec<Value>, String>> {
                Box::pin(async { Ok(vec![]) })
            }
            fn save_application(&self, _i: Value) -> BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn delete_application(&self, _i: Value) -> BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn save_settings(
                &self,
                _s: Value,
                _o: Option<String>,
            ) -> BoxFuture<'_, Result<Value, String>> {
                Box::pin(async { Ok(default_host_settings()) })
            }
            fn approve_pairing(&self, _p: Value) -> BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn cancel_pairing(&self, _id: String) -> BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn unpair(&self, _id: String) -> BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn request_permission(&self, _id: String) -> BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn stop(&self) -> BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
        }

        struct PollOpener(Arc<PairingPollSession>);
        impl HostOpener for PollOpener {
            fn open(&self) -> BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>> {
                let s = Arc::clone(&self.0);
                Box::pin(async move { Ok(s as Arc<dyn HostSession>) })
            }
        }

        let session = Arc::new(PairingPollSession {
            pairings: Mutex::new(vec![]),
            session_calls: AtomicUsize::new(0),
        });
        let emits = Arc::new(AtomicUsize::new(0));
        let emits_cb = Arc::clone(&emits);
        let controller = HostController::new(
            Arc::new(PollOpener(Arc::clone(&session))),
            Arc::new(move |_| {
                emits_cb.fetch_add(1, Ordering::Relaxed);
            }),
            Arc::new(|_| {}),
        );

        controller.start().await.unwrap();
        let after_start_emits = emits.load(Ordering::Relaxed);

        // Idle refresh / refresh_pairings must NOT spam emit, and refresh_pairings skips get_sessions when idle.
        controller.refresh().await.unwrap();
        let before_idle_pair_poll_sessions = session.session_calls.load(Ordering::Relaxed);
        controller.refresh_pairings().await;
        assert_eq!(emits.load(Ordering::Relaxed), after_start_emits);
        assert_eq!(
            session.session_calls.load(Ordering::Relaxed),
            before_idle_pair_poll_sessions
        );

        // When a pairing request arrives, refresh_pairings fetches sessions and emits.
        session
            .pairings
            .lock()
            .await
            .push(json!({ "id": "0123456789abcdef0123456789abcdef", "name": "iPad" }));
        let updated = controller.refresh_pairings().await;
        assert_eq!(updated.pairings.len(), 1);
        assert_eq!(emits.load(Ordering::Relaxed), after_start_emits + 1);
        assert_eq!(
            session.session_calls.load(Ordering::Relaxed),
            before_idle_pair_poll_sessions + 1
        );

        // Repeating the identical pairing state does NOT emit again.
        controller.refresh_pairings().await;
        assert_eq!(emits.load(Ordering::Relaxed), after_start_emits + 1);
    }

    #[tokio::test]
    async fn stale_refresh_pairings_does_not_resurrect_after_approve_cancel_or_restart() {
        use std::sync::atomic::AtomicUsize;
        use tokio::sync::Notify;

        struct GateState {
            arm_slow: bool,
            stale_pairings: Vec<Value>,
            live_pairings: Vec<Value>,
        }

        struct GatedSession {
            gate: Arc<Mutex<GateState>>,
            started: Arc<Notify>,
            release: Arc<Notify>,
            calls: Arc<AtomicUsize>,
        }

        impl HostSession for GatedSession {
            fn initial_settings(&self) -> Value {
                default_host_settings()
            }
            fn initial_output_id(&self) -> String {
                String::new()
            }
            fn get_devices(&self) -> BoxFuture<'_, Result<Vec<Value>, String>> {
                Box::pin(async { Ok(vec![]) })
            }
            fn get_pairings(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async move {
                    self.calls.fetch_add(1, Ordering::Relaxed);
                    let maybe_stale = {
                        let mut g = self.gate.lock().await;
                        if g.arm_slow {
                            g.arm_slow = false;
                            Some(g.stale_pairings.clone())
                        } else {
                            None
                        }
                    };
                    if let Some(stale) = maybe_stale {
                        self.started.notify_waiters();
                        self.release.notified().await;
                        return Ok(Some(stale));
                    }
                    let live = self.gate.lock().await.live_pairings.clone();
                    Ok(Some(live))
                })
            }
            fn get_sessions(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(vec![])) })
            }
            fn get_permissions(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(vec![])) })
            }
            fn get_displays(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> {
                Box::pin(async { Ok(Some(vec![])) })
            }
            fn get_virtual_display(&self) -> BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn set_virtual_display(&self, _p: Value) -> BoxFuture<'_, Result<Value, String>> {
                Box::pin(async { Ok(json!({})) })
            }
            fn get_virtual_mic(&self) -> BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn install_virtual_mic(&self) -> BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn set_remote_access(&self, _p: Value) -> BoxFuture<'_, Result<Option<Value>, String>> {
                Box::pin(async { Ok(None) })
            }
            fn get_applications(&self) -> BoxFuture<'_, Result<Vec<Value>, String>> {
                Box::pin(async { Ok(vec![]) })
            }
            fn save_application(&self, _i: Value) -> BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn delete_application(&self, _i: Value) -> BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn save_settings(
                &self,
                _s: Value,
                _o: Option<String>,
            ) -> BoxFuture<'_, Result<Value, String>> {
                Box::pin(async { Ok(default_host_settings()) })
            }
            fn approve_pairing(&self, _p: Value) -> BoxFuture<'_, Result<(), String>> {
                Box::pin(async move {
                    self.gate.lock().await.live_pairings.clear();
                    Ok(())
                })
            }
            fn cancel_pairing(&self, _id: String) -> BoxFuture<'_, Result<(), String>> {
                Box::pin(async move {
                    self.gate.lock().await.live_pairings.clear();
                    Ok(())
                })
            }
            fn unpair(&self, _id: String) -> BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn request_permission(&self, _id: String) -> BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
            fn stop(&self) -> BoxFuture<'_, Result<(), String>> {
                Box::pin(async { Ok(()) })
            }
        }

        struct GatedOpener {
            gate: Arc<Mutex<GateState>>,
            started: Arc<Notify>,
            release: Arc<Notify>,
            calls: Arc<AtomicUsize>,
        }
        impl HostOpener for GatedOpener {
            fn open(&self) -> BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>> {
                let sess = Arc::new(GatedSession {
                    gate: Arc::clone(&self.gate),
                    started: Arc::clone(&self.started),
                    release: Arc::clone(&self.release),
                    calls: Arc::clone(&self.calls),
                });
                Box::pin(async move { Ok(sess as Arc<dyn HostSession>) })
            }
        }

        let p1 = json!({ "id": "11111111111111111111111111111111", "name": "iPad" });
        let gate = Arc::new(Mutex::new(GateState {
            arm_slow: false,
            stale_pairings: vec![p1.clone()],
            live_pairings: vec![p1.clone()],
        }));
        let started = Arc::new(Notify::new());
        let release = Arc::new(Notify::new());
        let calls = Arc::new(AtomicUsize::new(0));
        let controller = Arc::new(HostController::new(
            Arc::new(GatedOpener {
                gate: Arc::clone(&gate),
                started: Arc::clone(&started),
                release: Arc::clone(&release),
                calls: Arc::clone(&calls),
            }),
            Arc::new(|_| {}),
            Arc::new(|_| {}),
        ));

        controller.start().await.unwrap();
        assert_eq!(controller.get_state().await.pairings.len(), 1);

        // Case 1: Slow refresh_pairings() finishes after approve_pairing() -> must NOT resurrect p1.
        // Also verifies a concurrent refresh_pairings() call coalesces without a second get_pairings().
        gate.lock().await.arm_slow = true;
        let calls_before_poll = calls.load(Ordering::Relaxed);
        let c1 = Arc::clone(&controller);
        let slow_poll = tokio::spawn(async move { c1.refresh_pairings().await });
        started.notified().await;
        controller.refresh_pairings().await;
        assert_eq!(calls.load(Ordering::Relaxed), calls_before_poll + 1);
        controller
            .approve_pairing(json!({
                "id": "11111111111111111111111111111111",
                "pin": "1234",
                "name": "iPad"
            }))
            .await
            .unwrap();
        assert!(controller.get_state().await.pairings.is_empty());
        release.notify_waiters();
        let _ = slow_poll.await.unwrap();
        assert!(
            controller.get_state().await.pairings.is_empty(),
            "stale refresh_pairings must not resurrect approved pairing"
        );

        // Case 2: Slow refresh_pairings() finishes after cancel_pairing() -> must NOT resurrect p2.
        let p2 = json!({ "id": "22222222222222222222222222222222", "name": "Phone" });
        {
            let mut g = gate.lock().await;
            g.live_pairings = vec![p2.clone()];
            g.stale_pairings = vec![p2.clone()];
            g.arm_slow = false;
        }
        controller.refresh().await.unwrap();
        assert_eq!(controller.get_state().await.pairings.len(), 1);
        gate.lock().await.arm_slow = true;
        let c2 = Arc::clone(&controller);
        let slow_cancel = tokio::spawn(async move { c2.refresh_pairings().await });
        started.notified().await;
        controller
            .cancel_pairing("22222222222222222222222222222222".to_owned())
            .await
            .unwrap();
        assert!(controller.get_state().await.pairings.is_empty());
        release.notify_waiters();
        let _ = slow_cancel.await.unwrap();
        assert!(
            controller.get_state().await.pairings.is_empty(),
            "stale refresh_pairings must not resurrect canceled pairing"
        );

        // Case 3: Slow refresh_pairings() from old session finishes after restart() -> must NOT resurrect p3.
        let p3 = json!({ "id": "33333333333333333333333333333333", "name": "Laptop" });
        {
            let mut g = gate.lock().await;
            g.live_pairings = vec![p3.clone()];
            g.stale_pairings = vec![p3.clone()];
            g.arm_slow = true;
        }
        let c3 = Arc::clone(&controller);
        let slow_restart = tokio::spawn(async move { c3.refresh_pairings().await });
        started.notified().await;
        gate.lock().await.live_pairings.clear();
        controller.restart().await.unwrap();
        assert!(controller.get_state().await.pairings.is_empty());
        release.notify_waiters();
        let _ = slow_restart.await.unwrap();
        assert!(
            controller.get_state().await.pairings.is_empty(),
            "stale refresh_pairings from old session must not overwrite restarted session"
        );
    }

    #[tokio::test]
    async fn save_settings_uses_restart_inplace_without_async_stop_when_supported() {
        struct InplaceSession {
            restarts: AtomicUsize,
            stops: AtomicBool,
            fail_restart: bool,
        }
        impl HostSession for InplaceSession {
            fn initial_settings(&self) -> Value { default_host_settings() }
            fn initial_output_id(&self) -> String { String::new() }
            fn get_devices(&self) -> BoxFuture<'_, Result<Vec<Value>, String>> { Box::pin(async { Ok(vec![]) }) }
            fn get_pairings(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> { Box::pin(async { Ok(Some(vec![])) }) }
            fn get_sessions(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> { Box::pin(async { Ok(Some(vec![])) }) }
            fn get_permissions(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> { Box::pin(async { Ok(None) }) }
            fn get_displays(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> { Box::pin(async { Ok(None) }) }
            fn get_virtual_display(&self) -> BoxFuture<'_, Result<Option<Value>, String>> { Box::pin(async { Ok(None) }) }
            fn set_virtual_display(&self, _p: Value) -> BoxFuture<'_, Result<Value, String>> { Box::pin(async { Ok(json!({})) }) }
            fn get_virtual_mic(&self) -> BoxFuture<'_, Result<Option<Value>, String>> { Box::pin(async { Ok(None) }) }
            fn install_virtual_mic(&self) -> BoxFuture<'_, Result<Option<Value>, String>> { Box::pin(async { Ok(None) }) }
            fn set_remote_access(&self, _p: Value) -> BoxFuture<'_, Result<Option<Value>, String>> { Box::pin(async { Ok(None) }) }
            fn get_applications(&self) -> BoxFuture<'_, Result<Vec<Value>, String>> { Box::pin(async { Ok(vec![]) }) }
            fn save_application(&self, _i: Value) -> BoxFuture<'_, Result<(), String>> { Box::pin(async { Ok(()) }) }
            fn delete_application(&self, _i: Value) -> BoxFuture<'_, Result<(), String>> { Box::pin(async { Ok(()) }) }
            fn save_settings(&self, _s: Value, _o: Option<String>) -> BoxFuture<'_, Result<Value, String>> {
                Box::pin(async { Ok(default_host_settings()) })
            }
            fn approve_pairing(&self, _p: Value) -> BoxFuture<'_, Result<(), String>> { Box::pin(async { Ok(()) }) }
            fn cancel_pairing(&self, _id: String) -> BoxFuture<'_, Result<(), String>> { Box::pin(async { Ok(()) }) }
            fn unpair(&self, _id: String) -> BoxFuture<'_, Result<(), String>> { Box::pin(async { Ok(()) }) }
            fn request_permission(&self, _id: String) -> BoxFuture<'_, Result<(), String>> { Box::pin(async { Ok(()) }) }
            fn supports_restart_inplace(&self) -> bool {
                true
            }
            fn restart_inplace(&self) -> BoxFuture<'_, Option<Result<(), String>>> {
                self.restarts.fetch_add(1, Ordering::Relaxed);
                let fail = self.fail_restart;
                Box::pin(async move {
                    if fail {
                        Some(Err("restart failed".to_owned()))
                    } else {
                        Some(Ok(()))
                    }
                })
            }
            fn stop(&self) -> BoxFuture<'_, Result<(), String>> {
                self.stops.store(true, Ordering::Relaxed);
                Box::pin(async { Ok(()) })
            }
        }
        struct InplaceOpener {
            session: Arc<InplaceSession>,
            opens: AtomicUsize,
        }
        impl HostOpener for InplaceOpener {
            fn open(&self) -> BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>> {
                self.opens.fetch_add(1, Ordering::Relaxed);
                let s = Arc::clone(&self.session);
                Box::pin(async move { Ok(s as Arc<dyn HostSession>) })
            }
        }

        let ok_session = Arc::new(InplaceSession {
            restarts: AtomicUsize::new(0),
            stops: AtomicBool::new(false),
            fail_restart: false,
        });
        let ok_opener = Arc::new(InplaceOpener {
            session: Arc::clone(&ok_session),
            opens: AtomicUsize::new(0),
        });
        let controller = HostController::new(ok_opener.clone(), Arc::new(|_| {}), Arc::new(|_| {}));
        controller.start().await.unwrap();
        let after = controller.save_settings(default_host_settings(), None).await.unwrap();
        assert_eq!(after.phase, "running");
        assert_eq!(ok_session.restarts.load(Ordering::Relaxed), 1);
        assert!(!ok_session.stops.load(Ordering::Relaxed));
        assert_eq!(ok_opener.opens.load(Ordering::Relaxed), 2);

        let err_session = Arc::new(InplaceSession {
            restarts: AtomicUsize::new(0),
            stops: AtomicBool::new(false),
            fail_restart: true,
        });
        let err_opener = Arc::new(InplaceOpener {
            session: Arc::clone(&err_session),
            opens: AtomicUsize::new(0),
        });
        let err_controller = HostController::new(err_opener.clone(), Arc::new(|_| {}), Arc::new(|_| {}));
        err_controller.start().await.unwrap();
        let err = err_controller.save_settings(default_host_settings(), None).await.unwrap_err();
        assert_eq!(err, "restart failed");
        assert_eq!(err_session.restarts.load(Ordering::Relaxed), 1);
        assert!(!err_session.stops.load(Ordering::Relaxed));
        assert_eq!(err_opener.opens.load(Ordering::Relaxed), 1);
        let err_state = err_controller.get_state().await;
        assert_eq!(err_state.phase, "error");
        assert_eq!(err_state.error.as_deref(), Some("restart failed"));
        assert!(err_state.sessions.is_none());
        assert!(err_state.pairings.is_empty());
    }

    #[tokio::test]
    async fn stop_cancels_in_flight_startup_and_stops_late_session() {
        struct LateSession {
            stops: Arc<AtomicBool>,
        }
        impl HostSession for LateSession {
            fn initial_settings(&self) -> Value { default_host_settings() }
            fn initial_output_id(&self) -> String { String::new() }
            fn get_devices(&self) -> BoxFuture<'_, Result<Vec<Value>, String>> { Box::pin(async { Ok(vec![]) }) }
            fn get_pairings(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> { Box::pin(async { Ok(Some(vec![])) }) }
            fn get_sessions(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> { Box::pin(async { Ok(Some(vec![])) }) }
            fn get_permissions(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> { Box::pin(async { Ok(None) }) }
            fn get_displays(&self) -> BoxFuture<'_, Result<Option<Vec<Value>>, String>> { Box::pin(async { Ok(None) }) }
            fn get_virtual_display(&self) -> BoxFuture<'_, Result<Option<Value>, String>> { Box::pin(async { Ok(None) }) }
            fn set_virtual_display(&self, _p: Value) -> BoxFuture<'_, Result<Value, String>> { Box::pin(async { Ok(json!({})) }) }
            fn get_virtual_mic(&self) -> BoxFuture<'_, Result<Option<Value>, String>> { Box::pin(async { Ok(None) }) }
            fn install_virtual_mic(&self) -> BoxFuture<'_, Result<Option<Value>, String>> { Box::pin(async { Ok(None) }) }
            fn set_remote_access(&self, _p: Value) -> BoxFuture<'_, Result<Option<Value>, String>> { Box::pin(async { Ok(None) }) }
            fn get_applications(&self) -> BoxFuture<'_, Result<Vec<Value>, String>> { Box::pin(async { Ok(vec![]) }) }
            fn save_application(&self, _i: Value) -> BoxFuture<'_, Result<(), String>> { Box::pin(async { Ok(()) }) }
            fn delete_application(&self, _i: Value) -> BoxFuture<'_, Result<(), String>> { Box::pin(async { Ok(()) }) }
            fn save_settings(&self, s: Value, _o: Option<String>) -> BoxFuture<'_, Result<Value, String>> { Box::pin(async move { Ok(s) }) }
            fn approve_pairing(&self, _p: Value) -> BoxFuture<'_, Result<(), String>> { Box::pin(async { Ok(()) }) }
            fn cancel_pairing(&self, _i: String) -> BoxFuture<'_, Result<(), String>> { Box::pin(async { Ok(()) }) }
            fn unpair(&self, _i: String) -> BoxFuture<'_, Result<(), String>> { Box::pin(async { Ok(()) }) }
            fn request_permission(&self, _i: String) -> BoxFuture<'_, Result<(), String>> { Box::pin(async { Ok(()) }) }
            fn stop(&self) -> BoxFuture<'_, Result<(), String>> {
                self.stops.store(true, Ordering::SeqCst);
                Box::pin(async { Ok(()) })
            }
        }

        struct BlockingOpener {
            started: Arc<tokio::sync::Notify>,
            stops: Arc<AtomicBool>,
        }
        impl HostOpener for BlockingOpener {
            fn open(&self) -> BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>> {
                let stops = Arc::clone(&self.stops);
                Box::pin(async move { Ok(Arc::new(LateSession { stops }) as Arc<dyn HostSession>) })
            }
            fn open_cancellable(
                &self,
                mut cancel_rx: watch::Receiver<u64>,
                cancel_gen: u64,
            ) -> BoxFuture<'_, Result<Arc<dyn HostSession>, HostError>> {
                let started = Arc::clone(&self.started);
                let stops = Arc::clone(&self.stops);
                Box::pin(async move {
                    started.notify_one();
                    while *cancel_rx.borrow() == cancel_gen {
                        if cancel_rx.changed().await.is_err() {
                            break;
                        }
                    }
                    // Simulate racing with a session that finished initializing right at cancel time.
                    Ok(Arc::new(LateSession { stops }) as Arc<dyn HostSession>)
                })
            }
        }

        let started = Arc::new(tokio::sync::Notify::new());
        let stops = Arc::new(AtomicBool::new(false));
        let controller = Arc::new(HostController::new(
            Arc::new(BlockingOpener {
                started: Arc::clone(&started),
                stops: Arc::clone(&stops),
            }),
            Arc::new(|_| {}),
            Arc::new(|_| {}),
        ));
        let c_start = Arc::clone(&controller);
        let start_task = tokio::spawn(async move { c_start.start().await });
        started.notified().await;

        let stopped = controller.stop().await.unwrap();
        assert_eq!(stopped.phase, "stopped");
        assert!(start_task.await.unwrap().is_err());
        assert!(stops.load(Ordering::SeqCst), "late session must be stopped immediately");
    }
}
