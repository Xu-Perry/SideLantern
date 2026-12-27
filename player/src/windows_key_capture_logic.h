/**
 * @file player/src/windows_key_capture_logic.h
 * @brief Cross-platform testable Windows WH_KEYBOARD_LL mapping, interception policy, and state machine.
 */
#pragma once

#include "input_map.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <SDL3/SDL.h>

namespace sidelantern::player {

  /// Portable mirror of Win32 `WM_KEYDOWN`.
  inline constexpr uint32_t kWinMsgKeyDown = 0x0100U;
  /// Portable mirror of Win32 `WM_KEYUP`.
  inline constexpr uint32_t kWinMsgKeyUp = 0x0101U;
  /// Portable mirror of Win32 `WM_SYSKEYDOWN`.
  inline constexpr uint32_t kWinMsgSysKeyDown = 0x0104U;
  /// Portable mirror of Win32 `WM_SYSKEYUP`.
  inline constexpr uint32_t kWinMsgSysKeyUp = 0x0105U;

  /// Portable mirror of Win32 `LLKHF_EXTENDED`.
  inline constexpr uint32_t kWinLlkhfExtended = 0x01U;
  /// Portable mirror of Win32 `LLKHF_LOWER_IL_INJECTED`.
  inline constexpr uint32_t kWinLlkhfLowerIlInjected = 0x02U;
  /// Portable mirror of Win32 `LLKHF_INJECTED`.
  inline constexpr uint32_t kWinLlkhfInjected = 0x10U;
  /// Portable mirror of Win32 `LLKHF_ALTDOWN`.
  inline constexpr uint32_t kWinLlkhfAltDown = 0x20U;
  /// Portable mirror of Win32 `LLKHF_UP`.
  inline constexpr uint32_t kWinLlkhfUp = 0x80U;

  /// Portable mirror of Win32 `VK_TAB`.
  inline constexpr uint32_t kWinVkTab = 0x09U;
  /// Portable mirror of Win32 `VK_RETURN`.
  inline constexpr uint32_t kWinVkReturn = 0x0DU;
  /// Portable mirror of Win32 `VK_SHIFT`.
  inline constexpr uint32_t kWinVkShift = 0x10U;
  /// Portable mirror of Win32 `VK_CONTROL`.
  inline constexpr uint32_t kWinVkControl = 0x11U;
  /// Portable mirror of Win32 `VK_MENU`.
  inline constexpr uint32_t kWinVkMenu = 0x12U;
  /// Portable mirror of Win32 `VK_ESCAPE`.
  inline constexpr uint32_t kWinVkEscape = 0x1BU;
  /// Portable mirror of Win32 `VK_SPACE`.
  inline constexpr uint32_t kWinVkSpace = 0x20U;
  /// Portable mirror of Win32 `VK_SNAPSHOT` (PrintScreen).
  inline constexpr uint32_t kWinVkSnapshot = 0x2CU;
  /// Portable mirror of Win32 `VK_LWIN`.
  inline constexpr uint32_t kWinVkLWin = 0x5BU;
  /// Portable mirror of Win32 `VK_RWIN`.
  inline constexpr uint32_t kWinVkRWin = 0x5CU;
  /// Portable mirror of Win32 `VK_APPS`.
  inline constexpr uint32_t kWinVkApps = 0x5DU;
  /// Portable mirror of Win32 `VK_F4`.
  inline constexpr uint32_t kWinVkF4 = 0x73U;
  /// Portable mirror of Win32 `VK_LSHIFT`.
  inline constexpr uint32_t kWinVkLShift = 0xA0U;
  /// Portable mirror of Win32 `VK_RSHIFT`.
  inline constexpr uint32_t kWinVkRShift = 0xA1U;
  /// Portable mirror of Win32 `VK_LCONTROL`.
  inline constexpr uint32_t kWinVkLControl = 0xA2U;
  /// Portable mirror of Win32 `VK_RCONTROL`.
  inline constexpr uint32_t kWinVkRControl = 0xA3U;
  /// Portable mirror of Win32 `VK_LMENU`.
  inline constexpr uint32_t kWinVkLMenu = 0xA4U;
  /// Portable mirror of Win32 `VK_RMENU`.
  inline constexpr uint32_t kWinVkRMenu = 0xA5U;

