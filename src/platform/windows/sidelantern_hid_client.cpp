/**
 * @file src/platform/windows/sidelantern_hid_client.cpp
 * @brief Windows implementation of the zero-broker SideLanternHID UMDF 2 + VHF client.
 */

#ifdef _WIN32

// local includes
#include "sidelantern_hid_client.h"

// standard includes
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <random>

// platform includes
#include <Windows.h>
#include <cfgmgr32.h>
#include <objbase.h>
#if __has_include(<swdevice.h>)
  #include <swdevice.h>
  #define SLHID_HAVE_SWDEVICE_HEADER 1
#else
  #define SLHID_HAVE_SWDEVICE_HEADER 0
#endif

// local includes
#include "sidelantern_hid_ioctl.h"
#include "src/config.h"
#include "src/globals.h"
#include "src/logging.h"

namespace platf::windows::slhid {

  using namespace std::literals;

  static_assert(
    sizeof(protocol_version_t) == sizeof(SLHID::SLHID_PROTOCOL_VERSION),
    "protocol_version_t ABI must match SLHID::SLHID_PROTOCOL_VERSION"
  );

  namespace {

  #if !SLHID_HAVE_SWDEVICE_HEADER
    DECLARE_HANDLE(HSWDEVICE);
    using PHSWDEVICE = HSWDEVICE *;

    typedef enum _SW_DEVICE_CAPABILITIES {
      SWDeviceCapabilitiesNone = 0x00000000,
      SWDeviceCapabilitiesRemovable = 0x00000001,
      SWDeviceCapabilitiesSilentInstall = 0x00000002,
      SWDeviceCapabilitiesNoDisplayInUI = 0x00000004,
      SWDeviceCapabilitiesDriverRequired = 0x00000008,
    } SW_DEVICE_CAPABILITIES;

    typedef struct _SW_DEVICE_CREATE_INFO {
      ULONG cbSize;
      PCWSTR pszInstanceId;
      PCZZWSTR pszzHardwareIds;
      PCZZWSTR pszzCompatibleIds;
      const GUID *pContainerId;
      ULONG CapabilityFlags;
      PCWSTR pszDeviceDescription;
      PCWSTR pszDeviceLocation;
      const SECURITY_DESCRIPTOR *pSecurityDescriptor;
    } SW_DEVICE_CREATE_INFO;

    typedef VOID(WINAPI *SW_DEVICE_CREATE_CALLBACK)(
      HSWDEVICE hSwDevice,
      HRESULT CreateResult,
      PVOID pContext,
      PCWSTR pszDeviceInstanceId
    );
  #endif

    using sw_device_create_fn = HRESULT(WINAPI *)(
      PCWSTR pszEnumeratorName,
      PCWSTR pszParentDeviceInstance,
      const SW_DEVICE_CREATE_INFO *pCreateInfo,
      ULONG cPropertyCount,
      const void *pProperties,
      SW_DEVICE_CREATE_CALLBACK pCallback,
      PVOID pContext,
      PHSWDEVICE phSwDevice
    );
    using sw_device_close_fn = VOID(WINAPI *)(HSWDEVICE hSwDevice);

    struct sw_device_api_t {
      sw_device_create_fn create {nullptr};
      sw_device_close_fn close {nullptr};
    };

    const sw_device_api_t &get_sw_device_api() {
      static const sw_device_api_t api = []() {
        sw_device_api_t loaded {};
        HMODULE mod = GetModuleHandleW(L"cfgmgr32.dll");
        if (!mod) {
          mod = LoadLibraryW(L"cfgmgr32.dll");
        }
        if (mod) {
          loaded.create = reinterpret_cast<sw_device_create_fn>(GetProcAddress(mod, "SwDeviceCreate"));
          loaded.close = reinterpret_cast<sw_device_close_fn>(GetProcAddress(mod, "SwDeviceClose"));
        }
        return loaded;
      }();
      return api;
    }

    /** @brief Move-only RAII wrapper for Win32 handles. */
    class win_handle_t {
    public:
      win_handle_t() noexcept = default;
      explicit win_handle_t(HANDLE h) noexcept :
          m_handle(h) {}
      ~win_handle_t() noexcept {
        reset();
      }
      win_handle_t(const win_handle_t &) = delete;
      win_handle_t &operator=(const win_handle_t &) = delete;
      win_handle_t(win_handle_t &&o) noexcept :
          m_handle(o.release()) {}
      win_handle_t &operator=(win_handle_t &&o) noexcept {
        if (this != &o) {
          reset(o.release());
        }
        return *this;
      }
      [[nodiscard]] bool valid() const noexcept {
        return m_handle != nullptr && m_handle != INVALID_HANDLE_VALUE;
      }
      [[nodiscard]] HANDLE get() const noexcept {
        return m_handle;
      }
      HANDLE release() noexcept {
        HANDLE tmp = m_handle;
        m_handle = INVALID_HANDLE_VALUE;
        return tmp;
      }
      void reset(HANDLE next = INVALID_HANDLE_VALUE) noexcept {
        if (valid()) {
          CloseHandle(m_handle);
        }
        m_handle = next;
      }

    private:
      HANDLE m_handle {INVALID_HANDLE_VALUE};
    };

