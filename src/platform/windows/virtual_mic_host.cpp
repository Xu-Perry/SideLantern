/**
 * @file src/platform/windows/virtual_mic_host.cpp
 * @brief Windows Steam virtual microphone WASAPI render injection, session demand monitoring, and default-input lifecycle.
 */

// standard includes
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// platform includes
// prevent clang format from "optimizing" the header include order
// clang-format off
#ifndef NOMINMAX
  #define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <newdev.h>
#include <propsys.h>
#include <winreg.h>
// clang-format on

// local includes
#include "src/logging.h"
#include "src/platform/common.h"
#include "src/platform/windows/utf_utils.h"
#include "src/platform/windows/virtual_mic_helpers.h"
#include "src/platform/windows/virtual_mic_host.h"
#include "src/utility.h"

// Must be the last included file
// clang-format off
#include "PolicyConfig.h"
// clang-format on

namespace platf::windows::virtual_mic {
  using namespace std::literals;
  namespace helpers = platf::windows::virtual_mic_helpers;

  namespace {
#if defined(__aarch64__) || defined(_M_ARM64)
    constexpr std::wstring_view STEAM_DRIVER_SUBDIR = L"arm64";
#else
    constexpr std::wstring_view STEAM_DRIVER_SUBDIR = L"x64";
#endif

    // Local COM GUID constants avoid colliding with audio.cpp's INITGUID definitions and libuuid gaps.
    constexpr GUID kCLSID_MMDeviceEnumerator = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
    constexpr GUID kIID_IMMDeviceEnumerator = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
    constexpr GUID kIID_IAudioClient = {0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
    constexpr GUID kIID_IAudioRenderClient = {0xf294acfc, 0x3146, 0x4483, {0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2}};
    constexpr GUID kIID_IAudioSessionManager2 = {0x77aa99a0, 0x1bd6, 0x484f, {0x8b, 0xc7, 0x2c, 0x65, 0x4c, 0x9a, 0x9b, 0x6f}};
    constexpr GUID kIID_IAudioSessionControl2 = {0xbfb7ff88, 0x7239, 0x4fc9, {0x8f, 0xa2, 0x07, 0xc9, 0x50, 0xbe, 0x9c, 0x6d}};
    constexpr GUID kIID_IAudioSessionNotification = {0x641dd20b, 0x4d41, 0x49cc, {0xab, 0xa3, 0x17, 0x4b, 0x94, 0x77, 0xbb, 0x08}};
    constexpr GUID kIID_IAudioSessionEvents = {0x24918acc, 0x64b3, 0x37c1, {0x8c, 0xa9, 0x74, 0xa6, 0x6e, 0x99, 0x57, 0xa8}};
    constexpr GUID kCLSID_CPolicyConfigClient = {0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};
    constexpr GUID kIID_IPolicyConfig = {0xf8679f50, 0x850a, 0x41cf, {0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8}};

    constexpr GUID kSubFormatPcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
    constexpr GUID kSubFormatIeeeFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

    constexpr PROPERTYKEY kPKEY_Device_DeviceDesc = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 2};
    constexpr PROPERTYKEY kPKEY_Device_FriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
    constexpr PROPERTYKEY kPKEY_DeviceInterface_FriendlyName = {{0x026e516e, 0xb814, 0x414b, {0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22}}, 2};

    constexpr std::uint32_t WIN32_ERR_ELEVATION_REQUIRED = 740;
    constexpr auto RENDER_IDLE_STOP_DELAY = std::chrono::milliseconds {200};
    constexpr auto RENDER_TICK_PERIOD = std::chrono::milliseconds {10};

    template<class T>
    void release_com(T *p) {
      if (p) {
        p->Release();
      }
    }

    template<class T>
    void free_co_task_mem(T *p) {
      if (p) {
        CoTaskMemFree(static_cast<LPVOID>(p));
      }
    }

    template<class T>
    using com_ptr_t = util::safe_ptr<T, &release_com<T>>;

    using co_wave_format_t = util::safe_ptr<WAVEFORMATEX, &free_co_task_mem<WAVEFORMATEX>>;
    using co_wstring_t = util::safe_ptr<WCHAR, &free_co_task_mem<WCHAR>>;

    template<class T>
    com_ptr_t<T> clone_com_ptr(com_ptr_t<T> &src) {
      if (!src) {
        return nullptr;
      }
      src->AddRef();
      return com_ptr_t<T> {src.get()};
    }

    template<class T>
    com_ptr_t<T> retain_com_ptr(T *raw) {
      if (!raw) {
        return nullptr;
      }
      raw->AddRef();
      return com_ptr_t<T> {raw};
    }

    /**
     * @brief Apartment-safe COM initialization guard for worker threads and probe calls.
     */
    class scoped_co_init_t {
    public:
      scoped_co_init_t() {
        hr_ = CoInitializeEx(nullptr, COINIT_MULTITHREADED | COINIT_SPEED_OVER_MEMORY);
      }

      ~scoped_co_init_t() {
        if (hr_ == S_OK || hr_ == S_FALSE) {
          CoUninitialize();
        }
      }

      scoped_co_init_t(const scoped_co_init_t &) = delete;
      scoped_co_init_t &operator=(const scoped_co_init_t &) = delete;

    private:
      HRESULT hr_ {E_FAIL};
    };

    /**
     * @brief RAII wrapper for Windows PROPVARIANT cleanup.
     */
    class scoped_prop_variant_t {
    public:
      scoped_prop_variant_t() {
        PropVariantInit(&value);
      }

      ~scoped_prop_variant_t() {
        PropVariantClear(&value);
      }

      scoped_prop_variant_t(const scoped_prop_variant_t &) = delete;
      scoped_prop_variant_t &operator=(const scoped_prop_variant_t &) = delete;

      PROPVARIANT value {};
    };

    std::filesystem::path restore_file_path() {
      return platf::appdata() / "virtual_mic_restore.txt";
    }

    bool file_exists_w(const std::wstring &path) {
      if (path.empty()) {
        return false;
      }
      const DWORD attrs = GetFileAttributesW(path.c_str());
      return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
    }

    bool directory_exists_w(const std::wstring &path) {
      if (path.empty()) {
        return false;
      }
      const DWORD attrs = GetFileAttributesW(path.c_str());
      return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }

