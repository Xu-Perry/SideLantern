//! Windows top-level hidden broadcast watcher for exit/power/display/taskbar forensics
//! and tray recovery triggering.
//!
//! Windows only delivers broadcast messages (`WM_QUERYENDSESSION`, `WM_ENDSESSION`,
//! `WM_POWERBROADCAST`, `WM_DISPLAYCHANGE`, `TaskbarCreated`) to top-level windows,
//! never to `HWND_MESSAGE` message-only windows.

/// Win32 `WM_QUERYENDSESSION` message identifier.
pub const WM_QUERYENDSESSION: u32 = 0x0011;
/// Win32 `WM_ENDSESSION` message identifier.
pub const WM_ENDSESSION: u32 = 0x0016;
/// Win32 `WM_POWERBROADCAST` message identifier.
pub const WM_POWERBROADCAST: u32 = 0x0218;
/// Win32 `WM_DISPLAYCHANGE` message identifier.
pub const WM_DISPLAYCHANGE: u32 = 0x007E;

/// Win32 `PBT_APMSUSPEND` notification code.
pub const PBT_APMSUSPEND: usize = 0x0004;
/// Win32 `PBT_APMRESUMESUSPEND` notification code.
pub const PBT_APMRESUMESUSPEND: usize = 0x0007;
/// Win32 `PBT_APMRESUMEAUTOMATIC` notification code.
pub const PBT_APMRESUMEAUTOMATIC: usize = 0x0012;

/// Win32 `ENDSESSION_CLOSEAPP` flag (Restart Manager / application update).
pub const ENDSESSION_CLOSEAPP: u32 = 0x0000_0001;
/// Win32 `ENDSESSION_CRITICAL` flag.
pub const ENDSESSION_CRITICAL: u32 = 0x4000_0000;
/// Win32 `ENDSESSION_LOGOFF` flag.
pub const ENDSESSION_LOGOFF: u32 = 0x8000_0000;

/// Debounce window applied to rapid `WM_DISPLAYCHANGE` / `TaskbarCreated` broadcasts.
pub const BROADCAST_DEBOUNCE_MS: u64 = 1_500;

/// Classified broadcast event emitted by the Windows hidden top-level watcher window.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum BroadcastEvent {
    QueryEndSession { lparam: isize },
    EndSession { ending: bool, lparam: isize },
    PowerSuspend,
    PowerResume { kind: &'static str },
    TaskbarCreated,
    DisplayChange { width: u32, height: u32, bpp: usize },
}

/// Formats `WM_QUERYENDSESSION` / `WM_ENDSESSION` `lparam` flags as hex plus decoded names.
pub fn format_endsession_flags(lparam: isize) -> String {
    let raw = lparam as u32;
    let mut names = Vec::new();
    if raw & ENDSESSION_CLOSEAPP != 0 {
        names.push("CLOSEAPP");
    }
    if raw & ENDSESSION_CRITICAL != 0 {
        names.push("CRITICAL");
    }
    if raw & ENDSESSION_LOGOFF != 0 {
        names.push("LOGOFF");
    }
    if names.is_empty() {
        format!("0x{raw:08X} (none)")
    } else {
        format!("0x{raw:08X} ({})", names.join("|"))
    }
}

/// Classifies relevant `WM_POWERBROADCAST` `wparam` values into static names.
pub fn classify_power_broadcast(wparam: usize) -> Option<&'static str> {
    match wparam {
        PBT_APMSUSPEND => Some("PBT_APMSUSPEND"),
        PBT_APMRESUMEAUTOMATIC => Some("PBT_APMRESUMEAUTOMATIC"),
        PBT_APMRESUMESUSPEND => Some("PBT_APMRESUMESUSPEND"),
        _ => None,
    }
}

/// Returns `true` when enough time has elapsed since `last_ms` to emit a debounced log line.
/// Also returns `true` if the clock stepped backwards so logging cannot stall indefinitely.
pub fn should_log_debounced(last_ms: Option<u64>, now_ms: u64, window_ms: u64) -> bool {
    match last_ms {
        None => true,
        Some(prev) => now_ms < prev || now_ms - prev >= window_ms,
    }
}

