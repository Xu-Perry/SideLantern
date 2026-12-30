/**
 * @file player/src/linux_vaapi_presenter.cpp
 * @brief Linux VA-API DMA-BUF validation, retention ring, runtime probe, and EGL/GLES2 presenter.
 */
#include "linux_vaapi_presenter.h"

#include "video_decoder.h"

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

  bool is_valid_drm_prime_layer_layout(
    uint32_t num_layers,
    uint32_t layer0_num_planes,
    uint32_t layer1_num_planes
  ) {
    return num_layers == 2 && layer0_num_planes == 1 && layer1_num_planes == 1;
  }

  bool validate_drm_prime_planes(
    const LinuxVaapiDrmPlane &y_plane,
    const LinuxVaapiDrmPlane &uv_plane,
    uint32_t surface_fourcc,
    int coded_w,
    int coded_h,
    std::string *error_out
  ) {
    const auto set_err = [&](const char *msg) {
      if (error_out != nullptr) {
        *error_out = msg;
      }
      return false;
    };

    const LinuxVaapiFormatKind kind = classify_drm_fourcc(surface_fourcc);
    if (kind == LinuxVaapiFormatKind::Unsupported) {
      return set_err("unsupported DRM PRIME surface format");
    }
    if (coded_w <= 0 || coded_h <= 0 || (coded_w & 1) != 0 || (coded_h & 1) != 0) {
      return set_err("coded surface dimensions must be positive even integers");
    }
    if (y_plane.fd < 0 || uv_plane.fd < 0) {
      return set_err("invalid negative DMA-BUF file descriptor");
    }
    if (y_plane.pitch == 0 || uv_plane.pitch == 0) {
      return set_err("DMA-BUF plane pitch must be positive");
    }
    if (y_plane.width <= 0 || y_plane.height <= 0 || uv_plane.width <= 0 || uv_plane.height <= 0) {
      return set_err("DMA-BUF plane dimensions must be positive");
    }

    const uint32_t expected_y = (kind == LinuxVaapiFormatKind::P010) ? kDrmFormatR16 : kDrmFormatR8;
    const uint32_t expected_uv = (kind == LinuxVaapiFormatKind::P010) ? kDrmFormatGR1616 : kDrmFormatGR88;
    if (y_plane.drm_format != expected_y || uv_plane.drm_format != expected_uv) {
      return set_err("DRM PRIME layer FourCC does not match expected Y/UV plane format");
    }
    if (y_plane.width < coded_w || y_plane.height < coded_h) {
      return set_err("Y plane smaller than coded surface dimensions");
    }
    if (uv_plane.width < (coded_w / 2) || uv_plane.height < (coded_h / 2)) {
      return set_err("UV plane smaller than half coded surface dimensions");
    }
    return true;
  }

  void build_egl_dmabuf_attribs(
    const LinuxVaapiDrmPlane &plane,
    bool include_modifier,
    std::vector<intptr_t> &attribs_out
  ) {
    attribs_out.clear();
    attribs_out.reserve(17);
    attribs_out.push_back(kEglWidth);
    attribs_out.push_back(static_cast<intptr_t>(plane.width));
    attribs_out.push_back(kEglHeight);
    attribs_out.push_back(static_cast<intptr_t>(plane.height));
    attribs_out.push_back(kEglLinuxDrmFourccExt);
    attribs_out.push_back(static_cast<intptr_t>(plane.drm_format));
    attribs_out.push_back(kEglDmaBufPlane0FdExt);
    attribs_out.push_back(static_cast<intptr_t>(plane.fd));
    attribs_out.push_back(kEglDmaBufPlane0OffsetExt);
    attribs_out.push_back(static_cast<intptr_t>(plane.offset));
    attribs_out.push_back(kEglDmaBufPlane0PitchExt);
    attribs_out.push_back(static_cast<intptr_t>(plane.pitch));
    if (include_modifier && plane.modifier != kDrmFormatModInvalid) {
      attribs_out.push_back(kEglDmaBufPlane0ModifierLoExt);
      attribs_out.push_back(static_cast<intptr_t>(plane.modifier & 0xFFFFFFFFULL));
      attribs_out.push_back(kEglDmaBufPlane0ModifierHiExt);
      attribs_out.push_back(static_cast<intptr_t>((plane.modifier >> 32U) & 0xFFFFFFFFULL));
    }
    attribs_out.push_back(kEglNone);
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
          drm_fd = std::move(candidate_fd);
          dpy = candidate_dpy;
          major = cand_major;
          minor = cand_minor;
          break;
        }
        if (dpy == nullptr) {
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
          "[vaapi] probed v%d.%d decode support: h264=%s hevc=%s hevc10=%s av1=%s\n",
          major,
          minor,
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

    const char *exts = eglQueryString(dpy, EGL_EXTENSIONS);
    if (exts == nullptr || std::strstr(exts, "EGL_EXT_image_dma_buf_import") == nullptr) {
      error_out = "EGL_EXT_image_dma_buf_import extension not available";
      return false;
    }
    has_modifier_ext_ = (std::strstr(exts, "EGL_EXT_image_dma_buf_import_modifiers") != nullptr);

    create_image_khr_ = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
    destroy_image_khr_ = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
    image_target_tex_2d_ =
      reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    if (create_image_khr_ == nullptr || destroy_image_khr_ == nullptr || image_target_tex_2d_ == nullptr) {
      error_out = "missing EGL DMA-BUF extension entry points";
      create_image_khr_ = nullptr;
      destroy_image_khr_ = nullptr;
      image_target_tex_2d_ = nullptr;
      return false;
    }

    egl_display_ = dpy;
    ready_ = true;
    std::fprintf(
      stderr,
      "[vaapi] EGL DMA-BUF zero-copy initialized (modifiers=%s)\n",
      has_modifier_ext_ ? "yes" : "no"
    );
    std::fflush(stderr);
    return true;
  }

  void LinuxVaapiPresenter::release_slot_resources(TextureSlot &slot) {
    if (slot.sdl_texture != nullptr) {
      SDL_DestroyTexture(slot.sdl_texture);
      slot.sdl_texture = nullptr;
    }
    if (slot.y_tex != 0) {
      glDeleteTextures(1, &slot.y_tex);
      slot.y_tex = 0;
    }
    if (slot.uv_tex != 0) {
      glDeleteTextures(1, &slot.uv_tex);
      slot.uv_tex = 0;
    }
    if (destroy_image_khr_ != nullptr && egl_display_ != EGL_NO_DISPLAY) {
      if (slot.y_image != EGL_NO_IMAGE_KHR) {
        destroy_image_khr_(egl_display_, slot.y_image);
        slot.y_image = EGL_NO_IMAGE_KHR;
      }
      if (slot.uv_image != EGL_NO_IMAGE_KHR) {
        destroy_image_khr_(egl_display_, slot.uv_image);
        slot.uv_image = EGL_NO_IMAGE_KHR;
      }
    } else {
      slot.y_image = EGL_NO_IMAGE_KHR;
      slot.uv_image = EGL_NO_IMAGE_KHR;
    }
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
    const VAStatus va_status = vaExportSurfaceHandle(
      va_ctx->display,
      surface_id,
      VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
      VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_SEPARATE_LAYERS,
      &prime
    );
    if (va_status != VA_STATUS_SUCCESS) {
      result.error = std::string("vaExportSurfaceHandle failed: ") + vaErrorStr(va_status);
      return result;
    }

    // Wrap every exported object FD immediately so no early return can leak FDs.
    std::array<ScopedDrmFd, 4> owned_fds;
    const uint32_t obj_count = std::min<uint32_t>(prime.num_objects, static_cast<uint32_t>(owned_fds.size()));
    for (uint32_t i = 0; i < obj_count; ++i) {
      owned_fds[i].reset(prime.objects[i].fd);
    }

    if (!is_valid_drm_prime_layer_layout(prime.num_layers, prime.layers[0].num_planes, prime.layers[1].num_planes)) {
      result.error = "expected 2 single-plane layers from vaExportSurfaceHandle";
      return result;
    }

    const uint32_t obj0 = prime.layers[0].object_index[0];
    const uint32_t obj1 = prime.layers[1].object_index[0];
    if (obj0 >= obj_count || obj1 >= obj_count) {
      result.error = "DRM PRIME object index out of range";
      return result;
    }

    const int eff_w = (coded_w > 0 ? coded_w : static_cast<int>(prime.width)) & ~1;
    const int eff_h = (coded_h > 0 ? coded_h : static_cast<int>(prime.height)) & ~1;

    LinuxVaapiDrmPlane y_plane;
    y_plane.fd = owned_fds[obj0].get();
    y_plane.offset = prime.layers[0].offset[0];
    y_plane.pitch = prime.layers[0].pitch[0];
    y_plane.width = eff_w;
    y_plane.height = eff_h;
    y_plane.drm_format = prime.layers[0].drm_format;
    y_plane.modifier = prime.objects[obj0].drm_format_modifier;

    LinuxVaapiDrmPlane uv_plane;
    uv_plane.fd = owned_fds[obj1].get();
    uv_plane.offset = prime.layers[1].offset[0];
    uv_plane.pitch = prime.layers[1].pitch[0];
    uv_plane.width = eff_w / 2;
    uv_plane.height = eff_h / 2;
    uv_plane.drm_format = prime.layers[1].drm_format;
    uv_plane.modifier = prime.objects[obj1].drm_format_modifier;

    std::string validate_err;
    if (!validate_drm_prime_planes(y_plane, uv_plane, prime.fourcc, eff_w, eff_h, &validate_err)) {
      result.error = validate_err;
      return result;
    }

    std::vector<intptr_t> y_attrs_i;
    std::vector<intptr_t> uv_attrs_i;
    build_egl_dmabuf_attribs(y_plane, has_modifier_ext_, y_attrs_i);
    build_egl_dmabuf_attribs(uv_plane, has_modifier_ext_, uv_attrs_i);

    std::vector<EGLint> y_attrs(y_attrs_i.size());
    std::vector<EGLint> uv_attrs(uv_attrs_i.size());
    for (size_t i = 0; i < y_attrs_i.size(); ++i) {
      y_attrs[i] = static_cast<EGLint>(y_attrs_i[i]);
    }
    for (size_t i = 0; i < uv_attrs_i.size(); ++i) {
      uv_attrs[i] = static_cast<EGLint>(uv_attrs_i[i]);
    }

    EGLImageKHR y_img = create_image_khr_(egl_display_, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, y_attrs.data());
    if (y_img == EGL_NO_IMAGE_KHR) {
      result.error = "eglCreateImageKHR failed for Y plane";
      return result;
    }
    EGLImageKHR uv_img = create_image_khr_(egl_display_, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, uv_attrs.data());
    if (uv_img == EGL_NO_IMAGE_KHR) {
      destroy_image_khr_(egl_display_, y_img);
      result.error = "eglCreateImageKHR failed for UV plane";
      return result;
    }

    // Exported DMA-BUF FDs can now be closed automatically when `owned_fds` leaves scope.
    uint64_t gen = 0;
    const int slot_idx = ring_.acquire_write_slot(gen);
    TextureSlot &slot = slots_[static_cast<size_t>(slot_idx)];
    release_slot_resources(slot);

    // Clear any stale GL error before importing DMA-BUF EGL images into GLES2 textures.
    while (glGetError() != GL_NO_ERROR) {}

    slot.y_image = y_img;
    slot.uv_image = uv_img;

    glGenTextures(1, &slot.y_tex);
    glBindTexture(GL_TEXTURE_2D, slot.y_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    image_target_tex_2d_(GL_TEXTURE_2D, y_img);
    const GLenum y_gl_err = glGetError();
    if (y_gl_err != GL_NO_ERROR) {
      glBindTexture(GL_TEXTURE_2D, 0);
      release_slot_resources(slot);
      result.error = "glEGLImageTargetTexture2DOES failed for Y plane (glError=" + std::to_string(y_gl_err) + ")";
      return result;
    }

    glGenTextures(1, &slot.uv_tex);
    glBindTexture(GL_TEXTURE_2D, slot.uv_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    image_target_tex_2d_(GL_TEXTURE_2D, uv_img);
    const GLenum uv_gl_err = glGetError();
    glBindTexture(GL_TEXTURE_2D, 0);
    if (uv_gl_err != GL_NO_ERROR) {
      release_slot_resources(slot);
      result.error = "glEGLImageTargetTexture2DOES failed for UV plane (glError=" + std::to_string(uv_gl_err) + ")";
      return result;
    }

    const SDL_PixelFormat sdl_fmt = (format == FramePixelFormat::P010) ? SDL_PIXELFORMAT_P010 : SDL_PIXELFORMAT_NV12;
    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props != 0) {
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, static_cast<Sint64>(sdl_fmt));
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, eff_w);
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, eff_h);
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, static_cast<Sint64>(colorspace));
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_OPENGLES2_TEXTURE_NUMBER, static_cast<Sint64>(slot.y_tex));
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_OPENGLES2_TEXTURE_UV_NUMBER, static_cast<Sint64>(slot.uv_tex));
      slot.sdl_texture = SDL_CreateTextureWithProperties(renderer, props);
      SDL_DestroyProperties(props);
    }

    if (slot.sdl_texture == nullptr) {
      result.error = std::string("SDL_CreateTextureWithProperties(opengles2) failed: ") + SDL_GetError();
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
    ready_ = false;
  }
#endif

}  // namespace sidelantern::player
