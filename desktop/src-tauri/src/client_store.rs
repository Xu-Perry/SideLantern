//! Saved remote hosts, stream settings validation, and atomic persistence.
//!
//! Mirrors `desktop/lib/client-store.cjs`.

use crate::preferences::{write_file_atomic, DEFAULT_HOST_PORT, MAX_HOST_PORT, MIN_HOST_PORT};
use ring::rand::{SecureRandom, SystemRandom};
use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::collections::{HashMap, HashSet};
use std::fs;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

/// Preset streaming resolutions supported by the renderer UI.
pub const PRESET_RESOLUTIONS: &[&str] = &[
    "1280x720",
    "1280x800",
    "1920x1080",
    "2560x1440",
    "2560x1600",
    "3440x1440",
    "3840x2160",
];

pub const MIN_RESOLUTION_WIDTH: u32 = 640;
pub const MAX_RESOLUTION_WIDTH: u32 = 7680;
pub const MIN_RESOLUTION_HEIGHT: u32 = 360;
pub const MAX_RESOLUTION_HEIGHT: u32 = 4320;
pub const VALID_FPS: &[u32] = &[30, 60, 90, 120];
pub const VALID_CODECS: &[&str] = &["auto", "h264", "hevc", "av1"];
pub const VALID_DISPLAY_MODES: &[&str] = &["primary", "secondary", "extend"];
pub const VALID_MOUSE_MODES: &[&str] = &["relative", "absolute"];
pub const VALID_WINDOW_MODES: &[&str] = &["windowed", "fullscreen"];
pub const VALID_MIC_MODES: &[&str] = &["auto", "manual", "off"];
pub const VALID_ROUTES: &[&str] = &["lan", "tailscale", "remote", "manual"];

/// Returns `true` when `route` travels over an overlay mesh (Tailscale, EasyTier, etc.).
pub fn is_overlay_route(route: &str) -> bool {
    let normalized = route.trim().to_lowercase();
    normalized == "tailscale"
        || normalized == "remote"
        || normalized == "overlay"
        || normalized.starts_with("mesh:")
}

fn same_unique_id(a: &str, b: &str) -> bool {
    let left = a.trim().to_lowercase();
    let right = b.trim().to_lowercase();
    !left.is_empty() && left == right
}

/// Persisted client streaming settings.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct StreamSettings {
    pub resolution: String,
    pub fps: u32,
    pub bitrate_kbps: u32,
    pub remote_bitrate_kbps: u32,
    pub codec: String,
    pub hdr: bool,
    pub display_mode: String,
    pub capture_system_keys: bool,
    pub clipboard_sync: bool,
    pub mic_mode: String,
    pub show_stats_overlay: bool,
    pub mouse_mode: String,
    pub window_mode: String,
    pub host_audio: bool,
}

impl Default for StreamSettings {
    fn default() -> Self {
        Self {
            resolution: "2560x1440".to_owned(),
            fps: 60,
            bitrate_kbps: 20000,
            remote_bitrate_kbps: 30000,
            codec: "auto".to_owned(),
            hdr: false,
            display_mode: "primary".to_owned(),
            capture_system_keys: false,
            clipboard_sync: true,
            mic_mode: "auto".to_owned(),
            show_stats_overlay: false,
            mouse_mode: "relative".to_owned(),
            window_mode: "windowed".to_owned(),
            host_audio: false,
        }
    }
}

/// Returns default `StreamSettings` tailored to the host environment.
///
/// Handheld environments (Steam Deck / Gamescope / Gamepad UI) default to `1280x800`
/// fullscreen so streaming fills the panel edge-to-edge without black borders; desktops
/// keep `2560x1440` windowed.
pub fn default_stream_settings_for_env(handheld: bool) -> StreamSettings {
    let mut settings = StreamSettings::default();
    if handheld {
        settings.resolution = "1280x800".to_owned();
        settings.window_mode = "fullscreen".to_owned();
    }
    settings
}

/// Parsed and validated resolution dimensions.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Resolution {
    pub width: u32,
    pub height: u32,
}

impl Resolution {
    /// Returns the canonical `"WxH"` string representation.
    pub fn normalized(&self) -> String {
        format!("{}x{}", self.width, self.height)
    }
}

/// Parses and validates a resolution string (`"WxH"`, even dimensions, bounded range).
pub fn parse_and_validate_resolution(raw: &str) -> Result<Resolution, String> {
    let trimmed = raw.trim();
    let mut parts = trimmed.split(['x', 'X', '×']);
    let Some(w_str) = parts.next() else {
        return Err(format!("无效的分辨率格式（请使用 宽x高，例如 1920x1080）：{raw}"));
    };
    let Some(h_str) = parts.next() else {
        return Err(format!("无效的分辨率格式（请使用 宽x高，例如 1920x1080）：{raw}"));
    };
    if parts.next().is_some() {
        return Err(format!("无效的分辨率格式（请使用 宽x高，例如 1920x1080）：{raw}"));
    }
    let width = w_str
        .trim()
        .parse::<u32>()
        .map_err(|_| format!("无效的分辨率格式（请使用 宽x高，例如 1920x1080）：{raw}"))?;
    let height = h_str
        .trim()
        .parse::<u32>()
        .map_err(|_| format!("无效的分辨率格式（请使用 宽x高，例如 1920x1080）：{raw}"))?;

    if !(MIN_RESOLUTION_WIDTH..=MAX_RESOLUTION_WIDTH).contains(&width)
        || !(MIN_RESOLUTION_HEIGHT..=MAX_RESOLUTION_HEIGHT).contains(&height)
    {
        return Err(format!(
            "分辨率超出支持范围（宽 {MIN_RESOLUTION_WIDTH}–{MAX_RESOLUTION_WIDTH}，高 {MIN_RESOLUTION_HEIGHT}–{MAX_RESOLUTION_HEIGHT}）：{width}x{height}"
        ));
    }
    if width % 2 != 0 || height % 2 != 0 {
        return Err(format!("视频编码器要求分辨率的宽和高必须为偶数：{width}x{height}"));
    }
    Ok(Resolution { width, height })
}

