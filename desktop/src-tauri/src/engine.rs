//! Sunshine engine port checks, process supervision, and readiness polling.
//!
//! Mirrors `desktop/lib/engine.cjs` and `desktop/lib/engine-worker.cjs`.

use crate::diagnostics_log::{BoundedLogWriter, DEFAULT_MAX_LOG_BYTES};
#[cfg(target_os = "macos")]
use crate::managed_process::persist_managed_engine_record;
use crate::managed_process::{
    global_registry, managed_engine_metadata_path, remove_managed_engine_record_if_matches,
    ManagedChildKind, ManagedProcessRegistry,
};
use crate::profile::PreparedProfile;
use std::collections::HashSet;
use std::net::{IpAddr, Ipv4Addr, SocketAddr, TcpListener, UdpSocket};
use std::process::Stdio;
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tokio::io::AsyncReadExt;
use tokio::process::Command;
use tokio::sync::{oneshot, watch};

const LOOPBACK_IPV4: IpAddr = IpAddr::V4(Ipv4Addr::LOCALHOST);
/// TCP port offsets relative to the Sunshine base port.
pub const TCP_PORT_OFFSETS: &[i32] = &[-5, 0, 21];
/// UDP port offsets relative to the Sunshine base port.
pub const UDP_PORT_OFFSETS: &[i32] = &[9, 10, 11, 13];
/// Default graceful `SIGTERM` wait before escalating to `SIGKILL`.
///
/// Kept comfortably below `quit_guard::DEFAULT_FORCE_STEP_TIMEOUT_MS` (4000ms) so forced quit
/// always escalates to `SIGKILL` inside the quit budget instead of leaking an orphan engine.
pub const DEFAULT_ENGINE_TERM_GRACE_MS: u64 = 2500;
/// Bounded wait after sending `SIGKILL` for final exit confirmation.
pub const DEFAULT_ENGINE_KILL_WAIT_MS: u64 = 1000;

/// Structured port-conflict error returned by [`ensure_ports_available`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PortConflictError {
    pub code: String,
    pub conflict_port: u16,
    pub conflict_protocol: String,
    pub conflict_base_port: u16,
    pub system_code: String,
    pub message: String,
}

impl PortConflictError {
    fn new(port: u16, udp: bool, base: u16, system_code: impl Into<String>) -> Self {
        let protocol = if udp { "UDP" } else { "TCP" };
        let sys = system_code.into();
        Self {
            code: "PORT_CONFLICT".to_owned(),
            conflict_port: port,
            conflict_protocol: protocol.to_owned(),
            conflict_base_port: base,
            message: format!("端口 {port}/{protocol} 已被占用或无法使用（{sys}）。"),
            system_code: sys,
        }
    }
}

impl std::fmt::Display for PortConflictError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.message)
    }
}

/// Parsed TCP/UDP occupied ports from Windows `netstat -ano`.
#[derive(Debug, Default, Clone, PartialEq, Eq)]
pub struct OccupiedPorts {
    pub tcp: HashSet<u16>,
    pub udp: HashSet<u16>,
}

fn extract_netstat_port(endpoint: &str) -> Option<u16> {
    let (_, port_str) = endpoint.rsplit_once(':')?;
    if port_str.is_empty() || !port_str.chars().all(|c| c.is_ascii_digit()) {
        return None;
    }
    let port = port_str.parse::<u16>().ok()?;
    (port >= 1).then_some(port)
}

/// Parses `netstat -ano` output into occupied TCP listening and UDP bound ports.
pub fn parse_windows_netstat_ports(output: &str) -> OccupiedPorts {
    let mut occupied = OccupiedPorts::default();
    for line in output.lines() {
        let tokens: Vec<&str> = line.split_whitespace().collect();
        if tokens.len() < 3 {
            continue;
        }
        let proto = tokens[0].to_ascii_uppercase();
        if proto == "TCP" {
            if tokens.len() < 4 || !tokens[3].eq_ignore_ascii_case("LISTENING") {
                continue;
            }
            if let Some(port) = extract_netstat_port(tokens[1]) {
                occupied.tcp.insert(port);
            }
        } else if proto == "UDP" {
            if let Some(port) = extract_netstat_port(tokens[1]) {
                occupied.udp.insert(port);
            }
        }
    }
    occupied
}

fn check_tcp_port(port: u16, base: u16) -> Result<(), PortConflictError> {
    let addr = SocketAddr::new(LOOPBACK_IPV4, port);
    TcpListener::bind(addr)
        .map(drop)
        .map_err(|err| PortConflictError::new(port, false, base, err.kind().to_string()))
}

