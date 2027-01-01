/**
 * @file player/src/player_app.h
 * @brief Main-thread SDL3 window/renderer/input loop and moonlight-common-c session manager.
 */
#pragma once

#include "audio_player.h"
#include "gamepad_overlay.h"
#include "input_map.h"
#include "ipc.h"
#include "linux_vaapi_presenter.h"
#include "macos_key_capture_logic.h"
#include "mic_forwarder.h"
#include "stats_overlay.h"
#include "stream_config.h"
#include "video_decoder.h"

#if defined(__APPLE__)
  #include "macos_key_capture.h"
  #include "macos_metal_presenter.h"
#elif defined(_WIN32)
  #include "windows_d3d11_presenter.h"
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <Limelight.h>
#include <memory>
#include <mutex>
#include <queue>
#include <SDL3/SDL.h>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace sidelantern::player {

  /**
   * @brief Initial window dimensions computed from stream resolution, fullscreen mode, and display bounds.
   */
  struct WindowSize {
    int width = 0;  ///< Target initial window width in pixels/points.
    int height = 0;  ///< Target initial window height in pixels/points.
  };

  /**
   * @brief Compute the initial SDL window dimensions for `cmd_w x cmd_h`.
   *
   * When `fullscreen` is `true`, uses full display bounds (`display_w x display_h`) when available
   * and falls back to `cmd_w x cmd_h` — never shrinking to 90% of usable bounds (which caused
   * 4-sided black borders on 1280x800 Steam Deck Gamescope screens). When `fullscreen` is `false`,
   * scales down to at most 90% of `usable_w x usable_h` (clamped at 640x360) for windowed desktops.
   *
   * @param cmd_w Requested stream width.
   * @param cmd_h Requested stream height.
   * @param fullscreen `true` when launching fullscreen.
   * @param display_w Primary display bounds width (0 if unknown).
   * @param display_h Primary display bounds height (0 if unknown).
   * @param usable_w Primary display usable bounds width (0 if unknown).
   * @param usable_h Primary display usable bounds height (0 if unknown).
   * @return Target initial window dimensions.
   */
  WindowSize compute_initial_window_size(
    int cmd_w,
    int cmd_h,
    bool fullscreen,
    int display_w,
    int display_h,
    int usable_w,
    int usable_h
  );

  /**
   * @brief Compute an aspect-ratio-preserving letterbox/pillarbox destination rectangle.
   *
   * @param output_w Render target width in pixels.
   * @param output_h Render target height in pixels.
   * @param video_w Video frame width in pixels.
   * @param video_h Video frame height in pixels.
   * @return Centered destination `SDL_Rect`.
   */
  SDL_Rect compute_video_dst_rect(int output_w, int output_h, int video_w, int video_h);

  /**
   * @brief Select the SDL3 YCbCr colorspace matching a decoded frame's matrix, range, and HDR state.
   *
   * For 10-bit `P010` frames when HDR is active (or PQ transfer metadata is present), selects
   * BT.2020 (limited or full range). For 8-bit `NV12`/SDR frames, preserves BT.601/BT.709/BT.2020
   * and full vs limited range, defaulting unspecified HD streams to BT.709.
   *
   * @param frame Decoded frame carrying matrix/range/transfer metadata.
   * @param hdr_active `true` when the host reports active HDR10 output mode.
   * @return Corresponding `SDL_Colorspace` enum value.
   */
  SDL_Colorspace select_video_colorspace(const DecodedFrame &frame, bool hdr_active);

  /**
   * @brief One ordered SDL3 renderer creation attempt in the fallback plan.
   */
  struct RendererCandidate {
    SDL_Colorspace output_colorspace = SDL_COLORSPACE_UNKNOWN;  ///< Requested output colorspace, or `SDL_COLORSPACE_UNKNOWN` to omit the create property and use SDL's SDR default.
    const char *driver_name = nullptr;  ///< Requested SDL renderer driver name, or `nullptr` for SDL's default driver order.
    const char *colorspace_label = "sdr";  ///< Human-readable colorspace label used in startup diagnostics.
  };

  /**
   * @brief Ordered SDL3 renderer fallback plan and platform diagnostics.
   */
  struct RendererPlan {
    std::vector<RendererCandidate> candidates;  ///< Renderer creation attempts in execution order.
    bool linux_hdr_sdr_fallback = false;  ///< `true` when requested HDR output must fall back to SDR on Linux and log a diagnostic.
  };

  /**
   * @brief Build the ordered SDL3 renderer creation plan for the requested output mode.
   *
   * Non-Linux platforms try `SDL_COLORSPACE_HDR10`, then `SDL_COLORSPACE_SRGB_LINEAR`, before
   * falling back to SDR. Linux SDL3 renderers cannot provide HDR10 output (opengl/opengles2/software
   * accept only SRGB, and vulkan rejects HDR10), and requesting HDR10 on SDL3 3.2 lets the failed
   * software renderer fallback leave a window surface attached to the shared `SDL_Window`, which
   * makes every later retry fail with
   * `"Surface already associated with window"`. Linux therefore selects SDR output directly and
   * prefers the `opengles2` driver when VA-API EGL DMA-BUF zero-copy presentation is available.
   *
   * @param hdr_requested `true` when the start command requested HDR output.
   * @param linux_platform `true` when running on Linux/SteamOS.
   * @param linux_egl_zerocopy `true` when built with Linux VA-API + EGL DMA-BUF zero-copy support.
   * @param user_driver_hint_set `true` when `SDL_HINT_RENDER_DRIVER` is explicitly set.
   * @return Ordered renderer plan including whether to log the Linux HDR-to-SDR fallback diagnostic.
   */
  RendererPlan build_renderer_plan(
    bool hdr_requested,
    bool linux_platform,
    bool linux_egl_zerocopy,
    bool user_driver_hint_set
  );

  /**
   * @brief Resolve the effective SDL3 presentation VSync interval for the renderer.
   *
   * Low-latency streaming defaults to `SDL_RENDERER_VSYNC_DISABLED` (`0`) across all platforms
   * (including SteamOS Gamescope, where the compositor is already tear-free and blocking
   * `SDL_RenderPresent()` stalls the render thread for a full refresh period — e.g. 20.0 ms at
   * 50 Hz). Explicit `--vsync` requests interval `1`.
   *
   * @param vsync_requested `true` when `--vsync` was explicitly passed on the CLI.
   * @param linux_platform `true` when running on Linux/SteamOS.
   * @param gamescope_wayland_display Value of `GAMESCOPE_WAYLAND_DISPLAY` (may be `nullptr`).
   * @return SDL3 VSync interval (`SDL_RENDERER_VSYNC_DISABLED` or `1`).
   */
  int resolve_present_vsync_mode(
    bool vsync_requested,
    bool linux_platform,
    const char *gamescope_wayland_display
  );

  /**
   * @brief Configure SDL3 hints that control local Alt+F4 closing and fullscreen Alt+Tab minimizing.
   *
   * When `capture_system_keys` is `true`, sets both `SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4` and
   * `SDL_HINT_ALLOW_ALT_TAB_WHILE_GRABBED` to `"0"` so SDL forwards Alt+F4 and Alt+Tab instead of
   * closing or minimizing the local window. When `false`, sets both to `"1"` to restore SDL's
   * default local handling. Uses `SDL_HINT_OVERRIDE` so runtime toggles always apply cleanly.
   *
   * @param capture_system_keys `true` to suppress local Alt+F4/Alt+Tab handling and forward keys.
   */
  void apply_system_key_capture_hints(bool capture_system_keys);

  /**
   * @brief Coordinates stdin NDJSON IPC, moonlight-common-c streaming, and main-thread SDL3 UI.
   */
  class PlayerApp {
  public:
    /**
     * @brief Construct the player application wired to the given input/output streams.
     *
     * @param input Stdin stream for NDJSON commands (defaults to `std::cin`).
     * @param output Stdout stream for NDJSON events (defaults to `std::cout`).
     * @param vsync Enable renderer presentation VSync (defaults to `false` for lower latency).
     * @param overlay_language UI language for the in-stream glass slide-over sidebar.
     */
    explicit PlayerApp(
      std::istream &input = std::cin,
      std::ostream &output = std::cout,
      bool vsync = false,
      OverlayLanguage overlay_language = OverlayLanguage::ZhCN
    );

    /**
     * @brief Destroy the player application and release any remaining resources.
     */
    ~PlayerApp();

    PlayerApp(const PlayerApp &) = delete;
    PlayerApp &operator=(const PlayerApp &) = delete;

    /**
     * @brief Run the `--ipc-stdio` session lifecycle on the calling (main) thread.
     *
     * @return Process exit code (`0` on clean exit, non-zero on fatal failure).
     */
    int run();

  private:
    /**
     * @brief Shared synchronization state safely held by both `PlayerApp` and the stdin reader thread.
     */
    struct SharedIpcState {
      std::mutex mutex;  ///< Guards `commands` and `stdin_eof`.
      std::condition_variable cv;  ///< Signals newly queued commands or stdin EOF.
      std::queue<IpcCommand> commands;  ///< Pending parsed IPC commands.
      bool stdin_eof = false;  ///< `true` once stdin reaches EOF or error.
      std::atomic<bool> stop_requested {false};  ///< Set when stop/quit has been requested.
      std::mutex sdl_mutex;  ///< Serializes `SDL_PushEvent` calls against `SDL_Quit` teardown.
      bool sdl_alive = false;  ///< `true` while SDL is initialized and safe for `SDL_PushEvent`.
      uint32_t sdl_wake_event = 0;  ///< Registered SDL user event ID for waking main loop.
      uint32_t sdl_captured_key_event = 0;  ///< Registered SDL user event ID for tap-captured macOS keys.
      std::shared_ptr<IpcEmitter> emitter;  ///< Thread-safe stdout NDJSON emitter.
    };

    /**
     * @brief Tracked state for one connected `SDL_Gamepad`.
     */
    struct GamepadSlot {
      SDL_Gamepad *controller = nullptr;  ///< Opened SDL3 gamepad handle.
      SDL_JoystickID instance_id = 0;  ///< SDL joystick instance ID.
      uint8_t li_type = LI_CTYPE_XBOX;  ///< Reported Moonlight `LI_CTYPE_*` type.
      uint32_t supported_buttons = 0;  ///< Reported Moonlight `supportedButtonFlags` bitmask.
      uint16_t capabilities = 0;  ///< Reported Moonlight `LI_CCAP_*` bitmask.
      bool has_gyro = false;  ///< `true` when controller exposes `SDL_SENSOR_GYRO`.
      bool has_accel = false;  ///< `true` when controller exposes `SDL_SENSOR_ACCEL`.
      bool has_led = false;  ///< `true` when controller exposes RGB LED control.
      bool has_touchpad = false;  ///< `true` when native PS touchpad forwarding is enabled.
      bool has_battery = false;  ///< `true` when SDL reported a valid power state.
      bool has_adaptive_triggers = false;  ///< `true` for DualSense (`SDL_GAMEPAD_TYPE_PS5`) controllers.
      bool left_trigger_effect_active = false;  ///< `true` while a non-Off adaptive trigger effect is active on L2.
      bool right_trigger_effect_active = false;  ///< `true` while a non-Off adaptive trigger effect is active on R2.
      bool adaptive_trigger_send_failed_logged = false;  ///< Rate-limits one-time `SDL_SendGamepadEffect` failure logs.
      bool gyro_enabled = false;  ///< `true` while `SDL_SENSOR_GYRO` is actively enabled.
      bool accel_enabled = false;  ///< `true` while `SDL_SENSOR_ACCEL` is actively enabled.
      uint8_t battery_state = LI_BATTERY_STATE_UNKNOWN;  ///< Last known `LI_BATTERY_STATE_*`.
      uint8_t battery_percentage = LI_BATTERY_PERCENTAGE_UNKNOWN;  ///< Last known battery percentage.
      std::vector<uint32_t> active_touch_pointers;  ///< Currently active native PS touchpad pointer IDs.
      int buttons = 0;  ///< Current Moonlight button bitmask.
      uint8_t left_trigger = 0;  ///< Normalized left trigger `[0, 255]`.
      uint8_t right_trigger = 0;  ///< Normalized right trigger `[0, 255]`.
      int16_t lx = 0;  ///< Left stick X axis.
      int16_t ly = 0;  ///< Left stick Y axis (up-positive for Moonlight).
      int16_t rx = 0;  ///< Right stick X axis.
      int16_t ry = 0;  ///< Right stick Y axis (up-positive for Moonlight).
    };

    /**
     * @brief Wake the main-thread SDL event loop if SDL is active.
     *
     * @param shared Shared IPC state containing the registered SDL event type.
     */
    static void push_sdl_wake_event(const std::shared_ptr<SharedIpcState> &shared);

    /**
     * @brief Enqueue an intercepted macOS keyboard event onto the main-thread SDL event queue.
     *
     * @param shared Shared IPC state containing SDL liveness guard and custom event type.
     * @param key_event Intercepted key payload from `MacosKeyCapture`.
     */
    static void push_sdl_captured_key_event(
      const std::shared_ptr<SharedIpcState> &shared,
      const CapturedKeyEvent &key_event
    );

    /**
     * @brief Background reader loop parsing NDJSON commands from stdin.
     *
     * @param input Input stream to read lines from.
     * @param shared Shared IPC state for queuing commands and emitting parse errors.
     */
    static void stdin_reader_loop(std::istream *input, std::shared_ptr<SharedIpcState> shared);

    /**
     * @brief Initialize SDL3 window, renderer, texture state, and attached gamepads on the main thread.
     *
     * @param cmd Start parameters controlling title, dimensions, fullscreen, HDR, and key grab.
     * @param error_out Human-readable error message on failure.
     * @return `true` on success, `false` otherwise.
     */
    bool init_sdl_session(const StartCommand &cmd, std::string &error_out);

    /**
     * @brief Tear down SDL3 window, renderer, texture, gamepads, and SDL subsystems on the main thread.
     */
    void shutdown_sdl_session();

    /**
     * @brief Start `LiStartConnection` on a background worker thread.
     */
    void start_connection_worker();

    /**
     * @brief Interrupt and cleanly stop the active `moonlight-common-c` session.
     */
    void stop_connection_worker();

    /**
     * @brief Process queued IPC commands from stdin while the SDL loop is active.
     */
    void drain_ipc_commands();

    /**
     * @brief Handle one SDL event on the main thread.
     *
     * @param event SDL event polled from the OS queue.
     */
    void handle_sdl_event(const SDL_Event &event);

    /**
     * @brief Process a keyboard event captured by the macOS `CGEventTap` on the main thread.
     *
     * @param key_ev Unpacked captured key payload.
     */
    void handle_captured_key_event(const CapturedKeyEvent &key_ev);

    /**
     * @brief Apply keyboard grab and relative mouse mode based on current capture state.
     */
    void apply_input_grab();

    /**
     * @brief Toggle fullscreen desktop mode on the SDL window.
     */
    void toggle_fullscreen();

    /**
     * @brief Upload the latest decoded frame (if any) and present to the SDL renderer.
     *
     * @param force_redraw `true` to re-present the existing texture (e.g. after window resize).
     */
    void render_if_needed(bool force_redraw);

    /**
     * @brief Emit a `stats` NDJSON event once per second while streaming.
     */
    void maybe_emit_stats();

    /**
     * @brief Release all keys currently held down on the remote host.
     */
    void release_pressed_keys();

    /**
     * @brief Check and execute any built-in `Ctrl+Alt+Shift+<key>` local player hotkey.
     *
     * @param scancode Pressed physical key scancode.
     * @param effective_mod Combined active SDL `SDL_KMOD_*` modifier bitmask.
     * @return `true` if a local hotkey was handled and should not be forwarded to the host.
     */
    bool handle_local_hotkey(SDL_Scancode scancode, uint16_t effective_mod);

    /**
     * @brief Forward a key-down or key-up transition to the remote host and update `pressed_keys_`.
     *
     * @param scancode Physical SDL key scancode.
     * @param is_down `true` for key press, `false` for key release.
     * @param sdl_mod Active SDL `SDL_KMOD_*` modifier bitmask.
     */
    void send_key_event(SDL_Scancode scancode, bool is_down, uint16_t sdl_mod);

    /**
     * @brief Ensure modifiers reported in `sdl_mod` are pressed on the remote host before a captured chord key.
     *
     * @param sdl_mod Active SDL `SDL_KMOD_*` modifier bitmask from the intercepted event.
     */
    void sync_missing_modifiers_down(uint16_t sdl_mod);

    /**
     * @brief Emit a complete paired `VK_CAPITAL` key-down and key-up pulse without tracking it as held.
     */
    void send_capslock_tap_pulse();

    /**
     * @brief Announce all pre-connected game controllers to the host once streaming begins.
     */
    void announce_connected_gamepads();

    /**
     * @brief Open a newly attached gamepad and notify the host via Moonlight.
     *
     * @param instance_id SDL joystick instance ID.
     */
    void add_gamepad(SDL_JoystickID instance_id);

    /**
     * @brief Close a detached gamepad and notify the host of removal.
     *
     * @param instance_id SDL joystick instance ID.
     */
    void remove_gamepad(SDL_JoystickID instance_id);

    /**
     * @brief Find the slot index for an attached controller instance ID.
     *
     * @param instance_id SDL joystick instance ID.
     * @return Slot index in `[0, 15]`, or `-1` if not found.
     */
    int find_gamepad_slot(SDL_JoystickID instance_id) const;

    /**
     * @brief Compute the 16-bit active gamepad bitmask across all attached slots.
     *
     * @return Bitmask of connected controller slots.
     */
    uint16_t active_gamepad_mask() const;

    /**
     * @brief Transmit current state for the specified controller slot to the host.
     *
     * @param slot_index Slot index in `[0, 15]`.
     */
    void send_gamepad_state(int slot_index);

    /**
     * @brief Send the cached battery state for `slot_index` to the host if valid.
     *
     * @param slot_index Slot index in `[0, 15]`.
     */
    void send_gamepad_battery(int slot_index);

    /**
     * @brief Apply queued motion-sensor and RGB LED updates on the SDL main thread.
     *
     * @param slot_index Specific slot index, or `-1` to drain pending updates across all slots.
     * @param apply_full_desired If `true` and `slot_index >= 0`, re-apply desired state (for arrivals).
     */
    void apply_gamepad_feedback(int slot_index = -1, bool apply_full_desired = false);

    /**
     * @brief Send `LI_TOUCH_EVENT_CANCEL` for all active native PS touchpad contacts on `slot_index`.
     *
     * @param slot_index Slot index in `[0, 15]`.
     */
    void cancel_controller_touches_for_slot(int slot_index);

    /**
     * @brief Send `LI_TOUCH_EVENT_CANCEL` for all active native PS touchpad contacts across every slot.
     */
    void cancel_all_controller_touches();

    /**
     * @brief Clear local state and transmit all-zero release for all connected gamepads.
     */
    void release_all_gamepads_to_host();

    /**
     * @brief Execute an action emitted by the in-window gamepad settings overlay.
     *
     * @param action Action returned by `GamepadOverlayController::on_button_event()`.
     */
    void handle_gamepad_overlay_action(GamepadOverlayAction action);

    /**
     * @brief Build a live display snapshot for the in-window gamepad settings overlay.
     */
    GamepadOverlaySnapshot build_gamepad_overlay_snapshot() const;

    /**
     * @brief Advance overlay stick-repeat and optional gamepad mouse emulation cursor movement.
     */
    void tick_gamepad_overlay_and_mouse();

    /**
     * @brief Open the right-edge in-stream settings sidebar and unlock relative mouse mode for clicks/touch.
     */
    void open_gamepad_overlay();

    /**
     * @brief Close the right-edge sidebar and restore prior relative mouse capture when appropriate.
     */
    void close_gamepad_overlay();

    /**
     * @brief Release any held emulated mouse buttons (`A`/`R2`, `B`/`L2`, `X`) when leaving pad mouse mode.
     */
    void release_gamepad_mouse_buttons();

    /**
     * @brief Release any mouse button held via physical controller touchpad click.
     */
    void release_touchpad_click_buttons();

    /**
     * @brief Convert window-space mouse coordinates into renderer output pixel coordinates.
     */
    bool window_to_render_coords(float win_x, float win_y, float &out_x, float &out_y) const;

    // moonlight-common-c static callback trampolines
    static void cb_stage_starting(int stage);
    static void cb_stage_complete(int stage);
    static void cb_stage_failed(int stage, int error_code);
    static void cb_connection_started();
    static void cb_connection_terminated(int error_code);
    static void cb_log_message(const char *format, ...);
    static void cb_set_hdr_mode(bool hdr_enabled);
    static void cb_rumble(unsigned short controller_number, unsigned short low_freq, unsigned short high_freq);
    static void cb_rumble_triggers(uint16_t controller_number, uint16_t left_trigger, uint16_t right_trigger);
    static void cb_set_motion_event_state(uint16_t controller_number, uint8_t motion_type, uint16_t report_rate_hz);
    static void cb_set_controller_led(uint16_t controller_number, uint8_t r, uint8_t g, uint8_t b);
    static void cb_set_adaptive_triggers(
      uint16_t controller_number,
      uint8_t event_flags,
      uint8_t type_left,
      uint8_t type_right,
      uint8_t *left,
      uint8_t *right
    );

    /**
     * @brief Reset active DualSense adaptive triggers on a single gamepad slot to mode `0x05` (Off).
     *
     * Caller must hold `gamepads_mutex_` or execute on the main thread after stopping callbacks.
     */
    static void reset_gamepad_adaptive_triggers_locked(GamepadSlot &gp);

    /**
     * @brief Reset active DualSense adaptive triggers across all connected gamepad slots.
     */
    void reset_all_gamepad_adaptive_triggers();

    static int cb_video_setup(int video_format, int width, int height, int redraw_rate, void *context, int dr_flags);
    static void cb_video_start();
    static void cb_video_stop();
    static void cb_video_cleanup();
    static int cb_video_submit(PDECODE_UNIT decode_unit);

    static int cb_audio_init(int audio_config, const POPUS_MULTISTREAM_CONFIGURATION opus_config, void *context, int ar_flags);
    static void cb_audio_start();
    static void cb_audio_stop();
    static void cb_audio_cleanup();
    static void cb_audio_decode_and_play(char *sample_data, int sample_length);

    std::istream &input_;  ///< Stdin reference for the reader thread.
    std::shared_ptr<SharedIpcState> shared_;  ///< Shared IPC queue & emitter state.
    std::thread stdin_thread_;  ///< Dedicated stdin NDJSON reader thread.
    std::thread connection_thread_;  ///< Background `LiStartConnection` worker thread.

    StartCommand active_start_;  ///< Active session parameters (kept alive for `SERVER_INFORMATION`).
    VideoDecoder video_decoder_;  ///< FFmpeg video decoder.
    AudioPlayer audio_player_;  ///< Opus + SDL3 audio player.
    MicForwarder mic_forwarder_;  ///< mTLS WSS microphone forwarding client.

    SDL_Window *window_ = nullptr;  ///< Main SDL3 presentation window.
    SDL_Renderer *renderer_ = nullptr;  ///< Accelerated/vsync SDL3 renderer.
    SDL_Texture *texture_ = nullptr;  ///< Streaming P010/NV12/IYUV video texture.
    int texture_width_ = 0;  ///< Current display (cropped) texture width in pixels.
    int texture_height_ = 0;  ///< Current display (cropped) texture height in pixels.
    int texture_coded_width_ = 0;  ///< Current backing texture width in pixels (may exceed display width).
    int texture_coded_height_ = 0;  ///< Current backing texture height in pixels (may exceed display height).
    FramePixelFormat texture_format_ = FramePixelFormat::None;  ///< Current texture pixel format.
    SDL_Colorspace texture_colorspace_ = SDL_COLORSPACE_UNKNOWN;  ///< Colorspace configured on `texture_`.
    bool texture_hdr_ = false;  ///< Whether `texture_` was created for active HDR10 output.
    bool texture_is_zero_copy_ = false;  ///< `true` when `texture_` wraps a hardware zero-copy surface.
    bool logged_cpu_upload_failure_ = false;  ///< Rate-limits one-time SDL CPU texture upload failure diagnostics.
#if defined(__APPLE__)
    bool metal_zero_copy_enabled_ = false;  ///< `true` when SDL3 Metal zero-copy presentation is active.
    bool logged_zero_copy_active_ = false;  ///< Tracks whether the active zero-copy config was logged.
    FramePixelFormat logged_zero_copy_format_ = FramePixelFormat::None;  ///< Last logged zero-copy pixel format.
    SDL_Colorspace logged_zero_copy_colorspace_ = SDL_COLORSPACE_UNKNOWN;  ///< Last logged zero-copy colorspace.
    bool logged_zero_copy_hdr_ = false;  ///< Last logged zero-copy HDR state.
    MacosInFlightPixelBufferRing in_flight_pixel_buffers_;  ///< Retains previously presented CVPixelBuffers until GPU completes.
#elif defined(_WIN32)
    std::shared_ptr<WindowsD3D11Presenter> d3d11_presenter_;  ///< Shared D3D11 device + 3-slot zero-copy GPU texture ring.
    bool d3d11_zero_copy_enabled_ = false;  ///< `true` when SDL3 D3D11 zero-copy presentation is active.
    bool logged_zero_copy_active_ = false;  ///< Tracks whether the active zero-copy config was logged.
    FramePixelFormat logged_zero_copy_format_ = FramePixelFormat::None;  ///< Last logged zero-copy pixel format.
    SDL_Colorspace logged_zero_copy_colorspace_ = SDL_COLORSPACE_UNKNOWN;  ///< Last logged zero-copy colorspace.
    bool logged_zero_copy_hdr_ = false;  ///< Last logged zero-copy HDR state.
#elif defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF)
    std::unique_ptr<LinuxVaapiPresenter> linux_vaapi_presenter_;  ///< EGL DMA-BUF -> opengles2 zero-copy presenter.
    bool linux_vaapi_zero_copy_enabled_ = false;  ///< `true` when Linux VA-API zero-copy presentation is active.
    bool logged_zero_copy_active_ = false;  ///< Tracks whether the active zero-copy config was logged.
    FramePixelFormat logged_zero_copy_format_ = FramePixelFormat::None;  ///< Last logged zero-copy pixel format.
    SDL_Colorspace logged_zero_copy_colorspace_ = SDL_COLORSPACE_UNKNOWN;  ///< Last logged zero-copy colorspace.
    bool logged_zero_copy_hdr_ = false;  ///< Last logged zero-copy HDR state.
#endif
    DecodedFrame render_frame_;  ///< Main-thread currently displayed frame buffer.
    DecodedFrame pending_frame_;  ///< Main-thread reusable staging buffer for newly decoded frames.
    bool vsync_ = false;  ///< Whether renderer presentation VSync is enabled (`--vsync`).
    bool sdl_initialized_ = false;  ///< `true` when `SDL_Init` succeeded.
    uint32_t sdl_wake_event_ = 0;  ///< Main-thread cached SDL wake event ID.
    uint32_t sdl_captured_key_event_ = 0;  ///< Main-thread cached SDL event ID for tap-captured macOS keys.

    bool capture_system_keys_ = false;  ///< Current `captureSystemKeys` setting.
    bool show_stats_overlay_ = false;  ///< Current `showStatsOverlay` HUD visibility flag.
    StatsOverlayCache stats_overlay_cache_;  ///< Cached RGBA32 sRGB texture for the 6-line performance HUD.
    OverlayLanguage overlay_language_ = OverlayLanguage::ZhCN;  ///< UI language for the in-stream glass sidebar.
    GamepadChordDetector gamepad_chord_;  ///< Detects `LB + RB + Back + Start` overlay toggle chord.
    GamepadOverlayController gamepad_overlay_;  ///< Pure state machine for in-stream right-edge sidebar.
    GamepadOverlayCache gamepad_overlay_cache_;  ///< Cached RGBA32 sRGB translucent glass sidebar renderer.
    GamepadOverlayLayout overlay_layout_ {};  ///< Last rendered sidebar geometry for mouse/touch hit-testing.
    GamepadMouseState gamepad_mouse_;  ///< Gamepad-as-mouse emulation (LS move, RS scroll, A/R2 LMB, B/L2 RMB, X MMB).
    GamepadTouchpadMouse touchpad_mouse_;  ///< Translates Steam Deck / DualSense touchpad events into mouse input.
    bool touchpad_click_left_down_ = false;  ///< `true` when physical touchpad click holds host left mouse button.
    bool touchpad_click_right_down_ = false;  ///< `true` when 2-finger physical touchpad click holds host right mouse button.
    bool restore_mouse_capture_after_overlay_ = false;  ///< Restores relative mouse capture when sidebar closes.
    bool swallow_next_mouse_up_ = false;  ///< Swallows mouse-up after clicking the dim scrim to close the sidebar.
    std::chrono::steady_clock::time_point last_gamepad_tick_time_ {};  ///< Last timestamp for pad mouse `dt`.
    bool absolute_mouse_mode_ = false;  ///< `true` when configured for absolute mouse mode.
    bool mouse_captured_ = false;  ///< Current relative mouse capture toggle.
    bool window_focused_ = false;  ///< `true` while the SDL player window holds input focus.
#if defined(__APPLE__)
    std::unique_ptr<MacosKeyCapture> macos_key_capture_;  ///< Native macOS `CGEventTap` shortcut/CapsLock capture.
    bool macos_key_capture_attempted_ = false;  ///< Ensures Accessibility warning is only triggered once per session.
    MacosPresentGate present_gate_;  ///< Non-blocking drawable/present gate for lower-refresh displays when VSync is off.
    std::atomic<int> active_stream_fps_ {0};  ///< Negotiated stream FPS from `cb_video_setup` for present gating.
    bool deferred_frame_ = false;  ///< `true` when the last frame check was deferred by `present_gate_`.
#endif
    float rel_mouse_x_acc_ = 0.0f;  ///< Sub-pixel fractional X delta accumulator for relative mouse motion.
    float rel_mouse_y_acc_ = 0.0f;  ///< Sub-pixel fractional Y delta accumulator for relative mouse motion.
    bool initial_grab_applied_ = false;  ///< Ensures auto-capture runs only once on stream start.
    bool initial_gamepads_announced_ = false;  ///< Ensures pre-connected gamepads are announced once on stream start.
    bool fullscreen_ = false;  ///< Current fullscreen mode state.
    bool running_ = false;  ///< Main-thread SDL event loop active flag.
    bool exited_by_stdin_ = false;  ///< `true` when exit originated from stdin `stop` or EOF.
    std::unordered_map<int, KeyMapping> pressed_keys_;  ///< Scancodes currently pressed on the remote host.

    std::atomic<bool> connecting_ {false};  ///< `true` while `LiStartConnection` is in progress.
    std::atomic<bool> streaming_ {false};  ///< `true` while connected and streaming media.
    std::atomic<bool> connection_started_ {false};  ///< `true` if `LiStartConnection` succeeded.
    std::atomic<bool> hdr_active_ {false};  ///< `true` when host reports active HDR10 output.
    std::atomic<bool> terminal_event_emitted_ {false};  ///< Prevents duplicate `stopped`/`error` events.
    std::atomic<int> exit_code_ {0};  ///< Process return code.

    std::chrono::steady_clock::time_point last_stats_time_;  ///< Timestamp of last emitted `stats` event.
    bool stats_clock_initialized_ = false;  ///< `true` once `last_stats_time_` has been anchored post-connect.
    PlayerStats last_stats_ {};  ///< Most recently computed stats snapshot for the on-screen HUD.
    double measured_bitrate_mbps_ = 0.0;  ///< Most recently measured incoming video bitrate in Mbps.
    uint32_t last_rtp_video_packets_ = 0;  ///< Previous cumulative RTP video packet counter.
    uint32_t last_rtp_fec_packets_ = 0;  ///< Previous cumulative RTP FEC packet counter.
    bool stall_detected_ = false;  ///< `true` when RTP video packets arrived with zero assembled frames.
    uint64_t render_time_us_sum_ = 0;  ///< Sum of frame upload, draw, HUD, and present/VSync times in microseconds.
    uint64_t render_time_samples_ = 0;  ///< Number of frame render timing samples in the current stats interval.
    std::atomic<int> active_video_format_ {0};  ///< Negotiated `VIDEO_FORMAT_*` from `cb_video_setup`.
    mutable std::mutex gamepads_mutex_;  ///< Guards `gamepads_` against rumble callbacks.
    std::array<GamepadSlot, 16> gamepads_ {};  ///< Connected SDL game controller slots.
    std::mutex gamepad_feedback_mutex_;  ///< Guards `gamepad_feedback_queue_` across Moonlight and SDL threads.
    GamepadFeedbackQueue gamepad_feedback_queue_;  ///< Thread-safe pending motion/LED requests from the host.
  };

}  // namespace sidelantern::player
