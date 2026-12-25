use std::net::{IpAddr, SocketAddr};

use anyhow::{Result, bail};
use serde::{Deserialize, Serialize};
use url::Url;

/// Default GameStream HTTP base port.
pub const DEFAULT_BASE_PORT: u16 = 47989;
/// Minimum allowed GameStream base port (`base - 5 >= 1024`).
pub const MIN_BASE_PORT: u16 = 1029;
/// Maximum allowed GameStream base port (`base + 21 <= 65535`).
pub const MAX_BASE_PORT: u16 = 65514;
/// Overlay-only read-only TCP port advertising the host's configured `basePort`.
pub const DISCOVERY_PORT: u16 = 47980;
/// Base ports whose derived GameStream TCP ports collide with `DISCOVERY_PORT`.
pub const DISCOVERY_COLLISION_BASE_PORTS: [u16; 3] = [47959, 47980, 47985];
/// Maximum allowed `wait_for_direct` timeout in milliseconds.
pub const MAX_WAIT_DIRECT_TIMEOUT_MS: u64 = 3000;
/// Default EasyTier underlay UDP+TCP listen port on desktop (avoiding official 11010/11011 and mobile 11013).
pub const DEFAULT_LISTEN_PORT: u16 = 11012;
/// Minimum allowed custom underlay listen port.
pub const MIN_CUSTOM_LISTEN_PORT: u16 = 1024;
/// Maximum allowed custom underlay listen port.
pub const MAX_CUSTOM_LISTEN_PORT: u16 = 65535;

/// Validates an optional custom underlay listen port.
/// `0` resolves to `default_port`; custom values must be in `1024..=65535`.
pub fn validate_listen_port(port: u16, default_port: u16) -> Result<u16> {
    if port == 0 {
        return Ok(default_port);
    }
    if port < MIN_CUSTOM_LISTEN_PORT {
        bail!(
            "listenPort {} out of valid range [{}, {}]",
            port,
            MIN_CUSTOM_LISTEN_PORT,
            MAX_CUSTOM_LISTEN_PORT
        );
    }
    Ok(port)
}

/// Probes whether both UDP and TCP can bind `0.0.0.0:<port>`.
pub fn probe_udp_and_tcp_available(port: u16) -> bool {
    let udp_ok = std::net::UdpSocket::bind(("0.0.0.0", port)).is_ok();
    if !udp_ok {
        return false;
    }
    std::net::TcpListener::bind(("0.0.0.0", port)).is_ok()
}

/// Validates and resolves `requested` using `available`.
/// Returns `(target, false)` when available, or `(0, true)` to fall back to OS ephemeral port `0`.
pub fn resolve_listen_port_with_probe<F>(
    requested: u16,
    default_port: u16,
    available: F,
) -> Result<(u16, bool)>
where
    F: Fn(u16) -> bool,
{
    let target = validate_listen_port(requested, default_port)?;
    if available(target) {
        Ok((target, false))
    } else {
        Ok((0, true))
    }
}

/// Reports whether an error message looks like a local listener address/port bind failure
/// (e.g. TOCTOU race). Intentionally excludes bare `"permission denied"`, `"eacces"`, or
/// `"bind"` so unrelated failures such as state directory permission errors never trigger
/// an inappropriate fallback to ephemeral port `0`.
pub fn is_listener_bind_error(message: &str) -> bool {
    let lower = message.to_ascii_lowercase();
    if lower.contains("addrinuse")
        || lower.contains("address already in use")
        || lower.contains("only one usage of each socket address")
        || lower.contains("failed to listen")
        || lower.contains("error listening")
    {
        return true;
    }

    let is_fs_context = lower.contains("statedir")
        || lower.contains("state dir")
        || lower.contains("instance_id")
        || lower.contains("create dir")
        || lower.contains("mkdir")
        || lower.contains("read file")
        || lower.contains("write file");
    if is_fs_context {
        return false;
    }

    let is_listener_context = lower.contains("listen")
        || lower.contains("udp://")
        || lower.contains("tcp://")
        || lower.contains("socket")
        || lower.contains("0.0.0.0:")
        || lower.contains("[::]:");
    if !is_listener_context {
        return false;
    }

    lower.contains("permission denied")
        || lower.contains("eacces")
        || lower.contains("failed to bind")
        || lower.contains("error binding")
        || lower.contains("cannot assign requested address")
        || lower.contains("addrnotavail")
}

