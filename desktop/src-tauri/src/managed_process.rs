//! Synchronous managed child-process registry, bounded exit cleanup, and macOS orphan reclamation.
//!
//! Ensures every non-service child spawned by the Tauri desktop shell is tracked immediately
//! upon `Command::spawn()`, terminated with bounded `SIGTERM` -> `SIGKILL` fallback during
//! `RunEvent::Exit` without touching Tokio locks, and safely reclaimed on macOS startup after
//! crashes or `SIGKILL` using strict `(pid, start_time, executable_path)` verification.

use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Mutex, OnceLock};
use std::time::Duration;
#[cfg(unix)]
use std::time::Instant;

/// Metadata file persisted inside `<userData>/host/` for macOS crash/`SIGKILL` recovery.
pub const MANAGED_ENGINE_METADATA_FILE: &str = "managed-engine.json";
/// Default bounded wait after sending `SIGTERM` during synchronous exit cleanup.
pub const DEFAULT_EXIT_TERM_WAIT: Duration = Duration::from_millis(2500);
/// Default bounded wait after escalating to `SIGKILL` during synchronous exit cleanup.
pub const DEFAULT_EXIT_KILL_WAIT: Duration = Duration::from_millis(500);
/// Default bounded wait after sending `SIGTERM` during macOS startup orphan reclamation.
pub const DEFAULT_RECLAIM_TERM_WAIT: Duration = Duration::from_millis(2500);
/// Default bounded wait after escalating to `SIGKILL` during macOS startup orphan reclamation.
pub const DEFAULT_RECLAIM_KILL_WAIT: Duration = Duration::from_millis(1000);
/// Poll interval while waiting for a signaled child process to exit.
#[cfg(unix)]
const POLL_INTERVAL: Duration = Duration::from_millis(25);

/// Classification of a child process owned directly by the desktop app process.
///
/// Windows `SideLanternService`-managed processes live outside the desktop process and are
/// intentionally never registered here.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ManagedChildKind {
    Sunshine,
    Tsnet,
    Easytier,
    Player,
    Caffeinate,
}

impl ManagedChildKind {
    /// Human-readable label for diagnostics logs.
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Sunshine => "sunshine",
            Self::Tsnet => "side-lantern-tsnet",
            Self::Easytier => "side-lantern-easytier",
            Self::Player => "sidelantern-player",
            Self::Caffeinate => "caffeinate",
        }
    }
}

/// OS process creation timestamp used to guard against PID reuse.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ProcessStartToken {
    pub sec: u64,
    pub usec: u64,
}

/// One active child process tracked by [`ManagedProcessRegistry`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ManagedChildEntry {
    pub pid: u32,
    pub instance_id: u64,
    pub kind: ManagedChildKind,
    pub executable: Option<PathBuf>,
    pub start_time: Option<ProcessStartToken>,
    pub metadata_path: Option<PathBuf>,
}

/// On-disk record written atomically after spawning `sunshine` on macOS.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ManagedEngineRecord {
    pub pid: u32,
    pub start_time_sec: u64,
    pub start_time_usec: u64,
    pub executable_path: String,
    pub port: u16,
}

impl ManagedEngineRecord {
    /// Returns the persisted start-time token for PID-reuse validation.
    pub fn start_token(&self) -> ProcessStartToken {
        ProcessStartToken {
            sec: self.start_time_sec,
            usec: self.start_time_usec,
        }
    }
}

/// Outcome returned by [`reclaim_stale_managed_engine`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ReclaimOutcome {
    /// No metadata file existed.
    NoMetadata,
    /// Metadata file was unreadable/invalid and removed.
    RemovedCorrupt,
    /// Recorded PID was already dead (or invalid) and stale metadata was removed.
    RemovedDead { pid: u32 },
    /// Recorded PID did not match start time or executable path; never signaled.
    RemovedMismatch { pid: u32, reason: String },
    /// Verified orphan was terminated and metadata removed.
    Reclaimed { pid: u32, escalated_sigkill: bool },
}

/// Lock-safe registry of locally spawned managed child processes.
///
/// Uses only `std::sync::Mutex` for O(1) map updates and never holds the lock across syscalls,
/// sleeps, or async awaits so it is safe to call from `RunEvent::Exit` and `Drop`.
pub struct ManagedProcessRegistry {
    shutting_down: AtomicBool,
    next_instance_id: AtomicU64,
    entries: Mutex<BTreeMap<u32, ManagedChildEntry>>,
}

impl Default for ManagedProcessRegistry {
    fn default() -> Self {
        Self {
            shutting_down: AtomicBool::new(false),
            next_instance_id: AtomicU64::new(1),
            entries: Mutex::new(BTreeMap::new()),
        }
    }
}

impl ManagedProcessRegistry {
    /// Creates an empty, isolated registry (useful in unit tests).
    pub fn new() -> Self {
        Self::default()
    }

    /// Marks shutdown as in progress so concurrent spawns cancel immediately.
    pub fn begin_shutdown(&self) {
        self.shutting_down.store(true, Ordering::SeqCst);
    }

