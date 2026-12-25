//! Technical network/pairing error classification and localization.
//!
//! Mirrors `desktop/lib/remote-error.cjs`.

use crate::i18n;
use crate::player_controller::is_loopback_address;
use regex::Regex;
use std::sync::OnceLock;

const PRESERVED_ERROR_CODES: &[&str] = &[
    "SIDELANTERN_CERT_MISMATCH",
    "PORT_CONFLICT",
    "PLAYER_BINARY_MISSING",
    "ABORT_ERR",
];

const TIMEOUT_ERROR_CODES: &[&str] = &[
    "ETIMEDOUT",
    "ESOCKETTIMEDOUT",
    "UND_ERR_CONNECT_TIMEOUT",
    "UND_ERR_HEADERS_TIMEOUT",
    "UND_ERR_BODY_TIMEOUT",
];

const UNREACHABLE_ERROR_CODES: &[&str] = &[
    "EHOSTUNREACH",
    "ENETUNREACH",
    "EHOSTDOWN",
    "ENETDOWN",
];

const CONNECTION_FAILED_ERROR_CODES: &[&str] = &[
    "ECONNREFUSED",
    "ECONNRESET",
    "EPIPE",
    "ECONNABORTED",
    "ERR_SOCKET_CLOSED",
    "UND_ERR_SOCKET",
];

struct Patterns {
    loopback_endpoint: Regex,
    transport_keyword: Regex,
    timeout_text: Regex,
    unreachable_text: Regex,
    conn_failed_text: Regex,
    preserved_text: Regex,
}

fn patterns() -> &'static Patterns {
    static PATTERNS: OnceLock<Patterns> = OnceLock::new();
    PATTERNS.get_or_init(|| Patterns {
        loopback_endpoint: Regex::new(
            r"(?i)(?:(?:https?|rtsp(?:enc)?):\/\/)?(?:127\.\d{1,3}\.\d{1,3}\.\d{1,3}|localhost|\[::1\]|::1):\d+",
        )
        .unwrap(),
        transport_keyword: Regex::new(
            r"(?i)\b(?:connect(?:ion|ing)?|socket|refused|reset|closed|disconnect(?:ed)?|hang up|eof|pipe|tls|ssl|rtsp|proxy|handshake|network|failed|unreachable)\b",
        )
        .unwrap(),
        timeout_text: Regex::new(
            r"(?i)(?:GameStream request timed out|\bE(?:SOCKET)?TIMEDOUT\b|\bi/o timeout\b|\bcontext deadline exceeded\b|\b(?:connect(?:ion|ing)?|socket|network|rtsp|handshake|proxy|dial)\b[^\n]*\btimed?\s*out\b|\btimed?\s*out\b[^\n]*\b(?:connect(?:ion|ing)?|socket|network|rtsp|handshake|proxy|dial)\b)",
        )
        .unwrap(),
        unreachable_text: Regex::new(
            r"(?i)(?:\b(?:EHOSTUNREACH|ENETUNREACH|EHOSTDOWN|ENETDOWN)\b|\b(?:no route to host|network is unreachable|host is unreachable)\b)",
        )
        .unwrap(),
        conn_failed_text: Regex::new(
            r"(?i)(?:\b(?:ECONNREFUSED|ECONNRESET|EPIPE|ECONNABORTED)\b|socket hang up|client network socket disconnected before secure tls connection was established|\b(?:connection refused|connection reset|broken pipe|socket closed|failed to connect|unable to connect|cannot connect)\b|无法建立远程网络本地代理端口)",
        )
        .unwrap(),
        preserved_text: Regex::new(
            r"(?i)(?:\b(?:GameStream request aborted|request aborted)\b|\b(?:PIN mismatch|signature verification failed|certificate does not match)\b)",
        )
        .unwrap(),
    })
}

/// Structured error input mirroring JS error metadata.
#[derive(Debug, Clone, Default)]
pub struct RemoteErrorInfo {
    pub message: String,
    pub code: Option<String>,
    pub status_code: u16,
}

impl RemoteErrorInfo {
    pub fn from_message(message: impl Into<String>) -> Self {
        Self {
            message: message.into(),
            code: None,
            status_code: 0,
        }
    }

