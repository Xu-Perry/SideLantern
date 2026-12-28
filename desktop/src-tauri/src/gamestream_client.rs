//! Moonlight / GameStream HTTP & mTLS HTTPS client.
//!
//! Mirrors `desktop/lib/gamestream-client.cjs`, compatible with both SideLantern Host
//! and vanilla Sunshine / Moonlight servers.

use crate::client_identity::{
    constant_time_eq, extract_x509_signature_bytes, normalize_cert_pem, pem_to_der, rsa_sha256_sign,
    rsa_sha256_verify_cert, ClientIdentity,
};
use aes::cipher::{generic_array::GenericArray, BlockDecrypt, BlockEncrypt, KeyInit};
use aes::Aes128;
use rand::rngs::OsRng;
use rand::RngCore;
use regex::Regex;
use rustls::client::danger::{HandshakeSignatureValid, ServerCertVerified, ServerCertVerifier};
use rustls::pki_types::pem::PemObject;
use rustls::pki_types::{CertificateDer, PrivateKeyDer, ServerName, UnixTime};
use rustls::{ClientConfig, DigitallySignedStruct, SignatureScheme};
use serde::{Deserialize, Serialize};
use serde_json::Value;
use sha2::{Digest, Sha256};
use std::collections::BTreeMap;
use std::sync::{Arc, OnceLock};
use std::time::Duration;
use tokio::io::{AsyncRead, AsyncReadExt, AsyncWrite, AsyncWriteExt};
use tokio::net::TcpStream;
use tokio::sync::watch;
use tokio_rustls::TlsConnector;
use uuid::Uuid;

pub const DEFAULT_HTTP_PORT: u16 = 47989;
pub const DEFAULT_TIMEOUT_MS: u64 = 10_000;
pub const DEFAULT_PAIR_PIN_TIMEOUT_MS: u64 = 300_000;
pub const MAX_RESPONSE_BYTES: usize = 2 * 1024 * 1024;
pub const MAX_CLIPBOARD_RESPONSE_BYTES: usize = 8 * 1024 * 1024;

/// Structured GameStream client error preserving domain codes and HTTP status.
#[derive(Debug, Clone)]
pub struct GameStreamError {
    pub message: String,
    pub code: Option<String>,
    pub status_code: u16,
    pub reason: Option<String>,
}

impl GameStreamError {
    pub fn message(msg: impl Into<String>) -> Self {
        Self {
            message: msg.into(),
            code: None,
            status_code: 0,
            reason: None,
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

    pub fn with_reason(mut self, reason: Option<String>) -> Self {
        self.reason = reason;
        self
    }

    pub fn is_no_running_app(&self) -> bool {
        self.reason.is_none()
            && self.status_code == 503
            && self.message.to_ascii_lowercase().contains("no running app")
    }

    pub fn is_app_already_running(&self) -> bool {
        self.reason.is_none()
            && self.status_code == 400
            && self.message.to_ascii_lowercase().contains("already running")
    }
}

impl std::fmt::Display for GameStreamError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.message)
    }
}

impl From<String> for GameStreamError {
    fn from(message: String) -> Self {
        Self::message(message)
    }
}

/// Normalized target endpoint for GameStream requests.
#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct GameStreamEndpoint {
    pub host: String,
    pub http_port: u16,
    pub https_port: u16,
    #[serde(default)]
    pub host_header: String,
    #[serde(default)]
    pub server_cert_pem: String,
    #[serde(default)]
    pub is_overlay: bool,
    #[serde(default)]
    pub provider_id: String,
    #[serde(default)]
    pub local_rtsp_port: u16,
}

impl GameStreamEndpoint {
    pub fn normalized(&self) -> Result<Self, GameStreamError> {
        let host = self.host.trim();
        if host.is_empty() {
            return Err(GameStreamError::message("GameStream endpoint host is required."));
        }
        let http_port = if self.http_port > 0 {
            self.http_port
        } else {
            DEFAULT_HTTP_PORT
        };
        let https_port = if self.https_port > 0 {
            self.https_port
        } else {
            http_port.saturating_sub(5)
        };
        Ok(Self {
            host: host.to_owned(),
            http_port,
            https_port,
            host_header: self.host_header.trim().to_owned(),
            server_cert_pem: self.server_cert_pem.clone(),
            is_overlay: self.is_overlay,
            provider_id: self.provider_id.clone(),
            local_rtsp_port: self.local_rtsp_port,
        })
    }
}

/// Parsed GameStream `/serverinfo` payload.
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ServerInfo {
    pub hostname: String,
    pub unique_id: String,
    pub state: String,
    pub pair_status: bool,
    pub app_version: String,
    pub gfe_version: String,
    pub https_port: u16,
    pub external_port: u16,
    pub local_ip: String,
    pub mac: String,
    pub server_codec_mode_support: u64,
    pub max_luma_pixels_hevc: u64,
    pub current_game: u64,
    pub host_platform: String,
    pub manual_video_version: u32,
}

/// Single remote GameStream application entry.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct RemoteApp {
    pub id: i64,
    pub title: String,
    pub is_hdr_supported: bool,
}

/// Single mode entry returned by `/sidelantern/v1/stream-modes`.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct StreamModeEntry {
    pub id: String,
    pub available: bool,
    pub reason: String,
}

/// Capabilities returned by `/sidelantern/v1/stream-modes`.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct StreamModesInfo {
    pub supported: bool,
    pub version: u32,
    pub join_current: bool,
    pub manual_video_version: u32,
    pub clipboard_version: u32,
    pub clipboard_enabled: bool,
    pub modes: Vec<StreamModeEntry>,
}

impl StreamModesInfo {
    pub fn fallback_primary_only() -> Self {
        Self {
            supported: false,
            version: 0,
            join_current: false,
            manual_video_version: 0,
            clipboard_version: 0,
            clipboard_enabled: false,
            modes: vec![StreamModeEntry {
                id: "primary".to_owned(),
                available: true,
                reason: String::new(),
            }],
        }
    }
}

/// Result of GameStream `/launch` or `/resume`.
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct StreamSession {
    pub session_url: String,
    pub ri_key_hex: String,
    pub ri_key_id: u32,
    pub app_id: i64,
    pub width: u32,
    pub height: u32,
    pub fps: u32,
    pub bitrate_kbps: u32,
}

/// Result of [`start_or_resume_stream_session`].
#[derive(Debug, Clone)]
pub struct StartedStreamPlan {
    pub session: StreamSession,
    pub app_id: i64,
    pub app_title: String,
    pub action: &'static str,
    pub cancelled_previous: bool,
}

/// Normalized HTTP response for `/sidelantern/v1/clipboard`.
#[derive(Debug, Clone)]
pub struct ClipboardHttpResponse {
    pub http_status: u16,
    pub data: Option<Value>,
}

/// Options for [`start_or_resume_stream_session`].
#[derive(Debug, Clone)]
pub struct LaunchOptions {
    pub app_id: Option<i64>,
    pub app_title: Option<String>,
    pub width: u32,
    pub height: u32,
    pub fps: u32,
    pub bitrate_kbps: u32,
    pub host_audio: bool,
    pub hdr: bool,
    pub sops: bool,
    pub display_mode: Option<String>,
    pub use_sidelantern_mode: bool,
    pub manual_video: bool,
    pub surround_audio_info: u32,
}

struct XmlPatterns {
    root: Regex,
    attr: Regex,
    tag: Regex,
    app: Regex,
    mode: Regex,
    id_tag: Regex,
    title_tag: Regex,
    hdr_tag: Regex,
}