fn check_udp_port(port: u16, base: u16) -> Result<(), PortConflictError> {
    let addr = SocketAddr::new(LOOPBACK_IPV4, port);
    UdpSocket::bind(addr)
        .map(drop)
        .map_err(|err| PortConflictError::new(port, true, base, err.kind().to_string()))
}

/// Verifies all TCP and UDP ports required by Sunshine at `base` are free on loopback.
pub fn ensure_ports_available(base: u16) -> Result<(), PortConflictError> {
    let base_i32 = i32::from(base);
    check_tcp_port((base_i32 + 1) as u16, base)?;
    for &offset in TCP_PORT_OFFSETS {
        let port = u16::try_from(base_i32 + offset)
            .map_err(|_| PortConflictError::new(base, false, base, "EINVAL"))?;
        check_tcp_port(port, base)?;
    }
    for &offset in UDP_PORT_OFFSETS {
        let port = u16::try_from(base_i32 + offset)
            .map_err(|_| PortConflictError::new(base, true, base, "EINVAL"))?;
        check_udp_port(port, base)?;
    }
    Ok(())
}

/// Builds the exact Sunshine engine CLI argument vector matching `desktop/lib/engine.cjs`.
pub fn engine_arguments(profile: &PreparedProfile, port: u16, platform: &str) -> Vec<String> {
    let mut args = vec![
        profile.config.display().to_string(),
        format!("port={port}"),
        "origin_web_ui_allowed=pc".to_owned(),
        "system_tray=disabled".to_owned(),
        "upnp=disabled".to_owned(),
        "credentials_file=sl-management.json".to_owned(),
        "file_state=sunshine_state.json".to_owned(),
        "file_apps=apps.json".to_owned(),
        "pkey=credentials/cakey.pem".to_owned(),
        "cert=credentials/cacert.pem".to_owned(),
        "log_path=sunshine.log".to_owned(),
    ];
    if platform == "win32" {
        args.push("install_steam_audio_drivers=disabled".to_owned());
        args.push("nvenc_opengl_vulkan_on_dxgi=disabled".to_owned());
    }
    args
}

/// Supervised Sunshine child engine handle.
pub struct EngineHandle {
    pid: Option<u32>,
    stop_tx: Mutex<Option<oneshot::Sender<Duration>>>,
    exited_rx: watch::Receiver<bool>,
    failure_reason: Arc<Mutex<String>>,
}

impl EngineHandle {
    /// Returns the OS process ID of the supervised engine, if known.
    pub fn pid(&self) -> Option<u32> {
        self.pid
    }

    /// Returns `true` once the supervised engine process has exited.
    pub fn has_exited(&self) -> bool {
        *self.exited_rx.borrow()
    }

    /// Waits until the supervised engine process exits.
    pub async fn wait_exited(&self) {
        let mut rx = self.exited_rx.clone();
        while !*rx.borrow() {
            if rx.changed().await.is_err() {
                break;
            }
        }
    }

    /// Returns the recorded exit code or failure reason.
    pub fn failure(&self) -> String {
        self.failure_reason
            .lock()
            .map(|g| g.clone())
            .unwrap_or_else(|_| "未知原因".to_owned())
    }

    /// Requests graceful shutdown, escalating to `SIGKILL` after `term_grace`.
    pub async fn stop_with_grace(&self, term_grace: Duration) -> Result<(), String> {
        if let Ok(mut guard) = self.stop_tx.lock() {
            if let Some(tx) = guard.take() {
                let _ = tx.send(term_grace);
            }
        }
        let total_wait = term_grace + Duration::from_millis(DEFAULT_ENGINE_KILL_WAIT_MS + 1000);
        match tokio::time::timeout(total_wait, self.wait_exited()).await {
            Ok(()) => Ok(()),
            Err(_) => Err("等待测试串流引擎退出超时。".to_owned()),
        }
    }

    /// Requests graceful shutdown and escalates to `SIGKILL` within the quit timeout budget.
    pub async fn stop(&self) -> Result<(), String> {
        self.stop_with_grace(Duration::from_millis(DEFAULT_ENGINE_TERM_GRACE_MS))
            .await
    }
}