/// Best-effort resolution parser matching `parseResolution` in `client-store.cjs`.
pub fn parse_resolution(resolution: &str) -> Resolution {
    if let Ok(parsed) = parse_and_validate_resolution(resolution) {
        return parsed;
    }
    let mut parts = resolution.split('x');
    if let (Some(w), Some(h), None) = (parts.next(), parts.next(), parts.next()) {
        if let (Ok(width), Ok(height)) = (w.trim().parse::<u32>(), h.trim().parse::<u32>()) {
            if width > 0 && height > 0 {
                return Resolution { width, height };
            }
        }
    }
    Resolution {
        width: 2560,
        height: 1440,
    }
}

/// Merges a JSON patch onto `base` and validates every stream setting field.
pub fn validate_stream_settings(
    patch: Option<&Value>,
    base: &StreamSettings,
) -> Result<StreamSettings, String> {
    let mut merged = serde_json::to_value(base)
        .map_err(|e| format!("Failed to serialize base stream settings: {e}"))?;
    if let Some(Value::Object(patch_map)) = patch {
        if let Value::Object(ref mut base_map) = merged {
            for (k, v) in patch_map {
                base_map.insert(k.clone(), v.clone());
            }
        }
    }

    let obj = merged
        .as_object()
        .ok_or_else(|| "无效的串流设置。".to_owned())?;

    let raw_resolution = obj
        .get("resolution")
        .and_then(Value::as_str)
        .ok_or_else(|| "无效的分辨率设置（请使用 宽x高 格式，例如 1920x1080）".to_owned())?;
    let resolution = parse_and_validate_resolution(raw_resolution)?.normalized();

    let fps_num = obj
        .get("fps")
        .and_then(|v| v.as_u64().or_else(|| v.as_str().and_then(|s| s.parse().ok())))
        .ok_or_else(|| "无效的帧率设置".to_owned())?;
    let fps = u32::try_from(fps_num).map_err(|_| format!("无效的帧率设置：{fps_num}"))?;
    if !VALID_FPS.contains(&fps) {
        return Err(format!("无效的帧率设置：{fps}"));
    }

    let parse_bitrate = |key: &str, label: &str| -> Result<u32, String> {
        let raw = obj
            .get(key)
            .and_then(|v| v.as_f64().or_else(|| v.as_str().and_then(|s| s.parse().ok())))
            .ok_or_else(|| format!("{label}必须在 2000–150000 Kbps 之间"))?;
        if !raw.is_finite() {
            return Err(format!("{label}必须在 2000–150000 Kbps 之间：{raw}"));
        }
        let rounded = raw.round();
        if !(2000.0..=150000.0).contains(&rounded) {
            return Err(format!("{label}必须在 2000–150000 Kbps 之间：{rounded}"));
        }
        Ok(rounded as u32)
    };
    let bitrate_kbps = parse_bitrate("bitrateKbps", "局域网码率")?;
    let remote_bitrate_kbps = parse_bitrate("remoteBitrateKbps", "远程码率")?;

    let codec = obj
        .get("codec")
        .and_then(Value::as_str)
        .ok_or_else(|| "无效的解码器偏好".to_owned())?;
    if !VALID_CODECS.contains(&codec) {
        return Err(format!("无效的解码器偏好：{codec}"));
    }
    let display_mode = obj
        .get("displayMode")
        .and_then(Value::as_str)
        .ok_or_else(|| "无效的显示模式".to_owned())?;
    if !VALID_DISPLAY_MODES.contains(&display_mode) {
        return Err(format!("无效的显示模式：{display_mode}"));
    }
    let mouse_mode = obj
        .get("mouseMode")
        .and_then(Value::as_str)
        .ok_or_else(|| "无效的鼠标模式".to_owned())?;
    if !VALID_MOUSE_MODES.contains(&mouse_mode) {
        return Err(format!("无效的鼠标模式：{mouse_mode}"));
    }
    let window_mode = obj
        .get("windowMode")
        .and_then(Value::as_str)
        .ok_or_else(|| "无效的窗口模式".to_owned())?;
    if !VALID_WINDOW_MODES.contains(&window_mode) {
        return Err(format!("无效的窗口模式：{window_mode}"));
    }
    let mic_mode = obj
        .get("micMode")
        .and_then(Value::as_str)
        .unwrap_or("auto");
    if !VALID_MIC_MODES.contains(&mic_mode) {
        return Err(format!("无效的麦克风模式：{mic_mode}"));
    }

    let as_bool = |key: &str, default_val: bool| -> bool {
        obj.get(key)
            .and_then(Value::as_bool)
            .unwrap_or(default_val)
    };

    Ok(StreamSettings {
        resolution,
        fps,
        bitrate_kbps,
        remote_bitrate_kbps,
        codec: codec.to_owned(),
        hdr: as_bool("hdr", false),
        display_mode: display_mode.to_owned(),
        capture_system_keys: as_bool("captureSystemKeys", false),
        clipboard_sync: as_bool("clipboardSync", true),
        mic_mode: mic_mode.to_owned(),
        show_stats_overlay: as_bool("showStatsOverlay", false),
        mouse_mode: mouse_mode.to_owned(),
        window_mode: window_mode.to_owned(),
        host_audio: as_bool("hostAudio", false),
    })
}