    pub fn with_code(mut self, code: impl Into<String>) -> Self {
        self.code = Some(code.into());
        self
    }

    pub fn with_status(mut self, status_code: u16) -> Self {
        self.status_code = status_code;
        self
    }
}

/// Returns `true` when `value` is a loopback host string (with optional scheme/port/path).
pub fn is_loopback_host_string(value: &str) -> bool {
    let mut candidate = value.trim();
    if candidate.is_empty() {
        return false;
    }
    for prefix in ["https://", "http://", "rtspenc://", "rtsp://"] {
        if candidate.len() >= prefix.len() && candidate[..prefix.len()].eq_ignore_ascii_case(prefix)
        {
            candidate = &candidate[prefix.len()..];
            break;
        }
    }
    if let Some(slash) = candidate.find('/') {
        candidate = &candidate[..slash];
    }
    if let Some(rest) = candidate.strip_prefix('[') {
        if let Some(end) = rest.find(']') {
            candidate = &rest[..end];
        }
    } else if candidate.starts_with("::1:") {
        candidate = "::1";
    } else if let Some(colon) = candidate.rfind(':') {
        if candidate[colon + 1..].bytes().all(|b| b.is_ascii_digit()) {
            candidate = &candidate[..colon];
        }
    }
    is_loopback_address(candidate)
}

/// Returns `true` when `text` contains a loopback `host:port` endpoint.
pub fn has_loopback_endpoint(text: &str) -> bool {
    !text.is_empty() && patterns().loopback_endpoint.is_match(text)
}

/// Replaces loopback `host:port` occurrences in `message` with `replacement`.
pub fn sanitize_loopback_address(message: &str, replacement: &str) -> String {
    if message.is_empty() {
        return String::new();
    }
    patterns()
        .loopback_endpoint
        .replace_all(message, replacement)
        .into_owned()
}

fn is_preserved_domain_error(info: &RemoteErrorInfo) -> bool {
    if let Some(code) = info.code.as_deref() {
        let upper = code.trim().to_ascii_uppercase();
        if PRESERVED_ERROR_CODES.contains(&upper.as_str()) {
            return true;
        }
    }
    if info.status_code > 0 {
        return true;
    }
    patterns().preserved_text.is_match(&info.message)
}

/// Classifies a technical remote error into `"timeout"`, `"unreachable"`, or `"connection_failed"`.
pub fn classify_remote_error(info: &RemoteErrorInfo, is_overlay: bool) -> Option<&'static str> {
    if is_preserved_domain_error(info) {
        return None;
    }
    let code_upper = info
        .code
        .as_deref()
        .map(|c| c.trim().to_ascii_uppercase())
        .unwrap_or_default();
    let msg = info.message.as_str();
    let p = patterns();

    if TIMEOUT_ERROR_CODES.contains(&code_upper.as_str())
        || p.timeout_text.is_match(msg)
        || (has_loopback_endpoint(msg) && msg.to_ascii_lowercase().contains("timed out"))
    {
        return Some("timeout");
    }
    if UNREACHABLE_ERROR_CODES.contains(&code_upper.as_str()) || p.unreachable_text.is_match(msg) {
        return Some("unreachable");
    }
    if CONNECTION_FAILED_ERROR_CODES.contains(&code_upper.as_str())
        || p.conn_failed_text.is_match(msg)
    {
        return Some("connection_failed");
    }
    if has_loopback_endpoint(msg) && (is_overlay || p.transport_keyword.is_match(msg)) {
        return Some("connection_failed");
    }
    None
}

/// Chooses a user-facing host label, hiding internal loopback proxy addresses.
pub fn resolve_host_label(host_name: &str, host_address: &str) -> String {
    let name = host_name.trim();
    if !name.is_empty() && !is_loopback_host_string(name) {
        return name.to_owned();
    }
    let addr = host_address.trim();
    if !addr.is_empty() && !is_loopback_host_string(addr) {
        return addr.to_owned();
    }
    String::new()
}

