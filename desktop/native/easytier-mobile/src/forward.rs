use std::collections::HashMap;
use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::time::{Duration, Instant};

use anyhow::{Context, Result, anyhow, bail};
use easytier::instance::factory::NativeCoreInstance;
use easytier_core::gateway::{DataPlaneErrorKind, DataPlaneUdpSocket};
use serde::{Deserialize, Serialize};
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::{TcpListener, UdpSocket};
use tokio::sync::{Mutex, watch};
use tokio::task::JoinSet;
use tokio_util::sync::CancellationToken;

use crate::protocol::{DEFAULT_BASE_PORT, DISCOVERY_PORT, allowed_ports};
use crate::udp_buf::tune_local_udp_socket;

const UDP_BUFFER_SIZE: usize = 65536;
const DEFAULT_UDP_IDLE_TIMEOUT: Duration = Duration::from_secs(120);
const OUTBOUND_DIAL_TIMEOUT: Duration = Duration::from_secs(10);
const DEFAULT_PROBE_TIMEOUT: Duration = Duration::from_secs(3);
const MIN_PROBE_TIMEOUT: Duration = Duration::from_millis(200);
const MAX_PROBE_TIMEOUT: Duration = Duration::from_secs(30);
const DEFAULT_DISCOVERY_TIMEOUT: Duration = Duration::from_millis(1500);
const MAX_UNIQUE_ID_LENGTH: usize = 128;
const MAX_CONSECUTIVE_LISTENER_ERRORS: u32 = 8;
const TRANSIENT_ERROR_BACKOFF: Duration = Duration::from_millis(50);
const DIAL_ERROR_LOG_INTERVAL: Duration = Duration::from_secs(2);

/// Classification of local loopback socket errors (`accept` / `recv_from`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SocketLoopErrorAction {
    /// Interrupt or temporary backpressure; loop may continue safely (with bounded backoff).
    RetryTransient,
    /// Fatal or OS-revoked socket (e.g. iOS TN2277 background reclamation); exit loop immediately.
    Fatal,
}

/// Classifies a local TCP `accept()` or UDP `recv_from()` error as transient vs fatal/revoked.
///
/// On iOS/macOS, background suspension can revoke listening sockets with `EBADF`, `EINVAL`,
/// `ECONNABORTED`, `ENOTSOCK`, `ENOTCONN`, or `ESHUTDOWN`. Those MUST break out of the loop so
/// `alive` flips to `false` and callers rebind fresh sockets instead of spinning forever.
pub fn classify_listener_error(err: &std::io::Error) -> SocketLoopErrorAction {
    use std::io::ErrorKind;

    match err.kind() {
        ErrorKind::Interrupted | ErrorKind::WouldBlock => {
            return SocketLoopErrorAction::RetryTransient;
        }
        ErrorKind::ConnectionAborted
        | ErrorKind::BrokenPipe
        | ErrorKind::NotConnected
        | ErrorKind::InvalidInput
        | ErrorKind::PermissionDenied
        | ErrorKind::UnexpectedEof => {
            return SocketLoopErrorAction::Fatal;
        }
        _ => {}
    }

    if let Some(code) = err.raw_os_error() {
        if is_fatal_listener_errno(code) {
            return SocketLoopErrorAction::Fatal;
        }
        if is_transient_listener_errno(code) {
            return SocketLoopErrorAction::RetryTransient;
        }
    }

    // Unknown error kinds are treated as transient up to MAX_CONSECUTIVE_LISTENER_ERRORS.
    SocketLoopErrorAction::RetryTransient
}

fn is_transient_listener_errno(code: i32) -> bool {
    #[cfg(any(target_os = "macos", target_os = "ios", target_os = "tvos"))]
    {
        // EINTR=4, ENOMEM=12, ENFILE=23, EMFILE=24, EAGAIN/EWOULDBLOCK=35, ENOBUFS=55
        matches!(code, 4 | 12 | 23 | 24 | 35 | 55)
    }
    #[cfg(any(target_os = "linux", target_os = "android"))]
    {
        // EINTR=4, EAGAIN/EWOULDBLOCK=11, ENOMEM=12, ENFILE=23, EMFILE=24, ENOBUFS=105
        matches!(code, 4 | 11 | 12 | 23 | 24 | 105)
    }
    #[cfg(not(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "tvos",
        target_os = "linux",
        target_os = "android"
    )))]
    {
        let _ = code;
        false
    }
}

fn is_fatal_listener_errno(code: i32) -> bool {
    #[cfg(any(target_os = "macos", target_os = "ios", target_os = "tvos"))]
    {
        // EBADF=9, EINVAL=22, ENOTSOCK=38, ECONNABORTED=53, ENOTCONN=57, ESHUTDOWN=58
        matches!(code, 9 | 22 | 38 | 53 | 57 | 58)
    }
    #[cfg(any(target_os = "linux", target_os = "android"))]
    {
        // EBADF=9, EINVAL=22, ENOTSOCK=88, ECONNABORTED=103, ENOTCONN=107, ESHUTDOWN=108
        matches!(code, 9 | 22 | 88 | 103 | 107 | 108)
    }
    #[cfg(not(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "tvos",
        target_os = "linux",
        target_os = "android"
    )))]
    {
        matches!(code, 9 | 22)
    }
}