    /// Returns `true` once shutdown has started.
    pub fn is_shutting_down(&self) -> bool {
        self.shutting_down.load(Ordering::SeqCst)
    }

    /// Registers a freshly spawned child PID immediately after `Command::spawn()`.
    ///
    /// Returns a [`ManagedChildEntry`] carrying a monotonic `instance_id` that callers must pass
    /// back to [`Self::unregister`] so a recycled PID owned by a newer child cannot be evicted by
    /// an exiting older child's task.
    ///
    /// On macOS, captures the process start timestamp right away to defend against PID reuse.
    pub fn register(
        &self,
        pid: u32,
        kind: ManagedChildKind,
        executable: Option<PathBuf>,
        metadata_path: Option<PathBuf>,
    ) -> ManagedChildEntry {
        let entry = ManagedChildEntry {
            pid,
            instance_id: self.next_instance_id.fetch_add(1, Ordering::Relaxed),
            kind,
            executable: executable.map(|p| normalize_path(&p)),
            start_time: query_process_start_time(pid),
            metadata_path,
        };
        if pid > 1 && pid != std::process::id() {
            if let Ok(mut map) = self.entries.lock() {
                map.insert(pid, entry.clone());
            }
        }
        entry
    }

    /// Removes `pid` from the registry only if its current entry matches `instance_id`.
    pub fn unregister(&self, pid: u32, instance_id: u64) -> Option<ManagedChildEntry> {
        self.entries.lock().ok().and_then(|mut map| {
            if map.get(&pid).is_some_and(|e| e.instance_id == instance_id) {
                map.remove(&pid)
            } else {
                None
            }
        })
    }

    /// Returns a cloned snapshot of all currently tracked child entries.
    pub fn snapshot(&self) -> Vec<ManagedChildEntry> {
        self.entries
            .lock()
            .map(|map| map.values().cloned().collect())
            .unwrap_or_default()
    }

    /// Marks shutdown in progress and synchronously terminates all tracked children with
    /// bounded `SIGTERM` wait followed by `SIGKILL` escalation.
    pub fn shutdown_all_sync(&self, term_wait: Duration, kill_wait: Duration) -> Vec<u32> {
        self.begin_shutdown();
        let entries = self
            .entries
            .lock()
            .map(|mut map| {
                let list: Vec<ManagedChildEntry> = map.values().cloned().collect();
                map.clear();
                list
            })
            .unwrap_or_default();
        if entries.is_empty() {
            return Vec::new();
        }
        terminate_entries_bounded(&entries, term_wait, kill_wait)
    }
}

/// Returns the process-wide managed child registry used by production runtime paths.
pub fn global_registry() -> &'static ManagedProcessRegistry {
    static REGISTRY: OnceLock<ManagedProcessRegistry> = OnceLock::new();
    REGISTRY.get_or_init(ManagedProcessRegistry::new)
}

/// Returns the canonical metadata path (`<host_dir>/managed-engine.json`).
pub fn managed_engine_metadata_path(host_dir: &Path) -> PathBuf {
    host_dir.join(MANAGED_ENGINE_METADATA_FILE)
}

/// Canonicalizes `path` when possible so symlinked prefixes (e.g. `/var` vs `/private/var`) compare equal.
pub fn normalize_path(path: &Path) -> PathBuf {
    std::fs::canonicalize(path).unwrap_or_else(|_| path.to_path_buf())
}

/// Persists `managed-engine.json` atomically for a newly spawned macOS `sunshine` process.
pub fn persist_managed_engine_record(
    metadata_path: &Path,
    pid: u32,
    start_time: ProcessStartToken,
    executable: &Path,
    port: u16,
) -> Result<ManagedEngineRecord, String> {
    let record = ManagedEngineRecord {
        pid,
        start_time_sec: start_time.sec,
        start_time_usec: start_time.usec,
        executable_path: normalize_path(executable).display().to_string(),
        port,
    };
    let serialized = serde_json::to_string_pretty(&record)
        .map_err(|e| format!("Failed to serialize managed-engine record: {e}"))?;
    crate::preferences::write_file_atomic(metadata_path, serialized.as_bytes())?;
    Ok(record)
}

/// Removes `metadata_path` only if it still refers to `(pid, start_time)`.
///
/// Prevents a stopping older engine from erasing metadata written by a newer spawn.
pub fn remove_managed_engine_record_if_matches(
    metadata_path: &Path,
    pid: u32,
    start_time: Option<ProcessStartToken>,
) {
    let Ok(raw) = std::fs::read_to_string(metadata_path) else {
        return;
    };
    let Ok(record) = serde_json::from_str::<ManagedEngineRecord>(&raw) else {
        let _ = std::fs::remove_file(metadata_path);
        return;
    };
    let pid_matches = record.pid == pid;
    let start_matches = match start_time {
        Some(expected) => record.start_token() == expected,
        None => true,
    };
    if pid_matches && start_matches {
        let _ = std::fs::remove_file(metadata_path);
    }
}

