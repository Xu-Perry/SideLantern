/**
 * @file player/src/macos_metal_presenter.mm
 * @brief macOS CoreVideo / Metal zero-copy CVPixelBuffer inspection, layer tuning, and SDL3 texture binding.
 */
#include "macos_metal_presenter.h"

#if defined(__APPLE__)

  #include "video_decoder.h"

  #include <algorithm>
  #include <cmath>
  #include <CoreFoundation/CoreFoundation.h>
  #include <CoreGraphics/CoreGraphics.h>
  #include <CoreVideo/CoreVideo.h>
  #import <Metal/Metal.h>
  #import <QuartzCore/CAMetalLayer.h>
  #include <cstdio>

namespace sidelantern::player {

  namespace {

    /**
     * @brief Map a `kCVImageBufferYCbCrMatrix_*` attachment to `FrameColorMatrix`.
     *
     * @param matrix_ref CoreFoundation string attachment (may be `nullptr`).
     * @return Matching `FrameColorMatrix`, or `Unspecified` if unknown.
     */
    FrameColorMatrix cv_matrix_to_frame_matrix(CFTypeRef matrix_ref) {
      if (matrix_ref == nullptr || CFGetTypeID(matrix_ref) != CFStringGetTypeID()) {
        return FrameColorMatrix::Unspecified;
      }
      const auto matrix = static_cast<CFStringRef>(matrix_ref);
      if (CFStringCompare(matrix, kCVImageBufferYCbCrMatrix_ITU_R_2020, 0) == kCFCompareEqualTo) {
        return FrameColorMatrix::BT2020;
      }
      if (CFStringCompare(matrix, kCVImageBufferYCbCrMatrix_ITU_R_709_2, 0) == kCFCompareEqualTo) {
        return FrameColorMatrix::BT709;
      }
      if (CFStringCompare(matrix, kCVImageBufferYCbCrMatrix_ITU_R_601_4, 0) == kCFCompareEqualTo) {
        return FrameColorMatrix::BT601;
      }
      return FrameColorMatrix::Unspecified;
    }

    /**
     * @brief Report whether a `kCVImageBufferTransferFunction_*` attachment signals ST.2084 PQ.
     *
     * @param transfer_ref CoreFoundation string attachment (may be `nullptr`).
     * @return `true` if transfer function equals SMPTE ST.2084 PQ.
     */
    bool cv_transfer_is_pq(CFTypeRef transfer_ref) {
      if (transfer_ref == nullptr || CFGetTypeID(transfer_ref) != CFStringGetTypeID()) {
        return false;
      }
      const auto transfer = static_cast<CFStringRef>(transfer_ref);
      return CFStringCompare(transfer, kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ, 0) == kCFCompareEqualTo;
    }

  }  // namespace

  MacosPixelBufferInfo inspect_macos_pixel_buffer(const void *cv_pixel_buffer) {
    MacosPixelBufferInfo info;
    if (cv_pixel_buffer == nullptr) {
      return info;
    }

    const auto pb = static_cast<CVPixelBufferRef>(const_cast<void *>(cv_pixel_buffer));
    info.cv_pixel_format = static_cast<uint32_t>(CVPixelBufferGetPixelFormatType(pb));
    info.width = static_cast<int>(CVPixelBufferGetWidth(pb));
    info.height = static_cast<int>(CVPixelBufferGetHeight(pb));
    info.is_iosurface_backed = (CVPixelBufferGetIOSurface(pb) != nullptr);

    switch (info.cv_pixel_format) {
      case kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange:
        info.format = FramePixelFormat::NV12;
        info.is_10bit = false;
        info.full_range = false;
        break;
      case kCVPixelFormatType_420YpCbCr8BiPlanarFullRange:
        info.format = FramePixelFormat::NV12;
        info.is_10bit = false;
        info.full_range = true;
        break;
      case kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange:
        info.format = FramePixelFormat::P010;
        info.is_10bit = true;
        info.full_range = false;
        break;
      case kCVPixelFormatType_420YpCbCr10BiPlanarFullRange:
        info.format = FramePixelFormat::P010;
        info.is_10bit = true;
        info.full_range = true;
        break;
      default:
        info.format = FramePixelFormat::None;
        break;
    }

    if (CFTypeRef matrix_att = CVBufferCopyAttachment(pb, kCVImageBufferYCbCrMatrixKey, nullptr)) {
      info.color_matrix = cv_matrix_to_frame_matrix(matrix_att);
      CFRelease(matrix_att);
    }
    if (CFTypeRef transfer_att = CVBufferCopyAttachment(pb, kCVImageBufferTransferFunctionKey, nullptr)) {
      info.is_pq_hdr = cv_transfer_is_pq(transfer_att);
      CFRelease(transfer_att);
    }

    info.supported = info.is_iosurface_backed && info.format != FramePixelFormat::None && info.width > 0 && info.height > 0;
    return info;
  }