  /// Action emitted for a key event intercepted by the Windows `WH_KEYBOARD_LL` hook.
  enum class WindowsCapturedKeyAction : uint8_t {
    Down = 0,  ///< Physical key pressed and swallowed from Windows.
    Up = 1,  ///< Physical key released and swallowed from Windows.
  };

  /// Raw low-level Windows keyboard event fields copied from `KBDLLHOOKSTRUCT`.
  struct WindowsRawKeyEvent {
    uint32_t msg = 0;  ///< Win32 message (`WM_KEYDOWN`, `WM_KEYUP`, `WM_SYSKEYDOWN`, `WM_SYSKEYUP`).
    uint32_t vk_code = 0;  ///< Win32 virtual-key code (`KBDLLHOOKSTRUCT::vkCode`).
    uint32_t scan_code = 0;  ///< Hardware scan code (`KBDLLHOOKSTRUCT::scanCode`).
    uint32_t flags = 0;  ///< Hook flags (`KBDLLHOOKSTRUCT::flags`, e.g. `LLKHF_EXTENDED`, `LLKHF_UP`).
  };

  /// Intercepted key event queued for dispatch to `PlayerApp` on the SDL main thread.
  struct WindowsCapturedKeyEvent {
    SDL_Scancode scancode = SDL_SCANCODE_UNKNOWN;  ///< Mapped SDL physical key scancode.
    WindowsCapturedKeyAction action = WindowsCapturedKeyAction::Down;  ///< Key transition action.
    uint16_t sdl_mod = 0;  ///< Active `SDL_KMOD_*` bitmask tracked by the hook state machine.
  };

  /// Decision returned by `WindowsKeyCaptureState::process_event()`.
  struct WindowsHookDecision {
    bool swallow = false;  ///< `true` to return `1` from `WH_KEYBOARD_LL`, `false` to call `CallNextHookEx`.
    bool emit = false;  ///< `true` when `event` must be dispatched to `PlayerApp`.
    WindowsCapturedKeyEvent event {};  ///< Payload valid only when `emit` is `true`.
  };

  /**
   * @brief Determine whether Windows `WH_KEYBOARD_LL` interception should be active right now.
   *
   * @param enabled `true` when `captureSystemKeys` is enabled.
   * @param streaming `true` when the Moonlight session is actively streaming.
   * @param has_hwnd `true` when the SDL window exposes a valid Win32 `HWND`.
   * @param is_foreground `true` when `GetForegroundWindow() == hwnd`.
   * @param is_minimized `true` when `IsIconic(hwnd)` reports the window is minimized.
   * @return `true` when system shortcuts should be intercepted by the hook.
   */
  inline bool windows_should_capture_system_keys(
    bool enabled,
    bool streaming,
    bool has_hwnd,
    bool is_foreground,
    bool is_minimized
  ) {
    return enabled && streaming && has_hwnd && is_foreground && !is_minimized;
  }

  /**
   * @brief Determine whether a Windows `WH_KEYBOARD_LL` message represents a key-up transition.
   *
   * @param msg Win32 hook `wParam` message identifier.
   * @param flags Win32 `KBDLLHOOKSTRUCT::flags`.
   * @return `true` for key release, `false` for key press.
   */
  inline bool is_windows_key_up_message(uint32_t msg, uint32_t flags) {
    return msg == kWinMsgKeyUp || msg == kWinMsgSysKeyUp || (flags & kWinLlkhfUp) != 0;
  }