    /** @brief Move-only RAII wrapper for `HSWDEVICE` (`SWDeviceLifetimeHandle`). */
    class sw_device_handle_t {
    public:
      sw_device_handle_t() noexcept = default;
      explicit sw_device_handle_t(HSWDEVICE h) noexcept :
          m_handle(h) {}
      ~sw_device_handle_t() noexcept {
        reset();
      }
      sw_device_handle_t(const sw_device_handle_t &) = delete;
      sw_device_handle_t &operator=(const sw_device_handle_t &) = delete;
      sw_device_handle_t(sw_device_handle_t &&o) noexcept :
          m_handle(o.release()) {}
      sw_device_handle_t &operator=(sw_device_handle_t &&o) noexcept {
        if (this != &o) {
          reset(o.release());
        }
        return *this;
      }
      [[nodiscard]] bool valid() const noexcept {
        return m_handle != nullptr;
      }
      [[nodiscard]] HSWDEVICE get() const noexcept {
        return m_handle;
      }
      HSWDEVICE release() noexcept {
        HSWDEVICE tmp = m_handle;
        m_handle = nullptr;
        return tmp;
      }
      void reset(HSWDEVICE next = nullptr) noexcept {
        if (m_handle) {
          if (const auto &api = get_sw_device_api(); api.close) {
            api.close(m_handle);
          }
        }
        m_handle = next;
      }

    private:
      HSWDEVICE m_handle {nullptr};
    };

    struct sw_create_sync_t {
      HANDLE done_event {nullptr};
      HRESULT result {E_FAIL};
      std::wstring instance_id;
    };

    VOID WINAPI sw_create_callback(
      HSWDEVICE /*hSwDevice*/,
      HRESULT create_result,
      PVOID context,
      PCWSTR device_instance_id
    ) {
      auto *sync = static_cast<sw_create_sync_t *>(context);
      if (!sync) {
        return;
      }
      sync->result = create_result;
      if (device_instance_id) {
        sync->instance_id = device_instance_id;
      }
      if (sync->done_event) {
        SetEvent(sync->done_event);
      }
    }

    /** @brief Query the first present device interface path for a GUID. */
    std::wstring find_device_interface(const GUID &interface_guid, const wchar_t *instance_id = nullptr) {
      GUID iface = interface_guid;
      ULONG buf_len = 0;
      const CONFIGRET cr_sz = CM_Get_Device_Interface_List_SizeW(
        &buf_len,
        &iface,
        const_cast<PWSTR>(instance_id),
        CM_GET_DEVICE_INTERFACE_LIST_PRESENT
      );
      if (cr_sz == CR_SUCCESS && buf_len > 1) {
        std::vector<wchar_t> buffer(buf_len, L'\0');
        const CONFIGRET cr = CM_Get_Device_Interface_ListW(
          &iface,
          const_cast<PWSTR>(instance_id),
          buffer.data(),
          buf_len,
          CM_GET_DEVICE_INTERFACE_LIST_PRESENT
        );
        if (cr == CR_SUCCESS && buffer[0] != L'\0') {
          return std::wstring(buffer.data());
        }
      }
      return {};
    }

    /** @brief Query the symbolic interface path exposed by a newly created slot instance. */
    std::wstring wait_for_slot_interface(const std::wstring &instance_id, std::chrono::milliseconds timeout) {
      const auto deadline = std::chrono::steady_clock::now() + timeout;

      while (std::chrono::steady_clock::now() < deadline) {
        if (auto path = find_device_interface(SLHID::SLHID_SLOT_INTERFACE_GUID, instance_id.c_str()); !path.empty()) {
          return path;
        }
        Sleep(25);
      }

      return {};
    }

    /** @brief Open the SideLanternHID control node via interface GUID, falling back to `\\.\SideLanternHID`. */
    win_handle_t open_control_device(DWORD *out_error = nullptr) {
      const std::wstring iface_path = find_device_interface(SLHID::SLHID_CTRL_INTERFACE_GUID);
      if (!iface_path.empty()) {
        win_handle_t h {CreateFileW(
          iface_path.c_str(),
          GENERIC_READ | GENERIC_WRITE,
          FILE_SHARE_READ | FILE_SHARE_WRITE,
          nullptr,
          OPEN_EXISTING,
          FILE_FLAG_OVERLAPPED,
          nullptr
        )};
        if (h.valid()) {
          return h;
        }
        if (out_error) {
          *out_error = GetLastError();
        }
      }

      win_handle_t fallback {CreateFileW(
        SLHID::SLHID_CTRL_DEVICE_PATH_W,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED,
        nullptr
      )};
      if (!fallback.valid() && out_error) {
        *out_error = GetLastError();
      }
      return fallback;
    }

    /** @brief Run a synchronous `DeviceIoControl` call on an overlapped handle. */
    bool ioctl_sync(
      HANDLE handle,
      DWORD code,
      const void *in_buf,
      DWORD in_size,
      void *out_buf,
      DWORD out_size,
      DWORD *bytes_returned = nullptr
    ) {
      win_handle_t evt {CreateEventW(nullptr, TRUE, FALSE, nullptr)};
      if (!evt.valid()) {
        return false;
      }

      OVERLAPPED ov {};
      ov.hEvent = evt.get();
      DWORD returned = 0;

      const BOOL ok = DeviceIoControl(
        handle,
        code,
        const_cast<void *>(in_buf),
        in_size,
        out_buf,
        out_size,
        &returned,
        &ov
      );
      if (!ok) {
        const DWORD err = GetLastError();
        if (err != ERROR_IO_PENDING) {
          return false;
        }
        if (!GetOverlappedResult(handle, &ov, &returned, TRUE)) {
          return false;
        }
      }

      if (bytes_returned) {
        *bytes_returned = returned;
      }
      return true;
    }

