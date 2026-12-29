/**
 * @file player/src/stats_overlay.cpp
 * @brief Lightweight zero-dependency SDL3 bitmap-font performance overlay implementation.
 */

#include "stats_overlay.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <Limelight.h>

namespace sidelantern::player {

  namespace {

    constexpr int GLYPH_W = 5;
    constexpr int GLYPH_H = 7;
    constexpr int GLYPH_ADV = 6;
    constexpr int LINE_ADV = 10;

    /**
     * @brief Look up a 5x7 monochrome glyph bitmap (7 rows, bit 4 = leftmost pixel).
     *
     * @param ch ASCII character (lowercase letters are folded to uppercase).
     * @return 7-row bitmask array for `ch`.
     */
    std::array<uint8_t, GLYPH_H> glyph_rows(char ch) {
      const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
      switch (c) {
        case '0':
          return {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E};
        case '1':
          return {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E};
        case '2':
          return {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F};
        case '3':
          return {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E};
        case '4':
          return {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02};
        case '5':
          return {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E};
        case '6':
          return {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E};
        case '7':
          return {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08};
        case '8':
          return {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E};
        case '9':
          return {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C};
        case 'A':
          return {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11};
        case 'B':
          return {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E};
        case 'C':
          return {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E};
        case 'D':
          return {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C};
        case 'E':
          return {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F};
        case 'F':
          return {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10};
        case 'G':
          return {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F};
        case 'H':
          return {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11};
        case 'I':
          return {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E};
        case 'J':
          return {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C};
        case 'K':
          return {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11};
        case 'L':
          return {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F};
        case 'M':
          return {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11};
        case 'N':
          return {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11};
        case 'O':
          return {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E};
        case 'P':
          return {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10};
        case 'Q':
          return {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D};
        case 'R':
          return {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11};
        case 'S':
          return {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E};
        case 'T':
          return {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04};
        case 'U':
          return {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E};
        case 'V':
          return {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04};
        case 'W':
          return {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11};
        case 'X':
          return {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11};
        case 'Y':
          return {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04};
        case 'Z':
          return {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F};
        case '.':
          return {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C};
        case ',':
          return {0x00, 0x00, 0x00, 0x00, 0x06, 0x04, 0x08};
        case '%':
          return {0x19, 0x1A, 0x02, 0x04, 0x08, 0x0B, 0x13};
        case ':':
          return {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00};
        case '/':
          return {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10};
        case '-':
          return {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00};
        case '+':
          return {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00};
        case '(':
          return {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02};
        case ')':
          return {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08};
        default:
          return {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
      }
    }

    /**
     * @brief RGBA color tuple used for CPU rasterization of the cached stats HUD texture.
     */
    struct RgbaColor {
      uint8_t r;  ///< Red channel `[0, 255]`.
      uint8_t g;  ///< Green channel `[0, 255]`.
      uint8_t b;  ///< Blue channel `[0, 255]`.
      uint8_t a;  ///< Alpha channel `[0, 255]`.
    };

    /**
     * @brief Layout geometry computed for the 6-line performance overlay panel.
     */
    struct OverlayLayout {
      int scale = 1;  ///< Integer bitmap-font pixel scale factor.
      int pad_x = 0;  ///< Horizontal panel padding in pixels.
      int pad_y = 0;  ///< Vertical panel padding in pixels.
      int margin = 0;  ///< Top-left screen margin in pixels.
      int panel_w = 0;  ///< Clamped panel width in pixels.
      int panel_h = 0;  ///< Clamped panel height in pixels.
    };

    /**
     * @brief Composite a straight-alpha source pixel over a straight-alpha destination pixel.
     *
     * @param dst Pointer to 4 destination RGBA bytes (`R, G, B, A`).
     * @param src Source straight-alpha color.
     */
    void blend_pixel_over(uint8_t *dst, RgbaColor src) {
      const float sa = static_cast<float>(src.a) / 255.0f;
      const float da = static_cast<float>(dst[3]) / 255.0f;
      const float out_a = sa + da * (1.0f - sa);
      if (out_a <= 0.0f) {
        dst[0] = 0;
        dst[1] = 0;
        dst[2] = 0;
        dst[3] = 0;
        return;
      }
      const float sr = static_cast<float>(src.r) / 255.0f;
      const float sg = static_cast<float>(src.g) / 255.0f;
      const float sb = static_cast<float>(src.b) / 255.0f;
      const float dr = static_cast<float>(dst[0]) / 255.0f;
      const float dg = static_cast<float>(dst[1]) / 255.0f;
      const float db = static_cast<float>(dst[2]) / 255.0f;
      const float inv_sa = 1.0f - sa;
      dst[0] = static_cast<uint8_t>(std::lround(std::clamp((sr * sa + dr * da * inv_sa) / out_a, 0.0f, 1.0f) * 255.0f));
      dst[1] = static_cast<uint8_t>(std::lround(std::clamp((sg * sa + dg * da * inv_sa) / out_a, 0.0f, 1.0f) * 255.0f));
      dst[2] = static_cast<uint8_t>(std::lround(std::clamp((sb * sa + db * da * inv_sa) / out_a, 0.0f, 1.0f) * 255.0f));
      dst[3] = static_cast<uint8_t>(std::lround(std::clamp(out_a, 0.0f, 1.0f) * 255.0f));
    }

    /**
     * @brief Compute integer scale and clamped panel geometry for the formatted HUD lines.
     *
     * @param output_w Renderer output width in pixels.
     * @param output_h Renderer output height in pixels.
     * @param lines Formatted overlay lines.
     * @return Computed `OverlayLayout` (`panel_w`/`panel_h` are `0` if output is too small).
     */
    OverlayLayout compute_overlay_layout(int output_w, int output_h, const std::vector<std::string> &lines) {
      OverlayLayout layout;
      if (output_w <= 0 || output_h <= 0 || lines.empty()) {
        return layout;
      }

      size_t max_chars = 0;
      for (const auto &line : lines) {
        max_chars = std::max(max_chars, line.size());
      }

      const int max_scale = (output_h >= 1440) ? 3 : 2;
      int scale = 1;
      for (int candidate = max_scale; candidate >= 1; --candidate) {
        const int req_w = (static_cast<int>(max_chars) * GLYPH_ADV + 20 + 24) * candidate;
        const int req_h = (((static_cast<int>(lines.size()) - 1) * LINE_ADV + GLYPH_H) + 16 + 24) * candidate;
        if (req_w <= output_w && req_h <= output_h) {
          scale = candidate;
          break;
        }
      }

      layout.scale = scale;
      layout.pad_x = 10 * scale;
      layout.pad_y = 8 * scale;
      layout.margin = 12 * scale;
      const int content_w = static_cast<int>(max_chars) * GLYPH_ADV * scale;
      const int content_h = (static_cast<int>(lines.size()) - 1) * LINE_ADV * scale + GLYPH_H * scale;
      layout.panel_w = std::min(content_w + layout.pad_x * 2, std::max(0, output_w - layout.margin * 2));
      layout.panel_h = std::min(content_h + layout.pad_y * 2, std::max(0, output_h - layout.margin * 2));
      return layout;
    }

    /**
     * @brief Rasterize one ASCII string into a packed RGBA32 pixel buffer using scaled 5x7 glyphs.
     *
     * @param pixels Destination RGBA32 buffer of size `buf_w * buf_h * 4`.
     * @param buf_w Buffer width in pixels.
     * @param buf_h Buffer height in pixels.
     * @param x Top-left text origin X coordinate.
     * @param y Top-left text origin Y coordinate.
     * @param scale Integer glyph pixel scale factor.
     * @param text ASCII string to draw.
     * @param color Straight-alpha glyph color.
     */
    void rasterize_text(
      std::vector<uint8_t> &pixels,
      int buf_w,
      int buf_h,
      int x,
      int y,
      int scale,
      const std::string &text,
      RgbaColor color
    ) {
      int cursor_x = x;
      for (const char ch : text) {
        if (ch != ' ') {
          const auto rows = glyph_rows(ch);
          for (int row = 0; row < GLYPH_H; ++row) {
            const uint8_t bits = rows[row];
            for (int col = 0; col < GLYPH_W; ++col) {
              if ((bits & (1u << (GLYPH_W - 1 - col))) != 0) {
                const int px_x0 = std::max(0, cursor_x + col * scale);
                const int px_y0 = std::max(0, y + row * scale);
                const int px_x1 = std::min(buf_w, cursor_x + (col + 1) * scale);
                const int px_y1 = std::min(buf_h, y + (row + 1) * scale);
                for (int py = px_y0; py < px_y1; ++py) {
                  uint8_t *row_ptr = pixels.data() + static_cast<size_t>(py * buf_w) * 4u;
                  for (int px = px_x0; px < px_x1; ++px) {
                    blend_pixel_over(row_ptr + static_cast<size_t>(px) * 4u, color);
                  }
                }
              }
            }
          }
        }
        cursor_x += GLYPH_ADV * scale;
      }
    }

    /**
     * @brief Rasterize the full 6-line overlay panel, border, and text into an RGBA32 buffer.
     *
     * @param layout Computed panel geometry and scale.
     * @param lines Formatted overlay lines.
     * @param loss_alert `true` to highlight NET and RTP lines in amber.
     * @param out_pixels Receives packed RGBA32 pixels of size `panel_w * panel_h * 4`.
     */
    void rasterize_stats_overlay_panel(
      const OverlayLayout &layout,
      const std::vector<std::string> &lines,
      bool loss_alert,
      std::vector<uint8_t> &out_pixels
    ) {
      const int w = layout.panel_w;
      const int h = layout.panel_h;
      out_pixels.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);

      // Panel background: rgba(14, 18, 22, 196).
      for (size_t i = 0; i < out_pixels.size(); i += 4u) {
        out_pixels[i + 0] = 14;
        out_pixels[i + 1] = 18;
        out_pixels[i + 2] = 22;
        out_pixels[i + 3] = 196;
      }

      // 1px border: rgba(255, 255, 255, 52), composited once per border pixel.
      constexpr RgbaColor kBorderColor {255, 255, 255, 52};
      for (int y = 0; y < h; ++y) {
        uint8_t *row_ptr = out_pixels.data() + static_cast<size_t>(y * w) * 4u;
        if (y == 0 || y == h - 1) {
          for (int x = 0; x < w; ++x) {
            blend_pixel_over(row_ptr + static_cast<size_t>(x) * 4u, kBorderColor);
          }
        } else {
          blend_pixel_over(row_ptr, kBorderColor);
          if (w > 1) {
            blend_pixel_over(row_ptr + static_cast<size_t>(w - 1) * 4u, kBorderColor);
          }
        }
      }

      constexpr RgbaColor kTextPrimary {236, 245, 240, 245};
      constexpr RgbaColor kTextHint {176, 194, 206, 215};
      constexpr RgbaColor kTextAlert {255, 196, 92, 248};

      int y = layout.pad_y;
      for (size_t i = 0; i < lines.size(); ++i) {
        RgbaColor fg = kTextPrimary;
        if (i + 1 == lines.size()) {
          fg = kTextHint;
        } else if (loss_alert && (i == 2 || i == 3)) {
          fg = kTextAlert;
        }
        rasterize_text(out_pixels, w, h, layout.pad_x, y, layout.scale, lines[i], fg);
        y += LINE_ADV * layout.scale;
      }
    }

