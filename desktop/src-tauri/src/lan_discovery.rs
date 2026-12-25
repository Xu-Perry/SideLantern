//! UDP mDNS discovery for `_nvstream._tcp.local` hosts on the local LAN.
//!
//! Mirrors `desktop/lib/lan-discovery.cjs`.

use serde::{Deserialize, Serialize};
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
const MAX_POINTER_JUMPS: usize = 16;
/// Periodic mDNS query interval.
pub const DEFAULT_QUERY_INTERVAL_MS: u64 = 15_000;
/// TTL before an unrefreshed host is pruned from the discovery snapshot.
pub const DEFAULT_HOST_TTL_MS: u64 = 60_000;

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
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

/// Encodes a dotted DNS name into wire-format length-prefixed labels terminated by `0x00`.
pub fn encode_dns_name(name: &str) -> Result<Vec<u8>, String> {
    let mut out = Vec::new();
    for label in name.trim_end_matches('.').split('.').filter(|s| !s.is_empty()) {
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

/// Builds a standard mDNS PTR query packet for `service_name`.
pub fn build_mdns_query(service_name: &str) -> Result<Vec<u8>, String> {
    let mut pkt = Vec::with_capacity(32);
    // 12-byte header: ID=0, Flags=0, QDCOUNT=1, AN=NS=AR=0.
    pkt.extend_from_slice(&[0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0]);
    pkt.extend_from_slice(&encode_dns_name(service_name)?);
    pkt.extend_from_slice(&TYPE_PTR.to_be_bytes());
    pkt.extend_from_slice(&1u16.to_be_bytes()); // QCLASS = IN
    Ok(pkt)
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
}

struct DiscoveryState {
    service_name: String,
    host_ttl_ms: u64,
    ptr_instances: BTreeSet<String>,
    srv_by_instance: HashMap<String, SrvEntry>,
    txt_by_instance: HashMap<String, TxtEntry>,
    ip_by_target: HashMap<String, AddrEntry>,
    current_hosts: Vec<LanHost>,
    last_comparable_json: String,
}

impl DiscoveryState {
    fn new(service_name: String, host_ttl_ms: u64) -> Self {
        Self {
            service_name,
            host_ttl_ms,
            ptr_instances: BTreeSet::new(),
            srv_by_instance: HashMap::new(),
            txt_by_instance: HashMap::new(),
            ip_by_target: HashMap::new(),
            current_hosts: Vec::new(),
            last_comparable_json: "[]".to_owned(),
        }
    }

    fn ingest(&mut self, packet: &[u8], sender_ip: Option<Ipv4Addr>, ts: u64) -> Option<Vec<LanHost>> {
        let records = parse_mdns_packet(packet)?;
        if records.is_empty() {
            return None;
        }
        let service_lower = self.service_name.to_ascii_lowercase();
        let dot_service = format!(".{service_lower}");

        for rec in records {
            match rec {
                MdnsRecord::Ptr { name, ttl, target } => {
                    if name.to_ascii_lowercase() == service_lower {
                        let target_lower = target.to_ascii_lowercase();
                        if ttl == 0 {
                            self.ptr_instances.remove(&target_lower);
                            self.srv_by_instance.remove(&target_lower);
                        } else {
                            self.ptr_instances.insert(target_lower);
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
                    let name_lower = name.to_ascii_lowercase();
                    if name_lower.ends_with(&dot_service) || self.ptr_instances.contains(&name_lower) {
                        if ttl == 0 {
                            self.srv_by_instance.remove(&name_lower);
                        } else {
                            let target_lower = target.to_ascii_lowercase();
                            self.ptr_instances.insert(name_lower.clone());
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
                                self.ip_by_target
                                    .entry(target_lower)
                                    .or_insert(AddrEntry { ip, last_seen: ts });
                            }
                        }
                    }
                }
                MdnsRecord::Txt { name, txt, .. } => {
                    let name_lower = name.to_ascii_lowercase();
                    if name_lower.ends_with(&dot_service) || self.ptr_instances.contains(&name_lower) {
                        self.txt_by_instance.insert(
                            name_lower,
                            TxtEntry { txt, last_seen: ts },
                        );
                    }
                }
                MdnsRecord::A { name, ttl, ip } => {
                    let name_lower = name.to_ascii_lowercase();
                    if ttl == 0 {
                        self.ip_by_target.remove(&name_lower);
                    } else {
                        self.ip_by_target
                            .insert(name_lower, AddrEntry { ip, last_seen: ts });
                    }
                }
            }
        }
        self.rebuild(ts)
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

        let mut results = Vec::new();
        let mut seen = HashSet::new();
        for (key, srv) in &self.srv_by_instance {
            let target_lower = srv.target.to_ascii_lowercase();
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

/// Asynchronous mDNS LAN discovery service with bounded background socket task.
pub struct LanDiscovery {
    state: Arc<Mutex<DiscoveryState>>,
    stop_tx: Mutex<Option<watch::Sender<bool>>>,
    refresh_tx: Mutex<Option<tokio::sync::mpsc::UnboundedSender<()>>>,
    on_change: Arc<dyn Fn(Vec<LanHost>) + Send + Sync>,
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
        }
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
        let changed = self
            .state
            .lock()
            .ok()
            .and_then(|mut g| g.rebuild(now_ms()));
        if let Some(hosts) = changed {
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
        let service_name = state
            .lock()
            .map(|g| g.service_name.clone())
            .unwrap_or_else(|_| DEFAULT_SERVICE.to_owned());

        let discovery_task = async move {
            let bind_socket = async || -> Option<UdpSocket> {
                match UdpSocket::bind(SocketAddrV4::new(Ipv4Addr::UNSPECIFIED, MDNS_PORT)).await {
                    Ok(sock) => Some(sock),
                    Err(_) => UdpSocket::bind(SocketAddrV4::new(Ipv4Addr::UNSPECIFIED, 0))
                        .await
                        .ok(),
                }
            };
            let Some(socket) = bind_socket().await else {
                return;
            };
            let _ = socket.join_multicast_v4(MDNS_ADDRESS, Ipv4Addr::UNSPECIFIED);
            let target_addr = SocketAddr::V4(SocketAddrV4::new(MDNS_ADDRESS, MDNS_PORT));
            let query = build_mdns_query(&service_name).unwrap_or_default();
            if !query.is_empty() {
                let _ = socket.send_to(&query, target_addr).await;
            }

            let mut interval =
                tokio::time::interval(Duration::from_millis(DEFAULT_QUERY_INTERVAL_MS));
            interval.tick().await; // consume immediate tick
            let mut buf = [0u8; 4096];
            loop {
                tokio::select! {
                    _ = stop_rx.changed() => {
                        if *stop_rx.borrow() {
                            break;
                        }
                    }
                    _ = refresh_rx.recv() => {
                        if !query.is_empty() {
                            let _ = socket.send_to(&query, target_addr).await;
                        }
                    }
                    _ = interval.tick() => {
                        let changed = state.lock().ok().and_then(|mut g| g.rebuild(now_ms()));
                        if let Some(hosts) = changed {
                            on_change(hosts);
                        }
                        if !query.is_empty() {
                            let _ = socket.send_to(&query, target_addr).await;
                        }
                    }
                    recv = socket.recv_from(&mut buf) => {
                        if let Ok((len, src)) = recv {
                            let sender_ip = match src {
                                SocketAddr::V4(v4) => Some(*v4.ip()),
                                SocketAddr::V6(_) => None,
                            };
                            let changed = state
                                .lock()
                                .ok()
                                .and_then(|mut g| g.ingest(&buf[..len], sender_ip, now_ms()));
                            if let Some(hosts) = changed {
                                on_change(hosts);
                            }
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
        let push_rr = |pkt: &mut Vec<u8>, name: &str, rr_type: u16, ttl: u32, rdata: &[u8]| {
            pkt.extend_from_slice(&encode_dns_name(name).unwrap());
            pkt.extend_from_slice(&rr_type.to_be_bytes());
            pkt.extend_from_slice(&1u16.to_be_bytes());
            pkt.extend_from_slice(&ttl.to_be_bytes());
            pkt.extend_from_slice(&(rdata.len() as u16).to_be_bytes());
            pkt.extend_from_slice(rdata);
        };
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

    #[test]
    fn encodes_query_and_guards_pointer_cycles() {
        let query = build_mdns_query(DEFAULT_SERVICE).unwrap();
        assert!(query.len() > 16);
        assert_eq!(query[5], 1); // QDCOUNT = 1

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
}
