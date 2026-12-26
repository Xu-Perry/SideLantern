//! Authenticated, certificate-pinned local HTTPS client for the Sunshine management API.
//!
//! Mirrors `desktop/lib/sunshine-api.cjs`. Enforces exact DER byte equality
//! against the instance's `cacert.pem` over loopback (`127.0.0.1`).

use base64::engine::general_purpose::STANDARD as BASE64;
use base64::Engine;
use rustls::client::danger::{HandshakeSignatureValid, ServerCertVerified, ServerCertVerifier};
use rustls::pki_types::pem::PemObject;
use rustls::pki_types::{CertificateDer, ServerName, UnixTime};
use rustls::{ClientConfig, DigitallySignedStruct, SignatureScheme};
use serde_json::{json, Map, Value};
use sha2::{Digest, Sha256};
use std::collections::HashSet;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::Duration;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::TcpStream;
use tokio::sync::Mutex;
use tokio_rustls::TlsConnector;

const LOOPBACK: &str = "127.0.0.1";
const READ_TIMEOUT: Duration = Duration::from_secs(5);
const PAIR_TIMEOUT: Duration = Duration::from_secs(30);
const MAX_RESPONSE_BYTES: usize = 4 * 1024 * 1024;
const MAX_BITRATE_KBPS: f64 = 2_147_483_647.0;

const ENCODERS: &[&str] = &[
    "auto",
    "videotoolbox",
    "nvenc",
    "quicksync",
    "amdvce",
    "software",
];
const QUALITY_PRESETS: &[&str] = &["auto", "low_latency", "balanced", "high_quality"];
const NVENC_PRESET_OVERRIDE_KEYS: &[&str] = &[
    "nvenc_preset",
    "nvenc_twopass",
    "nvenc_spatial_aq",
    "nvenc_vbv_increase",
];
const FORMAT_MODES: &[&str] = &["auto", "disabled"];
const BOOLEAN_DISABLED: &[&str] = &["off", "false", "disabled", "no", "0"];
const PERMISSION_IDS: &[&str] = &[
    "screen_recording",
    "input",
    "microphone",
    "system_audio",
    "local_network",
    "notifications",
];
const CONFIG_METADATA: &[&str] = &["status", "version", "platform"];

/// Error returned by [`SunshineClient`] operations.
#[derive(Debug, Clone)]
pub struct SunshineApiError {
    pub status_code: Option<u16>,
    pub message: String,
}

impl SunshineApiError {
    fn status(code: u16) -> Self {
        Self {
            status_code: Some(code),
            message: format!("Sunshine 管理请求失败（HTTP {code}）。"),
        }
    }

    fn message(msg: impl Into<String>) -> Self {
        Self {
            status_code: None,
            message: msg.into(),
        }
    }

    fn is_not_found(&self) -> bool {
        self.status_code == Some(404)
    }
}

impl std::fmt::Display for SunshineApiError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.message)
    }
}

#[derive(Debug)]
struct PinnedCertVerifier {
    expected_der: Vec<u8>,
    provider: Arc<rustls::crypto::CryptoProvider>,
}

