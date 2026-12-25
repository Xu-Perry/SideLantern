//! Virtual microphone status, installation, and removal helpers.
//!
//! Mirrors `desktop/lib/virtual-mic.cjs` (macOS `SideLanternMic.driver` HAL plugin
//! via `osascript` + `coreaudiod` restart; Windows Steam Streaming Microphone detection).

use serde_json::{json, Value};
use std::collections::HashSet;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

pub const DEFAULT_WAIT_TIMEOUT_MS: u64 = 10_000;
pub const DEFAULT_POLL_INTERVAL_MS: u64 = 400;

pub const HAL_PLUGIN_DIR: &str = "/Library/Audio/Plug-Ins/HAL";
pub const DRIVER_NAME: &str = "SideLanternMic.driver";
pub const DEVICE_NAME: &str = "SideLantern Virtual Mic";
pub const DEFAULT_INSTALL_PATH: &str = "/Library/Audio/Plug-Ins/HAL/SideLanternMic.driver";
pub const COREAUDIOD_RESTARTED_MARKER: &str = "SIDELANTERN_COREAUDIOD_RESTARTED";
pub const COREAUDIOD_RESTART_FAILED_MARKER: &str = "SIDELANTERN_COREAUDIOD_RESTART_FAILED";
pub const WIN_STEAM_MIC_DEVICE_TOKEN: &str = "Steam Streaming Microphone";
pub const WIN_STEAM_MIC_INF_NAME: &str = "SteamStreamingMicrophone.inf";

/// Escapes a string for safe inclusion inside single quotes in POSIX shell scripts.
pub fn shell_quote(value: &str) -> String {
    format!("'{}'", value.replace('\'', "'\\''"))
}

/// Escapes a string for safe inclusion inside double quotes in AppleScript.
pub fn escape_applescript_string(value: &str) -> String {
    value.replace('\\', "\\\\").replace('"', "\\\"")
}

/// Builds the shell snippet that restarts `coreaudiod` and prints a deterministic marker.
pub fn build_restart_coreaudio_snippet() -> String {
    format!(
        "if /usr/bin/killall coreaudiod >/dev/null 2>&1 || /bin/launchctl kill SIGTERM system/com.apple.audio.coreaudiod >/dev/null 2>&1; then echo {COREAUDIOD_RESTARTED_MARKER}; else echo {COREAUDIOD_RESTART_FAILED_MARKER}; fi"
    )
}

/// Builds the privileged install shell command for `SideLanternMic.driver`.
pub fn build_mac_install_command(bundled_path: &Path, install_path: &Path) -> String {
    let parent = install_path.parent().unwrap_or_else(|| Path::new(HAL_PLUGIN_DIR));
    let file_ops = [
        format!("mkdir -p {}", shell_quote(&parent.display().to_string())),
        format!("rm -rf {}", shell_quote(&install_path.display().to_string())),
        format!(
            "ditto {} {}",
            shell_quote(&bundled_path.display().to_string()),
            shell_quote(&install_path.display().to_string())
        ),
        format!("chown -R root:wheel {}", shell_quote(&install_path.display().to_string())),
        format!("chmod -R a+rX,go-w {}", shell_quote(&install_path.display().to_string())),
    ]
    .join(" && ");
    format!("{file_ops} && {{ {}; }}", build_restart_coreaudio_snippet())
}

/// Builds the privileged uninstall shell command for `SideLanternMic.driver`.
pub fn build_mac_uninstall_command(install_path: &Path) -> String {
    format!(
        "rm -rf {} && {{ {}; }}",
        shell_quote(&install_path.display().to_string()),
        build_restart_coreaudio_snippet()
    )
}

/// Recursively extracts CoreAudio device names from `system_profiler SPAudioDataType -json`.
pub fn extract_audio_device_names(node: &Value, names: &mut Vec<String>) {
    match node {
        Value::Array(items) => {
            for entry in items {
                extract_audio_device_names(entry, names);
            }
        }
        Value::Object(map) => {
            if let Some(name) = map.get("_name").and_then(Value::as_str) {
                if map.contains_key("coreaudio_device_input")
                    || map.contains_key("coreaudio_device_output")
                    || map.contains_key("coreaudio_device_manufacturer")
                {
                    names.push(name.to_owned());
                }
            }
            if let Some(items) = map.get("_items") {
                extract_audio_device_names(items, names);
            }
        }
        _ => {}
    }
}

