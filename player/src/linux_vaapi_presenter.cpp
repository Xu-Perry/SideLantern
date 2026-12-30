/**
 * @file player/src/linux_vaapi_presenter.cpp
 * @brief Linux VA-API DMA-BUF validation, retention ring, runtime probe, and EGL/GLES2 presenter.
 */
#include "linux_vaapi_presenter.h"

#include "video_decoder.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <mutex>

#if defined(__linux__)
  #include <fcntl.h>
  #include <unistd.h>
#elif !defined(_WIN32)
  #include <unistd.h>
#endif

namespace sidelantern::player {

  namespace {

    /**
     * @brief Assign a validation error message when an output pointer is provided.
     *
     * @param error_out Optional destination string.
     * @param msg Static error message.
     * @return Always `false` for compact validation return statements.
     */
    bool set_error(std::string *error_out, const char *msg) {
      if (error_out != nullptr) {
        *error_out = msg;
      }
      return false;
    }

    /**
     * @brief Compare two NUL-terminated ASCII strings case-insensitively.
     *
     * @param lhs Left string.
     * @param rhs Right string.
     * @return `true` when both strings match ignoring ASCII case.
     */
    bool ascii_equals_ignore_case(const char *lhs, const char *rhs) {
      if (lhs == nullptr || rhs == nullptr) {
        return false;
      }
      while (*lhs != '\0' && *rhs != '\0') {
        if (std::tolower(static_cast<unsigned char>(*lhs)) != std::tolower(static_cast<unsigned char>(*rhs))) {
          return false;
        }
        ++lhs;
        ++rhs;
      }
      return *lhs == '\0' && *rhs == '\0';
    }

  }  // namespace

  void close_posix_fd(int fd) {
    if (fd < 0) {
      return;
    }
#if !defined(_WIN32)
    ::close(fd);
#endif
  }

  LinuxVaapiFormatKind classify_drm_fourcc(uint32_t drm_fourcc) {
    if (drm_fourcc == kDrmFormatNV12) {
      return LinuxVaapiFormatKind::NV12;
    }
    if (drm_fourcc == kDrmFormatP010) {
      return LinuxVaapiFormatKind::P010;
    }
    return LinuxVaapiFormatKind::Unsupported;
  }

  LinuxVaapiCropRect compute_vaapi_crop_rect(int display_w, int display_h, int coded_w, int coded_h) {
    LinuxVaapiCropRect rect;
    if (display_w <= 0 || display_h <= 0 || coded_w <= 0 || coded_h <= 0) {
      return rect;
    }
    rect.w = std::min(display_w, coded_w);
    rect.h = std::min(display_h, coded_h);
    rect.needs_crop = (rect.w < coded_w || rect.h < coded_h);
    return rect;
  }

  LinuxVaapiExportLayout classify_drm_prime_export_layout(
    uint32_t num_layers,
    uint32_t layer0_num_planes,
    uint32_t layer1_num_planes
  ) {
    if (num_layers == 1 && layer0_num_planes >= 2 && layer0_num_planes <= LinuxVaapiComposedSurface::kMaxPlanes) {
      return LinuxVaapiExportLayout::ComposedSingleLayer;
    }
    if (num_layers == 2 && layer0_num_planes == 1 && layer1_num_planes == 1) {
      return LinuxVaapiExportLayout::SeparateTwoLayers;
    }
    return LinuxVaapiExportLayout::Unsupported;
  }

  bool validate_composed_vaapi_surface(
    const LinuxVaapiComposedSurface &surface,
    int coded_w,
    int coded_h,
    std::string *error_out
  ) {
    if (classify_drm_fourcc(surface.fourcc) == LinuxVaapiFormatKind::Unsupported) {
      return set_error(error_out, "unsupported DRM PRIME surface format");
    }
    if (coded_w <= 0 || coded_h <= 0 || (coded_w & 1) != 0 || (coded_h & 1) != 0) {
      return set_error(error_out, "coded surface dimensions must be positive even integers");
    }
    if (surface.width <= 0 || surface.height <= 0 || (surface.width & 1) != 0 || (surface.height & 1) != 0) {
      return set_error(error_out, "composed surface dimensions must be positive even integers");
    }
    if (surface.width != coded_w || surface.height != coded_h) {
      return set_error(error_out, "composed surface dimensions do not match coded dimensions");
    }
    if (surface.num_planes < 2 || surface.num_planes > LinuxVaapiComposedSurface::kMaxPlanes) {
      return set_error(error_out, "composed DRM PRIME surface must have between 2 and 4 planes");
    }

    bool has_modifier = false;
    uint64_t uniform_modifier = kDrmFormatModInvalid;
    for (uint32_t i = 0; i < surface.num_planes; ++i) {
      const LinuxVaapiComposedPlane &plane = surface.planes[static_cast<size_t>(i)];
      if (plane.fd < 0) {
        return set_error(error_out, "invalid negative DMA-BUF file descriptor");
      }
      if (plane.pitch == 0) {
        return set_error(error_out, "DMA-BUF plane pitch must be positive");
      }
      if (plane.modifier != kDrmFormatModInvalid) {
        if (!has_modifier) {
          has_modifier = true;
          uniform_modifier = plane.modifier;
        } else if (plane.modifier != uniform_modifier) {
          return set_error(error_out, "DRM PRIME plane modifiers are not uniform");
        }
      }
    }
    if (has_modifier) {
      for (uint32_t i = 0; i < surface.num_planes; ++i) {
        if (surface.planes[static_cast<size_t>(i)].modifier != uniform_modifier) {
          return set_error(error_out, "DRM PRIME plane modifiers are not uniform");
        }
      }
    }
    return true;
  }

