//! Active-stream quit guard checking BOTH inbound host sessions and outbound player.
//!
//! Mirrors `desktop/lib/quit-guard.cjs` with ordered teardown: player -> host -> helpers.

use crate::i18n;
use std::future::Future;
use std::pin::Pin;
use std::time::Duration;

pub const DEFAULT_SESSION_REFRESH_TIMEOUT_MS: u64 = 800;
pub const DEFAULT_GRACEFUL_STEP_TIMEOUT_MS: u64 = 5000;
pub const DEFAULT_FORCE_STEP_TIMEOUT_MS: u64 = 4000;

/// Returns the bounded per-step teardown timeout for graceful or forced quit.
pub fn quit_step_timeout(force: bool) -> Duration {
    Duration::from_millis(if force {
        DEFAULT_FORCE_STEP_TIMEOUT_MS
    } else {
        DEFAULT_GRACEFUL_STEP_TIMEOUT_MS
    })
}

/// Localized confirmation dialog parameters when quitting during active streams.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct QuitDialogOptions {
    pub title: String,
    pub message: String,
    pub detail: String,
    pub keep_running_label: String,
    pub quit_anyway_label: String,
    pub host_sessions: usize,
    pub player_active: bool,
}

/// Builds localized quit confirmation copy covering inbound host sessions and/or outbound player.
pub fn build_quit_dialog_options(
    language: &str,
    host_sessions: usize,
    player_active: bool,
) -> QuitDialogOptions {
    let total = host_sessions + usize::from(player_active);
    let count_str = total.max(1).to_string();
    let msg_key = if total <= 1 {
        "quitActiveStreamMessageOne"
    } else {
        "quitActiveStreamMessageMany"
    };
    QuitDialogOptions {
        title: i18n::translate(language, "quitActiveStreamTitle").to_owned(),
        message: i18n::translate_with(language, msg_key, &[("count", &count_str)]),
        detail: i18n::translate_with(language, "quitActiveStreamDetail", &[("count", &count_str)]),
        keep_running_label: i18n::translate(language, "quitKeepRunning").to_owned(),
        quit_anyway_label: i18n::translate(language, "quitAnyway").to_owned(),
        host_sessions,
        player_active,
    }
}

/// Named async teardown step executed in order (`player` -> `host` -> `helpers`).
pub struct TeardownStep {
    pub name: &'static str,
    pub run: Box<dyn FnOnce() -> Pin<Box<dyn Future<Output = Result<(), String>> + Send>> + Send>,
}

/// Runs teardown steps sequentially, bounding each step when `step_timeout` is `Some`.
pub async fn run_teardown_steps(
    steps: Vec<TeardownStep>,
    step_timeout: Option<Duration>,
    log: &(dyn Fn(&str) + Send + Sync),
) -> Vec<(String, String)> {
    let mut errors = Vec::new();
    for step in steps {
        let name = step.name;
        let fut = (step.run)();
        let outcome = match step_timeout {
            Some(limit) => match tokio::time::timeout(limit, fut).await {
                Ok(res) => res,
                Err(_) => Err(format!("timed out after {}ms", limit.as_millis())),
            },
            None => fut.await,
        };
        if let Err(err) = outcome {
            log(&format!("teardown step \"{name}\" failed: {err}"));
            errors.push((name.to_owned(), err));
        }
    }
    errors
}

/// Outcome of a quit-guard check.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum QuitDecision {
    /// Proceed with ordered teardown.
    Proceed,
    /// User chose to keep SideLantern running.
    Canceled {
        host_sessions: usize,
        player_active: bool,
    },
}

/// Evaluates both inbound host sessions and outbound player activity before quitting.
pub async fn evaluate_quit_guard(
    force: bool,
    language: &str,
    host_sessions: usize,
    player_active: bool,
    confirm: impl FnOnce(QuitDialogOptions) -> bool,
) -> QuitDecision {
    if force || (host_sessions == 0 && !player_active) {
        return QuitDecision::Proceed;
    }
    let dialog = build_quit_dialog_options(language, host_sessions, player_active);
    if confirm(dialog) {
        QuitDecision::Proceed
    } else {
        QuitDecision::Canceled {
            host_sessions,
            player_active,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::{Arc, Mutex};

    #[tokio::test]
    async fn guards_both_inbound_host_and_outbound_player_sessions() {
        assert_eq!(
            evaluate_quit_guard(false, "en", 0, false, |_| false).await,
            QuitDecision::Proceed
        );
        assert_eq!(
            evaluate_quit_guard(true, "en", 2, true, |_| false).await,
            QuitDecision::Proceed
        );
        assert_eq!(
            evaluate_quit_guard(false, "en", 0, true, |_| false).await,
            QuitDecision::Canceled {
                host_sessions: 0,
                player_active: true
            }
        );
        assert_eq!(
            evaluate_quit_guard(false, "zh-CN", 1, false, |opts| {
                assert!(opts.message.contains('1'));
                true
            })
            .await,
            QuitDecision::Proceed
        );
    }

    #[tokio::test]
    async fn runs_ordered_teardown_player_then_host_then_helpers() {
        let order = Arc::new(Mutex::new(Vec::new()));
        let make_step = |name: &'static str, fail: bool| {
            let order_ref = Arc::clone(&order);
            TeardownStep {
                name,
                run: Box::new(move || {
                    let order_inner = Arc::clone(&order_ref);
                    Box::pin(async move {
                        order_inner.lock().unwrap().push(name);
                        if fail {
                            Err("boom".to_owned())
                        } else {
                            Ok(())
                        }
                    })
                }),
            }
        };

        let errors = run_teardown_steps(
            vec![
                make_step("player", false),
                make_step("host", true),
                make_step("helpers", false),
            ],
            Some(Duration::from_secs(2)),
            &|_| {},
        )
        .await;

        assert_eq!(*order.lock().unwrap(), vec!["player", "host", "helpers"]);
        assert_eq!(errors.len(), 1);
        assert_eq!(errors[0].0, "host");
    }

    #[tokio::test]
    async fn graceful_quit_step_timeout_bounds_hung_teardown_step() {
        assert_eq!(
            quit_step_timeout(false),
            Duration::from_millis(DEFAULT_GRACEFUL_STEP_TIMEOUT_MS)
        );
        assert_eq!(
            quit_step_timeout(true),
            Duration::from_millis(DEFAULT_FORCE_STEP_TIMEOUT_MS)
        );

        let logs = Arc::new(Mutex::new(Vec::<String>::new()));
        let logs_cb = Arc::clone(&logs);
        let ran_after = Arc::new(Mutex::new(false));
        let ran_after_cb = Arc::clone(&ran_after);
        let errors = run_teardown_steps(
            vec![
                TeardownStep {
                    name: "hung",
                    run: Box::new(|| Box::pin(std::future::pending())),
                },
                TeardownStep {
                    name: "after",
                    run: Box::new(move || {
                        let flag = Arc::clone(&ran_after_cb);
                        Box::pin(async move {
                            *flag.lock().unwrap() = true;
                            Ok(())
                        })
                    }),
                },
            ],
            Some(Duration::from_millis(50)),
            &move |line| logs_cb.lock().unwrap().push(line.to_owned()),
        )
        .await;

        assert_eq!(errors.len(), 1);
        assert_eq!(errors[0].0, "hung");
        assert!(errors[0].1.contains("timed out"));
        assert!(*ran_after.lock().unwrap());
        assert!(logs.lock().unwrap().iter().any(|l| l.contains("hung")));
    }
}
