//! Isolated Sunshine profile setup, platform credential storage, and profile migration.
//!
//! Mirrors `desktop/lib/profile.cjs`, `desktop/lib/migration.cjs`,
//! `desktop/lib/macos-backup-storage.cjs`, and `desktop/lib/windows-backup-storage.cjs`.

use crate::preferences::write_file_atomic;
use crate::sunshine_config::{migrate_default_hostname, parse_sunshine_directive, sync_profile_port};
use base64::engine::general_purpose::{STANDARD as BASE64, URL_SAFE_NO_PAD as BASE64_URL};
use base64::Engine;
use ring::aead::{Aad, LessSafeKey, Nonce, UnboundKey, AES_256_GCM, NONCE_LEN};
use ring::rand::{SecureRandom, SystemRandom};
use rustls::pki_types::pem::PemObject;
use rustls::pki_types::{CertificateDer, PrivateKeyDer};
use rustls::sign::CertifiedKey;
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use std::collections::{HashMap, HashSet};
use std::fs;
use std::io::Write;
use std::path::{Component, Path, PathBuf};

/// UTF-8 prefix used by macOS local management secrets (shared with Electron).
pub const MAC_LOCAL_SECRET_PREFIX: &str = "sl-local-v1:";
/// Magic header for macOS `SLMB1` encrypted migration backups.
pub const MAC_BACKUP_MAGIC: &[u8] = b"SLMB1";
/// AAD / DPAPI entropy string shared with Electron migration backups.
pub const MIGRATION_AAD: &[u8] = b"SideLantern.Migration.1";
const KEY_BYTES: usize = 32;
const TAG_BYTES: usize = 16;
const MAX_BACKUP_BYTES: usize = 64 * 1024 * 1024;
const MAX_COVER_BYTES: usize = 4 * 1024 * 1024;
const MAX_TOTAL_COVER_BYTES: usize = 24 * 1024 * 1024;
const MAX_FILE_BYTES: usize = 8 * 1024 * 1024;
const PNG_SIGNATURE: &[u8] = &[0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a];

/// Errors returned by secret storage backends.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum SecretError {
    /// Signals that the stored secret blob must be rotated (e.g. legacy Electron OSCrypt blob).
    RotateSecret(String),
    /// Any other storage failure.
    Failed(String),
}

impl std::fmt::Display for SecretError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::RotateSecret(msg) | Self::Failed(msg) => f.write_str(msg),
        }
    }
}

/// Platform credential protection abstraction for `management.secret` / `management.dpapi`.
pub trait SecretStorage: Send + Sync {
    fn encrypt_string(&self, value: &str) -> Result<Vec<u8>, SecretError>;
    fn decrypt_string(&self, encrypted: &[u8]) -> Result<String, SecretError>;
}

/// macOS local secret storage reading/writing the existing `sl-local-v1:` format.
#[derive(Debug, Default, Clone, Copy)]
pub struct MacLocalSecretStorage;

impl SecretStorage for MacLocalSecretStorage {
    fn encrypt_string(&self, value: &str) -> Result<Vec<u8>, SecretError> {
        Ok(format!("{MAC_LOCAL_SECRET_PREFIX}{value}").into_bytes())
    }

    fn decrypt_string(&self, encrypted: &[u8]) -> Result<String, SecretError> {
        let text = std::str::from_utf8(encrypted)
            .map_err(|_| SecretError::RotateSecret("需要更新本地管理凭据格式。".to_owned()))?;
        let Some(secret) = text.strip_prefix(MAC_LOCAL_SECRET_PREFIX) else {
            return Err(SecretError::RotateSecret("需要更新本地管理凭据格式。".to_owned()));
        };
        Ok(secret.to_owned())
    }
}

/// Windows native DPAPI secret storage (`CryptProtectData` / `CryptUnprotectData`).
///
/// Undecryptable blobs (such as legacy Electron OSCrypt blobs) intentionally return
/// [`SecretError::RotateSecret`] so the host rotates management credentials without
/// losing paired clients or streaming applications.
#[cfg(target_os = "windows")]
#[derive(Debug, Default, Clone, Copy)]
pub struct WindowsDpapiSecretStorage;

#[cfg(target_os = "windows")]
fn dpapi_protect(data: &[u8], entropy: Option<&[u8]>) -> Result<Vec<u8>, SecretError> {
    use windows_sys::Win32::Foundation::LocalFree;
    use windows_sys::Win32::Security::Cryptography::{
        CryptProtectData, CRYPTPROTECT_UI_FORBIDDEN, CRYPT_INTEGER_BLOB,
    };

    let in_blob = CRYPT_INTEGER_BLOB {
        cbData: u32::try_from(data.len()).map_err(|_| SecretError::Failed("Data too large".to_owned()))?,
        pbData: data.as_ptr() as *mut u8,
    };
    let entropy_blob = match entropy {
        Some(e) => Some(CRYPT_INTEGER_BLOB {
            cbData: u32::try_from(e.len())
                .map_err(|_| SecretError::Failed("Entropy too large".to_owned()))?,
            pbData: e.as_ptr() as *mut u8,
        }),
        None => None,
    };
    let mut out_blob = CRYPT_INTEGER_BLOB {
        cbData: 0,
        pbData: std::ptr::null_mut(),
    };
    // SAFETY: Blobs point to valid buffers for the duration of the synchronous Win32 call.
    let ok = unsafe {
        CryptProtectData(
            &in_blob,
            std::ptr::null(),
            entropy_blob.as_ref().map_or(std::ptr::null(), |b| b),
            std::ptr::null_mut(),
            std::ptr::null(),
            CRYPTPROTECT_UI_FORBIDDEN,
            &mut out_blob,
        )
    };
    if ok == 0 || out_blob.pbData.is_null() {
        return Err(SecretError::Failed("Windows 无法保护本地管理凭据。".to_owned()));
    }
    let bytes = unsafe {
        let slice = std::slice::from_raw_parts(out_blob.pbData, out_blob.cbData as usize);
        let vec = slice.to_vec();
        LocalFree(out_blob.pbData as _);
        vec
    };
    Ok(bytes)
}

