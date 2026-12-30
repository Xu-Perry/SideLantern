//! Cross-platform in-app updater backed by `reqwest` with strict redirect allowlisting,
//! streaming SHA-256 verification, throttle/ignore persistence, and active-stream guards.
//!
//! Mirrors `desktop/lib/update-manager.cjs` and `docs/superpowers/specs/2026-12-25-in-app-updater.md`.

use crate::client_identity::constant_time_eq;
use crate::preferences::write_file_atomic;
use futures_util::StreamExt;
use serde::{Deserialize, Serialize};
use serde_json::Value;
use sha2::{Digest, Sha256};
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex as StdMutex};
use std::time::{Duration, SystemTime, UNIX_EPOCH};
use tokio::io::AsyncWriteExt;
use tokio::sync::{watch, Mutex};
use url::Url;

pub const METADATA_URLS: &[&str] = &[
    "https://sidelantern.com/releases.json",
    "https://dl.sidelantern.com/releases.json",
];
pub const OFFICIAL_DOWNLOAD_PAGE: &str = "https://sidelantern.com/#download";

pub const MAX_METADATA_BYTES: usize = 256 * 1024;
pub const METADATA_TIMEOUT_MS: u64 = 10_000;
pub const DOWNLOAD_CONNECT_TIMEOUT_MS: u64 = 15_000;
pub const DOWNLOAD_STALL_TIMEOUT_MS: u64 = 30_000;
pub const MAX_REDIRECTS: usize = 5;
pub const CHECK_THROTTLE_MS: u64 = 24 * 60 * 60 * 1000;
pub const RESUME_CHECK_COOLDOWN_MS: u64 = 60_000;
pub const PERIODIC_CHECK_INTERVAL_MS: u64 = 60 * 60 * 1000;
pub const COLD_START_DELAY_MS: u64 = 4_000;
pub const STALE_FILE_MAX_AGE_MS: u64 = 7 * 24 * 60 * 60 * 1000;

const GITHUB_DOWNLOAD_HOST: &str = "github.com";
const GITHUB_DOWNLOAD_PREFIX: &str = "/Xu-Perry/SideLantern/releases/download/";
const R2_DOWNLOAD_HOST: &str = "dl.sidelantern.com";

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

/// Validation purpose for [`validate_allowed_url`].
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum UrlPurpose {
    Metadata,
    Download,
}

/// Structured updater error.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct UpdaterError {
    pub code: String,
    pub message: String,
}

impl UpdaterError {
    pub fn new(code: impl Into<String>, message: impl Into<String>) -> Self {
        Self {
            code: code.into(),
            message: message.into(),
        }
    }
}

/// Parsed SemVer 2.0.0 version.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SemVer {
    pub major: u64,
    pub minor: u64,
    pub patch: u64,
    pub prerelease: Vec<String>,
    pub raw: String,
}

/// Parses a SemVer 2.0.0 string (strips optional leading `v`/`V` and `+build`).
pub fn parse_semver(raw: &str) -> Option<SemVer> {
    let mut cleaned = raw.trim();
    if cleaned.is_empty() {
        return None;
    }
    if let Some(rest) = cleaned.strip_prefix('v').or_else(|| cleaned.strip_prefix('V')) {
        cleaned = rest;
    }
    if let Some((before_plus, _)) = cleaned.split_once('+') {
        cleaned = before_plus;
    }
    let (core, pre_opt) = match cleaned.split_once('-') {
        Some((c, p)) => (c, Some(p)),
        None => (cleaned, None),
    };
    let mut parts = core.split('.');
    let major = parts.next()?.parse::<u64>().ok()?;
    let minor = parts.next()?.parse::<u64>().ok()?;
    let patch = parts.next()?.parse::<u64>().ok()?;
    if parts.next().is_some() {
        return None;
    }
    let prerelease = match pre_opt {
        None => Vec::new(),
        Some(pre) => {
            if pre.is_empty() {
                return None;
            }
            let ids: Vec<String> = pre.split('.').map(str::to_owned).collect();
            for id in &ids {
                if id.is_empty()
                    || !id
                        .bytes()
                        .all(|b| b.is_ascii_alphanumeric() || b == b'-')
                {
                    return None;
                }
            }
            ids
        }
    };
    Some(SemVer {
        major,
        minor,
        patch,
        prerelease,
        raw: cleaned.to_owned(),
    })
}

/// Compares two SemVer 2.0.0 strings with numeric prerelease ordering (`-rc.10 > -rc.9`).
pub fn compare_semver(a: &str, b: &str) -> Result<std::cmp::Ordering, UpdaterError> {
    let pa = parse_semver(a)
        .ok_or_else(|| UpdaterError::new("invalid_semver", format!("Invalid SemVer: {a}")))?;
    let pb = parse_semver(b)
        .ok_or_else(|| UpdaterError::new("invalid_semver", format!("Invalid SemVer: {b}")))?;
    let core_cmp = (pa.major, pa.minor, pa.patch).cmp(&(pb.major, pb.minor, pb.patch));
    if core_cmp != std::cmp::Ordering::Equal {
        return Ok(core_cmp);
    }
    if pa.prerelease.is_empty() && pb.prerelease.is_empty() {
        return Ok(std::cmp::Ordering::Equal);
    }
    if pa.prerelease.is_empty() {
        return Ok(std::cmp::Ordering::Greater);
    }
    if pb.prerelease.is_empty() {
        return Ok(std::cmp::Ordering::Less);
    }
    for (id_a, id_b) in pa.prerelease.iter().zip(pb.prerelease.iter()) {
        if id_a == id_b {
            continue;
        }
        let num_a = id_a.bytes().all(|b| b.is_ascii_digit());
        let num_b = id_b.bytes().all(|b| b.is_ascii_digit());
        return Ok(match (num_a, num_b) {
            (true, true) => {
                let va = id_a.parse::<u128>().unwrap_or(0);
                let vb = id_b.parse::<u128>().unwrap_or(0);
                va.cmp(&vb)
            }
            (true, false) => std::cmp::Ordering::Less,
            (false, true) => std::cmp::Ordering::Greater,
            (false, false) => id_a.cmp(id_b),
        });
    }
    Ok(pa.prerelease.len().cmp(&pb.prerelease.len()))
}

/// Derives `"prerelease"` or `"stable"` channel from a version string.
pub fn channel_for_version(version: &str) -> &'static str {
    if parse_semver(version).is_some_and(|v| !v.prerelease.is_empty()) {
        "prerelease"
    } else {
        "stable"
    }
}

/// Compares dotted numeric OS versions (e.g. `"15.2"` vs `"15.0"` or `"10.0.22621"` vs `"10.0.19041"`).
pub fn compare_os_versions(current: &str, minimum: &str) -> Option<std::cmp::Ordering> {
    let parse_parts = |s: &str| -> Option<Vec<u64>> {
        let trimmed = s.trim();
        if trimmed.is_empty() {
            return None;
        }
        trimmed
            .split('.')
            .map(|p| {
                if p.is_empty() || !p.bytes().all(|b| b.is_ascii_digit()) {
                    None
                } else {
                    p.parse::<u64>().ok()
                }
            })
            .collect()
    };
    let a = parse_parts(current)?;
    let b = parse_parts(minimum)?;
    let max_len = a.len().max(b.len());
    for i in 0..max_len {
        let va = a.get(i).copied().unwrap_or(0);
        let vb = b.get(i).copied().unwrap_or(0);
        if va != vb {
            return Some(va.cmp(&vb));
        }
    }
    Some(std::cmp::Ordering::Equal)
}

/// Checks whether a filename is a safe basename with no path separators or control chars.
pub fn is_safe_filename(filename: &str) -> bool {
    if filename.is_empty() || filename != filename.trim() {
        return false;
    }
    if filename == "." || filename == ".." {
        return false;
    }
    if filename.contains('/') || filename.contains('\\') || filename.contains("..") {
        return false;
    }
    !filename.bytes().any(|b| b < 0x20 || b == 0x7f)
}

fn has_traversal(path: &str) -> bool {
    path.contains('\\')
        || path.contains('\0')
        || path.split('/').any(|seg| seg == ".." || seg == ".")
}

fn percent_decode_once(input: &str) -> Result<String, UpdaterError> {
    let bytes = input.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i] == b'%' {
            if i + 2 >= bytes.len() {
                return Err(UpdaterError::new(
                    "url_blocked",
                    "Blocked update URL with malformed percent-encoding.",
                ));
            }
            let hex_pair = std::str::from_utf8(&bytes[i + 1..i + 3]).map_err(|_| {
                UpdaterError::new(
                    "url_blocked",
                    "Blocked update URL with malformed percent-encoding.",
                )
            })?;
            let val = u8::from_str_radix(hex_pair, 16).map_err(|_| {
                UpdaterError::new(
                    "url_blocked",
                    "Blocked update URL with malformed percent-encoding.",
                )
            })?;
            out.push(val);
            i += 3;
        } else {
            out.push(bytes[i]);
            i += 1;
        }
    }
    String::from_utf8(out).map_err(|_| {
        UpdaterError::new(
            "url_blocked",
            "Blocked update URL with invalid UTF-8 percent-encoding.",
        )
    })
}

