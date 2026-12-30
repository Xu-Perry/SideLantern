/**
 * @file player/src/video_decoder.h
 * @brief FFmpeg H.264/HEVC/AV1 video decoder with hardware acceleration and software fallback.
 */
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <Limelight.h>
#include <memory>
#include <mutex>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

namespace sidelantern::player {

#if defined(_WIN32)
  class WindowsD3D11Presenter;
#endif

  /**
   * @brief Pixel layout of a decoded software frame ready for SDL texture upload.
   */
  enum class FramePixelFormat {
    None,  ///< No valid frame data.
    NV12,  ///< 8-bit semi-planar 4:2:0 (Y plane + interleaved UV plane).
    YUV420P,  ///< 8-bit planar 4:2:0 (separate Y, U, and V planes).
    P010,  ///< 10-bit semi-planar 4:2:0 (16-bit Y plane + interleaved 16-bit UV plane).
  };

  /**
   * @brief Color matrix metadata associated with a decoded frame.
   */
  enum class FrameColorMatrix {
    Unspecified,  ///< Matrix not specified by decoder or pixel buffer metadata.
    BT601,  ///< ITU-R BT.601 / SMPTE 170M / BT.470BG standard-definition matrix.
    BT709,  ///< ITU-R BT.709 high-definition matrix.
    BT2020,  ///< ITU-R BT.2020 non-constant luminance ultra-HD/HDR matrix.
  };

  /**
   * @brief Return a concise lowercase log label for a `FramePixelFormat`.
   *
   * @param format Pixel format enum value.
   * @return Static C string label (`"nv12"`, `"p010"`, `"yuv420p"`, or `"none"`).
   */
  const char *frame_pixel_format_label(FramePixelFormat format);

  /**
   * @brief Return a concise lowercase log label for a `FrameColorMatrix`.
   *
   * @param matrix Color matrix enum value.
   * @return Static C string label (`"bt601"`, `"bt709"`, `"bt2020"`, or `"unspecified"`).
   */
  const char *frame_color_matrix_label(FrameColorMatrix matrix);

  /**
   * @brief Report whether a software decoded frame must be downconverted from P010 to NV12.
   *
   * SDL3's `opengles2` renderer has no native `SDL_PIXELFORMAT_P010` texture support (and
   * `SDL_UpdateNVTexture()` rejects P010), so 10-bit software fallback frames must be converted
   * to 8-bit NV12 when the active renderer cannot present P010 directly.
   *
   * @param src_fmt Source software frame pixel format.
   * @param p010_output_supported `true` when the active renderer supports P010 textures.
   * @return `true` when `src_fmt` is high bit depth and P010 output is unsupported.
   */
  bool should_downconvert_p010_to_nv12(AVPixelFormat src_fmt, bool p010_output_supported);

  /**
   * @brief Self-contained decoded video frame transferred from decoder thread to main thread.
   *
   * Holds either tightly packed CPU plane vectors (software / transferred HW path) or a retained
   * macOS `CVPixelBufferRef` (zero-copy VideoToolbox -> Metal path, `pixel_buffer() != nullptr`).
   */
  struct DecodedFrame {
    /**
     * @brief Construct an empty decoded frame.
     */
    DecodedFrame() = default;

    /**
     * @brief Destroy the frame and release any retained hardware pixel buffer.
     */
    ~DecodedFrame();

    DecodedFrame(const DecodedFrame &) = delete;
    DecodedFrame &operator=(const DecodedFrame &) = delete;

    /**
     * @brief Move-construct a decoded frame, transferring hardware buffer ownership.
     *
     * @param other Source frame (left with `pixel_buffer() == nullptr`).
     */
    DecodedFrame(DecodedFrame &&other) noexcept;

    /**
     * @brief Move-assign a decoded frame, releasing any previously held hardware buffer.
     *
     * @param other Source frame (left with `pixel_buffer() == nullptr`).
     * @return Reference to `*this`.
     */
    DecodedFrame &operator=(DecodedFrame &&other) noexcept;

    /**
     * @brief Report whether this frame holds a zero-copy hardware `CVPixelBufferRef`.
     *
     * @return `true` when `pixel_buffer()` is non-null.
     */
    bool has_pixel_buffer() const {
      return pixel_buffer_ != nullptr;
    }