#[cfg(target_os = "windows")]
fn dpapi_unprotect(data: &[u8], entropy: Option<&[u8]>) -> Result<Vec<u8>, SecretError> {
    use windows_sys::Win32::Foundation::LocalFree;
    use windows_sys::Win32::Security::Cryptography::{
        CryptUnprotectData, CRYPTPROTECT_UI_FORBIDDEN, CRYPT_INTEGER_BLOB,
    };

    let in_blob = CRYPT_INTEGER_BLOB {
        cbData: u32::try_from(data.len())
            .map_err(|_| SecretError::RotateSecret("Data too large".to_owned()))?,
        pbData: data.as_ptr() as *mut u8,
    };
    let entropy_blob = match entropy {
        Some(e) => Some(CRYPT_INTEGER_BLOB {
            cbData: u32::try_from(e.len())
                .map_err(|_| SecretError::RotateSecret("Entropy too large".to_owned()))?,
            pbData: e.as_ptr() as *mut u8,
        }),
        None => None,
    };
    let mut out_blob = CRYPT_INTEGER_BLOB {
        cbData: 0,
        pbData: std::ptr::null_mut(),
    };
    // SAFETY: Blobs point to valid buffers for the duration of the synchronous Win32 call.
    let ok = unsafe {
        CryptUnprotectData(
            &in_blob,
            std::ptr::null_mut(),
            entropy_blob.as_ref().map_or(std::ptr::null(), |b| b),
            std::ptr::null_mut(),
            std::ptr::null(),
            CRYPTPROTECT_UI_FORBIDDEN,
            &mut out_blob,
        )
    };
    if ok == 0 || out_blob.pbData.is_null() {
        return Err(SecretError::RotateSecret(
            "需要更新本地管理凭据格式（DPAPI 解密失败）。".to_owned(),
        ));
    }
    let bytes = unsafe {
        let slice = std::slice::from_raw_parts(out_blob.pbData, out_blob.cbData as usize);
        let vec = slice.to_vec();
        LocalFree(out_blob.pbData as _);
        vec
    };
    Ok(bytes)
}

#[cfg(target_os = "windows")]
impl SecretStorage for WindowsDpapiSecretStorage {
    fn encrypt_string(&self, value: &str) -> Result<Vec<u8>, SecretError> {
        dpapi_protect(value.as_bytes(), None)
    }

    fn decrypt_string(&self, encrypted: &[u8]) -> Result<String, SecretError> {
        let raw = dpapi_unprotect(encrypted, None)?;
        String::from_utf8(raw)
            .map_err(|_| SecretError::RotateSecret("需要更新本地管理凭据格式。".to_owned()))
    }
}

/// Returns the default secret storage implementation for the current platform.
pub fn default_secret_storage() -> Box<dyn SecretStorage> {
    #[cfg(target_os = "windows")]
    {
        Box::new(WindowsDpapiSecretStorage)
    }
    #[cfg(not(target_os = "windows"))]
    {
        Box::new(MacLocalSecretStorage)
    }
}

/// Encryption backend for `--export-profile` / `--import-profile` migration bundles.
pub trait BackupStorage: Send + Sync {
    fn encrypt_string(&self, value: &str) -> Result<Vec<u8>, String>;
    fn decrypt_string(&self, bytes: &[u8]) -> Result<String, String>;
}

/// macOS `SLMB1` AES-256-GCM migration backup storage backed by an injectable key provider.
pub struct MacosBackupStorage<F> {
    get_or_create_key: F,
}

impl<F> MacosBackupStorage<F>
where
    F: Fn() -> Result<[u8; KEY_BYTES], String> + Send + Sync,
{
    pub fn new(get_or_create_key: F) -> Self {
        Self { get_or_create_key }
    }
}

