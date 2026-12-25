//! Unified remote device list merger and route arbitration.
//!
//! Mirrors `desktop/lib/remote-devices.cjs`.

use crate::client_store::{is_overlay_route, HostEntry};
use crate::lan_discovery::LanHost;
use crate::network_router::{arbitrate_route, ProviderPeerGroup, RouteCandidate, ROUTE_MESH_DIRECT};
use serde::{Deserialize, Serialize};
use std::collections::{HashMap, HashSet};

pub const DEFAULT_PORT: u16 = 47989;

/// Normalizes a platform name string into canonical SideLantern tokens.
pub fn normalize_platform(raw: &str) -> String {
    let lower = raw.trim().to_ascii_lowercase();
    if lower.is_empty() {
        return String::new();
    }
    if lower.contains("darwin") || lower.contains("mac") {
        "macos".to_owned()
    } else if lower.contains("win") {
        "windows".to_owned()
    } else if lower.contains("linux") {
        "linux".to_owned()
    } else if lower.contains("ios") {
        "ios".to_owned()
    } else if lower.contains("android") {
        "android".to_owned()
    } else {
        lower
    }
}

/// Strips SideLantern hostname suffixes (`-sl-server`, `-sl-desktop`).
pub fn clean_peer_name(hostname: &str) -> String {
    let trimmed = hostname.trim();
    let lower = trimmed.to_ascii_lowercase();
    for suffix in ["-sl-server", "-sl-desktop"] {
        if lower.ends_with(suffix) {
            let cleaned = trimmed[..trimmed.len() - suffix.len()].trim();
            if !cleaned.is_empty() {
                return cleaned.to_owned();
            }
        }
    }
    trimmed.to_owned()
}

fn route_for_provider(provider_id: &str) -> &'static str {
    if provider_id == "tailscale" {
        "tailscale"
    } else {
        "remote"
    }
}

fn peer_device_id(provider_id: &str, ip: &str, port: u16) -> String {
    if provider_id == "tailscale" {
        format!("ts:{ip}:{port}")
    } else {
        format!("mesh:{provider_id}:{ip}:{port}")
    }
}

/// Unified device entry returned to the renderer inside `AppState.remoteDevices`.
#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct RemoteDevice {
    pub id: String,
    pub name: String,
    pub address: String,
    pub port: u16,
    pub https_port: u16,
    pub route: String,
    pub provider_id: String,
    pub platform: String,
    pub unique_id: String,
    pub paired: bool,
    pub manual: bool,
    pub online: bool,
    pub side_lantern_host: bool,
    pub connection_mode: String,
    pub direct_ip_family: String,
    pub rtt_ms: u64,
    pub dns_name: String,
    pub last_connected_at: u64,
    #[serde(skip_serializing_if = "String::is_empty", default)]
    pub server_cert_pem: String,
}

#[derive(Default)]
struct MergeEntry {
    device: RemoteDevice,
    lan_reachable: bool,
    lan_endpoint: Option<(String, u16, u16)>,
    overlay_candidates: Vec<RouteCandidate>,
}

fn apply_best_route(entry: &mut MergeEntry) {
    if entry.lan_reachable {
        entry.device.route = "lan".to_owned();
        entry.device.provider_id.clear();
        entry.device.connection_mode.clear();
        entry.device.direct_ip_family.clear();
        entry.device.rtt_ms = 0;
        if let Some((addr, port, https_port)) = &entry.lan_endpoint {
            entry.device.address = addr.clone();
            entry.device.port = *port;
            entry.device.https_port = *https_port;
        }
        return;
    }
    if !entry.overlay_candidates.is_empty() {
        let decision = arbitrate_route(
            false,
            &entry.overlay_candidates,
            false,
            &entry.device.provider_id,
        );
        if let Some(winner) = decision.candidate {
            entry.device.route = route_for_provider(&winner.provider_id).to_owned();
            entry.device.provider_id = winner.provider_id;
            entry.device.address = winner.address;
            entry.device.port = winner.port;
            entry.device.https_port = winner.https_port;
            entry.device.connection_mode = if decision.route == ROUTE_MESH_DIRECT {
                "direct".to_owned()
            } else {
                winner.connection_mode
            };
            entry.device.direct_ip_family = if entry.device.connection_mode == "direct" {
                winner.direct_ip_family
            } else {
                String::new()
            };
            entry.device.rtt_ms = winner.rtt_ms;
            if !winner.dns_name.is_empty() {
                entry.device.dns_name = winner.dns_name;
            }
            entry.device.online = true;
        }
    }
}

