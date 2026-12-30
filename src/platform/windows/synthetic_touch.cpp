/**
 * @file src/platform/windows/synthetic_touch.cpp
 * @brief Definitions for SideLantern's Windows synthetic touchscreen backend.
 */

#ifdef _WIN32

  #ifndef DOXYGEN
    #if defined(WINVER) && WINVER < 0x0A00
      #undef WINVER
    #endif
    #ifndef WINVER
      #define WINVER 0x0A00
    #endif
    #if defined(_WIN32_WINNT) && _WIN32_WINNT < 0x0A00
      #undef _WIN32_WINNT
    #endif
    #ifndef _WIN32_WINNT
      #define _WIN32_WINNT 0x0A00
    #endif
    #if defined(NTDDI_VERSION) && NTDDI_VERSION < 0x0A000006
      #undef NTDDI_VERSION
    #endif
    #ifndef NTDDI_VERSION
      #define NTDDI_VERSION 0x0A000006
    #endif
  #endif

  // standard includes
  #include <algorithm>
  #include <array>
  #include <chrono>
  #include <condition_variable>
  #include <cstdint>
  #include <deque>
  #include <memory>
  #include <mutex>
  #include <optional>
  #include <string>
  #include <string_view>
  #include <thread>

  // lib includes
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>

extern "C" {
  #include <moonlight-common-c/src/Limelight.h>
}

  // local includes
  #include "src/logging.h"
  #include "src/platform/windows/synthetic_touch.h"
  #include "src/platform/windows/synthetic_touch_helpers.h"

namespace platf::windows {

  namespace helpers = synthetic_touch_helpers;

  static_assert(helpers::flag_inrange == POINTER_FLAG_INRANGE);
  static_assert(helpers::flag_incontact == POINTER_FLAG_INCONTACT);
  static_assert(helpers::flag_primary == POINTER_FLAG_PRIMARY);
  static_assert(helpers::flag_confidence == POINTER_FLAG_CONFIDENCE);
  static_assert(helpers::flag_canceled == POINTER_FLAG_CANCELED);
  static_assert(helpers::flag_down == POINTER_FLAG_DOWN);
  static_assert(helpers::flag_update == POINTER_FLAG_UPDATE);
  static_assert(helpers::flag_up == POINTER_FLAG_UP);
  static_assert(helpers::touch_mask_none == TOUCH_MASK_NONE);
  static_assert(helpers::touch_mask_contactarea == TOUCH_MASK_CONTACTAREA);
  static_assert(helpers::touch_mask_orientation == TOUCH_MASK_ORIENTATION);
  static_assert(helpers::touch_mask_pressure == TOUCH_MASK_PRESSURE);

  namespace {

    using create_fn_t = HSYNTHETICPOINTERDEVICE(WINAPI *)(POINTER_INPUT_TYPE, ULONG, POINTER_FEEDBACK_MODE);
    using inject_fn_t = BOOL(WINAPI *)(HSYNTHETICPOINTERDEVICE, const POINTER_TYPE_INFO *, UINT32);
    using destroy_fn_t = VOID(WINAPI *)(HSYNTHETICPOINTERDEVICE);

    /**
     * @brief Dynamically resolved user32 synthetic pointer functions.
     */
    struct synthetic_pointer_api_t {
      create_fn_t create = nullptr;  ///< CreateSyntheticPointerDevice pointer.
      inject_fn_t inject = nullptr;  ///< InjectSyntheticPointerInput pointer.
      destroy_fn_t destroy = nullptr;  ///< DestroySyntheticPointerDevice pointer.

      /**
       * @brief Return whether all required API functions were resolved.
       *
       * @return True when usable.
       */
      [[nodiscard]] bool available() const noexcept {
        return create != nullptr && inject != nullptr && destroy != nullptr;
      }
    };

    /**
     * @brief Load a typed function symbol from a module handle.
     *
     * @tparam Fn Function pointer type.
     * @param module Loaded module handle.
     * @param name Exported symbol name.
     * @return Resolved function pointer, or nullptr when unavailable.
     */
    template<typename Fn>
    Fn load_user32_fn(HMODULE module, const char *name) noexcept {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
      return reinterpret_cast<Fn>(::GetProcAddress(module, name));
    }