    std::wstring expand_env_w(const wchar_t *var) {
      std::array<wchar_t, 32768> buf {};
      const DWORD written = ExpandEnvironmentStringsW(var, buf.data(), static_cast<DWORD>(buf.size()));
      if (written == 0 || written > buf.size()) {
        return {};
      }
      std::wstring out {buf.data()};
      if (out == var) {
        return {};
      }
      return out;
    }

    std::optional<std::wstring> read_reg_string(HKEY root, const wchar_t *subkey, const wchar_t *value_name) {
      HKEY key = nullptr;
      if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &key) != ERROR_SUCCESS || !key) {
        return std::nullopt;
      }
      auto fg = util::fail_guard([key]() {
        RegCloseKey(key);
      });

      DWORD type = 0;
      DWORD size_bytes = 0;
      if (RegQueryValueExW(key, value_name, nullptr, &type, nullptr, &size_bytes) != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || size_bytes < sizeof(wchar_t)) {
        return std::nullopt;
      }

      std::wstring buf(size_bytes / sizeof(wchar_t) + 1, L'\0');
      DWORD actual_bytes = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
      if (RegQueryValueExW(key, value_name, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &actual_bytes) != ERROR_SUCCESS) {
        return std::nullopt;
      }
      buf.resize(std::wcslen(buf.c_str()));
      if (buf.empty()) {
        return std::nullopt;
      }
      return buf;
    }

    struct steam_probe_t {
      bool steam_installed {false};
      bool driver_inf_found {false};
      std::wstring driver_inf_path;
    };

    steam_probe_t probe_steam_installation() {
      steam_probe_t result;

      std::vector<std::wstring> steam_roots;
      auto append_root = [&](std::optional<std::wstring> candidate) {
        if (!candidate || candidate->empty()) {
          return;
        }
        std::wstring normalized = helpers::normalize_windows_path(*candidate);
        if (directory_exists_w(normalized)) {
          result.steam_installed = true;
        }
        steam_roots.push_back(std::move(normalized));
      };

      append_root(read_reg_string(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath"));
      append_root(read_reg_string(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath"));
      append_root(read_reg_string(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath"));

      const std::wstring common_x86 = expand_env_w(L"%CommonProgramFiles(x86)%");
      const std::wstring common = expand_env_w(L"%CommonProgramFiles%");
      if (!common_x86.empty() && directory_exists_w(helpers::normalize_windows_path(common_x86) + L"\\Steam")) {
        result.steam_installed = true;
      }

      const auto candidates = helpers::build_steam_mic_inf_candidates(common_x86, common, steam_roots, STEAM_DRIVER_SUBDIR);
      for (const auto &inf_path : candidates) {
        if (file_exists_w(inf_path)) {
          result.steam_installed = true;
          result.driver_inf_found = true;
          result.driver_inf_path = inf_path;
          break;
        }
      }

      return result;
    }

    com_ptr_t<IMMDeviceEnumerator> create_device_enumerator() {
      com_ptr_t<IMMDeviceEnumerator> enumerator;
      const HRESULT hr = CoCreateInstance(
        kCLSID_MMDeviceEnumerator,
        nullptr,
        CLSCTX_ALL,
        kIID_IMMDeviceEnumerator,
        reinterpret_cast<void **>(&enumerator)
      );
      if (FAILED(hr)) {
        return nullptr;
      }
      return enumerator;
    }

    com_ptr_t<IPolicyConfig> create_policy_config() {
      com_ptr_t<IPolicyConfig> policy;
      const HRESULT hr = CoCreateInstance(
        kCLSID_CPolicyConfigClient,
        nullptr,
        CLSCTX_ALL,
        kIID_IPolicyConfig,
        reinterpret_cast<void **>(&policy)
      );
      if (FAILED(hr)) {
        return nullptr;
      }
      return policy;
    }

    std::wstring read_prop_wstring(IPropertyStore *props, const PROPERTYKEY &key) {
      if (!props) {
        return {};
      }
      scoped_prop_variant_t var;
      if (FAILED(props->GetValue(key, &var.value))) {
        return {};
      }
      if (var.value.vt == VT_LPWSTR && var.value.pwszVal) {
        return std::wstring {var.value.pwszVal};
      }
      return {};
    }

    std::vector<helpers::endpoint_descriptor_t> enumerate_endpoints(IMMDeviceEnumerator *enumerator, EDataFlow flow) {
      std::vector<helpers::endpoint_descriptor_t> result;
      if (!enumerator) {
        return result;
      }
      com_ptr_t<IMMDeviceCollection> collection;
      if (FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection)) || !collection) {
        return result;
      }
      UINT count = 0;
      if (FAILED(collection->GetCount(&count))) {
        return result;
      }
      for (UINT i = 0; i < count; ++i) {
        com_ptr_t<IMMDevice> device;
        if (FAILED(collection->Item(i, &device)) || !device) {
          continue;
        }
        co_wstring_t raw_id;
        if (FAILED(device->GetId(&raw_id)) || !raw_id) {
          continue;
        }
        helpers::endpoint_descriptor_t ep;
        ep.id = raw_id.get();
        ep.active = true;

        com_ptr_t<IPropertyStore> props;
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props)) && props) {
          ep.friendly_name = read_prop_wstring(props.get(), kPKEY_Device_FriendlyName);
          ep.adapter_friendly_name = read_prop_wstring(props.get(), kPKEY_DeviceInterface_FriendlyName);
          ep.device_description = read_prop_wstring(props.get(), kPKEY_Device_DeviceDesc);
        }
        result.push_back(std::move(ep));
      }
      return result;
    }

    std::optional<std::wstring> get_default_capture_id(IMMDeviceEnumerator *enumerator) {
      if (!enumerator) {
        return std::nullopt;
      }
      com_ptr_t<IMMDevice> dev;
      if (FAILED(enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &dev)) || !dev) {
        return std::nullopt;
      }
      co_wstring_t id;
      if (FAILED(dev->GetId(&id)) || !id) {
        return std::nullopt;
      }
      return std::wstring {id.get()};
    }

    bool set_default_capture_id(IPolicyConfig *policy, const std::wstring &device_id) {
      if (!policy || device_id.empty()) {
        return false;
      }
      bool any_ok = false;
      for (int role = 0; role < static_cast<int>(ERole_enum_count); ++role) {
        const HRESULT hr = policy->SetDefaultEndpoint(device_id.c_str(), static_cast<ERole>(role));
        if (SUCCEEDED(hr)) {
          any_ok = true;
        } else {
          BOOST_LOG(warning) << "win_virtual_mic: SetDefaultEndpoint failed for role "sv << role << ": 0x"sv << util::hex(hr).to_string_view();
        }
      }
      return any_ok;
    }

    std::optional<helpers::mix_format_spec_t> parse_mix_format(const WAVEFORMATEX *wfx) {
      if (!wfx || wfx->nChannels == 0 || wfx->nSamplesPerSec == 0) {
        return std::nullopt;
      }
      helpers::mix_format_spec_t spec;
      spec.channels = wfx->nChannels;
      spec.sample_rate_hz = wfx->nSamplesPerSec;

      bool matched = false;
      if (wfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && wfx->wBitsPerSample == 32) {
        spec.sample_format = helpers::mix_sample_format_e::f32;
        matched = true;
      } else if (wfx->wFormatTag == WAVE_FORMAT_PCM) {
        if (wfx->wBitsPerSample == 16) {
          spec.sample_format = helpers::mix_sample_format_e::s16;
          matched = true;
        } else if (wfx->wBitsPerSample == 24) {
          spec.sample_format = helpers::mix_sample_format_e::s24_packed;
          matched = true;
        } else if (wfx->wBitsPerSample == 32) {
          spec.sample_format = helpers::mix_sample_format_e::s32;
          matched = true;
        }
      } else if (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wfx->cbSize >= 22) {
        const auto *ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(wfx);
        if (IsEqualGUID(ext->SubFormat, kSubFormatIeeeFloat) && wfx->wBitsPerSample == 32) {
          spec.sample_format = helpers::mix_sample_format_e::f32;
          matched = true;
        } else if (IsEqualGUID(ext->SubFormat, kSubFormatPcm)) {
          const WORD valid_bits = ext->Samples.wValidBitsPerSample ? ext->Samples.wValidBitsPerSample : wfx->wBitsPerSample;
          if (wfx->wBitsPerSample == 16) {
            spec.sample_format = helpers::mix_sample_format_e::s16;
            matched = true;
          } else if (wfx->wBitsPerSample == 24) {
            spec.sample_format = helpers::mix_sample_format_e::s24_packed;
            matched = true;
          } else if (wfx->wBitsPerSample == 32) {
            spec.sample_format = valid_bits <= 24 ? helpers::mix_sample_format_e::s24_in_32 : helpers::mix_sample_format_e::s32;
            matched = true;
          }
        }
      }
      if (!matched || wfx->nBlockAlign != spec.frame_bytes()) {
        return std::nullopt;
      }
      return spec;
    }

    status_t query_status_with_com() {
      status_t out;
      const auto steam = probe_steam_installation();
      out.steam_installed = steam.steam_installed;
      out.driver_inf_found = steam.driver_inf_found;
      if (!steam.driver_inf_path.empty()) {
        out.driver_inf_path = utf_utils::to_utf8(steam.driver_inf_path);
      }

      auto enumerator = create_device_enumerator();
      if (!enumerator) {
        return out;
      }

      const auto render_ep = helpers::find_steam_mic_endpoint(enumerate_endpoints(enumerator.get(), eRender));
      const auto capture_ep = helpers::find_steam_mic_endpoint(enumerate_endpoints(enumerator.get(), eCapture));
      out.render_endpoint_ready = render_ep.has_value();
      out.capture_endpoint_ready = capture_ep.has_value();
      out.endpoints_ready = out.render_endpoint_ready && out.capture_endpoint_ready;
      return out;
    }

    /**
     * @brief Shared state for WASAPI capture session demand monitoring across COM callbacks.
     */
    struct monitor_state_t {
      struct attached_session_t {
        std::uintptr_t key {0};
        com_ptr_t<IAudioSessionControl> control;
        com_ptr_t<IAudioSessionEvents> events;
      };

      std::mutex mutex;
      bool stopped {false};
      helpers::capture_session_tracker tracker;
      mic_relay::virtual_mic_sink::demand_callback_t demand_callback;
      com_ptr_t<IAudioSessionManager2> session_manager;
      com_ptr_t<IAudioSessionNotification> session_notification;
      std::vector<attached_session_t> attached_sessions;

      [[nodiscard]] bool has_attached_session_locked(std::uintptr_t key) const {
        return std::any_of(attached_sessions.begin(), attached_sessions.end(), [key](const attached_session_t &entry) {
          return entry.key == key;
        });
      }

      std::optional<attached_session_t> extract_attached_session_locked(std::uintptr_t key) {
        for (auto it = attached_sessions.begin(); it != attached_sessions.end(); ++it) {
          if (it->key == key) {
            auto extracted = std::move(*it);
            attached_sessions.erase(it);
            return extracted;
          }
        }
        return std::nullopt;
      }
    };

    /**
     * @brief COM IAudioSessionEvents observer forwarding capture session state edges to `monitor_state_t`.
     */
    class session_events_t final: public IAudioSessionEvents {
    public:
      session_events_t(std::weak_ptr<monitor_state_t> state, std::uintptr_t key):
          state_(std::move(state)),
          key_(key) {
      }

      ULONG STDMETHODCALLTYPE AddRef() override {
        return ref_count_.fetch_add(1, std::memory_order_relaxed) + 1;
      }

      ULONG STDMETHODCALLTYPE Release() override {
        const ULONG next = ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (next == 0) {
          delete this;
        }
        return next;
      }

      HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {  // NOSONAR(cpp:S5008): COM ABI requires void**.
        if (!ppv) {
          return E_POINTER;
        }
        if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, kIID_IAudioSessionEvents)) {
          AddRef();
          *ppv = static_cast<IAudioSessionEvents *>(this);
          return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
      }

      HRESULT STDMETHODCALLTYPE OnDisplayNameChanged(LPCWSTR, LPCGUID) override {
        return S_OK;
      }

      HRESULT STDMETHODCALLTYPE OnIconPathChanged(LPCWSTR, LPCGUID) override {
        return S_OK;
      }

      HRESULT STDMETHODCALLTYPE OnSimpleVolumeChanged(float, BOOL, LPCGUID) override {
        return S_OK;
      }

      HRESULT STDMETHODCALLTYPE OnChannelVolumeChanged(DWORD, float[], DWORD, LPCGUID) override {
        return S_OK;
      }

      HRESULT STDMETHODCALLTYPE OnGroupingParamChanged(LPCGUID, LPCGUID) override {
        return S_OK;
      }

      HRESULT STDMETHODCALLTYPE OnStateChanged(AudioSessionState new_state) override {
        const auto st = state_.lock();
        if (!st) {
          return S_OK;
        }
        std::optional<bool> edge;
        mic_relay::virtual_mic_sink::demand_callback_t cb;
        std::optional<monitor_state_t::attached_session_t> retired;
        {
          std::lock_guard lock {st->mutex};
          if (st->stopped) {
            return S_OK;
          }
          if (new_state == AudioSessionStateExpired) {
            edge = st->tracker.remove_session(key_);
            retired = st->extract_attached_session_locked(key_);
          } else {
            edge = st->tracker.set_session_active(key_, new_state == AudioSessionStateActive);
          }
          if (edge.has_value()) {
            cb = st->demand_callback;
          }
        }
        if (retired && retired->control && retired->events) {
          retired->control->UnregisterAudioSessionNotification(retired->events.get());
        }
        if (edge.has_value() && cb) {
          cb(*edge);
        }
        return S_OK;
      }

      HRESULT STDMETHODCALLTYPE OnSessionDisconnected(AudioSessionDisconnectReason) override {
        const auto st = state_.lock();
        if (!st) {
          return S_OK;
        }
        std::optional<bool> edge;
        mic_relay::virtual_mic_sink::demand_callback_t cb;
        std::optional<monitor_state_t::attached_session_t> retired;
        {
          std::lock_guard lock {st->mutex};
          if (st->stopped) {
            return S_OK;
          }
          edge = st->tracker.remove_session(key_);
          retired = st->extract_attached_session_locked(key_);
          if (edge.has_value()) {
            cb = st->demand_callback;
          }
        }
        if (retired && retired->control && retired->events) {
          retired->control->UnregisterAudioSessionNotification(retired->events.get());
        }
        if (edge.has_value() && cb) {
          cb(*edge);
        }
        return S_OK;
      }

    private:
      std::atomic<ULONG> ref_count_ {1};
      std::weak_ptr<monitor_state_t> state_;
      std::uintptr_t key_ {0};
    };

    void attach_capture_session(const std::shared_ptr<monitor_state_t> &st, IAudioSessionControl *session_ctrl) {
      if (!st || !session_ctrl) {
        return;
      }

      com_ptr_t<IUnknown> identity;
      if (FAILED(session_ctrl->QueryInterface(IID_IUnknown, reinterpret_cast<void **>(&identity))) || !identity) {
        return;
      }
      const auto key = reinterpret_cast<std::uintptr_t>(identity.get());

      DWORD pid = 0;
      com_ptr_t<IAudioSessionControl2> session_ctrl2;
      if (SUCCEEDED(session_ctrl->QueryInterface(kIID_IAudioSessionControl2, reinterpret_cast<void **>(&session_ctrl2))) && session_ctrl2) {
        if (session_ctrl2->IsSystemSoundsSession() == S_OK) {
          return;
        }
        session_ctrl2->GetProcessId(&pid);
      }

      if (pid != 0 && pid == GetCurrentProcessId()) {
        return;
      }

      com_ptr_t<IAudioSessionEvents> events {new session_events_t(st, key)};
      {
        std::lock_guard lock {st->mutex};
        if (st->stopped || st->has_attached_session_locked(key)) {
          return;
        }
        st->attached_sessions.push_back({key, retain_com_ptr(session_ctrl), clone_com_ptr(events)});
        st->tracker.upsert_session(key, pid, false);
      }

      if (FAILED(session_ctrl->RegisterAudioSessionNotification(events.get()))) {
        std::optional<bool> edge;
        mic_relay::virtual_mic_sink::demand_callback_t cb;
        {
          std::lock_guard lock {st->mutex};
          st->extract_attached_session_locked(key);
          edge = st->tracker.remove_session(key);
          if (edge.has_value()) {
            cb = st->demand_callback;
          }
        }
        if (edge.has_value() && cb) {
          cb(*edge);
        }
        return;
      }

      AudioSessionState current_state = AudioSessionStateInactive;
      if (FAILED(session_ctrl->GetState(&current_state))) {
        return;
      }

      std::optional<bool> edge;
      mic_relay::virtual_mic_sink::demand_callback_t cb;
      {
        std::lock_guard lock {st->mutex};
        if (st->stopped) {
          return;
        }
        edge = st->tracker.set_initial_state_if_no_event(key, current_state == AudioSessionStateActive);
        if (edge.has_value()) {
          cb = st->demand_callback;
        }
      }

      if (edge.has_value() && cb) {
        cb(*edge);
      }
    }

    /**
     * @brief COM IAudioSessionNotification observer attaching events to newly created capture sessions.
     */
    class session_notification_t final: public IAudioSessionNotification {
    public:
      explicit session_notification_t(std::weak_ptr<monitor_state_t> state):
          state_(std::move(state)) {
      }

      ULONG STDMETHODCALLTYPE AddRef() override {
        return ref_count_.fetch_add(1, std::memory_order_relaxed) + 1;
      }

      ULONG STDMETHODCALLTYPE Release() override {
        const ULONG next = ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (next == 0) {
          delete this;
        }
        return next;
      }

      HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {  // NOSONAR(cpp:S5008): COM ABI requires void**.
        if (!ppv) {
          return E_POINTER;
        }
        if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, kIID_IAudioSessionNotification)) {
          AddRef();
          *ppv = static_cast<IAudioSessionNotification *>(this);
          return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
      }

      HRESULT STDMETHODCALLTYPE OnSessionCreated(IAudioSessionControl *new_session) override {
        const auto st = state_.lock();
        if (!st || !new_session) {
          return S_OK;
        }
        attach_capture_session(st, new_session);
        return S_OK;
      }

    private:
      std::atomic<ULONG> ref_count_ {1};
      std::weak_ptr<monitor_state_t> state_;
    };

    bool is_device_or_service_error(HRESULT hr) {
      return hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING;
    }

    /**
     * @brief Windows Steam virtual microphone sink implementing WASAPI render + capture session monitor.
     */
    class windows_virtual_mic_sink final: public mic_relay::virtual_mic_sink {
    public:
      windows_virtual_mic_sink() {
        render_thread_ = std::thread(&windows_virtual_mic_sink::render_thread_loop, this);
      }

      ~windows_virtual_mic_sink() override {
        stop_capture_monitor();
        {
          std::lock_guard lock {render_mutex_};
          render_exit_ = true;
          render_active_ = false;
          pcm_queue_.clear();
        }
        render_cv_.notify_all();
        if (render_thread_.joinable()) {
          render_thread_.join();
        }
      }

      [[nodiscard]] bool is_driver_ready() const override {
        return status().endpoints_ready;
      }

      [[nodiscard]] bool supports_auto_trigger() const override {
        return status().endpoints_ready;
      }

      bool on_stream_started() override {
        scoped_co_init_t co_init;
        recover_default_input_device();

        auto enumerator = create_device_enumerator();
        if (!enumerator) {
          return false;
        }

        const auto render_ep = helpers::find_steam_mic_endpoint(enumerate_endpoints(enumerator.get(), eRender));
        const auto capture_ep = helpers::find_steam_mic_endpoint(enumerate_endpoints(enumerator.get(), eCapture));
        if (!render_ep || !capture_ep) {
          BOOST_LOG(info) << "win_virtual_mic: Steam Streaming Microphone endpoints are not active"sv;
          return false;
        }

        // Save current default capture device and switch to Microphone (Steam Streaming Microphone).
        const auto current_default = get_default_capture_id(enumerator.get());
        if (current_default && !helpers::iequals_ascii_w(*current_default, capture_ep->id)) {
          const auto saved_utf8 = utf_utils::to_utf8(*current_default);
          if (helpers::write_restore_id_file(restore_file_path(), saved_utf8)) {
            auto policy = create_policy_config();
            if (policy && set_default_capture_id(policy.get(), capture_ep->id)) {
              BOOST_LOG(info) << "win_virtual_mic: switched default capture device to Steam Streaming Microphone"sv;
            } else {
              BOOST_LOG(warning) << "win_virtual_mic: failed to switch default capture device to Steam Streaming Microphone"sv;
              helpers::remove_restore_id_file(restore_file_path());
            }
          }
        }

        {
          std::lock_guard lock {render_mutex_};
          render_device_id_ = render_ep->id;
          render_active_ = true;
          pcm_queue_.clear();
          render_reset_requested_ = true;
        }
        render_cv_.notify_all();

        start_capture_monitor(enumerator.get(), capture_ep->id);
        return true;
      }

      void on_stream_stopped() override {
        stop_capture_monitor();
        {
          std::lock_guard lock {render_mutex_};
          render_active_ = false;
          render_device_id_.clear();
          pcm_queue_.clear();
          render_reset_requested_ = true;
        }
        render_cv_.notify_all();

        recover_default_input_device();
      }

      void push_pcm(const float *samples, std::size_t sample_count) override {
        if (!samples || sample_count == 0) {
          return;
        }
        {
          std::lock_guard lock {render_mutex_};
          if (!render_active_ || render_device_id_.empty()) {
            return;
          }
          pcm_queue_.push(samples, sample_count);
        }
        render_cv_.notify_one();
      }

      void reset() override {
        {
          std::lock_guard lock {render_mutex_};
          pcm_queue_.clear();
          render_reset_requested_ = true;
        }
        render_cv_.notify_one();
      }

      void set_demand_callback(demand_callback_t callback) override {
        demand_callback_t cb_copy;
        {
          std::lock_guard cb_lock {callback_mutex_};
          demand_callback_ = std::move(callback);
          cb_copy = demand_callback_;
        }
        std::shared_ptr<monitor_state_t> active_monitor;
        {
          std::lock_guard ptr_lock {monitor_ptr_mutex_};
          active_monitor = monitor_state_;
        }
        if (active_monitor) {
          std::lock_guard st_lock {active_monitor->mutex};
          active_monitor->demand_callback = std::move(cb_copy);
        }
      }

    private:
      void start_capture_monitor(IMMDeviceEnumerator *enumerator, const std::wstring &capture_device_id) {
        stop_capture_monitor();
        if (!enumerator || capture_device_id.empty()) {
          return;
        }

        com_ptr_t<IMMDevice> capture_dev;
        if (FAILED(enumerator->GetDevice(capture_device_id.c_str(), &capture_dev)) || !capture_dev) {
          return;
        }

        com_ptr_t<IAudioSessionManager2> manager;
        if (FAILED(capture_dev->Activate(kIID_IAudioSessionManager2, CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&manager))) || !manager) {
          BOOST_LOG(warning) << "win_virtual_mic: failed to activate IAudioSessionManager2 on Steam capture endpoint"sv;
          return;
        }

        auto next_state = std::make_shared<monitor_state_t>();
        next_state->tracker.set_self_pid(GetCurrentProcessId());
        {
          std::lock_guard cb_lock {callback_mutex_};
          next_state->demand_callback = demand_callback_;
        }
        auto notif = com_ptr_t<IAudioSessionNotification> {new session_notification_t(next_state)};
        {
          std::lock_guard st_lock {next_state->mutex};
          next_state->session_manager = clone_com_ptr(manager);
          next_state->session_notification = clone_com_ptr(notif);
        }
        {
          std::lock_guard ptr_lock {monitor_ptr_mutex_};
          monitor_state_ = next_state;
        }

        // Register notification BEFORE enumerating so sessions created concurrently are never missed.
        const HRESULT reg_hr = manager->RegisterSessionNotification(notif.get());
        if (FAILED(reg_hr)) {
          BOOST_LOG(warning) << "win_virtual_mic: RegisterSessionNotification failed: 0x"sv << util::hex(reg_hr).to_string_view();
        }

        com_ptr_t<IAudioSessionEnumerator> session_enum;
        if (SUCCEEDED(manager->GetSessionEnumerator(&session_enum)) && session_enum) {
          int count = 0;
          if (SUCCEEDED(session_enum->GetCount(&count))) {
            for (int i = 0; i < count; ++i) {
              com_ptr_t<IAudioSessionControl> ctrl;
              if (SUCCEEDED(session_enum->GetSession(i, &ctrl)) && ctrl) {
                attach_capture_session(next_state, ctrl.get());
              }
            }
          }
        }
      }

      void stop_capture_monitor() {
        scoped_co_init_t co_init;
        std::shared_ptr<monitor_state_t> st;
        {
          std::lock_guard ptr_lock {monitor_ptr_mutex_};
          st = std::exchange(monitor_state_, nullptr);
        }
        if (!st) {
          return;
        }

        com_ptr_t<IAudioSessionManager2> manager;
        com_ptr_t<IAudioSessionNotification> notif;
        std::vector<monitor_state_t::attached_session_t> attached;
        {
          std::lock_guard lock {st->mutex};
          st->stopped = true;
          st->tracker.reset();
          manager = std::move(st->session_manager);
          notif = std::move(st->session_notification);
          attached = std::move(st->attached_sessions);
        }
        for (auto &entry : attached) {
          if (entry.control && entry.events) {
            entry.control->UnregisterAudioSessionNotification(entry.events.get());
          }
        }
        if (manager && notif) {
          manager->UnregisterSessionNotification(notif.get());
        }
      }

      void render_thread_loop() {
        scoped_co_init_t co_init;

        com_ptr_t<IMMDeviceEnumerator> enumerator = create_device_enumerator();
        com_ptr_t<IAudioClient> audio_client;
        com_ptr_t<IAudioRenderClient> render_client;
        std::wstring open_device_id;
        UINT32 buffer_frames = 0;
        helpers::mix_format_spec_t mix_spec {};
        bool client_started = false;
        std::vector<float> mono_scratch;
        std::vector<std::uint8_t> encoded_scratch;
        std::vector<std::uint8_t> residual_bytes;
        std::size_t residual_offset = 0;
        auto last_audio_time = std::chrono::steady_clock::now();

        auto teardown_client = [&]() {
          if (audio_client && client_started) {
            audio_client->Stop();
          }
          client_started = false;
          render_client.reset();
          audio_client.reset();
          open_device_id.clear();
          buffer_frames = 0;
          residual_bytes.clear();
          residual_offset = 0;
        };

        auto refresh_render_endpoint_id = [&](std::wstring &target_id, bool recreate_enumerator) {
          if (recreate_enumerator || !enumerator) {
            enumerator = create_device_enumerator();
          }
          if (!enumerator) {
            return;
          }
          const auto ep = helpers::find_steam_mic_endpoint(enumerate_endpoints(enumerator.get(), eRender));
          if (ep) {
            target_id = ep->id;
            std::lock_guard lock {render_mutex_};
            if (render_active_) {
              render_device_id_ = ep->id;
            }
          }
        };

        auto ensure_client = [&](std::wstring &target_id) -> bool {
          if (audio_client && render_client && open_device_id == target_id) {
            return true;
          }
          teardown_client();
          if (!enumerator) {
            enumerator = create_device_enumerator();
          }
          if (!enumerator || target_id.empty()) {
            return false;
          }
          com_ptr_t<IMMDevice> dev;
          if (FAILED(enumerator->GetDevice(target_id.c_str(), &dev)) || !dev) {
            refresh_render_endpoint_id(target_id, false);
            if (!enumerator || target_id.empty() || FAILED(enumerator->GetDevice(target_id.c_str(), &dev)) || !dev) {
              return false;
            }
          }
          com_ptr_t<IAudioClient> client;
          if (FAILED(dev->Activate(kIID_IAudioClient, CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&client))) || !client) {
            return false;
          }

          constexpr REFERENCE_TIME buffer_duration_100ns = 60 * 10000;  // 60 ms shared buffer
          WAVEFORMATEX canonical_wfx {};
          canonical_wfx.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
          canonical_wfx.nChannels = helpers::CANONICAL_CHANNELS;
          canonical_wfx.nSamplesPerSec = helpers::CANONICAL_SAMPLE_RATE_HZ;
          canonical_wfx.wBitsPerSample = 32;
          canonical_wfx.nBlockAlign = canonical_wfx.nChannels * (canonical_wfx.wBitsPerSample / 8);
          canonical_wfx.nAvgBytesPerSec = canonical_wfx.nSamplesPerSec * canonical_wfx.nBlockAlign;
          canonical_wfx.cbSize = 0;

          helpers::mix_format_spec_t chosen_spec {
            helpers::mix_sample_format_e::f32,
            helpers::CANONICAL_CHANNELS,
            helpers::CANONICAL_SAMPLE_RATE_HZ,
          };

          HRESULT init_hr = client->Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
            buffer_duration_100ns,
            0,
            &canonical_wfx,
            nullptr
          );
          if (FAILED(init_hr)) {
            // Re-activate cleanly before falling back to native mix format.
            client.reset();
            if (FAILED(dev->Activate(kIID_IAudioClient, CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&client))) || !client) {
              return false;
            }
            co_wave_format_t mix_fmt;
            if (FAILED(client->GetMixFormat(&mix_fmt)) || !mix_fmt) {
              return false;
            }
            const auto parsed_spec = parse_mix_format(mix_fmt.get());
            if (!parsed_spec) {
              BOOST_LOG(warning) << "win_virtual_mic: unsupported WASAPI mix format on Steam render endpoint"sv;
              return false;
            }
            chosen_spec = *parsed_spec;
            init_hr = client->Initialize(
              AUDCLNT_SHAREMODE_SHARED,
              0,
              buffer_duration_100ns,
              0,
              mix_fmt.get(),
              nullptr
            );
          }

          if (FAILED(init_hr)) {
            BOOST_LOG(warning) << "win_virtual_mic: IAudioClient::Initialize failed: 0x"sv << util::hex(init_hr).to_string_view();
            return false;
          }
          UINT32 frames = 0;
          if (FAILED(client->GetBufferSize(&frames)) || frames == 0) {
            return false;
          }
          com_ptr_t<IAudioRenderClient> rc;
          if (FAILED(client->GetService(kIID_IAudioRenderClient, reinterpret_cast<void **>(&rc))) || !rc) {
            return false;
          }
          if (FAILED(client->Start())) {
            return false;
          }
          audio_client = std::move(client);
          render_client = std::move(rc);
          open_device_id = target_id;
          buffer_frames = frames;
          mix_spec = chosen_spec;
          client_started = true;
          last_audio_time = std::chrono::steady_clock::now();
          return true;
        };

        while (true) {
          std::wstring target_device_id;
          bool has_samples = false;
          bool reset_requested = false;
          {
            std::unique_lock lock {render_mutex_};
            if (!client_started) {
              render_cv_.wait(lock, [&]() {
                return render_exit_ || (render_active_ && !render_device_id_.empty() && pcm_queue_.size() > 0);
              });
            }
            if (render_exit_) {
              break;
            }
            reset_requested = std::exchange(render_reset_requested_, false);
            if (!render_active_ || render_device_id_.empty()) {
              lock.unlock();
              teardown_client();
              continue;
            }
            target_device_id = render_device_id_;
            has_samples = pcm_queue_.size() > 0 || residual_offset < residual_bytes.size();
          }

          if (reset_requested) {
            teardown_client();
          }

          if (!has_samples && !client_started) {
            continue;
          }

          if (!ensure_client(target_device_id)) {
            std::unique_lock lock {render_mutex_};
            render_cv_.wait_for(lock, std::chrono::milliseconds {50}, [&]() {
              return render_exit_;
            });
            continue;
          }

          UINT32 padding = 0;
          const HRESULT pad_hr = audio_client->GetCurrentPadding(&padding);
          if (FAILED(pad_hr)) {
            const bool need_recreate_enum = (pad_hr == AUDCLNT_E_SERVICE_NOT_RUNNING);
            teardown_client();
            if (is_device_or_service_error(pad_hr)) {
              refresh_render_endpoint_id(target_device_id, need_recreate_enum);
            }
            continue;
          }

          bool queue_was_drained = false;
          const UINT32 available_out = padding < buffer_frames ? buffer_frames - padding : 0;
          const std::size_t frame_stride = mix_spec.frame_bytes();

          if (available_out > 0 && frame_stride > 0) {
            // Submit any residual converted frames first before popping more mono samples.
            UINT32 frames_written_this_tick = 0;
            if (residual_offset < residual_bytes.size()) {
              const std::size_t residual_frames = (residual_bytes.size() - residual_offset) / frame_stride;
              const UINT32 submit_frames = static_cast<UINT32>(std::min<std::size_t>(available_out, residual_frames));
              if (submit_frames > 0) {
                BYTE *buffer_ptr = nullptr;
                const HRESULT get_hr = render_client->GetBuffer(submit_frames, &buffer_ptr);
                if (FAILED(get_hr) || !buffer_ptr) {
                  const bool need_recreate_enum = (get_hr == AUDCLNT_E_SERVICE_NOT_RUNNING);
                  teardown_client();
                  if (is_device_or_service_error(get_hr)) {
                    refresh_render_endpoint_id(target_device_id, need_recreate_enum);
                  }
                  continue;
                }
                const std::size_t copy_bytes = static_cast<std::size_t>(submit_frames) * frame_stride;
                std::memcpy(buffer_ptr, residual_bytes.data() + residual_offset, copy_bytes);
                const HRESULT rel_hr = render_client->ReleaseBuffer(submit_frames, 0);
                if (FAILED(rel_hr)) {
                  const bool need_recreate_enum = (rel_hr == AUDCLNT_E_SERVICE_NOT_RUNNING);
                  teardown_client();
                  if (is_device_or_service_error(rel_hr)) {
                    refresh_render_endpoint_id(target_device_id, need_recreate_enum);
                  }
                  continue;
                }
                residual_offset += copy_bytes;
                if (residual_offset >= residual_bytes.size()) {
                  residual_bytes.clear();
                  residual_offset = 0;
                }
                frames_written_this_tick += submit_frames;
                last_audio_time = std::chrono::steady_clock::now();
              }
            }

            const UINT32 remaining_out = available_out - frames_written_this_tick;
            if (remaining_out > 0 && residual_offset >= residual_bytes.size()) {
              const double rate_ratio = static_cast<double>(helpers::CANONICAL_SAMPLE_RATE_HZ) /
                                        static_cast<double>(mix_spec.sample_rate_hz);
              const auto needed_in = mix_spec.sample_rate_hz == helpers::CANONICAL_SAMPLE_RATE_HZ ? static_cast<std::size_t>(remaining_out) : std::max<std::size_t>(1, static_cast<std::size_t>(std::floor(static_cast<double>(remaining_out) * rate_ratio)));

              std::size_t popped = 0;
              {
                std::lock_guard lock {render_mutex_};
                mono_scratch.resize(needed_in);
                popped = pcm_queue_.pop(mono_scratch.data(), needed_in);
                queue_was_drained = (pcm_queue_.size() == 0);
              }

              if (popped > 0) {
                last_audio_time = std::chrono::steady_clock::now();
                const std::size_t written_frames = helpers::convert_mono_f32_to_mix(
                  mono_scratch.data(),
                  popped,
                  mix_spec,
                  encoded_scratch
                );
                const UINT32 submit_frames = static_cast<UINT32>(std::min<std::size_t>(remaining_out, written_frames));
                if (submit_frames > 0) {
                  BYTE *buffer_ptr = nullptr;
                  const HRESULT get_hr = render_client->GetBuffer(submit_frames, &buffer_ptr);
                  if (FAILED(get_hr) || !buffer_ptr) {
                    const bool need_recreate_enum = (get_hr == AUDCLNT_E_SERVICE_NOT_RUNNING);
                    teardown_client();
                    if (is_device_or_service_error(get_hr)) {
                      refresh_render_endpoint_id(target_device_id, need_recreate_enum);
                    }
                    continue;
                  }
                  const std::size_t submit_bytes = static_cast<std::size_t>(submit_frames) * frame_stride;
                  std::memcpy(buffer_ptr, encoded_scratch.data(), submit_bytes);
                  const HRESULT rel_hr = render_client->ReleaseBuffer(submit_frames, 0);
                  if (FAILED(rel_hr)) {
                    const bool need_recreate_enum = (rel_hr == AUDCLNT_E_SERVICE_NOT_RUNNING);
                    teardown_client();
                    if (is_device_or_service_error(rel_hr)) {
                      refresh_render_endpoint_id(target_device_id, need_recreate_enum);
                    }
                    continue;
                  }
                  if (written_frames > submit_frames) {
                    residual_bytes.assign(encoded_scratch.begin() + static_cast<std::ptrdiff_t>(submit_bytes), encoded_scratch.end());
                    residual_offset = 0;
                    queue_was_drained = false;
                  }
                }
              } else if (frames_written_this_tick == 0) {
                const auto idle_elapsed = std::chrono::steady_clock::now() - last_audio_time;
                if (idle_elapsed >= RENDER_IDLE_STOP_DELAY) {
                  teardown_client();
                  continue;
                }
                // Only inject underrun silence when queued WASAPI audio drops below one 10 ms cushion.
                const UINT32 min_cushion_frames = std::max<UINT32>(1, mix_spec.sample_rate_hz / 100);
                if (padding < min_cushion_frames) {
                  const UINT32 silence_frames = std::min<UINT32>(remaining_out, min_cushion_frames - padding);
                  if (silence_frames > 0) {
                    BYTE *buffer_ptr = nullptr;
                    const HRESULT get_hr = render_client->GetBuffer(silence_frames, &buffer_ptr);
                    if (FAILED(get_hr) || !buffer_ptr) {
                      const bool need_recreate_enum = (get_hr == AUDCLNT_E_SERVICE_NOT_RUNNING);
                      teardown_client();
                      if (is_device_or_service_error(get_hr)) {
                        refresh_render_endpoint_id(target_device_id, need_recreate_enum);
                      }
                      continue;
                    }
                    const HRESULT rel_hr = render_client->ReleaseBuffer(silence_frames, AUDCLNT_BUFFERFLAGS_SILENT);
                    if (FAILED(rel_hr)) {
                      const bool need_recreate_enum = (rel_hr == AUDCLNT_E_SERVICE_NOT_RUNNING);
                      teardown_client();
                      if (is_device_or_service_error(rel_hr)) {
                        refresh_render_endpoint_id(target_device_id, need_recreate_enum);
                      }
                      continue;
                    }
                  }
                }
              }
            }
          }

          std::unique_lock lock {render_mutex_};
          render_cv_.wait_for(lock, RENDER_TICK_PERIOD, [&]() {
            return render_exit_ || render_reset_requested_ || !render_active_ || (queue_was_drained && pcm_queue_.size() > 0);
          });
        }

        teardown_client();
      }

      std::mutex callback_mutex_;
      demand_callback_t demand_callback_;
      std::mutex monitor_ptr_mutex_;
      std::shared_ptr<monitor_state_t> monitor_state_;

      std::mutex render_mutex_;
      std::condition_variable render_cv_;
      bool render_exit_ {false};
      bool render_active_ {false};
      bool render_reset_requested_ {false};
      std::wstring render_device_id_;
      helpers::bounded_pcm_queue pcm_queue_;
      std::thread render_thread_;
    };

  }  // namespace

  status_t status() {
    scoped_co_init_t co_init;
    return query_status_with_com();
  }

  install_result_t install_driver() {
    static std::mutex install_mutex;
    std::lock_guard install_lock {install_mutex};

    scoped_co_init_t co_init;
    install_result_t result;
    result.status = query_status_with_com();

    if (!result.status.steam_installed || !result.status.driver_inf_found || result.status.driver_inf_path.empty()) {
      result.win32_error = ERROR_FILE_NOT_FOUND;
      result.error = "Windows host microphone forwarding currently requires Steam to be installed.";
      return result;
    }

    if (result.status.endpoints_ready) {
      result.ok = true;
      return result;
    }

    auto *newdev = LoadLibraryExW(L"newdev.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!newdev) {
      result.win32_error = GetLastError();
      result.error = "Failed to load Windows driver installation library (newdev.dll).";
      return result;
    }
    auto fg = util::fail_guard([newdev]() {
      FreeLibrary(newdev);
    });

    using di_install_fn_t = decltype(&DiInstallDriverW);
    const auto fn_di_install_driver = reinterpret_cast<di_install_fn_t>(
      reinterpret_cast<void *>(GetProcAddress(newdev, "DiInstallDriverW"))
    );
    if (!fn_di_install_driver) {
      result.win32_error = ERROR_PROC_NOT_FOUND;
      result.error = "DiInstallDriverW entry point was not found in newdev.dll.";
      return result;
    }

    auto enumerator = create_device_enumerator();
    const auto prev_default_capture = enumerator ? get_default_capture_id(enumerator.get()) : std::nullopt;
    const std::wstring inf_path_w = utf_utils::from_utf8(result.status.driver_inf_path);

    if (!fn_di_install_driver(nullptr, inf_path_w.c_str(), 0, nullptr)) {
      const DWORD err = GetLastError();
      result.win32_error = err;
      result.requires_elevation = (err == ERROR_ACCESS_DENIED || err == WIN32_ERR_ELEVATION_REQUIRED);
      if (result.requires_elevation) {
        result.error = "Administrator privileges are required to install Steam Streaming Microphone.";
      } else {
        result.error = "Failed to install Steam Streaming Microphone driver (Win32 error " + std::to_string(err) + ").";
      }
      result.status = query_status_with_com();
      return result;
    }

    BOOST_LOG(info) << "win_virtual_mic: DiInstallDriverW succeeded for "sv << result.status.driver_inf_path;

    // Wait briefly for Windows audio endpoint enumeration to settle.
    for (int attempt = 0; attempt < 20; ++attempt) {
      result.status = query_status_with_com();
      if (result.status.endpoints_ready) {
        break;
      }
      Sleep(250);
    }

    // Preserve the user's previous default capture device in case driver install changed it.
    if (prev_default_capture && enumerator) {
      auto policy = create_policy_config();
      if (policy) {
        set_default_capture_id(policy.get(), *prev_default_capture);
      }
    }

    result.ok = result.status.endpoints_ready;
    if (!result.ok) {
      result.error = "Steam Streaming Microphone driver installed, but Windows audio endpoints are not active yet.";
    }
    return result;
  }

  std::shared_ptr<mic_relay::virtual_mic_sink> make_sink() {
    return std::make_shared<windows_virtual_mic_sink>();
  }

  void recover_default_input_device() {
    const auto saved_id = helpers::read_restore_id_file(restore_file_path());
    if (!saved_id) {
      return;
    }

    scoped_co_init_t co_init;
    auto enumerator = create_device_enumerator();
    if (!enumerator) {
      return;
    }

    const auto current_default = get_default_capture_id(enumerator.get());
    const auto steam_capture = helpers::find_steam_mic_endpoint(enumerate_endpoints(enumerator.get(), eCapture));
    const std::string current_utf8 = current_default ? utf_utils::to_utf8(*current_default) : std::string {};
    const std::string steam_utf8 = steam_capture ? utf_utils::to_utf8(steam_capture->id) : std::string {};

    const auto decision = helpers::evaluate_capture_restore(*saved_id, current_utf8, steam_utf8);
    if (decision.should_restore) {
      auto policy = create_policy_config();
      if (policy && set_default_capture_id(policy.get(), utf_utils::from_utf8(decision.target_device_id))) {
        BOOST_LOG(info) << "win_virtual_mic: restored default capture device"sv;
      } else {
        BOOST_LOG(warning) << "win_virtual_mic: could not restore saved default capture device"sv;
      }
    }

    helpers::remove_restore_id_file(restore_file_path());
  }

}  // namespace platf::windows::virtual_mic