struct AliveGuard(Arc<AtomicBool>);

impl Drop for AliveGuard {
    fn drop(&mut self) {
        self.0.store(false, Ordering::Release);
    }
}

fn should_log_rate_limited(last_log: &std::sync::Mutex<Option<Instant>>, interval: Duration) -> bool {
    let now = Instant::now();
    let mut guard = last_log.lock().unwrap_or_else(|e| e.into_inner());
    let due = guard.is_none_or(|prev| now.saturating_duration_since(prev) >= interval);
    if due {
        *guard = Some(now);
    }
    due
}

#[derive(Debug, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct HostDiscoveryInfo {
    base_port: u16,
    version: u8,
    #[serde(rename = "uniqueId", default, skip_serializing_if = "Option::is_none")]
    unique_id: Option<String>,
}

/// Metadata advertised by a SideLantern host on virtual discovery port `47980`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PeerDiscoveryResult {
    pub base_port: u16,
    pub unique_id: Option<String>,
}

fn sanitize_unique_id(raw: &str) -> Option<String> {
    let trimmed = raw.trim();
    if trimmed.is_empty() || trimmed.len() > MAX_UNIQUE_ID_LENGTH {
        return None;
    }
    if trimmed.bytes().any(|b| b < 0x20 || b == 0x7f) {
        return None;
    }
    Some(trimmed.to_string())
}

#[derive(Debug, Clone)]
pub enum DiscoveryError {
    ActiveRefusal(String),
    Transient(String),
}

impl std::fmt::Display for DiscoveryError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::ActiveRefusal(msg) | Self::Transient(msg) => f.write_str(msg),
        }
    }
}

impl std::error::Error for DiscoveryError {}

impl DiscoveryError {
    pub fn is_active_refusal(&self) -> bool {
        matches!(self, Self::ActiveRefusal(_))
    }
}

/// Client-only fixed-port loopback proxy matching `tsnet-mobile`'s exact 6-port contract:
/// binds `127.0.0.1` on `basePort-5`, `basePort`, `basePort+21` (TCP) and
/// `basePort+9`, `basePort+10`, `basePort+11` (UDP). Management port (`basePort+1`) is never bound.
///
/// Because mobile clients do not host Sunshine locally, the 6 loopback ports match the remote host
/// ports 1:1 and NO RTSP `server_port=` rewriting is required.
pub struct MobileLoopbackProxy {
    inner: Mutex<MobileLoopbackProxyInner>,
}

struct MobileLoopbackProxyInner {
    bound_key: Option<(usize, Ipv4Addr, u16)>,
    target: Option<(Ipv4Addr, u16)>,
    cancel: Option<CancellationToken>,
    udp_reset_tx: Option<watch::Sender<u64>>,
    tasks: JoinSet<()>,
    alive_flags: Vec<Arc<AtomicBool>>,
}

impl Default for MobileLoopbackProxy {
    fn default() -> Self {
        Self::new()
    }
}

impl MobileLoopbackProxy {
    pub fn new() -> Self {
        Self {
            inner: Mutex::new(MobileLoopbackProxyInner {
                bound_key: None,
                target: None,
                cancel: None,
                udp_reset_tx: None,
                tasks: JoinSet::new(),
                alive_flags: Vec::new(),
            }),
        }
    }

    /// Binds all 6 fixed `127.0.0.1` GameStream ports forwarding to `target_ip` over `instance`'s
    /// userspace `smoltcp` DataPlane. Idempotent when `(instance, target_ip, base_port)` is already
    /// active and healthy (resets stale UDP sessions while keeping listeners open).
    pub async fn select_target(
        &self,
        instance: Arc<NativeCoreInstance>,
        target_ip: Ipv4Addr,
        base_port: u16,
    ) -> Result<()> {
        self.select_target_with_options(instance, target_ip, base_port, false)
            .await
    }

    /// Same as [`Self::select_target`], optionally forcing a full teardown and rebind of all 6
    /// local loopback listeners even if `alive_flags` still report `true` (e.g. after iOS silent
    /// background socket reclamation per Apple TN2277).
    pub async fn select_target_with_options(
        &self,
        instance: Arc<NativeCoreInstance>,
        target_ip: Ipv4Addr,
        base_port: u16,
        force_rebind: bool,
    ) -> Result<()> {
        if target_ip.is_unspecified() {
            bail!("invalid target IP address {target_ip}");
        }
        let effective_base = if base_port == 0 {
            DEFAULT_BASE_PORT
        } else {
            base_port
        };
        let spec = allowed_ports(effective_base)?;
        let key = (Arc::as_ptr(&instance) as usize, target_ip, effective_base);

        let mut guard = self.inner.lock().await;
        if !force_rebind
            && guard.bound_key == Some(key)
            && guard.alive_flags.len() == 6
            && guard.alive_flags.iter().all(|f| f.load(Ordering::Acquire))
        {
            // Keep listeners bound and clear stale UDP sessions for fresh stream launches.
            if let Some(tx) = guard.udp_reset_tx.as_ref() {
                tx.send_modify(|epoch| *epoch = epoch.wrapping_add(1));
            }
            return Ok(());
        }

        Self::bind_and_spawn_locked(&mut guard, instance, target_ip, effective_base, spec).await
    }