  bool compose_separate_layers_surface(
    uint32_t surface_fourcc,
    int coded_w,
    int coded_h,
    const LinuxVaapiLayerPlane &y_layer,
    const LinuxVaapiLayerPlane &uv_layer,
    LinuxVaapiComposedSurface &out,
    std::string *error_out
  ) {
    out = {};
    const LinuxVaapiFormatKind kind = classify_drm_fourcc(surface_fourcc);
    if (kind == LinuxVaapiFormatKind::Unsupported) {
      return set_error(error_out, "unsupported DRM PRIME surface format");
    }
    if (coded_w <= 0 || coded_h <= 0 || (coded_w & 1) != 0 || (coded_h & 1) != 0) {
      return set_error(error_out, "coded surface dimensions must be positive even integers");
    }
    const uint32_t expected_y = (kind == LinuxVaapiFormatKind::P010) ? kDrmFormatR16 : kDrmFormatR8;
    const uint32_t expected_uv = (kind == LinuxVaapiFormatKind::P010) ? kDrmFormatGR1616 : kDrmFormatGR88;
    if (y_layer.drm_format != expected_y || uv_layer.drm_format != expected_uv) {
      return set_error(error_out, "DRM PRIME layer FourCC does not match expected Y/UV plane format");
    }

    LinuxVaapiComposedSurface composed;
    composed.fourcc = surface_fourcc;
    composed.width = coded_w;
    composed.height = coded_h;
    composed.num_planes = 2;
    composed.planes[0] = LinuxVaapiComposedPlane {y_layer.fd, y_layer.offset, y_layer.pitch, y_layer.modifier};
    composed.planes[1] = LinuxVaapiComposedPlane {uv_layer.fd, uv_layer.offset, uv_layer.pitch, uv_layer.modifier};
    if (!validate_composed_vaapi_surface(composed, coded_w, coded_h, error_out)) {
      return false;
    }
    out = composed;
    return true;
  }

  void build_egl_dmabuf_attribs(
    const LinuxVaapiComposedSurface &surface,
    const LinuxVaapiYuvHints &hints,
    bool include_modifier,
    std::vector<intptr_t> &attribs_out
  ) {
    attribs_out.clear();
    attribs_out.reserve(12 + (surface.num_planes * 12) + 8);
    attribs_out.push_back(kEglWidth);
    attribs_out.push_back(static_cast<intptr_t>(surface.width));
    attribs_out.push_back(kEglHeight);
    attribs_out.push_back(static_cast<intptr_t>(surface.height));
    attribs_out.push_back(kEglLinuxDrmFourccExt);
    attribs_out.push_back(static_cast<intptr_t>(surface.fourcc));

    static constexpr std::array<intptr_t, LinuxVaapiComposedSurface::kMaxPlanes> kPlaneFdAttrs {
      kEglDmaBufPlane0FdExt,
      kEglDmaBufPlane1FdExt,
      kEglDmaBufPlane2FdExt,
      kEglDmaBufPlane3FdExt,
    };
    static constexpr std::array<intptr_t, LinuxVaapiComposedSurface::kMaxPlanes> kPlaneOffsetAttrs {
      kEglDmaBufPlane0OffsetExt,
      kEglDmaBufPlane1OffsetExt,
      kEglDmaBufPlane2OffsetExt,
      kEglDmaBufPlane3OffsetExt,
    };
    static constexpr std::array<intptr_t, LinuxVaapiComposedSurface::kMaxPlanes> kPlanePitchAttrs {
      kEglDmaBufPlane0PitchExt,
      kEglDmaBufPlane1PitchExt,
      kEglDmaBufPlane2PitchExt,
      kEglDmaBufPlane3PitchExt,
    };
    static constexpr std::array<intptr_t, LinuxVaapiComposedSurface::kMaxPlanes> kPlaneModifierLoAttrs {
      kEglDmaBufPlane0ModifierLoExt,
      kEglDmaBufPlane1ModifierLoExt,
      kEglDmaBufPlane2ModifierLoExt,
      kEglDmaBufPlane3ModifierLoExt,
    };
    static constexpr std::array<intptr_t, LinuxVaapiComposedSurface::kMaxPlanes> kPlaneModifierHiAttrs {
      kEglDmaBufPlane0ModifierHiExt,
      kEglDmaBufPlane1ModifierHiExt,
      kEglDmaBufPlane2ModifierHiExt,
      kEglDmaBufPlane3ModifierHiExt,
    };

    const uint32_t num_planes = std::min<uint32_t>(surface.num_planes, LinuxVaapiComposedSurface::kMaxPlanes);
    for (uint32_t i = 0; i < num_planes; ++i) {
      const LinuxVaapiComposedPlane &plane = surface.planes[static_cast<size_t>(i)];
      attribs_out.push_back(kPlaneFdAttrs[static_cast<size_t>(i)]);
      attribs_out.push_back(static_cast<intptr_t>(plane.fd));
      attribs_out.push_back(kPlaneOffsetAttrs[static_cast<size_t>(i)]);
      attribs_out.push_back(static_cast<intptr_t>(plane.offset));
      attribs_out.push_back(kPlanePitchAttrs[static_cast<size_t>(i)]);
      attribs_out.push_back(static_cast<intptr_t>(plane.pitch));
    }

    bool emit_modifiers = include_modifier && num_planes > 0 && surface.planes[0].modifier != kDrmFormatModInvalid;
    for (uint32_t i = 1; emit_modifiers && i < num_planes; ++i) {
      if (surface.planes[static_cast<size_t>(i)].modifier != surface.planes[0].modifier) {
        emit_modifiers = false;
      }
    }
    if (emit_modifiers) {
      for (uint32_t i = 0; i < num_planes; ++i) {
        const uint64_t modifier = surface.planes[static_cast<size_t>(i)].modifier;
        attribs_out.push_back(kPlaneModifierLoAttrs[static_cast<size_t>(i)]);
        attribs_out.push_back(static_cast<intptr_t>(modifier & 0xFFFFFFFFULL));
        attribs_out.push_back(kPlaneModifierHiAttrs[static_cast<size_t>(i)]);
        attribs_out.push_back(static_cast<intptr_t>((modifier >> 32U) & 0xFFFFFFFFULL));
      }
    }

    if (hints.color_space != LinuxVaapiYuvColorSpace::Unspecified) {
      intptr_t color_space_attr = kEglItuRec709Ext;
      switch (hints.color_space) {
        case LinuxVaapiYuvColorSpace::BT601:
          color_space_attr = kEglItuRec601Ext;
          break;
        case LinuxVaapiYuvColorSpace::BT709:
          color_space_attr = kEglItuRec709Ext;
          break;
        case LinuxVaapiYuvColorSpace::BT2020:
          color_space_attr = kEglItuRec2020Ext;
          break;
        case LinuxVaapiYuvColorSpace::Unspecified:
          break;
      }
      attribs_out.push_back(kEglYuvColorSpaceHintExt);
      attribs_out.push_back(color_space_attr);
    }
    attribs_out.push_back(kEglSampleRangeHintExt);
    attribs_out.push_back(hints.full_range ? kEglYuvFullRangeExt : kEglYuvNarrowRangeExt);
    if (hints.has_chroma_siting) {
      attribs_out.push_back(kEglYuvChromaHorizontalSitingHintExt);
      attribs_out.push_back(hints.chroma_h_center ? kEglYuvChromaSiting05Ext : kEglYuvChromaSiting0Ext);
      attribs_out.push_back(kEglYuvChromaVerticalSitingHintExt);
      attribs_out.push_back(hints.chroma_v_center ? kEglYuvChromaSiting05Ext : kEglYuvChromaSiting0Ext);
    }
    attribs_out.push_back(kEglNone);
  }

