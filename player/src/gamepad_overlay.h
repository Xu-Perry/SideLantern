/**
 * @file player/src/gamepad_overlay.h
 * @brief In-window dark-glass gamepad settings overlay, navigation state machine, and gamepad mouse mode.
 */
#pragma once

#include <chrono>
#include <cstdint>
#include <SDL3/SDL.h>
#include <string>
#include <vector>

namespace sidelantern::player {

  /**
   * @brief Interactive items displayed in the in-window gamepad settings menu.
   */
  enum class GamepadOverlayItem {
    QuitStream = 0,  ///< Disconnect and exit cleanly back to launcher (top item for 1-click A exit).
    ToggleStatsHud,  ///< Toggle the on-screen performance HUD overlay.
    ToggleMic,  ///< Toggle microphone mute or manual capture.
    ToggleGamepadMouse,  ///< Toggle optional right-stick mouse emulation + RT/LT click.
    Resume,  ///< Close the overlay menu and resume streaming control.
  };

  /**
   * @brief Action returned by `GamepadOverlayController` after handling an input event.
   */
  enum class GamepadOverlayAction {
    None,  ///< No external action needed (menu selection moved or event ignored).
    Close,  ///< Dismiss the overlay and resume forwarding gamepad input to the host.
    QuitStream,  ///< Disconnect and exit the player cleanly.
    ToggleStatsHud,  ///< Toggle `show_stats_overlay_`.
    ToggleMic,  ///< Toggle microphone mute/manual capture.
    ToggleGamepadMouse,  ///< Toggle right-stick mouse emulation mode.
  };

  /**
   * @brief Dynamic display state feeding labels and footer telemetry inside the overlay menu.
   */
  struct GamepadOverlaySnapshot {
    bool stats_hud_enabled = false;  ///< Current performance HUD visibility.
    bool mic_supported = false;  ///< Whether the host advertises `/sidelantern/v1/mic`.
    bool mic_active = false;  ///< `true` when mic is capturing or ready (not muted/off).
    bool mic_muted = false;  ///< `true` when mic is explicitly muted.
    bool gamepad_mouse_enabled = false;  ///< `true` when right-stick cursor emulation is active.
    int width = 0;  ///< Active video width in pixels.
    int height = 0;  ///< Active video height in pixels.
    double fps = 0.0;  ///< Active decoded FPS.
    uint32_t rtt_ms = 0;  ///< Estimated round-trip latency in milliseconds.
    std::string codec_label = "H.264";  ///< Active video codec label.
    bool hardware_decode = false;  ///< `true` when hardware decoding is active.
  };

  /**
   * @brief Pure testable state machine driving the in-window gamepad settings overlay.
   */
  class GamepadOverlayController {
  public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    static constexpr int kItemCount = 5;  ///< Total interactive menu entries.
    static constexpr int16_t kStickDeadzone = 18000;  ///< Left-stick Y threshold (~55%) for menu navigation.
    static constexpr auto kInitialRepeatDelay = std::chrono::milliseconds(360);  ///< Initial hold delay before repeat.
    static constexpr auto kRepeatInterval = std::chrono::milliseconds(140);  ///< Repeat rate while stick is held.

    /**
     * @brief Report whether the overlay menu is currently open.
     */
    bool is_open() const {
      return open_;
    }

    /**
     * @brief Return the currently highlighted menu index in `[0, kItemCount)`.
     */
    int selected_index() const {
      return selected_index_;
    }

    /**
     * @brief Return the currently highlighted `GamepadOverlayItem`.
     */
    GamepadOverlayItem selected_item() const {
      return static_cast<GamepadOverlayItem>(selected_index_);
    }

    /**
     * @brief Open the overlay menu and reset selection to `QuitStream` (top item).
     */
    void open();

    /**
     * @brief Close the overlay menu and clear any stick-repeat state.
     */
    void close();

    /**
     * @brief Toggle overlay open/closed state.
     */
    void toggle();

    /**
     * @brief Process a gamepad button event while the overlay is open.
     *
     * @param button SDL gamepad button identifier.
     * @param is_down `true` on button press, `false` on release.
     * @return Resulting `GamepadOverlayAction`.
     */
    GamepadOverlayAction on_button_event(SDL_GamepadButton button, bool is_down);

    /**
     * @brief Process a left-stick Y axis update with deadzone and repeat timing.
     *
     * @param axis SDL gamepad axis identifier.
     * @param value Raw signed 16-bit axis position (`-32768..32767`).
     * @param now Monotonic timestamp.
     * @return `true` if the highlighted selection moved.
     */
    bool on_axis_event(SDL_GamepadAxis axis, int16_t value, TimePoint now);

    /**
     * @brief Advance stick hold repeat timer when no new axis event arrived.
     *
     * @param now Monotonic timestamp.
     * @return `true` if the highlighted selection moved.
     */
    bool tick(TimePoint now);

    /**
     * @brief Format the label string for one interactive menu item.
     *
     * @param item Target menu item.
     * @param snap Current live state snapshot.
     * @return Uppercase ASCII label matching the 5x7 bitmap font.
     */
    static std::string format_item_label(GamepadOverlayItem item, const GamepadOverlaySnapshot &snap);

    /**
     * @brief Format the concise non-interactive status footer line.
     *
     * @param snap Current live state snapshot.
     * @return Uppercase ASCII status summary string.
     */
    static std::string format_status_footer(const GamepadOverlaySnapshot &snap);

  private:
    void move_selection(int delta);

    bool open_ = false;  ///< `true` when the menu intercepts all gamepad input.
    int selected_index_ = 0;  ///< Highlighted menu row (`0` = `QuitStream`).
    int stick_dir_ = 0;  ///< Current held left-stick vertical direction (`-1`, `0`, `+1`).
    TimePoint next_repeat_at_ {};  ///< Earliest timestamp for the next stick repeat step.
  };