    /**
     * @brief Resolve the user32 synthetic pointer entry points once.
     *
     * @return Function table (empty if Windows version predates 1809).
     */
    const synthetic_pointer_api_t &load_synthetic_pointer_api() noexcept {
      static const synthetic_pointer_api_t api = []() noexcept {
        synthetic_pointer_api_t loaded;
        HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
        if (!user32) {
          user32 = ::LoadLibraryW(L"user32.dll");
        }
        if (!user32) {
          return loaded;
        }
        loaded.create = load_user32_fn<create_fn_t>(user32, "CreateSyntheticPointerDevice");
        loaded.inject = load_user32_fn<inject_fn_t>(user32, "InjectSyntheticPointerInput");
        loaded.destroy = load_user32_fn<destroy_fn_t>(user32, "DestroySyntheticPointerDevice");
        return loaded;
      }();
      return api;
    }

    /**
     * @brief Convert Moonlight rotation values into signed degrees.
     *
     * @param rotation Rotation from Moonlight packet (0..360 or LI_ROT_UNKNOWN).
     * @return Signed orientation angle in degrees.
     */
    int touch_orientation_deg(std::uint16_t rotation) noexcept {
      if (rotation == LI_ROT_UNKNOWN) {
        return 0;
      }

      auto adjusted = static_cast<int>(rotation);
      if (adjusted > 90 && adjusted < 270) {
        adjusted = 180 - adjusted;
      }
      if (adjusted > 90) {
        adjusted -= 360;
      } else if (adjusted < -90) {
        adjusted += 360;
      }
      return adjusted;
    }

    /**
     * @brief Resolve target monitor bounds, falling back to the virtual screen when empty.
     *
     * @param touch_port Viewport supplied by Sunshine's input pipeline.
     * @return Valid pixel-space viewport.
     */
    helpers::touch_viewport_t resolve_viewport(const touch_port_t &touch_port) noexcept {
      if (touch_port.width > 0 && touch_port.height > 0) {
        return {
          .offset_x = touch_port.offset_x,
          .offset_y = touch_port.offset_y,
          .width = touch_port.width,
          .height = touch_port.height,
        };
      }

      return {
        .offset_x = ::GetSystemMetrics(SM_XVIRTUALSCREEN),
        .offset_y = ::GetSystemMetrics(SM_YVIRTUALSCREEN),
        .width = std::max(1, ::GetSystemMetrics(SM_CXVIRTUALSCREEN)),
        .height = std::max(1, ::GetSystemMetrics(SM_CYVIRTUALSCREEN)),
      };
    }

    /**
     * @brief Convert a platform-independent frame into Win32 POINTER_TYPE_INFO entries.
     *
     * @param frame Abstract contact frame produced by touch_state_machine.
     * @param out Destination array for Win32 API injection.
     */
    void serialize_frame(
      const helpers::touch_frame_t &frame,
      std::array<POINTER_TYPE_INFO, helpers::max_contacts> &out
    ) noexcept {
      out = {};
      for (std::size_t index = 0; index < frame.count; ++index) {
        const auto &src = frame.contacts[index];
        auto &dst = out[index];
        dst.type = PT_TOUCH;
        auto &touch_info = dst.touchInfo;
        auto &pointer_info = touch_info.pointerInfo;
        pointer_info.pointerType = PT_TOUCH;
        pointer_info.pointerId = static_cast<UINT32>(src.pointer_id);
        pointer_info.pointerFlags = src.pointer_flags;
        pointer_info.ptPixelLocation.x = src.pixel_location.x;
        pointer_info.ptPixelLocation.y = src.pixel_location.y;
        touch_info.touchMask = src.touch_mask;
        touch_info.orientation = src.orientation;
        touch_info.pressure = src.pressure;
        if ((src.touch_mask & helpers::touch_mask_contactarea) != 0U) {
          touch_info.rcContact.left = src.contact_rect.left;
          touch_info.rcContact.top = src.contact_rect.top;
          touch_info.rcContact.right = src.contact_rect.right;
          touch_info.rcContact.bottom = src.contact_rect.bottom;
        }
      }
    }

