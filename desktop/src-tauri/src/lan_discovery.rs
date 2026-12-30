//! UDP mDNS discovery for `_nvstream._tcp.local` hosts on the local LAN.
//!
//! Mirrors `desktop/lib/lan-discovery.cjs` with Linux/SteamOS reliability fixes:
//! - Binds UDP port 5353 with platform-appropriate `SO_REUSEADDR` / `SO_REUSEPORT` so it coexists
//!   with `avahi-daemon`, `systemd-resolved`, and `mDNSResponder`.
//! - Joins `224.0.0.251` and sends queries on every UP, running, non-loopback, non-point-to-point,
//!   multicast-capable IPv4 interface instead of relying on the single default-route interface.
//! - Also sends unicast-response (`QU`) queries from an exclusive ephemeral UDP port so replies
//!   cannot be stolen by `avahi-daemon` / `systemd-resolved` sharing port 5353, and uses `QU`
//!   from an ephemeral fallback socket so replies reach it even when port 5353 is unavailable.
//! - Issues throttled follow-up SRV/TXT/A queries for partial PTR/SRV records.
//! - On Linux, supplements raw UDP mDNS with bounded `avahi-browse -t -r -p` queries when
//!   available (stripping AppImage `LD_LIBRARY_PATH` / `LD_PRELOAD` for host-ABI safety).

use serde::{Deserialize, Serialize};
use socket2::{Domain, Protocol, SockRef, Socket, Type};
use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet};
use std::net::{Ipv4Addr, SocketAddr, SocketAddrV4};
use std::sync::{Arc, Mutex};
use std::time::{Duration, SystemTime, UNIX_EPOCH};
use tokio::net::UdpSocket;
use tokio::sync::watch;

/// Standard IPv4 mDNS multicast address.
pub const MDNS_ADDRESS: Ipv4Addr = Ipv4Addr::new(224, 0, 0, 251);
/// Standard mDNS UDP port.
pub const MDNS_PORT: u16 = 5353;
/// Default GameStream / Sunshine mDNS service name.
pub const DEFAULT_SERVICE: &str = "_nvstream._tcp.local";
const TYPE_A: u16 = 1;
const TYPE_PTR: u16 = 12;
const TYPE_TXT: u16 = 16;
const TYPE_SRV: u16 = 33;
const QCLASS_IN: u16 = 1;
const QCLASS_UNICAST_RESPONSE: u16 = 0x8000;
const MAX_POINTER_JUMPS: usize = 16;
/// Periodic mDNS query interval.
pub const DEFAULT_QUERY_INTERVAL_MS: u64 = 15_000;
/// TTL before an unrefreshed host is pruned from the discovery snapshot.
pub const DEFAULT_HOST_TTL_MS: u64 = 60_000;
/// Minimum interval between follow-up SRV/TXT/A queries for the same incomplete record.
pub const FOLLOWUP_QUERY_COOLDOWN_MS: u64 = 5_000;
/// Timeout for supplementary Linux `avahi-browse` queries.
#[cfg(target_os = "linux")]
const AVAHI_BROWSE_TIMEOUT: Duration = Duration::from_secs(4);

type LogFn = Arc<dyn Fn(&str) + Send + Sync>;

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

fn emit_log(logger: &Option<LogFn>, msg: &str) {
    if let Some(log) = logger {
        log(msg);
    }
}

/// Discovered LAN GameStream host entry.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct LanHost {
    pub id: String,
    pub name: String,
    pub hostname: String,
    pub address: String,
    pub port: u16,
    pub txt: BTreeMap<String, String>,
    pub route: String,
    pub online: bool,
    pub last_seen: u64,
}

/// Parsed DNS record extracted from an mDNS UDP packet.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum MdnsRecord {
    Ptr {
        name: String,
        ttl: u32,
        target: String,
    },
    Srv {
        name: String,
        ttl: u32,
        priority: u16,
        weight: u16,
        port: u16,
        target: String,
    },
    A {
        name: String,
        ttl: u32,
        ip: Ipv4Addr,
    },
    Txt {
        name: String,
        ttl: u32,
        txt: BTreeMap<String, String>,
    },
}

/// Resolved host record produced by supplementary Linux `avahi-browse` output.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct AvahiResolvedHost {
    pub instance_name: String,
    pub hostname: String,
    pub ip: Ipv4Addr,
    pub port: u16,
    pub txt: BTreeMap<String, String>,
}

/// Returns `true` when `ip` is a usable LAN IPv4 address (not unspecified, loopback,
/// multicast, link-local, or limited broadcast).
pub fn is_usable_lan_ipv4(ip: Ipv4Addr) -> bool {
    !ip.is_unspecified()
        && !ip.is_loopback()
        && !ip.is_multicast()
        && !ip.is_link_local()
        && !ip.is_broadcast()
}

/// Pure helper determining whether a Unix network interface should join mDNS multicast.
#[cfg(any(unix, test))]
pub fn is_eligible_multicast_interface(flags: u32, ip: Ipv4Addr) -> bool {
    #[cfg(unix)]
    {
        let up = libc::IFF_UP as u32;
        let running = libc::IFF_RUNNING as u32;
        let multicast = libc::IFF_MULTICAST as u32;
        let loopback = libc::IFF_LOOPBACK as u32;
        let p2p = libc::IFF_POINTOPOINT as u32;
        (flags & up) != 0
            && (flags & running) != 0
            && (flags & multicast) != 0
            && (flags & loopback) == 0
            && (flags & p2p) == 0
            && is_usable_lan_ipv4(ip)
    }
    #[cfg(not(unix))]
    {
        let _ = flags;
        is_usable_lan_ipv4(ip)
    }
}

/// Enumerates eligible local IPv4 multicast interfaces.
///
/// Returns an empty vector on non-Unix platforms (where callers fall back to `0.0.0.0`)
/// or when `getifaddrs` fails.
#[cfg(unix)]
pub fn list_multicast_ipv4_interfaces() -> Vec<Ipv4Addr> {
    let mut addrs: *mut libc::ifaddrs = std::ptr::null_mut();
    // SAFETY: `addrs` is populated by `getifaddrs` on return code 0 and freed by `IfAddrsGuard`.
    if unsafe { libc::getifaddrs(&mut addrs) } != 0 || addrs.is_null() {
        return Vec::new();
    }
    struct IfAddrsGuard(*mut libc::ifaddrs);
    impl Drop for IfAddrsGuard {
        fn drop(&mut self) {
            // SAFETY: pointer was returned by `getifaddrs`.
            unsafe { libc::freeifaddrs(self.0) };
        }
    }
    let _guard = IfAddrsGuard(addrs);

    let mut result = BTreeSet::new();
    let mut cur = addrs;
    while !cur.is_null() {
        // SAFETY: `cur` walks the valid null-terminated linked list returned by `getifaddrs`.
        let ifa = unsafe { &*cur };
        if !ifa.ifa_addr.is_null() {
            // SAFETY: `ifa_addr` is non-null and initialized by `getifaddrs`.
            let family = unsafe { (*ifa.ifa_addr).sa_family } as i32;
            if family == libc::AF_INET {
                // SAFETY: `AF_INET` guarantees `ifa_addr` points to a `sockaddr_in`.
                let sin = unsafe { &*(ifa.ifa_addr as *const libc::sockaddr_in) };
                let ip = Ipv4Addr::from(u32::from_be(sin.sin_addr.s_addr));
                if is_eligible_multicast_interface(ifa.ifa_flags as u32, ip) {
                    result.insert(ip);
                }
            }
        }
        cur = ifa.ifa_next;
    }
    result.into_iter().collect()
}

/// Non-Unix stub returning an empty list so callers use `Ipv4Addr::UNSPECIFIED`.
#[cfg(not(unix))]
pub fn list_multicast_ipv4_interfaces() -> Vec<Ipv4Addr> {
    Vec::new()
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct ReuseMode {
    reuse_addr: bool,
    reuse_port: bool,
}

fn mdns_bind_attempts() -> &'static [ReuseMode] {
    #[cfg(target_os = "linux")]
    {
        // Linux multicast fan-out uses SO_REUSEADDR (matching avahi-daemon). Requesting
        // SO_REUSEPORT when an existing :5353 socket lacks it triggers EADDRINUSE on Linux 3.9+.
        &[
            ReuseMode {
                reuse_addr: true,
                reuse_port: false,
            },
            ReuseMode {
                reuse_addr: true,
                reuse_port: true,
            },
        ]
    }
    #[cfg(all(unix, not(target_os = "linux")))]
    {
        // macOS/BSD require SO_REUSEPORT alongside SO_REUSEADDR to coexist with mDNSResponder.
        &[
            ReuseMode {
                reuse_addr: true,
                reuse_port: true,
            },
            ReuseMode {
                reuse_addr: true,
                reuse_port: false,
            },
        ]
    }
    #[cfg(not(unix))]
    {
        &[ReuseMode {
            // Preserve the original plain bind on Windows; fall back to an ephemeral QU
            // socket when another mDNS responder owns port 5353.
            reuse_addr: false,
            reuse_port: false,
        }]
    }
}

fn bind_udp_v4_with_reuse(
    addr: SocketAddrV4,
    mode: ReuseMode,
) -> std::io::Result<std::net::UdpSocket> {
    let sock = Socket::new(Domain::IPV4, Type::DGRAM, Some(Protocol::UDP))?;
    if mode.reuse_addr {
        sock.set_reuse_address(true)?;
    }
    #[cfg(all(
        unix,
        not(any(
            target_os = "solaris",
            target_os = "illumos",
            target_os = "cygwin",
            target_os = "nuttx",
            target_os = "wasi"
        ))
    ))]
    if mode.reuse_port {
        sock.set_reuse_port(true)?;
    }
    sock.bind(&SocketAddr::V4(addr).into())?;
    sock.set_nonblocking(true)?;
    Ok(sock.into())
}