/// Validates an initial or redirect-hop URL against the strict HTTPS allowlist.
pub fn validate_allowed_url(raw_url: &str, purpose: UrlPurpose) -> Result<Url, UpdaterError> {
    if raw_url.trim().is_empty() {
        return Err(UpdaterError::new("url_blocked", "Update URL is missing or empty."));
    }
    let parsed = Url::parse(raw_url).map_err(|e| {
        UpdaterError::new("url_blocked", format!("Invalid update URL: {e}"))
    })?;
    if parsed.scheme() != "https" {
        return Err(UpdaterError::new(
            "url_blocked",
            format!("Blocked non-HTTPS update URL: {}", parsed.scheme()),
        ));
    }
    if !parsed.username().is_empty() || parsed.password().is_some() {
        return Err(UpdaterError::new(
            "url_blocked",
            "Blocked update URL with embedded credentials.",
        ));
    }
    if parsed.port().is_some() {
        return Err(UpdaterError::new(
            "url_blocked",
            "Blocked update URL with non-default port.",
        ));
    }
    if parsed.fragment().is_some() {
        return Err(UpdaterError::new(
            "url_blocked",
            "Blocked update URL with fragment.",
        ));
    }

    // Inspect raw path before URL normalization so encoded delimiters/double-encoding are caught.
    let without_scheme = raw_url
        .split_once("://")
        .map(|(_, rest)| rest)
        .unwrap_or(raw_url);
    let authority_and_path = without_scheme
        .split(['?', '#'])
        .next()
        .unwrap_or(without_scheme);
    let raw_path = authority_and_path
        .find('/')
        .map(|i| &authority_and_path[i..])
        .unwrap_or("");
    let raw_path_lower = raw_path.to_ascii_lowercase();
    if raw_path_lower.contains("%2f")
        || raw_path_lower.contains("%5c")
        || raw_path_lower.contains("%00")
        || raw_path_lower.contains("%25")
    {
        return Err(UpdaterError::new(
            "url_blocked",
            "Blocked update URL containing encoded path delimiter or double-encoding.",
        ));
    }
    let raw_basename = raw_path.rsplit('/').next().unwrap_or(raw_path);
    if raw_basename.contains('%') {
        return Err(UpdaterError::new(
            "url_blocked",
            "Blocked update URL containing percent-encoding in filename segment.",
        ));
    }

    let mut current = raw_path.to_owned();
    for _ in 0..4 {
        if has_traversal(&current) {
            return Err(UpdaterError::new(
                "url_blocked",
                "Blocked update URL containing path traversal segments.",
            ));
        }
        let next = percent_decode_once(&current)?;
        if next == current {
            break;
        }
        current = next;
        if has_traversal(&current) {
            return Err(UpdaterError::new(
                "url_blocked",
                "Blocked update URL containing path traversal segments.",
            ));
        }
    }
    let decoded_path = percent_decode_once(parsed.path())?;
    if has_traversal(&decoded_path) {
        return Err(UpdaterError::new(
            "url_blocked",
            "Blocked update URL containing path traversal segments.",
        ));
    }

    let host = parsed
        .host_str()
        .unwrap_or("")
        .to_ascii_lowercase();
    if purpose == UrlPurpose::Metadata {
        if parsed.query().is_some() {
            return Err(UpdaterError::new(
                "url_blocked",
                "Blocked metadata URL with query parameters.",
            ));
        }
        if raw_path.contains('%') {
            return Err(UpdaterError::new(
                "url_blocked",
                "Blocked metadata URL with percent-encoded path.",
            ));
        }
        if !matches!(host.as_str(), "sidelantern.com" | "dl.sidelantern.com")
            || parsed.path() != "/releases.json"
        {
            return Err(UpdaterError::new(
                "url_blocked",
                format!("Blocked disallowed metadata URL: {host}{}", parsed.path()),
            ));
        }
        return Ok(parsed);
    }

    let is_r2 = host == R2_DOWNLOAD_HOST && parsed.path().starts_with("/v");
    let is_gh_release =
        host == GITHUB_DOWNLOAD_HOST && parsed.path().starts_with(GITHUB_DOWNLOAD_PREFIX);
    let is_gh_asset = matches!(
        host.as_str(),
        "objects.githubusercontent.com" | "release-assets.githubusercontent.com"
    );
    if (is_r2 || is_gh_release) && raw_path.contains('%') {
        return Err(UpdaterError::new(
            "url_blocked",
            "Blocked download URL with percent-encoded path.",
        ));
    }
    if !is_r2 && !is_gh_release && !is_gh_asset {
        return Err(UpdaterError::new(
            "url_blocked",
            format!("Blocked disallowed download URL: {host}{}", parsed.path()),
        ));
    }
    Ok(parsed)
}

/// Resolves the metadata platform key (`"macos-arm64"` or `"windows-x64"`).
pub fn resolve_platform_key() -> Option<&'static str> {
    if cfg!(all(target_os = "macos", target_arch = "aarch64")) {
        Some("macos-arm64")
    } else if cfg!(all(target_os = "windows", target_arch = "x86_64")) {
        Some("windows-x64")
    } else {
        None
    }
}

/// Localized release notes bullets.
#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
pub struct ReleaseNotes {
    pub zh: Vec<String>,
    pub en: Vec<String>,
}

/// Validated release candidate metadata.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct UpdateCandidate {
    pub version: String,
    pub channel: String,
    pub tag: String,
    pub published_at: String,
    pub filename: String,
    pub url: String,
    pub fallback_url: String,
    pub sha256: String,
    pub size_bytes: u64,
    pub min_os: String,
    pub notes: ReleaseNotes,
}

/// Validates `releases.json` metadata and extracts the candidate for `platform_key`.
pub fn validate_platform_metadata(
    data: &Value,
    platform_key: &str,
) -> Result<UpdateCandidate, UpdaterError> {
    let obj = data
        .as_object()
        .ok_or_else(|| UpdaterError::new("invalid_metadata", "Release metadata must be a JSON object."))?;
    if obj.get("schemaVersion").and_then(Value::as_u64) != Some(1) {
        return Err(UpdaterError::new(
            "invalid_metadata",
            "Unsupported metadata schemaVersion.",
        ));
    }
    let entry = obj
        .get("platforms")
        .and_then(|p| p.get(platform_key))
        .and_then(Value::as_object)
        .ok_or_else(|| {
            UpdaterError::new(
                "invalid_metadata",
                format!("Release metadata is missing platform \"{platform_key}\"."),
            )
        })?;

    let version = entry
        .get("version")
        .and_then(Value::as_str)
        .unwrap_or("");
    let parsed_ver = parse_semver(version).ok_or_else(|| {
        UpdaterError::new("invalid_metadata", format!("Invalid version: {version}"))
    })?;
    if version != parsed_ver.raw {
        return Err(UpdaterError::new(
            "invalid_metadata",
            format!("Version must not include prefix/build: {version}"),
        ));
    }
    let channel = entry
        .get("channel")
        .and_then(Value::as_str)
        .unwrap_or("");
    let expected_channel = if parsed_ver.prerelease.is_empty() {
        "stable"
    } else {
        "prerelease"
    };
    if channel != expected_channel {
        return Err(UpdaterError::new(
            "invalid_metadata",
            format!("Channel \"{channel}\" does not match version \"{version}\"."),
        ));
    }
    let tag = entry.get("tag").and_then(Value::as_str).unwrap_or("");
    if tag != format!("v{version}") {
        return Err(UpdaterError::new(
            "invalid_metadata",
            format!("Tag \"{tag}\" does not match version \"v{version}\"."),
        ));
    }
    let filename = entry
        .get("filename")
        .and_then(Value::as_str)
        .unwrap_or("");
    let expected_ext = match platform_key {
        "macos-arm64" => ".dmg",
        "windows-x64" => ".exe",
        _ => "",
    };
    if !is_safe_filename(filename)
        || (!expected_ext.is_empty() && !filename.to_ascii_lowercase().ends_with(expected_ext))
    {
        return Err(UpdaterError::new(
            "invalid_metadata",
            format!("Unsafe or unexpected installer filename: {filename}"),
        ));
    }
    let primary_url = validate_allowed_url(
        entry.get("url").and_then(Value::as_str).unwrap_or(""),
        UrlPurpose::Download,
    )?;
    let fallback_raw = entry
        .get("fallbackUrl")
        .and_then(Value::as_str)
        .unwrap_or("");
    let fallback_url = if fallback_raw.is_empty() {
        String::new()
    } else {
        validate_allowed_url(fallback_raw, UrlPurpose::Download)?.to_string()
    };
    let sha256 = entry
        .get("sha256")
        .and_then(Value::as_str)
        .unwrap_or("");
    if sha256.len() != 64 || !sha256.bytes().all(|b| b.is_ascii_hexdigit() && !b.is_ascii_uppercase()) {
        return Err(UpdaterError::new(
            "invalid_metadata",
            "Invalid sha256 digest (expected 64 lowercase hex chars).",
        ));
    }
    let size_bytes = entry
        .get("sizeBytes")
        .and_then(Value::as_u64)
        .filter(|&s| s > 0)
        .ok_or_else(|| UpdaterError::new("invalid_metadata", "Invalid sizeBytes."))?;
    let min_os = entry
        .get("minOs")
        .and_then(Value::as_str)
        .unwrap_or("")
        .trim();
    if min_os.is_empty()
        || min_os
            .split('.')
            .any(|p| p.is_empty() || !p.bytes().all(|b| b.is_ascii_digit()))
    {
        return Err(UpdaterError::new("invalid_metadata", "Invalid minOs."));
    }

    let norm_notes = |lang: &str| -> Vec<String> {
        entry
            .get("notes")
            .and_then(|n| n.get(lang))
            .and_then(Value::as_array)
            .map(|arr| {
                arr.iter()
                    .filter_map(Value::as_str)
                    .map(str::trim)
                    .filter(|s| !s.is_empty())
                    .map(str::to_owned)
                    .collect()
            })
            .unwrap_or_default()
    };

    Ok(UpdateCandidate {
        version: version.to_owned(),
        channel: channel.to_owned(),
        tag: tag.to_owned(),
        published_at: entry
            .get("publishedAt")
            .and_then(Value::as_str)
            .unwrap_or("")
            .to_owned(),
        filename: filename.to_owned(),
        url: primary_url.to_string(),
        fallback_url,
        sha256: sha256.to_owned(),
        size_bytes,
        min_os: min_os.to_owned(),
        notes: ReleaseNotes {
            zh: norm_notes("zh"),
            en: norm_notes("en"),
        },
    })
}

