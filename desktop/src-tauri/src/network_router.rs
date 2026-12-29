//! Unified provider-agnostic `NetworkRouter` coordinating Tailscale and EasyTier helpers.
//!
//! Mirrors `desktop/lib/network-router.cjs`.

use crate::easytier::{EasyTierController, DEFAULT_OVERLAY_CIDR};
use crate::tailscale::{
    is_tailscale_address, ActiveTarget, OverlayPeer, ProbeResult, TailscaleController,
    WaitDirectResult,
};
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::sync::{Arc, Mutex};

pub const ROUTE_NONE: &str = "none";
pub const ROUTE_LAN: &str = "lan";
pub const ROUTE_MESH_DIRECT: &str = "mesh_direct";
pub const ROUTE_MESH_RELAY: &str = "mesh_relay";
pub const ROUTE_WAN: &str = "wan";
pub const DEFAULT_OVERLAY_MAX_PACKETSIZE: u32 = 1168;

/// Normalized candidate passed to [`arbitrate_route`].
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct RouteCandidate {
    pub provider_id: String,
    pub address: String,
    pub port: u16,
    pub https_port: u16,
    pub online: bool,
    pub connection_mode: String,
    pub direct_ip_family: String,
    pub dns_name: String,
    pub rtt_ms: u64,
    pub relay_preference_rank: i32,
}

/// Winner returned by [`arbitrate_route`].
#[derive(Debug, Clone, PartialEq)]
pub struct RouteDecision {
    pub route: &'static str,
    pub provider_id: String,
    pub connection_mode: String,
    pub candidate: Option<RouteCandidate>,
}

fn normalize_connection_mode(raw: &str) -> &'static str {
    match raw.trim().to_ascii_lowercase().as_str() {
        "direct" => "direct",
        "relay" => "relay",
        "idle" => "idle",
        _ => "unknown",
    }
}

/// Arbitrates the best route across LAN, mesh provider candidates, and WAN.
///
/// Priority: `LAN > Mesh Direct (lowest positive RTT -> sticky -> order) > Mesh Relay (highest rank -> sticky -> order) > WAN > None`.
pub fn arbitrate_route(
    lan_reachable: bool,
    candidates: &[RouteCandidate],
    wan_reachable: bool,
    last_provider_id: &str,
) -> RouteDecision {
    if lan_reachable {
        return RouteDecision {
            route: ROUTE_LAN,
            provider_id: String::new(),
            connection_mode: String::new(),
            candidate: None,
        };
    }

    let online: Vec<(usize, &RouteCandidate)> = candidates
        .iter()
        .enumerate()
        .filter(|(_, c)| c.online && !c.provider_id.is_empty())
        .collect();

    if !online.is_empty() {
        let mut direct: Vec<(usize, &RouteCandidate)> = online
            .iter()
            .copied()
            .filter(|(_, c)| normalize_connection_mode(&c.connection_mode) == "direct")
            .collect();
        if !direct.is_empty() {
            direct.sort_by(|(ia, a), (ib, b)| {
                let rtt_a = if a.rtt_ms > 0 { a.rtt_ms } else { u64::MAX };
                let rtt_b = if b.rtt_ms > 0 { b.rtt_ms } else { u64::MAX };
                rtt_a
                    .cmp(&rtt_b)
                    .then_with(|| {
                        let sticky_a = u8::from(!(!last_provider_id.is_empty() && a.provider_id == last_provider_id));
                        let sticky_b = u8::from(!(!last_provider_id.is_empty() && b.provider_id == last_provider_id));
                        sticky_a.cmp(&sticky_b)
                    })
                    .then_with(|| ia.cmp(ib))
            });
            let winner = direct[0].1.clone();
            return RouteDecision {
                route: ROUTE_MESH_DIRECT,
                provider_id: winner.provider_id.clone(),
                connection_mode: "direct".to_owned(),
                candidate: Some(winner),
            };
        }

        let mut relay = online;
        relay.sort_by(|(ia, a), (ib, b)| {
            b.relay_preference_rank
                .cmp(&a.relay_preference_rank)
                .then_with(|| {
                    let sticky_a = u8::from(!(!last_provider_id.is_empty() && a.provider_id == last_provider_id));
                    let sticky_b = u8::from(!(!last_provider_id.is_empty() && b.provider_id == last_provider_id));
                    sticky_a.cmp(&sticky_b)
                })
                .then_with(|| ia.cmp(ib))
        });
        let winner = relay[0].1.clone();
        return RouteDecision {
            route: ROUTE_MESH_RELAY,
            provider_id: winner.provider_id.clone(),
            connection_mode: normalize_connection_mode(&winner.connection_mode).to_owned(),
            candidate: Some(winner),
        };
    }

    if wan_reachable {
        return RouteDecision {
            route: ROUTE_WAN,
            provider_id: String::new(),
            connection_mode: String::new(),
            candidate: None,
        };
    }

    RouteDecision {
        route: ROUTE_NONE,
        provider_id: String::new(),
        connection_mode: String::new(),
        candidate: None,
    }
}