impl<F> BackupStorage for MacosBackupStorage<F>
where
    F: Fn() -> Result<[u8; KEY_BYTES], String> + Send + Sync,
{
    fn encrypt_string(&self, value: &str) -> Result<Vec<u8>, String> {
        let key_bytes = (self.get_or_create_key)()?;
        let unbound = UnboundKey::new(&AES_256_GCM, &key_bytes)
            .map_err(|_| "macOS 迁移备份密钥无效。".to_owned())?;
        let key = LessSafeKey::new(unbound);
        let mut iv = [0u8; NONCE_LEN];
        SystemRandom::new()
            .fill(&mut iv)
            .map_err(|_| "Failed to generate backup IV.".to_owned())?;
        let nonce = Nonce::assume_unique_for_key(iv);
        let mut in_out = value.as_bytes().to_vec();
        let tag = key
            .seal_in_place_separate_tag(nonce, Aad::from(MIGRATION_AAD), &mut in_out)
            .map_err(|_| "macOS 无法加密迁移备份。".to_owned())?;

        let mut out = Vec::with_capacity(MAC_BACKUP_MAGIC.len() + NONCE_LEN + TAG_BYTES + in_out.len());
        out.extend_from_slice(MAC_BACKUP_MAGIC);
        out.extend_from_slice(&iv);
        out.extend_from_slice(tag.as_ref());
        out.extend_from_slice(&in_out);
        Ok(out)
    }

    fn decrypt_string(&self, bytes: &[u8]) -> Result<String, String> {
        let min_len = MAC_BACKUP_MAGIC.len() + NONCE_LEN + TAG_BYTES;
        if bytes.len() < min_len || !bytes.starts_with(MAC_BACKUP_MAGIC) {
            return Err("迁移备份格式无效或已损坏。".to_owned());
        }
        let key_bytes = (self.get_or_create_key)()?;
        let unbound = UnboundKey::new(&AES_256_GCM, &key_bytes)
            .map_err(|_| "无法解密迁移备份，macOS 迁移密钥不可用。".to_owned())?;
        let key = LessSafeKey::new(unbound);
        let iv_start = MAC_BACKUP_MAGIC.len();
        let tag_start = iv_start + NONCE_LEN;
        let data_start = tag_start + TAG_BYTES;
        let mut iv = [0u8; NONCE_LEN];
        iv.copy_from_slice(&bytes[iv_start..tag_start]);
        let nonce = Nonce::assume_unique_for_key(iv);
        let mut in_out = Vec::with_capacity(bytes.len() - tag_start);
        in_out.extend_from_slice(&bytes[data_start..]);
        in_out.extend_from_slice(&bytes[tag_start..data_start]);
        let plain = key
            .open_in_place(nonce, Aad::from(MIGRATION_AAD), &mut in_out)
            .map_err(|_| "无法解密迁移备份，请使用导出备份时的 macOS 帐号与钥匙串。".to_owned())?;
        String::from_utf8(plain.to_vec())
            .map_err(|_| "无法解密迁移备份，内容不是有效 UTF-8。".to_owned())
    }
}

/// Default macOS Keychain key provider matching `macos-backup-storage.cjs`.
#[cfg(target_os = "macos")]
pub fn default_macos_keychain_key() -> Result<[u8; KEY_BYTES], String> {
    use std::process::Command;
    const SERVICE: &str = "com.sidelantern.desktop.migration";
    let account = std::env::var("USER").unwrap_or_else(|_| "sidelantern".to_owned());
    if let Ok(output) = Command::new("/usr/bin/security")
        .args(["find-generic-password", "-s", SERVICE, "-a", &account, "-w"])
        .output()
    {
        if output.status.success() {
            let trimmed = String::from_utf8_lossy(&output.stdout).trim().to_owned();
            if let Ok(bytes) = hex::decode(trimmed) {
                if bytes.len() == KEY_BYTES {
                    let mut key = [0u8; KEY_BYTES];
                    key.copy_from_slice(&bytes);
                    return Ok(key);
                }
            }
        }
    }
    let mut key = [0u8; KEY_BYTES];
    SystemRandom::new()
        .fill(&mut key)
        .map_err(|_| "Failed to generate migration key.".to_owned())?;
    let status = Command::new("/usr/bin/security")
        .args([
            "add-generic-password",
            "-s",
            SERVICE,
            "-a",
            &account,
            "-w",
            &hex::encode(key),
            "-U",
        ])
        .status()
        .map_err(|_| "macOS 钥匙串无法保存迁移备份密钥。".to_owned())?;
    if !status.success() {
        return Err("macOS 钥匙串无法保存迁移备份密钥。".to_owned());
    }
    Ok(key)
}

/// Windows DPAPI backup storage using entropy `SideLantern.Migration.1`.
#[cfg(target_os = "windows")]
#[derive(Debug, Default, Clone, Copy)]
pub struct WindowsBackupStorage;

#[cfg(target_os = "windows")]
impl BackupStorage for WindowsBackupStorage {
    fn encrypt_string(&self, value: &str) -> Result<Vec<u8>, String> {
        dpapi_protect(value.as_bytes(), Some(MIGRATION_AAD)).map_err(|e| e.to_string())
    }

    fn decrypt_string(&self, bytes: &[u8]) -> Result<String, String> {
        let plain = dpapi_unprotect(bytes, Some(MIGRATION_AAD))
            .map_err(|_| "无法解密迁移备份，请使用导出备份时的 Windows 帐号。".to_owned())?;
        String::from_utf8(plain).map_err(|_| "迁移备份内容无效。".to_owned())
    }
}

/// Returns the default backup storage implementation for the current platform.
pub fn default_backup_storage() -> Result<Box<dyn BackupStorage>, String> {
    #[cfg(target_os = "macos")]
    {
        Ok(Box::new(MacosBackupStorage::new(default_macos_keychain_key)))
    }
    #[cfg(target_os = "windows")]
    {
        Ok(Box::new(WindowsBackupStorage))
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        Err("当前平台不支持迁移备份。".to_owned())
    }
}

fn resolve_directory(dir: &Path) -> Result<PathBuf, String> {
    match fs::canonicalize(dir) {
        Ok(canonical) => Ok(canonical),
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => {
            let Some(parent) = dir.parent() else {
                return Ok(dir.to_path_buf());
            };
            let Some(name) = dir.file_name() else {
                return Ok(dir.to_path_buf());
            };
            if parent.as_os_str().is_empty() {
                return Ok(dir.to_path_buf());
            }
            Ok(resolve_directory(parent)?.join(name))
        }
        Err(err) => Err(format!("Failed to resolve {}: {err}", dir.display())),
    }
}

