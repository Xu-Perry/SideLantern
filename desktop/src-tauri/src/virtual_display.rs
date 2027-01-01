//! Virtual display discovery and control wrappers (macOS virtual screen & Windows SideLanternVDD / legacy MttVDD).
//!
//! Mirrors `desktop/lib/virtual-display.cjs`.

use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::collections::BTreeMap;

/// Display mode reported by the engine or Windows probe helper.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct DisplayMode {
    pub width: u32,
    pub height: u32,
    pub refresh_rate: u32,
}

impl DisplayMode {
    /// Returns `true` when dimensions are positive and refresh rate > 1 Hz.
    pub fn is_valid(&self) -> bool {
        self.width > 0 && self.height > 0 && self.refresh_rate > 1
    }
}

/// Output entry parsed from `ProbeVirtualDisplay.exe`.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct ProbeOutput {
    pub windows_name: String,
    pub mode: Option<DisplayMode>,
    pub modes: Vec<DisplayMode>,
}

/// Result parsed from `ProbeVirtualDisplay.exe`.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct ProbeResult {
    pub detected: bool,
    pub driver: Option<String>,
    pub installed: bool,
    pub state: Option<String>,
    pub problem_code: Option<u32>,
    pub outputs: Vec<ProbeOutput>,
}

impl ProbeResult {
    /// Returns `true` when the probe found a SideLanternVDD devnode in a disabled or problem state.
    pub fn is_unhealthy_driver(&self) -> bool {
        let is_slvdd = self
            .driver
            .as_deref()
            .is_some_and(is_sidelantern_vdd_driver);
        let bad_state = self
            .state
            .as_deref()
            .is_some_and(|s| matches!(s, "disabled" | "problem"));
        is_slvdd && (bad_state || self.problem_code.is_some_and(|c| c != 0))
    }
}

/// Returns `true` when the driver identifier refers to `SideLanternVDD`.
pub(crate) fn is_sidelantern_vdd_driver(driver: &str) -> bool {
    let lower = driver.trim().to_ascii_lowercase();
    lower == "sidelantern-vdd" || lower == "sidelanternvdd"
}

pub(crate) fn is_windows_display_name(name: &str) -> bool {
    let lower = name.to_ascii_lowercase();
    let Some(rest) = lower.strip_prefix(r"\\.\display") else {
        return false;
    };
    !rest.is_empty() && !rest.starts_with('0') && rest.chars().all(|c| c.is_ascii_digit())
}

pub(crate) fn is_device_uuid_braced(value: &str) -> bool {
    let Some(inner) = value.strip_prefix('{').and_then(|s| s.strip_suffix('}')) else {
        return false;
    };
    let parts: Vec<&str> = inner.split('-').collect();
    parts.len() == 5
        && parts[0].len() == 8
        && parts[1].len() == 4
        && parts[2].len() == 4
        && parts[3].len() == 4
        && parts[4].len() == 12
        && parts
            .iter()
            .all(|p| p.chars().all(|c| c.is_ascii_hexdigit()))
}

