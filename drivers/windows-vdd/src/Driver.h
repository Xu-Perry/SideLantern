/**
 * @file drivers/windows-vdd/src/Driver.h
 * @brief Class and callback declarations for the SideLanternVDD UMDF/IddCx driver.
 */
#pragma once

#define NOMINMAX

// standard includes
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <queue>

// platform includes
#include <windows.h>
#include <avrt.h>
#include <bugcodes.h>
#include <d3d11_2.h>
#include <dxgi1_5.h>
#include <wudfwdm.h>
#include <wdf.h>
#include <iddcx.h>
#include <wrl.h>

// local includes
#include "Trace.h"

namespace Microsoft {
  namespace WRL {
    namespace Wrappers {
      /** @brief RAII wrapper for Win32 thread handles. */
      typedef HandleT<HandleTraits::HANDLENullTraits> Thread;
    }  // namespace Wrappers
  }  // namespace WRL
}  // namespace Microsoft

namespace SideLantern {
  namespace IndirectDisp {
    /** @brief Display mode tuple used for default and preferred virtual monitor modes. */
    struct VirtualMonitorMode {
      DWORD Width {0};  ///< Horizontal resolution in pixels.
      DWORD Height {0};  ///< Vertical resolution in pixels.
      DWORD VSync {0};  ///< Refresh rate in millihertz (e.g., 60000 for 60Hz).
    };

    /** @brief Lifecycle state for a tracked virtual monitor slot. */
    enum class MonitorEntryState {
      PendingArrival,  ///< Slot reserved and EDID registered; IddCxMonitorCreate/Arrival executing unlocked.
      Active,  ///< Monitor arrived; monitorHandle, adapterLuid, and targetId are valid.
      Departing,  ///< IddCxMonitorDeparture executing unlocked.
    };

    /** @brief Shared, mutex-guarded tracking record preventing deadlocks and UAF across PnP/watchdog/IOCTLs. */
    struct MonitorEntry {
      UINT connectorId {0};  ///< Assigned virtual connector slot index.
      GUID monitorGuid {};  ///< Deterministic container GUID identifying this monitor.
      uint8_t *pEdidData {nullptr};  ///< Non-owning EDID pointer used during ParseMonitorDescription callbacks.
      VirtualMonitorMode preferredMode {};  ///< Client-requested preferred mode in mHz.
      MonitorEntryState state {MonitorEntryState::PendingArrival};  ///< Current slot state machine phase.
      IDDCX_MONITOR monitorHandle {nullptr};  ///< Arrived IddCx monitor handle (valid when Active/Departing).
      LUID adapterLuid {};  ///< OS adapter LUID reported by IddCxMonitorArrival.
      UINT targetId {0};  ///< OS CCD target ID reported by IddCxMonitorArrival.
      bool slotReturned {false};  ///< True once connectorId has been returned to the free pool.
    };

    /** @brief Manages creation and lifetime of a Direct3D 11 render device on a specific adapter LUID. */
    struct Direct3DDevice {
      explicit Direct3DDevice(LUID adapter_luid);
      Direct3DDevice();
      HRESULT Init();

      LUID AdapterLuid {};  ///< Target DXGI adapter LUID.
      Microsoft::WRL::ComPtr<IDXGIFactory5> DxgiFactory;  ///< DXGI factory used for adapter lookup.
      Microsoft::WRL::ComPtr<IDXGIAdapter1> Adapter;  ///< Matched DXGI render adapter.
      Microsoft::WRL::ComPtr<ID3D11Device> Device;  ///< D3D11 render device with BGRA support.
      Microsoft::WRL::ComPtr<ID3D11DeviceContext> DeviceContext;  ///< Immediate D3D11 device context.
    };

    /** @brief Consumes indirect display swap-chain buffers on a dedicated MMCSS thread. */
    class SwapChainProcessor {
    public:
      SwapChainProcessor(IDDCX_SWAPCHAIN swap_chain, std::shared_ptr<Direct3DDevice> device, HANDLE new_frame_event);
      ~SwapChainProcessor();

      SwapChainProcessor(const SwapChainProcessor &) = delete;
      SwapChainProcessor &operator=(const SwapChainProcessor &) = delete;

      /** @brief Return whether the worker thread was successfully created. */
      [[nodiscard]] bool IsStarted() const noexcept;
      /** @brief Release ownership of m_hSwapChain without calling WdfObjectDelete (for ABANDON_SWAPCHAIN paths). */
      void DetachSwapChainWithoutDelete() noexcept;