  /**
   * @brief Check whether a Win32 hook message is one of the four keyboard transition messages.
   *
   * @param msg Win32 hook `wParam` message identifier.
   * @return `true` for `WM_KEYDOWN`, `WM_KEYUP`, `WM_SYSKEYDOWN`, or `WM_SYSKEYUP`.
   */
  inline bool is_windows_key_message(uint32_t msg) {
    return msg == kWinMsgKeyDown || msg == kWinMsgKeyUp || msg == kWinMsgSysKeyDown || msg == kWinMsgSysKeyUp;
  }

  /**
   * @brief Map a Win32 virtual-key code (plus scan code and extended flag) to an `SDL_Scancode`.
   *
   * Distinguishes left/right modifiers, keypad Enter vs main Enter, and rejects invalid/zero
   * or `VK_PACKET` (0xE7) codes by returning `SDL_SCANCODE_UNKNOWN`.
   *
   * @param vk_code Win32 virtual-key code.
   * @param scan_code Hardware scan code (used to disambiguate generic `VK_SHIFT`).
   * @param extended `true` when `LLKHF_EXTENDED` is set.
   * @return Matching `SDL_Scancode`, or `SDL_SCANCODE_UNKNOWN` if unmapped.
   */
  inline SDL_Scancode windows_vk_to_sdl_scancode(uint32_t vk_code, uint32_t scan_code, bool extended) {
    if (vk_code == 0 || vk_code == 0xE7U || vk_code == 0xFFU) {
      return SDL_SCANCODE_UNKNOWN;
    }

    // Letters A-Z (0x41 - 0x5A)
    if (vk_code >= 0x41U && vk_code <= 0x5AU) {
      return static_cast<SDL_Scancode>(static_cast<int>(SDL_SCANCODE_A) + static_cast<int>(vk_code - 0x41U));
    }

    // Top-row digits 1-9 (0x31 - 0x39) and 0 (0x30)
    if (vk_code >= 0x31U && vk_code <= 0x39U) {
      return static_cast<SDL_Scancode>(static_cast<int>(SDL_SCANCODE_1) + static_cast<int>(vk_code - 0x31U));
    }
    if (vk_code == 0x30U) {
      return SDL_SCANCODE_0;
    }

    // Function keys F1-F12 (0x70 - 0x7B) and F13-F24 (0x7C - 0x87)
    if (vk_code >= 0x70U && vk_code <= 0x7BU) {
      return static_cast<SDL_Scancode>(static_cast<int>(SDL_SCANCODE_F1) + static_cast<int>(vk_code - 0x70U));
    }
    if (vk_code >= 0x7CU && vk_code <= 0x87U) {
      return static_cast<SDL_Scancode>(static_cast<int>(SDL_SCANCODE_F13) + static_cast<int>(vk_code - 0x7CU));
    }

    // Numpad digits 1-9 (0x61 - 0x69) and 0 (0x60)
    if (vk_code >= 0x61U && vk_code <= 0x69U) {
      return static_cast<SDL_Scancode>(static_cast<int>(SDL_SCANCODE_KP_1) + static_cast<int>(vk_code - 0x61U));
    }
    if (vk_code == 0x60U) {
      return SDL_SCANCODE_KP_0;
    }

    switch (vk_code) {
      case kWinVkReturn:
        return extended ? SDL_SCANCODE_KP_ENTER : SDL_SCANCODE_RETURN;
      case kWinVkEscape:
        return SDL_SCANCODE_ESCAPE;
      case 0x08U:  // VK_BACK
        return SDL_SCANCODE_BACKSPACE;
      case kWinVkTab:
        return SDL_SCANCODE_TAB;
      case kWinVkSpace:
        return SDL_SCANCODE_SPACE;

      // OEM punctuation (US layout matching input_map.cpp)
      case 0xBDU:  // VK_OEM_MINUS
        return SDL_SCANCODE_MINUS;
      case 0xBBU:  // VK_OEM_PLUS
        return SDL_SCANCODE_EQUALS;
      case 0xDBU:  // VK_OEM_4
        return SDL_SCANCODE_LEFTBRACKET;
      case 0xDDU:  // VK_OEM_6
        return SDL_SCANCODE_RIGHTBRACKET;
      case 0xDCU:  // VK_OEM_5
        return SDL_SCANCODE_BACKSLASH;
      case 0xBAU:  // VK_OEM_1
        return SDL_SCANCODE_SEMICOLON;
      case 0xDEU:  // VK_OEM_7
        return SDL_SCANCODE_APOSTROPHE;
      case 0xC0U:  // VK_OEM_3
        return SDL_SCANCODE_GRAVE;
      case 0xBCU:  // VK_OEM_COMMA
        return SDL_SCANCODE_COMMA;
      case 0xBEU:  // VK_OEM_PERIOD
        return SDL_SCANCODE_PERIOD;
      case 0xBFU:  // VK_OEM_2
        return SDL_SCANCODE_SLASH;
      case 0xE2U:  // VK_OEM_102
        return SDL_SCANCODE_NONUSBACKSLASH;

      // Lock & system keys
      case 0x14U:  // VK_CAPITAL
        return SDL_SCANCODE_CAPSLOCK;
      case kWinVkSnapshot:
        return SDL_SCANCODE_PRINTSCREEN;
      case 0x91U:  // VK_SCROLL
        return SDL_SCANCODE_SCROLLLOCK;
      case 0x13U:  // VK_PAUSE
        return SDL_SCANCODE_PAUSE;
      case 0x90U:  // VK_NUMLOCK
        return SDL_SCANCODE_NUMLOCKCLEAR;

      // Navigation cluster
      case 0x2DU:  // VK_INSERT
        return SDL_SCANCODE_INSERT;
      case 0x24U:  // VK_HOME
        return SDL_SCANCODE_HOME;
      case 0x21U:  // VK_PRIOR
        return SDL_SCANCODE_PAGEUP;
      case 0x2EU:  // VK_DELETE
        return SDL_SCANCODE_DELETE;
      case 0x23U:  // VK_END
        return SDL_SCANCODE_END;
      case 0x22U:  // VK_NEXT
        return SDL_SCANCODE_PAGEDOWN;
      case 0x27U:  // VK_RIGHT
        return SDL_SCANCODE_RIGHT;
      case 0x25U:  // VK_LEFT
        return SDL_SCANCODE_LEFT;
      case 0x28U:  // VK_DOWN
        return SDL_SCANCODE_DOWN;
      case 0x26U:  // VK_UP
        return SDL_SCANCODE_UP;

      // Numpad operators
      case 0x6FU:  // VK_DIVIDE
        return SDL_SCANCODE_KP_DIVIDE;
      case 0x6AU:  // VK_MULTIPLY
        return SDL_SCANCODE_KP_MULTIPLY;
      case 0x6DU:  // VK_SUBTRACT
        return SDL_SCANCODE_KP_MINUS;
      case 0x6BU:  // VK_ADD
        return SDL_SCANCODE_KP_PLUS;
      case 0x6EU:  // VK_DECIMAL
        return SDL_SCANCODE_KP_PERIOD;

      // Modifiers & menu
      case kWinVkShift:
        return (scan_code == 0x36U) ? SDL_SCANCODE_RSHIFT : SDL_SCANCODE_LSHIFT;
      case kWinVkLShift:
        return SDL_SCANCODE_LSHIFT;
      case kWinVkRShift:
        return SDL_SCANCODE_RSHIFT;
      case kWinVkControl:
        return extended ? SDL_SCANCODE_RCTRL : SDL_SCANCODE_LCTRL;
      case kWinVkLControl:
        return SDL_SCANCODE_LCTRL;
      case kWinVkRControl:
        return SDL_SCANCODE_RCTRL;
      case kWinVkMenu:
        return extended ? SDL_SCANCODE_RALT : SDL_SCANCODE_LALT;
      case kWinVkLMenu:
        return SDL_SCANCODE_LALT;
      case kWinVkRMenu:
        return SDL_SCANCODE_RALT;
      case kWinVkLWin:
        return SDL_SCANCODE_LGUI;
      case kWinVkRWin:
        return SDL_SCANCODE_RGUI;
      case kWinVkApps:
        return SDL_SCANCODE_APPLICATION;

      // Media / volume
      case 0xADU:  // VK_VOLUME_MUTE
        return SDL_SCANCODE_MUTE;
      case 0xAEU:  // VK_VOLUME_DOWN
        return SDL_SCANCODE_VOLUMEDOWN;
      case 0xAFU:  // VK_VOLUME_UP
        return SDL_SCANCODE_VOLUMEUP;
      case 0xB0U:  // VK_MEDIA_NEXT_TRACK
        return SDL_SCANCODE_MEDIA_NEXT_TRACK;
      case 0xB1U:  // VK_MEDIA_PREV_TRACK
        return SDL_SCANCODE_MEDIA_PREVIOUS_TRACK;
      case 0xB2U:  // VK_MEDIA_STOP
        return SDL_SCANCODE_MEDIA_STOP;
      case 0xB3U:  // VK_MEDIA_PLAY_PAUSE
        return SDL_SCANCODE_MEDIA_PLAY_PAUSE;

      default:
        return SDL_SCANCODE_UNKNOWN;
    }
  }