    /**
     * @brief Return the underlying retained hardware pixel buffer (`CVPixelBufferRef` on macOS).
     *
     * @return Opaque pixel buffer pointer, or `nullptr` for software frames.
     */
    void *pixel_buffer() const {
      return pixel_buffer_;
    }

    /**
     * @brief Replace the retained hardware pixel buffer, retaining the new one before releasing the old.
     *
     * No-op on non-Apple platforms.
     *
     * @param cv_pixel_buffer New `CVPixelBufferRef` to retain, or `nullptr` to clear.
     */
    void set_pixel_buffer(void *cv_pixel_buffer);

    /**
     * @brief Release any retained hardware pixel buffer and reset `pixel_buffer()` to `nullptr`.
     */
    void release_pixel_buffer();

    /**
     * @brief Report whether this frame references a Windows D3D11VA zero-copy ring slot.
     *
     * @return `true` when `d3d11_slot_index() >= 0` and `d3d11_slot_generation() > 0`.
     */
    bool has_d3d11_slot() const {
      return d3d11_slot_index_ >= 0 && d3d11_slot_generation_ > 0;
    }

    /**
     * @brief Return the Windows D3D11VA zero-copy ring slot index (`-1` if none).
     */
    int d3d11_slot_index() const {
      return d3d11_slot_index_;
    }

    /**
     * @brief Return the generation token bound to `d3d11_slot_index()` (`0` if none).
     */
    uint64_t d3d11_slot_generation() const {
      return d3d11_slot_generation_;
    }

    /**
     * @brief Bind this frame to a Windows D3D11VA zero-copy ring slot and generation token.
     *
     * @param slot_index Ring slot index in `[0, kSlotCount)`.
     * @param generation Monotonic generation token for this write.
     */
    void set_d3d11_slot(int slot_index, uint64_t generation) {
      d3d11_slot_index_ = slot_index;
      d3d11_slot_generation_ = generation;
    }

    /**
     * @brief Clear any Windows D3D11VA zero-copy ring slot metadata on this frame.
     */
    void clear_d3d11_slot() {
      d3d11_slot_index_ = -1;
      d3d11_slot_generation_ = 0;
    }

    /**
     * @brief Report whether this frame holds a retained Linux VA-API `AVFrame *`.
     */
    bool has_vaapi_frame() const {
      return vaapi_frame_ != nullptr;
    }

    /**
     * @brief Return the retained Linux VA-API `AVFrame *`, or `nullptr` if none.
     */
    AVFrame *vaapi_frame() const {
      return vaapi_frame_;
    }

    /**
     * @brief Replace the retained Linux VA-API `AVFrame *` via `av_frame_clone()`.
     *
     * No-op outside Linux VA-API builds.
     *
     * @param src Source `AV_PIX_FMT_VAAPI` frame to clone, or `nullptr` to clear.
     */
    void set_vaapi_frame(const AVFrame *src);

    /**
     * @brief Release any retained Linux VA-API `AVFrame *`.
     */
    void release_vaapi_frame();

    FramePixelFormat format = FramePixelFormat::None;  ///< Pixel format of planes or pixel buffer.
    FrameColorMatrix color_matrix = FrameColorMatrix::Unspecified;  ///< Decoded frame color matrix metadata.
    bool full_range = false;  ///< `true` when luma/chroma samples use full `[0, 255]`/`[0, 1023]` range.
    bool is_pq_hdr = false;  ///< `true` when transfer characteristics indicate SMPTE ST.2084 PQ HDR10.
    int width = 0;  ///< Display (cropped) frame width in pixels.
    int height = 0;  ///< Display (cropped) frame height in pixels.
    int coded_width = 0;  ///< Backing hardware buffer width in pixels (defaults to `width`).
    int coded_height = 0;  ///< Backing hardware buffer height in pixels (defaults to `height`).
    int y_pitch = 0;  ///< Byte stride of Y plane (software path).
    int uv_pitch = 0;  ///< Byte stride of UV plane (NV12/P010) or U/V planes (YUV420P) (software path).
    std::vector<uint8_t> y_plane;  ///< Y plane samples (software path).
    std::vector<uint8_t> u_or_uv_plane;  ///< Interleaved UV plane (NV12/P010) or U plane (YUV420P) (software path).
    std::vector<uint8_t> v_plane;  ///< V plane samples (YUV420P only, software path).
    uint64_t frame_index = 0;  ///< Monotonically increasing decoded frame sequence number.