    /** @brief Generate a private locally-administered MAC address (or deterministic by index). */
    std::array<std::uint8_t, MAC_BYTES> generate_slot_mac(int global_index, bool randomize) {
      if (!randomize && global_index >= 0 && global_index <= 255) {
        return {0x02, 0x00, 0x00, 0x00, 0x00, static_cast<std::uint8_t>(global_index + 1)};
      }
      std::random_device rd;
      return {
        0x02,
        0x00,
        static_cast<std::uint8_t>(rd() & 0xFFU),
        static_cast<std::uint8_t>(rd() & 0xFFU),
        static_cast<std::uint8_t>(rd() & 0xFFU),
        static_cast<std::uint8_t>(rd() & 0xFFU),
      };
    }

    /** @brief Raise motion event enablement requests at 100 Hz for motion-capable profiles. */
    void request_motion_events(const profile_e profile, const std::uint8_t client_idx, const feedback_queue_t &queue) {
      if (!queue || !get_profile_metadata(profile).supports_motion) {
        return;
      }
      queue->raise(gamepad_feedback_msg_t::make_motion_event_state(client_idx, LI_MOTION_TYPE_ACCEL, 100));
      queue->raise(gamepad_feedback_msg_t::make_motion_event_state(client_idx, LI_MOTION_TYPE_GYRO, 100));
    }

  }  // namespace

  struct sidelantern_hid_t::slot_t {
    mutable std::mutex state_mutex;
    profile_e profile {profile_e::unknown};
    std::uint8_t client_relative_index {0};
    feedback_queue_t feedback_queue;
    report_state_t state;
    rumble_led_dedup_t dedup;
    bool last_xbox_guide {false};

    sw_device_handle_t sw_device;
    win_handle_t device_handle;
    win_handle_t stop_event;
    std::atomic<bool> stopping {false};
    std::thread reader_thread;

    thread_pool_util::ThreadPool::task_id_t repeat_task {};
    std::chrono::steady_clock::time_point last_report_ts {};
  };

  sidelantern_hid_t::sidelantern_hid_t() = default;

  sidelantern_hid_t::~sidelantern_hid_t() {
    std::vector<std::unique_ptr<slot_t>> local_slots;
    {
      std::lock_guard lock(m_mutex);
      local_slots = std::move(m_slots);
    }
    for (std::size_t i = 0; i < local_slots.size(); ++i) {
      auto &slot = local_slots[i];
      if (!slot) {
        continue;
      }
      if (slot->repeat_task) {
        task_pool.cancel(slot->repeat_task);
        slot->repeat_task = nullptr;
      }
      slot->stopping.store(true, std::memory_order_release);
      if (slot->stop_event.valid()) {
        SetEvent(slot->stop_event.get());
      }
      if (slot->device_handle.valid()) {
        CancelIoEx(slot->device_handle.get(), nullptr);
      }
      if (slot->reader_thread.joinable()) {
        slot->reader_thread.join();
      }
      if (slot->device_handle.valid()) {
        ioctl_sync(slot->device_handle.get(), SLHID_IOCTL_DESTROY_DEVICE, nullptr, 0, nullptr, 0);
        slot->device_handle.reset();
      }
      slot->sw_device.reset();
    }
  }

  int sidelantern_hid_t::init() {
    const auto &sw_api = get_sw_device_api();
    if (!sw_api.create || !sw_api.close) {
      BOOST_LOG(warning) << "SideLanternHID requires SwDeviceCreate from cfgmgr32.dll; falling back to ViGEmBus"sv;
      return -1;
    }

    DWORD open_err = 0;
    win_handle_t ctrl = open_control_device(&open_err);
    if (!ctrl.valid()) {
      BOOST_LOG(warning) << "SideLanternHID control device unavailable (error "sv << open_err << "); falling back to ViGEmBus"sv;
      return -1;
    }

    SLHID::SLHID_GET_PROTOCOL_VERSION_OUT ver_out {};
    DWORD returned = 0;
    if (!ioctl_sync(ctrl.get(), SLHID_IOCTL_GET_PROTOCOL_VERSION, nullptr, 0, &ver_out, sizeof(ver_out), &returned) ||
        returned < sizeof(ver_out)) {
      BOOST_LOG(warning) << "SideLanternHID protocol version query failed; falling back to ViGEmBus"sv;
      return -1;
    }

    const protocol_version_t driver_ver {
      ver_out.Version.Major,
      ver_out.Version.Minor,
      ver_out.Version.Patch,
      ver_out.Version.Reserved,
    };
    if (!is_protocol_compatible(CURRENT_PROTOCOL_VERSION, driver_ver)) {
      BOOST_LOG(warning) << "SideLanternHID protocol mismatch (driver "sv
                         << static_cast<int>(driver_ver.major) << '.' << static_cast<int>(driver_ver.minor)
                         << ", host expects "sv
                         << static_cast<int>(CURRENT_PROTOCOL_VERSION.major) << '.' << static_cast<int>(CURRENT_PROTOCOL_VERSION.minor)
                         << "); falling back to ViGEmBus"sv;
      return -1;
    }

    SLHID::SLHID_CAPABILITIES_OUT caps {};
    if (!ioctl_sync(ctrl.get(), SLHID_IOCTL_GET_CAPABILITIES, nullptr, 0, &caps, sizeof(caps), &returned) ||
        returned < sizeof(caps) || caps.ProfileMask == 0) {
      BOOST_LOG(warning) << "SideLanternHID capability query failed; falling back to ViGEmBus"sv;
      return -1;
    }

    std::lock_guard lock(m_mutex);
    m_slots.resize(MAX_GAMEPADS);
    m_ready = true;
    BOOST_LOG(info) << "SideLanternHID UMDF 2 + VHF driver ready (protocol "sv
                    << static_cast<int>(driver_ver.major) << '.' << static_cast<int>(driver_ver.minor) << ')';
    return 0;
  }