/// Evaluates whether a validated candidate should be offered to the user.
pub fn should_offer_update(
    current_version: &str,
    candidate: &UpdateCandidate,
    os_version: &str,
    ignored_version: &str,
    manual: bool,
) -> (bool, &'static str) {
    let current_channel = channel_for_version(current_version);
    if current_channel == "stable" && candidate.channel == "prerelease" {
        return (false, "channel_mismatch");
    }
    match compare_semver(&candidate.version, current_version) {
        Ok(std::cmp::Ordering::Greater) => {}
        Ok(_) => return (false, "up_to_date"),
        Err(_) => return (false, "invalid_version"),
    }
    if !os_version.is_empty() && !candidate.min_os.is_empty() {
        if let Some(std::cmp::Ordering::Less) = compare_os_versions(os_version, &candidate.min_os) {
            return (false, "os_unsupported");
        }
    }
    if !manual && !ignored_version.is_empty() && ignored_version == candidate.version {
        return (false, "ignored");
    }
    (true, "update_available")
}

/// Download progress payload exposed in [`UpdateState`].
#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct UpdateProgress {
    pub bytes_received: u64,
    pub total_bytes: u64,
    pub percent: u8,
}

/// Full updater state snapshot pushed to the renderer via `side-lantern:update-state`.
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct UpdateState {
    pub supported: bool,
    pub packaged: bool,
    pub platform_key: Option<String>,
    pub current_version: String,
    pub channel: String,
    pub phase: String,
    pub available: Option<UpdateCandidate>,
    pub progress: UpdateProgress,
    pub downloaded_path: String,
    pub dmg_opened: bool,
    pub error: Option<UpdaterError>,
    pub last_checked_at: u64,
    pub ignored_version: String,
    pub banner_dismissed: bool,
    pub dismissed_version: String,
    pub silent_discovery: bool,
    pub manual_check: bool,
    pub stream_active: bool,
    pub os_unsupported_min_os: String,
}

impl Default for UpdateState {
    fn default() -> Self {
        let current = env!("CARGO_PKG_VERSION").to_owned();
        let platform_key = resolve_platform_key().map(str::to_owned);
        let supported = platform_key.is_some();
        Self {
            supported,
            packaged: false,
            platform_key,
            channel: channel_for_version(&current).to_owned(),
            current_version: current,
            phase: if supported { "idle" } else { "unsupported" }.to_owned(),
            available: None,
            progress: UpdateProgress::default(),
            downloaded_path: String::new(),
            dmg_opened: false,
            error: None,
            last_checked_at: 0,
            ignored_version: String::new(),
            banner_dismissed: false,
            dismissed_version: String::new(),
            silent_discovery: false,
            manual_check: false,
            stream_active: false,
            os_unsupported_min_os: String::new(),
        }
    }
}

/// Action wrapper returned by `update_install` and `update_quit_for_install`
/// to match `desktop/renderer/app.js` expectations (`result?.state`).
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct UpdateActionResult {
    pub ok: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub action: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub reason: Option<String>,
    pub state: UpdateState,
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct PersistedUpdateState {
    last_checked_at: u64,
    ignored_version: String,
    #[serde(default)]
    available: Option<UpdateCandidate>,
    #[serde(default)]
    silent_discovery: bool,
    #[serde(default)]
    banner_dismissed: bool,
    #[serde(default)]
    dismissed_version: String,
}

fn is_throttle_elapsed(now: u64, last: u64, interval_ms: u64) -> bool {
    if last == 0 || now < last {
        return true;
    }
    now - last >= interval_ms
}

fn is_valid_persisted_candidate(candidate: &UpdateCandidate, platform_key: &str) -> bool {
    let Some(parsed_ver) = parse_semver(&candidate.version) else {
        return false;
    };
    if candidate.version != parsed_ver.raw {
        return false;
    }
    let expected_channel = if parsed_ver.prerelease.is_empty() {
        "stable"
    } else {
        "prerelease"
    };
    if candidate.channel != expected_channel || candidate.tag != format!("v{}", candidate.version) {
        return false;
    }
    let expected_ext = match platform_key {
        "macos-arm64" => ".dmg",
        "windows-x64" => ".exe",
        _ => "",
    };
    if !is_safe_filename(&candidate.filename)
        || (!expected_ext.is_empty()
            && !candidate.filename.to_ascii_lowercase().ends_with(expected_ext))
    {
        return false;
    }
    if validate_allowed_url(&candidate.url, UrlPurpose::Download).is_err() {
        return false;
    }
    if !candidate.fallback_url.is_empty()
        && validate_allowed_url(&candidate.fallback_url, UrlPurpose::Download).is_err()
    {
        return false;
    }
    if candidate.sha256.len() != 64
        || !candidate
            .sha256
            .bytes()
            .all(|b| b.is_ascii_hexdigit() && !b.is_ascii_uppercase())
    {
        return false;
    }
    candidate.size_bytes > 0
}

struct InFlightGuard<'a> {
    flag: &'a AtomicBool,
}

impl Drop for InFlightGuard<'_> {
    fn drop(&mut self) {
        self.flag.store(false, Ordering::Release);
    }
}

/// Removes stale `.part` files, installers `<= current_version`, and files older than `max_age_ms`.
pub fn cleanup_updates_directory(
    updates_dir: &Path,
    current_version: &str,
    now: u64,
    max_age_ms: u64,
) -> Vec<String> {
    let mut removed = Vec::new();
    let Ok(entries) = fs::read_dir(updates_dir) else {
        return removed;
    };
    let has_current = parse_semver(current_version).is_some();
    for entry in entries.flatten() {
        let name_os = entry.file_name();
        let Some(name) = name_os.to_str() else {
            continue;
        };
        if !is_safe_filename(name) {
            continue;
        }
        let path = entry.path();
        let Ok(meta) = fs::metadata(&path) else {
            continue;
        };
        if !meta.is_file() {
            continue;
        }
        let mtime_ms = meta
            .modified()
            .ok()
            .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
            .map(|d| d.as_millis() as u64)
            .unwrap_or(now);
        let lower = name.to_ascii_lowercase();
        let mut delete = lower.ends_with(".part") || now.saturating_sub(mtime_ms) > max_age_ms;
        if !delete && has_current && (lower.ends_with(".dmg") || lower.ends_with(".exe")) {
            if let Some(rest) = name.strip_prefix("SideLantern-") {
                if let Some((ver_part, _)) = rest.split_once('-') {
                    if let Ok(ord) = compare_semver(ver_part, current_version) {
                        if ord != std::cmp::Ordering::Greater {
                            delete = true;
                        }
                    }
                }
            }
        }
        if delete && fs::remove_file(&path).is_ok() {
            removed.push(name.to_owned());
        }
    }
    removed
}

fn build_http_client(connect_timeout: Duration) -> Result<reqwest::Client, UpdaterError> {
    #[allow(deprecated)]
    let _ = rustls::crypto::ring::default_provider().install_default();
    // System proxy is enabled by default in reqwest; enforce redirect::Policy::none()
    // so every redirect hop is validated against the HTTPS allowlist manually.
    // Use connect_timeout instead of a total client timeout so large installer downloads
    // are governed exclusively by per-chunk stall timeouts and user cancellation.
    reqwest::Client::builder()
        .connect_timeout(connect_timeout)
        .redirect(reqwest::redirect::Policy::none())
        .build()
        .map_err(|e| UpdaterError::new("network", format!("Failed to build HTTP client: {e}")))
}

/// Fetches a URL while validating every redirect hop (up to `max_redirects`).
///
/// When `total_timeout` is `Some`, bounds each request end-to-end (used for small metadata JSON).
/// When `header_stall_timeout` is `Some`, bounds only the response-header wait without placing
/// a total timeout on the subsequent streaming body. Optional `cancel_rx` aborts header waits
/// immediately when the user cancels.
pub async fn fetch_with_validated_redirects(
    client: &reqwest::Client,
    raw_url: &str,
    purpose: UrlPurpose,
    max_redirects: usize,
    total_timeout: Option<Duration>,
    header_stall_timeout: Option<Duration>,
    mut cancel_rx: Option<&mut watch::Receiver<bool>>,
) -> Result<(reqwest::Response, Url), UpdaterError> {
    let mut current = validate_allowed_url(raw_url, purpose)?;
    for hop in 0..=max_redirects {
        let mut req = client.get(current.clone());
        if let Some(limit) = total_timeout {
            req = req.timeout(limit);
        }
        if purpose == UrlPurpose::Metadata {
            req = req.header("Accept", "application/json");
        }
        let send_fut = async {
            if let Some(stall) = header_stall_timeout {
                tokio::time::timeout(stall, req.send())
                    .await
                    .map_err(|_| {
                        UpdaterError::new(
                            "timeout",
                            format!("Response headers timed out after {}ms.", stall.as_millis()),
                        )
                    })?
                    .map_err(|e| {
                        let code = if e.is_timeout() { "timeout" } else { "network" };
                        UpdaterError::new(code, format!("Request failed: {e}"))
                    })
            } else {
                req.send().await.map_err(|e| {
                    let code = if e.is_timeout() { "timeout" } else { "network" };
                    UpdaterError::new(code, format!("Request failed: {e}"))
                })
            }
        };
        let resp = if let Some(rx) = cancel_rx.as_deref_mut() {
            if *rx.borrow() {
                return Err(UpdaterError::new("canceled", "Download canceled by user."));
            }
            tokio::select! {
                _ = rx.changed() => {
                    return Err(UpdaterError::new("canceled", "Download canceled by user."));
                }
                res = send_fut => res?,
            }
        } else {
            send_fut.await?
        };
        let status = resp.status();
        if matches!(status.as_u16(), 301 | 302 | 303 | 307 | 308) {
            let loc = resp
                .headers()
                .get(reqwest::header::LOCATION)
                .and_then(|v| v.to_str().ok())
                .map(str::trim)
                .filter(|s| !s.is_empty())
                .ok_or_else(|| {
                    UpdaterError::new(
                        "url_blocked",
                        format!("Redirect HTTP {} missing Location header.", status.as_u16()),
                    )
                })?
                .to_owned();
            if hop >= max_redirects {
                return Err(UpdaterError::new(
                    "too_many_redirects",
                    format!("Exceeded maximum redirect count ({max_redirects})."),
                ));
            }
            let next = current.join(&loc).map_err(|e| {
                UpdaterError::new("url_blocked", format!("Invalid redirect Location: {e}"))
            })?;
            current = validate_allowed_url(next.as_str(), purpose)?;
            continue;
        }
        return Ok((resp, current));
    }
    Err(UpdaterError::new(
        "too_many_redirects",
        format!("Exceeded maximum redirect count ({max_redirects})."),
    ))
}