impl ServerCertVerifier for PinnedCertVerifier {
    fn verify_server_cert(
        &self,
        end_entity: &CertificateDer<'_>,
        _intermediates: &[CertificateDer<'_>],
        _server_name: &ServerName<'_>,
        _ocsp_response: &[u8],
        _now: UnixTime,
    ) -> Result<ServerCertVerified, rustls::Error> {
        if end_entity.as_ref() != self.expected_der.as_slice() {
            return Err(rustls::Error::InvalidCertificate(
                rustls::CertificateError::UnknownIssuer,
            ));
        }
        Ok(ServerCertVerified::assertion())
    }

    fn verify_tls12_signature(
        &self,
        message: &[u8],
        cert: &CertificateDer<'_>,
        dss: &DigitallySignedStruct,
    ) -> Result<HandshakeSignatureValid, rustls::Error> {
        rustls::crypto::verify_tls12_signature(
            message,
            cert,
            dss,
            &self.provider.signature_verification_algorithms,
        )
    }

    fn verify_tls13_signature(
        &self,
        message: &[u8],
        cert: &CertificateDer<'_>,
        dss: &DigitallySignedStruct,
    ) -> Result<HandshakeSignatureValid, rustls::Error> {
        rustls::crypto::verify_tls13_signature(
            message,
            cert,
            dss,
            &self.provider.signature_verification_algorithms,
        )
    }

    fn supported_verify_schemes(&self) -> Vec<SignatureScheme> {
        self.provider
            .signature_verification_algorithms
            .supported_schemes()
    }
}

fn is_hex_len(value: &str, len: usize) -> bool {
    value.len() == len && value.chars().all(|c| c.is_ascii_hexdigit())
}

fn is_uuid(value: &str) -> bool {
    let parts: Vec<&str> = value.split('-').collect();
    parts.len() == 5
        && is_hex_len(parts[0], 8)
        && is_hex_len(parts[1], 4)
        && is_hex_len(parts[2], 4)
        && is_hex_len(parts[3], 4)
        && is_hex_len(parts[4], 12)
}

fn is_display_id(value: &str) -> bool {
    let lower = value.to_ascii_lowercase();
    if lower == "macos-virtual-sidelantern" {
        return true;
    }
    if let Some(inner) = lower.strip_prefix('{').and_then(|s| s.strip_suffix('}')) {
        return is_uuid(inner);
    }
    for prefix in ["macos-edid-", "macos-iokit-", "macos-cg-"] {
        if let Some(rest) = lower.strip_prefix(prefix) {
            return is_hex_len(rest, 16);
        }
    }
    false
}

fn is_disabled_value(value: Option<&Value>) -> bool {
    let Some(val) = value else {
        return false;
    };
    let lower = match val {
        Value::String(s) => s.to_ascii_lowercase(),
        Value::Bool(b) => b.to_string(),
        Value::Number(n) => n.to_string(),
        _ => return false,
    };
    BOOLEAN_DISABLED.contains(&lower.as_str())
}

/// Normalizes Sunshine `/api/config` into renderer host settings.
pub fn read_settings(config: &Value) -> Value {
    let obj = config.as_object();
    let bitrate = obj
        .and_then(|m| m.get("max_bitrate"))
        .and_then(|v| v.as_f64().or_else(|| v.as_str().and_then(|s| s.parse().ok())))
        .unwrap_or(0.0);
    let max_bitrate_mbps = if bitrate.is_finite()
        && bitrate.fract() == 0.0
        && (0.0..=MAX_BITRATE_KBPS).contains(&bitrate)
    {
        bitrate / 1000.0
    } else {
        0.0
    };
    let encoder = obj
        .and_then(|m| m.get("encoder"))
        .and_then(Value::as_str)
        .filter(|e| ENCODERS.contains(e))
        .unwrap_or("auto");
    let preset = obj
        .and_then(|m| m.get("encoding_quality_preset"))
        .and_then(Value::as_str)
        .map(|s| s.trim().to_ascii_lowercase())
        .filter(|p| QUALITY_PRESETS.contains(&p.as_str()))
        .unwrap_or_else(|| "auto".to_owned());
    let hevc = if obj.and_then(|m| m.get("hevc_mode")).and_then(|v| v.as_u64().or_else(|| v.as_str().and_then(|s| s.parse().ok()))) == Some(1) {
        "disabled"
    } else {
        "auto"
    };
    let av1 = if obj.and_then(|m| m.get("av1_mode")).and_then(|v| v.as_u64().or_else(|| v.as_str().and_then(|s| s.parse().ok()))) == Some(1) {
        "disabled"
    } else {
        "auto"
    };

    json!({
        "encoder": encoder,
        "encodingQualityPreset": preset,
        "maxBitrateMbps": max_bitrate_mbps,
        "hevc": hevc,
        "av1": av1,
        "audio": !is_disabled_value(obj.and_then(|m| m.get("stream_audio"))),
        "adaptiveStreaming": !is_disabled_value(obj.and_then(|m| m.get("adaptive_streaming"))),
        "clipboardSync": !is_disabled_value(obj.and_then(|m| m.get("clipboard_sync"))),
        "micForwarding": !is_disabled_value(obj.and_then(|m| m.get("mic_forwarding"))),
    })
}

/// Merges validated renderer host settings onto an existing Sunshine `/api/config` payload.
pub fn merge_settings(config: &Value, settings: &Value) -> Result<Value, String> {
    let config_map = config
        .as_object()
        .ok_or_else(|| "无法读取 Sunshine 串流设置。".to_owned())?;
    let s = settings
        .as_object()
        .ok_or_else(|| "串流设置无效。".to_owned())?;
    let encoder = s.get("encoder").and_then(Value::as_str).unwrap_or("");
    let preset = s
        .get("encodingQualityPreset")
        .and_then(Value::as_str)
        .unwrap_or("auto");
    let hevc = s.get("hevc").and_then(Value::as_str).unwrap_or("");
    let av1 = s.get("av1").and_then(Value::as_str).unwrap_or("");
    let audio = s
        .get("audio")
        .and_then(Value::as_bool)
        .ok_or_else(|| "串流设置无效。".to_owned())?;
    let adaptive = s
        .get("adaptiveStreaming")
        .and_then(Value::as_bool)
        .unwrap_or(true);
    let clipboard = s
        .get("clipboardSync")
        .and_then(Value::as_bool)
        .unwrap_or(true);
    let mic = s
        .get("micForwarding")
        .and_then(Value::as_bool)
        .unwrap_or(true);

    if !ENCODERS.contains(&encoder)
        || !QUALITY_PRESETS.contains(&preset)
        || !FORMAT_MODES.contains(&hevc)
        || !FORMAT_MODES.contains(&av1)
    {
        return Err("串流设置无效。".to_owned());
    }
    let mbps = s
        .get("maxBitrateMbps")
        .and_then(Value::as_f64)
        .ok_or_else(|| "码率必须为非负数字，最多三位小数。".to_owned())?;
    let kbps = (mbps * 1000.0).round();
    if !mbps.is_finite()
        || mbps < 0.0
        || !kbps.is_finite()
        || kbps > MAX_BITRATE_KBPS
        || (kbps - mbps * 1000.0).abs() > 1e-6
    {
        return Err("码率必须为非负数字，最多三位小数。".to_owned());
    }

    let previous_preset = read_settings(config)["encodingQualityPreset"]
        .as_str()
        .unwrap_or("auto")
        .to_owned();

    let mut merged: Map<String, Value> = config_map
        .iter()
        .filter(|(k, _)| !CONFIG_METADATA.contains(&k.as_str()))
        .map(|(k, v)| (k.clone(), v.clone()))
        .collect();

    let mut set_opt = |key: &str, val: Option<Value>| match val {
        Some(v) => {
            merged.insert(key.to_owned(), v);
        }
        None => {
            merged.remove(key);
        }
    };

    set_opt(
        "encoder",
        (encoder != "auto").then(|| Value::String(encoder.to_owned())),
    );
    set_opt(
        "encoding_quality_preset",
        (preset != "auto").then(|| Value::String(preset.to_owned())),
    );
    set_opt("max_bitrate", (kbps > 0.0).then(|| json!(kbps as u64)));
    set_opt("hevc_mode", (hevc == "disabled").then(|| json!(1)));
    set_opt("av1_mode", (av1 == "disabled").then(|| json!(1)));
    set_opt(
        "stream_audio",
        (!audio).then(|| Value::String("disabled".to_owned())),
    );
    set_opt(
        "adaptive_streaming",
        if adaptive {
            config_map
                .contains_key("adaptive_streaming")
                .then(|| Value::String("enabled".to_owned()))
        } else {
            Some(Value::String("disabled".to_owned()))
        },
    );
    set_opt(
        "clipboard_sync",
        if clipboard {
            config_map
                .contains_key("clipboard_sync")
                .then(|| Value::String("enabled".to_owned()))
        } else {
            Some(Value::String("disabled".to_owned()))
        },
    );
    set_opt(
        "mic_forwarding",
        if mic {
            config_map
                .contains_key("mic_forwarding")
                .then(|| Value::String("enabled".to_owned()))
        } else {
            Some(Value::String("disabled".to_owned()))
        },
    );

    if preset != previous_preset {
        for &key in NVENC_PRESET_OVERRIDE_KEYS {
            merged.remove(key);
        }
    }
    Ok(Value::Object(merged))
}

fn app_revision(app: &Value) -> String {
    let encoded = serde_json::to_string(app).unwrap_or_default();
    hex::encode(Sha256::digest(encoded.as_bytes()))
}

fn normalize_virtual_display(result: &Value) -> Value {
    let mode = result
        .get("mode")
        .filter(|v| v.is_object())
        .cloned()
        .unwrap_or(Value::Null);
    let mut out = json!({
        "available": result.get("available").and_then(Value::as_bool).unwrap_or(false),
        "controllable": result.get("controllable").and_then(Value::as_bool).unwrap_or(false),
        "detected": result.get("detected").and_then(Value::as_bool).unwrap_or(false),
        "enabled": result.get("enabled").and_then(Value::as_bool).unwrap_or(false),
        "state": result.get("state").and_then(Value::as_str).unwrap_or(""),
        "outputId": result.get("output_id").and_then(Value::as_str).unwrap_or(""),
        "displayName": result.get("display_name").and_then(Value::as_str).unwrap_or(""),
        "mode": mode,
        "modes": result.get("modes").filter(|v| v.is_array()).cloned().unwrap_or_else(|| json!([])),
    });
    if let Some(sync) = result.get("sync_resolution").and_then(Value::as_bool) {
        out.as_object_mut()
            .unwrap()
            .insert("syncResolution".to_owned(), Value::Bool(sync));
    }
    if let Some(driver) = result
        .get("driver")
        .and_then(Value::as_str)
        .map(str::trim)
        .filter(|s| !s.is_empty())
    {
        out.as_object_mut()
            .unwrap()
            .insert("driver".to_owned(), Value::String(driver.to_owned()));
    }
    if let Some(driver_present) = result
        .get("driver_present")
        .or_else(|| result.get("driverPresent"))
        .and_then(Value::as_bool)
    {
        out.as_object_mut()
            .unwrap()
            .insert("driverPresent".to_owned(), Value::Bool(driver_present));
    }
    if let Some(installed) = result.get("installed").and_then(Value::as_bool) {
        out.as_object_mut()
            .unwrap()
            .insert("installed".to_owned(), Value::Bool(installed));
    }
    out
}

fn normalize_virtual_mic(result: &Value) -> Value {
    let endpoints_ready = result
        .get("endpoints_ready")
        .and_then(Value::as_bool)
        .unwrap_or(false)
        || result
            .get("installed")
            .and_then(Value::as_bool)
            .unwrap_or(false);
    let ok = result.get("ok").and_then(Value::as_bool).unwrap_or(false)
        || result
            .get("status")
            .and_then(Value::as_bool)
            .unwrap_or(false);
    json!({
        "platform": result.get("platform").and_then(Value::as_str).unwrap_or(""),
        "supported": result.get("supported").and_then(Value::as_bool).unwrap_or(false),
        "steamInstalled": result.get("steam_installed").and_then(Value::as_bool).unwrap_or(false),
        "driverInfFound": result.get("driver_inf_found").and_then(Value::as_bool).unwrap_or(false),
        "endpointsReady": endpoints_ready,
        "renderEndpointReady": result.get("render_endpoint_ready").and_then(Value::as_bool).unwrap_or(false),
        "captureEndpointReady": result.get("capture_endpoint_ready").and_then(Value::as_bool).unwrap_or(false),
        "driverInfPath": result.get("driver_inf_path").and_then(Value::as_str).unwrap_or(""),
        "installed": endpoints_ready,
        "autoTrigger": result.get("auto_trigger").and_then(Value::as_bool).unwrap_or(false),
        "ok": ok,
        "requiresElevation": result.get("requires_elevation").and_then(Value::as_bool).unwrap_or(false),
        "win32Error": result.get("win32_error").and_then(Value::as_i64).unwrap_or(0),
        "error": result.get("error").and_then(Value::as_str).unwrap_or(""),
    })
}

fn decode_chunked(body: &[u8]) -> Result<Vec<u8>, SunshineApiError> {
    let mut out = Vec::new();
    let mut pos = 0usize;
    loop {
        let Some(rel_end) = body[pos..].windows(2).position(|w| w == b"\r\n") else {
            return Err(SunshineApiError::message("Sunshine 返回了无效的管理响应。"));
        };
        let size_line = std::str::from_utf8(&body[pos..pos + rel_end])
            .map_err(|_| SunshineApiError::message("Sunshine 返回了无效的管理响应。"))?;
        let hex_len = size_line.split(';').next().unwrap_or("").trim();
        let chunk_len = usize::from_str_radix(hex_len, 16)
            .map_err(|_| SunshineApiError::message("Sunshine 返回了无效的管理响应。"))?;
        pos += rel_end + 2;
        if chunk_len == 0 {
            break;
        }
        if pos + chunk_len > body.len() || out.len() + chunk_len > MAX_RESPONSE_BYTES {
            return Err(SunshineApiError::message("Sunshine 管理响应过大。"));
        }
        out.extend_from_slice(&body[pos..pos + chunk_len]);
        pos += chunk_len;
        if body[pos..].starts_with(b"\r\n") {
            pos += 2;
        }
    }
    Ok(out)
}

/// Pinned-certificate local HTTPS client for Sunshine's management API.
pub struct SunshineClient {
    port: u16,
    authorization: String,
    connector: TlsConnector,
    config_write: Mutex<()>,
    legacy_pairing: AtomicBool,
    has_session_endpoint: AtomicBool,
    has_display_endpoint: AtomicBool,
    has_permissions_endpoint: AtomicBool,
    has_virtual_display_endpoint: AtomicBool,
    has_virtual_mic_endpoint: AtomicBool,
    has_remote_access_endpoint: AtomicBool,
}

impl SunshineClient {
    /// Creates a new Sunshine management client pinned to `certificate_pem`.
    pub fn new(
        port: u16,
        username: &str,
        password: &str,
        certificate_pem: &[u8],
    ) -> Result<Self, String> {
        if port == 0 {
            return Err("Sunshine 管理端口无效。".to_owned());
        }
        if username.is_empty() || username.contains(':') || password.is_empty() {
            return Err("Sunshine 管理凭据无效。".to_owned());
        }
        let cert = CertificateDer::from_pem_slice(certificate_pem)
            .map_err(|_| "Sunshine 管理证书与私有实例不匹配或无效。".to_owned())?;
        // Deliberately use `ring` to avoid pulling in `aws-lc-rs` (CMake/NASM) into desktop builds.
        #[allow(deprecated)]
        let provider = Arc::new(rustls::crypto::ring::default_provider());
        let verifier = Arc::new(PinnedCertVerifier {
            expected_der: cert.as_ref().to_vec(),
            provider: Arc::clone(&provider),
        });
        let tls_config = ClientConfig::builder_with_provider(provider)
            .with_safe_default_protocol_versions()
            .map_err(|e| format!("TLS init error: {e}"))?
            .dangerous()
            .with_custom_certificate_verifier(verifier)
            .with_no_client_auth();

        let auth = format!("Basic {}", BASE64.encode(format!("{username}:{password}")));
        Ok(Self {
            port,
            authorization: auth,
            connector: TlsConnector::from(Arc::new(tls_config)),
            config_write: Mutex::new(()),
            legacy_pairing: AtomicBool::new(false),
            has_session_endpoint: AtomicBool::new(true),
            has_display_endpoint: AtomicBool::new(true),
            has_permissions_endpoint: AtomicBool::new(true),
            has_virtual_display_endpoint: AtomicBool::new(true),
            has_virtual_mic_endpoint: AtomicBool::new(true),
            has_remote_access_endpoint: AtomicBool::new(true),
        })
    }