/// Resolves LAN vs overlay bitrate from `stream_settings`.
pub fn resolve_stream_bitrate_kbps(stream_settings: &StreamSettings, route: &str) -> u32 {
    if is_overlay_route(route) {
        stream_settings.remote_bitrate_kbps
    } else {
        stream_settings.bitrate_kbps
    }
}

/// Saved remote host entry.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct HostEntry {
    pub id: String,
    pub name: String,
    pub address: String,
    pub port: u16,
    pub https_port: u16,
    pub route: String,
    pub provider_id: String,
    pub unique_id: String,
    pub platform: String,
    pub paired: bool,
    pub server_cert_pem: String,
    pub manual: bool,
    pub last_connected_at: u64,
}

/// Pairing metadata merged onto a saved host entry.
#[derive(Debug, Clone, Default)]
pub struct PairDetails {
    pub server_cert_pem: String,
    pub unique_id: String,
    pub hostname: String,
    pub platform: String,
    pub https_port: Option<u16>,
}

/// Full persisted client store state.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct ClientState {
    pub allow_remote_control: bool,
    pub migrated_from_legacy_host: bool,
    pub recent_host_id: Option<String>,
    pub hosts: Vec<HostEntry>,
    pub stream_settings: StreamSettings,
}

impl Default for ClientState {
    fn default() -> Self {
        Self {
            allow_remote_control: false,
            migrated_from_legacy_host: false,
            recent_host_id: None,
            hosts: Vec::new(),
            stream_settings: StreamSettings::default(),
        }
    }
}

fn generate_host_id() -> String {
    let mut bytes = [0u8; 6];
    let _ = SystemRandom::new().fill(&mut bytes);
    format!("host:{}", hex::encode(bytes))
}

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

/// Validates and normalizes a raw JSON host entry.
pub fn normalize_host_entry(raw: &Value) -> Result<HostEntry, String> {
    let obj = raw
        .as_object()
        .ok_or_else(|| "无效的远程设备信息。".to_owned())?;
    let address = obj
        .get("address")
        .and_then(Value::as_str)
        .map(str::trim)
        .unwrap_or("");
    if address.is_empty()
        || address.len() > 253
        || address.chars().any(|c| c.is_whitespace() || c == '/' || c == '\\')
    {
        return Err("请输入有效的 IP 地址或主机名。".to_owned());
    }

    let port: u16 = match obj.get("port") {
        None | Some(Value::Null) => DEFAULT_HOST_PORT,
        Some(Value::String(s)) if s.trim().is_empty() => DEFAULT_HOST_PORT,
        Some(Value::String(s)) => s
            .trim()
            .parse::<u16>()
            .map_err(|_| "端口必须在 1029 到 65514 之间。".to_owned())?,
        Some(Value::Number(n)) => n
            .as_u64()
            .and_then(|v| u16::try_from(v).ok())
            .ok_or_else(|| "端口必须在 1029 到 65514 之间。".to_owned())?,
        _ => return Err("端口必须在 1029 到 65514 之间。".to_owned()),
    };
    if !(MIN_HOST_PORT..=MAX_HOST_PORT).contains(&port) {
        return Err("端口必须在 1029 到 65514 之间。".to_owned());
    }

    let https_port = obj
        .get("httpsPort")
        .and_then(Value::as_u64)
        .and_then(|v| u16::try_from(v).ok())
        .filter(|&p| p >= 1)
        .unwrap_or(port - 5);

    let name_raw = obj
        .get("name")
        .and_then(Value::as_str)
        .map(str::trim)
        .unwrap_or("");
    let name = if name_raw.is_empty() {
        address.to_owned()
    } else {
        name_raw.chars().take(64).collect()
    };

    let raw_route = obj
        .get("route")
        .and_then(Value::as_str)
        .map(|s| s.trim().to_lowercase())
        .unwrap_or_default();
    let route = if VALID_ROUTES.contains(&raw_route.as_str()) {
        raw_route.clone()
    } else if raw_route.starts_with("mesh:") || raw_route == "overlay" {
        "remote".to_owned()
    } else {
        "manual".to_owned()
    };

    let explicit_provider = obj
        .get("providerId")
        .and_then(Value::as_str)
        .map(|s| s.trim().to_lowercase())
        .unwrap_or_default();
    let provider_id = if !explicit_provider.is_empty() {
        explicit_provider
    } else if route == "tailscale" {
        "tailscale".to_owned()
    } else if let Some(rest) = raw_route.strip_prefix("mesh:") {
        rest.to_owned()
    } else {
        String::new()
    };

    let id = obj
        .get("id")
        .and_then(Value::as_str)
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .map(str::to_owned)
        .unwrap_or_else(generate_host_id);

    Ok(HostEntry {
        id,
        name,
        address: address.to_owned(),
        port,
        https_port,
        route,
        provider_id,
        unique_id: obj
            .get("uniqueId")
            .and_then(Value::as_str)
            .map(|s| s.trim().to_owned())
            .unwrap_or_default(),
        platform: obj
            .get("platform")
            .and_then(Value::as_str)
            .map(|s| s.trim().to_lowercase())
            .unwrap_or_default(),
        paired: obj.get("paired").and_then(Value::as_bool).unwrap_or(false),
        server_cert_pem: obj
            .get("serverCertPem")
            .and_then(Value::as_str)
            .unwrap_or("")
            .to_owned(),
        manual: obj.get("manual").and_then(Value::as_bool).unwrap_or(false),
        last_connected_at: obj
            .get("lastConnectedAt")
            .and_then(Value::as_u64)
            .unwrap_or(0),
    })
}