fn bind_mdns_socket(logger: &Option<LogFn>) -> Option<(UdpSocket, u16)> {
    let target = SocketAddrV4::new(Ipv4Addr::UNSPECIFIED, MDNS_PORT);
    let mut errors = Vec::new();
    for &mode in mdns_bind_attempts() {
        match bind_udp_v4_with_reuse(target, mode).and_then(UdpSocket::from_std) {
            Ok(sock) => {
                let _ = SockRef::from(&sock).set_multicast_loop_v4(true);
                emit_log(
                    logger,
                    &format!(
                        "lan_discovery: bound 0.0.0.0:{MDNS_PORT} (reuse_addr={}, reuse_port={})",
                        mode.reuse_addr, mode.reuse_port
                    ),
                );
                return Some((sock, MDNS_PORT));
            }
            Err(err) => {
                errors.push(format!(
                    "(reuse_addr={}, reuse_port={}): {err}",
                    mode.reuse_addr, mode.reuse_port
                ));
            }
        }
    }

    match bind_udp_v4_with_reuse(
        SocketAddrV4::new(Ipv4Addr::UNSPECIFIED, 0),
        ReuseMode {
            reuse_addr: false,
            reuse_port: false,
        },
    )
    .and_then(UdpSocket::from_std)
    {
        Ok(sock) => {
            let port = sock.local_addr().map(|a| a.port()).unwrap_or(0);
            let _ = SockRef::from(&sock).set_multicast_loop_v4(true);
            emit_log(
                logger,
                &format!(
                    "lan_discovery: port {MDNS_PORT} bind failed [{}]; fell back to ephemeral port {port}",
                    errors.join("; ")
                ),
            );
            Some((sock, port))
        }
        Err(err) => {
            emit_log(
                logger,
                &format!(
                    "lan_discovery: failed to bind mDNS socket [{}]; ephemeral fallback failed: {err}",
                    errors.join("; ")
                ),
            );
            None
        }
    }
}

fn bind_ephemeral_query_socket(logger: &Option<LogFn>) -> Option<UdpSocket> {
    match bind_udp_v4_with_reuse(
        SocketAddrV4::new(Ipv4Addr::UNSPECIFIED, 0),
        ReuseMode {
            reuse_addr: false,
            reuse_port: false,
        },
    )
    .and_then(UdpSocket::from_std)
    {
        Ok(sock) => {
            let port = sock.local_addr().map(|a| a.port()).unwrap_or(0);
            emit_log(
                logger,
                &format!("lan_discovery: bound ephemeral unicast-reply socket on port {port}"),
            );
            Some(sock)
        }
        Err(err) => {
            emit_log(
                logger,
                &format!("lan_discovery: ephemeral unicast-reply socket bind failed: {err}"),
            );
            None
        }
    }
}

/// Encodes a dotted DNS name into wire-format length-prefixed labels terminated by `0x00`.
pub fn encode_dns_name(name: &str) -> Result<Vec<u8>, String> {
    let mut out = Vec::new();
    for label in name
        .trim_end_matches('.')
        .split('.')
        .filter(|s| !s.is_empty())
    {
        let bytes = label.as_bytes();
        if bytes.is_empty() || bytes.len() > 63 {
            return Err(format!("Invalid DNS label length: {label}"));
        }
        out.push(bytes.len() as u8);
        out.extend_from_slice(bytes);
    }
    out.push(0);
    Ok(out)
}

/// Builds a single-question mDNS query packet for `name` and DNS record `qtype`.
pub fn build_mdns_query_for(
    name: &str,
    qtype: u16,
    unicast_response: bool,
) -> Result<Vec<u8>, String> {
    let mut pkt = Vec::with_capacity(32);
    // 12-byte header: ID=0, Flags=0, QDCOUNT=1, AN=NS=AR=0.
    pkt.extend_from_slice(&[0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0]);
    pkt.extend_from_slice(&encode_dns_name(name)?);
    pkt.extend_from_slice(&qtype.to_be_bytes());
    let qclass = if unicast_response {
        QCLASS_IN | QCLASS_UNICAST_RESPONSE
    } else {
        QCLASS_IN
    };
    pkt.extend_from_slice(&qclass.to_be_bytes());
    Ok(pkt)
}

/// Builds a standard mDNS PTR query packet for `service_name`.
pub fn build_mdns_query(service_name: &str) -> Result<Vec<u8>, String> {
    build_mdns_query_for(service_name, TYPE_PTR, false)
}

/// Decodes a DNS wire-format name with compression-pointer cycle protection.
pub fn decode_dns_name(buf: &[u8], start_offset: usize) -> Option<(String, usize)> {
    if start_offset >= buf.len() {
        return None;
    }
    let mut labels = Vec::new();
    let mut offset = start_offset;
    let mut next_offset: Option<usize> = None;
    let mut jumps = 0usize;
    let mut visited = HashSet::new();

    while offset < buf.len() {
        let len = buf[offset];
        if len == 0 {
            if next_offset.is_none() {
                next_offset = Some(offset + 1);
            }
            break;
        }
        if (len & 0xc0) == 0xc0 {
            if offset + 1 >= buf.len() {
                return None;
            }
            let pointer = (usize::from(len & 0x3f) << 8) | usize::from(buf[offset + 1]);
            jumps += 1;
            if pointer >= buf.len() || !visited.insert(pointer) || jumps > MAX_POINTER_JUMPS {
                return None;
            }
            if next_offset.is_none() {
                next_offset = Some(offset + 2);
            }
            offset = pointer;
            continue;
        }
        if (len & 0xc0) != 0 {
            return None;
        }
        offset += 1;
        let end = offset + usize::from(len);
        if end > buf.len() {
            return None;
        }
        let label = std::str::from_utf8(&buf[offset..end]).ok()?;
        labels.push(label);
        offset = end;
    }

    next_offset.map(|n| (labels.join("."), n))
}

fn parse_txt_record(rdata: &[u8]) -> BTreeMap<String, String> {
    let mut txt = BTreeMap::new();
    let mut offset = 0usize;
    while offset < rdata.len() {
        let len = usize::from(rdata[offset]);
        offset += 1;
        if offset + len > rdata.len() {
            break;
        }
        let entry = String::from_utf8_lossy(&rdata[offset..offset + len]);
        offset += len;
        if let Some(eq) = entry.find('=') {
            if eq > 0 {
                txt.insert(entry[..eq].to_owned(), entry[eq + 1..].to_owned());
            }
        } else if !entry.is_empty() {
            txt.insert(entry.into_owned(), String::new());
        }
    }
    txt
}

fn read_u16(buf: &[u8], offset: usize) -> Option<u16> {
    let bytes: [u8; 2] = buf.get(offset..offset + 2)?.try_into().ok()?;
    Some(u16::from_be_bytes(bytes))
}

fn read_u32(buf: &[u8], offset: usize) -> Option<u32> {
    let bytes: [u8; 4] = buf.get(offset..offset + 4)?.try_into().ok()?;
    Some(u32::from_be_bytes(bytes))
}

/// Parses PTR, SRV, A, and TXT records from a raw mDNS UDP datagram.
pub fn parse_mdns_packet(buf: &[u8]) -> Option<Vec<MdnsRecord>> {
    if buf.len() < 12 {
        return None;
    }
    let qd_count = usize::from(read_u16(buf, 4)?);
    let an_count = usize::from(read_u16(buf, 6)?);
    let ns_count = usize::from(read_u16(buf, 8)?);
    let ar_count = usize::from(read_u16(buf, 10)?);

    let mut offset = 12usize;
    for _ in 0..qd_count {
        let (_, next) = decode_dns_name(buf, offset)?;
        if next + 4 > buf.len() {
            return None;
        }
        offset = next + 4;
    }

    let mut records = Vec::new();
    let total = an_count + ns_count + ar_count;
    for _ in 0..total {
        let (name, next) = match decode_dns_name(buf, offset) {
            Some(v) => v,
            None => break,
        };
        if next + 10 > buf.len() {
            break;
        }
        let rr_type = read_u16(buf, next)?;
        let ttl = read_u32(buf, next + 4)?;
        let rd_len = usize::from(read_u16(buf, next + 8)?);
        let rdata_start = next + 10;
        let rdata_end = rdata_start + rd_len;
        if rdata_end > buf.len() {
            break;
        }
        offset = rdata_end;

        match rr_type {
            TYPE_PTR => {
                if let Some((target, _)) = decode_dns_name(buf, rdata_start) {
                    records.push(MdnsRecord::Ptr { name, ttl, target });
                }
            }
            TYPE_SRV => {
                if rd_len < 6 {
                    continue;
                }
                let priority = read_u16(buf, rdata_start)?;
                let weight = read_u16(buf, rdata_start + 2)?;
                let port = read_u16(buf, rdata_start + 4)?;
                if let Some((target, _)) = decode_dns_name(buf, rdata_start + 6) {
                    records.push(MdnsRecord::Srv {
                        name,
                        ttl,
                        priority,
                        weight,
                        port,
                        target,
                    });
                }
            }
            TYPE_A => {
                if rd_len != 4 {
                    continue;
                }
                let ip = Ipv4Addr::new(
                    buf[rdata_start],
                    buf[rdata_start + 1],
                    buf[rdata_start + 2],
                    buf[rdata_start + 3],
                );
                records.push(MdnsRecord::A { name, ttl, ip });
            }
            TYPE_TXT => {
                records.push(MdnsRecord::Txt {
                    name,
                    ttl,
                    txt: parse_txt_record(&buf[rdata_start..rdata_end]),
                });
            }
            _ => {}
        }
    }
    Some(records)
}