    async fn request_json(
        &self,
        path: &str,
        method: &str,
        authorized: bool,
        data: Option<&Value>,
        timeout: Duration,
    ) -> Result<Value, SunshineApiError> {
        let payload = data
            .map(serde_json::to_vec)
            .transpose()
            .map_err(|_| SunshineApiError::message("无法序列化管理请求。"))?;

        let fut = async {
            let tcp = TcpStream::connect((LOOPBACK, self.port))
                .await
                .map_err(|_| SunshineApiError::message("无法连接 Sunshine 管理服务。"))?;
            let server_name = ServerName::try_from("127.0.0.1")
                .map_err(|_| SunshineApiError::message("Invalid loopback server name."))?;
            let mut stream = self
                .connector
                .connect(server_name, tcp)
                .await
                .map_err(|e| {
                    let msg = e.to_string().to_ascii_lowercase();
                    if msg.contains("certificate") || msg.contains("unknownissuer") || msg.contains("cert") {
                        SunshineApiError::message("Sunshine 管理证书与私有实例不匹配或无效。")
                    } else {
                        SunshineApiError::message("无法连接 Sunshine 管理服务。")
                    }
                })?;

            let mut req = format!(
                "{method} {path} HTTP/1.1\r\nHost: {LOOPBACK}:{}\r\nAccept: application/json\r\nConnection: close\r\n",
                self.port
            );
            if authorized {
                req.push_str(&format!("Authorization: {}\r\n", self.authorization));
            }
            if let Some(ref body) = payload {
                req.push_str(&format!(
                    "Content-Type: application/json\r\nContent-Length: {}\r\n",
                    body.len()
                ));
            }
            req.push_str("\r\n");

            stream
                .write_all(req.as_bytes())
                .await
                .map_err(|_| SunshineApiError::message("无法连接 Sunshine 管理服务。"))?;
            if let Some(ref body) = payload {
                stream
                    .write_all(body)
                    .await
                    .map_err(|_| SunshineApiError::message("无法连接 Sunshine 管理服务。"))?;
            }
            stream
                .flush()
                .await
                .map_err(|_| SunshineApiError::message("无法连接 Sunshine 管理服务。"))?;

            let mut raw = Vec::new();
            let mut buf = [0u8; 8192];
            loop {
                match stream.read(&mut buf).await {
                    Ok(0) => break,
                    Ok(n) => {
                        if raw.len() + n > MAX_RESPONSE_BYTES + 65536 {
                            return Err(SunshineApiError::message("Sunshine 管理响应过大。"));
                        }
                        raw.extend_from_slice(&buf[..n]);
                    }
                    Err(err) if err.kind() == std::io::ErrorKind::UnexpectedEof => break,
                    Err(_) => {
                        return Err(SunshineApiError::message("无法连接 Sunshine 管理服务。"));
                    }
                }
            }

            let Some(header_end) = raw.windows(4).position(|w| w == b"\r\n\r\n") else {
                return Err(SunshineApiError::message("Sunshine 返回了无效的管理响应。"));
            };
            let header_text = std::str::from_utf8(&raw[..header_end])
                .map_err(|_| SunshineApiError::message("Sunshine 返回了无效的管理响应。"))?;
            let mut lines = header_text.split("\r\n");
            let status_line = lines.next().unwrap_or("");
            let status_code = status_line
                .split_whitespace()
                .nth(1)
                .and_then(|s| s.parse::<u16>().ok())
                .ok_or_else(|| SunshineApiError::message("Sunshine 返回了无效的管理响应。"))?;
            if !(200..300).contains(&status_code) {
                return Err(SunshineApiError::status(status_code));
            }
            let chunked = lines.any(|line| {
                let lower = line.to_ascii_lowercase();
                lower.starts_with("transfer-encoding:") && lower.contains("chunked")
            });
            let body_slice = &raw[header_end + 4..];
            let body_bytes = if chunked {
                decode_chunked(body_slice)?
            } else {
                if body_slice.len() > MAX_RESPONSE_BYTES {
                    return Err(SunshineApiError::message("Sunshine 管理响应过大。"));
                }
                body_slice.to_vec()
            };
            let parsed: Value = serde_json::from_slice(&body_bytes)
                .map_err(|_| SunshineApiError::message("Sunshine 返回了无效的管理响应。"))?;
            if !parsed.is_object() {
                return Err(SunshineApiError::message("Sunshine 返回了无效的管理响应。"));
            }
            Ok(parsed)
        };

        tokio::time::timeout(timeout, fut)
            .await
            .map_err(|_| SunshineApiError::message("Sunshine 管理请求超时。"))?
    }

