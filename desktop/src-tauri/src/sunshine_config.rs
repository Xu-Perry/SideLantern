//! Atomic `sunshine.conf` directive editing and Host remote-only mode orchestration.
//!
//! Mirrors `desktop/lib/sunshine-config.cjs`.

use crate::preferences::write_file_atomic;
use std::fs;
use std::future::Future;
use std::path::Path;

/// Loopback bind address enforced when Host remote-only mode is active.
pub const LOOPBACK_BIND_ADDRESS: &str = "127.0.0.1";

/// Parsed `key = value` directive from `sunshine.conf`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SunshineDirective {
    pub key: String,
    pub value: String,
}

/// Strips an inline `# ...` comment and trims surrounding whitespace.
pub fn strip_inline_comment(raw_value: &str) -> String {
    let without_comment = match raw_value.find('#') {
        Some(idx) => &raw_value[..idx],
        None => raw_value,
    };
    without_comment.trim().to_owned()
}

/// Parses a single `key = value` line from `sunshine.conf`.
pub fn parse_sunshine_directive(line: &str) -> Option<SunshineDirective> {
    let trimmed = line.trim_start_matches([' ', '\t']);
    let eq = trimmed.find('=')?;
    let key = trimmed[..eq].trim_end_matches([' ', '\t']);
    if key.is_empty()
        || !key
            .chars()
            .all(|c| c.is_ascii_alphanumeric() || c == '_')
    {
        return None;
    }
    Some(SunshineDirective {
        key: key.to_owned(),
        value: strip_inline_comment(&trimmed[eq + 1..]),
    })
}

/// Result returned by [`sync_remote_only_config`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SyncRemoteOnlyResult {
    pub changed: bool,
    pub previous_bind_address: String,
}

/// Syncs `bind_address` and `lan_discovery` in `sunshine.conf` for Host remote-only mode.
///
/// Preserves comments, unrelated directives, line endings, and trailing newline style.
pub fn sync_remote_only_config(
    config_path: &Path,
    enabled: bool,
    restore_bind_address: &str,
) -> Result<SyncRemoteOnlyResult, String> {
    let (exists, current) = match fs::read_to_string(config_path) {
        Ok(content) => (true, content),
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => (false, String::new()),
        Err(err) => {
            return Err(format!(
                "Failed to read {}: {err}",
                config_path.display()
            ));
        }
    };

    if !exists && !enabled {
        return Ok(SyncRemoteOnlyResult {
            changed: false,
            previous_bind_address: String::new(),
        });
    }

    let line_ending = if current.contains("\r\n") { "\r\n" } else { "\n" };
    let has_trailing_newline = current.ends_with('\n');
    let mut raw_lines: Vec<&str> = if exists && !current.is_empty() {
        current
            .split('\n')
            .map(|l| l.trim_end_matches('\r'))
            .collect()
    } else {
        Vec::new()
    };
    if has_trailing_newline {
        raw_lines.pop();
    }

    let mut previous_bind_address = String::new();
    let mut wrote_bind = false;
    let mut wrote_lan_discovery = false;
    let mut next_lines: Vec<String> = Vec::with_capacity(raw_lines.len() + 2);

    for line in raw_lines {
        let Some(parsed) = parse_sunshine_directive(line) else {
            next_lines.push(line.to_owned());
            continue;
        };

        if parsed.key == "bind_address" {
            if enabled {
                if previous_bind_address.is_empty()
                    && !parsed.value.is_empty()
                    && parsed.value != LOOPBACK_BIND_ADDRESS
                {
                    previous_bind_address = parsed.value;
                }
                if !wrote_bind {
                    next_lines.push(format!("bind_address = {LOOPBACK_BIND_ADDRESS}"));
                    wrote_bind = true;
                }
                continue;
            }
            if parsed.value == LOOPBACK_BIND_ADDRESS {
                if !restore_bind_address.is_empty() && !wrote_bind {
                    next_lines.push(format!("bind_address = {restore_bind_address}"));
                    wrote_bind = true;
                }
                continue;
            }
            next_lines.push(line.to_owned());
            continue;
        }

        if parsed.key == "lan_discovery" {
            if enabled {
                if !wrote_lan_discovery {
                    next_lines.push("lan_discovery = disabled".to_owned());
                    wrote_lan_discovery = true;
                }
                continue;
            }
            let lower = parsed.value.to_lowercase();
            if lower == "disabled" || lower == "false" || parsed.value == "0" {
                if !wrote_lan_discovery {
                    next_lines.push("lan_discovery = enabled".to_owned());
                    wrote_lan_discovery = true;
                }
                continue;
            }
            next_lines.push(line.to_owned());
            continue;
        }

        next_lines.push(line.to_owned());
    }

    if enabled {
        if !wrote_bind {
            next_lines.push(format!("bind_address = {LOOPBACK_BIND_ADDRESS}"));
        }
        if !wrote_lan_discovery {
            next_lines.push("lan_discovery = disabled".to_owned());
        }
    }

    let should_end_with_newline = has_trailing_newline || !next_lines.is_empty();
    let updated = if next_lines.is_empty() {
        String::new()
    } else {
        let mut out = next_lines.join(line_ending);
        if should_end_with_newline {
            out.push_str(line_ending);
        }
        out
    };

    if exists && updated == current {
        return Ok(SyncRemoteOnlyResult {
            changed: false,
            previous_bind_address,
        });
    }

    write_file_atomic(config_path, updated.as_bytes())?;
    Ok(SyncRemoteOnlyResult {
        changed: true,
        previous_bind_address,
    })
}

