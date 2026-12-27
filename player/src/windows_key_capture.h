/**
 * @file player/src/windows_key_capture.h
 * @brief Native Windows WH_KEYBOARD_LL backend for intercepting Win and OS system shortcuts.
 */
#pragma once

#if defined(_WIN32)

  #include "windows_key_capture_logic.h"

  #include <windows.h>

  #include <cstdint>

namespace sidelantern::player {

  /**
   * @brief Main-thread Win32 `WH_KEYBOARD_LL` hook backend capturing Windows system shortcuts.
   *
   * Installed and uninstalled exclusively on the SDL main thread (which pumps Win32 messages via
   * `SDL_WaitEventTimeout` / `SDL_PollEvent`). The hook callback performs zero blocking I/O, zero
   * heap allocation, and zero mutex locking; swallowed key transitions are buffered in a fixed
   * ring buffer and drained by `PlayerApp` each loop iteration.
   */
  class WindowsKeyCapture {
  public:
    /**
     * @brief Construct an inactive `WindowsKeyCapture` instance.
     */
    WindowsKeyCapture() = default;

    /**
     * @brief Uninstall the hook if still active.
     */
    ~WindowsKeyCapture();

    WindowsKeyCapture(const WindowsKeyCapture &) = delete;
    WindowsKeyCapture &operator=(const WindowsKeyCapture &) = delete;

    /**
     * @brief Install the `WH_KEYBOARD_LL` hook bound to the given SDL player window `HWND`.
     *
     * @param hwnd Native Win32 handle of the SDL3 streaming window.
     * @return `true` if the hook was installed successfully, `false` otherwise.
     */
    bool start(HWND hwnd);

    /**
     * @brief Uninstall the `WH_KEYBOARD_LL` hook and reset all internal state.
     */
    void stop();

    /**
     * @brief Enable or disable active shortcut interception without reinstalling the hook.
     *
     * When transitioning from inactive to active, seeds tracked modifiers from `GetAsyncKeyState`.
     * When transitioning from active to inactive, clears tracked state and discards queued events.
     *
     * @param active `true` to intercept system shortcuts, `false` to pass everything through.
     */
    void set_active(bool active);

    /**
     * @brief Update the tracked `HWND` if the SDL window handle changes.
     *
     * @param hwnd Native Win32 handle of the SDL3 streaming window.
     */
    void set_hwnd(HWND hwnd);

    /**
     * @brief Discard queued events and reset tracked hook key/modifier state.
     */
    void clear_state();

    /**
     * @brief Dequeue the next intercepted key transition for dispatch on the main loop.
     *
     * @param out Destination receiving the next event on success.
     * @return `true` if an event was dequeued, `false` when the queue is empty.
     */
    bool pop_event(WindowsCapturedKeyEvent &out);

    /**
     * @brief Return and clear the ring-buffer overflow latch.
     *
     * @return `true` if the hook dropped an event because the queue was full.
     */
    bool consume_overflowed();

    /**
     * @brief Check whether any hook-swallowed keys remain held while the window lost foreground
     *        or became minimized, so `PlayerApp` can release them without waiting for focus events.
     *
     * @return `true` if the window is no longer eligible for capture and held hook keys existed.
     */
    bool check_focus_lost();

    /**
     * @brief Check whether the `WH_KEYBOARD_LL` hook is currently installed.
     *
     * @return `true` if `SetWindowsHookExW` succeeded and the hook has not been removed.
     */
    bool is_available() const;

    /**
     * @brief Check whether active interception is currently enabled.
     *
     * @return `true` when `active_` is enabled and the hook is installed.
     */
    bool is_active() const;

  private:
    /**
     * @brief Query current physical modifier states from Win32 `GetAsyncKeyState`.
     *
     * @return Combined `SDL_KMOD_*` modifier bitmask.
     */
    static uint16_t query_win32_modifiers();

    /**
     * @brief Check whether `hwnd_` is valid, foreground, and not minimized.
     *
     * @return `true` when the SDL player window is eligible to capture system keys.
     */
    bool is_hwnd_eligible() const;

    /**
     * @brief Win32 `WH_KEYBOARD_LL` callback trampoline.
     *
     * @param n_code Hook code passed by Windows.
     * @param w_param Win32 keyboard message identifier.
     * @param l_param Pointer to `KBDLLHOOKSTRUCT`.
     * @return `1` to swallow the event from Windows, or result of `CallNextHookEx`.
     */
    static LRESULT CALLBACK hook_proc(int n_code, WPARAM w_param, LPARAM l_param);

    HHOOK hook_ = nullptr;  ///< Installed `WH_KEYBOARD_LL` handle.
    HWND hwnd_ = nullptr;  ///< SDL3 player window handle used for foreground/iconic checks.
    bool active_ = false;  ///< `true` when `captureSystemKeys` and session state allow interception.
    WindowsKeyCaptureState state_;  ///< Deterministic modifier & swallowed-key tracker.
    WindowsCapturedKeyRingBuffer queue_;  ///< Lock-free main-thread event buffer.
  };

}  // namespace sidelantern::player

#endif  // defined(_WIN32)
