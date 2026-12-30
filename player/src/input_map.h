/**
 * @file player/src/input_map.h
 * @brief SDL3 keyboard, mouse, hotkey, and gamepad mappings for moonlight-common-c.
 */
#pragma once

#include <cstdint>
#include <Limelight.h>
#include <SDL3/SDL.h>

namespace sidelantern::player {

  /**
   * @brief Windows Virtual-Key mapping for an SDL scancode.
   */
  struct KeyMapping {
    short vk = 0;  ///< Windows Virtual-Key code (`VK_*`), or `0` if unmapped.
    bool extended = false;  ///< Whether the key requires `MODIFIER_EXTENDED` (0xE0 scancode prefix).
  };

  /**
   * @brief Local player hotkeys intercepted before forwarding to the remote host.
   */
  enum class LocalHotkey {
    None,  ///< Not a local hotkey; forward to host.
    Quit,  ///< `Ctrl+Alt+Shift+Q`: disconnect and exit cleanly.
    ToggleGrab,  ///< `Ctrl+Alt+Shift+Z`: toggle mouse/keyboard grab.
    ToggleFullscreen,  ///< `Ctrl+Alt+Shift+F`: toggle fullscreen window mode.
    ToggleStatsOverlay,  ///< `Ctrl+Alt+Shift+S`: toggle on-screen performance overlay HUD.
    ToggleMic,  ///< `Ctrl+Alt+Shift+M`: toggle microphone mute or manual capture.
  };

  /**
   * @brief Map a physical `SDL_Scancode` to its Windows Virtual-Key (`VK_*`) equivalent.
   *
   * @param scancode SDL physical key scancode.
   * @return Populated `KeyMapping` with `vk == 0` when unmapped.
   */
  KeyMapping sdl_scancode_to_vk(SDL_Scancode scancode);

  /**
   * @brief Convert SDL modifier bitmask and extended flag to `moonlight-common-c` modifier flags.
   *
   * @param sdl_mod SDL `SDL_KMOD_*` bitmask.
   * @param extended `true` if the target key is an extended key (`MODIFIER_EXTENDED`).
   * @return Bitmask of `MODIFIER_*` flags.
   */
  char sdl_keymod_to_li_modifiers(uint16_t sdl_mod, bool extended);

  /**
   * @brief Combine SDL event modifiers, live modifier state, and physical Ctrl/Alt/Shift key states.
   *
   * On Windows with IME or Alt-key interception, `ev.key.mod` can miss modifier bits even
   * while the physical Ctrl/Alt/Shift keys are held. Merging physical key state ensures local
   * escape hotkeys (`Ctrl+Alt+Shift+Q/Z/F/S`) always trigger reliably.
   *
   * @param event_mod Modifier bitmask from `SDL_KeyboardEvent::mod`.
   * @param live_mod Modifier bitmask from `SDL_GetModState()`.
   * @param ctrl_down Whether left or right Ctrl physical scancode is currently pressed.
   * @param alt_down Whether left or right Alt physical scancode is currently pressed.
   * @param shift_down Whether left or right Shift physical scancode is currently pressed.
   * @return Combined `SDL_KMOD_*` bitmask suitable for `detect_local_hotkey()`.
   */
  uint16_t combine_physical_modifier_mask(
    uint16_t event_mod,
    uint16_t live_mod,
    bool ctrl_down,
    bool alt_down,
    bool shift_down
  );

  /**
   * @brief Detect built-in `Ctrl+Alt+Shift+<key>` local player hotkeys.
   *
   * @param scancode Pressed key scancode.
   * @param sdl_mod Active SDL `SDL_KMOD_*` modifier bitmask.
   * @return Detected `LocalHotkey`, or `LocalHotkey::None`.
   */
  LocalHotkey detect_local_hotkey(SDL_Scancode scancode, uint16_t sdl_mod);

  /**
   * @brief Map an SDL mouse button constant (`SDL_BUTTON_*`) to a Moonlight `BUTTON_*` constant.
   *
   * @param sdl_button SDL button index.
   * @return Moonlight `BUTTON_*` code, or `0` if unsupported.
   */
  int sdl_mouse_button_to_li(uint8_t sdl_button);