/// Reads an HTTP response body while enforcing a strict maximum byte limit.
pub async fn read_bounded_bytes(
    resp: reqwest::Response,
    max_bytes: usize,
) -> Result<Vec<u8>, UpdaterError> {
    if let Some(len) = resp.content_length() {
        if len as usize > max_bytes {
            return Err(UpdaterError::new(
                "metadata_too_large",
                format!("Metadata response exceeds {max_bytes} bytes ({len})."),
            ));
        }
    }
    let mut stream = resp.bytes_stream();
    let mut out = Vec::new();
    while let Some(chunk) = stream.next().await {
        let bytes = chunk.map_err(|e| UpdaterError::new("network", format!("Read failed: {e}")))?;
        if out.len() + bytes.len() > max_bytes {
            return Err(UpdaterError::new(
                "metadata_too_large",
                format!("Metadata response exceeds {max_bytes} bytes."),
            ));
        }
        out.extend_from_slice(&bytes);
    }
    Ok(out)
}

/// Detects the current OS version string for `minOs` comparison.
pub fn current_os_version() -> String {
    #[cfg(target_os = "macos")]
    {
        if let Ok(out) = std::process::Command::new("/usr/bin/sw_vers")
            .arg("-productVersion")
            .output()
        {
            if out.status.success() {
                return String::from_utf8_lossy(&out.stdout).trim().to_owned();
            }
        }
    }
    String::new()
}

/// Thread-safe in-app updater manager wired into Tauri managed state.
pub struct UpdateManager {
    updates_dir: PathBuf,
    state_file: PathBuf,
    state: Arc<StdMutex<UpdateState>>,
    persisted: Arc<StdMutex<PersistedUpdateState>>,
    cancel_tx: Arc<Mutex<Option<watch::Sender<bool>>>>,
    check_lock: Mutex<()>,
    check_in_flight: AtomicBool,
    last_resume_attempt_ms: AtomicU64,
    last_periodic_attempt_ms: AtomicU64,
    on_change: Arc<dyn Fn(&UpdateState) + Send + Sync>,
    on_log: Arc<dyn Fn(&str) + Send + Sync>,
    metadata_urls: Vec<String>,
    metadata_timeout_ms: u64,
    stall_timeout_ms: u64,
    throttle_ms: u64,
    resume_cooldown_ms: u64,
    periodic_interval_ms: u64,
}

impl UpdateManager {
    pub fn new(
        data_dir: &Path,
        packaged: bool,
        on_change: Arc<dyn Fn(&UpdateState) + Send + Sync>,
        on_log: Arc<dyn Fn(&str) + Send + Sync>,
    ) -> Self {
        let mut st = UpdateState::default();
        st.packaged = packaged;
        let state_file = data_dir.join("update-state.json");
        let updates_dir = data_dir.join("updates");
        let mut persisted = Self::read_persisted(&state_file);
        st.last_checked_at = persisted.last_checked_at;
        st.ignored_version = persisted.ignored_version.clone();
        if st.supported {
            if let Some(ref candidate) = persisted.available {
                let platform_key = st.platform_key.as_deref().unwrap_or("");
                let os_ver = current_os_version();
                let valid = is_valid_persisted_candidate(candidate, platform_key)
                    && should_offer_update(
                        &st.current_version,
                        candidate,
                        &os_ver,
                        &st.ignored_version,
                        false,
                    )
                    .0;
                if valid {
                    st.phase = "available".to_owned();
                    st.progress = UpdateProgress {
                        bytes_received: 0,
                        total_bytes: candidate.size_bytes,
                        percent: 0,
                    };
                    st.silent_discovery = persisted.silent_discovery;
                    if persisted.banner_dismissed && persisted.dismissed_version == candidate.version
                    {
                        st.banner_dismissed = true;
                        st.dismissed_version = persisted.dismissed_version.clone();
                    }
                    st.available = Some(candidate.clone());
                } else {
                    persisted.available = None;
                    persisted.silent_discovery = false;
                    persisted.banner_dismissed = false;
                    persisted.dismissed_version.clear();
                }
            }
        }
        Self {
            updates_dir,
            state_file,
            state: Arc::new(StdMutex::new(st)),
            persisted: Arc::new(StdMutex::new(persisted)),
            cancel_tx: Arc::new(Mutex::new(None)),
            check_lock: Mutex::new(()),
            check_in_flight: AtomicBool::new(false),
            last_resume_attempt_ms: AtomicU64::new(0),
            last_periodic_attempt_ms: AtomicU64::new(0),
            on_change,
            on_log,
            metadata_urls: METADATA_URLS.iter().map(|&s| s.to_owned()).collect(),
            metadata_timeout_ms: METADATA_TIMEOUT_MS,
            stall_timeout_ms: DOWNLOAD_STALL_TIMEOUT_MS,
            throttle_ms: CHECK_THROTTLE_MS,
            resume_cooldown_ms: RESUME_CHECK_COOLDOWN_MS,
            periodic_interval_ms: PERIODIC_CHECK_INTERVAL_MS,
        }
    }

    fn read_persisted(path: &Path) -> PersistedUpdateState {
        let Ok(raw) = fs::read_to_string(path) else {
            return PersistedUpdateState::default();
        };
        let Ok(parsed) = serde_json::from_str::<PersistedUpdateState>(&raw) else {
            return PersistedUpdateState::default();
        };
        let ignored = if parse_semver(&parsed.ignored_version).is_some() {
            parsed.ignored_version
        } else {
            String::new()
        };
        PersistedUpdateState {
            last_checked_at: parsed.last_checked_at,
            ignored_version: ignored,
            available: parsed.available,
            silent_discovery: parsed.silent_discovery,
            banner_dismissed: parsed.banner_dismissed,
            dismissed_version: parsed.dismissed_version,
        }
    }

    fn save_persisted(&self, p: &PersistedUpdateState) {
        if let Ok(bytes) = serde_json::to_vec_pretty(p) {
            let _ = write_file_atomic(&self.state_file, &bytes);
        }
    }

    pub fn get_state(&self) -> UpdateState {
        self.state
            .lock()
            .map(|s| s.clone())
            .unwrap_or_default()
    }

    /// Prunes stale `.part` and outdated installer files on startup.
    pub fn init_cleanup(&self) {
        let current = self.get_state().current_version;
        let removed = cleanup_updates_directory(
            &self.updates_dir,
            &current,
            now_ms(),
            STALE_FILE_MAX_AGE_MS,
        );
        if !removed.is_empty() {
            (self.on_log)(&format!(
                "updater pruned {} stale file(s): {}",
                removed.len(),
                removed.join(", ")
            ));
        }
    }

    fn can_run_silent_check(&self, now: u64) -> bool {
        if self.check_in_flight.load(Ordering::Acquire) {
            return false;
        }
        let current = self.get_state();
        if !current.supported || !current.packaged {
            return false;
        }
        if matches!(
            current.phase.as_str(),
            "checking" | "available" | "downloading" | "verifying" | "ready" | "installing"
        ) {
            return false;
        }
        let last = self
            .persisted
            .lock()
            .map(|p| p.last_checked_at)
            .unwrap_or(0);
        is_throttle_elapsed(now, last, self.throttle_ms)
    }

    fn try_begin_throttled_slot(&self, slot: &AtomicU64, cooldown_ms: u64, now: u64) -> bool {
        if !self.can_run_silent_check(now) {
            return false;
        }
        let prev = slot.load(Ordering::Acquire);
        if !is_throttle_elapsed(now, prev, cooldown_ms) {
            return false;
        }
        slot.compare_exchange(prev, now, Ordering::AcqRel, Ordering::Acquire)
            .is_ok()
    }

    /// Fast-path gate for foreground/tray resume checks with a short in-memory cooldown
    /// so rapid alt-tabbing does no async locking or stream probing.
    pub fn try_begin_resume_check(&self) -> bool {
        self.try_begin_throttled_slot(
            &self.last_resume_attempt_ms,
            self.resume_cooldown_ms,
            now_ms(),
        )
    }

    /// Fast-path gate for low-frequency background periodic checks while sitting in tray.
    pub fn try_begin_periodic_check(&self) -> bool {
        self.try_begin_throttled_slot(
            &self.last_periodic_attempt_ms,
            self.periodic_interval_ms,
            now_ms(),
        )
    }