/// Parses a `REG_SZ` / `REG_EXPAND_SZ` line from `reg.exe query` output.
pub fn parse_reg_query_value(stdout: &str, value_name: &str) -> String {
    let target = value_name.to_ascii_lowercase();
    for line in stdout.lines() {
        let mut parts = line.split_whitespace();
        let Some(name) = parts.next() else {
            continue;
        };
        if name.to_ascii_lowercase() != target {
            continue;
        }
        let Some(kind) = parts.next() else {
            continue;
        };
        if !kind.eq_ignore_ascii_case("REG_SZ") && !kind.eq_ignore_ascii_case("REG_EXPAND_SZ") {
            continue;
        }
        if let Some(pos) = line.find(kind) {
            let raw = line[pos + kind.len()..].trim();
            return raw.replace('/', "\\").trim_end_matches('\\').to_owned();
        }
    }
    String::new()
}

/// Builds deduplicated Windows Steam Streaming Microphone INF candidate paths.
pub fn build_win_steam_inf_candidates(
    common_x86: Option<&str>,
    common: Option<&str>,
    steam_roots: &[String],
    arch: &str,
) -> Vec<String> {
    let win_arch = if arch == "aarch64" || arch == "arm64" {
        "arm64"
    } else {
        "x64"
    };
    let mut out = Vec::new();
    let mut seen = HashSet::new();
    let mut push = |base: &str| {
        let normalized = base.trim().replace('/', "\\").trim_end_matches('\\').to_owned();
        if normalized.is_empty() {
            return;
        }
        let inf = format!("{normalized}\\drivers\\Windows10\\{win_arch}\\{WIN_STEAM_MIC_INF_NAME}");
        if seen.insert(inf.to_ascii_lowercase()) {
            out.push(inf);
        }
    };
    if let Some(c) = common_x86 {
        if !c.trim().is_empty() {
            push(&format!("{}\\Steam", c.trim().trim_end_matches('\\')));
        }
    }
    if let Some(c) = common {
        if !c.trim().is_empty() {
            push(&format!("{}\\Steam", c.trim().trim_end_matches('\\')));
        }
    }
    for root in steam_roots {
        push(root);
    }
    out
}

/// Resolves the bundled `SideLanternMic.driver` path inside app resources or build outputs.
pub fn resolve_bundled_driver_path(resources_path: Option<&Path>, repo_root: &Path) -> Option<PathBuf> {
    let mut candidates = Vec::new();
    if let Some(res) = resources_path {
        candidates.push(res.join("drivers").join(DRIVER_NAME));
    }
    candidates.push(
        repo_root
            .join("cmake-build-sidelantern/Sunshine.app/Contents/Resources/drivers")
            .join(DRIVER_NAME),
    );
    candidates.push(repo_root.join("cmake-build-sidelantern").join(DRIVER_NAME));

    candidates.into_iter().find(|candidate| {
        candidate.exists()
            && candidate.join("Contents/MacOS/SideLanternMic").exists()
            && candidate.join("Contents/Info.plist").exists()
    })
}

/// Trait abstracting privileged execution, `coreaudiod` PID, and audio probing for testability.
pub trait VirtualMicOps: Send + Sync {
    fn run_privileged_mac_shell(&self, shell_script: &str) -> Result<String, String>;
    fn get_coreaudio_pid(&self) -> Option<String> {
        Some("1".to_owned())
    }
    fn query_device_present(&self) -> Option<bool> {
        Some(self.is_device_present())
    }
    fn is_device_present(&self) -> bool;
    fn sleep(&self, duration: Duration) {
        std::thread::sleep(duration);
    }
}