    /// Unconditionally tears down and rebinds all 6 loopback listeners for the currently selected
    /// target (even if `alive_flags` are still `true` or already `false`). Does not restart the
    /// EasyTier instance or disturb active mesh/P2P tunnels.
    ///
    /// Returns `Ok(true)` if an active target was rebound, or `Ok(false)` if no target is set.
    pub async fn rebind_active_target(&self, instance: Arc<NativeCoreInstance>) -> Result<bool> {
        let mut guard = self.inner.lock().await;
        let Some((target_ip, effective_base)) = guard.target else {
            return Ok(false);
        };
        let spec = allowed_ports(effective_base)?;
        if let Err(err) =
            Self::bind_and_spawn_locked(&mut guard, instance, target_ip, effective_base, spec).await
        {
            // Keep target so a subsequent rebind_active_target retries instead of returning
            // Ok(false) (idle), while bound_key and alive_flags stay cleared so is_active() and
            // active_target() continue to report false / None until binding succeeds.
            guard.target = Some((target_ip, effective_base));
            return Err(err);
        }
        Ok(true)
    }

    async fn bind_and_spawn_locked(
        guard: &mut MobileLoopbackProxyInner,
        instance: Arc<NativeCoreInstance>,
        target_ip: Ipv4Addr,
        effective_base: u16,
        spec: crate::protocol::PortSpec,
    ) -> Result<()> {
        let key = (Arc::as_ptr(&instance) as usize, target_ip, effective_base);
        Self::stop_locked(guard).await;

        // Bind all 3 UDP sockets and 3 TCP listeners on exact fixed ports before spawning tasks
        // so any port collision fails cleanly without leaking partial sockets.
        let mut udp_sockets = Vec::with_capacity(3);
        for port in spec.udp {
            let local_sock = UdpSocket::bind((Ipv4Addr::LOCALHOST, port))
                .await
                .with_context(|| format!("bind 127.0.0.1:{port}/udp"))?;
            let _ = tune_local_udp_socket(&local_sock);
            udp_sockets.push((local_sock, port));
        }

        let mut tcp_listeners = Vec::with_capacity(3);
        for port in spec.tcp {
            let listener = TcpListener::bind((Ipv4Addr::LOCALHOST, port))
                .await
                .with_context(|| format!("bind 127.0.0.1:{port}/tcp"))?;
            tcp_listeners.push((listener, port));
        }

        let cancel = CancellationToken::new();
        let drop_guard = cancel.clone().drop_guard();
        let (udp_reset_tx, udp_reset_rx) = watch::channel(0u64);
        let mut tasks = JoinSet::new();
        let mut alive_flags = Vec::with_capacity(6);

        for (local_sock, port) in udp_sockets {
            let alive = Arc::new(AtomicBool::new(true));
            alive_flags.push(alive.clone());
            let task_cancel = cancel.child_token();
            tasks.spawn(run_mobile_udp_forwarder(
                Arc::new(local_sock),
                instance.clone(),
                SocketAddr::new(IpAddr::V4(target_ip), port),
                DEFAULT_UDP_IDLE_TIMEOUT,
                udp_reset_rx.clone(),
                task_cancel,
                alive,
            ));
        }

        for (listener, port) in tcp_listeners {
            let alive = Arc::new(AtomicBool::new(true));
            alive_flags.push(alive.clone());
            let task_cancel = cancel.child_token();
            tasks.spawn(run_mobile_tcp_forwarder(
                listener,
                instance.clone(),
                SocketAddr::new(IpAddr::V4(target_ip), port),
                task_cancel,
                alive,
            ));
        }

        guard.bound_key = Some(key);
        guard.target = Some((target_ip, effective_base));
        guard.cancel = Some(cancel);
        guard.udp_reset_tx = Some(udp_reset_tx);
        guard.tasks = tasks;
        guard.alive_flags = alive_flags;
        drop_guard.disarm();
        Ok(())
    }

    pub async fn active_target(&self) -> Option<(Ipv4Addr, u16)> {
        let guard = self.inner.lock().await;
        if guard.alive_flags.len() == 6
            && guard.alive_flags.iter().all(|f| f.load(Ordering::Acquire))
        {
            guard.target
        } else {
            None
        }
    }

    pub async fn is_active(&self) -> bool {
        self.active_target().await.is_some()
    }

    pub async fn clear(&self) {
        let mut guard = self.inner.lock().await;
        Self::stop_locked(&mut guard).await;
    }