/// Unescapes Avahi parsable-mode `\DDD` decimal byte escapes (e.g. `\032` -> space).
pub fn unescape_avahi_field(input: &str) -> String {
    let bytes = input.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0usize;
    while i < bytes.len() {
        if bytes[i] == b'\\'
            && i + 3 < bytes.len()
            && bytes[i + 1].is_ascii_digit()
            && bytes[i + 2].is_ascii_digit()
            && bytes[i + 3].is_ascii_digit()
        {
            let val = u16::from(bytes[i + 1] - b'0') * 100
                + u16::from(bytes[i + 2] - b'0') * 10
                + u16::from(bytes[i + 3] - b'0');
            if val <= 255 {
                out.push(val as u8);
                i += 4;
                continue;
            }
        }
        out.push(bytes[i]);
        i += 1;
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// Parses the TXT column emitted by `avahi-browse -r -p` (quoted space-separated tokens).
pub fn parse_avahi_txt_field(raw: &str) -> BTreeMap<String, String> {
    let mut txt = BTreeMap::new();
    let mut chars = raw.chars().peekable();
    while let Some(c) = chars.next() {
        if c != '"' {
            continue;
        }
        let mut token = String::new();
        while let Some(tc) = chars.next() {
            if tc == '"' {
                break;
            }
            if tc == '\\' {
                if let Some(&next) = chars.peek() {
                    if next == '"' || next == '\\' || next == ';' {
                        token.push(chars.next().unwrap());
                        continue;
                    }
                }
            }
            token.push(tc);
        }
        let decoded = unescape_avahi_field(&token);
        if let Some(eq) = decoded.find('=') {
            if eq > 0 {
                txt.insert(decoded[..eq].to_owned(), decoded[eq + 1..].to_owned());
            }
        } else if !decoded.is_empty() {
            txt.insert(decoded, String::new());
        }
    }
    txt
}

/// Strips `.local` / trailing dot from a service name for `avahi-browse` CLI arguments.
/// Rejects empty values and strings starting with `-` so the argument cannot be parsed as a flag.
pub fn avahi_service_type_arg(service_name: &str) -> Option<String> {
    let trimmed = service_name.trim().trim_end_matches('.');
    let without_local =
        if trimmed.len() >= 6 && trimmed[trimmed.len() - 6..].eq_ignore_ascii_case(".local") {
            &trimmed[..trimmed.len() - 6]
        } else {
            trimmed
        };
    if without_local.is_empty() || without_local.starts_with('-') {
        return None;
    }
    Some(without_local.to_owned())
}

/// Parses resolved IPv4 records from `avahi-browse -t -r -p <service>` stdout.
pub fn parse_avahi_browse_output(output: &str, service_name: &str) -> Vec<AvahiResolvedHost> {
    let Some(expected_type) = avahi_service_type_arg(service_name) else {
        return Vec::new();
    };
    let mut hosts = Vec::new();
    for line in output.lines() {
        let fields: Vec<&str> = line.split(';').collect();
        if fields.len() < 10 || fields[0] != "=" || fields[2] != "IPv4" {
            continue;
        }
        if !fields[4].eq_ignore_ascii_case(&expected_type) {
            continue;
        }
        let Ok(ip) = fields[7].trim().parse::<Ipv4Addr>() else {
            continue;
        };
        if !is_usable_lan_ipv4(ip) {
            continue;
        }
        let Ok(port) = fields[8].trim().parse::<u16>() else {
            continue;
        };
        if port == 0 {
            continue;
        }
        let raw_instance = unescape_avahi_field(fields[3]);
        let instance_name = if raw_instance.is_empty() {
            continue;
        } else {
            format!("{raw_instance}.{expected_type}.local")
        };
        let hostname = unescape_avahi_field(fields[6]);
        let txt_raw = fields[9..].join(";");
        let txt = parse_avahi_txt_field(&txt_raw);
        hosts.push(AvahiResolvedHost {
            instance_name,
            hostname,
            ip,
            port,
            txt,
        });
    }
    hosts
}

/// Returns `true` when AppImage loader environment overrides should be stripped before
/// spawning a host system binary like `avahi-browse`.
pub fn should_strip_appimage_loader_env(appdir: Option<&str>) -> bool {
    appdir.is_some_and(|v| !v.trim().is_empty())
}

fn instance_display_name(instance_name: &str, service_name: &str) -> String {
    let suffix = format!(".{service_name}");
    if instance_name.len() > suffix.len()
        && instance_name[instance_name.len() - suffix.len()..].eq_ignore_ascii_case(&suffix)
    {
        return instance_name[..instance_name.len() - suffix.len()].to_owned();
    }
    instance_name
        .split('.')
        .next()
        .filter(|s| !s.is_empty())
        .unwrap_or(instance_name)
        .to_owned()
}

fn strip_local_suffix(target: &str) -> String {
    let trimmed = target.trim_end_matches('.');
    if trimmed.len() >= 6 && trimmed[trimmed.len() - 6..].eq_ignore_ascii_case(".local") {
        trimmed[..trimmed.len() - 6].to_owned()
    } else {
        trimmed.to_owned()
    }
}

struct SrvEntry {
    instance_name: String,
    target: String,
    port: u16,
    last_seen: u64,
}

struct TxtEntry {
    txt: BTreeMap<String, String>,
    #[allow(dead_code)]
    last_seen: u64,
}

struct AddrEntry {
    ip: Ipv4Addr,
    last_seen: u64,
    is_sender_fallback: bool,
}

struct DiscoveryState {
    service_name: String,
    host_ttl_ms: u64,
    ptr_instances: BTreeMap<String, String>, // lower -> original case
    srv_by_instance: HashMap<String, SrvEntry>,
    txt_by_instance: HashMap<String, TxtEntry>,
    ip_by_target: HashMap<String, AddrEntry>,
    last_followup_ms: HashMap<(String, u16), u64>,
    current_hosts: Vec<LanHost>,
    last_comparable_json: String,
}

impl DiscoveryState {
    fn new(service_name: String, host_ttl_ms: u64) -> Self {
        Self {
            service_name,
            host_ttl_ms,
            ptr_instances: BTreeMap::new(),
            srv_by_instance: HashMap::new(),
            txt_by_instance: HashMap::new(),
            ip_by_target: HashMap::new(),
            last_followup_ms: HashMap::new(),
            current_hosts: Vec::new(),
            last_comparable_json: "[]".to_owned(),
        }
    }

    fn record_a(&mut self, target_lower: String, ip: Ipv4Addr, ts: u64) {
        let usable = is_usable_lan_ipv4(ip);
        if let Some(existing) = self.ip_by_target.get(&target_lower) {
            let existing_fresh = ts.saturating_sub(existing.last_seen) <= self.host_ttl_ms;
            let existing_usable = is_usable_lan_ipv4(existing.ip);
            if existing_fresh && existing_usable {
                // Keep a fresh usable LAN IPv4 (authoritative A record or sender-address
                // fallback) rather than clobbering it with link-local/loopback/multicast.
                if !usable {
                    return;
                }
                // Prefer a private LAN address when a host advertises both a LAN address and
                // a CGNAT/VPN/public address for the same target hostname.
                if !existing.is_sender_fallback && existing.ip.is_private() && !ip.is_private() {
                    return;
                }
            }
        }
        self.ip_by_target.insert(
            target_lower,
            AddrEntry {
                ip,
                last_seen: ts,
                is_sender_fallback: false,
            },
        );
    }

    fn record_sender_fallback(&mut self, target_lower: String, ip: Ipv4Addr, ts: u64) {
        if !is_usable_lan_ipv4(ip) {
            return;
        }
        if let Some(existing) = self.ip_by_target.get_mut(&target_lower) {
            let existing_fresh = ts.saturating_sub(existing.last_seen) <= self.host_ttl_ms;
            if existing_fresh && !existing.is_sender_fallback && is_usable_lan_ipv4(existing.ip) {
                return;
            }
            existing.ip = ip;
            existing.last_seen = ts;
            existing.is_sender_fallback = true;
            return;
        }
        self.ip_by_target.insert(
            target_lower,
            AddrEntry {
                ip,
                last_seen: ts,
                is_sender_fallback: true,
            },
        );
    }

    fn ingest(
        &mut self,
        packet: &[u8],
        sender_ip: Option<Ipv4Addr>,
        ts: u64,
    ) -> Option<Vec<LanHost>> {
        let records = parse_mdns_packet(packet)?;
        if records.is_empty() {
            return None;
        }
        let service_lower = self.service_name.trim_end_matches('.').to_ascii_lowercase();
        let dot_service = format!(".{service_lower}");

        for rec in records {
            match rec {
                MdnsRecord::Ptr { name, ttl, target } => {
                    if name.trim_end_matches('.').to_ascii_lowercase() == service_lower {
                        let target_lower = target.trim_end_matches('.').to_ascii_lowercase();
                        if ttl == 0 {
                            self.ptr_instances.remove(&target_lower);
                            self.srv_by_instance.remove(&target_lower);
                        } else {
                            self.ptr_instances.insert(target_lower, target);
                        }
                    }
                }
                MdnsRecord::Srv {
                    name,
                    ttl,
                    port,
                    target,
                    ..
                } => {
                    let name_lower = name.trim_end_matches('.').to_ascii_lowercase();
                    if name_lower.ends_with(&dot_service)
                        || self.ptr_instances.contains_key(&name_lower)
                    {
                        if ttl == 0 {
                            self.srv_by_instance.remove(&name_lower);
                        } else {
                            let target_lower = target.trim_end_matches('.').to_ascii_lowercase();
                            self.ptr_instances
                                .entry(name_lower.clone())
                                .or_insert_with(|| name.clone());
                            self.srv_by_instance.insert(
                                name_lower,
                                SrvEntry {
                                    instance_name: name,
                                    target,
                                    port,
                                    last_seen: ts,
                                },
                            );
                            if let Some(ip) = sender_ip {
                                self.record_sender_fallback(target_lower, ip, ts);
                            }
                        }
                    }
                }
                MdnsRecord::Txt { name, txt, .. } => {
                    let name_lower = name.trim_end_matches('.').to_ascii_lowercase();
                    if name_lower.ends_with(&dot_service)
                        || self.ptr_instances.contains_key(&name_lower)
                    {
                        self.txt_by_instance
                            .insert(name_lower, TxtEntry { txt, last_seen: ts });
                    }
                }
                MdnsRecord::A { name, ttl, ip } => {
                    let name_lower = name.trim_end_matches('.').to_ascii_lowercase();
                    if ttl == 0 {
                        self.ip_by_target.remove(&name_lower);
                    } else {
                        self.record_a(name_lower, ip, ts);
                    }
                }
            }
        }
        self.rebuild(ts)
    }

    #[cfg_attr(not(target_os = "linux"), allow(dead_code))]
    fn ingest_resolved_host(&mut self, host: AvahiResolvedHost, ts: u64) -> Option<Vec<LanHost>> {
        let name_lower = host
            .instance_name
            .trim_end_matches('.')
            .to_ascii_lowercase();
        let target_lower = host.hostname.trim_end_matches('.').to_ascii_lowercase();
        self.ptr_instances
            .entry(name_lower.clone())
            .or_insert_with(|| host.instance_name.clone());
        self.srv_by_instance.insert(
            name_lower.clone(),
            SrvEntry {
                instance_name: host.instance_name,
                target: host.hostname,
                port: host.port,
                last_seen: ts,
            },
        );
        if !host.txt.is_empty() {
            self.txt_by_instance.insert(
                name_lower,
                TxtEntry {
                    txt: host.txt,
                    last_seen: ts,
                },
            );
        }
        self.record_a(target_lower, host.ip, ts);
        self.rebuild(ts)
    }

    fn pending_followups(&mut self, ts: u64) -> Vec<(String, u16)> {
        let mut wanted = Vec::new();
        let mut seen = HashSet::new();

        for (inst_lower, inst_name) in &self.ptr_instances {
            if !self.srv_by_instance.contains_key(inst_lower) {
                for qtype in [TYPE_SRV, TYPE_TXT] {
                    let key = (inst_lower.clone(), qtype);
                    let recently_queried = self
                        .last_followup_ms
                        .get(&key)
                        .is_some_and(|&prev| ts.saturating_sub(prev) < FOLLOWUP_QUERY_COOLDOWN_MS);
                    if !recently_queried && seen.insert(key.clone()) {
                        self.last_followup_ms.insert(key, ts);
                        wanted.push((inst_name.clone(), qtype));
                    }
                }
            }
        }

        for srv in self.srv_by_instance.values() {
            let target_lower = srv.target.trim_end_matches('.').to_ascii_lowercase();
            let has_fresh_a = self.ip_by_target.get(&target_lower).is_some_and(|a| {
                !a.is_sender_fallback
                    && is_usable_lan_ipv4(a.ip)
                    && ts.saturating_sub(a.last_seen) <= self.host_ttl_ms
            });
            if !has_fresh_a && !target_lower.is_empty() {
                let key = (target_lower, TYPE_A);
                let recently_queried = self
                    .last_followup_ms
                    .get(&key)
                    .is_some_and(|&prev| ts.saturating_sub(prev) < FOLLOWUP_QUERY_COOLDOWN_MS);
                if !recently_queried && seen.insert(key.clone()) {
                    self.last_followup_ms.insert(key, ts);
                    wanted.push((srv.target.clone(), TYPE_A));
                }
            }
        }

        wanted
    }

    fn rebuild(&mut self, ts: u64) -> Option<Vec<LanHost>> {
        let expired: Vec<String> = self
            .srv_by_instance
            .iter()
            .filter(|(_, srv)| ts.saturating_sub(srv.last_seen) > self.host_ttl_ms)
            .map(|(k, _)| k.clone())
            .collect();
        for key in expired {
            self.srv_by_instance.remove(&key);
            self.txt_by_instance.remove(&key);
            self.ptr_instances.remove(&key);
        }
        self.ip_by_target
            .retain(|_, addr| ts.saturating_sub(addr.last_seen) <= self.host_ttl_ms);
        self.last_followup_ms
            .retain(|_, last| ts.saturating_sub(*last) <= self.host_ttl_ms);

        let mut results = Vec::new();
        let mut seen = HashSet::new();
        for (key, srv) in &self.srv_by_instance {
            let target_lower = srv.target.trim_end_matches('.').to_ascii_lowercase();
            let Some(addr) = self.ip_by_target.get(&target_lower) else {
                continue;
            };
            if ts.saturating_sub(addr.last_seen) > self.host_ttl_ms {
                continue;
            }
            let ip_str = addr.ip.to_string();
            let host_key = format!("{ip_str}:{}", srv.port);
            if !seen.insert(host_key) {
                continue;
            }
            let txt = self
                .txt_by_instance
                .get(key)
                .map(|t| t.txt.clone())
                .unwrap_or_default();
            results.push(LanHost {
                id: format!("lan:{ip_str}:{}", srv.port),
                name: instance_display_name(&srv.instance_name, &self.service_name),
                hostname: strip_local_suffix(&srv.target),
                address: ip_str,
                port: srv.port,
                txt,
                route: "lan".to_owned(),
                online: true,
                last_seen: srv.last_seen.max(addr.last_seen),
            });
        }
        results.sort_by(|a, b| a.name.cmp(&b.name).then_with(|| a.address.cmp(&b.address)));
        let comparable: Vec<serde_json::Value> = results
            .iter()
            .map(|h| {
                serde_json::json!({
                    "id": h.id,
                    "name": h.name,
                    "hostname": h.hostname,
                    "address": h.address,
                    "port": h.port,
                    "txt": h.txt,
                    "route": h.route,
                    "online": h.online,
                })
            })
            .collect();
        let comparable_json = serde_json::to_string(&comparable).unwrap_or_default();
        self.current_hosts = results;
        if comparable_json != self.last_comparable_json {
            self.last_comparable_json = comparable_json;
            Some(self.current_hosts.clone())
        } else {
            None
        }
    }
}

fn summarize_hosts(hosts: &[LanHost]) -> String {
    if hosts.is_empty() {
        return "0 host(s)".to_owned();
    }
    let items: Vec<String> = hosts
        .iter()
        .take(8)
        .map(|h| format!("{}@{}:{}", h.name, h.address, h.port))
        .collect();
    if hosts.len() > 8 {
        format!(
            "{} host(s): {} (+{} more)",
            hosts.len(),
            items.join(", "),
            hosts.len() - 8
        )
    } else {
        format!("{} host(s): {}", hosts.len(), items.join(", "))
    }
}

fn format_interfaces(interfaces: &[Ipv4Addr]) -> String {
    if interfaces.is_empty() {
        "none (using default route 0.0.0.0)".to_owned()
    } else {
        interfaces
            .iter()
            .map(ToString::to_string)
            .collect::<Vec<_>>()
            .join(", ")
    }
}

fn maybe_log_empty_once(
    state: &Arc<Mutex<DiscoveryState>>,
    warned_empty: &mut bool,
    logger: &Option<LogFn>,
) {
    if *warned_empty {
        return;
    }
    *warned_empty = true;
    let empty = state
        .lock()
        .map(|g| g.current_hosts.is_empty())
        .unwrap_or(true);
    if empty {
        emit_log(
            logger,
            "lan_discovery: no hosts discovered yet; inspect bind/interface/send diagnostics above",
        );
    }
}

#[derive(Default)]
struct QueryTracker {
    joined_ifaces: BTreeSet<Ipv4Addr>,
    joined_unspecified: bool,
    warned_join_errs: HashSet<Ipv4Addr>,
    warned_mcast_send_errs: HashSet<Ipv4Addr>,
    warned_unicast_send_errs: HashSet<Ipv4Addr>,
}

struct QueryPlan<'a> {
    multicast: &'a [u8],
    unicast: &'a [u8],
    target: SocketAddr,
    mcast_standard_port: bool,
}

fn sync_multicast_membership(
    socket: &UdpSocket,
    tracker: &mut QueryTracker,
    interfaces: &[Ipv4Addr],
    logger: &Option<LogFn>,
) {
    if interfaces.is_empty() {
        if !tracker.joined_unspecified {
            match socket.join_multicast_v4(MDNS_ADDRESS, Ipv4Addr::UNSPECIFIED) {
                Ok(()) => {
                    tracker.joined_unspecified = true;
                    tracker.warned_join_errs.remove(&Ipv4Addr::UNSPECIFIED);
                    emit_log(
                        logger,
                        "lan_discovery: no eligible multicast IPv4 interfaces enumerated; joined 224.0.0.251 on default interface (0.0.0.0)",
                    );
                }
                Err(err) => {
                    if tracker.warned_join_errs.insert(Ipv4Addr::UNSPECIFIED) {
                        emit_log(
                            logger,
                            &format!("lan_discovery: join 224.0.0.251 on 0.0.0.0 failed: {err}"),
                        );
                    }
                }
            }
        }
        return;
    }

    if tracker.joined_unspecified {
        let _ = socket.leave_multicast_v4(MDNS_ADDRESS, Ipv4Addr::UNSPECIFIED);
        tracker.joined_unspecified = false;
    }

    let current: BTreeSet<Ipv4Addr> = interfaces.iter().copied().collect();
    let removed: Vec<Ipv4Addr> = tracker
        .joined_ifaces
        .difference(&current)
        .copied()
        .collect();
    for ip in removed {
        let _ = socket.leave_multicast_v4(MDNS_ADDRESS, ip);
        tracker.joined_ifaces.remove(&ip);
    }

    let mut newly_joined = Vec::new();
    for ip in current {
        if tracker.joined_ifaces.contains(&ip) {
            continue;
        }
        match socket.join_multicast_v4(MDNS_ADDRESS, ip) {
            Ok(()) => {
                tracker.joined_ifaces.insert(ip);
                tracker.warned_join_errs.remove(&ip);
                newly_joined.push(ip.to_string());
            }
            Err(err) if err.kind() == std::io::ErrorKind::AddrInUse => {
                tracker.joined_ifaces.insert(ip);
            }
            Err(err) => {
                if tracker.warned_join_errs.insert(ip) {
                    emit_log(
                        logger,
                        &format!("lan_discovery: join 224.0.0.251 on {ip} failed: {err}"),
                    );
                }
            }
        }
    }
    if !newly_joined.is_empty() {
        emit_log(
            logger,
            &format!(
                "lan_discovery: joined 224.0.0.251 on interface(s): {}",
                newly_joined.join(", ")
            ),
        );
    }
}

async fn send_packet_on_interfaces(
    socket: &UdpSocket,
    packet: &[u8],
    target: SocketAddr,
    interfaces: &[Ipv4Addr],
    warned_send_errs: &mut HashSet<Ipv4Addr>,
    logger: &Option<LogFn>,
) {
    if packet.is_empty() {
        return;
    }
    if interfaces.is_empty() {
        let _ = SockRef::from(socket).set_multicast_if_v4(&Ipv4Addr::UNSPECIFIED);
        if let Err(err) = socket.send_to(packet, target).await {
            if warned_send_errs.insert(Ipv4Addr::UNSPECIFIED) {
                emit_log(logger, &format!("lan_discovery: send query failed: {err}"));
            }
        } else {
            warned_send_errs.remove(&Ipv4Addr::UNSPECIFIED);
        }
        return;
    }

    for &iface in interfaces {
        if let Err(err) = SockRef::from(socket).set_multicast_if_v4(&iface) {
            if warned_send_errs.insert(iface) {
                emit_log(
                    logger,
                    &format!("lan_discovery: set IP_MULTICAST_IF={iface} failed: {err}"),
                );
            }
            continue;
        }
        match socket.send_to(packet, target).await {
            Ok(_) => {
                warned_send_errs.remove(&iface);
            }
            Err(err) => {
                if warned_send_errs.insert(iface) {
                    emit_log(
                        logger,
                        &format!("lan_discovery: send query on {iface} failed: {err}"),
                    );
                }
            }
        }
    }
}

async fn send_queries_only(
    mcast_socket: &UdpSocket,
    unicast_socket: Option<&UdpSocket>,
    plan: &QueryPlan<'_>,
    interfaces: &[Ipv4Addr],
    tracker: &mut QueryTracker,
    logger: &Option<LogFn>,
) {
    if plan.mcast_standard_port {
        send_packet_on_interfaces(
            mcast_socket,
            plan.multicast,
            plan.target,
            interfaces,
            &mut tracker.warned_mcast_send_errs,
            logger,
        )
        .await;
    } else {
        // The fallback socket is bound to an ephemeral port, so it cannot receive multicast
        // replies sent to 224.0.0.251:5353. Ask for unicast responses (QU) and also keep the
        // standard multicast query for responders that only answer QM.
        send_packet_on_interfaces(
            mcast_socket,
            plan.unicast,
            plan.target,
            interfaces,
            &mut tracker.warned_mcast_send_errs,
            logger,
        )
        .await;
        send_packet_on_interfaces(
            mcast_socket,
            plan.multicast,
            plan.target,
            interfaces,
            &mut tracker.warned_mcast_send_errs,
            logger,
        )
        .await;
    }
    if let Some(usock) = unicast_socket {
        send_packet_on_interfaces(
            usock,
            plan.unicast,
            plan.target,
            interfaces,
            &mut tracker.warned_unicast_send_errs,
            logger,
        )
        .await;
    }
}

async fn sync_and_send_queries(
    mcast_socket: &UdpSocket,
    unicast_socket: Option<&UdpSocket>,
    plan: &QueryPlan<'_>,
    interfaces: &[Ipv4Addr],
    tracker: &mut QueryTracker,
    logger: &Option<LogFn>,
) {
    if plan.mcast_standard_port {
        sync_multicast_membership(mcast_socket, tracker, interfaces, logger);
    }
    send_queries_only(
        mcast_socket,
        unicast_socket,
        plan,
        interfaces,
        tracker,
        logger,
    )
    .await;
}

async fn send_followups(
    state: &Arc<Mutex<DiscoveryState>>,
    mcast_socket: &UdpSocket,
    unicast_socket: Option<&UdpSocket>,
    plan: &QueryPlan<'_>,
    interfaces: &[Ipv4Addr],
    tracker: &mut QueryTracker,
    logger: &Option<LogFn>,
) {
    let followups = state
        .lock()
        .ok()
        .map(|mut g| g.pending_followups(now_ms()))
        .unwrap_or_default();
    for (qname, qtype) in followups {
        let Ok(multicast) = build_mdns_query_for(&qname, qtype, false) else {
            continue;
        };
        let Ok(unicast) = build_mdns_query_for(&qname, qtype, true) else {
            continue;
        };
        let followup_plan = QueryPlan {
            multicast: &multicast,
            unicast: &unicast,
            target: plan.target,
            mcast_standard_port: plan.mcast_standard_port,
        };
        send_queries_only(
            mcast_socket,
            unicast_socket,
            &followup_plan,
            interfaces,
            tracker,
            logger,
        )
        .await;
    }
}

#[cfg(target_os = "linux")]
fn spawn_avahi_browse_poll(
    service_name: String,
    state: Arc<Mutex<DiscoveryState>>,
    on_change: Arc<dyn Fn(Vec<LanHost>) + Send + Sync>,
    logger: Option<LogFn>,
    in_flight: Arc<std::sync::atomic::AtomicBool>,
    warned_unavailable: Arc<std::sync::atomic::AtomicBool>,
) {
    use std::sync::atomic::Ordering;

    let Some(service_arg) = avahi_service_type_arg(&service_name) else {
        return;
    };
    if in_flight
        .compare_exchange(false, true, Ordering::AcqRel, Ordering::Acquire)
        .is_err()
    {
        return;
    }

    let task = async move {
        let mut cmd = tokio::process::Command::new("avahi-browse");
        cmd.args(["-t", "-r", "-p", &service_arg])
            .stdin(std::process::Stdio::null())
            .stdout(std::process::Stdio::piped())
            .stderr(std::process::Stdio::piped())
            .kill_on_drop(true);
        let appdir = std::env::var(crate::platform_linux::ENV_APPDIR).ok();
        if should_strip_appimage_loader_env(appdir.as_deref()) {
            cmd.env_remove("LD_LIBRARY_PATH");
            cmd.env_remove("LD_PRELOAD");
        }

        match tokio::time::timeout(AVAHI_BROWSE_TIMEOUT, cmd.output()).await {
            Ok(Ok(output)) => {
                if !output.status.success() {
                    if !warned_unavailable.swap(true, Ordering::AcqRel) {
                        let stderr = String::from_utf8_lossy(&output.stderr);
                        emit_log(
                            &logger,
                            &format!(
                                "lan_discovery: avahi-browse exited with {}: {}",
                                output.status,
                                stderr.trim()
                            ),
                        );
                    }
                } else {
                    let stdout = String::from_utf8_lossy(&output.stdout);
                    let resolved = parse_avahi_browse_output(&stdout, &service_name);
                    if !resolved.is_empty() {
                        let ts = now_ms();
                        let mut latest_change = None;
                        if let Ok(mut g) = state.lock() {
                            for host in resolved {
                                if let Some(hosts) = g.ingest_resolved_host(host, ts) {
                                    latest_change = Some(hosts);
                                }
                            }
                        }
                        if let Some(hosts) = latest_change {
                            emit_log(
                                &logger,
                                &format!(
                                    "lan_discovery: avahi-browse updated {}",
                                    summarize_hosts(&hosts)
                                ),
                            );
                            on_change(hosts);
                        }
                    }
                }
            }
            Ok(Err(err)) => {
                if !warned_unavailable.swap(true, Ordering::AcqRel) {
                    emit_log(
                        &logger,
                        &format!("lan_discovery: avahi-browse unavailable ({err})"),
                    );
                }
            }
            Err(_) => {
                if !warned_unavailable.swap(true, Ordering::AcqRel) {
                    emit_log(&logger, "lan_discovery: avahi-browse timed out after 4s");
                }
            }
        }
        in_flight.store(false, Ordering::Release);
    };

    if let Ok(rt) = tokio::runtime::Handle::try_current() {
        rt.spawn(task);
    } else {
        tauri::async_runtime::spawn(task);
    }
}

#[cfg(target_os = "linux")]
async fn run_avahi_only_loop(
    service_name: String,
    state: Arc<Mutex<DiscoveryState>>,
    on_change: Arc<dyn Fn(Vec<LanHost>) + Send + Sync>,
    logger: Option<LogFn>,
    mut stop_rx: watch::Receiver<bool>,
    mut refresh_rx: tokio::sync::mpsc::UnboundedReceiver<()>,
) {
    let in_flight = Arc::new(std::sync::atomic::AtomicBool::new(false));
    let warned = Arc::new(std::sync::atomic::AtomicBool::new(false));
    spawn_avahi_browse_poll(
        service_name.clone(),
        Arc::clone(&state),
        Arc::clone(&on_change),
        logger.clone(),
        Arc::clone(&in_flight),
        Arc::clone(&warned),
    );
    let mut interval = tokio::time::interval(Duration::from_millis(DEFAULT_QUERY_INTERVAL_MS));
    interval.tick().await; // consume immediate tick
    let mut warned_empty = false;
    loop {
        tokio::select! {
            _ = stop_rx.changed() => {
                if *stop_rx.borrow() {
                    break;
                }
            }
            _ = refresh_rx.recv() => {
                spawn_avahi_browse_poll(
                    service_name.clone(),
                    Arc::clone(&state),
                    Arc::clone(&on_change),
                    logger.clone(),
                    Arc::clone(&in_flight),
                    Arc::clone(&warned),
                );
            }
            _ = interval.tick() => {
                let changed = state.lock().ok().and_then(|mut g| g.rebuild(now_ms()));
                if let Some(hosts) = changed {
                    emit_log(
                        &logger,
                        &format!("lan_discovery: updated {}", summarize_hosts(&hosts)),
                    );
                    on_change(hosts);
                }
                maybe_log_empty_once(&state, &mut warned_empty, &logger);
                spawn_avahi_browse_poll(
                    service_name.clone(),
                    Arc::clone(&state),
                    Arc::clone(&on_change),
                    logger.clone(),
                    Arc::clone(&in_flight),
                    Arc::clone(&warned),
                );
            }
        }
    }
}

/// Asynchronous mDNS LAN discovery service with bounded background socket task.
pub struct LanDiscovery {
    state: Arc<Mutex<DiscoveryState>>,
    stop_tx: Mutex<Option<watch::Sender<bool>>>,
    refresh_tx: Mutex<Option<tokio::sync::mpsc::UnboundedSender<()>>>,
    on_change: Arc<dyn Fn(Vec<LanHost>) + Send + Sync>,
    logger: Option<LogFn>,
}

impl LanDiscovery {
    /// Creates a new discovery controller for `service_name`.
    pub fn new(
        service_name: impl Into<String>,
        on_change: Arc<dyn Fn(Vec<LanHost>) + Send + Sync>,
    ) -> Self {
        Self {
            state: Arc::new(Mutex::new(DiscoveryState::new(
                service_name.into(),
                DEFAULT_HOST_TTL_MS,
            ))),
            stop_tx: Mutex::new(None),
            refresh_tx: Mutex::new(None),
            on_change,
            logger: None,
        }
    }

    /// Attaches a concise diagnostic logger callback.
    pub fn with_logger(mut self, logger: Arc<dyn Fn(&str) + Send + Sync>) -> Self {
        self.logger = Some(logger);
        self
    }

    /// Returns a cloned snapshot of currently discovered hosts.
    pub fn get_hosts(&self) -> Vec<LanHost> {
        self.state
            .lock()
            .map(|g| g.current_hosts.clone())
            .unwrap_or_default()
    }

    /// Processes a raw mDNS packet deterministically (used in unit tests).
    pub fn handle_packet(&self, packet: &[u8], sender_ip: Option<Ipv4Addr>, ts: u64) {
        let changed = self
            .state
            .lock()
            .ok()
            .and_then(|mut g| g.ingest(packet, sender_ip, ts));
        if let Some(hosts) = changed {
            (self.on_change)(hosts);
        }
    }

    /// Sends an immediate refresh query and prunes expired hosts.
    pub fn refresh(&self) {
        let changed = self.state.lock().ok().and_then(|mut g| g.rebuild(now_ms()));
        if let Some(hosts) = changed {
            emit_log(
                &self.logger,
                &format!("lan_discovery: updated {}", summarize_hosts(&hosts)),
            );
            (self.on_change)(hosts);
        }
        if let Ok(guard) = self.refresh_tx.lock() {
            if let Some(tx) = guard.as_ref() {
                let _ = tx.send(());
            }
        }
    }

    /// Starts the background UDP mDNS discovery task on the active Tokio runtime.
    pub fn start(&self) {
        let Ok(mut stop_guard) = self.stop_tx.lock() else {
            return;
        };
        if stop_guard.is_some() {
            return;
        }
        let (stop_tx, mut stop_rx) = watch::channel(false);
        let (refresh_tx, mut refresh_rx) = tokio::sync::mpsc::unbounded_channel::<()>();
        *stop_guard = Some(stop_tx);
        drop(stop_guard);
        if let Ok(mut ref_guard) = self.refresh_tx.lock() {
            *ref_guard = Some(refresh_tx);
        }

        let state = Arc::clone(&self.state);
        let on_change = Arc::clone(&self.on_change);
        let logger = self.logger.clone();
        let service_name = state
            .lock()
            .map(|g| g.service_name.clone())
            .unwrap_or_else(|_| DEFAULT_SERVICE.to_owned());

        let discovery_task = async move {
            emit_log(
                &logger,
                &format!("lan_discovery: starting for {service_name}"),
            );
            let Some((socket, bound_port)) = bind_mdns_socket(&logger) else {
                #[cfg(target_os = "linux")]
                {
                    emit_log(
                        &logger,
                        "lan_discovery: raw UDP socket unavailable; using avahi-browse fallback",
                    );
                    run_avahi_only_loop(
                        service_name,
                        state,
                        on_change,
                        logger,
                        stop_rx,
                        refresh_rx,
                    )
                    .await;
                }
                return;
            };

            let mcast_standard_port = bound_port == MDNS_PORT;
            let unicast_socket = if mcast_standard_port {
                bind_ephemeral_query_socket(&logger)
            } else {
                None
            };
            let target_addr = SocketAddr::V4(SocketAddrV4::new(MDNS_ADDRESS, MDNS_PORT));
            let mcast_query =
                build_mdns_query_for(&service_name, TYPE_PTR, false).unwrap_or_default();
            let unicast_query =
                build_mdns_query_for(&service_name, TYPE_PTR, true).unwrap_or_default();
            let plan = QueryPlan {
                multicast: &mcast_query,
                unicast: &unicast_query,
                target: target_addr,
                mcast_standard_port,
            };
            let mut tracker = QueryTracker::default();

            #[cfg(target_os = "linux")]
            let avahi_in_flight = Arc::new(std::sync::atomic::AtomicBool::new(false));
            #[cfg(target_os = "linux")]
            let avahi_warned = Arc::new(std::sync::atomic::AtomicBool::new(false));

            let mut interfaces = list_multicast_ipv4_interfaces();
            emit_log(
                &logger,
                &format!(
                    "lan_discovery: eligible multicast IPv4 interface(s): {}",
                    format_interfaces(&interfaces)
                ),
            );
            sync_and_send_queries(
                &socket,
                unicast_socket.as_ref(),
                &plan,
                &interfaces,
                &mut tracker,
                &logger,
            )
            .await;
            #[cfg(target_os = "linux")]
            spawn_avahi_browse_poll(
                service_name.clone(),
                Arc::clone(&state),
                Arc::clone(&on_change),
                logger.clone(),
                Arc::clone(&avahi_in_flight),
                Arc::clone(&avahi_warned),
            );

            let mut interval =
                tokio::time::interval(Duration::from_millis(DEFAULT_QUERY_INTERVAL_MS));
            interval.tick().await; // consume immediate tick
            let mut mcast_buf = [0u8; 4096];
            let mut unicast_buf = [0u8; 4096];
            let mut warned_empty = false;
            loop {
                tokio::select! {
                    _ = stop_rx.changed() => {
                        if *stop_rx.borrow() {
                            break;
                        }
                    }
                    _ = refresh_rx.recv() => {
                        interfaces = list_multicast_ipv4_interfaces();
                        sync_and_send_queries(
                            &socket,
                            unicast_socket.as_ref(),
                            &plan,
                            &interfaces,
                            &mut tracker,
                            &logger,
                        ).await;
                        #[cfg(target_os = "linux")]
                        spawn_avahi_browse_poll(
                            service_name.clone(),
                            Arc::clone(&state),
                            Arc::clone(&on_change),
                            logger.clone(),
                            Arc::clone(&avahi_in_flight),
                            Arc::clone(&avahi_warned),
                        );
                    }
                    _ = interval.tick() => {
                        let changed = state.lock().ok().and_then(|mut g| g.rebuild(now_ms()));
                        if let Some(hosts) = changed {
                            emit_log(&logger, &format!("lan_discovery: updated {}", summarize_hosts(&hosts)));
                            on_change(hosts);
                        }
                        maybe_log_empty_once(&state, &mut warned_empty, &logger);
                        interfaces = list_multicast_ipv4_interfaces();
                        sync_and_send_queries(
                            &socket,
                            unicast_socket.as_ref(),
                            &plan,
                            &interfaces,
                            &mut tracker,
                            &logger,
                        ).await;
                        #[cfg(target_os = "linux")]
                        spawn_avahi_browse_poll(
                            service_name.clone(),
                            Arc::clone(&state),
                            Arc::clone(&on_change),
                            logger.clone(),
                            Arc::clone(&avahi_in_flight),
                            Arc::clone(&avahi_warned),
                        );
                    }
                    recv = socket.recv_from(&mut mcast_buf) => {
                        if let Ok((len, src)) = recv {
                            let sender_ip = match src {
                                SocketAddr::V4(v4) => Some(*v4.ip()),
                                SocketAddr::V6(_) => None,
                            };
                            let changed = state
                                .lock()
                                .ok()
                                .and_then(|mut g| g.ingest(&mcast_buf[..len], sender_ip, now_ms()));
                            if let Some(hosts) = changed {
                                emit_log(&logger, &format!("lan_discovery: mDNS updated {}", summarize_hosts(&hosts)));
                                on_change(hosts);
                            }
                            send_followups(
                                &state,
                                &socket,
                                unicast_socket.as_ref(),
                                &plan,
                                &interfaces,
                                &mut tracker,
                                &logger,
                            ).await;
                        }
                    }
                    recv = async {
                        match unicast_socket.as_ref() {
                            Some(usock) => usock.recv_from(&mut unicast_buf).await,
                            None => std::future::pending().await,
                        }
                    } => {
                        if let Ok((len, src)) = recv {
                            let sender_ip = match src {
                                SocketAddr::V4(v4) => Some(*v4.ip()),
                                SocketAddr::V6(_) => None,
                            };
                            let changed = state
                                .lock()
                                .ok()
                                .and_then(|mut g| g.ingest(&unicast_buf[..len], sender_ip, now_ms()));
                            if let Some(hosts) = changed {
                                emit_log(&logger, &format!("lan_discovery: unicast mDNS updated {}", summarize_hosts(&hosts)));
                                on_change(hosts);
                            }
                            send_followups(
                                &state,
                                &socket,
                                unicast_socket.as_ref(),
                                &plan,
                                &interfaces,
                                &mut tracker,
                                &logger,
                            ).await;
                        }
                    }
                }
            }
        };
        if let Ok(rt) = tokio::runtime::Handle::try_current() {
            rt.spawn(discovery_task);
        } else {
            tauri::async_runtime::spawn(discovery_task);
        }
    }

    /// Gracefully stops the background discovery task and releases the UDP socket.
    pub fn stop(&self) {
        if let Ok(mut guard) = self.stop_tx.lock() {
            if let Some(tx) = guard.take() {
                let _ = tx.send(true);
            }
        }
        if let Ok(mut guard) = self.refresh_tx.lock() {
            let _ = guard.take();
        }
    }
}

impl Drop for LanDiscovery {
    fn drop(&mut self) {
        self.stop();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn push_rr(pkt: &mut Vec<u8>, name: &str, rr_type: u16, ttl: u32, rdata: &[u8]) {
        pkt.extend_from_slice(&encode_dns_name(name).unwrap());
        pkt.extend_from_slice(&rr_type.to_be_bytes());
        pkt.extend_from_slice(&1u16.to_be_bytes());
        pkt.extend_from_slice(&ttl.to_be_bytes());
        pkt.extend_from_slice(&(rdata.len() as u16).to_be_bytes());
        pkt.extend_from_slice(rdata);
    }

    fn build_response_packet(
        service: &str,
        instance: &str,
        hostname: &str,
        ip: Ipv4Addr,
        port: u16,
        ttl: u32,
        txt_entries: &[&str],
    ) -> Vec<u8> {
        let mut pkt = vec![0, 0, 0x84, 0, 0, 0, 0, 4, 0, 0, 0, 0];
        let ptr_rdata = encode_dns_name(instance).unwrap();
        push_rr(&mut pkt, service, TYPE_PTR, ttl, &ptr_rdata);

        let mut srv_rdata = Vec::new();
        srv_rdata.extend_from_slice(&0u16.to_be_bytes());
        srv_rdata.extend_from_slice(&0u16.to_be_bytes());
        srv_rdata.extend_from_slice(&port.to_be_bytes());
        srv_rdata.extend_from_slice(&encode_dns_name(hostname).unwrap());
        push_rr(&mut pkt, instance, TYPE_SRV, ttl, &srv_rdata);

        let mut txt_rdata = Vec::new();
        for entry in txt_entries {
            txt_rdata.push(entry.len() as u8);
            txt_rdata.extend_from_slice(entry.as_bytes());
        }
        push_rr(&mut pkt, instance, TYPE_TXT, ttl, &txt_rdata);

        push_rr(&mut pkt, hostname, TYPE_A, ttl, &ip.octets());
        pkt
    }

    fn build_ptr_only_packet(service: &str, instance: &str, ttl: u32) -> Vec<u8> {
        let mut pkt = vec![0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0];
        let ptr_rdata = encode_dns_name(instance).unwrap();
        push_rr(&mut pkt, service, TYPE_PTR, ttl, &ptr_rdata);
        pkt
    }

    fn build_srv_only_packet(instance: &str, hostname: &str, port: u16, ttl: u32) -> Vec<u8> {
        let mut pkt = vec![0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0];
        let mut srv_rdata = Vec::new();
        srv_rdata.extend_from_slice(&0u16.to_be_bytes());
        srv_rdata.extend_from_slice(&0u16.to_be_bytes());
        srv_rdata.extend_from_slice(&port.to_be_bytes());
        srv_rdata.extend_from_slice(&encode_dns_name(hostname).unwrap());
        push_rr(&mut pkt, instance, TYPE_SRV, ttl, &srv_rdata);
        pkt
    }

    fn build_a_only_packet(hostname: &str, ip: Ipv4Addr, ttl: u32) -> Vec<u8> {
        let mut pkt = vec![0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0];
        push_rr(&mut pkt, hostname, TYPE_A, ttl, &ip.octets());
        pkt
    }

    #[test]
    fn encodes_query_and_guards_pointer_cycles() {
        let query = build_mdns_query(DEFAULT_SERVICE).unwrap();
        assert!(query.len() > 16);
        assert_eq!(query[5], 1); // QDCOUNT = 1
        assert_eq!(&query[query.len() - 2..], &QCLASS_IN.to_be_bytes());
        assert_eq!(
            &query[query.len() - 4..query.len() - 2],
            &TYPE_PTR.to_be_bytes()
        );

        let qu = build_mdns_query_for(DEFAULT_SERVICE, TYPE_PTR, true).unwrap();
        assert_eq!(
            &qu[qu.len() - 2..],
            &(QCLASS_IN | QCLASS_UNICAST_RESPONSE).to_be_bytes()
        );
        let srv = build_mdns_query_for(DEFAULT_SERVICE, TYPE_SRV, true).unwrap();
        assert_eq!(&srv[srv.len() - 4..srv.len() - 2], &TYPE_SRV.to_be_bytes());
        assert_eq!(
            &srv[srv.len() - 2..],
            &(QCLASS_IN | QCLASS_UNICAST_RESPONSE).to_be_bytes()
        );
        let long_label = format!("{}.local", "a".repeat(64));
        assert!(build_mdns_query_for(&long_label, TYPE_A, false).is_err());

        // Self-referencing compression pointer at offset 0x00 must return None.
        let cycle = [0xc0, 0x00];
        assert!(decode_dns_name(&cycle, 0).is_none());
        assert!(parse_mdns_packet(&[0, 1, 2]).is_none());
    }

    #[test]
    fn parses_records_merges_hosts_handles_goodbye_and_ttl_expiry() {
        let updates = Arc::new(Mutex::new(Vec::<Vec<LanHost>>::new()));
        let updates_ref = Arc::clone(&updates);
        let disc = LanDiscovery::new(
            DEFAULT_SERVICE,
            Arc::new(move |hosts| updates_ref.lock().unwrap().push(hosts)),
        );

        let pkt = build_response_packet(
            DEFAULT_SERVICE,
            "StudioMac._nvstream._tcp.local",
            "studio-mac.local",
            Ipv4Addr::new(192, 168, 1, 42),
            47989,
            120,
            &["platform=macos", "uniqueid=0123456789abcdef"],
        );
        disc.handle_packet(&pkt, None, 1_000);
        let hosts = disc.get_hosts();
        assert_eq!(hosts.len(), 1);
        assert_eq!(hosts[0].name, "StudioMac");
        assert_eq!(hosts[0].hostname, "studio-mac");
        assert_eq!(hosts[0].address, "192.168.1.42");
        assert_eq!(hosts[0].port, 47989);
        assert_eq!(
            hosts[0].txt.get("uniqueid").map(String::as_str),
            Some("0123456789abcdef")
        );

        // Goodbye packet (TTL=0) removes host.
        let bye = build_response_packet(
            DEFAULT_SERVICE,
            "StudioMac._nvstream._tcp.local",
            "studio-mac.local",
            Ipv4Addr::new(192, 168, 1, 42),
            47989,
            0,
            &[],
        );
        disc.handle_packet(&bye, None, 2_000);
        assert!(disc.get_hosts().is_empty());

        // TTL expiry removes unrefreshed host.
        disc.handle_packet(&pkt, None, 5_000);
        assert_eq!(disc.get_hosts().len(), 1);
        let mut st = disc.state.lock().unwrap();
        assert!(st.rebuild(5_000 + DEFAULT_HOST_TTL_MS + 1).is_some());
        assert!(st.current_hosts.is_empty());
    }

    #[test]
    fn schedules_throttled_followups_for_partial_ptr_and_srv_records() {
        let mut st = DiscoveryState::new(DEFAULT_SERVICE.to_owned(), DEFAULT_HOST_TTL_MS);

        // PTR alone triggers SRV + TXT follow-ups and throttles repeats.
        let ptr = build_ptr_only_packet(DEFAULT_SERVICE, "Fuxi._nvstream._tcp.local", 120);
        assert!(st.ingest(&ptr, None, 1_000).is_none());
        let f1 = st.pending_followups(1_000);
        assert_eq!(
            f1,
            vec![
                ("Fuxi._nvstream._tcp.local".to_owned(), TYPE_SRV),
                ("Fuxi._nvstream._tcp.local".to_owned(), TYPE_TXT),
            ]
        );
        assert!(st.pending_followups(2_000).is_empty());
        assert_eq!(
            st.pending_followups(1_000 + FOLLOWUP_QUERY_COOLDOWN_MS)
                .len(),
            2
        );

        // SRV without A (with sender_ip fallback) still requests authoritative A record.
        let srv = build_srv_only_packet("Fuxi._nvstream._tcp.local", "fuxi.local", 47989, 120);
        let hosts = st
            .ingest(&srv, Some(Ipv4Addr::new(192, 168, 1, 50)), 7_000)
            .unwrap();
        assert_eq!(hosts.len(), 1);
        assert_eq!(hosts[0].address, "192.168.1.50");
        assert_eq!(
            st.pending_followups(7_000),
            vec![("fuxi.local".to_owned(), TYPE_A)]
        );

        // Once authoritative A arrives, follow-up list becomes empty.
        let a_rec = build_a_only_packet("fuxi.local", Ipv4Addr::new(192, 168, 1, 51), 120);
        let hosts = st.ingest(&a_rec, None, 7_500).unwrap();
        assert_eq!(hosts[0].address, "192.168.1.51");
        assert!(st.pending_followups(20_000).is_empty());
    }

    #[test]
    fn preserves_usable_a_record_and_refreshes_sender_fallback() {
        let mut st = DiscoveryState::new(DEFAULT_SERVICE.to_owned(), DEFAULT_HOST_TTL_MS);

        // Repeated SRV-only packets refresh sender_ip fallback so host does not expire at 61s.
        let srv = build_srv_only_packet(
            "DeckHost._nvstream._tcp.local",
            "deck-host.local",
            47989,
            120,
        );
        st.ingest(&srv, Some(Ipv4Addr::new(192, 168, 1, 60)), 1_000);
        st.ingest(&srv, Some(Ipv4Addr::new(192, 168, 1, 60)), 40_000);
        assert!(st.rebuild(65_000).is_none());
        assert_eq!(st.current_hosts.len(), 1);

        // An unusable A record must not clobber a fresh sender-address fallback.
        let bad_a = build_a_only_packet("deck-host.local", Ipv4Addr::new(169, 254, 10, 20), 120);
        st.ingest(&bad_a, None, 65_050);
        assert_eq!(st.current_hosts[0].address, "192.168.1.60");

        // Real usable A record overrides fallback.
        let good_a = build_a_only_packet("deck-host.local", Ipv4Addr::new(192, 168, 1, 61), 120);
        st.ingest(&good_a, None, 65_100);
        assert_eq!(st.current_hosts[0].address, "192.168.1.61");

        // Private LAN address wins over CGNAT/VPN address; unusable/link-local and sender_ip
        // updates must not clobber the authoritative LAN A record.
        let cgnat_a = build_a_only_packet("deck-host.local", Ipv4Addr::new(100, 64, 1, 2), 120);
        st.ingest(&cgnat_a, None, 65_200);
        assert_eq!(st.current_hosts[0].address, "192.168.1.61");
        st.ingest(&bad_a, None, 65_250);
        assert_eq!(st.current_hosts[0].address, "192.168.1.61");

        st.ingest(&srv, Some(Ipv4Addr::new(192, 168, 1, 99)), 65_300);
        assert_eq!(st.current_hosts[0].address, "192.168.1.61");
    }

    #[cfg(unix)]
    #[test]
    fn filters_multicast_interfaces_and_shares_udp_port_with_reuse_flags() {
        let lan_flags = (libc::IFF_UP | libc::IFF_RUNNING | libc::IFF_MULTICAST) as u32;
        assert!(is_eligible_multicast_interface(
            lan_flags,
            Ipv4Addr::new(192, 168, 1, 10)
        ));
        assert!(!is_eligible_multicast_interface(
            lan_flags | (libc::IFF_LOOPBACK as u32),
            Ipv4Addr::new(127, 0, 0, 1)
        ));
        assert!(!is_eligible_multicast_interface(
            lan_flags | (libc::IFF_POINTOPOINT as u32),
            Ipv4Addr::new(100, 64, 0, 1)
        ));
        assert!(!is_eligible_multicast_interface(
            (libc::IFF_UP | libc::IFF_MULTICAST) as u32,
            Ipv4Addr::new(192, 168, 1, 10)
        ));
        assert!(!is_eligible_multicast_interface(
            (libc::IFF_UP | libc::IFF_RUNNING) as u32,
            Ipv4Addr::new(192, 168, 1, 10)
        ));
        assert!(!is_eligible_multicast_interface(
            lan_flags,
            Ipv4Addr::new(169, 254, 1, 2)
        ));
        assert!(!is_eligible_multicast_interface(
            lan_flags,
            Ipv4Addr::UNSPECIFIED
        ));
        assert!(is_usable_lan_ipv4(Ipv4Addr::new(192, 168, 1, 10)));
        assert!(is_usable_lan_ipv4(Ipv4Addr::new(10, 0, 0, 5)));
        assert!(is_usable_lan_ipv4(Ipv4Addr::new(172, 16, 0, 1)));
        assert!(is_usable_lan_ipv4(Ipv4Addr::new(100, 64, 1, 2)));
        assert!(!is_usable_lan_ipv4(Ipv4Addr::new(127, 0, 0, 1)));
        assert!(!is_usable_lan_ipv4(Ipv4Addr::new(224, 0, 0, 251)));
        assert!(!is_usable_lan_ipv4(Ipv4Addr::new(255, 255, 255, 255)));

        #[cfg(target_os = "linux")]
        {
            assert_eq!(
                mdns_bind_attempts()[0],
                ReuseMode {
                    reuse_addr: true,
                    reuse_port: false
                }
            );
            assert!(mdns_bind_attempts().iter().any(|m| m.reuse_port));
        }
        #[cfg(all(unix, not(target_os = "linux")))]
        {
            assert_eq!(
                mdns_bind_attempts()[0],
                ReuseMode {
                    reuse_addr: true,
                    reuse_port: true
                }
            );
            assert!(mdns_bind_attempts().iter().any(|m| !m.reuse_port));
        }

        // Verify reuse flags permit two sockets to bind the same port simultaneously.
        let mode = mdns_bind_attempts()[0];
        let s1 = bind_udp_v4_with_reuse(SocketAddrV4::new(Ipv4Addr::UNSPECIFIED, 0), mode).unwrap();
        let port = s1.local_addr().unwrap().port();
        let s2 = bind_udp_v4_with_reuse(SocketAddrV4::new(Ipv4Addr::UNSPECIFIED, port), mode)
            .expect("second socket should share UDP port with reuse flags");
        assert_eq!(s2.local_addr().unwrap().port(), port);

        for ip in list_multicast_ipv4_interfaces() {
            assert!(is_usable_lan_ipv4(ip));
        }
        assert_eq!(format_interfaces(&[]), "none (using default route 0.0.0.0)");
        assert_eq!(
            format_interfaces(&[Ipv4Addr::new(192, 168, 1, 10)]),
            "192.168.1.10"
        );
    }

    #[test]
    fn parses_avahi_browse_output_and_merges_resolved_hosts() {
        assert_eq!(
            unescape_avahi_field(r"Studio\032Mac\046mini"),
            "Studio Mac.mini"
        );
        assert_eq!(unescape_avahi_field(r"A\059B"), "A;B");
        let txt =
            parse_avahi_txt_field(r#""a=1\;2" "quote=\"hi\"" "path=a\\b" "name=Studio\032Deck""#);
        assert_eq!(txt.get("a").map(String::as_str), Some("1;2"));
        assert_eq!(txt.get("quote").map(String::as_str), Some("\"hi\""));
        assert_eq!(txt.get("path").map(String::as_str), Some(r"a\b"));
        assert_eq!(txt.get("name").map(String::as_str), Some("Studio Deck"));
        assert_eq!(
            avahi_service_type_arg("_nvstream._tcp.local."),
            Some("_nvstream._tcp".to_owned())
        );
        assert_eq!(avahi_service_type_arg("-bad"), None);
        assert_eq!(avahi_service_type_arg(""), None);
        assert!(should_strip_appimage_loader_env(Some("/tmp/.mount_SL")));
        assert!(!should_strip_appimage_loader_env(Some("  ")));
        assert!(!should_strip_appimage_loader_env(None));

        let output = "\
+;wlan0;IPv4;Studio\\032Mac;_nvstream._tcp;local\n\
=;wlan0;IPv6;Studio\\032Mac;_nvstream._tcp;local;studio-mac.local;fe80::1;47989;\n\
=;wlan0;IPv4;Other;_http._tcp;local;other.local;192.168.1.9;80;\n\
=;wlan0;IPv4;LinkLocal;_nvstream._tcp;local;ll.local;169.254.2.3;47989;\n\
=;wlan0;IPv4;BadPort;_nvstream._tcp;local;bp.local;192.168.1.8;0;\n\
=;wlan0;IPv4;Studio\\032Mac;_nvstream._tcp;local;studio-mac.local;192.168.1.42;47989;\"platform=macos\" \"uniqueid=abcdef01\" \"note=hi there\"\n";

        let resolved = parse_avahi_browse_output(output, DEFAULT_SERVICE);
        assert_eq!(resolved.len(), 1);
        assert_eq!(resolved[0].instance_name, "Studio Mac._nvstream._tcp.local");
        assert_eq!(resolved[0].hostname, "studio-mac.local");
        assert_eq!(resolved[0].ip, Ipv4Addr::new(192, 168, 1, 42));
        assert_eq!(resolved[0].port, 47989);
        assert_eq!(
            resolved[0].txt.get("platform").map(String::as_str),
            Some("macos")
        );
        assert_eq!(
            resolved[0].txt.get("note").map(String::as_str),
            Some("hi there")
        );

        let mut st = DiscoveryState::new(DEFAULT_SERVICE.to_owned(), DEFAULT_HOST_TTL_MS);
        let hosts = st
            .ingest_resolved_host(resolved.into_iter().next().unwrap(), 10_000)
            .unwrap();
        assert_eq!(hosts.len(), 1);
        assert_eq!(hosts[0].name, "Studio Mac");
        assert_eq!(hosts[0].hostname, "studio-mac");
        assert_eq!(hosts[0].address, "192.168.1.42");
    }

    #[test]
    fn emits_empty_discovery_diagnostic_once() {
        let logs = Arc::new(Mutex::new(Vec::<String>::new()));
        let logs_ref = Arc::clone(&logs);
        let logger: Option<LogFn> = Some(Arc::new(move |line| {
            logs_ref.lock().unwrap().push(line.to_owned());
        }));
        let state = Arc::new(Mutex::new(DiscoveryState::new(
            DEFAULT_SERVICE.to_owned(),
            DEFAULT_HOST_TTL_MS,
        )));

        let mut warned_empty = false;
        maybe_log_empty_once(&state, &mut warned_empty, &logger);
        maybe_log_empty_once(&state, &mut warned_empty, &logger);
        {
            let mut g = state.lock().unwrap();
            let pkt = build_response_packet(
                DEFAULT_SERVICE,
                "Deck._nvstream._tcp.local",
                "deck.local",
                Ipv4Addr::new(192, 168, 1, 70),
                47989,
                120,
                &["platform=linux"],
            );
            assert!(g.ingest(&pkt, None, 1_000).is_some());
        }
        let mut warned_after_host = false;
        maybe_log_empty_once(&state, &mut warned_after_host, &logger);

        let lines = logs.lock().unwrap();
        assert_eq!(lines.len(), 1);
        assert!(lines[0].contains("no hosts discovered yet"));
        assert!(!lines[0].contains('\n'));
        emit_log(&None, "ignored");
    }
}
