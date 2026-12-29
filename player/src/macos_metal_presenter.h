/**
 * @file player/src/macos_metal_presenter.h
 * @brief macOS CoreVideo / Metal zero-copy CVPixelBuffer inspection, layer tuning, and SDL3 texture binding.
 */
#pragma once

#if defined(__APPLE__)

  #include <cstddef>
  #include <cstdint>
  #include <deque>
  #include <SDL3/SDL.h>
  #include <string>

namespace sidelantern::player {

  enum class FramePixelFormat;
  enum class FrameColorMatrix;

  /**
   * @brief Inspected format and color metadata for a VideoToolbox `CVPixelBufferRef`.
   */
  struct MacosPixelBufferInfo {
    bool supported = false;  ///< `true` when IOSurface-backed and in a supported NV12/P010 bi-planar format.
    bool is_iosurface_backed = false;  ///< `true` when `CVPixelBufferGetIOSurface()` is non-null.
    bool is_10bit = false;  ///< `true` for 10-bit bi-planar P010 pixel formats.
    bool full_range = false;  ///< `true` for full-range (`FullRange`) CV pixel formats.
    bool is_pq_hdr = false;  ///< `true` when transfer attachment signals SMPTE ST.2084 PQ.
    int width = 0;  ///< Backing pixel buffer width in pixels.
    int height = 0;  ///< Backing pixel buffer height in pixels.
    uint32_t cv_pixel_format = 0;  ///< Raw `OSType` FourCC returned by `CVPixelBufferGetPixelFormatType()`.
    FramePixelFormat format = static_cast<FramePixelFormat>(0);  ///< Mapped `FramePixelFormat` (`NV12` or `P010`).
    FrameColorMatrix color_matrix = static_cast<FrameColorMatrix>(0);  ///< Color matrix attachment if present.
  };

  /**
   * @brief Result of probing a `CVPixelBufferRef` through `CVMetalTextureCache`.
   */
  struct MacosMetalPlaneProbe {
    bool ok = false;  ///< `true` when both Y and UV planes bound to Metal textures without error.
    uint32_t y_pixel_format = 0;  ///< Bound `MTLPixelFormat` enum value for plane 0 (Y).
    uint32_t uv_pixel_format = 0;  ///< Bound `MTLPixelFormat` enum value for plane 1 (interleaved UV).
    int y_width = 0;  ///< Width in pixels of plane 0.
    int y_height = 0;  ///< Height in pixels of plane 0.
    int uv_width = 0;  ///< Width in pixels of plane 1.
    int uv_height = 0;  ///< Height in pixels of plane 1.
    std::string error;  ///< Diagnostic message when `ok` is `false`.
  };

  /**
   * @brief Inspect a `CVPixelBufferRef` for zero-copy Metal presentation eligibility.
   *
   * @param cv_pixel_buffer Pointer to a `CVPixelBufferRef` (may be `nullptr`).
   * @return Populated `MacosPixelBufferInfo`.
   */
  MacosPixelBufferInfo inspect_macos_pixel_buffer(const void *cv_pixel_buffer);

  /**
   * @brief Retain a `CVPixelBufferRef` via `CFRetain`.
   *
   * @param cv_pixel_buffer Pointer to a `CVPixelBufferRef` (may be `nullptr`).
   * @return The retained pointer, or `nullptr` if input was `nullptr`.
   */
  void *retain_macos_pixel_buffer(void *cv_pixel_buffer);

  /**
   * @brief Release a previously retained `CVPixelBufferRef` via `CFRelease`.
   *
   * @param cv_pixel_buffer Pointer to a `CVPixelBufferRef` (may be `nullptr`).
   */
  void release_macos_pixel_buffer(void *cv_pixel_buffer);

  /**
   * @brief Tune SDL3's backing `CAMetalLayer` for low-latency presentation and verify Metal readiness.
   *
   * Sets `maximumDrawableCount` to `2` when `vsync` is `false` (minimizing drawable queueing)
   * and `3` when `vsync` is `true`. Leaves `displaySyncEnabled` synchronized with SDL3's VSync flag.
   *
   * @param renderer Active SDL3 renderer.
   * @param vsync Whether `--vsync` presentation sync is enabled.
   * @param max_drawables_out Receives the resulting `CAMetalLayer.maximumDrawableCount`.
   * @param edr_out Receives whether `CAMetalLayer.wantsExtendedDynamicRangeContent` is enabled.
   * @return `true` if the renderer is backed by a valid Metal `CAMetalLayer` and `MTLDevice`.
   */
  bool configure_metal_layer_low_latency(
    SDL_Renderer *renderer,
    bool vsync,
    uint32_t &max_drawables_out,
    bool &edr_out
  );