/// Spawns the Sunshine engine directly with stdout/stderr rotated into `engine-console.log`,
/// registering the child PID immediately in the global managed-process registry.
pub fn launch_engine(
    profile: &PreparedProfile,
    port: u16,
    platform: &str,
    console_log_max_bytes: Option<u64>,
) -> Result<EngineHandle, String> {
    launch_engine_with_registry(profile, port, platform, console_log_max_bytes, global_registry())
}

/// Spawns the Sunshine engine and tracks it in `registry` (and `managed-engine.json` on macOS).
pub fn launch_engine_with_registry(
    profile: &PreparedProfile,
    port: u16,
    platform: &str,
    console_log_max_bytes: Option<u64>,
    registry: &'static ManagedProcessRegistry,
) -> Result<EngineHandle, String> {
    launch_engine_inner(profile, port, platform, console_log_max_bytes, registry)
}

fn launch_engine_inner(
    profile: &PreparedProfile,
    port: u16,
    platform: &str,
    console_log_max_bytes: Option<u64>,
    registry: &'static ManagedProcessRegistry,
) -> Result<EngineHandle, String> {
    if registry.is_shutting_down() {
        return Err("应用正在退出，已取消启动串流引擎。".to_owned());
    }

    let mut cmd = Command::new(&profile.executable);
    crate::platform_windows::hide_tokio_window(&mut cmd);
    cmd.args(engine_arguments(profile, port, platform))
        .current_dir(&profile.working_directory)
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());

    if platform == "win32" {
        for (key, _) in std::env::vars() {
            if key.eq_ignore_ascii_case("programdata") {
                cmd.env_remove(key);
            }
        }
    } else if platform == "darwin" {
        cmd.env("SIDELANTERN_ENGINE_CONFIG_DIR", &profile.config_directory);
        cmd.env("SIDELANTERN_MANUAL_PERMISSIONS", "1");
    }

    let mut child = cmd
        .spawn()
        .map_err(|e| format!("无法启动串流引擎：{e}"))?;
    let child_pid = child.id();
    let metadata_path = cfg!(target_os = "macos").then(|| managed_engine_metadata_path(&profile.root));
    let registered_entry = child_pid.map(|pid| {
        registry.register(
            pid,
            ManagedChildKind::Sunshine,
            Some(profile.executable.clone()),
            metadata_path.clone(),
        )
    });
    let registered_instance_id = registered_entry.as_ref().map(|e| e.instance_id);
    let start_time = registered_entry.as_ref().and_then(|e| e.start_time);

    #[cfg(target_os = "macos")]
    if let (Some(pid), Some(token), Some(meta_path)) =
        (child_pid, start_time, metadata_path.as_deref())
    {
        let _ = persist_managed_engine_record(meta_path, pid, token, &profile.executable, port);
    }

    // Close the shutdown race: if quit began between pre-check and spawn/register, kill immediately.
    if registry.is_shutting_down() {
        let _ = child.start_kill();
        if let (Some(pid), Some(instance_id)) = (child_pid, registered_instance_id) {
            registry.unregister(pid, instance_id);
            if let Some(meta_path) = metadata_path.as_deref() {
                remove_managed_engine_record_if_matches(meta_path, pid, start_time);
            }
        }
        return Err("应用正在退出，已取消启动串流引擎。".to_owned());
    }

    let stdout = child.stdout.take();
    let stderr = child.stderr.take();

    let writer = Arc::new(Mutex::new(BoundedLogWriter::new(
        &profile.console_log,
        console_log_max_bytes.unwrap_or(DEFAULT_MAX_LOG_BYTES),
    )));

    let pipe_stream = |mut reader: Option<Box<dyn tokio::io::AsyncRead + Unpin + Send>>,
                       writer: Arc<Mutex<BoundedLogWriter>>| {
        tokio::spawn(async move {
            let Some(ref mut r) = reader else {
                return;
            };
            let mut buf = [0u8; 4096];
            loop {
                match r.read(&mut buf).await {
                    Ok(0) | Err(_) => break,
                    Ok(n) => {
                        if let Ok(mut w) = writer.lock() {
                            let _ = w.write(&buf[..n]);
                        }
                    }
                }
            }
        })
    };

    let stdout_task = pipe_stream(
        stdout.map(|s| Box::new(s) as Box<dyn tokio::io::AsyncRead + Unpin + Send>),
        Arc::clone(&writer),
    );
    let stderr_task = pipe_stream(
        stderr.map(|s| Box::new(s) as Box<dyn tokio::io::AsyncRead + Unpin + Send>),
        Arc::clone(&writer),
    );

    let (stop_tx, mut stop_rx) = oneshot::channel::<Duration>();
    let (exited_tx, exited_rx) = watch::channel(false);
    let failure_reason = Arc::new(Mutex::new("未知原因".to_owned()));
    let failure_clone = Arc::clone(&failure_reason);

    let termination_helper = profile.termination_helper.clone();
    let executable = profile.executable.clone();

    tokio::spawn(async move {
        let exit_status = tokio::select! {
            status = child.wait() => status,
            stop_req = &mut stop_rx => {
                let term_grace = stop_req
                    .unwrap_or_else(|_| Duration::from_millis(DEFAULT_ENGINE_TERM_GRACE_MS));
                #[cfg(unix)]
                if let Some(pid) = child_pid {
                    let _ = crate::managed_process::send_sigterm(pid);
                }
                #[cfg(windows)]
                if let (Some(helper), Some(pid)) = (termination_helper.as_ref(), child_pid) {
                    let mut helper_cmd = std::process::Command::new(helper);
                    crate::platform_windows::hide_std_window(&mut helper_cmd);
                    let _ = helper_cmd
                        .args([pid.to_string(), executable.display().to_string()])
                        .status();
                }
                let _ = (child_pid, &termination_helper, &executable);

                match tokio::time::timeout(term_grace, child.wait()).await {
                    Ok(status) => status,
                    Err(_) => {
                        let _ = child.kill().await;
                        match tokio::time::timeout(
                            Duration::from_millis(DEFAULT_ENGINE_KILL_WAIT_MS),
                            child.wait(),
                        )
                        .await
                        {
                            Ok(status) => status,
                            Err(_) => Err(std::io::Error::new(
                                std::io::ErrorKind::TimedOut,
                                "timed out waiting for killed engine",
                            )),
                        }
                    }
                }
            }
        };

        if let (Some(pid), Some(instance_id)) = (child_pid, registered_instance_id) {
            registry.unregister(pid, instance_id);
            if let Some(meta_path) = metadata_path.as_deref() {
                remove_managed_engine_record_if_matches(meta_path, pid, start_time);
            }
        }

        let _ = tokio::time::timeout(Duration::from_millis(250), async {
            let _ = tokio::join!(stdout_task, stderr_task);
        })
        .await;
        if let Ok(mut w) = writer.lock() {
            w.close();
        }
        let reason = match exit_status {
            Ok(status) => status
                .code()
                .map(|c| c.to_string())
                .unwrap_or_else(|| "signal".to_owned()),
            Err(err) => err.to_string(),
        };
        if let Ok(mut f) = failure_clone.lock() {
            *f = reason;
        }
        let _ = exited_tx.send(true);
    });

    Ok(EngineHandle {
        pid: child_pid,
        stop_tx: Mutex::new(Some(stop_tx)),
        exited_rx,
        failure_reason,
    })
}