/// Returns a synchronous status snapshot for the virtual microphone subsystem.
pub fn get_virtual_mic_status(
    platform: &str,
    resources_path: Option<&Path>,
    repo_root: &Path,
    install_path: &Path,
    needs_reboot: bool,
) -> Value {
    if platform == "darwin" {
        let bundled = resolve_bundled_driver_path(resources_path, repo_root);
        let installed = install_path.join("Contents/MacOS/SideLanternMic").exists();
        json!({
            "platform": "darwin",
            "supported": true,
            "installed": installed,
            "bundled": bundled.is_some(),
            "bundledPath": bundled.map(|p| p.display().to_string()).unwrap_or_default(),
            "installPath": install_path.display().to_string(),
            "needsReboot": needs_reboot,
        })
    } else if platform == "win32" {
        let common_x86 = std::env::var("CommonProgramFiles(x86)").ok();
        let common = std::env::var("CommonProgramFiles").ok();
        let candidates = build_win_steam_inf_candidates(
            common_x86.as_deref(),
            common.as_deref(),
            &[],
            std::env::consts::ARCH,
        );
        let inf_path = candidates
            .into_iter()
            .find(|p| Path::new(p).exists())
            .unwrap_or_default();
        let steam_installed = !inf_path.is_empty();
        let endpoints_ready = if steam_installed {
            probe_windows_steam_endpoints()
        } else {
            false
        };
        json!({
            "platform": "win32",
            "supported": true,
            "steamInstalled": steam_installed,
            "driverInfFound": !inf_path.is_empty(),
            "endpointsReady": endpoints_ready,
            "installed": endpoints_ready,
            "driverInfPath": inf_path,
            "needsReboot": if endpoints_ready { false } else { needs_reboot },
        })
    } else {
        json!({
            "platform": platform,
            "supported": false,
            "installed": false,
            "bundled": false,
            "bundledPath": "",
            "installPath": "",
        })
    }
}

/// Probes whether Steam Streaming Audio endpoints (microphone + speakers) are ready on Windows.
#[cfg(target_os = "windows")]
pub fn probe_windows_steam_endpoints() -> bool {
    let sys_root = std::env::var("SystemRoot").unwrap_or_else(|_| r"C:\Windows".to_owned());
    let ps_exe = format!(r"{sys_root}\System32\WindowsPowerShell\v1.0\powershell.exe");
    let script = "@(Get-PnpDevice -Class AudioEndpoint -Status OK -ErrorAction SilentlyContinue | Where-Object { $_.FriendlyName -like '*Steam Streaming*' }).Count";
    let mut cmd = std::process::Command::new(&ps_exe);
    crate::platform_windows::hide_std_window(&mut cmd);
    let output = cmd
        .args(["-NoProfile", "-NonInteractive", "-Command", script])
        .output();
    match output {
        Ok(out) if out.status.success() => String::from_utf8_lossy(&out.stdout)
            .trim()
            .parse::<u32>()
            .map(|count| count >= 2)
            .unwrap_or(false),
        _ => false,
    }
}

/// Non-Windows stub for Steam Streaming Audio endpoint probing.
#[cfg(not(target_os = "windows"))]
pub fn probe_windows_steam_endpoints() -> bool {
    false
}

/// Default OS-backed macOS virtual mic operations using `/usr/bin/osascript`.
pub struct SystemVirtualMicOps;

impl VirtualMicOps for SystemVirtualMicOps {
    fn run_privileged_mac_shell(&self, shell_script: &str) -> Result<String, String> {
        #[cfg(target_os = "macos")]
        {
            let script = format!(
                "do shell script \"{}\" with administrator privileges",
                escape_applescript_string(shell_script)
            );
            let output = std::process::Command::new("/usr/bin/osascript")
                .args(["-e", &script])
                .output()
                .map_err(|e| format!("虚拟麦克风驱动操作失败：{e}"))?;
            if !output.status.success() {
                let stderr = String::from_utf8_lossy(&output.stderr);
                if stderr.contains("User canceled") || stderr.contains("-128") {
                    return Err("已取消管理员授权，未更改虚拟麦克风驱动。".to_owned());
                }
                return Err(format!("虚拟麦克风驱动操作失败：{}", stderr.trim()));
            }
            Ok(String::from_utf8_lossy(&output.stdout).into_owned())
        }
        #[cfg(not(target_os = "macos"))]
        {
            let _ = shell_script;
            Err("当前平台无需手动安装 macOS 虚拟麦克风驱动。".to_owned())
        }
    }

    fn get_coreaudio_pid(&self) -> Option<String> {
        #[cfg(target_os = "macos")]
        {
            let output = std::process::Command::new("/usr/bin/pgrep")
                .args(["-x", "coreaudiod"])
                .output()
                .ok()?;
            let pid = String::from_utf8_lossy(&output.stdout)
                .split_whitespace()
                .next()?
                .to_owned();
            (!pid.is_empty()).then_some(pid)
        }
        #[cfg(not(target_os = "macos"))]
        {
            None
        }
    }

