/**
 * @file drivers/windows-vdd/src/AdapterOption.h
 * @brief DXGI GPU enumeration and render adapter selection helper for SideLanternVDD.
 */
#pragma once

// standard includes
#include <algorithm>
#include <string>
#include <vector>

// platform includes
#include <dxgi.h>
#include <wrl/client.h>

namespace SideLantern {
  namespace IndirectDisp {
    /** @brief Metadata and handle for an enumerated hardware DXGI adapter. */
    struct GPUInfo {
      std::wstring name;  ///< DXGI adapter description string.
      Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;  ///< COM reference to the adapter.
      DXGI_ADAPTER_DESC1 desc {};  ///< Full adapter description including LUID and VRAM.
    };

    /**
     * @brief Order GPUs by dedicated video memory descending.
     * @param a First adapter entry.
     * @param b Second adapter entry.
     * @return True if @p a has more dedicated VRAM than @p b.
     */
    inline bool CompareGPUsByVram(const GPUInfo &a, const GPUInfo &b) noexcept {
      return a.desc.DedicatedVideoMemory > b.desc.DedicatedVideoMemory;
    }

    /**
     * @brief Enumerate non-software DXGI adapters present on the host.
     * @return Vector of hardware GPU entries (empty if DXGI creation fails).
     */
    inline std::vector<GPUInfo> GetAvailableGPUs() {
      std::vector<GPUInfo> gpus;

      Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
      if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        return gpus;
      }

      for (UINT i = 0;; ++i) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(i, &adapter))) {
          break;
        }

        DXGI_ADAPTER_DESC1 desc = {};
        if (FAILED(adapter->GetDesc1(&desc))) {
          continue;
        }

        // Skip software adapters (e.g., Microsoft Basic Render Driver).
        if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) {
          continue;
        }

        gpus.push_back(GPUInfo {desc.Description, adapter, desc});
      }

      return gpus;
    }

    /** @brief Selects a preferred hardware render adapter by name or largest VRAM. */
    class AdapterOption {
    public:
      bool hasTargetAdapter {false};  ///< True when a valid target adapter LUID was selected.
      LUID adapterLuid {};  ///< Selected adapter LUID.
      std::wstring targetName;  ///< Requested or selected adapter description.
      std::vector<GPUInfo> availableGPUs;  ///< Snapshot of enumerated hardware GPUs.

      /** @brief Construct an AdapterOption by enumerating hardware DXGI adapters. */
      AdapterOption() :
          availableGPUs(GetAvailableGPUs()) {
      }

      /** @brief Select the hardware GPU with the largest dedicated video memory. */
      void SelectBestGPU() {
        if (availableGPUs.empty()) {
          hasTargetAdapter = false;
          adapterLuid = {};
          return;
        }

        std::sort(availableGPUs.begin(), availableGPUs.end(), CompareGPUsByVram);
        const auto &best_gpu = availableGPUs.front();
        targetName = best_gpu.name;
        adapterLuid = best_gpu.desc.AdapterLuid;
        hasTargetAdapter = true;
      }

      /**
       * @brief Match an adapter by description (case-insensitive), falling back to best VRAM.
       * @param adapter_name Desired DXGI adapter description.
       * @return Selected adapter LUID (zeroed if no hardware GPU exists).
       */
      LUID SelectGPU(const std::wstring &adapter_name) {
        if (!FindAndSetAdapter(adapter_name)) {
          SelectBestGPU();
        }
        return adapterLuid;
      }

    private:
      /**
       * @brief Look up an exact case-insensitive match for @p adapter_name.
       * @param adapter_name Adapter description string to find.
       * @return True when a matching adapter was selected.
       */
      bool FindAndSetAdapter(const std::wstring &adapter_name) {
        targetName = adapter_name;
        for (const auto &gpu : availableGPUs) {
          if (_wcsicmp(gpu.name.c_str(), adapter_name.c_str()) == 0) {
            adapterLuid = gpu.desc.AdapterLuid;
            hasTargetAdapter = true;
            return true;
          }
        }

        adapterLuid = {};
        hasTargetAdapter = false;
        return false;
      }
    };
  }  // namespace IndirectDisp
}  // namespace SideLantern
