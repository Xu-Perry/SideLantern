//! Client TLS identity generation, validation, and Electron-compatible persistence.
//!
//! Mirrors `desktop/lib/client-identity.cjs`. Stores:
//! - `<data_dir>/client/client.pem` (X.509v3 self-signed certificate, `sha256WithRSAEncryption`)
//! - `<data_dir>/client/client.key` (PKCS#8 RSA-2048 private key, mode `0600` on Unix)
//! - `<data_dir>/client/identity.json` (`{ "uniqueId": "<16 hex>" }`, mode `0600` on Unix)
//!
//! Because the file layout and format match Electron byte-for-byte, existing paired users
//! upgrade seamlessly without re-pairing.

use crate::preferences::write_file_atomic;
use base64::engine::general_purpose::STANDARD as BASE64_STANDARD;
use base64::Engine;
use chrono::{Datelike, Duration, Timelike, Utc};
use rand::rngs::OsRng;
use rand::RngCore;
use rsa::pkcs8::{DecodePrivateKey, EncodePrivateKey, EncodePublicKey, LineEnding};
use rsa::{Pkcs1v15Sign, RsaPrivateKey, RsaPublicKey};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::fs;
use std::path::{Path, PathBuf};

/// Expected hex length of `uniqueId` (8 random bytes).
pub const UNIQUE_ID_HEX_LENGTH: usize = 16;

/// DER `DigestInfo` prefix for SHA-256 (RFC 8017 Section 9.2).
pub const SHA256_DIGEST_INFO_PREFIX: [u8; 19] = [
    0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01,
    0x05, 0x00, 0x04, 0x20,
];

/// Persisted metadata payload in `<data_dir>/client/identity.json`.
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct IdentityMeta {
    unique_id: String,
}

/// Client TLS identity used for mTLS GameStream connections and PIN pairing.
#[derive(Debug, Clone)]
pub struct ClientIdentity {
    pub cert_pem: String,
    pub key_pem: String,
    pub unique_id: String,
    pub cert_signature: Vec<u8>,
    pub cert_file: PathBuf,
    pub key_file: PathBuf,
}

/// Signs `message` with PKCS#1 v1.5 RSA-SHA256 using `key_pem`.
pub fn rsa_sha256_sign(key_pem: &str, message: &[u8]) -> Result<Vec<u8>, String> {
    let private_key = RsaPrivateKey::from_pkcs8_pem(key_pem)
        .map_err(|e| format!("Invalid PKCS#8 RSA private key: {e}"))?;
    let digest = Sha256::digest(message);
    let mut digest_info = Vec::with_capacity(SHA256_DIGEST_INFO_PREFIX.len() + digest.len());
    digest_info.extend_from_slice(&SHA256_DIGEST_INFO_PREFIX);
    digest_info.extend_from_slice(&digest);
    private_key
        .sign(Pkcs1v15Sign::new_unprefixed(), &digest_info)
        .map_err(|e| format!("RSA-SHA256 sign failed: {e}"))
}

/// Verifies a PKCS#1 v1.5 RSA-SHA256 signature against an X.509 certificate's public key.
pub fn rsa_sha256_verify_cert(cert_pem_or_der: &[u8], message: &[u8], sig: &[u8]) -> Result<bool, String> {
    let spki_der = extract_x509_spki_der(cert_pem_or_der)?;
    let pub_key = <RsaPublicKey as rsa::pkcs8::DecodePublicKey>::from_public_key_der(&spki_der)
        .map_err(|e| format!("Invalid RSA public key in certificate: {e}"))?;
    let digest = Sha256::digest(message);
    let mut digest_info = Vec::with_capacity(SHA256_DIGEST_INFO_PREFIX.len() + digest.len());
    digest_info.extend_from_slice(&SHA256_DIGEST_INFO_PREFIX);
    digest_info.extend_from_slice(&digest);
    Ok(pub_key
        .verify(Pkcs1v15Sign::new_unprefixed(), &digest_info, sig)
        .is_ok())
}