  int sidelantern_hid_t::alloc_gamepad(const gamepad_id_t &id, const gamepad_arrival_t &metadata, feedback_queue_t feedback_queue) {
    if (!m_ready || id.globalIndex < 0 || id.globalIndex >= static_cast<int>(MAX_GAMEPADS)) {
      return -1;
    }

    const auto profile = select_profile(
      config::input.gamepad,
      metadata,
      config::input.motion_as_ds4,
      config::input.touchpad_as_ds4
    );
    const auto pmeta = get_profile_metadata(profile);
    if (profile == profile_e::unknown) {
      return -1;
    }

    const auto &sw_api = get_sw_device_api();
    if (!sw_api.create || !sw_api.close) {
      return -1;
    }

    GUID container_guid {};
    static_cast<void>(CoCreateGuid(&container_guid));

    const bool use_dualsense_mini = (profile == profile_e::dualsense);
    // Double-NUL-terminated hardware IDs for `SideLanternHID.inf` slot node sections.
    constexpr wchar_t vhf_slot_hwids[] = L"SWD\\SideLantern\\HID_Slot\0";
    constexpr wchar_t dualsense_mini_hwids[] = L"SWD\\SideLantern\\HID_DualSense\0";
    const wchar_t *slot_hwids = use_dualsense_mini ? dualsense_mini_hwids : vhf_slot_hwids;
    const std::wstring instance_name = L"Slot_" + std::to_wstring(id.globalIndex) + L"_" + std::to_wstring(GetTickCount64());

    SW_DEVICE_CREATE_INFO create_info {};
    create_info.cbSize = sizeof(create_info);
    create_info.pszInstanceId = instance_name.c_str();
    create_info.pszzHardwareIds = slot_hwids;
    create_info.pszzCompatibleIds = slot_hwids;
    create_info.pContainerId = &container_guid;
    create_info.CapabilityFlags = SWDeviceCapabilitiesRemovable | SWDeviceCapabilitiesSilentInstall | SWDeviceCapabilitiesDriverRequired;
    create_info.pszDeviceDescription = use_dualsense_mini ? L"DualSense Wireless Controller" : L"SideLantern Virtual Gamepad";

    sw_create_sync_t sync {};
    win_handle_t done_evt {CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    if (!done_evt.valid()) {
      return -1;
    }
    sync.done_event = done_evt.get();

    HSWDEVICE raw_sw = nullptr;
    // For `mshidumdf` DualSense, `hidclass` derives the child PDO DeviceID (`HID\<enumerator>`)
    // from the parent SWD enumerator name, so using `VID_054C&PID_0CE6&MI_03` exposes the exact
    // `\\?\hid#vid_054c&pid_0ce6&mi_03#...` path expected by native DualSense consumers.
    const wchar_t *sw_enumerator = use_dualsense_mini ? L"VID_054C&PID_0CE6&MI_03" : L"SideLanternHID";
    const HRESULT hr = sw_api.create(
      sw_enumerator,
      L"HTREE\\ROOT\\0",
      &create_info,
      0,
      nullptr,
      sw_create_callback,
      &sync,
      &raw_sw
    );
    if (FAILED(hr) || !raw_sw) {
      BOOST_LOG(warning) << "SwDeviceCreate failed for SideLanternHID slot "sv << id.globalIndex
                         << " (HRESULT 0x"sv << std::hex << hr << std::dec << "); ensure Sunshine runs under SYSTEM/Admin"sv;
      return -1;
    }

    sw_device_handle_t sw_handle {raw_sw};
    const DWORD wait_rc = WaitForSingleObject(done_evt.get(), 5000);
    if (wait_rc != WAIT_OBJECT_0 || FAILED(sync.result) || sync.instance_id.empty()) {
      BOOST_LOG(warning) << "Timed out waiting for SideLanternHID slot "sv << id.globalIndex << " PnP enumeration"sv;
      return -1;
    }

    win_handle_t dev_handle;
    if (use_dualsense_mini) {
      DWORD open_err = 0;
      dev_handle = open_control_device(&open_err);
      if (!dev_handle.valid()) {
        BOOST_LOG(warning) << "Failed to open SideLanternHID control sideband for DualSense slot "sv << id.globalIndex
                           << " (error "sv << open_err << ')';
        return -1;
      }
    } else {
      const std::wstring iface_path = wait_for_slot_interface(sync.instance_id, 5000ms);
      if (iface_path.empty()) {
        BOOST_LOG(warning) << "SideLanternHID slot interface did not arrive for "sv << id.globalIndex;
        return -1;
      }

      dev_handle.reset(CreateFileW(
        iface_path.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,  // Exclusive single-owner handle enforced both here and in driver.
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED,
        nullptr
      ));
      if (!dev_handle.valid()) {
        BOOST_LOG(warning) << "Failed to open SideLanternHID slot "sv << id.globalIndex << " (error "sv << GetLastError() << ')';
        return -1;
      }
    }

    auto slot = std::make_unique<slot_t>();
    slot->profile = profile;
    slot->client_relative_index = id.clientRelativeIndex;
    slot->feedback_queue = feedback_queue;
    slot->state.ds4_back_as_touchpad_click = config::input.ds4_back_as_touchpad_click;
    slot->state.mac = generate_slot_mac(id.globalIndex, config::input.virtualhid_randomize_mac);
    slot->last_report_ts = std::chrono::steady_clock::now();

    const auto upload_features = [&]() {
      const auto feature_reports = build_default_feature_reports(profile, slot->state.mac);
      for (const auto &fr : feature_reports) {
        SLHID::SLHID_FEATURE_REPORT payload {};
        payload.ReportId = fr.report_id;
        payload.Length = static_cast<UINT32>(std::min<std::size_t>(fr.data.size(), SLHID_MAX_FEATURE_BYTES));
        std::memcpy(payload.Data, fr.data.data(), payload.Length);
        if (!ioctl_sync(dev_handle.get(), SLHID_IOCTL_SET_FEATURE_REPORT, &payload, sizeof(payload), nullptr, 0)) {
          BOOST_LOG(warning) << "SLHID_IOCTL_SET_FEATURE_REPORT failed for slot "sv << id.globalIndex
                             << " (reportId=0x"sv << std::hex << static_cast<unsigned>(fr.report_id) << std::dec
                             << ", error "sv << GetLastError() << ')';
        }
      }
    };

    SLHID::SLHID_CREATE_DEVICE_PARAMS params {};
    params.Profile = static_cast<UINT32>(profile);
    params.VendorId = pmeta.vendor_id;
    params.ProductId = pmeta.product_id;
    params.VersionNumber = pmeta.version_number;
    std::memcpy(params.SerialMac, slot->state.mac.data(), MAC_BYTES);
    params.ContainerGuid = container_guid;

    SLHID::SLHID_CREATE_DEVICE_OUT out_info {};
    DWORD returned = 0;

    if (use_dualsense_mini) {
      // Wait for `mshidumdf` + `DualSenseMini_Initialize` to register this ContainerGuid.
      bool bound = false;
      DWORD last_err = 0;
      const auto deadline = std::chrono::steady_clock::now() + 5000ms;
      while (std::chrono::steady_clock::now() < deadline) {
        if (ioctl_sync(dev_handle.get(), SLHID_IOCTL_CREATE_DEVICE, &params, sizeof(params), &out_info, sizeof(out_info), &returned)) {
          bound = true;
          break;
        }
        last_err = GetLastError();
        if (last_err != ERROR_NOT_FOUND && last_err != ERROR_FILE_NOT_FOUND) {
          break;
        }
        Sleep(25);
      }
      if (!bound) {
        BOOST_LOG(warning) << "SLHID_IOCTL_CREATE_DEVICE (DualSense mshidumdf) failed for slot "sv << id.globalIndex
                           << " (error "sv << last_err << ')';
        return -1;
      }
      upload_features();
    } else {
      // Upload cached Feature Reports before starting VHF so SDL3/Steam read them immediately on arrival.
      upload_features();
      if (!ioctl_sync(dev_handle.get(), SLHID_IOCTL_CREATE_DEVICE, &params, sizeof(params), &out_info, sizeof(out_info), &returned)) {
        BOOST_LOG(warning) << "SLHID_IOCTL_CREATE_DEVICE failed for slot "sv << id.globalIndex << " (error "sv << GetLastError() << ')';
        return -1;
      }
    }

    slot->stop_event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    slot->sw_device = std::move(sw_handle);
    slot->device_handle = std::move(dev_handle);

    // Initialize default gravity accelerometer sample for motion-capable profiles.
    if (pmeta.supports_motion) {
      gamepad_motion_t gravity {};
      gravity.motionType = LI_MOTION_TYPE_ACCEL;
      gravity.y = EARTH_G;
      apply_motion(profile, slot->state, gravity);
    }

    slot_t *raw_slot = slot.get();
    slot->reader_thread = std::thread(&sidelantern_hid_t::output_reader_loop, this, id.globalIndex, raw_slot);

    {
      std::lock_guard lock(m_mutex);
      if (id.globalIndex >= static_cast<int>(m_slots.size())) {
        m_slots.resize(id.globalIndex + 1);
      }
      m_slots[id.globalIndex] = std::move(slot);
    }

    request_motion_events(profile, id.clientRelativeIndex, feedback_queue);
    if (profile == profile_e::ds4 || profile == profile_e::switch_pro) {
      schedule_input_keepalive(id.globalIndex);
    }

    BOOST_LOG(info) << "Allocated SideLanternHID slot "sv << id.globalIndex << " (profile="sv << static_cast<int>(profile) << ')';
    return 0;
  }

  int sidelantern_hid_t::rebind_gamepad(const gamepad_id_t &id, feedback_queue_t feedback_queue) {
    std::lock_guard lock(m_mutex);
    if (id.globalIndex < 0 || id.globalIndex >= static_cast<int>(m_slots.size()) || !m_slots[id.globalIndex]) {
      return -1;
    }
    auto &slot = *m_slots[id.globalIndex];
    std::lock_guard state_lock(slot.state_mutex);
    slot.client_relative_index = id.clientRelativeIndex;
    slot.feedback_queue = std::move(feedback_queue);
    const auto cached_triggers = slot.dedup.snapshot_adaptive_triggers();
    slot.dedup.reset();
    request_motion_events(slot.profile, id.clientRelativeIndex, slot.feedback_queue);
    if (!cached_triggers.empty()) {
      slot.dedup.restore_adaptive_triggers(cached_triggers);
      if (slot.feedback_queue) {
        slot.feedback_queue->raise(make_adaptive_triggers_feedback(id.clientRelativeIndex, cached_triggers));
      }
    }
    return 0;
  }

  bool sidelantern_hid_t::has_gamepad(int nr) const {
    std::lock_guard lock(m_mutex);
    return nr >= 0 && nr < static_cast<int>(m_slots.size()) && m_slots[nr] != nullptr;
  }

  void sidelantern_hid_t::free_target(int nr) {
    std::unique_ptr<slot_t> slot;
    {
      std::lock_guard lock(m_mutex);
      if (nr < 0 || nr >= static_cast<int>(m_slots.size()) || !m_slots[nr]) {
        return;
      }
      slot = std::move(m_slots[nr]);
    }

    if (slot->repeat_task) {
      task_pool.cancel(slot->repeat_task);
      slot->repeat_task = nullptr;
    }
    slot->stopping.store(true, std::memory_order_release);
    if (slot->stop_event.valid()) {
      SetEvent(slot->stop_event.get());
    }
    if (slot->device_handle.valid()) {
      CancelIoEx(slot->device_handle.get(), nullptr);
    }
    if (slot->reader_thread.joinable()) {
      slot->reader_thread.join();
    }
    if (slot->device_handle.valid()) {
      ioctl_sync(slot->device_handle.get(), SLHID_IOCTL_DESTROY_DEVICE, nullptr, 0, nullptr, 0);
      slot->device_handle.reset();
    }
    slot->sw_device.reset();
  }

  int sidelantern_hid_t::send_input_report_locked(slot_t &slot) {
    if (!slot.device_handle.valid()) {
      return -1;
    }

    const auto now = std::chrono::steady_clock::now();
    if (slot.profile == profile_e::ds4) {
      const auto delta_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - slot.last_report_ts);
      slot.state.ds4_timestamp += static_cast<std::uint16_t>(delta_ns.count() / 5333);
    } else if (slot.profile == profile_e::dualsense) {
      const auto delta_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - slot.last_report_ts);
      slot.state.sensor_timestamp += static_cast<std::uint32_t>(delta_ns.count() / 333);
    }
    slot.state.sequence++;
    slot.last_report_ts = now;