fn contains_path(parent: &Path, child: &Path) -> bool {
    child.starts_with(parent)
}

fn create_if_missing(path: &Path, contents: &[u8]) -> Result<(), String> {
    let mut opts = fs::OpenOptions::new();
    opts.write(true).create_new(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        opts.mode(0o600);
    }
    match opts.open(path) {
        Ok(mut file) => file
            .write_all(contents)
            .map_err(|e| format!("Failed to write {}: {e}", path.display())),
        Err(err) if err.kind() == std::io::ErrorKind::AlreadyExists => Ok(()),
        Err(err) => Err(format!("Failed to create {}: {err}", path.display())),
    }
}

/// Computes Sunshine's `sl-management.json` password hash (reversed SHA-256 hex, uppercase).
pub fn compute_sunshine_password_hash(password: &str, salt: &str) -> String {
    let mut hasher = Sha256::new();
    hasher.update(password.as_bytes());
    hasher.update(salt.as_bytes());
    let mut digest = hasher.finalize().to_vec();
    digest.reverse();
    hex::encode_upper(digest)
}

fn random_secret_string() -> Result<String, String> {
    let mut bytes = [0u8; 32];
    SystemRandom::new()
        .fill(&mut bytes)
        .map_err(|_| "Failed to generate management secret.".to_owned())?;
    Ok(BASE64_URL.encode(bytes))
}

fn random_salt_hex() -> Result<String, String> {
    let mut bytes = [0u8; 16];
    SystemRandom::new()
        .fill(&mut bytes)
        .map_err(|_| "Failed to generate credential salt.".to_owned())?;
    Ok(hex::encode(bytes))
}

/// Resolves the macOS Sunshine engine executable path from supported bundle layouts.
pub fn resolve_mac_engine(source_directory: &Path) -> Result<PathBuf, String> {
    let layouts = [
        ("Contents/MacOS/Sunshine", "Contents/Resources/assets"),
        ("MacOS/Sunshine", "Resources/assets"),
        ("sunshine", "assets"),
    ];
    for (exe_rel, assets_rel) in layouts {
        let exe = source_directory.join(exe_rel);
        let assets = source_directory.join(assets_rel);
        if exe.exists() && assets.exists() {
            return Ok(exe);
        }
    }
    Err("找不到可用的 macOS Sunshine 引擎程序或资源目录。".to_owned())
}

/// Prepared isolated Sunshine profile paths and management credentials.
#[derive(Debug, Clone)]
pub struct PreparedProfile {
    pub root: PathBuf,
    pub executable: PathBuf,
    pub working_directory: PathBuf,
    pub config_directory: PathBuf,
    pub config: PathBuf,
    pub credentials: PathBuf,
    pub certificate: PathBuf,
    pub log_directory: PathBuf,
    pub console_log: PathBuf,
    pub termination_helper: Option<PathBuf>,
    pub username: String,
    pub password: String,
}

