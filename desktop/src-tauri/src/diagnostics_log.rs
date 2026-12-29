//! Bounded rotating diagnostics logs, secret redaction, and diagnostic bundle export.
//!
//! Mirrors `desktop/lib/diagnostics-log.cjs`.

use chrono::{DateTime, NaiveDateTime, Utc};
use regex::Regex;
use serde::{Deserialize, Serialize};
use serde_json::{json, Map, Value};
use std::collections::HashMap;
use std::fs::{self, File, OpenOptions};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::sync::{Mutex, OnceLock};

/// Maximum size per log file before rotating to `.1` (2 MiB × 2 files).
pub const DEFAULT_MAX_LOG_BYTES: u64 = 2 * 1024 * 1024;
/// Maximum tail bytes read from any single log file.
pub const READ_TAIL_WINDOW_BYTES: u64 = 512 * 1024;
/// Managed log sources written directly by SideLantern.
pub const MANAGED_SOURCES: &[&str] = &["desktop", "player", "tsnet", "easytier"];
/// All log sources exposed to the diagnostics viewer and export bundle.
pub const LOG_SOURCES: &[&str] = &["desktop", "player", "tsnet", "easytier", "sunshine"];
/// Maximum number of mesh peers included in exported summaries.
pub const MAX_SUMMARY_PEERS: usize = 32;
/// Maximum length of a single summary string field.
pub const MAX_SUMMARY_FIELD_LENGTH: usize = 256;
/// Maximum endpoint strings kept per summarized peer.
pub const MAX_PEER_ENDPOINTS: usize = 8;

const PEER_ENDPOINT_FIELDS: &[&str] = &[
    "endpoint",
    "directEndpoint",
    "relayEndpoint",
    "directAddress",
    "relayAddress",
];

struct RedactPatterns {
    begin_pem: Regex,
    end_pem: Regex,
    pem_block: Regex,
    pem_header: Regex,
    pem_footer: Regex,
    rikey_kv: Regex,
    rikey_json: Regex,
    rikey_hex_kv: Regex,
    password_json: Regex,
    password_kv: Regex,
    pin_kv: Regex,
    pin_json: Regex,
    auth_header: Regex,
    network_secret_json: Regex,
    network_secret_quoted: Regex,
    network_secret_bare: Regex,
    easytier_invite: Regex,
    iso_ts: Regex,
    sunshine_ts: Regex,
}