    std::array<std::uint8_t, MAX_REPORT_BYTES> encoded {};
    const std::size_t len = encode_input_report(slot.profile, slot.state, encoded);
    if (len == 0) {
      return -1;
    }

    SLHID::SLHID_INPUT_REPORT req {};
    req.Length = static_cast<UINT32>(len);
    std::memcpy(req.Data, encoded.data(), len);
    return ioctl_sync(slot.device_handle.get(), SLHID_IOCTL_SUBMIT_INPUT_REPORT, &req, sizeof(req), nullptr, 0) ? 0 : -1;
  }

  /** @brief Submit an already-encoded auxiliary input report (e.g. Xbox Guide or Battery). */
  static int submit_aux_input_report(HANDLE device_handle, const std::array<std::uint8_t, MAX_REPORT_BYTES> &encoded, std::size_t len) {
    if (!device_handle || device_handle == INVALID_HANDLE_VALUE || len == 0 || len > SLHID_MAX_REPORT_BYTES) {
      return -1;
    }
    SLHID::SLHID_INPUT_REPORT req {};
    req.Length = static_cast<UINT32>(len);
    std::memcpy(req.Data, encoded.data(), len);
    return ioctl_sync(device_handle, SLHID_IOCTL_SUBMIT_INPUT_REPORT, &req, sizeof(req), nullptr, 0) ? 0 : -1;
  }

  void sidelantern_hid_t::schedule_input_keepalive(int nr) {
    std::lock_guard lock(m_mutex);
    schedule_input_keepalive_locked(nr);
  }

  void sidelantern_hid_t::schedule_input_keepalive_locked(int nr) {
    if (nr < 0 || nr >= static_cast<int>(m_slots.size()) || !m_slots[nr]) {
      return;
    }
    auto &slot = *m_slots[nr];
    if (slot.repeat_task) {
      task_pool.cancel(slot.repeat_task);
    }
    // Switch Pro USB SDL/Steam polling triggers synchronous 0x80 0x04 ForceUSB retries
    // after 100ms without an input report, so keep Switch Pro reports flowing at 50ms.
    const auto interval = slot.profile == profile_e::switch_pro ? 50ms : 100ms;
    slot.repeat_task = task_pool.pushDelayed([this, nr]() {
      std::lock_guard guard(m_mutex);
      if (nr < 0 || nr >= static_cast<int>(m_slots.size()) || !m_slots[nr]) {
        return;
      }
      auto &s = *m_slots[nr];
      if (s.stopping.load(std::memory_order_acquire)) {
        return;
      }
      {
        std::lock_guard slock(s.state_mutex);
        static_cast<void>(send_input_report_locked(s));
      }
      s.repeat_task = nullptr;
      schedule_input_keepalive_locked(nr);
    }, interval).task_id;
  }

  void sidelantern_hid_t::gamepad_update(int nr, const gamepad_state_t &state) {
    std::lock_guard lock(m_mutex);
    if (nr < 0 || nr >= static_cast<int>(m_slots.size()) || !m_slots[nr]) {
      return;
    }
    auto &slot = *m_slots[nr];
    std::lock_guard state_lock(slot.state_mutex);
    slot.state.buttons = state;
    slot.state.ds4_back_as_touchpad_click = config::input.ds4_back_as_touchpad_click;
    static_cast<void>(send_input_report_locked(slot));
    if (slot.profile == profile_e::xbox_one) {
      const bool guide_now = (state.buttonFlags & HOME) != 0;
      if (guide_now != slot.last_xbox_guide) {
        slot.last_xbox_guide = guide_now;
        std::array<std::uint8_t, MAX_REPORT_BYTES> guide_buf {};
        const std::size_t guide_len = encode_xbox_one_guide_input(guide_now, guide_buf);
        static_cast<void>(submit_aux_input_report(slot.device_handle.get(), guide_buf, guide_len));
      }
    }
  }

  void sidelantern_hid_t::gamepad_touch(const gamepad_touch_t &touch) {
    std::lock_guard lock(m_mutex);
    const int nr = touch.id.globalIndex;
    if (nr < 0 || nr >= static_cast<int>(m_slots.size()) || !m_slots[nr]) {
      return;
    }
    auto &slot = *m_slots[nr];
    if (!get_profile_metadata(slot.profile).supports_touchpad) {
      return;
    }
    const std::uint16_t max_y = slot.profile == profile_e::ds4 ? 943U : 1080U;
    std::lock_guard state_lock(slot.state_mutex);
    if (slot.state.touch.apply(touch, 1920U, max_y)) {
      static_cast<void>(send_input_report_locked(slot));
    }
  }

  void sidelantern_hid_t::gamepad_motion(const gamepad_motion_t &motion) {
    std::lock_guard lock(m_mutex);
    const int nr = motion.id.globalIndex;
    if (nr < 0 || nr >= static_cast<int>(m_slots.size()) || !m_slots[nr]) {
      return;
    }
    auto &slot = *m_slots[nr];
    std::lock_guard state_lock(slot.state_mutex);
    if (apply_motion(slot.profile, slot.state, motion)) {
      static_cast<void>(send_input_report_locked(slot));
    }
  }

  void sidelantern_hid_t::gamepad_battery(const gamepad_battery_t &battery) {
    std::lock_guard lock(m_mutex);
    const int nr = battery.id.globalIndex;
    if (nr < 0 || nr >= static_cast<int>(m_slots.size()) || !m_slots[nr]) {
      return;
    }
    auto &slot = *m_slots[nr];
    if (!get_profile_metadata(slot.profile).supports_battery) {
      return;
    }
    std::lock_guard state_lock(slot.state_mutex);
    slot.state.battery_state = battery.state;
    slot.state.battery_percentage = battery.percentage;
    if (slot.profile == profile_e::xbox_one) {
      std::array<std::uint8_t, MAX_REPORT_BYTES> battery_buf {};
      const std::size_t battery_len = encode_xbox_one_battery_input(battery.percentage, battery_buf);
      static_cast<void>(submit_aux_input_report(slot.device_handle.get(), battery_buf, battery_len));
      return;
    }
    static_cast<void>(send_input_report_locked(slot));
  }

  void sidelantern_hid_t::set_raw_output_hook(raw_output_hook_t hook) {
    std::lock_guard lock(m_mutex);
    m_raw_output_hook = std::move(hook);
  }

  void sidelantern_hid_t::output_reader_loop(int nr, slot_t *slot) {
    win_handle_t io_evt {CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    if (!io_evt.valid()) {
      BOOST_LOG(warning) << "SideLanternHID slot "sv << nr << " output reader failed to create event (error "sv << GetLastError() << ')';
      return;
    }

    BOOST_LOG(debug) << "SideLanternHID slot "sv << nr << " output reader started (profile="sv << static_cast<int>(slot->profile) << ')';
    HANDLE waits[2] = {slot->stop_event.get(), io_evt.get()};
    bool logged_first_output = false;
    std::uint32_t error_count = 0;
    auto last_error_log = std::chrono::steady_clock::time_point {};
    const auto log_io_error = [&](const char *op, DWORD err) {
      ++error_count;
      const auto now = std::chrono::steady_clock::now();
      if (error_count == 1 || (error_count % 100U) == 0 || (now - last_error_log) >= 5s) {
        last_error_log = now;
        BOOST_LOG(warning) << "SideLanternHID slot "sv << nr << ' ' << op
                           << " failed (error "sv << err << ", count="sv << error_count << ')';
      }
    };

    while (!slot->stopping.load(std::memory_order_acquire)) {
      ResetEvent(io_evt.get());
      OVERLAPPED ov {};
      ov.hEvent = io_evt.get();
      SLHID::SLHID_OUTPUT_REPORT_EVENT evt {};
      DWORD returned = 0;

      const BOOL ok = DeviceIoControl(
        slot->device_handle.get(),
        SLHID_IOCTL_READ_OUTPUT_REPORT,
        nullptr,
        0,
        &evt,
        sizeof(evt),
        &returned,
        &ov
      );
      if (!ok) {
        const DWORD err = GetLastError();
        if (err != ERROR_IO_PENDING) {
          if (slot->stopping.load(std::memory_order_acquire) || err == ERROR_OPERATION_ABORTED) {
            break;
          }
          log_io_error("SLHID_IOCTL_READ_OUTPUT_REPORT", err);
          Sleep(10);
          continue;
        }
        const DWORD wait_rc = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (wait_rc == WAIT_OBJECT_0 || slot->stopping.load(std::memory_order_acquire)) {
          CancelIoEx(slot->device_handle.get(), &ov);
          // Drain cancelled IRP before unwinding stack-allocated OVERLAPPED and event buffer.
          DWORD cancel_bytes = 0;
          static_cast<void>(GetOverlappedResult(slot->device_handle.get(), &ov, &cancel_bytes, TRUE));
          break;
        }
        if (!GetOverlappedResult(slot->device_handle.get(), &ov, &returned, FALSE)) {
          const DWORD ov_err = GetLastError();
          if (ov_err == ERROR_OPERATION_ABORTED || slot->stopping.load(std::memory_order_acquire)) {
            break;
          }
          log_io_error("GetOverlappedResult(READ_OUTPUT_REPORT)", ov_err);
          continue;
        }
      }

      if (returned < offsetof(SLHID::SLHID_OUTPUT_REPORT_EVENT, Data) || evt.Length > SLHID_MAX_REPORT_BYTES) {
        continue;
      }

      const std::span<const std::uint8_t> raw_data(evt.Data, evt.Length);
      raw_output_hook_t hook_copy;
      {
        std::lock_guard lock(m_mutex);
        hook_copy = m_raw_output_hook;
      }
      if (hook_copy) {
        hook_copy(slot->profile, evt.ReportId, raw_data);
      }

      feedback_event_t decoded;
      feedback_queue_t fb_queue;
      std::uint8_t client_idx = 0;
      bool send_rumble = false;
      bool send_rgb = false;
      adaptive_trigger_update_t trigger_update {};
      std::uint8_t switch_reply_id = 0;
      bool send_mode_report = false;
      bool send_force_usb_report = false;
      bool current_switch_full_mode = false;
      {
        std::lock_guard state_lock(slot->state_mutex);
        const bool prev_switch_full_mode = slot->state.switch_full_mode;
        decoded = decode_output_report(slot->profile, evt.ReportId, raw_data, slot->state);
        current_switch_full_mode = slot->state.switch_full_mode;
        fb_queue = slot->feedback_queue;
        client_idx = slot->client_relative_index;
        if (decoded.has_rumble) {
          send_rumble = slot->dedup.should_send_rumble(decoded.low_freq_rumble, decoded.high_freq_rumble);
        }
        if (decoded.has_rgb_led) {
          send_rgb = slot->dedup.should_send_rgb_led(decoded.led_r, decoded.led_g, decoded.led_b);
        }
        if (decoded.has_left_trigger_effect || decoded.has_right_trigger_effect) {
          trigger_update = slot->dedup.filter_adaptive_triggers(decoded);
        }
        if (decoded.has_switch_reply && !decoded.switch_reply.empty() && slot->device_handle.valid()) {
          switch_reply_id = decoded.switch_reply[0];
          SLHID::SLHID_INPUT_REPORT reply_req {};
          reply_req.Length = static_cast<UINT32>(std::min<std::size_t>(decoded.switch_reply.size(), SLHID_MAX_REPORT_BYTES));
          std::memcpy(reply_req.Data, decoded.switch_reply.data(), reply_req.Length);
          static_cast<void>(ioctl_sync(slot->device_handle.get(), SLHID_IOCTL_SUBMIT_INPUT_REPORT, &reply_req, sizeof(reply_req), nullptr, 0));
        }
        send_mode_report = (slot->profile == profile_e::switch_pro && current_switch_full_mode != prev_switch_full_mode);
        send_force_usb_report = (
          slot->profile == profile_e::switch_pro &&
          evt.ReportId == 0x80 &&
          ((raw_data.size() >= 2 && raw_data[0] == 0x80 && raw_data[1] == 0x04) ||
           (raw_data.size() >= 1 && raw_data[0] == 0x04))
        );
        if (send_mode_report || send_force_usb_report) {
          static_cast<void>(send_input_report_locked(*slot));
        }
      }

      if (!logged_first_output) {
        logged_first_output = true;
        BOOST_LOG(info) << "SideLanternHID slot "sv << nr << " first output report (profile="sv
                        << static_cast<int>(slot->profile) << ", reportId=0x"sv << std::hex
                        << static_cast<unsigned>(evt.ReportId) << std::dec << ", len="sv << evt.Length
                        << ", has_rumble="sv << decoded.has_rumble << ", low="sv << decoded.low_freq_rumble
                        << ", high="sv << decoded.high_freq_rumble
                        << ", trigger_flags=0x"sv << std::hex << static_cast<unsigned>(trigger_update.event_flags)
                        << ", switch_reply=0x"sv << static_cast<unsigned>(switch_reply_id) << std::dec << ')';
      } else if (send_mode_report) {
        BOOST_LOG(info) << "SideLanternHID slot "sv << nr << " Switch Pro input mode switched (full_mode="sv
                        << current_switch_full_mode << ')';
      } else {
        BOOST_LOG(debug) << "SideLanternHID slot "sv << nr << " output report (profile="sv
                         << static_cast<int>(slot->profile) << ", reportId=0x"sv << std::hex
                         << static_cast<unsigned>(evt.ReportId) << std::dec << ", len="sv << evt.Length
                         << ", has_rumble="sv << decoded.has_rumble << ", low="sv << decoded.low_freq_rumble
                         << ", high="sv << decoded.high_freq_rumble
                         << ", trigger_flags=0x"sv << std::hex << static_cast<unsigned>(trigger_update.event_flags)
                         << ", switch_reply=0x"sv << static_cast<unsigned>(switch_reply_id) << std::dec << ')';
      }

      if (fb_queue) {
        if (send_rumble) {
          fb_queue->raise(gamepad_feedback_msg_t::make_rumble(client_idx, decoded.low_freq_rumble, decoded.high_freq_rumble));
        }
        if (send_rgb) {
          fb_queue->raise(gamepad_feedback_msg_t::make_rgb_led(client_idx, decoded.led_r, decoded.led_g, decoded.led_b));
        }
        if (!trigger_update.empty()) {
          fb_queue->raise(make_adaptive_triggers_feedback(client_idx, trigger_update));
        }
      }
    }

    BOOST_LOG(debug) << "SideLanternHID slot "sv << nr << " output reader exited (errors="sv << error_count << ')';
  }

}  // namespace platf::windows::slhid

#endif  // _WIN32