fn xml_patterns() -> &'static XmlPatterns {
    static PATTERNS: OnceLock<XmlPatterns> = OnceLock::new();
    PATTERNS.get_or_init(|| XmlPatterns {
        root: Regex::new(r"(?is)<root\b([^>]*)(?:/>|>(.*?)</root>)").unwrap(),
        attr: Regex::new(r#"([A-Za-z_][\w:.-]*)\s*=\s*(?:"([^"]*)"|'([^']*)')"#).unwrap(),
        tag: Regex::new(r"<([A-Za-z_][\w.-]*)(?:\s[^>]*)?>([^<]*)</[A-Za-z_][\w.-]*>").unwrap(),
        app: Regex::new(r"(?is)<App\b[^>]*>(.*?)</App>").unwrap(),
        mode: Regex::new(r"(?i)<mode\b([^>]*?)/?>").unwrap(),
        id_tag: Regex::new(r"(?is)<ID>([^<]*)</ID>").unwrap(),
        title_tag: Regex::new(r"(?is)<AppTitle>([^<]*)</AppTitle>").unwrap(),
        hdr_tag: Regex::new(r"(?is)<IsHdrSupported>([^<]*)</IsHdrSupported>").unwrap(),
    })
}

/// Decodes standard and numeric XML character entities.
pub fn decode_xml_entities(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    let mut rest = input;
    while let Some(amp) = rest.find('&') {
        out.push_str(&rest[..amp]);
        let after = &rest[amp + 1..];
        let Some(semi) = after.find(';') else {
            out.push('&');
            rest = after;
            continue;
        };
        let entity = &after[..semi];
        let decoded = match entity {
            "lt" => Some('<'),
            "gt" => Some('>'),
            "quot" => Some('"'),
            "apos" => Some('\''),
            "amp" => Some('&'),
            _ if entity.starts_with("#x") || entity.starts_with("#X") => {
                u32::from_str_radix(&entity[2..], 16)
                    .ok()
                    .and_then(char::from_u32)
            }
            _ if entity.starts_with('#') => entity[1..].parse::<u32>().ok().and_then(char::from_u32),
            _ => None,
        };
        if let Some(ch) = decoded {
            out.push(ch);
            rest = &after[semi + 1..];
        } else {
            out.push('&');
            rest = after;
        }
    }
    out.push_str(rest);
    out
}

fn parse_attributes(attr_text: &str) -> BTreeMap<String, String> {
    let mut attrs = BTreeMap::new();
    for cap in xml_patterns().attr.captures_iter(attr_text) {
        let key = cap.get(1).map(|m| m.as_str()).unwrap_or("");
        let val = cap
            .get(2)
            .or_else(|| cap.get(3))
            .map(|m| m.as_str())
            .unwrap_or("");
        attrs.insert(key.to_owned(), decode_xml_entities(val));
    }
    attrs
}

/// Parsed `<root ...>...</root>` XML response.
#[derive(Debug, Clone)]
pub struct ParsedRootXml {
    pub attrs: BTreeMap<String, String>,
    pub inner: String,
    pub tags: BTreeMap<String, String>,
    pub status_code: u16,
    pub status_message: String,
}

/// Parses a GameStream XML `<root>` document.
pub fn parse_root_xml(xml: &str) -> Result<ParsedRootXml, GameStreamError> {
    let pat = xml_patterns();
    let Some(caps) = pat.root.captures(xml) else {
        return Err(GameStreamError::message(
            "Malformed GameStream XML response (missing <root>).",
        ));
    };
    let attrs = parse_attributes(caps.get(1).map(|m| m.as_str()).unwrap_or(""));
    let inner = caps.get(2).map(|m| m.as_str()).unwrap_or("").to_owned();
    let status_code = attrs
        .get("status_code")
        .and_then(|s| s.parse::<u16>().ok())
        .unwrap_or(200);
    let status_message = attrs.get("status_message").cloned().unwrap_or_default();

    let mut tags = BTreeMap::new();
    let mut cursor = 0usize;
    while let Some(cap) = pat.tag.captures(&inner[cursor..]) {
        let full = cap.get(0).unwrap();
        let name = cap.get(1).unwrap().as_str();
        let raw_val = cap.get(2).unwrap().as_str().trim();
        // Ensure closing tag matches opening tag name (Rust regex lacks backreferences).
        let closing = format!("</{name}>");
        if full.as_str().ends_with(&closing) {
            tags.insert(name.to_owned(), decode_xml_entities(raw_val));
        }
        cursor += full.end();
    }

    Ok(ParsedRootXml {
        attrs,
        inner,
        tags,
        status_code,
        status_message,
    })
}

/// Parses a GameStream `/serverinfo` XML document.
pub fn parse_server_info_xml(xml: &str) -> Result<ServerInfo, GameStreamError> {
    let root = parse_root_xml(xml)?;
    if root.status_code != 200 {
        let msg = if root.status_message.is_empty() {
            format!("serverinfo returned status {}", root.status_code)
        } else {
            root.status_message
        };
        return Err(GameStreamError::message(msg).with_status(root.status_code));
    }
    let t = &root.tags;
    let get = |k: &str| t.get(k).cloned().unwrap_or_default();
    let get_u64 = |k: &str| t.get(k).and_then(|s| s.parse::<u64>().ok()).unwrap_or(0);
    let get_u16 = |k: &str| t.get(k).and_then(|s| s.parse::<u16>().ok()).unwrap_or(0);

    Ok(ServerInfo {
        hostname: get("hostname"),
        unique_id: get("uniqueid"),
        state: get("state"),
        pair_status: get_u64("PairStatus") == 1,
        app_version: get("appversion"),
        gfe_version: get("GfeVersion"),
        https_port: get_u16("HttpsPort"),
        external_port: get_u16("ExternalPort"),
        local_ip: get("LocalIP"),
        mac: get("mac"),
        server_codec_mode_support: get_u64("ServerCodecModeSupport"),
        max_luma_pixels_hevc: get_u64("MaxLumaPixelsHEVC"),
        current_game: get_u64("currentgame"),
        host_platform: get("HostPlatform").to_ascii_lowercase(),
        manual_video_version: t
            .get("manual_video_version")
            .or_else(|| root.attrs.get("manual_video_version"))
            .and_then(|s| s.parse::<u32>().ok())
            .unwrap_or(0),
    })
}

/// Derives the 16-byte AES-128 pairing key from `salt` and 4-digit `pin`.
pub fn gen_aes_key(salt_bytes: &[u8], pin: &str) -> [u8; 16] {
    let mut hasher = Sha256::new();
    hasher.update(salt_bytes);
    hasher.update(pin.as_bytes());
    let digest = hasher.finalize();
    let mut key = [0u8; 16];
    key.copy_from_slice(&digest[..16]);
    key
}

/// Encrypts `plaintext` (multiple of 16 bytes) using AES-128-ECB without padding.
pub fn aes128_ecb_encrypt(key: &[u8; 16], plaintext: &[u8]) -> Result<Vec<u8>, GameStreamError> {
    if plaintext.len() % 16 != 0 {
        return Err(GameStreamError::message("AES-128-ECB plaintext must be a multiple of 16 bytes."));
    }
    let cipher = Aes128::new(GenericArray::from_slice(key));
    let mut out = plaintext.to_vec();
    for chunk in out.chunks_exact_mut(16) {
        cipher.encrypt_block(GenericArray::from_mut_slice(chunk));
    }
    Ok(out)
}

/// Decrypts `ciphertext` (multiple of 16 bytes) using AES-128-ECB without padding.
pub fn aes128_ecb_decrypt(key: &[u8; 16], ciphertext: &[u8]) -> Result<Vec<u8>, GameStreamError> {
    if ciphertext.len() % 16 != 0 {
        return Err(GameStreamError::message("AES-128-ECB ciphertext must be a multiple of 16 bytes."));
    }
    let cipher = Aes128::new(GenericArray::from_slice(key));
    let mut out = ciphertext.to_vec();
    for chunk in out.chunks_exact_mut(16) {
        cipher.decrypt_block(GenericArray::from_mut_slice(chunk));
    }
    Ok(out)
}

/// Builds a percent-encoded query string from key/value pairs.
fn build_query(params: &[(&str, String)]) -> String {
    params
        .iter()
        .map(|(k, v)| {
            format!(
                "{}={}",
                urlencoding_component(k),
                urlencoding_component(v)
            )
        })
        .collect::<Vec<_>>()
        .join("&")
}