    pub async fn clear_if_instance(&self, instance: &Arc<NativeCoreInstance>) {
        let mut guard = self.inner.lock().await;
        if guard
            .bound_key
            .is_some_and(|(ptr, _, _)| ptr == Arc::as_ptr(instance) as usize)
        {
            Self::stop_locked(&mut guard).await;
        }
    }

    async fn stop_locked(guard: &mut MobileLoopbackProxyInner) {
        if let Some(cancel) = guard.cancel.take() {
            cancel.cancel();
        }
        guard.udp_reset_tx = None;
        while guard.tasks.join_next().await.is_some() {}
        guard.alive_flags.clear();
        guard.bound_key = None;
        guard.target = None;
    }
}

async fn run_mobile_tcp_forwarder(
    listener: TcpListener,
    instance: Arc<NativeCoreInstance>,
    target_addr: SocketAddr,
    cancel: CancellationToken,
    alive: Arc<AtomicBool>,
) {
    let _alive_guard = AliveGuard(alive.clone());
    let last_dial_err_log = Arc::new(std::sync::Mutex::new(None::<Instant>));
    let mut conns = JoinSet::new();
    let mut consecutive_errors = 0u32;
    loop {
        let accepted = tokio::select! {
            biased;
            _ = cancel.cancelled() => break,
            _ = conns.join_next(), if !conns.is_empty() => continue,
            res = listener.accept() => res,
        };
        let (mut src, _) = match accepted {
            Ok(pair) => {
                consecutive_errors = 0;
                pair
            }
            Err(err) => {
                if cancel.is_cancelled() {
                    break;
                }
                let action = classify_listener_error(&err);
                let count_toward_limit = !matches!(
                    err.kind(),
                    std::io::ErrorKind::Interrupted | std::io::ErrorKind::WouldBlock
                );
                if count_toward_limit {
                    consecutive_errors = consecutive_errors.saturating_add(1);
                }
                if action == SocketLoopErrorAction::Fatal
                    || consecutive_errors > MAX_CONSECUTIVE_LISTENER_ERRORS
                {
                    eprintln!(
                        "[easytier-mobile] tcp loopback listener for {target_addr} hit fatal accept error ({err}, raw_os_error={:?}, consecutive={consecutive_errors}); exiting forwarder for rebind",
                        err.raw_os_error()
                    );
                    break;
                }
                eprintln!(
                    "[easytier-mobile] tcp loopback listener for {target_addr} transient accept error ({err}, consecutive={consecutive_errors}); backing off"
                );
                tokio::select! {
                    biased;
                    _ = cancel.cancelled() => break,
                    _ = tokio::time::sleep(TRANSIENT_ERROR_BACKOFF) => continue,
                }
            }
        };
        while conns.try_join_next().is_some() {}
        let _ = src.set_nodelay(true);
        let inst = instance.clone();
        let conn_cancel = cancel.child_token();
        let err_log = last_dial_err_log.clone();
        conns.spawn(async move {
            let dst_res = tokio::select! {
                biased;
                _ = conn_cancel.cancelled() => return,
                res = inst.data_plane_tcp_connect(target_addr, OUTBOUND_DIAL_TIMEOUT) => res,
            };
            let mut dst = match dst_res {
                Ok(stream) => stream,
                Err(err) => {
                    if should_log_rate_limited(&err_log, DIAL_ERROR_LOG_INTERVAL) {
                        eprintln!(
                            "[easytier-mobile] data_plane_tcp_connect({target_addr}) failed: kind={:?} err={err}",
                            err.kind()
                        );
                    }
                    return;
                }
            };
            tokio::select! {
                biased;
                _ = conn_cancel.cancelled() => {}
                _ = tokio::io::copy_bidirectional(&mut src, &mut dst) => {}
            }
        });
    }
    alive.store(false, Ordering::Release);
    cancel.cancel();
    while conns.join_next().await.is_some() {}
}

struct MobileUdpSession {
    dp_sock: Arc<DataPlaneUdpSocket>,
    /// Serializes `send_to` on this `smoltcp` DataPlaneUdpSocket because `tokio_smoltcp::UdpSocket`
    /// retains only a single send waker per socket.
    dp_send_lock: Mutex<()>,
    last_active_ms: AtomicU64,
    cancel: CancellationToken,
}