  private:
    void *pixel_buffer_ = nullptr;  ///< Retained `CVPixelBufferRef` when zero-copy is active on macOS.
    AVFrame *vaapi_frame_ = nullptr;  ///< Retained `AVFrame *` when Linux VA-API zero-copy is active.
    int d3d11_slot_index_ = -1;  ///< Ring slot index when Windows D3D11VA zero-copy is active.
    uint64_t d3d11_slot_generation_ = 0;  ///< Monotonic generation token for `d3d11_slot_index_`.
  };

  /**
   * @brief Per-interval video decode telemetry snapshot drained once per second.
   */
  struct VideoDecodeStats {
    uint64_t received_frames = 0;  ///< Decode units submitted during the interval.
    uint64_t decoded_frames = 0;  ///< Frames decoded and published during the interval.
    uint64_t received_bytes = 0;  ///< Encoded video bytes received during the interval.
    uint64_t dropped_frames = 0;  ///< Frames dropped between sequence numbers during the interval.
    uint64_t total_dropped_frames = 0;  ///< Cumulative dropped frames across the active session.
    double host_latency_ms = -1.0;  ///< Average host capture/encode latency in ms (`< 0` if unavailable).
    double decode_latency_ms = 0.0;  ///< Average client decode + transfer latency in ms.
  };

  /**
   * @brief Recovery action selected after a decode error or zero-output stall.
   */
  enum class DecoderRecoveryAction {
    None,  ///< Continue normal decoding (`DR_OK`).
    FlushAndRequestIdr,  ///< Flush FFmpeg decoder buffers and return `DR_NEED_IDR`.
    ReopenHardware,  ///< Reopen the hardware decoder (falling back to SW if open fails) and return `DR_NEED_IDR`.
    FallbackToSoftware,  ///< Reopen in multi-threaded software mode and return `DR_NEED_IDR`.
  };

  /**
   * @brief Stateful tracker deciding when decode stalls or mid-stream errors require IDR, HW reopen, or SW fallback.
   *
   * Detects silent FFmpeg stalls where undecodable NALUs are skipped (`avcodec_send_packet == 0`
   * followed by `avcodec_receive_frame == AVERROR(EAGAIN)`) and escalates persistent mid-stream
   * hardware decode failures to hardware reopen and finally software fallback.
   */
  struct DecoderRecoveryTracker {
    static constexpr uint32_t kZeroOutputIdrThreshold = 10;  ///< Consecutive zero-output units before flushing and requesting IDR.
    static constexpr uint32_t kMidstreamIdrErrorReopenThreshold = 3;  ///< Consecutive IDR decode errors before reopening HW decoder.
    static constexpr uint32_t kMidstreamErrorReopenThreshold = 6;  ///< Consecutive mid-stream decode errors before reopening HW decoder.
    static constexpr uint32_t kZeroOutputStallReopenThreshold = 3;  ///< Consecutive zero-output IDR cycles without output before reopening HW.

    /**
     * @brief Clear all recovery counters and reopen state (called on setup/cleanup).
     */
    void reset() {
      consecutive_zero_output = 0;
      consecutive_zero_output_stalls = 0;
      consecutive_midstream_errors = 0;
      consecutive_idr_errors = 0;
      hw_reopen_attempted_without_output = false;
    }

    /**
     * @brief Record that a decoded video frame was successfully published.
     */
    void on_frame_published() {
      reset();
    }

    /**
     * @brief Record that the hardware decoder was reopened after persistent mid-stream failures.
     */
    void on_hw_reopened() {
      consecutive_zero_output = 0;
      consecutive_zero_output_stalls = 0;
      consecutive_midstream_errors = 0;
      consecutive_idr_errors = 0;
      hw_reopen_attempted_without_output = true;
    }