/// Removes legacy `sunshine_name = SideLantern` default hostname line atomically.
pub fn migrate_default_hostname(config_path: &Path) -> Result<bool, String> {
    let current = match fs::read_to_string(config_path) {
        Ok(content) => content,
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => return Ok(false),
        Err(err) => return Err(format!("Failed to read {}: {err}", config_path.display())),
    };
    let mut kept = Vec::new();
    let mut changed = false;
    let has_trailing = current.ends_with('\n');
    let line_ending = if current.contains("\r\n") { "\r\n" } else { "\n" };
    let mut lines: Vec<&str> = current.split('\n').map(|l| l.trim_end_matches('\r')).collect();
    if has_trailing {
        lines.pop();
    }
    for line in lines {
        if line == "sunshine_name = SideLantern" {
            changed = true;
            continue;
        }
        kept.push(line);
    }
    if !changed {
        return Ok(false);
    }
    let mut updated = kept.join(line_ending);
    if !kept.is_empty() && has_trailing {
        updated.push_str(line_ending);
    }
    write_file_atomic(config_path, updated.as_bytes())?;
    Ok(true)
}

/// Atomically updates (or appends) the `port = <port>` directive in `sunshine.conf`.
pub fn sync_profile_port(config_path: &Path, port: u16) -> Result<bool, String> {
    if !(1029..=65514).contains(&port) {
        return Err("主机端口必须是 1029 到 65514 之间的整数。".to_owned());
    }
    let current = match fs::read_to_string(config_path) {
        Ok(content) => content,
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => return Ok(false),
        Err(err) => return Err(format!("Failed to read {}: {err}", config_path.display())),
    };
    let line_ending = if current.contains("\r\n") { "\r\n" } else { "\n" };
    let has_trailing = current.ends_with('\n');
    let mut raw_lines: Vec<&str> = current.split('\n').map(|l| l.trim_end_matches('\r')).collect();
    if has_trailing {
        raw_lines.pop();
    }
    let mut replaced_first = false;
    let mut next_lines: Vec<String> = Vec::with_capacity(raw_lines.len() + 1);
    for line in raw_lines {
        if let Some(d) = parse_sunshine_directive(line) {
            if d.key == "port" {
                if !replaced_first {
                    next_lines.push(format!("port = {port}"));
                    replaced_first = true;
                }
                continue;
            }
        }
        next_lines.push(line.to_owned());
    }
    if !replaced_first {
        next_lines.push(format!("port = {port}"));
    }
    let mut updated = next_lines.join(line_ending);
    if has_trailing || !replaced_first {
        updated.push_str(line_ending);
    }
    if updated == current {
        return Ok(false);
    }
    write_file_atomic(config_path, updated.as_bytes())?;
    Ok(true)
}