  /**
   * @brief Return the `SDL_KMOD_*` single-side bit for a modifier scancode, or `0` otherwise.
   *
   * @param scancode Physical SDL scancode.
   * @return Matching `SDL_KMOD_*` bit, or `0` for non-modifiers.
   */
  inline uint16_t windows_modifier_bit(SDL_Scancode scancode) {
    switch (scancode) {
      case SDL_SCANCODE_LSHIFT:
        return SDL_KMOD_LSHIFT;
      case SDL_SCANCODE_RSHIFT:
        return SDL_KMOD_RSHIFT;
      case SDL_SCANCODE_LCTRL:
        return SDL_KMOD_LCTRL;
      case SDL_SCANCODE_RCTRL:
        return SDL_KMOD_RCTRL;
      case SDL_SCANCODE_LALT:
        return SDL_KMOD_LALT;
      case SDL_SCANCODE_RALT:
        return SDL_KMOD_RALT;
      case SDL_SCANCODE_LGUI:
        return SDL_KMOD_LGUI;
      case SDL_SCANCODE_RGUI:
        return SDL_KMOD_RGUI;
      default:
        return 0;
    }
  }

  /**
   * @brief Decide whether a key press should be intercepted by the Windows `WH_KEYBOARD_LL` hook.
   *
   * SideLantern's own local escape hotkeys (`Ctrl+Alt+Shift+{Q,Z,F,S,M}`) always pass through.
   * When `Win` is held, all non-modifier, non-hotkey keys are intercepted through the hook so
   * `Win+C`, `Win+V`, `Win+Tab`, `Win+L`, `Win+Shift+S`, etc. never leak to Windows shell and
   * always carry accurate `MODIFIER_META` in exact press/release order.
   *
   * @param scancode Physical SDL scancode of the key.
   * @param effective_mod Combined active `SDL_KMOD_*` bitmask (including `LLKHF_ALTDOWN`).
   * @return `true` if the hook should swallow and forward the key, `false` to pass through.
   */
  inline bool should_windows_hook_intercept_key(SDL_Scancode scancode, uint16_t effective_mod) {
    if (scancode == SDL_SCANCODE_UNKNOWN) {
      return false;
    }

    // Never swallow SideLantern's built-in Ctrl+Alt+Shift+{Q,Z,F,S,M} escape hotkeys.
    if (detect_local_hotkey(scancode, effective_mod) != LocalHotkey::None) {
      return false;
    }

    // Always intercept Left/Right Win keys.
    if (scancode == SDL_SCANCODE_LGUI || scancode == SDL_SCANCODE_RGUI) {
      return true;
    }

    // Let Ctrl/Shift/Alt pass through so Windows & SDL retain accurate modifier state for
    // normal shortcuts and local escape hotkeys.
    if (windows_modifier_bit(scancode) != 0) {
      return false;
    }

    // While either Win key is held (and swallowed from Windows), every chord key must travel
    // through the same deterministic hook pipeline so MODIFIER_META and ordering are exact.
    if ((effective_mod & SDL_KMOD_GUI) != 0) {
      return true;
    }

    // Intercept OS-reserved Alt chords (Alt+Tab, Alt+Esc, Alt+Space, Alt+F4).
    if ((effective_mod & SDL_KMOD_ALT) != 0) {
      if (scancode == SDL_SCANCODE_TAB ||
          scancode == SDL_SCANCODE_ESCAPE ||
          scancode == SDL_SCANCODE_SPACE ||
          scancode == SDL_SCANCODE_F4) {
        return true;
      }
    }

    // Intercept Ctrl+Esc (Windows Start Menu).
    if ((effective_mod & SDL_KMOD_CTRL) != 0 && scancode == SDL_SCANCODE_ESCAPE) {
      return true;
    }

    // Intercept PrintScreen so Windows Snipping/Screenshot does not steal the key.
    if (scancode == SDL_SCANCODE_PRINTSCREEN) {
      return true;
    }

    return false;
  }

