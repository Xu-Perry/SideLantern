/**
 * @file player/src/gamepad_overlay.h
 * @brief In-stream bilingual glass slide-over sidebar, navigation state machine, gamepad-mouse, and trackpad-mouse.
 */
#pragma once

#include "stream_config.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <SDL3/SDL.h>
#include <string>

namespace sidelantern::player {

  /**
   * @brief Interactive items displayed in the right-edge in-stream settings sidebar.
   */
  enum class GamepadOverlayItem {
    ToggleStatsHud = 0,  ///< Toggle the on-screen performance HUD overlay.
    ToggleMic,  ///< Toggle microphone forwarding mute or manual capture.
    ToggleGamepadMouse,  ///< Toggle gamepad-as-mouse emulation (LS move, RS scroll, A/R2 left, B/L2 right, X middle).
    QuitStream,  ///< Danger action pinned near bottom: disconnect and exit cleanly back to launcher.
  };

  /**
   * @brief Action returned by `GamepadOverlayController` after handling an input event.
   */
  enum class GamepadOverlayAction {
    None,  ///< No external action needed (menu selection moved or event ignored).
    Close,  ///< Dismiss the sidebar and resume forwarding input to the host.
    QuitStream,  ///< Disconnect and exit the player cleanly.
    ToggleStatsHud,  ///< Toggle `show_stats_overlay_`.
    ToggleMic,  ///< Toggle microphone mute/manual capture.
    ToggleGamepadMouse,  ///< Toggle gamepad mouse emulation mode.
  };

  /**
   * @brief Dynamic display state feeding labels, toggle pills, and telemetry header inside the sidebar.
   */
  struct GamepadOverlaySnapshot {
    OverlayLanguage language = OverlayLanguage::ZhCN;  ///< Active UI language (`zh-CN` or `en`).
    bool stats_hud_enabled = false;  ///< Current performance HUD visibility.
    bool mic_supported = false;  ///< Whether the host advertises `/sidelantern/v1/mic`.
    bool mic_active = false;  ///< `true` when mic is capturing or ready (not muted/off).
    bool mic_muted = false;  ///< `true` when mic is explicitly muted.
    bool gamepad_mouse_enabled = false;  ///< `true` when gamepad mouse emulation is active.
    int width = 0;  ///< Active video width in pixels.
    int height = 0;  ///< Active video height in pixels.
    double fps = 0.0;  ///< Active decoded FPS.
    uint32_t rtt_ms = 0;  ///< Estimated round-trip latency in milliseconds.
    std::string codec_label = "H.264";  ///< Active video codec label.
    bool hardware_decode = false;  ///< `true` when hardware decoding is active.
  };

  /**
   * @brief Computed geometry of the right-edge slide-over sidebar for rendering and hit-testing.
   */
  struct GamepadOverlayLayout {
    static constexpr int kHitScrim = -2;  ///< Click landed on the left translucent scrim (close sidebar).
    static constexpr int kHitPanel = -1;  ///< Click landed on non-interactive space inside the sidebar panel.

    SDL_FRect panel_rect {};  ///< Full-height sidebar rect docked flush to the right viewport edge.
    std::array<SDL_FRect, 4> item_rects {};  ///< Bounding boxes for each interactive menu row card.
    float scale = 1.0f;  ///< Viewport-derived UI scale factor (1.0 around 720p/800p).

    /**
     * @brief Hit-test a renderer-coordinate point against the sidebar rows and backdrop scrim.
     *
     * @param x Horizontal coordinate in renderer output pixels.
     * @param y Vertical coordinate in renderer output pixels.
     * @return Item index `[0, 3]`, `kHitPanel` inside the sidebar background, or `kHitScrim` outside.
     */
    int hit_test(float x, float y) const;
  };

  /**
   * @brief Compute the right-edge slide-over sidebar layout for a viewport of size `(output_w, output_h)`.
   *
   * @param output_w Render target width in pixels.
   * @param output_h Render target height in pixels.
   * @return Populated `GamepadOverlayLayout`.
   */
  GamepadOverlayLayout compute_sidebar_layout(int output_w, int output_h);

  /**
   * @brief Pure testable state machine driving the right-edge in-stream settings sidebar.
   */
  class GamepadOverlayController {
  public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    static constexpr int kItemCount = 4;  ///< Total interactive menu entries.
    static constexpr int16_t kStickDeadzone = 18000;  ///< Left-stick Y threshold (~55%) for menu navigation.
    static constexpr auto kInitialRepeatDelay = std::chrono::milliseconds(360);  ///< Initial hold delay before repeat.
    static constexpr auto kRepeatInterval = std::chrono::milliseconds(140);  ///< Repeat rate while stick is held.

