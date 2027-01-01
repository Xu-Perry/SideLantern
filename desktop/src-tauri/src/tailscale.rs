//! Isolated `side-lantern-tsnet` NDJSON helper supervisor.
//!
//! Mirrors `desktop/lib/tailscale.cjs` and `desktop/lib/providers/tailscale-provider.cjs`.

use crate::preferences::write_file_atomic;
use rand::rngs::OsRng;
use rand::RngCore;
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::collections::HashMap;
use std::fs;
use std::net::Ipv4Addr;
use std::path::{Path, PathBuf};
use std::process::Stdio;
use std::sync::{Arc, Mutex as StdMutex};
use std::time::Duration;
use tokio::io::{AsyncBufReadExt, AsyncReadExt, AsyncWriteExt, BufReader};
use tokio::process::Command;
use tokio::sync::{mpsc, oneshot, watch, Mutex};

pub const PROVIDER_ID: &str = "tailscale";
pub const TAILSCALE_HOSTNAME_SUFFIX: &str = "-sl-server";
pub const MAX_DNS_LABEL_LENGTH: usize = 63;
pub const DEFAULT_LISTEN_PORT: u16 = 41642;
pub const MIN_CUSTOM_LISTEN_PORT: u16 = 1024;
pub const MAX_CUSTOM_LISTEN_PORT: u16 = 65535;
pub const RELAY_PREFERENCE_RANK: i32 = 100;
const AUTH_TIMEOUT_MS: u64 = 10_000;
const RPC_TIMEOUT_MS: u64 = 10_000;
const WAIT_DIRECT_DEFAULT_MS: u64 = 1_500;
const WAIT_DIRECT_FALLBACK_GRACE_MS: u64 = 300;
const STOP_GRACE_MS: u64 = 3_000;

/// Returns `true` when `address` is inside Tailscale's CGNAT (`100.64.0.0/10`) range.
pub fn is_tailscale_cgnat_ipv4(address: &str) -> bool {
    address
        .trim()
        .parse::<Ipv4Addr>()
        .map(|ip| {
            let o = ip.octets();
            o[0] == 100 && (64..=127).contains(&o[1])
        })
        .unwrap_or(false)
}

/// Returns `true` when `address` is inside Tailscale's IPv6 ULA (`fd7a:115c:a1e0::/48`) range.
pub fn is_tailscale_ula_ipv6(address: &str) -> bool {
    let trimmed = address.trim().to_ascii_lowercase();
    let unwrapped = trimmed
        .strip_prefix('[')
        .and_then(|s| s.strip_suffix(']'))
        .unwrap_or(&trimmed);
    unwrapped.starts_with("fd7a:115c:a1e0:")
}

/// Returns `true` when `address` belongs to Tailscale CGNAT or ULA space.
pub fn is_tailscale_address(address: &str) -> bool {
    is_tailscale_cgnat_ipv4(address) || is_tailscale_ula_ipv6(address)
}

/// Validates a custom Tailscale listen port (`0` = default `41642`, or `1024..=65535`).
pub fn validate_listen_port(raw: Option<&Value>) -> Result<u16, String> {
    let msg = || {
        format!(
            "监听端口必须是 {MIN_CUSTOM_LISTEN_PORT}–{MAX_CUSTOM_LISTEN_PORT} 之间的整数，或留空使用默认端口 {DEFAULT_LISTEN_PORT}。"
        )
    };
    let Some(val) = raw else {
        return Ok(0);
    };
    match val {
        Value::Null => Ok(0),
        Value::String(s) => {
            let trimmed = s.trim();
            if trimmed.is_empty() {
                return Ok(0);
            }
            if !trimmed.bytes().all(|b| b.is_ascii_digit()) {
                return Err(msg());
            }
            let port = trimmed.parse::<u32>().map_err(|_| msg())?;
            if port == 0 {
                Ok(0)
            } else if (u32::from(MIN_CUSTOM_LISTEN_PORT)..=u32::from(MAX_CUSTOM_LISTEN_PORT))
                .contains(&port)
            {
                Ok(port as u16)
            } else {
                Err(msg())
            }
        }
        Value::Number(n) => {
            let Some(port) = n.as_u64() else {
                return Err(msg());
            };
            if port == 0 {
                Ok(0)
            } else if (u64::from(MIN_CUSTOM_LISTEN_PORT)..=u64::from(MAX_CUSTOM_LISTEN_PORT))
                .contains(&port)
            {
                Ok(port as u16)
            } else {
                Err(msg())
            }
        }
        _ => Err(msg()),
    }
}

/// Formats a hostname with the `-sl-server` suffix capped at 63 DNS label chars.
pub fn format_tailscale_hostname(raw: &str) -> String {
    let mut trimmed = raw.trim().trim_end_matches('.');
    if trimmed.len() >= 6 && trimmed[trimmed.len() - 6..].eq_ignore_ascii_case(".local") {
        trimmed = &trimmed[..trimmed.len() - 6];
    }
    let base = if trimmed.is_empty() {
        "SideLantern"
    } else {
        trimmed
    };
    if base.to_ascii_lowercase().ends_with(TAILSCALE_HOSTNAME_SUFFIX) {
        return base.chars().take(MAX_DNS_LABEL_LENGTH).collect();
    }
    let max_prefix = MAX_DNS_LABEL_LENGTH - TAILSCALE_HOSTNAME_SUFFIX.len();
    let prefix: String = base.chars().take(max_prefix).collect();
    let prefix = prefix.trim_end_matches('-');
    let final_prefix = if prefix.is_empty() {
        "SideLantern"
    } else {
        prefix
    };
    format!("{final_prefix}{TAILSCALE_HOSTNAME_SUFFIX}")
}

/// Strictly validates Tailscale OAuth login URLs (`https://*.tailscale.com`).
pub fn is_allowed_auth_url(raw_url: &str) -> bool {
    let Ok(parsed) = url::Url::parse(raw_url) else {
        return false;
    };
    if parsed.scheme() != "https" {
        return false;
    }
    let Some(host) = parsed.host_str() else {
        return false;
    };
    let lower = host.to_ascii_lowercase();
    lower == "tailscale.com" || lower.ends_with(".tailscale.com")
}

fn normalize_direct_ip_family(raw: Option<&str>) -> String {
    match raw.map(|s| s.trim().to_ascii_lowercase()).as_deref() {
        Some("ipv4") => "ipv4".to_owned(),
        Some("ipv6") => "ipv6".to_owned(),
        _ => String::new(),
    }
}

fn random_req_id() -> String {
    let mut bytes = [0u8; 6];
    OsRng.fill_bytes(&mut bytes);
    hex::encode(bytes)
}

/// Normalized overlay peer reported by a mesh provider.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct OverlayPeer {
    pub id: String,
    pub provider_id: String,
    pub hostname: String,
    pub dns_name: String,
    pub ip: String,
    pub os: String,
    pub online: bool,
    pub side_lantern_host: bool,
    pub base_port: u16,
    pub unique_id: String,
    pub connection_mode: String,
    pub direct_ip_family: String,
    pub relay: String,
    pub rtt_ms: u64,
}

/// Active target forwarding tunnel reported by a helper process.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct ActiveTarget {
    pub target_ip: String,
    pub base_port: u16,
    pub local_ports: Option<Value>,
}

/// Result of `probe_host`.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct ProbeResult {
    pub ok: bool,
    #[serde(default)]
    pub error: String,
}

