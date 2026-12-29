/**
 * @file player/src/windows_d3d11_presenter.h
 * @brief Windows D3D11VA zero-copy texture ring, pure helpers, and SDL3 D3D11 renderer presenter.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

#if defined(_WIN32)
  #include <d3d11.h>
  #include <d3d11_4.h>
  #include <dxgi.h>
  #include <dxgiformat.h>
  #include <SDL3/SDL.h>

extern "C" {
  #include <libavcodec/avcodec.h>
  #include <libavutil/hwcontext.h>
  #include <libavutil/hwcontext_d3d11va.h>
}
#endif

namespace sidelantern::player {

  enum class FramePixelFormat;

  /**
   * @brief Cross-platform numeric mirror of Windows `DXGI_FORMAT_NV12`.
   */
  inline constexpr uint32_t kDxgiFormatNV12 = 103U;

  /**
   * @brief Cross-platform numeric mirror of Windows `DXGI_FORMAT_P010`.
   */
  inline constexpr uint32_t kDxgiFormatP010 = 104U;

#if defined(_WIN32)
  static_assert(static_cast<uint32_t>(DXGI_FORMAT_NV12) == kDxgiFormatNV12, "DXGI_FORMAT_NV12 mismatch");
  static_assert(static_cast<uint32_t>(DXGI_FORMAT_P010) == kDxgiFormatP010, "DXGI_FORMAT_P010 mismatch");