/// Returns `true` when `path` points to a Sunshine binary inside a `SideLantern.app` bundle.
///
/// Rejects external user-installed Sunshine binaries (e.g. `/Applications/Sunshine.app` or
/// `/opt/homebrew/bin/sunshine`).
pub fn is_sidelantern_bundle_sunshine_path(path: &Path) -> bool {
    let Some(file_name) = path.file_name().and_then(|n| n.to_str()) else {
        return false;
    };
    if !file_name.eq_ignore_ascii_case("sunshine") {
        return false;
    }
    path.ancestors().skip(1).any(|ancestor| {
        ancestor
            .file_name()
            .and_then(|n| n.to_str())
            .is_some_and(|name| name.eq_ignore_ascii_case("SideLantern.app"))
    })
}

/// Checks whether `actual_exe` is permitted to be reclaimed for `record_exe` and optional `expected_exe`.
pub fn is_allowed_managed_sunshine_executable(
    actual_exe: &Path,
    record_exe: &Path,
    expected_exe: Option<&Path>,
) -> bool {
    let norm_actual = normalize_path(actual_exe);
    let norm_record = normalize_path(record_exe);
    if norm_actual != norm_record {
        return false;
    }
    if let Some(exp) = expected_exe {
        if norm_actual == normalize_path(exp) {
            return true;
        }
    }
    is_sidelantern_bundle_sunshine_path(&norm_actual)
}

/// Parses the Linux process start time (field 22, clock ticks since boot) from `/proc/{pid}/stat`.
///
/// Locates the final `')'` to safely handle process names containing spaces or parentheses.
/// Returns `None` for zombie/dead states (`Z`/`X`), truncated lines, or invalid timestamps.
#[cfg(any(target_os = "linux", test))]
pub fn parse_proc_stat_start_time(stat: &str) -> Option<ProcessStartToken> {
    let close_idx = stat.rfind(')')?;
    let after_comm = stat.get(close_idx + 1..)?;
    let mut fields = after_comm.split_whitespace();
    let state = fields.next()?;
    if state == "Z" || state == "X" {
        return None;
    }
    // `state` is field 3 (consumed above), so field 22 (`starttime`) is 18 items later.
    let start_ticks_str = fields.nth(18)?;
    let start_ticks = start_ticks_str.parse::<u64>().ok()?;
    if start_ticks == 0 {
        return None;
    }
    Some(ProcessStartToken {
        sec: start_ticks,
        usec: 0,
    })
}

#[cfg(unix)]
mod sys {
    use super::ProcessStartToken;
    use std::path::PathBuf;

    pub const SIGTERM: i32 = 15;
    pub const SIGKILL: i32 = 9;
    pub const ESRCH: i32 = 3;

    extern "C" {
        pub fn kill(pid: i32, sig: i32) -> i32;
        #[cfg(target_os = "macos")]
        fn __error() -> *mut i32;
        #[cfg(all(unix, not(target_os = "macos")))]
        fn __errno_location() -> *mut i32;
    }

    pub fn last_errno() -> i32 {
        #[cfg(target_os = "macos")]
        unsafe {
            *__error()
        }
        #[cfg(all(unix, not(target_os = "macos")))]
        unsafe {
            *__errno_location()
        }
    }

    #[cfg(target_os = "macos")]
    mod darwin {
        use std::ffi::c_void;
        use std::path::PathBuf;

        // Verified against macOS SDK <libproc.h> / <sys/proc_info.h> / <sys/proc.h>.
        const PROC_PIDTBSDINFO: i32 = 3;
        const PROC_PIDPATHINFO_MAXSIZE: usize = 4096;
        const PROC_BSDINFO_SIZE: usize = 136;
        const OFFSET_PBI_STATUS: usize = 4;
        const OFFSET_PBI_START_TVSEC: usize = 120;
        const OFFSET_PBI_START_TVUSEC: usize = 128;
        const SZOMB: u32 = 5;

        #[repr(C, align(8))]
        struct ProcBsdInfoBuf([u8; PROC_BSDINFO_SIZE]);

        extern "C" {
            fn proc_pidinfo(
                pid: i32,
                flavor: i32,
                arg: u64,
                buffer: *mut c_void,
                buffersize: i32,
            ) -> i32;
            fn proc_pidpath(pid: i32, buffer: *mut c_void, buffersize: u32) -> i32;
        }

        pub fn query_bsd_info(pid: u32) -> Option<(u32, super::ProcessStartToken)> {
            let pid_i32 = i32::try_from(pid).ok()?;
            if pid_i32 <= 0 {
                return None;
            }
            let mut buf = ProcBsdInfoBuf([0u8; PROC_BSDINFO_SIZE]);
            // SAFETY: Buffer is 8-byte aligned and exactly sizeof(struct proc_bsdinfo) bytes.
            let written = unsafe {
                proc_pidinfo(
                    pid_i32,
                    PROC_PIDTBSDINFO,
                    0,
                    buf.0.as_mut_ptr().cast::<c_void>(),
                    PROC_BSDINFO_SIZE as i32,
                )
            };
            if written != PROC_BSDINFO_SIZE as i32 {
                return None;
            }
            let status = u32::from_ne_bytes(
                buf.0[OFFSET_PBI_STATUS..OFFSET_PBI_STATUS + 4]
                    .try_into()
                    .ok()?,
            );
            let sec = u64::from_ne_bytes(
                buf.0[OFFSET_PBI_START_TVSEC..OFFSET_PBI_START_TVSEC + 8]
                    .try_into()
                    .ok()?,
            );
            let usec = u64::from_ne_bytes(
                buf.0[OFFSET_PBI_START_TVUSEC..OFFSET_PBI_START_TVUSEC + 8]
                    .try_into()
                    .ok()?,
            );
            Some((status, super::ProcessStartToken { sec, usec }))
        }

