/**
 * @file player/src/player_app.cpp
 * @brief Main-thread SDL3 presentation/input loop and moonlight-common-c session lifecycle.
 */
#include "player_app.h"

#include "stats_overlay.h"
#include "stream_config.h"
#include "windows_d3d11_presenter.h"

#if defined(__APPLE__)
  #include "macos_metal_presenter.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <utility>

namespace sidelantern::player {

  namespace {

    std::atomic<PlayerApp *> g_active_player {nullptr};

    /**
     * @brief Clamp an integer into the signed 16-bit range.
     *
     * @param value Input integer.
     * @return Clamped `short`.
     */
    short clamp_short(int value) {
      return static_cast<short>(std::clamp(value, -32768, 32767));
    }

    /**
     * @brief Convert an SDL trigger axis (`[0, 32767]`) into Moonlight's `[0, 255]` range.
     *
     * @param axis_value Raw SDL trigger value.
     * @return Scaled unsigned byte.
     */
    uint8_t sdl_trigger_to_byte(int16_t axis_value) {
      if (axis_value <= 0) {
        return 0;
      }
      return static_cast<uint8_t>(std::min(255, (static_cast<int>(axis_value) * 255) / 32767));
    }

    /**
     * @brief Invert an SDL Y-axis stick value (down-positive -> Moonlight up-positive).
     *
     * @param axis_value Raw SDL stick Y value.
     * @return Inverted signed 16-bit stick value.
     */
    int16_t invert_stick_y(int16_t axis_value) {
      if (axis_value == -32768) {
        return 32767;
      }
      return static_cast<int16_t>(-axis_value);
    }

#if defined(__linux__)
    /**
     * @brief Report whether `renderer` advertises `format` in its supported texture format list.
     *
     * @param renderer Active SDL3 renderer.
     * @param format Pixel format to query.
     * @return `true` when the renderer natively supports `format`.
     */
    bool renderer_supports_texture_format(SDL_Renderer *renderer, SDL_PixelFormat format) {
      if (renderer == nullptr) {
        return false;
      }
      const SDL_PropertiesID props = SDL_GetRendererProperties(renderer);
      const auto *formats = static_cast<const SDL_PixelFormat *>(
        SDL_GetPointerProperty(props, SDL_PROP_RENDERER_TEXTURE_FORMATS_POINTER, nullptr)
      );
      return pixel_format_list_contains(formats, format);
    }
#endif

  }  // namespace

  WindowSize compute_initial_window_size(
    int cmd_w,
    int cmd_h,
    bool fullscreen,
    int display_w,
    int display_h,
    int usable_w,
    int usable_h
  ) {
    if (fullscreen) {
      if (display_w > 0 && display_h > 0) {
        return {display_w, display_h};
      }
      return {cmd_w, cmd_h};
    }

    int win_w = cmd_w;
    int win_h = cmd_h;
    if (usable_w > 0 && usable_h > 0 && win_w > 0 && win_h > 0) {
      const double scale_w = static_cast<double>(usable_w * 9 / 10) / static_cast<double>(win_w);
      const double scale_h = static_cast<double>(usable_h * 9 / 10) / static_cast<double>(win_h);
      const double scale = std::min({1.0, scale_w, scale_h});
      if (scale < 1.0) {
        win_w = std::max(640, static_cast<int>(std::lround(static_cast<double>(win_w) * scale)));
        win_h = std::max(360, static_cast<int>(std::lround(static_cast<double>(win_h) * scale)));
      }
    }
    return {win_w, win_h};
  }

  SDL_Rect compute_video_dst_rect(int output_w, int output_h, int video_w, int video_h) {
    if (output_w <= 0 || output_h <= 0) {
      return {0, 0, 0, 0};
    }
    if (video_w <= 0 || video_h <= 0) {
      return {0, 0, output_w, output_h};
    }

    const double out_aspect = static_cast<double>(output_w) / static_cast<double>(output_h);
    const double vid_aspect = static_cast<double>(video_w) / static_cast<double>(video_h);

    SDL_Rect dst {};
    if (out_aspect > vid_aspect) {
      dst.h = output_h;
      dst.w = std::max(1, static_cast<int>(std::lround(static_cast<double>(output_h) * vid_aspect)));
      dst.x = (output_w - dst.w) / 2;
      dst.y = 0;
    } else {
      dst.w = output_w;
      dst.h = std::max(1, static_cast<int>(std::lround(static_cast<double>(output_w) / vid_aspect)));
      dst.x = 0;
      dst.y = (output_h - dst.h) / 2;
    }
    return dst;
  }

  SDL_Colorspace select_video_colorspace(const DecodedFrame &frame, bool hdr_active) {
    const bool full = frame.full_range;
    const SDL_ColorRange range = full ? SDL_COLOR_RANGE_FULL : SDL_COLOR_RANGE_LIMITED;
    if (frame.format == FramePixelFormat::P010 && (hdr_active || frame.is_pq_hdr)) {
      return full ? SDL_COLORSPACE_BT2020_FULL : SDL_COLORSPACE_BT2020_LIMITED;
    }
    switch (frame.color_matrix) {
      case FrameColorMatrix::BT2020:
        // Non-PQ BT.2020 SDR must not use SDL_COLORSPACE_BT2020_* (which embeds PQ transfer trc=16).
        return static_cast<SDL_Colorspace>(SDL_DEFINE_COLORSPACE(
          SDL_COLOR_TYPE_YCBCR,
          range,
          SDL_COLOR_PRIMARIES_BT2020,
          SDL_TRANSFER_CHARACTERISTICS_BT2020_10BIT,
          SDL_MATRIX_COEFFICIENTS_BT2020_NCL,
          SDL_CHROMA_LOCATION_LEFT
        ));
      case FrameColorMatrix::BT601:
        return full ? SDL_COLORSPACE_BT601_FULL : SDL_COLORSPACE_BT601_LIMITED;
      case FrameColorMatrix::BT709:
      case FrameColorMatrix::Unspecified:
        return full ? SDL_COLORSPACE_BT709_FULL : SDL_COLORSPACE_BT709_LIMITED;
    }
    return full ? SDL_COLORSPACE_BT709_FULL : SDL_COLORSPACE_BT709_LIMITED;
  }

  RendererPlan build_renderer_plan(
    bool hdr_requested,
    bool linux_platform,
    bool linux_egl_zerocopy,
    bool user_driver_hint_set
  ) {
    RendererPlan plan;
    if (hdr_requested && !linux_platform) {
      plan.candidates.push_back({SDL_COLORSPACE_HDR10, nullptr, "hdr10"});
      plan.candidates.push_back({SDL_COLORSPACE_SRGB_LINEAR, nullptr, "srgb-linear-hdr"});
    }
    if (hdr_requested && linux_platform) {
      // SDL3 Linux opengl/opengles2/software renderers only accept SDL_COLORSPACE_SRGB output and
      // vulkan rejects HDR10; requesting HDR10 also makes SDL 3.2's software renderer call
      // SDL_GetWindowSurface() before failing, leaving window->surface attached to the shared
      // SDL_Window so all retries fail with "Surface already associated with window".
      plan.linux_hdr_sdr_fallback = true;
    }
    const bool prefer_opengles2 = linux_platform && linux_egl_zerocopy && !user_driver_hint_set;
    if (prefer_opengles2) {
      // Linux VA-API EGL DMA-BUF zero-copy presentation requires SDL3's opengles2 renderer.
      plan.candidates.push_back({SDL_COLORSPACE_UNKNOWN, "opengles2", "sdr"});
    }
    plan.candidates.push_back({SDL_COLORSPACE_UNKNOWN, nullptr, "sdr"});
    return plan;
  }

  int resolve_present_vsync_mode(
    bool vsync_requested,
    bool /*linux_platform*/,
    const char * /*gamescope_wayland_display*/
  ) {
    return vsync_requested ? 1 : SDL_RENDERER_VSYNC_DISABLED;
  }

  void apply_system_key_capture_hints(bool capture_system_keys) {
    const char *value = capture_system_keys ? "0" : "1";
    // Both hints are checked dynamically by SDL3 (SDL_windowsevents.c and SDL_keyboard.c) and
    // exist since SDL 3.2.0. Use SDL_HINT_OVERRIDE so toggling captureSystemKeys always takes
    // effect even if an environment variable was previously set.
    SDL_SetHintWithPriority(SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4, value, SDL_HINT_OVERRIDE);
    SDL_SetHintWithPriority(SDL_HINT_ALLOW_ALT_TAB_WHILE_GRABBED, value, SDL_HINT_OVERRIDE);
  }

  PlayerApp::PlayerApp(
    std::istream &input,
    std::ostream &output,
    bool vsync,
    OverlayLanguage overlay_language
  ):
      input_(input),
      shared_(std::make_shared<SharedIpcState>()),
      vsync_(vsync),
      overlay_language_(overlay_language) {
    shared_->emitter = std::make_shared<IpcEmitter>(output);
  }

  PlayerApp::~PlayerApp() {
    stop_connection_worker();
    shutdown_sdl_session();
    if (stdin_thread_.joinable()) {
      if (exited_by_stdin_) {
        stdin_thread_.join();
      } else {
        stdin_thread_.detach();
      }
    }
  }

  void PlayerApp::push_sdl_wake_event(const std::shared_ptr<SharedIpcState> &shared) {
    std::lock_guard<std::mutex> lock(shared->sdl_mutex);
    if (!shared->sdl_alive || shared->sdl_wake_event == 0) {
      return;
    }
    SDL_Event ev {};
    ev.type = shared->sdl_wake_event;
    SDL_PushEvent(&ev);
  }

  void PlayerApp::push_sdl_captured_key_event(
    const std::shared_ptr<SharedIpcState> &shared,
    const CapturedKeyEvent &key_event
  ) {
    std::lock_guard<std::mutex> lock(shared->sdl_mutex);
    if (!shared->sdl_alive || shared->sdl_captured_key_event == 0) {
      return;
    }
    SDL_Event ev {};
    pack_captured_key_user_event(ev, shared->sdl_captured_key_event, key_event);
    SDL_PushEvent(&ev);
  }

  void PlayerApp::stdin_reader_loop(std::istream *input, std::shared_ptr<SharedIpcState> shared) {
    std::string line;
    while (!shared->stop_requested.load(std::memory_order_acquire) && std::getline(*input, line)) {
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      if (line.find_first_not_of(" \t\r\n") == std::string::npos) {
        continue;
      }

      IpcCommand cmd;
      std::string err_code;
      std::string err_msg;
      if (!parse_ipc_command(line, cmd, err_code, err_msg)) {
        shared->emitter->emit_error(err_code, err_msg);
        continue;
      }

      const bool is_stop = cmd.type == IpcCommandType::Stop;
      {
        std::lock_guard<std::mutex> lock(shared->mutex);
        shared->commands.push(std::move(cmd));
      }
      if (is_stop) {
        shared->stop_requested.store(true, std::memory_order_release);
      }
      shared->cv.notify_one();
      push_sdl_wake_event(shared);
      if (is_stop) {
        return;
      }
    }

    {
      std::lock_guard<std::mutex> lock(shared->mutex);
      shared->stdin_eof = true;
    }
    shared->stop_requested.store(true, std::memory_order_release);
    shared->cv.notify_one();
    push_sdl_wake_event(shared);
  }

  int PlayerApp::run() {
    stdin_thread_ = std::thread(&PlayerApp::stdin_reader_loop, &input_, shared_);

    bool have_start = false;
    bool capture_override_seen = false;
    bool capture_override = false;

    // Wait on the main thread for the initial `start` command (or `stop` / stdin EOF)
    // before touching SDL video, keeping headless startup and shutdown clean.
    while (!have_start) {
      std::unique_lock<std::mutex> lock(shared_->mutex);
      shared_->cv.wait(lock, [&]() {
        return !shared_->commands.empty() || shared_->stdin_eof;
      });

      while (!shared_->commands.empty()) {
        IpcCommand cmd = std::move(shared_->commands.front());
        shared_->commands.pop();
        if (cmd.type == IpcCommandType::Stop) {
          exited_by_stdin_ = true;
          lock.unlock();
          std::fprintf(stderr, "[player] received stop before start; exiting cleanly\n");
          std::fflush(stderr);
          shared_->emitter->emit_state("stopped", "Stopped");
          if (stdin_thread_.joinable()) {
            stdin_thread_.join();
          }
          return 0;
        }
        if (cmd.type == IpcCommandType::SetCaptureKeys) {
          capture_override_seen = true;
          capture_override = cmd.capture_keys_enabled;
          continue;
        }
        if (cmd.type == IpcCommandType::Start) {
          active_start_ = std::move(cmd.start);
          if (capture_override_seen) {
            active_start_.capture_system_keys = capture_override;
          }
          have_start = true;
          break;
        }
      }

      if (!have_start && shared_->stdin_eof) {
        exited_by_stdin_ = true;
        lock.unlock();
        std::fprintf(stderr, "[player] stdin EOF before start; exiting cleanly\n");
        std::fflush(stderr);
        shared_->emitter->emit_state("stopped", "Stopped");
        if (stdin_thread_.joinable()) {
          stdin_thread_.join();
        }
        return 0;
      }
    }

    std::fprintf(
      stderr,
      "[player] session start host=%s:%d %dx%d@%dfps bitrate=%dkbps codec=%s hdr=%s mouseMode=%s fullscreen=%s captureSystemKeys=%s showStatsOverlay=%s\n",
      active_start_.host_address.c_str(),
      active_start_.http_port,
      active_start_.width,
      active_start_.height,
      active_start_.fps,
      active_start_.bitrate_kbps,
      active_start_.codec.c_str(),
      active_start_.hdr ? "true" : "false",
      active_start_.mouse_mode.c_str(),
      active_start_.fullscreen ? "true" : "false",
      active_start_.capture_system_keys ? "true" : "false",
      active_start_.show_stats_overlay ? "true" : "false"
    );
    std::fflush(stderr);

    shared_->emitter->emit_state("connecting", "Initializing player...");

    std::string sdl_err;
    if (!init_sdl_session(active_start_, sdl_err)) {
      std::fprintf(stderr, "[player] SDL init failed: %s\n", sdl_err.c_str());
      std::fflush(stderr);
      terminal_event_emitted_.store(true);
      shared_->emitter->emit_error("SDL_INIT_FAILED", sdl_err);
      shared_->stop_requested.store(true);
      return 1;
    }

    start_connection_worker();

    running_ = true;
    last_stats_time_ = std::chrono::steady_clock::now();

    while (running_) {
      drain_ipc_commands();
      if (!running_) {
        break;
      }

      SDL_Event ev {};
      bool force_redraw = false;
      int wait_timeout_ms = 8;
#if defined(__APPLE__)
      if (deferred_frame_) {
        wait_timeout_ms = std::clamp(present_gate_.remaining_wait_ms(MacosPresentGate::Clock::now()), 1, 8);
      }
#endif
      if (SDL_WaitEventTimeout(&ev, wait_timeout_ms)) {
        do {
          if (ev.type == SDL_EVENT_WINDOW_EXPOSED || ev.type == SDL_EVENT_WINDOW_RESIZED || ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED || ev.type == SDL_EVENT_WINDOW_METAL_VIEW_RESIZED || ev.type == SDL_EVENT_WINDOW_HDR_STATE_CHANGED) {
            force_redraw = true;
          }
          handle_sdl_event(ev);
        } while (running_ && SDL_PollEvent(&ev));
      }

      if (!running_) {
        break;
      }

      drain_ipc_commands();
      tick_gamepad_overlay_and_mouse();
      render_if_needed(force_redraw);
      maybe_emit_stats();
    }

    shared_->stop_requested.store(true, std::memory_order_release);
    release_pressed_keys();
    stop_connection_worker();
    shutdown_sdl_session();

    if (!terminal_event_emitted_.exchange(true)) {
      shared_->emitter->emit_state("stopped", "Stopped");
    }

    if (stdin_thread_.joinable()) {
      if (exited_by_stdin_) {
        stdin_thread_.join();
      } else {
        stdin_thread_.detach();
      }
    }

    const int final_code = exit_code_.load();
    std::fprintf(stderr, "[player] exiting cleanly (exit_code=%d)\n", final_code);
    std::fflush(stderr);
    return final_code;
  }

  bool PlayerApp::init_sdl_session(const StartCommand &cmd, std::string &error_out) {
    apply_system_key_capture_hints(cmd.capture_system_keys);
#if defined(__APPLE__)
    SDL_SetHint(SDL_HINT_MAC_CTRL_CLICK_EMULATE_RIGHT_CLICK, "0");
#elif defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF)
    apply_linux_vaapi_egl_hint(std::getenv("SIDELANTERN_DISABLE_VAAPI_ZEROCOPY"));
#endif

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
      error_out = std::string("SDL_Init failed: ") + SDL_GetError();
      return false;
    }
    sdl_initialized_ = true;

    const uint32_t registered_base = SDL_RegisterEvents(2);
    if (registered_base != 0 && registered_base != static_cast<uint32_t>(-1)) {
      sdl_wake_event_ = registered_base;
      sdl_captured_key_event_ = registered_base + 1;
    } else {
      sdl_wake_event_ = 0;
      sdl_captured_key_event_ = 0;
    }
    {
      std::lock_guard<std::mutex> lock(shared_->sdl_mutex);
      shared_->sdl_wake_event = sdl_wake_event_;
      shared_->sdl_captured_key_event = sdl_captured_key_event_;
      shared_->sdl_alive = true;
    }