    fn require_success(response: &Value, message: &str) -> Result<(), String> {
        if response.get("status").and_then(Value::as_bool) == Some(true) {
            Ok(())
        } else {
            Err(message.to_owned())
        }
    }

    async fn get_config(&self) -> Result<Value, String> {
        let cfg = self
            .request_json("/api/config", "GET", true, None, READ_TIMEOUT)
            .await
            .map_err(|e| e.to_string())?;
        Self::require_success(&cfg, "无法读取 Sunshine 串流设置。")?;
        Ok(cfg)
    }

    async fn read_apps(&self) -> Result<Vec<Value>, String> {
        let res = self
            .request_json("/api/apps", "GET", true, None, READ_TIMEOUT)
            .await
            .map_err(|e| e.to_string())?;
        let apps = res
            .get("apps")
            .and_then(Value::as_array)
            .ok_or_else(|| "Sunshine 返回了无效的串流应用列表。".to_owned())?;
        if apps.iter().any(|a| a.get("name").and_then(Value::as_str).is_none()) {
            return Err("Sunshine 返回了无效的串流应用列表。".to_owned());
        }
        Ok(apps.clone())
    }

    async fn current_application(&self, input: &Value) -> Result<(usize, Value), String> {
        let index = input
            .get("index")
            .and_then(Value::as_i64)
            .filter(|&i| i >= 0)
            .ok_or_else(|| "串流应用标识无效。".to_owned())? as usize;
        let revision = input
            .get("revision")
            .and_then(Value::as_str)
            .filter(|r| is_hex_len(r, 64))
            .ok_or_else(|| "串流应用标识无效。".to_owned())?;
        let apps = self.read_apps().await?;
        let app = apps
            .get(index)
            .cloned()
            .ok_or_else(|| "串流应用列表已变更，请刷新后再试。".to_owned())?;
        if app_revision(&app) != revision {
            return Err("串流应用列表已变更，请刷新后再试。".to_owned());
        }
        Ok((index, app))
    }

