//! Host base-port change orchestration with overlapping-range rollback.
//!
//! Mirrors `desktop/lib/host-port.cjs`.

use crate::preferences::validate_host_port_value;
use serde_json::Value;
use std::future::Future;

/// Dependencies required to validate, persist, sync, and apply a host port change.
pub trait HostPortHooks {
    fn host_phase(&self) -> String;
    fn refresh_active_session_count(&self) -> impl Future<Output = Result<usize, String>> + Send;
    fn ensure_ports_available(&self, port: u16) -> impl Future<Output = Result<(), String>> + Send;
    fn persist_port(&self, port: u16) -> impl Future<Output = Result<(), String>> + Send;
    fn on_applied(&self, port: u16);
    fn sync_config_port(&self, port: u16) -> impl Future<Output = Result<(), String>> + Send;
    fn update_tailscale_hosting(
        &self,
        allow_remote_control: bool,
        port: u16,
    ) -> impl Future<Output = Result<(), String>> + Send;
    fn stop_host(&self) -> impl Future<Output = Result<(), String>> + Send;
    fn start_host(&self) -> impl Future<Output = Result<(), String>> + Send;
    fn sync_remote_access(&self) -> impl Future<Output = Result<(), String>> + Send;
    fn refresh_display(&self, force: bool) -> impl Future<Output = Result<(), String>> + Send;
    fn translate(&self, key: &str) -> String;
}

/// Outcome of [`apply_host_port_change`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct HostPortChangeResult {
    pub port: u16,
    pub restarted: bool,
    pub started: bool,
}

/// Suggests a non-conflicting coexistence port when the preferred port is occupied.
pub fn suggest_coexistence_port(conflict_base_port: u16) -> u16 {
    if conflict_base_port == 48989 {
        49989
    } else {
        48989
    }
}

/// Validates and applies a host port change, rolling back on overlapping-range restart failure.
pub async fn apply_host_port_change<H: HostPortHooks>(
    hooks: &H,
    raw_port: &Value,
    current_port: u16,
    installed: bool,
    allow_remote_control: bool,
    language: &str,
) -> Result<HostPortChangeResult, String> {
    let next_port = validate_host_port_value(raw_port, installed, language)?;
    let phase = hooks.host_phase();
    if phase == "starting" || phase == "stopping" {
        return Err(hooks.translate("hostPortChangeTransition"));
    }

    let was_running = phase == "running";
    let was_error = phase == "error";
    let overlapping = (i32::from(next_port) - i32::from(current_port)).abs() < 32;

    if was_running {
        match hooks.refresh_active_session_count().await {
            Ok(0) => {}
            Ok(_) => return Err(hooks.translate("hostPortChangeBusy")),
            Err(_) => return Err(hooks.translate("hostPortChangeCheck")),
        }
        if next_port == current_port {
            return Ok(HostPortChangeResult {
                port: current_port,
                restarted: false,
                started: false,
            });
        }
        if !overlapping {
            hooks.ensure_ports_available(next_port).await?;
        }
    }

    hooks.persist_port(next_port).await?;
    hooks.on_applied(next_port);
    let _ = hooks.sync_config_port(next_port).await;
    let _ = hooks
        .update_tailscale_hosting(allow_remote_control, next_port)
        .await;

    let mut restarted = false;
    let mut started = false;
    if was_running {
        hooks.stop_host().await?;
        if let Err(start_err) = hooks.start_host().await {
            if overlapping {
                let _ = hooks.persist_port(current_port).await;
                hooks.on_applied(current_port);
                let _ = hooks.sync_config_port(current_port).await;
                let _ = hooks
                    .update_tailscale_hosting(allow_remote_control, current_port)
                    .await;
                if hooks.start_host().await.is_ok() {
                    let _ = hooks.sync_remote_access().await;
                    let _ = hooks.refresh_display(true).await;
                }
            }
            return Err(start_err);
        }
        hooks.sync_remote_access().await?;
        hooks.refresh_display(true).await?;
        restarted = true;
    } else if was_error && allow_remote_control {
        hooks.start_host().await?;
        hooks.sync_remote_access().await?;
        hooks.refresh_display(true).await?;
        started = true;
    }

    Ok(HostPortChangeResult {
        port: next_port,
        restarted,
        started,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicBool, AtomicU16, Ordering};

    struct FakePortHooks {
        phase: String,
        applied: AtomicU16,
        fail_first_start: AtomicBool,
    }

    impl HostPortHooks for FakePortHooks {
        fn host_phase(&self) -> String {
            self.phase.clone()
        }
        async fn refresh_active_session_count(&self) -> Result<usize, String> {
            Ok(0)
        }
        async fn ensure_ports_available(&self, _port: u16) -> Result<(), String> {
            Ok(())
        }
        async fn persist_port(&self, port: u16) -> Result<(), String> {
            self.applied.store(port, Ordering::Relaxed);
            Ok(())
        }
        fn on_applied(&self, port: u16) {
            self.applied.store(port, Ordering::Relaxed);
        }
        async fn sync_config_port(&self, _port: u16) -> Result<(), String> {
            Ok(())
        }
        async fn update_tailscale_hosting(&self, _allow: bool, _port: u16) -> Result<(), String> {
            Ok(())
        }
        async fn stop_host(&self) -> Result<(), String> {
            Ok(())
        }
        async fn start_host(&self) -> Result<(), String> {
            if self.fail_first_start.swap(false, Ordering::Relaxed) {
                Err("bind failed".to_owned())
            } else {
                Ok(())
            }
        }
        async fn sync_remote_access(&self) -> Result<(), String> {
            Ok(())
        }
        async fn refresh_display(&self, _force: bool) -> Result<(), String> {
            Ok(())
        }
        fn translate(&self, key: &str) -> String {
            key.to_owned()
        }
    }

    #[tokio::test]
    async fn rolls_back_overlapping_port_when_restart_fails() {
        let hooks = FakePortHooks {
            phase: "running".to_owned(),
            applied: AtomicU16::new(47989),
            fail_first_start: AtomicBool::new(true),
        };
        let err = apply_host_port_change(&hooks, &Value::from(47995), 47989, true, true, "en")
            .await
            .unwrap_err();
        assert_eq!(err, "bind failed");
        assert_eq!(hooks.applied.load(Ordering::Relaxed), 47989);
        assert_eq!(suggest_coexistence_port(48989), 49989);
        assert_eq!(suggest_coexistence_port(47989), 48989);
    }
}