fn der_length(length: usize) -> Vec<u8> {
    if length < 0x80 {
        return vec![length as u8];
    }
    let mut bytes = Vec::new();
    let mut remaining = length;
    while remaining > 0 {
        bytes.push((remaining & 0xff) as u8);
        remaining >>= 8;
    }
    bytes.reverse();
    let mut out = Vec::with_capacity(1 + bytes.len());
    out.push(0x80 | (bytes.len() as u8));
    out.extend_from_slice(&bytes);
    out
}

fn der_node(tag: u8, content: &[u8]) -> Vec<u8> {
    let len = der_length(content.len());
    let mut out = Vec::with_capacity(1 + len.len() + content.len());
    out.push(tag);
    out.extend_from_slice(&len);
    out.extend_from_slice(content);
    out
}

fn der_concat(items: &[&[u8]]) -> Vec<u8> {
    let total: usize = items.iter().map(|s| s.len()).sum();
    let mut out = Vec::with_capacity(total);
    for item in items {
        out.extend_from_slice(item);
    }
    out
}

fn der_sequence(items: &[&[u8]]) -> Vec<u8> {
    der_node(0x30, &der_concat(items))
}

fn der_set(items: &[&[u8]]) -> Vec<u8> {
    der_node(0x31, &der_concat(items))
}

fn der_explicit(tag_number: u8, inner: &[u8]) -> Vec<u8> {
    der_node(0xa0 | (tag_number & 0x1f), inner)
}

fn der_integer(raw: &[u8]) -> Vec<u8> {
    let mut start = 0;
    while start + 1 < raw.len() && raw[start] == 0 {
        start += 1;
    }
    let slice = &raw[start..];
    if slice.is_empty() {
        return der_node(0x02, &[0x00]);
    }
    if (slice[0] & 0x80) != 0 {
        let mut padded = Vec::with_capacity(1 + slice.len());
        padded.push(0x00);
        padded.extend_from_slice(slice);
        der_node(0x02, &padded)
    } else {
        der_node(0x02, slice)
    }
}

fn der_bit_string(bytes: &[u8]) -> Vec<u8> {
    let mut content = Vec::with_capacity(1 + bytes.len());
    content.push(0x00);
    content.extend_from_slice(bytes);
    der_node(0x03, &content)
}

fn der_null() -> [u8; 2] {
    [0x05, 0x00]
}

fn der_oid(oid: &str) -> Result<Vec<u8>, String> {
    let parts: Result<Vec<u32>, _> = oid.split('.').map(str::parse::<u32>).collect();
    let parts = parts.map_err(|_| format!("Invalid OID: {oid}"))?;
    if parts.len() < 2 {
        return Err(format!("Invalid OID: {oid}"));
    }
    let mut encoded = vec![(parts[0] * 40 + parts[1]) as u8];
    for &part in &parts[2..] {
        if part == 0 {
            encoded.push(0);
            continue;
        }
        let mut val = part;
        let mut base128 = Vec::new();
        while val > 0 {
            base128.push((val & 0x7f) as u8);
            val >>= 7;
        }
        base128.reverse();
        let last = base128.len() - 1;
        for b in &mut base128[..last] {
            *b |= 0x80;
        }
        encoded.extend_from_slice(&base128);
    }
    Ok(der_node(0x06, &encoded))
}

fn der_utf8_string(text: &str) -> Vec<u8> {
    der_node(0x0c, text.as_bytes())
}

fn der_time(dt: chrono::DateTime<Utc>) -> Vec<u8> {
    let year = dt.year();
    let rest = format!(
        "{:02}{:02}{:02}{:02}{:02}Z",
        dt.month(),
        dt.day(),
        dt.hour(),
        dt.minute(),
        dt.second()
    );
    if (1950..=2049).contains(&year) {
        let s = format!("{:02}{rest}", year % 100);
        der_node(0x17, s.as_bytes())
    } else {
        let s = format!("{year:04}{rest}");
        der_node(0x18, s.as_bytes())
    }
}