/// Formats a [`BroadcastEvent`] as a single concise `desktop.log` line.
pub fn format_broadcast_log(event: &BroadcastEvent) -> String {
    match event {
        BroadcastEvent::QueryEndSession { lparam } => {
            format!(
                "windows broadcast: WM_QUERYENDSESSION (flags={})",
                format_endsession_flags(*lparam)
            )
        }
        BroadcastEvent::EndSession { ending, lparam } => {
            format!(
                "windows broadcast: WM_ENDSESSION (ending={ending}, flags={})",
                format_endsession_flags(*lparam)
            )
        }
        BroadcastEvent::PowerSuspend => {
            "windows broadcast: WM_POWERBROADCAST (PBT_APMSUSPEND)".to_owned()
        }
        BroadcastEvent::PowerResume { kind } => {
            format!("windows broadcast: WM_POWERBROADCAST ({kind})")
        }
        BroadcastEvent::TaskbarCreated => "windows broadcast: TaskbarCreated".to_owned(),
        BroadcastEvent::DisplayChange { width, height, bpp } => {
            format!("windows broadcast: WM_DISPLAYCHANGE ({width}x{height}@{bpp}bpp)")
        }
    }
}

/// Thread-safe slot holding the active [`WindowsBroadcastWatcher`] in Tauri managed state.
#[derive(Default)]
pub struct WindowsWatcherHandle(std::sync::Mutex<Option<WindowsBroadcastWatcher>>);

impl WindowsWatcherHandle {
    /// Stores a running watcher instance, stopping any previous one first.
    pub fn set(&self, watcher: WindowsBroadcastWatcher) {
        if let Ok(mut guard) = self.0.lock() {
            if let Some(prev) = guard.replace(watcher) {
                prev.stop();
            }
        }
    }

    /// Stops and clears the active watcher instance.
    pub fn stop(&self) {
        if let Ok(mut guard) = self.0.lock() {
            if let Some(watcher) = guard.take() {
                watcher.stop();
            }
        }
    }
}

#[cfg(target_os = "windows")]
mod imp {
    use super::*;
    use std::sync::atomic::{AtomicBool, AtomicIsize, Ordering};
    use std::sync::{Arc, Mutex};
    use std::time::Duration;
    use windows_sys::s;
    use windows_sys::Win32::Foundation::{HWND, LPARAM, LRESULT, WPARAM};
    use windows_sys::Win32::System::LibraryLoader::GetModuleHandleW;
    use windows_sys::Win32::UI::WindowsAndMessaging::{
        self as w32wm, ChangeWindowMessageFilterEx, CreateWindowExW, DefWindowProcW,
        DestroyWindow, DispatchMessageW, GetMessageW, PostMessageW, PostQuitMessage,
        RegisterClassW, RegisterWindowMessageA, TranslateMessage, CREATESTRUCTW, GWLP_USERDATA,
        MSG, MSGFLT_ALLOW, WNDCLASSW, WM_CLOSE, WM_DESTROY, WM_NCCREATE, WS_EX_LAYERED,
        WS_EX_NOACTIVATE, WS_EX_TOOLWINDOW, WS_EX_TRANSPARENT, WS_POPUP,
    };

    const WATCHER_CLASS_NAME: &str = "SideLanternBroadcastWatcher";
    const STOP_JOIN_TIMEOUT: Duration = Duration::from_millis(250);

    struct WatcherUserData {
        hwnd_slot: Arc<AtomicIsize>,
        dropped: Arc<AtomicBool>,
        taskbar_created_msg: u32,
        on_event: Arc<dyn Fn(BroadcastEvent) + Send + Sync>,
    }

    #[cfg(target_pointer_width = "64")]
    unsafe fn set_userdata(hwnd: HWND, value: isize) -> isize {
        unsafe { w32wm::SetWindowLongPtrW(hwnd, GWLP_USERDATA, value) }
    }

    #[cfg(target_pointer_width = "32")]
    unsafe fn set_userdata(hwnd: HWND, value: isize) -> isize {
        unsafe { w32wm::SetWindowLongW(hwnd, GWLP_USERDATA, value as _) as _ }
    }

    #[cfg(target_pointer_width = "64")]
    unsafe fn get_userdata(hwnd: HWND) -> isize {
        unsafe { w32wm::GetWindowLongPtrW(hwnd, GWLP_USERDATA) }
    }

    #[cfg(target_pointer_width = "32")]
    unsafe fn get_userdata(hwnd: HWND) -> isize {
        unsafe { w32wm::GetWindowLongW(hwnd, GWLP_USERDATA) as _ }
    }