async fn run_mobile_udp_forwarder(
    local_sock: Arc<UdpSocket>,
    instance: Arc<NativeCoreInstance>,
    target_addr: SocketAddr,
    idle_timeout: Duration,
    mut reset_rx: watch::Receiver<u64>,
    cancel: CancellationToken,
    alive: Arc<AtomicBool>,
) {
    let _alive_guard = AliveGuard(alive.clone());
    let last_bind_err_log = std::sync::Mutex::new(None::<Instant>);
    let epoch = Instant::now();
    let sessions: Arc<Mutex<HashMap<SocketAddr, Arc<MobileUdpSession>>>> =
        Arc::new(Mutex::new(HashMap::new()));
    let mut session_tasks = JoinSet::new();

    let reaper_sessions = sessions.clone();
    let reaper_cancel = cancel.child_token();
    let _reaper_guard = reaper_cancel.clone().drop_guard();
    let reaper_handle = tokio::spawn(async move {
        let interval_dur = (idle_timeout / 2).max(Duration::from_millis(25));
        let mut ticker = tokio::time::interval(interval_dur);
        ticker.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);
        loop {
            tokio::select! {
                biased;
                _ = reaper_cancel.cancelled() => break,
                _ = ticker.tick() => {
                    let now_ms = epoch.elapsed().as_millis() as u64;
                    let timeout_ms = idle_timeout.as_millis() as u64;
                    let mut guard = reaper_sessions.lock().await;
                    guard.retain(|_, sess| {
                        let last = sess.last_active_ms.load(Ordering::Relaxed);
                        if now_ms.saturating_sub(last) > timeout_ms {
                            sess.cancel.cancel();
                            false
                        } else {
                            true
                        }
                    });
                }
            }
        }
    });

    let mut buf = vec![0u8; UDP_BUFFER_SIZE];
    let mut consecutive_errors = 0u32;
    loop {
        let recv_res = tokio::select! {
            biased;
            _ = cancel.cancelled() => break,
            changed = reset_rx.changed() => {
                if changed.is_ok() {
                    let mut guard = sessions.lock().await;
                    for (_, sess) in guard.drain() {
                        sess.cancel.cancel();
                    }
                }
                continue;
            }
            _ = session_tasks.join_next(), if !session_tasks.is_empty() => continue,
            res = local_sock.recv_from(&mut buf) => res,
        };
        let (n, client_addr) = match recv_res {
            Ok(pair) => {
                consecutive_errors = 0;
                pair
            }
            Err(err) => {
                if cancel.is_cancelled() {
                    break;
                }
                let action = classify_listener_error(&err);
                let count_toward_limit = !matches!(
                    err.kind(),
                    std::io::ErrorKind::Interrupted | std::io::ErrorKind::WouldBlock
                );
                if count_toward_limit {
                    consecutive_errors = consecutive_errors.saturating_add(1);
                }
                if action == SocketLoopErrorAction::Fatal
                    || consecutive_errors > MAX_CONSECUTIVE_LISTENER_ERRORS
                {
                    eprintln!(
                        "[easytier-mobile] udp loopback forwarder for {target_addr} hit fatal recv_from error ({err}, raw_os_error={:?}, consecutive={consecutive_errors}); exiting forwarder for rebind",
                        err.raw_os_error()
                    );
                    break;
                }
                tokio::select! {
                    biased;
                    _ = cancel.cancelled() => break,
                    _ = tokio::time::sleep(TRANSIENT_ERROR_BACKOFF) => continue,
                }
            }
        };
        if n == 0 {
            continue;
        }
        let now_ms = epoch.elapsed().as_millis() as u64;
        let existing = sessions.lock().await.get(&client_addr).cloned();
        let sess = match existing {
            Some(s) => s,
            None => {
                let dp_res = tokio::select! {
                    biased;
                    _ = cancel.cancelled() => break,
                    res = instance.data_plane_udp_bind(0, OUTBOUND_DIAL_TIMEOUT) => res,
                };
                let dp_sock = match dp_res {
                    Ok(sock) => Arc::new(sock),
                    Err(err) => {
                        if should_log_rate_limited(&last_bind_err_log, DIAL_ERROR_LOG_INTERVAL) {
                            eprintln!(
                                "[easytier-mobile] data_plane_udp_bind(0) for {target_addr} failed: kind={:?} err={err}",
                                err.kind()
                            );
                        }
                        continue;
                    }
                };
                let mut guard = sessions.lock().await;
                if let Some(race) = guard.get(&client_addr) {
                    race.clone()
                } else {
                    let sess_cancel = cancel.child_token();
                    let sess = Arc::new(MobileUdpSession {
                        dp_sock: dp_sock.clone(),
                        dp_send_lock: Mutex::new(()),
                        last_active_ms: AtomicU64::new(now_ms),
                        cancel: sess_cancel.clone(),
                    });
                    guard.insert(client_addr, sess.clone());

                    while session_tasks.try_join_next().is_some() {}
                    let reply_local = local_sock.clone();
                    let reply_sessions = sessions.clone();
                    let reply_sess = sess.clone();
                    session_tasks.spawn(async move {
                        let mut rbuf = vec![0u8; UDP_BUFFER_SIZE];
                        loop {
                            let r = tokio::select! {
                                biased;
                                _ = sess_cancel.cancelled() => break,
                                res = dp_sock.recv_from(&mut rbuf) => res,
                            };
                            let Ok((rn, _src_addr)) = r else {
                                break;
                            };
                            if rn > 0 {
                                reply_sess
                                    .last_active_ms
                                    .store(epoch.elapsed().as_millis() as u64, Ordering::Relaxed);
                                tokio::select! {
                                    biased;
                                    _ = sess_cancel.cancelled() => break,
                                    _ = reply_local.send_to(&rbuf[..rn], client_addr) => {}
                                }
                            }
                        }
                        let mut g = reply_sessions.lock().await;
                        if let Some(cur) = g.get(&client_addr)
                            && Arc::ptr_eq(cur, &reply_sess)
                        {
                            g.remove(&client_addr);
                        }
                    });
                    sess
                }
            }
        };
        sess.last_active_ms.store(now_ms, Ordering::Relaxed);
        let send_guard = tokio::select! {
            biased;
            _ = cancel.cancelled() => break,
            g = sess.dp_send_lock.lock() => g,
        };
        tokio::select! {
            biased;
            _ = cancel.cancelled() => {
                drop(send_guard);
                break;
            }
            _ = sess.dp_sock.send_to(&buf[..n], target_addr) => {}
        }
        drop(send_guard);
    }

    alive.store(false, Ordering::Release);
    cancel.cancel();
    let _ = reaper_handle.await;
    while session_tasks.join_next().await.is_some() {}
}