fn der_name_cn(common_name: &str) -> Result<Vec<u8>, String> {
    let cn_oid = der_oid("2.5.4.3")?;
    let cn_val = der_utf8_string(common_name);
    let rdn_attr = der_sequence(&[&cn_oid, &cn_val]);
    let rdn = der_set(&[&rdn_attr]);
    Ok(der_sequence(&[&rdn]))
}

/// Encodes DER bytes into a standard 64-column PEM block with trailing newline.
pub fn der_to_pem(der: &[u8], label: &str) -> String {
    let b64 = BASE64_STANDARD.encode(der);
    let mut out = String::with_capacity(b64.len() + label.len() * 2 + 48);
    out.push_str("-----BEGIN ");
    out.push_str(label);
    out.push_str("-----\n");
    for chunk in b64.as_bytes().chunks(64) {
        if let Ok(line) = std::str::from_utf8(chunk) {
            out.push_str(line);
            out.push('\n');
        }
    }
    out.push_str("-----END ");
    out.push_str(label);
    out.push_str("-----\n");
    out
}

/// Decodes a PEM block (or returns raw bytes if already DER) into DER bytes.
pub fn pem_to_der(pem_or_der: &[u8]) -> Result<Vec<u8>, String> {
    if let Ok(text) = std::str::from_utf8(pem_or_der) {
        if text.contains("-----BEGIN ") {
            let mut body = String::with_capacity(text.len());
            for line in text.lines() {
                let trimmed = line.trim();
                if trimmed.is_empty()
                    || trimmed.starts_with("-----BEGIN ")
                    || trimmed.starts_with("-----END ")
                {
                    continue;
                }
                body.push_str(trimmed);
            }
            if body.is_empty() {
                return Err("Empty PEM certificate.".to_owned());
            }
            return BASE64_STANDARD
                .decode(body.as_bytes())
                .map_err(|e| format!("Invalid base64 in PEM: {e}"));
        }
    }
    if pem_or_der.is_empty() {
        return Err("Empty DER certificate.".to_owned());
    }
    Ok(pem_or_der.to_vec())
}

struct DerElement<'a> {
    tag: u8,
    content_start: usize,
    content_end: usize,
    next_offset: usize,
    content: &'a [u8],
}

fn read_der_element(buf: &[u8], offset: usize) -> Result<DerElement<'_>, String> {
    if offset >= buf.len() {
        return Err("Unexpected end of DER data.".to_owned());
    }
    let tag = buf[offset];
    let mut cursor = offset + 1;
    if cursor >= buf.len() {
        return Err("Truncated DER length.".to_owned());
    }
    let first_len = buf[cursor];
    cursor += 1;
    let length = if (first_len & 0x80) == 0 {
        usize::from(first_len)
    } else {
        let count = usize::from(first_len & 0x7f);
        if count == 0 || count > 4 || cursor + count > buf.len() {
            return Err("Invalid DER length encoding.".to_owned());
        }
        let mut val = 0usize;
        for _ in 0..count {
            val = (val << 8) | usize::from(buf[cursor]);
            cursor += 1;
        }
        val
    };
    if cursor + length > buf.len() {
        return Err("DER element exceeds buffer length.".to_owned());
    }
    Ok(DerElement {
        tag,
        content_start: cursor,
        content_end: cursor + length,
        next_offset: cursor + length,
        content: &buf[cursor..cursor + length],
    })
}