/// Result of `wait_direct` / `wait_for_direct`.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct WaitDirectResult {
    pub target_ip: String,
    pub connection_mode: String,
    pub relay: String,
    pub direct_ip_family: String,
    pub rtt_ms: u64,
}

/// Tailscale state snapshot exposed to the renderer under `AppState.remoteAccess`.
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct TailscaleState {
    pub available: bool,
    pub enabled: bool,
    pub hosting_enabled: bool,
    pub phase: String,
    pub ip: String,
    pub dns_name: String,
    pub hostname: String,
    pub connection_mode: String,
    pub direct_ip_family: String,
    pub wg_port: u16,
    pub wg_port_fallback: bool,
    pub custom_listen_port: u16,
    pub auth_url: String,
    pub peers: Vec<OverlayPeer>,
    pub active_target: Option<ActiveTarget>,
    pub error: Option<String>,
    pub provider_id: String,
    pub display_name: String,
    pub auth_type: String,
    pub self_ip: String,
    pub self_dns_name: String,
}

impl TailscaleState {
    fn new(available: bool, hostname: String, hosting_enabled: bool) -> Self {
        Self {
            available,
            enabled: false,
            hosting_enabled,
            phase: "stopped".to_owned(),
            ip: String::new(),
            dns_name: String::new(),
            hostname,
            connection_mode: String::new(),
            direct_ip_family: String::new(),
            wg_port: 0,
            wg_port_fallback: false,
            custom_listen_port: 0,
            auth_url: String::new(),
            peers: Vec::new(),
            active_target: None,
            error: None,
            provider_id: PROVIDER_ID.to_owned(),
            display_name: "Tailscale".to_owned(),
            auth_type: "oauth".to_owned(),
            self_ip: String::new(),
            self_dns_name: String::new(),
        }
    }