/// Merges saved hosts, LAN mDNS hosts, and overlay provider peers into a deduplicated list.
pub fn merge_remote_devices(
    saved_hosts: &[HostEntry],
    lan_hosts: &[LanHost],
    provider_groups: &[ProviderPeerGroup],
    local_addresses: &[String],
    local_port: u16,
) -> Vec<RemoteDevice> {
    let self_ips: HashSet<String> = local_addresses
        .iter()
        .map(|ip| ip.trim().to_ascii_lowercase())
        .filter(|s| !s.is_empty())
        .collect();

    let mut entries: Vec<MergeEntry> = Vec::new();
    let mut by_addr: HashMap<String, usize> = HashMap::new();
    let mut by_uid: HashMap<String, usize> = HashMap::new();

    let find_existing = |addr_key: &str, uid: &str, by_addr: &HashMap<String, usize>, by_uid: &HashMap<String, usize>| -> Option<usize> {
        if !uid.is_empty() {
            if let Some(&idx) = by_uid.get(&uid.to_ascii_lowercase()) {
                return Some(idx);
            }
        }
        if !addr_key.is_empty() {
            return by_addr.get(addr_key).copied();
        }
        None
    };

    // 1. Saved / paired / manual hosts
    for host in saved_hosts {
        let port = if host.port > 0 { host.port } else { DEFAULT_PORT };
        let https_port = if host.https_port > 0 {
            host.https_port
        } else {
            port.saturating_sub(5)
        };
        let route = if host.route.is_empty() {
            "manual"
        } else {
            host.route.as_str()
        };
        let provider_id = if !host.provider_id.is_empty() {
            host.provider_id.clone()
        } else if route == "tailscale" {
            "tailscale".to_owned()
        } else {
            String::new()
        };
        let key = format!("{}:{port}", host.address.to_ascii_lowercase());
        let uid = host.unique_id.trim().to_owned();
        let device = RemoteDevice {
            id: host.id.clone(),
            name: if host.name.is_empty() {
                host.address.clone()
            } else {
                host.name.clone()
            },
            address: host.address.clone(),
            port,
            https_port,
            route: route.to_owned(),
            provider_id,
            platform: normalize_platform(&host.platform),
            unique_id: uid.clone(),
            paired: host.paired,
            manual: host.manual,
            online: route == "manual",
            side_lantern_host: false,
            connection_mode: String::new(),
            direct_ip_family: String::new(),
            rtt_ms: 0,
            dns_name: String::new(),
            last_connected_at: host.last_connected_at,
            server_cert_pem: host.server_cert_pem.clone(),
        };

        if let Some(idx) = find_existing(&key, &uid, &by_addr, &by_uid) {
            let existing = &mut entries[idx];
            if !existing.device.paired && device.paired {
                let raw_name = existing.device.name == existing.device.address;
                existing.device.id = device.id;
                existing.device.address = device.address;
                existing.device.port = device.port;
                existing.device.https_port = device.https_port;
                existing.device.route = device.route;
                existing.device.provider_id = device.provider_id;
                existing.device.online = device.online;
                existing.device.server_cert_pem = device.server_cert_pem.clone();
                if raw_name && !device.name.is_empty() && device.name != existing.device.address {
                    existing.device.name = device.name;
                }
            }
            existing.device.paired |= device.paired;
            existing.device.manual |= device.manual;
            if existing.device.platform.is_empty() && !device.platform.is_empty() {
                existing.device.platform = device.platform;
            }
            if existing.device.unique_id.is_empty() && !uid.is_empty() {
                existing.device.unique_id = uid.clone();
            }
            if existing.device.server_cert_pem.is_empty() && !device.server_cert_pem.is_empty() {
                existing.device.server_cert_pem = device.server_cert_pem.clone();
            }
            existing.device.last_connected_at = existing
                .device
                .last_connected_at
                .max(device.last_connected_at);
            by_addr.insert(key, idx);
            if !existing.device.unique_id.is_empty() {
                by_uid.insert(existing.device.unique_id.to_ascii_lowercase(), idx);
            }
        } else {
            let idx = entries.len();
            if !uid.is_empty() {
                by_uid.insert(uid.to_ascii_lowercase(), idx);
            }
            by_addr.insert(key, idx);
            entries.push(MergeEntry {
                device,
                ..Default::default()
            });
        }
    }

    // 2. LAN mDNS discovered hosts
    for host in lan_hosts {
        let ip_lower = host.address.to_ascii_lowercase();
        let port = if host.port > 0 { host.port } else { DEFAULT_PORT };
        if self_ips.contains(&ip_lower) && port == local_port {
            continue;
        }
        let key = format!("{ip_lower}:{port}");
        let uid = host
            .txt
            .get("uniqueid")
            .map(|s| s.trim().to_owned())
            .unwrap_or_default();
        let platform = host
            .txt
            .get("platform")
            .map(|s| normalize_platform(s))
            .unwrap_or_default();
        let name = if !host.name.is_empty() {
            host.name.clone()
        } else if !host.hostname.is_empty() {
            host.hostname.clone()
        } else {
            host.address.clone()
        };
        let https_port = port.saturating_sub(5);

        if let Some(idx) = find_existing(&key, &uid, &by_addr, &by_uid) {
            let existing = &mut entries[idx];
            existing.device.online = true;
            existing.device.side_lantern_host = true;
            if existing.device.platform.is_empty() && !platform.is_empty() {
                existing.device.platform = platform;
            }
            if existing.device.unique_id.is_empty() && !uid.is_empty() {
                existing.device.unique_id = uid;
            }
            existing.lan_reachable = true;
            existing.lan_endpoint = Some((host.address.clone(), port, https_port));
            by_addr.insert(key, idx);
            if !existing.device.unique_id.is_empty() {
                by_uid.insert(existing.device.unique_id.to_ascii_lowercase(), idx);
            }
            apply_best_route(existing);
        } else {
            let idx = entries.len();
            if !uid.is_empty() {
                by_uid.insert(uid.to_ascii_lowercase(), idx);
            }
            by_addr.insert(key, idx);
            entries.push(MergeEntry {
                device: RemoteDevice {
                    id: if host.id.is_empty() {
                        format!("lan:{}:{port}", host.address)
                    } else {
                        host.id.clone()
                    },
                    name,
                    address: host.address.clone(),
                    port,
                    https_port,
                    route: "lan".to_owned(),
                    provider_id: String::new(),
                    platform,
                    unique_id: uid,
                    paired: false,
                    manual: false,
                    online: true,
                    side_lantern_host: true,
                    connection_mode: String::new(),
                    direct_ip_family: String::new(),
                    rtt_ms: 0,
                    dns_name: String::new(),
                    last_connected_at: 0,
                    server_cert_pem: String::new(),
                },
                lan_reachable: true,
                lan_endpoint: Some((host.address.clone(), port, https_port)),
                overlay_candidates: Vec::new(),
            });
        }
    }

    // 3. Mesh provider peers
    for group in provider_groups {
        if !group.enabled {
            continue;
        }
        for peer in &group.peers {
            if peer.ip.is_empty() {
                continue;
            }
            let ip_lower = peer.ip.to_ascii_lowercase();
            if self_ips.contains(&ip_lower) {
                continue;
            }
            let port = if (1029..=65514).contains(&peer.base_port) {
                peer.base_port
            } else {
                DEFAULT_PORT
            };
            let https_port = port.saturating_sub(5);
            let key = format!("{ip_lower}:{port}");
            let uid = peer.unique_id.trim().to_owned();
            let already_saved = find_existing(&key, &uid, &by_addr, &by_uid).is_some();
            let os_norm = normalize_platform(&peer.os);
            let is_desktop = matches!(os_norm.as_str(), "macos" | "windows" | "linux");
            if !peer.side_lantern_host && !already_saved && !is_desktop {
                continue;
            }
            let candidate = RouteCandidate {
                provider_id: group.provider_id.clone(),
                address: peer.ip.clone(),
                port,
                https_port,
                online: peer.online,
                connection_mode: peer.connection_mode.clone(),
                direct_ip_family: if peer.connection_mode == "direct" {
                    peer.direct_ip_family.clone()
                } else {
                    String::new()
                },
                dns_name: peer.dns_name.clone(),
                rtt_ms: peer.rtt_ms,
                relay_preference_rank: group.relay_preference_rank,
            };

            if let Some(idx) = find_existing(&key, &uid, &by_addr, &by_uid) {
                let existing = &mut entries[idx];
                existing.device.online |= peer.online;
                if peer.side_lantern_host {
                    existing.device.side_lantern_host = true;
                }
                if existing.device.platform.is_empty() && !os_norm.is_empty() {
                    existing.device.platform = os_norm;
                }
                if existing.device.unique_id.is_empty() && !uid.is_empty() {
                    existing.device.unique_id = uid;
                }
                if existing.device.dns_name.is_empty() && !peer.dns_name.is_empty() {
                    existing.device.dns_name = peer.dns_name.clone();
                }
                if let Some(pos) = existing.overlay_candidates.iter().position(|c| {
                    c.provider_id == candidate.provider_id
                        && c.address.eq_ignore_ascii_case(&candidate.address)
                        && c.port == candidate.port
                }) {
                    existing.overlay_candidates[pos] = candidate;
                } else {
                    existing.overlay_candidates.push(candidate);
                }
                by_addr.insert(key, idx);
                if !existing.device.unique_id.is_empty() {
                    by_uid.insert(existing.device.unique_id.to_ascii_lowercase(), idx);
                }
                apply_best_route(existing);
            } else {
                let idx = entries.len();
                if !uid.is_empty() {
                    by_uid.insert(uid.to_ascii_lowercase(), idx);
                }
                by_addr.insert(key, idx);
                entries.push(MergeEntry {
                    device: RemoteDevice {
                        id: peer_device_id(&group.provider_id, &peer.ip, port),
                        name: clean_peer_name(if !peer.hostname.is_empty() {
                            &peer.hostname
                        } else if !peer.dns_name.is_empty() {
                            &peer.dns_name
                        } else {
                            &peer.ip
                        }),
                        address: peer.ip.clone(),
                        port,
                        https_port,
                        route: route_for_provider(&group.provider_id).to_owned(),
                        provider_id: group.provider_id.clone(),
                        platform: os_norm,
                        unique_id: uid,
                        paired: false,
                        manual: false,
                        online: peer.online,
                        side_lantern_host: peer.side_lantern_host,
                        connection_mode: candidate.connection_mode.clone(),
                        direct_ip_family: candidate.direct_ip_family.clone(),
                        rtt_ms: candidate.rtt_ms,
                        dns_name: candidate.dns_name.clone(),
                        last_connected_at: 0,
                        server_cert_pem: String::new(),
                    },
                    lan_reachable: false,
                    lan_endpoint: None,
                    overlay_candidates: vec![candidate],
                });
            }
        }
    }

    let mut result: Vec<RemoteDevice> = entries.into_iter().map(|e| e.device).collect();
    result.sort_by(|a, b| {
        b.online
            .cmp(&a.online)
            .then_with(|| b.paired.cmp(&a.paired))
            .then_with(|| b.last_connected_at.cmp(&a.last_connected_at))
            .then_with(|| b.side_lantern_host.cmp(&a.side_lantern_host))
            .then_with(|| a.name.cmp(&b.name))
    });
    result
}