        pub fn is_zombie(status: u32) -> bool {
            status == SZOMB
        }

        pub fn query_executable_path(pid: u32) -> Option<PathBuf> {
            let pid_i32 = i32::try_from(pid).ok()?;
            if pid_i32 <= 0 {
                return None;
            }
            let mut buf = vec![0u8; PROC_PIDPATHINFO_MAXSIZE];
            // SAFETY: Valid writable buffer of exactly PROC_PIDPATHINFO_MAXSIZE bytes.
            let len = unsafe {
                proc_pidpath(
                    pid_i32,
                    buf.as_mut_ptr().cast::<c_void>(),
                    buf.len() as u32,
                )
            };
            if len <= 0 {
                return None;
            }
            let len = (len as usize).min(buf.len());
            let raw = std::str::from_utf8(&buf[..len]).ok()?;
            Some(PathBuf::from(raw.trim_end_matches('\0')))
        }
    }

    pub fn query_process_start_time(pid: u32) -> Option<ProcessStartToken> {
        #[cfg(target_os = "macos")]
        {
            darwin::query_bsd_info(pid).and_then(|(status, token)| {
                if darwin::is_zombie(status) || (token.sec == 0 && token.usec == 0) {
                    None
                } else {
                    Some(token)
                }
            })
        }
        #[cfg(target_os = "linux")]
        {
            let stat = std::fs::read_to_string(format!("/proc/{pid}/stat")).ok()?;
            super::parse_proc_stat_start_time(&stat)
        }
        #[cfg(not(any(target_os = "macos", target_os = "linux")))]
        {
            let _ = pid;
            None
        }
    }

    pub fn query_process_executable_path(pid: u32) -> Option<PathBuf> {
        #[cfg(target_os = "macos")]
        {
            darwin::query_executable_path(pid)
        }
        #[cfg(not(target_os = "macos"))]
        {
            std::fs::read_link(format!("/proc/{pid}/exe")).ok()
        }
    }

    pub fn is_pid_alive_non_zombie(pid: u32) -> bool {
        let Ok(pid_i32) = i32::try_from(pid) else {
            return false;
        };
        if pid_i32 <= 0 {
            return false;
        }
        #[cfg(target_os = "macos")]
        {
            match darwin::query_bsd_info(pid) {
                Some((status, _)) => !darwin::is_zombie(status),
                None => {
                    // Fallback to signal 0 only if proc_pidinfo failed with something other than ESRCH.
                    let rc = unsafe { kill(pid_i32, 0) };
                    rc == 0 || last_errno() != ESRCH
                }
            }
        }
        #[cfg(not(target_os = "macos"))]
        {
            let rc = unsafe { kill(pid_i32, 0) };
            rc == 0 || last_errno() != ESRCH
        }
    }

    pub fn send_signal(pid: u32, sig: i32) -> bool {
        let Ok(pid_i32) = i32::try_from(pid) else {
            return false;
        };
        if pid_i32 <= 1 {
            return false;
        }
        unsafe { kill(pid_i32, sig) == 0 }
    }
}

/// Queries the OS start timestamp for `pid`, returning `None` if dead, zombie, or unsupported.
pub fn query_process_start_time(pid: u32) -> Option<ProcessStartToken> {
    #[cfg(unix)]
    {
        sys::query_process_start_time(pid)
    }
    #[cfg(not(unix))]
    {
        let _ = pid;
        None
    }
}

/// Queries the OS executable path for `pid`.
pub fn query_process_executable_path(pid: u32) -> Option<PathBuf> {
    #[cfg(unix)]
    {
        sys::query_process_executable_path(pid)
    }
    #[cfg(not(unix))]
    {
        let _ = pid;
        None
    }
}

/// Sends `SIGTERM` to `pid` directly via OS API (no `/bin/kill` subprocess).
#[cfg(unix)]
pub fn send_sigterm(pid: u32) -> bool {
    sys::send_signal(pid, sys::SIGTERM)
}

/// Sends `SIGKILL` to `pid` directly via OS API (no `/bin/kill` subprocess).
#[cfg(unix)]
pub fn send_sigkill(pid: u32) -> bool {
    sys::send_signal(pid, sys::SIGKILL)
}