/// Strict 6-port GameStream whitelist derived from a `basePort`.
/// Management port (`basePort + 1`) is intentionally never included.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PortSpec {
    /// `[https (base-5), http (base), rtsp (base+21)]`
    pub tcp: [u16; 3],
    /// `[video (base+9), control (base+10), audio (base+11)]`
    pub udp: [u16; 3],
}

impl PortSpec {
    pub fn contains_tcp(&self, port: u16) -> bool {
        self.tcp.contains(&port)
    }

    pub fn contains_udp(&self, port: u16) -> bool {
        self.udp.contains(&port)
    }

    pub fn contains_any(&self, port: u16) -> bool {
        self.contains_tcp(port) || self.contains_udp(port)
    }
}

/// Computes the strict 6-port GameStream whitelist for `base_port`.
/// Management port (`base_port + 1`) is never exposed.
pub fn allowed_ports(base_port: u16) -> Result<PortSpec> {
    if !(MIN_BASE_PORT..=MAX_BASE_PORT).contains(&base_port) {
        bail!(
            "basePort {} out of valid range [{}, {}]",
            base_port,
            MIN_BASE_PORT,
            MAX_BASE_PORT
        );
    }
    Ok(PortSpec {
        tcp: [base_port - 5, base_port, base_port + 21],
        udp: [base_port + 9, base_port + 10, base_port + 11],
    })
}

/// Reports whether `base_port` derives a TCP GameStream port colliding with `DISCOVERY_PORT` (`47980`).
pub fn is_discovery_port_collision(base_port: u16) -> bool {
    DISCOVERY_COLLISION_BASE_PORTS.contains(&base_port)
}

/// Reports whether a peer hostname matches SideLantern host/desktop naming conventions.
pub fn is_sidelantern_hostname(hostname: &str) -> bool {
    let lower = hostname.trim().to_ascii_lowercase();
    lower.ends_with("-sl-server") || lower.ends_with("-sl-desktop")
}

/// Normalizes a hostname into a clean RFC-1123 machine label (max 63 chars).
pub fn sanitize_hostname(raw: &str) -> String {
    let lower = raw.trim().to_ascii_lowercase();
    let mut out = String::with_capacity(lower.len().min(63));
    let mut last_hyphen = false;
    for ch in lower.chars() {
        let is_alnum = ch.is_ascii_lowercase() || ch.is_ascii_digit();
        if is_alnum {
            out.push(ch);
            last_hyphen = false;
        } else if !last_hyphen && !out.is_empty() {
            out.push('-');
            last_hyphen = true;
        }
        if out.len() >= 63 {
            break;
        }
    }
    let cleaned = out.trim_matches('-');
    if cleaned.is_empty() {
        "sidelantern-desktop".to_string()
    } else {
        cleaned.to_string()
    }
}

/// Extracts `"ipv4"` or `"ipv6"` from a raw socket address (`ip:port`), plain IP, or URL (`udp://ip:port`).
/// Unmaps IPv4-mapped IPv6 addresses to `"ipv4"`. Returns `""` if unparseable.
pub fn direct_addr_ip_family(raw: &str) -> &'static str {
    let trimmed = raw.trim();
    if trimmed.is_empty() {
        return "";
    }
    if let Ok(sock) = trimmed.parse::<SocketAddr>() {
        return ip_family(sock.ip());
    }
    if let Ok(ip) = trimmed.parse::<IpAddr>() {
        return ip_family(ip);
    }
    if let Ok(url) = Url::parse(trimmed)
        && let Some(host) = url.host_str()
    {
        let unwrapped = host.trim_start_matches('[').trim_end_matches(']');
        if let Ok(ip) = unwrapped.parse::<IpAddr>() {
            return ip_family(ip);
        }
    }
    ""
}