/// Extracts the raw X.509 certificate signature bytes (matching OpenSSL `X509_get0_signature`).
pub fn extract_x509_signature_bytes(pem_or_der: &[u8]) -> Result<Vec<u8>, String> {
    let der = pem_to_der(pem_or_der)?;
    let cert_seq = read_der_element(&der, 0)?;
    if cert_seq.tag != 0x30 {
        return Err("X.509 certificate must start with SEQUENCE.".to_owned());
    }
    let tbs = read_der_element(&der, cert_seq.content_start)?;
    let sig_alg = read_der_element(&der, tbs.next_offset)?;
    let sig_bit_string = read_der_element(&der, sig_alg.next_offset)?;
    if sig_bit_string.tag != 0x03
        || sig_bit_string.content.len() < 2
        || sig_bit_string.content[0] != 0x00
    {
        return Err("Invalid X.509 signatureValue BIT STRING.".to_owned());
    }
    Ok(sig_bit_string.content[1..].to_vec())
}

/// Extracts the DER-encoded SubjectPublicKeyInfo (SPKI) bytes from an X.509 certificate.
pub fn extract_x509_spki_der(pem_or_der: &[u8]) -> Result<Vec<u8>, String> {
    let der = pem_to_der(pem_or_der)?;
    let cert_seq = read_der_element(&der, 0)?;
    if cert_seq.tag != 0x30 {
        return Err("X.509 certificate must start with SEQUENCE.".to_owned());
    }
    let tbs = read_der_element(&der, cert_seq.content_start)?;
    let mut cursor = tbs.content_start;
    let first = read_der_element(&der, cursor)?;
    // Optional explicit [0] version tag.
    if first.tag == 0xa0 {
        cursor = first.next_offset;
    }
    // Skip serial, signature, issuer, validity, subject (5 elements).
    for _ in 0..5 {
        let elem = read_der_element(&der, cursor)?;
        if elem.next_offset > tbs.content_end {
            return Err("Truncated X.509 TBSCertificate.".to_owned());
        }
        cursor = elem.next_offset;
    }
    let spki = read_der_element(&der, cursor)?;
    if spki.tag != 0x30 || spki.next_offset > tbs.content_end {
        return Err("Invalid X.509 SubjectPublicKeyInfo.".to_owned());
    }
    Ok(der[cursor..spki.next_offset].to_vec())
}

/// Normalizes line endings and trims whitespace around a PEM certificate.
pub fn normalize_cert_pem(pem: &str) -> String {
    pem.replace("\r\n", "\n").trim().to_owned()
}

/// Returns `true` when `value` is a 16-character hexadecimal `uniqueId`.
pub fn is_valid_unique_id(value: &str) -> bool {
    value.len() == UNIQUE_ID_HEX_LENGTH && value.bytes().all(|b| b.is_ascii_hexdigit())
}

/// Constant-time byte-slice equality check (returns `false` on length mismatch).
pub fn constant_time_eq(a: &[u8], b: &[u8]) -> bool {
    if a.len() != b.len() {
        return false;
    }
    let mut diff = 0u8;
    for (&x, &y) in a.iter().zip(b.iter()) {
        diff |= x ^ y;
    }
    diff == 0
}

/// Verifies that `cert_pem` and `key_pem` correspond to the same RSA key pair.
pub fn check_cert_matches_key(cert_pem: &str, key_pem: &str) -> Result<bool, String> {
    let private_key = RsaPrivateKey::from_pkcs8_pem(key_pem)
        .map_err(|e| format!("Invalid private key PEM: {e}"))?;
    let expected_spki = RsaPublicKey::from(&private_key)
        .to_public_key_der()
        .map_err(|e| format!("Failed to encode expected SPKI: {e}"))?;
    let actual_spki = extract_x509_spki_der(cert_pem.as_bytes())?;
    Ok(constant_time_eq(expected_spki.as_bytes(), &actual_spki))
}

