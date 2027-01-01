//! Windows `SideLanternService` named-pipe client (`\\.\pipe\SideLantern.Control.v1`).
//!
//! Provides both the persistent NDJSON RPC/event [`ControlClient`] used for Item 190
//! cold-boot pre-login supervision and the legacy handshake helpers kept for unit tests.

use serde_json::{json, Value};
use std::collections::HashMap;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::Arc;
use std::time::Duration;
use tokio::io::{AsyncBufRead, AsyncBufReadExt, AsyncWriteExt, BufReader};
use tokio::sync::{mpsc, oneshot, Mutex, Notify};

/// Maximum bytes accepted for a single protocol line from `SideLanternService`.
pub const MAX_LINE_BYTES: usize = 1024 * 1024;
/// Windows error code for `ERROR_FILE_NOT_FOUND`.
pub const WIN_ERROR_FILE_NOT_FOUND: i32 = 2;
/// Windows error code for `ERROR_PIPE_BUSY`.
pub const WIN_ERROR_PIPE_BUSY: i32 = 231;

/// Persistent control pipe exposed by `SideLanternService.exe` (Item 190).
pub const CONTROL_PIPE_NAME: &str = r"\\.\pipe\SideLantern.Control.v1";
/// Legacy single-shot named pipe identifier retained for compatibility tests.
pub const PIPE_NAME: &str = r"\\.\pipe\SideLantern.Host.v1";
/// Default timeout for control pipe RPC calls.
pub const DEFAULT_RPC_TIMEOUT: Duration = Duration::from_secs(12);
/// Initial backoff interval when passively reconnecting to a restarted `SideLanternService`.
pub const DEFAULT_RECONNECT_INTERVAL: Duration = Duration::from_millis(250);
/// Maximum backoff interval for background control-pipe reconnect probes.
pub const MAX_RECONNECT_BACKOFF: Duration = Duration::from_secs(2);
/// Maximum time `ControlClient::call` waits for an in-flight reconnect before failing.
pub const RECONNECT_WAIT_ON_CALL: Duration = Duration::from_secs(3);
/// Windows service name.
pub const SERVICE_NAME: &str = "SideLanternService";
/// Error code when the service pipe disconnects unexpectedly.
pub const ERR_DISCONNECTED: &str = "SIDE_LANTERN_SERVICE_DISCONNECTED";
/// Error code when the service rejects the desktop session (e.g. code `5` = inactive session).
pub const ERR_SERVICE_REJECTED: &str = "SIDE_LANTERN_SERVICE_REJECTED";
/// Error code when the service violates the line protocol.
pub const ERR_PROTOCOL: &str = "SIDE_LANTERN_SERVICE_PROTOCOL";

/// Error returned by the Windows service IPC layer.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ServiceError {
    pub code: String,
    pub service_error_code: Option<u32>,
    pub message: String,
}

impl std::fmt::Display for ServiceError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.message)
    }
}

/// Persistent NDJSON RPC/event client connected to `\\.\pipe\SideLantern.Control.v1`.
#[derive(Clone)]
pub struct ControlClient {
    cmd_tx: mpsc::UnboundedSender<(String, String)>,
    pending: Arc<Mutex<HashMap<String, oneshot::Sender<Result<Value, String>>>>>,
    connected: Arc<AtomicBool>,
    closed: Arc<AtomicBool>,
    can_reconnect: bool,
    reconnect_wake: Arc<Notify>,
    connected_notify: Arc<Notify>,
    next_id: Arc<AtomicU64>,
    close_tx: Arc<Mutex<Option<oneshot::Sender<()>>>>,
}

impl ControlClient {
    /// Connects over any one-shot async byte stream (without automatic reconnect).
    pub fn connect_stream<S, F>(stream: S, on_event: F) -> Self
    where
        S: tokio::io::AsyncRead + tokio::io::AsyncWrite + Unpin + Send + 'static,
        F: Fn(&str, &Value) + Send + Sync + 'static,
    {
        Self::connect_internal::<S, F, fn() -> std::future::Ready<Result<S, String>>, std::future::Ready<Result<S, String>>>(
            stream,
            None,
            DEFAULT_RECONNECT_INTERVAL,
            on_event,
        )
    }

    /// Connects over an async byte stream and automatically reconnects via `connector`
    /// whenever the peer disconnects unexpectedly (until [`ControlClient::close`] is called).
    ///
    /// Reconnection is passive (it never restarts the Windows service itself) so it will not
    /// interfere with installer-initiated service stops during cover-install upgrades.
    pub fn connect_with_reconnect<S, F, C, Fut>(
        initial_stream: S,
        reconnect_interval: Duration,
        connector: C,
        on_event: F,
    ) -> Self
    where
        S: tokio::io::AsyncRead + tokio::io::AsyncWrite + Unpin + Send + 'static,
        F: Fn(&str, &Value) + Send + Sync + 'static,
        C: Fn() -> Fut + Send + Sync + 'static,
        Fut: std::future::Future<Output = Result<S, String>> + Send + 'static,
    {
        Self::connect_internal(initial_stream, Some(connector), reconnect_interval, on_event)
    }