fn ip_family(ip: IpAddr) -> &'static str {
    match ip {
        IpAddr::V4(_) => "ipv4",
        IpAddr::V6(v6) => {
            if v6.to_ipv4_mapped().is_some() {
                "ipv4"
            } else {
                "ipv6"
            }
        }
    }
}

/// One NDJSON control command read from `stdin`.
#[derive(Debug, Clone, Default, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Command {
    #[serde(default, rename = "type")]
    pub kind: String,
    #[serde(default)]
    pub cmd: String,
    #[serde(default)]
    pub network_name: String,
    #[serde(default)]
    pub network_secret: String,
    #[serde(default)]
    pub peers: Option<Vec<String>>,
    #[serde(default)]
    pub listeners: Option<Vec<String>>,
    #[serde(default)]
    pub listen_port: Option<u16>,
    #[serde(default)]
    pub disable_upnp: Option<bool>,
    #[serde(default)]
    pub state_dir: String,
    #[serde(default)]
    pub hostname: String,
    #[serde(default)]
    pub ipv4: Option<String>,
    #[serde(default)]
    pub base_port: u16,
    #[serde(default)]
    pub hosting_enabled: Option<bool>,
    #[serde(default)]
    pub enabled: Option<bool>,
    #[serde(default)]
    pub request_id: String,
    #[serde(default)]
    pub target_ip: String,
    #[serde(default)]
    pub target_ips: Vec<String>,
    #[serde(default)]
    pub timeout_ms: i64,
    #[serde(default)]
    pub ri_key_hex: String,
}

impl Command {
    pub fn command_type(&self) -> &str {
        let primary = self.kind.trim();
        if !primary.is_empty() {
            primary
        } else {
            self.cmd.trim()
        }
    }
}

/// Peer descriptor emitted in `peers` events.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PeerInfo {
    pub id: String,
    pub hostname: String,
    pub dns_name: String,
    pub ip: String,
    pub os: String,
    pub online: bool,
    pub side_lantern_host: bool,
    #[serde(skip_serializing_if = "is_zero_u16", default)]
    pub base_port: u16,
    #[serde(rename = "uniqueId", default, skip_serializing_if = "Option::is_none")]
    pub unique_id: Option<String>,
    #[serde(skip_serializing_if = "String::is_empty", default)]
    pub connection_mode: String,
    #[serde(skip_serializing_if = "String::is_empty", default)]
    pub direct_ip_family: String,
    #[serde(skip_serializing_if = "String::is_empty", default)]
    pub relay: String,
    #[serde(skip_serializing_if = "Option::is_none", default)]
    pub rtt_ms: Option<u32>,
}

/// Orders SideLantern hosts first, then online peers, then lexicographically by hostname and id.
pub fn sort_peers(peers: &mut [PeerInfo]) {
    peers.sort_by(|a, b| {
        b.side_lantern_host
            .cmp(&a.side_lantern_host)
            .then_with(|| b.online.cmp(&a.online))
            .then_with(|| {
                a.hostname
                    .to_ascii_lowercase()
                    .cmp(&b.hostname.to_ascii_lowercase())
            })
            .then_with(|| a.id.cmp(&b.id))
    });
}

/// Ephemeral `127.0.0.1` ports bound for an outbound GameStream target.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct LocalPorts {
    pub https: u16,
    pub http: u16,
    pub rtsp: u16,
    pub video: u16,
    pub control: u16,
    pub audio: u16,
}

/// One NDJSON event written to `stdout`.
#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Event {
    #[serde(rename = "type")]
    pub kind: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub phase: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub ip: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub cidr: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub hostname: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub connection_mode: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub direct_ip_family: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub relay: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub rtt_ms: Option<u32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub hosting_enabled: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub signaling_connected: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub message: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub peers: Option<Vec<PeerInfo>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub request_id: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub ok: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub error: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub target_ip: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub base_port: Option<u16>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub local_ports: Option<LocalPorts>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub listen_port: Option<u16>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub listen_port_fallback: Option<bool>,
}