  /**
   * @brief Single-threaded deterministic state machine for Windows `WH_KEYBOARD_LL` interception.
   *
   * Tracks active modifiers, swallowed scancodes, and passed-through scancodes so every swallowed
   * key produces exactly one `Down` and one matching `Up` event with zero duplicates and zero
   * stuck keys even when modifiers are released before the chord key or a key was already held
   * before `Win` was pressed.
   *
   * Because we never synthesize local Win32 input via `SendInput`, `LLKHF_INJECTED` events do not
   * create a feedback loop and are processed normally so virtual keyboards and remappers work.
   */
  class WindowsKeyCaptureState {
  public:
    /// Number of SDL scancode slots tracked (covers all `SDL_SCANCODE_COUNT` values up to 512).
    static constexpr size_t kMaxScancodes = 512;

    /**
     * @brief Reset all tracked modifiers, swallowed keys, and passed-through keys.
     *
     * @param initial_modifiers Optional modifier mask seeded from `GetAsyncKeyState` on activation.
     */
    void reset(uint16_t initial_modifiers = 0) {
      tracked_modifiers_ = initial_modifiers;
      swallowed_.fill(false);
      passed_down_.fill(false);
    }

    /**
     * @brief Return the currently tracked `SDL_KMOD_*` modifier bitmask.
     *
     * @return Active modifier bitmask.
     */
    uint16_t tracked_modifiers() const {
      return tracked_modifiers_;
    }