    /**
     * @brief Report whether the sidebar is currently open.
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
     * @brief Set the highlighted menu index if it is within `[0, kItemCount)`.
     *
     * @param index Target menu row index.
     * @return `true` if the selection changed.
     */
    bool set_selected_index(int index);

    /**
     * @brief Open the sidebar and reset selection to the top item (`ToggleStatsHud`).
     */
    void open();

    /**
     * @brief Close the sidebar and clear any stick-repeat state.
     */
    void close();

    /**
     * @brief Toggle sidebar open/closed state.
     */
    void toggle();

    /**
     * @brief Activate a specific sidebar item (e.g. from mouse click or touch tap).
     *
     * @param item Target item to activate.
     * @return Resulting `GamepadOverlayAction`.
     */
    GamepadOverlayAction activate_item(GamepadOverlayItem item);

    /**
     * @brief Process a gamepad button event while the sidebar is open.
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
     * @brief Format the localized sidebar title.
     */
    static std::string format_title(OverlayLanguage lang);

    /**
     * @brief Format the localized title label for one interactive menu item.
     */
    static std::string format_item_label(GamepadOverlayItem item, const GamepadOverlaySnapshot &snap);

    /**
     * @brief Format the optional localized subtitle shown beneath an item (empty when none).
     */
    static std::string format_item_subtitle(GamepadOverlayItem item, OverlayLanguage lang);

    /**
     * @brief Format the localized pill/toggle state label for one item.
     */
    static std::string format_item_badge(GamepadOverlayItem item, const GamepadOverlaySnapshot &snap);

    /**
     * @brief Format the concise non-interactive telemetry summary line below the title.
     */
    static std::string format_status_footer(const GamepadOverlaySnapshot &snap);

    /**
     * @brief Format the localized gamepad navigation hint line pinned at the bottom of the sidebar.
     */
    static std::string format_footer_hint(OverlayLanguage lang);

  private:
    void move_selection(int delta);

    bool open_ = false;  ///< `true` when the sidebar intercepts gamepad, mouse, and touch input.
    int selected_index_ = 0;  ///< Highlighted menu row (`0` = `ToggleStatsHud`).
    int stick_dir_ = 0;  ///< Current held left-stick vertical direction (`-1`, `0`, `+1`).
    TimePoint next_repeat_at_ {};  ///< Earliest timestamp for the next stick repeat step.
  };

  /**
   * @brief Mouse button press/release edge produced by `GamepadMouseState::update_button()`.
   */
  struct GamepadMouseButtonEvent {
    bool consumed = false;  ///< `true` if the gamepad button belongs to gamepad-mouse mode and must not reach the host.
    int li_button = 0;  ///< Moonlight `BUTTON_LEFT`, `BUTTON_RIGHT`, or `BUTTON_MIDDLE` when `action != 0`.
    int action = 0;  ///< `+1` press, `-1` release, `0` no edge.
  };

  /**
   * @brief Gamepad-as-mouse emulation state for handhelds (Steam Deck).
   *
   * Mapping while enabled:
   * - Left Stick: move cursor smoothly with deadzone + quadratic acceleration.
   * - Right Stick: high-resolution vertical/horizontal mouse wheel scroll.
   * - `A` OR `R2` (Right Trigger): Left Mouse Click (per-source tracking supports click-and-drag cleanly).
   * - `B` OR `L2` (Left Trigger): Right Mouse Click.
   * - `X`: Middle Mouse Click.
   */
  class GamepadMouseState {
  public:
    static constexpr int16_t kStickDeadzone = 6000;  ///< Stick deadzone to eliminate drift.
    static constexpr float kMaxSpeedPxPerSec = 950.0f;  ///< Maximum cursor speed at full left-stick deflection.
    static constexpr float kMaxScrollUnitsPerSec = 1440.0f;  ///< Maximum wheel speed (120 units = 1 notch) at full right-stick deflection.
    static constexpr uint8_t kTriggerPressThreshold = 90;  ///< Trigger byte `[0..255]` press threshold (~35%).
    static constexpr uint8_t kTriggerReleaseThreshold = 50;  ///< Trigger byte `[0..255]` release threshold (~20%, hysteresis).

    static constexpr uint8_t kSourceButton = 1u << 0;  ///< Face button source bit (`A`, `B`, or `X`).
    static constexpr uint8_t kSourceTrigger = 1u << 1;  ///< Analog trigger source bit (`R2` or `L2`).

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
     * @brief Update left-stick cursor movement position (`-32768..32767`, SDL Y down-positive).
     */
    void set_move_stick(int16_t lx, int16_t ly);

    /**
     * @brief Update only left-stick X axis (`-32768..32767`).
     */
    void set_move_stick_x(int16_t lx) {
      lx_ = lx;
    }