    /**
     * @brief Record that decoding switched to software fallback mode.
     */
    void on_sw_fallback() {
      consecutive_zero_output = 0;
      consecutive_zero_output_stalls = 0;
      consecutive_midstream_errors = 0;
      consecutive_idr_errors = 0;
      hw_reopen_attempted_without_output = false;
    }

    /**
     * @brief Record a decode unit that succeeded in `avcodec_send_packet` but produced zero output frames.
     *
     * @param hw_active `true` if a hardware decoder is currently active.
     * @param has_decoded_hw_frame `true` if the current HW decoder has already decoded at least one frame.
     * @return Recommended recovery action (`None` until `kZeroOutputIdrThreshold` is reached).
     */
    DecoderRecoveryAction on_zero_output_unit(bool hw_active, bool has_decoded_hw_frame) {
      ++consecutive_zero_output;
      if (consecutive_zero_output < kZeroOutputIdrThreshold) {
        return DecoderRecoveryAction::None;
      }

      consecutive_zero_output = 0;
      ++consecutive_zero_output_stalls;
      if (hw_active) {
        if (hw_reopen_attempted_without_output) {
          return DecoderRecoveryAction::FallbackToSoftware;
        }
        if (consecutive_zero_output_stalls >= kZeroOutputStallReopenThreshold) {
          return has_decoded_hw_frame ? DecoderRecoveryAction::ReopenHardware : DecoderRecoveryAction::FallbackToSoftware;
        }
      }
      return DecoderRecoveryAction::FlushAndRequestIdr;
    }

    /**
     * @brief Record an explicit FFmpeg send, receive, or hardware surface transfer error.
     *
     * @param hw_active `true` if a hardware decoder is currently active.
     * @param has_decoded_hw_frame `true` if the current HW decoder has already decoded at least one frame.
     * @param is_idr `true` if the failing decode unit was marked `FRAME_TYPE_IDR`.
     * @return Recommended recovery action (never `None`).
     */
    DecoderRecoveryAction on_decode_error(bool hw_active, bool has_decoded_hw_frame, bool is_idr) {
      consecutive_zero_output = 0;
      if (hw_active && !has_decoded_hw_frame) {
        return DecoderRecoveryAction::FallbackToSoftware;
      }

      ++consecutive_midstream_errors;
      if (is_idr) {
        ++consecutive_idr_errors;
      }
      if (hw_active && (consecutive_idr_errors >= kMidstreamIdrErrorReopenThreshold || consecutive_midstream_errors >= kMidstreamErrorReopenThreshold)) {
        if (hw_reopen_attempted_without_output) {
          return DecoderRecoveryAction::FallbackToSoftware;
        }
        return DecoderRecoveryAction::ReopenHardware;
      }
      return DecoderRecoveryAction::FlushAndRequestIdr;
    }

    uint32_t consecutive_zero_output = 0;  ///< Consecutive submitted units that produced no decoded frame.
    uint32_t consecutive_zero_output_stalls = 0;  ///< Consecutive zero-output IDR requests without any published frame.
    uint32_t consecutive_midstream_errors = 0;  ///< Consecutive mid-stream decode errors without any published frame.
    uint32_t consecutive_idr_errors = 0;  ///< Consecutive IDR-frame decode errors without any published frame.
    bool hw_reopen_attempted_without_output = false;  ///< `true` after HW reopen until a frame is successfully published.
  };

  /**
   * @brief FFmpeg-backed decoder consuming Annex B decode units from `moonlight-common-c`.
   *
   * Attempts VideoToolbox on macOS, D3D11VA on Windows, and VA-API on Linux, transferring hardware
   * surfaces to NV12 (8-bit) or P010 (10-bit HDR10) or handing them off zero-copy, and falls back
   * automatically to software decoding if hardware initialization or decoding fails.
   */
  class VideoDecoder {
  public:
    /**
     * @brief Construct an uninitialized video decoder.
     */
    VideoDecoder();

    /**
     * @brief Destroy the decoder and release all FFmpeg resources.
     */
    ~VideoDecoder();

    VideoDecoder(const VideoDecoder &) = delete;
    VideoDecoder &operator=(const VideoDecoder &) = delete;