    /**
     * @brief Return whether a scancode is currently held down via hook interception.
     *
     * @param scancode Physical SDL scancode to inspect.
     * @return `true` if swallowed and not yet released.
     */
    bool is_swallowed(SDL_Scancode scancode) const {
      const size_t idx = static_cast<size_t>(scancode);
      return scancode > SDL_SCANCODE_UNKNOWN && idx < kMaxScancodes && swallowed_[idx];
    }

    /**
     * @brief Check whether any scancode is currently tracked as swallowed.
     *
     * @return `true` if at least one swallowed key has not yet received its `Up`.
     */
    bool has_swallowed_keys() const {
      for (const bool held : swallowed_) {
        if (held) {
          return true;
        }
      }
      return false;
    }

    /**
     * @brief Process one raw Windows `WH_KEYBOARD_LL` event and decide whether to swallow/emit it.
     *
     * @param raw Event fields extracted from `wParam` and `KBDLLHOOKSTRUCT`.
     * @param capture_active `true` when window focus, streaming, and `captureSystemKeys` allow capture.
     * @return Decision specifying whether to swallow from Windows and whether to emit to `PlayerApp`.
     */
    WindowsHookDecision process_event(const WindowsRawKeyEvent &raw, bool capture_active) {
      WindowsHookDecision decision {};
      if (!is_windows_key_message(raw.msg)) {
        return decision;
      }

      const bool extended = (raw.flags & kWinLlkhfExtended) != 0;
      const SDL_Scancode scancode = windows_vk_to_sdl_scancode(raw.vk_code, raw.scan_code, extended);
      if (scancode == SDL_SCANCODE_UNKNOWN) {
        return decision;
      }

      const size_t idx = static_cast<size_t>(scancode);
      if (idx >= kMaxScancodes) {
        return decision;
      }

      const bool is_up = is_windows_key_up_message(raw.msg, raw.flags);
      const uint16_t mod_bit = windows_modifier_bit(scancode);

      // Always keep modifier tracking in sync with real transitions.
      if (mod_bit != 0) {
        if (is_up) {
          tracked_modifiers_ = static_cast<uint16_t>(tracked_modifiers_ & ~mod_bit);
        } else {
          tracked_modifiers_ = static_cast<uint16_t>(tracked_modifiers_ | mod_bit);
        }
      }

      // Compute effective modifier state (augmenting Alt if Windows explicitly flagged LLKHF_ALTDOWN).
      uint16_t effective_mod = tracked_modifiers_;
      if ((raw.flags & kWinLlkhfAltDown) != 0 && (effective_mod & SDL_KMOD_ALT) == 0) {
        effective_mod = static_cast<uint16_t>(effective_mod | SDL_KMOD_LALT);
      }

      if (is_up) {
        if (swallowed_[idx]) {
          swallowed_[idx] = false;
          decision.swallow = true;
          decision.emit = true;
          decision.event = {scancode, WindowsCapturedKeyAction::Up, effective_mod};
          return decision;
        }
        passed_down_[idx] = false;
        return decision;
      }

      // Key-down transition.
      if (!capture_active) {
        passed_down_[idx] = true;
        return decision;
      }

      // If this key is already swallowed (auto-repeat, e.g. held LWin or held C in Win+C),
      // keep swallowing from Windows without emitting duplicate Down events.
      if (swallowed_[idx]) {
        decision.swallow = true;
        decision.emit = false;
        return decision;
      }

      // Preserve SDL KeyUp ownership if a non-intercepted key was already held down before Win
      // and now emits auto-repeat while Win is held.
      if (passed_down_[idx]) {
        return decision;
      }

      if (!should_windows_hook_intercept_key(scancode, effective_mod)) {
        passed_down_[idx] = true;
        return decision;
      }

      swallowed_[idx] = true;
      decision.swallow = true;
      decision.emit = true;
      decision.event = {scancode, WindowsCapturedKeyAction::Down, effective_mod};
      return decision;
    }