    /// Checks metadata endpoints (primary + fallback) with strict allowlist & 256 KiB cap.
    pub async fn check_for_updates(
        &self,
        manual: bool,
        stream_active: bool,
    ) -> UpdateState {
        let _guard = if manual {
            self.check_lock.lock().await
        } else {
            match self.check_lock.try_lock() {
                Ok(g) => g,
                Err(_) => return self.get_state(),
            }
        };
        let current = self.get_state();
        if !current.supported {
            return current;
        }
        if matches!(
            current.phase.as_str(),
            "downloading" | "verifying" | "installing"
        ) {
            return current;
        }
        if !manual {
            if !current.packaged || matches!(current.phase.as_str(), "available" | "ready") {
                return current;
            }
            let last = self
                .persisted
                .lock()
                .map(|p| p.last_checked_at)
                .unwrap_or(0);
            if !is_throttle_elapsed(now_ms(), last, self.throttle_ms) {
                return current;
            }
            if stream_active {
                (self.on_log)("updater skipped silent check while streaming is active");
                return current;
            }
        }
        self.check_in_flight.store(true, Ordering::Release);
        let _in_flight_guard = InFlightGuard {
            flag: &self.check_in_flight,
        };

        let previous_phase = current.phase.clone();
        let previous_available = current.available.clone();
        if let Ok(mut s) = self.state.lock() {
            s.manual_check = manual;
            s.phase = "checking".to_owned();
            s.error = None;
            s.stream_active = false;
            s.os_unsupported_min_os.clear();
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
        }

        let platform_key = current.platform_key.clone().unwrap_or_default();
        let fetch_result = async {
            let client = build_http_client(Duration::from_millis(self.metadata_timeout_ms))?;
            let mut last_err = UpdaterError::new("network", "Could not fetch release metadata.");
            for url in &self.metadata_urls {
                match fetch_with_validated_redirects(
                    &client,
                    url,
                    UrlPurpose::Metadata,
                    MAX_REDIRECTS,
                    Some(Duration::from_millis(self.metadata_timeout_ms)),
                    None,
                    None,
                )
                .await
                {
                    Ok((resp, _)) => {
                        if !resp.status().is_success() {
                            last_err = UpdaterError::new(
                                "http_error",
                                format!("Metadata request failed with HTTP {}.", resp.status().as_u16()),
                            );
                            continue;
                        }
                        match read_bounded_bytes(resp, MAX_METADATA_BYTES).await {
                            Ok(bytes) => {
                                let json: Value = serde_json::from_slice(&bytes).map_err(|e| {
                                    UpdaterError::new("invalid_metadata", format!("Invalid JSON: {e}"))
                                })?;
                                return validate_platform_metadata(&json, &platform_key);
                            }
                            Err(e) => last_err = e,
                        }
                    }
                    Err(e) => {
                        (self.on_log)(&format!("updater metadata fetch failed ({url}): {}", e.message));
                        last_err = e;
                    }
                }
            }
            Err(last_err)
        }
        .await;

        let snap = match fetch_result {
            Ok(candidate) => {
                let checked_at = now_ms();
                let ignored = {
                    let mut p = self.persisted.lock().unwrap();
                    p.last_checked_at = checked_at;
                    self.save_persisted(&p);
                    p.ignored_version.clone()
                };
                let os_ver = current_os_version();
                let (offer, reason) = should_offer_update(
                    &current.current_version,
                    &candidate,
                    &os_ver,
                    &ignored,
                    manual,
                );
                let mut s = self.state.lock().unwrap();
                s.last_checked_at = checked_at;
                if offer {
                    let mut p = self.persisted.lock().unwrap();
                    if !ignored.is_empty()
                        && ignored != candidate.version
                        && compare_semver(&candidate.version, &ignored)
                            .is_ok_and(|o| o == std::cmp::Ordering::Greater)
                    {
                        p.ignored_version.clear();
                        s.ignored_version.clear();
                    }
                    s.progress = UpdateProgress {
                        bytes_received: 0,
                        total_bytes: candidate.size_bytes,
                        percent: 0,
                    };
                    if s.dismissed_version != candidate.version {
                        s.banner_dismissed = false;
                        s.dismissed_version.clear();
                    }
                    s.available = Some(candidate.clone());
                    s.downloaded_path.clear();
                    s.dmg_opened = false;
                    s.error = None;
                    s.phase = "available".to_owned();
                    s.stream_active = !manual && stream_active;
                    s.silent_discovery = !manual;
                    (self.on_log)(&format!(
                        "updater check result: available {} (manual={}, silent={})",
                        candidate.version, manual, s.silent_discovery
                    ));
                    p.available = Some(candidate);
                    p.silent_discovery = s.silent_discovery;
                    p.banner_dismissed = s.banner_dismissed;
                    p.dismissed_version = s.dismissed_version.clone();
                    self.save_persisted(&p);
                } else if reason == "os_unsupported" {
                    let mut p = self.persisted.lock().unwrap();
                    p.available = None;
                    p.silent_discovery = false;
                    p.banner_dismissed = false;
                    p.dismissed_version.clear();
                    self.save_persisted(&p);
                    s.os_unsupported_min_os = candidate.min_os.clone();
                    s.error = Some(UpdaterError::new(
                        "os_unsupported",
                        format!(
                            "Version {} requires OS {} or newer.",
                            candidate.version, candidate.min_os
                        ),
                    ));
                    (self.on_log)(&format!(
                        "updater check result: os_unsupported {} (min_os={})",
                        candidate.version, candidate.min_os
                    ));
                    s.available = Some(candidate);
                    s.phase = if manual { "error" } else { "idle" }.to_owned();
                    s.silent_discovery = false;
                } else {
                    if previous_phase != "ready" {
                        let mut p = self.persisted.lock().unwrap();
                        p.available = None;
                        p.silent_discovery = false;
                        p.banner_dismissed = false;
                        p.dismissed_version.clear();
                        self.save_persisted(&p);
                        s.available = None;
                        s.downloaded_path.clear();
                        s.dmg_opened = false;
                        s.progress = UpdateProgress::default();
                    }
                    s.silent_discovery = false;
                    s.phase = if manual || reason == "up_to_date" {
                        "up_to_date"
                    } else {
                        "idle"
                    }
                    .to_owned();
                    (self.on_log)(&format!(
                        "updater check result: {} (current={}, candidate={}, manual={})",
                        reason, s.current_version, candidate.version, manual
                    ));
                }
                s.clone()
            }
            Err(err) => {
                (self.on_log)(&format!("updater check failed ({}): {}", err.code, err.message));
                let mut s = self.state.lock().unwrap();
                if manual {
                    s.phase = "error".to_owned();
                    s.error = Some(err);
                    s.available = previous_available;
                } else {
                    s.phase = if matches!(previous_phase.as_str(), "ready" | "available") {
                        previous_phase
                    } else {
                        "idle".to_owned()
                    };
                    s.error = None;
                }
                s.clone()
            }
        };
        (self.on_change)(&snap);
        snap
    }

    async fn download_from_url(
        &self,
        client: &reqwest::Client,
        url: &str,
        candidate: &UpdateCandidate,
        part_path: &Path,
        cancel_rx: &mut watch::Receiver<bool>,
    ) -> Result<(), UpdaterError> {
        let stall_duration = Duration::from_millis(self.stall_timeout_ms.max(50));
        let (resp, _) = fetch_with_validated_redirects(
            client,
            url,
            UrlPurpose::Download,
            MAX_REDIRECTS,
            None,
            Some(stall_duration),
            Some(cancel_rx),
        )
        .await?;
        if !resp.status().is_success() {
            return Err(UpdaterError::new(
                "http_error",
                format!("Download failed with HTTP {}.", resp.status().as_u16()),
            ));
        }
        if let Some(declared) = resp.content_length() {
            if declared > 0 && declared != candidate.size_bytes {
                return Err(UpdaterError::new(
                    "size_mismatch",
                    format!(
                        "Expected {} bytes, server declared {} bytes.",
                        candidate.size_bytes, declared
                    ),
                ));
            }
        }
        tokio::fs::create_dir_all(&self.updates_dir)
            .await
            .map_err(|e| UpdaterError::new("io", format!("Failed to create updates dir: {e}")))?;
        let mut file = tokio::fs::File::create(part_path)
            .await
            .map_err(|e| UpdaterError::new("io", format!("Failed to create temp file: {e}")))?;

        let mut stream = resp.bytes_stream();
        let mut hasher = Sha256::new();
        let mut bytes_received = 0u64;
        let mut last_percent = 255u8;

        let stall_duration = Duration::from_millis(self.stall_timeout_ms.max(50));
        loop {
            let next_item = tokio::select! {
                _ = cancel_rx.changed() => {
                    drop(file);
                    let _ = tokio::fs::remove_file(part_path).await;
                    return Err(UpdaterError::new("canceled", "Download canceled by user."));
                }
                item = tokio::time::timeout(stall_duration, stream.next()) => {
                    match item {
                        Ok(chunk_opt) => chunk_opt,
                        Err(_) => {
                            drop(file);
                            let _ = tokio::fs::remove_file(part_path).await;
                            return Err(UpdaterError::new(
                                "timeout",
                                format!("Download stalled for {}ms.", self.stall_timeout_ms),
                            ));
                        }
                    }
                }
            };
            let Some(chunk_res) = next_item else {
                break;
            };
            let chunk = match chunk_res {
                Ok(c) => c,
                Err(e) => {
                    drop(file);
                    let _ = tokio::fs::remove_file(part_path).await;
                    return Err(UpdaterError::new("network", format!("Download error: {e}")));
                }
            };
            bytes_received = bytes_received.saturating_add(chunk.len() as u64);
            if bytes_received > candidate.size_bytes {
                drop(file);
                let _ = tokio::fs::remove_file(part_path).await;
                return Err(UpdaterError::new(
                    "size_mismatch",
                    format!(
                        "Downloaded data exceeded expected size of {} bytes.",
                        candidate.size_bytes
                    ),
                ));
            }
            hasher.update(&chunk);
            if let Err(e) = file.write_all(&chunk).await {
                drop(file);
                let _ = tokio::fs::remove_file(part_path).await;
                return Err(UpdaterError::new("io", format!("Write failed: {e}")));
            }
            let percent = ((bytes_received.saturating_mul(100)) / candidate.size_bytes).min(100) as u8;
            if percent != last_percent {
                last_percent = percent;
                if let Ok(mut s) = self.state.lock() {
                    s.progress = UpdateProgress {
                        bytes_received,
                        total_bytes: candidate.size_bytes,
                        percent,
                    };
                    let snap = s.clone();
                    drop(s);
                    (self.on_change)(&snap);
                }
            }
        }
        let _ = file.flush().await;
        drop(file);

        if bytes_received != candidate.size_bytes {
            let _ = tokio::fs::remove_file(part_path).await;
            return Err(UpdaterError::new(
                "size_mismatch",
                format!(
                    "Incomplete download: received {} of {} bytes.",
                    bytes_received, candidate.size_bytes
                ),
            ));
        }
        if let Ok(mut s) = self.state.lock() {
            s.phase = "verifying".to_owned();
            s.progress = UpdateProgress {
                bytes_received,
                total_bytes: candidate.size_bytes,
                percent: 100,
            };
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
        }

        let actual_digest = hasher.finalize();
        let expected_digest = hex::decode(&candidate.sha256)
            .map_err(|_| UpdaterError::new("invalid_metadata", "Invalid expected sha256."))?;
        if !constant_time_eq(&actual_digest, &expected_digest) {
            let _ = tokio::fs::remove_file(part_path).await;
            return Err(UpdaterError::new(
                "sha256_mismatch",
                format!(
                    "SHA-256 verification failed: expected {}, got {}.",
                    candidate.sha256,
                    hex::encode(actual_digest)
                ),
            ));
        }
        Ok(())
    }