/// Returns `true` when `entry` is still alive and still refers to the same process instance.
pub fn is_entry_still_matching(entry: &ManagedChildEntry) -> bool {
    if entry.pid <= 1 || entry.pid == std::process::id() {
        return false;
    }
    #[cfg(unix)]
    {
        if !sys::is_pid_alive_non_zombie(entry.pid) {
            return false;
        }
        if let Some(expected_start) = entry.start_time {
            match sys::query_process_start_time(entry.pid) {
                Some(actual) if actual == expected_start => return true,
                _ => return false,
            }
        }
        if let Some(expected_exe) = entry.executable.as_deref() {
            let Some(actual_exe) = sys::query_process_executable_path(entry.pid) else {
                // Fail closed: never signal a PID with zero identity proof.
                return false;
            };
            if normalize_path(&actual_exe) != normalize_path(expected_exe) {
                return false;
            }
        }
        true
    }
    #[cfg(not(unix))]
    {
        false
    }
}

/// Terminates a list of tracked child entries synchronously with bounded `SIGTERM` -> `SIGKILL` wait.
///
/// Returns the PIDs that were signaled.
pub fn terminate_entries_bounded(
    entries: &[ManagedChildEntry],
    term_wait: Duration,
    kill_wait: Duration,
) -> Vec<u32> {
    #[cfg(unix)]
    {
        let mut pending: Vec<&ManagedChildEntry> = Vec::new();
        let mut signaled = Vec::new();
        for entry in entries {
            if is_entry_still_matching(entry) {
                if send_sigterm(entry.pid) {
                    signaled.push(entry.pid);
                    pending.push(entry);
                } else if let Some(ref meta) = entry.metadata_path {
                    remove_managed_engine_record_if_matches(meta, entry.pid, entry.start_time);
                }
            } else if let Some(ref meta) = entry.metadata_path {
                remove_managed_engine_record_if_matches(meta, entry.pid, entry.start_time);
            }
        }

        let term_deadline = Instant::now() + term_wait;
        while !pending.is_empty() && Instant::now() < term_deadline {
            let mut still_alive = Vec::new();
            for entry in pending {
                if is_entry_still_matching(entry) {
                    still_alive.push(entry);
                } else if let Some(ref meta) = entry.metadata_path {
                    remove_managed_engine_record_if_matches(meta, entry.pid, entry.start_time);
                }
            }
            pending = still_alive;
            if !pending.is_empty() {
                std::thread::sleep(POLL_INTERVAL);
            }
        }

        let mut kill_pending = Vec::new();
        for entry in pending {
            if is_entry_still_matching(entry) {
                let _ = send_sigkill(entry.pid);
                kill_pending.push(entry);
            } else if let Some(ref meta) = entry.metadata_path {
                remove_managed_engine_record_if_matches(meta, entry.pid, entry.start_time);
            }
        }

        let kill_deadline = Instant::now() + kill_wait;
        while !kill_pending.is_empty() && Instant::now() < kill_deadline {
            let mut still_alive = Vec::new();
            for entry in kill_pending {
                if is_entry_still_matching(entry) {
                    still_alive.push(entry);
                } else if let Some(ref meta) = entry.metadata_path {
                    remove_managed_engine_record_if_matches(meta, entry.pid, entry.start_time);
                }
            }
            kill_pending = still_alive;
            if !kill_pending.is_empty() {
                std::thread::sleep(POLL_INTERVAL);
            }
        }

        // Remove metadata for any entry that exited cleanly or was SIGKILLed.
        for entry in entries {
            if !is_entry_still_matching(entry) {
                if let Some(ref meta) = entry.metadata_path {
                    remove_managed_engine_record_if_matches(meta, entry.pid, entry.start_time);
                }
            }
        }

        signaled
    }
    #[cfg(not(unix))]
    {
        let _ = (entries, term_wait, kill_wait);
        Vec::new()
    }
}