fn patterns() -> &'static RedactPatterns {
    static PATTERNS: OnceLock<RedactPatterns> = OnceLock::new();
    PATTERNS.get_or_init(|| RedactPatterns {
        begin_pem: Regex::new(r"-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----").unwrap(),
        end_pem: Regex::new(r"-----END [A-Z0-9 ]*PRIVATE KEY-----").unwrap(),
        pem_block: Regex::new(
            r"(?s)-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----.*?-----END [A-Z0-9 ]*PRIVATE KEY-----",
        )
        .unwrap(),
        pem_header: Regex::new(r"-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----.*").unwrap(),
        pem_footer: Regex::new(r"-----END [A-Z0-9 ]*PRIVATE KEY-----.*").unwrap(),
        rikey_kv: Regex::new(r"(?i)(\brikey\s*=\s*)[0-9a-fA-F]+").unwrap(),
        rikey_json: Regex::new(r#"(?i)("riKeyHex"\s*:\s*")((?:\\.|[^"\\])*)(")"#).unwrap(),
        rikey_hex_kv: Regex::new(r"(?i)(\briKeyHex\s*[:=]\s*)[0-9a-fA-F]{8,}").unwrap(),
        password_json: Regex::new(r#"(?i)("password"\s*:\s*")((?:\\.|[^"\\])*)(")"#).unwrap(),
        password_kv: Regex::new(r#"(?i)(\bpassword\s*=\s*)([^\s&;,'"]+)"#).unwrap(),
        pin_kv: Regex::new(r"(?i)(\bpin\s*=\s*)\d+").unwrap(),
        pin_json: Regex::new(r#"(?i)("pin"\s*:\s*")\d+(")"#).unwrap(),
        auth_header: Regex::new(r#"(?i)(\bAuthorization\s*:\s*(?:Basic|Bearer)\s+)[^\s"']+"#)
            .unwrap(),
        network_secret_json: Regex::new(r#"(?i)("network_?secret"\s*:\s*")((?:\\.|[^"\\])*)(")"#)
            .unwrap(),
        network_secret_quoted: Regex::new(
            r#"(?i)(\bnetwork_?secret\s*[:=]\s*)"(?:\\.|[^"\\\r\n])*""#,
        )
        .unwrap(),
        network_secret_bare: Regex::new(r#"(?i)(\bnetwork_?secret\s*[:=]\s*)[^\s&;,'"]+"#)
            .unwrap(),
        easytier_invite: Regex::new(r"sl-et://v1/[A-Za-z0-9_-]+").unwrap(),
        iso_ts: Regex::new(r"^\[(\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(?:\.\d+)?Z)\]").unwrap(),
        sunshine_ts: Regex::new(r"^\[(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}(?:\.\d+)?)\]").unwrap(),
    })
}

/// Maximum length (in Unicode scalar values) kept for a logged Rust panic payload.
pub const MAX_PANIC_PAYLOAD_CHARS: usize = 240;

/// Formats a single-line, length-bounded Rust panic report suitable for `desktop.log`.
pub fn format_panic_log_line(
    thread_name: &str,
    location: Option<(&str, u32)>,
    payload: &str,
) -> String {
    let safe_thread: String = thread_name
        .chars()
        .map(|c| if c == '\r' || c == '\n' { ' ' } else { c })
        .take(64)
        .collect();
    let thread_label = if safe_thread.trim().is_empty() {
        "unnamed"
    } else {
        safe_thread.trim()
    };
    let loc = match location {
        Some((file, line)) => format!("{file}:{line}"),
        None => "unknown".to_owned(),
    };
    let flattened: String = payload
        .chars()
        .map(|c| if c == '\r' || c == '\n' { ' ' } else { c })
        .collect();
    let trimmed = flattened.trim();
    let msg = if trimmed.chars().count() > MAX_PANIC_PAYLOAD_CHARS {
        let mut s: String = trimmed.chars().take(MAX_PANIC_PAYLOAD_CHARS).collect();
        s.push_str("...");
        s
    } else if trimmed.is_empty() {
        "<empty>".to_owned()
    } else {
        trimmed.to_owned()
    };
    format!("rust panic (thread={thread_label}, location={loc}): {msg}")
}

/// Redacts private keys, session keys, passwords, PINs, auth headers, and EasyTier invites.
pub fn redact_log_line(input: &str) -> String {
    let p = patterns();
    let mut s = p.pem_block.replace_all(input, "[REDACTED PRIVATE KEY]").into_owned();
    s = p.pem_header.replace_all(&s, "[REDACTED PRIVATE KEY]").into_owned();
    s = p.pem_footer.replace_all(&s, "[REDACTED PRIVATE KEY]").into_owned();
    s = p.rikey_kv.replace_all(&s, "${1}[REDACTED]").into_owned();
    s = p.rikey_json.replace_all(&s, "${1}[REDACTED]${3}").into_owned();
    s = p.rikey_hex_kv.replace_all(&s, "${1}[REDACTED]").into_owned();
    s = p.password_json.replace_all(&s, "${1}[REDACTED]${3}").into_owned();
    s = p.password_kv.replace_all(&s, "${1}[REDACTED]").into_owned();
    s = p.pin_kv.replace_all(&s, "${1}[REDACTED]").into_owned();
    s = p.pin_json.replace_all(&s, "${1}[REDACTED]${2}").into_owned();
    s = p.auth_header.replace_all(&s, "${1}[REDACTED]").into_owned();
    s = p.network_secret_json.replace_all(&s, "${1}[REDACTED]${3}").into_owned();
    s = p.network_secret_quoted.replace_all(&s, "${1}\"[REDACTED]\"").into_owned();
    s = p.network_secret_bare.replace_all(&s, "${1}[REDACTED]").into_owned();
    s = p.easytier_invite.replace_all(&s, "sl-et://v1/[REDACTED]").into_owned();
    s
}

#[derive(Debug, Default)]
struct PemState {
    in_private_key: bool,
}

fn sanitize_line_sequence(lines: &[&str], state: &mut PemState) -> Vec<String> {
    let p = patterns();
    let mut out = Vec::with_capacity(lines.len());
    for &raw_line in lines {
        if state.in_private_key {
            if p.end_pem.is_match(raw_line) {
                state.in_private_key = false;
            }
            continue;
        }
        if p.begin_pem.is_match(raw_line) {
            if !p.end_pem.is_match(raw_line) {
                state.in_private_key = true;
            }
            out.push(redact_log_line(raw_line));
            continue;
        }
        out.push(redact_log_line(raw_line));
    }
    out
}

fn redact_summary_string(value: Option<&Value>, max_len: usize) -> String {
    let Some(text) = value.and_then(Value::as_str) else {
        return String::new();
    };
    let normalized: String = text
        .chars()
        .map(|c| if matches!(c, '\r' | '\n' | '\t') { ' ' } else { c })
        .collect();
    let trimmed = normalized.trim();
    if trimmed.is_empty() {
        return String::new();
    }
    redact_log_line(trimmed).chars().take(max_len).collect()
}

fn redact_summary_value(value: &Value) -> Value {
    match value {
        Value::String(s) => Value::String(redact_log_line(s)),
        Value::Array(items) => Value::Array(items.iter().map(redact_summary_value).collect()),
        Value::Object(map) => {
            let mut out = Map::with_capacity(map.len());
            for (k, v) in map {
                out.insert(redact_log_line(k), redact_summary_value(v));
            }
            Value::Object(out)
        }
        other => other.clone(),
    }
}

/// Summarizes and redacts mesh peers, sorting online peers first and bounding count/fields.
pub fn summarize_mesh_peers(peers: &[Value], limit: usize) -> Vec<Value> {
    let bounded = limit.clamp(1, MAX_SUMMARY_PEERS);
    let mut ordered: Vec<(usize, &Value)> = peers
        .iter()
        .enumerate()
        .filter(|(_, p)| p.is_object())
        .collect();
    ordered.sort_by(|(ia, a), (ib, b)| {
        let oa = a.get("online").and_then(Value::as_bool).unwrap_or(false);
        let ob = b.get("online").and_then(Value::as_bool).unwrap_or(false);
        ob.cmp(&oa).then_with(|| ia.cmp(ib))
    });

    ordered
        .into_iter()
        .take(bounded)
        .filter_map(|(_, peer)| {
            let obj = peer.as_object()?;
            let hostname = redact_summary_string(obj.get("hostname"), MAX_SUMMARY_FIELD_LENGTH);
            let dns_name = redact_summary_string(obj.get("dnsName"), MAX_SUMMARY_FIELD_LENGTH);
            let id = redact_summary_string(obj.get("id"), MAX_SUMMARY_FIELD_LENGTH);
            let ip = redact_summary_string(obj.get("ip"), MAX_SUMMARY_FIELD_LENGTH);
            let explicit_name = redact_summary_string(obj.get("name"), MAX_SUMMARY_FIELD_LENGTH);
            let name = if !explicit_name.is_empty() {
                explicit_name
            } else if !hostname.is_empty() {
                hostname.clone()
            } else if !dns_name.is_empty() {
                dns_name
            } else if !id.is_empty() {
                id
            } else {
                ip.clone()
            };
            let connection_mode = redact_summary_string(obj.get("connectionMode"), 32);
            let base_port = obj
                .get("basePort")
                .and_then(Value::as_u64)
                .unwrap_or(0);
            let direct = obj
                .get("direct")
                .and_then(Value::as_bool)
                .unwrap_or_else(|| connection_mode.eq_ignore_ascii_case("direct"));

            let mut summary = Map::new();
            summary.insert("name".to_owned(), Value::String(name));
            summary.insert("hostname".to_owned(), Value::String(hostname));
            summary.insert("ip".to_owned(), Value::String(ip));
            summary.insert(
                "online".to_owned(),
                Value::Bool(obj.get("online").and_then(Value::as_bool).unwrap_or(false)),
            );
            summary.insert("basePort".to_owned(), json!(base_port));
            summary.insert("connectionMode".to_owned(), Value::String(connection_mode));
            summary.insert("direct".to_owned(), Value::Bool(direct));
            summary.insert(
                "relay".to_owned(),
                Value::String(redact_summary_string(obj.get("relay"), MAX_SUMMARY_FIELD_LENGTH)),
            );
            summary.insert(
                "directIpFamily".to_owned(),
                Value::String(
                    redact_summary_string(obj.get("directIpFamily"), 16).to_lowercase(),
                ),
            );
            if let Some(is_host) = obj.get("sideLanternHost").and_then(Value::as_bool) {
                summary.insert("sideLanternHost".to_owned(), Value::Bool(is_host));
            }
            if let Some(rtt) = obj.get("rttMs").and_then(Value::as_f64) {
                if rtt.is_finite() && rtt > 0.0 {
                    summary.insert("rttMs".to_owned(), json!(rtt.round() as u64));
                }
            }
            for &field in PEER_ENDPOINT_FIELDS {
                let value = redact_summary_string(obj.get(field), MAX_SUMMARY_FIELD_LENGTH);
                if !value.is_empty() {
                    summary.insert(field.to_owned(), Value::String(value));
                }
            }
            if let Some(arr) = obj.get("endpoints").and_then(Value::as_array) {
                let endpoints: Vec<Value> = arr
                    .iter()
                    .map(|item| redact_summary_string(Some(item), MAX_SUMMARY_FIELD_LENGTH))
                    .filter(|s| !s.is_empty())
                    .take(MAX_PEER_ENDPOINTS)
                    .map(Value::String)
                    .collect();
                if !endpoints.is_empty() {
                    summary.insert("endpoints".to_owned(), Value::Array(endpoints));
                }
            }
            Some(Value::Object(summary))
        })
        .collect()
}

/// Builds a bounded diagnostic report summary object from an application state snapshot.
pub fn build_diagnostics_summary(snapshot: &Value, runtime: &Value) -> Value {
    let remote = snapshot.get("remoteAccess").unwrap_or(&Value::Null);
    let easytier = snapshot.get("easytier").unwrap_or(&Value::Null);
    let ts_peers = remote
        .get("peers")
        .and_then(Value::as_array)
        .map(Vec::as_slice)
        .unwrap_or(&[]);
    let et_peers = easytier
        .get("peers")
        .and_then(Value::as_array)
        .map(Vec::as_slice)
        .unwrap_or(&[]);

    json!({
        "appVersion": runtime.get("appVersion").or_else(|| snapshot.get("version")).and_then(Value::as_str).unwrap_or(""),
        "platform": runtime.get("platform").and_then(Value::as_str).unwrap_or(std::env::consts::OS),
        "arch": runtime.get("arch").and_then(Value::as_str).unwrap_or(std::env::consts::ARCH),
        "packaged": runtime.get("packaged").and_then(Value::as_bool).unwrap_or(false),
        "hostPhase": snapshot.get("phase").and_then(Value::as_str).unwrap_or(""),
        "hostRecoveryStatus": snapshot.pointer("/recovery/status").and_then(Value::as_str).unwrap_or(""),
        "hostPort": snapshot.get("hostPort").and_then(Value::as_u64).unwrap_or(0),
        "allowRemoteControl": snapshot.get("allowRemoteControl").and_then(Value::as_bool).unwrap_or(false),
        "tailscalePhase": remote.get("phase").and_then(Value::as_str).unwrap_or("stopped"),
        "tailscaleMode": remote.get("connectionMode").and_then(Value::as_str).unwrap_or(""),
        "tailscalePeerCount": ts_peers.len(),
        "tailscalePeers": summarize_mesh_peers(ts_peers, MAX_SUMMARY_PEERS),
        "easytierPhase": easytier.get("phase").and_then(Value::as_str).unwrap_or("stopped"),
        "easytierMode": easytier.get("connectionMode").and_then(Value::as_str).unwrap_or(""),
        "easytierIp": easytier.get("ip").and_then(Value::as_str).unwrap_or(""),
        "easytierListenPort": easytier.get("listenPort").and_then(Value::as_u64).unwrap_or(0),
        "easytierPeerCount": et_peers.len(),
        "easytierPeers": summarize_mesh_peers(et_peers, MAX_SUMMARY_PEERS),
        "playerPhase": snapshot.pointer("/player/phase").and_then(Value::as_str).unwrap_or("idle"),
        "clientResolution": snapshot.pointer("/clientSettings/resolution").cloned().unwrap_or(Value::Null),
        "clientFps": snapshot.pointer("/clientSettings/fps").cloned().unwrap_or(Value::Null),
        "clientBitrateKbps": snapshot.pointer("/clientSettings/bitrateKbps").cloned().unwrap_or(Value::Null),
        "clientCodec": snapshot.pointer("/clientSettings/codec").cloned().unwrap_or(Value::Null),
    })
}

fn rotate_file(file_path: &Path, backup_path: &Path) {
    let _ = fs::remove_file(backup_path);
    if fs::rename(file_path, backup_path).is_err() {
        let _ = OpenOptions::new()
            .write(true)
            .truncate(true)
            .open(file_path);
    }
}

/// Synchronous bounded rotating file writer (2 files × `max_bytes`), used for `engine-console.log`.
pub struct BoundedLogWriter {
    file_path: PathBuf,
    backup_path: PathBuf,
    max_bytes: u64,
    file: Option<File>,
    current_size: u64,
}

impl BoundedLogWriter {
    /// Creates a new rotating writer at `file_path`.
    pub fn new(file_path: impl Into<PathBuf>, max_bytes: u64) -> Self {
        let path = file_path.into();
        let mut backup = path.as_os_str().to_os_string();
        backup.push(".1");
        Self {
            file_path: path,
            backup_path: PathBuf::from(backup),
            max_bytes: max_bytes.max(256),
            file: None,
            current_size: 0,
        }
    }

    /// Returns current active file size in bytes.
    pub fn size(&self) -> u64 {
        self.current_size
    }

    fn rotate_open(&mut self) -> std::io::Result<()> {
        self.file = None;
        rotate_file(&self.file_path, &self.backup_path);
        self.current_size = 0;
        self.file = Some(
            OpenOptions::new()
                .create(true)
                .append(true)
                .open(&self.file_path)?,
        );
        Ok(())
    }

    fn ensure_open(&mut self) -> std::io::Result<()> {
        if self.file.is_some() {
            return Ok(());
        }
        if let Some(parent) = self.file_path.parent() {
            fs::create_dir_all(parent)?;
        }
        let existing_size = fs::metadata(&self.file_path)
            .map(|m| if m.is_file() { m.len() } else { 0 })
            .unwrap_or(0);
        if existing_size >= self.max_bytes {
            return self.rotate_open();
        }
        self.current_size = existing_size;
        self.file = Some(
            OpenOptions::new()
                .create(true)
                .append(true)
                .open(&self.file_path)?,
        );
        Ok(())
    }

    /// Writes `chunk`, rotating to `.1` before exceeding `max_bytes`.
    pub fn write(&mut self, chunk: &[u8]) -> std::io::Result<()> {
        if chunk.is_empty() {
            return Ok(());
        }
        self.ensure_open()?;
        let payload = if chunk.len() as u64 > self.max_bytes {
            if self.current_size > 0 {
                self.rotate_open()?;
            }
            let start = chunk.len() - self.max_bytes as usize;
            &chunk[start..]
        } else {
            if self.current_size > 0 && self.current_size + chunk.len() as u64 > self.max_bytes {
                self.rotate_open()?;
            }
            chunk
        };
        if let Some(file) = self.file.as_mut() {
            file.write_all(payload)?;
            self.current_size += payload.len() as u64;
        }
        Ok(())
    }

    /// Flushes and closes the underlying file handle.
    pub fn close(&mut self) {
        self.file = None;
    }
}

fn extract_timestamp_ms(line: &str) -> Option<i64> {
    let p = patterns();
    if let Some(caps) = p.iso_ts.captures(line) {
        if let Ok(dt) = DateTime::parse_from_rfc3339(&caps[1]) {
            return Some(dt.timestamp_millis());
        }
    }
    if let Some(caps) = p.sunshine_ts.captures(line) {
        let raw = &caps[1];
        for fmt in ["%Y-%m-%d %H:%M:%S%.f", "%Y-%m-%d %H:%M:%S"] {
            if let Ok(naive) = NaiveDateTime::parse_from_str(raw, fmt) {
                return Some(naive.and_utc().timestamp_millis());
            }
        }
    }
    None
}

fn read_tail_lines(file_path: &Path, max_lines: usize) -> Vec<String> {
    let Ok(meta) = fs::metadata(file_path) else {
        return Vec::new();
    };
    if !meta.is_file() || meta.len() == 0 {
        return Vec::new();
    }
    let content = if meta.len() > READ_TAIL_WINDOW_BYTES {
        let Ok(mut file) = File::open(file_path) else {
            return Vec::new();
        };
        if file
            .seek(SeekFrom::Start(meta.len() - READ_TAIL_WINDOW_BYTES))
            .is_err()
        {
            return Vec::new();
        }
        let mut buf = Vec::with_capacity(READ_TAIL_WINDOW_BYTES as usize);
        if file.read_to_end(&mut buf).is_err() {
            return Vec::new();
        }
        let text = String::from_utf8_lossy(&buf).into_owned();
        match text.find('\n') {
            Some(pos) => text[pos + 1..].to_owned(),
            None => text,
        }
    } else {
        let Ok(bytes) = fs::read(file_path) else {
            return Vec::new();
        };
        String::from_utf8_lossy(&bytes).into_owned()
    };

    let mut raw_lines: Vec<&str> = content.split('\n').map(|l| l.trim_end_matches('\r')).collect();
    if raw_lines.last().copied() == Some("") {
        raw_lines.pop();
    }
    let mut pem_state = PemState::default();
    let sanitized = sanitize_line_sequence(&raw_lines, &mut pem_state);
    if sanitized.len() > max_lines {
        sanitized[sanitized.len() - max_lines..].to_vec()
    } else {
        sanitized
    }
}

/// Single log line returned by `get_logs`.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct LogEntry {
    pub source: String,
    pub text: String,
}

/// Snapshot returned by `get_logs`.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct LogSnapshot {
    pub entries: Vec<LogEntry>,
    pub sources: Vec<String>,
}

/// Result returned by `export_diagnostic_bundle`.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct ExportBundleResult {
    pub file_path: String,
    pub bytes: usize,
}

struct SourceState {
    partial: String,
    pem: PemState,
}

/// Thread-safe rotating diagnostics logger managing `desktop`, `player`, `tsnet`, and `easytier`.
pub struct DiagnosticsLog {
    logs_directory: PathBuf,
    sunshine_log_file: PathBuf,
    engine_console_log_file: PathBuf,
    max_bytes: u64,
    states: Mutex<HashMap<String, SourceState>>,
}

impl DiagnosticsLog {
    /// Creates a new logger rooted under `data_directory`.
    pub fn new(data_directory: impl Into<PathBuf>, max_bytes: u64) -> Self {
        let dir = data_directory.into();
        let mut states = HashMap::new();
        for &src in MANAGED_SOURCES {
            states.insert(
                src.to_owned(),
                SourceState {
                    partial: String::new(),
                    pem: PemState::default(),
                },
            );
        }
        #[cfg(target_os = "windows")]
        let (sunshine_log_file, engine_console_log_file) = {
            let machine_host = std::env::var("ProgramData")
                .ok()
                .map(|pd| PathBuf::from(pd).join("SideLantern").join("host"))
                .filter(|p| p.is_dir());
            if let Some(host_root) = machine_host {
                (
                    host_root.join("config").join("sunshine.log"),
                    host_root.join("logs").join("engine-console.log"),
                )
            } else {
                (
                    dir.join("host").join("config").join("sunshine.log"),
                    dir.join("host").join("logs").join("engine-console.log"),
                )
            }
        };
        #[cfg(not(target_os = "windows"))]
        let (sunshine_log_file, engine_console_log_file) = (
            dir.join("host").join("config").join("sunshine.log"),
            dir.join("host").join("logs").join("engine-console.log"),
        );
        Self {
            logs_directory: dir.join("logs"),
            sunshine_log_file,
            engine_console_log_file,
            max_bytes: max_bytes.max(256),
            states: Mutex::new(states),
        }
    }

    /// Returns the `<data_directory>/logs` path.
    pub fn logs_directory(&self) -> &Path {
        &self.logs_directory
    }

    fn normalize_source(source: &str) -> &'static str {
        MANAGED_SOURCES
            .iter()
            .copied()
            .find(|&s| s == source)
            .unwrap_or("desktop")
    }

    fn log_path(&self, source: &str) -> PathBuf {
        self.logs_directory.join(format!("{source}.log"))
    }

    fn write_lines(&self, source: &str, lines: &[String]) {
        if lines.is_empty() {
            return;
        }
        let timestamp = Utc::now().to_rfc3339_opts(chrono::SecondsFormat::Millis, true);
        let mut payload = String::new();
        for line in lines {
            payload.push('[');
            payload.push_str(&timestamp);
            payload.push_str("] ");
            payload.push_str(line);
            payload.push('\n');
        }
        let _ = fs::create_dir_all(&self.logs_directory);
        let log_file = self.log_path(source);
        let backup_file = self.logs_directory.join(format!("{source}.log.1"));
        let current_size = fs::metadata(&log_file).map(|m| m.len()).unwrap_or(0);
        if current_size > 0 && current_size + payload.len() as u64 > self.max_bytes {
            rotate_file(&log_file, &backup_file);
        }
        if let Ok(mut file) = OpenOptions::new().create(true).append(true).open(&log_file) {
            let _ = file.write_all(payload.as_bytes());
        }
    }

    /// Appends one or more lines (redacted and timestamped) to `source`.
    pub fn append(&self, source: &str, text: &str) {
        let target = Self::normalize_source(source);
        let raw_lines: Vec<&str> = text
            .split('\n')
            .map(|l| l.trim_end_matches('\r'))
            .filter(|l| !l.is_empty())
            .collect();
        if raw_lines.is_empty() {
            return;
        }
        let Ok(mut guard) = self.states.lock() else {
            return;
        };
        let state = guard.entry(target.to_owned()).or_insert_with(|| SourceState {
            partial: String::new(),
            pem: PemState::default(),
        });
        let clean = sanitize_line_sequence(&raw_lines, &mut state.pem);
        self.write_lines(target, &clean);
    }

    /// Appends a streaming chunk, buffering incomplete trailing lines until `\n` or 8 KiB.
    pub fn append_chunk(&self, source: &str, chunk: &str) {
        if chunk.is_empty() {
            return;
        }
        let target = Self::normalize_source(source);
        let Ok(mut guard) = self.states.lock() else {
            return;
        };
        let state = guard.entry(target.to_owned()).or_insert_with(|| SourceState {
            partial: String::new(),
            pem: PemState::default(),
        });
        state.partial.push_str(chunk);

        let mut complete: Vec<String> = Vec::new();
        while let Some(idx) = state.partial.find('\n') {
            let line = state.partial[..idx].trim_end_matches('\r').to_owned();
            state.partial.drain(..=idx);
            if !line.is_empty() {
                complete.push(line);
            }
        }
        if state.partial.len() > 8192 {
            let overflow = std::mem::take(&mut state.partial);
            complete.push(overflow);
        }
        if !complete.is_empty() {
            let refs: Vec<&str> = complete.iter().map(String::as_str).collect();
            let clean = sanitize_line_sequence(&refs, &mut state.pem);
            self.write_lines(target, &clean);
        }
    }

    fn read_single_source(&self, source: &str, limit: usize) -> Vec<String> {
        if source == "sunshine" {
            let mut console_lines = read_tail_lines(&self.engine_console_log_file, limit);
            if console_lines.len() < limit {
                let mut rotated_path = self.engine_console_log_file.as_os_str().to_os_string();
                rotated_path.push(".1");
                let mut prev = read_tail_lines(Path::new(&rotated_path), limit - console_lines.len());
                prev.append(&mut console_lines);
                console_lines = prev;
            }
            let mut main_lines = read_tail_lines(&self.sunshine_log_file, limit);
            main_lines.append(&mut console_lines);
            if main_lines.len() > limit {
                main_lines[main_lines.len() - limit..].to_vec()
            } else {
                main_lines
            }
        } else {
            let log_file = self.log_path(source);
            let backup_file = self.logs_directory.join(format!("{source}.log.1"));
            let mut lines = read_tail_lines(&log_file, limit);
            if lines.len() < limit {
                let mut prev = read_tail_lines(&backup_file, limit - lines.len());
                prev.append(&mut lines);
                lines = prev;
            }
            if let Ok(guard) = self.states.lock() {
                if let Some(state) = guard.get(source) {
                    let trailing = state.partial.trim();
                    if !trailing.is_empty() && !state.pem.in_private_key {
                        let mut tmp_pem = PemState::default();
                        lines.extend(sanitize_line_sequence(&[trailing], &mut tmp_pem));
                    }
                }
            }
            if lines.len() > limit {
                lines[lines.len() - limit..].to_vec()
            } else {
                lines
            }
        }
    }

    /// Reads up to `max_lines` (clamped `1..=2000`) from a single source or merged `"all"`.
    pub fn read_logs(&self, source: Option<&str>, max_lines: Option<usize>) -> LogSnapshot {
        let limit = max_lines.unwrap_or(200).clamp(1, 2000);
        let requested = source.unwrap_or("all");
        let normalized = if requested == "all" || LOG_SOURCES.contains(&requested) {
            requested
        } else {
            "all"
        };
        let sources: Vec<String> = LOG_SOURCES.iter().map(|&s| s.to_owned()).collect();

        if normalized != "all" {
            let entries = self
                .read_single_source(normalized, limit)
                .into_iter()
                .map(|text| LogEntry {
                    source: normalized.to_owned(),
                    text,
                })
                .collect();
            return LogSnapshot { entries, sources };
        }

        let mut merged: Vec<(Option<i64>, usize, usize, LogEntry)> = Vec::new();
        for (source_order, &src) in LOG_SOURCES.iter().enumerate() {
            let mut last_ts: Option<i64> = None;
            for (idx, text) in self.read_single_source(src, limit).into_iter().enumerate() {
                if let Some(ts) = extract_timestamp_ms(&text) {
                    last_ts = Some(ts);
                }
                merged.push((
                    last_ts,
                    source_order,
                    idx,
                    LogEntry {
                        source: src.to_owned(),
                        text,
                    },
                ));
            }
        }
        merged.sort_by(|a, b| match (a.0, b.0) {
            (Some(ta), Some(tb)) if ta != tb => ta.cmp(&tb),
            (Some(_), None) => std::cmp::Ordering::Greater,
            (None, Some(_)) => std::cmp::Ordering::Less,
            _ => a.1.cmp(&b.1).then_with(|| a.2.cmp(&b.2)),
        });

        let start = merged.len().saturating_sub(limit);
        let entries = merged.into_iter().skip(start).map(|(_, _, _, e)| e).collect();
        LogSnapshot { entries, sources }
    }

    /// Exports a redacted plain-text diagnostic report to `target_file`.
    pub fn export_diagnostic_bundle(
        &self,
        target_file: &Path,
        summary: &Value,
        max_lines_per_source: usize,
    ) -> Result<ExportBundleResult, String> {
        let limit = max_lines_per_source.clamp(1, 2000);
        let mut header_lines = vec![
            "=== SideLantern Diagnostic Report ===".to_owned(),
            format!(
                "Generated: {}",
                Utc::now().to_rfc3339_opts(chrono::SecondsFormat::Millis, true)
            ),
        ];
        if let Some(obj) = summary.as_object() {
            for (k, v) in obj {
                if v.is_null() {
                    continue;
                }
                let formatted = match v {
                    Value::String(s) if s.is_empty() => continue,
                    Value::String(s) => redact_log_line(s),
                    Value::Object(_) | Value::Array(_) => {
                        serde_json::to_string(&redact_summary_value(v)).unwrap_or_default()
                    }
                    other => redact_log_line(&other.to_string()),
                };
                header_lines.push(format!("{}: {}", redact_log_line(k), formatted));
            }
        }

        let mut blocks = vec![header_lines.join("\n")];
        for &src in LOG_SOURCES {
            let lines: Vec<String> = self
                .read_single_source(src, limit)
                .into_iter()
                .map(|l| redact_log_line(&l))
                .collect();
            let body = if lines.is_empty() {
                "(no entries)".to_owned()
            } else {
                lines.join("\n")
            };
            blocks.push(format!("\n=== [{src}] ({} lines) ===\n{body}", lines.len()));
        }
        let report = format!("{}\n", blocks.join("\n"));
        if let Some(parent) = target_file.parent() {
            fs::create_dir_all(parent)
                .map_err(|e| format!("Failed to create export directory: {e}"))?;
        }
        fs::write(target_file, report.as_bytes())
            .map_err(|e| format!("Failed to write diagnostic bundle: {e}"))?;
        Ok(ExportBundleResult {
            file_path: target_file.display().to_string(),
            bytes: report.len(),
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{SystemTime, UNIX_EPOCH};

    fn temp_dir(label: &str) -> PathBuf {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-diag-test-{label}-{nanos}"));
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn redacts_secrets_tokens_and_pem_blocks() {
        let line = "rikey=deadbeef password=hunter2 pin=1234 Authorization: Bearer tok123 network_secret=\"abc\" sl-et://v1/XYZ_123";
        let redacted = redact_log_line(line);
        assert!(!redacted.contains("deadbeef"));
        assert!(!redacted.contains("hunter2"));
        assert!(!redacted.contains("1234"));
        assert!(!redacted.contains("tok123"));
        assert!(!redacted.contains("\"abc\""));
        assert!(!redacted.contains("XYZ_123"));
        assert!(redacted.contains("sl-et://v1/[REDACTED]"));

        let pem = "before\n-----BEGIN PRIVATE KEY-----\nSECRET\n-----END PRIVATE KEY-----\nafter";
        let out = redact_log_line(pem);
        assert!(!out.contains("SECRET"));
        assert!(out.contains("[REDACTED PRIVATE KEY]"));
    }

    #[test]
    fn rotates_bounded_writer_and_exports_bundle() {
        let dir = temp_dir("rotate");
        let log_path = dir.join("engine-console.log");
        let mut writer = BoundedLogWriter::new(&log_path, 256);
        writer.write(&vec![b'a'; 200]).unwrap();
        writer.write(&vec![b'b'; 200]).unwrap();
        writer.close();
        assert!(dir.join("engine-console.log.1").exists());
        assert_eq!(fs::metadata(&log_path).unwrap().len(), 200);

        let diag = DiagnosticsLog::new(&dir, 512);
        diag.append("desktop", "hello\n-----BEGIN EC PRIVATE KEY-----\nHIDDEN\n-----END EC PRIVATE KEY-----\nworld");
        diag.append_chunk("player", "partial-line");
        let snap = diag.read_logs(Some("desktop"), Some(50));
        assert!(snap.entries.iter().all(|e| !e.text.contains("HIDDEN")));
        assert!(snap.entries.iter().any(|e| e.text.contains("world")));

        let player_snap = diag.read_logs(Some("player"), Some(50));
        assert!(player_snap.entries.iter().any(|e| e.text == "partial-line"));

        let peers: Vec<Value> = (0..40)
            .map(|i| json!({ "name": format!("p{i}"), "online": i % 2 == 0, "endpoint": "sl-et://v1/secret" }))
            .collect();
        let summary = build_diagnostics_summary(
            &json!({ "phase": "running", "easytier": { "peers": peers } }),
            &json!({ "appVersion": "0.0.5-rc.9", "packaged": false }),
        );
        let et_peers = summary["easytierPeers"].as_array().unwrap();
        assert_eq!(et_peers.len(), MAX_SUMMARY_PEERS);
        assert_eq!(et_peers[0]["online"], true);
        assert_eq!(et_peers[0]["endpoint"], "sl-et://v1/[REDACTED]");

        let export_path = dir.join("bundle.txt");
        let exported = diag.export_diagnostic_bundle(&export_path, &summary, 100).unwrap();
        assert!(exported.bytes > 0);
        let contents = fs::read_to_string(&export_path).unwrap();
        assert!(contents.contains("SideLantern Diagnostic Report"));
        assert!(!contents.contains("HIDDEN"));

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn formats_and_truncates_panic_log_lines() {
        let short = format_panic_log_line("main", Some(("src/lib.rs", 42)), "boom\nline2");
        assert_eq!(
            short,
            "rust panic (thread=main, location=src/lib.rs:42): boom line2"
        );
        let empty = format_panic_log_line("", None, "   ");
        assert_eq!(empty, "rust panic (thread=unnamed, location=unknown): <empty>");

        let long_payload = "你".repeat(MAX_PANIC_PAYLOAD_CHARS + 10);
        let truncated = format_panic_log_line("worker", Some(("a.rs", 1)), &long_payload);
        assert!(truncated.ends_with("..."));
        assert!(truncated.contains(&"你".repeat(MAX_PANIC_PAYLOAD_CHARS)));
        assert!(!truncated.contains(&"你".repeat(MAX_PANIC_PAYLOAD_CHARS + 1)));
    }
}