    /// Starts downloading the available update (with fallback URL retry on stall/network error).
    pub async fn start_download(&self) -> UpdateState {
        let candidate = {
            let mut s = self.state.lock().unwrap();
            if !s.supported
                || matches!(
                    s.phase.as_str(),
                    "checking" | "downloading" | "verifying" | "ready" | "installing"
                )
            {
                return s.clone();
            }
            let Some(cand) = s.available.clone() else {
                return s.clone();
            };
            s.phase = "downloading".to_owned();
            s.error = None;
            s.downloaded_path.clear();
            s.dmg_opened = false;
            s.progress = UpdateProgress {
                bytes_received: 0,
                total_bytes: cand.size_bytes,
                percent: 0,
            };
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
            cand
        };

        let (cancel_tx, mut cancel_rx) = watch::channel(false);
        *self.cancel_tx.lock().await = Some(cancel_tx);

        let part_path = self.updates_dir.join(format!("{}.part", candidate.filename));
        let final_path = self.updates_dir.join(&candidate.filename);
        let mut urls = vec![candidate.url.clone()];
        if !candidate.fallback_url.is_empty() && candidate.fallback_url != candidate.url {
            urls.push(candidate.fallback_url.clone());
        }

        let result = async {
            let client = build_http_client(Duration::from_millis(DOWNLOAD_CONNECT_TIMEOUT_MS))?;
            let mut last_err = UpdaterError::new("network", "Download failed.");
            for (idx, url) in urls.iter().enumerate() {
                match self
                    .download_from_url(&client, url, &candidate, &part_path, &mut cancel_rx)
                    .await
                {
                    Ok(()) => {
                        tokio::fs::rename(&part_path, &final_path)
                            .await
                            .map_err(|e| {
                                UpdaterError::new("io", format!("Failed to finalize file: {e}"))
                            })?;
                        return Ok(());
                    }
                    Err(e) => {
                        let fatal = matches!(
                            e.code.as_str(),
                            "canceled" | "sha256_mismatch" | "size_mismatch" | "url_blocked"
                        );
                        last_err = e;
                        if fatal || idx + 1 >= urls.len() {
                            return Err(last_err);
                        }
                        (self.on_log)(&format!(
                            "updater primary download failed ({}), retrying fallback URL",
                            last_err.code
                        ));
                        if let Ok(mut s) = self.state.lock() {
                            s.phase = "downloading".to_owned();
                            s.progress = UpdateProgress {
                                bytes_received: 0,
                                total_bytes: candidate.size_bytes,
                                percent: 0,
                            };
                            let snap = s.clone();
                            drop(s);
                            (self.on_change)(&snap);
                        }
                    }
                }
            }
            Err(last_err)
        }
        .await;

        *self.cancel_tx.lock().await = None;

        let snap = {
            let mut s = self.state.lock().unwrap();
            match result {
                Ok(()) => {
                    s.downloaded_path = final_path.display().to_string();
                    s.phase = "ready".to_owned();
                    s.error = None;
                    s.dmg_opened = false;
                    (self.on_log)(&format!(
                        "updater download complete: {} ({} bytes)",
                        candidate.filename, candidate.size_bytes
                    ));
                }
                Err(e) if e.code == "canceled" => {
                    let _ = fs::remove_file(&part_path);
                    s.phase = "available".to_owned();
                    s.error = None;
                    s.progress = UpdateProgress {
                        bytes_received: 0,
                        total_bytes: candidate.size_bytes,
                        percent: 0,
                    };
                }
                Err(e) => {
                    let _ = fs::remove_file(&part_path);
                    s.phase = "error".to_owned();
                    s.downloaded_path.clear();
                    s.error = Some(e);
                }
            }
            s.clone()
        };
        (self.on_change)(&snap);
        snap
    }

    pub async fn cancel_download(&self) -> UpdateState {
        if let Some(tx) = self.cancel_tx.lock().await.as_ref() {
            let _ = tx.send(true);
        }
        self.get_state()
    }

    pub fn ignore_version(&self, version: Option<&str>) -> UpdateState {
        let target = version
            .map(str::trim)
            .filter(|s| !s.is_empty())
            .map(str::to_owned)
            .or_else(|| self.get_state().available.map(|c| c.version));
        let Some(ver) = target.and_then(|v| parse_semver(&v).map(|p| p.raw)) else {
            return self.get_state();
        };
        {
            let mut p = self.persisted.lock().unwrap();
            p.ignored_version = ver.clone();
            if p.available.as_ref().is_some_and(|c| c.version == ver) {
                p.available = None;
                p.silent_discovery = false;
                p.banner_dismissed = true;
                p.dismissed_version = ver.clone();
            }
            self.save_persisted(&p);
        }
        let snap = {
            let mut s = self.state.lock().unwrap();
            s.ignored_version = ver.clone();
            s.banner_dismissed = true;
            s.dismissed_version = ver.clone();
            s.silent_discovery = false;
            if s.phase == "available"
                || (s.phase == "error" && s.available.as_ref().is_some_and(|c| c.version == ver))
            {
                s.phase = "idle".to_owned();
                s.available = None;
                s.error = None;
                s.progress = UpdateProgress::default();
            }
            s.clone()
        };
        (self.on_change)(&snap);
        snap
    }

    pub fn dismiss_banner(&self) -> UpdateState {
        let snap = {
            let mut s = self.state.lock().unwrap();
            s.banner_dismissed = true;
            if let Some(ref c) = s.available {
                s.dismissed_version = c.version.clone();
            }
            {
                let mut p = self.persisted.lock().unwrap();
                p.banner_dismissed = true;
                p.dismissed_version = s.dismissed_version.clone();
                self.save_persisted(&p);
            }
            s.clone()
        };
        (self.on_change)(&snap);
        snap
    }

    /// Updates and broadcasts the `stream_active` flag (used when blocking quit-for-install).
    pub fn set_stream_active(&self, active: bool) -> UpdateState {
        let snap = {
            let mut s = self.state.lock().unwrap();
            s.stream_active = active;
            s.clone()
        };
        (self.on_change)(&snap);
        snap
    }

    /// Marks the installer ready for launch (active-stream guard + packaged check).
    pub fn prepare_install(&self, stream_active: bool) -> Result<(PathBuf, UpdateState), UpdateState> {
        let mut s = self.state.lock().unwrap();
        if !s.supported || s.phase != "ready" || s.downloaded_path.is_empty() {
            return Err(s.clone());
        }
        if !s.packaged {
            s.error = Some(UpdaterError::new(
                "dev_mode",
                "Installer launch is disabled in unpackaged dev builds.",
            ));
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
            return Err(snap);
        }
        if stream_active {
            s.stream_active = true;
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
            return Err(snap);
        }
        let path = PathBuf::from(&s.downloaded_path);
        if !path.is_file() {
            s.phase = "error".to_owned();
            s.downloaded_path.clear();
            s.error = Some(UpdaterError::new(
                "install_failed",
                "Verified installer file is missing. Please download again.",
            ));
            let snap = s.clone();
            drop(s);
            (self.on_change)(&snap);
            return Err(snap);
        }
        s.stream_active = false;
        s.error = None;
        Ok((path, s.clone()))
    }

    pub fn mark_dmg_opened(&self) -> UpdateState {
        let snap = {
            let mut s = self.state.lock().unwrap();
            s.dmg_opened = true;
            s.error = None;
            (self.on_log)(&format!("updater opened installer DMG: {}", s.downloaded_path));
            s.clone()
        };
        (self.on_change)(&snap);
        snap
    }

    pub fn mark_installing(&self) -> UpdateState {
        let snap = {
            let mut s = self.state.lock().unwrap();
            s.phase = "installing".to_owned();
            s.error = None;
            (self.on_log)(&format!("updater launched installer: {}", s.downloaded_path));
            s.clone()
        };
        (self.on_change)(&snap);
        snap
    }