fn find_primary_host_index(hosts: &[HostEntry], normalized: &HostEntry) -> Option<usize> {
    if let Some(idx) = hosts.iter().position(|h| h.id == normalized.id) {
        return Some(idx);
    }
    if !normalized.unique_id.is_empty() {
        if let Some(idx) = hosts
            .iter()
            .position(|h| h.paired && same_unique_id(&h.unique_id, &normalized.unique_id))
        {
            return Some(idx);
        }
        if let Some(idx) = hosts
            .iter()
            .position(|h| same_unique_id(&h.unique_id, &normalized.unique_id))
        {
            return Some(idx);
        }
    }
    let addr_lower = normalized.address.to_lowercase();
    hosts
        .iter()
        .position(|h| h.address.to_lowercase() == addr_lower && h.port == normalized.port)
}

/// Deduplicates hosts sharing the same `unique_id`, preferring paired then most recently connected.
pub fn deduplicate_hosts_by_unique_id(
    hosts: Vec<HostEntry>,
    recent_host_id: Option<String>,
) -> (Vec<HostEntry>, Option<String>, bool) {
    let mut groups: HashMap<String, Vec<usize>> = HashMap::new();
    for (idx, host) in hosts.iter().enumerate() {
        let uid = host.unique_id.trim().to_lowercase();
        if !uid.is_empty() {
            groups.entry(uid).or_default().push(idx);
        }
    }

    let mut changed = false;
    let mut removed = HashSet::new();
    let mut merged: HashMap<usize, HostEntry> = HashMap::new();
    let mut id_remap: HashMap<String, String> = HashMap::new();

    for indices in groups.values() {
        if indices.len() <= 1 {
            continue;
        }
        changed = true;
        let mut winner_idx = indices[0];
        for &candidate_idx in &indices[1..] {
            let winner = &hosts[winner_idx];
            let candidate = &hosts[candidate_idx];
            if candidate.paired != winner.paired {
                if candidate.paired {
                    winner_idx = candidate_idx;
                }
            } else if candidate.last_connected_at > winner.last_connected_at {
                winner_idx = candidate_idx;
            }
        }

        let winner = &hosts[winner_idx];
        let mut dups = Vec::new();
        for &idx in indices {
            if idx != winner_idx {
                removed.insert(idx);
                id_remap.insert(hosts[idx].id.clone(), winner.id.clone());
                dups.push(&hosts[idx]);
            }
        }

        let dup_cert = dups
            .iter()
            .find(|d| !d.server_cert_pem.is_empty())
            .map(|d| d.server_cert_pem.as_str())
            .unwrap_or("");
        let dup_platform = dups
            .iter()
            .find(|d| !d.platform.is_empty())
            .map(|d| d.platform.as_str())
            .unwrap_or("");
        let dup_name = dups
            .iter()
            .find(|d| !d.name.is_empty() && d.name != d.address)
            .map(|d| d.name.as_str())
            .unwrap_or("");
        let max_connected_at = dups
            .iter()
            .map(|d| d.last_connected_at)
            .fold(winner.last_connected_at, u64::max);

        let mut next = winner.clone();
        if next.name == next.address && !dup_name.is_empty() {
            next.name = dup_name.to_owned();
        }
        next.paired = winner.paired || dups.iter().any(|d| d.paired);
        if next.server_cert_pem.is_empty() && !dup_cert.is_empty() {
            next.server_cert_pem = dup_cert.to_owned();
        }
        if next.platform.is_empty() && !dup_platform.is_empty() {
            next.platform = dup_platform.to_owned();
        }
        next.manual = winner.manual || dups.iter().any(|d| d.manual);
        next.last_connected_at = max_connected_at;
        merged.insert(winner_idx, next);
    }

    if !changed {
        return (hosts, recent_host_id, false);
    }

    let next_hosts = hosts
        .into_iter()
        .enumerate()
        .filter_map(|(i, h)| {
            if removed.contains(&i) {
                None
            } else {
                Some(merged.remove(&i).unwrap_or(h))
            }
        })
        .collect();
    let next_recent = recent_host_id.map(|id| id_remap.get(&id).cloned().unwrap_or(id));
    (next_hosts, next_recent, true)
}