/// Parses tab-separated stdout from `ProbeVirtualDisplay.exe`.
pub fn parse_windows_probe_output(stdout: &str) -> Result<ProbeResult, String> {
    let mut lines = stdout.trim().lines();
    let presence = lines
        .next()
        .ok_or_else(|| "Windows display probe returned invalid data.".to_owned())?;
    let detected = match presence {
        "present\t1" => true,
        "present\t0" => false,
        _ => return Err("Windows display probe returned invalid data.".to_owned()),
    };

    let mut driver: Option<String> = None;
    let mut installed = false;
    let mut state: Option<String> = None;
    let mut problem_code: Option<u32> = None;
    let mut outputs: BTreeMap<String, ProbeOutput> = BTreeMap::new();
    for line in lines {
        let fields: Vec<&str> = line.split('\t').collect();
        if fields.len() < 2 {
            continue;
        }
        let tag = fields[0];
        let name = fields[1];
        if tag == "driver" {
            let normalized = name.trim().to_ascii_lowercase();
            if matches!(normalized.as_str(), "sidelantern-vdd" | "sidelanternvdd") {
                driver = Some("sidelantern-vdd".to_owned());
            } else if normalized == "mttvdd" {
                driver = Some("mttvdd".to_owned());
            } else if normalized == "none" {
                driver = Some("none".to_owned());
            }
            continue;
        }
        if tag == "installed" {
            installed = name.trim() == "1";
            continue;
        }
        if tag == "state" {
            let normalized = name.trim().to_ascii_lowercase();
            if matches!(normalized.as_str(), "ready" | "disabled" | "problem" | "absent") {
                state = Some(normalized);
            }
            continue;
        }
        if tag == "problem" {
            if let Ok(code) = name.trim().parse::<u32>() {
                problem_code = Some(code);
            }
            continue;
        }
        if !is_windows_display_name(name) {
            continue;
        }
        if tag == "display" {
            outputs.insert(
                name.to_owned(),
                ProbeOutput {
                    windows_name: name.to_owned(),
                    mode: None,
                    modes: Vec::new(),
                },
            );
        } else if fields.len() >= 5 {
            let Some(out) = outputs.get_mut(name) else {
                continue;
            };
            let (Ok(width), Ok(height), Ok(refresh_rate)) = (
                fields[2].parse::<u32>(),
                fields[3].parse::<u32>(),
                fields[4].parse::<u32>(),
            ) else {
                continue;
            };
            let mode = DisplayMode {
                width,
                height,
                refresh_rate,
            };
            if tag == "current" {
                out.mode = Some(mode);
            } else if tag == "mode" {
                out.modes.push(mode);
            }
        }
    }

    Ok(ProbeResult {
        detected,
        driver,
        installed: installed || detected,
        state,
        problem_code,
        outputs: outputs.into_values().collect(),
    })
}

/// Deduplicates and sorts supported display modes by width, height, refresh rate.
pub fn supported_modes(modes: &[DisplayMode]) -> Vec<DisplayMode> {
    let mut unique: BTreeMap<(u32, u32, u32), DisplayMode> = BTreeMap::new();
    for mode in modes {
        if mode.is_valid() {
            unique.insert((mode.width, mode.height, mode.refresh_rate), mode.clone());
        }
    }
    unique.into_values().collect()
}

fn parse_modes_value(value: Option<&Value>) -> Vec<DisplayMode> {
    let Some(arr) = value.and_then(Value::as_array) else {
        return Vec::new();
    };
    let raw: Vec<DisplayMode> = arr
        .iter()
        .filter_map(|item| {
            Some(DisplayMode {
                width: item.get("width")?.as_u64()? as u32,
                height: item.get("height")?.as_u64()? as u32,
                refresh_rate: item.get("refreshRate")?.as_u64()? as u32,
            })
        })
        .collect();
    supported_modes(&raw)
}

fn parse_single_mode(value: Option<&Value>) -> Option<DisplayMode> {
    let item = value?.as_object()?;
    let mode = DisplayMode {
        width: item.get("width")?.as_u64()? as u32,
        height: item.get("height")?.as_u64()? as u32,
        refresh_rate: item.get("refreshRate")?.as_u64()? as u32,
    };
    mode.is_valid().then_some(mode)
}