    /// Unauthenticated readiness ping (`/api/configLocale`).
    pub async fn ping(&self) -> Result<bool, String> {
        let res = self
            .request_json("/api/configLocale", "GET", false, None, READ_TIMEOUT)
            .await
            .map_err(|e| e.to_string())?;
        Self::require_success(&res, "Sunshine 管理服务尚未就绪。")?;
        Ok(true)
    }

    /// Returns normalized host stream settings.
    pub async fn get_settings(&self) -> Result<Value, String> {
        Ok(read_settings(&self.get_config().await?))
    }

    /// Returns the configured display `output_name`.
    pub async fn get_output(&self) -> Result<String, String> {
        let cfg = self.get_config().await?;
        Ok(cfg
            .get("output_name")
            .and_then(Value::as_str)
            .unwrap_or("")
            .to_owned())
    }

    /// Saves normalized host stream settings and optional `output_name`.
    pub async fn save_settings(&self, settings: &Value, output_id: Option<&str>) -> Result<Value, String> {
        if let Some(out) = output_id {
            if !out.is_empty() && !is_display_id(out) {
                return Err("串流显示器标识无效。".to_owned());
            }
        }
        let _guard = self.config_write.lock().await;
        let mut merged = merge_settings(&self.get_config().await?, settings)?;
        if let Some(out) = output_id {
            let map = merged.as_object_mut().unwrap();
            if out.is_empty() {
                map.remove("output_name");
            } else {
                map.insert("output_name".to_owned(), Value::String(out.to_owned()));
            }
        }
        let res = self
            .request_json("/api/config", "POST", true, Some(&merged), READ_TIMEOUT)
            .await
            .map_err(|e| e.to_string())?;
        Self::require_success(&res, "无法保存 Sunshine 串流设置。")?;
        Ok(read_settings(&merged))
    }

    /// Lists configured streaming applications with revisions.
    pub async fn get_applications(&self) -> Result<Vec<Value>, String> {
        let apps = self.read_apps().await?;
        Ok(apps
            .iter()
            .enumerate()
            .map(|(index, app)| {
                json!({
                    "index": index,
                    "revision": app_revision(app),
                    "name": app.get("name").and_then(Value::as_str).unwrap_or(""),
                    "command": app.get("cmd").and_then(Value::as_str).unwrap_or(""),
                    "workingDirectory": app.get("working-dir").and_then(Value::as_str).unwrap_or(""),
                    "imagePath": app.get("image-path").and_then(Value::as_str).unwrap_or(""),
                })
            })
            .collect())
    }

    /// Creates or updates a streaming application.
    pub async fn save_application(&self, input: &Value) -> Result<(), String> {
        let name = input
            .get("name")
            .and_then(Value::as_str)
            .filter(|n| !n.trim().is_empty() && !n.contains('\0'))
            .ok_or_else(|| "请输入串流应用名称。".to_owned())?;
        let index = input
            .get("index")
            .and_then(Value::as_i64)
            .ok_or_else(|| "串流应用标识无效。".to_owned())?;
        let mut body = if index == -1 {
            Map::new()
        } else {
            let (_, prev) = self.current_application(input).await?;
            prev.as_object().cloned().unwrap_or_default()
        };
        for (js_key, api_key) in [
            ("command", "cmd"),
            ("workingDirectory", "working-dir"),
            ("imagePath", "image-path"),
        ] {
            let val = input
                .get(js_key)
                .and_then(Value::as_str)
                .filter(|v| !v.contains('\0'))
                .ok_or_else(|| "串流应用设置无效。".to_owned())?;
            if val.trim().is_empty() {
                body.insert(api_key.to_owned(), Value::Null);
            } else {
                body.insert(api_key.to_owned(), Value::String(val.to_owned()));
            }
        }
        body.insert("name".to_owned(), Value::String(name.trim().to_owned()));
        body.insert("index".to_owned(), json!(index));
        let res = self
            .request_json(
                "/api/apps",
                "POST",
                true,
                Some(&Value::Object(body)),
                READ_TIMEOUT,
            )
            .await
            .map_err(|e| e.to_string())?;
        Self::require_success(&res, "无法保存串流应用。")
    }

    /// Deletes a streaming application after verifying its revision.
    pub async fn delete_application(&self, input: &Value) -> Result<(), String> {
        let (index, _) = self.current_application(input).await?;
        let res = self
            .request_json(
                &format!("/api/apps/{index}"),
                "DELETE",
                true,
                None,
                READ_TIMEOUT,
            )
            .await
            .map_err(|e| e.to_string())?;
        Self::require_success(&res, "无法删除串流应用。")
    }

    /// Lists paired clients.
    pub async fn get_devices(&self) -> Result<Vec<Value>, String> {
        let res = self
            .request_json("/api/clients/list", "GET", true, None, READ_TIMEOUT)
            .await
            .map_err(|e| e.to_string())?;
        Self::require_success(&res, "无法读取已配对设备。")?;
        let certs = res
            .get("named_certs")
            .and_then(Value::as_array)
            .ok_or_else(|| "Sunshine 返回了无效的设备列表。".to_owned())?;
        Ok(certs
            .iter()
            .filter_map(|d| {
                let uuid = d.get("uuid").and_then(Value::as_str)?;
                if !is_uuid(uuid) {
                    return None;
                }
                Some(json!({
                    "id": uuid,
                    "name": d.get("name").and_then(Value::as_str).unwrap_or(""),
                    "enabled": d.get("enabled").and_then(Value::as_bool).unwrap_or(true),
                }))
            })
            .collect())
    }

    /// Lists active streaming sessions (`None` when the endpoint returns 404).
    pub async fn get_sessions(&self) -> Result<Option<Vec<Value>>, String> {
        if !self.has_session_endpoint.load(Ordering::Relaxed) {
            return Ok(None);
        }
        let res = match self
            .request_json("/api/sessions", "GET", true, None, READ_TIMEOUT)
            .await
        {
            Ok(v) => v,
            Err(err) if err.is_not_found() => {
                self.has_session_endpoint.store(false, Ordering::Relaxed);
                return Ok(None);
            }
            Err(err) => return Err(err.to_string()),
        };
        Self::require_success(&res, "无法读取当前串流会话。")?;
        let sessions = res
            .get("sessions")
            .and_then(Value::as_array)
            .ok_or_else(|| "Sunshine 返回了无效的串流会话列表。".to_owned())?;
        Ok(Some(
            sessions
                .iter()
                .filter_map(|s| {
                    let device_id = s.get("device_id").and_then(Value::as_str)?;
                    if !is_uuid(device_id) {
                        return None;
                    }
                    Some(json!({
                        "deviceId": device_id,
                        "name": s.get("name").and_then(Value::as_str).unwrap_or(""),
                        "source": s.get("source").and_then(Value::as_str),
                    }))
                })
                .collect(),
        ))
    }