  private:
    uint16_t tracked_modifiers_ = 0;  ///< Bitmask of currently pressed `SDL_KMOD_*` modifiers.
    std::array<bool, kMaxScancodes> swallowed_ {};  ///< Keys whose `Down` was swallowed by the hook.
    std::array<bool, kMaxScancodes> passed_down_ {};  ///< Keys whose `Down` passed through to SDL.
  };

  /**
   * @brief Fixed-capacity, allocation-free ring buffer used by the main-thread `WH_KEYBOARD_LL` hook.
   *
   * `WH_KEYBOARD_LL` executes on the thread that installed it (the SDL main thread) inside the
   * Win32 message pump. Buffering swallowed key transitions here avoids heap allocation, locks,
   * and re-entrant `SDL_PushEvent()` calls inside the hook callback.
   */
  class WindowsCapturedKeyRingBuffer {
  public:
    /// Fixed slot capacity (power of two for fast wraparound; holds 255 queued transitions).
    static constexpr size_t kCapacity = 256;

    /**
     * @brief Append an intercepted key event if space remains.
     *
     * On overflow, latches an internal flag readable via `consume_overflowed()` so the main
     * loop can release all held remote keys and resync hook state cleanly.
     *
     * @param event Captured key event to enqueue.
     * @return `true` if queued, `false` if the ring buffer is full.
     */
    bool push(const WindowsCapturedKeyEvent &event) {
      const size_t next_head = (head_ + 1) % kCapacity;
      if (next_head == tail_) {
        overflowed_ = true;
        return false;
      }
      buffer_[head_] = event;
      head_ = next_head;
      return true;
    }