  void *retain_macos_pixel_buffer(void *cv_pixel_buffer) {
    if (cv_pixel_buffer == nullptr) {
      return nullptr;
    }
    return const_cast<void *>(CFRetain(static_cast<CFTypeRef>(cv_pixel_buffer)));
  }

  void release_macos_pixel_buffer(void *cv_pixel_buffer) {
    if (cv_pixel_buffer != nullptr) {
      CFRelease(static_cast<CFTypeRef>(cv_pixel_buffer));
    }
  }

  bool configure_metal_layer_low_latency(
    SDL_Renderer *renderer,
    bool vsync,
    uint32_t &max_drawables_out,
    bool &edr_out
  ) {
    max_drawables_out = 0;
    edr_out = false;
    if (renderer == nullptr) {
      return false;
    }
    void *raw_layer = SDL_GetRenderMetalLayer(renderer);
    if (raw_layer == nullptr) {
      return false;
    }

    @autoreleasepool {
      CAMetalLayer *layer = (__bridge CAMetalLayer *) raw_layer;
      if (layer.device == nil) {
        return false;
      }
      layer.displaySyncEnabled = vsync ? YES : NO;
      layer.maximumDrawableCount = vsync ? 3 : 2;
      max_drawables_out = static_cast<uint32_t>(layer.maximumDrawableCount);
      edr_out = (layer.wantsExtendedDynamicRangeContent == YES);
    }
    return true;
  }

