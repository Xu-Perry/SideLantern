//! Isolated `side-lantern-easytier` NDJSON helper supervisor.
//!
//! Mirrors `desktop/lib/easytier.cjs` and `desktop/lib/providers/easytier-provider.cjs`.
//! Keeps `side-lantern-easytier` (`panic = "abort"`) strictly out-of-process.

use crate::preferences::write_file_atomic;
use crate::tailscale::{
    ActiveTarget, OverlayBrokerRpc, OverlayBrokerSender, OverlayPeer, ProbeResult, WaitDirectResult,
};
use base64::engine::general_purpose::URL_SAFE_NO_PAD;
use base64::Engine;
use rand::rngs::OsRng;
use rand::RngCore;
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::collections::{HashMap, HashSet};
use std::fs;
use std::net::{Ipv4Addr, Ipv6Addr};
use std::path::{Path, PathBuf};
use std::process::Stdio;
use std::sync::{Arc, Mutex as StdMutex};
use std::time::Duration;
use tokio::io::{AsyncBufReadExt, AsyncReadExt, AsyncWriteExt, BufReader};
use tokio::process::Command;
use tokio::sync::{mpsc, oneshot, watch, Mutex};

pub const PROVIDER_ID: &str = "easytier";
pub const DEFAULT_OVERLAY_CIDR: &str = "10.126.126.0/24";
pub const EASYTIER_HOSTNAME_SUFFIX: &str = "-sl-server";
pub const MAX_DNS_LABEL_LENGTH: usize = 63;
pub const DEFAULT_LISTEN_PORT: u16 = 11012;
pub const MIN_CUSTOM_LISTEN_PORT: u16 = 1024;
pub const MAX_CUSTOM_LISTEN_PORT: u16 = 65535;
pub const INVITE_TOKEN_PREFIX: &str = "sl-et://v1/";
pub const RELAY_PREFERENCE_RANK: i32 = 50;
pub const MISSING_PEERS_ERROR: &str =
    "请先填写至少一个 EasyTier 节点地址（如自有轻量云、公网 IP 或 IPv6 节点）";
pub const MISSING_PEERS_FOR_INVITE_ERROR: &str =
    "请先配置至少一个 EasyTier 节点地址，再生成组网口令。";
pub const INVITE_MISSING_PEERS_ERROR: &str =
    "该组网口令未包含节点地址，请先填写至少一个 EasyTier 节点地址，或让对方配置节点后重新复制口令。";
const RPC_TIMEOUT_MS: u64 = 10_000;
const WAIT_DIRECT_DEFAULT_MS: u64 = 1_500;
const WAIT_DIRECT_FALLBACK_GRACE_MS: u64 = 300;
const STOP_GRACE_MS: u64 = 3_000;
const MAX_CONSECUTIVE_RESTARTS: usize = 5;
const RESTART_BACKOFF_INITIAL_MS: u64 = 1_500;
const RESTART_BACKOFF_MAX_MS: u64 = 30_000;

/// Checks whether `address` falls inside the given IPv4 CIDR block.
pub fn is_ipv4_in_cidr(address: &str, cidr: &str) -> bool {
    let Ok(ip) = address.trim().parse::<Ipv4Addr>() else {
        return false;
    };
    let Some((net_str, prefix_str)) = cidr.trim().split_once('/') else {
        return false;
    };
    let Ok(net_ip) = net_str.parse::<Ipv4Addr>() else {
        return false;
    };
    let Ok(prefix) = prefix_str.parse::<u32>() else {
        return false;
    };
    if prefix > 32 {
        return false;
    }
    let mask = if prefix == 0 {
        0u32
    } else {
        u32::MAX << (32 - prefix)
    };
    (u32::from(ip) & mask) == (u32::from(net_ip) & mask)
}

/// Validates a custom EasyTier listen port (`0` = default `11012`, or `1024..=65535`).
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

/// Formats an EasyTier node hostname with the `-sl-server` suffix.
pub fn format_easytier_hostname(raw: &str) -> String {
    let mut trimmed = raw.trim().trim_end_matches('.');
    if trimmed.len() >= 6 && trimmed[trimmed.len() - 6..].eq_ignore_ascii_case(".local") {
        trimmed = &trimmed[..trimmed.len() - 6];
    }
    let base = if trimmed.is_empty() {
        "SideLantern"
    } else {
        trimmed
    };
    let lower = base.to_ascii_lowercase();
    if lower.ends_with(EASYTIER_HOSTNAME_SUFFIX) || lower.ends_with("-sl-desktop") {
        return base.chars().take(MAX_DNS_LABEL_LENGTH).collect();
    }
    let max_prefix = MAX_DNS_LABEL_LENGTH - EASYTIER_HOSTNAME_SUFFIX.len();
    let prefix: String = base.chars().take(max_prefix).collect();
    let prefix = prefix.trim_end_matches('-');
    let final_prefix = if prefix.is_empty() {
        "SideLantern"
    } else {
        prefix
    };
    format!("{final_prefix}{EASYTIER_HOSTNAME_SUFFIX}")
}

/// Generates random EasyTier network credentials (`sl-<16 hex>`, `<32 hex>`).
pub fn generate_credentials() -> (String, String) {
    let mut name_bytes = [0u8; 8];
    let mut secret_bytes = [0u8; 16];
    OsRng.fill_bytes(&mut name_bytes);
    OsRng.fill_bytes(&mut secret_bytes);
    (
        format!("sl-{}", hex::encode(name_bytes)),
        hex::encode(secret_bytes),
    )
}

/// Validates a single EasyTier bootstrap peer URL (`tcp://host:port` or `udp://[ipv6]:port`).
pub fn validate_peer_url(raw_url: &str) -> Result<String, String> {
    let trimmed = raw_url.trim();
    if trimmed.is_empty() {
        return Ok(String::new());
    }
    let parsed = url::Url::parse(trimmed).map_err(|_| {
        format!("节点地址格式无效：「{trimmed}」，请使用例如 tcp://host:11010 或 tcp://[240e:...]:11010 的格式。")
    })?;
    let scheme = parsed.scheme().to_ascii_lowercase();
    if scheme != "tcp" && scheme != "udp" {
        return Err(format!(
            "不支持的节点协议「{scheme}:」，仅支持 tcp:// 或 udp://。"
        ));
    }
    let host = parsed
        .host_str()
        .ok_or_else(|| format!("节点地址缺少主机名：「{trimmed}」。"))?;
    if host.starts_with('[') && host.ends_with(']') {
        let inner = &host[1..host.len() - 1];
        if inner.parse::<Ipv6Addr>().is_err() {
            return Err(format!("IPv6 节点地址无效：「{trimmed}」。"));
        }
    }
    let port = parsed.port().ok_or_else(|| {
        format!("节点地址缺少有效端口：「{trimmed}」，请使用例如 tcp://host:11010 或 tcp://[240e:...]:11010 的格式。")
    })?;
    if port == 0 {
        return Err(format!("节点地址缺少有效端口：「{trimmed}」。"));
    }
    Ok(trimmed.to_owned())
}

/// Normalizes and deduplicates a list or comma/newline-separated string of peer URLs.
pub fn normalize_custom_peers(raw: Option<&Value>) -> Result<Vec<String>, String> {
    let Some(val) = raw else {
        return Ok(Vec::new());
    };
    let items: Vec<String> = match val {
        Value::Null => Vec::new(),
        Value::String(s) => s
            .split([',', '\r', '\n'])
            .map(str::to_owned)
            .collect(),
        Value::Array(arr) => arr
            .iter()
            .map(|item| {
                item.as_str()
                    .map(str::to_owned)
                    .ok_or_else(|| "节点地址格式无效：请填写 tcp:// 或 udp:// 开头的节点地址。".to_owned())
            })
            .collect::<Result<Vec<_>, _>>()?,
        _ => return Err("自定义节点列表格式无效。".to_owned()),
    };
    let mut seen = HashSet::new();
    let mut out = Vec::new();
    for item in items {
        let validated = validate_peer_url(&item)?;
        if validated.is_empty() {
            continue;
        }
        if seen.insert(validated.clone()) {
            out.push(validated);
        }
    }
    Ok(out)
}