fn windows_managed_reason(
    state: &str,
    enabled: bool,
    controllable: bool,
    is_sidelantern: bool,
) -> &'static str {
    if enabled && controllable {
        return "SideLantern 虚拟副屏已启用，可在串流设置或支持无线副屏的客户端中选择。";
    }
    if !enabled && controllable {
        return "Windows 虚拟显示器已就绪，可在此手动启用，或由支持无线副屏的客户端按需自动启用。";
    }
    if is_sidelantern && !enabled {
        return "SideLantern 虚拟显示驱动已就绪，支持无线副屏的客户端连接时会按需自动创建虚拟屏。";
    }
    match state {
        "multiple_targets" => "检测到多个 MttVDD 虚拟显示器，请在 Windows 显示设置或驱动控制面板中管理。",
        "primary_or_sole" => "虚拟显示器当前为主显示器或唯一活动屏幕，无法在此直接关闭。",
        "mirrored" => "虚拟显示器当前处于复制/镜像模式，请在 Windows 显示设置中切换为扩展模式后再管理。",
        _ => "已检测到共享虚拟显示器。请在 Windows 或驱动控制面板中启停和修改模式。",
    }
}

/// Formats a Chinese status reason for an unhealthy (disabled or problem) `SideLanternVDD` devnode.
pub fn format_unhealthy_vdd_reason(state: &str, problem_code: Option<u32>) -> String {
    let code = problem_code.unwrap_or(0);
    if state == "disabled" {
        format!("SideLantern 虚拟显示驱动已被系统禁用（代码 {code}），请点击重启驱动恢复。")
    } else {
        format!("SideLantern 虚拟显示驱动异常（代码 {code}），请点击重启驱动恢复。")
    }
}

/// Merges a running host engine's `/api/virtual-display` response with `ProbeVirtualDisplay`
/// output so an installed `SideLanternVDD` stays accurately reported as available even when idle
/// or when running an older engine that does not expose `driver`/`driverPresent`, and never lies
/// when Windows has disabled or faulted the driver devnode.
pub fn merge_windows_managed_with_probe(managed: &Value, probe: Option<&ProbeResult>) -> Value {
    let Some(probe) = probe else {
        return managed.clone();
    };
    if probe.is_unhealthy_driver() {
        let state = probe.state.as_deref().unwrap_or("problem");
        let code = probe.problem_code.unwrap_or(if state == "disabled" { 22 } else { 0 });
        let mut merged = managed.clone();
        if let Some(map) = merged.as_object_mut() {
            map.insert("driver".to_owned(), Value::String("sidelantern-vdd".to_owned()));
            map.insert("driverPresent".to_owned(), Value::Bool(true));
            map.insert("installed".to_owned(), Value::Bool(true));
            map.insert("detected".to_owned(), Value::Bool(true));
            map.insert("available".to_owned(), Value::Bool(false));
            map.insert("enabled".to_owned(), Value::Bool(false));
            map.insert("controllable".to_owned(), Value::Bool(false));
            map.insert("driverState".to_owned(), Value::String(state.to_owned()));
            map.insert("driverProblemCode".to_owned(), Value::Number(code.into()));
            map.insert("outputs".to_owned(), json!([]));
            map.insert(
                "reason".to_owned(),
                Value::String(format_unhealthy_vdd_reason(state, Some(code))),
            );
        }
        return merged;
    }
    let probe_is_sidelantern = probe.detected
        && probe
            .driver
            .as_deref()
            .is_some_and(is_sidelantern_vdd_driver);
    if !probe_is_sidelantern {
        return managed.clone();
    }
    let managed_driver = managed
        .get("driver")
        .and_then(Value::as_str)
        .map(str::trim)
        .unwrap_or("");
    let managed_has_other_driver =
        !managed_driver.is_empty() && !is_sidelantern_vdd_driver(managed_driver);
    let managed_available = managed
        .get("available")
        .and_then(Value::as_bool)
        .unwrap_or(false);
    if managed_has_other_driver && managed_available {
        return managed.clone();
    }

    let mut merged = managed.clone();
    if let Some(map) = merged.as_object_mut() {
        map.insert("driver".to_owned(), Value::String("sidelantern-vdd".to_owned()));
        map.insert("driverPresent".to_owned(), Value::Bool(true));
        map.insert("installed".to_owned(), Value::Bool(true));
        map.insert("detected".to_owned(), Value::Bool(true));
        map.insert("available".to_owned(), Value::Bool(true));
    }
    merged
}