/// Safely reclaims a stale SideLantern-managed `sunshine` orphan on macOS startup.
///
/// Only signals the recorded PID when ALL three checks pass:
/// 1. The PID is still alive (non-zombie) and is neither PID 0/1 nor the current process.
/// 2. Its OS process start timestamp exactly matches the recorded start time.
/// 3. Its real executable path matches the recorded path AND either `expected_executable` or a
///    `SideLantern.app` bundle `Sunshine` binary path.
#[cfg(target_os = "macos")]
pub fn reclaim_stale_managed_engine_with_timeouts(
    host_dir: &Path,
    expected_executable: Option<&Path>,
    term_wait: Duration,
    kill_wait: Duration,
    log: &(dyn Fn(&str) + Send + Sync),
) -> ReclaimOutcome {
    let metadata_path = managed_engine_metadata_path(host_dir);
    let raw = match std::fs::read_to_string(&metadata_path) {
        Ok(content) => content,
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => {
            return ReclaimOutcome::NoMetadata;
        }
        Err(_) => {
            let _ = std::fs::remove_file(&metadata_path);
            return ReclaimOutcome::RemovedCorrupt;
        }
    };

    let record: ManagedEngineRecord = match serde_json::from_str(&raw) {
        Ok(rec) => rec,
        Err(_) => {
            log("removed unreadable managed-engine.json metadata");
            let _ = std::fs::remove_file(&metadata_path);
            return ReclaimOutcome::RemovedCorrupt;
        }
    };

    let pid = record.pid;
    let expected_start = record.start_token();
    if pid <= 1 || pid == std::process::id() {
        let _ = std::fs::remove_file(&metadata_path);
        return ReclaimOutcome::RemovedDead { pid };
    }

    let Some(actual_start) = query_process_start_time(pid) else {
        remove_managed_engine_record_if_matches(&metadata_path, pid, Some(expected_start));
        return ReclaimOutcome::RemovedDead { pid };
    };

    if actual_start != expected_start {
        let reason = format!(
            "start_time mismatch (recorded={}.{}, actual={}.{})",
            expected_start.sec, expected_start.usec, actual_start.sec, actual_start.usec
        );
        log(&format!(
            "skipping stale managed-engine.json pid={pid}: {reason}"
        ));
        remove_managed_engine_record_if_matches(&metadata_path, pid, Some(expected_start));
        return ReclaimOutcome::RemovedMismatch { pid, reason };
    }

    let Some(actual_exe) = query_process_executable_path(pid) else {
        let reason = "unable to resolve process executable path".to_owned();
        log(&format!(
            "skipping stale managed-engine.json pid={pid}: {reason}"
        ));
        remove_managed_engine_record_if_matches(&metadata_path, pid, Some(expected_start));
        return ReclaimOutcome::RemovedMismatch { pid, reason };
    };

    let record_exe = PathBuf::from(&record.executable_path);
    if !is_allowed_managed_sunshine_executable(&actual_exe, &record_exe, expected_executable) {
        let reason = format!(
            "executable mismatch (recorded={}, actual={})",
            record_exe.display(),
            actual_exe.display()
        );
        log(&format!(
            "skipping stale managed-engine.json pid={pid}: {reason}"
        ));
        remove_managed_engine_record_if_matches(&metadata_path, pid, Some(expected_start));
        return ReclaimOutcome::RemovedMismatch { pid, reason };
    }

    let entry = ManagedChildEntry {
        pid,
        instance_id: 0,
        kind: ManagedChildKind::Sunshine,
        executable: Some(normalize_path(&actual_exe)),
        start_time: Some(expected_start),
        metadata_path: None,
    };

    let _ = send_sigterm(pid);
    let term_deadline = Instant::now() + term_wait;
    let mut still_alive = true;
    while Instant::now() < term_deadline {
        if !is_entry_still_matching(&entry) {
            still_alive = false;
            break;
        }
        std::thread::sleep(POLL_INTERVAL);
    }

    let mut escalated_sigkill = false;
    if still_alive && is_entry_still_matching(&entry) {
        escalated_sigkill = true;
        let _ = send_sigkill(pid);
        let kill_deadline = Instant::now() + kill_wait;
        while Instant::now() < kill_deadline {
            if !is_entry_still_matching(&entry) {
                still_alive = false;
                break;
            }
            std::thread::sleep(POLL_INTERVAL);
        }
    }

    if !still_alive || !is_entry_still_matching(&entry) {
        remove_managed_engine_record_if_matches(&metadata_path, pid, Some(expected_start));
    }
    log(&format!(
        "reclaimed stale orphan sunshine pid={pid} port={} exe={} sigkill={escalated_sigkill}",
        record.port,
        actual_exe.display()
    ));
    ReclaimOutcome::Reclaimed {
        pid,
        escalated_sigkill,
    }
}