/// Prepares an isolated Sunshine profile directory, rotating secrets cleanly when needed.
pub fn prepare_profile(
    source: &Path,
    target: &Path,
    port: u16,
    storage: &dyn SecretStorage,
    installed: bool,
    platform: &str,
) -> Result<PreparedProfile, String> {
    if !(1029..=65514).contains(&port)
        || (!installed && (i32::from(port) - 47989).abs() < 32)
    {
        return Err(if installed {
            "主机端口必须是 1029 到 65514 之间的整数。".to_owned()
        } else {
            "测试实例需要一组与 Sunshine 默认端口独立的端口。".to_owned()
        });
    }

    let source_dir = fs::canonicalize(source)
        .map_err(|e| format!("Failed to resolve source directory {}: {e}", source.display()))?;
    let root = resolve_directory(target)?;
    if contains_path(&source_dir, &root) || contains_path(&root, &source_dir) {
        return Err("SideLantern 测试配置必须位于独立目录。".to_owned());
    }

    let is_mac = platform == "darwin";
    if !is_mac && platform != "win32" {
        return Err("当前平台不受支持。".to_owned());
    }

    let executable = if is_mac {
        resolve_mac_engine(&source_dir)?
    } else {
        if !source_dir.join("sunshine.exe").exists() {
            return Err("找不到 sunshine.exe。".to_owned());
        }
        if installed {
            source_dir.join("sunshine.exe")
        } else {
            root.join("sunshine.exe")
        }
    };
    let working_directory = if is_mac {
        executable.parent().unwrap_or(&root).to_path_buf()
    } else {
        root.clone()
    };
    let config_directory = root.join("config");
    let config = config_directory.join("sunshine.conf");
    let credentials = config_directory.join("sl-management.json");
    let certificate = config_directory.join("credentials").join("cacert.pem");
    let log_directory = root.join("logs");
    let console_log = log_directory.join("engine-console.log");
    let secret_file = root.join(if is_mac {
        "management.secret"
    } else {
        "management.dpapi"
    });
    let termination_helper = if is_mac || installed {
        None
    } else {
        Some(root.join("side-lantern-shutdown.exe"))
    };
    let username = "side-lantern".to_owned();

    let mut check_paths = vec![
        config.clone(),
        credentials.clone(),
        certificate.clone(),
        console_log.clone(),
        secret_file.clone(),
        config_directory.join("credentials").join("cakey.pem"),
        config_directory.join("apps.json"),
        config_directory.join("sunshine_state.json"),
        config_directory.join("sunshine.log"),
    ];
    if let Some(ref helper) = termination_helper {
        check_paths.push(helper.clone());
    }
    for entry in check_paths {
        let resolved = resolve_directory(&entry)?;
        if !contains_path(&root, &resolved) {
            return Err("测试配置包含指向外部目录的路径。".to_owned());
        }
    }

    fs::create_dir_all(&config_directory)
        .map_err(|e| format!("Failed to create config dir: {e}"))?;
    fs::create_dir_all(&log_directory)
        .map_err(|e| format!("Failed to create log dir: {e}"))?;

    let encrypted = match fs::read(&secret_file) {
        Ok(bytes) => bytes,
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => {
            let fresh = storage
                .encrypt_string(&random_secret_string()?)
                .map_err(|e| e.to_string())?;
            create_if_missing(&secret_file, &fresh)?;
            fs::read(&secret_file)
                .map_err(|e| format!("Failed to read secret file: {e}"))?
        }
        Err(err) => return Err(format!("Failed to read secret file: {err}")),
    };

    let password = match storage.decrypt_string(&encrypted) {
        Ok(pw) => pw,
        Err(SecretError::RotateSecret(_)) => {
            let _ = fs::remove_file(&secret_file);
            let _ = fs::remove_file(&credentials);
            let fresh = storage
                .encrypt_string(&random_secret_string()?)
                .map_err(|e| e.to_string())?;
            create_if_missing(&secret_file, &fresh)?;
            let reread = fs::read(&secret_file)
                .map_err(|e| format!("Failed to read rotated secret file: {e}"))?;
            storage
                .decrypt_string(&reread)
                .map_err(|e| e.to_string())?
        }
        Err(err) => return Err(err.to_string()),
    };

    let salt = random_salt_hex()?;
    let hash = compute_sunshine_password_hash(&password, &salt);
    let creds_json = json!({
        "username": username,
        "salt": salt,
        "password": hash,
    });
    create_if_missing(&credentials, creds_json.to_string().as_bytes())?;

    let mut initial_lines = vec![
        format!("port = {port}"),
        "origin_web_ui_allowed = pc".to_owned(),
        "credentials_file = sl-management.json".to_owned(),
        "system_tray = disabled".to_owned(),
    ];
    if !is_mac {
        initial_lines.push("gamepad_driver = vigembus".to_owned());
    }
    initial_lines.push("upnp = disabled".to_owned());
    initial_lines.push(String::new());
    create_if_missing(&config, initial_lines.join("\n").as_bytes())?;
    let _ = migrate_default_hostname(&config)?;
    let _ = sync_profile_port(&config, port)?;

    Ok(PreparedProfile {
        root,
        executable,
        working_directory,
        config_directory,
        config,
        credentials,
        certificate,
        log_directory,
        console_log,
        termination_helper,
        username,
        password,
    })
}

fn is_valid_cover_name(name: &str) -> bool {
    let Some(rest) = name.strip_prefix("sl-import-") else {
        return false;
    };
    let Some(hex_part) = rest.strip_suffix(".png") else {
        return false;
    };
    hex_part.len() == 64 && hex_part.chars().all(|c| c.is_ascii_hexdigit() && !c.is_ascii_uppercase())
}

/// Validates that a PEM certificate and PEM private key match using `rustls` + `ring`.
pub fn validate_identity(cert_pem: &str, key_pem: &str) -> Result<(), String> {
    let certs: Vec<CertificateDer<'static>> = CertificateDer::pem_slice_iter(cert_pem.as_bytes())
        .collect::<Result<Vec<_>, _>>()
        .map_err(|_| "Sunshine 主机证书与私钥不匹配或无效。".to_owned())?;
    if certs.is_empty() {
        return Err("Sunshine 主机证书与私钥不匹配或无效。".to_owned());
    }
    let key = PrivateKeyDer::from_pem_slice(key_pem.as_bytes())
        .map_err(|_| "Sunshine 主机证书与私钥不匹配或无效。".to_owned())?;
    // Deliberately use `ring` to avoid pulling in `aws-lc-rs` (CMake/NASM) into desktop builds.
    #[allow(deprecated)]
    let provider = rustls::crypto::ring::default_provider();
    let certified = CertifiedKey::from_der(certs, key, &provider)
        .map_err(|_| "Sunshine 主机证书与私钥不匹配或无效。".to_owned())?;
    certified
        .keys_match()
        .map_err(|_| "Sunshine 主机证书与私钥不匹配或无效。".to_owned())
}