fn validate_network_field(value: &str, label: &str, max_len: usize) -> Result<String, String> {
    let trimmed = value.trim();
    if trimmed.is_empty() || trimmed.len() > max_len {
        return Err(format!(
            "组网口令中的{label}长度无效（需为 1–{max_len} 个字符）。"
        ));
    }
    if trimmed.bytes().any(|b| b < 0x20 || b == 0x7f) {
        return Err(format!("组网口令中的{label}包含非法控制字符。"));
    }
    Ok(trimmed.to_owned())
}

#[derive(Debug, Clone, Serialize, Deserialize)]
struct InvitePayload {
    n: String,
    s: String,
    #[serde(default)]
    p: Vec<String>,
}

/// Decoded EasyTier invite token (`sl-et://v1/...`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DecodedInvite {
    pub network_name: String,
    pub network_secret: String,
    pub peers: Vec<String>,
}

/// Encodes network credentials and peer list into a `sl-et://v1/...` invite token.
pub fn encode_invite_token(
    network_name: &str,
    network_secret: &str,
    peers: &[String],
) -> Result<String, String> {
    let n = validate_network_field(network_name, "网络名称", 64)?;
    let s = validate_network_field(network_secret, "网络密钥", 128)?;
    let peers_val = Value::Array(peers.iter().cloned().map(Value::String).collect());
    let normalized = normalize_custom_peers(Some(&peers_val))?;
    if normalized.is_empty() {
        return Err(MISSING_PEERS_FOR_INVITE_ERROR.to_owned());
    }
    let json_bytes = serde_json::to_vec(&InvitePayload {
        n,
        s,
        p: normalized,
    })
    .map_err(|e| format!("无法编码组网口令：{e}"))?;
    Ok(format!(
        "{INVITE_TOKEN_PREFIX}{}",
        URL_SAFE_NO_PAD.encode(json_bytes)
    ))
}