  LinuxVaapiYuvHints make_vaapi_yuv_hints(SDL_Colorspace colorspace) {
    LinuxVaapiYuvHints hints;
    hints.full_range = SDL_ISCOLORSPACE_FULL_RANGE(colorspace);
    const SDL_MatrixCoefficients matrix = SDL_COLORSPACEMATRIX(colorspace);
    if (SDL_ISCOLORSPACE_MATRIX_BT601(colorspace)) {
      hints.color_space = LinuxVaapiYuvColorSpace::BT601;
    } else if (SDL_ISCOLORSPACE_MATRIX_BT709(colorspace)) {
      hints.color_space = LinuxVaapiYuvColorSpace::BT709;
    } else if (SDL_ISCOLORSPACE_MATRIX_BT2020_NCL(colorspace) || matrix == SDL_MATRIX_COEFFICIENTS_BT2020_CL) {
      hints.color_space = LinuxVaapiYuvColorSpace::BT2020;
    } else {
      hints.color_space = LinuxVaapiYuvColorSpace::Unspecified;
    }
    switch (SDL_COLORSPACECHROMA(colorspace)) {
      case SDL_CHROMA_LOCATION_LEFT:
        hints.has_chroma_siting = true;
        hints.chroma_h_center = false;
        hints.chroma_v_center = true;
        break;
      case SDL_CHROMA_LOCATION_CENTER:
        hints.has_chroma_siting = true;
        hints.chroma_h_center = true;
        hints.chroma_v_center = true;
        break;
      case SDL_CHROMA_LOCATION_TOPLEFT:
        hints.has_chroma_siting = true;
        hints.chroma_h_center = false;
        hints.chroma_v_center = false;
        break;
      case SDL_CHROMA_LOCATION_NONE:
        hints.has_chroma_siting = false;
        break;
    }
    return hints;
  }

  bool has_extension_name(const char *extensions, const char *name) {
    if (extensions == nullptr || name == nullptr || name[0] == '\0') {
      return false;
    }
    const size_t name_len = std::strlen(name);
    const char *cursor = extensions;
    while ((cursor = std::strstr(cursor, name)) != nullptr) {
      const bool start_ok = (cursor == extensions || cursor[-1] == ' ');
      const char *end = cursor + name_len;
      const bool end_ok = (*end == '\0' || *end == ' ');
      if (start_ok && end_ok) {
        return true;
      }
      cursor = end;
    }
    return false;
  }

  bool vaapi_zerocopy_disabled_by_env(const char *env_value) {
    if (env_value == nullptr) {
      return false;
    }
    while (*env_value != '\0' && std::isspace(static_cast<unsigned char>(*env_value))) {
      ++env_value;
    }
    const char *end = env_value + std::strlen(env_value);
    while (end > env_value && std::isspace(static_cast<unsigned char>(end[-1]))) {
      --end;
    }
    const size_t len = static_cast<size_t>(end - env_value);
    if (len == 0) {
      return false;
    }
    const std::string normalized(env_value, len);
    return ascii_equals_ignore_case(normalized.c_str(), "1") ||
           ascii_equals_ignore_case(normalized.c_str(), "true") ||
           ascii_equals_ignore_case(normalized.c_str(), "yes") ||
           ascii_equals_ignore_case(normalized.c_str(), "on");
  }

  bool apply_linux_vaapi_egl_hint(const char *disable_vaapi_zerocopy_env) {
    if (vaapi_zerocopy_disabled_by_env(disable_vaapi_zerocopy_env)) {
      return false;
    }
    return SDL_SetHintWithPriority(SDL_HINT_VIDEO_FORCE_EGL, "1", SDL_HINT_DEFAULT);
  }