    pub fn open_download_page(&self) -> Result<bool, String> {
        #[cfg(target_os = "macos")]
        {
            return std::process::Command::new("/usr/bin/open")
                .arg(OFFICIAL_DOWNLOAD_PAGE)
                .status()
                .map(|st| st.success())
                .map_err(|e| e.to_string());
        }
        #[cfg(target_os = "windows")]
        {
            let mut cmd = std::process::Command::new("cmd");
            crate::platform_windows::hide_std_window(&mut cmd);
            return cmd
                .args(["/C", "start", "", OFFICIAL_DOWNLOAD_PAGE])
                .status()
                .map(|st| st.success())
                .map_err(|e| e.to_string());
        }
        #[cfg(target_os = "linux")]
        {
            return crate::platform_linux::open_external_url(OFFICIAL_DOWNLOAD_PAGE).map(|()| true);
        }
        #[cfg(not(any(target_os = "macos", target_os = "windows", target_os = "linux")))]
        {
            Ok(false)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    use tokio::io::{AsyncReadExt, AsyncWriteExt};
    use tokio::net::TcpListener;

    #[test]
    fn validates_semver_channels_and_os_versions() {
        assert_eq!(compare_semver("0.0.5-rc.10", "0.0.5-rc.9").unwrap(), std::cmp::Ordering::Greater);
        assert_eq!(compare_semver("0.0.5", "0.0.5-rc.99").unwrap(), std::cmp::Ordering::Greater);
        assert_eq!(compare_semver("v0.1.0+build.1", "0.1.0").unwrap(), std::cmp::Ordering::Equal);
        assert_eq!(channel_for_version("0.0.5-rc.9"), "prerelease");
        assert_eq!(channel_for_version("0.0.5"), "stable");
        assert_eq!(compare_os_versions("15.2", "15.0"), Some(std::cmp::Ordering::Greater));
        assert_eq!(compare_os_versions("10.0.19041", "10.0.22621"), Some(std::cmp::Ordering::Less));
    }

    #[test]
    fn enforces_strict_https_allowlist_and_blocks_encoded_traversal() {
        assert!(validate_allowed_url("https://sidelantern.com/releases.json", UrlPurpose::Metadata).is_ok());
        assert!(validate_allowed_url("https://dl.sidelantern.com/releases.json", UrlPurpose::Metadata).is_ok());
        assert!(validate_allowed_url("https://sidelantern.com/releases.json?x=1", UrlPurpose::Metadata).is_err());
        assert!(validate_allowed_url("https://evil.com/releases.json", UrlPurpose::Metadata).is_err());

        assert!(validate_allowed_url("https://dl.sidelantern.com/v0.0.5-rc.9/SideLantern.dmg", UrlPurpose::Download).is_ok());
        assert!(validate_allowed_url("https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5/app.exe", UrlPurpose::Download).is_ok());
        assert!(validate_allowed_url("https://objects.githubusercontent.com/bucket/file", UrlPurpose::Download).is_ok());

        // Security rejections
        assert!(validate_allowed_url("http://dl.sidelantern.com/v0.0.5/a.dmg", UrlPurpose::Download).is_err());
        assert!(validate_allowed_url("https://user:pass@dl.sidelantern.com/v0.0.5/a.dmg", UrlPurpose::Download).is_err());
        assert!(validate_allowed_url("https://dl.sidelantern.com:8443/v0.0.5/a.dmg", UrlPurpose::Download).is_err());
        assert!(validate_allowed_url("https://dl.sidelantern.com/v0.0.5/a.dmg#frag", UrlPurpose::Download).is_err());
        assert!(validate_allowed_url("https://dl.sidelantern.com/v0.0.5/%2e%2e/a.dmg", UrlPurpose::Download).is_err());
        assert!(validate_allowed_url("https://dl.sidelantern.com/v0.0.5/foo%2fbar.dmg", UrlPurpose::Download).is_err());
        assert!(validate_allowed_url("https://dl.sidelantern.com/v0.0.5/%252e%252e/a.dmg", UrlPurpose::Download).is_err());
        assert!(validate_allowed_url("https://dl.sidelantern.com/v0.0.5/../secret", UrlPurpose::Download).is_err());
    }

    #[test]
    fn validates_metadata_channel_gating_and_cleanup() {
        let sha = "a".repeat(64);
        let payload = json!({
            "schemaVersion": 1,
            "platforms": {
                "macos-arm64": {
                    "version": "0.0.6-rc.1",
                    "channel": "prerelease",
                    "tag": "v0.0.6-rc.1",
                    "publishedAt": "2026-12-25T00:00:00Z",
                    "filename": "SideLantern-0.0.6-rc.1-arm64.dmg",
                    "url": "https://dl.sidelantern.com/v0.0.6-rc.1/SideLantern-0.0.6-rc.1-arm64.dmg",
                    "fallbackUrl": "https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.6-rc.1/SideLantern-0.0.6-rc.1-arm64.dmg",
                    "sha256": sha,
                    "sizeBytes": 1024,
                    "minOs": "15.0",
                    "notes": { "zh": ["修复问题"], "en": ["Fixes"] }
                }
            }
        });
        let cand = validate_platform_metadata(&payload, "macos-arm64").unwrap();
        assert_eq!(should_offer_update("0.0.5", &cand, "15.1", "", false), (false, "channel_mismatch"));
        assert_eq!(should_offer_update("0.0.5-rc.9", &cand, "15.1", "", false), (true, "update_available"));
        assert_eq!(should_offer_update("0.0.5-rc.9", &cand, "14.0", "", false), (false, "os_unsupported"));
        assert_eq!(should_offer_update("0.0.5-rc.9", &cand, "15.1", "0.0.6-rc.1", false), (false, "ignored"));
        assert_eq!(should_offer_update("0.0.5-rc.9", &cand, "15.1", "0.0.6-rc.1", true), (true, "update_available"));

        let dir = std::env::temp_dir().join(format!("sl-upd-clean-{}", now_ms()));
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("foo.dmg.part"), b"partial").unwrap();
        fs::write(dir.join("SideLantern-0.0.5-arm64.dmg"), b"old").unwrap();
        fs::write(dir.join("SideLantern-0.0.9-arm64.dmg"), b"new").unwrap();
        let removed = cleanup_updates_directory(&dir, "0.0.5", now_ms(), STALE_FILE_MAX_AGE_MS);
        assert!(removed.contains(&"foo.dmg.part".to_owned()));
        assert!(removed.contains(&"SideLantern-0.0.5-arm64.dmg".to_owned()));
        assert!(dir.join("SideLantern-0.0.9-arm64.dmg").exists());
        let _ = fs::remove_dir_all(&dir);
    }

    #[tokio::test]
    async fn read_bounded_bytes_enforces_256k_limit() {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = listener.local_addr().unwrap();
        tokio::spawn(async move {
            if let Ok((mut sock, _)) = listener.accept().await {
                let mut buf = [0u8; 512];
                let _ = sock.read(&mut buf).await;
                let body = vec![b'x'; 2048];
                let head = format!(
                    "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                    body.len()
                );
                let _ = sock.write_all(head.as_bytes()).await;
                let _ = sock.write_all(&body).await;
            }
        });
        let client = build_http_client(Duration::from_millis(DOWNLOAD_CONNECT_TIMEOUT_MS)).unwrap();
        let resp = client.get(format!("http://{addr}/releases.json")).send().await.unwrap();
        let err = read_bounded_bytes(resp, 1024).await.unwrap_err();
        assert_eq!(err.code, "metadata_too_large");
    }

    #[tokio::test]
    async fn blocks_redirects_and_guards_active_streams_on_install() {
        let client = build_http_client(Duration::from_millis(DOWNLOAD_CONNECT_TIMEOUT_MS)).unwrap();
        // Non-HTTPS or disallowed redirect target rejected before sending request.
        let err = fetch_with_validated_redirects(
            &client,
            "https://evil.example/SideLantern.dmg",
            UrlPurpose::Download,
            MAX_REDIRECTS,
            None,
            Some(Duration::from_secs(2)),
            None,
        )
        .await
        .unwrap_err();
        assert_eq!(err.code, "url_blocked");

        // prepare_install refuses when stream is active or app is unpackaged.
        let dir = std::env::temp_dir().join(format!("sl-upd-guard-{}", now_ms()));
        fs::create_dir_all(&dir).unwrap();
        let dmg = dir.join("SideLantern-0.0.9-arm64.dmg");
        fs::write(&dmg, b"fake").unwrap();

        let mgr = UpdateManager::new(&dir, true, Arc::new(|_| {}), Arc::new(|_| {}));
        {
            let mut s = mgr.state.lock().unwrap();
            s.supported = true;
            s.phase = "ready".to_owned();
            s.downloaded_path = dmg.display().to_string();
        }
        let blocked = mgr.prepare_install(true).unwrap_err();
        assert!(blocked.stream_active);
        let ok_path = mgr.prepare_install(false).unwrap().0;
        assert_eq!(ok_path, dmg);

        let dev_mgr = UpdateManager::new(&dir, false, Arc::new(|_| {}), Arc::new(|_| {}));
        {
            let mut s = dev_mgr.state.lock().unwrap();
            s.supported = true;
            s.phase = "ready".to_owned();
            s.downloaded_path = dmg.display().to_string();
        }
        let dev_err = dev_mgr.prepare_install(false).unwrap_err();
        assert_eq!(dev_err.error.unwrap().code, "dev_mode");
        let _ = fs::remove_dir_all(&dir);
    }

    #[tokio::test]
    async fn download_header_wait_cancels_and_does_not_apply_total_timeout() {
        // Test 1: cancel_rx cancels an in-flight header wait immediately without waiting for stall timeout.
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = listener.local_addr().unwrap();
        tokio::spawn(async move {
            if let Ok((sock, _)) = listener.accept().await {
                tokio::time::sleep(Duration::from_secs(5)).await;
                drop(sock);
            }
        });
        let client = build_http_client(Duration::from_secs(5)).unwrap();
        let (cancel_tx, mut cancel_rx) = watch::channel(false);
        tokio::spawn(async move {
            tokio::time::sleep(Duration::from_millis(80)).await;
            let _ = cancel_tx.send(true);
        });
        let req = client.get(format!("http://{addr}/slow-headers"));
        let start = std::time::Instant::now();
        let canceled = tokio::select! {
            _ = cancel_rx.changed() => true,
            _ = tokio::time::timeout(Duration::from_secs(5), req.send()) => false,
        };
        assert!(canceled, "header wait must abort promptly on user cancel");
        assert!(start.elapsed() < Duration::from_secs(2));

        // Test 2: streaming body succeeds even when total duration exceeds per-chunk stall timeout.
        let body_listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let body_addr = body_listener.local_addr().unwrap();
        let payload = b"chunk1chunk2chunk3".to_vec();
        let payload_len = payload.len();
        tokio::spawn(async move {
            if let Ok((mut sock, _)) = body_listener.accept().await {
                let mut buf = [0u8; 512];
                let _ = sock.read(&mut buf).await;
                let head = format!(
                    "HTTP/1.1 200 OK\r\nContent-Length: {payload_len}\r\nConnection: close\r\n\r\n"
                );
                let _ = sock.write_all(head.as_bytes()).await;
                let _ = sock.flush().await;
                for part in payload.chunks(6) {
                    let _ = sock.write_all(part).await;
                    let _ = sock.flush().await;
                    tokio::time::sleep(Duration::from_millis(60)).await;
                }
            }
        });
        let resp = client
            .get(format!("http://{body_addr}/installer.dmg"))
            .send()
            .await
            .unwrap();
        let mut stream = resp.bytes_stream();
        let mut collected = Vec::new();
        while let Ok(Some(Ok(chunk))) =
            tokio::time::timeout(Duration::from_millis(120), stream.next()).await
        {
            collected.extend_from_slice(&chunk);
        }
        assert_eq!(collected, b"chunk1chunk2chunk3");
    }

    #[test]
    fn persists_ignored_version_and_throttle_timestamp() {
        let dir = std::env::temp_dir().join(format!("sl-upd-state-{}", now_ms()));
        fs::create_dir_all(&dir).unwrap();
        let mgr = UpdateManager::new(&dir, true, Arc::new(|_| {}), Arc::new(|_| {}));
        mgr.ignore_version(Some("0.0.9-rc.1"));
        assert_eq!(mgr.get_state().ignored_version, "0.0.9-rc.1");

        let reloaded = UpdateManager::new(&dir, true, Arc::new(|_| {}), Arc::new(|_| {}));
        assert_eq!(reloaded.get_state().ignored_version, "0.0.9-rc.1");
        let _ = fs::remove_dir_all(&dir);
    }

    #[cfg(not(target_os = "linux"))]
    #[tokio::test]
    async fn resume_trigger_runs_when_expired_and_skips_when_guarded() {
        let dir = std::env::temp_dir().join(format!("sl-upd-resume-{}", now_ms()));
        fs::create_dir_all(&dir).unwrap();
        let phases = Arc::new(StdMutex::new(Vec::<String>::new()));
        let phases_cb = Arc::clone(&phases);
        let logs = Arc::new(StdMutex::new(Vec::<String>::new()));
        let logs_cb = Arc::clone(&logs);

        let mut mgr = UpdateManager::new(
            &dir,
            true,
            Arc::new(move |st| {
                phases_cb.lock().unwrap().push(st.phase.clone());
            }),
            Arc::new(move |line| {
                logs_cb.lock().unwrap().push(line.to_owned());
            }),
        );
        // Point metadata_urls at an unallowlisted host so check_for_updates transitions
        // to "checking" and fails fast offline without touching external servers.
        mgr.metadata_urls = vec!["https://invalid.example/releases.json".to_owned()];

        // 1. Fresh install / > 24h elapsed: resume trigger fires once and enforces cooldown.
        mgr.persisted.lock().unwrap().last_checked_at =
            now_ms().saturating_sub(CHECK_THROTTLE_MS + 5_000);
        assert!(mgr.try_begin_resume_check());
        assert!(
            !mgr.try_begin_resume_check(),
            "cooldown should suppress rapid alt-tabbing"
        );
        let st = mgr.check_for_updates(false, false).await;
        assert_eq!(st.phase, "idle");
        assert!(
            phases.lock().unwrap().iter().any(|p| p == "checking"),
            "silent check should run when > 24h elapsed and not streaming"
        );

        // 2. < 24h elapsed: clean no-op with zero state transitions.
        phases.lock().unwrap().clear();
        mgr.last_resume_attempt_ms.store(0, Ordering::Release);
        mgr.persisted.lock().unwrap().last_checked_at = now_ms().saturating_sub(1_000);
        assert!(!mgr.try_begin_resume_check());
        let st = mgr.check_for_updates(false, false).await;
        assert_eq!(st.phase, "idle");
        assert!(phases.lock().unwrap().is_empty());

        // 3. Streaming active: clean no-op even when > 24h elapsed.
        phases.lock().unwrap().clear();
        logs.lock().unwrap().clear();
        mgr.last_resume_attempt_ms.store(0, Ordering::Release);
        mgr.persisted.lock().unwrap().last_checked_at =
            now_ms().saturating_sub(CHECK_THROTTLE_MS + 5_000);
        let st = mgr.check_for_updates(false, true).await;
        assert_eq!(st.phase, "idle");
        assert!(phases.lock().unwrap().is_empty());
        assert!(logs
            .lock()
            .unwrap()
            .iter()
            .any(|l| l.contains("skipped silent check while streaming")));

        // 4. Check already in flight: try_begin_resume_check and check_for_updates(false) no-op.
        phases.lock().unwrap().clear();
        mgr.last_resume_attempt_ms.store(0, Ordering::Release);
        let held = mgr.check_lock.lock().await;
        assert_eq!(mgr.check_for_updates(false, false).await.phase, "idle");
        assert!(phases.lock().unwrap().is_empty());
        drop(held);
        mgr.check_in_flight.store(true, Ordering::Release);
        assert!(!mgr.try_begin_resume_check());
        mgr.check_in_flight.store(false, Ordering::Release);

        // 5. Already available update: skipped cleanly and banner never wiped on error.
        let platform_key = resolve_platform_key().unwrap_or("macos-arm64");
        let ext = if platform_key == "windows-x64" { "exe" } else { "dmg" };
        let cand = UpdateCandidate {
            version: "99.0.0".to_owned(),
            channel: "stable".to_owned(),
            tag: "v99.0.0".to_owned(),
            published_at: "2026-12-26T00:00:00Z".to_owned(),
            filename: format!("SideLantern-99.0.0.{ext}"),
            url: format!("https://dl.sidelantern.com/v99.0.0/SideLantern-99.0.0.{ext}"),
            fallback_url: String::new(),
            sha256: "b".repeat(64),
            size_bytes: 4096,
            min_os: "15.0".to_owned(),
            notes: ReleaseNotes::default(),
        };
        {
            let mut s = mgr.state.lock().unwrap();
            s.phase = "available".to_owned();
            s.available = Some(cand.clone());
            s.silent_discovery = true;
        }
        phases.lock().unwrap().clear();
        assert!(!mgr.try_begin_resume_check());
        let st = mgr.check_for_updates(false, false).await;
        assert_eq!(st.phase, "available");
        assert!(st.silent_discovery);
        assert_eq!(st.available, Some(cand));
        assert!(phases.lock().unwrap().is_empty());

        // 6. Unpackaged mode: silent resume check never runs.
        let dev_mgr = UpdateManager::new(&dir, false, Arc::new(|_| {}), Arc::new(|_| {}));
        assert!(!dev_mgr.try_begin_resume_check());

        let _ = fs::remove_dir_all(&dir);
    }

    #[cfg(not(target_os = "linux"))]
    #[test]
    fn periodic_check_and_banner_persistence_behave_cleanly() {
        let dir = std::env::temp_dir().join(format!("sl-upd-persist-{}", now_ms()));
        fs::create_dir_all(&dir).unwrap();
        let platform_key = resolve_platform_key().unwrap_or("macos-arm64");
        let ext = if platform_key == "windows-x64" { "exe" } else { "dmg" };
        let cand = UpdateCandidate {
            version: "99.1.0".to_owned(),
            channel: "stable".to_owned(),
            tag: "v99.1.0".to_owned(),
            published_at: "2026-12-26T00:00:00Z".to_owned(),
            filename: format!("SideLantern-99.1.0.{ext}"),
            url: format!("https://dl.sidelantern.com/v99.1.0/SideLantern-99.1.0.{ext}"),
            fallback_url: String::new(),
            sha256: "c".repeat(64),
            size_bytes: 8192,
            min_os: "15.0".to_owned(),
            notes: ReleaseNotes::default(),
        };

        let mgr = UpdateManager::new(&dir, true, Arc::new(|_| {}), Arc::new(|_| {}));
        assert!(mgr.try_begin_periodic_check());
        assert!(!mgr.try_begin_periodic_check());
        assert!(is_throttle_elapsed(1_000, 5_000, CHECK_THROTTLE_MS));
        assert!(!is_throttle_elapsed(5_000, 4_000, CHECK_THROTTLE_MS));

        // Persist discovered update + banner state across reloads.
        {
            let mut p = mgr.persisted.lock().unwrap();
            p.last_checked_at = now_ms();
            p.available = Some(cand.clone());
            p.silent_discovery = true;
            mgr.save_persisted(&p);
        }
        let reloaded = UpdateManager::new(&dir, true, Arc::new(|_| {}), Arc::new(|_| {}));
        let st = reloaded.get_state();
        assert_eq!(st.phase, "available");
        assert!(st.silent_discovery);
        assert!(!st.banner_dismissed);
        assert_eq!(st.available, Some(cand));

        // Dismiss banner persists across reload.
        reloaded.dismiss_banner();
        let reloaded_dismissed =
            UpdateManager::new(&dir, true, Arc::new(|_| {}), Arc::new(|_| {}));
        assert!(reloaded_dismissed.get_state().banner_dismissed);
        assert_eq!(reloaded_dismissed.get_state().dismissed_version, "99.1.0");

        // Ignoring the candidate clears the persisted available banner.
        reloaded_dismissed.ignore_version(Some("99.1.0"));
        let reloaded_ignored =
            UpdateManager::new(&dir, true, Arc::new(|_| {}), Arc::new(|_| {}));
        assert_eq!(reloaded_ignored.get_state().phase, "idle");
        assert!(reloaded_ignored.get_state().available.is_none());

        // Action wrapper JSON shape matches desktop/renderer/app.js expectations.
        let action = UpdateActionResult {
            ok: true,
            action: Some("mounted_dmg".to_owned()),
            reason: None,
            state: reloaded_ignored.get_state(),
        };
        let encoded = serde_json::to_value(&action).unwrap();
        assert_eq!(encoded.get("ok").and_then(Value::as_bool), Some(true));
        assert_eq!(
            encoded.get("action").and_then(Value::as_str),
            Some("mounted_dmg")
        );
        assert!(encoded.get("state").is_some());

        let _ = fs::remove_dir_all(&dir);
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn linux_skips_periodic_and_resume_checks_without_platform_key() {
        let dir = std::env::temp_dir().join(format!("sl-upd-linux-{}", now_ms()));
        fs::create_dir_all(&dir).unwrap();
        let mgr = UpdateManager::new(&dir, true, Arc::new(|_| {}), Arc::new(|_| {}));
        assert!(resolve_platform_key().is_none());
        assert!(!mgr.try_begin_periodic_check());
        assert!(!mgr.try_begin_resume_check());
        let _ = fs::remove_dir_all(&dir);
    }
}