#endif

  /**
   * @brief Classification of a D3D11VA decoded surface `DXGI_FORMAT` for SDL3 zero-copy presentation.
   */
  enum class WindowsD3D11DxgiFormatKind {
    Unsupported,  ///< Format cannot be wrapped directly as an SDL3 NV12/P010 shader resource texture.
    NV12,  ///< 8-bit bi-planar 4:2:0 (`DXGI_FORMAT_NV12`).
    P010,  ///< 10-bit bi-planar 4:2:0 (`DXGI_FORMAT_P010`).
  };

  /**
   * @brief Source crop rectangle when a hardware surface's coded dimensions exceed display dimensions.
   */
  struct WindowsD3D11CropRect {
    int x = 0;  ///< Source X offset in pixels.
    int y = 0;  ///< Source Y offset in pixels.
    int w = 0;  ///< Active display width in pixels.
    int h = 0;  ///< Active display height in pixels.
    bool needs_crop = false;  ///< `true` when `w < coded_w` or `h < coded_h`.
  };

  /**
   * @brief Classify a raw `DXGI_FORMAT` value for Windows D3D11VA zero-copy compatibility.
   *
   * @param dxgi_format Raw numeric `DXGI_FORMAT` from `D3D11_TEXTURE2D_DESC::Format`.
   * @return Matching `WindowsD3D11DxgiFormatKind` (`Unsupported` for all non-NV12/P010 formats).
   */
  inline WindowsD3D11DxgiFormatKind classify_d3d11_dxgi_format(uint32_t dxgi_format) {
    if (dxgi_format == kDxgiFormatNV12) {
      return WindowsD3D11DxgiFormatKind::NV12;
    }
    if (dxgi_format == kDxgiFormatP010) {
      return WindowsD3D11DxgiFormatKind::P010;
    }
    return WindowsD3D11DxgiFormatKind::Unsupported;
  }

  /**
   * @brief Round a dimension up to an even integer, matching SDL3's NV12/P010 D3D11 texture rules.
   *
   * @param value Input width or height in pixels.
   * @return Even dimension (`>= 0`).
   */
  inline int align_d3d11_even_dimension(int value) {
    if (value <= 0) {
      return 0;
    }
    return (value + 1) & ~1;
  }

  /**
   * @brief Compute a source crop rectangle for a decoded surface whose coded size may exceed display size.
   *
   * @param display_w Display (active) frame width in pixels.
   * @param display_h Display (active) frame height in pixels.
   * @param coded_w Backing hardware texture width in pixels.
   * @param coded_h Backing hardware texture height in pixels.
   * @return Computed crop rectangle and `needs_crop` flag.
   */
  inline WindowsD3D11CropRect compute_d3d11_crop_rect(int display_w, int display_h, int coded_w, int coded_h) {
    WindowsD3D11CropRect rect;
    if (display_w <= 0 || display_h <= 0 || coded_w <= 0 || coded_h <= 0) {
      return rect;
    }
    rect.w = std::min(display_w, coded_w);
    rect.h = std::min(display_h, coded_h);
    rect.needs_crop = (rect.w < coded_w || rect.h < coded_h);
    return rect;
  }

  /**
   * @brief Pure 3-slot ownership tracker keeping presented and previous in-flight GPU slots safe.
   *
   * Guarantees that the decode thread never overwrites either the currently presented slot or the
   * previously presented slot (which may still be sampled by the GPU after `SDL_RenderPresent()`).
   * With 3 slots and at most 2 slots pinned, the decode thread always has at least 1 writable slot
   * without blocking: it prefers a completely idle slot and falls back to replacing an unconsumed
   * `pending_slot` (latest-wins) which the GPU has never sampled.
   *
   * Caller must serialize concurrent access (guarded by a mutex inside `WindowsD3D11Presenter`).
   */
  class WindowsD3D11SlotRing {
  public:
    static constexpr size_t kSlotCount = 3;  ///< Fixed texture ring depth (presented + previous + writable/pending).
    static constexpr int kInvalidSlot = -1;  ///< Sentinel indicating no assigned slot.

    /**
     * @brief Select a writable slot index that is neither currently presented nor previously in flight.
     *
     * Does not mark the slot as pending until `publish_write_slot()` is called after the GPU copy
     * succeeds. Assigns a fresh monotonic generation token in `generation_out`.
     *
     * @param generation_out Receives the generation token bound to this write attempt.
     * @return Slot index in `[0, kSlotCount)`.
     */
    int acquire_write_slot(uint64_t &generation_out) {
      int chosen = kInvalidSlot;
      for (size_t offset = 1; offset <= kSlotCount; ++offset) {
        const int candidate = static_cast<int>((static_cast<size_t>(last_write_slot_ < 0 ? static_cast<int>(kSlotCount - 1) : last_write_slot_) + offset) % kSlotCount);
        if (candidate != presented_slot_ && candidate != previous_slot_ && candidate != pending_slot_) {
          chosen = candidate;
          break;
        }
      }
      if (chosen == kInvalidSlot && pending_slot_ >= 0 && pending_slot_ != presented_slot_ && pending_slot_ != previous_slot_) {
        chosen = pending_slot_;
      }
      // Defensive fallback: should be unreachable with kSlotCount == 3 and <= 2 pinned slots.
      if (chosen == kInvalidSlot) {
        for (int candidate = 0; candidate < static_cast<int>(kSlotCount); ++candidate) {
          if (candidate != presented_slot_ && candidate != previous_slot_) {
            chosen = candidate;
            break;
          }
        }
      }

      generation_out = next_generation_++;
      generations_[static_cast<size_t>(chosen)] = generation_out;
      last_write_slot_ = chosen;
      return chosen;
    }

    /**
     * @brief Mark a previously acquired slot as the latest pending frame after GPU copy succeeds.
     *
     * @param slot_index Slot index returned by `acquire_write_slot()`.
     * @param generation Matching generation token returned by `acquire_write_slot()`.
     * @return `true` when the slot/generation matched and became pending; `false` if stale.
     */
    bool publish_write_slot(int slot_index, uint64_t generation) {
      if (!is_valid_match(slot_index, generation)) {
        return false;
      }
      pending_slot_ = slot_index;
      return true;
    }

    /**
     * @brief Pin a decoded slot for main-thread presentation, retiring the prior `previous_slot`.
     *
     * Rejects stale frames whose slot was overwritten by a newer decoded frame before consumption.
     *
     * @param slot_index Slot index carried by the consumed `DecodedFrame`.
     * @param generation Generation token carried by the consumed `DecodedFrame`.
     * @return `true` when the slot is current and now pinned as `presented_slot`.
     */
    bool consume_slot(int slot_index, uint64_t generation) {
      if (!is_valid_match(slot_index, generation)) {
        return false;
      }
      if (slot_index != presented_slot_) {
        previous_slot_ = presented_slot_;
        presented_slot_ = slot_index;
      }
      if (pending_slot_ == slot_index) {
        pending_slot_ = kInvalidSlot;
      }
      return true;
    }

    /**
     * @brief Reset all slot assignments while keeping generation numbers monotonic across resets.
     */
    void reset() {
      presented_slot_ = kInvalidSlot;
      previous_slot_ = kInvalidSlot;
      pending_slot_ = kInvalidSlot;
      last_write_slot_ = kInvalidSlot;
      generations_.fill(0);
    }

    /**
     * @brief Return the currently presented (pinned) slot index, or `kInvalidSlot`.
     */
    int presented_slot() const {
      return presented_slot_;
    }

    /**
     * @brief Return the previously presented (GPU in-flight) slot index, or `kInvalidSlot`.
     */
    int previous_slot() const {
      return previous_slot_;
    }

    /**
     * @brief Return the latest unconsumed pending slot index, or `kInvalidSlot`.
     */
    int pending_slot() const {
      return pending_slot_;
    }

    /**
     * @brief Return the latest generation token assigned to `slot_index` (`0` if invalid/unused).
     */
    uint64_t slot_generation(int slot_index) const {
      if (slot_index < 0 || slot_index >= static_cast<int>(kSlotCount)) {
        return 0;
      }
      return generations_[static_cast<size_t>(slot_index)];
    }

  private:
    bool is_valid_match(int slot_index, uint64_t generation) const {
      return slot_index >= 0 && slot_index < static_cast<int>(kSlotCount) && generation > 0 && generations_[static_cast<size_t>(slot_index)] == generation;
    }

    int presented_slot_ = kInvalidSlot;  ///< Slot currently bound and displayed by the presenter.
    int previous_slot_ = kInvalidSlot;  ///< Prior presented slot kept un-overwritten while GPU finishes reading.
    int pending_slot_ = kInvalidSlot;  ///< Latest published slot not yet consumed by the main thread.
    int last_write_slot_ = kInvalidSlot;  ///< Most recently acquired write slot for round-robin selection.
    std::array<uint64_t, kSlotCount> generations_ {};  ///< Monotonic generation token per ring slot.
    uint64_t next_generation_ = 1;  ///< Next generation counter (never reset to prevent stale matches).
  };