/// Formats a technical error into a localized ZH/EN user-facing message via [`i18n`].
pub fn format_remote_error(
    info: &RemoteErrorInfo,
    host_name: &str,
    host_address: &str,
    is_overlay: bool,
    language: &str,
) -> String {
    let host_label = resolve_host_label(host_name, host_address);
    let kind = classify_remote_error(info, is_overlay);
    match kind {
        Some("timeout") => {
            if !host_label.is_empty() {
                i18n::translate_with(language, "remoteErrorTimeout", &[("host", &host_label)])
            } else {
                i18n::translate(language, "remoteErrorTimeoutGeneric").to_owned()
            }
        }
        Some("unreachable") => {
            if !host_label.is_empty() {
                i18n::translate_with(language, "remoteErrorUnreachable", &[("host", &host_label)])
            } else {
                i18n::translate(language, "remoteErrorUnreachableGeneric").to_owned()
            }
        }
        Some("connection_failed") => {
            if !host_label.is_empty() {
                i18n::translate_with(
                    language,
                    "remoteErrorConnectionFailed",
                    &[("host", &host_label)],
                )
            } else {
                i18n::translate(language, "remoteErrorConnectionFailedGeneric").to_owned()
            }
        }
        _ => {
            let raw = info.message.trim();
            if !raw.is_empty()
                && has_loopback_endpoint(raw)
                && (is_overlay || !is_loopback_host_string(host_address))
            {
                let replacement = if !host_label.is_empty() {
                    host_label
                } else {
                    i18n::translate(language, "remoteErrorFallbackHost").to_owned()
                };
                return sanitize_loopback_address(raw, &replacement);
            }
            raw.to_owned()
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn classifies_and_localizes_remote_errors() {
        let timeout = RemoteErrorInfo::from_message("GameStream request timed out (/serverinfo)");
        assert_eq!(classify_remote_error(&timeout, false), Some("timeout"));
        let msg_en = format_remote_error(&timeout, "Mac Studio", "100.64.0.2", true, "en");
        let msg_zh = format_remote_error(&timeout, "Mac Studio", "100.64.0.2", true, "zh-CN");
        assert!(msg_en.contains("Mac Studio"));
        assert!(msg_zh.contains("Mac Studio"));

        let conn = RemoteErrorInfo::from_message("connect ECONNREFUSED 127.0.0.1:54321");
        assert_eq!(classify_remote_error(&conn, true), Some("connection_failed"));
        let sanitized = format_remote_error(&conn, "Office PC", "10.126.126.2", true, "en");
        assert!(!sanitized.contains("127.0.0.1"));
        assert!(sanitized.contains("Office PC"));

        let unreach = RemoteErrorInfo::from_message("dial failed").with_code("EHOSTUNREACH");
        assert_eq!(classify_remote_error(&unreach, false), Some("unreachable"));

        // Preserved domain errors must not be rewritten.
        let pin = RemoteErrorInfo::from_message("PIN mismatch or remote host verification failed.");
        assert_eq!(classify_remote_error(&pin, true), None);
        let cert = RemoteErrorInfo::from_message("bad cert").with_code("SIDELANTERN_CERT_MISMATCH");
        assert_eq!(classify_remote_error(&cert, true), None);
    }

    #[test]
    fn sanitizes_loopback_addresses_for_overlay_hosts() {
        assert!(is_loopback_host_string("http://127.0.0.1:47989/serverinfo"));
        assert!(is_loopback_host_string("[::1]:47989"));
        assert!(!is_loopback_host_string("192.168.1.50"));

        let info = RemoteErrorInfo::from_message("unexpected status from 127.0.0.1:50123");
        // Overlay errors with loopback endpoints classify as friendly connection_failed.
        let overlay_msg = format_remote_error(&info, "Home Rig", "100.64.0.9", true, "en");
        assert!(overlay_msg.contains("Home Rig"));
        assert!(!overlay_msg.contains("127.0.0.1"));
        // Non-overlay errors targeting a non-loopback host sanitize the loopback endpoint inline.
        let sanitized = format_remote_error(&info, "Home Rig", "100.64.0.9", false, "en");
        assert_eq!(sanitized, "unexpected status from Home Rig");
    }
}