/// Decodes and validates a `sl-et://v1/...` invite token.
pub fn decode_invite_token(raw: &str) -> Result<DecodedInvite, String> {
    let trimmed = raw.trim();
    if trimmed.is_empty() {
        return Err("请输入有效的组网口令（sl-et://v1/...）。".to_owned());
    }
    let Some(body) = trimmed.strip_prefix(INVITE_TOKEN_PREFIX) else {
        return Err("组网口令格式无效：必须以 sl-et://v1/ 开头。".to_owned());
    };
    if body.is_empty()
        || !body
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_')
    {
        return Err("组网口令内容已损坏或包含非法字符。".to_owned());
    }
    let decoded = URL_SAFE_NO_PAD
        .decode(body.as_bytes())
        .map_err(|_| "无法解析组网口令，请确认已完整复制。".to_owned())?;
    let payload: InvitePayload = serde_json::from_slice(&decoded)
        .map_err(|_| "组网口令数据格式不正确。".to_owned())?;
    let network_name = validate_network_field(&payload.n, "网络名称", 64)?;
    let network_secret = validate_network_field(&payload.s, "网络密钥", 128)?;
    let peers_val = Value::Array(payload.p.into_iter().map(Value::String).collect());
    let peers = normalize_custom_peers(Some(&peers_val))?;
    Ok(DecodedInvite {
        network_name,
        network_secret,
        peers,
    })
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

/// EasyTier state snapshot exposed to the renderer under `AppState.easytier`.
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct EasyTierState {
    pub available: bool,
    pub enabled: bool,
    pub hosting_enabled: bool,
    pub disable_upnp: bool,
    pub phase: String,
    pub signaling_connected: bool,
    pub ip: String,
    pub cidr: String,
    pub hostname: String,
    pub connection_mode: String,
    pub direct_ip_family: String,
    pub relay: String,
    pub listen_port: u16,
    pub listen_port_fallback: bool,
    pub custom_listen_port: u16,
    pub network_name: String,
    pub has_credentials: bool,
    pub custom_peers: Vec<String>,
    pub effective_peers: Vec<String>,
    pub peers: Vec<OverlayPeer>,
    pub active_target: Option<ActiveTarget>,
    pub error: Option<String>,
    pub provider_id: String,
    pub display_name: String,
    pub auth_type: String,
    pub self_ip: String,
    pub self_dns_name: String,
}

impl EasyTierState {
    fn new(available: bool, hostname: String, hosting_enabled: bool, disable_upnp: bool) -> Self {
        Self {
            available,
            enabled: false,
            hosting_enabled,
            disable_upnp,
            phase: "stopped".to_owned(),
            signaling_connected: false,
            ip: String::new(),
            cidr: String::new(),
            hostname,
            connection_mode: String::new(),
            direct_ip_family: String::new(),
            relay: String::new(),
            listen_port: 0,
            listen_port_fallback: false,
            custom_listen_port: 0,
            network_name: String::new(),
            has_credentials: false,
            custom_peers: Vec::new(),
            effective_peers: Vec::new(),
            peers: Vec::new(),
            active_target: None,
            error: None,
            provider_id: PROVIDER_ID.to_owned(),
            display_name: "EasyTier".to_owned(),
            auth_type: "shared_secret".to_owned(),
            self_ip: String::new(),
            self_dns_name: String::new(),
        }
    }

    fn reset_runtime(&mut self, clear_error: bool) {
        self.signaling_connected = false;
        self.ip.clear();
        self.cidr.clear();
        self.self_ip.clear();
        self.connection_mode.clear();
        self.direct_ip_family.clear();
        self.relay.clear();
        self.listen_port = 0;
        self.listen_port_fallback = false;
        self.peers.clear();
        self.active_target = None;
        if clear_error {
            self.error = None;
        }
    }
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct EasyTierConfig {
    enabled: bool,
    #[serde(default)]
    network_name: String,
    #[serde(default)]
    network_secret: String,
    #[serde(default)]
    custom_peers: Vec<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    listen_port: Option<u16>,
}

struct PendingWaiters {
    peers: Vec<oneshot::Sender<Vec<OverlayPeer>>>,
    target_ready: HashMap<String, oneshot::Sender<Result<ActiveTarget, String>>>,
    unnamed_target_ready: Vec<oneshot::Sender<Result<ActiveTarget, String>>>,
    target_key: HashMap<String, oneshot::Sender<Result<bool, String>>>,
    unnamed_target_key: Vec<oneshot::Sender<Result<bool, String>>>,
    target_cleared: Vec<oneshot::Sender<bool>>,
    probes: HashMap<String, oneshot::Sender<ProbeResult>>,
    wait_direct: HashMap<String, (String, oneshot::Sender<WaitDirectResult>)>,
}

impl PendingWaiters {
    fn new() -> Self {
        Self {
            peers: Vec::new(),
            target_ready: HashMap::new(),
            unnamed_target_ready: Vec::new(),
            target_key: HashMap::new(),
            unnamed_target_key: Vec::new(),
            target_cleared: Vec::new(),
            probes: HashMap::new(),
            wait_direct: HashMap::new(),
        }
    }

    fn reject_all(&mut self, reason: &str, current_peers: &[OverlayPeer]) {
        for tx in self.peers.drain(..) {
            let _ = tx.send(current_peers.to_vec());
        }
        for (_, tx) in self.target_ready.drain() {
            let _ = tx.send(Err(reason.to_owned()));
        }
        for tx in self.unnamed_target_ready.drain(..) {
            let _ = tx.send(Err(reason.to_owned()));
        }
        for (_, tx) in self.target_key.drain() {
            let _ = tx.send(Err(reason.to_owned()));
        }
        for tx in self.unnamed_target_key.drain(..) {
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

/// Resolves `side-lantern-easytier` from Tauri resources, env override, or dev build path.
pub fn resolve_easytier_binary(resource_dir: Option<&Path>) -> Option<PathBuf> {
    let exe_name = if cfg!(target_os = "windows") {
        "side-lantern-easytier.exe"
    } else {
        "side-lantern-easytier"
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
    if let Ok(env_path) = std::env::var("SIDELANTERN_EASYTIER_BIN") {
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
            .join("easytier")
            .join("bin")
            .join(exe_name),
    );
    candidates.push(
        PathBuf::from("..")
            .join("native")
            .join("easytier")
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
    let rtt_ms = raw
        .get("rttMs")
        .and_then(Value::as_f64)
        .filter(|r| r.is_finite() && *r > 0.0)
        .map(|r| r.round() as u64)
        .unwrap_or(0);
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
        rtt_ms,
    }
}

fn handle_event(
    event: &Value,
    state: &Arc<StdMutex<EasyTierState>>,
    waiters: &Arc<StdMutex<PendingWaiters>>,
    consecutive_restarts: &Arc<StdMutex<usize>>,
    on_change: &Arc<dyn Fn(&EasyTierState) + Send + Sync>,
    on_log: &Arc<dyn Fn(&str) + Send + Sync>,
) {
    let event_type = event
        .get("type")
        .and_then(Value::as_str)
        .filter(|s| !s.is_empty())
        .or_else(|| event.get("event").and_then(Value::as_str))
        .unwrap_or("");
    let req_id = event.get("requestId").and_then(Value::as_str).unwrap_or("");

    match event_type {
        "error" => {
            let message = event
                .get("message")
                .and_then(Value::as_str)
                .filter(|s| !s.is_empty())
                .unwrap_or("EasyTier 发生未知错误。");
            on_log(&format!("[lifecycle] error: {message}"));
            if !req_id.is_empty() {
                if let Ok(mut w) = waiters.lock() {
                    if let Some(tx) = w.target_ready.remove(req_id) {
                        let _ = tx.send(Err(message.to_owned()));
                        return;
                    }
                    if let Some(tx) = w.target_key.remove(req_id) {
                        let _ = tx.send(Err(message.to_owned()));
                        return;
                    }
                    if let Some(tx) = w.probes.remove(req_id) {
                        let _ = tx.send(ProbeResult {
                            ok: false,
                            error: message.to_owned(),
                        });
                        return;
                    }
                }
            }
            if let Ok(mut s) = state.lock() {
                s.error = Some(message.to_owned());
                let snap = s.clone();
                drop(s);
                on_change(&snap);
            }
            if let Ok(mut w) = waiters.lock() {
                for (_, tx) in w.target_ready.drain() {
                    let _ = tx.send(Err(message.to_owned()));
                }
                for tx in w.unnamed_target_ready.drain(..) {
                    let _ = tx.send(Err(message.to_owned()));
                }
                for (_, tx) in w.target_key.drain() {
                    let _ = tx.send(Err(message.to_owned()));
                }
                for tx in w.unnamed_target_key.drain(..) {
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
            let rtt_ms = event
                .get("rttMs")
                .and_then(Value::as_f64)
                .filter(|r| r.is_finite() && *r > 0.0)
                .map(|r| r.round() as u64)
                .unwrap_or(0);
            if !target_ip.is_empty() && !mode.is_empty() {
                if let Ok(mut s) = state.lock() {
                    if let Some(peer) = s.peers.iter_mut().find(|p| p.ip == target_ip) {
                        peer.connection_mode = mode.clone();
                        peer.relay = relay.clone();
                        peer.direct_ip_family = family.clone();
                        if rtt_ms > 0 {
                            peer.rtt_ms = rtt_ms;
                        }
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
                    rtt_ms,
                });
            }
        }
        "target_selected" | "target_ready" => {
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
                "[lifecycle] target_selected targetIp={} basePort={}",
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
                if !req_id.is_empty() {
                    if let Some(tx) = w.target_ready.remove(req_id) {
                        let _ = tx.send(Ok(active));
                        return;
                    }
                }
                for (_, tx) in w.target_ready.drain() {
                    let _ = tx.send(Ok(active.clone()));
                }
                for tx in w.unnamed_target_ready.drain(..) {
                    let _ = tx.send(Ok(active.clone()));
                }
            }
        }
        "target_key_ready" => {
            on_log("[lifecycle] target_key_ready");
            if let Ok(mut w) = waiters.lock() {
                if !req_id.is_empty() {
                    if let Some(tx) = w.target_key.remove(req_id) {
                        let _ = tx.send(Ok(true));
                        return;
                    }
                }
                for (_, tx) in w.target_key.drain() {
                    let _ = tx.send(Ok(true));
                }
                for tx in w.unnamed_target_key.drain(..) {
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
        "state" | "status" => {
            let phase = event
                .get("phase")
                .and_then(Value::as_str)
                .filter(|s| !s.is_empty())
                .unwrap_or("stopped");
            let sig = event
                .get("signalingConnected")
                .and_then(Value::as_bool)
                .unwrap_or(phase == "running");
            let next_ip = event.get("ip").and_then(Value::as_str).unwrap_or("");
            let next_cidr = event.get("cidr").and_then(Value::as_str).unwrap_or("");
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
            let next_relay = if phase == "running" {
                event.get("relay").and_then(Value::as_str).unwrap_or("")
            } else {
                ""
            };
            let next_listen_port =
                if phase == "running" || phase == "starting" || phase == "reconnecting" {
                    event
                        .get("listenPort")
                        .and_then(Value::as_u64)
                        .filter(|&p| (1..=65535).contains(&p))
                        .unwrap_or(0) as u16
                } else {
                    0
                };
            let next_fallback =
                (phase == "running" || phase == "starting" || phase == "reconnecting")
                    && event.get("listenPortFallback").and_then(Value::as_bool) == Some(true);
            if phase == "running" {
                if let Ok(mut c) = consecutive_restarts.lock() {
                    *c = 0;
                }
            }
            let snap = {
                let Ok(mut s) = state.lock() else {
                    return;
                };
                s.phase = phase.to_owned();
                s.signaling_connected = sig;
                s.ip = next_ip.to_owned();
                s.self_ip = next_ip.to_owned();
                s.cidr = next_cidr.to_owned();
                if let Some(h) = event.get("hostname").and_then(Value::as_str).filter(|h| !h.is_empty()) {
                    s.hostname = h.to_owned();
                }
                s.connection_mode = next_mode.to_owned();
                s.direct_ip_family = next_family;
                s.relay = next_relay.to_owned();
                s.listen_port = next_listen_port;
                s.listen_port_fallback = next_fallback;
                if let Some(hosting) = event.get("hostingEnabled").and_then(Value::as_bool) {
                    s.hosting_enabled = hosting;
                }
                if phase == "stopped" {
                    s.peers.clear();
                    s.active_target = None;
                }
                if let Some(msg) = event.get("message").and_then(Value::as_str).filter(|m| !m.is_empty()) {
                    s.error = Some(msg.to_owned());
                } else if phase != "error" {
                    s.error = None;
                }
                s.clone()
            };
            on_log(&format!(
                "[lifecycle] state phase={phase} signaling={sig} ip={} cidr={} listenPort={next_listen_port}{}",
                if next_ip.is_empty() { "-" } else { next_ip },
                if next_cidr.is_empty() { "-" } else { next_cidr },
                if next_fallback { " (fallback)" } else { "" }
            ));
            on_change(&snap);
        }
        _ => {}
    }
}

struct EasyTierRuntimeRefs {
    binary_path: Arc<StdMutex<Option<PathBuf>>>,
    state_dir: PathBuf,
    base_port: Arc<StdMutex<u16>>,
    config: Arc<StdMutex<EasyTierConfig>>,
    state: Arc<StdMutex<EasyTierState>>,
    waiters: Arc<StdMutex<PendingWaiters>>,
    consecutive_restarts: Arc<StdMutex<usize>>,
    restart_cancel_tx: Arc<StdMutex<Option<watch::Sender<bool>>>>,
    active: Arc<Mutex<Option<ActiveChild>>>,
    op_lock: Arc<Mutex<()>>,
    on_change: Arc<dyn Fn(&EasyTierState) + Send + Sync>,
    on_log: Arc<dyn Fn(&str) + Send + Sync>,
    backoff_initial_ms: u64,
    backoff_max_ms: u64,
}

impl EasyTierRuntimeRefs {
    fn cancel_pending_restart(&self) {
        if let Ok(mut guard) = self.restart_cancel_tx.lock() {
            if let Some(tx) = guard.take() {
                let _ = tx.send(true);
            }
        }
    }

    fn spawn_helper(
        &self,
    ) -> std::pin::Pin<Box<dyn std::future::Future<Output = Result<(), String>> + Send + '_>> {
        Box::pin(async move {
        let Some(bin) = self.binary_path.lock().ok().and_then(|g| g.clone()) else {
            return Err("当前环境缺少内置 EasyTier 组件。".to_owned());
        };
        if !bin.is_file() {
            return Err("当前环境缺少内置 EasyTier 组件。".to_owned());
        }
        let cfg = self.config.lock().map_err(|_| "lock poisoned".to_owned())?.clone();
        if !cfg.enabled || cfg.custom_peers.is_empty() {
            return Err(MISSING_PEERS_ERROR.to_owned());
        }
        if self.active.lock().await.is_some() {
            return Ok(());
        }
        fs::create_dir_all(&self.state_dir)
            .map_err(|e| format!("Failed to create EasyTier state directory: {e}"))?;

        let (hostname, hosting_enabled, disable_upnp) = {
            let s = self.state.lock().map_err(|_| "lock poisoned".to_owned())?;
            (s.hostname.clone(), s.hosting_enabled, s.disable_upnp)
        };
        let base_port = self.base_port.lock().map(|g| *g).unwrap_or(47989);
        (self.on_log)(&format!(
            "[lifecycle] starting easytier helper hostname={hostname} basePort={base_port} hosting={hosting_enabled} disableUpnp={disable_upnp} peers={}",
            cfg.custom_peers.len()
        ));

        let registry = crate::managed_process::global_registry();
        if registry.is_shutting_down() {
            return Err("应用正在退出，已取消启动 EasyTier 组件。".to_owned());
        }
        let mut cmd = Command::new(&bin);
        crate::platform_windows::hide_tokio_window(&mut cmd);
        cmd.stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped());
        let mut child = cmd
            .spawn()
            .map_err(|e| format!("无法启动 EasyTier 组件：{e}"))?;
        let child_pid = child.id();
        let child_instance_id = child_pid.map(|pid| {
            registry
                .register(
                    pid,
                    crate::managed_process::ManagedChildKind::Easytier,
                    Some(bin.clone()),
                    None,
                )
                .instance_id
        });
        if let (Some(pid), Some(instance_id)) = (child_pid, child_instance_id) {
            if registry.is_shutting_down() {
                let _ = child.start_kill();
                registry.unregister(pid, instance_id);
                return Err("应用正在退出，已取消启动 EasyTier 组件。".to_owned());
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
        let restarts_out = Arc::clone(&self.consecutive_restarts);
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
                        &restarts_out,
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

        // Register active handle BEFORE spawning exit_task so exit_task can never
        // observe `active == None` and leave a dead ActiveChild stuck in `active`.
        *self.active.lock().await = Some(ActiveChild {
            cmd_tx: cmd_tx.clone(),
            stop_tx: Some(stop_tx),
            exited_rx,
        });

        let refs = self.clone_refs();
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
            (refs.on_log)(&format!("[lifecycle] exit status={code_desc} stopping={stopping}"));
            *refs.active.lock().await = None;
            let mut schedule_delay_ms: Option<u64> = None;
            let snap = {
                let mut s = refs.state.lock().unwrap();
                s.reset_runtime(stopping);
                if stopping {
                    s.phase = "stopped".to_owned();
                } else {
                    s.phase = "error".to_owned();
                    s.error = Some(format!("EasyTier 服务意外退出（{code_desc}）。"));
                    let should_restart = refs
                        .config
                        .lock()
                        .map(|c| c.enabled && !c.custom_peers.is_empty())
                        .unwrap_or(false);
                    if should_restart {
                        let attempt = refs
                            .consecutive_restarts
                            .lock()
                            .map(|mut c| {
                                let next = *c;
                                if next < MAX_CONSECUTIVE_RESTARTS {
                                    *c = next + 1;
                                }
                                next
                            })
                            .unwrap_or(MAX_CONSECUTIVE_RESTARTS);
                        if attempt < MAX_CONSECUTIVE_RESTARTS {
                            let delay_ms = (refs
                                .backoff_initial_ms
                                .saturating_mul(1u64 << attempt))
                            .min(refs.backoff_max_ms);
                            (refs.on_log)(&format!(
                                "[lifecycle] scheduling helper restart #{}/{} in {delay_ms}ms",
                                attempt + 1,
                                MAX_CONSECUTIVE_RESTARTS
                            ));
                            schedule_delay_ms = Some(delay_ms);
                        } else {
                            (refs.on_log)(&format!(
                                "[lifecycle] max consecutive restarts ({MAX_CONSECUTIVE_RESTARTS}) reached; not restarting automatically"
                            ));
                        }
                    }
                }
                s.clone()
            };
            if let Ok(mut w) = refs.waiters.lock() {
                w.reject_all("EasyTier 服务已停止。", &snap.peers);
            }
            (refs.on_change)(&snap);
            if let Some(delay_ms) = schedule_delay_ms {
                refs.cancel_pending_restart();
                let (cancel_tx, mut cancel_rx) = watch::channel(false);
                if let Ok(mut guard) = refs.restart_cancel_tx.lock() {
                    *guard = Some(cancel_tx);
                }
                let restart_refs = refs.clone_refs();
                tokio::spawn(async move {
                    let canceled = tokio::select! {
                        _ = cancel_rx.changed() => true,
                        _ = tokio::time::sleep(Duration::from_millis(delay_ms)) => false,
                    };
                    if canceled {
                        return;
                    }
                    // Serialize with set_enabled/set_custom_peers/teardown to close the TOCTOU window.
                    let _op_guard = restart_refs.op_lock.lock().await;
                    if *cancel_rx.borrow() {
                        return;
                    }
                    let still_enabled = restart_refs
                        .config
                        .lock()
                        .map(|c| c.enabled && !c.custom_peers.is_empty())
                        .unwrap_or(false);
                    if still_enabled && restart_refs.active.lock().await.is_none() {
                        let _ = restart_refs.spawn_helper().await;
                    }
                });
            }
            let _ = exited_tx.send(true);
        });

        let mut start_cmd = json!({
            "type": "start",
            "networkName": cfg.network_name,
            "networkSecret": cfg.network_secret,
            "peers": cfg.custom_peers,
            "hostname": hostname,
            "basePort": base_port,
            "hostingEnabled": hosting_enabled,
            "stateDir": self.state_dir.display().to_string(),
        });
        if let Some(lp) = cfg.listen_port.filter(|&p| p > 0) {
            start_cmd["listenPort"] = json!(lp);
        }
        if disable_upnp {
            start_cmd["disableUpnp"] = json!(true);
        }
        let _ = cmd_tx.send(start_cmd.to_string());

        if let Ok(mut s) = self.state.lock() {
            s.phase = "starting".to_owned();
            s.signaling_connected = false;
            s.listen_port = 0;
            s.listen_port_fallback = false;
            s.error = None;
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
        }
        Ok(())
        })
    }

    fn clone_refs(&self) -> Self {
        Self {
            binary_path: Arc::clone(&self.binary_path),
            state_dir: self.state_dir.clone(),
            base_port: Arc::clone(&self.base_port),
            config: Arc::clone(&self.config),
            state: Arc::clone(&self.state),
            waiters: Arc::clone(&self.waiters),
            consecutive_restarts: Arc::clone(&self.consecutive_restarts),
            restart_cancel_tx: Arc::clone(&self.restart_cancel_tx),
            active: Arc::clone(&self.active),
            op_lock: Arc::clone(&self.op_lock),
            on_change: Arc::clone(&self.on_change),
            on_log: Arc::clone(&self.on_log),
            backoff_initial_ms: self.backoff_initial_ms,
            backoff_max_ms: self.backoff_max_ms,
        }
    }
}

/// Supervises the standalone `side-lantern-easytier` process over NDJSON stdin/stdout.
pub struct EasyTierController {
    binary_path: Arc<StdMutex<Option<PathBuf>>>,
    broker: StdMutex<Option<OverlayBrokerSender>>,
    broker_rpc: StdMutex<Option<OverlayBrokerRpc>>,
    state_dir: PathBuf,
    config_file: PathBuf,
    base_port: Arc<StdMutex<u16>>,
    config: Arc<StdMutex<EasyTierConfig>>,
    state: Arc<StdMutex<EasyTierState>>,
    waiters: Arc<StdMutex<PendingWaiters>>,
    consecutive_restarts: Arc<StdMutex<usize>>,
    restart_cancel_tx: Arc<StdMutex<Option<watch::Sender<bool>>>>,
    active: Arc<Mutex<Option<ActiveChild>>>,
    op_lock: Arc<Mutex<()>>,
    on_change: Arc<dyn Fn(&EasyTierState) + Send + Sync>,
    on_log: Arc<dyn Fn(&str) + Send + Sync>,
    backoff_initial_ms: StdMutex<u64>,
    backoff_max_ms: StdMutex<u64>,
}

impl EasyTierController {
    pub fn new(
        binary_path: Option<PathBuf>,
        state_dir: PathBuf,
        hostname: String,
        base_port: u16,
        disable_upnp: bool,
        on_change: Arc<dyn Fn(&EasyTierState) + Send + Sync>,
        on_log: Arc<dyn Fn(&str) + Send + Sync>,
    ) -> Self {
        let available = binary_path.as_ref().is_some_and(|p| p.is_file());
        let formatted_hostname = format_easytier_hostname(&hostname);
        let config_file = state_dir.join("config.json");
        Self {
            binary_path: Arc::new(StdMutex::new(binary_path)),
            broker: StdMutex::new(None),
            broker_rpc: StdMutex::new(None),
            state_dir,
            config_file,
            base_port: Arc::new(StdMutex::new(base_port)),
            config: Arc::new(StdMutex::new(EasyTierConfig::default())),
            state: Arc::new(StdMutex::new(EasyTierState::new(
                available,
                formatted_hostname,
                true,
                disable_upnp,
            ))),
            waiters: Arc::new(StdMutex::new(PendingWaiters::new())),
            consecutive_restarts: Arc::new(StdMutex::new(0)),
            restart_cancel_tx: Arc::new(StdMutex::new(None)),
            active: Arc::new(Mutex::new(None)),
            op_lock: Arc::new(Mutex::new(())),
            on_change,
            on_log,
            backoff_initial_ms: StdMutex::new(RESTART_BACKOFF_INITIAL_MS),
            backoff_max_ms: StdMutex::new(RESTART_BACKOFF_MAX_MS),
        }
    }

    fn runtime_refs(&self) -> EasyTierRuntimeRefs {
        EasyTierRuntimeRefs {
            binary_path: Arc::clone(&self.binary_path),
            state_dir: self.state_dir.clone(),
            base_port: Arc::clone(&self.base_port),
            config: Arc::clone(&self.config),
            state: Arc::clone(&self.state),
            waiters: Arc::clone(&self.waiters),
            consecutive_restarts: Arc::clone(&self.consecutive_restarts),
            restart_cancel_tx: Arc::clone(&self.restart_cancel_tx),
            active: Arc::clone(&self.active),
            op_lock: Arc::clone(&self.op_lock),
            on_change: Arc::clone(&self.on_change),
            on_log: Arc::clone(&self.on_log),
            backoff_initial_ms: self
                .backoff_initial_ms
                .lock()
                .map(|g| *g)
                .unwrap_or(RESTART_BACKOFF_INITIAL_MS),
            backoff_max_ms: self
                .backoff_max_ms
                .lock()
                .map(|g| *g)
                .unwrap_or(RESTART_BACKOFF_MAX_MS),
        }
    }

    /// Updates the resolved `side-lantern-easytier` binary path (e.g. from Tauri `resource_dir`).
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

    #[cfg(all(test, unix))]
    fn set_backoff_for_test(&self, initial_ms: u64, max_ms: u64) {
        if let Ok(mut g) = self.backoff_initial_ms.lock() {
            *g = initial_ms;
        }
        if let Ok(mut g) = self.backoff_max_ms.lock() {
            *g = max_ms;
        }
    }

    pub fn get_state(&self) -> EasyTierState {
        self.state
            .lock()
            .map(|s| s.clone())
            .unwrap_or_else(|_| EasyTierState::new(false, "SideLantern".to_owned(), true, false))
    }

    /// Returns `true` when `address` belongs to EasyTier's active CIDR, self IP, or peer list.
    pub fn matches_address(&self, address: &str) -> bool {
        let trimmed = address.trim();
        if trimmed.is_empty() {
            return false;
        }
        let s = self.get_state();
        let active_cidr = if s.cidr.is_empty() {
            DEFAULT_OVERLAY_CIDR
        } else {
            &s.cidr
        };
        if is_ipv4_in_cidr(trimmed, active_cidr)
            || is_ipv4_in_cidr(trimmed, DEFAULT_OVERLAY_CIDR)
        {
            return true;
        }
        if !s.ip.is_empty() && s.ip.eq_ignore_ascii_case(trimmed) {
            return true;
        }
        s.peers.iter().any(|p| p.ip.eq_ignore_ascii_case(trimmed))
    }

    /// Processes a single raw NDJSON event line (useful for deterministic unit tests).
    pub fn handle_event_line(&self, line: &str) {
        if let Ok(event) = serde_json::from_str::<Value>(line.trim()) {
            handle_event(
                &event,
                &self.state,
                &self.waiters,
                &self.consecutive_restarts,
                &self.on_change,
                &self.on_log,
            );
        }
    }

    fn sync_config_to_state(&self) {
        let Ok(cfg) = self.config.lock() else {
            return;
        };
        if let Ok(mut s) = self.state.lock() {
            s.enabled = cfg.enabled;
            s.network_name = cfg.network_name.clone();
            s.has_credentials = !cfg.network_name.is_empty() && !cfg.network_secret.is_empty();
            s.custom_peers = cfg.custom_peers.clone();
            s.effective_peers = cfg.custom_peers.clone();
            s.custom_listen_port = cfg.listen_port.unwrap_or(0);
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
        }
    }

    fn save_config(&self, cfg: &EasyTierConfig) -> Result<(), String> {
        let bytes = serde_json::to_vec_pretty(cfg)
            .map_err(|e| format!("Failed to serialize EasyTier config: {e}"))?;
        // write_file_atomic creates the temp file with mode 0600 on Unix before renaming.
        write_file_atomic(&self.config_file, &bytes)
    }

    fn load_config(&self) -> EasyTierConfig {
        let Ok(raw) = fs::read_to_string(&self.config_file) else {
            return EasyTierConfig::default();
        };
        let Ok(parsed) = serde_json::from_str::<Value>(&raw) else {
            return EasyTierConfig::default();
        };
        let custom_peers = normalize_custom_peers(parsed.get("customPeers")).unwrap_or_default();
        let listen_port = validate_listen_port(parsed.get("listenPort")).unwrap_or(0);
        EasyTierConfig {
            enabled: parsed.get("enabled").and_then(Value::as_bool) == Some(true),
            network_name: parsed
                .get("networkName")
                .and_then(Value::as_str)
                .unwrap_or("")
                .trim()
                .to_owned(),
            network_secret: parsed
                .get("networkSecret")
                .and_then(Value::as_str)
                .unwrap_or("")
                .trim()
                .to_owned(),
            custom_peers,
            listen_port: (listen_port > 0).then_some(listen_port),
        }
    }

    fn ensure_credentials(&self) -> bool {
        let Ok(mut cfg) = self.config.lock() else {
            return false;
        };
        if cfg.network_name.is_empty() || cfg.network_secret.is_empty() {
            let (name, secret) = generate_credentials();
            if cfg.network_name.is_empty() {
                cfg.network_name = name;
            }
            if cfg.network_secret.is_empty() {
                cfg.network_secret = secret;
            }
            return true;
        }
        false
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
            &self.consecutive_restarts,
            &self.on_change,
            &self.on_log,
        );
    }

    /// Hydrates controller state from a `SideLanternService` `attach` snapshot.
    pub fn apply_broker_snapshot(&self, snap: &Value) {
        let available = snap.get("available").and_then(Value::as_bool).unwrap_or(true);
        let enabled = snap.get("enabled").and_then(Value::as_bool).unwrap_or(false);
        let listen_port = snap.get("listenPort").and_then(Value::as_u64).unwrap_or(0) as u16;
        let network_name = snap
            .get("networkName")
            .and_then(Value::as_str)
            .unwrap_or("")
            .to_owned();
        let has_credentials = snap
            .get("hasCredentials")
            .and_then(Value::as_bool)
            .unwrap_or(false);
        let custom_peers: Vec<String> = snap
            .get("customPeers")
            .and_then(Value::as_array)
            .map(|arr| {
                arr.iter()
                    .filter_map(Value::as_str)
                    .map(str::to_owned)
                    .collect()
            })
            .unwrap_or_default();
        if let Ok(mut cfg) = self.config.lock() {
            cfg.enabled = enabled;
            cfg.listen_port = (listen_port > 0).then_some(listen_port);
            if !network_name.is_empty() {
                cfg.network_name = network_name.clone();
            }
            cfg.custom_peers = custom_peers.clone();
        }
        let changed_snap = {
            let Ok(mut s) = self.state.lock() else {
                return;
            };
            s.available = available;
            s.enabled = enabled;
            s.custom_listen_port = listen_port;
            s.network_name = network_name;
            s.has_credentials = has_credentials;
            s.custom_peers = custom_peers.clone();
            s.effective_peers = custom_peers;
            if let Some(hosting) = snap.get("hostingEnabled").and_then(Value::as_bool) {
                s.hosting_enabled = hosting;
            }
            if let Some(du) = snap.get("disableUpnp").and_then(Value::as_bool) {
                s.disable_upnp = du;
            }
            if let Some(phase) = snap.get("phase").and_then(Value::as_str) {
                s.phase = phase.to_owned();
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

    pub async fn load(&self) -> EasyTierState {
        let _guard = self.op_lock.lock().await;
        if self.has_broker() {
            return self.get_state();
        }
        let mut cfg = self.load_config();
        let mut dirty = false;
        if cfg.enabled && cfg.custom_peers.is_empty() {
            cfg.enabled = false;
            dirty = true;
        }
        if dirty {
            let _ = self.save_config(&cfg);
        }
        if let Ok(mut g) = self.config.lock() {
            *g = cfg.clone();
        }
        self.sync_config_to_state();
        let available = self.state.lock().map(|s| s.available).unwrap_or(false);
        if cfg.enabled && available {
            let _ = self.start_helper_locked().await;
        }
        self.get_state()
    }

    async fn start_helper_locked(&self) -> Result<(), String> {
        self.runtime_refs().cancel_pending_restart();
        if self.ensure_credentials() {
            let updated = self.config.lock().map_err(|_| "lock poisoned".to_owned())?.clone();
            self.save_config(&updated)?;
            self.sync_config_to_state();
        }
        self.runtime_refs().spawn_helper().await
    }

    async fn stop_helper_locked(&self) {
        self.runtime_refs().cancel_pending_restart();
        if let Ok(mut c) = self.consecutive_restarts.lock() {
            *c = 0;
        }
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
            w.reject_all("EasyTier 服务已停止。", &snap.peers);
        }
        (self.on_change)(&snap);
    }

    async fn restart_if_enabled_locked(&self) -> Result<(), String> {
        let (enabled, has_peers, available) = {
            let cfg = self.config.lock().map_err(|_| "lock poisoned".to_owned())?;
            let avail = self.state.lock().map(|s| s.available).unwrap_or(false);
            (cfg.enabled, !cfg.custom_peers.is_empty(), avail)
        };
        if !enabled {
            return Ok(());
        }
        self.stop_helper_locked().await;
        if available && has_peers {
            self.start_helper_locked().await?;
        }
        Ok(())
    }

    pub async fn set_enabled(&self, enabled: bool) -> Result<EasyTierState, String> {
        let _guard = self.op_lock.lock().await;
        if self.has_broker() {
            let peers_empty = self
                .config
                .lock()
                .map_err(|_| "lock poisoned".to_owned())?
                .custom_peers
                .is_empty();
            if enabled && peers_empty {
                return Err(MISSING_PEERS_ERROR.to_owned());
            }
            let res = self
                .call_broker_rpc(
                    "overlay.set_enabled",
                    json!({ "provider": PROVIDER_ID, "enabled": enabled }),
                )
                .await?;
            self.apply_broker_snapshot(&res);
            return Ok(self.get_state());
        }
        {
            let mut cfg = self.config.lock().map_err(|_| "lock poisoned".to_owned())?;
            if enabled && cfg.custom_peers.is_empty() {
                return Err(MISSING_PEERS_ERROR.to_owned());
            }
            cfg.enabled = enabled;
        }
        if enabled {
            self.ensure_credentials();
        }
        let cfg = self.config.lock().map_err(|_| "lock poisoned".to_owned())?.clone();
        self.save_config(&cfg)?;
        self.sync_config_to_state();
        if let Ok(mut s) = self.state.lock() {
            s.error = None;
        }
        if enabled {
            self.start_helper_locked().await?;
        } else {
            self.stop_helper_locked().await;
        }
        Ok(self.get_state())
    }

    pub async fn set_hosting(&self, enabled: bool, override_base_port: Option<u16>) -> EasyTierState {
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

    /// Updates `disableUpnp` (wired to `remoteOnlyMode`) and restarts the running helper when changed.
    pub async fn set_disable_upnp(&self, disable_upnp: bool) -> Result<EasyTierState, String> {
        let _guard = self.op_lock.lock().await;
        let changed = {
            let mut s = self.state.lock().map_err(|_| "lock poisoned".to_owned())?;
            let changed = s.disable_upnp != disable_upnp;
            s.disable_upnp = disable_upnp;
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
            changed
        };
        if self.has_broker() {
            return Ok(self.get_state());
        }
        if changed && self.active.lock().await.is_some() {
            self.restart_if_enabled_locked().await?;
        }
        Ok(self.get_state())
    }

    /// Returns `true` when changing `disableUpnp` will restart the running EasyTier helper.
    pub fn will_restart_for_disable_upnp(&self, disable_upnp: bool) -> bool {
        let s = self.get_state();
        s.enabled && s.phase != "stopped" && s.disable_upnp != disable_upnp
    }

    pub async fn get_invite_token(&self) -> Result<String, String> {
        let _guard = self.op_lock.lock().await;
        if self.has_broker() {
            let res = self.call_broker_rpc("easytier.get_invite", json!({})).await?;
            return res
                .get("token")
                .and_then(Value::as_str)
                .filter(|s| !s.is_empty())
                .map(str::to_owned)
                .ok_or_else(|| MISSING_PEERS_FOR_INVITE_ERROR.to_owned());
        }
        let peers_empty = self
            .config
            .lock()
            .map_err(|_| "lock poisoned".to_owned())?
            .custom_peers
            .is_empty();
        if peers_empty {
            return Err(MISSING_PEERS_FOR_INVITE_ERROR.to_owned());
        }
        if self.ensure_credentials() {
            let cfg = self.config.lock().map_err(|_| "lock poisoned".to_owned())?.clone();
            self.save_config(&cfg)?;
            self.sync_config_to_state();
        }
        let cfg = self.config.lock().map_err(|_| "lock poisoned".to_owned())?.clone();
        encode_invite_token(&cfg.network_name, &cfg.network_secret, &cfg.custom_peers)
    }

    pub async fn import_invite_token(&self, raw_token: &str) -> Result<EasyTierState, String> {
        let _guard = self.op_lock.lock().await;
        let decoded = decode_invite_token(raw_token)?;
        let available = self.state.lock().map(|s| s.available).unwrap_or(false);
        let (changed, cfg) = {
            let mut cfg = self.config.lock().map_err(|_| "lock poisoned".to_owned())?;
            let next_peers = if decoded.peers.is_empty() {
                cfg.custom_peers.clone()
            } else {
                decoded.peers
            };
            if next_peers.is_empty() {
                return Err(INVITE_MISSING_PEERS_ERROR.to_owned());
            }
            let changed = cfg.network_name != decoded.network_name
                || cfg.network_secret != decoded.network_secret
                || cfg.custom_peers != next_peers;
            cfg.network_name = decoded.network_name;
            cfg.network_secret = decoded.network_secret;
            cfg.custom_peers = next_peers;
            if available {
                cfg.enabled = true;
            }
            (changed, cfg.clone())
        };
        if self.has_broker() {
            let res = self
                .call_broker_rpc(
                    "easytier.set_config",
                    json!({
                        "networkName": cfg.network_name,
                        "networkSecret": cfg.network_secret,
                        "customPeers": cfg.custom_peers,
                        "enabled": cfg.enabled,
                        "listenPort": cfg.listen_port.unwrap_or(0),
                    }),
                )
                .await?;
            self.apply_broker_snapshot(&res);
            return Ok(self.get_state());
        }
        self.save_config(&cfg)?;
        self.sync_config_to_state();
        if cfg.enabled && (changed || self.active.lock().await.is_none()) {
            self.restart_if_enabled_locked().await?;
        }
        Ok(self.get_state())
    }

    pub async fn regenerate_credentials(&self) -> Result<EasyTierState, String> {
        let _guard = self.op_lock.lock().await;
        if self.has_broker() {
            let res = self.call_broker_rpc("easytier.regenerate", json!({})).await?;
            self.apply_broker_snapshot(&res);
            return Ok(self.get_state());
        }
        let (name, secret) = generate_credentials();
        let cfg = {
            let mut cfg = self.config.lock().map_err(|_| "lock poisoned".to_owned())?;
            cfg.network_name = name;
            cfg.network_secret = secret;
            cfg.clone()
        };
        self.save_config(&cfg)?;
        self.sync_config_to_state();
        self.restart_if_enabled_locked().await?;
        Ok(self.get_state())
    }

    pub async fn set_custom_peers(&self, raw_peers: Option<&Value>) -> Result<EasyTierState, String> {
        let _guard = self.op_lock.lock().await;
        let normalized = normalize_custom_peers(raw_peers)?;
        if normalized.is_empty() {
            let cfg = {
                let mut cfg = self.config.lock().map_err(|_| "lock poisoned".to_owned())?;
                cfg.custom_peers.clear();
                cfg.enabled = false;
                cfg.clone()
            };
            if self.has_broker() {
                let res = self
                    .call_broker_rpc(
                        "easytier.set_config",
                        json!({
                            "customPeers": [],
                            "enabled": false,
                        }),
                    )
                    .await?;
                self.apply_broker_snapshot(&res);
                return Ok(self.get_state());
            }
            self.save_config(&cfg)?;
            self.sync_config_to_state();
            self.stop_helper_locked().await;
            return Ok(self.get_state());
        }
        let (changed, enabled, cfg) = {
            let mut cfg = self.config.lock().map_err(|_| "lock poisoned".to_owned())?;
            let changed = cfg.custom_peers != normalized;
            cfg.custom_peers = normalized;
            (changed, cfg.enabled, cfg.clone())
        };
        if self.has_broker() {
            let res = self
                .call_broker_rpc(
                    "easytier.set_config",
                    json!({
                        "customPeers": cfg.custom_peers,
                    }),
                )
                .await?;
            self.apply_broker_snapshot(&res);
            return Ok(self.get_state());
        }
        self.save_config(&cfg)?;
        self.sync_config_to_state();
        if enabled && (changed || self.active.lock().await.is_none()) {
            self.restart_if_enabled_locked().await?;
        }
        Ok(self.get_state())
    }

    pub async fn set_listen_port(&self, raw: Option<&Value>) -> Result<EasyTierState, String> {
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
        let (changed, cfg) = {
            let mut cfg = self.config.lock().map_err(|_| "lock poisoned".to_owned())?;
            let changed = cfg.listen_port.unwrap_or(0) != next_port;
            cfg.listen_port = (next_port > 0).then_some(next_port);
            (changed, cfg.clone())
        };
        self.save_config(&cfg)?;
        self.sync_config_to_state();
        if changed {
            self.restart_if_enabled_locked().await?;
        }
        Ok(self.get_state())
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
                error: "EasyTier 未连接。".to_owned(),
            };
        }
        let req_id = random_req_id();
        let (tx, rx) = oneshot::channel();
        if let Ok(mut w) = self.waiters.lock() {
            w.probes.insert(req_id.clone(), tx);
        }
        if !self
            .send_cmd(&json!({
                "type": "probe_host",
                "requestId": req_id,
                "targetIp": target_ip,
                "basePort": base_port,
                "timeoutMs": timeout_ms,
            }))
            .await
        {
            if let Ok(mut w) = self.waiters.lock() {
                w.probes.remove(&req_id);
            }
            return ProbeResult {
                ok: false,
                error: "EasyTier 服务不可用。".to_owned(),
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
                    error: "EasyTier 探测超时。".to_owned(),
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
            "type": "warmup_peers",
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
                rtt_ms: peer.map(|p| p.rtt_ms).unwrap_or(0),
            }
        };
        if ip.is_empty() || state.phase != "running" {
            return current();
        }
        let existing = current();
        if existing.connection_mode == "direct" {
            return existing;
        }
        let wait_ms = if timeout_ms == 0 {
            WAIT_DIRECT_DEFAULT_MS
        } else {
            timeout_ms.min(3000)
        };
        let req_id = random_req_id();
        let (tx, rx) = oneshot::channel();
        if let Ok(mut w) = self.waiters.lock() {
            w.wait_direct.insert(req_id.clone(), (ip.clone(), tx));
        }
        if !self
            .send_cmd(&json!({
                "type": "wait_for_direct",
                "requestId": req_id,
                "targetIp": ip,
                "timeoutMs": wait_ms,
            }))
            .await
        {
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
            return Err("EasyTier 未连接，无法建立跨网代理通道。".to_owned());
        }
        let req_id = random_req_id();
        let (tx, rx) = oneshot::channel();
        if let Ok(mut w) = self.waiters.lock() {
            w.target_ready.insert(req_id.clone(), tx);
        }
        let mut payload = json!({
            "type": "select_target",
            "requestId": req_id,
            "targetIp": target_ip,
            "basePort": base_port,
        });
        if let Some(key) = ri_key_hex.filter(|k| !k.is_empty()) {
            payload["riKeyHex"] = json!(key);
        }
        if !self.send_cmd(&payload).await {
            if let Ok(mut w) = self.waiters.lock() {
                w.target_ready.remove(&req_id);
            }
            return Err("EasyTier 服务不可用。".to_owned());
        }
        tokio::time::timeout(Duration::from_millis(RPC_TIMEOUT_MS), rx)
            .await
            .map_err(|_| "建立 EasyTier 代理通道超时。".to_owned())?
            .map_err(|_| "EasyTier 服务已停止。".to_owned())?
    }

    pub async fn set_target_rtsp_key(&self, ri_key_hex: &str) -> Result<bool, String> {
        let _guard = self.op_lock.lock().await;
        if self.get_state().phase != "running" {
            return Err("EasyTier 未连接，无法设置 RTSP 加密密钥。".to_owned());
        }
        let req_id = random_req_id();
        let (tx, rx) = oneshot::channel();
        if let Ok(mut w) = self.waiters.lock() {
            w.target_key.insert(req_id.clone(), tx);
        }
        if !self
            .send_cmd(&json!({
                "type": "set_target_rtsp_key",
                "requestId": req_id,
                "riKeyHex": ri_key_hex,
            }))
            .await
        {
            if let Ok(mut w) = self.waiters.lock() {
                w.target_key.remove(&req_id);
            }
            return Err("EasyTier 服务不可用。".to_owned());
        }
        tokio::time::timeout(Duration::from_millis(RPC_TIMEOUT_MS), rx)
            .await
            .map_err(|_| "设置 EasyTier RTSP 加密密钥超时。".to_owned())?
            .map_err(|_| "EasyTier 服务已停止。".to_owned())?
    }

    pub async fn clear_target(&self) -> EasyTierState {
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

    pub async fn teardown(&self) {
        let _guard = self.op_lock.lock().await;
        self.stop_helper_locked().await;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn validates_invite_tokens_peers_ports_and_cidr() {
        assert!(is_ipv4_in_cidr("10.126.126.5", DEFAULT_OVERLAY_CIDR));
        assert!(!is_ipv4_in_cidr("192.168.1.5", DEFAULT_OVERLAY_CIDR));

        assert_eq!(validate_listen_port(None).unwrap(), 0);
        assert_eq!(validate_listen_port(Some(&json!(11012))).unwrap(), 11012);
        assert!(validate_listen_port(Some(&json!(999))).is_err());

        let peers = vec!["tcp://relay.example.com:11010".to_owned()];
        let token = encode_invite_token("sl-abc123", "secret-xyz", &peers).unwrap();
        assert!(token.starts_with(INVITE_TOKEN_PREFIX));
        let decoded = decode_invite_token(&token).unwrap();
        assert_eq!(decoded.network_name, "sl-abc123");
        assert_eq!(decoded.network_secret, "secret-xyz");
        assert_eq!(decoded.peers, peers);

        assert!(decode_invite_token("invalid://abc").is_err());
        assert!(validate_peer_url("http://bad:11010").is_err());
        assert!(validate_peer_url("tcp://missingport").is_err());
        assert!(validate_peer_url("udp://[240e::1]:11010").is_ok());

        let norm = normalize_custom_peers(Some(&json!("tcp://a:11010, tcp://a:11010\ntcp://b:11010"))).unwrap();
        assert_eq!(norm, vec!["tcp://a:11010", "tcp://b:11010"]);
    }

    #[test]
    fn handles_easytier_ndjson_events_and_disable_upnp_flag() {
        let ctrl = EasyTierController::new(
            None,
            std::env::temp_dir().join("sl-et-unit"),
            "Mac".to_owned(),
            47989,
            true,
            Arc::new(|_| {}),
            Arc::new(|_| {}),
        );
        assert!(ctrl.get_state().disable_upnp);

        ctrl.handle_event_line(
            r#"{"type":"state","phase":"running","signalingConnected":true,"ip":"10.126.126.2","cidr":"10.126.126.0/24","connectionMode":"direct","directIpFamily":"ipv6","listenPort":11012}"#,
        );
        let st = ctrl.get_state();
        assert_eq!(st.phase, "running");
        assert_eq!(st.ip, "10.126.126.2");
        assert_eq!(st.listen_port, 11012);
        assert!(ctrl.matches_address("10.126.126.99"));

        ctrl.handle_event_line(
            r#"{"type":"peers","peers":[{"id":"et-1","hostname":"desk-sl-server","ip":"10.126.126.3","os":"windows","online":true,"sideLanternHost":true,"basePort":47989,"connectionMode":"direct","directIpFamily":"ipv4","rttMs":18.6}]}"#,
        );
        let st = ctrl.get_state();
        assert_eq!(st.peers.len(), 1);
        assert_eq!(st.peers[0].rtt_ms, 19);
    }

    #[cfg(unix)]
    #[tokio::test]
    async fn schedules_backoff_restart_on_crash_cancels_cleanly_and_protects_config_mode() {
        use std::os::unix::fs::PermissionsExt;
        let dir = std::env::temp_dir().join(format!(
            "sl-et-backoff-{}",
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        fs::create_dir_all(&dir).unwrap();
        let counter_file = dir.join("starts.log");
        let script = dir.join("fake-easytier.sh");
        fs::write(
            &script,
            format!(
                "#!/bin/sh\necho x >> '{}'\nexit 1\n",
                counter_file.display()
            ),
        )
        .unwrap();
        fs::set_permissions(&script, fs::Permissions::from_mode(0o755)).unwrap();

        let ctrl = EasyTierController::new(
            Some(script),
            dir.clone(),
            "Mac".to_owned(),
            47989,
            false,
            Arc::new(|_| {}),
            Arc::new(|_| {}),
        );
        ctrl.set_backoff_for_test(40, 200);
        ctrl.set_custom_peers(Some(&json!(["tcp://relay.example.com:11010"])))
            .await
            .unwrap();
        // Verify config.json has strict 0600 permissions on Unix.
        let mode = fs::metadata(dir.join("config.json"))
            .unwrap()
            .permissions()
            .mode()
            & 0o777;
        assert_eq!(mode, 0o600);

        ctrl.set_enabled(true).await.unwrap();
        let deadline = std::time::Instant::now() + Duration::from_millis(3000);
        let mut count_before_stop = 0usize;
        while std::time::Instant::now() < deadline {
            count_before_stop = fs::read_to_string(&counter_file)
                .unwrap_or_default()
                .lines()
                .count();
            if count_before_stop >= 2 {
                break;
            }
            tokio::time::sleep(Duration::from_millis(20)).await;
        }
        assert!(
            count_before_stop >= 2,
            "expected backoff restart after unexpected exit within 3000ms, got {count_before_stop} start(s)"
        );

        ctrl.set_enabled(false).await.unwrap();
        let count_at_stop = fs::read_to_string(&counter_file)
            .unwrap_or_default()
            .lines()
            .count();
        tokio::time::sleep(Duration::from_millis(200)).await;
        let count_after_wait = fs::read_to_string(&counter_file)
            .unwrap_or_default()
            .lines()
            .count();
        assert_eq!(
            count_after_wait, count_at_stop,
            "disabling EasyTier must cancel any pending backoff restart"
        );
        let _ = fs::remove_dir_all(&dir);
    }
}