/// Formats macOS virtual display status from the engine's `/api/virtual-display` response.
pub fn format_mac_status(managed: Option<&Value>) -> Value {
    let Some(managed) = managed else {
        return json!({
            "available": false,
            "controllable": false,
            "detected": false,
            "enabled": false,
            "modes": [],
            "outputs": [],
            "reason": "启动服务后可管理 macOS 虚拟显示器。"
        });
    };
    if managed.get("available").and_then(Value::as_bool) != Some(true) {
        return json!({
            "available": false,
            "controllable": false,
            "detected": false,
            "enabled": false,
            "modes": [],
            "outputs": [],
            "reason": "当前系统环境不支持 macOS 虚拟显示器。"
        });
    }
    let modes = parse_modes_value(managed.get("modes"));
    let mode = parse_single_mode(managed.get("mode"));
    let enabled = managed.get("enabled").and_then(Value::as_bool).unwrap_or(false);
    let output_id = managed
        .get("outputId")
        .and_then(Value::as_str)
        .unwrap_or("");
    let display_name = managed
        .get("displayName")
        .and_then(Value::as_str)
        .unwrap_or("");

    let mut out = json!({
        "available": true,
        "controllable": managed.get("controllable").and_then(Value::as_bool).unwrap_or(false),
        "detected": true,
        "enabled": enabled,
        "modes": modes,
        "outputs": if enabled {
            let mut entry = json!({ "displayName": display_name, "modes": modes });
            if let Some(m) = mode {
                entry.as_object_mut().unwrap().insert("mode".to_owned(), serde_json::to_value(m).unwrap());
            }
            if !output_id.is_empty() {
                entry.as_object_mut().unwrap().insert("outputId".to_owned(), Value::String(output_id.to_owned()));
            }
            json!([entry])
        } else {
            json!([])
        },
        "reason": if enabled {
            "SideLantern 虚拟副屏已启用，可在串流设置或支持无线副屏的客户端中选择。"
        } else {
            "macOS 虚拟显示器已就绪，可在此手动启用，或由支持无线副屏的客户端按需自动启用。"
        }
    });
    if enabled && !output_id.is_empty() {
        out.as_object_mut()
            .unwrap()
            .insert("outputId".to_owned(), Value::String(output_id.to_owned()));
    }
    if let Some(sync) = managed.get("syncResolution").and_then(Value::as_bool) {
        out.as_object_mut()
            .unwrap()
            .insert("syncResolution".to_owned(), Value::Bool(sync));
    }
    out
}

