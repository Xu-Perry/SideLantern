/**
 * @file player/src/windows_d3d11_presenter.cpp
 * @brief Windows D3D11VA shared-device zero-copy GPU texture ring and SDL3 D3D11 presenter.
 */
#if defined(_WIN32)

  #include "windows_d3d11_presenter.h"

  #include "video_decoder.h"

  #include <cstdio>
  #include <cstring>
  #include <sstream>

namespace sidelantern::player {

  namespace {

    /**
     * @brief Format a Windows `HRESULT` as a concise hexadecimal string for diagnostics.
     */
    std::string format_hresult(HRESULT hr) {
      char buf[32] = {};
      std::snprintf(buf, sizeof(buf), "0x%08lX", static_cast<unsigned long>(hr));
      return std::string(buf);
    }

    /**
     * @brief Format an FFmpeg negative error code as a readable diagnostic string.
     */
    std::string ffmpeg_err_str(int errnum) {
      char buf[AV_ERROR_MAX_STRING_SIZE] = {};
      av_strerror(errnum, buf, sizeof(buf));
      return std::string(buf);
    }

  }  // namespace

  WindowsD3D11Presenter::~WindowsD3D11Presenter() {
    destroy_sdl_textures();
    shutdown();
  }

  void WindowsD3D11Presenter::d3d11_lock_enter(void *lock_ctx) {
    auto *mt = static_cast<ID3D11Multithread *>(lock_ctx);
    if (mt != nullptr) {
      mt->Enter();
    }
  }

  void WindowsD3D11Presenter::d3d11_lock_leave(void *lock_ctx) {
    auto *mt = static_cast<ID3D11Multithread *>(lock_ctx);
    if (mt != nullptr) {
      mt->Leave();
    }
  }

  bool WindowsD3D11Presenter::initialize(SDL_Renderer *renderer, std::string &error_out) {
    shutdown();

    if (renderer == nullptr) {
      error_out = "renderer is null";
      return false;
    }

    const char *renderer_name = SDL_GetRendererName(renderer);
    if (renderer_name == nullptr || std::strcmp(renderer_name, "direct3d11") != 0) {
      error_out = std::string("SDL3 renderer is '") + (renderer_name != nullptr ? renderer_name : "unknown") + "', not direct3d11";
      return false;
    }

    const SDL_PropertiesID rprops = SDL_GetRendererProperties(renderer);
    if (rprops == 0) {
      error_out = std::string("SDL_GetRendererProperties failed: ") + SDL_GetError();
      return false;
    }

    auto *raw_device = static_cast<ID3D11Device *>(
      SDL_GetPointerProperty(rprops, SDL_PROP_RENDERER_D3D11_DEVICE_POINTER, nullptr)
    );
    if (raw_device == nullptr) {
      error_out = "SDL_PROP_RENDERER_D3D11_DEVICE_POINTER returned null";
      return false;
    }

    ID3D11Multithread *mt = nullptr;
    HRESULT hr = raw_device->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void **>(&mt));
    if (FAILED(hr) || mt == nullptr) {
      error_out = "QueryInterface(ID3D11Multithread) failed: " + format_hresult(hr);
      return false;
    }
    mt->SetMultithreadProtected(TRUE);
    if (!mt->GetMultithreadProtected()) {
      mt->Release();
      error_out = "ID3D11Multithread::SetMultithreadProtected(TRUE) did not take effect (device created single-threaded?)";
      return false;
    }

    ID3D11DeviceContext *ctx = nullptr;
    raw_device->GetImmediateContext(&ctx);
    if (ctx == nullptr) {
      mt->Release();
      error_out = "ID3D11Device::GetImmediateContext returned null";
      return false;
    }

    AVBufferRef *hw_ctx = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
    if (hw_ctx == nullptr) {
      ctx->Release();
      mt->Release();
      error_out = "av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA) failed";
      return false;
    }

    auto *device_ctx = reinterpret_cast<AVHWDeviceContext *>(hw_ctx->data);
    auto *d3d11_ctx = static_cast<AVD3D11VADeviceContext *>(device_ctx->hwctx);
    // FFmpeg's d3d11va_device_free() always releases device and device_context.
    raw_device->AddRef();
    d3d11_ctx->device = raw_device;
    ctx->AddRef();
    d3d11_ctx->device_context = ctx;
    // Both FFmpeg's decode-thread locks and SDL3's main-thread D3D11 calls share the same
    // recursive ID3D11Multithread critical section, preventing races and lock-order deadlocks.
    d3d11_ctx->lock = &WindowsD3D11Presenter::d3d11_lock_enter;
    d3d11_ctx->unlock = &WindowsD3D11Presenter::d3d11_lock_leave;
    d3d11_ctx->lock_ctx = mt;