    fn connect_internal<S, F, C, Fut>(
        initial_stream: S,
        connector: Option<C>,
        reconnect_interval: Duration,
        on_event: F,
    ) -> Self
    where
        S: tokio::io::AsyncRead + tokio::io::AsyncWrite + Unpin + Send + 'static,
        F: Fn(&str, &Value) + Send + Sync + 'static,
        C: Fn() -> Fut + Send + Sync + 'static,
        Fut: std::future::Future<Output = Result<S, String>> + Send + 'static,
    {
        let can_reconnect = connector.is_some();
        let (cmd_tx, mut cmd_rx) = mpsc::unbounded_channel::<(String, String)>();
        let (close_tx, mut close_rx) = oneshot::channel::<()>();
        let pending: Arc<Mutex<HashMap<String, oneshot::Sender<Result<Value, String>>>>> =
            Arc::new(Mutex::new(HashMap::new()));
        let connected = Arc::new(AtomicBool::new(true));
        let closed = Arc::new(AtomicBool::new(false));
        let reconnect_wake = Arc::new(Notify::new());
        let connected_notify = Arc::new(Notify::new());

        let pending_reader = Arc::clone(&pending);
        let connected_reader = Arc::clone(&connected);
        let closed_task = Arc::clone(&closed);
        let reconnect_wake_task = Arc::clone(&reconnect_wake);
        let connected_notify_task = Arc::clone(&connected_notify);
        let on_event = Arc::new(on_event);
        // Dispatch events onto a dedicated OS thread (with the Tokio runtime entered) so a
        // slow or deadlocked UI/AppHandle callback can never stall RPC responses or block
        // `close_rx` from tearing down the named pipe during shutdown, while preserving FIFO order.
        let (event_tx, event_rx) = std::sync::mpsc::channel::<(String, Value)>();
        let rt_handle = tokio::runtime::Handle::try_current().ok();
        let on_event_worker = Arc::clone(&on_event);
        let _ = std::thread::Builder::new()
            .name("sl-pipe-events".to_owned())
            .spawn(move || {
                let _guard = rt_handle.as_ref().map(|h| h.enter());
                while let Ok((event_name, data)) = event_rx.recv() {
                    on_event_worker(&event_name, &data);
                }
            });
        let base_interval = reconnect_interval.max(Duration::from_millis(10));
        let max_backoff = (base_interval * 8).min(MAX_RECONNECT_BACKOFF).max(base_interval);

        tokio::spawn(async move {
            let mut current_stream = initial_stream;
            'outer: loop {
                let (reader, mut writer) = tokio::io::split(current_stream);
                let mut lines = BufReader::new(reader);
                let mut read_buf = Vec::with_capacity(256);
                connected_reader.store(true, Ordering::SeqCst);
                connected_notify_task.notify_waiters();

                let mut explicit_close = false;
                loop {
                    tokio::select! {
                        _ = &mut close_rx => {
                            explicit_close = true;
                            break;
                        }
                        outgoing = cmd_rx.recv() => {
                            match outgoing {
                                Some((req_id, line)) => {
                                    // Skip any request whose waiter was already drained on disconnect or timeout.
                                    if !pending_reader.lock().await.contains_key(&req_id) {
                                        continue;
                                    }
                                    let write_res = tokio::time::timeout(DEFAULT_RPC_TIMEOUT, async {
                                        writer.write_all(line.as_bytes()).await?;
                                        writer.write_all(b"\n").await?;
                                        writer.flush().await
                                    })
                                    .await;
                                    if !matches!(write_res, Ok(Ok(()))) {
                                        break;
                                    }
                                }
                                None => {
                                    explicit_close = true;
                                    break;
                                }
                            }
                        }
                        incoming = read_bounded_line_into(&mut lines, &mut read_buf, MAX_LINE_BYTES) => {
                            match incoming {
                                Ok(Some(raw)) => {
                                    let trimmed = raw.trim_end_matches(['\r', '\n']);
                                    if trimmed.is_empty() {
                                        continue;
                                    }
                                    let Ok(val) = serde_json::from_str::<Value>(trimmed) else {
                                        continue;
                                    };
                                    if let Some(event_name) = val.get("event").and_then(Value::as_str) {
                                        let data = val.get("data").cloned().unwrap_or(Value::Null);
                                        let _ = event_tx.send((event_name.to_owned(), data));
                                        continue;
                                    }
                                    if let Some(id) = val.get("id").and_then(Value::as_str) {
                                        let tx = pending_reader.lock().await.remove(id);
                                        if let Some(sender) = tx {
                                            if val.get("ok").and_then(Value::as_bool) == Some(true) {
                                                let result = val.get("result").cloned().unwrap_or(Value::Null);
                                                let _ = sender.send(Ok(result));
                                            } else {
                                                let msg = val
                                                    .pointer("/error/message")
                                                    .and_then(Value::as_str)
                                                    .unwrap_or("SideLantern service request failed.")
                                                    .to_owned();
                                                let _ = sender.send(Err(msg));
                                            }
                                        }
                                    }
                                }
                                Ok(None) | Err(_) => break,
                            }
                        }
                    }
                }

                connected_reader.store(false, Ordering::SeqCst);
                {
                    let mut waiters = pending_reader.lock().await;
                    for (_, tx) in waiters.drain() {
                        let _ = tx.send(Err("SideLantern service disconnected.".to_owned()));
                    }
                }
                while cmd_rx.try_recv().is_ok() {}

                if explicit_close || closed_task.load(Ordering::SeqCst) {
                    closed_task.store(true, Ordering::SeqCst);
                    connected_notify_task.notify_waiters();
                    break 'outer;
                }

                let Some(ref connect_fn) = connector else {
                    connected_notify_task.notify_waiters();
                    break 'outer;
                };

                let _ = event_tx.send(("client.disconnected".to_owned(), Value::Null));
                let mut backoff = base_interval;
                let mut last_attempt = tokio::time::Instant::now()
                    .checked_sub(base_interval)
                    .unwrap_or_else(tokio::time::Instant::now);

                loop {
                    let wait = tokio::select! {
                        _ = &mut close_rx => {
                            closed_task.store(true, Ordering::SeqCst);
                            connected_notify_task.notify_waiters();
                            break 'outer;
                        }
                        _ = tokio::time::sleep(backoff) => false,
                        _ = reconnect_wake_task.notified() => true,
                    };
                    if closed_task.load(Ordering::SeqCst) {
                        connected_notify_task.notify_waiters();
                        break 'outer;
                    }
                    if wait {
                        let elapsed = last_attempt.elapsed();
                        if elapsed < base_interval {
                            tokio::select! {
                                _ = &mut close_rx => {
                                    closed_task.store(true, Ordering::SeqCst);
                                    connected_notify_task.notify_waiters();
                                    break 'outer;
                                }
                                _ = tokio::time::sleep(base_interval - elapsed) => {}
                            }
                        }
                    }
                    last_attempt = tokio::time::Instant::now();
                    match connect_fn().await {
                        Ok(next_stream) => {
                            current_stream = next_stream;
                            let _ = event_tx.send(("client.reconnected".to_owned(), Value::Null));
                            continue 'outer;
                        }
                        Err(_) => {
                            backoff = (backoff * 2).min(max_backoff);
                        }
                    }
                }
            }
        });

