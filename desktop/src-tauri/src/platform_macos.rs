//! macOS-native helpers: TCC permissions FFI, System Settings URLs, Finder reveal, and app drag.
//!
//! Mirrors `desktop/lib/mac-permission-settings.cjs` and macOS helpers in `desktop/main.cjs`.

use std::path::{Path, PathBuf};

/// Fallback System Settings Privacy & Security URL.
pub const PRIVACY_FALLBACK_URL: &str =
    "x-apple.systempreferences:com.apple.settings.PrivacySecurity.extension";

/// Returns `(primary_url, fallback_url)` for a macOS permission identifier.
pub fn permission_settings_urls(id: &str) -> Result<(&'static str, &'static str), String> {
    let url = match id {
        "screen_recording" | "system_audio" => {
            "x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture"
        }
        "input" => "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility",
        "local_network" => {
            "x-apple.systempreferences:com.apple.preference.security?Privacy_LocalNetwork"
        }
        "microphone" => "x-apple.systempreferences:com.apple.preference.security?Privacy_Microphone",
        _ => return Err("Invalid permission ID".to_owned()),
    };
    Ok((url, PRIVACY_FALLBACK_URL))
}

/// Resolves the enclosing `.app` bundle path from an executable path.
pub fn extract_app_bundle_path(exec_path: &Path) -> Option<PathBuf> {
    let mut current = exec_path;
    loop {
        if current.extension().and_then(|e| e.to_str()) == Some("app") {
            return Some(current.to_path_buf());
        }
        current = current.parent()?;
    }
}

/// Resolves the running macOS `.app` bundle path, if launched from a bundle.
pub fn get_mac_app_bundle_path() -> String {
    #[cfg(target_os = "macos")]
    {
        if let Ok(exe) = std::env::current_exe() {
            if let Some(bundle) = extract_app_bundle_path(&exe) {
                if bundle.exists() {
                    return bundle.display().to_string();
                }
            }
        }
    }
    String::new()
}

/// Opens a macOS System Settings privacy pane with fallback.
/// Lightweight idle-sleep guard wrapping `/usr/bin/caffeinate -i -w <pid>`.
///
/// Only prevents idle system sleep (`-i`), allowing the display to sleep normally.
/// `-w <self_pid>` ensures macOS reaps `caffeinate` automatically if SideLantern crashes.
#[derive(Default)]
pub struct CaffeinateGuard {
    #[cfg(target_os = "macos")]
    child: std::sync::Mutex<Option<(std::process::Child, u64)>>,
}

impl CaffeinateGuard {
    /// Creates an inactive guard.
    pub fn new() -> Self {
        Self::default()
    }

    /// Returns `true` when `caffeinate` is currently active.
    pub fn is_active(&self) -> bool {
        #[cfg(target_os = "macos")]
        {
            let Ok(mut guard) = self.child.lock() else {
                return false;
            };
            if let Some((child, instance_id)) = guard.as_mut() {
                if let Ok(None) = child.try_wait() {
                    return true;
                }
                crate::managed_process::global_registry().unregister(child.id(), *instance_id);
                *guard = None;
            }
            false
        }
        #[cfg(not(target_os = "macos"))]
        {
            false
        }
    }

    /// Activates or deactivates `/usr/bin/caffeinate -i -w <self_pid>`.
    pub fn set_active(&self, active: bool) -> Result<(), String> {
        #[cfg(target_os = "macos")]
        {
            let mut guard = self
                .child
                .lock()
                .map_err(|_| "Sleep guard lock poisoned.".to_owned())?;
            if let Some((child, instance_id)) = guard.as_mut() {
                if let Ok(Some(_)) = child.try_wait() {
                    crate::managed_process::global_registry().unregister(child.id(), *instance_id);
                    *guard = None;
                }
            }
            if active {
                if guard.is_some() {
                    return Ok(());
                }
                let registry = crate::managed_process::global_registry();
                if registry.is_shutting_down() {
                    return Ok(());
                }
                let pid = std::process::id().to_string();
                let mut child = std::process::Command::new("/usr/bin/caffeinate")
                    .args(["-i", "-w", &pid])
                    .stdin(std::process::Stdio::null())
                    .stdout(std::process::Stdio::null())
                    .stderr(std::process::Stdio::null())
                    .spawn()
                    .map_err(|e| format!("Failed to start caffeinate: {e}"))?;
                let child_pid = child.id();
                let instance_id = registry
                    .register(
                        child_pid,
                        crate::managed_process::ManagedChildKind::Caffeinate,
                        Some(PathBuf::from("/usr/bin/caffeinate")),
                        None,
                    )
                    .instance_id;
                if registry.is_shutting_down() {
                    let _ = child.kill();
                    let _ = child.wait();
                    registry.unregister(child_pid, instance_id);
                    return Ok(());
                }
                *guard = Some((child, instance_id));
                Ok(())
            } else {
                if let Some((mut child, instance_id)) = guard.take() {
                    let child_pid = child.id();
                    let _ = child.kill();
                    let _ = child.wait();
                    crate::managed_process::global_registry().unregister(child_pid, instance_id);
                }
                Ok(())
            }
        }
        #[cfg(not(target_os = "macos"))]
        {
            let _ = active;
            Ok(())
        }
    }