  /**
   * @brief Wrap an IOSurface-backed `CVPixelBufferRef` as a zero-copy SDL3 Metal texture.
   *
   * @param renderer Active SDL3 Metal renderer.
   * @param cv_pixel_buffer IOSurface-backed `CVPixelBufferRef` (must remain alive while texture exists).
   * @param width Texture width in pixels (coded buffer width).
   * @param height Texture height in pixels (coded buffer height).
   * @param sdl_format Matching SDL pixel format (`SDL_PIXELFORMAT_NV12` or `SDL_PIXELFORMAT_P010`).
   * @param colorspace Target SDL YCbCr colorspace (matrix + range).
   * @return Newly created `SDL_Texture *`, or `nullptr` on failure (check `SDL_GetError()`).
   */
  SDL_Texture *create_metal_zero_copy_texture(
    SDL_Renderer *renderer,
    void *cv_pixel_buffer,
    int width,
    int height,
    SDL_PixelFormat sdl_format,
    SDL_Colorspace colorspace
  );

  /**
   * @brief Bind a `CVPixelBufferRef`'s Y and UV planes via `CVMetalTextureCache` and inspect Metal formats.
   *
   * Creates a temporary texture cache on the default Metal device, binds plane 0 (`R8Unorm`/`R16Unorm`)
   * and plane 1 (`RG8Unorm`/`RG16Unorm`), records their pixel formats and dimensions, and cleanly
   * releases all CoreVideo/Metal resources.
   *
   * @param cv_pixel_buffer IOSurface-backed NV12 or P010 `CVPixelBufferRef`.
   * @return Probe result with plane pixel formats and dimensions, or error description.
   */
  MacosMetalPlaneProbe probe_cv_pixel_buffer_metal_planes(void *cv_pixel_buffer);

  /**
   * @brief Bounded FIFO retention ring keeping previously presented `CVPixelBufferRef`s alive while in flight.
   *
   * SDL3 3.4.x's Metal renderer wraps a `CVPixelBufferRef`'s `IOSurface` planes without calling
   * `CFRetain` on the `CVPixelBufferRef` itself. Retaining previously presented handles across
   * `CAMetalLayer.maximumDrawableCount` subsequent `SDL_RenderPresent()` calls prevents
   * `CVPixelBufferPool` from recycling and overwriting surfaces still being sampled by the GPU.
   */
  class MacosInFlightPixelBufferRing {
  public:
    /**
     * @brief Construct a bounded in-flight retention ring.
     *
     * @param max_depth Maximum number of previously presented frame slots retained after `trim()`.
     */
    explicit MacosInFlightPixelBufferRing(size_t max_depth = 2);

    /**
     * @brief Destroy the ring and release all retained `CVPixelBufferRef` handles.
     */
    ~MacosInFlightPixelBufferRing();

    MacosInFlightPixelBufferRing(const MacosInFlightPixelBufferRing &) = delete;
    MacosInFlightPixelBufferRing &operator=(const MacosInFlightPixelBufferRing &) = delete;

    /**
     * @brief Update the maximum retained slot depth (clamped to at least `1`).
     *
     * @param max_depth Target depth matching `CAMetalLayer.maximumDrawableCount`.
     */
    void set_max_depth(size_t max_depth);

    /**
     * @brief Return the configured maximum retained slot depth.
     *
     * @return Current maximum depth (`>= 1`).
     */
    size_t max_depth() const;

    /**
     * @brief Return the total number of queued frame slots (including aging `nullptr` sentinels).
     *
     * @return Queued slot count.
     */
    size_t size() const;

    /**
     * @brief Return the number of non-null `CVPixelBufferRef` handles currently retained.
     *
     * @return Retained buffer count.
     */
    size_t retained_count() const;

    /**
     * @brief Retain a previously presented `CVPixelBufferRef` (or push an aging sentinel if null).
     *
     * Call before `SDL_RenderPresent()` for the new frame; call `trim()` only after
     * `SDL_RenderPresent()` returns so evicted surfaces have cleared the drawable ring.
     *
     * @param cv_pixel_buffer Previously displayed `CVPixelBufferRef`, or `nullptr` for a software frame.
     */
    void push_previous(void *cv_pixel_buffer);

    /**
     * @brief Release oldest entries until `size() <= max_depth()`.
     */
    void trim();

    /**
     * @brief Release all retained `CVPixelBufferRef` handles immediately.
     *
     * Must only be called after pending Metal command buffers have drained (e.g. after
     * `SDL_DestroyRenderer`).
     */
    void clear();

  private:
    size_t max_depth_ = 2;  ///< Target retention depth matching `CAMetalLayer.maximumDrawableCount`.
    std::deque<void *> ring_;  ///< FIFO queue of retained `CVPixelBufferRef` handles (or `nullptr` sentinels).
  };

}  // namespace sidelantern::player

#endif  // defined(__APPLE__)