        Self {
            cmd_tx,
            pending,
            connected,
            closed,
            can_reconnect,
            reconnect_wake,
            connected_notify,
            next_id: Arc::new(AtomicU64::new(1)),
            close_tx: Arc::new(Mutex::new(Some(close_tx))),
        }
    }

    /// Opens `\\.\pipe\SideLantern.Control.v1`, starting `SideLanternService` if stopped,
    /// and automatically reconnects if the service restarts while the desktop app stays open.
    #[cfg(target_os = "windows")]
    pub async fn connect_windows<F>(timeout: Duration, on_event: F) -> Result<Self, ServiceError>
    where
        F: Fn(&str, &Value) + Send + Sync + 'static,
    {
        use tokio::net::windows::named_pipe::ClientOptions;

        let deadline = tokio::time::Instant::now() + timeout;
        let mut retry_start_at = tokio::time::Instant::now();
        loop {
            let now = tokio::time::Instant::now();
            if now >= deadline {
                return Err(ServiceError {
                    code: ERR_DISCONNECTED.to_owned(),
                    service_error_code: None,
                    message: "Timed out waiting for SideLanternService control pipe.".to_owned(),
                });
            }
            match ClientOptions::new().open(CONTROL_PIPE_NAME) {
                Ok(client) => {
                    return Ok(Self::connect_with_reconnect(
                        client,
                        DEFAULT_RECONNECT_INTERVAL,
                        || async {
                            ClientOptions::new()
                                .open(CONTROL_PIPE_NAME)
                                .map_err(|e| e.to_string())
                        },
                        on_event,
                    ));
                }
                Err(err) => {
                    if !is_transient_pipe_error(&err) {
                        return Err(ServiceError {
                            code: ERR_DISCONNECTED.to_owned(),
                            service_error_code: err.raw_os_error().map(|c| c as u32),
                            message: format!("Unable to open SideLantern control pipe: {err}"),
                        });
                    }
                    if now >= retry_start_at {
                        let _ = start_windows_service().await;
                        retry_start_at = tokio::time::Instant::now() + Duration::from_millis(500);
                    } else {
                        tokio::time::sleep(Duration::from_millis(50)).await;
                    }
                }
            }
        }
    }

    /// Returns `true` while the underlying pipe reader/writer task is still connected.
    pub fn is_connected(&self) -> bool {
        self.connected.load(Ordering::SeqCst)
    }

    /// Closes the pipe connection gracefully (the persistent service stays running).
    pub async fn close(&self) {
        self.closed.store(true, Ordering::SeqCst);
        self.connected.store(false, Ordering::SeqCst);
        let close_tx = self.close_tx.lock().await.take();
        if let Some(tx) = close_tx {
            let _ = tx.send(());
        }
        self.connected_notify.notify_waiters();
    }

    /// Sends an RPC request and waits for the matching response.
    ///
    /// If the pipe dropped while `SideLanternService` restarted, this nudges the passive
    /// reconnect loop and waits briefly before returning `"SideLantern service is not connected."`.
    pub async fn call(&self, method: &str, params: Value) -> Result<Value, String> {
        if !self.is_connected() {
            if !self.can_reconnect || self.closed.load(Ordering::SeqCst) {
                return Err("SideLantern service is not connected.".to_owned());
            }
            self.reconnect_wake.notify_one();
            let deadline = tokio::time::Instant::now() + RECONNECT_WAIT_ON_CALL;
            while !self.is_connected() {
                if self.closed.load(Ordering::SeqCst) {
                    return Err("SideLantern service is not connected.".to_owned());
                }
                let notified = self.connected_notify.notified();
                if self.is_connected() {
                    break;
                }
                let now = tokio::time::Instant::now();
                if now >= deadline {
                    return Err("SideLantern service is not connected.".to_owned());
                }
                let _ = tokio::time::timeout(deadline - now, notified).await;
            }
        }
        let seq = self.next_id.fetch_add(1, Ordering::Relaxed);
        let id = format!("r{seq}");
        let (tx, rx) = oneshot::channel();
        self.pending.lock().await.insert(id.clone(), tx);
        let line = serde_json::to_string(&json!({
            "id": id,
            "method": method,
            "params": params,
        }))
        .map_err(|e| format!("Failed to serialize service request: {e}"))?;
        if self.cmd_tx.send((id.clone(), line)).is_err() {
            self.pending.lock().await.remove(&id);
            return Err("SideLantern service disconnected.".to_owned());
        }
        match tokio::time::timeout(DEFAULT_RPC_TIMEOUT, rx).await {
            Ok(Ok(result)) => result,
            Ok(Err(_)) => Err("SideLantern service disconnected.".to_owned()),
            Err(_) => {
                self.pending.lock().await.remove(&id);
                Err(format!("Timed out waiting for service RPC '{method}'."))
            }
        }
    }

    /// Requests the current full snapshot from the service.
    pub async fn attach(&self) -> Result<Value, String> {
        self.call("attach", json!({})).await
    }

    /// Updates machine-level host policy persisted in `C:\ProgramData\SideLantern\service-config.json`.
    pub async fn set_policy(&self, patch: Value) -> Result<Value, String> {
        self.call("host.set_policy", patch).await
    }

    /// Atomically updates `sl-management.json` inside `C:\ProgramData\SideLantern\host\config\`.
    pub async fn set_management_creds(
        &self,
        username: &str,
        salt: &str,
        password_hash: &str,
    ) -> Result<(), String> {
        self.call(
            "host.set_management_creds",
            json!({
                "username": username,
                "salt": salt,
                "passwordHash": password_hash,
            }),
        )
        .await
        .map(|_| ())
    }

    /// Requests the host's public `cacert.pem` (never private keys or secrets).
    pub async fn get_cert(&self) -> Result<String, String> {
        let val = self.call("host.get_cert", json!({})).await?;
        val.get("certPem")
            .and_then(Value::as_str)
            .filter(|s| s.contains("-----BEGIN "))
            .map(str::to_owned)
            .ok_or_else(|| "Service returned invalid host certificate.".to_owned())
    }

    /// Requests a transient restart of Sunshine without altering `allowRemoteControl`.
    pub async fn host_restart(&self) -> Result<(), String> {
        self.call("host.restart", json!({})).await.map(|_| ())
    }

    /// Requests privileged restart / re-enable of `SideLanternVDD` via `SideLanternService`.
    pub async fn restart_virtual_display(&self) -> Result<Value, String> {
        self.call("vdd.restart", json!({})).await
    }

    /// Requests the EasyTier invite token generated by the service from protected state.
    pub async fn get_easytier_invite(&self) -> Result<String, String> {
        let val = self.call("easytier.get_invite", json!({})).await?;
        val.get("token")
            .and_then(Value::as_str)
            .filter(|s| !s.is_empty())
            .map(str::to_owned)
            .ok_or_else(|| "Service returned empty EasyTier invite token.".to_owned())
    }

    /// Requests a bounded tail of a service-managed log file.
    pub async fn logs_tail(&self, source: &str, limit: usize) -> Result<Vec<String>, String> {
        let val = self
            .call("logs.tail", json!({ "source": source, "limit": limit }))
            .await?;
        Ok(val
            .as_array()
            .map(|arr| {
                arr.iter()
                    .filter_map(Value::as_str)
                    .map(str::to_owned)
                    .collect()
            })
            .unwrap_or_default())
    }
}

