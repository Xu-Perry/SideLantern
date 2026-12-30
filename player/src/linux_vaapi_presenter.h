/**
 * @file player/src/linux_vaapi_presenter.h
 * @brief Linux VA-API DMA-BUF validation, FD ownership helpers, 3-slot retention ring,
 *        and EGL DMA-BUF -> SDL3 opengles2 external-OES zero-copy presenter.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#if defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI)
  #include <va/va.h>
  #include <va/va_drm.h>
  #include <va/va_drmcommon.h>

extern "C" {
  #include <libavcodec/avcodec.h>
  #include <libavutil/frame.h>
  #include <libavutil/hwcontext.h>
  #include <libavutil/hwcontext_vaapi.h>
}
#endif

#if defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF)
  #include <EGL/egl.h>
  #include <EGL/eglext.h>
  #include <GLES2/gl2.h>
  #include <GLES2/gl2ext.h>
  #if __has_include(<drm_fourcc.h>)
    #include <drm_fourcc.h>
  #elif __has_include(<libdrm/drm_fourcc.h>)
    #include <libdrm/drm_fourcc.h>
  #else
    #error "Missing drm_fourcc.h header for Linux EGL DMA-BUF support"
  #endif
#endif

namespace sidelantern::player {

  enum class FramePixelFormat;

  /**
   * @brief Build a 32-bit DRM FourCC code from four ASCII characters (cross-platform mirror).
   */
  inline constexpr uint32_t make_drm_fourcc(char a, char b, char c, char d) {
    return static_cast<uint32_t>(static_cast<uint8_t>(a)) |
           (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 8U) |
           (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 16U) |
           (static_cast<uint32_t>(static_cast<uint8_t>(d)) << 24U);
  }

  /// Cross-platform numeric mirror of `DRM_FORMAT_R8`.
  inline constexpr uint32_t kDrmFormatR8 = make_drm_fourcc('R', '8', ' ', ' ');
  /// Cross-platform numeric mirror of `DRM_FORMAT_GR88`.
  inline constexpr uint32_t kDrmFormatGR88 = make_drm_fourcc('G', 'R', '8', '8');
  /// Cross-platform numeric mirror of `DRM_FORMAT_R16`.
  inline constexpr uint32_t kDrmFormatR16 = make_drm_fourcc('R', '1', '6', ' ');
  /// Cross-platform numeric mirror of `DRM_FORMAT_GR1616`.
  inline constexpr uint32_t kDrmFormatGR1616 = make_drm_fourcc('G', 'R', '3', '2');
  /// Cross-platform numeric mirror of `DRM_FORMAT_NV12`.
  inline constexpr uint32_t kDrmFormatNV12 = make_drm_fourcc('N', 'V', '1', '2');
  /// Cross-platform numeric mirror of `DRM_FORMAT_P010`.
  inline constexpr uint32_t kDrmFormatP010 = make_drm_fourcc('P', '0', '1', '0');
  /// Cross-platform numeric mirror of `DRM_FORMAT_MOD_INVALID` (`((1ULL << 56) - 1)`).
  inline constexpr uint64_t kDrmFormatModInvalid = 0x00ffffffffffffffULL;

  /// Cross-platform numeric mirrors of EGL DMA-BUF import attributes (`EGL_EXT_image_dma_buf_import`).
  inline constexpr intptr_t kEglNone = 0x3038;
  inline constexpr intptr_t kEglWidth = 0x3057;
  inline constexpr intptr_t kEglHeight = 0x3056;
  inline constexpr intptr_t kEglLinuxDmaBufExt = 0x3270;
  inline constexpr intptr_t kEglLinuxDrmFourccExt = 0x3271;
  inline constexpr intptr_t kEglDmaBufPlane0FdExt = 0x3272;
  inline constexpr intptr_t kEglDmaBufPlane0OffsetExt = 0x3273;
  inline constexpr intptr_t kEglDmaBufPlane0PitchExt = 0x3274;
  inline constexpr intptr_t kEglDmaBufPlane1FdExt = 0x3275;
  inline constexpr intptr_t kEglDmaBufPlane1OffsetExt = 0x3276;
  inline constexpr intptr_t kEglDmaBufPlane1PitchExt = 0x3277;
  inline constexpr intptr_t kEglDmaBufPlane2FdExt = 0x3278;
  inline constexpr intptr_t kEglDmaBufPlane2OffsetExt = 0x3279;
  inline constexpr intptr_t kEglDmaBufPlane2PitchExt = 0x327A;
  inline constexpr intptr_t kEglYuvColorSpaceHintExt = 0x327B;
  inline constexpr intptr_t kEglSampleRangeHintExt = 0x327C;
  inline constexpr intptr_t kEglYuvChromaHorizontalSitingHintExt = 0x327D;
  inline constexpr intptr_t kEglYuvChromaVerticalSitingHintExt = 0x327E;
  inline constexpr intptr_t kEglItuRec601Ext = 0x327F;
  inline constexpr intptr_t kEglItuRec709Ext = 0x3280;
  inline constexpr intptr_t kEglItuRec2020Ext = 0x3281;
  inline constexpr intptr_t kEglYuvFullRangeExt = 0x3282;
  inline constexpr intptr_t kEglYuvNarrowRangeExt = 0x3283;
  inline constexpr intptr_t kEglYuvChromaSiting0Ext = 0x3284;
  inline constexpr intptr_t kEglYuvChromaSiting05Ext = 0x3285;
  inline constexpr intptr_t kEglDmaBufPlane3FdExt = 0x3440;
  inline constexpr intptr_t kEglDmaBufPlane3OffsetExt = 0x3441;
  inline constexpr intptr_t kEglDmaBufPlane3PitchExt = 0x3442;
  inline constexpr intptr_t kEglDmaBufPlane0ModifierLoExt = 0x3443;
  inline constexpr intptr_t kEglDmaBufPlane0ModifierHiExt = 0x3444;
  inline constexpr intptr_t kEglDmaBufPlane1ModifierLoExt = 0x3445;
  inline constexpr intptr_t kEglDmaBufPlane1ModifierHiExt = 0x3446;
  inline constexpr intptr_t kEglDmaBufPlane2ModifierLoExt = 0x3447;
  inline constexpr intptr_t kEglDmaBufPlane2ModifierHiExt = 0x3448;
  inline constexpr intptr_t kEglDmaBufPlane3ModifierLoExt = 0x3449;
  inline constexpr intptr_t kEglDmaBufPlane3ModifierHiExt = 0x344A;