    SDL_Rect display_bounds {};
    SDL_Rect usable {};
    const SDL_DisplayID primary_display = SDL_GetPrimaryDisplay();
    if (primary_display != 0) {
      SDL_GetDisplayBounds(primary_display, &display_bounds);
      if (!cmd.fullscreen) {
        SDL_GetDisplayUsableBounds(primary_display, &usable);
      }
    }
    const WindowSize initial_size = compute_initial_window_size(
      cmd.width,
      cmd.height,
      cmd.fullscreen,
      display_bounds.w,
      display_bounds.h,
      usable.w,
      usable.h
    );
    const int win_w = initial_size.width;
    const int win_h = initial_size.height;

    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (cmd.fullscreen) {
      flags |= SDL_WINDOW_FULLSCREEN;
    }

    const std::string base_title = cmd.title.empty() ? "SideLantern" : cmd.title;
    const std::string window_title = base_title + " [Ctrl+Alt+Shift+Z: Mouse | Q: Quit | S: HUD]";
    const auto create_main_window = [&](int pos_x, int pos_y, int width, int height, SDL_WindowFlags window_flags, bool apply_position) -> SDL_Window * {
      SDL_Window *win = SDL_CreateWindow(window_title.c_str(), width, height, window_flags);
      if (win == nullptr) {
        return nullptr;
      }
      if ((window_flags & SDL_WINDOW_FULLSCREEN) != 0) {
        // Request borderless desktop fullscreen so Gamescope fills the full 1280x800 panel edge-to-edge.
        SDL_SetWindowFullscreenMode(win, nullptr);
      } else if (apply_position) {
        SDL_SetWindowPosition(win, pos_x, pos_y);
      }
      // Disable SDL text-input/IME composition so Windows Chinese IME never intercepts
      // Ctrl+Shift or Ctrl+Alt+Shift+Q/Z/F/S hotkeys or swallows game keystrokes.
      SDL_StopTextInput(win);
      return win;
    };

    window_ = create_main_window(SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, win_w, win_h, flags, false);
    if (window_ == nullptr) {
      error_out = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
      shutdown_sdl_session();
      return false;
    }

    // Destroy and recreate the SDL_Window before retrying renderer creation. A failed
    // SDL_CreateRendererWithProperties() attempt (for example SDL 3.2's software renderer calling
    // SDL_GetWindowSurface() before rejecting HDR10) can leave window->surface or renderer-specific
    // window flags behind, and SDL3 then rejects every retry on that window with
    // "Surface already associated with window". Recreating the window clears all stale state.
    const auto recreate_window_for_renderer_fallback = [&]() -> bool {
      int pos_x = SDL_WINDOWPOS_UNDEFINED;
      int pos_y = SDL_WINDOWPOS_UNDEFINED;
      int cur_w = win_w;
      int cur_h = win_h;
      bool has_position = false;
      SDL_WindowFlags cur_flags = flags;
      if (window_ != nullptr) {
        has_position = SDL_GetWindowPosition(window_, &pos_x, &pos_y);
        SDL_GetWindowSize(window_, &cur_w, &cur_h);
        const SDL_WindowFlags observed = SDL_GetWindowFlags(window_);
        const SDL_WindowFlags preserved_mask =
          SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_FULLSCREEN |
          SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP;
        const SDL_WindowFlags preserved = observed & preserved_mask;
        cur_flags = preserved != 0 ? preserved : flags;
        SDL_DestroyWindow(window_);
        window_ = nullptr;
      }
      window_ = create_main_window(pos_x, pos_y, cur_w, cur_h, cur_flags, has_position);
      return window_ != nullptr;
    };

#if defined(_WIN32)
    // Must be set before SDL_CreateRendererWithProperties() so SDL3 omits
    // D3D11_CREATE_DEVICE_SINGLETHREADED and allows shared D3D11VA decode-thread access.
    SDL_SetHint(SDL_HINT_RENDER_DIRECT3D_THREADSAFE, "1");
#endif

#if defined(__linux__)
    constexpr bool linux_platform = true;
#else
    constexpr bool linux_platform = false;
#endif
    const char *gamescope_display = std::getenv("GAMESCOPE_WAYLAND_DISPLAY");
    const bool in_gamescope = (gamescope_display != nullptr && gamescope_display[0] != '\0');
    const int present_vsync = resolve_present_vsync_mode(vsync_, linux_platform, gamescope_display);
    SDL_SetHint(SDL_HINT_RENDER_VSYNC, present_vsync == SDL_RENDERER_VSYNC_DISABLED ? "0" : "1");

    const auto create_renderer = [&](std::optional<SDL_Colorspace> output_colorspace, const char *driver_name = nullptr) -> SDL_Renderer * {
      const SDL_PropertiesID props = SDL_CreateProperties();
      if (props == 0) {
        return nullptr;
      }
      SDL_SetPointerProperty(props, SDL_PROP_RENDERER_CREATE_WINDOW_POINTER, window_);
      SDL_SetNumberProperty(props, SDL_PROP_RENDERER_CREATE_PRESENT_VSYNC_NUMBER, present_vsync);
      if (driver_name != nullptr && driver_name[0] != '\0') {
        SDL_SetStringProperty(props, SDL_PROP_RENDERER_CREATE_NAME_STRING, driver_name);
      }
      if (output_colorspace.has_value()) {
        SDL_SetNumberProperty(
          props,
          SDL_PROP_RENDERER_CREATE_OUTPUT_COLORSPACE_NUMBER,
          static_cast<Sint64>(*output_colorspace)
        );
      }
      SDL_Renderer *ren = SDL_CreateRendererWithProperties(props);
      SDL_DestroyProperties(props);
      return ren;
    };

    const char *user_driver_hint = SDL_GetHint(SDL_HINT_RENDER_DRIVER);
    const bool user_driver_hint_set = user_driver_hint != nullptr && user_driver_hint[0] != '\0';
#if defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF)
    constexpr bool linux_egl_zerocopy = true;
#else
    constexpr bool linux_egl_zerocopy = false;
#endif
    const RendererPlan renderer_plan = build_renderer_plan(cmd.hdr, linux_platform, linux_egl_zerocopy, user_driver_hint_set);

    if (renderer_plan.linux_hdr_sdr_fallback) {
      if (linux_egl_zerocopy && !user_driver_hint_set) {
        std::fprintf(
          stderr,
          "[player] HDR10 output colorspace is unsupported by SDL3 opengles2 on Linux; using SDR output via opengles2 (P010/NV12, VA-API zero-copy preferred)\n"
        );
      } else {
        std::fprintf(
          stderr,
          "[player] HDR10 output colorspace is unsupported by SDL3 renderers on Linux; falling back to SDR output\n"
        );
      }
      std::fflush(stderr);
    }

    const char *renderer_colorspace_label = "sdr";
    for (size_t i = 0; i < renderer_plan.candidates.size(); ++i) {
      const RendererCandidate &candidate = renderer_plan.candidates[i];
      std::optional<SDL_Colorspace> requested_colorspace;
      if (candidate.output_colorspace != SDL_COLORSPACE_UNKNOWN) {
        requested_colorspace = candidate.output_colorspace;
      }
      renderer_ = create_renderer(requested_colorspace, candidate.driver_name);
      if (renderer_ != nullptr) {
        renderer_colorspace_label = candidate.colorspace_label != nullptr ? candidate.colorspace_label : "sdr";
        break;
      }
      const std::string attempt_error = SDL_GetError();
      std::fprintf(
        stderr,
        "[player] SDL3 renderer candidate %s (driver=%s) failed: %s\n",
        candidate.colorspace_label != nullptr ? candidate.colorspace_label : "sdr",
        candidate.driver_name != nullptr ? candidate.driver_name : "auto",
        attempt_error.c_str()
      );
      if (i + 1 < renderer_plan.candidates.size()) {
        if (window_ != nullptr && SDL_WindowHasSurface(window_)) {
          std::fprintf(
            stderr,
            "[player] failed renderer attempt left a surface attached to the SDL window; recreating window before next candidate\n"
          );
        }
        std::fflush(stderr);
        if (!recreate_window_for_renderer_fallback()) {
          error_out = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
          shutdown_sdl_session();
          return false;
        }
      } else {
        std::fflush(stderr);
      }
    }

    if (renderer_ == nullptr) {
      error_out = std::string("SDL_CreateRendererWithProperties failed: ") + SDL_GetError();
      shutdown_sdl_session();
      return false;
    }

    // Enforce requested VSync interval explicitly after creation as well (some Linux EGL/XWayland
    // drivers ignore create-time VSync=0 unless SDL_SetRenderVSync() is called post-create).
    if (!SDL_SetRenderVSync(renderer_, present_vsync)) {
      std::fprintf(
        stderr,
        "[player] SDL_SetRenderVSync(%d) failed: %s\n",
        present_vsync,
        SDL_GetError()
      );
      std::fflush(stderr);
    }
    int actual_vsync = -999;
    const bool got_actual_vsync = SDL_GetRenderVSync(renderer_, &actual_vsync);

    const char *renderer_name = SDL_GetRendererName(renderer_);
    const char *video_driver = SDL_GetCurrentVideoDriver();
    std::fprintf(
      stderr,
      "[player] SDL3 renderer=%s video_driver=%s colorspace=%s vsync=%s actual_vsync=%d gamescope=%s\n",
      renderer_name != nullptr ? renderer_name : "unknown",
      video_driver != nullptr ? video_driver : "unknown",
      renderer_colorspace_label,
      vsync_ ? "on" : "off",
      got_actual_vsync ? actual_vsync : -1,
      in_gamescope ? "true" : "false"
    );
    if (in_gamescope && got_actual_vsync && actual_vsync != SDL_RENDERER_VSYNC_DISABLED && !vsync_) {
      std::fprintf(
        stderr,
        "[player] warning: renderer kept actual_vsync=%d inside Gamescope; compositor may stall SDL_RenderPresent()\n",
        actual_vsync
      );
    }
    std::fflush(stderr);

#if defined(__APPLE__)
    metal_zero_copy_enabled_ = false;
    logged_zero_copy_active_ = false;
    logged_zero_copy_format_ = FramePixelFormat::None;
    logged_zero_copy_colorspace_ = SDL_COLORSPACE_UNKNOWN;
    logged_zero_copy_hdr_ = false;
    in_flight_pixel_buffers_.clear();
    if (renderer_name != nullptr && std::strcmp(renderer_name, "metal") == 0) {
      uint32_t max_drawables = 0;
      bool edr_enabled = false;
      if (configure_metal_layer_low_latency(renderer_, vsync_, max_drawables, edr_enabled)) {
        metal_zero_copy_enabled_ = true;
        in_flight_pixel_buffers_.set_max_depth(max_drawables);
        std::fprintf(
          stderr,
          "[player] metal layer configured (vsync=%s, max_drawables=%u, edr=%s)\n",
          vsync_ ? "on" : "off",
          max_drawables,
          edr_enabled ? "true" : "false"
        );
      } else {
        std::fprintf(
          stderr,
          "[player] metal zero-copy unavailable (CAMetalLayer init failed); falling back to CPU transfer\n"
        );
      }
      std::fflush(stderr);
    } else {
      std::fprintf(
        stderr,
        "[player] SDL3 renderer '%s' is not metal; using CPU transfer path\n",
        renderer_name != nullptr ? renderer_name : "unknown"
      );
      std::fflush(stderr);
    }
    video_decoder_.set_zero_copy_enabled(metal_zero_copy_enabled_);
#elif defined(_WIN32)
    d3d11_zero_copy_enabled_ = false;
    logged_zero_copy_active_ = false;
    logged_zero_copy_format_ = FramePixelFormat::None;
    logged_zero_copy_colorspace_ = SDL_COLORSPACE_UNKNOWN;
    logged_zero_copy_hdr_ = false;
    d3d11_presenter_.reset();
    if (renderer_name != nullptr && std::strcmp(renderer_name, "direct3d11") == 0) {
      auto presenter = std::make_shared<WindowsD3D11Presenter>();
      std::string d3d11_err;
      if (presenter->initialize(renderer_, d3d11_err)) {
        d3d11_presenter_ = std::move(presenter);
        d3d11_zero_copy_enabled_ = true;
        std::fprintf(stderr, "[player] d3d11 shared device initialized for zero-copy decoding\n");
      } else {
        std::fprintf(
          stderr,
          "[player] d3d11 zero-copy unavailable (%s); falling back to CPU transfer\n",
          d3d11_err.c_str()
        );
      }
      std::fflush(stderr);
    } else {
      std::fprintf(
        stderr,
        "[player] SDL3 renderer '%s' is not direct3d11; using CPU transfer path\n",
        renderer_name != nullptr ? renderer_name : "unknown"
      );
      std::fflush(stderr);
    }
    video_decoder_.set_d3d11_presenter(d3d11_presenter_);
    video_decoder_.set_zero_copy_enabled(d3d11_zero_copy_enabled_);
#elif defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF)
    linux_vaapi_zero_copy_enabled_ = false;
    logged_zero_copy_active_ = false;
    logged_zero_copy_format_ = FramePixelFormat::None;
    logged_zero_copy_colorspace_ = SDL_COLORSPACE_UNKNOWN;
    logged_zero_copy_hdr_ = false;
    logged_cpu_upload_failure_ = false;
    linux_vaapi_presenter_.reset();
    const bool vaapi_zerocopy_disabled = vaapi_zerocopy_disabled_by_env(std::getenv("SIDELANTERN_DISABLE_VAAPI_ZEROCOPY"));
    if (vaapi_zerocopy_disabled) {
      std::fprintf(
        stderr,
        "[player] vaapi zero-copy disabled by SIDELANTERN_DISABLE_VAAPI_ZEROCOPY; using VA-API CPU transfer\n"
      );
      std::fflush(stderr);
    } else if (renderer_name != nullptr && std::strcmp(renderer_name, "opengles2") == 0) {
      auto presenter = std::make_unique<LinuxVaapiPresenter>();
      std::string vaapi_err;
      if (presenter->initialize(renderer_, vaapi_err)) {
        linux_vaapi_presenter_ = std::move(presenter);
        linux_vaapi_zero_copy_enabled_ = true;
      } else {
        std::fprintf(
          stderr,
          "[player] vaapi egl zero-copy unavailable (%s); falling back to CPU transfer\n",
          vaapi_err.c_str()
        );
        std::fflush(stderr);
      }
    } else {
      std::fprintf(
        stderr,
        "[player] SDL3 renderer '%s' is not opengles2; using VA-API CPU transfer fallback\n",
        renderer_name != nullptr ? renderer_name : "unknown"
      );
      std::fflush(stderr);
    }
    video_decoder_.set_zero_copy_enabled(linux_vaapi_zero_copy_enabled_);
    std::fprintf(
      stderr,
      "[player] linux vaapi path: zerocopy=%s import_target=GL_TEXTURE_EXTERNAL_OES\n",
      linux_vaapi_zero_copy_enabled_ ? "on" : "off"
    );
    std::fflush(stderr);
#else
    video_decoder_.set_zero_copy_enabled(false);
#endif

#if defined(__linux__)
    // SDL 3.2.x accepts only NV12/NV21 in SDL_UpdateNVTexture(); P010 upload support arrived in 3.4.
    const int sdl_linked_version = SDL_GetVersion();
    const bool sdl_supports_p010_update = sdl_linked_version >= SDL_VERSIONNUM(3, 4, 0);
    const bool renderer_supports_p010 =
      sdl_supports_p010_update && renderer_supports_texture_format(renderer_, SDL_PIXELFORMAT_P010);
    video_decoder_.set_p010_output_supported(renderer_supports_p010);
    std::fprintf(
      stderr,
      "[player] linux video path: renderer=%s SDL=%d.%d.%d p010_cpu_upload=%s\n",
      renderer_name != nullptr ? renderer_name : "unknown",
      SDL_VERSIONNUM_MAJOR(sdl_linked_version),
      SDL_VERSIONNUM_MINOR(sdl_linked_version),
      SDL_VERSIONNUM_MICRO(sdl_linked_version),
      renderer_supports_p010 ? "p010" : "nv12-fallback"
    );
    std::fflush(stderr);
#endif

    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    SDL_RenderPresent(renderer_);

#if defined(__APPLE__)
    const double display_hz = query_window_display_refresh_hz(window_);
    active_stream_fps_.store(cmd.fps, std::memory_order_release);
    present_gate_.configure(vsync_, display_hz, static_cast<double>(cmd.fps));
    deferred_frame_ = false;
    std::fprintf(
      stderr,
      "[player] display refresh=%.2fHz stream_fps=%d present_gate=%s\n",
      display_hz,
      cmd.fps,
      present_gate_.is_proactive_gating_active() ? "active" : "passthrough"
    );
    std::fflush(stderr);
#endif