/// Safely reclaims a stale SideLantern-managed `sunshine` orphan on macOS startup using default timeouts.
#[cfg(target_os = "macos")]
pub fn reclaim_stale_managed_engine(
    host_dir: &Path,
    expected_executable: Option<&Path>,
    log: &(dyn Fn(&str) + Send + Sync),
) -> ReclaimOutcome {
    reclaim_stale_managed_engine_with_timeouts(
        host_dir,
        expected_executable,
        DEFAULT_RECLAIM_TERM_WAIT,
        DEFAULT_RECLAIM_KILL_WAIT,
        log,
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[cfg(unix)]
    fn temp_dir(prefix: &str) -> PathBuf {
        let nanos = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("{prefix}-{nanos}-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn unregister_ignores_stale_instance_id_after_pid_reuse() {
        let registry = ManagedProcessRegistry::new();
        let fake_pid = u32::MAX - 1;
        let first = registry.register(
            fake_pid,
            ManagedChildKind::Sunshine,
            Some(PathBuf::from("/bin/sleep")),
            None,
        );
        let second = registry.register(
            fake_pid,
            ManagedChildKind::Sunshine,
            Some(PathBuf::from("/bin/sleep")),
            None,
        );
        assert_ne!(first.instance_id, second.instance_id);

        assert!(
            registry.unregister(fake_pid, first.instance_id).is_none(),
            "stale instance_id must not evict newer registration for the same PID"
        );
        assert_eq!(registry.snapshot().len(), 1);
        assert_eq!(registry.snapshot()[0].instance_id, second.instance_id);

        let removed = registry
            .unregister(fake_pid, second.instance_id)
            .expect("matching instance_id must remove entry");
        assert_eq!(removed.instance_id, second.instance_id);
        assert!(registry.snapshot().is_empty());
    }

    #[cfg(unix)]
    #[test]
    fn is_entry_still_matching_fails_closed_without_identity_proof() {
        // Non-existent PID with executable set and no start_time fails closed.
        let entry = ManagedChildEntry {
            pid: u32::MAX - 2,
            instance_id: 99,
            kind: ManagedChildKind::Sunshine,
            executable: Some(PathBuf::from("/bin/sleep")),
            start_time: None,
            metadata_path: None,
        };
        assert!(!is_entry_still_matching(&entry));
    }

    #[test]
    fn validates_sidelantern_bundle_sunshine_paths_strictly() {
        assert!(is_sidelantern_bundle_sunshine_path(Path::new(
            "/Applications/SideLantern.app/Contents/Resources/engine/MacOS/Sunshine"
        )));
        assert!(is_sidelantern_bundle_sunshine_path(Path::new(
            "/Users/me/Downloads/SideLantern.app/Contents/Resources/engine/Contents/MacOS/sunshine"
        )));
        assert!(!is_sidelantern_bundle_sunshine_path(Path::new(
            "/Applications/Sunshine.app/Contents/MacOS/sunshine"
        )));
        assert!(!is_sidelantern_bundle_sunshine_path(Path::new(
            "/opt/homebrew/bin/sunshine"
        )));
        assert!(!is_sidelantern_bundle_sunshine_path(Path::new(
            "/Applications/SideLantern.app/Contents/MacOS/SideLantern"
        )));
    }

    #[cfg(unix)]
    #[test]
    fn registry_shutdown_sync_terminates_real_child_and_escalates_sigkill() {
        let dir = temp_dir("sl-managed-sync-kill");
        let meta = managed_engine_metadata_path(&dir);
        let registry = ManagedProcessRegistry::new();

        // Spawn a child via `/bin/sh` (which trampolines to `/bin/bash` on macOS) that traps
        // and ignores SIGTERM to prove both trampoline PID tracking and SIGKILL escalation work.
        let mut child = std::process::Command::new("/bin/sh")
            .args(["-c", "trap '' TERM; sleep 30"])
            .spawn()
            .unwrap();
        let pid = child.id();
        std::thread::sleep(Duration::from_millis(100));
        assert!(child.try_wait().unwrap().is_none(), "child must be alive before shutdown");
        let start = query_process_start_time(pid);
        #[cfg(target_os = "macos")]
        {
            let token = start.expect("macOS must return process start time");
            persist_managed_engine_record(&meta, pid, token, Path::new("/bin/sh"), 47989).unwrap();
        }
        registry.register(
            pid,
            ManagedChildKind::Sunshine,
            Some(PathBuf::from("/bin/sh")),
            Some(meta.clone()),
        );
        assert_eq!(registry.snapshot().len(), 1);

        let started_at = Instant::now();
        let signaled = registry.shutdown_all_sync(
            Duration::from_millis(250),
            Duration::from_millis(1000),
        );
        assert_eq!(signaled, vec![pid]);
        assert!(registry.is_shutting_down());
        assert!(registry.snapshot().is_empty());

        let status = child.wait().unwrap();
        assert!(!status.success());
        {
            use std::os::unix::process::ExitStatusExt;
            assert_eq!(status.signal(), Some(sys::SIGKILL), "SIGTERM-ignoring child must be SIGKILLed");
        }
        assert!(
            started_at.elapsed() < Duration::from_secs(3),
            "bounded shutdown took too long: {:?}",
            started_at.elapsed()
        );
        #[cfg(target_os = "macos")]
        assert!(!meta.exists(), "metadata file must be cleaned up after exit");

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[cfg(target_os = "macos")]
    #[test]
    fn reclaims_matching_macos_orphan_and_skips_mismatched_identities() {
        let dir = temp_dir("sl-managed-reclaim");
        let meta = managed_engine_metadata_path(&dir);
        let logs = Mutex::new(Vec::<String>::new());
        let log_fn = |line: &str| {
            logs.lock().unwrap().push(line.to_owned());
        };

        // 1. Mismatched start time -> MUST NOT signal.
        let mut child_mismatch_time = std::process::Command::new("/bin/sleep")
            .arg("30")
            .spawn()
            .unwrap();
        let pid_time = child_mismatch_time.id();
        let real_start = query_process_start_time(pid_time).unwrap();
        let wrong_start = ProcessStartToken {
            sec: real_start.sec.saturating_add(42),
            usec: real_start.usec,
        };
        persist_managed_engine_record(&meta, pid_time, wrong_start, Path::new("/bin/sleep"), 47989)
            .unwrap();
        let out_time = reclaim_stale_managed_engine_with_timeouts(
            &dir,
            Some(Path::new("/bin/sleep")),
            Duration::from_millis(300),
            Duration::from_millis(300),
            &log_fn,
        );
        assert!(matches!(out_time, ReclaimOutcome::RemovedMismatch { .. }));
        assert!(!meta.exists());
        assert!(
            child_mismatch_time.try_wait().unwrap().is_none(),
            "mismatched start time must never be signaled"
        );
        let _ = child_mismatch_time.kill();
        let _ = child_mismatch_time.wait();

        // 2. Mismatched executable path -> MUST NOT signal.
        let mut child_mismatch_exe = std::process::Command::new("/bin/sleep")
            .arg("30")
            .spawn()
            .unwrap();
        let pid_exe = child_mismatch_exe.id();
        let start_exe = query_process_start_time(pid_exe).unwrap();
        persist_managed_engine_record(
            &meta,
            pid_exe,
            start_exe,
            Path::new("/bin/sleep"),
            47989,
        )
        .unwrap();
        let out_exe = reclaim_stale_managed_engine_with_timeouts(
            &dir,
            Some(Path::new("/usr/bin/false")),
            Duration::from_millis(300),
            Duration::from_millis(300),
            &log_fn,
        );
        assert!(matches!(out_exe, ReclaimOutcome::RemovedMismatch { .. }));
        assert!(!meta.exists());
        assert!(
            child_mismatch_exe.try_wait().unwrap().is_none(),
            "mismatched executable path must never be signaled"
        );
        let _ = child_mismatch_exe.kill();
        let _ = child_mismatch_exe.wait();

        // 3. Dead PID -> removes stale metadata without signaling.
        persist_managed_engine_record(&meta, pid_exe, start_exe, Path::new("/bin/sleep"), 47989)
            .unwrap();
        let out_dead = reclaim_stale_managed_engine_with_timeouts(
            &dir,
            Some(Path::new("/bin/sleep")),
            Duration::from_millis(300),
            Duration::from_millis(300),
            &log_fn,
        );
        assert_eq!(out_dead, ReclaimOutcome::RemovedDead { pid: pid_exe });
        assert!(!meta.exists());

        // 4. Exact match (PID + start time + executable path) -> reclaimed cleanly!
        let mut orphan = std::process::Command::new("/bin/sleep")
            .arg("30")
            .spawn()
            .unwrap();
        let orphan_pid = orphan.id();
        let orphan_start = query_process_start_time(orphan_pid).unwrap();
        persist_managed_engine_record(
            &meta,
            orphan_pid,
            orphan_start,
            Path::new("/bin/sleep"),
            47990,
        )
        .unwrap();
        let out_ok = reclaim_stale_managed_engine_with_timeouts(
            &dir,
            Some(Path::new("/bin/sleep")),
            Duration::from_millis(1000),
            Duration::from_millis(500),
            &log_fn,
        );
        assert_eq!(
            out_ok,
            ReclaimOutcome::Reclaimed {
                pid: orphan_pid,
                escalated_sigkill: false
            }
        );
        assert!(!meta.exists());
        let status = orphan.wait().unwrap();
        assert!(!status.success());
        assert!(logs
            .lock()
            .unwrap()
            .iter()
            .any(|l| l.contains(&format!("reclaimed stale orphan sunshine pid={orphan_pid}"))));

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[cfg(target_os = "macos")]
    #[test]
    fn remove_metadata_if_matches_preserves_newer_spawn_record() {
        let dir = temp_dir("sl-managed-meta-guard");
        let meta = managed_engine_metadata_path(&dir);
        let t1 = ProcessStartToken { sec: 100, usec: 1 };
        let t2 = ProcessStartToken { sec: 200, usec: 2 };
        persist_managed_engine_record(&meta, 11111, t2, Path::new("/bin/sleep"), 47989).unwrap();

        remove_managed_engine_record_if_matches(&meta, 11111, Some(t1));
        assert!(meta.exists(), "must not delete record for newer start_time");

        remove_managed_engine_record_if_matches(&meta, 22222, Some(t2));
        assert!(meta.exists(), "must not delete record for different pid");

        remove_managed_engine_record_if_matches(&meta, 11111, Some(t2));
        assert!(!meta.exists(), "must delete record when pid and start_time match");

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn parses_linux_proc_stat_field_22_start_time() {
        let standard = "1234 (sidelantern) S 1 1234 1234 0 -1 4194560 10 20 30 40 50 60 70 80 20 0 1 0 987654 1024";
        assert_eq!(
            parse_proc_stat_start_time(standard),
            Some(ProcessStartToken {
                sec: 987654,
                usec: 0
            })
        );

        let tricky_comm = "4321 (my (weird) proc name) R 1 4321 4321 0 -1 4194560 10 20 30 40 50 60 70 80 20 0 1 0 123456 2048";
        assert_eq!(
            parse_proc_stat_start_time(tricky_comm),
            Some(ProcessStartToken {
                sec: 123456,
                usec: 0
            })
        );

        let zombie = "1234 (defunct) Z 1 1234 1234 0 -1 4194560 10 20 30 40 50 60 70 80 20 0 1 0 987654 0";
        assert_eq!(parse_proc_stat_start_time(zombie), None);

        let dead = "1234 (dead) X 1 1234 1234 0 -1 4194560 10 20 30 40 50 60 70 80 20 0 1 0 987654 0";
        assert_eq!(parse_proc_stat_start_time(dead), None);

        let zero_ticks = "1234 (init) S 0 1 1 0 -1 0 0 0 0 0 0 0 0 0 20 0 1 0 0 0";
        assert_eq!(parse_proc_stat_start_time(zero_ticks), None);

        assert_eq!(parse_proc_stat_start_time("1234 (short) S 1 2"), None);
        assert_eq!(parse_proc_stat_start_time("invalid line"), None);
    }
}