/// Inserts or merges a host entry into `state`.
pub fn apply_upsert_host(state: &ClientState, raw_host: &Value) -> Result<(ClientState, HostEntry), String> {
    let normalized = normalize_host_entry(raw_host)?;
    let mut next_hosts = Vec::with_capacity(state.hosts.len() + 1);
    let mut recent_host_id = state.recent_host_id.clone();

    let saved = if let Some(existing_index) = find_primary_host_index(&state.hosts, &normalized) {
        let prev = &state.hosts[existing_index];
        let effective_uid = if !normalized.unique_id.is_empty() {
            normalized.unique_id.clone()
        } else {
            prev.unique_id.clone()
        };
        let dups: Vec<&HostEntry> = if !effective_uid.is_empty() {
            state
                .hosts
                .iter()
                .enumerate()
                .filter(|(i, h)| *i != existing_index && same_unique_id(&h.unique_id, &effective_uid))
                .map(|(_, h)| h)
                .collect()
        } else {
            Vec::new()
        };
        let removed_dup_ids: HashSet<String> = dups.iter().map(|d| d.id.clone()).collect();
        let dup_cert = dups
            .iter()
            .find(|d| !d.server_cert_pem.is_empty())
            .map(|d| d.server_cert_pem.as_str())
            .unwrap_or("");
        let dup_platform = dups
            .iter()
            .find(|d| !d.platform.is_empty())
            .map(|d| d.platform.as_str())
            .unwrap_or("");
        let max_connected_at = dups
            .iter()
            .map(|d| d.last_connected_at)
            .fold(normalized.last_connected_at.max(prev.last_connected_at), u64::max);

        let provider_id = if !normalized.provider_id.is_empty() {
            normalized.provider_id.clone()
        } else if is_overlay_route(&normalized.route) {
            prev.provider_id.clone()
        } else {
            String::new()
        };
        let server_cert_pem = if !normalized.server_cert_pem.is_empty() {
            normalized.server_cert_pem.clone()
        } else if !prev.server_cert_pem.is_empty() {
            prev.server_cert_pem.clone()
        } else {
            dup_cert.to_owned()
        };
        let platform = if !normalized.platform.is_empty() {
            normalized.platform.clone()
        } else if !prev.platform.is_empty() {
            prev.platform.clone()
        } else {
            dup_platform.to_owned()
        };

        let merged = HostEntry {
            id: prev.id.clone(),
            name: normalized.name.clone(),
            address: normalized.address.clone(),
            port: normalized.port,
            https_port: normalized.https_port,
            route: normalized.route.clone(),
            provider_id,
            unique_id: effective_uid,
            platform,
            paired: normalized.paired || prev.paired || dups.iter().any(|d| d.paired),
            server_cert_pem,
            manual: normalized.manual || prev.manual || dups.iter().any(|d| d.manual),
            last_connected_at: max_connected_at,
        };

        for (i, host) in state.hosts.iter().enumerate() {
            if i == existing_index {
                next_hosts.push(merged.clone());
            } else if !removed_dup_ids.contains(&host.id) {
                next_hosts.push(host.clone());
            }
        }
        if let Some(ref rid) = recent_host_id {
            if removed_dup_ids.contains(rid) {
                recent_host_id = Some(merged.id.clone());
            }
        }
        merged
    } else {
        next_hosts.push(normalized.clone());
        next_hosts.extend(state.hosts.iter().cloned());
        normalized
    };

    Ok((
        ClientState {
            allow_remote_control: state.allow_remote_control,
            migrated_from_legacy_host: state.migrated_from_legacy_host,
            recent_host_id,
            hosts: next_hosts,
            stream_settings: state.stream_settings.clone(),
        },
        saved,
    ))
}

/// Removes a host entry (and any duplicate entries sharing its `unique_id`).
pub fn apply_remove_host(state: &ClientState, id: &str) -> ClientState {
    let target_uid = state
        .hosts
        .iter()
        .find(|h| h.id == id)
        .map(|h| h.unique_id.as_str())
        .unwrap_or("");
    let mut removed_ids: HashSet<String> = state
        .hosts
        .iter()
        .filter(|h| h.id == id || (!target_uid.is_empty() && same_unique_id(&h.unique_id, target_uid)))
        .map(|h| h.id.clone())
        .collect();
    if removed_ids.is_empty() {
        removed_ids.insert(id.to_owned());
    }
    let next_hosts = state
        .hosts
        .iter()
        .filter(|h| !removed_ids.contains(&h.id))
        .cloned()
        .collect();
    let recent_host_id = state
        .recent_host_id
        .clone()
        .filter(|rid| !removed_ids.contains(rid));
    ClientState {
        allow_remote_control: state.allow_remote_control,
        migrated_from_legacy_host: state.migrated_from_legacy_host,
        recent_host_id,
        hosts: next_hosts,
        stream_settings: state.stream_settings.clone(),
    }
}

/// Atomic file-backed client state store rooted in `userData`.
#[derive(Debug, Clone)]
pub struct ClientStore {
    store_file: PathBuf,
    legacy_host_state_file: PathBuf,
    state: ClientState,
}

impl ClientStore {
    /// Creates a store rooted at `<data_dir>/client-state.json`.
    pub fn new(data_dir: impl Into<PathBuf>) -> Self {
        let dir = data_dir.into();
        Self {
            store_file: dir.join("client-state.json"),
            legacy_host_state_file: dir.join("host").join("config").join("sunshine_state.json"),
            state: ClientState::default(),
        }
    }

    /// Returns a cloned snapshot of the current client state.
    pub fn get_state(&self) -> ClientState {
        self.state.clone()
    }

    /// Returns the path to `client-state.json`.
    pub fn store_file(&self) -> &Path {
        &self.store_file
    }

    fn persist(&self) -> Result<(), String> {
        let bytes = serde_json::to_vec_pretty(&self.state)
            .map_err(|e| format!("Failed to serialize client state: {e}"))?;
        write_file_atomic(&self.store_file, &bytes)
    }