/// Non-disruptive TCP reachability probe to `target_ip:base_port` over EasyTier DataPlane.
/// Does NOT disturb any active `MobileLoopbackProxy` target.
pub async fn probe_host_tcp(
    instance: &NativeCoreInstance,
    target_ip: Ipv4Addr,
    base_port: u16,
    timeout: Duration,
) -> Result<()> {
    if target_ip.is_unspecified() {
        bail!("invalid target IP address {target_ip}");
    }
    let effective_base = if base_port == 0 {
        DEFAULT_BASE_PORT
    } else {
        base_port
    };
    allowed_ports(effective_base)?;

    let effective_timeout = if timeout.is_zero() {
        DEFAULT_PROBE_TIMEOUT
    } else {
        timeout.clamp(MIN_PROBE_TIMEOUT, MAX_PROBE_TIMEOUT)
    };

    let dst = SocketAddr::new(IpAddr::V4(target_ip), effective_base);
    let stream = instance
        .data_plane_tcp_connect(dst, effective_timeout)
        .await
        .map_err(|e| anyhow!("probe tcp {dst}: {e}"))?;
    drop(stream);
    Ok(())
}

pub fn parse_discovery_response(
    raw: &[u8],
) -> std::result::Result<PeerDiscoveryResult, DiscoveryError> {
    let body = if let Some(idx) = raw.windows(4).position(|w| w == b"\r\n\r\n") {
        &raw[idx + 4..]
    } else if let Some(idx) = raw.windows(2).position(|w| w == b"\n\n") {
        &raw[idx + 2..]
    } else {
        raw
    };

    let trimmed = std::str::from_utf8(body)
        .map_err(|e| DiscoveryError::ActiveRefusal(format!("invalid discovery utf8: {e}")))?
        .trim();
    let info: HostDiscoveryInfo = serde_json::from_str(trimmed)
        .map_err(|e| DiscoveryError::ActiveRefusal(format!("invalid discovery json: {e}")))?;
    allowed_ports(info.base_port)
        .map_err(|e| DiscoveryError::ActiveRefusal(format!("invalid discovery basePort: {e}")))?;
    Ok(PeerDiscoveryResult {
        base_port: info.base_port,
        unique_id: info.unique_id.as_deref().and_then(sanitize_unique_id),
    })
}