#if defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF)
  static_assert(DRM_FORMAT_R8 == kDrmFormatR8, "DRM_FORMAT_R8 mismatch");
  static_assert(DRM_FORMAT_GR88 == kDrmFormatGR88, "DRM_FORMAT_GR88 mismatch");
  static_assert(DRM_FORMAT_R16 == kDrmFormatR16, "DRM_FORMAT_R16 mismatch");
  static_assert(DRM_FORMAT_GR1616 == kDrmFormatGR1616, "DRM_FORMAT_GR1616 mismatch");
  static_assert(DRM_FORMAT_NV12 == kDrmFormatNV12, "DRM_FORMAT_NV12 mismatch");
  static_assert(DRM_FORMAT_P010 == kDrmFormatP010, "DRM_FORMAT_P010 mismatch");
  static_assert(DRM_FORMAT_MOD_INVALID == kDrmFormatModInvalid, "DRM_FORMAT_MOD_INVALID mismatch");
  static_assert(EGL_NONE == kEglNone, "EGL_NONE mismatch");
  static_assert(EGL_WIDTH == kEglWidth, "EGL_WIDTH mismatch");
  static_assert(EGL_HEIGHT == kEglHeight, "EGL_HEIGHT mismatch");
  static_assert(EGL_LINUX_DMA_BUF_EXT == kEglLinuxDmaBufExt, "EGL_LINUX_DMA_BUF_EXT mismatch");
  static_assert(EGL_LINUX_DRM_FOURCC_EXT == kEglLinuxDrmFourccExt, "EGL_LINUX_DRM_FOURCC_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE0_FD_EXT == kEglDmaBufPlane0FdExt, "EGL_DMA_BUF_PLANE0_FD_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE0_OFFSET_EXT == kEglDmaBufPlane0OffsetExt, "EGL_DMA_BUF_PLANE0_OFFSET_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE0_PITCH_EXT == kEglDmaBufPlane0PitchExt, "EGL_DMA_BUF_PLANE0_PITCH_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE1_FD_EXT == kEglDmaBufPlane1FdExt, "EGL_DMA_BUF_PLANE1_FD_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE1_OFFSET_EXT == kEglDmaBufPlane1OffsetExt, "EGL_DMA_BUF_PLANE1_OFFSET_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE1_PITCH_EXT == kEglDmaBufPlane1PitchExt, "EGL_DMA_BUF_PLANE1_PITCH_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE2_FD_EXT == kEglDmaBufPlane2FdExt, "EGL_DMA_BUF_PLANE2_FD_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE2_OFFSET_EXT == kEglDmaBufPlane2OffsetExt, "EGL_DMA_BUF_PLANE2_OFFSET_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE2_PITCH_EXT == kEglDmaBufPlane2PitchExt, "EGL_DMA_BUF_PLANE2_PITCH_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE3_FD_EXT == kEglDmaBufPlane3FdExt, "EGL_DMA_BUF_PLANE3_FD_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE3_OFFSET_EXT == kEglDmaBufPlane3OffsetExt, "EGL_DMA_BUF_PLANE3_OFFSET_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE3_PITCH_EXT == kEglDmaBufPlane3PitchExt, "EGL_DMA_BUF_PLANE3_PITCH_EXT mismatch");
  static_assert(EGL_YUV_COLOR_SPACE_HINT_EXT == kEglYuvColorSpaceHintExt, "EGL_YUV_COLOR_SPACE_HINT_EXT mismatch");
  static_assert(EGL_SAMPLE_RANGE_HINT_EXT == kEglSampleRangeHintExt, "EGL_SAMPLE_RANGE_HINT_EXT mismatch");
  static_assert(EGL_YUV_CHROMA_HORIZONTAL_SITING_HINT_EXT == kEglYuvChromaHorizontalSitingHintExt, "EGL_YUV_CHROMA_HORIZONTAL_SITING_HINT_EXT mismatch");
  static_assert(EGL_YUV_CHROMA_VERTICAL_SITING_HINT_EXT == kEglYuvChromaVerticalSitingHintExt, "EGL_YUV_CHROMA_VERTICAL_SITING_HINT_EXT mismatch");
  static_assert(EGL_ITU_REC601_EXT == kEglItuRec601Ext, "EGL_ITU_REC601_EXT mismatch");
  static_assert(EGL_ITU_REC709_EXT == kEglItuRec709Ext, "EGL_ITU_REC709_EXT mismatch");
  static_assert(EGL_ITU_REC2020_EXT == kEglItuRec2020Ext, "EGL_ITU_REC2020_EXT mismatch");
  static_assert(EGL_YUV_FULL_RANGE_EXT == kEglYuvFullRangeExt, "EGL_YUV_FULL_RANGE_EXT mismatch");
  static_assert(EGL_YUV_NARROW_RANGE_EXT == kEglYuvNarrowRangeExt, "EGL_YUV_NARROW_RANGE_EXT mismatch");
  static_assert(EGL_YUV_CHROMA_SITING_0_EXT == kEglYuvChromaSiting0Ext, "EGL_YUV_CHROMA_SITING_0_EXT mismatch");
  static_assert(EGL_YUV_CHROMA_SITING_0_5_EXT == kEglYuvChromaSiting05Ext, "EGL_YUV_CHROMA_SITING_0_5_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT == kEglDmaBufPlane0ModifierLoExt, "EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT == kEglDmaBufPlane0ModifierHiExt, "EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT == kEglDmaBufPlane1ModifierLoExt, "EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT == kEglDmaBufPlane1ModifierHiExt, "EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT == kEglDmaBufPlane2ModifierLoExt, "EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT == kEglDmaBufPlane2ModifierHiExt, "EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT == kEglDmaBufPlane3ModifierLoExt, "EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT mismatch");
  static_assert(EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT == kEglDmaBufPlane3ModifierHiExt, "EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT mismatch");
#endif

  /**
   * @brief Cross-platform classification of a VA-API / DRM PRIME surface format.
   */
  enum class LinuxVaapiFormatKind {
    Unsupported,  ///< Format cannot be imported as a composed NV12/P010 EGL image.
    NV12,  ///< 8-bit bi-planar 4:2:0 (`DRM_FORMAT_NV12`).
    P010,  ///< 10-bit bi-planar 4:2:0 (`DRM_FORMAT_P010`).
  };

  /**
   * @brief Cross-platform YCbCr color space matrix hint for `EGL_YUV_COLOR_SPACE_HINT_EXT`.
   */
  enum class LinuxVaapiYuvColorSpace {
    Unspecified,  ///< Omit color space hint and let EGL use its default.
    BT601,  ///< `EGL_ITU_REC601_EXT`.
    BT709,  ///< `EGL_ITU_REC709_EXT`.
    BT2020,  ///< `EGL_ITU_REC2020_EXT`.
  };

  /**
   * @brief YUV sampling hints attached to composed `DRM_FORMAT_NV12`/`P010` EGL images.
   */
  struct LinuxVaapiYuvHints {
    LinuxVaapiYuvColorSpace color_space = LinuxVaapiYuvColorSpace::BT709;  ///< YCbCr matrix hint.
    bool full_range = false;  ///< `true` for `EGL_YUV_FULL_RANGE_EXT`, `false` for narrow range.
    bool has_chroma_siting = false;  ///< `true` when chroma siting hints should be emitted.
    bool chroma_h_center = false;  ///< `false` = `0.0`, `true` = `0.5`.
    bool chroma_v_center = true;  ///< `false` = `0.0`, `true` = `0.5`.
  };

  /**
   * @brief Single plane inside a composed multi-plane DRM PRIME surface descriptor.
   */
  struct LinuxVaapiComposedPlane {
    int fd = -1;  ///< Borrowed DMA-BUF file descriptor (closed by `ScopedDrmFd` after import).
    uint32_t offset = 0;  ///< Byte offset within the backing object.
    uint32_t pitch = 0;  ///< Row stride in bytes.
    uint64_t modifier = kDrmFormatModInvalid;  ///< DRM format modifier (`kDrmFormatModInvalid` if absent).
  };

  /**
   * @brief Composed multi-plane DRM PRIME surface ready for `eglCreateImageKHR` -> `GL_TEXTURE_EXTERNAL_OES`.
   */
  struct LinuxVaapiComposedSurface {
    static constexpr size_t kMaxPlanes = 4;  ///< Maximum EGL DMA-BUF planes supported by `EGL_EXT_image_dma_buf_import`.

    uint32_t fourcc = 0;  ///< Composite DRM FourCC (`kDrmFormatNV12` or `kDrmFormatP010`).
    int width = 0;  ///< Even coded surface width in pixels.
    int height = 0;  ///< Even coded surface height in pixels.
    uint32_t num_planes = 0;  ///< Active plane count in `[2, kMaxPlanes]` (2 for NV12/P010, 3+ with DCC aux).
    std::array<LinuxVaapiComposedPlane, kMaxPlanes> planes {};  ///< Ordered plane descriptors.
  };

  /**
   * @brief Single exported plane from a separate-layer VA-API descriptor.
   */
  struct LinuxVaapiLayerPlane {
    int fd = -1;  ///< Borrowed DMA-BUF file descriptor.
    uint32_t offset = 0;  ///< Byte offset within the backing object.
    uint32_t pitch = 0;  ///< Row stride in bytes.
    uint32_t drm_format = 0;  ///< Single-plane DRM FourCC (`R8`, `GR88`, `R16`, `GR1616`).
    uint64_t modifier = kDrmFormatModInvalid;  ///< DRM format modifier (`kDrmFormatModInvalid` if absent).
  };

  /**
   * @brief Classification of `VADRMPRIMESurfaceDescriptor` layer layouts returned by libva/Mesa.
   */
  enum class LinuxVaapiExportLayout {
    Unsupported,  ///< Layout cannot be flattened into a composed NV12/P010 EGL image.
    ComposedSingleLayer,  ///< `num_layers == 1` with 2-4 planes on layer 0.
    SeparateTwoLayers,  ///< `num_layers == 2` with one plane on each layer (Y, UV).
  };

  /**
   * @brief Source crop rectangle when a VA-API surface's coded dimensions exceed display dimensions.
   */
  struct LinuxVaapiCropRect {
    int x = 0;  ///< Source X offset in pixels.
    int y = 0;  ///< Source Y offset in pixels.
    int w = 0;  ///< Active display width in pixels.
    int h = 0;  ///< Active display height in pixels.
    bool needs_crop = false;  ///< `true` when `w < coded_w` or `h < coded_h`.
  };

  /**
   * @brief Cross-platform VA-API codec probe category matching FFmpeg `AVCodecID`.
   */
  enum class LinuxVaapiCodecKind {
    Unknown,  ///< Unsupported codec.
    H264,  ///< H.264 / AVC.
    HEVC,  ///< HEVC / H.265 8-bit Main.
    HEVC10,  ///< HEVC / H.265 10-bit Main10.
    AV1,  ///< AV1 Profile 0.
  };

  /**
   * @brief Default POSIX `close()` wrapper used by `ScopedDrmFd`.
   *
   * @param fd File descriptor to close (ignored if `< 0`).
   */
  void close_posix_fd(int fd);

  /**
   * @brief Move-only RAII wrapper guaranteeing exported DRM PRIME DMA-BUF FDs are always closed.
   *
   * @tparam CloseFn Callable accepting `int fd`.
   */
  template <typename CloseFn>
  class BasicScopedFd {
  public:
    /**
     * @brief Construct an empty descriptor wrapper or take ownership of `fd`.
     *
     * @param fd File descriptor to own (`-1` for empty).
     * @param closer Cleanup callable invoked when closing a valid descriptor.
     */
    explicit BasicScopedFd(int fd = -1, CloseFn closer = CloseFn {}):
        fd_(fd),
        closer_(std::move(closer)) {
    }

    /**
     * @brief Destroy the wrapper, closing the owned FD if valid.
     */
    ~BasicScopedFd() {
      reset();
    }

    BasicScopedFd(const BasicScopedFd &) = delete;
    BasicScopedFd &operator=(const BasicScopedFd &) = delete;

    /**
     * @brief Move-construct, transferring FD ownership and leaving `other` empty.
     */
    BasicScopedFd(BasicScopedFd &&other) noexcept:
        fd_(std::exchange(other.fd_, -1)),
        closer_(std::move(other.closer_)) {
    }

    /**
     * @brief Move-assign, closing any previously owned FD before taking ownership from `other`.
     */
    BasicScopedFd &operator=(BasicScopedFd &&other) noexcept {
      if (this == &other) {
        return *this;
      }
      reset();
      fd_ = std::exchange(other.fd_, -1);
      closer_ = std::move(other.closer_);
      return *this;
    }

    /**
     * @brief Report whether this wrapper currently owns a valid FD (`>= 0`).
     */
    bool valid() const {
      return fd_ >= 0;
    }

    /**
     * @brief Return the underlying FD without releasing ownership.
     */
    int get() const {
      return fd_;
    }

    /**
     * @brief Relinquish ownership and return the underlying FD without closing it.
     */
    int release() {
      return std::exchange(fd_, -1);
    }

    /**
     * @brief Close the currently owned FD (if valid) and replace it with `next_fd`.
     *
     * @param next_fd New descriptor to own (defaults to `-1`).
     */
    void reset(int next_fd = -1) {
      const int old_fd = std::exchange(fd_, next_fd);
      if (old_fd >= 0) {
        closer_(old_fd);
      }
    }

  private:
    int fd_ = -1;  ///< Owned file descriptor (`-1` when empty).
    CloseFn closer_;  ///< Cleanup callable invoked on reset/destruction.
  };

  /**
   * @brief Function-pointer closer struct for production POSIX DMA-BUF FDs.
   */
  struct PosixFdCloser {
    /**
     * @brief Invoke `close_posix_fd(fd)`.
     */
    void operator()(int fd) const {
      close_posix_fd(fd);
    }
  };

  /// Production RAII guard for exported Linux DRM PRIME DMA-BUF file descriptors.
  using ScopedDrmFd = BasicScopedFd<PosixFdCloser>;

  /**
   * @brief Classify a composite DRM PRIME surface FourCC (`NV12` / `P010`).
   *
   * @param drm_fourcc Raw DRM FourCC from `VADRMPRIMESurfaceDescriptor::fourcc`.
   * @return Matching `LinuxVaapiFormatKind` (`Unsupported` otherwise).
   */
  LinuxVaapiFormatKind classify_drm_fourcc(uint32_t drm_fourcc);

  /**
   * @brief Compute a source crop rectangle when a hardware surface exceeds display dimensions.
   *
   * @param display_w Active display width in pixels.
   * @param display_h Active display height in pixels.
   * @param coded_w Backing hardware surface width in pixels.
   * @param coded_h Backing hardware surface height in pixels.
   * @return Computed crop rectangle and `needs_crop` flag.
   */
  LinuxVaapiCropRect compute_vaapi_crop_rect(int display_w, int display_h, int coded_w, int coded_h);

  /**
   * @brief Classify a libva DRM PRIME layer layout for composed NV12/P010 EGL import.
   *
   * @param num_layers `VADRMPRIMESurfaceDescriptor::num_layers`.
   * @param layer0_num_planes `VADRMPRIMESurfaceDescriptor::layers[0].num_planes`.
   * @param layer1_num_planes `VADRMPRIMESurfaceDescriptor::layers[1].num_planes` (`0` if only one layer).
   * @return Layout classification.
   */
  LinuxVaapiExportLayout classify_drm_prime_export_layout(
    uint32_t num_layers,
    uint32_t layer0_num_planes,
    uint32_t layer1_num_planes
  );

  /**
   * @brief Validate a composed multi-plane DRM PRIME surface before `eglCreateImageKHR`.
   *
   * @param surface Composed surface descriptor.
   * @param coded_w Expected even coded surface width in pixels.
   * @param coded_h Expected even coded surface height in pixels.
   * @param error_out Optional output receiving a concise validation failure message.
   * @return `true` when the surface can be imported as a composed NV12/P010 EGLImage.
   */
  bool validate_composed_vaapi_surface(
    const LinuxVaapiComposedSurface &surface,
    int coded_w,
    int coded_h,
    std::string *error_out = nullptr
  );

  /**
   * @brief Flatten a separate-layer (Y `R8`/`R16` + UV `GR88`/`GR1616`) export into a composed surface.
   *
   * @param surface_fourcc Composite surface FourCC (`kDrmFormatNV12` or `kDrmFormatP010`).
   * @param coded_w Even coded surface width in pixels.
   * @param coded_h Even coded surface height in pixels.
   * @param y_layer Exported Y plane descriptor.
   * @param uv_layer Exported UV plane descriptor.
   * @param out Receives the composed two-plane surface on success.
   * @param error_out Optional output receiving a concise validation failure message.
   * @return `true` when the separate layers are valid and `out` was populated.
   */
  bool compose_separate_layers_surface(
    uint32_t surface_fourcc,
    int coded_w,
    int coded_h,
    const LinuxVaapiLayerPlane &y_layer,
    const LinuxVaapiLayerPlane &uv_layer,
    LinuxVaapiComposedSurface &out,
    std::string *error_out = nullptr
  );

  /**
   * @brief Build a `EGL_NONE`-terminated attribute list for `eglCreateImageKHR(EGL_LINUX_DMA_BUF_EXT)`.
   *
   * Emits plane attributes for every active plane, modifier attributes for every plane when
   * `include_modifier` is `true` and the surface carries a valid modifier, plus YUV colorspace,
   * range, and optional chroma-siting hints.
   *
   * @param surface Validated composed DMA-BUF surface descriptor.
   * @param hints YUV matrix/range/chroma-siting hints.
   * @param include_modifier Whether EGL driver advertises `EGL_EXT_image_dma_buf_import_modifiers`.
   * @param attribs_out Receives the generated attribute list.
   */
  void build_egl_dmabuf_attribs(
    const LinuxVaapiComposedSurface &surface,
    const LinuxVaapiYuvHints &hints,
    bool include_modifier,
    std::vector<intptr_t> &attribs_out
  );

  /**
   * @brief Map an SDL3 YCbCr colorspace into EGL DMA-BUF import hints.
   *
   * @param colorspace Colorspace selected by `select_video_colorspace()`.
   * @return Populated `LinuxVaapiYuvHints`.
   */
  LinuxVaapiYuvHints make_vaapi_yuv_hints(SDL_Colorspace colorspace);

  /**
   * @brief Report whether a space-separated extension list contains the exact extension token.
   *
   * @param extensions Extension string (e.g. `EGL_EXTENSIONS`), or `nullptr`.
   * @param name Exact extension name to find.
   * @return `true` if the exact token is present.
   */
  bool has_extension_name(const char *extensions, const char *name);

  /**
   * @brief Parse the `SIDELANTERN_DISABLE_VAAPI_ZEROCOPY` environment toggle value.
   *
   * @param env_value Raw environment value, or `nullptr`.
   * @return `true` for `1`, `true`, `yes`, or `on` (case-insensitive, surrounding whitespace ignored).
   */
  bool vaapi_zerocopy_disabled_by_env(const char *env_value);

  /**
   * @brief Configure `SDL_HINT_VIDEO_FORCE_EGL=1` at default priority when VA-API zero-copy is enabled.
   *
   * Steam Deck Game Mode runs under XWayland/Gamescope where SDL3 otherwise defaults to GLX,
   * preventing EGL DMA-BUF zero-copy import. Using `SDL_HINT_DEFAULT` preserves any explicit
   * user `SDL_VIDEO_FORCE_EGL` environment override (for example `SDL_VIDEO_FORCE_EGL=0`).
   *
   * @param disable_vaapi_zerocopy_env Raw `SIDELANTERN_DISABLE_VAAPI_ZEROCOPY` value, or `nullptr`.
   * @return `true` if `SDL_SetHintWithPriority(SDL_HINT_VIDEO_FORCE_EGL, "1", SDL_HINT_DEFAULT)` applied.
   */
  bool apply_linux_vaapi_egl_hint(const char *disable_vaapi_zerocopy_env);

  /**
   * @brief Report whether a null-terminated SDL renderer texture-format list contains `target`.
   *
   * @param formats Null-terminated list from `SDL_PROP_RENDERER_TEXTURE_FORMATS_POINTER`.
   * @param target Pixel format to search for.
   * @return `true` if present.
   */
  bool pixel_format_list_contains(const SDL_PixelFormat *formats, SDL_PixelFormat target);

  /**
   * @brief Return whether a numeric `VAProfile` enum value decodes `codec`.
   *
   * Uses stable VA-API profile integer values (verified via `static_assert` on Linux):
   * H.264 (`5, 6, 7, 13, 14, 15`), HEVC Main (`17`), HEVC Main10 (`18`), AV1 Profile 0 (`32`).
   *
   * @param codec Target codec kind.
   * @param va_profile Numeric `VAProfile` value returned by `vaQueryConfigProfiles()`.
   * @return `true` when `va_profile` supports hardware decode for `codec`.
   */
  bool vaapi_profile_matches_codec(LinuxVaapiCodecKind codec, int va_profile);

  /**
   * @brief Pure 3-slot ownership tracker retaining presented and previous in-flight VA-API frames.
   *
   * Ensures FFmpeg's decoder pool never recycles a VA-API surface currently displayed or still
   * being sampled by GLES2 after `SDL_RenderPresent()`.
   */
  class LinuxVaapiSlotRing {
  public:
    static constexpr size_t kSlotCount = 3;  ///< Fixed ring depth (presented + previous + writable/pending).
    static constexpr int kInvalidSlot = -1;  ///< Sentinel indicating no assigned slot.

    /**
     * @brief Select a writable slot that is neither `presented_slot()` nor `previous_slot()`.
     *
     * @param generation_out Receives the fresh monotonic generation token for this slot.
     * @return Slot index in `[0, kSlotCount)`.
     */
    int acquire_write_slot(uint64_t &generation_out);

    /**
     * @brief Mark a previously acquired slot as the latest pending frame.
     *
     * @param slot_index Slot index returned by `acquire_write_slot()`.
     * @param generation Matching generation token.
     * @return `true` if slot/generation matched and became pending.
     */
    bool publish_write_slot(int slot_index, uint64_t generation);

    /**
     * @brief Promote a published slot to `presented_slot()`, retiring the prior `previous_slot()`.
     *
     * @param slot_index Slot index to consume.
     * @param generation Expected generation token.
     * @return `true` if current and promoted; `false` if stale.
     */
    bool consume_slot(int slot_index, uint64_t generation);

    /**
     * @brief Clear all slot indices while keeping generation tokens monotonic.
     */
    void reset();

    /**
     * @brief Return the currently presented slot index, or `kInvalidSlot`.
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
      return slot_index >= 0 && slot_index < static_cast<int>(kSlotCount) && generation > 0 &&
             generations_[static_cast<size_t>(slot_index)] == generation;
    }

    int presented_slot_ = kInvalidSlot;  ///< Slot currently bound and displayed.
    int previous_slot_ = kInvalidSlot;  ///< Previous slot kept alive while GPU finishes reading.
    int pending_slot_ = kInvalidSlot;  ///< Latest published slot waiting for consumption.
    int last_write_slot_ = kInvalidSlot;  ///< Last acquired write slot for round-robin selection.
    std::array<uint64_t, kSlotCount> generations_ {};  ///< Monotonic generation token per slot.
    uint64_t next_generation_ = 1;  ///< Next generation token (never reset).
  };

#if defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI)
  /**
   * @brief Probe the default Linux VA-API DRM device (`/dev/dri/renderD128`) for decode support.
   *
   * Results are cached per process. Cleanly returns `false` for AV1 on AMD Van Gogh RDNA2
   * while returning `true` for H.264 and HEVC (Main / Main10).
   *
   * @param codec Target codec kind.
   * @return `true` if a `VAEntrypointVLD` profile matching `codec` is supported.
   */
  bool linux_vaapi_probe_codec_support(LinuxVaapiCodecKind codec);
#endif

#if defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF)
  /**
   * @brief Result of importing a VA-API `AVFrame` as a zero-copy SDL3 `opengles2` texture.
   */
  struct LinuxVaapiAcquireResult {
    SDL_Texture *texture = nullptr;  ///< Valid cached `SDL_Texture *` owned by the presenter, or `nullptr`.
    std::string error;  ///< Diagnostic message when `texture == nullptr`.
  };

  /**
   * @brief Exports VA-API decoded frames via `DRM_PRIME_2`, imports a composed NV12/P010 EGLImage,
   *        and binds it to a `GL_TEXTURE_EXTERNAL_OES` wrapped in SDL3 `opengles2`.
   */
  class LinuxVaapiPresenter {
  public:
    /**
     * @brief Construct an uninitialized Linux VA-API zero-copy presenter.
     */
    LinuxVaapiPresenter() = default;

    /**
     * @brief Destroy the presenter, releasing all textures, GL images, and retained AVFrames.
     */
    ~LinuxVaapiPresenter();

    LinuxVaapiPresenter(const LinuxVaapiPresenter &) = delete;
    LinuxVaapiPresenter &operator=(const LinuxVaapiPresenter &) = delete;

    /**
     * @brief Verify SDL3 uses `opengles2` with external-OES support and resolve EGL entry points.
     *
     * Must be invoked on the main thread while `renderer` has its EGL context active.
     *
     * @param renderer Active SDL3 renderer.
     * @param error_out Receives a diagnostic message on failure.
     * @return `true` when EGL DMA-BUF external-OES zero-copy is ready, `false` to fall back to CPU transfer.
     */
    bool initialize(SDL_Renderer *renderer, std::string &error_out);

    /**
     * @brief Report whether the presenter is initialized and ready for DMA-BUF import.
     */
    bool is_ready() const {
      return ready_;
    }

    /**
     * @brief Export `vaapi_frame`, import a composed EGLImage, and return a wrapped `SDL_Texture *`.
     *
     * Uses `VA_EXPORT_SURFACE_COMPOSED_LAYERS` (with separate-layer flattening fallback), binds the
     * composed `DRM_FORMAT_NV12`/`P010` EGLImage to `GL_TEXTURE_EXTERNAL_OES`, and wraps that
     * texture as `SDL_PIXELFORMAT_EXTERNAL_OES`. Must be called on the main thread while SDL3's
     * `opengles2` context is current. Always closes every exported DRM PRIME FD immediately after
     * `eglCreateImageKHR`.
     *
     * @param renderer Active SDL3 `opengles2` renderer.
     * @param vaapi_frame Decoded `AV_PIX_FMT_VAAPI` frame (internally ref-counted by the 3-slot ring).
     * @param coded_w Even coded surface width in pixels.
     * @param coded_h Even coded surface height in pixels.
     * @param format Target `FramePixelFormat` (`NV12` or `P010`).
     * @param colorspace Target SDL3 YCbCr colorspace (mapped to EGL YUV matrix/range hints).
     * @return Acquisition result containing the wrapped `SDL_Texture *` or error description.
     */
    LinuxVaapiAcquireResult acquire_sdl_texture(
      SDL_Renderer *renderer,
      const AVFrame *vaapi_frame,
      int coded_w,
      int coded_h,
      FramePixelFormat format,
      SDL_Colorspace colorspace
    );

    /**
     * @brief Destroy all cached `SDL_Texture *` wrappers strictly before `SDL_DestroyRenderer()`.
     */
    void destroy_sdl_textures();

    /**
     * @brief Release all GL textures, EGL images, and retained `AVFrame` handles.
     */
    void shutdown();

  private:
    struct TextureSlot {
      AVFrame *retained_frame = nullptr;  ///< Ref-counted VA-API surface kept alive while GPU samples it.
      EGLImageKHR image = EGL_NO_IMAGE_KHR;  ///< Imported composed NV12/P010 EGL image.
      GLuint external_tex = 0;  ///< Owned `GL_TEXTURE_EXTERNAL_OES` texture bound to `image`.
      SDL_Texture *sdl_texture = nullptr;  ///< Wrapped SDL3 `opengles2` `EXTERNAL_OES` texture referencing `external_tex`.
      int tex_w = 0;  ///< Width used when creating `sdl_texture`.
      int tex_h = 0;  ///< Height used when creating `sdl_texture`.
      FramePixelFormat tex_format = static_cast<FramePixelFormat>(0);  ///< Format used for `sdl_texture`.
      SDL_Colorspace tex_colorspace = SDL_COLORSPACE_UNKNOWN;  ///< Colorspace used for `sdl_texture`.
    };

    void release_slot_resources(TextureSlot &slot);

    bool ready_ = false;  ///< `true` once EGL display, extensions, and procs are resolved.
    bool has_modifier_ext_ = false;  ///< `true` if `EGL_EXT_image_dma_buf_import_modifiers` is supported.
    bool logged_first_import_ = false;  ///< Rate-limits one-time successful import diagnostics.
    EGLDisplay egl_display_ = EGL_NO_DISPLAY;  ///< Active EGL display borrowed from SDL3.
    PFNEGLCREATEIMAGEKHRPROC create_image_khr_ = nullptr;  ///< Resolved `eglCreateImageKHR`.
    PFNEGLDESTROYIMAGEKHRPROC destroy_image_khr_ = nullptr;  ///< Resolved `eglDestroyImageKHR`.
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_target_tex_2d_ = nullptr;  ///< Resolved `glEGLImageTargetTexture2DOES`.
    LinuxVaapiSlotRing ring_;  ///< 3-slot retention ring matching GPU in-flight depth.
    std::array<TextureSlot, LinuxVaapiSlotRing::kSlotCount> slots_ {};  ///< Cached per-slot GL/EGL/AVFrame state.
  };
#endif  // defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF)

}  // namespace sidelantern::player