    private:
      static DWORD CALLBACK RunThread(LPVOID argument);
      void Run();
      void RunCore();
      [[nodiscard]] bool IsTerminateRequested() const noexcept;
      void DeleteSwapChainOnce() noexcept;

      std::atomic<IDDCX_SWAPCHAIN> m_hSwapChain {nullptr};  ///< Active IddCx swap-chain object (deleted exactly once).
      std::atomic<bool> m_terminateRequested {false};  ///< Set by destructor before signaling m_hTerminateEvent.
      std::shared_ptr<Direct3DDevice> m_Device;  ///< D3D11 render device bound to the swap-chain.
      HANDLE m_hAvailableBufferEvent {nullptr};  ///< OS-signaled event for new desktop frames.
      Microsoft::WRL::Wrappers::Thread m_hThread;  ///< Worker thread handle.
      Microsoft::WRL::Wrappers::Event m_hTerminateEvent;  ///< Signals clean worker termination.
    };

    /** @brief Tracks per-monitor EDID, tracking entry, swap-chain thread, and cursor event. */
    class IndirectMonitorContext {
    public:
      uint8_t *pEdidData {nullptr};  ///< Owned EDID buffer (freed on destruction if heap-allocated).
      VirtualMonitorMode preferredMode {};  ///< Client-requested preferred mode in mHz.
      IDDCX_ADAPTER m_Adapter {nullptr};  ///< Parent IddCx adapter handle.

      IndirectMonitorContext(_In_ IDDCX_MONITOR monitor, std::shared_ptr<MonitorEntry> entry);
      virtual ~IndirectMonitorContext();

      IndirectMonitorContext(const IndirectMonitorContext &) = delete;
      IndirectMonitorContext &operator=(const IndirectMonitorContext &) = delete;

      NTSTATUS AssignSwapChain(
        const IDDCX_MONITOR &monitor_object,
        const IDDCX_SWAPCHAIN &swap_chain,
        const LUID &render_adapter,
        const HANDLE &new_frame_event
      );
      void UnassignSwapChain();
      void PrepareForDeparture();
      void CancelDeparture();

      [[nodiscard]] IDDCX_MONITOR GetMonitor() const noexcept;

    private:
      IDDCX_MONITOR m_Monitor {nullptr};  ///< Underlying IddCx monitor object.
      std::shared_ptr<MonitorEntry> m_entry;  ///< Shared tracking entry removed from global list on cleanup.
      std::mutex m_swapchainMutex;  ///< Guards m_departing, m_activeStops, and m_ProcessingThread handoff.
      std::condition_variable m_swapchainCv;  ///< Signaled when in-flight unlocked SwapChainProcessor stops finish.
      size_t m_activeStops {0};  ///< Count of threads currently destroying a moved-out SwapChainProcessor.
      bool m_departing {false};  ///< True while PrepareForDeparture/IddCxMonitorDeparture executes.
      std::unique_ptr<SwapChainProcessor> m_ProcessingThread;  ///< Active swap-chain worker.
      Microsoft::WRL::Wrappers::Event m_hCursorEvent;  ///< Unnamed per-monitor hardware cursor event.
    };

    /** @brief Manages the SideLanternVDD indirect display adapter and monitor creation. */
    class IndirectDeviceContext {
    public:
      explicit IndirectDeviceContext(_In_ WDFDEVICE wdf_device);
      virtual ~IndirectDeviceContext();

      IndirectDeviceContext(const IndirectDeviceContext &) = delete;
      IndirectDeviceContext &operator=(const IndirectDeviceContext &) = delete;

      void InitAdapter();
      void SetRenderAdapter(const LUID &adapter_luid);
      void CreateTestMonitor();

      /**
       * @brief Create and arrive a new virtual monitor using a two-phase unlocked state machine.
       * @note Caller must NOT hold g_monitor_mutex.
       */
      NTSTATUS CreateMonitor(
        const GUID &container_id,
        const VirtualMonitorMode &preferred_mode,
        uint8_t *edid_data,
        LUID &out_adapter_luid,
        UINT &out_target_id
      );

    protected:
      WDFDEVICE m_WdfDevice {nullptr};  ///< Owning WDF device handle.
      std::atomic<IDDCX_ADAPTER> m_Adapter {nullptr};  ///< Initialized IddCx adapter handle (initialized once).
    };
  }  // namespace IndirectDisp
}  // namespace SideLantern