/// Active Windows service engine session handle.
pub struct ServiceSession {
    stop_tx: Mutex<Option<oneshot::Sender<()>>>,
    exit_rx: Mutex<Option<oneshot::Receiver<Result<u32, String>>>>,
    last_failure: Arc<Mutex<String>>,
}

impl ServiceSession {
    /// Returns the last failure code or exit status recorded by the pipe task.
    pub async fn failure(&self) -> String {
        self.last_failure.lock().await.clone()
    }

    /// Sends `STOP\n` and waits up to 18s for `EXIT 0\n`.
    pub async fn stop(&self) -> Result<(), String> {
        let stop_tx = self.stop_tx.lock().await.take();
        if let Some(tx) = stop_tx {
            let _ = tx.send(());
        }
        let maybe_rx = self.exit_rx.lock().await.take();
        let Some(rx) = maybe_rx else {
            return Ok(());
        };
        match tokio::time::timeout(Duration::from_secs(18), rx).await {
            Ok(Ok(Ok(0))) => Ok(()),
            Ok(Ok(Ok(code))) => Err(format!(
                "SideLantern service shutdown was not confirmed ({code})."
            )),
            Ok(Ok(Err(code))) => Err(format!(
                "SideLantern service shutdown was not confirmed ({code})."
            )),
            Ok(Err(_)) | Err(_) => Err(format!(
                "SideLantern service shutdown was not confirmed ({ERR_DISCONNECTED})."
            )),
        }
    }
}

fn parse_numeric_suffix(line: &str, prefix: &str) -> Option<u32> {
    let rest = line.strip_prefix(prefix)?;
    if rest.is_empty() || rest.len() > 10 || !rest.chars().all(|c| c.is_ascii_digit()) {
        return None;
    }
    rest.parse::<u32>().ok()
}

/// Returns `true` when a pipe open error is transient and worth retrying.
pub fn is_transient_pipe_error(err: &std::io::Error) -> bool {
    if matches!(
        err.kind(),
        std::io::ErrorKind::NotFound
            | std::io::ErrorKind::ConnectionRefused
            | std::io::ErrorKind::WouldBlock
            | std::io::ErrorKind::TimedOut
            | std::io::ErrorKind::Interrupted
    ) {
        return true;
    }
    matches!(
        err.raw_os_error(),
        Some(WIN_ERROR_FILE_NOT_FOUND) | Some(WIN_ERROR_PIPE_BUSY)
    )
}

/// Cancel-safe bounded line reader: retains partial bytes in `bytes` across `tokio::select!` cancellations.
async fn read_bounded_line_into<R: AsyncBufRead + Unpin>(
    reader: &mut R,
    bytes: &mut Vec<u8>,
    max_bytes: usize,
) -> Result<Option<String>, ServiceError> {
    loop {
        let available = reader.fill_buf().await.map_err(|_| ServiceError {
            code: ERR_DISCONNECTED.to_owned(),
            service_error_code: None,
            message: "SideLantern service disconnected.".to_owned(),
        })?;
        if available.is_empty() {
            return if bytes.is_empty() {
                Ok(None)
            } else {
                let text = String::from_utf8(std::mem::take(bytes)).map_err(|_| ServiceError {
                    code: ERR_PROTOCOL.to_owned(),
                    service_error_code: None,
                    message: "The SideLantern service returned an invalid response.".to_owned(),
                })?;
                Ok(Some(text))
            };
        }
        if let Some(pos) = available.iter().position(|&b| b == b'\n') {
            let take = pos + 1;
            if bytes.len() + take > max_bytes {
                reader.consume(take);
                bytes.clear();
                return Err(ServiceError {
                    code: ERR_PROTOCOL.to_owned(),
                    service_error_code: None,
                    message: "The SideLantern service returned an oversized response.".to_owned(),
                });
            }
            bytes.extend_from_slice(&available[..take]);
            reader.consume(take);
            let text = String::from_utf8(std::mem::take(bytes)).map_err(|_| ServiceError {
                code: ERR_PROTOCOL.to_owned(),
                service_error_code: None,
                message: "The SideLantern service returned an invalid response.".to_owned(),
            })?;
            return Ok(Some(text));
        }
        let len = available.len();
        if bytes.len() + len > max_bytes {
            reader.consume(len);
            bytes.clear();
            return Err(ServiceError {
                code: ERR_PROTOCOL.to_owned(),
                service_error_code: None,
                message: "The SideLantern service returned an oversized response.".to_owned(),
            });
        }
        bytes.extend_from_slice(available);
        reader.consume(len);
    }
}