    fn encode_wide(value: &str) -> Vec<u16> {
        use std::os::windows::ffi::OsStrExt;
        std::ffi::OsStr::new(value)
            .encode_wide()
            .chain(std::iter::once(0))
            .collect()
    }

    unsafe extern "system" fn watcher_wnd_proc(
        hwnd: HWND,
        msg: u32,
        wparam: WPARAM,
        lparam: LPARAM,
    ) -> LRESULT {
        let ptr = unsafe { get_userdata(hwnd) };
        let ptr = match (ptr, msg) {
            (0, WM_NCCREATE) => {
                let cs = unsafe { &*(lparam as *const CREATESTRUCTW) };
                let data = unsafe { &*(cs.lpCreateParams as *const WatcherUserData) };
                data.hwnd_slot.store(hwnd as isize, Ordering::SeqCst);
                unsafe { set_userdata(hwnd, cs.lpCreateParams as isize) };
                return unsafe { DefWindowProcW(hwnd, msg, wparam, lparam) };
            }
            (0, _) => return unsafe { DefWindowProcW(hwnd, msg, wparam, lparam) },
            _ => ptr as *mut WatcherUserData,
        };

        let data = unsafe { &*ptr };
        match msg {
            WM_QUERYENDSESSION => {
                (data.on_event)(BroadcastEvent::QueryEndSession { lparam });
                // Never block OS shutdown or Restart Manager.
                return 1;
            }
            WM_ENDSESSION => {
                (data.on_event)(BroadcastEvent::EndSession {
                    ending: wparam != 0,
                    lparam,
                });
                return 0;
            }
            WM_POWERBROADCAST => {
                if let Some(kind) = classify_power_broadcast(wparam) {
                    let event = if wparam == PBT_APMSUSPEND {
                        BroadcastEvent::PowerSuspend
                    } else {
                        BroadcastEvent::PowerResume { kind }
                    };
                    (data.on_event)(event);
                }
                return 1;
            }
            WM_DISPLAYCHANGE => {
                let packed = lparam as usize;
                let width = (packed & 0xFFFF) as u32;
                let height = ((packed >> 16) & 0xFFFF) as u32;
                (data.on_event)(BroadcastEvent::DisplayChange {
                    width,
                    height,
                    bpp: wparam,
                });
                return 0;
            }
            _ if data.taskbar_created_msg != 0 && msg == data.taskbar_created_msg => {
                (data.on_event)(BroadcastEvent::TaskbarCreated);
                return 0;
            }
            WM_CLOSE => {
                unsafe { DestroyWindow(hwnd) };
                return 0;
            }
            WM_DESTROY => {
                data.hwnd_slot.store(0, Ordering::SeqCst);
                let should_drop = !data.dropped.swap(true, Ordering::SeqCst);
                unsafe { set_userdata(hwnd, 0) };
                if should_drop {
                    unsafe { drop(Box::from_raw(ptr)) };
                }
                unsafe { PostQuitMessage(0) };
                return 0;
            }
            _ => {}
        }

        unsafe { DefWindowProcW(hwnd, msg, wparam, lparam) }
    }

    /// Active Windows hidden top-level broadcast watcher window and thread.
    pub struct WindowsBroadcastWatcher {
        hwnd: Arc<AtomicIsize>,
        done: Arc<AtomicBool>,
        thread: Mutex<Option<std::thread::JoinHandle<()>>>,
    }