    capture_system_keys_ = cmd.capture_system_keys;
    show_stats_overlay_ = cmd.show_stats_overlay;
    stats_overlay_cache_.reset();
    gamepad_chord_.reset();
    gamepad_overlay_.close();
    gamepad_overlay_cache_.reset();
    overlay_layout_ = GamepadOverlayLayout {};
    gamepad_mouse_.set_enabled(false);
    touchpad_mouse_.reset();
    touchpad_click_left_down_ = false;
    touchpad_click_right_down_ = false;
    restore_mouse_capture_after_overlay_ = false;
    swallow_next_mouse_up_ = false;
    last_gamepad_tick_time_ = std::chrono::steady_clock::now();
    absolute_mouse_mode_ = (cmd.mouse_mode == "absolute");
    fullscreen_ = cmd.fullscreen;
    mouse_captured_ = false;
    window_focused_ = (SDL_GetWindowFlags(window_) & SDL_WINDOW_INPUT_FOCUS) != 0;
#if defined(__APPLE__)
    macos_key_capture_.reset();
    macos_key_capture_attempted_ = false;
#endif
    rel_mouse_x_acc_ = 0.0f;
    rel_mouse_y_acc_ = 0.0f;
    initial_grab_applied_ = false;
    initial_gamepads_announced_ = false;
    hdr_active_.store(false, std::memory_order_release);
    texture_hdr_ = false;
    logged_cpu_upload_failure_ = false;
    last_stats_ = PlayerStats {};
    last_stats_.width = cmd.width;
    last_stats_.height = cmd.height;
    stats_clock_initialized_ = false;
    last_rtp_video_packets_ = 0;
    last_rtp_fec_packets_ = 0;
    stall_detected_ = false;
    render_time_us_sum_ = 0;
    render_time_samples_ = 0;
    measured_bitrate_mbps_ = static_cast<double>(cmd.bitrate_kbps) / 1000.0;
    active_video_format_.store(0, std::memory_order_release);
    pressed_keys_.clear();
    apply_input_grab();

    {
      std::lock_guard<std::mutex> lock(gamepad_feedback_mutex_);
      gamepad_feedback_queue_.reset_all();
    }

    int gamepad_count = 0;
    if (SDL_JoystickID *gamepad_ids = SDL_GetGamepads(&gamepad_count); gamepad_ids != nullptr) {
      for (int i = 0; i < gamepad_count; ++i) {
        add_gamepad(gamepad_ids[i]);
      }
      SDL_free(gamepad_ids);
    }

    auto shared_copy = shared_;
    video_decoder_.set_frame_ready_callback([shared_copy]() {
      push_sdl_wake_event(shared_copy);
    });