  SDL_Texture *create_metal_zero_copy_texture(
    SDL_Renderer *renderer,
    void *cv_pixel_buffer,
    int width,
    int height,
    SDL_PixelFormat sdl_format,
    SDL_Colorspace colorspace
  ) {
    if (renderer == nullptr || cv_pixel_buffer == nullptr || width <= 0 || height <= 0) {
      return nullptr;
    }

    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props == 0) {
      return nullptr;
    }
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, static_cast<Sint64>(sdl_format));
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, width);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, height);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, static_cast<Sint64>(colorspace));
    SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_CREATE_METAL_PIXELBUFFER_POINTER, cv_pixel_buffer);
    SDL_Texture *texture = SDL_CreateTextureWithProperties(renderer, props);
    SDL_DestroyProperties(props);
    if (texture != nullptr) {
      SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
    }
    return texture;
  }

  MacosMetalPlaneProbe probe_cv_pixel_buffer_metal_planes(void *cv_pixel_buffer) {
    MacosMetalPlaneProbe result;
    const MacosPixelBufferInfo info = inspect_macos_pixel_buffer(cv_pixel_buffer);
    if (!info.supported) {
      result.error = info.is_iosurface_backed ? "unsupported CVPixelBuffer format" : "CVPixelBuffer is not IOSurface-backed";
      return result;
    }

    @autoreleasepool {
      id<MTLDevice> device = MTLCreateSystemDefaultDevice();
      if (device == nil) {
        result.error = "MTLCreateSystemDefaultDevice returned nil";
        return result;
      }

      CVMetalTextureCacheRef cache = nullptr;
      const CVReturn cache_err = CVMetalTextureCacheCreate(kCFAllocatorDefault, nullptr, device, nullptr, &cache);
      if (cache_err != kCVReturnSuccess || cache == nullptr) {
        result.error = "CVMetalTextureCacheCreate failed with code " + std::to_string(static_cast<int>(cache_err));
        [device release];
        return result;
      }

      const auto pb = static_cast<CVPixelBufferRef>(cv_pixel_buffer);
      const size_t y_w = CVPixelBufferGetWidthOfPlane(pb, 0);
      const size_t y_h = CVPixelBufferGetHeightOfPlane(pb, 0);
      const size_t uv_w = CVPixelBufferGetWidthOfPlane(pb, 1);
      const size_t uv_h = CVPixelBufferGetHeightOfPlane(pb, 1);
      const MTLPixelFormat y_mtl_fmt = info.is_10bit ? MTLPixelFormatR16Unorm : MTLPixelFormatR8Unorm;
      const MTLPixelFormat uv_mtl_fmt = info.is_10bit ? MTLPixelFormatRG16Unorm : MTLPixelFormatRG8Unorm;

      CVMetalTextureRef y_cv_tex = nullptr;
      CVMetalTextureRef uv_cv_tex = nullptr;
      const CVReturn y_err = CVMetalTextureCacheCreateTextureFromImage(
        kCFAllocatorDefault,
        cache,
        pb,
        nullptr,
        y_mtl_fmt,
        y_w,
        y_h,
        0,
        &y_cv_tex
      );
      const CVReturn uv_err = CVMetalTextureCacheCreateTextureFromImage(
        kCFAllocatorDefault,
        cache,
        pb,
        nullptr,
        uv_mtl_fmt,
        uv_w,
        uv_h,
        1,
        &uv_cv_tex
      );

      if (y_err == kCVReturnSuccess && uv_err == kCVReturnSuccess && y_cv_tex != nullptr && uv_cv_tex != nullptr) {
        id<MTLTexture> y_tex = CVMetalTextureGetTexture(y_cv_tex);
        id<MTLTexture> uv_tex = CVMetalTextureGetTexture(uv_cv_tex);
        if (y_tex != nil && uv_tex != nil) {
          result.ok = true;
          result.y_pixel_format = static_cast<uint32_t>(y_tex.pixelFormat);
          result.uv_pixel_format = static_cast<uint32_t>(uv_tex.pixelFormat);
          result.y_width = static_cast<int>(y_tex.width);
          result.y_height = static_cast<int>(y_tex.height);
          result.uv_width = static_cast<int>(uv_tex.width);
          result.uv_height = static_cast<int>(uv_tex.height);
        } else {
          result.error = "CVMetalTextureGetTexture returned nil";
        }
      } else {
        result.error = "CVMetalTextureCacheCreateTextureFromImage failed (y=" +
                       std::to_string(static_cast<int>(y_err)) + ", uv=" +
                       std::to_string(static_cast<int>(uv_err)) + ")";
      }

      if (uv_cv_tex != nullptr) {
        CFRelease(uv_cv_tex);
      }
      if (y_cv_tex != nullptr) {
        CFRelease(y_cv_tex);
      }
      CVMetalTextureCacheFlush(cache, 0);
      CFRelease(cache);
      [device release];
    }

    return result;
  }

  MacosInFlightPixelBufferRing::MacosInFlightPixelBufferRing(size_t max_depth):
      max_depth_(max_depth == 0 ? 1 : max_depth) {
  }

  MacosInFlightPixelBufferRing::~MacosInFlightPixelBufferRing() {
    clear();
  }

  void MacosInFlightPixelBufferRing::set_max_depth(size_t max_depth) {
    max_depth_ = max_depth == 0 ? 1 : max_depth;
    trim();
  }

  size_t MacosInFlightPixelBufferRing::max_depth() const {
    return max_depth_;
  }

  size_t MacosInFlightPixelBufferRing::size() const {
    return ring_.size();
  }

  size_t MacosInFlightPixelBufferRing::retained_count() const {
    size_t count = 0;
    for (void *pb : ring_) {
      if (pb != nullptr) {
        ++count;
      }
    }
    return count;
  }

  void MacosInFlightPixelBufferRing::push_previous(void *cv_pixel_buffer) {
    if (cv_pixel_buffer != nullptr) {
      ring_.push_back(retain_macos_pixel_buffer(cv_pixel_buffer));
    } else if (!ring_.empty()) {
      ring_.push_back(nullptr);
    }
  }

  void MacosInFlightPixelBufferRing::trim() {
    while (ring_.size() > max_depth_) {
      void *oldest = ring_.front();
      ring_.pop_front();
      if (oldest != nullptr) {
        release_macos_pixel_buffer(oldest);
      }
    }
  }

  void MacosInFlightPixelBufferRing::clear() {
    while (!ring_.empty()) {
      void *pb = ring_.front();
      ring_.pop_front();
      if (pb != nullptr) {
        release_macos_pixel_buffer(pb);
      }
    }
  }

  double query_window_display_refresh_hz(SDL_Window *window) {
    if (window == nullptr) {
      return 0.0;
    }

    const SDL_DisplayID display_id = SDL_GetDisplayForWindow(window);
    if (display_id == 0) {
      return 0.0;
    }

    if (const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(display_id); mode != nullptr) {
      if (mode->refresh_rate > 0.0f) {
        return static_cast<double>(mode->refresh_rate);
      }
      if (mode->refresh_rate_numerator > 0 && mode->refresh_rate_denominator > 0) {
        return static_cast<double>(mode->refresh_rate_numerator) / static_cast<double>(mode->refresh_rate_denominator);
      }
    }

    // Fallback: query CoreGraphics directly if SDL reported 0 Hz for the active mode.
    SDL_Rect bounds {};
    if (SDL_GetDisplayBounds(display_id, &bounds)) {
      uint32_t display_count = 0;
      CGDirectDisplayID active_displays[16] {};
      if (CGGetActiveDisplayList(16, active_displays, &display_count) == kCGErrorSuccess) {
        for (uint32_t i = 0; i < display_count; ++i) {
          const CGRect cg_bounds = CGDisplayBounds(active_displays[i]);
          if (static_cast<int>(std::lround(cg_bounds.origin.x)) == bounds.x &&
              static_cast<int>(std::lround(cg_bounds.origin.y)) == bounds.y) {
            if (CGDisplayModeRef cg_mode = CGDisplayCopyDisplayMode(active_displays[i]); cg_mode != nullptr) {
              const double hz = CGDisplayModeGetRefreshRate(cg_mode);
              CGDisplayModeRelease(cg_mode);
              if (hz > 0.0) {
                return hz;
              }
            }
            break;
          }
        }
      }
    }

    return 0.0;
  }

  void MacosPresentGate::configure(bool vsync, double display_hz, double stream_fps) {
    vsync_ = vsync;
    display_hz_ = (display_hz > 0.0 && std::isfinite(display_hz)) ? display_hz : 0.0;
    stream_fps_ = (stream_fps > 0.0 && std::isfinite(stream_fps)) ? stream_fps : 0.0;
    reset();
  }

  void MacosPresentGate::set_display_hz(double display_hz) {
    const double sanitized = (display_hz > 0.0 && std::isfinite(display_hz)) ? display_hz : 0.0;
    if (std::abs(sanitized - display_hz_) > 0.1) {
      display_hz_ = sanitized;
      reset();
    }
  }

  void MacosPresentGate::set_stream_fps(double stream_fps) {
    const double sanitized = (stream_fps > 0.0 && std::isfinite(stream_fps)) ? stream_fps : 0.0;
    stream_fps_ = sanitized;
    if (!is_proactive_gating_active()) {
      has_next_present_ = false;
      next_present_at_ = TimePoint {};
    }
  }

  void MacosPresentGate::reset() {
    has_next_present_ = false;
    next_present_at_ = TimePoint {};
    stall_cooldown_active_ = false;
    stall_cooldown_until_ = TimePoint {};
    consecutive_stalls_ = 0;
  }

  int64_t MacosPresentGate::display_period_us() const {
    if (display_hz_ <= 0.0) {
      return 0;
    }
    return static_cast<int64_t>(std::lround(1000000.0 / display_hz_));
  }

  int64_t MacosPresentGate::min_interval_us() const {
    const int64_t period_us = display_period_us();
    if (period_us <= 0) {
      return 0;
    }
    // Slight jitter margin (0.92 * period) prevents halving frame rate on near-matched cadence
    // while still skipping intermediate frames when stream_fps > display_hz (e.g. 120 -> 60 Hz).
    return static_cast<int64_t>(std::lround(static_cast<double>(period_us) * 0.92));
  }

  bool MacosPresentGate::is_proactive_gating_active() const {
    return !vsync_ && display_hz_ > 0.0 && stream_fps_ > (display_hz_ + 1.0);
  }

  bool MacosPresentGate::is_stall_cooldown_active() const {
    return stall_cooldown_active_;
  }

  double MacosPresentGate::display_hz() const {
    return display_hz_;
  }

  double MacosPresentGate::stream_fps() const {
    return stream_fps_;
  }

  bool MacosPresentGate::allow_present(TimePoint now) const {
    if (vsync_) {
      return true;
    }
    if (stall_cooldown_active_ && now < stall_cooldown_until_) {
      return false;
    }
    if (is_proactive_gating_active() && has_next_present_ && now < next_present_at_) {
      return false;
    }
    return true;
  }

  void MacosPresentGate::record_present(TimePoint present_start, int64_t present_duration_us) {
    if (vsync_) {
      reset();
      return;
    }

    const int64_t clamped_dur_us = std::max<int64_t>(0, present_duration_us);
    const int64_t period_us = display_period_us();
    const int64_t interval_us = min_interval_us();
    const TimePoint present_end = present_start + std::chrono::microseconds(clamped_dur_us);

    if (is_proactive_gating_active() && interval_us > 0) {
      const TimePoint target = present_start + std::chrono::microseconds(interval_us);
      next_present_at_ = (target > present_end) ? target : present_end;
      has_next_present_ = true;
    } else {
      has_next_present_ = false;
      next_present_at_ = TimePoint {};
    }

    if (period_us <= 0) {
      stall_cooldown_active_ = false;
      consecutive_stalls_ = 0;
      return;
    }

    // Trigger a temporary single-period cooldown only after two consecutive unmistakably
    // blocked SDL_RenderPresent() calls (e.g. slight host/display clock drift at 60 fps).
    const int64_t stall_threshold_us = std::max<int64_t>(8000, period_us / 2);
    if (clamped_dur_us >= stall_threshold_us) {
      if (consecutive_stalls_ < 1000) {
        ++consecutive_stalls_;
      }
      if (consecutive_stalls_ >= 2) {
        stall_cooldown_active_ = true;
        stall_cooldown_until_ = present_end + std::chrono::microseconds(interval_us);
      }
    } else if (clamped_dur_us < (stall_threshold_us / 2)) {
      consecutive_stalls_ = 0;
      stall_cooldown_active_ = false;
      stall_cooldown_until_ = TimePoint {};
    }
  }

  int MacosPresentGate::remaining_wait_ms(TimePoint now) const {
    if (vsync_) {
      return 0;
    }
    TimePoint earliest = now;
    if (stall_cooldown_active_ && stall_cooldown_until_ > earliest) {
      earliest = stall_cooldown_until_;
    }
    if (is_proactive_gating_active() && has_next_present_ && next_present_at_ > earliest) {
      earliest = next_present_at_;
    }
    if (earliest <= now) {
      return 0;
    }
    const auto rem_us = std::chrono::duration_cast<std::chrono::microseconds>(earliest - now).count();
    return static_cast<int>((rem_us + 999) / 1000);
  }

}  // namespace sidelantern::player

#endif  // defined(__APPLE__)