/// Queries a SideLantern EasyTier peer's virtual discovery port (`47980`) to learn its
/// configured GameStream `basePort` and optional Sunshine `uniqueId`.
/// Backward-compatible with older hosts that omit `uniqueId`.
pub async fn query_peer_discovery(
    instance: &NativeCoreInstance,
    target_ip: Ipv4Addr,
    timeout: Duration,
) -> std::result::Result<PeerDiscoveryResult, DiscoveryError> {
    if target_ip.is_unspecified() {
        return Err(DiscoveryError::Transient(format!(
            "invalid target IP address {target_ip}"
        )));
    }
    let effective_timeout = if timeout.is_zero() {
        DEFAULT_DISCOVERY_TIMEOUT
    } else {
        timeout
    };
    let deadline = Instant::now() + effective_timeout;
    let dst = SocketAddr::new(IpAddr::V4(target_ip), DISCOVERY_PORT);

    let mut stream = instance
        .data_plane_tcp_connect(dst, effective_timeout)
        .await
        .map_err(|err| match err.kind() {
            DataPlaneErrorKind::ConnectionRefused => DiscoveryError::ActiveRefusal(err.to_string()),
            _ => DiscoveryError::Transient(err.to_string()),
        })?;

    let remaining = deadline.saturating_duration_since(Instant::now());
    if remaining.is_zero() {
        return Err(DiscoveryError::Transient("discovery timeout".to_string()));
    }

    let io_res = tokio::time::timeout(remaining, async {
        stream
            .write_all(b"GET /info HTTP/1.0\r\nHost: sidelantern\r\nConnection: close\r\n\r\n")
            .await?;
        stream.flush().await?;
        let mut raw = Vec::with_capacity(512);
        let mut limited = stream.take(4096);
        limited.read_to_end(&mut raw).await?;
        Ok::<Vec<u8>, std::io::Error>(raw)
    })
    .await
    .map_err(|_| DiscoveryError::Transient("discovery read timeout".to_string()))?
    .map_err(|e| DiscoveryError::Transient(e.to_string()))?;

    parse_discovery_response(&io_res)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parse_discovery_response_supports_unique_id_and_legacy_json() {
        let modern = b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n{\"basePort\":48989,\"version\":1,\"uniqueId\":\"  UID-001  \"}\n";
        let res = parse_discovery_response(modern).expect("modern response should parse");
        assert_eq!(
            res,
            PeerDiscoveryResult {
                base_port: 48989,
                unique_id: Some("UID-001".to_string()),
            }
        );

        let legacy = b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n{\"basePort\":47989,\"version\":1}\n";
        let res_legacy = parse_discovery_response(legacy).expect("legacy response should parse");
        assert_eq!(
            res_legacy,
            PeerDiscoveryResult {
                base_port: 47989,
                unique_id: None,
            }
        );

        let invalid_port = b"HTTP/1.1 200 OK\r\n\r\n{\"basePort\":80,\"version\":1}\n";
        assert!(
            parse_discovery_response(invalid_port)
                .unwrap_err()
                .is_active_refusal()
        );

        let control_uid = b"HTTP/1.1 200 OK\r\n\r\n{\"basePort\":47989,\"version\":1,\"uniqueId\":\"abc\\ndef\"}\n";
        let res_ctrl = parse_discovery_response(control_uid).unwrap();
        assert_eq!(res_ctrl.unique_id, None);
    }

    #[test]
    fn classify_listener_error_distinguishes_transient_and_fatal_os_errors() {
        assert_eq!(
            classify_listener_error(&std::io::Error::new(
                std::io::ErrorKind::Interrupted,
                "interrupted"
            )),
            SocketLoopErrorAction::RetryTransient
        );
        assert_eq!(
            classify_listener_error(&std::io::Error::new(
                std::io::ErrorKind::WouldBlock,
                "would block"
            )),
            SocketLoopErrorAction::RetryTransient
        );
        assert_eq!(
            classify_listener_error(&std::io::Error::new(
                std::io::ErrorKind::ConnectionAborted,
                "aborted"
            )),
            SocketLoopErrorAction::Fatal
        );
        assert_eq!(
            classify_listener_error(&std::io::Error::new(
                std::io::ErrorKind::InvalidInput,
                "invalid"
            )),
            SocketLoopErrorAction::Fatal
        );
        assert_eq!(
            classify_listener_error(&std::io::Error::new(
                std::io::ErrorKind::NotConnected,
                "not connected"
            )),
            SocketLoopErrorAction::Fatal
        );
        assert_eq!(
            classify_listener_error(&std::io::Error::from_raw_os_error(9)),
            SocketLoopErrorAction::Fatal
        );
        assert_eq!(
            classify_listener_error(&std::io::Error::from_raw_os_error(22)),
            SocketLoopErrorAction::Fatal
        );
        assert_eq!(
            classify_listener_error(&std::io::Error::from_raw_os_error(24)),
            SocketLoopErrorAction::RetryTransient
        );

        #[cfg(any(target_os = "macos", target_os = "ios", target_os = "tvos"))]
        {
            for fatal in [38, 53, 57, 58] {
                assert_eq!(
                    classify_listener_error(&std::io::Error::from_raw_os_error(fatal)),
                    SocketLoopErrorAction::Fatal,
                    "expected darwin errno {fatal} to be fatal"
                );
            }
            for transient in [4, 12, 23, 24, 35, 55] {
                assert_eq!(
                    classify_listener_error(&std::io::Error::from_raw_os_error(transient)),
                    SocketLoopErrorAction::RetryTransient,
                    "expected darwin errno {transient} to be transient"
                );
            }
        }
        #[cfg(any(target_os = "linux", target_os = "android"))]
        {
            for fatal in [88, 103, 107, 108] {
                assert_eq!(
                    classify_listener_error(&std::io::Error::from_raw_os_error(fatal)),
                    SocketLoopErrorAction::Fatal,
                    "expected linux errno {fatal} to be fatal"
                );
            }
            for transient in [4, 11, 12, 23, 24, 105] {
                assert_eq!(
                    classify_listener_error(&std::io::Error::from_raw_os_error(transient)),
                    SocketLoopErrorAction::RetryTransient,
                    "expected linux errno {transient} to be transient"
                );
            }
        }
    }

    #[test]
    fn alive_guard_flips_flag_false_on_drop() {
        let alive = Arc::new(AtomicBool::new(true));
        {
            let _guard = AliveGuard(alive.clone());
            assert!(alive.load(Ordering::Acquire));
        }
        assert!(!alive.load(Ordering::Acquire));
    }

    fn find_free_base_port(start: u16) -> u16 {
        (start..=65514)
            .find(|&p| {
                let Ok(spec) = allowed_ports(p) else {
                    return false;
                };
                let udp_ok: Vec<_> = spec
                    .udp
                    .iter()
                    .filter_map(|&u| std::net::UdpSocket::bind((Ipv4Addr::LOCALHOST, u)).ok())
                    .collect();
                let tcp_ok: Vec<_> = spec
                    .tcp
                    .iter()
                    .filter_map(|&t| std::net::TcpListener::bind((Ipv4Addr::LOCALHOST, t)).ok())
                    .collect();
                udp_ok.len() == 3 && tcp_ok.len() == 3
            })
            .expect("find free 6-port GameStream base_port")
    }

    static LOOPBACK_TEST_LOCK: std::sync::OnceLock<Mutex<()>> = std::sync::OnceLock::new();

    #[tokio::test]
    async fn select_target_rebinds_when_alive_flag_is_false_and_rebind_active_target_works() {
        let _test_guard = LOOPBACK_TEST_LOCK
            .get_or_init(|| Mutex::new(()))
            .lock()
            .await;
        let listener = TcpListener::bind((Ipv4Addr::LOCALHOST, 0)).await.unwrap();
        let port = listener.local_addr().unwrap().port();
        let raw_addr = format!("127.0.0.1:{port}");
        drop(listener);
        assert!(TcpListener::bind(&raw_addr).await.is_ok());

        let base_port = find_free_base_port(1029);

        let cfg = crate::engine::build_mobile_easytier_config(
            "sl-rebind-test",
            "secret123456",
            "rebind-test-mobile",
            &["tcp://127.0.0.1:1".parse().unwrap()],
            None,
            "",
        )
        .unwrap();
        let inst = easytier::instance::factory::create_native_instance(cfg).unwrap();

        let proxy = MobileLoopbackProxy::new();
        assert!(!proxy.rebind_active_target(inst.clone()).await.unwrap());

        let target = Ipv4Addr::new(10, 126, 126, 1);
        proxy
            .select_target(inst.clone(), target, base_port)
            .await
            .unwrap();
        assert!(proxy.is_active().await);

        // Simulate one listener exiting with a fatal socket error: select_target MUST rebind
        // instead of hitting the idempotent fast-path.
        {
            let guard = proxy.inner.lock().await;
            guard.alive_flags[0].store(false, Ordering::Release);
        }
        assert!(!proxy.is_active().await);
        proxy
            .select_target(inst.clone(), target, base_port)
            .await
            .unwrap();
        assert!(proxy.is_active().await);

        // Simulate silent iOS TN2277 revocation where all 6 alive_flags remain true:
        // explicit rebind_active_target MUST tear down and bind fresh sockets cleanly.
        let old_cancel = proxy.inner.lock().await.cancel.clone().unwrap();
        assert!(proxy.rebind_active_target(inst.clone()).await.unwrap());
        assert!(old_cancel.is_cancelled());
        assert!(proxy.is_active().await);

        proxy.clear().await;
        assert!(!proxy.is_active().await);
    }

    #[tokio::test]
    async fn rebind_active_target_bind_failure_preserves_target_for_retry() {
        let _test_guard = LOOPBACK_TEST_LOCK
            .get_or_init(|| Mutex::new(()))
            .lock()
            .await;
        let base_port = find_free_base_port(30000);

        let cfg = crate::engine::build_mobile_easytier_config(
            "sl-rebind-fail-test",
            "secret123456",
            "rebind-fail-mobile",
            &["tcp://127.0.0.1:1".parse().unwrap()],
            None,
            "",
        )
        .unwrap();
        let inst = easytier::instance::factory::create_native_instance(cfg).unwrap();

        let proxy = MobileLoopbackProxy::new();
        let target = Ipv4Addr::new(10, 126, 126, 1);
        proxy
            .select_target(inst.clone(), target, base_port)
            .await
            .unwrap();
        assert!(proxy.is_active().await);

        // Stop current listeners while keeping guard.target set, then occupy base_port so
        // rebind_active_target hits EADDRINUSE while binding.
        {
            let mut guard = proxy.inner.lock().await;
            MobileLoopbackProxy::stop_locked(&mut guard).await;
            guard.target = Some((target, base_port));
        }
        assert!(!proxy.is_active().await);
        let blocker = std::net::TcpListener::bind((Ipv4Addr::LOCALHOST, base_port)).unwrap();

        let err = proxy.rebind_active_target(inst.clone()).await;
        assert!(err.is_err(), "expected rebind to fail while port is occupied");
        assert!(!proxy.is_active().await);
        assert!(proxy.active_target().await.is_none());

        // Release the conflicting listener: retry must still know the target and succeed.
        drop(blocker);
        assert!(proxy.rebind_active_target(inst.clone()).await.unwrap());
        assert!(proxy.is_active().await);
        assert_eq!(proxy.active_target().await, Some((target, base_port)));

        proxy.clear().await;
    }
}