async fn read_bounded_line<R: AsyncBufRead + Unpin>(
    reader: &mut R,
    max_bytes: usize,
) -> Result<Option<String>, ServiceError> {
    let mut bytes = Vec::with_capacity(64);
    read_bounded_line_into(reader, &mut bytes, max_bytes).await
}

/// Runs the `OPEN <port>` / `READY` / `STOP` / `EXIT <code>` handshake on `stream`.
pub async fn start_session<S>(
    stream: S,
    port: u16,
    startup_timeout: Duration,
) -> Result<ServiceSession, ServiceError>
where
    S: tokio::io::AsyncRead + tokio::io::AsyncWrite + Unpin + Send + 'static,
{
    let (reader, mut writer) = tokio::io::split(stream);
    let mut lines = BufReader::new(reader);

    writer
        .write_all(format!("OPEN {port}\n").as_bytes())
        .await
        .map_err(|_| ServiceError {
            code: ERR_DISCONNECTED.to_owned(),
            service_error_code: None,
            message: "Unable to send OPEN command to SideLantern service.".to_owned(),
        })?;
    let _ = writer.flush().await;

    let read_res =
        tokio::time::timeout(startup_timeout, read_bounded_line(&mut lines, MAX_LINE_BYTES)).await;
    match read_res {
        Ok(Ok(None)) => {
            return Err(ServiceError {
                code: ERR_DISCONNECTED.to_owned(),
                service_error_code: None,
                message: "SideLantern service disconnected during startup.".to_owned(),
            });
        }
        Ok(Err(err)) => return Err(err),
        Err(_) => {
            return Err(ServiceError {
                code: ERR_DISCONNECTED.to_owned(),
                service_error_code: None,
                message: "Timed out starting the SideLantern engine.".to_owned(),
            });
        }
        Ok(Ok(Some(line))) => {
            let trimmed = line.trim_end_matches(['\r', '\n']);
            if trimmed != "READY" {
                if let Some(code) = parse_numeric_suffix(trimmed, "ERROR ") {
                    return Err(ServiceError {
                        code: ERR_SERVICE_REJECTED.to_owned(),
                        service_error_code: Some(code),
                        message: format!("SideLantern service rejected the desktop ({code})."),
                    });
                }
                return Err(ServiceError {
                    code: ERR_PROTOCOL.to_owned(),
                    service_error_code: None,
                    message: "The SideLantern service returned an invalid response.".to_owned(),
                });
            }
        }
    }

    let (stop_tx, stop_rx) = oneshot::channel::<()>();
    let (exit_tx, exit_rx) = oneshot::channel::<Result<u32, String>>();
    let last_failure = Arc::new(Mutex::new(ERR_DISCONNECTED.to_owned()));
    let failure_clone = Arc::clone(&last_failure);

    tokio::spawn(async move {
        let mut stop_rx = stop_rx;
        let mut stop_sent = false;
        let result = loop {
            tokio::select! {
                _ = &mut stop_rx, if !stop_sent => {
                    stop_sent = true;
                    if writer.write_all(b"STOP\n").await.is_err() {
                        break Err(ERR_DISCONNECTED.to_owned());
                    }
                    let _ = writer.flush().await;
                }
                read = read_bounded_line(&mut lines, MAX_LINE_BYTES) => {
                    match read {
                        Ok(None) => break Err(ERR_DISCONNECTED.to_owned()),
                        Err(err) => break Err(err.code),
                        Ok(Some(buf)) => {
                            let trimmed = buf.trim_end_matches(['\r', '\n']);
                            if let Some(code) = parse_numeric_suffix(trimmed, "EXIT ") {
                                break Ok(code);
                            }
                            break Err(ERR_PROTOCOL.to_owned());
                        }
                    }
                }
            }
        };
        let label = match &result {
            Ok(code) => code.to_string(),
            Err(code) => code.clone(),
        };
        *failure_clone.lock().await = label;
        let _ = exit_tx.send(result);
    });

    Ok(ServiceSession {
        stop_tx: Mutex::new(Some(stop_tx)),
        exit_rx: Mutex::new(Some(exit_rx)),
        last_failure,
    })
}

/// Starts `SideLanternService` via `sc.exe` on Windows without flashing a console window.
#[cfg(target_os = "windows")]
pub async fn start_windows_service() -> Result<(), String> {
    let sys_root = std::env::var("SystemRoot").unwrap_or_else(|_| r"C:\Windows".to_owned());
    let sc = format!(r"{sys_root}\System32\sc.exe");
    let mut cmd = tokio::process::Command::new(sc);
    crate::platform_windows::hide_tokio_window(&mut cmd);
    cmd.args(["start", SERVICE_NAME]);
    let status = tokio::time::timeout(Duration::from_secs(10), cmd.output())
        .await
        .map_err(|_| "Timed out starting the SideLantern service.".to_owned())?
        .map_err(|e| format!("Unable to start the SideLantern service ({e})."))?;
    if status.status.success() {
        return Ok(());
    }
    let code = status.status.code().unwrap_or(-1);
    if code == 1056 || code == 1061 {
        return Ok(());
    }
    Err(format!("Unable to start the SideLantern service ({code})."))
}