/// Snapshot of a provider's peer group for `merge_remote_devices`.
#[derive(Debug, Clone)]
pub struct ProviderPeerGroup {
    pub provider_id: String,
    pub enabled: bool,
    pub relay_preference_rank: i32,
    pub peers: Vec<OverlayPeer>,
}

/// Active forwarded target tracked by [`NetworkRouter`].
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct RouterActiveTarget {
    pub provider_id: String,
    pub target_ip: String,
    pub base_port: u16,
    pub local_ports: Option<Value>,
}

/// Coordinates Tailscale and EasyTier helper controllers behind a single interface.
pub struct NetworkRouter {
    pub tailscale: Arc<TailscaleController>,
    pub easytier: Arc<EasyTierController>,
    active_target: Mutex<Option<RouterActiveTarget>>,
}

impl NetworkRouter {
    pub fn new(tailscale: Arc<TailscaleController>, easytier: Arc<EasyTierController>) -> Self {
        Self {
            tailscale,
            easytier,
            active_target: Mutex::new(None),
        }
    }

    /// Loads persisted configs for both providers.
    pub async fn load(&self) {
        self.tailscale.load().await;
        self.easytier.load().await;
    }

    /// Resolves which provider owns `address`, if any.
    pub fn resolve_provider_for_address(&self, address: &str) -> Option<&'static str> {
        if is_tailscale_address(address) {
            return Some(crate::tailscale::PROVIDER_ID);
        }
        if self.easytier.matches_address(address) {
            return Some(crate::easytier::PROVIDER_ID);
        }
        None
    }

    /// Returns whether the named provider is currently running.
    pub fn is_provider_running(&self, provider_id: &str) -> bool {
        match provider_id {
            crate::tailscale::PROVIDER_ID => self.tailscale.get_state().phase == "running",
            crate::easytier::PROVIDER_ID => self.easytier.get_state().phase == "running",
            _ => false,
        }
    }

    /// Returns normalized peer groups for `merge_remote_devices`.
    pub fn get_provider_peer_groups(&self) -> Vec<ProviderPeerGroup> {
        let ts = self.tailscale.get_state();
        let et = self.easytier.get_state();
        vec![
            ProviderPeerGroup {
                provider_id: crate::tailscale::PROVIDER_ID.to_owned(),
                enabled: ts.enabled && ts.phase == "running",
                relay_preference_rank: crate::tailscale::RELAY_PREFERENCE_RANK,
                peers: ts.peers,
            },
            ProviderPeerGroup {
                provider_id: crate::easytier::PROVIDER_ID.to_owned(),
                enabled: et.enabled && et.phase == "running",
                relay_preference_rank: crate::easytier::RELAY_PREFERENCE_RANK,
                peers: et.peers,
            },
        ]
    }

    /// Returns engine-compatible remote access overlay endpoints payload.
    pub fn get_remote_access_payload(&self) -> Value {
        let ts = self.tailscale.get_state();
        let et = self.easytier.get_state();
        let mut overlays = Vec::new();
        if ts.phase == "running" && !ts.ip.is_empty() {
            overlays.push(json!({
                "provider": "tailscale",
                "ip": ts.ip,
                "dnsName": ts.dns_name,
                "cidr": "",
                "maxPacketSize": DEFAULT_OVERLAY_MAX_PACKETSIZE,
            }));
        }
        if et.phase == "running" && !et.ip.is_empty() {
            overlays.push(json!({
                "provider": "easytier",
                "ip": et.ip,
                "dnsName": "",
                "cidr": if et.cidr.is_empty() { DEFAULT_OVERLAY_CIDR } else { &et.cidr },
                "maxPacketSize": DEFAULT_OVERLAY_MAX_PACKETSIZE,
            }));
        }
        json!({
            "tailscaleIp": if ts.phase == "running" { ts.ip } else { String::new() },
            "magicDns": if ts.phase == "running" { ts.dns_name } else { String::new() },
            "overlays": overlays,
        })
    }

    pub async fn set_hosting(&self, enabled: bool, base_port: u16) {
        self.tailscale.set_hosting(enabled, Some(base_port)).await;
        self.easytier.set_hosting(enabled, Some(base_port)).await;
    }

    pub async fn refresh_peers(&self) {
        let _ = tokio::join!(self.tailscale.refresh_peers(), self.easytier.refresh_peers());
    }

    pub async fn warmup_peers(&self, provider_id: &str, target_ips: &[String]) -> bool {
        match provider_id {
            crate::tailscale::PROVIDER_ID => self.tailscale.warmup_peers(target_ips).await,
            crate::easytier::PROVIDER_ID => self.easytier.warmup_peers(target_ips).await,
            _ => false,
        }
    }

    pub async fn wait_for_direct(
        &self,
        provider_id: &str,
        target_ip: &str,
        timeout_ms: u64,
    ) -> WaitDirectResult {
        match provider_id {
            crate::tailscale::PROVIDER_ID => {
                self.tailscale.wait_for_direct(target_ip, timeout_ms).await
            }
            crate::easytier::PROVIDER_ID => {
                self.easytier.wait_for_direct(target_ip, timeout_ms).await
            }
            _ => WaitDirectResult {
                target_ip: target_ip.to_owned(),
                connection_mode: String::new(),
                relay: String::new(),
                direct_ip_family: String::new(),
                rtt_ms: 0,
            },
        }
    }

    pub async fn probe_host(
        &self,
        provider_id: &str,
        target_ip: &str,
        base_port: u16,
        timeout_ms: u64,
    ) -> ProbeResult {
        match provider_id {
            crate::tailscale::PROVIDER_ID => {
                self.tailscale.probe_host(target_ip, base_port, timeout_ms).await
            }
            crate::easytier::PROVIDER_ID => {
                self.easytier.probe_host(target_ip, base_port, timeout_ms).await
            }
            _ => ProbeResult {
                ok: false,
                error: "找不到指定的远程网络提供方。".to_owned(),
            },
        }
    }

    pub async fn select_target(
        &self,
        provider_id: &str,
        target_ip: &str,
        base_port: u16,
        ri_key_hex: Option<&str>,
    ) -> Result<ActiveTarget, String> {
        let prev = self
            .active_target
            .lock()
            .ok()
            .and_then(|g| g.clone());
        if let Some(prev_target) = prev {
            if prev_target.provider_id != provider_id {
                let _ = self.clear_target(Some(&prev_target.provider_id)).await;
            }
        }
        let result = match provider_id {
            crate::tailscale::PROVIDER_ID => {
                self.tailscale
                    .select_target(target_ip, base_port, ri_key_hex)
                    .await?
            }
            crate::easytier::PROVIDER_ID => {
                self.easytier
                    .select_target(target_ip, base_port, ri_key_hex)
                    .await?
            }
            _ => return Err(format!("找不到远程网络提供方：{provider_id}")),
        };
        if let Ok(mut g) = self.active_target.lock() {
            *g = Some(RouterActiveTarget {
                provider_id: provider_id.to_owned(),
                target_ip: target_ip.to_owned(),
                base_port,
                local_ports: result.local_ports.clone(),
            });
        }
        Ok(result)
    }

    pub async fn set_target_rtsp_key(&self, ri_key_hex: &str, provider_id: Option<&str>) -> Result<(), String> {
        let target_provider = provider_id
            .map(str::to_owned)
            .or_else(|| {
                self.active_target
                    .lock()
                    .ok()
                    .and_then(|g| g.as_ref().map(|t| t.provider_id.clone()))
            });
        match target_provider.as_deref() {
            Some(crate::tailscale::PROVIDER_ID) => {
                self.tailscale.set_target_rtsp_key(ri_key_hex).await?;
            }
            Some(crate::easytier::PROVIDER_ID) => {
                self.easytier.set_target_rtsp_key(ri_key_hex).await?;
            }
            _ => {}
        }
        Ok(())
    }

    pub async fn clear_target(&self, provider_id: Option<&str>) {
        let target_provider = provider_id.map(str::to_owned).or_else(|| {
            self.active_target
                .lock()
                .ok()
                .and_then(|g| g.as_ref().map(|t| t.provider_id.clone()))
        });
        if let Some(pid) = target_provider {
            if let Ok(mut g) = self.active_target.lock() {
                if g.as_ref().is_some_and(|t| t.provider_id == pid) {
                    *g = None;
                }
            }
            match pid.as_str() {
                crate::tailscale::PROVIDER_ID => {
                    self.tailscale.clear_target().await;
                }
                crate::easytier::PROVIDER_ID => {
                    self.easytier.clear_target().await;
                }
                _ => {}
            }
        }
    }

    /// Gracefully stops both overlay helper processes concurrently within the quit budget.
    pub async fn teardown(&self) {
        if let Ok(mut g) = self.active_target.lock() {
            *g = None;
        }
        tokio::join!(self.tailscale.teardown(), self.easytier.teardown());
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn cand(provider_id: &str, mode: &str, rtt_ms: u64, rank: i32) -> RouteCandidate {
        RouteCandidate {
            provider_id: provider_id.to_owned(),
            address: "100.64.0.2".to_owned(),
            port: 47989,
            https_port: 47984,
            online: true,
            connection_mode: mode.to_owned(),
            direct_ip_family: if mode == "direct" { "ipv4".to_owned() } else { String::new() },
            dns_name: String::new(),
            rtt_ms,
            relay_preference_rank: rank,
        }
    }

    #[test]
    fn arbitrates_lan_then_direct_rtt_then_relay_rank() {
        let c_ts_relay = cand("tailscale", "relay", 0, 100);
        let c_et_relay = cand("easytier", "relay", 0, 50);
        let c_et_direct = cand("easytier", "direct", 25, 50);
        let c_ts_direct = cand("tailscale", "direct", 12, 100);

        // LAN always wins.
        assert_eq!(
            arbitrate_route(true, &[c_ts_direct.clone()], true, "").route,
            ROUTE_LAN
        );
        // Mesh direct with lowest RTT wins.
        let direct = arbitrate_route(false, &[c_ts_relay.clone(), c_et_direct.clone(), c_ts_direct], false, "");
        assert_eq!(direct.route, ROUTE_MESH_DIRECT);
        assert_eq!(direct.provider_id, "tailscale");

        // Between relays, higher relayPreferenceRank wins.
        let relay = arbitrate_route(false, &[c_et_relay, c_ts_relay], false, "");
        assert_eq!(relay.route, ROUTE_MESH_RELAY);
        assert_eq!(relay.provider_id, "tailscale");

        // Falls back to WAN / None when no online overlay candidates exist.
        assert_eq!(arbitrate_route(false, &[], true, "").route, ROUTE_WAN);
        assert_eq!(arbitrate_route(false, &[], false, "").route, ROUTE_NONE);
    }
}