    /**
     * @brief Remove and return the oldest queued key event.
     *
     * @param out Destination receiving the dequeued event on success.
     * @return `true` if an event was dequeued, `false` when empty.
     */
    bool pop(WindowsCapturedKeyEvent &out) {
      if (tail_ == head_) {
        return false;
      }
      out = buffer_[tail_];
      tail_ = (tail_ + 1) % kCapacity;
      return true;
    }

    /**
     * @brief Return and clear the latched overflow flag.
     *
     * @return `true` if at least one `push()` failed due to a full buffer since last check/clear.
     */
    bool consume_overflowed() {
      const bool was_overflowed = overflowed_;
      overflowed_ = false;
      return was_overflowed;
    }

    /**
     * @brief Discard all queued events and clear any latched overflow flag.
     */
    void clear() {
      head_ = 0;
      tail_ = 0;
      overflowed_ = false;
    }

    /**
     * @brief Report whether the ring buffer currently holds zero events.
     *
     * @return `true` when empty.
     */
    bool empty() const {
      return head_ == tail_;
    }

  private:
    std::array<WindowsCapturedKeyEvent, kCapacity> buffer_ {};  ///< Pre-allocated event storage.
    size_t head_ = 0;  ///< Write index.
    size_t tail_ = 0;  ///< Read index.
    bool overflowed_ = false;  ///< Latched when `push()` drops an event because the ring is full.
  };

  /**
   * @brief Ensure a GUI (`Win`/`Cmd`) key-down is sent before a non-modifier chord key when
   *        SDL reports `SDL_KMOD_GUI` without either `LGUI` or `RGUI` tracked as pressed.
   *
   * @tparam IsPressedFn Callable accepting `SDL_Scancode` and returning `bool`.
   * @tparam PressKeyFn Callable accepting `(SDL_Scancode scancode, uint16_t sdl_mod)`.
   * @param scancode Scancode of the incoming key-down event.
   * @param sdl_mod Active `SDL_KMOD_*` bitmask reported for the event.
   * @param is_pressed Returns `true` if the given scancode is currently held in `pressed_keys_`.
   * @param press_key Emits a key-down transition for the synthesized modifier.
   * @return Synthesized modifier scancode (`SDL_SCANCODE_LGUI` or `SDL_SCANCODE_RGUI`),
   *         or `SDL_SCANCODE_UNKNOWN` if nothing was synthesized.
   */
  template <typename IsPressedFn, typename PressKeyFn>
  SDL_Scancode sync_missing_gui_modifier_down(
    SDL_Scancode scancode,
    uint16_t sdl_mod,
    IsPressedFn &&is_pressed,
    PressKeyFn &&press_key
  ) {
    if (scancode == SDL_SCANCODE_LGUI || scancode == SDL_SCANCODE_RGUI) {
      return SDL_SCANCODE_UNKNOWN;
    }
    if ((sdl_mod & SDL_KMOD_GUI) == 0) {
      return SDL_SCANCODE_UNKNOWN;
    }
    if (is_pressed(SDL_SCANCODE_LGUI) || is_pressed(SDL_SCANCODE_RGUI)) {
      return SDL_SCANCODE_UNKNOWN;
    }
    const SDL_Scancode target =
      ((sdl_mod & SDL_KMOD_RGUI) != 0 && (sdl_mod & SDL_KMOD_LGUI) == 0)
        ? SDL_SCANCODE_RGUI
        : SDL_SCANCODE_LGUI;
    press_key(target, sdl_mod);
    return target;
  }

}  // namespace sidelantern::player