    impl WindowsBroadcastWatcher {
        /// Starts the watcher on a dedicated thread and waits briefly for window creation.
        pub fn start<F>(on_event: F) -> Option<Self>
        where
            F: Fn(BroadcastEvent) + Send + Sync + 'static,
        {
            let hwnd_slot = Arc::new(AtomicIsize::new(0));
            let done = Arc::new(AtomicBool::new(false));
            let cancelled = Arc::new(AtomicBool::new(false));
            let thread_hwnd = Arc::clone(&hwnd_slot);
            let thread_done = Arc::clone(&done);
            let thread_cancelled = Arc::clone(&cancelled);
            let on_event: Arc<dyn Fn(BroadcastEvent) + Send + Sync> = Arc::new(on_event);
            let (ready_tx, ready_rx) = std::sync::mpsc::sync_channel::<bool>(1);

            let handle = std::thread::Builder::new()
                .name("sl-win-watcher".to_owned())
                .spawn(move || {
                    let class_name = encode_wide(WATCHER_CLASS_NAME);
                    let hinstance = unsafe { GetModuleHandleW(std::ptr::null()) };
                    let wnd_class = WNDCLASSW {
                        lpfnWndProc: Some(watcher_wnd_proc),
                        lpszClassName: class_name.as_ptr(),
                        hInstance: hinstance,
                        ..unsafe { std::mem::zeroed() }
                    };
                    unsafe { RegisterClassW(&wnd_class) };

                    let taskbar_created_msg = unsafe { RegisterWindowMessageA(s!("TaskbarCreated")) };
                    let dropped = Arc::new(AtomicBool::new(false));
                    let userdata = Box::into_raw(Box::new(WatcherUserData {
                        hwnd_slot: Arc::clone(&thread_hwnd),
                        dropped: Arc::clone(&dropped),
                        taskbar_created_msg,
                        on_event,
                    }));

                    // Top-level hidden WS_POPUP (NOT HWND_MESSAGE) so Windows broadcasts
                    // WM_QUERYENDSESSION, WM_ENDSESSION, WM_POWERBROADCAST, WM_DISPLAYCHANGE,
                    // and TaskbarCreated to this window.
                    let hwnd = unsafe {
                        CreateWindowExW(
                            WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_TOOLWINDOW,
                            class_name.as_ptr(),
                            std::ptr::null(),
                            WS_POPUP,
                            0,
                            0,
                            0,
                            0,
                            std::ptr::null_mut(),
                            std::ptr::null_mut(),
                            hinstance,
                            userdata as _,
                        )
                    };
                    if hwnd.is_null() {
                        // Guard against double-free if WM_NCCREATE attached userdata and
                        // WM_DESTROY already released it before CreateWindowExW returned NULL.
                        if !dropped.swap(true, Ordering::SeqCst) {
                            unsafe { drop(Box::from_raw(userdata)) };
                        }
                        let _ = ready_tx.send(false);
                        thread_done.store(true, Ordering::SeqCst);
                        return;
                    }

                    if thread_cancelled.load(Ordering::SeqCst) {
                        thread_hwnd.store(0, Ordering::SeqCst);
                        unsafe { DestroyWindow(hwnd) };
                        thread_done.store(true, Ordering::SeqCst);
                        return;
                    }

                    thread_hwnd.store(hwnd as isize, Ordering::SeqCst);
                    if taskbar_created_msg != 0 {
                        unsafe {
                            ChangeWindowMessageFilterEx(
                                hwnd,
                                taskbar_created_msg,
                                MSGFLT_ALLOW,
                                std::ptr::null_mut(),
                            );
                        }
                    }
                    let _ = ready_tx.send(true);

                    let mut msg: MSG = unsafe { std::mem::zeroed() };
                    while unsafe { GetMessageW(&mut msg, std::ptr::null_mut(), 0, 0) } > 0 {
                        unsafe {
                            TranslateMessage(&msg);
                            DispatchMessageW(&msg);
                        }
                    }

                    thread_hwnd.store(0, Ordering::SeqCst);
                    thread_done.store(true, Ordering::SeqCst);
                })
                .ok()?;

            if !ready_rx.recv_timeout(Duration::from_secs(2)).unwrap_or(false) {
                cancelled.store(true, Ordering::SeqCst);
                return None;
            }
            Some(Self {
                hwnd: hwnd_slot,
                done,
                thread: Mutex::new(Some(handle)),
            })
        }

        /// Requests teardown of the hidden window and waits up to 250ms for the thread to exit.
        pub fn stop(&self) {
            let raw_hwnd = self.hwnd.swap(0, Ordering::SeqCst);
            if raw_hwnd != 0 {
                unsafe {
                    PostMessageW(raw_hwnd as HWND, WM_CLOSE, 0, 0);
                }
            }
            let maybe_handle = self.thread.lock().ok().and_then(|mut g| g.take());
            if let Some(handle) = maybe_handle {
                let deadline = std::time::Instant::now() + STOP_JOIN_TIMEOUT;
                while !self.done.load(Ordering::SeqCst) && std::time::Instant::now() < deadline {
                    std::thread::sleep(Duration::from_millis(10));
                }
                if self.done.load(Ordering::SeqCst) {
                    let _ = handle.join();
                }
            }
        }
    }