/// Returns `true` when `route` is an overlay route (delegates to `client_store::is_overlay_route`).
pub fn is_device_overlay_route(route: &str) -> bool {
    is_overlay_route(route)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::tailscale::OverlayPeer;
    use std::collections::BTreeMap;

    #[test]
    fn deduplicates_by_unique_id_and_prefers_lan_over_overlay() {
        let saved = vec![HostEntry {
            id: "saved-1".to_owned(),
            name: "Studio Mac".to_owned(),
            address: "100.64.0.2".to_owned(),
            port: 47989,
            https_port: 47984,
            route: "tailscale".to_owned(),
            provider_id: "tailscale".to_owned(),
            unique_id: "uid-studio".to_owned(),
            platform: "macos".to_owned(),
            paired: true,
            manual: false,
            server_cert_pem: "PEM".to_owned(),
            last_connected_at: 1000,
        }];
        let mut txt = BTreeMap::new();
        txt.insert("uniqueid".to_owned(), "uid-studio".to_owned());
        txt.insert("platform".to_owned(), "macos".to_owned());
        let lan = vec![LanHost {
            id: "lan:192.168.1.40:47989".to_owned(),
            name: "Studio Mac".to_owned(),
            hostname: "studio-mac".to_owned(),
            address: "192.168.1.40".to_owned(),
            port: 47989,
            txt,
            route: "lan".to_owned(),
            online: true,
            last_seen: 1,
        }];
        let providers = vec![ProviderPeerGroup {
            provider_id: "tailscale".to_owned(),
            enabled: true,
            relay_preference_rank: 100,
            peers: vec![OverlayPeer {
                id: "p1".to_owned(),
                provider_id: "tailscale".to_owned(),
                hostname: "studio-sl-server".to_owned(),
                dns_name: "studio.ts.net".to_owned(),
                ip: "100.64.0.2".to_owned(),
                os: "macos".to_owned(),
                online: true,
                side_lantern_host: true,
                base_port: 47989,
                unique_id: "uid-studio".to_owned(),
                connection_mode: "direct".to_owned(),
                direct_ip_family: "ipv4".to_owned(),
                relay: String::new(),
                rtt_ms: 10,
            }],
        }];

        let merged = merge_remote_devices(&saved, &lan, &providers, &[], 47989);
        assert_eq!(merged.len(), 1);
        assert_eq!(merged[0].id, "saved-1");
        assert!(merged[0].paired);
        assert!(merged[0].online);
        assert_eq!(merged[0].route, "lan");
        assert_eq!(merged[0].address, "192.168.1.40");
        assert_eq!(merged[0].server_cert_pem, "PEM");
    }
}