  bool pixel_format_list_contains(const SDL_PixelFormat *formats, SDL_PixelFormat target) {
    if (formats == nullptr) {
      return false;
    }
    for (size_t i = 0; formats[i] != SDL_PIXELFORMAT_UNKNOWN; ++i) {
      if (formats[i] == target) {
        return true;
      }
    }
    return false;
  }

  bool vaapi_profile_matches_codec(LinuxVaapiCodecKind codec, int va_profile) {
    switch (codec) {
      case LinuxVaapiCodecKind::H264:
        // VAProfileH264Baseline(5), Main(6), High(7), ConstrainedBaseline(13), MultiviewHigh(14), StereoHigh(15).
        return va_profile == 6 || va_profile == 7 || va_profile == 13 || va_profile == 5;
      case LinuxVaapiCodecKind::HEVC:
        // VAProfileHEVCMain(17) or Main10(18).
        return va_profile == 17 || va_profile == 18;
      case LinuxVaapiCodecKind::HEVC10:
        // VAProfileHEVCMain10(18).
        return va_profile == 18;
      case LinuxVaapiCodecKind::AV1:
        // VAProfileAV1Profile0(32).
        return va_profile == 32;
      case LinuxVaapiCodecKind::Unknown:
        return false;
    }
    return false;
  }

