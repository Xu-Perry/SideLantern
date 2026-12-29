/**
 * @file player/src/macos_metal_presenter.mm
 * @brief macOS CoreVideo / Metal zero-copy CVPixelBuffer inspection, layer tuning, and SDL3 texture binding.
 */
#include "macos_metal_presenter.h"

#if defined(__APPLE__)

  #include "video_decoder.h"

  #include <CoreFoundation/CoreFoundation.h>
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

}  // namespace sidelantern::player

#endif  // defined(__APPLE__)