/// Opens the named pipe and starts an engine session on Windows.
#[cfg(target_os = "windows")]
pub async fn launch_service_engine(
    port: u16,
    timeout: Duration,
) -> Result<ServiceSession, ServiceError> {
    use tokio::net::windows::named_pipe::ClientOptions;

    if !(1029..=65514).contains(&port) {
        return Err(ServiceError {
            code: ERR_PROTOCOL.to_owned(),
            service_error_code: None,
            message: "Invalid SideLantern engine port.".to_owned(),
        });
    }

    let deadline = tokio::time::Instant::now() + timeout;
    let mut retry_start_at = tokio::time::Instant::now();
    loop {
        let now = tokio::time::Instant::now();
        if now >= deadline {
            return Err(ServiceError {
                code: ERR_DISCONNECTED.to_owned(),
                service_error_code: None,
                message: "Timed out waiting for the SideLantern service.".to_owned(),
            });
        }
        match ClientOptions::new().open(PIPE_NAME) {
            Ok(client) => {
                let remaining = deadline.saturating_duration_since(tokio::time::Instant::now());
                return start_session(client, port, remaining.max(Duration::from_millis(1))).await;
            }
            Err(err) => {
                if !is_transient_pipe_error(&err) {
                    return Err(ServiceError {
                        code: ERR_DISCONNECTED.to_owned(),
                        service_error_code: err.raw_os_error().map(|c| c as u32),
                        message: format!("Unable to open SideLantern service pipe: {err}"),
                    });
                }
                if now >= retry_start_at {
                    let _ = start_windows_service().await;
                    retry_start_at = tokio::time::Instant::now() + Duration::from_millis(500);
                } else {
                    tokio::time::sleep(Duration::from_millis(50)).await;
                }
            }
        }
    }
}