    /**
     * @brief Convert a UTF-16 desktop name to UTF-8 for diagnostics and comparison.
     *
     * @param wide UTF-16 string view.
     * @return UTF-8 string, or empty on failure.
     */
    std::string wide_to_utf8(std::wstring_view wide) {
      if (wide.empty()) {
        return {};
      }
      const int needed = ::WideCharToMultiByte(
        CP_UTF8,
        0,
        wide.data(),
        static_cast<int>(wide.size()),
        nullptr,
        0,
        nullptr,
        nullptr
      );
      if (needed <= 0) {
        return {};
      }
      std::string out(static_cast<std::size_t>(needed), '\0');
      static_cast<void>(::WideCharToMultiByte(
        CP_UTF8,
        0,
        wide.data(),
        static_cast<int>(wide.size()),
        out.data(),
        needed,
        nullptr,
        nullptr
      ));
      return out;
    }

    /**
     * @brief Query the name of a desktop handle via `GetUserObjectInformationW(UOI_NAME)`.
     *
     * @param desktop Desktop handle to inspect.
     * @return Desktop name in UTF-8, or empty if unavailable.
     */
    std::string query_desktop_name(HDESK desktop) {
      if (!desktop) {
        return {};
      }
      DWORD needed = 0;
      static_cast<void>(::GetUserObjectInformationW(desktop, UOI_NAME, nullptr, 0, &needed));
      if (needed < sizeof(wchar_t)) {
        return {};
      }
      std::wstring buffer(needed / sizeof(wchar_t), L'\0');
      if (::GetUserObjectInformationW(desktop, UOI_NAME, buffer.data(), needed, &needed) == FALSE) {
        return {};
      }
      while (!buffer.empty() && buffer.back() == L'\0') {
        buffer.pop_back();
      }
      return wide_to_utf8(buffer);
    }

    /**
     * @brief Synchronize the calling windowless worker thread to the active input desktop.
     *
     * Compares desktop names case-insensitively before invoking `SetThreadDesktop` and
     * closes all opened handles cleanly without returning a dangling `HDESK`.
     *
     * @return Diagnostic summary of the desktop check/switch.
     */
    helpers::desktop_sync_result_t sync_thread_desktop_win32() {
      helpers::desktop_sync_result_t result;
      const HDESK current_desktop = ::GetThreadDesktop(::GetCurrentThreadId());
      result.old_desktop = query_desktop_name(current_desktop);

      HDESK input_desktop = ::OpenInputDesktop(DF_ALLOWOTHERACCOUNTHOOK, FALSE, GENERIC_ALL);
      if (!input_desktop) {
        input_desktop = ::OpenInputDesktop(
          0,
          FALSE,
          DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_SWITCHDESKTOP | DESKTOP_HOOKCONTROL
        );
      }
      if (!input_desktop) {
        result.error_code = ::GetLastError();
        return result;
      }

      result.new_desktop = query_desktop_name(input_desktop);
      if (!result.old_desktop.empty() && !result.new_desktop.empty() &&
          helpers::desktop_names_equal(result.old_desktop, result.new_desktop)) {
        ::CloseDesktop(input_desktop);
        result.synced = true;
        return result;
      }

      if (::SetThreadDesktop(input_desktop) != FALSE) {
        result.synced = true;
        result.switched = true;
      } else {
        result.error_code = ::GetLastError();
      }
      ::CloseDesktop(input_desktop);
      return result;
    }

    /**
     * @brief Map a Moonlight LI_TOUCH_EVENT_* constant to the helper enum.
     *
     * @param event_type Moonlight touch event type.
     * @return Corresponding helper transition kind, or std::nullopt when unsupported.
     */
    std::optional<helpers::touch_event_kind_e> map_event_kind(std::uint8_t event_type) noexcept {
      switch (event_type) {
        case LI_TOUCH_EVENT_HOVER:
          return helpers::touch_event_kind_e::hover;
        case LI_TOUCH_EVENT_DOWN:
          return helpers::touch_event_kind_e::down;
        case LI_TOUCH_EVENT_MOVE:
          return helpers::touch_event_kind_e::move;
        case LI_TOUCH_EVENT_UP:
          return helpers::touch_event_kind_e::up;
        case LI_TOUCH_EVENT_CANCEL:
          return helpers::touch_event_kind_e::cancel;
        case LI_TOUCH_EVENT_HOVER_LEAVE:
          return helpers::touch_event_kind_e::hover_leave;
        case LI_TOUCH_EVENT_CANCEL_ALL:
          return helpers::touch_event_kind_e::cancel_all;
        default:
          return std::nullopt;
      }
    }

  }  // namespace