    fn query_device_present(&self) -> Option<bool> {
        #[cfg(target_os = "macos")]
        {
            let output = std::process::Command::new("/usr/sbin/system_profiler")
                .args(["SPAudioDataType", "-json"])
                .output()
                .ok()?;
            let parsed = serde_json::from_slice::<Value>(&output.stdout).ok()?;
            let mut names = Vec::new();
            if let Some(root) = parsed.get("SPAudioDataType") {
                extract_audio_device_names(root, &mut names);
            }
            Some(names.iter().any(|n| n == DEVICE_NAME))
        }
        #[cfg(not(target_os = "macos"))]
        {
            Some(false)
        }
    }

    fn is_device_present(&self) -> bool {
        self.query_device_present().unwrap_or(false)
    }
}

/// Polls until `coreaudiod` restarts (new PID) and reports `expected_present`, or times out.
pub fn wait_for_coreaudio_state(
    ops: &dyn VirtualMicOps,
    expected_present: bool,
    previous_pid: Option<&str>,
    wait_timeout: Duration,
    poll_interval: Duration,
) -> bool {
    let deadline = Instant::now() + wait_timeout;
    let poll = poll_interval.max(Duration::from_millis(1));
    loop {
        if let Some(current_pid) = ops.get_coreaudio_pid() {
            let restarted = previous_pid.map_or(true, |prev| prev != current_pid);
            if restarted && ops.query_device_present() == Some(expected_present) {
                return true;
            }
        }
        let now = Instant::now();
        if now >= deadline {
            return false;
        }
        let remaining = deadline.saturating_duration_since(now);
        ops.sleep(poll.min(remaining));
    }
}

/// Validates a Windows Steam Streaming Microphone INF path before elevated `pnputil` execution.
pub fn validate_win_steam_inf_path(inf_path: &str) -> Result<String, String> {
    let normalized = inf_path.trim().replace('/', "\\").trim_end_matches('\\').to_owned();
    let suffix = format!("\\{}", WIN_STEAM_MIC_INF_NAME.to_ascii_lowercase());
    if normalized.is_empty()
        || normalized.contains(['"', '\r', '\n'])
        || !normalized.to_ascii_lowercase().ends_with(&suffix)
    {
        return Err("无效的 Steam 虚拟麦克风驱动路径。".to_owned());
    }
    Ok(normalized)
}

/// Installs the Steam Streaming Microphone INF on Windows via elevated `pnputil.exe`.
#[cfg(target_os = "windows")]
pub fn install_windows_steam_driver(inf_path: &str) -> Result<bool, String> {
    let validated = validate_win_steam_inf_path(inf_path)?;
    let escaped = validated.replace('\'', "''");
    let sys_root = std::env::var("SystemRoot").unwrap_or_else(|_| r"C:\Windows".to_owned());
    let ps = format!(r"{sys_root}\System32\WindowsPowerShell\v1.0\powershell.exe");
    let script = format!(
        "$p = Start-Process -FilePath 'pnputil.exe' -ArgumentList ('/add-driver \"' + '{escaped}' + '\" /install') -Verb RunAs -Wait -WindowStyle Hidden -PassThru; \
         if (-not $p) {{ throw 'Failed to start pnputil.exe'; }} \
         Write-Output ('PNPUTIL_EXIT=' + $p.ExitCode)"
    );
    let mut cmd = std::process::Command::new(ps);
    crate::platform_windows::hide_std_window(&mut cmd);
    let output = cmd
        .args(["-NoProfile", "-NonInteractive", "-Command", &script])
        .output()
        .map_err(|e| format!("安装 Steam 虚拟麦克风驱动失败：{e}"))?;
    let stdout = String::from_utf8_lossy(&output.stdout);
    let Some(marker) = stdout.lines().find_map(|l| l.strip_prefix("PNPUTIL_EXIT=")) else {
        let stderr = String::from_utf8_lossy(&output.stderr);
        if stderr.to_ascii_lowercase().contains("cancel") || stderr.contains("1223") {
            return Err("已取消管理员授权，未安装虚拟麦克风驱动。".to_owned());
        }
        return Err("未能获取驱动安装退出状态，请确认管理员授权后重试。".to_owned());
    };
    match marker.trim().parse::<i32>() {
        Ok(0) => Ok(false),
        Ok(3010) => Ok(true),
        Ok(code) => Err(format!("安装 Steam 虚拟麦克风驱动失败（pnputil 退出码 {code}）。")),
        Err(_) => Err("未能获取驱动安装退出状态，请确认管理员授权后重试。".to_owned()),
    }
}