    /**
     * @brief Update only left-stick Y axis (`-32768..32767`, SDL Y down-positive).
     */
    void set_move_stick_y(int16_t ly) {
      ly_ = ly;
    }

    /**
     * @brief Update right-stick scroll position (`-32768..32767`, SDL Y down-positive).
     */
    void set_scroll_stick(int16_t rx, int16_t ry);

    /**
     * @brief Update only right-stick X axis (`-32768..32767`).
     */
    void set_scroll_stick_x(int16_t rx) {
      rx_ = rx;
    }

    /**
     * @brief Update only right-stick Y axis (`-32768..32767`, SDL Y down-positive).
     */
    void set_scroll_stick_y(int16_t ry) {
      ry_ = ry;
    }

    /**
     * @brief Process a gamepad face button event (`A` left, `B` right, `X` middle) while enabled.
     *
     * @param button SDL gamepad button identifier.
     * @param is_down `true` on button press, `false` on release.
     * @return Transition describing whether the button was consumed and any mouse button edge.
     */
    GamepadMouseButtonEvent update_button(SDL_GamepadButton button, bool is_down);

    /**
     * @brief Update left/right trigger state and report any mouse button press/release edges.
     *
     * Uses shared per-button source bitmasks so releasing `R2` while `A` is held (or vice versa)
     * preserves the pressed mouse button cleanly.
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
     * @brief Advance right-stick high-res wheel accumulation over `dt_sec`.
     *
     * @param dt_sec Elapsed seconds since last tick (clamped to `[0, 0.1]`).
     * @param v_scroll_out Receives vertical scroll delta (positive = scroll up, 120 = 1 notch).
     * @param h_scroll_out Receives horizontal scroll delta (positive = scroll right, 120 = 1 notch).
     * @return `true` when non-zero scroll delta was produced.
     */
    bool step_scroll(float dt_sec, int &v_scroll_out, int &h_scroll_out);

    /**
     * @brief Report whether the emulated left mouse button (`A` or `R2`) is currently held.
     */
    bool left_button_down() const {
      return left_sources_ != 0;
    }

    /**
     * @brief Report whether the emulated right mouse button (`B` or `L2`) is currently held.
     */
    bool right_button_down() const {
      return right_sources_ != 0;
    }

    /**
     * @brief Report whether the emulated middle mouse button (`X`) is currently held.
     */
    bool middle_button_down() const {
      return middle_sources_ != 0;
    }

    /**
     * @brief Reset sticks, accumulators, and all held button sources without changing `is_enabled()`.
     */
    void reset_motion();

  private:
    bool enabled_ = false;  ///< `true` when gamepad mouse emulation is enabled.
    int16_t lx_ = 0;  ///< Cached left-stick X axis (cursor movement).
    int16_t ly_ = 0;  ///< Cached left-stick Y axis (cursor movement, down-positive).
    int16_t rx_ = 0;  ///< Cached right-stick X axis (horizontal scroll).
    int16_t ry_ = 0;  ///< Cached right-stick Y axis (vertical scroll, down-positive).
    float acc_x_ = 0.0f;  ///< Sub-pixel cursor X delta accumulator.
    float acc_y_ = 0.0f;  ///< Sub-pixel cursor Y delta accumulator.
    float scroll_acc_v_ = 0.0f;  ///< Sub-unit vertical scroll accumulator.
    float scroll_acc_h_ = 0.0f;  ///< Sub-unit horizontal scroll accumulator.
    uint8_t left_sources_ = 0;  ///< Active source bitmask holding left mouse button (`A`/`R2`).
    uint8_t right_sources_ = 0;  ///< Active source bitmask holding right mouse button (`B`/`L2`).
    uint8_t middle_sources_ = 0;  ///< Active source bitmask holding middle mouse button (`X`).
    bool r2_trigger_down_ = false;  ///< Trigger hysteresis latch for R2 (left click).
    bool l2_trigger_down_ = false;  ///< Trigger hysteresis latch for L2 (right click).
  };

  /**
   * @brief Output event produced by `GamepadTouchpadMouse` for SDL3 controller touchpad input.
   */
  struct TouchpadMouseOutput {
    int move_dx = 0;  ///< Relative mouse X delta (positive = right).
    int move_dy = 0;  ///< Relative mouse Y delta (positive = down).
    int scroll_v = 0;  ///< High-res vertical scroll delta (positive = scroll up, 120 = 1 notch).
    int scroll_h = 0;  ///< High-res horizontal scroll delta (positive = scroll right, 120 = 1 notch).
    bool left_click = false;  ///< `true` when a quick single-finger tap completed (press + release).
    bool right_click = false;  ///< `true` when a quick two-finger tap completed (press + release).
  };