    /// Lists available displays reported by the engine.
    pub async fn get_displays(&self) -> Result<Option<Vec<Value>>, String> {
        if !self.has_display_endpoint.load(Ordering::Relaxed) {
            return Ok(None);
        }
        let res = match self
            .request_json("/api/displays", "GET", true, None, READ_TIMEOUT)
            .await
        {
            Ok(v) => v,
            Err(err) if err.is_not_found() => {
                self.has_display_endpoint.store(false, Ordering::Relaxed);
                return Ok(None);
            }
            Err(err) => return Err(err.to_string()),
        };
        Self::require_success(&res, "无法读取引擎显示器列表。")?;
        res.get("displays")
            .and_then(Value::as_array)
            .cloned()
            .map(Some)
            .ok_or_else(|| "Sunshine 返回了无效的显示器列表。".to_owned())
    }

    /// Lists pending pairing requests (`None` indicates legacy PIN-only mode).
    pub async fn get_pairings(&self) -> Result<Option<Vec<Value>>, String> {
        let res = match self
            .request_json("/api/pin", "GET", true, None, READ_TIMEOUT)
            .await
        {
            Ok(v) => v,
            Err(err) if err.is_not_found() => {
                self.legacy_pairing.store(true, Ordering::Relaxed);
                return Ok(None);
            }
            Err(err) => return Err(err.to_string()),
        };
        self.legacy_pairing.store(false, Ordering::Relaxed);
        let pairings = res
            .get("pairings")
            .and_then(Value::as_array)
            .ok_or_else(|| "Sunshine 返回了无效的配对请求列表。".to_owned())?;
        Ok(Some(
            pairings
                .iter()
                .filter_map(|p| {
                    let id = p.get("id").and_then(Value::as_str)?;
                    if !is_hex_len(id, 32) {
                        return None;
                    }
                    let expires = p
                        .get("expires_in_ms")
                        .and_then(Value::as_f64)
                        .filter(|v| v.is_finite())
                        .map(|v| v.max(0.0).round() as u64);
                    Some(json!({
                        "id": id,
                        "name": p.get("name").and_then(Value::as_str).unwrap_or(""),
                        "address": p.get("address").and_then(Value::as_str).unwrap_or(""),
                        "expiresInMs": expires,
                        "viaOverlay": p.get("via_overlay").and_then(Value::as_bool).unwrap_or(false),
                        "overlayProvider": p.get("overlay_provider").and_then(Value::as_str).unwrap_or(""),
                    }))
                })
                .collect(),
        ))
    }

    /// Approves a pending pairing request with a 4-digit PIN.
    pub async fn approve_pairing(&self, payload: &Value) -> Result<(), String> {
        let id = payload.get("id").and_then(Value::as_str);
        let use_legacy = payload.get("id").is_some_and(Value::is_null)
            && self.legacy_pairing.load(Ordering::Relaxed);
        if !use_legacy && !id.is_some_and(|s| is_hex_len(s, 32)) {
            return Err("需要选择有效的配对请求。".to_owned());
        }
        let pin = payload
            .get("pin")
            .and_then(Value::as_str)
            .filter(|p| p.len() == 4 && p.chars().all(|c| c.is_ascii_digit()))
            .ok_or_else(|| "PIN 必须是四位数字。".to_owned())?;
        let name = payload
            .get("name")
            .and_then(Value::as_str)
            .filter(|n| !n.trim().is_empty() && n.len() <= 128)
            .ok_or_else(|| "设备名称必须在 1 到 128 字节之间。".to_owned())?;
        let mut body = json!({ "pin": pin, "name": name });
        if !use_legacy {
            body.as_object_mut()
                .unwrap()
                .insert("pairing_id".to_owned(), Value::String(id.unwrap().to_owned()));
        }
        let res = self
            .request_json("/api/pin", "POST", true, Some(&body), PAIR_TIMEOUT)
            .await
            .map_err(|e| e.to_string())?;
        Self::require_success(&res, "配对未完成。请确认 PIN 或重新发起配对。")
    }

    /// Cancels a pending pairing request.
    pub async fn cancel_pairing(&self, id: &str) -> Result<(), String> {
        if !is_hex_len(id, 32) {
            return Err("需要选择有效的配对请求。".to_owned());
        }
        let body = json!({ "pairing_id": id });
        let res = self
            .request_json("/api/pin", "DELETE", true, Some(&body), READ_TIMEOUT)
            .await
            .map_err(|e| e.to_string())?;
        Self::require_success(&res, "无法取消配对请求。该请求可能已结束。")
    }

    /// Unpairs a previously paired client UUID.
    pub async fn unpair(&self, id: &str) -> Result<(), String> {
        if !is_uuid(id) {
            return Err("设备标识无效。".to_owned());
        }
        let body = json!({ "uuid": id });
        let res = self
            .request_json("/api/clients/unpair", "POST", true, Some(&body), READ_TIMEOUT)
            .await
            .map_err(|e| e.to_string())?;
        Self::require_success(&res, "无法解除设备配对。")
    }

    /// Fetches engine-reported macOS permissions.
    pub async fn get_permissions(&self) -> Result<Option<Vec<Value>>, String> {
        if !self.has_permissions_endpoint.load(Ordering::Relaxed) {
            return Ok(None);
        }
        let res = match self
            .request_json("/api/permissions", "GET", true, None, READ_TIMEOUT)
            .await
        {
            Ok(v) => v,
            Err(err) if err.is_not_found() => {
                self.has_permissions_endpoint.store(false, Ordering::Relaxed);
                return Ok(None);
            }
            Err(err) => return Err(err.to_string()),
        };
        let perms = res
            .get("permissions")
            .and_then(Value::as_array)
            .ok_or_else(|| "Sunshine 返回了无效的权限状态列表。".to_owned())?;
        let allowed: HashSet<&str> = PERMISSION_IDS.iter().copied().collect();
        Ok(Some(
            perms
                .iter()
                .filter_map(|item| {
                    let id = item.get("id").and_then(Value::as_str)?;
                    let status = item.get("status").and_then(Value::as_str)?;
                    if !allowed.contains(id) {
                        return None;
                    }
                    Some(json!({
                        "id": id,
                        "status": status,
                        "required": item.get("required").and_then(Value::as_bool).unwrap_or(false),
                        "verifiable": item.get("verifiable").and_then(Value::as_bool).unwrap_or(true),
                        "requestable": item.get("requestable").and_then(Value::as_bool).unwrap_or(true),
                    }))
                })
                .collect(),
        ))
    }