  /**
   * @brief Map an `SDL_GamepadButton` to its Moonlight controller button bitflag.
   *
   * @param button SDL gamepad button enum.
   * @return Moonlight `*_FLAG` bitmask, or `0` if unmapped.
   */
  int sdl_controller_button_to_li_flag(SDL_GamepadButton button);

  /**
   * @brief Event returned by `GamepadChordDetector` when handling a gamepad button transition.
   */
  enum class GamepadChordAction {
    Forward,  ///< Forward button transition normally to the remote host.
    TriggeredOpenOrToggle,  ///< `LB + RB + Back + Start` chord just fired on a rising edge.
    SwallowSuppressed,  ///< Button is suppressed after chord trigger until physically released.
  };

  /**
   * @brief Pure testable detector for the `LB + RB + Back(View) + Start(Menu)` overlay chord.
   *
   * Never binds `SDL_GAMEPAD_BUTTON_GUIDE` (reserved by SteamOS / Xbox Game Bar). Latches once
   * all four chord buttons are simultaneously held and suppresses releases of chord buttons
   * until released so no stale inputs stick on the remote host.
   *
   * Also suppresses `Back + Start` (`View + Menu` / `Option + Start`) combinations and
   * `Back`/`Start` presses while both shoulders (`LB + RB`) are held so staggered chord entry
   * never forwards `BACK_FLAG | PLAY_FLAG` or triggers Sunshine's long-press `BACK -> HOME/Guide`
   * emulation (`XUSB_GAMEPAD_GUIDE` / Xbox Game Bar) on the Windows host.
   */
  class GamepadChordDetector {
  public:
    static constexpr uint32_t kBitLB = (1U << 0);  ///< Bit for Left Shoulder (`LB`).
    static constexpr uint32_t kBitRB = (1U << 1);  ///< Bit for Right Shoulder (`RB`).
    static constexpr uint32_t kBitBack = (1U << 2);  ///< Bit for Back / View / Option.
    static constexpr uint32_t kBitStart = (1U << 3);  ///< Bit for Start / Menu.
    static constexpr uint32_t kShoulderMask = kBitLB | kBitRB;  ///< Both shoulder buttons held.
    static constexpr uint32_t kMenuPairMask = kBitBack | kBitStart;  ///< `Back + Start` (`View + Menu`) pair.
    static constexpr uint32_t kChordMask = kShoulderMask | kMenuPairMask;  ///< Full 4-button overlay chord.

    /**
     * @brief Process a gamepad button press or release.
     *
     * @param button SDL gamepad button identifier.
     * @param is_down `true` on button down, `false` on button up.
     * @return Action indicating whether to forward, swallow, or open/toggle the overlay.
     */
    GamepadChordAction on_button(SDL_GamepadButton button, bool is_down);

    /**
     * @brief Mark all currently held chord buttons as suppressed (e.g. when closing overlay via chord).
     */
    void suppress_held_chord_buttons();

    /**
     * @brief Clear all held, latched, and suppressed chord tracking state.
     */
    void reset();

    /**
     * @brief Report whether chord or `Back + Start` suppression is currently active.
     */
    bool is_suppressing() const;

    /**
     * @brief Return Moonlight button bitflags that must be cleared on the host while suppressed.
     */
    int suppressed_li_button_mask() const;

    /**
     * @brief Report whether the given button is part of the 4-button overlay chord.
     */
    static bool is_chord_button(SDL_GamepadButton button);

    /**
     * @brief Return the bit inside `kChordMask` for `button`, or `0` if not a chord button.
     */
    static uint32_t chord_bit(SDL_GamepadButton button);

  private:
    uint32_t held_mask_ = 0;  ///< Bitmask of currently held chord buttons.
    uint32_t suppressed_mask_ = 0;  ///< Bitmask of chord buttons suppressed until next release.
    bool latched_ = false;  ///< `true` once chord fired until at least one chord button is released.
  };

}  // namespace sidelantern::player