    /**
     * @brief Register a callback invoked on the decode thread whenever a new frame is ready.
     *
     * @param callback Notification callback (typically pushes an SDL user event).
     */
    void set_frame_ready_callback(std::function<void()> callback);

    /**
     * @brief Enable or disable zero-copy hardware surface handoff (macOS Metal / Windows D3D11VA / Linux VA-API).
     *
     * When disabled (or on unsupported platforms), hardware frames fall back to CPU transfer via
     * `av_hwframe_transfer_data()` and packed plane copies.
     *
     * @param enabled `true` to publish zero-copy hardware surfaces without CPU copying.
     */
    void set_zero_copy_enabled(bool enabled);

    /**
     * @brief Enable or disable native P010 software frame output for the active renderer.
     *
     * When disabled, 10-bit software frames are converted to 8-bit NV12 before handoff so
     * renderers without native P010 texture support still present video instead of green/black.
     *
     * @param supported `true` when the active SDL renderer supports `SDL_PIXELFORMAT_P010`.
     */
    void set_p010_output_supported(bool supported);

    /**
     * @brief Report whether native P010 software frame output is currently enabled.
     *
     * @return `true` when 10-bit software frames are published as P010 instead of NV12.
     */
    bool p010_output_supported() const;

#if defined(_WIN32)
    /**
     * @brief Attach or detach the shared SDL3 D3D11 zero-copy presenter used by D3D11VA decoding.
     *
     * @param presenter Shared presenter initialized against SDL3's `direct3d11` renderer, or `nullptr`.
     */
    void set_d3d11_presenter(std::shared_ptr<WindowsD3D11Presenter> presenter);
#endif

    /**
     * @brief Report whether zero-copy hardware surface handoff is currently enabled.
     *
     * @return `true` when zero-copy handoff is enabled.
     */
    bool zero_copy_enabled() const;

    /**
     * @brief Initialize FFmpeg decoder state for the negotiated Moonlight video format.
     *
     * @param video_format Negotiated `VIDEO_FORMAT_*` code.
     * @param width Stream width in pixels.
     * @param height Stream height in pixels.
     * @param fps Stream target frames per second.
     * @return `0` on success, non-zero on failure.
     */
    int setup(int video_format, int width, int height, int fps);

    /**
     * @brief Decode one Moonlight `DECODE_UNIT` buffer chain.
     *
     * @param decode_unit Buffer list supplied by `moonlight-common-c`.
     * @return `DR_OK` on success or `DR_NEED_IDR` to request a fresh keyframe.
     */
    int submit_decode_unit(PDECODE_UNIT decode_unit);

    /**
     * @brief Release all FFmpeg contexts, frames, and conversion state.
     */
    void cleanup();

    /**
     * @brief Move the latest decoded frame into `out` if a newer frame is available.
     *
     * @param out Destination frame buffer (swapped in place to minimize allocations).
     * @return `true` if a fresh frame was returned, `false` otherwise.
     */
    bool consume_latest_frame(DecodedFrame &out);

    /**
     * @brief Atomically take and reset per-interval frame, drop, byte, and latency telemetry.
     *
     * @return Telemetry snapshot for the elapsed stats interval.
     */
    VideoDecodeStats take_stats();

    /**
     * @brief Report whether this machine and FFmpeg build support hardware decoding for `video_format`.
     *
     * @param video_format Moonlight `VIDEO_FORMAT_*` bitmask.
     * @return `true` if a hardware-accelerated decoder is available for this format.
     */
    static bool supports_hardware_decode(int video_format);

    /**
     * @brief Return the most recently decoded frame width in pixels.
     *
     * @return Frame width in pixels.
     */
    int active_width() const;

    /**
     * @brief Return the most recently decoded frame height in pixels.
     *
     * @return Frame height in pixels.
     */
    int active_height() const;

    /**
     * @brief Report whether the decoder is currently using hardware acceleration.
     *
     * @return `true` if hardware acceleration is active, `false` when using software decode.
     */
    bool using_hardware() const;

    /**
     * @brief Report whether the active video stream is 10-bit (P010 / Main10).
     *
     * @return `true` if decoding a 10-bit stream, `false` for 8-bit SDR streams.
     */
    bool is_10bit() const;