/// Generates an RSA-2048 self-signed X.509v3 certificate, PKCS#8 private key, and `uniqueId`.
pub fn generate_self_signed_identity(
    common_name: &str,
    validity_years: i64,
) -> Result<ClientIdentity, String> {
    let cn = if common_name.trim().is_empty() {
        "SideLantern Desktop"
    } else {
        common_name.trim()
    };
    let mut rng = OsRng;
    let private_key = RsaPrivateKey::new(&mut rng, 2048)
        .map_err(|e| format!("Failed to generate RSA-2048 key: {e}"))?;
    let public_key = RsaPublicKey::from(&private_key);
    let spki_der = public_key
        .to_public_key_der()
        .map_err(|e| format!("Failed to encode SPKI: {e}"))?;

    // OID 1.2.840.113549.1.1.11 = sha256WithRSAEncryption
    let sig_alg_oid = der_oid("1.2.840.113549.1.1.11")?;
    let sig_alg = der_sequence(&[&sig_alg_oid, &der_null()]);

    let mut serial_bytes = [0u8; 8];
    rng.fill_bytes(&mut serial_bytes);
    serial_bytes[0] &= 0x7f;
    if serial_bytes.iter().all(|&b| b == 0) {
        serial_bytes[7] = 1;
    }

    let now = Utc::now();
    let not_before = now - Duration::days(1);
    let not_after = now + Duration::days(validity_years.max(1) * 365);

    let version_v3 = der_explicit(0, &der_integer(&[2]));
    let serial = der_integer(&serial_bytes);
    let name = der_name_cn(cn)?;
    let validity_seq = der_sequence(&[&der_time(not_before), &der_time(not_after)]);

    let tbs_certificate = der_sequence(&[
        &version_v3,
        &serial,
        &sig_alg,
        &name,
        &validity_seq,
        &name,
        spki_der.as_bytes(),
    ]);

    let key_pem = private_key
        .to_pkcs8_pem(LineEnding::LF)
        .map_err(|e| format!("Failed to encode private key PEM: {e}"))?
        .to_string();
    let signature = rsa_sha256_sign(&key_pem, &tbs_certificate)?;
    let sig_bits = der_bit_string(&signature);
    let cert_der = der_sequence(&[&tbs_certificate, &sig_alg, &sig_bits]);
    let cert_pem = der_to_pem(&cert_der, "CERTIFICATE");
    let cert_signature = extract_x509_signature_bytes(&cert_der)?;

    let mut uid_bytes = [0u8; UNIQUE_ID_HEX_LENGTH / 2];
    rng.fill_bytes(&mut uid_bytes);
    let unique_id = hex::encode(uid_bytes);

    Ok(ClientIdentity {
        cert_pem,
        key_pem,
        unique_id,
        cert_signature,
        cert_file: PathBuf::new(),
        key_file: PathBuf::new(),
    })
}

fn write_file_with_mode(path: &Path, content: &[u8], mode: u32) -> Result<(), String> {
    write_file_atomic(path, content)?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        let _ = fs::set_permissions(path, fs::Permissions::from_mode(mode));
    }
    #[cfg(not(unix))]
    let _ = mode;
    Ok(())
}