    /// Loads state from disk using desktop defaults when no saved settings exist.
    #[allow(dead_code)]
    pub fn load(&mut self) -> ClientState {
        self.load_with_handheld(false)
    }

    /// Loads state from disk, deduplicating hosts and applying handheld defaults only when no saved settings exist.
    pub fn load_with_handheld(&mut self, handheld: bool) -> ClientState {
        let default_settings = default_stream_settings_for_env(handheld);
        if let Ok(text) = fs::read_to_string(&self.store_file) {
            if let Ok(raw) = serde_json::from_str::<Value>(&text) {
                let hosts: Vec<HostEntry> = raw
                    .get("hosts")
                    .and_then(Value::as_array)
                    .map(|items| {
                        items
                            .iter()
                            .filter_map(|entry| normalize_host_entry(entry).ok())
                            .collect()
                    })
                    .unwrap_or_default();
                let stream_settings =
                    validate_stream_settings(raw.get("streamSettings"), &default_settings)
                        .unwrap_or_else(|_| default_settings.clone());
                let recent_host_id = raw
                    .get("recentHostId")
                    .and_then(Value::as_str)
                    .map(str::to_owned);
                let (deduped_hosts, deduped_recent, changed) =
                    deduplicate_hosts_by_unique_id(hosts, recent_host_id);
                self.state = ClientState {
                    allow_remote_control: raw
                        .get("allowRemoteControl")
                        .and_then(Value::as_bool)
                        .unwrap_or(false),
                    migrated_from_legacy_host: raw
                        .get("migratedFromLegacyHost")
                        .and_then(Value::as_bool)
                        .unwrap_or(false),
                    recent_host_id: deduped_recent,
                    hosts: deduped_hosts,
                    stream_settings,
                };
                if changed {
                    let _ = self.persist();
                }
                return self.state.clone();
            }
        }

        let upgraded = self.legacy_host_state_file.exists();
        self.state = ClientState {
            allow_remote_control: upgraded,
            migrated_from_legacy_host: upgraded,
            recent_host_id: None,
            hosts: Vec::new(),
            stream_settings: default_settings,
        };
        if upgraded {
            let _ = self.persist();
        }
        self.state.clone()
    }

    /// Updates and persists `allowRemoteControl`.
    pub fn set_allow_remote_control(&mut self, enabled: bool) -> Result<ClientState, String> {
        self.state.allow_remote_control = enabled;
        self.persist()?;
        Ok(self.state.clone())
    }

    /// Validates, updates, and persists client stream settings.
    pub fn update_stream_settings(&mut self, patch: &Value) -> Result<ClientState, String> {
        let next = validate_stream_settings(Some(patch), &self.state.stream_settings)?;
        self.state.stream_settings = next;
        self.persist()?;
        Ok(self.state.clone())
    }

    /// Inserts or merges a host entry and persists to disk.
    pub fn upsert_host(&mut self, raw_host: &Value) -> Result<HostEntry, String> {
        let (next_state, saved) = apply_upsert_host(&self.state, raw_host)?;
        self.state = next_state;
        self.persist()?;
        Ok(saved)
    }

    /// Removes a host entry (and duplicates sharing its `unique_id`).
    pub fn remove_host(&mut self, id: &str) -> Result<ClientState, String> {
        self.state = apply_remove_host(&self.state, id);
        self.persist()?;
        Ok(self.state.clone())
    }

    /// Marks a host as paired and deduplicates any matching entries.
    pub fn mark_host_paired(&mut self, id: &str, details: PairDetails) -> Result<HostEntry, String> {
        let Some(idx) = self.state.hosts.iter().position(|h| h.id == id) else {
            return Err("找不到需要配对的远程设备。".to_owned());
        };
        let target = &self.state.hosts[idx];
        let effective_uid = if !details.unique_id.trim().is_empty() {
            details.unique_id.trim().to_owned()
        } else {
            target.unique_id.clone()
        };
        let dups: Vec<&HostEntry> = if !effective_uid.is_empty() {
            self.state
                .hosts
                .iter()
                .enumerate()
                .filter(|(i, h)| *i != idx && same_unique_id(&h.unique_id, &effective_uid))
                .map(|(_, h)| h)
                .collect()
        } else {
            Vec::new()
        };
        let removed_dup_ids: HashSet<String> = dups.iter().map(|d| d.id.clone()).collect();
        let dup_cert = dups
            .iter()
            .find(|d| !d.server_cert_pem.is_empty())
            .map(|d| d.server_cert_pem.as_str())
            .unwrap_or("");
        let dup_platform = dups
            .iter()
            .find(|d| !d.platform.is_empty())
            .map(|d| d.platform.as_str())
            .unwrap_or("");
        let dup_name = dups
            .iter()
            .find(|d| !d.name.is_empty() && d.name != d.address)
            .map(|d| d.name.as_str())
            .unwrap_or("");
        let max_connected_at = dups
            .iter()
            .map(|d| d.last_connected_at)
            .fold(target.last_connected_at, u64::max);

        let name = if target.name == target.address {
            if !details.hostname.is_empty() {
                details.hostname
            } else if !dup_name.is_empty() {
                dup_name.to_owned()
            } else {
                target.name.clone()
            }
        } else {
            target.name.clone()
        };
        let server_cert_pem = if !details.server_cert_pem.is_empty() {
            details.server_cert_pem
        } else if !target.server_cert_pem.is_empty() {
            target.server_cert_pem.clone()
        } else {
            dup_cert.to_owned()
        };
        let platform = if !details.platform.is_empty() {
            details.platform
        } else if !target.platform.is_empty() {
            target.platform.clone()
        } else {
            dup_platform.to_owned()
        };

        let updated = HostEntry {
            id: target.id.clone(),
            name,
            address: target.address.clone(),
            port: target.port,
            https_port: details.https_port.unwrap_or(target.https_port),
            route: target.route.clone(),
            provider_id: target.provider_id.clone(),
            unique_id: effective_uid,
            platform,
            paired: true,
            server_cert_pem,
            manual: target.manual || dups.iter().any(|d| d.manual),
            last_connected_at: max_connected_at,
        };

        let next_hosts = self
            .state
            .hosts
            .iter()
            .enumerate()
            .filter_map(|(i, h)| {
                if i == idx {
                    Some(updated.clone())
                } else if removed_dup_ids.contains(&h.id) {
                    None
                } else {
                    Some(h.clone())
                }
            })
            .collect();
        self.state.hosts = next_hosts;
        if let Some(ref rid) = self.state.recent_host_id {
            if removed_dup_ids.contains(rid) {
                self.state.recent_host_id = Some(updated.id.clone());
            }
        }
        self.persist()?;
        Ok(updated)
    }