/// Atomically updates (or appends) the `gamepad_driver = <driver>` directive in `sunshine.conf`.
///
/// Preserves comments, unrelated directives, line endings, and trailing newline style.
pub fn sync_gamepad_driver(config_path: &Path, driver: &str) -> Result<bool, String> {
    let normalized = crate::virtual_hid::parse_gamepad_driver(driver)?;
    let (exists, current) = match fs::read_to_string(config_path) {
        Ok(content) => (true, content),
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => (false, String::new()),
        Err(err) => return Err(format!("Failed to read {}: {err}", config_path.display())),
    };
    let line_ending = if current.contains("\r\n") { "\r\n" } else { "\n" };
    let has_trailing = current.ends_with('\n');
    let mut raw_lines: Vec<&str> = if exists && !current.is_empty() {
        current
            .split('\n')
            .map(|l| l.trim_end_matches('\r'))
            .collect()
    } else {
        Vec::new()
    };
    if has_trailing {
        raw_lines.pop();
    }
    let mut replaced_first = false;
    let mut next_lines: Vec<String> = Vec::with_capacity(raw_lines.len() + 1);
    for line in raw_lines {
        if let Some(d) = parse_sunshine_directive(line) {
            if d.key == "gamepad_driver" {
                if !replaced_first {
                    next_lines.push(format!("gamepad_driver = {normalized}"));
                    replaced_first = true;
                }
                continue;
            }
        }
        next_lines.push(line.to_owned());
    }
    if !replaced_first {
        next_lines.push(format!("gamepad_driver = {normalized}"));
    }
    let mut updated = next_lines.join(line_ending);
    if has_trailing || !replaced_first {
        updated.push_str(line_ending);
    }
    if exists && updated == current {
        return Ok(false);
    }
    write_file_atomic(config_path, updated.as_bytes())?;
    Ok(true)
}

/// Atomically updates (or appends) the `gamepad = <mode>` directive in `sunshine.conf`.
///
/// Preserves comments, unrelated directives, line endings, and trailing newline style.
pub fn sync_gamepad_mode(config_path: &Path, mode: &str) -> Result<bool, String> {
    let normalized = crate::virtual_hid::parse_gamepad_mode(mode)?;
    let (exists, current) = match fs::read_to_string(config_path) {
        Ok(content) => (true, content),
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => (false, String::new()),
        Err(err) => return Err(format!("Failed to read {}: {err}", config_path.display())),
    };
    let line_ending = if current.contains("\r\n") { "\r\n" } else { "\n" };
    let has_trailing = current.ends_with('\n');
    let mut raw_lines: Vec<&str> = if exists && !current.is_empty() {
        current
            .split('\n')
            .map(|l| l.trim_end_matches('\r'))
            .collect()
    } else {
        Vec::new()
    };
    if has_trailing {
        raw_lines.pop();
    }
    let mut replaced_first = false;
    let mut next_lines: Vec<String> = Vec::with_capacity(raw_lines.len() + 1);
    for line in raw_lines {
        if let Some(d) = parse_sunshine_directive(line) {
            if d.key == "gamepad" {
                if !replaced_first {
                    next_lines.push(format!("gamepad = {normalized}"));
                    replaced_first = true;
                }
                continue;
            }
        }
        next_lines.push(line.to_owned());
    }
    if !replaced_first {
        next_lines.push(format!("gamepad = {normalized}"));
    }
    let mut updated = next_lines.join(line_ending);
    if has_trailing || !replaced_first {
        updated.push_str(line_ending);
    }
    if exists && updated == current {
        return Ok(false);
    }
    write_file_atomic(config_path, updated.as_bytes())?;
    Ok(true)
}

/// Dependencies required to atomically apply a Host remote-only mode toggle.
pub trait RemoteOnlyHooks {
    fn host_phase(&self) -> String;
    fn is_player_active(&self) -> bool;
    fn will_restart_easytier(&self, enabled: bool) -> bool;
    fn refresh_active_session_count(&self) -> impl Future<Output = Result<usize, String>> + Send;
    fn sync_config_mode(
        &self,
        enabled: bool,
        restore_bind_address: &str,
    ) -> impl Future<Output = Result<SyncRemoteOnlyResult, String>> + Send;
    /// Records the effective target `(enabled, restore_bind_address)` during an in-flight
    /// restart or rollback so launch-time config sync does not revert to stale preferences.
    fn set_pending_mode(&self, _enabled: bool, _restore_bind_address: &str) {}
    /// Clears any in-flight pending mode override recorded by [`Self::set_pending_mode`].
    fn clear_pending_mode(&self) {}
    fn stop_host(&self) -> impl Future<Output = Result<(), String>> + Send;
    fn start_host(&self) -> impl Future<Output = Result<(), String>> + Send;
    fn update_easytier_disable_upnp(
        &self,
        enabled: bool,
    ) -> impl Future<Output = Result<(), String>> + Send;
    fn sync_remote_access(&self) -> impl Future<Output = Result<(), String>> + Send;
    fn refresh_display(&self, force: bool) -> impl Future<Output = Result<(), String>> + Send;
    fn persist_mode(
        &self,
        enabled: bool,
        previous_bind_address: &str,
    ) -> impl Future<Output = Result<(), String>> + Send;
    fn translate(&self, key: &str) -> String;
}