  /**
   * @brief Translates Steam Deck / DualSense `SDL_EVENT_GAMEPAD_TOUCHPAD_*` events into mouse input.
   *
   * Supports:
   * - Single-finger drag: smooth relative mouse motion.
   * - Single-finger quick tap: left mouse click.
   * - Two-finger drag: smooth high-res vertical/horizontal scroll.
   * - Two-finger quick tap: right mouse click.
   */
  class GamepadTouchpadMouse {
  public:
    static constexpr int kMaxTouchpads = 4;  ///< Maximum tracked touchpads per session (Steam Deck has 2).
    static constexpr int kMaxFingers = 4;  ///< Maximum tracked fingers per touchpad.
    static constexpr float kMoveSensitivityPx = 950.0f;  ///< Cursor pixels traversed across a full pad width/height.
    static constexpr float kScrollSensitivityUnits = 1600.0f;  ///< High-res wheel units per full pad drag (120 = 1 notch).
    static constexpr float kTapMaxTravel = 0.035f;  ///< Maximum normalized travel for a contact to qualify as a tap.
    static constexpr float kMaxDeltaJump = 0.35f;  ///< Reject single-event normalized jumps larger than this (lift glitch guard).
    static constexpr uint64_t kTapMaxDurationNs = 260000000ULL;  ///< Maximum tap contact duration (260 ms).

    /**
     * @brief Handle a finger contact start (`SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN`).
     */
    void on_touch_down(int touchpad, int finger, float x, float y, uint64_t timestamp_ns);

    /**
     * @brief Handle a finger movement (`SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION`).
     */
    TouchpadMouseOutput on_touch_motion(int touchpad, int finger, float x, float y, uint64_t timestamp_ns);

    /**
     * @brief Handle a finger lift (`SDL_EVENT_GAMEPAD_TOUCHPAD_UP`).
     */
    TouchpadMouseOutput on_touch_up(int touchpad, int finger, float x, float y, uint64_t timestamp_ns);

    /**
     * @brief Report whether at least one finger is currently touching any touchpad.
     */
    bool has_active_touch() const;

    /**
     * @brief Return the highest active finger count currently on any single touchpad.
     */
    int max_active_fingers_on_pad() const;

    /**
     * @brief Clear all tracked fingers and pending gesture state.
     */
    void reset();

  private:
    struct FingerState {
      bool active = false;
      float start_x = 0.0f;
      float start_y = 0.0f;
      float last_x = 0.0f;
      float last_y = 0.0f;
      float travel = 0.0f;
      uint64_t down_time_ns = 0;
    };

    struct PadState {
      std::array<FingerState, kMaxFingers> fingers {};
      int max_simultaneous = 0;  ///< Peak simultaneous fingers during the current contact cluster.
      bool tap_disqualified = false;  ///< `true` once any finger in the cluster moves past tap tolerance or exceeds timeout.
      float move_acc_x = 0.0f;
      float move_acc_y = 0.0f;
      float scroll_acc_v = 0.0f;
      float scroll_acc_h = 0.0f;

      int active_count() const;
    };

    std::array<PadState, kMaxTouchpads> pads_ {};
  };

  /**
   * @brief Cached RGBA32 sRGB translucent glass SDL3 renderer for the right-edge sidebar overlay.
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
     * @brief Render the left scrim and right-edge glass sidebar onto `renderer`.
     *
     * @param renderer Active SDL3 renderer.
     * @param output_w Render output width in pixels.
     * @param output_h Render output height in pixels.
     * @param selected_index Highlighted menu item index in `[0, GamepadOverlayController::kItemCount)`.
     * @param snap Current live state snapshot for language, labels, pills, and telemetry header.
     * @return Layout geometry used for rendering (also usable directly for mouse/touch hit-testing).
     */
    GamepadOverlayLayout render(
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
     * @brief Return the cumulative number of sidebar texture rebuilds (for diagnostics/tests).
     */
    uint64_t rebuild_count() const {
      return rebuild_count_;
    }

  private:
    SDL_Renderer *renderer_ = nullptr;  ///< Owning SDL3 renderer.
    SDL_Texture *texture_ = nullptr;  ///< Cached sRGB RGBA32 sidebar texture.
    int panel_w_ = 0;  ///< Cached sidebar width in pixels.
    int panel_h_ = 0;  ///< Cached sidebar height in pixels.
    int cached_selected_ = -1;  ///< Last rendered selected index.
    OverlayLanguage cached_lang_ = OverlayLanguage::ZhCN;  ///< Last rendered UI language.
    std::string cached_signature_;  ///< Serialized snapshot signature to skip redundant uploads.
    uint64_t rebuild_count_ = 0;  ///< Total texture rebuilds performed.
  };

}  // namespace sidelantern::player