fn urlencoding_component(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for byte in s.bytes() {
        if byte.is_ascii_alphanumeric() || matches!(byte, b'-' | b'_' | b'.' | b'~') {
            out.push(byte as char);
        } else {
            out.push('%');
            out.push_str(&format!("{byte:02X}"));
        }
    }
    out
}

#[derive(Debug)]
struct GameStreamCertVerifier {
    expected_der: Option<Vec<u8>>,
    provider: Arc<rustls::crypto::CryptoProvider>,
}

impl ServerCertVerifier for GameStreamCertVerifier {
    fn verify_server_cert(
        &self,
        end_entity: &CertificateDer<'_>,
        _intermediates: &[CertificateDer<'_>],
        _server_name: &ServerName<'_>,
        _ocsp_response: &[u8],
        _now: UnixTime,
    ) -> Result<ServerCertVerified, rustls::Error> {
        if let Some(expected) = &self.expected_der {
            if end_entity.as_ref() != expected.as_slice() {
                return Err(rustls::Error::General(
                    "SIDELANTERN_CERT_MISMATCH".to_owned(),
                ));
            }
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

fn build_tls_config(
    identity: &ClientIdentity,
    server_cert_pem: &str,
) -> Result<Arc<ClientConfig>, GameStreamError> {
    let expected_der = if !server_cert_pem.trim().is_empty() {
        Some(
            pem_to_der(server_cert_pem.as_bytes()).map_err(|e| {
                GameStreamError::message(format!("Invalid paired host TLS certificate: {e}"))
            })?,
        )
    } else {
        None
    };

    let client_cert = CertificateDer::from_pem_slice(identity.cert_pem.as_bytes())
        .map_err(|e| GameStreamError::message(format!("Invalid client certificate PEM: {e}")))?;
    let client_key = PrivateKeyDer::from_pem_slice(identity.key_pem.as_bytes())
        .map_err(|e| GameStreamError::message(format!("Invalid client private key PEM: {e}")))?;

    #[allow(deprecated)]
    let provider = Arc::new(rustls::crypto::ring::default_provider());
    let verifier = Arc::new(GameStreamCertVerifier {
        expected_der,
        provider: Arc::clone(&provider),
    });

    let config = ClientConfig::builder_with_provider(provider)
        .with_safe_default_protocol_versions()
        .map_err(|e| GameStreamError::message(format!("TLS config error: {e}")))?
        .dangerous()
        .with_custom_certificate_verifier(verifier)
        .with_client_auth_cert(vec![client_cert], client_key)
        .map_err(|e| GameStreamError::message(format!("mTLS client auth error: {e}")))?;

    Ok(Arc::new(config))
}

struct RawHttpResponse {
    http_status: u16,
    body: String,
}

async fn exchange_http1<S: AsyncRead + AsyncWrite + Unpin>(
    mut stream: S,
    host_header: &str,
    method: &str,
    path: &str,
    extra_headers: &[(&str, &str)],
    body: Option<&[u8]>,
    max_response_bytes: usize,
) -> Result<RawHttpResponse, GameStreamError> {
    let mut req = format!("{method} {path} HTTP/1.1\r\nHost: {host_header}\r\nConnection: close\r\n");
    for (k, v) in extra_headers {
        req.push_str(k);
        req.push_str(": ");
        req.push_str(v);
        req.push_str("\r\n");
    }
    if let Some(payload) = body {
        req.push_str(&format!("Content-Length: {}\r\n", payload.len()));
    }
    req.push_str("\r\n");

    stream
        .write_all(req.as_bytes())
        .await
        .map_err(|e| GameStreamError::message(format!("GameStream write error: {e}")))?;
    if let Some(payload) = body {
        stream
            .write_all(payload)
            .await
            .map_err(|e| GameStreamError::message(format!("GameStream body write error: {e}")))?;
    }
    stream
        .flush()
        .await
        .map_err(|e| GameStreamError::message(format!("GameStream flush error: {e}")))?;

    let mut raw = Vec::new();
    let mut buf = [0u8; 8192];
    loop {
        match stream.read(&mut buf).await {
            Ok(0) => break,
            Ok(n) => {
                if raw.len() + n > max_response_bytes + 65_536 {
                    return Err(GameStreamError::message(
                        "GameStream response exceeded size limit.",
                    ));
                }
                raw.extend_from_slice(&buf[..n]);
            }
            Err(e) if e.kind() == std::io::ErrorKind::UnexpectedEof => break,
            Err(e) => {
                return Err(GameStreamError::message(format!("GameStream read error: {e}")));
            }
        }
    }

    let Some(header_end) = raw.windows(4).position(|w| w == b"\r\n\r\n") else {
        if raw.is_empty() {
            return Err(GameStreamError::message(
                "Host closed the connection without responding (the streaming engine may be restarting or unreachable).",
            )
            .with_code("HOST_EMPTY_RESPONSE"));
        }
        return Err(GameStreamError::message("Malformed HTTP response from host."));
    };
    let head = String::from_utf8_lossy(&raw[..header_end]);
    let status_line = head.lines().next().unwrap_or("");
    let http_status = status_line
        .split_whitespace()
        .nth(1)
        .and_then(|s| s.parse::<u16>().ok())
        .unwrap_or(0);
    let is_chunked = head.lines().any(|line| {
        let lower = line.to_ascii_lowercase();
        lower.starts_with("transfer-encoding:") && lower.contains("chunked")
    });
    let raw_body = &raw[header_end + 4..];
    let decoded_body = if is_chunked {
        decode_chunked_body(raw_body)?
    } else {
        raw_body.to_vec()
    };
    if decoded_body.len() > max_response_bytes {
        return Err(GameStreamError::message(
            "GameStream response exceeded size limit.",
        ));
    }
    Ok(RawHttpResponse {
        http_status,
        body: String::from_utf8_lossy(&decoded_body).into_owned(),
    })
}

fn decode_chunked_body(mut data: &[u8]) -> Result<Vec<u8>, GameStreamError> {
    let mut out = Vec::new();
    loop {
        let Some(pos) = data.windows(2).position(|w| w == b"\r\n") else {
            break;
        };
        let len_line = std::str::from_utf8(&data[..pos]).unwrap_or("").trim();
        let len_hex = len_line.split(';').next().unwrap_or("").trim();
        let chunk_len = usize::from_str_radix(len_hex, 16)
            .map_err(|_| GameStreamError::message("Malformed chunked HTTP response."))?;
        data = &data[pos + 2..];
        if chunk_len == 0 {
            break;
        }
        if data.len() < chunk_len {
            return Err(GameStreamError::message("Truncated chunked HTTP response."));
        }
        out.extend_from_slice(&data[..chunk_len]);
        data = &data[chunk_len..];
        if data.starts_with(b"\r\n") {
            data = &data[2..];
        }
    }
    Ok(out)
}

#[allow(clippy::too_many_arguments)]
async fn request_gamestream(
    https: bool,
    host: &str,
    port: u16,
    method: &str,
    path: &str,
    extra_headers: &[(&str, &str)],
    body: Option<&[u8]>,
    identity: Option<&ClientIdentity>,
    server_cert_pem: &str,
    host_header_override: &str,
    timeout_ms: u64,
    max_response_bytes: usize,
    mut abort: Option<watch::Receiver<bool>>,
) -> Result<RawHttpResponse, GameStreamError> {
    let host_header = if !host_header_override.is_empty() {
        host_header_override.to_owned()
    } else if host.contains(':') && !host.starts_with('[') {
        format!("[{host}]:{port}")
    } else {
        format!("{host}:{port}")
    };
    let connect_addr = if host.contains(':') && !host.starts_with('[') {
        format!("[{host}]:{port}")
    } else {
        format!("{host}:{port}")
    };

    let work = async {
        let tcp = TcpStream::connect(&connect_addr).await.map_err(|e| {
            GameStreamError::message(format!("connect failed ({connect_addr}): {e}"))
                .with_code(format!("{:?}", e.kind()))
        })?;
        let _ = tcp.set_nodelay(true);

        if https {
            let id = identity.ok_or_else(|| {
                GameStreamError::message("mTLS client identity is required for HTTPS requests.")
            })?;
            let tls_cfg = build_tls_config(id, server_cert_pem)?;
            let connector = TlsConnector::from(tls_cfg);
            let server_name = ServerName::try_from(host.to_owned())
                .or_else(|_| ServerName::try_from("localhost".to_owned()))
                .map_err(|_| GameStreamError::message("Invalid TLS server name."))?;
            let tls_stream = connector.connect(server_name, tcp).await.map_err(|e| {
                let msg = e.to_string();
                if msg.contains("SIDELANTERN_CERT_MISMATCH") {
                    GameStreamError::message(
                        "Remote host TLS certificate does not match paired identity.",
                    )
                    .with_code("SIDELANTERN_CERT_MISMATCH")
                } else {
                    GameStreamError::message(format!("TLS handshake failed: {msg}"))
                }
            })?;
            exchange_http1(
                tls_stream,
                &host_header,
                method,
                path,
                extra_headers,
                body,
                max_response_bytes,
            )
            .await
        } else {
            exchange_http1(
                tcp,
                &host_header,
                method,
                path,
                extra_headers,
                body,
                max_response_bytes,
            )
            .await
        }
    };

    let timeout = Duration::from_millis(timeout_ms.max(100));
    if let Some(ref mut rx) = abort {
        if *rx.borrow() {
            return Err(
                GameStreamError::message("GameStream request aborted.").with_code("ABORT_ERR")
            );
        }
        tokio::select! {
            res = tokio::time::timeout(timeout, work) => {
                res.map_err(|_| GameStreamError::message(format!("GameStream request timed out ({path}).")).with_code("ETIMEDOUT"))?
            }
            _ = rx.changed() => {
                Err(GameStreamError::message("GameStream request aborted.").with_code("ABORT_ERR"))
            }
        }
    } else {
        tokio::time::timeout(timeout, work)
            .await
            .map_err(|_| {
                GameStreamError::message(format!("GameStream request timed out ({path})."))
                    .with_code("ETIMEDOUT")
            })?
    }
}

/// Fetches `/serverinfo`, trying mTLS HTTPS first when paired identity is available and
/// falling back to HTTP unless `require_https` is `true`.
pub async fn fetch_server_info(
    endpoint: &GameStreamEndpoint,
    identity: Option<&ClientIdentity>,
    timeout_ms: u64,
    require_https: bool,
    abort: Option<watch::Receiver<bool>>,
) -> Result<ServerInfo, GameStreamError> {
    let ep = endpoint.normalized()?;
    let unique_id = identity
        .map(|i| i.unique_id.as_str())
        .unwrap_or("0123456789abcdef");
    let query = build_query(&[
        ("uniqueid", unique_id.to_owned()),
        ("uuid", Uuid::new_v4().to_string()),
    ]);
    let req_path = format!("/serverinfo?{query}");

    if require_https {
        if identity.is_none() || ep.server_cert_pem.trim().is_empty() || ep.https_port == 0 {
            return Err(GameStreamError::message(
                "Pinned mTLS HTTPS serverinfo requires client identity, server certificate, and valid HTTPS port.",
            ));
        }
        let res = request_gamestream(
            true,
            &ep.host,
            ep.https_port,
            "GET",
            &req_path,
            &[],
            None,
            identity,
            &ep.server_cert_pem,
            &ep.host_header,
            timeout_ms,
            MAX_RESPONSE_BYTES,
            abort,
        )
        .await?;
        if res.http_status != 200 {
            return Err(GameStreamError::message(format!(
                "HTTPS serverinfo failed with status {}.",
                res.http_status
            ))
            .with_status(res.http_status));
        }
        let parsed = parse_server_info_xml(&res.body)?;
        if !parsed.pair_status {
            return Err(GameStreamError::message(
                "Remote host did not confirm paired status over pinned mTLS HTTPS.",
            ));
        }
        return Ok(parsed);
    }

    if let Some(id) = identity {
        if ep.https_port > 0 {
            if let Ok(res) = request_gamestream(
                true,
                &ep.host,
                ep.https_port,
                "GET",
                &req_path,
                &[],
                None,
                Some(id),
                &ep.server_cert_pem,
                &ep.host_header,
                timeout_ms,
                MAX_RESPONSE_BYTES,
                abort.clone(),
            )
            .await
            {
                if res.http_status == 200 {
                    if let Ok(parsed) = parse_server_info_xml(&res.body) {
                        if parsed.pair_status {
                            return Ok(parsed);
                        }
                    }
                }
            }
        }
    }

    let http_res = request_gamestream(
        false,
        &ep.host,
        ep.http_port,
        "GET",
        &req_path,
        &[],
        None,
        None,
        "",
        &ep.host_header,
        timeout_ms,
        MAX_RESPONSE_BYTES,
        abort.clone(),
    )
    .await?;
    if http_res.http_status != 200 {
        return Err(GameStreamError::message(format!(
            "HTTP serverinfo failed with status {}.",
            http_res.http_status
        ))
        .with_status(http_res.http_status));
    }
    let info = parse_server_info_xml(&http_res.body)?;

    if let Some(id) = identity {
        if info.https_port > 0 && info.https_port != ep.https_port && ep.host_header.is_empty() {
            if let Ok(https_res) = request_gamestream(
                true,
                &ep.host,
                info.https_port,
                "GET",
                &req_path,
                &[],
                None,
                Some(id),
                &ep.server_cert_pem,
                "",
                timeout_ms,
                MAX_RESPONSE_BYTES,
                abort,
            )
            .await
            {
                if https_res.http_status == 200 {
                    if let Ok(parsed) = parse_server_info_xml(&https_res.body) {
                        if parsed.pair_status {
                            return Ok(parsed);
                        }
                    }
                }
            }
        }
    }

    Ok(info)
}

/// Performs the full 5-step Moonlight/Sunshine PIN pairing handshake.
pub async fn pair_host(
    endpoint: &GameStreamEndpoint,
    identity: &ClientIdentity,
    pin: &str,
    device_name: &str,
    timeout_ms: u64,
    pin_timeout_ms: u64,
    abort: Option<watch::Receiver<bool>>,
) -> Result<String, GameStreamError> {
    let ep = endpoint.normalized()?;
    let pin_str = pin.trim();
    if pin_str.len() != 4 || !pin_str.bytes().all(|b| b.is_ascii_digit()) {
        return Err(GameStreamError::message("Pairing PIN must be exactly 4 digits."));
    }
    let dev_name: String = if device_name.trim().is_empty() {
        "SideLantern".to_owned()
    } else {
        device_name.trim().chars().take(64).collect()
    };

    let mut salt = [0u8; 16];
    OsRng.fill_bytes(&mut salt);
    let aes_key = gen_aes_key(&salt, pin_str);
    let client_cert_hex = hex::encode_upper(identity.cert_pem.as_bytes());
    let client_cert_sig = if identity.cert_signature.is_empty() {
        extract_x509_signature_bytes(identity.cert_pem.as_bytes())?
    } else {
        identity.cert_signature.clone()
    };

    let pair_req = |https: bool,
                    port: u16,
                    extra: Vec<(&'static str, String)>,
                    req_timeout: u64,
                    server_cert: String| {
        let ep_clone = ep.clone();
        let dev_name = dev_name.clone();
        let uid = identity.unique_id.clone();
        let abort_clone = abort.clone();
        async move {
            let mut params = vec![
                ("uniqueid", uid),
                ("uuid", Uuid::new_v4().to_string()),
                ("devname", "roth".to_owned()),
                ("devicename", dev_name),
                ("updateState", "1".to_owned()),
            ];
            params.extend(extra);
            let path = format!("/pair?{}", build_query(&params));
            let res = request_gamestream(
                https,
                &ep_clone.host,
                port,
                "GET",
                &path,
                &[],
                None,
                https.then_some(identity),
                &server_cert,
                &ep_clone.host_header,
                req_timeout,
                MAX_RESPONSE_BYTES,
                abort_clone,
            )
            .await?;
            let parsed = parse_root_xml(&res.body)?;
            if parsed.status_code != 200 {
                let msg = if parsed.status_message.is_empty() {
                    format!("Pairing rejected (status {}).", parsed.status_code)
                } else {
                    parsed.status_message
                };
                return Err(GameStreamError::message(msg).with_status(parsed.status_code));
            }
            Ok(parsed)
        }
    };

    // Step 1: getservercert (waits for user to approve PIN on remote host)
    let step1 = pair_req(
        false,
        ep.http_port,
        vec![
            ("phrase", "getservercert".to_owned()),
            ("clientcert", client_cert_hex),
            ("salt", hex::encode_upper(salt)),
        ],
        pin_timeout_ms,
        String::new(),
    )
    .await?;

    if step1.tags.get("paired").map(String::as_str) != Some("1") {
        return Err(GameStreamError::message(if step1.status_message.is_empty() {
            "Remote host declined pairing or returned no certificate.".to_owned()
        } else {
            step1.status_message
        }));
    }
    let plaincert_hex = step1.tags.get("plaincert").ok_or_else(|| {
        GameStreamError::message("Remote host declined pairing or returned no certificate.")
    })?;
    let server_cert_bytes = hex::decode(plaincert_hex)
        .map_err(|_| GameStreamError::message("Invalid server certificate hex."))?;
    let server_cert_pem = String::from_utf8(server_cert_bytes)
        .map_err(|_| GameStreamError::message("Invalid server certificate UTF-8."))?;
    let server_cert_sig = extract_x509_signature_bytes(server_cert_pem.as_bytes())?;

    // Step 2: clientchallenge
    let mut client_challenge = [0u8; 16];
    OsRng.fill_bytes(&mut client_challenge);
    let enc_challenge = aes128_ecb_encrypt(&aes_key, &client_challenge)?;
    let step2 = pair_req(
        false,
        ep.http_port,
        vec![("clientchallenge", hex::encode_upper(enc_challenge))],
        timeout_ms,
        String::new(),
    )
    .await?;
    if step2.tags.get("paired").map(String::as_str) != Some("1") {
        return Err(GameStreamError::message("Pairing failed during client challenge."));
    }
    let challenge_resp_hex = step2
        .tags
        .get("challengeresponse")
        .ok_or_else(|| GameStreamError::message("Pairing failed during client challenge."))?;
    let challenge_resp_enc = hex::decode(challenge_resp_hex)
        .map_err(|_| GameStreamError::message("Malformed server challenge response hex."))?;
    let challenge_resp = aes128_ecb_decrypt(&aes_key, &challenge_resp_enc)?;
    if challenge_resp.len() < 48 {
        return Err(GameStreamError::message("Malformed server challenge response."));
    }
    let server_response_hash = &challenge_resp[..32];
    let server_challenge = &challenge_resp[32..48];

    // Step 3: serverchallengeresp
    let mut client_secret = [0u8; 16];
    OsRng.fill_bytes(&mut client_secret);
    let mut client_hasher = Sha256::new();
    client_hasher.update(server_challenge);
    client_hasher.update(&client_cert_sig);
    client_hasher.update(client_secret);
    let client_hash = client_hasher.finalize();
    let enc_client_hash = aes128_ecb_encrypt(&aes_key, &client_hash)?;
    let step3 = pair_req(
        false,
        ep.http_port,
        vec![("serverchallengeresp", hex::encode_upper(enc_client_hash))],
        timeout_ms,
        String::new(),
    )
    .await?;
    if step3.tags.get("paired").map(String::as_str) != Some("1") {
        return Err(GameStreamError::message(
            "Pairing failed during server challenge response.",
        ));
    }
    let server_pairing_hex = step3.tags.get("pairingsecret").ok_or_else(|| {
        GameStreamError::message("Pairing failed during server challenge response.")
    })?;
    let server_pairing_secret = hex::decode(server_pairing_hex)
        .map_err(|_| GameStreamError::message("Invalid server pairing secret hex."))?;
    if server_pairing_secret.len() <= 16 {
        return Err(GameStreamError::message("Server pairing secret is too short."));
    }
    let server_secret = &server_pairing_secret[..16];
    let server_signature = &server_pairing_secret[16..];

    // Verify server response hash (wrong PIN / MITM detection) in constant time.
    let mut expected_hasher = Sha256::new();
    expected_hasher.update(client_challenge);
    expected_hasher.update(&server_cert_sig);
    expected_hasher.update(server_secret);
    let expected_server_hash = expected_hasher.finalize();
    if !constant_time_eq(&expected_server_hash, server_response_hash) {
        return Err(GameStreamError::message(
            "PIN mismatch or remote host verification failed.",
        ));
    }

    // Verify server RSA-SHA256 signature over server_secret.
    if !rsa_sha256_verify_cert(server_cert_pem.as_bytes(), server_secret, server_signature)? {
        return Err(GameStreamError::message(
            "Remote host signature verification failed.",
        ));
    }

    // Step 4: clientpairingsecret
    let client_sig = rsa_sha256_sign(&identity.key_pem, &client_secret)?;
    let mut client_pairing_secret = Vec::with_capacity(16 + client_sig.len());
    client_pairing_secret.extend_from_slice(&client_secret);
    client_pairing_secret.extend_from_slice(&client_sig);
    let step4 = pair_req(
        false,
        ep.http_port,
        vec![(
            "clientpairingsecret",
            hex::encode_upper(client_pairing_secret),
        )],
        timeout_ms,
        String::new(),
    )
    .await?;
    if step4.tags.get("paired").map(String::as_str) != Some("1") {
        return Err(GameStreamError::message(
            "Remote host rejected client pairing secret.",
        ));
    }

    // Step 5: pairchallenge over pinned mTLS HTTPS
    let step5 = pair_req(
        true,
        ep.https_port,
        vec![("phrase", "pairchallenge".to_owned())],
        timeout_ms,
        server_cert_pem.clone(),
    )
    .await?;
    if step5.tags.get("paired").map(String::as_str) != Some("1") {
        return Err(GameStreamError::message("HTTPS pairchallenge failed."));
    }

    Ok(normalize_cert_pem(&server_cert_pem))
}

/// Attempts GameStream `/unpair` (tolerates errors / 404).
pub async fn unpair_host(
    endpoint: &GameStreamEndpoint,
    identity: &ClientIdentity,
    timeout_ms: u64,
) -> bool {
    let Ok(ep) = endpoint.normalized() else {
        return false;
    };
    let path = format!(
        "/unpair?{}",
        build_query(&[
            ("uniqueid", identity.unique_id.clone()),
            ("uuid", Uuid::new_v4().to_string()),
        ])
    );
    request_gamestream(
        false,
        &ep.host,
        ep.http_port,
        "GET",
        &path,
        &[],
        None,
        None,
        "",
        &ep.host_header,
        timeout_ms,
        MAX_RESPONSE_BYTES,
        None,
    )
    .await
    .map(|res| res.http_status == 200)
    .unwrap_or(false)
}

/// Parses a GameStream `/applist` XML body.
pub fn parse_app_list_xml(xml: &str) -> Result<Vec<RemoteApp>, GameStreamError> {
    let root = parse_root_xml(xml)?;
    if root.status_code != 200 {
        let msg = if root.status_message.is_empty() {
            format!("applist returned status {}", root.status_code)
        } else {
            root.status_message
        };
        return Err(GameStreamError::message(msg).with_status(root.status_code));
    }
    let pat = xml_patterns();
    let mut apps = Vec::new();
    for cap in pat.app.captures_iter(&root.inner) {
        let block = &cap[1];
        let Some(id_cap) = pat.id_tag.captures(block) else {
            continue;
        };
        let id_str = id_cap[1].trim();
        let Ok(id) = id_str.parse::<i64>() else {
            continue;
        };
        let title = pat
            .title_tag
            .captures(block)
            .map(|c| decode_xml_entities(c[1].trim()))
            .filter(|s| !s.is_empty())
            .unwrap_or_else(|| format!("App {id_str}"));
        let is_hdr = pat
            .hdr_tag
            .captures(block)
            .and_then(|c| c[1].trim().parse::<u32>().ok())
            .unwrap_or(0)
            == 1;
        apps.push(RemoteApp {
            id,
            title,
            is_hdr_supported: is_hdr,
        });
    }
    Ok(apps)
}

/// Fetches the remote host's GameStream app list over mTLS HTTPS.
pub async fn fetch_app_list(
    endpoint: &GameStreamEndpoint,
    identity: &ClientIdentity,
    timeout_ms: u64,
    abort: Option<watch::Receiver<bool>>,
) -> Result<Vec<RemoteApp>, GameStreamError> {
    let ep = endpoint.normalized()?;
    let path = format!(
        "/applist?{}",
        build_query(&[
            ("uniqueid", identity.unique_id.clone()),
            ("uuid", Uuid::new_v4().to_string()),
        ])
    );
    let res = request_gamestream(
        true,
        &ep.host,
        ep.https_port,
        "GET",
        &path,
        &[],
        None,
        Some(identity),
        &ep.server_cert_pem,
        &ep.host_header,
        timeout_ms,
        MAX_RESPONSE_BYTES,
        abort,
    )
    .await?;
    if res.http_status != 200 {
        return Err(GameStreamError::message(format!(
            "Failed to fetch app list (HTTP {}).",
            res.http_status
        ))
        .with_status(res.http_status));
    }
    parse_app_list_xml(&res.body)
}

/// Queries `/sidelantern/v1/stream-modes`, degrading gracefully on upstream Sunshine/GFE hosts.
pub async fn fetch_stream_modes(
    endpoint: &GameStreamEndpoint,
    identity: &ClientIdentity,
    timeout_ms: u64,
    abort: Option<watch::Receiver<bool>>,
) -> StreamModesInfo {
    let Ok(ep) = endpoint.normalized() else {
        return StreamModesInfo::fallback_primary_only();
    };
    let path = format!(
        "/sidelantern/v1/stream-modes?{}",
        build_query(&[
            ("uniqueid", identity.unique_id.clone()),
            ("uuid", Uuid::new_v4().to_string()),
        ])
    );
    let Ok(res) = request_gamestream(
        true,
        &ep.host,
        ep.https_port,
        "GET",
        &path,
        &[],
        None,
        Some(identity),
        &ep.server_cert_pem,
        &ep.host_header,
        timeout_ms,
        MAX_RESPONSE_BYTES,
        abort,
    )
    .await
    else {
        return StreamModesInfo::fallback_primary_only();
    };
    if res.http_status == 404 {
        return StreamModesInfo::fallback_primary_only();
    }
    let Ok(root) = parse_root_xml(&res.body) else {
        return StreamModesInfo::fallback_primary_only();
    };
    if root.status_code != 200 {
        return StreamModesInfo::fallback_primary_only();
    }
    let mut modes = Vec::new();
    for cap in xml_patterns().mode.captures_iter(&root.inner) {
        let attrs = parse_attributes(&cap[1]);
        let Some(id) = attrs.get("id").filter(|s| !s.is_empty()).cloned() else {
            continue;
        };
        let available = matches!(
            attrs.get("available").map(String::as_str),
            Some("1") | Some("true")
        );
        let reason = attrs.get("reason").cloned().unwrap_or_default();
        modes.push(StreamModeEntry {
            id,
            available,
            reason,
        });
    }
    let parse_u32 = |k: &str, default: u32| {
        root.attrs
            .get(k)
            .and_then(|s| s.parse::<u32>().ok())
            .unwrap_or(default)
    };
    StreamModesInfo {
        supported: true,
        version: parse_u32("version", 1).max(1),
        join_current: root.attrs.get("join_current").map(String::as_str) == Some("1"),
        manual_video_version: parse_u32("manual_video_version", 0),
        clipboard_version: parse_u32("clipboard_version", 0),
        clipboard_enabled: matches!(
            root.attrs.get("clipboard_enabled").map(String::as_str),
            Some("1") | Some("true")
        ),
        modes: if modes.is_empty() {
            StreamModesInfo::fallback_primary_only().modes
        } else {
            modes
        },
    }
}

/// Normalizes `/sidelantern/v1/clipboard` responses (converts pairing-challenge XML HTTP 200 to 401).
pub fn normalize_clipboard_http_response(http_status: u16, body: &str) -> ClipboardHttpResponse {
    if http_status == 304 {
        return ClipboardHttpResponse {
            http_status: 304,
            data: None,
        };
    }
    let parsed: Option<Value> = serde_json::from_str::<Value>(body)
        .ok()
        .filter(|v| v.is_object());
    if http_status == 200 && parsed.is_none() && body.contains("<root") {
        if let Ok(root) = parse_root_xml(body) {
            if root.status_code == 401 {
                return ClipboardHttpResponse {
                    http_status: 401,
                    data: Some(serde_json::json!({ "error": "device_not_paired" })),
                };
            }
        }
    }
    ClipboardHttpResponse {
        http_status,
        data: parsed,
    }
}

/// Sends `GET /sidelantern/v1/clipboard`.
pub async fn fetch_clipboard(
    endpoint: &GameStreamEndpoint,
    identity: &ClientIdentity,
    since: Option<u64>,
    meta_only: bool,
    timeout_ms: u64,
    abort: Option<watch::Receiver<bool>>,
) -> Result<ClipboardHttpResponse, GameStreamError> {
    let ep = endpoint.normalized()?;
    let mut params = Vec::new();
    if let Some(rev) = since {
        params.push(("since", rev.to_string()));
    }
    if meta_only {
        params.push(("meta_only", "1".to_owned()));
    }
    let path = if params.is_empty() {
        "/sidelantern/v1/clipboard".to_owned()
    } else {
        format!("/sidelantern/v1/clipboard?{}", build_query(&params))
    };
    let res = request_gamestream(
        true,
        &ep.host,
        ep.https_port,
        "GET",
        &path,
        &[],
        None,
        Some(identity),
        &ep.server_cert_pem,
        &ep.host_header,
        timeout_ms,
        MAX_CLIPBOARD_RESPONSE_BYTES,
        abort,
    )
    .await?;
    Ok(normalize_clipboard_http_response(res.http_status, &res.body))
}

/// Sends `PUT /sidelantern/v1/clipboard`.
pub async fn push_clipboard(
    endpoint: &GameStreamEndpoint,
    identity: &ClientIdentity,
    text: &str,
    timeout_ms: u64,
    abort: Option<watch::Receiver<bool>>,
) -> Result<ClipboardHttpResponse, GameStreamError> {
    let ep = endpoint.normalized()?;
    let payload = serde_json::to_vec(&serde_json::json!({ "text": text }))
        .map_err(|e| GameStreamError::message(format!("Clipboard JSON serialize failed: {e}")))?;
    let res = request_gamestream(
        true,
        &ep.host,
        ep.https_port,
        "PUT",
        "/sidelantern/v1/clipboard",
        &[("Content-Type", "application/json; charset=utf-8")],
        Some(&payload),
        Some(identity),
        &ep.server_cert_pem,
        &ep.host_header,
        timeout_ms,
        MAX_RESPONSE_BYTES,
        abort,
    )
    .await?;
    Ok(normalize_clipboard_http_response(res.http_status, &res.body))
}

async fn start_or_resume_app(
    verb: &str,
    endpoint: &GameStreamEndpoint,
    identity: &ClientIdentity,
    app_id: i64,
    opts: &LaunchOptions,
) -> Result<StreamSession, GameStreamError> {
    if app_id <= 0 {
        return Err(GameStreamError::message(
            "A valid positive appId is required to launch a stream.",
        ));
    }
    let ep = endpoint.normalized()?;
    let mut ri_key = [0u8; 16];
    OsRng.fill_bytes(&mut ri_key);
    let ri_key_hex = hex::encode_upper(ri_key);
    let ri_key_id = (OsRng.next_u32() & 0x7fff_fffe).max(1);

    let mut params = vec![
        ("uniqueid", identity.unique_id.clone()),
        ("uuid", Uuid::new_v4().to_string()),
        ("appid", app_id.to_string()),
        ("mode", format!("{}x{}x{}", opts.width, opts.height, opts.fps)),
        ("additionalStates", "1".to_owned()),
        ("sops", if opts.sops { "1" } else { "0" }.to_owned()),
        ("rikey", ri_key_hex.clone()),
        ("rikeyid", ri_key_id.to_string()),
        (
            "localAudioPlayMode",
            if opts.host_audio { "1" } else { "0" }.to_owned(),
        ),
        ("surroundAudioInfo", opts.surround_audio_info.to_string()),
        ("remoteControllersBitmap", "0".to_owned()),
        ("gcmap", "0".to_owned()),
        ("gcpersist", "0".to_owned()),
        ("corever", "1".to_owned()),
    ];
    if opts.use_sidelantern_mode {
        if let Some(mode) = opts.display_mode.as_deref() {
            if matches!(mode, "primary" | "secondary" | "extend") {
                params.push(("sidelantern_mode", mode.to_owned()));
            }
        }
    }
    if opts.manual_video {
        params.push(("sidelantern_manual_video", "1".to_owned()));
    }
    if opts.hdr {
        params.push(("hdrMode", "1".to_owned()));
    }

    let path = format!("/{verb}?{}", build_query(&params));
    let res = request_gamestream(
        true,
        &ep.host,
        ep.https_port,
        "GET",
        &path,
        &[],
        None,
        Some(identity),
        &ep.server_cert_pem,
        &ep.host_header,
        20_000,
        MAX_RESPONSE_BYTES,
        None,
    )
    .await?;
    let root = parse_root_xml(&res.body)?;
    if root.status_code != 200 {
        let reason = root.tags.get("sidelantern_reason").cloned();
        let msg = if root.status_message.is_empty() {
            format!("{verb} failed with status {}", root.status_code)
        } else {
            root.status_message
        };
        return Err(GameStreamError::message(msg)
            .with_status(root.status_code)
            .with_reason(reason));
    }
    let session_url = root
        .tags
        .get("sessionUrl0")
        .filter(|s| !s.is_empty())
        .cloned()
        .ok_or_else(|| {
            GameStreamError::message(format!("{verb} response did not include sessionUrl0."))
        })?;
    Ok(StreamSession {
        session_url,
        ri_key_hex,
        ri_key_id,
        app_id,
        width: opts.width,
        height: opts.height,
        fps: opts.fps,
        bitrate_kbps: opts.bitrate_kbps,
    })
}

/// Launches a remote GameStream app.
pub async fn launch_app(
    endpoint: &GameStreamEndpoint,
    identity: &ClientIdentity,
    app_id: i64,
    opts: &LaunchOptions,
) -> Result<StreamSession, GameStreamError> {
    start_or_resume_app("launch", endpoint, identity, app_id, opts).await
}

/// Resumes a running remote GameStream app.
pub async fn resume_app(
    endpoint: &GameStreamEndpoint,
    identity: &ClientIdentity,
    app_id: i64,
    opts: &LaunchOptions,
) -> Result<StreamSession, GameStreamError> {
    start_or_resume_app("resume", endpoint, identity, app_id, opts).await
}

/// Cancels the active remote GameStream session.
pub async fn cancel_app(
    endpoint: &GameStreamEndpoint,
    identity: &ClientIdentity,
    timeout_ms: u64,
) -> Result<bool, GameStreamError> {
    let ep = endpoint.normalized()?;
    let path = format!(
        "/cancel?{}",
        build_query(&[
            ("uniqueid", identity.unique_id.clone()),
            ("uuid", Uuid::new_v4().to_string()),
        ])
    );
    let res = request_gamestream(
        true,
        &ep.host,
        ep.https_port,
        "GET",
        &path,
        &[],
        None,
        Some(identity),
        &ep.server_cert_pem,
        &ep.host_header,
        timeout_ms,
        MAX_RESPONSE_BYTES,
        None,
    )
    .await?;
    let root = parse_root_xml(&res.body)?;
    if root.status_code != 200 {
        let msg = if root.status_message.is_empty() {
            format!("cancel returned status {}", root.status_code)
        } else {
            root.status_message
        };
        return Err(GameStreamError::message(msg).with_status(root.status_code));
    }
    Ok(root.tags.get("cancel").map(String::as_str) == Some("1"))
}

fn pick_default_desktop_app(apps: &[RemoteApp]) -> Option<&RemoteApp> {
    apps.iter()
        .find(|a| a.title.to_ascii_lowercase().contains("desktop"))
        .or_else(|| apps.first())
}

fn find_app_title(apps: &[RemoteApp], app_id: i64) -> String {
    apps.iter()
        .find(|a| a.id == app_id)
        .map(|a| a.title.trim().to_owned())
        .unwrap_or_default()
}

/// Orchestrates `/launch`, `/resume`, and `/cancel` matching Electron's `startOrResumeStreamSession`.
pub async fn start_or_resume_stream_session(
    endpoint: &GameStreamEndpoint,
    identity: &ClientIdentity,
    server_info: &ServerInfo,
    opts: &LaunchOptions,
) -> Result<StartedStreamPlan, GameStreamError> {
    let current_game = server_info.current_game as i64;
    let explicit_app_id = opts.app_id.filter(|&id| id > 0);
    let requested_title = opts.app_title.clone().unwrap_or_default();

    if explicit_app_id.is_none() {
        if current_game > 0 {
            let apps = fetch_app_list(endpoint, identity, 8_000, None).await.ok();
            let running_title = apps
                .as_deref()
                .map(|a| find_app_title(a, current_game))
                .filter(|s| !s.is_empty())
                .unwrap_or_else(|| requested_title.clone());
            match resume_app(endpoint, identity, current_game, opts).await {
                Ok(session) => {
                    return Ok(StartedStreamPlan {
                        session,
                        app_id: current_game,
                        app_title: running_title,
                        action: "resume",
                        cancelled_previous: false,
                    });
                }
                Err(err) if err.is_no_running_app() => {
                    let apps = fetch_app_list(endpoint, identity, 8_000, None).await?;
                    let desktop = pick_default_desktop_app(&apps).ok_or_else(|| {
                        GameStreamError::message("远端主机没有可用的串流应用。")
                    })?;
                    let session = launch_app(endpoint, identity, desktop.id, opts).await?;
                    return Ok(StartedStreamPlan {
                        session,
                        app_id: desktop.id,
                        app_title: desktop.title.clone(),
                        action: "launch",
                        cancelled_previous: false,
                    });
                }
                Err(err) => return Err(err),
            }
        }

        let apps = fetch_app_list(endpoint, identity, 8_000, None).await?;
        let desktop = pick_default_desktop_app(&apps)
            .ok_or_else(|| GameStreamError::message("远端主机没有可用的串流应用。"))?;
        match launch_app(endpoint, identity, desktop.id, opts).await {
            Ok(session) => {
                return Ok(StartedStreamPlan {
                    session,
                    app_id: desktop.id,
                    app_title: desktop.title.clone(),
                    action: "launch",
                    cancelled_previous: false,
                });
            }
            Err(err) if err.is_app_already_running() => {
                let refreshed =
                    fetch_server_info(endpoint, Some(identity), 6_000, true, None).await?;
                let running_game = refreshed.current_game as i64;
                if running_game <= 0 {
                    return Err(err);
                }
                let running_title = find_app_title(&apps, running_game);
                let session = resume_app(endpoint, identity, running_game, opts).await?;
                return Ok(StartedStreamPlan {
                    session,
                    app_id: running_game,
                    app_title: if running_title.is_empty() {
                        requested_title
                    } else {
                        running_title
                    },
                    action: "resume",
                    cancelled_previous: false,
                });
            }
            Err(err) => return Err(err),
        }
    }

    let req_app_id = explicit_app_id.unwrap();
    if current_game == req_app_id {
        match resume_app(endpoint, identity, req_app_id, opts).await {
            Ok(session) => {
                return Ok(StartedStreamPlan {
                    session,
                    app_id: req_app_id,
                    app_title: requested_title,
                    action: "resume",
                    cancelled_previous: false,
                });
            }
            Err(err) if err.is_no_running_app() => {
                let session = launch_app(endpoint, identity, req_app_id, opts).await?;
                return Ok(StartedStreamPlan {
                    session,
                    app_id: req_app_id,
                    app_title: requested_title,
                    action: "launch",
                    cancelled_previous: false,
                });
            }
            Err(err) => return Err(err),
        }
    }

    let mut cancelled_previous = false;
    if current_game > 0 && current_game != req_app_id {
        let cancelled = cancel_app(endpoint, identity, 15_000).await?;
        if !cancelled {
            return Err(GameStreamError::message(
                "Failed to stop the currently running app on the remote host.",
            ));
        }
        cancelled_previous = true;
    }

    let session = launch_app(endpoint, identity, req_app_id, opts).await?;
    Ok(StartedStreamPlan {
        session,
        app_id: req_app_id,
        app_title: requested_title,
        action: "launch",
        cancelled_previous,
    })
}

/// Rewrites an RTSP URL to target a local overlay forwarding port on `127.0.0.1`.
pub fn rewrite_rtsp_for_loopback(session_url: &str, local_rtsp_port: u16) -> String {
    if local_rtsp_port == 0 {
        return session_url.to_owned();
    }
    let Ok(mut parsed) = url::Url::parse(session_url) else {
        return session_url.to_owned();
    };
    let _ = parsed.set_host(Some("127.0.0.1"));
    let _ = parsed.set_port(Some(local_rtsp_port));
    parsed.to_string()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_serverinfo_applist_and_entities() {
        let server_xml = r#"<?xml version="1.0" encoding="utf-8"?>
<root status_code="200">
  <hostname>Studio &amp; Lab</hostname>
  <uniqueid>0123456789ABCDEF</uniqueid>
  <state>SUNSHINE_SERVER_FREE</state>
  <PairStatus>1</PairStatus>
  <appversion>7.1.431.-1</appversion>
  <GfeVersion>3.23.0.74</GfeVersion>
  <HttpsPort>47984</HttpsPort>
  <ExternalPort>47989</ExternalPort>
  <currentgame>42</currentgame>
  <HostPlatform>macOS</HostPlatform>
  <manual_video_version>2</manual_video_version>
</root>"#;
        let info = parse_server_info_xml(server_xml).unwrap();
        assert_eq!(info.hostname, "Studio & Lab");
        assert!(info.pair_status);
        assert_eq!(info.https_port, 47984);
        assert_eq!(info.current_game, 42);
        assert_eq!(info.host_platform, "macos");
        assert_eq!(info.manual_video_version, 2);

        let app_xml = r#"<root status_code="200">
  <App><ID>1</ID><AppTitle>Desktop &lt;Main&gt;</AppTitle><IsHdrSupported>1</IsHdrSupported></App>
  <App><ID>2</ID><AppTitle>Steam</AppTitle><IsHdrSupported>0</IsHdrSupported></App>
</root>"#;
        let apps = parse_app_list_xml(app_xml).unwrap();
        assert_eq!(apps.len(), 2);
        assert_eq!(apps[0].title, "Desktop <Main>");
        assert!(apps[0].is_hdr_supported);
        assert!(!apps[1].is_hdr_supported);
    }

    #[test]
    fn roundtrips_aes128_ecb_and_normalizes_clipboard_401_xml() {
        let key = gen_aes_key(b"0123456789abcdef", "4829");
        let plaintext = b"sidelantern-test"; // 16 bytes
        let enc = aes128_ecb_encrypt(&key, plaintext).unwrap();
        assert_ne!(enc, plaintext);
        let dec = aes128_ecb_decrypt(&key, &enc).unwrap();
        assert_eq!(dec, plaintext);

        let unauth_xml = r#"<root status_code="401" status_message="Device not paired"/>"#;
        let norm = normalize_clipboard_http_response(200, unauth_xml);
        assert_eq!(norm.http_status, 401);
        assert_eq!(
            norm.data.and_then(|v| v.get("error").and_then(Value::as_str).map(str::to_owned)),
            Some("device_not_paired".to_owned())
        );

        let not_mod = normalize_clipboard_http_response(304, "");
        assert_eq!(not_mod.http_status, 304);
        assert!(not_mod.data.is_none());
    }

    #[test]
    fn rewrites_rtsp_url_for_loopback_forwarding() {
        let rewritten = rewrite_rtsp_for_loopback("rtspenc://100.64.0.2:48010/session", 54321);
        assert_eq!(rewritten, "rtspenc://127.0.0.1:54321/session");
    }

    #[tokio::test]
    async fn distinguishes_empty_eof_from_malformed_http_response() {
        let (client, server) = tokio::io::duplex(256);
        let server_task = tokio::spawn(async move {
            let (mut reader, writer) = tokio::io::split(server);
            let mut buf = [0u8; 256];
            let _ = reader.read(&mut buf).await;
            drop(writer);
        });
        let err = exchange_http1(client, "127.0.0.1:47989", "GET", "/serverinfo", &[], None, 4096)
            .await
            .err()
            .expect("empty EOF must fail");
        server_task.await.unwrap();
        assert_eq!(err.code.as_deref(), Some("HOST_EMPTY_RESPONSE"));
        assert!(
            err.message.contains("restarting or unreachable"),
            "unexpected message: {}",
            err.message
        );

        let (client2, server2) = tokio::io::duplex(256);
        let server_task2 = tokio::spawn(async move {
            let (mut reader, mut writer) = tokio::io::split(server2);
            let mut buf = [0u8; 256];
            let _ = reader.read(&mut buf).await;
            let _ = writer.write_all(b"NOT_HTTP_NO_HEADERS").await;
        });
        let err2 = exchange_http1(client2, "127.0.0.1:47989", "GET", "/serverinfo", &[], None, 4096)
            .await
            .err()
            .expect("malformed bytes must fail");
        server_task2.await.unwrap();
        assert_eq!(err2.code, None);
        assert_eq!(err2.message, "Malformed HTTP response from host.");

        struct UnexpectedEofStream;
        impl AsyncRead for UnexpectedEofStream {
            fn poll_read(
                self: std::pin::Pin<&mut Self>,
                _cx: &mut std::task::Context<'_>,
                _buf: &mut tokio::io::ReadBuf<'_>,
            ) -> std::task::Poll<std::io::Result<()>> {
                std::task::Poll::Ready(Err(std::io::Error::new(
                    std::io::ErrorKind::UnexpectedEof,
                    "tls close without notify",
                )))
            }
        }
        impl AsyncWrite for UnexpectedEofStream {
            fn poll_write(
                self: std::pin::Pin<&mut Self>,
                _cx: &mut std::task::Context<'_>,
                buf: &[u8],
            ) -> std::task::Poll<std::io::Result<usize>> {
                std::task::Poll::Ready(Ok(buf.len()))
            }
            fn poll_flush(
                self: std::pin::Pin<&mut Self>,
                _cx: &mut std::task::Context<'_>,
            ) -> std::task::Poll<std::io::Result<()>> {
                std::task::Poll::Ready(Ok(()))
            }
            fn poll_shutdown(
                self: std::pin::Pin<&mut Self>,
                _cx: &mut std::task::Context<'_>,
            ) -> std::task::Poll<std::io::Result<()>> {
                std::task::Poll::Ready(Ok(()))
            }
        }
        let err3 = exchange_http1(
            UnexpectedEofStream,
            "127.0.0.1:47984",
            "GET",
            "/serverinfo",
            &[],
            None,
            4096,
        )
        .await
        .err()
        .expect("empty UnexpectedEof must fail");
        assert_eq!(err3.code.as_deref(), Some("HOST_EMPTY_RESPONSE"));
    }
}