  /**
   * @brief Optional right-stick mouse cursor + RT/LT click emulation state for handhelds.
   */
  class GamepadMouseState {
  public:
    static constexpr int16_t kStickDeadzone = 6000;  ///< Right-stick deadzone to eliminate drift.
    static constexpr float kMaxSpeedPxPerSec = 900.0f;  ///< Maximum cursor speed at full stick deflection.
    static constexpr uint8_t kTriggerPressThreshold = 110;  ///< Trigger byte `[0..255]` press threshold.
    static constexpr uint8_t kTriggerReleaseThreshold = 70;  ///< Trigger byte `[0..255]` release threshold (hysteresis).

    /**
     * @brief Enable or disable gamepad mouse emulation.
     */
    void set_enabled(bool enabled);

    /**
     * @brief Report whether gamepad mouse emulation is currently active.
     */
    bool is_enabled() const {
      return enabled_;
    }

    /**
     * @brief Update current right-stick position (`-32768..32767`, SDL Y down-positive).
     */
    void set_stick(int16_t rx, int16_t ry);

    /**
     * @brief Update only right-stick X axis (`-32768..32767`).
     */
    void set_stick_x(int16_t rx) {
      rx_ = rx;
    }

    /**
     * @brief Update only right-stick Y axis (`-32768..32767`, SDL Y down-positive).
     */
    void set_stick_y(int16_t ry) {
      ry_ = ry;
    }

    /**
     * @brief Update left/right trigger state and report any mouse button press/release edges.
     *
     * @param left_trigger Normalized LT `[0..255]` (maps to right click).
     * @param right_trigger Normalized RT `[0..255]` (maps to left click).
     * @param left_click_changed Output: `-1` release, `0` unchanged, `+1` press.
     * @param right_click_changed Output: `-1` release, `0` unchanged, `+1` press.
     */
    void update_triggers(
      uint8_t left_trigger,
      uint8_t right_trigger,
      int &left_click_changed,
      int &right_click_changed
    );

    /**
     * @brief Advance cursor accumulation over `dt_sec` and emit integer `(dx, dy)` deltas.
     *
     * @param dt_sec Elapsed seconds since last tick (clamped to `[0, 0.1]`).
     * @param dx_out Receives integer horizontal delta (positive = right).
     * @param dy_out Receives integer vertical delta (positive = down).
     * @return `true` when non-zero movement was produced.
     */
    bool step_cursor(float dt_sec, int &dx_out, int &dy_out);

    /**
     * @brief Report whether the emulated left mouse button (RT) is currently held.
     */
    bool left_button_down() const {
      return left_down_;
    }

    /**
     * @brief Report whether the emulated right mouse button (LT) is currently held.
     */
    bool right_button_down() const {
      return right_down_;
    }

    /**
     * @brief Reset stick, accumulators, and button states without changing `is_enabled()`.
     */
    void reset_motion();

  private:
    bool enabled_ = false;  ///< `true` when right-stick mouse emulation is enabled.
    int16_t rx_ = 0;  ///< Cached right-stick X axis.
    int16_t ry_ = 0;  ///< Cached right-stick Y axis (down-positive).
    float acc_x_ = 0.0f;  ///< Sub-pixel X delta accumulator.
    float acc_y_ = 0.0f;  ///< Sub-pixel Y delta accumulator.
    bool left_down_ = false;  ///< Emulated left mouse button state (RT).
    bool right_down_ = false;  ///< Emulated right mouse button state (LT).
  };

  /**
   * @brief Cached RGBA32 sRGB dark-glass SDL3 renderer for the in-window gamepad settings overlay.
   */
  class GamepadOverlayCache {
  public:
    /**
     * @brief Construct an empty overlay texture cache.
     */
    GamepadOverlayCache() = default;

    /**
     * @brief Destroy the cache and release its cached `SDL_Texture`.
     */
    ~GamepadOverlayCache();

    GamepadOverlayCache(const GamepadOverlayCache &) = delete;
    GamepadOverlayCache &operator=(const GamepadOverlayCache &) = delete;

    /**
     * @brief Render the dimmed backdrop and dark-glass settings menu onto `renderer`.
     *
     * @param renderer Active SDL3 renderer.
     * @param output_w Render output width in pixels.
     * @param output_h Render output height in pixels.
     * @param selected_index Highlighted menu item index in `[0, GamepadOverlayController::kItemCount)`.
     * @param snap Current live state snapshot for labels and status footer.
     */
    void render(
      SDL_Renderer *renderer,
      int output_w,
      int output_h,
      int selected_index,
      const GamepadOverlaySnapshot &snap
    );

    /**
     * @brief Destroy the cached `SDL_Texture` strictly before destroying `SDL_Renderer`.
     */
    void reset();

    /**
     * @brief Return the cumulative number of panel texture rebuilds (for diagnostics/tests).
     */
    uint64_t rebuild_count() const {
      return rebuild_count_;
    }

  private:
    SDL_Renderer *renderer_ = nullptr;  ///< Owning SDL3 renderer.
    SDL_Texture *texture_ = nullptr;  ///< Cached sRGB RGBA32 panel texture.
    int panel_w_ = 0;  ///< Cached panel width in pixels.
    int panel_h_ = 0;  ///< Cached panel height in pixels.
    int scale_ = 0;  ///< Cached bitmap glyph integer scale.
    int cached_selected_ = -1;  ///< Last rendered selected index.
    std::vector<std::string> cached_lines_;  ///< Last rendered item & footer lines.
    uint64_t rebuild_count_ = 0;  ///< Total texture rebuilds performed.
  };

}  // namespace sidelantern::player