  /**
   * @brief Private implementation owning the single windowless Win32 touch worker thread.
   */
  struct synthetic_touch_device_t::impl_t {
    /**
     * @brief Command dispatched synchronously to the owned worker thread.
     */
    struct worker_command_t {
      enum class kind_e {
        submit,  ///< Submit one touch sample.
        cancel_all,  ///< Cancel all active contacts.
      };

      kind_e kind = kind_e::submit;  ///< Operation kind.
      helpers::touch_sample_t sample {};  ///< Touch sample when `kind == submit`.
      bool completed = false;  ///< Guarded by `impl_t::mutex`.
      bool result = false;  ///< Injection outcome when `completed == true`.
    };

    /**
     * @brief Start the dedicated worker thread that owns desktop sync, device handle, and keepalive.
     *
     * @param api_ref Resolved user32 synthetic pointer APIs.
     */
    explicit impl_t(const synthetic_pointer_api_t &api_ref):
        api {api_ref} {
      worker_thread = std::jthread {[this]() {
        worker_loop();
      }};
    }

    /**
     * @brief Signal the worker thread to exit, drain queued commands, and destroy the device handle.
     */
    ~impl_t() {
      {
        std::lock_guard lock {mutex};
        stop_requested = true;
      }
      wake_cv.notify_all();
      if (worker_thread.joinable()) {
        worker_thread.join();
      }
    }

    /**
     * @brief Enqueue a command and wait for the worker thread to execute it.
     *
     * @param cmd Stack-allocated command whose lifetime spans this call.
     * @return Result reported by the worker thread, or false if shutting down.
     */
    bool execute(worker_command_t &cmd) {
      std::unique_lock lock {mutex};
      if (stop_requested) {
        return false;
      }
      queue.push_back(&cmd);
      wake_cv.notify_one();
      done_cv.wait(lock, [&cmd] {
        return cmd.completed;
      });
      return cmd.result;
    }

    /**
     * @brief Build Win32-backed callbacks for `touch_device_session`.
     *
     * @return Populated backend operations table.
     */
    helpers::touch_backend_ops_t make_backend_ops() const {
      return {
        .sync_desktop = []() {
          return sync_thread_desktop_win32();
        },
        .create_device = [this]() -> helpers::device_create_result_t {
          const auto handle = api.create(
            PT_TOUCH,
            static_cast<ULONG>(helpers::max_contacts),
            POINTER_FEEDBACK_DEFAULT
          );
          if (!handle) {
            return {.handle = nullptr, .error_code = ::GetLastError()};
          }
          return {.handle = static_cast<void *>(handle), .error_code = 0U};
        },
        .destroy_device = [this](void *handle) {
          if (handle) {
            api.destroy(static_cast<HSYNTHETICPOINTERDEVICE>(handle));
          }
        },
        .inject = [this](void *handle, const helpers::touch_frame_t &frame) -> helpers::inject_result_t {
          std::array<POINTER_TYPE_INFO, helpers::max_contacts> native_inputs {};
          serialize_frame(frame, native_inputs);
          if (api.inject(
                static_cast<HSYNTHETICPOINTERDEVICE>(handle),
                native_inputs.data(),
                static_cast<UINT32>(frame.count)
              ) != FALSE) {
            return {.ok = true, .error_code = 0U};
          }
          return {.ok = false, .error_code = ::GetLastError()};
        },
        .now = []() {
          return helpers::touch_backend_ops_t::clock_t::now();
        },
        .log = [](bool is_warning, std::string_view message) {
          if (is_warning) {
            BOOST_LOG(warning) << message;
          } else {
            BOOST_LOG(info) << message;
          }
        },
      };
    }

