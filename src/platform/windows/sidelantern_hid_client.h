/**
 * @file src/platform/windows/sidelantern_hid_client.h
 * @brief Windows zero-broker UMDF 2 + VHF client using `SwDeviceCreate` and overlapped IOCTLs.
 */
#pragma once

#ifdef _WIN32

// standard includes
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// platform includes
#include <Windows.h>

// local includes
#include "sidelantern_hid_reports.h"
#include "src/platform/common.h"

namespace platf::windows::slhid {

  /**
   * @brief Manages dynamic virtual gamepad slots backed by SideLanternHID (UMDF 2 + VHF).
   *
   * Zero-broker design: `sunshine.exe` (running with the duplicated `SYSTEM`
   * token from `SideLanternService.exe`) calls `SwDeviceCreate` per slot with
   * default `SWDeviceLifetimeHandle`, so Windows PnP and the driver's
   * `EvtFileCleanup` automatically remove every virtual controller on exit or
   * crash.
   */
  class sidelantern_hid_t {
  public:
    /** @brief Construct an uninitialized client. Call `init()` before allocating slots. */
    sidelantern_hid_t();
    /** @brief Tear down all active slots and release driver handles. */
    ~sidelantern_hid_t();

    sidelantern_hid_t(const sidelantern_hid_t &) = delete;
    sidelantern_hid_t &operator=(const sidelantern_hid_t &) = delete;

    /**
     * @brief Probe `\\.\SideLanternHID`, verify protocol version, and check capabilities.
     *
     * @return 0 on success; -1 when driver is missing, inaccessible, or incompatible.
     */
    int init();

    /** @brief Return true after `init()` succeeds. */
    [[nodiscard]] bool is_ready() const noexcept {
      return m_ready;
    }

    /**
     * @brief Allocate a dynamic `SWD\SideLantern\HID_Slot` device and start its VHF instance.
     *
     * @param id Global and client-relative gamepad identifiers.
     * @param metadata Client arrival metadata.
     * @param feedback_queue Queue receiving rumble, RGB LED, and motion requests.
     * @return 0 on success; -1 on failure (caller may safely fall back to ViGEmBus).
     */
    int alloc_gamepad(const gamepad_id_t &id, const gamepad_arrival_t &metadata, feedback_queue_t feedback_queue);

    /**
     * @brief Rebind an active slot's feedback queue to a resumed streaming client.
     *
     * @param id Global and client-relative identifiers.
     * @param feedback_queue Resumed client's feedback queue.
     * @return 0 on success; -1 if the slot is not active.
     */
    int rebind_gamepad(const gamepad_id_t &id, feedback_queue_t feedback_queue);

    /** @brief Check whether global index `nr` is currently owned by SideLanternHID. */
    [[nodiscard]] bool has_gamepad(int nr) const;

    /** @brief Stop and destroy the virtual gamepad at global index `nr`. */
    void free_target(int nr);

    /** @brief Submit updated buttons, sticks, and triggers for slot `nr`. */
    void gamepad_update(int nr, const gamepad_state_t &state);

    /** @brief Submit a 2-finger touchpad event (DS4 / DualSense). */
    void gamepad_touch(const gamepad_touch_t &touch);

    /** @brief Submit an accelerometer or gyroscope sample (DS4 / DualSense / Switch Pro). */
    void gamepad_motion(const gamepad_motion_t &motion);

    /** @brief Submit a battery state/percentage update. */
    void gamepad_battery(const gamepad_battery_t &battery);

    /**
     * @brief Register an optional Phase 2 callback for unmodified raw HID Output Reports.
     *
     * @param hook Callback invoked alongside Phase 1 rumble/LED parsing.
     */
    void set_raw_output_hook(raw_output_hook_t hook);

  private:
    struct slot_t;

    int send_input_report_locked(slot_t &slot);
    void schedule_input_keepalive(int nr);
    void schedule_input_keepalive_locked(int nr);
    void output_reader_loop(int nr, slot_t *slot);

    bool m_ready {false};  ///< True after successful control-node probe.
    mutable std::mutex m_mutex;  ///< Guards slot vector lifecycle and `m_raw_output_hook`.
    std::vector<std::unique_ptr<slot_t>> m_slots;  ///< Active per-slot state indexed by `globalIndex`.
    raw_output_hook_t m_raw_output_hook;  ///< Optional Phase 2 raw output report hook.
  };

}  // namespace platf::windows::slhid

#endif  // _WIN32