    /// Triggers an engine-side OS permission prompt.
    pub async fn request_permission(&self, id: &str) -> Result<(), String> {
        if !PERMISSION_IDS.contains(&id) {
            return Err("权限标识无效。".to_owned());
        }
        let body = json!({ "id": id });
        let res = self
            .request_json(
                "/api/permissions/request",
                "POST",
                true,
                Some(&body),
                READ_TIMEOUT,
            )
            .await
            .map_err(|e| e.to_string())?;
        Self::require_success(&res, "无法发起系统权限授权请求。")
    }

    /// Queries the managed virtual display state.
    pub async fn get_virtual_display(&self) -> Result<Option<Value>, String> {
        if !self.has_virtual_display_endpoint.load(Ordering::Relaxed) {
            return Ok(None);
        }
        let res = match self
            .request_json("/api/virtual-display", "GET", true, None, READ_TIMEOUT)
            .await
        {
            Ok(v) => v,
            Err(err) if err.is_not_found() => {
                self.has_virtual_display_endpoint
                    .store(false, Ordering::Relaxed);
                return Ok(None);
            }
            Err(err) => return Err(err.to_string()),
        };
        Self::require_success(&res, "无法读取虚拟显示器状态。")?;
        Ok(Some(normalize_virtual_display(&res)))
    }

    /// Updates the managed virtual display state.
    pub async fn set_virtual_display(&self, payload: &Value) -> Result<Value, String> {
        let obj = payload
            .as_object()
            .ok_or_else(|| "虚拟显示器开关参数无效。".to_owned())?;
        let has_enabled = obj.contains_key("enabled");
        let has_sync = obj.contains_key("syncResolution");
        if !has_enabled && !has_sync {
            return Err("虚拟显示器开关参数无效。".to_owned());
        }
        let mut body = Map::new();
        let enabled_val = if has_enabled {
            let enabled = obj
                .get("enabled")
                .and_then(Value::as_bool)
                .ok_or_else(|| "虚拟显示器开关参数无效。".to_owned())?;
            body.insert("enabled".to_owned(), Value::Bool(enabled));
            if enabled && (obj.contains_key("width") || obj.contains_key("height") || obj.contains_key("refreshRate")) {
                let width = obj
                    .get("width")
                    .and_then(Value::as_i64)
                    .filter(|&v| v > 0)
                    .ok_or_else(|| "虚拟显示器模式参数无效。".to_owned())?;
                let height = obj
                    .get("height")
                    .and_then(Value::as_i64)
                    .filter(|&v| v > 0)
                    .ok_or_else(|| "虚拟显示器模式参数无效。".to_owned())?;
                body.insert("width".to_owned(), json!(width));
                body.insert("height".to_owned(), json!(height));
                if let Some(rr) = obj.get("refreshRate") {
                    let rate = rr
                        .as_i64()
                        .filter(|&v| v > 0)
                        .ok_or_else(|| "虚拟显示器模式参数无效。".to_owned())?;
                    body.insert("refreshRate".to_owned(), json!(rate));
                }
            }
            Some(enabled)
        } else {
            None
        };
        if has_sync {
            let sync = obj
                .get("syncResolution")
                .and_then(Value::as_bool)
                .ok_or_else(|| "虚拟显示器分辨率同步参数无效。".to_owned())?;
            body.insert("sync_resolution".to_owned(), Value::Bool(sync));
        }

        let res = self
            .request_json(
                "/api/virtual-display",
                "POST",
                true,
                Some(&Value::Object(body)),
                READ_TIMEOUT,
            )
            .await
            .map_err(|err| {
                if err.status_code == Some(409) {
                    match enabled_val {
                        Some(true) => "请先结束使用虚拟副屏的串流，再更改虚拟显示器设置。".to_owned(),
                        Some(false) => "请先结束使用虚拟副屏的串流，再关闭虚拟显示器。".to_owned(),
                        None => "当前状态冲突，请稍后重试。".to_owned(),
                    }
                } else {
                    err.to_string()
                }
            })?;
        Self::require_success(&res, "无法更新虚拟显示器设置。")?;
        Ok(normalize_virtual_display(&res))
    }

    /// Queries engine-reported virtual microphone status.
    pub async fn get_virtual_mic(&self) -> Result<Option<Value>, String> {
        if !self.has_virtual_mic_endpoint.load(Ordering::Relaxed) {
            return Ok(None);
        }
        let res = match self
            .request_json("/api/virtual-mic", "GET", true, None, READ_TIMEOUT)
            .await
        {
            Ok(v) => v,
            Err(err) if err.is_not_found() => {
                self.has_virtual_mic_endpoint.store(false, Ordering::Relaxed);
                return Ok(None);
            }
            Err(err) => return Err(err.to_string()),
        };
        Self::require_success(&res, "无法读取虚拟麦克风状态。")?;
        Ok(Some(normalize_virtual_mic(&res)))
    }

    /// Requests engine-side virtual microphone driver installation.
    pub async fn install_virtual_mic(&self) -> Result<Option<Value>, String> {
        if !self.has_virtual_mic_endpoint.load(Ordering::Relaxed) {
            return Ok(None);
        }
        let body = json!({ "action": "install" });
        let res = match self
            .request_json("/api/virtual-mic", "POST", true, Some(&body), PAIR_TIMEOUT)
            .await
        {
            Ok(v) => v,
            Err(err) if err.is_not_found() => {
                self.has_virtual_mic_endpoint.store(false, Ordering::Relaxed);
                return Ok(None);
            }
            Err(err) => return Err(err.to_string()),
        };
        if res.get("status").and_then(Value::as_bool) != Some(true)
            && res.get("ok").and_then(Value::as_bool).is_none()
        {
            return Err("无法安装虚拟麦克风驱动。".to_owned());
        }
        Ok(Some(normalize_virtual_mic(&res)))
    }