  private:
    /**
     * @brief FFmpeg `get_format` callback negotiating the active hardware pixel format.
     *
     * @param ctx Active codec context.
     * @param pix_fmts Zero-terminated list of candidate pixel formats.
     * @return Selected pixel format.
     */
    static AVPixelFormat select_hw_pixel_format(AVCodecContext *ctx, const AVPixelFormat *pix_fmts);

    /**
     * @brief Open the FFmpeg codec context with optional hardware acceleration.
     *
     * @param codec_id FFmpeg codec identifier.
     * @param allow_hw `true` to attempt platform hardware acceleration first.
     * @return `true` on success, `false` otherwise.
     */
    bool open_decoder(AVCodecID codec_id, bool allow_hw);

    /**
     * @brief Release FFmpeg codec/HW/sws contexts without clearing stats or callbacks.
     */
    void release_ffmpeg();

    /**
     * @brief Publish a decoded software AVFrame to the main-thread handoff slot.
     *
     * @param src_frame Software AVFrame (NV12, YUV420P, or convertible format).
     * @return `true` if the frame was published cleanly.
     */
    bool publish_software_frame(const AVFrame *src_frame);

#if defined(__APPLE__)
    /**
     * @brief Publish a VideoToolbox `CVPixelBufferRef` directly without CPU transfer or plane copies.
     *
     * @param vt_frame Decoded `AV_PIX_FMT_VIDEOTOOLBOX` FFmpeg frame.
     * @return `true` if the buffer was IOSurface-backed, supported, and published cleanly.
     */
    bool publish_macos_pixel_buffer_frame(const AVFrame *vt_frame);
#elif defined(_WIN32)
    /**
     * @brief Copy a D3D11VA surface on GPU into the shared ring and publish slot metadata.
     *
     * @param d3d11_frame Decoded `AV_PIX_FMT_D3D11` FFmpeg frame.
     * @return `true` if the GPU copy succeeded and the slot was published.
     */
    bool publish_windows_d3d11_frame(const AVFrame *d3d11_frame);
#elif defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF)
    /**
     * @brief Clone and publish an `AV_PIX_FMT_VAAPI` frame for main-thread EGL DMA-BUF import.
     *
     * @param vaapi_frame Decoded `AV_PIX_FMT_VAAPI` FFmpeg frame.
     * @return `true` if the surface metadata was valid and published cleanly.
     */
    bool publish_linux_vaapi_frame(const AVFrame *vaapi_frame);
#endif

    /**
     * @brief Check whether a rate-limited recovery diagnostic log should be emitted now.
     *
     * @param suppressed_out Receives the number of suppressed logs since the last emitted warning.
     * @return `true` if the caller should emit a log line now.
     */
    bool should_log_recovery_event(uint32_t &suppressed_out);

    /**
     * @brief Execute a recovery action (flush, HW reopen, or SW fallback) with diagnostic logging.
     *
     * @param action Recovery action chosen by `recovery_`.
     * @param stage Human-readable FFmpeg stage or stall label for diagnostics.
     * @param errnum Negative FFmpeg error code, or `0` for zero-output stall recovery.
     */
    void execute_recovery_action(DecoderRecoveryAction action, const char *stage, int errnum);