/// Formats Windows virtual display status from the engine's `/api/virtual-display` response.
pub fn format_windows_managed_status(managed: &Value) -> Value {
    let raw_driver = managed
        .get("driver")
        .and_then(Value::as_str)
        .map(str::trim)
        .unwrap_or("");
    let is_sidelantern = is_sidelantern_vdd_driver(raw_driver);
    let driver_present = managed
        .get("driverPresent")
        .and_then(Value::as_bool)
        .or_else(|| managed.get("installed").and_then(Value::as_bool))
        .or_else(|| managed.get("detected").and_then(Value::as_bool))
        .unwrap_or(false);
    let raw_available = managed
        .get("available")
        .and_then(Value::as_bool)
        .unwrap_or(false);
    let raw_driver_state = managed
        .get("driverState")
        .and_then(Value::as_str)
        .map(str::trim)
        .unwrap_or("");
    let raw_problem_code = managed
        .get("driverProblemCode")
        .and_then(Value::as_u64)
        .map(|v| v as u32);
    if is_sidelantern && matches!(raw_driver_state, "disabled" | "problem") {
        let code = raw_problem_code.unwrap_or(if raw_driver_state == "disabled" { 22 } else { 0 });
        return json!({
            "available": false,
            "controllable": false,
            "detected": true,
            "installed": true,
            "driverPresent": true,
            "driver": "sidelantern-vdd",
            "driverState": raw_driver_state,
            "driverProblemCode": code,
            "enabled": false,
            "modes": [],
            "outputs": [],
            "reason": format_unhealthy_vdd_reason(raw_driver_state, Some(code)),
        });
    }
    // SideLanternVDD creates monitors on demand, so an installed driver is available even when idle.
    let available = raw_available || (is_sidelantern && driver_present);
    if !available {
        let detected = managed.get("detected").and_then(Value::as_bool).unwrap_or(false);
        let mut out = json!({
            "available": false,
            "controllable": false,
            "detected": detected,
            "enabled": false,
            "modes": [],
            "outputs": [],
            "reason": if detected {
                "驱动已安装。支持无线副屏的客户端连接时会尝试自动启用虚拟屏。如果驱动尚未提供虚拟屏，请在驱动控制面板中启用一个。"
            } else {
                "未检测到 MttVDD 虚拟显示驱动。"
            }
        });
        if !raw_driver.is_empty() {
            out.as_object_mut()
                .unwrap()
                .insert("driver".to_owned(), Value::String(raw_driver.to_owned()));
        }
        return out;
    }

    let modes = parse_modes_value(managed.get("modes"));
    let mode = parse_single_mode(managed.get("mode"));
    let enabled = managed.get("enabled").and_then(Value::as_bool).unwrap_or(false);
    let controllable = managed.get("controllable").and_then(Value::as_bool).unwrap_or(false);
    let state = managed.get("state").and_then(Value::as_str).unwrap_or("");
    let display_name = managed.get("displayName").and_then(Value::as_str).unwrap_or("");
    let raw_output_id = managed.get("outputId").and_then(Value::as_str).unwrap_or("");
    let output_id = if is_device_uuid_braced(raw_output_id) {
        raw_output_id.to_ascii_lowercase()
    } else {
        String::new()
    };
    let identified = enabled && state != "multiple_targets" && (!display_name.is_empty() || !output_id.is_empty() || mode.is_some());

    let mut out = json!({
        "available": true,
        "controllable": controllable,
        "detected": true,
        "enabled": enabled,
        "modes": modes,
        "outputs": if identified {
            let mut entry = json!({
                "windowsName": display_name,
                "displayName": display_name,
                "modes": modes,
            });
            if let Some(m) = mode {
                entry.as_object_mut().unwrap().insert("mode".to_owned(), serde_json::to_value(m).unwrap());
            }
            if !output_id.is_empty() {
                entry.as_object_mut().unwrap().insert("outputId".to_owned(), Value::String(output_id.clone()));
            }
            json!([entry])
        } else {
            json!([])
        },
        "reason": windows_managed_reason(state, enabled, controllable, is_sidelantern),
    });
    if is_sidelantern {
        let map = out.as_object_mut().unwrap();
        map.insert("installed".to_owned(), Value::Bool(true));
        map.insert("driverPresent".to_owned(), Value::Bool(true));
        map.insert("driver".to_owned(), Value::String("sidelantern-vdd".to_owned()));
    } else if !raw_driver.is_empty() {
        out.as_object_mut()
            .unwrap()
            .insert("driver".to_owned(), Value::String(raw_driver.to_owned()));
    }
    if identified && !output_id.is_empty() {
        out.as_object_mut()
            .unwrap()
            .insert("outputId".to_owned(), Value::String(output_id));
    }
    if let Some(sync) = managed.get("syncResolution").and_then(Value::as_bool) {
        out.as_object_mut()
            .unwrap()
            .insert("syncResolution".to_owned(), Value::Bool(sync));
    }
    out
}

/// Default hard timeout for executing `ProbeVirtualDisplay.exe`.
pub const WINDOWS_PROBE_TIMEOUT: std::time::Duration = std::time::Duration::from_secs(5);