    /// Pushes overlay remote-access metadata to Sunshine.
    pub async fn set_remote_access(&self, payload: &Value) -> Result<Option<Value>, String> {
        if !self.has_remote_access_endpoint.load(Ordering::Relaxed) {
            return Ok(None);
        }
        let ts_ip = payload
            .get("tailscaleIp")
            .and_then(Value::as_str)
            .unwrap_or("");
        let magic_dns = payload
            .get("magicDns")
            .and_then(Value::as_str)
            .unwrap_or("");
        let mut body = json!({ "tailscaleIp": ts_ip, "magicDns": magic_dns });
        if let Some(overlays) = payload.get("overlays").and_then(Value::as_array) {
            body.as_object_mut()
                .unwrap()
                .insert("overlays".to_owned(), Value::Array(overlays.clone()));
        }
        let res = match self
            .request_json("/api/remote-access", "POST", true, Some(&body), READ_TIMEOUT)
            .await
        {
            Ok(v) => v,
            Err(err) if err.is_not_found() => {
                self.has_remote_access_endpoint
                    .store(false, Ordering::Relaxed);
                return Ok(None);
            }
            Err(err) => return Err(err.to_string()),
        };
        Self::require_success(&res, "无法更新引擎远程访问配置。")?;
        let mut out = json!({
            "tailscaleIp": res.get("tailscaleIp").and_then(Value::as_str).unwrap_or(""),
            "magicDns": res.get("magicDns").and_then(Value::as_str).unwrap_or(""),
        });
        if let Some(overlays) = res.get("overlays").and_then(Value::as_array) {
            out.as_object_mut()
                .unwrap()
                .insert("overlays".to_owned(), Value::Array(overlays.clone()));
        }
        Ok(Some(out))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use rustls::pki_types::PrivateKeyDer;
    use rustls::ServerConfig;
    use tokio::net::TcpListener;
    use tokio_rustls::TlsAcceptor;

    #[test]
    fn reads_and_merges_settings_clearing_nvenc_overrides_on_preset_change() {
        let config = json!({
            "status": true,
            "version": "1.0",
            "encoder": "nvenc",
            "encoding_quality_preset": "balanced",
            "nvenc_preset": "p4",
            "max_bitrate": 25000,
            "hevc_mode": 1,
            "stream_audio": "disabled"
        });
        let read = read_settings(&config);
        assert_eq!(read["encoder"], "nvenc");
        assert_eq!(read["maxBitrateMbps"], 25.0);
        assert_eq!(read["hevc"], "disabled");
        assert_eq!(read["audio"], false);

        let merged = merge_settings(
            &config,
            &json!({
                "encoder": "auto",
                "encodingQualityPreset": "low_latency",
                "maxBitrateMbps": 0.0,
                "hevc": "auto",
                "av1": "auto",
                "audio": true,
                "adaptiveStreaming": false
            }),
        )
        .unwrap();
        assert!(merged.get("status").is_none());
        assert!(merged.get("encoder").is_none());
        assert!(merged.get("nvenc_preset").is_none());
        assert_eq!(merged["encoding_quality_preset"], "low_latency");
        assert_eq!(merged["adaptive_streaming"], "disabled");
    }

    #[tokio::test]
    async fn communicates_over_pinned_tls_and_rejects_wrong_cert() {
        let cert = rcgen::generate_simple_self_signed(vec!["127.0.0.1".to_owned()]).unwrap();
        let other = rcgen::generate_simple_self_signed(vec!["127.0.0.1".to_owned()]).unwrap();
        let cert_pem = cert.cert.pem();
        let cert_der = CertificateDer::from_pem_slice(cert_pem.as_bytes()).unwrap();
        let key_der = PrivateKeyDer::from_pem_slice(cert.key_pair.serialize_pem().as_bytes()).unwrap();

        // Deliberately use `ring` to avoid pulling in `aws-lc-rs` (CMake/NASM) into desktop builds.
        #[allow(deprecated)]
        let provider = Arc::new(rustls::crypto::ring::default_provider());
        let server_cfg = ServerConfig::builder_with_provider(provider)
            .with_safe_default_protocol_versions()
            .unwrap()
            .with_no_client_auth()
            .with_single_cert(vec![cert_der], key_der)
            .unwrap();
        let acceptor = TlsAcceptor::from(Arc::new(server_cfg));
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let port = listener.local_addr().unwrap().port();

        let server = tokio::spawn(async move {
            for i in 0..3 {
                let (tcp, _) = listener.accept().await.unwrap();
                let Ok(mut tls) = acceptor.accept(tcp).await else {
                    continue;
                };
                let mut req_buf = [0u8; 2048];
                let _ = tls.read(&mut req_buf).await;
                let body = if i == 0 {
                    r#"{"status":true,"locale":"en"}"#
                } else {
                    r#"{"status":true,"named_certs":[{"uuid":"11111111-2222-3333-4444-555555555555","name":"Phone","enabled":true}]}"#
                };
                let resp = format!(
                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",
                    body.len()
                );
                let _ = tls.write_all(resp.as_bytes()).await;
                let _ = tls.flush().await;
            }
        });

        let client = SunshineClient::new(port, "side-lantern", "pw", cert_pem.as_bytes()).unwrap();
        assert!(client.ping().await.unwrap());
        let devices = client.get_devices().await.unwrap();
        assert_eq!(devices.len(), 1);
        assert_eq!(devices[0]["name"], "Phone");

        let wrong_client =
            SunshineClient::new(port, "side-lantern", "pw", other.cert.pem().as_bytes()).unwrap();
        let err = wrong_client.ping().await.unwrap_err();
        assert!(err.contains("证书"), "unexpected error: {err}");

        let _ = server.await;
    }

    #[test]
    fn normalize_virtual_display_preserves_driver_presence_and_installed_fields() {
        let snake = normalize_virtual_display(&json!({
            "available": false,
            "controllable": true,
            "detected": true,
            "enabled": false,
            "state": "ready",
            "driver": "sidelantern-vdd",
            "driver_present": true,
            "installed": true
        }));
        assert_eq!(snake["driver"], "sidelantern-vdd");
        assert_eq!(snake["driverPresent"], true);
        assert_eq!(snake["installed"], true);

        let camel = normalize_virtual_display(&json!({
            "available": true,
            "driver": "sidelantern-vdd",
            "driverPresent": true
        }));
        assert_eq!(camel["driver"], "sidelantern-vdd");
        assert_eq!(camel["driverPresent"], true);
        assert!(camel.get("installed").is_none());

        let legacy = normalize_virtual_display(&json!({
            "available": false,
            "detected": false
        }));
        assert!(legacy.get("driver").is_none());
        assert!(legacy.get("driverPresent").is_none());
        assert!(legacy.get("installed").is_none());
    }
}
