/**
 * @file player/src/windows_key_capture.cpp
 * @brief Native Windows WH_KEYBOARD_LL hook implementation for system shortcut capture.
 */
#include "windows_key_capture.h"

#if defined(_WIN32)

  #include <cstdio>

namespace sidelantern::player {

  namespace {

    WindowsKeyCapture *g_active_windows_key_capture = nullptr;

  }  // namespace

  WindowsKeyCapture::~WindowsKeyCapture() {
    stop();
  }

  bool WindowsKeyCapture::start(HWND hwnd) {
    stop();
    hwnd_ = hwnd;
    if (hwnd_ == nullptr) {
      return false;
    }

    state_.reset(query_win32_modifiers());
    queue_.clear();
    active_ = false;
    g_active_windows_key_capture = this;

    hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, &WindowsKeyCapture::hook_proc, GetModuleHandleW(nullptr), 0);
    if (hook_ == nullptr) {
      const DWORD err = GetLastError();
      g_active_windows_key_capture = nullptr;
      hwnd_ = nullptr;
      std::fprintf(
        stderr,
        "[player] Windows WH_KEYBOARD_LL hook install failed (error=%lu)\n",
        static_cast<unsigned long>(err)
      );
      std::fflush(stderr);
      return false;
    }
    return true;
  }

  void WindowsKeyCapture::stop() {
    active_ = false;
    if (hook_ != nullptr) {
      UnhookWindowsHookEx(hook_);
      hook_ = nullptr;
    }
    if (g_active_windows_key_capture == this) {
      g_active_windows_key_capture = nullptr;
    }
    hwnd_ = nullptr;
    state_.reset(0);
    queue_.clear();
  }

  void WindowsKeyCapture::set_active(bool active) {
    if (active == active_) {
      return;
    }
    active_ = active;
    if (active_) {
      state_.reset(query_win32_modifiers());
      queue_.clear();
    } else {
      state_.reset(0);
      queue_.clear();
    }
  }

  void WindowsKeyCapture::set_hwnd(HWND hwnd) {
    hwnd_ = hwnd;
  }

  void WindowsKeyCapture::clear_state() {
    state_.reset(active_ ? query_win32_modifiers() : 0);
    queue_.clear();
  }

  bool WindowsKeyCapture::pop_event(WindowsCapturedKeyEvent &out) {
    return queue_.pop(out);
  }

  bool WindowsKeyCapture::consume_overflowed() {
    return queue_.consume_overflowed();
  }

  bool WindowsKeyCapture::check_focus_lost() {
    if (!active_ || hook_ == nullptr) {
      return false;
    }
    if (is_hwnd_eligible()) {
      return false;
    }
    return state_.has_swallowed_keys();
  }

  bool WindowsKeyCapture::is_available() const {
    return hook_ != nullptr;
  }

  bool WindowsKeyCapture::is_active() const {
    return hook_ != nullptr && active_;
  }

  uint16_t WindowsKeyCapture::query_win32_modifiers() {
    uint16_t mod = 0;
    const auto is_down = [](int vk) -> bool {
      return (GetAsyncKeyState(vk) & 0x8000) != 0;
    };
    if (is_down(VK_LSHIFT)) {
      mod = static_cast<uint16_t>(mod | SDL_KMOD_LSHIFT);
    }
    if (is_down(VK_RSHIFT)) {
      mod = static_cast<uint16_t>(mod | SDL_KMOD_RSHIFT);
    }
    if (is_down(VK_LCONTROL)) {
      mod = static_cast<uint16_t>(mod | SDL_KMOD_LCTRL);
    }
    if (is_down(VK_RCONTROL)) {
      mod = static_cast<uint16_t>(mod | SDL_KMOD_RCTRL);
    }
    if (is_down(VK_LMENU)) {
      mod = static_cast<uint16_t>(mod | SDL_KMOD_LALT);
    }
    if (is_down(VK_RMENU)) {
      mod = static_cast<uint16_t>(mod | SDL_KMOD_RALT);
    }
    if (is_down(VK_LWIN)) {
      mod = static_cast<uint16_t>(mod | SDL_KMOD_LGUI);
    }
    if (is_down(VK_RWIN)) {
      mod = static_cast<uint16_t>(mod | SDL_KMOD_RGUI);
    }
    return mod;
  }

  bool WindowsKeyCapture::is_hwnd_eligible() const {
    return hwnd_ != nullptr && GetForegroundWindow() == hwnd_ && IsIconic(hwnd_) == FALSE;
  }

  LRESULT CALLBACK WindowsKeyCapture::hook_proc(int n_code, WPARAM w_param, LPARAM l_param) {
    WindowsKeyCapture *self = g_active_windows_key_capture;
    if (n_code != HC_ACTION || self == nullptr || l_param == 0) {
      return CallNextHookEx(nullptr, n_code, w_param, l_param);
    }

    const auto *kb = reinterpret_cast<const KBDLLHOOKSTRUCT *>(l_param);
    const WindowsRawKeyEvent raw {
      static_cast<uint32_t>(w_param),
      static_cast<uint32_t>(kb->vkCode),
      static_cast<uint32_t>(kb->scanCode),
      static_cast<uint32_t>(kb->flags),
    };

    const bool capture_active = windows_should_capture_system_keys(
      self->active_,
      true,
      self->hwnd_ != nullptr,
      self->hwnd_ != nullptr && GetForegroundWindow() == self->hwnd_,
      self->hwnd_ != nullptr && IsIconic(self->hwnd_) != FALSE
    );

    const WindowsHookDecision decision = self->state_.process_event(raw, capture_active);
    if (decision.emit) {
      if (!self->queue_.push(decision.event)) {
        // Avoid leaving `swallowed_` desynced when the ring buffer drops an event; the main
        // loop detects `consume_overflowed()`, releases all remote keys, and resets state.
        self->state_.reset(0);
      }
      if (self->hwnd_ != nullptr) {
        // WM_NULL wakes the Win32 message loop; SDL_WaitEventTimeout(&ev, 8) bounds idle drain latency to <= 8 ms.
        PostMessageW(self->hwnd_, WM_NULL, 0, 0);
      }
    }
    if (decision.swallow) {
      return 1;
    }
    return CallNextHookEx(self->hook_, n_code, w_param, l_param);
  }

}  // namespace sidelantern::player

#endif  // defined(_WIN32)