#[derive(Debug, Clone, Serialize, Deserialize)]
struct MigrationCover {
    name: String,
    data: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
struct MigrationBundle {
    version: u32,
    cert: String,
    key: String,
    identity: Value,
    apps: Value,
    covers: Vec<MigrationCover>,
}

fn validate_manifest(bundle: &MigrationBundle) -> Result<(), String> {
    if bundle.version != 1
        || !bundle.apps.get("apps").map(Value::is_array).unwrap_or(false)
        || bundle
            .identity
            .pointer("/root/uniqueid")
            .and_then(Value::as_str)
            .filter(|s| !s.is_empty())
            .is_none()
        || bundle.covers.iter().any(|c| !is_valid_cover_name(&c.name))
    {
        return Err("备份格式或主机配对状态无效。".to_owned());
    }
    validate_identity(&bundle.cert, &bundle.key)
}

fn read_bounded(file: &Path, max_bytes: usize) -> Result<Vec<u8>, String> {
    let meta = fs::metadata(file)
        .map_err(|e| format!("Failed to stat {}: {e}", file.display()))?;
    if !meta.is_file() || meta.len() as usize > max_bytes {
        return Err("迁移文件类型或大小不受支持。".to_owned());
    }
    let data = fs::read(file)
        .map_err(|e| format!("Failed to read {}: {e}", file.display()))?;
    if data.len() > max_bytes {
        return Err("迁移文件超过大小限制。".to_owned());
    }
    Ok(data)
}

fn read_cover_bytes(source_dir: &Path, filename: &str) -> Option<Vec<u8>> {
    if !filename.to_lowercase().ends_with(".png") {
        return None;
    }
    let mut candidates = Vec::new();
    if let Some(parent) = source_dir.parent() {
        candidates.push(parent.join(filename));
    }
    candidates.push(source_dir.join(filename));
    for candidate in candidates {
        if let Ok(bytes) = read_bounded(&candidate, MAX_COVER_BYTES) {
            if bytes.starts_with(PNG_SIGNATURE) {
                return Some(bytes);
            }
        }
    }
    None
}

/// Summary returned by [`export_sunshine_profile`].
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct ExportProfileSummary {
    pub applications: usize,
    pub covers: usize,
    pub warnings: Vec<String>,
}

/// Exports a Sunshine profile directory into an encrypted backup file.
pub fn export_sunshine_profile(
    source: &Path,
    backup: &Path,
    storage: &dyn BackupStorage,
) -> Result<ExportProfileSummary, String> {
    let directory = fs::canonicalize(source)
        .map_err(|e| format!("Failed to resolve source {}: {e}", source.display()))?;
    let mut locations: HashMap<&str, String> = HashMap::from([
        ("cert", "credentials/cacert.pem".to_owned()),
        ("pkey", "credentials/cakey.pem".to_owned()),
        ("file_state", "sunshine_state.json".to_owned()),
        ("file_apps", "apps.json".to_owned()),
    ]);
    if let Ok(conf_bytes) = read_bounded(&directory.join("sunshine.conf"), MAX_FILE_BYTES) {
        let conf_text = String::from_utf8_lossy(&conf_bytes);
        for line in conf_text.lines() {
            if let Some(d) = parse_sunshine_directive(line) {
                if let Some(slot) = locations.get_mut(d.key.as_str()) {
                    if !d.value.is_empty() {
                        *slot = d.value;
                    }
                }
            }
        }
    }

    let cert = String::from_utf8(read_bounded(&directory.join(&locations["cert"]), MAX_FILE_BYTES)?)
        .map_err(|_| "Certificate is not valid UTF-8.".to_owned())?;
    let key = String::from_utf8(read_bounded(&directory.join(&locations["pkey"]), MAX_FILE_BYTES)?)
        .map_err(|_| "Private key is not valid UTF-8.".to_owned())?;
    validate_identity(&cert, &key)?;

    let identity_val: Value =
        serde_json::from_slice(&read_bounded(&directory.join(&locations["file_state"]), MAX_FILE_BYTES)?)
            .map_err(|_| "Invalid sunshine_state.json".to_owned())?;
    let mut apps_val: Value =
        serde_json::from_slice(&read_bounded(&directory.join(&locations["file_apps"]), MAX_FILE_BYTES)?)
            .map_err(|_| "Invalid apps.json".to_owned())?;

    let mut bundle = MigrationBundle {
        version: 1,
        cert,
        key,
        identity: json!({ "root": identity_val.get("root").cloned().unwrap_or(Value::Null) }),
        apps: apps_val.clone(),
        covers: Vec::new(),
    };
    validate_manifest(&bundle)?;

    let mut covers_map: Vec<(String, String)> = Vec::new();
    let mut seen_covers: HashSet<String> = HashSet::new();
    let mut warnings = Vec::new();
    let mut cover_bytes = 0usize;

    let app_count = if let Some(apps_arr) = apps_val.get_mut("apps").and_then(Value::as_array_mut) {
        for entry in apps_arr.iter_mut() {
            let Some(obj) = entry.as_object_mut() else {
                return Err("应用列表格式无效。".to_owned());
            };
            let app_name = obj
                .get("name")
                .and_then(Value::as_str)
                .unwrap_or("应用")
                .to_owned();
            if let Some(img) = obj.get("image-path").and_then(Value::as_str).map(str::to_owned) {
                if !img.is_empty() && img != "desktop.png" && img != "steam.png" {
                    if let Some(bytes) = read_cover_bytes(&directory, &img) {
                        let hash = hex::encode(Sha256::digest(&bytes));
                        let name = format!("sl-import-{hash}.png");
                        if seen_covers.insert(name.clone()) {
                            cover_bytes += bytes.len();
                            if cover_bytes > MAX_TOTAL_COVER_BYTES {
                                return Err("应用封面总大小超过迁移限制。".to_owned());
                            }
                            covers_map.push((name.clone(), BASE64.encode(&bytes)));
                        }
                        obj.insert("image-path".to_owned(), Value::String(format!("config/covers/{name}")));
                    } else {
                        warnings.push(format!("{app_name}：未找到可迁移的封面"));
                    }
                }
            }
        }
        apps_arr.len()
    } else {
        0
    };

    bundle.apps = apps_val;
    bundle.covers = covers_map
        .into_iter()
        .map(|(name, data)| MigrationCover { name, data })
        .collect();
    let cover_count = bundle.covers.len();
    let serialized = serde_json::to_string(&bundle)
        .map_err(|e| format!("Failed to serialize backup bundle: {e}"))?;
    let encrypted = storage.encrypt_string(&serialized)?;
    if encrypted.len() > MAX_BACKUP_BYTES {
        return Err("迁移备份超过大小限制。".to_owned());
    }
    let mut opts = fs::OpenOptions::new();
    opts.write(true).create_new(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        opts.mode(0o600);
    }
    let mut file = opts
        .open(backup)
        .map_err(|e| format!("Failed to create backup file {}: {e}", backup.display()))?;
    file.write_all(&encrypted)
        .map_err(|e| format!("Failed to write backup file: {e}"))?;

    Ok(ExportProfileSummary {
        applications: app_count,
        covers: cover_count,
        warnings,
    })
}

/// Restores an encrypted backup bundle into a non-existent `target` directory atomically.
pub fn restore_sunshine_profile(
    backup: &Path,
    target: &Path,
    storage: &dyn BackupStorage,
) -> Result<(), String> {
    if fs::symlink_metadata(target).is_ok() {
        return Err("迁移需要尚不存在的目标目录。".to_owned());
    }
    let encrypted = read_bounded(backup, MAX_BACKUP_BYTES)?;
    let plain = storage.decrypt_string(&encrypted)?;
    let mut bundle: MigrationBundle =
        serde_json::from_str(&plain).map_err(|_| "备份格式或主机配对状态无效。".to_owned())?;
    validate_manifest(&bundle)?;

    let parent_raw = target
        .parent()
        .ok_or_else(|| "无效的目标目录。".to_owned())?;
    let parent = fs::canonicalize(parent_raw)
        .map_err(|e| format!("Failed to resolve target parent: {e}"))?;
    let dest_name = target
        .file_name()
        .filter(|n| !matches!(Path::new(n).components().next(), Some(Component::ParentDir)))
        .ok_or_else(|| "无效的目标目录名称。".to_owned())?;
    let destination = parent.join(dest_name);

    let mut nonce = [0u8; 8];
    SystemRandom::new()
        .fill(&mut nonce)
        .map_err(|_| "Failed to generate staging suffix.".to_owned())?;
    let staging = parent.join(format!(".side-lantern-import-{}", hex::encode(nonce)));

    let result = (|| -> Result<(), String> {
        let creds_dir = staging.join("credentials");
        fs::create_dir_all(&creds_dir)
            .map_err(|e| format!("Failed to create staging dir: {e}"))?;
        write_file_atomic(&creds_dir.join("cacert.pem"), bundle.cert.as_bytes())?;
        write_file_atomic(&creds_dir.join("cakey.pem"), bundle.key.as_bytes())?;
        let state_json = json!({ "root": bundle.identity.get("root").cloned().unwrap_or(Value::Null) });
        write_file_atomic(
            &staging.join("sunshine_state.json"),
            state_json.to_string().as_bytes(),
        )?;

        let imported_paths: HashSet<String> = bundle
            .covers
            .iter()
            .map(|c| format!("config/covers/{}", c.name))
            .collect();
        if let Some(apps_arr) = bundle.apps.get_mut("apps").and_then(Value::as_array_mut) {
            for entry in apps_arr.iter_mut() {
                let Some(obj) = entry.as_object_mut() else {
                    return Err("备份中的应用列表格式无效。".to_owned());
                };
                if let Some(img) = obj.get("image-path").and_then(Value::as_str).map(str::to_owned) {
                    if imported_paths.contains(&img) {
                        if let Some(fname) = Path::new(&img).file_name() {
                            obj.insert(
                                "image-path".to_owned(),
                                Value::String(
                                    destination.join("covers").join(fname).display().to_string(),
                                ),
                            );
                        }
                    }
                }
            }
        }
        let apps_pretty = serde_json::to_vec_pretty(&bundle.apps)
            .map_err(|e| format!("Failed to serialize apps.json: {e}"))?;
        write_file_atomic(&staging.join("apps.json"), &apps_pretty)?;

        if !bundle.covers.is_empty() {
            let covers_dir = staging.join("covers");
            fs::create_dir_all(&covers_dir)
                .map_err(|e| format!("Failed to create covers dir: {e}"))?;
            for cover in &bundle.covers {
                let bytes = BASE64
                    .decode(&cover.data)
                    .map_err(|_| "备份包含无效的应用封面。".to_owned())?;
                if bytes.len() > MAX_COVER_BYTES || !bytes.starts_with(PNG_SIGNATURE) {
                    return Err("备份包含无效的应用封面。".to_owned());
                }
                write_file_atomic(&covers_dir.join(&cover.name), &bytes)?;
            }
        }

        if fs::symlink_metadata(&destination).is_ok() {
            return Err("迁移需要尚不存在的目标目录。".to_owned());
        }
        fs::rename(&staging, &destination)
            .map_err(|e| format!("Failed to finalize restored profile: {e}"))?;
        Ok(())
    })();

    if result.is_err() {
        let _ = fs::remove_dir_all(&staging);
    }
    result
}

/// Handles `--export-profile <source> <backup>` and `--import-profile <backup>` CLI flags.
pub fn handle_migration_cli(
    args: &[String],
    private_host_dir: &Path,
    storage: &dyn BackupStorage,
) -> Result<Option<String>, String> {
    let export_at = args.iter().position(|a| a == "--export-profile");
    let import_at = args.iter().position(|a| a == "--import-profile");
    if export_at.is_none() && import_at.is_none() {
        return Ok(None);
    }
    if export_at.is_some() && import_at.is_some() {
        return Err("请选择一种有效的迁移操作。".to_owned());
    }
    if let Some(idx) = export_at {
        let source = args
            .get(idx + 1)
            .ok_or_else(|| "导出需要原 Sunshine 配置目录和备份文件路径。".to_owned())?;
        let backup = args
            .get(idx + 2)
            .ok_or_else(|| "导出需要原 Sunshine 配置目录和备份文件路径。".to_owned())?;
        let summary = export_sunshine_profile(Path::new(source), Path::new(backup), storage)?;
        return Ok(Some(serde_json::to_string(&summary).unwrap_or_default()));
    }
    let idx = import_at.unwrap();
    let backup = args
        .get(idx + 1)
        .ok_or_else(|| "导入需要备份文件路径。".to_owned())?;
    fs::create_dir_all(private_host_dir)
        .map_err(|e| format!("Failed to create host dir: {e}"))?;
    restore_sunshine_profile(Path::new(backup), &private_host_dir.join("config"), storage)?;
    Ok(Some(
        "迁移已完成。下次启动时将使用导入的主机身份和应用列表。".to_owned(),
    ))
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
        let dir = std::env::temp_dir().join(format!("sl-profile-{label}-{nanos}"));
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn mac_secret_storage_roundtrips_and_rotates_legacy_blobs() {
        let storage = MacLocalSecretStorage;
        let encrypted = storage.encrypt_string("my-secret").unwrap();
        assert!(encrypted.starts_with(MAC_LOCAL_SECRET_PREFIX.as_bytes()));
        assert_eq!(storage.decrypt_string(&encrypted).unwrap(), "my-secret");
        assert!(matches!(
            storage.decrypt_string(b"v10\x01\x02legacy-oscrypt"),
            Err(SecretError::RotateSecret(_))
        ));
    }

    #[test]
    fn prepares_profile_and_rotates_on_legacy_secret_preserving_state() {
        let root = temp_dir("prepare");
        let source = root.join("engine");
        let target = root.join("profile");
        fs::create_dir_all(source.join("Contents/MacOS")).unwrap();
        fs::create_dir_all(source.join("Contents/Resources/assets")).unwrap();
        fs::write(source.join("Contents/MacOS/Sunshine"), b"bin").unwrap();

        fs::create_dir_all(target.join("config")).unwrap();
        fs::write(target.join("management.secret"), b"not-prefixed").unwrap();
        fs::write(
            target.join("config/sunshine_state.json"),
            r#"{"root":{"uniqueid":"keep-me"}}"#,
        )
        .unwrap();

        let prepared = prepare_profile(
            &source,
            &target,
            48989,
            &MacLocalSecretStorage,
            false,
            "darwin",
        )
        .unwrap();
        assert!(prepared.credentials.exists());
        assert!(prepared.config.exists());
        let saved_secret = fs::read_to_string(target.join("management.secret")).unwrap();
        assert!(saved_secret.starts_with(MAC_LOCAL_SECRET_PREFIX));
        let state_after = fs::read_to_string(target.join("config/sunshine_state.json")).unwrap();
        assert!(state_after.contains("keep-me"));

        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn exports_and_restores_encrypted_profile_bundle() {
        let root = temp_dir("migrate");
        let src = root.join("src");
        let dst = root.join("dst");
        let backup = root.join("backup.slmb");
        fs::create_dir_all(src.join("credentials")).unwrap();

        let cert = rcgen::generate_simple_self_signed(vec!["localhost".to_owned()]).unwrap();
        fs::write(src.join("credentials/cacert.pem"), cert.cert.pem()).unwrap();
        fs::write(src.join("credentials/cakey.pem"), cert.key_pair.serialize_pem()).unwrap();
        fs::write(
            src.join("sunshine_state.json"),
            r#"{"root":{"uniqueid":"uid-123"}}"#,
        )
        .unwrap();
        let cover_bytes = [PNG_SIGNATURE, b"fake-png-body"].concat();
        fs::write(src.join("custom.png"), &cover_bytes).unwrap();
        fs::write(
            src.join("apps.json"),
            json!({ "apps": [{ "name": "Demo", "image-path": "custom.png" }] }).to_string(),
        )
        .unwrap();

        let key = [7u8; KEY_BYTES];
        let storage = MacosBackupStorage::new(move || Ok(key));
        let summary = export_sunshine_profile(&src, &backup, &storage).unwrap();
        assert_eq!(summary.applications, 1);
        assert_eq!(summary.covers, 1);

        restore_sunshine_profile(&backup, &dst, &storage).unwrap();
        assert!(dst.join("credentials/cacert.pem").exists());
        assert!(dst.join("sunshine_state.json").exists());
        let apps_text = fs::read_to_string(dst.join("apps.json")).unwrap();
        assert!(apps_text.contains("sl-import-"));
        assert!(restore_sunshine_profile(&backup, &dst, &storage).is_err());

        // Tampered backup must fail AES-GCM authentication.
        let mut tampered = fs::read(&backup).unwrap();
        let last = tampered.len() - 1;
        tampered[last] ^= 0xFF;
        let bad_backup = root.join("bad.slmb");
        fs::write(&bad_backup, tampered).unwrap();
        assert!(restore_sunshine_profile(&bad_backup, &root.join("dst2"), &storage).is_err());

        let _ = fs::remove_dir_all(&root);
    }
}