    /// Immediately stops and reaps any active `caffeinate` child process.
    pub fn stop(&self) {
        let _ = self.set_active(false);
    }
}

impl Drop for CaffeinateGuard {
    fn drop(&mut self) {
        self.stop();
    }
}

#[cfg(target_os = "macos")]
pub fn open_permission_settings(id: &str) -> Result<(), String> {
    let (primary, fallback) = permission_settings_urls(id)?;
    let open = |url: &str| {
        std::process::Command::new("/usr/bin/open")
            .arg(url)
            .status()
            .map(|s| s.success())
            .unwrap_or(false)
    };
    if open(primary) || open(fallback) {
        Ok(())
    } else {
        Err("Unable to open macOS System Settings.".to_owned())
    }
}

#[cfg(not(target_os = "macos"))]
pub fn open_permission_settings(_id: &str) -> Result<(), String> {
    Ok(())
}

/// Reveals the given path (typically `SideLantern.app`) in Finder.
#[cfg(target_os = "macos")]
pub fn reveal_in_finder(target: &Path) -> Result<bool, String> {
    let status = std::process::Command::new("/usr/bin/open")
        .args(["-R", &target.display().to_string()])
        .status()
        .map_err(|e| format!("Failed to reveal item in Finder: {e}"))?;
    Ok(status.success())
}

/// Opens a directory or file using macOS `open`.
#[cfg(target_os = "macos")]
pub fn open_path(target: &Path) -> Result<bool, String> {
    let status = std::process::Command::new("/usr/bin/open")
        .arg(target)
        .status()
        .map_err(|e| format!("Failed to open path: {e}"))?;
    Ok(status.success())
}

/// Checks Screen Recording permission via `CGPreflightScreenCaptureAccess`.
#[cfg(target_os = "macos")]
pub fn preflight_screen_capture_access() -> bool {
    #[link(name = "CoreGraphics", kind = "framework")]
    extern "C" {
        fn CGPreflightScreenCaptureAccess() -> bool;
    }
    // SAFETY: Pure query function with no pointer arguments.
    unsafe { CGPreflightScreenCaptureAccess() }
}

/// Checks Accessibility permission via `AXIsProcessTrusted` / `AXIsProcessTrustedWithOptions`.
#[cfg(target_os = "macos")]
pub fn is_accessibility_trusted(prompt: bool) -> bool {
    use std::ffi::c_void;

    #[link(name = "ApplicationServices", kind = "framework")]
    extern "C" {
        fn AXIsProcessTrusted() -> bool;
        fn AXIsProcessTrustedWithOptions(options: *const c_void) -> bool;
        static kAXTrustedCheckOptionPrompt: *const c_void;
    }
    #[link(name = "CoreFoundation", kind = "framework")]
    extern "C" {
        static kCFBooleanTrue: *const c_void;
        static kCFTypeDictionaryKeyCallBacks: u8;
        static kCFTypeDictionaryValueCallBacks: u8;
        fn CFDictionaryCreate(
            allocator: *const c_void,
            keys: *const *const c_void,
            values: *const *const c_void,
            num_values: isize,
            key_callbacks: *const c_void,
            value_callbacks: *const c_void,
        ) -> *const c_void;
        fn CFRelease(cf: *const c_void);
    }

    if !prompt {
        // SAFETY: Pure query function with no pointer arguments.
        return unsafe { AXIsProcessTrusted() };
    }

    // SAFETY: Constructs a single-entry CFDictionary `{ kAXTrustedCheckOptionPrompt: kCFBooleanTrue }`
    // using standard CoreFoundation callbacks and releases it immediately after the synchronous call.
    unsafe {
        if kAXTrustedCheckOptionPrompt.is_null() || kCFBooleanTrue.is_null() {
            return AXIsProcessTrusted();
        }
        let keys = [kAXTrustedCheckOptionPrompt];
        let values = [kCFBooleanTrue];
        let dict = CFDictionaryCreate(
            std::ptr::null(),
            keys.as_ptr(),
            values.as_ptr(),
            1,
            &kCFTypeDictionaryKeyCallBacks as *const u8 as *const c_void,
            &kCFTypeDictionaryValueCallBacks as *const u8 as *const c_void,
        );
        if dict.is_null() {
            return AXIsProcessTrusted();
        }
        let trusted = AXIsProcessTrustedWithOptions(dict);
        CFRelease(dict);
        trusted
    }
}