/// Polls the Sunshine management API until it responds, the engine exits, or startup times out.
pub async fn wait_for_engine<C, Fut, T>(
    engine: &EngineHandle,
    timeout: Duration,
    probe: impl FnMut() -> Fut,
) -> Result<(C, T), String>
where
    Fut: std::future::Future<Output = Result<(C, T), String>>,
{
    let (_tx, rx) = watch::channel(0u64);
    wait_for_engine_cancellable(engine, timeout, rx, 0, probe).await
}

/// Polls the Sunshine management API until ready, exited, timed out, or `cancel_rx` advances past `cancel_gen`.
pub async fn wait_for_engine_cancellable<C, Fut, T>(
    engine: &EngineHandle,
    timeout: Duration,
    mut cancel_rx: watch::Receiver<u64>,
    cancel_gen: u64,
    mut probe: impl FnMut() -> Fut,
) -> Result<(C, T), String>
where
    Fut: std::future::Future<Output = Result<(C, T), String>>,
{
    let deadline = tokio::time::Instant::now() + timeout;
    let mut last_err = String::new();
    while tokio::time::Instant::now() < deadline && !engine.has_exited() {
        if *cancel_rx.borrow() != cancel_gen || global_registry().is_shutting_down() {
            return Err("串流主机启动已取消。".to_owned());
        }
        match probe().await {
            Ok(pair) if !engine.has_exited() => {
                if *cancel_rx.borrow() != cancel_gen || global_registry().is_shutting_down() {
                    return Err("串流主机启动已取消。".to_owned());
                }
                return Ok(pair);
            }
            Ok(_) => break,
            Err(err) => last_err = err,
        }
        tokio::select! {
            _ = tokio::time::sleep(Duration::from_millis(400)) => {}
            _ = engine.wait_exited() => break,
            changed = cancel_rx.changed() => {
                if changed.is_ok() && *cancel_rx.borrow() != cancel_gen {
                    return Err("串流主机启动已取消。".to_owned());
                }
            }
        }
    }
    if engine.has_exited() {
        return Err(format!(
            "测试串流引擎已退出（{}）。请查看引擎日志。",
            engine.failure()
        ));
    }
    Err(if last_err.is_empty() {
        "测试串流引擎未就绪。请查看引擎日志。".to_owned()
    } else {
        format!("测试串流引擎未就绪。请查看引擎日志。（{last_err}）")
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_windows_netstat_output() {
        let sample = "\
Active Connections
  Proto  Local Address          Foreign Address        State           PID
  TCP    0.0.0.0:47989          0.0.0.0:0              LISTENING       1234
  TCP    127.0.0.1:47990        127.0.0.1:50000        ESTABLISHED     1234
  UDP    0.0.0.0:47998          *:*                                    1234
";
        let occupied = parse_windows_netstat_ports(sample);
        assert!(occupied.tcp.contains(&47989));
        assert!(!occupied.tcp.contains(&47990));
        assert!(occupied.udp.contains(&47998));
    }

    #[test]
    fn detects_bound_tcp_port_conflict() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let base = port - 1;
        let err = ensure_ports_available(base).unwrap_err();
        assert_eq!(err.code, "PORT_CONFLICT");
        assert_eq!(err.conflict_port, port);
        assert_eq!(err.conflict_protocol, "TCP");
    }

    #[tokio::test]
    async fn supervises_child_process_and_captures_console_log() {
        let nanos = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-engine-test-{nanos}"));
        std::fs::create_dir_all(&dir).unwrap();
        let console_log = dir.join("engine-console.log");

        let profile = PreparedProfile {
            root: dir.clone(),
            executable: std::path::PathBuf::from("/bin/sh"),
            working_directory: dir.clone(),
            config_directory: dir.clone(),
            config: dir.join("sunshine.conf"),
            credentials: dir.join("sl-management.json"),
            certificate: dir.join("cacert.pem"),
            log_directory: dir.clone(),
            console_log: console_log.clone(),
            termination_helper: None,
            username: "side-lantern".to_owned(),
            password: "secret".to_owned(),
        };
        let args = engine_arguments(&profile, 48989, "darwin");
        assert!(args.iter().any(|a| a == "port=48989"));

        // Smoke-test engine handle lifecycle using `wait_for_engine` with an immediate probe.
        #[cfg(not(target_os = "windows"))]
        let mut cmd = {
            let mut c = Command::new("/bin/sh");
            c.args(["-c", "echo engine-ready; sleep 5"]);
            c
        };
        #[cfg(target_os = "windows")]
        let mut cmd = {
            let mut c = Command::new("cmd.exe");
            crate::platform_windows::hide_tokio_window(&mut c);
            c.args(["/C", "echo engine-ready & ping -n 6 127.0.0.1 >nul"]);
            c
        };
        let child = cmd
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .spawn()
            .unwrap();
        let (stop_tx, mut stop_rx) = oneshot::channel();
        let (exited_tx, exited_rx) = watch::channel(false);
        let log_clone = console_log.clone();
        let mut child_mut = child;
        let mut stdout = child_mut.stdout.take().unwrap();
        tokio::spawn(async move {
            let mut buf = [0u8; 256];
            if let Ok(n) = stdout.read(&mut buf).await {
                let mut w = BoundedLogWriter::new(&log_clone, DEFAULT_MAX_LOG_BYTES);
                let _ = w.write(&buf[..n]);
            }
            tokio::select! {
                _ = child_mut.wait() => {}
                _ = &mut stop_rx => {
                    let _ = child_mut.kill().await;
                    let _ = child_mut.wait().await;
                }
            }
            let _ = exited_tx.send(true);
        });
        let handle = EngineHandle {
            pid: None,
            stop_tx: Mutex::new(Some(stop_tx)),
            exited_rx,
            failure_reason: Arc::new(Mutex::new("0".to_owned())),
        };
        let (ok, val) = wait_for_engine(&handle, Duration::from_secs(2), || async {
            Ok((true, 42u32))
        })
        .await
        .unwrap();
        assert!(ok && val == 42);
        handle.stop().await.unwrap();
        assert!(handle.has_exited());
        let logged = std::fs::read_to_string(&console_log).unwrap();
        assert!(logged.contains("engine-ready"));

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[cfg(unix)]
    #[tokio::test]
    async fn stop_with_grace_escalates_sigkill_for_sigterm_ignoring_child() {
        let nanos = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-engine-sigkill-{nanos}"));
        std::fs::create_dir_all(&dir).unwrap();
        let script_path = dir.join("fake-sunshine.sh");
        std::fs::write(&script_path, "#!/bin/sh\ntrap '' TERM\nsleep 30\n").unwrap();
        use std::os::unix::fs::PermissionsExt;
        std::fs::set_permissions(&script_path, std::fs::Permissions::from_mode(0o755)).unwrap();

        let profile = PreparedProfile {
            root: dir.clone(),
            executable: script_path,
            working_directory: dir.clone(),
            config_directory: dir.clone(),
            config: dir.join("sunshine.conf"),
            credentials: dir.join("sl-management.json"),
            certificate: dir.join("cacert.pem"),
            log_directory: dir.clone(),
            console_log: dir.join("engine-console.log"),
            termination_helper: None,
            username: "side-lantern".to_owned(),
            password: "secret".to_owned(),
        };

        let registry = Box::leak(Box::new(ManagedProcessRegistry::new()));
        let handle = launch_engine_with_registry(&profile, 48989, "darwin", None, registry)
            .expect("should launch fake engine");
        let pid = handle.pid().expect("engine pid must be recorded");
        assert!(registry.snapshot().iter().any(|e| e.pid == pid));
        #[cfg(target_os = "macos")]
        assert!(managed_engine_metadata_path(&dir).exists());

        let started_at = std::time::Instant::now();
        handle
            .stop_with_grace(Duration::from_millis(250))
            .await
            .expect("stop_with_grace must escalate to SIGKILL");
        assert!(handle.has_exited());
        assert!(
            started_at.elapsed() < Duration::from_secs(3),
            "SIGKILL escalation took too long: {:?}",
            started_at.elapsed()
        );
        assert!(registry.snapshot().is_empty());
        #[cfg(target_os = "macos")]
        assert!(!managed_engine_metadata_path(&dir).exists());

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[cfg(unix)]
    #[tokio::test]
    async fn launch_engine_refuses_spawn_when_registry_shutting_down() {
        let nanos = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-engine-shutdown-{nanos}"));
        std::fs::create_dir_all(&dir).unwrap();

        let profile = PreparedProfile {
            root: dir.clone(),
            executable: std::path::PathBuf::from("/bin/sleep"),
            working_directory: dir.clone(),
            config_directory: dir.clone(),
            config: dir.join("sunshine.conf"),
            credentials: dir.join("sl-management.json"),
            certificate: dir.join("cacert.pem"),
            log_directory: dir.clone(),
            console_log: dir.join("engine-console.log"),
            termination_helper: None,
            username: "side-lantern".to_owned(),
            password: "secret".to_owned(),
        };

        let registry = Box::leak(Box::new(ManagedProcessRegistry::new()));
        registry.begin_shutdown();
        let res = launch_engine_with_registry(&profile, 48989, "darwin", None, registry);
        assert!(res.is_err());
        assert!(registry.snapshot().is_empty());
        #[cfg(target_os = "macos")]
        assert!(!managed_engine_metadata_path(&dir).exists());

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[tokio::test]
    async fn wait_for_engine_cancellable_aborts_immediately() {
        let (_stop_tx, _stop_rx) = oneshot::channel::<Duration>();
        let (_exited_tx, exited_rx) = watch::channel(false);
        let handle = EngineHandle {
            pid: None,
            stop_tx: Mutex::new(Some(_stop_tx)),
            exited_rx,
            failure_reason: Arc::new(Mutex::new("0".to_owned())),
        };
        let (cancel_tx, cancel_rx) = watch::channel(0u64);
        let started_at = std::time::Instant::now();
        tokio::spawn(async move {
            tokio::time::sleep(Duration::from_millis(80)).await;
            let _ = cancel_tx.send(1);
        });
        let res: Result<(bool, u32), String> =
            wait_for_engine_cancellable(&handle, Duration::from_secs(10), cancel_rx, 0, || async {
                Err("not ready".to_owned())
            })
            .await;
        assert!(res.is_err());
        assert!(started_at.elapsed() < Duration::from_secs(2));
    }
}