/// Runs `cmd` with piped stdout/stderr, killing the child and returning a timeout error after `timeout`.
pub fn run_command_with_timeout(
    cmd: &mut std::process::Command,
    timeout: std::time::Duration,
    label: &str,
) -> Result<std::process::Output, String> {
    use std::io::Read;
    use std::process::Stdio;

    cmd.stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    let mut child = cmd
        .spawn()
        .map_err(|e| format!("Failed to run {label}: {e}"))?;

    let stdout_reader = child.stdout.take().map(|mut pipe| {
        std::thread::spawn(move || {
            let mut buf = Vec::new();
            let _ = pipe.read_to_end(&mut buf);
            buf
        })
    });
    let stderr_reader = child.stderr.take().map(|mut pipe| {
        std::thread::spawn(move || {
            let mut buf = Vec::new();
            let _ = pipe.read_to_end(&mut buf);
            buf
        })
    });

    let deadline = std::time::Instant::now() + timeout;
    let status = loop {
        match child.try_wait() {
            Ok(Some(st)) => break st,
            Ok(None) => {
                let remaining = deadline.saturating_duration_since(std::time::Instant::now());
                if remaining.is_zero() {
                    let _ = child.kill();
                    let _ = child.wait();
                    return Err(format!("{label} timed out after {}ms.", timeout.as_millis()));
                }
                std::thread::sleep(std::time::Duration::from_millis(25).min(remaining));
            }
            Err(e) => {
                let _ = child.kill();
                let _ = child.wait();
                return Err(format!("Failed while waiting for {label}: {e}"));
            }
        }
    };

    let stdout = stdout_reader
        .and_then(|h| h.join().ok())
        .unwrap_or_default();
    let stderr = stderr_reader
        .and_then(|h| h.join().ok())
        .unwrap_or_default();
    Ok(std::process::Output {
        status,
        stdout,
        stderr,
    })
}