/// Outcome of [`apply_remote_only_mode_change`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RemoteOnlyChangeResult {
    pub enabled: bool,
    pub restarted: bool,
    pub previous_bind_address: String,
}

/// Validates, syncs `sunshine.conf`, restarts the host engine, updates EasyTier UPnP,
/// and commits preferences atomically with full rollback on error.
pub async fn apply_remote_only_mode_change<H: RemoteOnlyHooks>(
    hooks: &H,
    enabled: bool,
    current_enabled: bool,
    saved_bind_address: &str,
) -> Result<RemoteOnlyChangeResult, String> {
    let normalized_saved = saved_bind_address.trim();
    let phase = hooks.host_phase();
    if phase == "starting" || phase == "stopping" {
        return Err(hooks.translate("remoteOnlyChangeTransition"));
    }

    let was_running = phase == "running";
    if enabled == current_enabled {
        if enabled {
            hooks.sync_config_mode(true, "").await?;
        }
        if !(hooks.is_player_active() && hooks.will_restart_easytier(enabled)) {
            let _ = hooks.update_easytier_disable_upnp(enabled).await;
        }
        return Ok(RemoteOnlyChangeResult {
            enabled,
            restarted: false,
            previous_bind_address: normalized_saved.to_owned(),
        });
    }

    if hooks.is_player_active() && hooks.will_restart_easytier(enabled) {
        return Err(hooks.translate("remoteOnlyClientStreamBusy"));
    }

    if was_running {
        match hooks.refresh_active_session_count().await {
            Ok(0) => {}
            Ok(_) => return Err(hooks.translate("remoteOnlyChangeBusy")),
            Err(_) => return Err(hooks.translate("remoteOnlyChangeCheck")),
        }
    }

    let mut sync_result: Option<SyncRemoteOnlyResult> = None;
    let mut config_synced = false;
    let mut host_stopped = false;
    let mut host_restarted = false;
    let mut easytier_updated = false;

    let attempt = async {
        let restore = if enabled { "" } else { normalized_saved };
        let res = hooks.sync_config_mode(enabled, restore).await?;
        config_synced = true;
        hooks.set_pending_mode(enabled, restore);
        let prev_to_persist = if enabled {
            if !res.previous_bind_address.is_empty() {
                res.previous_bind_address.clone()
            } else {
                normalized_saved.to_owned()
            }
        } else {
            String::new()
        };
        sync_result = Some(res);

        if was_running {
            hooks.stop_host().await?;
            host_stopped = true;
            hooks.start_host().await?;
            host_stopped = false;
            host_restarted = true;
            hooks.sync_remote_access().await?;
            hooks.refresh_display(true).await?;
        }

        hooks.update_easytier_disable_upnp(enabled).await?;
        easytier_updated = true;
        hooks.persist_mode(enabled, &prev_to_persist).await?;

        Ok(RemoteOnlyChangeResult {
            enabled,
            restarted: host_restarted,
            previous_bind_address: prev_to_persist,
        })
    }
    .await;

    if let Err(err) = attempt {
        let rollback_restore = if enabled {
            sync_result
                .as_ref()
                .map(|r| r.previous_bind_address.as_str())
                .filter(|s| !s.is_empty())
                .unwrap_or(normalized_saved)
        } else {
            ""
        };
        if config_synced {
            hooks.set_pending_mode(current_enabled, rollback_restore);
            let _ = hooks.sync_config_mode(current_enabled, rollback_restore).await;
        }
        if easytier_updated {
            let _ = hooks.update_easytier_disable_upnp(current_enabled).await;
        }
        if was_running && (host_stopped || host_restarted) {
            if host_restarted {
                let _ = hooks.stop_host().await;
            }
            if hooks.start_host().await.is_ok() {
                let _ = hooks.sync_remote_access().await;
                let _ = hooks.refresh_display(true).await;
            }
        }
        hooks.clear_pending_mode();
        return Err(err);
    }

    hooks.clear_pending_mode();
    attempt
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::Mutex;
    use std::time::{SystemTime, UNIX_EPOCH};

    fn temp_conf(label: &str, content: &str) -> std::path::PathBuf {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let path = std::env::temp_dir().join(format!("sl-conf-{label}-{nanos}.conf"));
        fs::write(&path, content).unwrap();
        path
    }

    #[test]
    fn syncs_remote_only_preserving_comments_and_custom_bind() {
        let path = temp_conf(
            "ro",
            "# header\r\nport = 47989\r\nbind_address = 192.168.1.9 # custom\r\nlan_discovery = enabled\r\n",
        );
        let enabled = sync_remote_only_config(&path, true, "").unwrap();
        assert!(enabled.changed);
        assert_eq!(enabled.previous_bind_address, "192.168.1.9");
        let after_on = fs::read_to_string(&path).unwrap();
        assert!(after_on.contains("# header\r\n"));
        assert!(after_on.contains("bind_address = 127.0.0.1\r\n"));
        assert!(after_on.contains("lan_discovery = disabled\r\n"));

        let disabled = sync_remote_only_config(&path, false, &enabled.previous_bind_address).unwrap();
        assert!(disabled.changed);
        let after_off = fs::read_to_string(&path).unwrap();
        assert!(after_off.contains("bind_address = 192.168.1.9\r\n"));
        assert!(after_off.contains("lan_discovery = enabled\r\n"));

        let _ = fs::remove_file(&path);
    }

    #[test]
    fn syncs_gamepad_driver_preserving_comments_and_line_endings() {
        let path = temp_conf(
            "gamepad",
            "# header\r\nport = 47989\r\ngamepad_driver = vigembus\r\ngamepad_driver = none\r\n",
        );
        assert!(sync_gamepad_driver(&path, "sidelantern_hid").unwrap());
        let after_on = fs::read_to_string(&path).unwrap();
        assert_eq!(
            after_on,
            "# header\r\nport = 47989\r\ngamepad_driver = sidelantern_hid\r\n"
        );
        assert!(!sync_gamepad_driver(&path, "sidelantern_hid").unwrap());
        assert!(sync_gamepad_driver(&path, "vigembus").unwrap());
        let after_off = fs::read_to_string(&path).unwrap();
        assert!(after_off.contains("gamepad_driver = vigembus\r\n"));
        assert!(sync_gamepad_driver(&path, "bogus").is_err());
        let _ = fs::remove_file(&path);

        let missing = std::env::temp_dir().join(format!(
            "sl-conf-gamepad-missing-{}.conf",
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        assert!(sync_gamepad_driver(&missing, "sidelantern_hid").unwrap());
        assert_eq!(
            fs::read_to_string(&missing).unwrap(),
            "gamepad_driver = sidelantern_hid\n"
        );
        let _ = fs::remove_file(&missing);
    }

    #[test]
    fn syncs_gamepad_mode_preserving_comments_driver_and_line_endings() {
        let path = temp_conf(
            "gamepad-mode",
            "# header\r\nport = 47989\r\ngamepad_driver = sidelantern_hid\r\ngamepad = ds4\r\ngamepad = switch\r\n",
        );
        assert!(sync_gamepad_mode(&path, "xone").unwrap());
        assert_eq!(
            fs::read_to_string(&path).unwrap(),
            "# header\r\nport = 47989\r\ngamepad_driver = sidelantern_hid\r\ngamepad = xone\r\n"
        );
        assert!(!sync_gamepad_mode(&path, "XONE").unwrap());
        assert!(sync_gamepad_mode(&path, "ds5").unwrap());
        assert!(fs::read_to_string(&path).unwrap().contains("gamepad = ds5\r\n"));
        assert!(sync_gamepad_mode(&path, "switch").unwrap());
        assert!(sync_gamepad_mode(&path, "x360").unwrap());
        assert!(sync_gamepad_mode(&path, "xseries").unwrap());
        assert!(sync_gamepad_mode(&path, "auto").unwrap());
        assert!(sync_gamepad_mode(&path, "bogus").is_err());
        assert!(sync_gamepad_mode(&path, "generic").is_err());
        let _ = fs::remove_file(&path);

        let missing = std::env::temp_dir().join(format!(
            "sl-conf-gamepad-mode-missing-{}.conf",
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        assert!(sync_gamepad_mode(&missing, "ds4").unwrap());
        assert_eq!(fs::read_to_string(&missing).unwrap(), "gamepad = ds4\n");
        let _ = fs::remove_file(&missing);
    }

    #[test]
    fn migrates_default_hostname_and_syncs_port() {
        let path = temp_conf("port", "sunshine_name = SideLantern\nport = 47989\nport = 48000\n");
        assert!(migrate_default_hostname(&path).unwrap());
        assert!(sync_profile_port(&path, 50000).unwrap());
        let text = fs::read_to_string(&path).unwrap();
        assert!(!text.contains("sunshine_name = SideLantern"));
        assert_eq!(text.trim(), "port = 50000");
        assert!(sync_profile_port(&path, 100).is_err());
        let _ = fs::remove_file(&path);
    }

    struct FakeHooks {
        phase: String,
        player_active: bool,
        fail_persist: bool,
        log: Mutex<Vec<String>>,
    }

    impl RemoteOnlyHooks for FakeHooks {
        fn host_phase(&self) -> String {
            self.phase.clone()
        }
        fn is_player_active(&self) -> bool {
            self.player_active
        }
        fn will_restart_easytier(&self, _enabled: bool) -> bool {
            true
        }
        async fn refresh_active_session_count(&self) -> Result<usize, String> {
            Ok(0)
        }
        async fn sync_config_mode(
            &self,
            enabled: bool,
            restore_bind_address: &str,
        ) -> Result<SyncRemoteOnlyResult, String> {
            self.log
                .lock()
                .unwrap()
                .push(format!("sync_config:{enabled}:{restore_bind_address}"));
            Ok(SyncRemoteOnlyResult {
                changed: true,
                previous_bind_address: "10.0.0.5".to_owned(),
            })
        }
        async fn stop_host(&self) -> Result<(), String> {
            self.log.lock().unwrap().push("stop".to_owned());
            Ok(())
        }
        async fn start_host(&self) -> Result<(), String> {
            self.log.lock().unwrap().push("start".to_owned());
            Ok(())
        }
        async fn update_easytier_disable_upnp(&self, enabled: bool) -> Result<(), String> {
            self.log.lock().unwrap().push(format!("et:{enabled}"));
            Ok(())
        }
        async fn sync_remote_access(&self) -> Result<(), String> {
            Ok(())
        }
        async fn refresh_display(&self, _force: bool) -> Result<(), String> {
            Ok(())
        }
        async fn persist_mode(&self, _enabled: bool, _prev: &str) -> Result<(), String> {
            if self.fail_persist {
                Err("disk full".to_owned())
            } else {
                Ok(())
            }
        }
        fn translate(&self, key: &str) -> String {
            key.to_owned()
        }
    }

    #[tokio::test]
    async fn rolls_back_remote_only_mode_on_persist_failure() {
        let hooks = FakeHooks {
            phase: "running".to_owned(),
            player_active: false,
            fail_persist: true,
            log: Mutex::new(Vec::new()),
        };
        let err = apply_remote_only_mode_change(&hooks, true, false, "")
            .await
            .unwrap_err();
        assert_eq!(err, "disk full");
        let events = hooks.log.lock().unwrap().clone();
        assert!(events.contains(&"sync_config:false:10.0.0.5".to_owned()));
        assert!(events.contains(&"et:false".to_owned()));
        assert_eq!(events.last().map(String::as_str), Some("start"));
    }

    #[tokio::test]
    async fn blocks_remote_only_toggle_while_player_active() {
        let hooks = FakeHooks {
            phase: "stopped".to_owned(),
            player_active: true,
            fail_persist: false,
            log: Mutex::new(Vec::new()),
        };
        let err = apply_remote_only_mode_change(&hooks, true, false, "")
            .await
            .unwrap_err();
        assert_eq!(err, "remoteOnlyClientStreamBusy");
    }
}