impl Event {
    pub fn error(message: impl Into<String>, request_id: Option<String>) -> Self {
        Self {
            kind: "error".to_string(),
            message: Some(message.into()),
            request_id: request_id.filter(|s| !s.is_empty()),
            ..Default::default()
        }
    }
}

fn is_zero_u16(v: &u16) -> bool {
    *v == 0
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn allowed_ports_enforces_strict_6_port_whitelist_and_excludes_management_port() {
        let spec = allowed_ports(DEFAULT_BASE_PORT).expect("default base port valid");
        assert_eq!(spec.tcp, [47984, 47989, 48010]);
        assert_eq!(spec.udp, [47998, 47999, 48000]);
        // Management port (basePort + 1 = 47990) MUST NEVER be included.
        assert!(!spec.contains_any(DEFAULT_BASE_PORT + 1));

        // Boundaries
        assert!(allowed_ports(MIN_BASE_PORT - 1).is_err());
        assert!(allowed_ports(MAX_BASE_PORT + 1).is_err());
        let min_spec = allowed_ports(MIN_BASE_PORT).unwrap();
        assert_eq!(min_spec.tcp[0], 1024);
        assert!(!min_spec.contains_any(MIN_BASE_PORT + 1));
        let max_spec = allowed_ports(MAX_BASE_PORT).unwrap();
        assert_eq!(max_spec.tcp[2], 65535);
        assert!(!max_spec.contains_any(MAX_BASE_PORT + 1));

        // Custom coexistence port
        let custom = allowed_ports(48989).unwrap();
        assert_eq!(custom.tcp, [48984, 48989, 49010]);
        assert_eq!(custom.udp, [48998, 48999, 49000]);
        assert!(!custom.contains_any(48990));
    }

    #[test]
    fn discovery_port_collision_matches_exact_three_base_ports() {
        for base in [47959, 47980, 47985] {
            assert!(
                is_discovery_port_collision(base),
                "expected collision for {base}"
            );
            let spec = allowed_ports(base).unwrap();
            assert!(
                spec.contains_tcp(DISCOVERY_PORT),
                "base {base} should derive TCP port 47980"
            );
        }
        for base in [47989, 48989, 1029, 65514, 47981, 47984, 47986] {
            assert!(
                !is_discovery_port_collision(base),
                "unexpected collision for {base}"
            );
            let spec = allowed_ports(base).unwrap();
            assert!(!spec.contains_tcp(DISCOVERY_PORT));
        }
    }

    #[test]
    fn sidelantern_hostname_detection_and_sanitization() {
        assert!(is_sidelantern_hostname("MyPC-sl-server"));
        assert!(is_sidelantern_hostname("  HOME-PC-SL-SERVER  "));
        assert!(is_sidelantern_hostname("MacBook-sl-desktop"));
        assert!(!is_sidelantern_hostname("MyPC"));
        assert!(!is_sidelantern_hostname("sl-server-foo"));

        assert_eq!(sanitize_hostname("  My Gaming PC!  "), "my-gaming-pc");
        assert_eq!(sanitize_hostname("---"), "sidelantern-desktop");
        assert_eq!(sanitize_hostname("a".repeat(80).as_str()).len(), 63);
    }

    #[test]
    fn direct_addr_ip_family_parses_urls_and_socket_addrs() {
        assert_eq!(direct_addr_ip_family("udp://1.2.3.4:11010"), "ipv4");
        assert_eq!(direct_addr_ip_family("tcp://[2001:db8::1]:11010"), "ipv6");
        assert_eq!(direct_addr_ip_family("192.168.1.5:41642"), "ipv4");
        assert_eq!(direct_addr_ip_family("[::ffff:192.168.1.5]:11010"), "ipv4");
        assert_eq!(direct_addr_ip_family("[fe80::1]:11010"), "ipv6");
        assert_eq!(direct_addr_ip_family(""), "");
        assert_eq!(direct_addr_ip_family("not-an-addr"), "");
    }

    #[test]
    fn listen_port_validation_probe_and_fallback() {
        assert_eq!(DEFAULT_LISTEN_PORT, 11012);
        assert_eq!(validate_listen_port(0, DEFAULT_LISTEN_PORT).unwrap(), 11012);
        assert_eq!(
            validate_listen_port(1024, DEFAULT_LISTEN_PORT).unwrap(),
            1024
        );
        assert_eq!(
            validate_listen_port(65535, DEFAULT_LISTEN_PORT).unwrap(),
            65535
        );
        assert!(validate_listen_port(1, DEFAULT_LISTEN_PORT).is_err());
        assert!(validate_listen_port(1023, DEFAULT_LISTEN_PORT).is_err());

        assert_eq!(
            resolve_listen_port_with_probe(0, DEFAULT_LISTEN_PORT, |p| p == 11012).unwrap(),
            (11012, false)
        );
        assert_eq!(
            resolve_listen_port_with_probe(15000, DEFAULT_LISTEN_PORT, |p| p == 15000).unwrap(),
            (15000, false)
        );
        assert_eq!(
            resolve_listen_port_with_probe(0, DEFAULT_LISTEN_PORT, |_| false).unwrap(),
            (0, true)
        );
        assert_eq!(
            resolve_listen_port_with_probe(15000, DEFAULT_LISTEN_PORT, |_| false).unwrap(),
            (0, true)
        );

        // Dual probe detects occupied UDP port.
        let udp = std::net::UdpSocket::bind(("0.0.0.0", 0)).unwrap();
        let busy_udp = udp.local_addr().unwrap().port();
        assert!(!probe_udp_and_tcp_available(busy_udp));

        // Dual probe detects occupied TCP port.
        let tcp = std::net::TcpListener::bind(("0.0.0.0", 0)).unwrap();
        let busy_tcp = tcp.local_addr().unwrap().port();
        assert!(!probe_udp_and_tcp_available(busy_tcp));

        // Command JSON supports optional camelCase listenPort.
        let parsed: Command =
            serde_json::from_str(r#"{"type":"start","listenPort":12345}"#).unwrap();
        assert_eq!(parsed.listen_port, Some(12345));
        let omitted: Command = serde_json::from_str(r#"{"type":"start"}"#).unwrap();
        assert_eq!(omitted.listen_port, None);

        // Command JSON supports optional camelCase disableUpnp.
        let upnp_off: Command =
            serde_json::from_str(r#"{"type":"start","disableUpnp":true}"#).unwrap();
        assert_eq!(upnp_off.disable_upnp, Some(true));
        let upnp_on: Command =
            serde_json::from_str(r#"{"type":"start","disableUpnp":false}"#).unwrap();
        assert_eq!(upnp_on.disable_upnp, Some(false));
        assert_eq!(omitted.disable_upnp, None);
    }

    #[test]
    fn is_listener_bind_error_matches_only_real_listener_conflicts() {
        for real_err in [
            "Address already in use (os error 98)",
            "AddrInUse: udp://0.0.0.0:11012",
            "Only one usage of each socket address (protocol/network address/port) is normally permitted.",
            "failed to listen on tcp://0.0.0.0:11012",
            "error listening on udp://0.0.0.0:11012",
            "failed to bind udp://0.0.0.0:11012: Permission denied",
            "listen tcp://0.0.0.0:11012: EACCES",
            "failed to bind socket 0.0.0.0:11012: cannot assign requested address",
        ] {
            assert!(
                is_listener_bind_error(real_err),
                "expected listener bind error match for {real_err:?}"
            );
        }

        for non_bind_err in [
            "create stateDir /var/lib/easytier: Permission denied (os error 13)",
            "write /tmp/easytier/instance_id: EACCES",
            "permission denied",
            "EACCES",
            "bind_device failed: interface eth0 not found",
            "failed to bind config template",
            "listen failed: state dir permission denied",
            "dns resolution failed",
        ] {
            assert!(
                !is_listener_bind_error(non_bind_err),
                "did not expect listener bind error match for {non_bind_err:?}"
            );
        }
    }
}