/// Returns a local TCC permission snapshot for macOS when the host engine is stopped.
#[cfg(target_os = "macos")]
pub fn local_permissions_snapshot() -> Option<Vec<serde_json::Value>> {
    use serde_json::json;
    let screen = if preflight_screen_capture_access() {
        "granted"
    } else {
        "denied"
    };
    let input = if is_accessibility_trusted(false) {
        "granted"
    } else {
        "denied"
    };
    Some(vec![
        json!({
            "id": "screen_recording",
            "status": screen,
            "required": true,
            "verifiable": true,
            "requestable": true,
        }),
        json!({
            "id": "input",
            "status": input,
            "required": true,
            "verifiable": true,
            "requestable": true,
        }),
    ])
}

#[cfg(not(target_os = "macos"))]
pub fn local_permissions_snapshot() -> Option<Vec<serde_json::Value>> {
    None
}

/// Starts a native AppKit drag session carrying `SideLantern.app` into System Settings.
#[cfg(target_os = "macos")]
pub fn start_app_drag(window: &tauri::WebviewWindow) -> Result<(), String> {
    use objc2::rc::Retained;
    use objc2::runtime::{AnyObject, NSObject, NSObjectProtocol, ProtocolObject};
    use objc2::{define_class, msg_send, AnyThread, MainThreadMarker, MainThreadOnly};
    use objc2_app_kit::{
        NSApplication, NSDragOperation, NSDraggingContext, NSDraggingItem, NSDraggingSession,
        NSDraggingSource, NSImage, NSPasteboardItem, NSView, NSWorkspace,
    };
    use objc2_foundation::{NSArray, NSPoint, NSRect, NSSize, NSString, NSURL};

    define_class!(
        #[unsafe(super(NSObject))]
        #[thread_kind = MainThreadOnly]
        #[name = "SideLanternAppDragSource"]
        struct AppDragSource;

        unsafe impl NSObjectProtocol for AppDragSource {}

        unsafe impl NSDraggingSource for AppDragSource {
            #[unsafe(method(draggingSession:sourceOperationMaskForDraggingContext:))]
            fn source_operation_mask(
                &self,
                _session: &NSDraggingSession,
                _context: NSDraggingContext,
            ) -> NSDragOperation {
                NSDragOperation::Copy
            }
        }
    );

    impl AppDragSource {
        fn new(mtm: MainThreadMarker) -> Retained<Self> {
            let this = mtm.alloc::<Self>();
            // SAFETY: NSObject init takes no arguments and returns an initialized instance.
            unsafe { msg_send![super(this.set_ivars(())), init] }
        }
    }

    let bundle_path = get_mac_app_bundle_path();
    if bundle_path.is_empty() {
        return Err("No .app bundle path available for drag.".to_owned());
    }

    let mtm = MainThreadMarker::new()
        .ok_or_else(|| "start_app_drag must run on the main thread.".to_owned())?;
    let ns_window_ptr = window
        .ns_window()
        .map_err(|e| format!("Failed to access NSWindow: {e}"))?;
    if ns_window_ptr.is_null() {
        return Err("NSWindow pointer is null.".to_owned());
    }
    // SAFETY: Tauri provides a valid live non-null NSWindow pointer on macOS.
    let ns_window: &objc2_app_kit::NSWindow =
        unsafe { &*(ns_window_ptr as *const objc2_app_kit::NSWindow) };
    let content_view: Retained<NSView> = ns_window
        .contentView()
        .ok_or_else(|| "Window has no content view.".to_owned())?;
    let app = NSApplication::sharedApplication(mtm);
    let event = app
        .currentEvent()
        .ok_or_else(|| "No active mouse event for drag session.".to_owned())?;

    let ns_path = NSString::from_str(&bundle_path);
    let file_url = NSURL::fileURLWithPath(&ns_path);
    let pb_item = NSPasteboardItem::new();
    let url_type = NSString::from_str("public.file-url");
    let url_str = file_url
        .absoluteString()
        .ok_or_else(|| "Invalid file URL for drag.".to_owned())?;
    pb_item.setString_forType(&url_str, &url_type);

    let drag_item = NSDraggingItem::initWithPasteboardWriter(
        NSDraggingItem::alloc(),
        ProtocolObject::from_ref(&*pb_item),
    );
    let location = event.locationInWindow();
    let frame = NSRect::new(
        NSPoint::new(location.x - 24.0, location.y - 24.0),
        NSSize::new(48.0, 48.0),
    );
    let workspace = NSWorkspace::sharedWorkspace();
    let icon: Retained<NSImage> = workspace.iconForFile(&ns_path);
    // SAFETY: `frame` is valid and `icon` is a live `NSImage` returned by `NSWorkspace`.
    unsafe {
        let icon_ref: Option<&AnyObject> =
            Some(&*((&*icon) as *const NSImage as *const AnyObject));
        drag_item.setDraggingFrame_contents(frame, icon_ref);
    }

    let items: Retained<NSArray<NSDraggingItem>> = NSArray::from_retained_slice(&[drag_item]);
    let source = AppDragSource::new(mtm);
    let _session = content_view.beginDraggingSessionWithItems_event_source(
        &items,
        &event,
        ProtocolObject::from_ref(&*source),
    );
    Ok(())
}

