/**
 * @file src/platform/windows/synthetic_touch.h
 * @brief Declarations for SideLantern's Windows synthetic touchscreen backend.
 */
#pragma once

#ifdef _WIN32

  // standard includes
  #include <memory>

  // local includes
  #include "src/platform/common.h"

namespace platf::windows {

  /**
   * @brief Per-client Windows synthetic touchscreen backed by user32 synthetic pointer APIs.
   *
   * Dynamically resolves `CreateSyntheticPointerDevice`, `InjectSyntheticPointerInput`,
   * and `DestroySyntheticPointerDevice` from `user32.dll` and routes all Win32 desktop-sync,
   * device-lifecycle, injection, and 50ms keepalive operations through a single owned
   * windowless worker thread. Automatically recreates the handle and resyncs the thread
   * desktop after `ERROR_ACCESS_DENIED` (5) or `ERROR_INVALID_HANDLE` (6), and stays alive
   * for lazy creation when initial creation fails on a locked desktop.
   */
  class synthetic_touch_device_t {
  public:
    /**
     * @brief Return whether Windows synthetic pointer APIs are available on this system.
     *
     * @return True when user32 exposes the synthetic pointer entry points.
     */
    static bool is_available() noexcept;

    /**
     * @brief Create a Windows synthetic touchscreen device when supported by the OS.
     *
     * @return Owning pointer to the device, or nullptr when synthetic touch APIs are unavailable.
     */
    static std::unique_ptr<synthetic_touch_device_t> create();

    /**
     * @brief Destroy the device, stop the keepalive thread, and cancel active contacts.
     */
    ~synthetic_touch_device_t();

    synthetic_touch_device_t(const synthetic_touch_device_t &) = delete;
    synthetic_touch_device_t &operator=(const synthetic_touch_device_t &) = delete;
    synthetic_touch_device_t(synthetic_touch_device_t &&) = delete;
    synthetic_touch_device_t &operator=(synthetic_touch_device_t &&) = delete;

    /**
     * @brief Translate and inject a Moonlight touch event on the owned worker thread.
     *
     * @param touch_port Target monitor geometry in virtual-desktop coordinates.
     * @param touch Incoming touch event.
     * @return True when the event was injected (or `LI_TOUCH_EVENT_CANCEL_ALL` completed).
     */
    bool submit(const touch_port_t &touch_port, const touch_input_t &touch);

    /**
     * @brief Cancel all currently active contacts and clear internal state.
     */
    void cancel_all();

  private:
    struct impl_t;

    explicit synthetic_touch_device_t(std::unique_ptr<impl_t> impl);

    std::unique_ptr<impl_t> impl_;
  };

}  // namespace platf::windows

#endif