/// Executes `ProbeVirtualDisplay.exe` on Windows when present, bounded by [`WINDOWS_PROBE_TIMEOUT`].
#[cfg(target_os = "windows")]
pub fn run_windows_probe(probe_exe: &std::path::Path) -> Result<ProbeResult, String> {
    let mut cmd = std::process::Command::new(probe_exe);
    crate::platform_windows::hide_std_window(&mut cmd);
    let output = run_command_with_timeout(&mut cmd, WINDOWS_PROBE_TIMEOUT, "ProbeVirtualDisplay")?;
    if !output.status.success() {
        return Err("Windows display probe exited with an error.".to_owned());
    }
    parse_windows_probe_output(&String::from_utf8_lossy(&output.stdout))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_probe_output_and_deduplicates_modes() {
        let stdout = "present\t1\ndriver\tsidelantern-vdd\ndisplay\t\\\\.\\DISPLAY3\ncurrent\t\\\\.\\DISPLAY3\t1920\t1080\t60\nmode\t\\\\.\\DISPLAY3\t2560\t1440\t120\nmode\t\\\\.\\DISPLAY3\t1920\t1080\t60\nmode\t\\\\.\\DISPLAY3\t1920\t1080\t60\n";
        let parsed = parse_windows_probe_output(stdout).unwrap();
        assert!(parsed.detected);
        assert_eq!(parsed.driver.as_deref(), Some("sidelantern-vdd"));
        assert_eq!(parsed.outputs.len(), 1);
        let deduped = supported_modes(&parsed.outputs[0].modes);
        assert_eq!(deduped.len(), 2);
        assert_eq!(deduped[0].width, 1920);
        assert_eq!(deduped[1].width, 2560);

        let legacy_stdout = "present\t1\ndisplay\t\\\\.\\DISPLAY2\n";
        let legacy = parse_windows_probe_output(legacy_stdout).unwrap();
        assert!(legacy.detected);
        assert_eq!(legacy.driver, None);
        assert_eq!(legacy.outputs.len(), 1);

        let absent_stdout = "present\t0\ndriver\tnone\n";
        let absent = parse_windows_probe_output(absent_stdout).unwrap();
        assert!(!absent.detected);
        assert_eq!(absent.driver.as_deref(), Some("none"));
        assert!(!absent.is_unhealthy_driver());

        let disabled_stdout =
            "present\t0\ndriver\tsidelantern-vdd\ninstalled\t1\nstate\tdisabled\nproblem\t22\n";
        let disabled = parse_windows_probe_output(disabled_stdout).unwrap();
        assert!(!disabled.detected);
        assert!(disabled.installed);
        assert_eq!(disabled.driver.as_deref(), Some("sidelantern-vdd"));
        assert_eq!(disabled.state.as_deref(), Some("disabled"));
        assert_eq!(disabled.problem_code, Some(22));
        assert!(disabled.is_unhealthy_driver());

        let problem_stdout =
            "present\t0\ndriver\tsidelantern-vdd\ninstalled\t1\nstate\tproblem\nproblem\t43\n";
        let problem = parse_windows_probe_output(problem_stdout).unwrap();
        assert!(problem.is_unhealthy_driver());
        assert_eq!(problem.problem_code, Some(43));

        assert!(parse_windows_probe_output("invalid").is_err());
    }

    #[test]
    fn formats_mac_and_windows_managed_statuses() {
        let stopped = format_mac_status(None);
        assert_eq!(stopped["available"], false);

        let mac_on = format_mac_status(Some(&json!({
            "available": true,
            "controllable": true,
            "enabled": true,
            "outputId": "macos-virtual-sidelantern",
            "displayName": "SideLantern Virtual",
            "modes": [{ "width": 1920, "height": 1080, "refreshRate": 60 }]
        })));
        assert_eq!(mac_on["enabled"], true);
        assert_eq!(mac_on["outputId"], "macos-virtual-sidelantern");

        let win_on = format_windows_managed_status(&json!({
            "available": true,
            "controllable": true,
            "enabled": true,
            "state": "ready",
            "outputId": "{11111111-2222-3333-4444-555555555555}",
            "displayName": "\\\\.\\DISPLAY5"
        }));
        assert_eq!(win_on["available"], true);
        assert_eq!(win_on["outputId"], "{11111111-2222-3333-4444-555555555555}");

        let slvdd_idle = format_windows_managed_status(&json!({
            "driver": "sidelantern-vdd",
            "driverPresent": true,
            "available": false,
            "controllable": true,
            "enabled": false,
            "state": "ready"
        }));
        assert_eq!(slvdd_idle["available"], true);
        assert_eq!(slvdd_idle["installed"], true);
        assert_eq!(slvdd_idle["driverPresent"], true);
        assert_eq!(slvdd_idle["driver"], "sidelantern-vdd");
        assert_eq!(slvdd_idle["enabled"], false);
        assert_eq!(
            slvdd_idle["reason"],
            "Windows 虚拟显示器已就绪，可在此手动启用，或由支持无线副屏的客户端按需自动启用。"
        );

        let slvdd_uncontrolled = format_windows_managed_status(&json!({
            "driver": "sidelantern-vdd",
            "driverPresent": true,
            "available": false,
            "controllable": false,
            "enabled": false,
            "state": "unavailable"
        }));
        assert_eq!(slvdd_uncontrolled["available"], true);
        assert_eq!(slvdd_uncontrolled["reason"], "SideLantern 虚拟显示驱动已就绪，支持无线副屏的客户端连接时会按需自动创建虚拟屏。");

        let probe_slvdd = ProbeResult {
            detected: true,
            driver: Some("sidelantern-vdd".to_owned()),
            installed: true,
            state: Some("ready".to_owned()),
            problem_code: Some(0),
            outputs: vec![],
        };
        let merged = merge_windows_managed_with_probe(
            &json!({
                "available": false,
                "controllable": false,
                "detected": false,
                "enabled": false,
                "state": "unavailable",
                "modes": []
            }),
            Some(&probe_slvdd),
        );
        assert_eq!(merged["available"], true);
        assert_eq!(merged["installed"], true);
        assert_eq!(merged["driverPresent"], true);
        assert_eq!(merged["driver"], "sidelantern-vdd");
        assert_eq!(merged["detected"], true);

        // Does not override a live different managed driver.
        let other_live = json!({
            "available": true,
            "driver": "mttvdd",
            "enabled": true
        });
        assert_eq!(
            merge_windows_managed_with_probe(&other_live, Some(&probe_slvdd)),
            other_live
        );

        // Disabled or problem SideLanternVDD never reports available=true.
        let probe_disabled = ProbeResult {
            detected: false,
            driver: Some("sidelantern-vdd".to_owned()),
            installed: true,
            state: Some("disabled".to_owned()),
            problem_code: Some(22),
            outputs: vec![],
        };
        let merged_disabled = merge_windows_managed_with_probe(
            &json!({
                "available": false,
                "controllable": false,
                "detected": false,
                "enabled": false,
                "modes": []
            }),
            Some(&probe_disabled),
        );
        assert_eq!(merged_disabled["available"], false);
        assert_eq!(merged_disabled["installed"], true);
        assert_eq!(merged_disabled["driverState"], "disabled");
        assert_eq!(merged_disabled["driverProblemCode"], 22);
        let formatted_disabled = format_windows_managed_status(&merged_disabled);
        assert_eq!(formatted_disabled["available"], false);
        assert_eq!(formatted_disabled["driverState"], "disabled");
        assert_eq!(formatted_disabled["driverProblemCode"], 22);

        let probe_problem = ProbeResult {
            detected: false,
            driver: Some("sidelantern-vdd".to_owned()),
            installed: true,
            state: Some("problem".to_owned()),
            problem_code: Some(43),
            outputs: vec![],
        };
        let merged_problem = merge_windows_managed_with_probe(
            &json!({ "available": true, "enabled": true }),
            Some(&probe_problem),
        );
        assert_eq!(merged_problem["available"], false);
        assert_eq!(merged_problem["enabled"], false);
        assert_eq!(merged_problem["driverState"], "problem");
        assert_eq!(merged_problem["driverProblemCode"], 43);
    }

    #[test]
    fn run_command_with_timeout_captures_output_and_kills_hung_child() {
        #[cfg(not(target_os = "windows"))]
        let (mut fast, mut slow) = {
            let mut f = std::process::Command::new("sh");
            f.args(["-c", "printf 'present\\t0\\n'"]);
            let mut s = std::process::Command::new("sh");
            s.args(["-c", "sleep 10"]);
            (f, s)
        };
        #[cfg(target_os = "windows")]
        let (mut fast, mut slow) = {
            let mut f = std::process::Command::new("cmd");
            f.args(["/C", "echo present\t0"]);
            let mut s = std::process::Command::new("cmd");
            s.args(["/C", "ping -n 10 127.0.0.1 >nul"]);
            (f, s)
        };

        let ok = run_command_with_timeout(
            &mut fast,
            std::time::Duration::from_secs(2),
            "fast-probe",
        )
        .unwrap();
        assert!(ok.status.success());
        assert!(String::from_utf8_lossy(&ok.stdout).contains("present"));

        let started = std::time::Instant::now();
        let err = run_command_with_timeout(
            &mut slow,
            std::time::Duration::from_millis(150),
            "ProbeVirtualDisplay",
        )
        .unwrap_err();
        assert!(err.contains("timed out"), "unexpected error: {err}");
        assert!(started.elapsed() < std::time::Duration::from_secs(2));
    }
}