  int LinuxVaapiSlotRing::acquire_write_slot(uint64_t &generation_out) {
    int chosen = kInvalidSlot;
    for (size_t offset = 1; offset <= kSlotCount; ++offset) {
      const size_t base = static_cast<size_t>(last_write_slot_ < 0 ? static_cast<int>(kSlotCount - 1) : last_write_slot_);
      const int candidate = static_cast<int>((base + offset) % kSlotCount);
      if (candidate != presented_slot_ && candidate != previous_slot_ && candidate != pending_slot_) {
        chosen = candidate;
        break;
      }
    }
    if (chosen == kInvalidSlot && pending_slot_ >= 0 && pending_slot_ != presented_slot_ && pending_slot_ != previous_slot_) {
      chosen = pending_slot_;
    }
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

  bool LinuxVaapiSlotRing::publish_write_slot(int slot_index, uint64_t generation) {
    if (!is_valid_match(slot_index, generation)) {
      return false;
    }
    pending_slot_ = slot_index;
    return true;
  }

  bool LinuxVaapiSlotRing::consume_slot(int slot_index, uint64_t generation) {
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

  void LinuxVaapiSlotRing::reset() {
    presented_slot_ = kInvalidSlot;
    previous_slot_ = kInvalidSlot;
    pending_slot_ = kInvalidSlot;
    last_write_slot_ = kInvalidSlot;
    generations_.fill(0);
  }

#if defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI)
  static_assert(static_cast<int>(VAProfileH264Main) == 6, "VAProfileH264Main mismatch");
  static_assert(static_cast<int>(VAProfileH264High) == 7, "VAProfileH264High mismatch");
  static_assert(static_cast<int>(VAProfileH264ConstrainedBaseline) == 13, "VAProfileH264ConstrainedBaseline mismatch");
  static_assert(static_cast<int>(VAProfileHEVCMain) == 17, "VAProfileHEVCMain mismatch");
  static_assert(static_cast<int>(VAProfileHEVCMain10) == 18, "VAProfileHEVCMain10 mismatch");
  #if VA_CHECK_VERSION(1, 8, 0)
  static_assert(static_cast<int>(VAProfileAV1Profile0) == 32, "VAProfileAV1Profile0 mismatch");
  #endif

  namespace {

    struct VaapiCodecProbeCache {
      bool initialized = false;
      bool h264 = false;
      bool hevc = false;
      bool hevc10 = false;
      bool av1 = false;
    };

    const VaapiCodecProbeCache &probe_default_vaapi_device() {
      static std::once_flag once;
      static VaapiCodecProbeCache cache;
      std::call_once(once, []() {
        cache.initialized = true;
        static constexpr const char *kRenderNodes[] = {
          "/dev/dri/renderD128",
          "/dev/dri/renderD129",
        };
        ScopedDrmFd drm_fd;
        VADisplay dpy = nullptr;
        int major = 0;
        int minor = 0;
        std::string device_node;
        std::string vendor;
        for (const char *node : kRenderNodes) {
          const int fd = ::open(node, O_RDWR | O_CLOEXEC);
          if (fd < 0) {
            continue;
          }
          ScopedDrmFd candidate_fd(fd);
          VADisplay candidate_dpy = vaGetDisplayDRM(candidate_fd.get());
          if (candidate_dpy == nullptr) {
            continue;
          }
          int cand_major = 0;
          int cand_minor = 0;
          if (vaInitialize(candidate_dpy, &cand_major, &cand_minor) != VA_STATUS_SUCCESS) {
            vaTerminate(candidate_dpy);
            continue;
          }
          const char *vendor_str = vaQueryVendorString(candidate_dpy);
          drm_fd = std::move(candidate_fd);
          dpy = candidate_dpy;
          major = cand_major;
          minor = cand_minor;
          device_node = node;
          vendor = vendor_str != nullptr ? vendor_str : "unknown";
          break;
        }
        if (dpy == nullptr) {
          std::fprintf(stderr, "[vaapi] no VA-API DRM device available (renderD128/renderD129)\n");
          std::fflush(stderr);
          return;
        }

        const int max_profiles = vaMaxNumProfiles(dpy);
        const int max_entrypoints = vaMaxNumEntrypoints(dpy);
        if (max_profiles > 0 && max_entrypoints > 0) {
          std::vector<VAProfile> profiles(static_cast<size_t>(max_profiles));
          int num_profiles = 0;
          if (vaQueryConfigProfiles(dpy, profiles.data(), &num_profiles) == VA_STATUS_SUCCESS && num_profiles > 0) {
            std::vector<VAEntrypoint> entrypoints(static_cast<size_t>(max_entrypoints));
            for (int i = 0; i < num_profiles; ++i) {
              int num_ep = 0;
              if (vaQueryConfigEntrypoints(dpy, profiles[static_cast<size_t>(i)], entrypoints.data(), &num_ep) != VA_STATUS_SUCCESS) {
                continue;
              }
              bool has_vld = false;
              for (int j = 0; j < num_ep; ++j) {
                if (entrypoints[static_cast<size_t>(j)] == VAEntrypointVLD) {
                  has_vld = true;
                  break;
                }
              }
              if (!has_vld) {
                continue;
              }
              const int prof = static_cast<int>(profiles[static_cast<size_t>(i)]);
              if (vaapi_profile_matches_codec(LinuxVaapiCodecKind::H264, prof)) {
                cache.h264 = true;
              }
              if (vaapi_profile_matches_codec(LinuxVaapiCodecKind::HEVC, prof)) {
                cache.hevc = true;
              }
              if (vaapi_profile_matches_codec(LinuxVaapiCodecKind::HEVC10, prof)) {
                cache.hevc10 = true;
              }
              if (vaapi_profile_matches_codec(LinuxVaapiCodecKind::AV1, prof)) {
                cache.av1 = true;
              }
            }
          }
        }

        vaTerminate(dpy);
        std::fprintf(
          stderr,
          "[vaapi] probed %s v%d.%d vendor=\"%s\" decode support: h264=%s hevc=%s hevc10=%s av1=%s\n",
          device_node.c_str(),
          major,
          minor,
          vendor.c_str(),
          cache.h264 ? "yes" : "no",
          cache.hevc ? "yes" : "no",
          cache.hevc10 ? "yes" : "no",
          cache.av1 ? "yes" : "no"
        );
        std::fflush(stderr);
      });
      return cache;
    }

  }  // namespace

  bool linux_vaapi_probe_codec_support(LinuxVaapiCodecKind codec) {
    const auto &cache = probe_default_vaapi_device();
    switch (codec) {
      case LinuxVaapiCodecKind::H264:
        return cache.h264;
      case LinuxVaapiCodecKind::HEVC:
        return cache.hevc;
      case LinuxVaapiCodecKind::HEVC10:
        return cache.hevc10;
      case LinuxVaapiCodecKind::AV1:
        return cache.av1;
      case LinuxVaapiCodecKind::Unknown:
        return false;
    }
    return false;
  }
#endif

#if defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF)
  namespace {

    /**
     * @brief Close every exported DRM PRIME object FD before retrying or discarding a descriptor.
     *
     * @param prime Descriptor whose object FDs are still unwrapped.
     */
    void close_unwrapped_descriptor_fds(VADRMPRIMESurfaceDescriptor &prime) {
      const uint32_t count = std::min<uint32_t>(prime.num_objects, 4);
      for (uint32_t i = 0; i < count; ++i) {
        close_posix_fd(prime.objects[i].fd);
        prime.objects[i].fd = -1;
      }
      prime.num_objects = 0;
    }

    /**
     * @brief Format an EGL or GL error enum as a compact hexadecimal string.
     *
     * @param label Prefix label.
     * @param code Error code.
     * @return Formatted diagnostic string.
     */
    std::string format_api_error(const char *label, int code) {
      char buf[64] = {};
      std::snprintf(buf, sizeof(buf), "%s=0x%04X", label, static_cast<unsigned int>(code));
      return buf;
    }

    /**
     * @brief Return a readable label for an export layout classification.
     *
     * @param layout Layout classification.
     * @return Static label.
     */
    const char *vaapi_layout_label(LinuxVaapiExportLayout layout) {
      switch (layout) {
        case LinuxVaapiExportLayout::ComposedSingleLayer:
          return "composed-single-layer";
        case LinuxVaapiExportLayout::SeparateTwoLayers:
          return "separate-two-layers";
        case LinuxVaapiExportLayout::Unsupported:
          return "unsupported";
      }
      return "unsupported";
    }

    /**
     * @brief Return a readable label for a VA-API YUV color space hint.
     *
     * @param color_space Color space hint enum.
     * @return Static label.
     */
    const char *vaapi_color_space_label(LinuxVaapiYuvColorSpace color_space) {
      switch (color_space) {
        case LinuxVaapiYuvColorSpace::BT601:
          return "bt601";
        case LinuxVaapiYuvColorSpace::BT709:
          return "bt709";
        case LinuxVaapiYuvColorSpace::BT2020:
          return "bt2020";
        case LinuxVaapiYuvColorSpace::Unspecified:
          return "unspecified";
      }
      return "unspecified";
    }

  }  // namespace

  LinuxVaapiPresenter::~LinuxVaapiPresenter() {
    destroy_sdl_textures();
    shutdown();
  }

  bool LinuxVaapiPresenter::initialize(SDL_Renderer *renderer, std::string &error_out) {
    destroy_sdl_textures();
    shutdown();

    if (renderer == nullptr) {
      error_out = "SDL renderer is null";
      return false;
    }
    const char *name = SDL_GetRendererName(renderer);
    if (name == nullptr || std::strcmp(name, "opengles2") != 0) {
      error_out = std::string("SDL renderer is not opengles2 (got ") + (name != nullptr ? name : "null") + ")";
      return false;
    }

    EGLDisplay dpy = eglGetCurrentDisplay();
    if (dpy == EGL_NO_DISPLAY) {
      error_out = "eglGetCurrentDisplay() returned EGL_NO_DISPLAY";
      return false;
    }
    if (eglGetCurrentContext() == EGL_NO_CONTEXT) {
      error_out = "eglGetCurrentContext() returned EGL_NO_CONTEXT";
      return false;
    }

    const char *exts = eglQueryString(dpy, EGL_EXTENSIONS);
    if (!has_extension_name(exts, "EGL_EXT_image_dma_buf_import")) {
      error_out = "EGL_EXT_image_dma_buf_import extension not available";
      return false;
    }
    has_modifier_ext_ = has_extension_name(exts, "EGL_EXT_image_dma_buf_import_modifiers");

    create_image_khr_ = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
    destroy_image_khr_ = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
    image_target_tex_2d_ =
      reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    if (image_target_tex_2d_ == nullptr) {
      image_target_tex_2d_ = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(SDL_GL_GetProcAddress("glEGLImageTargetTexture2DOES"));
    }
    if (create_image_khr_ == nullptr || destroy_image_khr_ == nullptr || image_target_tex_2d_ == nullptr) {
      error_out = "missing EGL DMA-BUF extension entry points";
      create_image_khr_ = nullptr;
      destroy_image_khr_ = nullptr;
      image_target_tex_2d_ = nullptr;
      return false;
    }

    if (!SDL_GL_ExtensionSupported("GL_OES_EGL_image_external")) {
      error_out = "GL_OES_EGL_image_external is not supported by the active GLES2 context";
      create_image_khr_ = nullptr;
      destroy_image_khr_ = nullptr;
      image_target_tex_2d_ = nullptr;
      return false;
    }

    const SDL_PropertiesID renderer_props = SDL_GetRendererProperties(renderer);
    const auto *texture_formats = static_cast<const SDL_PixelFormat *>(
      SDL_GetPointerProperty(renderer_props, SDL_PROP_RENDERER_TEXTURE_FORMATS_POINTER, nullptr)
    );
    if (!pixel_format_list_contains(texture_formats, SDL_PIXELFORMAT_EXTERNAL_OES)) {
      error_out = "SDL opengles2 renderer does not expose SDL_PIXELFORMAT_EXTERNAL_OES";
      create_image_khr_ = nullptr;
      destroy_image_khr_ = nullptr;
      image_target_tex_2d_ = nullptr;
      return false;
    }

    egl_display_ = dpy;
    ready_ = true;
    logged_first_import_ = false;

    const char *egl_vendor = eglQueryString(dpy, EGL_VENDOR);
    const char *egl_version = eglQueryString(dpy, EGL_VERSION);
    const auto *gl_renderer = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    const auto *gl_version = reinterpret_cast<const char *>(glGetString(GL_VERSION));
    std::fprintf(
      stderr,
      "[vaapi] EGL DMA-BUF zero-copy initialized: target=GL_TEXTURE_EXTERNAL_OES formats=NV12/P010 "
      "modifiers=%s sdl_external_oes=yes egl_vendor=\"%s\" egl_version=\"%s\" gl_renderer=\"%s\" gl_version=\"%s\"\n",
      has_modifier_ext_ ? "yes" : "no",
      egl_vendor != nullptr ? egl_vendor : "unknown",
      egl_version != nullptr ? egl_version : "unknown",
      gl_renderer != nullptr ? gl_renderer : "unknown",
      gl_version != nullptr ? gl_version : "unknown"
    );
    std::fflush(stderr);
    return true;
  }

  void LinuxVaapiPresenter::release_slot_resources(TextureSlot &slot) {
    if (slot.sdl_texture != nullptr) {
      SDL_DestroyTexture(slot.sdl_texture);
      slot.sdl_texture = nullptr;
    }
    if (slot.external_tex != 0) {
      glDeleteTextures(1, &slot.external_tex);
      slot.external_tex = 0;
    }
    if (destroy_image_khr_ != nullptr && egl_display_ != EGL_NO_DISPLAY && slot.image != EGL_NO_IMAGE_KHR) {
      destroy_image_khr_(egl_display_, slot.image);
    }
    slot.image = EGL_NO_IMAGE_KHR;
    if (slot.retained_frame != nullptr) {
      av_frame_free(&slot.retained_frame);
    }
    slot.tex_w = 0;
    slot.tex_h = 0;
    slot.tex_format = static_cast<FramePixelFormat>(0);
    slot.tex_colorspace = SDL_COLORSPACE_UNKNOWN;
  }

  LinuxVaapiAcquireResult LinuxVaapiPresenter::acquire_sdl_texture(
    SDL_Renderer *renderer,
    const AVFrame *vaapi_frame,
    int coded_w,
    int coded_h,
    FramePixelFormat format,
    SDL_Colorspace colorspace
  ) {
    LinuxVaapiAcquireResult result;
    if (!ready_ || renderer == nullptr) {
      result.error = "LinuxVaapiPresenter not initialized";
      return result;
    }
    if (vaapi_frame == nullptr || vaapi_frame->format != AV_PIX_FMT_VAAPI || vaapi_frame->hw_frames_ctx == nullptr) {
      result.error = "frame is not AV_PIX_FMT_VAAPI";
      return result;
    }

    const auto *hw_frames = reinterpret_cast<const AVHWFramesContext *>(vaapi_frame->hw_frames_ctx->data);
    if (hw_frames == nullptr || hw_frames->device_ctx == nullptr || hw_frames->device_ctx->hwctx == nullptr) {
      result.error = "missing AVVAAPIDeviceContext";
      return result;
    }
    const auto *va_ctx = static_cast<const AVVAAPIDeviceContext *>(hw_frames->device_ctx->hwctx);
    const VASurfaceID surface_id = static_cast<VASurfaceID>(reinterpret_cast<uintptr_t>(vaapi_frame->data[3]));
    if (va_ctx->display == nullptr || surface_id == VA_INVALID_SURFACE) {
      result.error = "invalid VADisplay or VASurfaceID";
      return result;
    }

    VADRMPRIMESurfaceDescriptor prime {};
    VAStatus va_status = vaExportSurfaceHandle(
      va_ctx->display,
      surface_id,
      VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
      VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_COMPOSED_LAYERS,
      &prime
    );
    LinuxVaapiExportLayout layout = LinuxVaapiExportLayout::Unsupported;
    if (va_status == VA_STATUS_SUCCESS) {
      layout = classify_drm_prime_export_layout(
        prime.num_layers,
        prime.layers[0].num_planes,
        prime.num_layers > 1 ? prime.layers[1].num_planes : 0
      );
      if (layout == LinuxVaapiExportLayout::Unsupported) {
        close_unwrapped_descriptor_fds(prime);
        prime = VADRMPRIMESurfaceDescriptor {};
        va_status = vaExportSurfaceHandle(
          va_ctx->display,
          surface_id,
          VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
          VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_SEPARATE_LAYERS,
          &prime
        );
      }
    } else {
      prime = VADRMPRIMESurfaceDescriptor {};
      va_status = vaExportSurfaceHandle(
        va_ctx->display,
        surface_id,
        VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
        VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_SEPARATE_LAYERS,
        &prime
      );
    }
    if (va_status != VA_STATUS_SUCCESS) {
      result.error = std::string("vaExportSurfaceHandle failed: ") + vaErrorStr(va_status);
      return result;
    }
    layout = classify_drm_prime_export_layout(
      prime.num_layers,
      prime.layers[0].num_planes,
      prime.num_layers > 1 ? prime.layers[1].num_planes : 0
    );
    if (layout == LinuxVaapiExportLayout::Unsupported) {
      const std::string err = "unsupported DRM PRIME export layout (layers=" + std::to_string(prime.num_layers) +
                              " layer0_planes=" + std::to_string(prime.layers[0].num_planes) +
                              " layer1_planes=" + std::to_string(prime.num_layers > 1 ? prime.layers[1].num_planes : 0) + ")";
      close_unwrapped_descriptor_fds(prime);
      result.error = err;
      return result;
    }

    // Wrap every exported object FD immediately so no early return can leak FDs.
    std::array<ScopedDrmFd, 4> owned_fds;
    const uint32_t obj_count = std::min<uint32_t>(prime.num_objects, static_cast<uint32_t>(owned_fds.size()));
    for (uint32_t i = 0; i < obj_count; ++i) {
      owned_fds[i].reset(prime.objects[i].fd);
    }

    const int eff_w = (coded_w > 0 ? coded_w : static_cast<int>(prime.width)) & ~1;
    const int eff_h = (coded_h > 0 ? coded_h : static_cast<int>(prime.height)) & ~1;
    if (eff_w <= 0 || eff_h <= 0) {
      result.error = "invalid coded surface dimensions";
      return result;
    }

    LinuxVaapiComposedSurface composed;
    if (layout == LinuxVaapiExportLayout::ComposedSingleLayer) {
      const uint32_t planes = prime.layers[0].num_planes;
      if (planes < 2 || planes > LinuxVaapiComposedSurface::kMaxPlanes) {
        result.error = "composed DRM PRIME layer plane count out of range";
        return result;
      }
      composed.fourcc = prime.fourcc;
      composed.width = eff_w;
      composed.height = eff_h;
      composed.num_planes = planes;
      for (uint32_t i = 0; i < planes; ++i) {
        const uint32_t obj = prime.layers[0].object_index[i];
        if (obj >= obj_count) {
          result.error = "DRM PRIME object index out of range";
          return result;
        }
        LinuxVaapiComposedPlane &plane = composed.planes[static_cast<size_t>(i)];
        plane.fd = owned_fds[obj].get();
        plane.offset = prime.layers[0].offset[i];
        plane.pitch = prime.layers[0].pitch[i];
        plane.modifier = prime.objects[obj].drm_format_modifier;
      }
    } else {
      const uint32_t obj0 = prime.layers[0].object_index[0];
      const uint32_t obj1 = prime.layers[1].object_index[0];
      if (obj0 >= obj_count || obj1 >= obj_count) {
        result.error = "DRM PRIME object index out of range";
        return result;
      }
      LinuxVaapiLayerPlane y_layer;
      y_layer.fd = owned_fds[obj0].get();
      y_layer.offset = prime.layers[0].offset[0];
      y_layer.pitch = prime.layers[0].pitch[0];
      y_layer.drm_format = prime.layers[0].drm_format;
      y_layer.modifier = prime.objects[obj0].drm_format_modifier;

      LinuxVaapiLayerPlane uv_layer;
      uv_layer.fd = owned_fds[obj1].get();
      uv_layer.offset = prime.layers[1].offset[0];
      uv_layer.pitch = prime.layers[1].pitch[0];
      uv_layer.drm_format = prime.layers[1].drm_format;
      uv_layer.modifier = prime.objects[obj1].drm_format_modifier;

      std::string compose_err;
      if (!compose_separate_layers_surface(prime.fourcc, eff_w, eff_h, y_layer, uv_layer, composed, &compose_err)) {
        result.error = compose_err;
        return result;
      }
    }

    const LinuxVaapiFormatKind surface_kind = classify_drm_fourcc(composed.fourcc);
    const bool format_matches =
      (format == FramePixelFormat::NV12 && surface_kind == LinuxVaapiFormatKind::NV12) ||
      (format == FramePixelFormat::P010 && surface_kind == LinuxVaapiFormatKind::P010);
    if (!format_matches) {
      result.error = "DRM PRIME surface format does not match decoded frame pixel format";
      return result;
    }

    std::string validate_err;
    if (!validate_composed_vaapi_surface(composed, eff_w, eff_h, &validate_err)) {
      result.error = validate_err;
      return result;
    }

    const LinuxVaapiYuvHints hints = make_vaapi_yuv_hints(colorspace);
    std::vector<intptr_t> attrs_i;
    build_egl_dmabuf_attribs(composed, hints, has_modifier_ext_, attrs_i);
    std::vector<EGLint> attrs(attrs_i.size());
    for (size_t i = 0; i < attrs_i.size(); ++i) {
      attrs[i] = static_cast<EGLint>(attrs_i[i]);
    }

    while (eglGetError() != EGL_SUCCESS) {}
    EGLImageKHR image = create_image_khr_(egl_display_, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attrs.data());
    if (image == EGL_NO_IMAGE_KHR) {
      const EGLint egl_err = eglGetError();
      result.error = std::string("eglCreateImageKHR(EGL_LINUX_DMA_BUF_EXT) failed for composed DRM_PRIME surface (") +
                     format_api_error("eglError", egl_err) + ")";
      return result;
    }

    // Exported DMA-BUF FDs can now be closed automatically when `owned_fds` leaves scope.
    uint64_t gen = 0;
    const int slot_idx = ring_.acquire_write_slot(gen);
    TextureSlot &slot = slots_[static_cast<size_t>(slot_idx)];
    release_slot_resources(slot);
    slot.image = image;

    // Clear any stale GL error before importing the composed EGLImage into GL_TEXTURE_EXTERNAL_OES.
    while (glGetError() != GL_NO_ERROR) {}

    glGenTextures(1, &slot.external_tex);
    if (slot.external_tex == 0) {
      const GLenum gl_err = glGetError();
      result.error = std::string("glGenTextures failed for GL_TEXTURE_EXTERNAL_OES (") +
                     format_api_error("glError", gl_err) + ")";
      release_slot_resources(slot);
      return result;
    }
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, slot.external_tex);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    image_target_tex_2d_(GL_TEXTURE_EXTERNAL_OES, image);
    const GLenum gl_err = glGetError();
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, 0);
    if (gl_err != GL_NO_ERROR) {
      result.error = std::string("glEGLImageTargetTexture2DOES(GL_TEXTURE_EXTERNAL_OES) failed (") +
                     format_api_error("glError", gl_err) + ")";
      release_slot_resources(slot);
      return result;
    }

    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props != 0) {
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, static_cast<Sint64>(SDL_PIXELFORMAT_EXTERNAL_OES));
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, eff_w);
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, eff_h);
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, static_cast<Sint64>(SDL_COLORSPACE_SRGB));
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_OPENGLES2_TEXTURE_NUMBER, static_cast<Sint64>(slot.external_tex));
      slot.sdl_texture = SDL_CreateTextureWithProperties(renderer, props);
      SDL_DestroyProperties(props);
    }

    if (slot.sdl_texture == nullptr) {
      result.error = std::string("SDL_CreateTextureWithProperties(opengles2 EXTERNAL_OES) failed: ") + SDL_GetError();
      release_slot_resources(slot);
      return result;
    }

    AVFrame *cloned_frame = av_frame_clone(vaapi_frame);
    if (cloned_frame == nullptr) {
      result.error = "av_frame_clone failed while retaining VA-API frame";
      release_slot_resources(slot);
      return result;
    }

    SDL_SetTextureScaleMode(slot.sdl_texture, SDL_SCALEMODE_LINEAR);
    slot.retained_frame = cloned_frame;
    slot.tex_w = eff_w;
    slot.tex_h = eff_h;
    slot.tex_format = format;
    slot.tex_colorspace = colorspace;

    ring_.publish_write_slot(slot_idx, gen);
    ring_.consume_slot(slot_idx, gen);

    if (!logged_first_import_) {
      logged_first_import_ = true;
      uint64_t modifier = composed.planes[0].modifier;
      std::fprintf(
        stderr,
        "[vaapi] frame import ok: source_layout=%s fourcc=%s %dx%d planes=%u "
        "plane0[fd=%d off=%u pitch=%u mod=0x%llx] plane1[fd=%d off=%u pitch=%u mod=0x%llx] "
        "modifier_attr=%s hints[matrix=%s range=%s chroma_siting=%s] target=GL_TEXTURE_EXTERNAL_OES\n",
        vaapi_layout_label(layout),
        surface_kind == LinuxVaapiFormatKind::P010 ? "P010" : "NV12",
        eff_w,
        eff_h,
        composed.num_planes,
        composed.planes[0].fd,
        composed.planes[0].offset,
        composed.planes[0].pitch,
        static_cast<unsigned long long>(modifier),
        composed.planes[1].fd,
        composed.planes[1].offset,
        composed.planes[1].pitch,
        static_cast<unsigned long long>(composed.planes[1].modifier),
        (has_modifier_ext_ && modifier != kDrmFormatModInvalid) ? "yes" : "no",
        vaapi_color_space_label(hints.color_space),
        hints.full_range ? "full" : "limited",
        hints.has_chroma_siting ? "yes" : "no"
      );
      std::fflush(stderr);
    }

    result.texture = slot.sdl_texture;
    return result;
  }

  void LinuxVaapiPresenter::destroy_sdl_textures() {
    for (auto &slot : slots_) {
      if (slot.sdl_texture != nullptr) {
        SDL_DestroyTexture(slot.sdl_texture);
        slot.sdl_texture = nullptr;
      }
    }
  }

  void LinuxVaapiPresenter::shutdown() {
    for (auto &slot : slots_) {
      release_slot_resources(slot);
    }
    ring_.reset();
    create_image_khr_ = nullptr;
    destroy_image_khr_ = nullptr;
    image_target_tex_2d_ = nullptr;
    egl_display_ = EGL_NO_DISPLAY;
    has_modifier_ext_ = false;
    logged_first_import_ = false;
    ready_ = false;
  }
#endif

}  // namespace sidelantern::player