/// Installs `SideLanternMic.driver` on macOS using `ops` and polls `coreaudiod` until ready.
pub fn install_mac_driver_with_polling(
    bundled_path: &Path,
    install_path: &Path,
    ops: &dyn VirtualMicOps,
    wait_timeout: Duration,
    poll_interval: Duration,
) -> Result<(bool, bool), String> {
    let previous_pid = ops.get_coreaudio_pid();
    let cmd = build_mac_install_command(bundled_path, install_path);
    let stdout = ops.run_privileged_mac_shell(&cmd)?;
    let restarted = stdout.contains(COREAUDIOD_RESTARTED_MARKER)
        && !stdout.contains(COREAUDIOD_RESTART_FAILED_MARKER);
    if !restarted {
        return Ok((false, false));
    }
    let ready = wait_for_coreaudio_state(
        ops,
        true,
        previous_pid.as_deref(),
        wait_timeout,
        poll_interval,
    );
    Ok((true, ready))
}

/// Installs `SideLanternMic.driver` on macOS with default polling parameters.
pub fn install_mac_driver(
    bundled_path: &Path,
    install_path: &Path,
    ops: &dyn VirtualMicOps,
) -> Result<(bool, bool), String> {
    install_mac_driver_with_polling(
        bundled_path,
        install_path,
        ops,
        Duration::from_millis(DEFAULT_WAIT_TIMEOUT_MS),
        Duration::from_millis(DEFAULT_POLL_INTERVAL_MS),
    )
}

/// Uninstalls `SideLanternMic.driver` on macOS using `ops` and polls `coreaudiod` until removed.
pub fn uninstall_mac_driver_with_polling(
    install_path: &Path,
    ops: &dyn VirtualMicOps,
    wait_timeout: Duration,
    poll_interval: Duration,
) -> Result<(bool, bool), String> {
    let previous_pid = ops.get_coreaudio_pid();
    let cmd = build_mac_uninstall_command(install_path);
    let stdout = ops.run_privileged_mac_shell(&cmd)?;
    let restarted = stdout.contains(COREAUDIOD_RESTARTED_MARKER)
        && !stdout.contains(COREAUDIOD_RESTART_FAILED_MARKER);
    if !restarted {
        return Ok((false, false));
    }
    let removed = wait_for_coreaudio_state(
        ops,
        false,
        previous_pid.as_deref(),
        wait_timeout,
        poll_interval,
    );
    Ok((true, removed))
}