    /**
     * @brief Dedicated windowless loop owning all Win32 synthetic pointer API calls.
     */
    void worker_loop() {
      helpers::touch_device_session session {make_backend_ops()};
      session.initialize();

      std::unique_lock lock {mutex};
      while (!stop_requested) {
        if (queue.empty()) {
          if (session.active_count() > 0U) {
            wake_cv.wait_for(lock, helpers::keepalive_interval, [this] {
              return stop_requested || !queue.empty();
            });
          } else {
            wake_cv.wait(lock, [this] {
              return stop_requested || !queue.empty();
            });
          }
        }
        if (stop_requested) {
          break;
        }
        if (queue.empty()) {
          lock.unlock();
          static_cast<void>(session.keepalive());
          lock.lock();
          continue;
        }

        worker_command_t *cmd = queue.front();
        queue.pop_front();
        lock.unlock();

        bool result = false;
        if (cmd->kind == worker_command_t::kind_e::submit) {
          result = session.submit(cmd->sample);
        } else {
          session.cancel_all();
          result = true;
        }

        lock.lock();
        cmd->result = result;
        cmd->completed = true;
        done_cv.notify_all();
      }

      while (!queue.empty()) {
        worker_command_t *cmd = queue.front();
        queue.pop_front();
        cmd->completed = true;
        done_cv.notify_all();
      }
      lock.unlock();
      session.shutdown();
    }

    const synthetic_pointer_api_t &api;  ///< Resolved user32 function table.
    std::mutex mutex;  ///< Protects `stop_requested` and `queue`.
    std::condition_variable wake_cv;  ///< Wakes the worker thread on commands or shutdown.
    std::condition_variable done_cv;  ///< Notifies callers when a synchronous command completes.
    std::deque<worker_command_t *> queue;  ///< Pending synchronous commands (FIFO).
    bool stop_requested = false;  ///< Signals the worker thread to exit promptly.
    std::jthread worker_thread;  ///< Single windowless thread owning desktop and handle affinity.
  };

  synthetic_touch_device_t::synthetic_touch_device_t(std::unique_ptr<impl_t> impl):
      impl_ {std::move(impl)} {}

  synthetic_touch_device_t::~synthetic_touch_device_t() = default;

  bool synthetic_touch_device_t::is_available() noexcept {
    return load_synthetic_pointer_api().available();
  }

  std::unique_ptr<synthetic_touch_device_t> synthetic_touch_device_t::create() {
    const auto &api = load_synthetic_pointer_api();
    if (!api.available()) {
      BOOST_LOG(warning) << "Windows synthetic pointer APIs are unavailable; native touch injection disabled";
      return nullptr;
    }

    // Keep the device wrapper alive even if initial CreateSyntheticPointerDevice fails on a
    // locked desktop (e.g. Winlogon) so subsequent submit() calls lazily recreate it after unlock.
    return std::unique_ptr<synthetic_touch_device_t> {
      new synthetic_touch_device_t {std::make_unique<impl_t>(api)}
    };
  }

  bool synthetic_touch_device_t::submit(const touch_port_t &touch_port, const touch_input_t &touch) {
    if (!impl_) {
      return false;
    }

    const auto kind = map_event_kind(touch.eventType);
    if (!kind.has_value()) {
      return false;
    }

    if (*kind == helpers::touch_event_kind_e::cancel_all) {
      cancel_all();
      return true;
    }

    impl_t::worker_command_t cmd;
    cmd.kind = impl_t::worker_command_t::kind_e::submit;
    cmd.sample = {
      .kind = *kind,
      .pointer_id = static_cast<std::int32_t>(touch.pointerId),
      .viewport = resolve_viewport(touch_port),
      .x = touch.x,
      .y = touch.y,
      .pressure = touch.pressureOrDistance,
      .contact_major_px = touch.contactAreaMajor,
      .contact_minor_px = touch.contactAreaMinor,
      .orientation_deg = touch_orientation_deg(touch.rotation),
    };
    return impl_->execute(cmd);
  }

  void synthetic_touch_device_t::cancel_all() {
    if (!impl_) {
      return;
    }

    impl_t::worker_command_t cmd;
    cmd.kind = impl_t::worker_command_t::kind_e::cancel_all;
    static_cast<void>(impl_->execute(cmd));
  }

}  // namespace platf::windows

#endif