    std::mutex decode_mutex_;  ///< Serializes setup/submit/cleanup calls.
    AVCodecID codec_id_ = AV_CODEC_ID_NONE;  ///< Active FFmpeg codec ID.
    AVCodecContext *codec_ctx_ = nullptr;  ///< Active FFmpeg decoder context.
    AVBufferRef *hw_device_ctx_ = nullptr;  ///< Hardware device context when HW decode is enabled.
    AVPixelFormat hw_pix_fmt_ = AV_PIX_FMT_NONE;  ///< Negotiated hardware surface pixel format.
    AVPacket *packet_ = nullptr;  ///< Reusable compressed packet wrapper.
    AVFrame *frame_ = nullptr;  ///< Reusable raw decoded frame.
    AVFrame *sw_frame_ = nullptr;  ///< Reusable software transfer frame for HW surfaces.
    AVFrame *converted_frame_ = nullptr;  ///< Reusable NV12 conversion target frame.
    SwsContext *sws_ctx_ = nullptr;  ///< Cached color/pixel-format conversion context.
    std::vector<uint8_t> packet_buffer_;  ///< Contiguous Annex B assembly buffer.
    std::atomic<bool> hw_active_ {false};  ///< `true` when hardware decode is active.
    std::atomic<bool> is_10bit_ {false};  ///< `true` when decoding a 10-bit (P010 / Main10) stream.
    std::atomic<bool> zero_copy_enabled_ {
#if defined(__APPLE__)
      true
#else
      false
#endif
    };  ///< `true` when hardware zero-copy handoff (macOS Metal / Windows D3D11 / Linux VA-API external OES) is enabled.
    std::atomic<bool> p010_output_supported_ {true};  ///< `true` when the active renderer supports P010 textures.
#if defined(__APPLE__)
    bool logged_zero_copy_fallback_ = false;  ///< Rate-limits one-time notice when a VT buffer forces CPU fallback.
#elif defined(_WIN32)
    std::mutex d3d11_presenter_mutex_;  ///< Guards `d3d11_presenter_` swaps between main and decode threads.
    std::shared_ptr<WindowsD3D11Presenter> d3d11_presenter_;  ///< Shared SDL3 D3D11 zero-copy presenter.
    std::shared_ptr<WindowsD3D11Presenter> active_d3d11_presenter_;  ///< Presenter kept alive while `hw_device_ctx_` borrows its lock_ctx.
    bool logged_zero_copy_fallback_ = false;  ///< Rate-limits one-time notice when D3D11VA forces CPU fallback.
#elif defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI)
    bool logged_vaapi_cpu_transfer_ = false;  ///< Logs one-time diagnostic when VA-API transfers frames to CPU.
#endif
    bool has_decoded_hw_frame_ = false;  ///< Tracks whether HW decode has produced at least one frame.
    DecoderRecoveryTracker recovery_;  ///< Tracks zero-output stalls and mid-stream decode error escalation.
    std::chrono::steady_clock::time_point last_recovery_log_time_ {};  ///< Last timestamp a rate-limited recovery warning was logged.
    uint32_t suppressed_recovery_logs_ = 0;  ///< Recovery warnings suppressed since `last_recovery_log_time_`.

    std::mutex frame_mutex_;  ///< Protects `latest_frame_` handoff to the main thread.
    DecodedFrame latest_frame_;  ///< Most recent decoded frame waiting for render.
    bool has_new_frame_ = false;  ///< `true` when `latest_frame_` has not yet been consumed.
    uint64_t next_frame_index_ = 1;  ///< Sequence number assigned to published frames.
    std::function<void()> on_frame_ready_;  ///< Wake callback invoked after publishing a frame.

    struct StatsAccumulator {
      uint64_t received_frames = 0;  ///< Decode units received since last stats tick.
      uint64_t received_bytes = 0;  ///< Encoded video bytes received since last stats tick.
      uint64_t decoded_frames = 0;  ///< Frames decoded since last stats tick.
      uint64_t dropped_frames = 0;  ///< Network-dropped frames detected since last stats tick.
      uint64_t total_dropped_frames = 0;  ///< Cumulative network-dropped frames in active session.
      uint64_t host_latency_sum_tenths_ms = 0;  ///< Sum of host latency samples (0.1 ms units).
      uint64_t host_latency_samples = 0;  ///< Number of host latency samples in interval.
      uint64_t decode_time_us_sum = 0;  ///< Sum of decode+transfer durations in microseconds.
      uint64_t decode_time_samples = 0;  ///< Number of decode timing samples in interval.
    };

    std::mutex stats_mutex_;  ///< Lightweight mutex keeping interval counters tear-free.
    StatsAccumulator stats_;  ///< Accumulated telemetry counters drained by `take_stats()`.
    uint32_t last_frame_number_ = 0;  ///< Most recent `DECODE_UNIT::frameNumber` observed on decode thread.
    bool has_last_frame_number_ = false;  ///< `true` once the first valid `frameNumber` has been observed.
    std::atomic<int> active_width_ {0};  ///< Most recent decoded width.
    std::atomic<int> active_height_ {0};  ///< Most recent decoded height.
  };

}  // namespace sidelantern::player