    return true;
  }

  void PlayerApp::shutdown_sdl_session() {
#if defined(__APPLE__)
    if (macos_key_capture_) {
      macos_key_capture_->stop();
      macos_key_capture_.reset();
    }
    macos_key_capture_attempted_ = false;
#endif
    {
      std::lock_guard<std::mutex> lock(shared_->sdl_mutex);
      shared_->sdl_alive = false;
      shared_->sdl_wake_event = 0;
      shared_->sdl_captured_key_event = 0;
    }
    sdl_wake_event_ = 0;
    sdl_captured_key_event_ = 0;
    window_focused_ = false;
    video_decoder_.set_frame_ready_callback(nullptr);

    {
      std::lock_guard<std::mutex> lock(gamepads_mutex_);
      for (auto &slot : gamepads_) {
        if (slot.controller != nullptr) {
          reset_gamepad_adaptive_triggers_locked(slot);
          SDL_CloseGamepad(slot.controller);
          slot = GamepadSlot {};
        }
      }
    }

    if (window_ != nullptr) {
      SDL_SetWindowRelativeMouseMode(window_, false);
      SDL_SetWindowKeyboardGrab(window_, false);
    }
    if (texture_ != nullptr) {
#if defined(_WIN32) || (defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF))
      if (!texture_is_zero_copy_) {
        SDL_DestroyTexture(texture_);
      }
#else
      SDL_DestroyTexture(texture_);
#endif
      texture_ = nullptr;
      texture_width_ = 0;
      texture_height_ = 0;
      texture_coded_width_ = 0;
      texture_coded_height_ = 0;
      texture_format_ = FramePixelFormat::None;
      texture_colorspace_ = SDL_COLORSPACE_UNKNOWN;
      texture_hdr_ = false;
      texture_is_zero_copy_ = false;
      logged_cpu_upload_failure_ = false;
    }
#if defined(_WIN32)
    video_decoder_.set_d3d11_presenter(nullptr);
    video_decoder_.cleanup();
    if (d3d11_presenter_) {
      // Destroy cached D3D11 SDL_Textures strictly before shutdown() and SDL_DestroyRenderer().
      d3d11_presenter_->destroy_sdl_textures();
    }
#elif defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF)
    video_decoder_.cleanup();
    if (linux_vaapi_presenter_) {
      linux_vaapi_presenter_->destroy_sdl_textures();
      linux_vaapi_presenter_->shutdown();
      linux_vaapi_presenter_.reset();
    }
    linux_vaapi_zero_copy_enabled_ = false;
    logged_zero_copy_active_ = false;
#endif
    stats_overlay_cache_.reset();
    gamepad_overlay_cache_.reset();
    gamepad_overlay_.close();
    overlay_layout_ = GamepadOverlayLayout {};
    gamepad_chord_.reset();
    gamepad_mouse_.set_enabled(false);
    touchpad_mouse_.reset();
    touchpad_click_left_down_ = false;
    touchpad_click_right_down_ = false;
    restore_mouse_capture_after_overlay_ = false;
    swallow_next_mouse_up_ = false;
#if defined(_WIN32)
    // Release FFmpeg D3D11VA hw_device_ctx and all COM refs strictly BEFORE SDL_DestroyRenderer():
    // SDL3's D3D11_ReleaseAll() calls SDL_UnloadObject() on d3d11.dll/dxgi.dll, and this binary
    // has no static d3d11.dll imports (and bypassed FFmpeg's LoadLibrary in d3d11va_device_create()).
    if (d3d11_presenter_) {
      d3d11_presenter_->shutdown();
      d3d11_presenter_.reset();
    }
    d3d11_zero_copy_enabled_ = false;
    logged_zero_copy_active_ = false;
#endif
    if (renderer_ != nullptr) {
#if defined(__APPLE__)
      // Destroy renderer before releasing retained CVPixelBuffers so pending Metal command buffers drain first.
#endif
      SDL_DestroyRenderer(renderer_);
      renderer_ = nullptr;
    }
#if defined(__APPLE__)
    present_gate_.reset();
    active_stream_fps_.store(0, std::memory_order_release);
    deferred_frame_ = false;
    in_flight_pixel_buffers_.clear();
    metal_zero_copy_enabled_ = false;
#endif
    render_frame_ = DecodedFrame {};
    pending_frame_ = DecodedFrame {};
    if (window_ != nullptr) {
      SDL_DestroyWindow(window_);
      window_ = nullptr;
    }
    if (sdl_initialized_) {
      SDL_Quit();
      sdl_initialized_ = false;
    }
  }

  void PlayerApp::start_connection_worker() {
    g_active_player.store(this, std::memory_order_release);
    connecting_.store(true, std::memory_order_release);

    connection_thread_ = std::thread([this]() {
      SERVER_INFORMATION server_info {};
      STREAM_CONFIGURATION stream_config {};
      populate_server_information(active_start_, server_info);
      populate_stream_configuration(active_start_, stream_config);

      CONNECTION_LISTENER_CALLBACKS cl_callbacks {};
      LiInitializeConnectionCallbacks(&cl_callbacks);
      cl_callbacks.stageStarting = &PlayerApp::cb_stage_starting;
      cl_callbacks.stageComplete = &PlayerApp::cb_stage_complete;
      cl_callbacks.stageFailed = &PlayerApp::cb_stage_failed;
      cl_callbacks.connectionStarted = &PlayerApp::cb_connection_started;
      cl_callbacks.connectionTerminated = &PlayerApp::cb_connection_terminated;
      cl_callbacks.logMessage = &PlayerApp::cb_log_message;
      cl_callbacks.setHdrMode = &PlayerApp::cb_set_hdr_mode;
      cl_callbacks.rumble = &PlayerApp::cb_rumble;
      cl_callbacks.rumbleTriggers = &PlayerApp::cb_rumble_triggers;
      cl_callbacks.setMotionEventState = &PlayerApp::cb_set_motion_event_state;
      cl_callbacks.setControllerLED = &PlayerApp::cb_set_controller_led;
      cl_callbacks.setAdaptiveTriggers = &PlayerApp::cb_set_adaptive_triggers;

      DECODER_RENDERER_CALLBACKS dr_callbacks {};
      LiInitializeVideoCallbacks(&dr_callbacks);
      dr_callbacks.setup = &PlayerApp::cb_video_setup;
      dr_callbacks.start = &PlayerApp::cb_video_start;
      dr_callbacks.stop = &PlayerApp::cb_video_stop;
      dr_callbacks.cleanup = &PlayerApp::cb_video_cleanup;
      dr_callbacks.submitDecodeUnit = &PlayerApp::cb_video_submit;
      dr_callbacks.capabilities = CAPABILITY_DIRECT_SUBMIT;

      AUDIO_RENDERER_CALLBACKS ar_callbacks {};
      LiInitializeAudioCallbacks(&ar_callbacks);
      ar_callbacks.init = &PlayerApp::cb_audio_init;
      ar_callbacks.start = &PlayerApp::cb_audio_start;
      ar_callbacks.stop = &PlayerApp::cb_audio_stop;
      ar_callbacks.cleanup = &PlayerApp::cb_audio_cleanup;
      ar_callbacks.decodeAndPlaySample = &PlayerApp::cb_audio_decode_and_play;
      ar_callbacks.capabilities = CAPABILITY_DIRECT_SUBMIT | CAPABILITY_SUPPORTS_ARBITRARY_AUDIO_DURATION;

      const int rc = LiStartConnection(
        &server_info,
        &stream_config,
        &cl_callbacks,
        &dr_callbacks,
        &ar_callbacks,
        this,
        0,
        this,
        0
      );

      // Scrub sensitive key copies from stack struct immediately after handshake setup.
      secure_zero(stream_config.remoteInputAesKey, sizeof(stream_config.remoteInputAesKey));
      secure_zero(stream_config.remoteInputAesIv, sizeof(stream_config.remoteInputAesIv));

      connecting_.store(false, std::memory_order_release);
      if (rc == 0) {
        connection_started_.store(true, std::memory_order_release);
      } else {
        std::fprintf(stderr, "[player] LiStartConnection failed (rc=%d)\n", rc);
        std::fflush(stderr);
        if (!shared_->stop_requested.load(std::memory_order_acquire) && !terminal_event_emitted_.exchange(true)) {
          shared_->emitter->emit_error(
            "CONNECTION_FAILED",
            "LiStartConnection failed with code " + std::to_string(rc)
          );
          exit_code_.store(1, std::memory_order_release);
        }
        shared_->stop_requested.store(true, std::memory_order_release);
        push_sdl_wake_event(shared_);
      }
    });
  }

  void PlayerApp::stop_connection_worker() {
    if (connecting_.load(std::memory_order_acquire)) {
      LiInterruptConnection();
    }
    if (connection_thread_.joinable()) {
      connection_thread_.join();
    }
    if (connection_started_.exchange(false, std::memory_order_acq_rel)) {
      LiStopConnection();
    }
    mic_forwarder_.stop();
    {
      std::lock_guard<std::mutex> lock(gamepad_feedback_mutex_);
      gamepad_feedback_queue_.reset_all();
    }
    reset_all_gamepad_adaptive_triggers();
    streaming_.store(false, std::memory_order_release);
    g_active_player.store(nullptr, std::memory_order_release);
  }

  void PlayerApp::drain_ipc_commands() {
    std::queue<IpcCommand> pending;
    bool eof = false;
    {
      std::lock_guard<std::mutex> lock(shared_->mutex);
      std::swap(pending, shared_->commands);
      eof = shared_->stdin_eof;
    }

    while (!pending.empty()) {
      IpcCommand cmd = std::move(pending.front());
      pending.pop();
      switch (cmd.type) {
        case IpcCommandType::SetCaptureKeys:
#if defined(__APPLE__)
          if (cmd.capture_keys_enabled && !macos_key_capture_) {
            // Allow an explicit mid-stream re-enable to retry CGEventTap creation
            // (e.g. after Accessibility permission is granted) without spamming retries
            // on focus events.
            macos_key_capture_attempted_ = false;
          }
#endif
          apply_capture_keys_toggle(
            capture_system_keys_,
            cmd.capture_keys_enabled,
            [this]() {
              release_pressed_keys();
            },
            [this]() {
              apply_input_grab();
            }
          );
          break;
        case IpcCommandType::SetStatsOverlay:
          show_stats_overlay_ = cmd.stats_overlay_enabled;
          if (!show_stats_overlay_) {
            stats_overlay_cache_.reset();
          }
          render_if_needed(true);
          break;
        case IpcCommandType::SetMicMode:
          mic_forwarder_.set_mode(parse_mic_mode(cmd.mic_mode));
          break;
        case IpcCommandType::ToggleMicMute:
          mic_forwarder_.toggle_mute_or_manual();
          break;
        case IpcCommandType::Stop:
          exited_by_stdin_ = true;
          running_ = false;
          return;
        case IpcCommandType::Start:
          shared_->emitter->emit_error("ALREADY_STARTED", "Session is already active.");
          break;
      }
    }

    if (eof) {
      exited_by_stdin_ = true;
      running_ = false;
      return;
    }
    if (shared_->stop_requested.load(std::memory_order_acquire)) {
      running_ = false;
    }
  }

  void PlayerApp::apply_input_grab() {
    if (window_ == nullptr) {
      return;
    }
    // Only grab OS system shortcuts (Alt+Tab, Win, Alt+F4) when captureSystemKeys is explicitly enabled;
    // relative mouse capture must never trap Windows users who left captureSystemKeys disabled.
    apply_system_key_capture_hints(capture_system_keys_);
    SDL_SetWindowKeyboardGrab(window_, capture_system_keys_);
    SDL_SetWindowRelativeMouseMode(window_, mouse_captured_);
    if (!mouse_captured_) {
      rel_mouse_x_acc_ = 0.0f;
      rel_mouse_y_acc_ = 0.0f;
    }
#if defined(__APPLE__)
    const bool should_capture = macos_should_capture_system_keys(
      streaming_.load(std::memory_order_acquire),
      capture_system_keys_,
      window_focused_,
      absolute_mouse_mode_,
      mouse_captured_
    );
    if (should_capture) {
      if (!macos_key_capture_attempted_) {
        macos_key_capture_attempted_ = true;
        macos_key_capture_ = std::make_unique<MacosKeyCapture>();
        auto shared_copy = shared_;
        if (!macos_key_capture_->start([shared_copy](const CapturedKeyEvent &key_ev) {
              push_sdl_captured_key_event(shared_copy, key_ev);
            })) {
          macos_key_capture_.reset();
        }
      }
      if (macos_key_capture_) {
        macos_key_capture_->set_active(true);
      }
    } else if (macos_key_capture_) {
      macos_key_capture_->set_active(false);
    }
#endif
  }

  void PlayerApp::toggle_fullscreen() {
    if (window_ == nullptr) {
      return;
    }
    fullscreen_ = !fullscreen_;
    SDL_SetWindowFullscreen(window_, fullscreen_);
  }

  void PlayerApp::release_pressed_keys() {
#if defined(__APPLE__)
    if (macos_key_capture_) {
      macos_key_capture_->clear_intercepted_keys();
    }
#endif
    if (pressed_keys_.empty()) {
      return;
    }
    const bool is_streaming = streaming_.load(std::memory_order_acquire);
    for (const auto &entry : pressed_keys_) {
      const KeyMapping &mapping = entry.second;
      if (is_streaming && mapping.vk != 0) {
        const char modifiers = mapping.extended ? MODIFIER_EXTENDED : 0;
        LiSendKeyboardEvent2(static_cast<short>(0x8000 | mapping.vk), KEY_ACTION_UP, modifiers, 0);
      }
    }
    pressed_keys_.clear();
  }

  bool PlayerApp::handle_local_hotkey(SDL_Scancode scancode, uint16_t effective_mod) {
    const LocalHotkey hotkey = detect_local_hotkey(scancode, effective_mod);
    if (hotkey == LocalHotkey::Quit) {
      release_pressed_keys();
      running_ = false;
      return true;
    }
    if (hotkey == LocalHotkey::ToggleGrab) {
      release_pressed_keys();
      mouse_captured_ = !mouse_captured_;
      apply_input_grab();
      return true;
    }
    if (hotkey == LocalHotkey::ToggleFullscreen) {
      release_pressed_keys();
      toggle_fullscreen();
      return true;
    }
    if (hotkey == LocalHotkey::ToggleStatsOverlay) {
      release_pressed_keys();
      show_stats_overlay_ = !show_stats_overlay_;
      if (!show_stats_overlay_) {
        stats_overlay_cache_.reset();
      }
      render_if_needed(true);
      return true;
    }
    if (hotkey == LocalHotkey::ToggleMic) {
      release_pressed_keys();
      mic_forwarder_.toggle_mute_or_manual();
      return true;
    }
    return false;
  }

  void PlayerApp::send_key_event(SDL_Scancode scancode, bool is_down, uint16_t sdl_mod) {
    if (!streaming_.load(std::memory_order_acquire)) {
      if (!is_down) {
        pressed_keys_.erase(static_cast<int>(scancode));
      }
      return;
    }

    const KeyMapping mapping = sdl_scancode_to_vk(scancode);
    if (mapping.vk == 0) {
      return;
    }
    const int scancode_key = static_cast<int>(scancode);
    if (is_down) {
      if (pressed_keys_.find(scancode_key) != pressed_keys_.end()) {
        return;
      }
      pressed_keys_[scancode_key] = mapping;
    } else if (pressed_keys_.erase(scancode_key) == 0) {
      return;
    }
    const char modifiers = sdl_keymod_to_li_modifiers(sdl_mod, mapping.extended);
    const char action = is_down ? KEY_ACTION_DOWN : KEY_ACTION_UP;
    LiSendKeyboardEvent2(static_cast<short>(0x8000 | mapping.vk), action, modifiers, 0);
  }

  void PlayerApp::sync_missing_modifiers_down(uint16_t sdl_mod) {
    if (!streaming_.load(std::memory_order_acquire)) {
      return;
    }
    static constexpr std::array<std::pair<uint16_t, SDL_Scancode>, 8> kModifierScancodes {{
      {SDL_KMOD_LCTRL, SDL_SCANCODE_LCTRL},
      {SDL_KMOD_RCTRL, SDL_SCANCODE_RCTRL},
      {SDL_KMOD_LSHIFT, SDL_SCANCODE_LSHIFT},
      {SDL_KMOD_RSHIFT, SDL_SCANCODE_RSHIFT},
      {SDL_KMOD_LALT, SDL_SCANCODE_LALT},
      {SDL_KMOD_RALT, SDL_SCANCODE_RALT},
      {SDL_KMOD_LGUI, SDL_SCANCODE_LGUI},
      {SDL_KMOD_RGUI, SDL_SCANCODE_RGUI},
    }};
    for (const auto &[mod_bit, mod_scancode] : kModifierScancodes) {
      if ((sdl_mod & mod_bit) != 0 && pressed_keys_.find(static_cast<int>(mod_scancode)) == pressed_keys_.end()) {
        send_key_event(mod_scancode, true, sdl_mod);
      }
    }
  }

  void PlayerApp::send_capslock_tap_pulse() {
    if (!streaming_.load(std::memory_order_acquire)) {
      return;
    }
    emit_capslock_tap_pulse([](short key_code, char action, char modifiers, char flags) {
      LiSendKeyboardEvent2(key_code, action, modifiers, flags);
    });
  }

  void PlayerApp::announce_connected_gamepads() {
    if (!streaming_.load(std::memory_order_acquire)) {
      return;
    }
    uint16_t mask = 0;
    struct ArrivalInfo {
      bool present = false;
      uint8_t li_type = LI_CTYPE_XBOX;
      uint32_t supported_buttons = 0;
      uint16_t capabilities = 0;
    };
    std::array<ArrivalInfo, 16> arrivals {};
    {
      std::lock_guard<std::mutex> lock(gamepads_mutex_);
      mask = active_gamepad_mask();
      for (int i = 0; i < static_cast<int>(gamepads_.size()); ++i) {
        if (gamepads_[i].controller != nullptr) {
          arrivals[i].present = true;
          arrivals[i].li_type = gamepads_[i].li_type;
          arrivals[i].supported_buttons = gamepads_[i].supported_buttons;
          arrivals[i].capabilities = gamepads_[i].capabilities;
        }
      }
    }
    for (int i = 0; i < static_cast<int>(arrivals.size()); ++i) {
      if (!arrivals[i].present) {
        continue;
      }
      LiSendControllerArrivalEvent(
        static_cast<uint8_t>(i),
        mask,
        arrivals[i].li_type,
        arrivals[i].supported_buttons,
        arrivals[i].capabilities
      );
      send_gamepad_battery(i);
      apply_gamepad_feedback(i, true);
      send_gamepad_state(i);
    }
  }

  void PlayerApp::handle_captured_key_event(const CapturedKeyEvent &key_ev) {
#if defined(__APPLE__)
    if (key_ev.action != CapturedKeyAction::Up &&
        !macos_should_capture_system_keys(
          streaming_.load(std::memory_order_acquire),
          capture_system_keys_,
          window_focused_,
          absolute_mouse_mode_,
          mouse_captured_
        )) {
      return;
    }
#endif
    if (key_ev.action == CapturedKeyAction::CapsLockTap) {
      send_capslock_tap_pulse();
      return;
    }
    if (key_ev.action == CapturedKeyAction::Down) {
      if (handle_local_hotkey(key_ev.scancode, key_ev.sdl_mod)) {
        return;
      }
      sync_missing_modifiers_down(key_ev.sdl_mod);
      send_key_event(key_ev.scancode, true, key_ev.sdl_mod);
      return;
    }
    release_captured_key_up(key_ev.scancode, key_ev.sdl_mod, [this](SDL_Scancode sc, uint16_t mod) {
      send_key_event(sc, false, mod);
    });
  }

  void PlayerApp::handle_sdl_event(const SDL_Event &ev) {
    if (sdl_wake_event_ != 0 && ev.type == sdl_wake_event_) {
      if (streaming_.load(std::memory_order_acquire)) {
        if (!initial_gamepads_announced_) {
          initial_gamepads_announced_ = true;
          announce_connected_gamepads();
        }
        if (!initial_grab_applied_ && window_ != nullptr) {
          window_focused_ = (SDL_GetWindowFlags(window_) & SDL_WINDOW_INPUT_FOCUS) != 0;
          if (window_focused_ || fullscreen_) {
            initial_grab_applied_ = true;
            if (!absolute_mouse_mode_ && !gamepad_overlay_.is_open()) {
              mouse_captured_ = true;
            }
            apply_input_grab();
          }
        }
      }
      apply_gamepad_feedback();
      return;
    }

    if (sdl_captured_key_event_ != 0 && ev.type == sdl_captured_key_event_) {
      handle_captured_key_event(unpack_captured_key_user_event(ev));
      return;
    }

    switch (ev.type) {
      case SDL_EVENT_QUIT:
      case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        running_ = false;
        return;

      case SDL_EVENT_WINDOW_FOCUS_GAINED:
        window_focused_ = true;
        if (fullscreen_ && streaming_.load(std::memory_order_acquire) && !absolute_mouse_mode_ && !gamepad_overlay_.is_open()) {
          mouse_captured_ = true;
        }
        apply_input_grab();
        return;

#if defined(__APPLE__)
      case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        {
          const double display_hz = query_window_display_refresh_hz(window_);
          present_gate_.set_display_hz(display_hz);
          deferred_frame_ = false;
          std::fprintf(
            stderr,
            "[player] window moved to display refresh=%.2fHz (present_gate=%s)\n",
            display_hz,
            present_gate_.is_proactive_gating_active() ? "active" : "passthrough"
          );
          std::fflush(stderr);
          return;
        }
#endif

      case SDL_EVENT_WINDOW_FOCUS_LOST:
        window_focused_ = false;
#if defined(__APPLE__)
        if (macos_key_capture_) {
          macos_key_capture_->set_active(false);
        }
#endif
        release_pressed_keys();
        release_gamepad_mouse_buttons();
        release_touchpad_click_buttons();
        cancel_all_controller_touches();
        touchpad_mouse_.reset();
        gamepad_chord_.reset();
        swallow_next_mouse_up_ = false;
        if (mouse_captured_) {
          mouse_captured_ = false;
        }
        restore_mouse_capture_after_overlay_ = false;
        apply_input_grab();
        return;

      case SDL_EVENT_KEY_DOWN:
      case SDL_EVENT_KEY_UP:
        {
          const bool is_down = (ev.type == SDL_EVENT_KEY_DOWN);
          if (is_down && ev.key.repeat) {
            return;
          }
          if (is_down) {
            int num_keys = 0;
            const bool *kb = SDL_GetKeyboardState(&num_keys);
            const auto scancode_down = [&](SDL_Scancode sc) -> bool {
              return kb != nullptr && static_cast<int>(sc) < num_keys && kb[sc];
            };
            const uint16_t effective_mod = combine_physical_modifier_mask(
              static_cast<uint16_t>(ev.key.mod),
              static_cast<uint16_t>(SDL_GetModState()),
              scancode_down(SDL_SCANCODE_LCTRL) || scancode_down(SDL_SCANCODE_RCTRL),
              scancode_down(SDL_SCANCODE_LALT) || scancode_down(SDL_SCANCODE_RALT),
              scancode_down(SDL_SCANCODE_LSHIFT) || scancode_down(SDL_SCANCODE_RSHIFT)
            );
            if (handle_local_hotkey(ev.key.scancode, effective_mod)) {
              return;
            }
          }

#if defined(__APPLE__)
          // On macOS, SDL3 emits only KEY_DOWN when CapsLock toggles ON and only KEY_UP
          // when CapsLock toggles OFF. Emit a complete paired VK_CAPITAL DOWN+UP tap on
          // every CapsLock event when CGEventTap is inactive so remote hosts toggle reliably.
          if (ev.key.scancode == SDL_SCANCODE_CAPSLOCK) {
            send_capslock_tap_pulse();
            return;
          }
#endif

          send_key_event(ev.key.scancode, is_down, static_cast<uint16_t>(ev.key.mod));
          return;
        }

      case SDL_EVENT_MOUSE_MOTION:
        {
          if (gamepad_overlay_.is_open()) {
            float rx = 0.0f;
            float ry = 0.0f;
            if (window_to_render_coords(ev.motion.x, ev.motion.y, rx, ry)) {
              const int hit = overlay_layout_.hit_test(rx, ry);
              if (hit >= 0 && gamepad_overlay_.set_selected_index(hit)) {
                render_if_needed(true);
              }
            }
            return;
          }
          if (!streaming_.load(std::memory_order_acquire)) {
            return;
          }
          if (mouse_captured_) {
            rel_mouse_x_acc_ += ev.motion.xrel;
            rel_mouse_y_acc_ += ev.motion.yrel;
            const int dx = static_cast<int>(std::trunc(rel_mouse_x_acc_));
            const int dy = static_cast<int>(std::trunc(rel_mouse_y_acc_));
            rel_mouse_x_acc_ -= static_cast<float>(dx);
            rel_mouse_y_acc_ -= static_cast<float>(dy);
            if (dx != 0 || dy != 0) {
              LiSendMouseMoveEvent(clamp_short(dx), clamp_short(dy));
            }
          } else if (window_ != nullptr) {
            int win_w = 0;
            int win_h = 0;
            SDL_GetWindowSize(window_, &win_w, &win_h);
            const int vid_w = video_decoder_.active_width() > 0 ? video_decoder_.active_width() : active_start_.width;
            const int vid_h = video_decoder_.active_height() > 0 ? video_decoder_.active_height() : active_start_.height;
            const SDL_Rect dst = compute_video_dst_rect(win_w, win_h, vid_w, vid_h);
            if (dst.w > 0 && dst.h > 0) {
              const int mx = static_cast<int>(std::lround(ev.motion.x));
              const int my = static_cast<int>(std::lround(ev.motion.y));
              const int rel_x = std::clamp(mx - dst.x, 0, dst.w);
              const int rel_y = std::clamp(my - dst.y, 0, dst.h);
              LiSendMousePositionEvent(
                clamp_short(rel_x),
                clamp_short(rel_y),
                clamp_short(dst.w),
                clamp_short(dst.h)
              );
            }
          }
          return;
        }

      case SDL_EVENT_MOUSE_BUTTON_DOWN:
      case SDL_EVENT_MOUSE_BUTTON_UP:
        {
          if (gamepad_overlay_.is_open()) {
            if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
              float rx = 0.0f;
              float ry = 0.0f;
              if (window_to_render_coords(ev.button.x, ev.button.y, rx, ry)) {
                const int hit = overlay_layout_.hit_test(rx, ry);
                if (hit >= 0) {
                  gamepad_overlay_.set_selected_index(hit);
                  handle_gamepad_overlay_action(
                    gamepad_overlay_.activate_item(static_cast<GamepadOverlayItem>(hit))
                  );
                  render_if_needed(true);
                } else if (hit == GamepadOverlayLayout::kHitScrim) {
                  close_gamepad_overlay();
                  swallow_next_mouse_up_ = true;
                  render_if_needed(true);
                }
              }
            }
            return;
          }
          if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP && swallow_next_mouse_up_) {
            swallow_next_mouse_up_ = false;
            return;
          }
          if (!streaming_.load(std::memory_order_acquire)) {
            return;
          }
          if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !mouse_captured_ && !absolute_mouse_mode_) {
            mouse_captured_ = true;
            apply_input_grab();
          }
          const int li_button = sdl_mouse_button_to_li(ev.button.button);
          if (li_button != 0) {
            const char action = (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) ? BUTTON_ACTION_PRESS : BUTTON_ACTION_RELEASE;
            LiSendMouseButtonEvent(action, li_button);
          }
          return;
        }

      case SDL_EVENT_MOUSE_WHEEL:
        {
          if (gamepad_overlay_.is_open() || !streaming_.load(std::memory_order_acquire)) {
            return;
          }
          const float direction = (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) ? -1.0f : 1.0f;
          const int v_delta = static_cast<int>(std::lround(ev.wheel.y * 120.0f * direction));
          const int h_delta = static_cast<int>(std::lround(ev.wheel.x * 120.0f * direction));
          if (v_delta != 0) {
            LiSendHighResScrollEvent(clamp_short(v_delta));
          }
          if (h_delta != 0) {
            LiSendHighResHScrollEvent(clamp_short(h_delta));
          }
          return;
        }

      case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
        if (!gamepad_overlay_.is_open() && streaming_.load(std::memory_order_acquire)) {
          const int slot = find_gamepad_slot(ev.gtouchpad.which);
          if (slot >= 0 && should_use_native_ps_touchpad(
                             gamepads_[slot].li_type,
                             gamepads_[slot].has_touchpad,
                             gamepad_mouse_.is_enabled(),
                             gamepad_overlay_.is_open(),
                             true
                           )) {
            if (ev.gtouchpad.touchpad == 0) {
              const uint32_t ptr_id = make_controller_touch_pointer_id(slot, ev.gtouchpad.touchpad, ev.gtouchpad.finger);
              auto &active = gamepads_[slot].active_touch_pointers;
              if (std::find(active.begin(), active.end(), ptr_id) == active.end()) {
                active.push_back(ptr_id);
              }
              LiSendControllerTouchEvent(
                static_cast<uint8_t>(slot),
                LI_TOUCH_EVENT_DOWN,
                ptr_id,
                clamp_touch_unit(ev.gtouchpad.x),
                clamp_touch_unit(ev.gtouchpad.y),
                clamp_touch_unit(ev.gtouchpad.pressure)
              );
            }
            return;
          }
          touchpad_mouse_.on_touch_down(
            ev.gtouchpad.touchpad,
            ev.gtouchpad.finger,
            ev.gtouchpad.x,
            ev.gtouchpad.y,
            ev.gtouchpad.timestamp
          );
        }
        return;

      case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
        if (!gamepad_overlay_.is_open() && streaming_.load(std::memory_order_acquire)) {
          const int slot = find_gamepad_slot(ev.gtouchpad.which);
          if (slot >= 0 && should_use_native_ps_touchpad(
                             gamepads_[slot].li_type,
                             gamepads_[slot].has_touchpad,
                             gamepad_mouse_.is_enabled(),
                             gamepad_overlay_.is_open(),
                             true
                           )) {
            if (ev.gtouchpad.touchpad == 0) {
              const uint32_t ptr_id = make_controller_touch_pointer_id(slot, ev.gtouchpad.touchpad, ev.gtouchpad.finger);
              const auto &active = gamepads_[slot].active_touch_pointers;
              if (std::find(active.begin(), active.end(), ptr_id) != active.end()) {
                LiSendControllerTouchEvent(
                  static_cast<uint8_t>(slot),
                  LI_TOUCH_EVENT_MOVE,
                  ptr_id,
                  clamp_touch_unit(ev.gtouchpad.x),
                  clamp_touch_unit(ev.gtouchpad.y),
                  clamp_touch_unit(ev.gtouchpad.pressure)
                );
              }
            }
            return;
          }
          const TouchpadMouseOutput out = touchpad_mouse_.on_touch_motion(
            ev.gtouchpad.touchpad,
            ev.gtouchpad.finger,
            ev.gtouchpad.x,
            ev.gtouchpad.y,
            ev.gtouchpad.timestamp
          );
          if (out.move_dx != 0 || out.move_dy != 0) {
            LiSendMouseMoveEvent(clamp_short(out.move_dx), clamp_short(out.move_dy));
          }
          if (out.scroll_v != 0) {
            LiSendHighResScrollEvent(clamp_short(out.scroll_v));
          }
          if (out.scroll_h != 0) {
            LiSendHighResHScrollEvent(clamp_short(out.scroll_h));
          }
        }
        return;

      case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
        if (!gamepad_overlay_.is_open() && streaming_.load(std::memory_order_acquire)) {
          const int slot = find_gamepad_slot(ev.gtouchpad.which);
          if (slot >= 0 && should_use_native_ps_touchpad(
                             gamepads_[slot].li_type,
                             gamepads_[slot].has_touchpad,
                             gamepad_mouse_.is_enabled(),
                             gamepad_overlay_.is_open(),
                             true
                           )) {
            if (ev.gtouchpad.touchpad == 0) {
              const uint32_t ptr_id = make_controller_touch_pointer_id(slot, ev.gtouchpad.touchpad, ev.gtouchpad.finger);
              auto &active = gamepads_[slot].active_touch_pointers;
              const auto it = std::find(active.begin(), active.end(), ptr_id);
              if (it != active.end()) {
                active.erase(it);
                LiSendControllerTouchEvent(
                  static_cast<uint8_t>(slot),
                  LI_TOUCH_EVENT_UP,
                  ptr_id,
                  clamp_touch_unit(ev.gtouchpad.x),
                  clamp_touch_unit(ev.gtouchpad.y),
                  clamp_touch_unit(ev.gtouchpad.pressure)
                );
              }
            }
            return;
          }
          const TouchpadMouseOutput out = touchpad_mouse_.on_touch_up(
            ev.gtouchpad.touchpad,
            ev.gtouchpad.finger,
            ev.gtouchpad.x,
            ev.gtouchpad.y,
            ev.gtouchpad.timestamp
          );
          if (!touchpad_click_left_down_ && !touchpad_click_right_down_) {
            if (out.left_click) {
              LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_LEFT);
              LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT);
            } else if (out.right_click) {
              LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_RIGHT);
              LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_RIGHT);
            }
          }
        }
        return;

      case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
        {
          if (gamepad_overlay_.is_open() || gamepad_mouse_.is_enabled() || !streaming_.load(std::memory_order_acquire)) {
            return;
          }
          const int slot = find_gamepad_slot(ev.gsensor.which);
          if (slot < 0) {
            return;
          }
          const auto &gp = gamepads_[slot];
          const auto sensor_type = static_cast<SDL_SensorType>(ev.gsensor.sensor);
          if (sensor_type == SDL_SENSOR_GYRO && (!gp.has_gyro || !gp.gyro_enabled)) {
            return;
          }
          if (sensor_type == SDL_SENSOR_ACCEL && (!gp.has_accel || !gp.accel_enabled)) {
            return;
          }
          uint8_t li_motion_type = 0;
          MotionVector3 vec {};
          if (!convert_sdl_sensor_to_li_motion(
                sensor_type,
                ev.gsensor.data[0],
                ev.gsensor.data[1],
                ev.gsensor.data[2],
                li_motion_type,
                vec
              )) {
            return;
          }
          LiSendControllerMotionEvent(static_cast<uint8_t>(slot), li_motion_type, vec.x, vec.y, vec.z);
          return;
        }

      case SDL_EVENT_JOYSTICK_BATTERY_UPDATED:
        {
          const int slot = find_gamepad_slot(ev.jbattery.which);
          if (slot < 0) {
            return;
          }
          const LiBatteryInfo battery = sdl_power_state_to_li_battery(ev.jbattery.state, ev.jbattery.percent);
          if (battery.state == LI_BATTERY_STATE_UNKNOWN) {
            return;
          }
          auto &gp = gamepads_[slot];
          if (gp.battery_state == battery.state && gp.battery_percentage == battery.percentage) {
            return;
          }
          gp.has_battery = true;
          gp.battery_state = battery.state;
          gp.battery_percentage = battery.percentage;
          send_gamepad_battery(slot);
          return;
        }

      case SDL_EVENT_GAMEPAD_ADDED:
        add_gamepad(ev.gdevice.which);
        return;

      case SDL_EVENT_GAMEPAD_REMOVED:
        remove_gamepad(ev.gdevice.which);
        return;

      case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
      case SDL_EVENT_GAMEPAD_BUTTON_UP:
        {
          const bool is_down = (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
          const auto btn = static_cast<SDL_GamepadButton>(ev.gbutton.button);
          const GamepadChordAction chord_action = gamepad_chord_.on_button(btn, is_down);
          if (chord_action == GamepadChordAction::TriggeredOpenOrToggle) {
            if (gamepad_overlay_.is_open()) {
              close_gamepad_overlay();
            } else {
              open_gamepad_overlay();
            }
            render_if_needed(true);
            return;
          }
          if (gamepad_overlay_.is_open()) {
            const GamepadOverlayAction overlay_action = gamepad_overlay_.on_button_event(btn, is_down);
            handle_gamepad_overlay_action(overlay_action);
            if (is_down) {
              render_if_needed(true);
            }
            return;
          }
          if (chord_action == GamepadChordAction::SwallowSuppressed) {
            const int clear_mask = gamepad_chord_.suppressed_li_button_mask();
            if (clear_mask != 0) {
              const int slot = find_gamepad_slot(ev.gbutton.which);
              if (slot >= 0 && (gamepads_[slot].buttons & clear_mask) != 0) {
                gamepads_[slot].buttons &= ~clear_mask;
                send_gamepad_state(slot);
              }
            }
            return;
          }

          // Map physical Steam Deck / non-PS (or pad-mouse mode) touchpad press to left/right click.
          // Native PS controllers send TOUCHPAD_FLAG directly to the host when pad-mouse mode is off.
          const int btn_slot = find_gamepad_slot(ev.gbutton.which);
          const bool native_ps_touch = (btn_slot >= 0) && should_use_native_ps_touchpad(
            gamepads_[btn_slot].li_type,
            gamepads_[btn_slot].has_touchpad,
            gamepad_mouse_.is_enabled(),
            gamepad_overlay_.is_open(),
            streaming_.load(std::memory_order_acquire)
          );
          if (btn == SDL_GAMEPAD_BUTTON_TOUCHPAD && !native_ps_touch) {
            if (is_down && (gamepad_mouse_.is_enabled() || touchpad_mouse_.has_active_touch())) {
              if (touchpad_click_left_down_ || touchpad_click_right_down_) {
                return;
              }
              const bool two_finger = (touchpad_mouse_.max_active_fingers_on_pad() >= 2);
              if (streaming_.load(std::memory_order_acquire)) {
                LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, two_finger ? BUTTON_RIGHT : BUTTON_LEFT);
              }
              if (two_finger) {
                touchpad_click_right_down_ = true;
              } else {
                touchpad_click_left_down_ = true;
              }
              return;
            }
            if (!is_down && (touchpad_click_left_down_ || touchpad_click_right_down_)) {
              release_touchpad_click_buttons();
              return;
            }
          }

          if (gamepad_mouse_.is_enabled()) {
            const GamepadMouseButtonEvent mbtn = gamepad_mouse_.update_button(btn, is_down);
            if (mbtn.consumed) {
              if (mbtn.action != 0 && streaming_.load(std::memory_order_acquire)) {
                LiSendMouseButtonEvent(mbtn.action > 0 ? BUTTON_ACTION_PRESS : BUTTON_ACTION_RELEASE, mbtn.li_button);
              }
              return;
            }
          }

          const int slot = find_gamepad_slot(ev.gbutton.which);
          if (slot < 0) {
            return;
          }
          const int flag = sdl_controller_button_to_li_flag(btn);
          if (flag == 0) {
            return;
          }
          if (is_down) {
            gamepads_[slot].buttons |= flag;
          } else {
            gamepads_[slot].buttons &= ~flag;
          }
          send_gamepad_state(slot);
          return;
        }

      case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        {
          const auto axis = static_cast<SDL_GamepadAxis>(ev.gaxis.axis);
          if (gamepad_overlay_.is_open()) {
            if (gamepad_overlay_.on_axis_event(axis, ev.gaxis.value, std::chrono::steady_clock::now())) {
              render_if_needed(true);
            }
            return;
          }

          const int slot = find_gamepad_slot(ev.gaxis.which);
          if (slot < 0) {
            return;
          }
          auto &gp = gamepads_[slot];
          switch (axis) {
            case SDL_GAMEPAD_AXIS_LEFTX:
              if (gamepad_mouse_.is_enabled()) {
                gamepad_mouse_.set_move_stick_x(ev.gaxis.value);
                return;
              }
              gp.lx = ev.gaxis.value;
              break;
            case SDL_GAMEPAD_AXIS_LEFTY:
              if (gamepad_mouse_.is_enabled()) {
                gamepad_mouse_.set_move_stick_y(ev.gaxis.value);
                return;
              }
              gp.ly = invert_stick_y(ev.gaxis.value);
              break;
            case SDL_GAMEPAD_AXIS_RIGHTX:
              if (gamepad_mouse_.is_enabled()) {
                gamepad_mouse_.set_scroll_stick_x(ev.gaxis.value);
                return;
              }
              gp.rx = ev.gaxis.value;
              break;
            case SDL_GAMEPAD_AXIS_RIGHTY:
              if (gamepad_mouse_.is_enabled()) {
                gamepad_mouse_.set_scroll_stick_y(ev.gaxis.value);
                return;
              }
              gp.ry = invert_stick_y(ev.gaxis.value);
              break;
            case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
              if (gamepad_mouse_.is_enabled()) {
                int lc = 0;
                int rc = 0;
                gamepad_mouse_.update_triggers(sdl_trigger_to_byte(ev.gaxis.value), gp.right_trigger, lc, rc);
                gp.left_trigger = sdl_trigger_to_byte(ev.gaxis.value);
                if (rc != 0 && streaming_.load(std::memory_order_acquire)) {
                  LiSendMouseButtonEvent(rc > 0 ? BUTTON_ACTION_PRESS : BUTTON_ACTION_RELEASE, BUTTON_RIGHT);
                }
                return;
              }
              gp.left_trigger = sdl_trigger_to_byte(ev.gaxis.value);
              break;
            case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
              if (gamepad_mouse_.is_enabled()) {
                int lc = 0;
                int rc = 0;
                gamepad_mouse_.update_triggers(gp.left_trigger, sdl_trigger_to_byte(ev.gaxis.value), lc, rc);
                gp.right_trigger = sdl_trigger_to_byte(ev.gaxis.value);
                if (lc != 0 && streaming_.load(std::memory_order_acquire)) {
                  LiSendMouseButtonEvent(lc > 0 ? BUTTON_ACTION_PRESS : BUTTON_ACTION_RELEASE, BUTTON_LEFT);
                }
                return;
              }
              gp.right_trigger = sdl_trigger_to_byte(ev.gaxis.value);
              break;
            default:
              return;
          }
          send_gamepad_state(slot);
          return;
        }

      default:
        return;
    }
  }

  void PlayerApp::render_if_needed(bool force_redraw) {
    if (renderer_ == nullptr) {
      return;
    }

    const bool current_hdr = hdr_active_.load(std::memory_order_acquire);
#if defined(__APPLE__)
    const int live_fps = active_stream_fps_.load(std::memory_order_acquire);
    if (live_fps > 0) {
      present_gate_.set_stream_fps(static_cast<double>(live_fps));
    }
    const bool hdr_pending = (texture_ != nullptr && texture_hdr_ != current_hdr);
    if (!force_redraw && !hdr_pending) {
      if (!present_gate_.allow_present(MacosPresentGate::Clock::now())) {
        deferred_frame_ = true;
        return;
      }
    }
    deferred_frame_ = false;
#endif
    const bool got_frame = video_decoder_.consume_latest_frame(pending_frame_);
    const bool hdr_changed = (texture_ != nullptr && texture_hdr_ != current_hdr);
    if (!got_frame && !force_redraw && !hdr_changed) {
      return;
    }

    const auto render_start = got_frame ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point {};
    bool updated_frame_slot = false;

    if (got_frame) {
#if defined(__APPLE__)
      if (pending_frame_.has_pixel_buffer()) {
        if (metal_zero_copy_enabled_ && pending_frame_.width > 0 && pending_frame_.height > 0 && pending_frame_.format != FramePixelFormat::None) {
          const SDL_PixelFormat sdl_fmt = (pending_frame_.format == FramePixelFormat::P010) ? SDL_PIXELFORMAT_P010 : SDL_PIXELFORMAT_NV12;
          const SDL_Colorspace desired_colorspace = select_video_colorspace(pending_frame_, current_hdr);
          const int coded_w = pending_frame_.coded_width > 0 ? pending_frame_.coded_width : pending_frame_.width;
          const int coded_h = pending_frame_.coded_height > 0 ? pending_frame_.coded_height : pending_frame_.height;
          SDL_Texture *new_texture = create_metal_zero_copy_texture(
            renderer_,
            pending_frame_.pixel_buffer(),
            coded_w,
            coded_h,
            sdl_fmt,
            desired_colorspace
          );
          if (new_texture != nullptr) {
            // Defer release of the previously rendered CVPixelBufferRef until max_drawables presents pass.
            in_flight_pixel_buffers_.push_previous(render_frame_.pixel_buffer());
            updated_frame_slot = true;
            if (texture_ != nullptr) {
              SDL_DestroyTexture(texture_);
            }
            texture_ = new_texture;
            render_frame_ = std::move(pending_frame_);
            texture_width_ = render_frame_.width;
            texture_height_ = render_frame_.height;
            texture_coded_width_ = coded_w;
            texture_coded_height_ = coded_h;
            texture_format_ = render_frame_.format;
            texture_colorspace_ = desired_colorspace;
            texture_hdr_ = current_hdr;
            texture_is_zero_copy_ = true;
            if (!logged_zero_copy_active_ || logged_zero_copy_format_ != render_frame_.format || logged_zero_copy_colorspace_ != desired_colorspace || logged_zero_copy_hdr_ != current_hdr) {
              logged_zero_copy_active_ = true;
              logged_zero_copy_format_ = render_frame_.format;
              logged_zero_copy_colorspace_ = desired_colorspace;
              logged_zero_copy_hdr_ = current_hdr;
              const char *matrix_label = SDL_ISCOLORSPACE_MATRIX_BT2020_NCL(desired_colorspace)
                                           ? "bt2020"
                                           : (SDL_ISCOLORSPACE_MATRIX_BT601(desired_colorspace) ? "bt601" : "bt709");
              std::fprintf(
                stderr,
                "[player] metal zero-copy active (CVPixelBuffer -> Metal, format=%s, range=%s, matrix=%s, hdr=%s)\n",
                frame_pixel_format_label(render_frame_.format),
                SDL_ISCOLORSPACE_FULL_RANGE(desired_colorspace) ? "full" : "limited",
                matrix_label,
                current_hdr ? "true" : "false"
              );
              std::fflush(stderr);
            }
          } else {
            // Keep the prior valid texture/frame on screen to avoid a single-frame black flash.
            std::fprintf(
              stderr,
              "[player] metal zero-copy texture wrap failed (%dx%d fmt=%s hdr=%s: %s); disabling zero-copy and falling back to CPU transfer\n",
              coded_w,
              coded_h,
              frame_pixel_format_label(pending_frame_.format),
              current_hdr ? "true" : "false",
              SDL_GetError()
            );
            std::fflush(stderr);
            metal_zero_copy_enabled_ = false;
            video_decoder_.set_zero_copy_enabled(false);
            pending_frame_.release_pixel_buffer();
            pending_frame_.format = FramePixelFormat::None;
          }
        } else {
          // Zero-copy was disabled after a frame was queued; drop it and keep the prior valid frame.
          pending_frame_.release_pixel_buffer();
          pending_frame_.format = FramePixelFormat::None;
        }
      } else {
        in_flight_pixel_buffers_.push_previous(render_frame_.pixel_buffer());
        updated_frame_slot = true;
        std::swap(render_frame_, pending_frame_);
        pending_frame_.release_pixel_buffer();
      }
#elif defined(_WIN32)
      if (pending_frame_.has_d3d11_slot()) {
        if (d3d11_zero_copy_enabled_ && d3d11_presenter_ && pending_frame_.width > 0 && pending_frame_.height > 0 && pending_frame_.format != FramePixelFormat::None) {
          const SDL_Colorspace desired_colorspace = select_video_colorspace(pending_frame_, current_hdr);
          const int coded_w = pending_frame_.coded_width > 0 ? pending_frame_.coded_width : pending_frame_.width;
          const int coded_h = pending_frame_.coded_height > 0 ? pending_frame_.coded_height : pending_frame_.height;
          const WindowsD3D11AcquireResult acquired = d3d11_presenter_->acquire_sdl_texture(
            renderer_,
            pending_frame_.d3d11_slot_index(),
            pending_frame_.d3d11_slot_generation(),
            coded_w,
            coded_h,
            pending_frame_.format,
            desired_colorspace
          );
          if (acquired.texture != nullptr) {
            if (texture_ != nullptr && !texture_is_zero_copy_) {
              SDL_DestroyTexture(texture_);
            }
            updated_frame_slot = true;
            texture_ = acquired.texture;
            render_frame_ = std::move(pending_frame_);
            texture_width_ = render_frame_.width;
            texture_height_ = render_frame_.height;
            texture_coded_width_ = coded_w;
            texture_coded_height_ = coded_h;
            texture_format_ = render_frame_.format;
            texture_colorspace_ = desired_colorspace;
            texture_hdr_ = current_hdr;
            texture_is_zero_copy_ = true;
            if (!logged_zero_copy_active_ || logged_zero_copy_format_ != render_frame_.format || logged_zero_copy_colorspace_ != desired_colorspace || logged_zero_copy_hdr_ != current_hdr) {
              logged_zero_copy_active_ = true;
              logged_zero_copy_format_ = render_frame_.format;
              logged_zero_copy_colorspace_ = desired_colorspace;
              logged_zero_copy_hdr_ = current_hdr;
              const char *matrix_label = SDL_ISCOLORSPACE_MATRIX_BT2020_NCL(desired_colorspace)
                                           ? "bt2020"
                                           : (SDL_ISCOLORSPACE_MATRIX_BT601(desired_colorspace) ? "bt601" : "bt709");
              std::fprintf(
                stderr,
                "[player] d3d11 zero-copy active (D3D11VA -> D3D11, format=%s, range=%s, matrix=%s, hdr=%s)\n",
                frame_pixel_format_label(render_frame_.format),
                SDL_ISCOLORSPACE_FULL_RANGE(desired_colorspace) ? "full" : "limited",
                matrix_label,
                current_hdr ? "true" : "false"
              );
              std::fflush(stderr);
            }
          } else if (acquired.stale) {
            // Slot was overwritten by a newer decoded frame before consumption; keep prior frame.
            pending_frame_.clear_d3d11_slot();
            pending_frame_.format = FramePixelFormat::None;
          } else {
            std::fprintf(
              stderr,
              "[player] d3d11 zero-copy texture wrap failed (%dx%d fmt=%s hdr=%s: %s); disabling zero-copy and falling back to CPU transfer\n",
              coded_w,
              coded_h,
              frame_pixel_format_label(pending_frame_.format),
              current_hdr ? "true" : "false",
              acquired.error.c_str()
            );
            std::fflush(stderr);
            d3d11_zero_copy_enabled_ = false;
            video_decoder_.set_zero_copy_enabled(false);
            pending_frame_.clear_d3d11_slot();
            pending_frame_.format = FramePixelFormat::None;
          }
        } else {
          pending_frame_.clear_d3d11_slot();
          pending_frame_.format = FramePixelFormat::None;
        }
      } else {
        updated_frame_slot = true;
        std::swap(render_frame_, pending_frame_);
        pending_frame_.clear_d3d11_slot();
      }
#elif defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF)
      if (pending_frame_.has_vaapi_frame()) {
        if (linux_vaapi_zero_copy_enabled_ && linux_vaapi_presenter_ && pending_frame_.width > 0 && pending_frame_.height > 0 && pending_frame_.format != FramePixelFormat::None) {
          const SDL_Colorspace desired_colorspace = select_video_colorspace(pending_frame_, current_hdr);
          const int coded_w = pending_frame_.coded_width > 0 ? pending_frame_.coded_width : pending_frame_.width;
          const int coded_h = pending_frame_.coded_height > 0 ? pending_frame_.coded_height : pending_frame_.height;
          const LinuxVaapiAcquireResult acquired = linux_vaapi_presenter_->acquire_sdl_texture(
            renderer_,
            pending_frame_.vaapi_frame(),
            coded_w,
            coded_h,
            pending_frame_.format,
            desired_colorspace
          );
          if (acquired.texture != nullptr) {
            if (texture_ != nullptr && !texture_is_zero_copy_) {
              SDL_DestroyTexture(texture_);
            }
            updated_frame_slot = true;
            texture_ = acquired.texture;
            render_frame_ = std::move(pending_frame_);
            texture_width_ = render_frame_.width;
            texture_height_ = render_frame_.height;
            texture_coded_width_ = coded_w;
            texture_coded_height_ = coded_h;
            texture_format_ = render_frame_.format;
            texture_colorspace_ = desired_colorspace;
            texture_hdr_ = current_hdr;
            texture_is_zero_copy_ = true;
            if (!logged_zero_copy_active_ || logged_zero_copy_format_ != render_frame_.format || logged_zero_copy_colorspace_ != desired_colorspace || logged_zero_copy_hdr_ != current_hdr) {
              logged_zero_copy_active_ = true;
              logged_zero_copy_format_ = render_frame_.format;
              logged_zero_copy_colorspace_ = desired_colorspace;
              logged_zero_copy_hdr_ = current_hdr;
              const char *matrix_label = SDL_ISCOLORSPACE_MATRIX_BT2020_NCL(desired_colorspace)
                                           ? "bt2020"
                                           : (SDL_ISCOLORSPACE_MATRIX_BT601(desired_colorspace) ? "bt601" : "bt709");
              std::fprintf(
                stderr,
                "[player] vaapi egl dma-buf zero-copy active (target=GL_TEXTURE_EXTERNAL_OES, format=%s, range=%s, matrix=%s, hdr=%s)\n",
                frame_pixel_format_label(render_frame_.format),
                SDL_ISCOLORSPACE_FULL_RANGE(desired_colorspace) ? "full" : "limited",
                matrix_label,
                current_hdr ? "true" : "false"
              );
              std::fflush(stderr);
            }
          } else {
            std::fprintf(
              stderr,
              "[player] vaapi egl zero-copy import failed (target=GL_TEXTURE_EXTERNAL_OES, %dx%d fmt=%s: %s); disabling zero-copy and falling back to CPU transfer\n",
              coded_w,
              coded_h,
              frame_pixel_format_label(pending_frame_.format),
              acquired.error.c_str()
            );
            std::fflush(stderr);
            linux_vaapi_zero_copy_enabled_ = false;
            video_decoder_.set_zero_copy_enabled(false);
            pending_frame_.release_vaapi_frame();
            pending_frame_.format = FramePixelFormat::None;
          }
        } else {
          pending_frame_.release_vaapi_frame();
          pending_frame_.format = FramePixelFormat::None;
        }
      } else {
        updated_frame_slot = true;
        std::swap(render_frame_, pending_frame_);
        pending_frame_.release_vaapi_frame();
      }
#else
      updated_frame_slot = true;
      std::swap(render_frame_, pending_frame_);
#endif
    }

    if ((updated_frame_slot || hdr_changed) && render_frame_.width > 0 && render_frame_.height > 0 && render_frame_.format != FramePixelFormat::None) {
      const SDL_Colorspace desired_colorspace = select_video_colorspace(render_frame_, current_hdr);
#if defined(__APPLE__)
      if (render_frame_.has_pixel_buffer()) {
        if (hdr_changed && metal_zero_copy_enabled_ && texture_colorspace_ != desired_colorspace) {
          const SDL_PixelFormat sdl_fmt = (render_frame_.format == FramePixelFormat::P010) ? SDL_PIXELFORMAT_P010 : SDL_PIXELFORMAT_NV12;
          const int coded_w = render_frame_.coded_width > 0 ? render_frame_.coded_width : render_frame_.width;
          const int coded_h = render_frame_.coded_height > 0 ? render_frame_.coded_height : render_frame_.height;
          if (SDL_Texture *rebound = create_metal_zero_copy_texture(
                renderer_,
                render_frame_.pixel_buffer(),
                coded_w,
                coded_h,
                sdl_fmt,
                desired_colorspace
              );
              rebound != nullptr) {
            if (texture_ != nullptr) {
              SDL_DestroyTexture(texture_);
            }
            texture_ = rebound;
            texture_colorspace_ = desired_colorspace;
            texture_hdr_ = current_hdr;
            texture_is_zero_copy_ = true;
          }
        }
      } else
#elif defined(_WIN32)
      if (render_frame_.has_d3d11_slot()) {
        if (hdr_changed && d3d11_zero_copy_enabled_ && d3d11_presenter_ && texture_colorspace_ != desired_colorspace) {
          const int coded_w = render_frame_.coded_width > 0 ? render_frame_.coded_width : render_frame_.width;
          const int coded_h = render_frame_.coded_height > 0 ? render_frame_.coded_height : render_frame_.height;
          const WindowsD3D11AcquireResult rebound = d3d11_presenter_->rebind_presented_texture(
            renderer_,
            render_frame_.d3d11_slot_index(),
            render_frame_.d3d11_slot_generation(),
            coded_w,
            coded_h,
            render_frame_.format,
            desired_colorspace
          );
          if (rebound.texture != nullptr) {
            texture_ = rebound.texture;
            texture_colorspace_ = desired_colorspace;
            texture_hdr_ = current_hdr;
            texture_is_zero_copy_ = true;
          } else if (!rebound.stale && !rebound.error.empty()) {
            std::fprintf(
              stderr,
              "[player] d3d11 HDR colorspace rebind failed (%s); keeping prior texture\n",
              rebound.error.c_str()
            );
            std::fflush(stderr);
          }
        }
      } else
#elif defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF)
      if (render_frame_.has_vaapi_frame()) {
        if (hdr_changed && linux_vaapi_zero_copy_enabled_ && linux_vaapi_presenter_ && texture_colorspace_ != desired_colorspace) {
          const int coded_w = render_frame_.coded_width > 0 ? render_frame_.coded_width : render_frame_.width;
          const int coded_h = render_frame_.coded_height > 0 ? render_frame_.coded_height : render_frame_.height;
          const LinuxVaapiAcquireResult rebound = linux_vaapi_presenter_->acquire_sdl_texture(
            renderer_,
            render_frame_.vaapi_frame(),
            coded_w,
            coded_h,
            render_frame_.format,
            desired_colorspace
          );
          if (rebound.texture != nullptr) {
            texture_ = rebound.texture;
            texture_colorspace_ = desired_colorspace;
            texture_hdr_ = current_hdr;
            texture_is_zero_copy_ = true;
          } else if (!rebound.error.empty()) {
            std::fprintf(
              stderr,
              "[player] vaapi HDR colorspace rebind failed (%s); keeping prior texture\n",
              rebound.error.c_str()
            );
            std::fflush(stderr);
          }
        }
      } else
#endif
      {
        if (texture_ == nullptr || texture_is_zero_copy_ || texture_width_ != render_frame_.width || texture_height_ != render_frame_.height || texture_format_ != render_frame_.format || texture_colorspace_ != desired_colorspace || texture_hdr_ != current_hdr) {
          if (texture_ != nullptr) {
#if defined(_WIN32) || (defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF))
            if (!texture_is_zero_copy_) {
              SDL_DestroyTexture(texture_);
            }
#else
            SDL_DestroyTexture(texture_);
#endif
            texture_ = nullptr;
          }
          SDL_PixelFormat sdl_fmt = SDL_PIXELFORMAT_IYUV;
          if (render_frame_.format == FramePixelFormat::P010) {
            sdl_fmt = SDL_PIXELFORMAT_P010;
          } else if (render_frame_.format == FramePixelFormat::NV12) {
            sdl_fmt = SDL_PIXELFORMAT_NV12;
          }
          const SDL_PropertiesID tex_props = SDL_CreateProperties();
          if (tex_props != 0) {
            SDL_SetNumberProperty(tex_props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, static_cast<Sint64>(sdl_fmt));
            SDL_SetNumberProperty(tex_props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STREAMING);
            SDL_SetNumberProperty(tex_props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, render_frame_.width);
            SDL_SetNumberProperty(tex_props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, render_frame_.height);
            SDL_SetNumberProperty(tex_props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, static_cast<Sint64>(desired_colorspace));
            texture_ = SDL_CreateTextureWithProperties(renderer_, tex_props);
            SDL_DestroyProperties(tex_props);
          }
          if (texture_ != nullptr) {
            SDL_SetTextureScaleMode(texture_, SDL_SCALEMODE_LINEAR);
            texture_width_ = render_frame_.width;
            texture_height_ = render_frame_.height;
            texture_coded_width_ = render_frame_.width;
            texture_coded_height_ = render_frame_.height;
            texture_format_ = render_frame_.format;
            texture_colorspace_ = desired_colorspace;
            texture_hdr_ = current_hdr;
            texture_is_zero_copy_ = false;
          } else {
            std::fprintf(
              stderr,
              "[player] SDL_CreateTextureWithProperties failed (%dx%d fmt=%d hdr=%s): %s\n",
              render_frame_.width,
              render_frame_.height,
              static_cast<int>(render_frame_.format),
              current_hdr ? "true" : "false",
              SDL_GetError()
            );
            std::fflush(stderr);
            texture_width_ = 0;
            texture_height_ = 0;
            texture_coded_width_ = 0;
            texture_coded_height_ = 0;
            texture_format_ = FramePixelFormat::None;
            texture_colorspace_ = SDL_COLORSPACE_UNKNOWN;
            texture_hdr_ = false;
            texture_is_zero_copy_ = false;
          }
        }

        if (texture_ != nullptr) {
          bool uploaded = false;
          if (render_frame_.format == FramePixelFormat::P010 || render_frame_.format == FramePixelFormat::NV12) {
            uploaded = SDL_UpdateNVTexture(
              texture_,
              nullptr,
              render_frame_.y_plane.data(),
              render_frame_.y_pitch,
              render_frame_.u_or_uv_plane.data(),
              render_frame_.uv_pitch
            );
          } else {
            uploaded = SDL_UpdateYUVTexture(
              texture_,
              nullptr,
              render_frame_.y_plane.data(),
              render_frame_.y_pitch,
              render_frame_.u_or_uv_plane.data(),
              render_frame_.uv_pitch,
              render_frame_.v_plane.data(),
              render_frame_.uv_pitch
            );
          }
          if (!uploaded && !logged_cpu_upload_failure_) {
            logged_cpu_upload_failure_ = true;
            const char *cpu_renderer_name = SDL_GetRendererName(renderer_);
            std::fprintf(
              stderr,
              "[player] SDL CPU texture upload failed (%dx%d fmt=%s renderer=%s): %s\n",
              render_frame_.width,
              render_frame_.height,
              frame_pixel_format_label(render_frame_.format),
              cpu_renderer_name != nullptr ? cpu_renderer_name : "unknown",
              SDL_GetError()
            );
            std::fflush(stderr);
          }
        }
      }
    }

    int out_w = 0;
    int out_h = 0;
    SDL_GetCurrentRenderOutputSize(renderer_, &out_w, &out_h);
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    if (texture_ != nullptr && texture_width_ > 0 && texture_height_ > 0) {
      const SDL_Rect dst = compute_video_dst_rect(out_w, out_h, texture_width_, texture_height_);
      const SDL_FRect dst_f {
        static_cast<float>(dst.x),
        static_cast<float>(dst.y),
        static_cast<float>(dst.w),
        static_cast<float>(dst.h),
      };
      SDL_FRect src_f {};
      const SDL_FRect *src_ptr = nullptr;
      if (texture_is_zero_copy_) {
#if defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF)
        const LinuxVaapiCropRect crop = compute_vaapi_crop_rect(
          texture_width_,
          texture_height_,
          texture_coded_width_,
          texture_coded_height_
        );
#else
        const WindowsD3D11CropRect crop = compute_d3d11_crop_rect(
          texture_width_,
          texture_height_,
          texture_coded_width_,
          texture_coded_height_
        );
#endif
        if (crop.needs_crop) {
          src_f = SDL_FRect {
            static_cast<float>(crop.x),
            static_cast<float>(crop.y),
            static_cast<float>(crop.w),
            static_cast<float>(crop.h),
          };
          src_ptr = &src_f;
        }
      }
      SDL_RenderTexture(renderer_, texture_, src_ptr, &dst_f);
    }
    if (show_stats_overlay_) {
      OverlayMetrics metrics;
      metrics.width = last_stats_.width > 0 ? last_stats_.width : (texture_width_ > 0 ? texture_width_ : active_start_.width);
      metrics.height = last_stats_.height > 0 ? last_stats_.height : (texture_height_ > 0 ? texture_height_ : active_start_.height);
      metrics.rx_fps = last_stats_.fps;
      metrics.dec_fps = last_stats_.decoded_fps;
      metrics.pending_frames = last_stats_.pending_frames;
      metrics.rtt_ms = last_stats_.rtt_ms;
      metrics.rtt_variance_ms = last_stats_.rtt_variance_ms;
      metrics.bitrate_mbps = measured_bitrate_mbps_;
      metrics.frame_loss_pct = last_stats_.frame_loss_pct;
      metrics.total_dropped_frames = last_stats_.dropped_frames;
      metrics.rtp_video_pps = last_stats_.rtp_video_pps;
      metrics.rtp_fec_pps = last_stats_.rtp_fec_pps;
      metrics.stall_detected = stall_detected_;
      metrics.host_latency_ms = last_stats_.host_latency_ms;
      metrics.decode_latency_ms = last_stats_.decode_latency_ms;
      metrics.render_latency_ms = last_stats_.render_latency_ms;
      metrics.codec_label = video_format_label(active_video_format_.load(std::memory_order_acquire));
      metrics.hardware_decode = video_decoder_.using_hardware();
      metrics.hdr_active = current_hdr;
      metrics.is_10bit = video_decoder_.is_10bit();
      stats_overlay_cache_.render(renderer_, out_w, out_h, metrics);
    }
    if (gamepad_overlay_.is_open()) {
      overlay_layout_ = gamepad_overlay_cache_.render(
        renderer_,
        out_w,
        out_h,
        gamepad_overlay_.selected_index(),
        build_gamepad_overlay_snapshot()
      );
    }
#if defined(__APPLE__)
    const auto present_start = MacosPresentGate::Clock::now();
    SDL_RenderPresent(renderer_);
    const auto present_us = std::chrono::duration_cast<std::chrono::microseconds>(
                              MacosPresentGate::Clock::now() - present_start
    )
                              .count();
    present_gate_.record_present(present_start, present_us);
#else
    SDL_RenderPresent(renderer_);
#endif
#if defined(__APPLE__)
    if (updated_frame_slot) {
      // Evict only after SDL_RenderPresent returns so the drawable ring has retired GPU reads.
      in_flight_pixel_buffers_.trim();
    }
#endif
    // Measure end-to-end client texture upload, draw, HUD, and present/VSync time.
    if (got_frame) {
      const auto render_us = std::chrono::duration_cast<std::chrono::microseconds>(
                               std::chrono::steady_clock::now() - render_start
      )
                               .count();
      if (render_us >= 0) {
        render_time_us_sum_ += static_cast<uint64_t>(render_us);
        render_time_samples_ += 1;
      }
    }
  }

  void PlayerApp::maybe_emit_stats() {
    if (!streaming_.load(std::memory_order_acquire)) {
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!stats_clock_initialized_) {
      // Anchor the first stats interval once streaming begins so handshake time doesn't skew tick #1.
      last_stats_time_ = now;
      stats_clock_initialized_ = true;
      (void) video_decoder_.take_stats();
      RTP_VIDEO_STATS baseline {};
      LiGetRTPVideoStats(&baseline);
      last_rtp_video_packets_ = baseline.packetCountVideo;
      last_rtp_fec_packets_ = baseline.packetCountFec;
      render_time_us_sum_ = 0;
      render_time_samples_ = 0;
      return;
    }

    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_stats_time_).count();
    if (elapsed_ms < 1000) {
      return;
    }

    const double elapsed_sec = static_cast<double>(elapsed_ms) / 1000.0;
    const VideoDecodeStats dec_stats = video_decoder_.take_stats();

    uint32_t rtt_ms = 0;
    uint32_t rtt_var = 0;
    LiGetEstimatedRttInfo(&rtt_ms, &rtt_var);

    RTP_VIDEO_STATS rtp_stats {};
    LiGetRTPVideoStats(&rtp_stats);
    const uint32_t delta_video_pkts = rtp_stats.packetCountVideo - last_rtp_video_packets_;
    const uint32_t delta_fec_pkts = rtp_stats.packetCountFec - last_rtp_fec_packets_;
    last_rtp_video_packets_ = rtp_stats.packetCountVideo;
    last_rtp_fec_packets_ = rtp_stats.packetCountFec;

    const int pending_frames = std::max(0, LiGetPendingVideoFrames());

    double frame_loss_pct = 0.0;
    bool stall_detected = false;
    const uint64_t total_expected = dec_stats.received_frames + dec_stats.dropped_frames;
    if (total_expected > 0) {
      frame_loss_pct = (static_cast<double>(dec_stats.dropped_frames) * 100.0) / static_cast<double>(total_expected);
    } else if (delta_video_pkts > 0) {
      // RTP video packets arrived during this interval yet zero complete frames assembled (FEC blackout).
      frame_loss_pct = 100.0;
      stall_detected = true;
    }
    stall_detected_ = stall_detected;

    double render_latency_ms = 0.0;
    if (render_time_samples_ > 0) {
      render_latency_ms = static_cast<double>(render_time_us_sum_) / (1000.0 * static_cast<double>(render_time_samples_));
    }
    render_time_us_sum_ = 0;
    render_time_samples_ = 0;

    measured_bitrate_mbps_ = (static_cast<double>(dec_stats.received_bytes) * 8.0) / (elapsed_sec * 1000000.0);

    PlayerStats stats;
    stats.fps = static_cast<double>(dec_stats.received_frames) / elapsed_sec;
    stats.decoded_fps = static_cast<double>(dec_stats.decoded_frames) / elapsed_sec;
    stats.rtt_ms = rtt_ms;
    stats.width = video_decoder_.active_width() > 0 ? video_decoder_.active_width() : active_start_.width;
    stats.height = video_decoder_.active_height() > 0 ? video_decoder_.active_height() : active_start_.height;
    stats.rtt_variance_ms = rtt_var;
    stats.bitrate_mbps = measured_bitrate_mbps_;
    stats.frame_loss_pct = frame_loss_pct;
    stats.dropped_frames = dec_stats.total_dropped_frames;
    stats.rtp_video_pps = static_cast<double>(delta_video_pkts) / elapsed_sec;
    stats.rtp_fec_pps = static_cast<double>(delta_fec_pkts) / elapsed_sec;
    stats.pending_frames = pending_frames;
    stats.host_latency_ms = dec_stats.host_latency_ms;
    stats.decode_latency_ms = dec_stats.decode_latency_ms;
    stats.render_latency_ms = render_latency_ms;
    last_stats_ = stats;
    shared_->emitter->emit_stats(stats);
    last_stats_time_ = now;
    // Only force an idle redraw when no frames decoded in this interval; active streams
    // pick up the refreshed HUD values on the next decoded frame without adding a VSync stall.
    if (show_stats_overlay_ && dec_stats.decoded_frames == 0) {
      render_if_needed(true);
    }
  }

  void PlayerApp::add_gamepad(SDL_JoystickID instance_id) {
    SDL_Gamepad *controller = SDL_OpenGamepad(instance_id);
    if (controller == nullptr) {
      return;
    }
    const SDL_JoystickID opened_id = SDL_GetGamepadID(controller);
    const SDL_PropertiesID props = SDL_GetGamepadProperties(controller);
    const SDL_GamepadType sdl_type = SDL_GetGamepadType(controller);
    int battery_percent = -1;
    const SDL_PowerState power_state = SDL_GetGamepadPowerInfo(controller, &battery_percent);

    GamepadCapabilityInputs cap_inputs;
    cap_inputs.sdl_type = sdl_type;
    cap_inputs.has_left_trigger_axis = SDL_GamepadHasAxis(controller, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    cap_inputs.has_right_trigger_axis = SDL_GamepadHasAxis(controller, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    cap_inputs.has_rumble = (props != 0) && SDL_GetBooleanProperty(props, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
    cap_inputs.has_trigger_rumble = (props != 0) && SDL_GetBooleanProperty(props, SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN, false);
    cap_inputs.has_accel = SDL_GamepadHasSensor(controller, SDL_SENSOR_ACCEL);
    cap_inputs.has_gyro = SDL_GamepadHasSensor(controller, SDL_SENSOR_GYRO);
    cap_inputs.num_touchpads = SDL_GetNumGamepadTouchpads(controller);
    cap_inputs.has_rgb_led = (props != 0) && SDL_GetBooleanProperty(props, SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN, false);
    cap_inputs.power_state = power_state;

    const GamepadMetadata meta = compute_gamepad_metadata(cap_inputs);
    const uint32_t supported_buttons = compute_supported_button_flags([controller](SDL_GamepadButton btn) {
      return SDL_GamepadHasButton(controller, btn);
    });
    const LiBatteryInfo battery = sdl_power_state_to_li_battery(power_state, battery_percent);
    const char *gp_name = SDL_GetGamepadName(controller);

    int free_slot = -1;
    uint16_t mask = 0;
    {
      std::lock_guard<std::mutex> lock(gamepads_mutex_);
      if (find_gamepad_slot(opened_id) >= 0) {
        SDL_CloseGamepad(controller);
        return;
      }
      for (int i = 0; i < static_cast<int>(gamepads_.size()); ++i) {
        if (gamepads_[i].controller == nullptr) {
          free_slot = i;
          break;
        }
      }
      if (free_slot < 0) {
        SDL_CloseGamepad(controller);
        return;
      }

      GamepadSlot entry {};
      entry.controller = controller;
      entry.instance_id = opened_id;
      entry.li_type = meta.li_type;
      entry.supported_buttons = supported_buttons;
      entry.capabilities = meta.capabilities;
      entry.has_gyro = meta.has_gyro;
      entry.has_accel = meta.has_accel;
      entry.has_led = meta.has_rgb_led;
      entry.has_touchpad = meta.has_touchpad;
      entry.has_battery = meta.has_battery;
      entry.has_adaptive_triggers = meta.has_adaptive_triggers;
      entry.battery_state = battery.state;
      entry.battery_percentage = battery.percentage;
      gamepads_[free_slot] = std::move(entry);
      mask = active_gamepad_mask();
    }

    std::fprintf(
      stderr,
      "[player] gamepad slot=%d added name=\"%s\" sdl_type=%d li_type=%s(0x%02x) buttons=0x%08x caps=0x%04x [analog=%d rumble=%d trig_rumble=%d accel=%d gyro=%d touchpad=%d rgb_led=%d battery=%d(%u%%)]\n",
      free_slot,
      gp_name != nullptr ? gp_name : "unknown",
      static_cast<int>(sdl_type),
      li_gamepad_type_label(meta.li_type),
      static_cast<unsigned>(meta.li_type),
      static_cast<unsigned>(supported_buttons),
      static_cast<unsigned>(meta.capabilities),
      (meta.capabilities & LI_CCAP_ANALOG_TRIGGERS) != 0 ? 1 : 0,
      (meta.capabilities & LI_CCAP_RUMBLE) != 0 ? 1 : 0,
      (meta.capabilities & LI_CCAP_TRIGGER_RUMBLE) != 0 ? 1 : 0,
      meta.has_accel ? 1 : 0,
      meta.has_gyro ? 1 : 0,
      meta.has_touchpad ? 1 : 0,
      meta.has_rgb_led ? 1 : 0,
      meta.has_battery ? 1 : 0,
      static_cast<unsigned>(battery.percentage)
    );
    std::fflush(stderr);

    if (streaming_.load(std::memory_order_acquire)) {
      LiSendControllerArrivalEvent(
        static_cast<uint8_t>(free_slot),
        mask,
        meta.li_type,
        supported_buttons,
        meta.capabilities
      );
      send_gamepad_battery(free_slot);
      apply_gamepad_feedback(free_slot, true);
      send_gamepad_state(free_slot);
    } else {
      apply_gamepad_feedback(free_slot, true);
    }
  }

  void PlayerApp::remove_gamepad(SDL_JoystickID instance_id) {
    int slot = -1;
    uint16_t mask = 0;
    std::vector<uint32_t> cancelled_pointers;
    {
      std::lock_guard<std::mutex> lock(gamepads_mutex_);
      slot = find_gamepad_slot(instance_id);
      if (slot < 0) {
        return;
      }
      cancelled_pointers = std::move(gamepads_[slot].active_touch_pointers);
      reset_gamepad_adaptive_triggers_locked(gamepads_[slot]);
      SDL_CloseGamepad(gamepads_[slot].controller);
      gamepads_[slot] = GamepadSlot {};
      mask = active_gamepad_mask();
    }

    if (streaming_.load(std::memory_order_acquire)) {
      for (uint32_t ptr_id : cancelled_pointers) {
        LiSendControllerTouchEvent(static_cast<uint8_t>(slot), LI_TOUCH_EVENT_CANCEL, ptr_id, 0.0f, 0.0f, 0.0f);
      }
    }

    if (gamepad_mouse_.is_enabled()) {
      release_gamepad_mouse_buttons();
    }
    release_touchpad_click_buttons();
    touchpad_mouse_.reset();
    if (mask == 0) {
      gamepad_chord_.reset();
    }

    if (streaming_.load(std::memory_order_acquire)) {
      LiSendMultiControllerEvent(
        static_cast<uint8_t>(slot),
        mask,
        0,
        0,
        0,
        0,
        0,
        0,
        0
      );
    }
  }

  int PlayerApp::find_gamepad_slot(SDL_JoystickID instance_id) const {
    for (int i = 0; i < static_cast<int>(gamepads_.size()); ++i) {
      if (gamepads_[i].controller != nullptr && gamepads_[i].instance_id == instance_id) {
        return i;
      }
    }
    return -1;
  }

  uint16_t PlayerApp::active_gamepad_mask() const {
    uint16_t mask = 0;
    for (int i = 0; i < static_cast<int>(gamepads_.size()); ++i) {
      if (gamepads_[i].controller != nullptr) {
        mask |= static_cast<uint16_t>(1U << i);
      }
    }
    return mask;
  }

  void PlayerApp::send_gamepad_state(int slot_index) {
    if (!streaming_.load(std::memory_order_acquire) || slot_index < 0 || slot_index >= static_cast<int>(gamepads_.size())) {
      return;
    }
    const auto &gp = gamepads_[slot_index];
    LiSendMultiControllerEvent(
      static_cast<uint8_t>(slot_index),
      active_gamepad_mask(),
      gp.buttons,
      gp.left_trigger,
      gp.right_trigger,
      gp.lx,
      gp.ly,
      gp.rx,
      gp.ry
    );
  }

  void PlayerApp::send_gamepad_battery(int slot_index) {
    if (!streaming_.load(std::memory_order_acquire) || slot_index < 0 || slot_index >= static_cast<int>(gamepads_.size())) {
      return;
    }
    const auto &gp = gamepads_[slot_index];
    if (!gp.has_battery || gp.battery_state == LI_BATTERY_STATE_UNKNOWN) {
      return;
    }
    LiSendControllerBatteryEvent(
      static_cast<uint8_t>(slot_index),
      gp.battery_state,
      gp.battery_percentage
    );
  }

  void PlayerApp::apply_gamepad_feedback(int slot_index, bool apply_full_desired) {
    const int begin_slot = (slot_index >= 0) ? slot_index : 0;
    const int end_slot = (slot_index >= 0) ? (slot_index + 1) : static_cast<int>(gamepads_.size());
    for (int i = begin_slot; i < end_slot && i < static_cast<int>(gamepads_.size()); ++i) {
      ControllerFeedbackUpdate update;
      {
        std::lock_guard<std::mutex> lock(gamepad_feedback_mutex_);
        update = apply_full_desired
                   ? gamepad_feedback_queue_.consume_desired_for_arrival(static_cast<std::size_t>(i))
                   : gamepad_feedback_queue_.take_pending(static_cast<std::size_t>(i));
      }
      if (!update.has_gyro_update && !update.has_accel_update && !update.has_led_update && update.adaptive_trigger_flags == 0) {
        continue;
      }
      auto &gp = gamepads_[i];
      if (gp.controller == nullptr) {
        continue;
      }
      if (update.has_gyro_update && gp.has_gyro) {
        const bool enable = update.gyro_rate_hz > 0;
        if (SDL_SetGamepadSensorEnabled(gp.controller, SDL_SENSOR_GYRO, enable)) {
          if (gp.gyro_enabled != enable) {
            std::fprintf(
              stderr,
              "[player] gamepad slot=%d gyro %s (rate=%uHz)\n",
              i,
              enable ? "enabled" : "disabled",
              static_cast<unsigned>(update.gyro_rate_hz)
            );
            std::fflush(stderr);
          }
          gp.gyro_enabled = enable;
        }
      }
      if (update.has_accel_update && gp.has_accel) {
        const bool enable = update.accel_rate_hz > 0;
        if (SDL_SetGamepadSensorEnabled(gp.controller, SDL_SENSOR_ACCEL, enable)) {
          if (gp.accel_enabled != enable) {
            std::fprintf(
              stderr,
              "[player] gamepad slot=%d accel %s (rate=%uHz)\n",
              i,
              enable ? "enabled" : "disabled",
              static_cast<unsigned>(update.accel_rate_hz)
            );
            std::fflush(stderr);
          }
          gp.accel_enabled = enable;
        }
      }
      if (update.has_led_update && gp.has_led) {
        SDL_SetGamepadLED(gp.controller, update.led_r, update.led_g, update.led_b);
      }
      if (update.adaptive_trigger_flags != 0 && gp.has_adaptive_triggers) {
        std::array<uint8_t, kDualSenseEffectsStateSize> effect {};
        if (build_dualsense_adaptive_trigger_effect(
              update.adaptive_trigger_flags,
              update.adaptive_trigger_left_type,
              update.adaptive_trigger_right_type,
              update.adaptive_trigger_left_params.data(),
              update.adaptive_trigger_right_params.data(),
              effect
            )) {
          if (SDL_SendGamepadEffect(gp.controller, effect.data(), static_cast<int>(effect.size()))) {
            if ((update.adaptive_trigger_flags & kDualSenseTriggerFlagLeft) != 0) {
              gp.left_trigger_effect_active =
                (update.adaptive_trigger_left_type != 0 && update.adaptive_trigger_left_type != kDualSenseTriggerModeOff);
            }
            if ((update.adaptive_trigger_flags & kDualSenseTriggerFlagRight) != 0) {
              gp.right_trigger_effect_active =
                (update.adaptive_trigger_right_type != 0 && update.adaptive_trigger_right_type != kDualSenseTriggerModeOff);
            }
          } else if (!gp.adaptive_trigger_send_failed_logged) {
            gp.adaptive_trigger_send_failed_logged = true;
            std::fprintf(
              stderr,
              "[player] gamepad slot=%d SDL_SendGamepadEffect failed: %s\n",
              i,
              SDL_GetError()
            );
            std::fflush(stderr);
          }
        }
      }
    }
  }

  void PlayerApp::reset_gamepad_adaptive_triggers_locked(GamepadSlot &gp) {
    if (gp.controller == nullptr || !gp.has_adaptive_triggers ||
        (!gp.left_trigger_effect_active && !gp.right_trigger_effect_active)) {
      return;
    }
    const auto reset_effect = build_dualsense_adaptive_trigger_reset_effect();
    SDL_SendGamepadEffect(gp.controller, reset_effect.data(), static_cast<int>(reset_effect.size()));
    gp.left_trigger_effect_active = false;
    gp.right_trigger_effect_active = false;
  }

  void PlayerApp::reset_all_gamepad_adaptive_triggers() {
    std::lock_guard<std::mutex> lock(gamepads_mutex_);
    for (auto &slot : gamepads_) {
      reset_gamepad_adaptive_triggers_locked(slot);
    }
  }

  void PlayerApp::cancel_controller_touches_for_slot(int slot_index) {
    if (slot_index < 0 || slot_index >= static_cast<int>(gamepads_.size())) {
      return;
    }
    auto &active = gamepads_[slot_index].active_touch_pointers;
    if (active.empty()) {
      return;
    }
    const bool is_streaming = streaming_.load(std::memory_order_acquire);
    for (uint32_t ptr_id : active) {
      if (is_streaming) {
        LiSendControllerTouchEvent(static_cast<uint8_t>(slot_index), LI_TOUCH_EVENT_CANCEL, ptr_id, 0.0f, 0.0f, 0.0f);
      }
    }
    active.clear();
  }

  void PlayerApp::cancel_all_controller_touches() {
    for (int i = 0; i < static_cast<int>(gamepads_.size()); ++i) {
      cancel_controller_touches_for_slot(i);
    }
  }

  void PlayerApp::release_all_gamepads_to_host() {
    cancel_all_controller_touches();
    std::array<bool, 16> present {};
    uint16_t mask = 0;
    {
      std::lock_guard<std::mutex> lock(gamepads_mutex_);
      mask = active_gamepad_mask();
      for (int i = 0; i < static_cast<int>(gamepads_.size()); ++i) {
        if (gamepads_[i].controller != nullptr) {
          gamepads_[i].buttons = 0;
          gamepads_[i].left_trigger = 0;
          gamepads_[i].right_trigger = 0;
          gamepads_[i].lx = 0;
          gamepads_[i].ly = 0;
          gamepads_[i].rx = 0;
          gamepads_[i].ry = 0;
          present[i] = true;
        }
      }
    }
    if (!streaming_.load(std::memory_order_acquire)) {
      return;
    }
    for (int i = 0; i < static_cast<int>(present.size()); ++i) {
      if (present[i]) {
        LiSendMultiControllerEvent(static_cast<uint8_t>(i), mask, 0, 0, 0, 0, 0, 0, 0);
      }
    }
  }

  bool PlayerApp::window_to_render_coords(float win_x, float win_y, float &out_x, float &out_y) const {
    if (window_ == nullptr || renderer_ == nullptr) {
      return false;
    }
    int win_w = 0;
    int win_h = 0;
    int out_w = 0;
    int out_h = 0;
    SDL_GetWindowSize(window_, &win_w, &win_h);
    SDL_GetCurrentRenderOutputSize(renderer_, &out_w, &out_h);
    if (win_w <= 0 || win_h <= 0 || out_w <= 0 || out_h <= 0) {
      return false;
    }
    out_x = win_x * (static_cast<float>(out_w) / static_cast<float>(win_w));
    out_y = win_y * (static_cast<float>(out_h) / static_cast<float>(win_h));
    return true;
  }

  void PlayerApp::open_gamepad_overlay() {
    release_all_gamepads_to_host();
    if (gamepad_mouse_.is_enabled()) {
      release_gamepad_mouse_buttons();
    }
    release_touchpad_click_buttons();
    cancel_all_controller_touches();
    touchpad_mouse_.reset();
    restore_mouse_capture_after_overlay_ = mouse_captured_;
    mouse_captured_ = false;
    apply_input_grab();
    gamepad_overlay_.open();
  }

  void PlayerApp::close_gamepad_overlay() {
    gamepad_overlay_.close();
    gamepad_chord_.suppress_held_chord_buttons();
    release_all_gamepads_to_host();
    if (!absolute_mouse_mode_ && ((restore_mouse_capture_after_overlay_ && window_focused_) || fullscreen_)) {
      mouse_captured_ = true;
    } else {
      mouse_captured_ = false;
    }
    restore_mouse_capture_after_overlay_ = false;
    apply_input_grab();
  }

  void PlayerApp::release_touchpad_click_buttons() {
    const bool is_streaming = streaming_.load(std::memory_order_acquire);
    if (touchpad_click_left_down_) {
      touchpad_click_left_down_ = false;
      if (is_streaming) {
        LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT);
      }
    }
    if (touchpad_click_right_down_) {
      touchpad_click_right_down_ = false;
      if (is_streaming) {
        LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_RIGHT);
      }
    }
  }

  void PlayerApp::release_gamepad_mouse_buttons() {
    if (!streaming_.load(std::memory_order_acquire)) {
      gamepad_mouse_.reset_motion();
      return;
    }
    if (gamepad_mouse_.left_button_down()) {
      LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT);
    }
    if (gamepad_mouse_.right_button_down()) {
      LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_RIGHT);
    }
    if (gamepad_mouse_.middle_button_down()) {
      LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_MIDDLE);
    }
    gamepad_mouse_.reset_motion();
  }

  void PlayerApp::handle_gamepad_overlay_action(GamepadOverlayAction action) {
    switch (action) {
      case GamepadOverlayAction::None:
        return;
      case GamepadOverlayAction::Close:
        close_gamepad_overlay();
        return;
      case GamepadOverlayAction::QuitStream:
        release_pressed_keys();
        release_gamepad_mouse_buttons();
        release_touchpad_click_buttons();
        running_ = false;
        return;
      case GamepadOverlayAction::ToggleStatsHud:
        show_stats_overlay_ = !show_stats_overlay_;
        if (!show_stats_overlay_) {
          stats_overlay_cache_.reset();
        }
        return;
      case GamepadOverlayAction::ToggleMic:
        mic_forwarder_.toggle_mute_or_manual();
        return;
      case GamepadOverlayAction::ToggleGamepadMouse:
        {
          const bool next_enabled = !gamepad_mouse_.is_enabled();
          if (next_enabled) {
            cancel_all_controller_touches();
            release_all_gamepads_to_host();
          } else {
            release_gamepad_mouse_buttons();
          }
          gamepad_mouse_.set_enabled(next_enabled);
          return;
        }
    }
  }

  GamepadOverlaySnapshot PlayerApp::build_gamepad_overlay_snapshot() const {
    const MicStatusSnapshot mic = mic_forwarder_.status();
    GamepadOverlaySnapshot snap;
    snap.language = overlay_language_;
    snap.stats_hud_enabled = show_stats_overlay_;
    snap.mic_supported = mic.supported;
    snap.mic_active = mic.capturing;
    snap.mic_muted = mic.muted;
    snap.gamepad_mouse_enabled = gamepad_mouse_.is_enabled();
    snap.width = last_stats_.width > 0 ? last_stats_.width : (texture_width_ > 0 ? texture_width_ : active_start_.width);
    snap.height = last_stats_.height > 0 ? last_stats_.height : (texture_height_ > 0 ? texture_height_ : active_start_.height);
    snap.fps = last_stats_.decoded_fps > 0.0 ? last_stats_.decoded_fps : last_stats_.fps;
    snap.rtt_ms = last_stats_.rtt_ms;
    snap.codec_label = video_format_label(active_video_format_.load(std::memory_order_acquire));
    snap.hardware_decode = video_decoder_.using_hardware();
    return snap;
  }

  void PlayerApp::tick_gamepad_overlay_and_mouse() {
    const auto now = std::chrono::steady_clock::now();
    float dt_sec = 0.0f;
    if (last_gamepad_tick_time_ != std::chrono::steady_clock::time_point {}) {
      dt_sec = std::chrono::duration<float>(now - last_gamepad_tick_time_).count();
    }
    last_gamepad_tick_time_ = now;

    if (gamepad_overlay_.is_open()) {
      if (gamepad_overlay_.tick(now)) {
        render_if_needed(true);
      }
      return;
    }

    if (gamepad_mouse_.is_enabled() && streaming_.load(std::memory_order_acquire)) {
      int dx = 0;
      int dy = 0;
      if (gamepad_mouse_.step_cursor(dt_sec, dx, dy)) {
        LiSendMouseMoveEvent(clamp_short(dx), clamp_short(dy));
      }
      int scroll_v = 0;
      int scroll_h = 0;
      if (gamepad_mouse_.step_scroll(dt_sec, scroll_v, scroll_h)) {
        if (scroll_v != 0) {
          LiSendHighResScrollEvent(clamp_short(scroll_v));
        }
        if (scroll_h != 0) {
          LiSendHighResHScrollEvent(clamp_short(scroll_h));
        }
      }
    }
  }

  void PlayerApp::cb_stage_starting(int stage) {
    auto *self = g_active_player.load(std::memory_order_acquire);
    if (self == nullptr) {
      return;
    }
    const char *name = LiGetStageName(stage);
    self->shared_->emitter->emit_state("connecting", name != nullptr ? name : "Connecting");
  }

  void PlayerApp::cb_stage_complete(int /*stage*/) {
  }

  void PlayerApp::cb_stage_failed(int stage, int error_code) {
    auto *self = g_active_player.load(std::memory_order_acquire);
    if (self == nullptr) {
      return;
    }
    const char *name = LiGetStageName(stage);
    std::fprintf(
      stderr,
      "[player] stage failed: %s (stage=%d, error=%d)\n",
      name != nullptr ? name : "unknown",
      stage,
      error_code
    );
    std::fflush(stderr);
    if (!self->shared_->stop_requested.load(std::memory_order_acquire) && !self->terminal_event_emitted_.exchange(true)) {
      std::string msg = std::string("Stage ") + (name != nullptr ? name : std::to_string(stage)) +
                        " failed (error " + std::to_string(error_code) + ")";
      self->shared_->emitter->emit_error("STAGE_FAILED", msg);
      self->exit_code_.store(1, std::memory_order_release);
    }
    self->shared_->stop_requested.store(true, std::memory_order_release);
    push_sdl_wake_event(self->shared_);
  }

  void PlayerApp::cb_connection_started() {
    auto *self = g_active_player.load(std::memory_order_acquire);
    if (self == nullptr || self->shared_->stop_requested.load(std::memory_order_acquire)) {
      return;
    }
    std::fprintf(stderr, "[player] connection started\n");
    std::fflush(stderr);
    self->streaming_.store(true, std::memory_order_release);
    if (!self->active_start_.client_cert_pem.empty() && !self->active_start_.client_key_pem.empty()) {
      MicForwarderConfig mic_cfg;
      mic_cfg.host_address = self->active_start_.host_address;
      mic_cfg.https_port = self->active_start_.https_port;
      mic_cfg.host_header = self->active_start_.host_header;
      mic_cfg.client_cert_pem = self->active_start_.client_cert_pem;
      mic_cfg.client_key_pem = self->active_start_.client_key_pem;
      mic_cfg.server_cert_pem = self->active_start_.server_cert_pem;
      mic_cfg.initial_mode = parse_mic_mode(self->active_start_.mic_mode);
      self->mic_forwarder_.start(
        std::move(mic_cfg),
        [self](bool duck) {
          self->audio_player_.set_ducking(duck);
        },
        {}
      );
    }
    self->shared_->emitter->emit_state("streaming", "Streaming");
    push_sdl_wake_event(self->shared_);
  }

  void PlayerApp::cb_connection_terminated(int error_code) {
    auto *self = g_active_player.load(std::memory_order_acquire);
    if (self == nullptr) {
      return;
    }
    std::fprintf(stderr, "[player] connection terminated (code=%d)\n", error_code);
    std::fflush(stderr);
    self->streaming_.store(false, std::memory_order_release);
    self->audio_player_.set_ducking(false);
    if (!self->terminal_event_emitted_.exchange(true)) {
      if (error_code == ML_ERROR_GRACEFUL_TERMINATION) {
        self->shared_->emitter->emit_state("stopped", "Stream ended by host");
      } else {
        self->shared_->emitter->emit_error(
          "CONNECTION_TERMINATED",
          "Connection terminated (error " + std::to_string(error_code) + ")"
        );
        self->exit_code_.store(1, std::memory_order_release);
      }
    }
    self->shared_->stop_requested.store(true, std::memory_order_release);
    push_sdl_wake_event(self->shared_);
  }

  void PlayerApp::cb_log_message(const char *format, ...) {
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
  }

  void PlayerApp::cb_set_hdr_mode(bool hdr_enabled) {
    auto *self = g_active_player.load(std::memory_order_acquire);
    if (self == nullptr) {
      return;
    }
    self->hdr_active_.store(hdr_enabled, std::memory_order_release);
    std::fprintf(stderr, "[player] HDR mode %s by host\n", hdr_enabled ? "enabled" : "disabled");
    std::fflush(stderr);
    push_sdl_wake_event(self->shared_);
  }

  void PlayerApp::cb_rumble(unsigned short controller_number, unsigned short low_freq, unsigned short high_freq) {
    auto *self = g_active_player.load(std::memory_order_acquire);
    if (self == nullptr || controller_number >= self->gamepads_.size()) {
      return;
    }
    std::lock_guard<std::mutex> lock(self->gamepads_mutex_);
    if (SDL_Gamepad *ctrl = self->gamepads_[controller_number].controller; ctrl != nullptr) {
      SDL_RumbleGamepad(ctrl, low_freq, high_freq, 10000);
    }
  }

  void PlayerApp::cb_rumble_triggers(uint16_t controller_number, uint16_t left_trigger, uint16_t right_trigger) {
    auto *self = g_active_player.load(std::memory_order_acquire);
    if (self == nullptr || controller_number >= self->gamepads_.size()) {
      return;
    }
    std::lock_guard<std::mutex> lock(self->gamepads_mutex_);
    if (SDL_Gamepad *ctrl = self->gamepads_[controller_number].controller; ctrl != nullptr) {
      SDL_RumbleGamepadTriggers(ctrl, left_trigger, right_trigger, 10000);
    }
  }

  void PlayerApp::cb_set_motion_event_state(uint16_t controller_number, uint8_t motion_type, uint16_t report_rate_hz) {
    auto *self = g_active_player.load(std::memory_order_acquire);
    if (self == nullptr || controller_number >= GamepadFeedbackQueue::kMaxSlots) {
      return;
    }
    bool accepted = false;
    {
      std::lock_guard<std::mutex> lock(self->gamepad_feedback_mutex_);
      accepted = self->gamepad_feedback_queue_.set_motion_request(controller_number, motion_type, report_rate_hz);
    }
    if (accepted) {
      push_sdl_wake_event(self->shared_);
    }
  }

  void PlayerApp::cb_set_controller_led(uint16_t controller_number, uint8_t r, uint8_t g, uint8_t b) {
    auto *self = g_active_player.load(std::memory_order_acquire);
    if (self == nullptr || controller_number >= GamepadFeedbackQueue::kMaxSlots) {
      return;
    }
    bool accepted = false;
    {
      std::lock_guard<std::mutex> lock(self->gamepad_feedback_mutex_);
      accepted = self->gamepad_feedback_queue_.set_led_request(controller_number, r, g, b);
    }
    if (accepted) {
      push_sdl_wake_event(self->shared_);
    }
  }

  void PlayerApp::cb_set_adaptive_triggers(
    uint16_t controller_number,
    uint8_t event_flags,
    uint8_t type_left,
    uint8_t type_right,
    uint8_t *left,
    uint8_t *right
  ) {
    auto *self = g_active_player.load(std::memory_order_acquire);
    if (self == nullptr || controller_number >= GamepadFeedbackQueue::kMaxSlots) {
      return;
    }
    bool accepted = false;
    {
      std::lock_guard<std::mutex> lock(self->gamepad_feedback_mutex_);
      accepted = self->gamepad_feedback_queue_.set_adaptive_triggers_request(
        controller_number,
        event_flags,
        type_left,
        type_right,
        left,
        right
      );
    }
    if (accepted) {
      push_sdl_wake_event(self->shared_);
    }
  }

  int PlayerApp::cb_video_setup(int video_format, int width, int height, int redraw_rate, void *context, int /*dr_flags*/) {
    auto *self = static_cast<PlayerApp *>(context);
    if (self == nullptr) {
      self = g_active_player.load(std::memory_order_acquire);
    }
    if (self == nullptr) {
      return -1;
    }
    self->active_video_format_.store(video_format, std::memory_order_release);
#if defined(__APPLE__)
    self->active_stream_fps_.store(redraw_rate > 0 ? redraw_rate : self->active_start_.fps, std::memory_order_release);
#endif
    return self->video_decoder_.setup(video_format, width, height, redraw_rate);
  }

  void PlayerApp::cb_video_start() {
  }

  void PlayerApp::cb_video_stop() {
  }

  void PlayerApp::cb_video_cleanup() {
    auto *self = g_active_player.load(std::memory_order_acquire);
    if (self != nullptr) {
      self->video_decoder_.cleanup();
    }
  }

  int PlayerApp::cb_video_submit(PDECODE_UNIT decode_unit) {
    auto *self = g_active_player.load(std::memory_order_acquire);
    return self != nullptr ? self->video_decoder_.submit_decode_unit(decode_unit) : DR_OK;
  }

  int PlayerApp::cb_audio_init(
    int audio_config,
    const POPUS_MULTISTREAM_CONFIGURATION opus_config,
    void *context,
    int /*ar_flags*/
  ) {
    auto *self = static_cast<PlayerApp *>(context);
    if (self == nullptr) {
      self = g_active_player.load(std::memory_order_acquire);
    }
    return self != nullptr ? self->audio_player_.init(audio_config, opus_config) : -1;
  }

  void PlayerApp::cb_audio_start() {
  }

  void PlayerApp::cb_audio_stop() {
  }

  void PlayerApp::cb_audio_cleanup() {
    auto *self = g_active_player.load(std::memory_order_acquire);
    if (self != nullptr) {
      self->audio_player_.cleanup();
    }
  }

  void PlayerApp::cb_audio_decode_and_play(char *sample_data, int sample_length) {
    auto *self = g_active_player.load(std::memory_order_acquire);
    if (self != nullptr) {
      self->audio_player_.decode_and_play(sample_data, sample_length);
    }
  }

}  // namespace sidelantern::player