/// Non-Windows stub returning an unsupported-platform error.
#[cfg(not(target_os = "windows"))]
pub async fn launch_service_engine(
    _port: u16,
    _timeout: Duration,
) -> Result<ServiceSession, ServiceError> {
    Err(ServiceError {
        code: ERR_DISCONNECTED.to_owned(),
        service_error_code: None,
        message: "The SideLantern service requires Windows.".to_owned(),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[tokio::test]
    async fn handles_ready_stop_and_exit_handshake() {
        let (client, server) = tokio::io::duplex(1024);
        let server_task = tokio::spawn(async move {
            let (reader, mut writer) = tokio::io::split(server);
            let mut lines = BufReader::new(reader);
            let mut req = String::new();
            lines.read_line(&mut req).await.unwrap();
            assert_eq!(req, "OPEN 47989\n");
            writer.write_all(b"READY\n").await.unwrap();
            req.clear();
            lines.read_line(&mut req).await.unwrap();
            assert_eq!(req, "STOP\n");
            writer.write_all(b"EXIT 0\n").await.unwrap();
        });

        let session = start_session(client, 47989, Duration::from_secs(2))
            .await
            .unwrap();
        session.stop().await.unwrap();
        server_task.await.unwrap();
    }

    #[tokio::test]
    async fn maps_error_5_as_service_rejected() {
        let (client, server) = tokio::io::duplex(1024);
        tokio::spawn(async move {
            let (reader, mut writer) = tokio::io::split(server);
            let mut lines = BufReader::new(reader);
            let mut req = String::new();
            lines.read_line(&mut req).await.unwrap();
            writer.write_all(b"ERROR 5\n").await.unwrap();
        });

        let err = start_session(client, 47989, Duration::from_secs(2))
            .await
            .err()
            .unwrap();
        assert_eq!(err.code, ERR_SERVICE_REJECTED);
        assert_eq!(err.service_error_code, Some(5));
    }

    #[tokio::test]
    async fn rejects_invalid_protocol_line() {
        let (client, server) = tokio::io::duplex(1024);
        tokio::spawn(async move {
            let (reader, mut writer) = tokio::io::split(server);
            let mut lines = BufReader::new(reader);
            let mut req = String::new();
            lines.read_line(&mut req).await.unwrap();
            writer.write_all(b"GARBAGE\n").await.unwrap();
        });

        let err = start_session(client, 47989, Duration::from_secs(2))
            .await
            .err()
            .unwrap();
        assert_eq!(err.code, ERR_PROTOCOL);
    }

    #[tokio::test]
    async fn rejects_oversized_line_without_unbounded_buffering() {
        let (client, server) = tokio::io::duplex(32 * 1024);
        tokio::spawn(async move {
            let (reader, mut writer) = tokio::io::split(server);
            let mut lines = BufReader::new(reader);
            let mut req = String::new();
            lines.read_line(&mut req).await.unwrap();
            let junk = vec![b'A'; MAX_LINE_BYTES + 256];
            let _ = writer.write_all(&junk).await;
            let _ = writer.write_all(b"\n").await;
        });

        let err = start_session(client, 47989, Duration::from_secs(2))
            .await
            .err()
            .unwrap();
        assert_eq!(err.code, ERR_PROTOCOL);
        assert!(err.message.contains("oversized"));
    }

    #[test]
    fn classifies_transient_vs_fatal_pipe_errors() {
        assert!(is_transient_pipe_error(&std::io::Error::from(
            std::io::ErrorKind::NotFound
        )));
        assert!(is_transient_pipe_error(&std::io::Error::from(
            std::io::ErrorKind::ConnectionRefused
        )));
        assert!(is_transient_pipe_error(&std::io::Error::from_raw_os_error(
            WIN_ERROR_PIPE_BUSY
        )));
        assert!(!is_transient_pipe_error(&std::io::Error::from(
            std::io::ErrorKind::PermissionDenied
        )));
        assert!(!is_transient_pipe_error(&std::io::Error::from(
            std::io::ErrorKind::InvalidData
        )));
    }

    #[tokio::test]
    async fn control_client_handles_rpc_events_and_disconnect() {
        let (client_io, server_io) = tokio::io::duplex(4096);
        let events = Arc::new(Mutex::new(Vec::<(String, Value)>::new()));
        let events_cb = Arc::clone(&events);
        let client = ControlClient::connect_stream(client_io, move |name, data| {
            let mut list = events_cb.try_lock().unwrap();
            list.push((name.to_owned(), data.clone()));
        });

        let server = tokio::spawn(async move {
            let (reader, mut writer) = tokio::io::split(server_io);
            let mut lines = BufReader::new(reader);
            writer
                .write_all(b"{\"event\":\"policy\",\"data\":{\"preLoginEnabled\":true}}\n")
                .await
                .unwrap();
            let mut req = String::new();
            lines.read_line(&mut req).await.unwrap();
            let parsed: Value = serde_json::from_str(req.trim()).unwrap();
            let id = parsed["id"].as_str().unwrap().to_owned();
            assert_eq!(parsed["method"], "host.set_policy");
            assert_eq!(parsed["params"]["preLoginEnabled"], false);
            let resp = json!({ "id": id, "ok": true, "result": { "preLoginEnabled": false } });
            writer
                .write_all(format!("{resp}\n").as_bytes())
                .await
                .unwrap();
        });

        let res = client
            .set_policy(json!({ "preLoginEnabled": false }))
            .await
            .unwrap();
        assert_eq!(res["preLoginEnabled"], false);
        server.await.unwrap();
        tokio::time::sleep(Duration::from_millis(20)).await;
        assert_eq!(events.lock().await.len(), 1);
        assert_eq!(events.lock().await[0].0, "policy");
        client.close().await;
    }

    #[tokio::test]
    async fn control_client_blocking_on_event_does_not_block_rpc_or_close() {
        let (client_io, server_io) = tokio::io::duplex(4096);
        let (started_tx, started_rx) = std::sync::mpsc::channel::<()>();
        let (release_tx, release_rx) = std::sync::mpsc::channel::<()>();
        let release_rx = Arc::new(std::sync::Mutex::new(Some(release_rx)));
        let received = Arc::new(std::sync::Mutex::new(Vec::<String>::new()));
        let received_cb = Arc::clone(&received);
        let client = ControlClient::connect_stream(client_io, move |name, data| {
            let seq = data.get("seq").and_then(Value::as_i64).unwrap_or(0);
            received_cb.lock().unwrap().push(format!("{name}:{seq}"));
            if seq == 1 {
                let _ = started_tx.send(());
                let maybe_rx = release_rx.lock().unwrap().take();
                if let Some(rx) = maybe_rx {
                    let _ = rx.recv_timeout(Duration::from_secs(5));
                }
            }
        });

        let (eof_tx, eof_rx) = oneshot::channel::<()>();
        let server = tokio::spawn(async move {
            let (reader, mut writer) = tokio::io::split(server_io);
            let mut lines = BufReader::new(reader);
            writer
                .write_all(b"{\"event\":\"host.state\",\"data\":{\"seq\":1}}\n")
                .await
                .unwrap();
            writer
                .write_all(b"{\"event\":\"host.state\",\"data\":{\"seq\":2}}\n")
                .await
                .unwrap();
            let mut req = String::new();
            lines.read_line(&mut req).await.unwrap();
            let parsed: Value = serde_json::from_str(req.trim()).unwrap();
            let id = parsed["id"].as_str().unwrap().to_owned();
            let resp = json!({ "id": id, "ok": true, "result": { "ok": true } });
            writer
                .write_all(format!("{resp}\n").as_bytes())
                .await
                .unwrap();
            let mut rest = String::new();
            let _ = lines.read_line(&mut rest).await;
            let _ = eof_tx.send(());
        });

        tokio::task::spawn_blocking(move || started_rx.recv_timeout(Duration::from_secs(2)).unwrap())
            .await
            .unwrap();

        // RPC must resolve promptly even while on_event is still blocked on event #1.
        let res = tokio::time::timeout(
            Duration::from_secs(2),
            client.call("attach", json!({})),
        )
        .await
        .expect("RPC must not block on slow on_event")
        .unwrap();
        assert_eq!(res["ok"], true);

        // close() must tear down the pipe immediately while on_event is still blocked.
        client.close().await;
        tokio::time::timeout(Duration::from_secs(2), eof_rx)
            .await
            .expect("pipe must detach even while on_event is blocked")
            .unwrap();
        server.await.unwrap();

        let _ = release_tx.send(());
        tokio::time::sleep(Duration::from_millis(30)).await;
        assert_eq!(
            *received.lock().unwrap(),
            vec!["host.state:1".to_owned(), "host.state:2".to_owned()]
        );
    }

    #[tokio::test]
    async fn control_client_read_is_cancel_safe_across_concurrent_writes() {
        let (client_io, server_io) = tokio::io::duplex(4096);
        let (event_tx, mut event_rx) = mpsc::unbounded_channel::<(String, Value)>();
        let client = ControlClient::connect_stream(client_io, move |name, data| {
            let _ = event_tx.send((name.to_owned(), data.clone()));
        });

        let server = tokio::spawn(async move {
            let (reader, mut writer) = tokio::io::split(server_io);
            let mut lines = BufReader::new(reader);

            // Send first half of a JSON event line without newline so read_bounded_line_into
            // buffers partial bytes and yields awaiting more data.
            writer.write_all(b"{\"event\":\"host.state\",").await.unwrap();
            writer.flush().await.unwrap();

            // Wait for client's outgoing RPC (this triggers the `outgoing` branch of `select!`,
            // cancelling the in-flight `read_bounded_line_into` future).
            let mut req = String::new();
            lines.read_line(&mut req).await.unwrap();
            let parsed: Value = serde_json::from_str(req.trim()).unwrap();
            let id = parsed["id"].as_str().unwrap().to_owned();

            // Finish the split JSON event line, then send the RPC response.
            writer
                .write_all(b"\"data\":{\"phase\":\"running\"}}\n")
                .await
                .unwrap();
            let resp = json!({ "id": id, "ok": true, "result": { "restarted": true } });
            writer
                .write_all(format!("{resp}\n").as_bytes())
                .await
                .unwrap();
            writer.flush().await.unwrap();
        });

        // Give the reader loop a moment to consume the first half of the split line.
        tokio::time::sleep(Duration::from_millis(20)).await;

        let rpc_res = tokio::time::timeout(
            Duration::from_secs(2),
            client.call("host.restart", json!({})),
        )
        .await
        .expect("RPC must succeed after partial-line select cancellation")
        .unwrap();
        assert_eq!(rpc_res["restarted"], true);

        let (ev_name, ev_data) = tokio::time::timeout(Duration::from_secs(2), event_rx.recv())
            .await
            .expect("split event must not be corrupted or lost")
            .unwrap();
        assert_eq!(ev_name, "host.state");
        assert_eq!(ev_data["phase"], "running");

        client.close().await;
        server.await.unwrap();
    }

    #[tokio::test]
    async fn control_client_auto_reconnects_after_disconnect_and_serves_rpc() {
        let (client_io_1, server_io_1) = tokio::io::duplex(4096);
        let (client_io_2, server_io_2) = tokio::io::duplex(4096);
        let next_stream = Arc::new(std::sync::Mutex::new(Some(client_io_2)));
        let attempts = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let (event_tx, mut event_rx) = mpsc::unbounded_channel::<String>();

        let next_stream_cb = Arc::clone(&next_stream);
        let attempts_cb = Arc::clone(&attempts);
        let client = ControlClient::connect_with_reconnect(
            client_io_1,
            Duration::from_millis(20),
            move || {
                let next_stream = Arc::clone(&next_stream_cb);
                let attempts = Arc::clone(&attempts_cb);
                async move {
                    let n = attempts.fetch_add(1, Ordering::SeqCst);
                    if n == 0 {
                        // Simulate service still restarting on the first probe.
                        return Err("pipe not ready".to_owned());
                    }
                    next_stream
                        .lock()
                        .unwrap()
                        .take()
                        .ok_or_else(|| "no more streams".to_owned())
                }
            },
            move |name, _| {
                let _ = event_tx.send(name.to_owned());
            },
        );

        // Drop server 1 to simulate SideLanternService restart.
        drop(server_io_1);

        // Spawn server 2 to handle post-reconnect snapshot push and RPC.
        let server2 = tokio::spawn(async move {
            let (reader, mut writer) = tokio::io::split(server_io_2);
            let mut lines = BufReader::new(reader);
            writer
                .write_all(b"{\"event\":\"snapshot\",\"data\":{\"policy\":{}}}\n")
                .await
                .unwrap();
            let mut req = String::new();
            lines.read_line(&mut req).await.unwrap();
            let parsed: Value = serde_json::from_str(req.trim()).unwrap();
            let id = parsed["id"].as_str().unwrap().to_owned();
            let resp = json!({ "id": id, "ok": true, "result": { "gamepad": "xone" } });
            writer
                .write_all(format!("{resp}\n").as_bytes())
                .await
                .unwrap();
            writer.flush().await.unwrap();
            let mut eof = String::new();
            let _ = lines.read_line(&mut eof).await;
        });

        let ev1 = tokio::time::timeout(Duration::from_secs(2), event_rx.recv())
            .await
            .expect("must emit client.disconnected")
            .unwrap();
        assert_eq!(ev1, "client.disconnected");

        // Caller invoking RPC while disconnected must wait for reconnect and succeed.
        let res = tokio::time::timeout(
            Duration::from_secs(2),
            client.set_policy(json!({ "gamepad": "xone" })),
        )
        .await
        .expect("RPC must recover across service restart")
        .unwrap();
        assert_eq!(res["gamepad"], "xone");

        let ev2 = tokio::time::timeout(Duration::from_secs(2), event_rx.recv())
            .await
            .expect("must emit client.reconnected")
            .unwrap();
        assert_eq!(ev2, "client.reconnected");

        let ev3 = tokio::time::timeout(Duration::from_secs(2), event_rx.recv())
            .await
            .expect("must receive post-reconnect snapshot")
            .unwrap();
        assert_eq!(ev3, "snapshot");

        assert!(attempts.load(Ordering::SeqCst) >= 2);
        client.close().await;
        server2.await.unwrap();
    }

    #[tokio::test]
    async fn control_client_close_aborts_reconnect_and_fails_waiting_rpc() {
        let (client_io_1, server_io_1) = tokio::io::duplex(4096);
        let (disc_tx, disc_rx) = oneshot::channel::<()>();
        let disc_tx = Arc::new(std::sync::Mutex::new(Some(disc_tx)));
        let client = ControlClient::connect_with_reconnect(
            client_io_1,
            Duration::from_millis(50),
            || async { Err::<tokio::io::DuplexStream, String>("service stopped".to_owned()) },
            move |name, _| {
                if name == "client.disconnected" {
                    let maybe_tx = disc_tx.lock().unwrap().take();
                    if let Some(tx) = maybe_tx {
                        let _ = tx.send(());
                    }
                }
            },
        );

        drop(server_io_1);
        tokio::time::timeout(Duration::from_secs(2), disc_rx)
            .await
            .expect("disconnect event")
            .unwrap();

        let client_for_call = client.clone();
        let rpc = tokio::spawn(async move { client_for_call.call("attach", json!({})).await });
        tokio::time::sleep(Duration::from_millis(30)).await;
        client.close().await;

        let err = tokio::time::timeout(Duration::from_secs(1), rpc)
            .await
            .expect("waiting RPC must unblock immediately on close()")
            .unwrap()
            .unwrap_err();
        assert!(err.contains("not connected"), "unexpected err: {err}");
    }
}