/// Uninstalls `SideLanternMic.driver` on macOS with default polling parameters.
pub fn uninstall_mac_driver(
    install_path: &Path,
    ops: &dyn VirtualMicOps,
) -> Result<(bool, bool), String> {
    uninstall_mac_driver_with_polling(
        install_path,
        ops,
        Duration::from_millis(DEFAULT_WAIT_TIMEOUT_MS),
        Duration::from_millis(DEFAULT_POLL_INTERVAL_MS),
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    struct FakeOps {
        stdout: String,
        pids: std::sync::Mutex<Vec<Option<String>>>,
        present_seq: std::sync::Mutex<Vec<Option<bool>>>,
    }

    impl FakeOps {
        fn simple(stdout: String, present: bool) -> Self {
            Self {
                stdout,
                pids: std::sync::Mutex::new(vec![Some("100".to_owned()), Some("200".to_owned())]),
                present_seq: std::sync::Mutex::new(vec![Some(present)]),
            }
        }
    }

    impl VirtualMicOps for FakeOps {
        fn run_privileged_mac_shell(&self, _shell_script: &str) -> Result<String, String> {
            Ok(self.stdout.clone())
        }
        fn get_coreaudio_pid(&self) -> Option<String> {
            let mut g = self.pids.lock().unwrap();
            if g.len() > 1 {
                g.remove(0)
            } else {
                g.first().cloned().flatten()
            }
        }
        fn query_device_present(&self) -> Option<bool> {
            let mut g = self.present_seq.lock().unwrap();
            if g.len() > 1 {
                g.remove(0)
            } else {
                g.first().copied().flatten()
            }
        }
        fn is_device_present(&self) -> bool {
            self.query_device_present().unwrap_or(false)
        }
        fn sleep(&self, _duration: Duration) {}
    }

    #[test]
    fn quotes_shell_and_applescript_safely_and_parses_audio_devices() {
        assert_eq!(shell_quote("/tmp/a'b"), "'/tmp/a'\\''b'");
        assert_eq!(escape_applescript_string(r#"a"b\c"#), r#"a\"b\\c"#);

        let data = json!({
            "_items": [
                { "_name": "Built-in Mic", "coreaudio_device_input": 1 },
                { "_name": DEVICE_NAME, "coreaudio_device_output": 2 },
                { "_name": "Folder", "_items": [{ "_name": "USB Mic", "coreaudio_device_manufacturer": "X" }] }
            ]
        });
        let mut names = Vec::new();
        extract_audio_device_names(&data, &mut names);
        assert_eq!(names, vec!["Built-in Mic", DEVICE_NAME, "USB Mic"]);
    }

    #[test]
    fn parses_reg_query_and_builds_win_inf_candidates() {
        let reg = "    SteamPath    REG_SZ    C:/Program Files (x86)/Steam/\r\n";
        let root = parse_reg_query_value(reg, "SteamPath");
        assert_eq!(root, r"C:\Program Files (x86)\Steam");
        let list = build_win_steam_inf_candidates(
            Some(r"C:\Program Files (x86)\Common Files"),
            None,
            &[root],
            "x86_64",
        );
        assert_eq!(list.len(), 2);
        assert!(list[0].ends_with(r"drivers\Windows10\x64\SteamStreamingMicrophone.inf"));
        assert!(validate_win_steam_inf_path(&list[0]).is_ok());
        assert!(validate_win_steam_inf_path(r#"C:\bad"path\SteamStreamingMicrophone.inf"#).is_err());
        assert!(validate_win_steam_inf_path(r"C:\foo\other.inf").is_err());
    }

    #[test]
    fn installs_and_uninstalls_with_marker_checks_and_coreaudio_polling() {
        let ok_ops = FakeOps::simple(format!("{COREAUDIOD_RESTARTED_MARKER}\n"), true);
        assert_eq!(
            install_mac_driver_with_polling(
                Path::new("/tmp/src.driver"),
                Path::new(DEFAULT_INSTALL_PATH),
                &ok_ops,
                Duration::from_millis(20),
                Duration::from_millis(1),
            )
            .unwrap(),
            (true, true)
        );

        let delayed_ops = FakeOps {
            stdout: format!("{COREAUDIOD_RESTARTED_MARKER}\n"),
            pids: std::sync::Mutex::new(vec![
                Some("100".to_owned()),
                Some("100".to_owned()),
                Some("200".to_owned()),
            ]),
            present_seq: std::sync::Mutex::new(vec![Some(false), Some(true)]),
        };
        assert_eq!(
            install_mac_driver_with_polling(
                Path::new("/tmp/src.driver"),
                Path::new(DEFAULT_INSTALL_PATH),
                &delayed_ops,
                Duration::from_millis(50),
                Duration::from_millis(1),
            )
            .unwrap(),
            (true, true)
        );

        let fail_ops = FakeOps::simple(format!("{COREAUDIOD_RESTART_FAILED_MARKER}\n"), false);
        assert_eq!(
            uninstall_mac_driver_with_polling(
                Path::new(DEFAULT_INSTALL_PATH),
                &fail_ops,
                Duration::from_millis(20),
                Duration::from_millis(1),
            )
            .unwrap(),
            (false, false)
        );

        let stuck_ops = FakeOps {
            stdout: format!("{COREAUDIOD_RESTARTED_MARKER}\n"),
            pids: std::sync::Mutex::new(vec![Some("100".to_owned())]),
            present_seq: std::sync::Mutex::new(vec![Some(false)]),
        };
        assert_eq!(
            install_mac_driver_with_polling(
                Path::new("/tmp/src.driver"),
                Path::new(DEFAULT_INSTALL_PATH),
                &stuck_ops,
                Duration::from_millis(5),
                Duration::from_millis(1),
            )
            .unwrap(),
            (true, false)
        );
    }
}