/// Resolves the macOS user data directory (`~/Library/Application Support/SideLantern`)
/// matching Electron `app.getPath('userData')`.
pub fn resolve_macos_user_data_dir(home: Option<&str>) -> PathBuf {
    let base = home
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .unwrap_or(".");
    PathBuf::from(base)
        .join("Library")
        .join("Application Support")
        .join("SideLantern")
}

/// Default macOS user data directory (`~/Library/Application Support/SideLantern`).
#[cfg(target_os = "macos")]
pub fn default_user_data_dir() -> PathBuf {
    let home = std::env::var("HOME").ok();
    resolve_macos_user_data_dir(home.as_deref())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn resolves_macos_user_data_dir_matching_electron() {
        assert_eq!(
            resolve_macos_user_data_dir(Some("/Users/alice")),
            PathBuf::from("/Users/alice/Library/Application Support/SideLantern")
        );
        assert_eq!(
            resolve_macos_user_data_dir(Some("  ")),
            PathBuf::from("./Library/Application Support/SideLantern")
        );
        assert_eq!(
            resolve_macos_user_data_dir(None),
            PathBuf::from("./Library/Application Support/SideLantern")
        );
    }

    #[test]
    fn maps_permission_settings_urls_and_rejects_unknown_ids() {
        let (url, fallback) = permission_settings_urls("screen_recording").unwrap();
        assert!(url.contains("Privacy_ScreenCapture"));
        assert_eq!(fallback, PRIVACY_FALLBACK_URL);
        assert!(permission_settings_urls("input").unwrap().0.contains("Privacy_Accessibility"));
        assert!(permission_settings_urls("local_network").unwrap().0.contains("Privacy_LocalNetwork"));
        assert!(permission_settings_urls("microphone").unwrap().0.contains("Privacy_Microphone"));
        assert!(permission_settings_urls("invalid").is_err());
    }

    #[test]
    fn extracts_macos_app_bundle_path() {
        let exe = Path::new("/Applications/SideLantern.app/Contents/MacOS/SideLantern");
        assert_eq!(
            extract_app_bundle_path(exe),
            Some(PathBuf::from("/Applications/SideLantern.app"))
        );
        assert_eq!(extract_app_bundle_path(Path::new("/usr/bin/env")), None);
    }
}