    fn reset_runtime(&mut self, clear_error: bool) {
        self.ip.clear();
        self.dns_name.clear();
        self.self_ip.clear();
        self.self_dns_name.clear();
        self.connection_mode.clear();
        self.direct_ip_family.clear();
        self.wg_port = 0;
        self.wg_port_fallback = false;
        self.auth_url.clear();
        self.peers.clear();
        self.active_target = None;
        if clear_error {
            self.error = None;
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct PersistedConfig {
    enabled: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    listen_port: Option<u16>,
}

struct PendingWaiters {
    auth: Vec<oneshot::Sender<String>>,
    peers: Vec<oneshot::Sender<Vec<OverlayPeer>>>,
    target_ready: Vec<oneshot::Sender<Result<ActiveTarget, String>>>,
    target_key: Vec<oneshot::Sender<Result<bool, String>>>,
    target_cleared: Vec<oneshot::Sender<bool>>,
    probes: HashMap<String, oneshot::Sender<ProbeResult>>,
    wait_direct: HashMap<String, (String, oneshot::Sender<WaitDirectResult>)>,
}

impl PendingWaiters {
    fn new() -> Self {
        Self {
            auth: Vec::new(),
            peers: Vec::new(),
            target_ready: Vec::new(),
            target_key: Vec::new(),
            target_cleared: Vec::new(),
            probes: HashMap::new(),
            wait_direct: HashMap::new(),
        }
    }

    fn reject_all(&mut self, reason: &str, current_peers: &[OverlayPeer]) {
        for tx in self.auth.drain(..) {
            let _ = tx.send(String::new());
        }
        for tx in self.peers.drain(..) {
            let _ = tx.send(current_peers.to_vec());
        }
        for tx in self.target_ready.drain(..) {
            let _ = tx.send(Err(reason.to_owned()));
        }
        for tx in self.target_key.drain(..) {
            let _ = tx.send(Err(reason.to_owned()));
        }
        for tx in self.target_cleared.drain(..) {
            let _ = tx.send(true);
        }
        for (_, tx) in self.probes.drain() {
            let _ = tx.send(ProbeResult {
                ok: false,
                error: reason.to_owned(),
            });
        }
        for (_, (ip, tx)) in self.wait_direct.drain() {
            let peer = current_peers.iter().find(|p| p.ip == ip);
            let mode = peer.map(|p| p.connection_mode.clone()).unwrap_or_default();
            let _ = tx.send(WaitDirectResult {
                target_ip: ip,
                relay: peer.map(|p| p.relay.clone()).unwrap_or_default(),
                direct_ip_family: if mode == "direct" {
                    peer.map(|p| p.direct_ip_family.clone()).unwrap_or_default()
                } else {
                    String::new()
                },
                connection_mode: mode,
                rtt_ms: peer.map(|p| p.rtt_ms).unwrap_or(0),
            });
        }
    }
}

struct ActiveChild {
    cmd_tx: mpsc::UnboundedSender<String>,
    stop_tx: Option<oneshot::Sender<()>>,
    exited_rx: watch::Receiver<bool>,
}

/// Resolves `side-lantern-tsnet` from Tauri resources, env override, or dev build path.
pub fn resolve_tsnet_binary(resource_dir: Option<&Path>) -> Option<PathBuf> {
    let exe_name = if cfg!(target_os = "windows") {
        "side-lantern-tsnet.exe"
    } else {
        "side-lantern-tsnet"
    };
    let mut candidates = Vec::new();
    if let Some(res) = resource_dir {
        for root in crate::commands::resource_roots_for_platform(res, cfg!(target_os = "windows")) {
            if cfg!(target_os = "macos") {
                candidates.push(root.join("engine").join("MacOS").join(exe_name));
            }
            candidates.push(root.join("engine").join(exe_name));
            candidates.push(root.join(exe_name));
        }
    }
    if let Ok(env_path) = std::env::var("SIDELANTERN_TSNET_BIN") {
        if !env_path.trim().is_empty() {
            candidates.push(PathBuf::from(env_path));
        }
    }
    let appdir = std::env::var(crate::platform_linux::ENV_APPDIR).ok();
    candidates.extend(crate::platform_linux::resolve_appdir_sidecar_candidates(
        appdir.as_deref(),
        "engine",
        exe_name,
    ));
    candidates.push(
        PathBuf::from("desktop")
            .join("native")
            .join("tsnet")
            .join("bin")
            .join(exe_name),
    );
    candidates.push(
        PathBuf::from("..")
            .join("native")
            .join("tsnet")
            .join("bin")
            .join(exe_name),
    );
    candidates.into_iter().find(|p| p.is_file())
}

fn normalize_peer(raw: &Value) -> OverlayPeer {
    let connection_mode = raw
        .get("connectionMode")
        .and_then(Value::as_str)
        .unwrap_or("")
        .to_owned();
    let base_port = raw
        .get("basePort")
        .and_then(Value::as_u64)
        .filter(|&p| (1029..=65514).contains(&p))
        .unwrap_or(0) as u16;
    let direct_ip_family = if connection_mode == "direct" {
        normalize_direct_ip_family(raw.get("directIpFamily").and_then(Value::as_str))
    } else {
        String::new()
    };
    OverlayPeer {
        id: raw.get("id").and_then(Value::as_str).unwrap_or("").to_owned(),
        provider_id: PROVIDER_ID.to_owned(),
        hostname: raw
            .get("hostname")
            .and_then(Value::as_str)
            .unwrap_or("")
            .to_owned(),
        dns_name: raw
            .get("dnsName")
            .and_then(Value::as_str)
            .unwrap_or("")
            .to_owned(),
        ip: raw.get("ip").and_then(Value::as_str).unwrap_or("").to_owned(),
        os: raw.get("os").and_then(Value::as_str).unwrap_or("").to_owned(),
        online: raw.get("online").and_then(Value::as_bool).unwrap_or(false),
        side_lantern_host: raw
            .get("sideLanternHost")
            .and_then(Value::as_bool)
            .unwrap_or(false),
        base_port,
        unique_id: raw
            .get("uniqueId")
            .and_then(Value::as_str)
            .unwrap_or("")
            .trim()
            .to_owned(),
        connection_mode,
        direct_ip_family,
        relay: raw
            .get("relay")
            .and_then(Value::as_str)
            .unwrap_or("")
            .to_owned(),
        rtt_ms: 0,
    }
}

/// Processes a single NDJSON event emitted by `side-lantern-tsnet`.
#[allow(clippy::too_many_arguments)]
fn handle_event(
    event: &Value,
    state: &Arc<StdMutex<TailscaleState>>,
    waiters: &Arc<StdMutex<PendingWaiters>>,
    last_opened_auth_url: &Arc<StdMutex<String>>,
    open_external: &Arc<dyn Fn(&str) -> Result<(), String> + Send + Sync>,
    on_change: &Arc<dyn Fn(&TailscaleState) + Send + Sync>,
    on_log: &Arc<dyn Fn(&str) + Send + Sync>,
) {
    let event_type = event
        .get("type")
        .and_then(Value::as_str)
        .filter(|s| !s.is_empty())
        .or_else(|| event.get("event").and_then(Value::as_str))
        .unwrap_or("");

    match event_type {
        "auth_url" => {
            let url = event.get("url").and_then(Value::as_str).unwrap_or("");
            if !is_allowed_auth_url(url) {
                if let Ok(mut s) = state.lock() {
                    s.error = Some("收到了不受信任的 Tailscale 登录链接。".to_owned());
                    let snap = s.clone();
                    drop(s);
                    on_change(&snap);
                }
                if let Ok(mut w) = waiters.lock() {
                    for tx in w.auth.drain(..) {
                        let _ = tx.send(String::new());
                    }
                }
                return;
            }
            if let Ok(mut s) = state.lock() {
                s.auth_url = url.to_owned();
                s.error = None;
                let snap = s.clone();
                drop(s);
                on_change(&snap);
            }
            if let Ok(mut w) = waiters.lock() {
                for tx in w.auth.drain(..) {
                    let _ = tx.send(url.to_owned());
                }
            }
            let should_open = last_opened_auth_url
                .lock()
                .map(|mut prev| {
                    if prev.as_str() == url {
                        false
                    } else {
                        *prev = url.to_owned();
                        true
                    }
                })
                .unwrap_or(false);
            if should_open {
                if let Err(err) = open_external(url) {
                    if let Ok(mut s) = state.lock() {
                        s.error = Some(err);
                        let snap = s.clone();
                        drop(s);
                        on_change(&snap);
                    }
                }
            }
        }
        "error" => {
            let message = event
                .get("message")
                .and_then(Value::as_str)
                .unwrap_or("Tailscale 发生未知错误。");
            on_log(&format!("[lifecycle] error: {message}"));
            let lower = message.to_ascii_lowercase();
            if lower.starts_with("unknown command") && (lower.contains("warmup") || lower.contains("wait_direct")) {
                if lower.contains("wait_direct") {
                    let peers = state.lock().map(|s| s.peers.clone()).unwrap_or_default();
                    if let Ok(mut w) = waiters.lock() {
                        for (_, (ip, tx)) in w.wait_direct.drain() {
                            let peer = peers.iter().find(|p| p.ip == ip);
                            let _ = tx.send(WaitDirectResult {
                                target_ip: ip,
                                connection_mode: peer.map(|p| p.connection_mode.clone()).unwrap_or_default(),
                                relay: peer.map(|p| p.relay.clone()).unwrap_or_default(),
                                direct_ip_family: peer.map(|p| p.direct_ip_family.clone()).unwrap_or_default(),
                                rtt_ms: 0,
                            });
                        }
                    }
                }
                return;
            }
            if let Ok(mut s) = state.lock() {
                s.error = Some(message.to_owned());
                let snap = s.clone();
                drop(s);
                on_change(&snap);
            }
            if let Ok(mut w) = waiters.lock() {
                for tx in w.auth.drain(..) {
                    let _ = tx.send(String::new());
                }
                for tx in w.target_ready.drain(..) {
                    let _ = tx.send(Err(message.to_owned()));
                }
                for tx in w.target_key.drain(..) {
                    let _ = tx.send(Err(message.to_owned()));
                }
            }
        }
        "peers" => {
            let peers: Vec<OverlayPeer> = event
                .get("peers")
                .and_then(Value::as_array)
                .map(|arr| arr.iter().map(normalize_peer).collect())
                .unwrap_or_default();
            if let Ok(mut s) = state.lock() {
                s.peers = peers.clone();
                let snap = s.clone();
                drop(s);
                on_change(&snap);
            }
            if let Ok(mut w) = waiters.lock() {
                for tx in w.peers.drain(..) {
                    let _ = tx.send(peers.clone());
                }
            }
        }
        "probe_result" => {
            let req_id = event.get("requestId").and_then(Value::as_str).unwrap_or("");
            if let Ok(mut w) = waiters.lock() {
                if let Some(tx) = w.probes.remove(req_id) {
                    let _ = tx.send(ProbeResult {
                        ok: event.get("ok").and_then(Value::as_bool).unwrap_or(false),
                        error: event
                            .get("error")
                            .and_then(Value::as_str)
                            .unwrap_or("")
                            .to_owned(),
                    });
                }
            }
        }
        "wait_direct_result" => {
            let req_id = event.get("requestId").and_then(Value::as_str).unwrap_or("");
            let entry = waiters.lock().ok().and_then(|mut w| w.wait_direct.remove(req_id));
            let fallback_ip = entry.as_ref().map(|(ip, _)| ip.clone()).unwrap_or_default();
            let target_ip = event
                .get("targetIp")
                .and_then(Value::as_str)
                .filter(|s| !s.is_empty())
                .map(str::to_owned)
                .unwrap_or(fallback_ip);
            let mode = event
                .get("connectionMode")
                .and_then(Value::as_str)
                .unwrap_or("")
                .to_owned();
            let relay = event
                .get("relay")
                .and_then(Value::as_str)
                .unwrap_or("")
                .to_owned();
            let family = if mode == "direct" {
                normalize_direct_ip_family(event.get("directIpFamily").and_then(Value::as_str))
            } else {
                String::new()
            };
            if !target_ip.is_empty() && !mode.is_empty() {
                if let Ok(mut s) = state.lock() {
                    if let Some(peer) = s.peers.iter_mut().find(|p| p.ip == target_ip) {
                        peer.connection_mode = mode.clone();
                        peer.relay = relay.clone();
                        peer.direct_ip_family = family.clone();
                        let snap = s.clone();
                        drop(s);
                        on_change(&snap);
                    }
                }
            }
            if let Some((_, tx)) = entry {
                let _ = tx.send(WaitDirectResult {
                    target_ip,
                    connection_mode: mode,
                    relay,
                    direct_ip_family: family,
                    rtt_ms: 0,
                });
            }
        }
        "target_ready" => {
            let active = ActiveTarget {
                target_ip: event
                    .get("targetIp")
                    .and_then(Value::as_str)
                    .unwrap_or("")
                    .to_owned(),
                base_port: event
                    .get("basePort")
                    .and_then(Value::as_u64)
                    .unwrap_or(47989) as u16,
                local_ports: event.get("localPorts").filter(|v| v.is_object()).cloned(),
            };
            on_log(&format!(
                "[lifecycle] target_ready targetIp={} basePort={}",
                active.target_ip, active.base_port
            ));
            if let Ok(mut s) = state.lock() {
                s.active_target = Some(active.clone());
                s.error = None;
                let snap = s.clone();
                drop(s);
                on_change(&snap);
            }
            if let Ok(mut w) = waiters.lock() {
                for tx in w.target_ready.drain(..) {
                    let _ = tx.send(Ok(active.clone()));
                }
            }
        }
        "target_key_ready" => {
            on_log("[lifecycle] target_key_ready");
            if let Ok(mut w) = waiters.lock() {
                for tx in w.target_key.drain(..) {
                    let _ = tx.send(Ok(true));
                }
            }
        }
        "target_cleared" => {
            on_log("[lifecycle] target_cleared");
            if let Ok(mut s) = state.lock() {
                s.active_target = None;
                let snap = s.clone();
                drop(s);
                on_change(&snap);
            }
            if let Ok(mut w) = waiters.lock() {
                for tx in w.target_cleared.drain(..) {
                    let _ = tx.send(true);
                }
            }
        }
        "status" => {
            let phase = event
                .get("phase")
                .and_then(Value::as_str)
                .filter(|s| !s.is_empty())
                .unwrap_or("stopped");
            let clear_auth = phase == "running" || phase == "stopped";
            if clear_auth {
                if let Ok(mut prev) = last_opened_auth_url.lock() {
                    prev.clear();
                }
            }
            let next_ip = event.get("ip").and_then(Value::as_str).unwrap_or("");
            let next_dns = event.get("dnsName").and_then(Value::as_str).unwrap_or("");
            let next_mode = if phase == "running" {
                event.get("connectionMode").and_then(Value::as_str).unwrap_or("")
            } else {
                ""
            };
            let next_family = if phase == "running" && next_mode == "direct" {
                normalize_direct_ip_family(event.get("directIpFamily").and_then(Value::as_str))
            } else {
                String::new()
            };
            let next_wg_port = if phase == "running" || phase == "starting" {
                event
                    .get("wgPort")
                    .and_then(Value::as_u64)
                    .filter(|&p| (1..=65535).contains(&p))
                    .unwrap_or(0) as u16
            } else {
                0
            };
            let next_wg_fallback = (phase == "running" || phase == "starting")
                && event.get("wgPortFallback").and_then(Value::as_bool) == Some(true);

            let snap = {
                let Ok(mut s) = state.lock() else {
                    return;
                };
                s.phase = phase.to_owned();
                s.ip = next_ip.to_owned();
                s.self_ip = next_ip.to_owned();
                s.dns_name = next_dns.to_owned();
                s.self_dns_name = next_dns.to_owned();
                if let Some(h) = event.get("hostname").and_then(Value::as_str).filter(|h| !h.is_empty()) {
                    s.hostname = h.to_owned();
                }
                s.connection_mode = next_mode.to_owned();
                s.direct_ip_family = next_family.clone();
                s.wg_port = next_wg_port;
                s.wg_port_fallback = next_wg_fallback;
                if let Some(hosting) = event.get("hostingEnabled").and_then(Value::as_bool) {
                    s.hosting_enabled = hosting;
                }
                if clear_auth {
                    s.auth_url.clear();
                }
                if phase == "stopped" {
                    s.peers.clear();
                    s.active_target = None;
                }
                if let Some(msg) = event.get("message").and_then(Value::as_str).filter(|m| !m.is_empty()) {
                    s.error = Some(msg.to_owned());
                } else if phase == "running" {
                    s.error = None;
                }
                s.clone()
            };
            on_log(&format!(
                "[lifecycle] status phase={phase} ip={} mode={} wgPort={next_wg_port}{}",
                if next_ip.is_empty() { "-" } else { next_ip },
                if next_mode.is_empty() { "-" } else { next_mode },
                if next_wg_fallback { " (fallback)" } else { "" }
            ));
            on_change(&snap);
        }
        _ => {}
    }
}

/// Callback forwarding NDJSON helper commands to a remote supervisor (Item 190 Windows service).
pub type OverlayBrokerSender = Arc<dyn Fn(&Value) -> bool + Send + Sync>;
/// Async awaited RPC callback forwarding control mutations to a remote supervisor.
pub type OverlayBrokerRpc = Arc<
    dyn Fn(
            String,
            Value,
        ) -> std::pin::Pin<Box<dyn std::future::Future<Output = Result<Value, String>> + Send>>
        + Send
        + Sync,
>;

/// Supervises the standalone `side-lantern-tsnet` process over NDJSON stdin/stdout.
pub struct TailscaleController {
    binary_path: StdMutex<Option<PathBuf>>,
    broker: StdMutex<Option<OverlayBrokerSender>>,
    broker_rpc: StdMutex<Option<OverlayBrokerRpc>>,
    state_dir: PathBuf,
    config_file: PathBuf,
    base_port: StdMutex<u16>,
    configured_listen_port: StdMutex<u16>,
    state: Arc<StdMutex<TailscaleState>>,
    waiters: Arc<StdMutex<PendingWaiters>>,
    last_opened_auth_url: Arc<StdMutex<String>>,
    active: Arc<Mutex<Option<ActiveChild>>>,
    op_lock: Mutex<()>,
    open_external: Arc<dyn Fn(&str) -> Result<(), String> + Send + Sync>,
    on_change: Arc<dyn Fn(&TailscaleState) + Send + Sync>,
    on_log: Arc<dyn Fn(&str) + Send + Sync>,
}

impl TailscaleController {
    pub fn new(
        binary_path: Option<PathBuf>,
        state_dir: PathBuf,
        hostname: String,
        base_port: u16,
        open_external: Arc<dyn Fn(&str) -> Result<(), String> + Send + Sync>,
        on_change: Arc<dyn Fn(&TailscaleState) + Send + Sync>,
        on_log: Arc<dyn Fn(&str) + Send + Sync>,
    ) -> Self {
        let available = binary_path.as_ref().is_some_and(|p| p.is_file());
        let formatted_hostname = format_tailscale_hostname(&hostname);
        let config_file = state_dir.join("config.json");
        Self {
            binary_path: StdMutex::new(binary_path),
            broker: StdMutex::new(None),
            broker_rpc: StdMutex::new(None),
            state_dir,
            config_file,
            base_port: StdMutex::new(base_port),
            configured_listen_port: StdMutex::new(0),
            state: Arc::new(StdMutex::new(TailscaleState::new(
                available,
                formatted_hostname,
                true,
            ))),
            waiters: Arc::new(StdMutex::new(PendingWaiters::new())),
            last_opened_auth_url: Arc::new(StdMutex::new(String::new())),
            active: Arc::new(Mutex::new(None)),
            op_lock: Mutex::new(()),
            open_external,
            on_change,
            on_log,
        }
    }

    /// Updates the resolved `side-lantern-tsnet` binary path (e.g. from Tauri `resource_dir`).
    pub fn set_binary_path(&self, path: Option<PathBuf>) {
        let available = path.as_ref().is_some_and(|p| p.is_file());
        if let Ok(mut g) = self.binary_path.lock() {
            *g = path;
        }
        if let Ok(mut s) = self.state.lock() {
            s.available = available;
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
        }
    }

    pub fn get_state(&self) -> TailscaleState {
        self.state
            .lock()
            .map(|s| s.clone())
            .unwrap_or_else(|_| TailscaleState::new(false, "SideLantern".to_owned(), true))
    }

    /// Attaches or detaches a service broker (Item 190 packaged Windows mode).
    pub fn set_broker(&self, broker: Option<OverlayBrokerSender>) {
        self.set_broker_with_rpc(broker, None);
    }

    /// Attaches both a command sender and an awaited RPC callback for service-brokered mutations.
    pub fn set_broker_with_rpc(
        &self,
        broker: Option<OverlayBrokerSender>,
        rpc: Option<OverlayBrokerRpc>,
    ) {
        let has_broker = broker.is_some();
        if let Ok(mut g) = self.broker.lock() {
            *g = broker;
        }
        if let Ok(mut g) = self.broker_rpc.lock() {
            *g = rpc;
        }
        if has_broker {
            if let Ok(mut s) = self.state.lock() {
                s.available = true;
                let snap = s.clone();
                drop(s);
                (self.on_change)(&snap);
            }
        }
    }

    async fn call_broker_rpc(&self, method: &str, params: Value) -> Result<Value, String> {
        let rpc = self
            .broker_rpc
            .lock()
            .ok()
            .and_then(|g| g.clone())
            .ok_or_else(|| "SideLantern service is not connected.".to_owned())?;
        rpc(method.to_owned(), params).await
    }

    fn has_broker(&self) -> bool {
        self.broker.lock().ok().and_then(|g| g.clone()).is_some()
    }

    /// Processes a parsed NDJSON event object from a local child or service broker.
    pub fn handle_event_value(&self, event: &Value) {
        handle_event(
            event,
            &self.state,
            &self.waiters,
            &self.last_opened_auth_url,
            &self.open_external,
            &self.on_change,
            &self.on_log,
        );
    }

    /// Hydrates controller state from a `SideLanternService` `attach` snapshot.
    pub fn apply_broker_snapshot(&self, snap: &Value) {
        let available = snap.get("available").and_then(Value::as_bool).unwrap_or(true);
        let enabled = snap.get("enabled").and_then(Value::as_bool).unwrap_or(false);
        let listen_port = snap.get("listenPort").and_then(Value::as_u64).unwrap_or(0) as u16;
        if let Ok(mut g) = self.configured_listen_port.lock() {
            *g = listen_port;
        }
        let changed_snap = {
            let Ok(mut s) = self.state.lock() else {
                return;
            };
            s.available = available;
            s.enabled = enabled;
            s.custom_listen_port = listen_port;
            if let Some(hosting) = snap.get("hostingEnabled").and_then(Value::as_bool) {
                s.hosting_enabled = hosting;
            }
            if let Some(phase) = snap.get("phase").and_then(Value::as_str) {
                s.phase = phase.to_owned();
            }
            if let Some(url) = snap.get("authUrl").and_then(Value::as_str) {
                s.auth_url = url.to_owned();
            }
            s.clone()
        };
        (self.on_change)(&changed_snap);
        if let Some(status_ev) = snap.get("lastStatus").filter(|v| v.is_object()) {
            self.handle_event_value(status_ev);
        }
        if let Some(peers_ev) = snap.get("lastPeers").filter(|v| v.is_object()) {
            self.handle_event_value(peers_ev);
        }
    }

    /// Processes a single raw NDJSON event line (useful for deterministic unit tests).
    pub fn handle_event_line(&self, line: &str) {
        if let Ok(event) = serde_json::from_str::<Value>(line.trim()) {
            self.handle_event_value(&event);
        }
    }

    #[cfg(test)]
    pub(crate) fn set_enabled_for_test(&self, enabled: bool) {
        if let Ok(mut s) = self.state.lock() {
            s.enabled = enabled;
        }
    }

    fn save_config(&self, enabled: bool, listen_port: u16) -> Result<(), String> {
        let payload = PersistedConfig {
            enabled,
            listen_port: (listen_port > 0).then_some(listen_port),
        };
        let bytes = serde_json::to_vec_pretty(&payload)
            .map_err(|e| format!("Failed to serialize Tailscale config: {e}"))?;
        write_file_atomic(&self.config_file, &bytes)
    }

    fn load_config(&self) -> PersistedConfig {
        let Ok(raw) = fs::read_to_string(&self.config_file) else {
            return PersistedConfig {
                enabled: false,
                listen_port: None,
            };
        };
        let Ok(parsed) = serde_json::from_str::<Value>(&raw) else {
            return PersistedConfig {
                enabled: false,
                listen_port: None,
            };
        };
        let enabled = parsed.get("enabled").and_then(Value::as_bool) == Some(true);
        let listen_port = validate_listen_port(parsed.get("listenPort")).unwrap_or(0);
        PersistedConfig {
            enabled,
            listen_port: (listen_port > 0).then_some(listen_port),
        }
    }

    async fn send_cmd(&self, payload: &Value) -> bool {
        if let Some(broker) = self.broker.lock().ok().and_then(|g| g.clone()) {
            return broker(payload);
        }
        let Ok(line) = serde_json::to_string(payload) else {
            return false;
        };
        let guard = self.active.lock().await;
        guard
            .as_ref()
            .is_some_and(|proc| proc.cmd_tx.send(line).is_ok())
    }

    pub async fn load(&self) -> TailscaleState {
        let _guard = self.op_lock.lock().await;
        if self.has_broker() {
            return self.get_state();
        }
        let cfg = self.load_config();
        let lp = cfg.listen_port.unwrap_or(0);
        if let Ok(mut g) = self.configured_listen_port.lock() {
            *g = lp;
        }
        let available = self.state.lock().map(|s| s.available).unwrap_or(false);
        if let Ok(mut s) = self.state.lock() {
            s.enabled = cfg.enabled;
            s.custom_listen_port = lp;
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
        }
        if cfg.enabled && available {
            let _ = self.start_helper_locked().await;
        }
        self.get_state()
    }

    async fn start_helper_locked(&self) -> Result<(), String> {
        let Some(bin) = self.binary_path.lock().ok().and_then(|g| g.clone()) else {
            return Err("当前环境缺少内置 Tailscale 组件。".to_owned());
        };
        if !bin.is_file() {
            return Err("当前环境缺少内置 Tailscale 组件。".to_owned());
        }
        if self.active.lock().await.is_some() {
            return Ok(());
        }
        fs::create_dir_all(&self.state_dir)
            .map_err(|e| format!("Failed to create Tailscale state directory: {e}"))?;

        let (hostname, hosting_enabled) = {
            let s = self.state.lock().map_err(|_| "lock poisoned".to_owned())?;
            (s.hostname.clone(), s.hosting_enabled)
        };
        let base_port = self.base_port.lock().map(|g| *g).unwrap_or(47989);
        let listen_port = self.configured_listen_port.lock().map(|g| *g).unwrap_or(0);
        if let Ok(mut prev) = self.last_opened_auth_url.lock() {
            prev.clear();
        }

        (self.on_log)(&format!(
            "[lifecycle] starting tsnet helper hostname={hostname} basePort={base_port} hosting={hosting_enabled}"
        ));

        let registry = crate::managed_process::global_registry();
        if registry.is_shutting_down() {
            return Err("应用正在退出，已取消启动 Tailscale 组件。".to_owned());
        }
        let mut cmd = Command::new(&bin);
        crate::platform_windows::hide_tokio_window(&mut cmd);
        cmd.stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped());
        let mut child = cmd
            .spawn()
            .map_err(|e| format!("无法启动 Tailscale 组件：{e}"))?;
        let child_pid = child.id();
        let child_instance_id = child_pid.map(|pid| {
            registry
                .register(
                    pid,
                    crate::managed_process::ManagedChildKind::Tsnet,
                    Some(bin.clone()),
                    None,
                )
                .instance_id
        });
        if let (Some(pid), Some(instance_id)) = (child_pid, child_instance_id) {
            if registry.is_shutting_down() {
                let _ = child.start_kill();
                registry.unregister(pid, instance_id);
                return Err("应用正在退出，已取消启动 Tailscale 组件。".to_owned());
            }
        }

        let mut stdin = child.stdin.take();
        let stdout = child.stdout.take();
        let stderr = child.stderr.take();
        let (cmd_tx, mut cmd_rx) = mpsc::unbounded_channel::<String>();
        let (stop_tx, mut stop_rx) = oneshot::channel::<()>();
        let (exited_tx, exited_rx) = watch::channel(false);

        let writer_task = tokio::spawn(async move {
            let Some(ref mut w) = stdin else {
                return;
            };
            while let Some(line) = cmd_rx.recv().await {
                if w.write_all(line.as_bytes()).await.is_err()
                    || w.write_all(b"\n").await.is_err()
                    || w.flush().await.is_err()
                {
                    break;
                }
            }
        });

        let state_out = Arc::clone(&self.state);
        let waiters_out = Arc::clone(&self.waiters);
        let auth_out = Arc::clone(&self.last_opened_auth_url);
        let open_ext_out = Arc::clone(&self.open_external);
        let change_out = Arc::clone(&self.on_change);
        let log_out = Arc::clone(&self.on_log);
        let stdout_task = tokio::spawn(async move {
            let Some(out) = stdout else {
                return;
            };
            let mut lines = BufReader::new(out).lines();
            while let Ok(Some(line)) = lines.next_line().await {
                let trimmed = line.trim();
                if trimmed.is_empty() {
                    continue;
                }
                if let Ok(event) = serde_json::from_str::<Value>(trimmed) {
                    handle_event(
                        &event,
                        &state_out,
                        &waiters_out,
                        &auth_out,
                        &open_ext_out,
                        &change_out,
                        &log_out,
                    );
                }
            }
        });

        let log_err = Arc::clone(&self.on_log);
        let stderr_task = tokio::spawn(async move {
            let Some(mut err) = stderr else {
                return;
            };
            let mut buf = [0u8; 4096];
            while let Ok(n) = err.read(&mut buf).await {
                if n == 0 {
                    break;
                }
                log_err(&String::from_utf8_lossy(&buf[..n]));
            }
        });

        let active_ref = Arc::clone(&self.active);
        let state_exit = Arc::clone(&self.state);
        let waiters_exit = Arc::clone(&self.waiters);
        let change_exit = Arc::clone(&self.on_change);
        let log_exit = Arc::clone(&self.on_log);
        let cmd_tx_exit = cmd_tx.clone();
        tokio::spawn(async move {
            let mut stopping = false;
            let status = tokio::select! {
                res = child.wait() => res,
                _ = &mut stop_rx => {
                    stopping = true;
                    let _ = cmd_tx_exit.send(r#"{"type":"stop"}"#.to_owned());
                    match tokio::time::timeout(Duration::from_millis(STOP_GRACE_MS), child.wait()).await {
                        Ok(res) => res,
                        Err(_) => {
                            let _ = child.kill().await;
                            child.wait().await
                        }
                    }
                }
            };
            if let (Some(pid), Some(instance_id)) = (child_pid, child_instance_id) {
                crate::managed_process::global_registry().unregister(pid, instance_id);
            }
            let _ = tokio::time::timeout(Duration::from_millis(250), async {
                let _ = tokio::join!(stdout_task, stderr_task);
            })
            .await;
            writer_task.abort();
            let code_desc = match &status {
                Ok(s) => s
                    .code()
                    .map(|c| c.to_string())
                    .unwrap_or_else(|| "signal".to_owned()),
                Err(e) => e.to_string(),
            };
            log_exit(&format!("[lifecycle] exit status={code_desc} stopping={stopping}"));
            *active_ref.lock().await = None;
            let snap = {
                let mut s = state_exit.lock().unwrap();
                s.reset_runtime(stopping);
                if stopping {
                    s.phase = "stopped".to_owned();
                } else {
                    s.phase = "error".to_owned();
                    s.error = Some(format!("Tailscale 服务意外退出（{code_desc}）。"));
                }
                s.clone()
            };
            if let Ok(mut w) = waiters_exit.lock() {
                w.reject_all("Tailscale 服务已停止。", &snap.peers);
            }
            change_exit(&snap);
            let _ = exited_tx.send(true);
        });

        let mut start_cmd = json!({
            "type": "start",
            "stateDir": self.state_dir.display().to_string(),
            "hostname": hostname,
            "basePort": base_port,
            "hostingEnabled": hosting_enabled,
        });
        if listen_port > 0 {
            start_cmd["wgPort"] = json!(listen_port);
        }
        let _ = cmd_tx.send(start_cmd.to_string());

        *self.active.lock().await = Some(ActiveChild {
            cmd_tx,
            stop_tx: Some(stop_tx),
            exited_rx,
        });
        if let Ok(mut s) = self.state.lock() {
            s.phase = "starting".to_owned();
            s.wg_port = 0;
            s.wg_port_fallback = false;
            s.error = None;
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
        }
        Ok(())
    }

    async fn stop_helper_locked(&self) {
        let active_proc = self.active.lock().await.take();
        let rx = if let Some(mut proc) = active_proc {
            if let Some(tx) = proc.stop_tx.take() {
                let _ = tx.send(());
            }
            Some(proc.exited_rx)
        } else {
            None
        };
        if let Some(mut exited) = rx {
            let _ = tokio::time::timeout(Duration::from_millis(STOP_GRACE_MS + 2000), async move {
                while !*exited.borrow() {
                    if exited.changed().await.is_err() {
                        break;
                    }
                }
            })
            .await;
        }
        let snap = {
            let mut s = self.state.lock().unwrap();
            s.phase = "stopped".to_owned();
            s.reset_runtime(true);
            s.clone()
        };
        if let Ok(mut w) = self.waiters.lock() {
            w.reject_all("Tailscale 服务已停止。", &snap.peers);
        }
        (self.on_change)(&snap);
    }

    pub async fn set_enabled(&self, enabled: bool) -> Result<TailscaleState, String> {
        let _guard = self.op_lock.lock().await;
        if self.has_broker() {
            let res = self
                .call_broker_rpc(
                    "overlay.set_enabled",
                    json!({ "provider": PROVIDER_ID, "enabled": enabled }),
                )
                .await?;
            self.apply_broker_snapshot(&res);
            return Ok(self.get_state());
        }
        let lp = self.configured_listen_port.lock().map(|g| *g).unwrap_or(0);
        self.save_config(enabled, lp)?;
        if let Ok(mut s) = self.state.lock() {
            s.enabled = enabled;
            s.error = None;
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
        }
        if enabled {
            self.start_helper_locked().await?;
        } else {
            self.stop_helper_locked().await;
        }
        Ok(self.get_state())
    }

    pub async fn set_listen_port(&self, raw: Option<&Value>) -> Result<TailscaleState, String> {
        let _guard = self.op_lock.lock().await;
        let next_port = validate_listen_port(raw)?;
        if self.has_broker() {
            let res = self
                .call_broker_rpc(
                    "overlay.set_listen_port",
                    json!({ "provider": PROVIDER_ID, "listenPort": next_port }),
                )
                .await?;
            self.apply_broker_snapshot(&res);
            return Ok(self.get_state());
        }
        let (enabled, changed, available) = {
            let current = self.configured_listen_port.lock().map(|g| *g).unwrap_or(0);
            let s = self.state.lock().map_err(|_| "lock poisoned".to_owned())?;
            (s.enabled, next_port != current, s.available)
        };
        self.save_config(enabled, next_port)?;
        if let Ok(mut g) = self.configured_listen_port.lock() {
            *g = next_port;
        }
        if let Ok(mut s) = self.state.lock() {
            s.custom_listen_port = next_port;
            s.error = None;
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
        }
        if changed && enabled && available {
            self.stop_helper_locked().await;
            self.start_helper_locked().await?;
        }
        Ok(self.get_state())
    }

    pub async fn set_hosting(&self, enabled: bool, override_base_port: Option<u16>) -> TailscaleState {
        let _guard = self.op_lock.lock().await;
        if let Some(p) = override_base_port {
            if (1029..=65514).contains(&p) {
                if let Ok(mut g) = self.base_port.lock() {
                    *g = p;
                }
            }
        }
        if let Ok(mut s) = self.state.lock() {
            s.hosting_enabled = enabled;
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
        }
        let mut payload = json!({ "type": "set_hosting", "enabled": enabled });
        if let Some(p) = override_base_port {
            if (1029..=65514).contains(&p) {
                payload["basePort"] = json!(p);
            }
        }
        let _ = self.send_cmd(&payload).await;
        self.get_state()
    }

    pub async fn refresh_peers(&self) -> Vec<OverlayPeer> {
        let snap = self.get_state();
        if snap.phase != "running" {
            return snap.peers;
        }
        let (tx, rx) = oneshot::channel();
        if let Ok(mut w) = self.waiters.lock() {
            w.peers.push(tx);
        }
        if !self.send_cmd(&json!({ "type": "refresh_peers" })).await {
            return snap.peers;
        }
        tokio::time::timeout(Duration::from_millis(RPC_TIMEOUT_MS), rx)
            .await
            .ok()
            .and_then(Result::ok)
            .unwrap_or(snap.peers)
    }

    pub async fn probe_host(&self, target_ip: &str, base_port: u16, timeout_ms: u64) -> ProbeResult {
        if self.get_state().phase != "running" {
            return ProbeResult {
                ok: false,
                error: "Tailscale 未连接。".to_owned(),
            };
        }
        let req_id = random_req_id();
        let (tx, rx) = oneshot::channel();
        if let Ok(mut w) = self.waiters.lock() {
            w.probes.insert(req_id.clone(), tx);
        }
        let payload = json!({
            "type": "probe_host",
            "requestId": req_id,
            "targetIp": target_ip,
            "basePort": base_port,
            "timeoutMs": timeout_ms,
        });
        if !self.send_cmd(&payload).await {
            if let Ok(mut w) = self.waiters.lock() {
                w.probes.remove(&req_id);
            }
            return ProbeResult {
                ok: false,
                error: "Tailscale 服务不可用。".to_owned(),
            };
        }
        let wait_ms = (timeout_ms + 1500).max(3000);
        match tokio::time::timeout(Duration::from_millis(wait_ms), rx).await {
            Ok(Ok(res)) => res,
            _ => {
                if let Ok(mut w) = self.waiters.lock() {
                    w.probes.remove(&req_id);
                }
                ProbeResult {
                    ok: false,
                    error: "Tailscale 探测超时。".to_owned(),
                }
            }
        }
    }

    pub async fn warmup_peers(&self, target_ips: &[String]) -> bool {
        if self.get_state().phase != "running" {
            return false;
        }
        let normalized: Vec<String> = target_ips
            .iter()
            .map(|s| s.trim().to_owned())
            .filter(|s| !s.is_empty())
            .collect();
        if normalized.is_empty() {
            return false;
        }
        self.send_cmd(&json!({
            "type": "warmup",
            "cmd": "warmup",
            "targetIps": normalized,
        }))
        .await
    }

    pub async fn wait_for_direct(&self, target_ip: &str, timeout_ms: u64) -> WaitDirectResult {
        let ip = target_ip.trim().to_owned();
        let state = self.get_state();
        let current = || {
            let peer = state.peers.iter().find(|p| p.ip == ip);
            let mode = peer.map(|p| p.connection_mode.clone()).unwrap_or_default();
            WaitDirectResult {
                target_ip: ip.clone(),
                relay: peer.map(|p| p.relay.clone()).unwrap_or_default(),
                direct_ip_family: if mode == "direct" {
                    peer.map(|p| p.direct_ip_family.clone()).unwrap_or_default()
                } else {
                    String::new()
                },
                connection_mode: mode,
                rtt_ms: 0,
            }
        };
        if ip.is_empty() || state.phase != "running" {
            return current();
        }
        let existing = current();
        if existing.connection_mode == "direct" {
            return existing;
        }
        let bounded = timeout_ms.min(5000).max(0);
        let wait_ms = if bounded == 0 {
            WAIT_DIRECT_DEFAULT_MS
        } else {
            bounded
        };
        let req_id = random_req_id();
        let (tx, rx) = oneshot::channel();
        if let Ok(mut w) = self.waiters.lock() {
            w.wait_direct.insert(req_id.clone(), (ip.clone(), tx));
        }
        let payload = json!({
            "type": "wait_direct",
            "cmd": "wait_direct",
            "requestId": req_id,
            "targetIp": ip,
            "timeoutMs": wait_ms,
        });
        if !self.send_cmd(&payload).await {
            if let Ok(mut w) = self.waiters.lock() {
                w.wait_direct.remove(&req_id);
            }
            return current();
        }
        tokio::time::timeout(
            Duration::from_millis(wait_ms + WAIT_DIRECT_FALLBACK_GRACE_MS),
            rx,
        )
        .await
        .ok()
        .and_then(Result::ok)
        .unwrap_or_else(current)
    }

    pub async fn select_target(
        &self,
        target_ip: &str,
        base_port: u16,
        ri_key_hex: Option<&str>,
    ) -> Result<ActiveTarget, String> {
        let _guard = self.op_lock.lock().await;
        if self.get_state().phase != "running" {
            return Err("Tailscale 未连接，无法建立跨网代理通道。".to_owned());
        }
        let (tx, rx) = oneshot::channel();
        if let Ok(mut w) = self.waiters.lock() {
            w.target_ready.push(tx);
        }
        let mut payload = json!({
            "type": "select_target",
            "targetIp": target_ip,
            "basePort": base_port,
        });
        if let Some(key) = ri_key_hex.filter(|k| !k.is_empty()) {
            payload["riKeyHex"] = json!(key);
        }
        if !self.send_cmd(&payload).await {
            return Err("Tailscale 服务不可用。".to_owned());
        }
        tokio::time::timeout(Duration::from_millis(RPC_TIMEOUT_MS), rx)
            .await
            .map_err(|_| "建立 Tailscale 代理通道超时。".to_owned())?
            .map_err(|_| "Tailscale 服务已停止。".to_owned())?
    }

    pub async fn set_target_rtsp_key(&self, ri_key_hex: &str) -> Result<bool, String> {
        let _guard = self.op_lock.lock().await;
        if self.get_state().phase != "running" {
            return Err("Tailscale 未连接，无法设置 RTSP 加密密钥。".to_owned());
        }
        let (tx, rx) = oneshot::channel();
        if let Ok(mut w) = self.waiters.lock() {
            w.target_key.push(tx);
        }
        if !self
            .send_cmd(&json!({
                "type": "set_target_rtsp_key",
                "riKeyHex": ri_key_hex,
            }))
            .await
        {
            return Err("Tailscale 服务不可用。".to_owned());
        }
        tokio::time::timeout(Duration::from_millis(RPC_TIMEOUT_MS), rx)
            .await
            .map_err(|_| "设置 Tailscale RTSP 加密密钥超时。".to_owned())?
            .map_err(|_| "Tailscale 服务已停止。".to_owned())?
    }

    pub async fn clear_target(&self) -> TailscaleState {
        let _guard = self.op_lock.lock().await;
        if !self.has_broker() && self.active.lock().await.is_none() {
            if let Ok(mut s) = self.state.lock() {
                s.active_target = None;
            }
            return self.get_state();
        }
        let (tx, rx) = oneshot::channel();
        if let Ok(mut w) = self.waiters.lock() {
            w.target_cleared.push(tx);
        }
        if self.send_cmd(&json!({ "type": "clear_target" })).await {
            let _ = tokio::time::timeout(Duration::from_millis(3000), rx).await;
        }
        if let Ok(mut s) = self.state.lock() {
            s.active_target = None;
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
        }
        self.get_state()
    }

    pub async fn login(&self) -> Result<TailscaleState, String> {
        let _guard = self.op_lock.lock().await;
        if self.has_broker() {
            if !self.get_state().enabled {
                let res = self
                    .call_broker_rpc(
                        "overlay.set_enabled",
                        json!({ "provider": PROVIDER_ID, "enabled": true }),
                    )
                    .await?;
                self.apply_broker_snapshot(&res);
            }
            if let Ok(mut prev) = self.last_opened_auth_url.lock() {
                prev.clear();
            }
            let existing_url = self.get_state().auth_url;
            if !existing_url.is_empty() && is_allowed_auth_url(&existing_url) {
                if let Ok(mut prev) = self.last_opened_auth_url.lock() {
                    *prev = existing_url.clone();
                }
                let _ = (self.open_external)(&existing_url);
                return Ok(self.get_state());
            }
            let (tx, rx) = oneshot::channel();
            if let Ok(mut w) = self.waiters.lock() {
                w.auth.push(tx);
            }
            let _ = self
                .call_broker_rpc("overlay.login", json!({ "provider": PROVIDER_ID }))
                .await?;
            let _ = tokio::time::timeout(Duration::from_millis(AUTH_TIMEOUT_MS), rx).await;
            return Ok(self.get_state());
        }
        let lp = self.configured_listen_port.lock().map(|g| *g).unwrap_or(0);
        if !self.get_state().enabled {
            self.save_config(true, lp)?;
            if let Ok(mut s) = self.state.lock() {
                s.enabled = true;
                s.error = None;
                let snap = s.clone();
                drop(s);
                (self.on_change)(&snap);
            }
        }
        if self.active.lock().await.is_none() {
            self.start_helper_locked().await?;
        }
        if let Ok(mut prev) = self.last_opened_auth_url.lock() {
            prev.clear();
        }
        let existing_url = self.get_state().auth_url;
        if !existing_url.is_empty() && is_allowed_auth_url(&existing_url) {
            if let Ok(mut prev) = self.last_opened_auth_url.lock() {
                *prev = existing_url.clone();
            }
            let _ = (self.open_external)(&existing_url);
            return Ok(self.get_state());
        }
        let (tx, rx) = oneshot::channel();
        if let Ok(mut w) = self.waiters.lock() {
            w.auth.push(tx);
        }
        let _ = self.send_cmd(&json!({ "type": "login" })).await;
        let _ = tokio::time::timeout(Duration::from_millis(AUTH_TIMEOUT_MS), rx).await;
        Ok(self.get_state())
    }

    pub async fn logout(&self) -> TailscaleState {
        let _guard = self.op_lock.lock().await;
        if let Ok(mut prev) = self.last_opened_auth_url.lock() {
            prev.clear();
        }
        if let Ok(mut s) = self.state.lock() {
            s.wg_port = 0;
            s.wg_port_fallback = false;
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
        }
        let _ = self.send_cmd(&json!({ "type": "logout" })).await;
        self.get_state()
    }

    pub async fn teardown(&self) {
        let _guard = self.op_lock.lock().await;
        self.stop_helper_locked().await;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn validates_tailscale_addresses_ports_hostnames_and_auth_urls() {
        assert!(is_tailscale_cgnat_ipv4("100.64.0.1"));
        assert!(is_tailscale_cgnat_ipv4("100.127.255.254"));
        assert!(!is_tailscale_cgnat_ipv4("100.63.0.1"));
        assert!(is_tailscale_ula_ipv6("[fd7a:115c:a1e0::1]"));
        assert!(!is_tailscale_address("192.168.1.1"));

        assert_eq!(validate_listen_port(None).unwrap(), 0);
        assert_eq!(validate_listen_port(Some(&json!(""))).unwrap(), 0);
        assert_eq!(validate_listen_port(Some(&json!("41642"))).unwrap(), 41642);
        assert!(validate_listen_port(Some(&json!(80))).is_err());
        assert!(validate_listen_port(Some(&json!("abc"))).is_err());

        assert_eq!(format_tailscale_hostname("My-Mac.local"), "My-Mac-sl-server");
        assert!(format_tailscale_hostname(&"a".repeat(80)).len() <= MAX_DNS_LABEL_LENGTH);

        assert!(is_allowed_auth_url("https://login.tailscale.com/a/123"));
        assert!(is_allowed_auth_url("https://tailscale.com/login"));
        assert!(!is_allowed_auth_url("http://login.tailscale.com/a/123"));
        assert!(!is_allowed_auth_url("https://evil.example/tailscale.com"));
    }

    #[test]
    fn processes_tsnet_ndjson_events() {
        let opened = Arc::new(StdMutex::new(Vec::<String>::new()));
        let opened_ref = Arc::clone(&opened);
        let ctrl = TailscaleController::new(
            None,
            std::env::temp_dir().join("sl-ts-unit"),
            "Mac".to_owned(),
            47989,
            Arc::new(move |url| {
                opened_ref.lock().unwrap().push(url.to_owned());
                Ok(())
            }),
            Arc::new(|_| {}),
            Arc::new(|_| {}),
        );

        ctrl.handle_event_line(
            r#"{"type":"status","phase":"running","ip":"100.64.0.5","dnsName":"mac.ts.net","connectionMode":"direct","directIpFamily":"ipv4","wgPort":41642,"wgPortFallback":false}"#,
        );
        let st = ctrl.get_state();
        assert_eq!(st.phase, "running");
        assert_eq!(st.ip, "100.64.0.5");
        assert_eq!(st.direct_ip_family, "ipv4");
        assert_eq!(st.wg_port, 41642);

        ctrl.handle_event_line(r#"{"type":"auth_url","url":"https://evil.example/phish"}"#);
        assert!(opened.lock().unwrap().is_empty());
        assert!(ctrl.get_state().error.is_some());

        ctrl.handle_event_line(r#"{"type":"auth_url","url":"https://login.tailscale.com/a/ok"}"#);
        assert_eq!(opened.lock().unwrap().len(), 1);

        ctrl.handle_event_line(
            r#"{"type":"peers","peers":[{"id":"p1","hostname":"win-sl-server","ip":"100.64.0.9","os":"windows","online":true,"sideLanternHost":true,"basePort":47989,"connectionMode":"relay"}]}"#,
        );
        assert_eq!(ctrl.get_state().peers.len(), 1);
        assert_eq!(ctrl.get_state().peers[0].provider_id, "tailscale");
    }
}