#if defined(_WIN32)
  /**
   * @brief Result of acquiring a cached or newly wrapped SDL3 D3D11 texture for a ring slot.
   */
  struct WindowsD3D11AcquireResult {
    SDL_Texture *texture = nullptr;  ///< Valid cached `SDL_Texture *` owned by the presenter, or `nullptr`.
    bool stale = false;  ///< `true` if the frame slot was overwritten before the main thread consumed it.
    std::string error;  ///< Diagnostic error message when `texture == nullptr && !stale`.
  };

  /**
   * @brief Manages a shared SDL3 `ID3D11Device`, FFmpeg D3D11VA context, and 3-slot GPU texture ring.
   *
   * Eliminates GPU->CPU PCIe readback (`av_hwframe_transfer_data`), CPU plane copies, and
   * CPU->GPU re-uploads (`SDL_UpdateNVTexture`) by issuing a GPU-only `CopySubresourceRegion`
   * from FFmpeg's decoded `Texture2DArray` slice into a single-slice `ID3D11Texture2D` ring slot
   * wrapped once per slot/format via `SDL_PROP_TEXTURE_CREATE_D3D11_TEXTURE_POINTER`.
   *
   * Verified against SDL3 3.4.22 `SDL_render_d3d11.c`:
   * - `GetTextureProperty()` calls `IUnknown_QueryInterface(..., &SDL_IID_ID3D11Texture2D, ...)`
   *   which increments the COM reference count; `D3D11_DestroyTexture()` releases SDL's reference.
   * - Both `SDL_PIXELFORMAT_NV12` (`DXGI_FORMAT_NV12` -> Y `R8_UNORM`, UV `R8G8_UNORM`) and
   *   `SDL_PIXELFORMAT_P010` (`DXGI_FORMAT_P010` -> Y `R16_UNORM`, UV `R16G16_UNORM`) use the
   *   single `SDL_PROP_TEXTURE_CREATE_D3D11_TEXTURE_POINTER` property.
   */
  class WindowsD3D11Presenter {
  public:
    /**
     * @brief Construct an uninitialized Windows D3D11 zero-copy presenter.
     */
    WindowsD3D11Presenter() = default;

    /**
     * @brief Destroy the presenter, releasing all cached textures, FFmpeg context, and COM refs.
     */
    ~WindowsD3D11Presenter();

    WindowsD3D11Presenter(const WindowsD3D11Presenter &) = delete;
    WindowsD3D11Presenter &operator=(const WindowsD3D11Presenter &) = delete;

    /**
     * @brief Bind to an SDL3 `direct3d11` renderer, enable multithread protection, and init D3D11VA context.
     *
     * Must be called on the main thread while `renderer` is valid.
     *
     * @param renderer Active SDL3 renderer.
     * @param error_out Receives a diagnostic error message when initialization fails.
     * @return `true` when zero-copy D3D11VA rendering is ready, `false` to fall back to CPU transfer.
     */
    bool initialize(SDL_Renderer *renderer, std::string &error_out);

    /**
     * @brief Report whether the presenter holds a valid shared device and FFmpeg D3D11VA context.
     */
    bool is_ready() const;

    /**
     * @brief Return a newly `av_buffer_ref()`'d handle to the shared FFmpeg D3D11VA device context.
     *
     * Caller owns the returned reference and must release it with `av_buffer_unref()`.
     *
     * @return Referenced `AVBufferRef *`, or `nullptr` if not initialized.
     */
    AVBufferRef *borrow_hw_device_ctx() const;

    /**
     * @brief Copy one decoded `AV_PIX_FMT_D3D11` array slice on GPU into the next safe ring slot.
     *
     * Safe to invoke from the decode thread. Never destroys `SDL_Texture` objects.
     *
     * @param hw_frame Decoded FFmpeg `AV_PIX_FMT_D3D11` frame.
     * @param slot_index_out Receives the written ring slot index.
     * @param generation_out Receives the generation token bound to that slot write.
     * @param format_out Receives the mapped `FramePixelFormat` (`NV12` or `P010`).
     * @param coded_w_out Receives the even coded backing texture width in pixels.
     * @param coded_h_out Receives the even coded backing texture height in pixels.
     * @param error_out Receives a diagnostic message on failure.
     * @return `true` when the GPU copy succeeded and the slot was published as pending.
     */
    bool copy_hw_frame(
      const AVFrame *hw_frame,
      int &slot_index_out,
      uint64_t &generation_out,
      FramePixelFormat &format_out,
      int &coded_w_out,
      int &coded_h_out,
      std::string &error_out
    );

    /**
     * @brief Consume a published ring slot on the main thread and return its cached wrapped `SDL_Texture *`.
     *
     * Must only be called on the main thread. Reuses the cached `SDL_Texture *` when dimensions,
     * GPU backing texture version, format, and colorspace all match.
     *
     * @param renderer Active SDL3 `direct3d11` renderer.
     * @param slot_index Ring slot index from `DecodedFrame`.
     * @param generation Generation token from `DecodedFrame`.
     * @param coded_w Even coded backing width in pixels.
     * @param coded_h Even coded backing height in pixels.
     * @param format Pixel format (`NV12` or `P010`).
     * @param colorspace Target SDL3 YCbCr colorspace.
     * @return Acquisition result containing the texture, `stale` flag, or error message.
     */
    WindowsD3D11AcquireResult acquire_sdl_texture(
      SDL_Renderer *renderer,
      int slot_index,
      uint64_t generation,
      int coded_w,
      int coded_h,
      FramePixelFormat format,
      SDL_Colorspace colorspace
    );

    /**
     * @brief Return the currently presented slot's cached `SDL_Texture *` (or recreate on colorspace change).
     *
     * Used when HDR mode toggles without a newly decoded frame arriving. Must run on the main thread.
     *
     * @param renderer Active SDL3 `direct3d11` renderer.
     * @param slot_index Previously consumed ring slot index.
     * @param generation Generation token of that slot.
     * @param coded_w Even coded backing width in pixels.
     * @param coded_h Even coded backing height in pixels.
     * @param format Pixel format (`NV12` or `P010`).
     * @param colorspace Updated target SDL3 YCbCr colorspace.
     * @return Acquisition result containing the valid texture or error message.
     */
    WindowsD3D11AcquireResult rebind_presented_texture(
      SDL_Renderer *renderer,
      int slot_index,
      uint64_t generation,
      int coded_w,
      int coded_h,
      FramePixelFormat format,
      SDL_Colorspace colorspace
    );

    /**
     * @brief Destroy all cached `SDL_Texture *` wrappers on the main thread.
     *
     * Must be called BEFORE `SDL_DestroyRenderer()`.
     */
    void destroy_sdl_textures();

    /**
     * @brief Release all GPU textures, FFmpeg D3D11VA context, and shared D3D11 COM interfaces.
     *
     * Call `destroy_sdl_textures()` first, then `shutdown()`, and only THEN call
     * `SDL_DestroyRenderer()`: SDL3's `D3D11_ReleaseAll()` calls `SDL_UnloadObject()` on
     * `d3d11.dll`/`dxgi.dll`, so releasing FFmpeg's `hw_device_ctx_` and COM interfaces after
     * `SDL_DestroyRenderer()` would invoke `Release()` vtables in unmapped memory.
     * Idempotent and safe to call repeatedly.
     */
    void shutdown();

  private:
    struct TextureSlot {
      ID3D11Texture2D *gpu_texture = nullptr;  ///< Owned single-slice GPU copy target (`D3D11_USAGE_DEFAULT`).
      uint64_t gpu_version = 0;  ///< Incremented whenever `gpu_texture` is recreated.
      int gpu_w = 0;  ///< Backing GPU texture width in pixels.
      int gpu_h = 0;  ///< Backing GPU texture height in pixels.
      DXGI_FORMAT gpu_dxgi_format = DXGI_FORMAT_UNKNOWN;  ///< Backing GPU texture DXGI format.

      SDL_Texture *sdl_texture = nullptr;  ///< Main-thread cached SDL3 wrapper around `gpu_texture`.
      uint64_t tex_version = 0;  ///< `gpu_version` that `sdl_texture` currently wraps.
      int tex_w = 0;  ///< Width used when creating `sdl_texture`.
      int tex_h = 0;  ///< Height used when creating `sdl_texture`.
      FramePixelFormat tex_format = static_cast<FramePixelFormat>(0);  ///< Format used when creating `sdl_texture`.
      SDL_Colorspace tex_colorspace = SDL_COLORSPACE_UNKNOWN;  ///< Colorspace used when creating `sdl_texture`.
    };

    static void d3d11_lock_enter(void *lock_ctx);
    static void d3d11_lock_leave(void *lock_ctx);

    bool ensure_slot_gpu_texture_locked(
      int slot_index,
      int coded_w,
      int coded_h,
      DXGI_FORMAT dxgi_format,
      std::string &error_out
    );

    WindowsD3D11AcquireResult wrap_slot_texture(
      SDL_Renderer *renderer,
      int slot_index,
      int coded_w,
      int coded_h,
      FramePixelFormat format,
      SDL_Colorspace colorspace
    );

    mutable std::mutex mutex_;  ///< Serializes `ring_`, `slots_[i].gpu_*`, and `hw_device_ctx_` access.
    ID3D11Device *device_ = nullptr;  ///< Shared SDL3 D3D11 device (AddRef'd).
    ID3D11DeviceContext *device_context_ = nullptr;  ///< Shared immediate device context (AddRef'd).
    ID3D11Multithread *multithread_ = nullptr;  ///< D3D11 recursive multithread lock interface (AddRef'd).
    AVBufferRef *hw_device_ctx_ = nullptr;  ///< Shared FFmpeg `AV_HWDEVICE_TYPE_D3D11VA` device context.
    WindowsD3D11SlotRing ring_;  ///< 3-slot presented/previous/pending slot ownership tracker.
    std::array<TextureSlot, WindowsD3D11SlotRing::kSlotCount> slots_ {};  ///< Backing textures and cached SDL wrappers.
  };
#endif  // defined(_WIN32)

}  // namespace sidelantern::player