    /// Marks a host (and matching `unique_id` duplicates) as unpaired.
    pub fn mark_host_unpaired(&mut self, id: &str) -> Result<ClientState, String> {
        let Some(idx) = self.state.hosts.iter().position(|h| h.id == id) else {
            return Ok(self.state.clone());
        };
        let target_uid = self.state.hosts[idx].unique_id.clone();
        for (i, host) in self.state.hosts.iter_mut().enumerate() {
            if i == idx || (!target_uid.is_empty() && same_unique_id(&host.unique_id, &target_uid))
            {
                host.paired = false;
                host.server_cert_pem.clear();
            }
        }
        self.persist()?;
        Ok(self.state.clone())
    }

    /// Records the most recently connected host id and updates `last_connected_at`.
    pub fn mark_recent_host(&mut self, id: &str) -> Result<ClientState, String> {
        let now = now_ms();
        for host in &mut self.state.hosts {
            if host.id == id {
                host.last_connected_at = now;
            }
        }
        self.state.recent_host_id = Some(id.to_owned());
        self.persist()?;
        Ok(self.state.clone())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn temp_dir(label: &str) -> PathBuf {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-client-store-{label}-{nanos}"));
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn validates_resolutions_and_stream_settings() {
        let res = parse_and_validate_resolution("1920 x 1080").unwrap();
        assert_eq!(res.normalized(), "1920x1080");
        assert!(parse_and_validate_resolution("1921x1080").is_err());
        assert!(parse_and_validate_resolution("320x240").is_err());
        assert_eq!(parse_resolution("bad"), Resolution { width: 2560, height: 1440 });

        let base = StreamSettings::default();
        let updated = validate_stream_settings(
            Some(&json!({ "resolution": "3840x2160", "fps": 120, "bitrateKbps": 50000, "codec": "hevc" })),
            &base,
        )
        .unwrap();
        assert_eq!(updated.resolution, "3840x2160");
        assert_eq!(updated.fps, 120);
        assert_eq!(resolve_stream_bitrate_kbps(&updated, "lan"), 50000);
        assert_eq!(resolve_stream_bitrate_kbps(&updated, "mesh:easytier"), 30000);

        assert!(validate_stream_settings(Some(&json!({ "fps": 75 })), &base).is_err());
        assert!(validate_stream_settings(Some(&json!({ "bitrateKbps": 1000 })), &base).is_err());
    }

    #[test]
    fn detects_legacy_host_and_deduplicates_hosts() {
        let dir = temp_dir("legacy");
        let legacy = dir.join("host").join("config").join("sunshine_state.json");
        fs::create_dir_all(legacy.parent().unwrap()).unwrap();
        fs::write(&legacy, "{}").unwrap();

        let mut store = ClientStore::new(&dir);
        let state = store.load();
        assert!(state.allow_remote_control);
        assert!(state.migrated_from_legacy_host);

        let h1 = store
            .upsert_host(&json!({
                "id": "lan-1",
                "name": "192.168.1.10",
                "address": "192.168.1.10",
                "port": 47989,
                "route": "lan",
                "uniqueId": "ABC-123"
            }))
            .unwrap();
        let _h2 = store
            .upsert_host(&json!({
                "id": "ts-1",
                "name": "Desk",
                "address": "100.64.0.2",
                "route": "tailscale",
                "uniqueId": "abc-123",
                "paired": true,
                "serverCertPem": "CERT"
            }))
            .unwrap();
        assert_eq!(store.get_state().hosts.len(), 1);
        assert_eq!(store.get_state().hosts[0].id, h1.id);
        assert!(store.get_state().hosts[0].paired);
        assert_eq!(store.get_state().hosts[0].server_cert_pem, "CERT");

        store.mark_recent_host(&h1.id).unwrap();
        store.mark_host_unpaired(&h1.id).unwrap();
        assert!(!store.get_state().hosts[0].paired);
        assert!(store.get_state().hosts[0].server_cert_pem.is_empty());

        store.remove_host(&h1.id).unwrap();
        assert!(store.get_state().hosts.is_empty());
        assert!(store.get_state().recent_host_id.is_none());

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn loads_real_world_electron_client_state_json_without_data_loss() {
        let dir = temp_dir("electron-compat");
        let electron_json = r#"{
  "allowRemoteControl": true,
  "migratedFromLegacyHost": true,
  "recentHostId": "host:aabbccddeeff",
  "hosts": [
    {
      "id": "host:aabbccddeeff",
      "name": "lcj4t49k97",
      "address": "100.70.255.105",
      "port": 47989,
      "httpsPort": 47984,
      "route": "tailscale",
      "providerId": "tailscale",
      "uniqueId": "DEADBEEF-1234",
      "platform": "windows",
      "paired": true,
      "serverCertPem": "-----BEGIN CERTIFICATE-----\nMIIB\n-----END CERTIFICATE-----\n",
      "manual": false,
      "lastConnectedAt": 1766670000000,
      "futureField": true
    }
  ],
  "streamSettings": {
    "resolution": "2560x1600",
    "fps": 120,
    "bitrateKbps": 45000,
    "remoteBitrateKbps": 35000,
    "codec": "hevc",
    "hdr": true,
    "displayMode": "secondary",
    "captureSystemKeys": true,
    "clipboardSync": false,
    "micMode": "manual",
    "showStatsOverlay": true,
    "mouseMode": "absolute",
    "windowMode": "fullscreen",
    "hostAudio": true
  },
  "unknownTopLevelField": { "nested": 1 }
}"#;
        fs::write(dir.join("client-state.json"), electron_json).unwrap();

        let mut store = ClientStore::new(&dir);
        let state = store.load();
        assert!(state.allow_remote_control);
        assert!(state.migrated_from_legacy_host);
        assert_eq!(state.recent_host_id.as_deref(), Some("host:aabbccddeeff"));
        assert_eq!(state.hosts.len(), 1);
        let host = &state.hosts[0];
        assert_eq!(host.name, "lcj4t49k97");
        assert_eq!(host.address, "100.70.255.105");
        assert_eq!(host.port, 47989);
        assert_eq!(host.https_port, 47984);
        assert_eq!(host.route, "tailscale");
        assert_eq!(host.provider_id, "tailscale");
        assert_eq!(host.unique_id, "DEADBEEF-1234");
        assert_eq!(host.platform, "windows");
        assert!(host.paired);
        assert!(host.server_cert_pem.contains("BEGIN CERTIFICATE"));
        assert_eq!(host.last_connected_at, 1766670000000);

        let s = &state.stream_settings;
        assert_eq!(s.resolution, "2560x1600");
        assert_eq!(s.fps, 120);
        assert_eq!(s.bitrate_kbps, 45000);
        assert_eq!(s.remote_bitrate_kbps, 35000);
        assert_eq!(s.codec, "hevc");
        assert!(s.hdr);
        assert_eq!(s.display_mode, "secondary");
        assert!(s.capture_system_keys);
        assert!(!s.clipboard_sync);
        assert_eq!(s.mic_mode, "manual");
        assert!(s.show_stats_overlay);
        assert_eq!(s.mouse_mode, "absolute");
        assert_eq!(s.window_mode, "fullscreen");
        assert!(s.host_audio);

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn supports_steam_deck_1280x800_and_90fps_presets() {
        assert!(PRESET_RESOLUTIONS.contains(&"1280x800"));
        assert_eq!(VALID_FPS, &[30, 60, 90, 120]);

        let base = StreamSettings::default();
        let updated = validate_stream_settings(
            Some(&json!({ "resolution": "1280x800", "fps": 90 })),
            &base,
        )
        .unwrap();
        assert_eq!(updated.resolution, "1280x800");
        assert_eq!(updated.fps, 90);

        assert!(validate_stream_settings(Some(&json!({ "fps": 75 })), &base).is_err());
    }

    #[test]
    fn default_stream_settings_and_load_respect_handheld_without_overwriting_saved() {
        let desktop_defaults = default_stream_settings_for_env(false);
        assert_eq!(desktop_defaults.resolution, "2560x1440");
        assert_eq!(desktop_defaults.window_mode, "windowed");

        let handheld_defaults = default_stream_settings_for_env(true);
        assert_eq!(handheld_defaults.resolution, "1280x800");
        assert_eq!(handheld_defaults.window_mode, "fullscreen");

        // Fresh store on handheld initializes to 1280x800 fullscreen.
        let dir_fresh = temp_dir("handheld-fresh");
        let mut store_fresh = ClientStore::new(&dir_fresh);
        let fresh = store_fresh.load_with_handheld(true);
        assert_eq!(fresh.stream_settings.resolution, "1280x800");
        assert_eq!(fresh.stream_settings.window_mode, "fullscreen");
        let _ = fs::remove_dir_all(&dir_fresh);

        // Existing saved user preferences are preserved even on handheld.
        let dir_saved = temp_dir("handheld-saved");
        fs::create_dir_all(&dir_saved).unwrap();
        fs::write(
            dir_saved.join("client-state.json"),
            serde_json::to_vec(&json!({
                "streamSettings": {
                    "resolution": "1920x1080",
                    "windowMode": "windowed"
                }
            }))
            .unwrap(),
        )
        .unwrap();
        let mut store_saved = ClientStore::new(&dir_saved);
        let saved = store_saved.load_with_handheld(true);
        assert_eq!(saved.stream_settings.resolution, "1920x1080");
        assert_eq!(saved.stream_settings.window_mode, "windowed");
        let _ = fs::remove_dir_all(&dir_saved);
    }
}