    /**
     * @brief Create an RGBA32 sRGB static texture so HUD colors stay at SDR white in linear HDR.
     *
     * @param renderer Active SDL3 renderer.
     * @param width Texture width in pixels.
     * @param height Texture height in pixels.
     * @return Newly created `SDL_Texture *`, or `nullptr` on failure.
     */
    SDL_Texture *create_overlay_texture(SDL_Renderer *renderer, int width, int height) {
      const SDL_PropertiesID props = SDL_CreateProperties();
      if (props == 0) {
        return nullptr;
      }
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, static_cast<Sint64>(SDL_PIXELFORMAT_RGBA32));
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, width);
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, height);
      // Explicit sRGB keeps the overlay anchored to SDR diffuse white under srgb-linear-hdr EDR/scRGB.
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, static_cast<Sint64>(SDL_COLORSPACE_SRGB));
      SDL_Texture *texture = SDL_CreateTextureWithProperties(renderer, props);
      SDL_DestroyProperties(props);
      if (texture != nullptr) {
        SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST);
      }
      return texture;
    }

    /**
     * @brief Draw one ASCII string using scaled pixel rectangles on `renderer`.
     */
    void draw_text(SDL_Renderer *renderer, int x, int y, int scale, const std::string &text) {
      int cursor_x = x;
      for (const char ch : text) {
        if (ch != ' ') {
          const auto rows = glyph_rows(ch);
          for (int row = 0; row < GLYPH_H; ++row) {
            const uint8_t bits = rows[row];
            for (int col = 0; col < GLYPH_W; ++col) {
              if ((bits & (1u << (GLYPH_W - 1 - col))) != 0) {
                const SDL_FRect px {
                  static_cast<float>(cursor_x + col * scale),
                  static_cast<float>(y + row * scale),
                  static_cast<float>(scale),
                  static_cast<float>(scale),
                };
                SDL_RenderFillRect(renderer, &px);
              }
            }
          }
        }
        cursor_x += GLYPH_ADV * scale;
      }
    }

  }  // namespace

  std::string video_format_label(int video_format) {
    if ((video_format & VIDEO_FORMAT_MASK_H264) != 0) {
      return "H.264";
    }
    if ((video_format & VIDEO_FORMAT_MASK_H265) != 0) {
      return "HEVC";
    }
    if ((video_format & VIDEO_FORMAT_MASK_AV1) != 0) {
      return "AV1";
    }
    return "VIDEO";
  }

  std::vector<std::string> format_stats_overlay_lines(const OverlayMetrics &metrics) {
    char line1[128];
    std::snprintf(
      line1,
      sizeof(line1),
      "VIDEO  %dx%d  %.1f / %.1f FPS  Q:%d",
      metrics.width,
      metrics.height,
      metrics.rx_fps,
      metrics.dec_fps,
      std::max(0, metrics.pending_frames)
    );

    std::string codec_desc = metrics.codec_label.empty() ? "VIDEO" : metrics.codec_label;
    if (metrics.is_10bit) {
      codec_desc += " 10B";
    }
    if (metrics.hdr_active) {
      codec_desc += " HDR";
    }

    char line2[128];
    std::snprintf(
      line2,
      sizeof(line2),
      "CODEC  %s (%s)  %.1f MBPS",
      codec_desc.c_str(),
      metrics.hardware_decode ? "HW" : "SW",
      metrics.bitrate_mbps
    );

    const double clamped_loss = std::clamp(metrics.frame_loss_pct, 0.0, 100.0);
    char line3[128];
    std::snprintf(
      line3,
      sizeof(line3),
      "NET    RTT %u +/-%u MS  LOSS %.1f%% (DROP %llu)",
      static_cast<unsigned int>(metrics.rtt_ms),
      static_cast<unsigned int>(metrics.rtt_variance_ms),
      clamped_loss,
      static_cast<unsigned long long>(metrics.total_dropped_frames)
    );

    char line4[128];
    if (metrics.stall_detected) {
      std::snprintf(
        line4,
        sizeof(line4),
        "RTP    %.0f PKT/S  FEC %.0f/S  STALL",
        std::max(0.0, metrics.rtp_video_pps),
        std::max(0.0, metrics.rtp_fec_pps)
      );
    } else {
      std::snprintf(
        line4,
        sizeof(line4),
        "RTP    %.0f PKT/S  FEC %.0f/S",
        std::max(0.0, metrics.rtp_video_pps),
        std::max(0.0, metrics.rtp_fec_pps)
      );
    }

    char host_buf[32];
    if (metrics.host_latency_ms >= 0.0) {
      std::snprintf(host_buf, sizeof(host_buf), "%.1f MS", metrics.host_latency_ms);
    } else {
      std::snprintf(host_buf, sizeof(host_buf), "--");
    }

    char line5[128];
    std::snprintf(
      line5,
      sizeof(line5),
      "LAT    HOST %s  DEC %.1f MS  REND %.1f MS",
      host_buf,
      std::max(0.0, metrics.decode_latency_ms),
      std::max(0.0, metrics.render_latency_ms)
    );

    return {
      std::string(line1),
      std::string(line2),
      std::string(line3),
      std::string(line4),
      std::string(line5),
      "HUD    CTRL+ALT+SHIFT+S TOGGLE",
    };
  }

  StatsOverlayCache::~StatsOverlayCache() {
    reset();
  }

  void StatsOverlayCache::reset() {
    if (texture_ != nullptr) {
      SDL_DestroyTexture(texture_);
      texture_ = nullptr;
    }
    renderer_ = nullptr;
    panel_w_ = 0;
    panel_h_ = 0;
    scale_ = 0;
    loss_alert_ = false;
    cached_lines_.clear();
  }

  uint64_t StatsOverlayCache::rebuild_count() const {
    return rebuild_count_;
  }

  bool StatsOverlayCache::has_texture() const {
    return texture_ != nullptr;
  }

  int StatsOverlayCache::texture_width() const {
    return panel_w_;
  }

  int StatsOverlayCache::texture_height() const {
    return panel_h_;
  }

  SDL_Texture *StatsOverlayCache::texture() const {
    return texture_;
  }

  void StatsOverlayCache::render(SDL_Renderer *renderer, int output_w, int output_h, const OverlayMetrics &metrics) {
    if (renderer == nullptr || output_w <= 0 || output_h <= 0) {
      return;
    }

    const auto lines = format_stats_overlay_lines(metrics);
    if (lines.empty()) {
      return;
    }

    const OverlayLayout layout = compute_overlay_layout(output_w, output_h, lines);
    if (layout.panel_w <= 0 || layout.panel_h <= 0) {
      return;
    }

    const bool loss_alert = metrics.frame_loss_pct >= 1.0 || metrics.stall_detected;
    const bool needs_new_texture = (texture_ == nullptr || renderer_ != renderer || panel_w_ != layout.panel_w || panel_h_ != layout.panel_h);
    const bool needs_upload = needs_new_texture || scale_ != layout.scale || loss_alert_ != loss_alert || cached_lines_ != lines;

    if (needs_new_texture) {
      if (texture_ != nullptr) {
        SDL_DestroyTexture(texture_);
        texture_ = nullptr;
      }
      renderer_ = renderer;
      texture_ = create_overlay_texture(renderer, layout.panel_w, layout.panel_h);
      if (texture_ == nullptr) {
        panel_w_ = 0;
        panel_h_ = 0;
        scale_ = 0;
        loss_alert_ = false;
        cached_lines_.clear();
        return;
      }
      panel_w_ = layout.panel_w;
      panel_h_ = layout.panel_h;
    }

    if (needs_upload) {
      std::vector<uint8_t> pixels;
      rasterize_stats_overlay_panel(layout, lines, loss_alert, pixels);
      if (!SDL_UpdateTexture(texture_, nullptr, pixels.data(), layout.panel_w * 4)) {
        return;
      }
      scale_ = layout.scale;
      loss_alert_ = loss_alert;
      cached_lines_ = lines;
      ++rebuild_count_;
    }

    const SDL_FRect dst {
      static_cast<float>(layout.margin),
      static_cast<float>(layout.margin),
      static_cast<float>(layout.panel_w),
      static_cast<float>(layout.panel_h),
    };
    SDL_RenderTexture(renderer, texture_, nullptr, &dst);
  }

  void render_stats_overlay(SDL_Renderer *renderer, int output_w, int output_h, const OverlayMetrics &metrics) {
    StatsOverlayCache temp_cache;
    temp_cache.render(renderer, output_w, output_h, metrics);
  }

  SDL_FRect render_mic_hud_pill(SDL_Renderer *renderer, int output_w, int output_h, const MicStatusSnapshot &status) {
    if (renderer == nullptr || output_w <= 0 || output_h <= 0 || !status.supported) {
      return SDL_FRect {0.0f, 0.0f, 0.0f, 0.0f};
    }

    std::string label;
    uint8_t bg_r = 16, bg_g = 20, bg_b = 26, bg_a = 178;
    uint8_t border_r = 255, border_g = 255, border_b = 255, border_a = 56;
    uint8_t fg_r = 218, fg_g = 228, fg_b = 236, fg_a = 235;

    switch (status.ui_state) {
      case MicUiState::Unavailable:
        return SDL_FRect {0.0f, 0.0f, 0.0f, 0.0f};
      case MicUiState::Disabled:
        label = "MIC OFF";
        fg_r = 154;
        fg_g = 166;
        fg_b = 178;
        break;
      case MicUiState::Muted:
        label = "MIC MUTED";
        bg_r = 56;
        bg_g = 38;
        bg_b = 12;
        bg_a = 210;
        border_r = 255;
        border_g = 186;
        border_b = 64;
        border_a = 180;
        fg_r = 255;
        fg_g = 214;
        fg_b = 120;
        break;
      case MicUiState::Error:
        label = "MIC ERR";
        bg_r = 68;
        bg_g = 18;
        bg_b = 18;
        bg_a = 216;
        border_r = 248;
        border_g = 96;
        border_b = 96;
        border_a = 195;
        fg_r = 255;
        fg_g = 186;
        fg_b = 186;
        break;
      case MicUiState::DemandedActive:
        label = status.first_auto_banner ? "MIC LIVE (CTRL+ALT+SHIFT+M)" : "MIC LIVE";
        bg_r = 14;
        bg_g = 48;
        bg_b = 30;
        bg_a = 214;
        border_r = 68;
        border_g = 214;
        border_b = 132;
        border_a = 195;
        fg_r = 184;
        fg_g = 255;
        fg_b = 212;
        break;
      case MicUiState::ManualActive:
        label = "MIC ON";
        bg_r = 16;
        bg_g = 44;
        bg_b = 58;
        bg_a = 214;
        border_r = 86;
        border_g = 196;
        border_b = 255;
        border_a = 195;
        fg_r = 200;
        fg_g = 240;
        fg_b = 255;
        break;
      case MicUiState::Idle:
        if (!status.driver_ready) {
          label = "MIC NO DRV";
        } else if (status.mode == MicMode::Manual) {
          label = "MIC MANUAL";
        } else {
          label = "MIC AUTO";
        }
        break;
    }

    const int scale = (output_h >= 1440) ? 3 : 2;
    const int margin = 12 * scale;
    const int pad_x = 8 * scale;
    const int pad_y = 5 * scale;
    const int dot_size = 4 * scale;
    const int dot_w = status.capturing ? (dot_size + 4 * scale) : 0;
    const int meter_bars = status.capturing ? 5 : 0;
    const int meter_w = meter_bars > 0 ? (meter_bars * 3 + (meter_bars - 1) * 2 + 6) * scale : 0;
    const int text_w = static_cast<int>(label.size()) * GLYPH_ADV * scale;
    const int pill_w = std::min(dot_w + text_w + meter_w + pad_x * 2, std::max(0, output_w - margin * 2));
    const int pill_h = GLYPH_H * scale + pad_y * 2;
    if (pill_w <= 0 || pill_h <= 0) {
      return SDL_FRect {0.0f, 0.0f, 0.0f, 0.0f};
    }

    const SDL_FRect pill {
      static_cast<float>(output_w - margin - pill_w),
      static_cast<float>(margin),
      static_cast<float>(pill_w),
      static_cast<float>(pill_h),
    };

    SDL_BlendMode prev_blend = SDL_BLENDMODE_NONE;
    SDL_GetRenderDrawBlendMode(renderer, &prev_blend);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);

    SDL_SetRenderDrawColor(renderer, bg_r, bg_g, bg_b, bg_a);
    SDL_RenderFillRect(renderer, &pill);
    SDL_SetRenderDrawColor(renderer, border_r, border_g, border_b, border_a);
    SDL_RenderRect(renderer, &pill);

    const int dot_y = margin + (pill_h - dot_size) / 2;
    if (status.capturing) {
      SDL_SetRenderDrawColor(renderer, 74, 232, 138, 245);
      const SDL_FRect dot {static_cast<float>(pill.x + pad_x), static_cast<float>(dot_y), static_cast<float>(dot_size), static_cast<float>(dot_size)};
      SDL_RenderFillRect(renderer, &dot);
    }

    const int text_x = static_cast<int>(pill.x) + pad_x + dot_w;
    SDL_SetRenderDrawColor(renderer, fg_r, fg_g, fg_b, fg_a);
    draw_text(renderer, text_x, margin + pad_y, scale, label);

    if (meter_bars > 0) {
      const int meter_x = text_x + text_w + 6 * scale;
      const int active_bars = static_cast<int>(std::lround(std::clamp(status.input_level, 0.0f, 1.0f) * static_cast<float>(meter_bars)));
      for (int b = 0; b < meter_bars; ++b) {
        const int bar_h = (3 + b) * scale;
        const int bar_x = meter_x + b * 5 * scale;
        const int bar_y = margin + pad_y + (GLYPH_H * scale - bar_h);
        if (b < active_bars) {
          SDL_SetRenderDrawColor(renderer, 90, 245, 150, 250);
        } else {
          SDL_SetRenderDrawColor(renderer, 120, 150, 140, 110);
        }
        const SDL_FRect bar {static_cast<float>(bar_x), static_cast<float>(bar_y), static_cast<float>(3 * scale), static_cast<float>(bar_h)};
        SDL_RenderFillRect(renderer, &bar);
      }
    }

    SDL_SetRenderDrawBlendMode(renderer, prev_blend);
    return pill;
  }

}  // namespace sidelantern::player