    impl Drop for WindowsBroadcastWatcher {
        fn drop(&mut self) {
            self.stop();
        }
    }
}

#[cfg(not(target_os = "windows"))]
mod imp {
    use super::BroadcastEvent;

    /// No-op broadcast watcher stub for non-Windows platforms.
    pub struct WindowsBroadcastWatcher;

    impl WindowsBroadcastWatcher {
        /// Always returns `None` on non-Windows platforms.
        pub fn start<F>(_on_event: F) -> Option<Self>
        where
            F: Fn(BroadcastEvent) + Send + Sync + 'static,
        {
            None
        }

        /// No-op on non-Windows platforms.
        pub fn stop(&self) {}
    }
}

pub use imp::WindowsBroadcastWatcher;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn formats_endsession_flags_and_power_broadcast_names() {
        assert_eq!(format_endsession_flags(0), "0x00000000 (none)");
        assert_eq!(
            format_endsession_flags(ENDSESSION_CLOSEAPP as isize),
            "0x00000001 (CLOSEAPP)"
        );
        assert_eq!(
            format_endsession_flags((ENDSESSION_CLOSEAPP | ENDSESSION_CRITICAL) as isize),
            "0x40000001 (CLOSEAPP|CRITICAL)"
        );
        assert_eq!(
            format_endsession_flags((ENDSESSION_LOGOFF | ENDSESSION_CRITICAL) as isize),
            "0xC0000000 (CRITICAL|LOGOFF)"
        );

        assert_eq!(
            classify_power_broadcast(PBT_APMSUSPEND),
            Some("PBT_APMSUSPEND")
        );
        assert_eq!(
            classify_power_broadcast(PBT_APMRESUMEAUTOMATIC),
            Some("PBT_APMRESUMEAUTOMATIC")
        );
        assert_eq!(
            classify_power_broadcast(PBT_APMRESUMESUSPEND),
            Some("PBT_APMRESUMESUSPEND")
        );
        assert_eq!(classify_power_broadcast(0x000A), None);
    }

    #[test]
    fn debounces_rapid_broadcasts_and_formats_log_lines() {
        assert!(should_log_debounced(None, 1_000, BROADCAST_DEBOUNCE_MS));
        assert!(!should_log_debounced(
            Some(1_000),
            2_499,
            BROADCAST_DEBOUNCE_MS
        ));
        assert!(should_log_debounced(
            Some(1_000),
            2_500,
            BROADCAST_DEBOUNCE_MS
        ));
        // Clock going backwards never underflows or permanently suppresses logs.
        assert!(should_log_debounced(
            Some(5_000),
            4_000,
            BROADCAST_DEBOUNCE_MS
        ));

        assert_eq!(
            format_broadcast_log(&BroadcastEvent::QueryEndSession {
                lparam: ENDSESSION_CLOSEAPP as isize,
            }),
            "windows broadcast: WM_QUERYENDSESSION (flags=0x00000001 (CLOSEAPP))"
        );
        assert_eq!(
            format_broadcast_log(&BroadcastEvent::EndSession {
                ending: true,
                lparam: ENDSESSION_LOGOFF as isize,
            }),
            "windows broadcast: WM_ENDSESSION (ending=true, flags=0x80000000 (LOGOFF))"
        );
        assert_eq!(
            format_broadcast_log(&BroadcastEvent::PowerSuspend),
            "windows broadcast: WM_POWERBROADCAST (PBT_APMSUSPEND)"
        );
        assert_eq!(
            format_broadcast_log(&BroadcastEvent::PowerResume {
                kind: "PBT_APMRESUMEAUTOMATIC",
            }),
            "windows broadcast: WM_POWERBROADCAST (PBT_APMRESUMEAUTOMATIC)"
        );
        assert_eq!(
            format_broadcast_log(&BroadcastEvent::TaskbarCreated),
            "windows broadcast: TaskbarCreated"
        );
        assert_eq!(
            format_broadcast_log(&BroadcastEvent::DisplayChange {
                width: 2560,
                height: 1440,
                bpp: 32,
            }),
            "windows broadcast: WM_DISPLAYCHANGE (2560x1440@32bpp)"
        );
    }
}