    const int init_err = av_hwdevice_ctx_init(hw_ctx);
    if (init_err < 0) {
      av_buffer_unref(&hw_ctx);
      ctx->Release();
      mt->Release();
      error_out = "av_hwdevice_ctx_init(D3D11VA) failed (code=" + std::to_string(init_err) + "): " + ffmpeg_err_str(init_err);
      return false;
    }

    raw_device->AddRef();
    std::lock_guard<std::mutex> lock(mutex_);
    device_ = raw_device;
    device_context_ = ctx;
    multithread_ = mt;
    hw_device_ctx_ = hw_ctx;
    ring_.reset();
    return true;
  }

  bool WindowsD3D11Presenter::is_ready() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return device_ != nullptr && device_context_ != nullptr && multithread_ != nullptr && hw_device_ctx_ != nullptr;
  }

  AVBufferRef *WindowsD3D11Presenter::borrow_hw_device_ctx() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (hw_device_ctx_ == nullptr) {
      return nullptr;
    }
    return av_buffer_ref(hw_device_ctx_);
  }

  bool WindowsD3D11Presenter::ensure_slot_gpu_texture_locked(
    int slot_index,
    int coded_w,
    int coded_h,
    DXGI_FORMAT dxgi_format,
    std::string &error_out
  ) {
    TextureSlot &slot = slots_[static_cast<size_t>(slot_index)];
    if (slot.gpu_texture != nullptr && slot.gpu_w == coded_w && slot.gpu_h == coded_h && slot.gpu_dxgi_format == dxgi_format) {
      return true;
    }

    // Releasing our reference here is safe even if an old SDL_Texture still wraps the previous
    // texture: SDL3 holds its own QueryInterface/AddRef reference until destroyed on main thread.
    if (slot.gpu_texture != nullptr) {
      slot.gpu_texture->Release();
      slot.gpu_texture = nullptr;
    }
    slot.gpu_w = 0;
    slot.gpu_h = 0;
    slot.gpu_dxgi_format = DXGI_FORMAT_UNKNOWN;

    D3D11_TEXTURE2D_DESC desc {};
    desc.Width = static_cast<UINT>(coded_w);
    desc.Height = static_cast<UINT>(coded_h);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = dxgi_format;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = 0;
    desc.MiscFlags = 0;

    ID3D11Texture2D *new_tex = nullptr;
    const HRESULT hr = device_->CreateTexture2D(&desc, nullptr, &new_tex);
    if (FAILED(hr) || new_tex == nullptr) {
      std::ostringstream oss;
      oss << "CreateTexture2D(" << coded_w << "x" << coded_h << " dxgi=" << static_cast<uint32_t>(dxgi_format)
          << ") failed: " << format_hresult(hr);
      error_out = oss.str();
      return false;
    }

    slot.gpu_texture = new_tex;
    slot.gpu_version += 1;
    slot.gpu_w = coded_w;
    slot.gpu_h = coded_h;
    slot.gpu_dxgi_format = dxgi_format;
    return true;
  }

  bool WindowsD3D11Presenter::copy_hw_frame(
    const AVFrame *hw_frame,
    int &slot_index_out,
    uint64_t &generation_out,
    FramePixelFormat &format_out,
    int &coded_w_out,
    int &coded_h_out,
    std::string &error_out
  ) {
    slot_index_out = WindowsD3D11SlotRing::kInvalidSlot;
    generation_out = 0;
    format_out = FramePixelFormat::None;
    coded_w_out = 0;
    coded_h_out = 0;

    if (hw_frame == nullptr || hw_frame->format != AV_PIX_FMT_D3D11 || hw_frame->data[0] == nullptr) {
      error_out = "frame is not a valid AV_PIX_FMT_D3D11 surface";
      return false;
    }

    auto *src_tex = reinterpret_cast<ID3D11Texture2D *>(hw_frame->data[0]);
    const auto src_slice = static_cast<UINT>(reinterpret_cast<uintptr_t>(hw_frame->data[1]));

    D3D11_TEXTURE2D_DESC src_desc {};
    src_tex->GetDesc(&src_desc);

    const WindowsD3D11DxgiFormatKind fmt_kind = classify_d3d11_dxgi_format(static_cast<uint32_t>(src_desc.Format));
    if (fmt_kind == WindowsD3D11DxgiFormatKind::Unsupported) {
      error_out = "unsupported D3D11VA surface DXGI_FORMAT=" + std::to_string(static_cast<uint32_t>(src_desc.Format));
      return false;
    }
    if (src_slice >= src_desc.ArraySize) {
      error_out = "D3D11VA array slice index out of bounds";
      return false;
    }

    const int coded_w = align_d3d11_even_dimension(static_cast<int>(src_desc.Width));
    const int coded_h = align_d3d11_even_dimension(static_cast<int>(src_desc.Height));
    if (coded_w <= 0 || coded_h <= 0) {
      error_out = "D3D11VA surface has invalid dimensions";
      return false;
    }

    int slot_index = WindowsD3D11SlotRing::kInvalidSlot;
    uint64_t generation = 0;
    ID3D11Texture2D *dst_tex = nullptr;
    ID3D11DeviceContext *ctx = nullptr;
    ID3D11Multithread *mt = nullptr;

    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (device_ == nullptr || device_context_ == nullptr || multithread_ == nullptr) {
        error_out = "D3D11 presenter is not initialized";
        return false;
      }

      slot_index = ring_.acquire_write_slot(generation);
      if (!ensure_slot_gpu_texture_locked(slot_index, coded_w, coded_h, src_desc.Format, error_out)) {
        return false;
      }
      dst_tex = slots_[static_cast<size_t>(slot_index)].gpu_texture;
      dst_tex->AddRef();
      ctx = device_context_;
      ctx->AddRef();
      mt = multithread_;
      mt->AddRef();
    }

    // Issue GPU-only subresource copy on the shared immediate context under D3D11's recursive lock.
    mt->Enter();
    ctx->CopySubresourceRegion(dst_tex, 0, 0, 0, 0, src_tex, src_slice, nullptr);
    mt->Leave();

    mt->Release();
    ctx->Release();
    dst_tex->Release();

    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!ring_.publish_write_slot(slot_index, generation)) {
        error_out = "D3D11 ring slot invalidated during GPU copy";
        return false;
      }
    }

    slot_index_out = slot_index;
    generation_out = generation;
    format_out = (fmt_kind == WindowsD3D11DxgiFormatKind::P010) ? FramePixelFormat::P010 : FramePixelFormat::NV12;
    coded_w_out = coded_w;
    coded_h_out = coded_h;
    return true;
  }

  WindowsD3D11AcquireResult WindowsD3D11Presenter::wrap_slot_texture(
    SDL_Renderer *renderer,
    int slot_index,
    int coded_w,
    int coded_h,
    FramePixelFormat format,
    SDL_Colorspace colorspace
  ) {
    WindowsD3D11AcquireResult result;
    if (renderer == nullptr) {
      result.error = "renderer is null";
      return result;
    }

    ID3D11Texture2D *gpu_tex = nullptr;
    uint64_t gpu_ver = 0;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (slot_index < 0 || slot_index >= static_cast<int>(WindowsD3D11SlotRing::kSlotCount)) {
        result.error = "invalid D3D11 ring slot index";
        return result;
      }
      TextureSlot &slot = slots_[static_cast<size_t>(slot_index)];
      if (slot.gpu_texture == nullptr) {
        result.error = "D3D11 ring slot has no backing texture";
        return result;
      }
      if (slot.sdl_texture != nullptr && slot.tex_version == slot.gpu_version && slot.tex_w == coded_w && slot.tex_h == coded_h && slot.tex_format == format && slot.tex_colorspace == colorspace) {
        result.texture = slot.sdl_texture;
        return result;
      }
      gpu_tex = slot.gpu_texture;
      gpu_tex->AddRef();
      gpu_ver = slot.gpu_version;
    }

    // Create the replacement SDL_Texture BEFORE destroying the existing slot texture so a
    // failed rebind (e.g. during an HDR toggle) never leaves the presenter holding a dangling pointer.
    const SDL_PixelFormat sdl_fmt = (format == FramePixelFormat::P010) ? SDL_PIXELFORMAT_P010 : SDL_PIXELFORMAT_NV12;
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_Texture *new_sdl_tex = nullptr;
    if (props != 0) {
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, static_cast<Sint64>(sdl_fmt));
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, coded_w);
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, coded_h);
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, static_cast<Sint64>(colorspace));
      SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_CREATE_D3D11_TEXTURE_POINTER, gpu_tex);
      new_sdl_tex = SDL_CreateTextureWithProperties(renderer, props);
      SDL_DestroyProperties(props);
    }

    gpu_tex->Release();

    if (new_sdl_tex == nullptr) {
      result.error = std::string("SDL_CreateTextureWithProperties(D3D11) failed: ") + SDL_GetError();
      return result;
    }

    TextureSlot &slot = slots_[static_cast<size_t>(slot_index)];
    if (slot.sdl_texture != nullptr) {
      SDL_DestroyTexture(slot.sdl_texture);
    }
    SDL_SetTextureScaleMode(new_sdl_tex, SDL_SCALEMODE_LINEAR);
    slot.sdl_texture = new_sdl_tex;
    slot.tex_version = gpu_ver;
    slot.tex_w = coded_w;
    slot.tex_h = coded_h;
    slot.tex_format = format;
    slot.tex_colorspace = colorspace;
    result.texture = new_sdl_tex;
    return result;
  }

  WindowsD3D11AcquireResult WindowsD3D11Presenter::acquire_sdl_texture(
    SDL_Renderer *renderer,
    int slot_index,
    uint64_t generation,
    int coded_w,
    int coded_h,
    FramePixelFormat format,
    SDL_Colorspace colorspace
  ) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!ring_.consume_slot(slot_index, generation)) {
        WindowsD3D11AcquireResult stale_result;
        stale_result.stale = true;
        return stale_result;
      }
    }
    return wrap_slot_texture(renderer, slot_index, coded_w, coded_h, format, colorspace);
  }

  WindowsD3D11AcquireResult WindowsD3D11Presenter::rebind_presented_texture(
    SDL_Renderer *renderer,
    int slot_index,
    uint64_t generation,
    int coded_w,
    int coded_h,
    FramePixelFormat format,
    SDL_Colorspace colorspace
  ) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (slot_index != ring_.presented_slot() || ring_.slot_generation(slot_index) != generation) {
        WindowsD3D11AcquireResult stale_result;
        stale_result.stale = true;
        return stale_result;
      }
    }
    return wrap_slot_texture(renderer, slot_index, coded_w, coded_h, format, colorspace);
  }

  void WindowsD3D11Presenter::destroy_sdl_textures() {
    for (auto &slot : slots_) {
      if (slot.sdl_texture != nullptr) {
        SDL_DestroyTexture(slot.sdl_texture);
        slot.sdl_texture = nullptr;
      }
      slot.tex_version = 0;
      slot.tex_w = 0;
      slot.tex_h = 0;
      slot.tex_format = FramePixelFormat::None;
      slot.tex_colorspace = SDL_COLORSPACE_UNKNOWN;
    }
  }

  void WindowsD3D11Presenter::shutdown() {
    AVBufferRef *hw_ctx = nullptr;
    ID3D11DeviceContext *ctx = nullptr;
    ID3D11Multithread *mt = nullptr;
    ID3D11Device *dev = nullptr;
    std::array<ID3D11Texture2D *, WindowsD3D11SlotRing::kSlotCount> textures {};

    {
      std::lock_guard<std::mutex> lock(mutex_);
      ring_.reset();
      for (size_t i = 0; i < slots_.size(); ++i) {
        textures[i] = slots_[i].gpu_texture;
        slots_[i].gpu_texture = nullptr;
        slots_[i].gpu_version = 0;
        slots_[i].gpu_w = 0;
        slots_[i].gpu_h = 0;
        slots_[i].gpu_dxgi_format = DXGI_FORMAT_UNKNOWN;
      }
      hw_ctx = hw_device_ctx_;
      hw_device_ctx_ = nullptr;
      ctx = device_context_;
      device_context_ = nullptr;
      mt = multithread_;
      multithread_ = nullptr;
      dev = device_;
      device_ = nullptr;
    }

    // Release child GPU textures and FFmpeg's context strictly in reverse creation order
    // (before multithread_/device_context_/device_) because lock_ctx borrows multithread_.
    for (ID3D11Texture2D *tex : textures) {
      if (tex != nullptr) {
        tex->Release();
      }
    }
    if (hw_ctx != nullptr) {
      av_buffer_unref(&hw_ctx);
    }
    if (ctx != nullptr) {
      ctx->Release();
    }
    if (mt != nullptr) {
      mt->Release();
    }
    if (dev != nullptr) {
      dev->Release();
    }
  }

}  // namespace sidelantern::player

#endif  // defined(_WIN32)