/// Loads an existing identity from `<data_directory>/client/` or generates and persists a new one.
///
/// Exact file paths match Electron (`client.pem`, `client.key`, `identity.json`) so existing
/// paired users upgrade seamlessly without re-pairing.
pub fn load_or_create_client_identity(data_directory: &Path) -> Result<ClientIdentity, String> {
    let client_dir = data_directory.join("client");
    let cert_file = client_dir.join("client.pem");
    let key_file = client_dir.join("client.key");
    let meta_file = client_dir.join("identity.json");

    if let (Ok(cert_pem), Ok(key_pem), Ok(meta_raw)) = (
        fs::read_to_string(&cert_file),
        fs::read_to_string(&key_file),
        fs::read_to_string(&meta_file),
    ) {
        if let Ok(meta) = serde_json::from_str::<IdentityMeta>(&meta_raw) {
            if is_valid_unique_id(&meta.unique_id)
                && check_cert_matches_key(&cert_pem, &key_pem).unwrap_or(false)
            {
                if let Ok(cert_signature) = extract_x509_signature_bytes(cert_pem.as_bytes()) {
                    return Ok(ClientIdentity {
                        cert_pem,
                        key_pem,
                        unique_id: meta.unique_id.to_ascii_lowercase(),
                        cert_signature,
                        cert_file,
                        key_file,
                    });
                }
            }
        }
    }

    fs::create_dir_all(&client_dir)
        .map_err(|e| format!("Failed to create client identity directory: {e}"))?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        let _ = fs::set_permissions(&client_dir, fs::Permissions::from_mode(0o700));
    }

    let mut fresh = generate_self_signed_identity("SideLantern Desktop", 20)?;
    fresh.cert_file = cert_file.clone();
    fresh.key_file = key_file.clone();

    let meta_json = serde_json::to_vec_pretty(&IdentityMeta {
        unique_id: fresh.unique_id.clone(),
    })
    .map_err(|e| format!("Failed to serialize identity metadata: {e}"))?;

    write_file_with_mode(&cert_file, fresh.cert_pem.as_bytes(), 0o644)?;
    write_file_with_mode(&key_file, fresh.key_pem.as_bytes(), 0o600)?;
    write_file_with_mode(&meta_file, &meta_json, 0o600)?;

    Ok(fresh)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{SystemTime, UNIX_EPOCH};

    fn temp_dir(label: &str) -> PathBuf {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-id-test-{label}-{nanos}"));
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn generates_valid_rsa_identity_and_verifies_signature() {
        let id = generate_self_signed_identity("SideLantern Test", 20).unwrap();
        assert!(id.cert_pem.starts_with("-----BEGIN CERTIFICATE-----\n"));
        assert!(id.key_pem.starts_with("-----BEGIN PRIVATE KEY-----\n"));
        assert!(is_valid_unique_id(&id.unique_id));
        assert_eq!(id.cert_signature.len(), 256);
        assert!(check_cert_matches_key(&id.cert_pem, &id.key_pem).unwrap());

        let msg = b"moonlight-pairing-secret";
        let sig = rsa_sha256_sign(&id.key_pem, msg).unwrap();
        assert!(rsa_sha256_verify_cert(id.cert_pem.as_bytes(), msg, &sig).unwrap());
        assert!(!rsa_sha256_verify_cert(id.cert_pem.as_bytes(), b"tampered", &sig).unwrap());
    }

    #[test]
    fn persists_and_reloads_electron_compatible_files() {
        let dir = temp_dir("persist");
        let first = load_or_create_client_identity(&dir).unwrap();
        assert!(dir.join("client/client.pem").exists());
        assert!(dir.join("client/client.key").exists());
        let meta: serde_json::Value =
            serde_json::from_str(&fs::read_to_string(dir.join("client/identity.json")).unwrap())
                .unwrap();
        assert_eq!(meta["uniqueId"].as_str(), Some(first.unique_id.as_str()));

        let reloaded = load_or_create_client_identity(&dir).unwrap();
        assert_eq!(reloaded.unique_id, first.unique_id);
        assert_eq!(reloaded.cert_pem, first.cert_pem);
        assert_eq!(reloaded.key_pem, first.key_pem);
        assert_eq!(reloaded.cert_signature, first.cert_signature);

        // Corrupt metadata triggers clean regeneration.
        fs::write(dir.join("client/identity.json"), r#"{"uniqueId":"bad"}"#).unwrap();
        let regenerated = load_or_create_client_identity(&dir).unwrap();
        assert!(is_valid_unique_id(&regenerated.unique_id));
        assert_ne!(regenerated.unique_id, first.unique_id);

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn rejects_invalid_unique_id_and_truncated_der() {
        assert!(!is_valid_unique_id("short"));
        assert!(!is_valid_unique_id("zzzzzzzzzzzzzzzz"));
        assert!(is_valid_unique_id("0123456789abcdef"));
        assert!(extract_x509_signature_bytes(b"\x30\x05\x01").is_err());
        assert!(pem_to_der(b"-----BEGIN CERTIFICATE-----\n-----END CERTIFICATE-----").is_err());
    }
}
