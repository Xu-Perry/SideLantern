/**
 * @file player/src/gamepad_overlay.cpp
 * @brief In-window dark-glass gamepad settings overlay, navigation, and mouse emulation.
 */
#include "gamepad_overlay.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace sidelantern::player {

  namespace {

    constexpr int GLYPH_W = 5;
    constexpr int GLYPH_H = 7;
    constexpr int GLYPH_ADV = 6;

    std::array<uint8_t, GLYPH_H> glyph_rows(char ch) {
      const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
      switch (c) {
        case '0': return {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E};
        case '1': return {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E};
        case '2': return {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F};
        case '3': return {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E};
        case '4': return {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02};
        case '5': return {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E};
        case '6': return {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E};
        case '7': return {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08};
        case '8': return {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E};
        case '9': return {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C};
        case 'A': return {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11};
        case 'B': return {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E};
        case 'C': return {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E};
        case 'D': return {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C};
        case 'E': return {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F};
        case 'F': return {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10};
        case 'G': return {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F};
        case 'H': return {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11};
        case 'I': return {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E};
        case 'J': return {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C};
        case 'K': return {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11};
        case 'L': return {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F};
        case 'M': return {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11};
        case 'N': return {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11};
        case 'O': return {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E};
        case 'P': return {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10};
        case 'Q': return {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D};
        case 'R': return {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11};
        case 'S': return {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E};
        case 'T': return {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04};
        case 'U': return {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E};
        case 'V': return {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04};
        case 'W': return {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11};
        case 'X': return {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11};
        case 'Y': return {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04};
        case 'Z': return {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F};
        case '.': return {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C};
        case ':': return {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00};
        case '/': return {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10};
        case '-': return {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00};
        case '+': return {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00};
        case '(': return {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02};
        case ')': return {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08};
        case '>': return {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08};
        default: return {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
      }
    }

    struct RgbaColor {
      uint8_t r;
      uint8_t g;
      uint8_t b;
      uint8_t a;
    };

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
      const float inv_sa = 1.0f - sa;
      dst[0] = static_cast<uint8_t>(std::lround(std::clamp((src.r * sa + dst[0] * da * inv_sa) / out_a, 0.0f, 255.0f)));
      dst[1] = static_cast<uint8_t>(std::lround(std::clamp((src.g * sa + dst[1] * da * inv_sa) / out_a, 0.0f, 255.0f)));
      dst[2] = static_cast<uint8_t>(std::lround(std::clamp((src.b * sa + dst[2] * da * inv_sa) / out_a, 0.0f, 255.0f)));
      dst[3] = static_cast<uint8_t>(std::lround(std::clamp(out_a * 255.0f, 0.0f, 255.0f)));
    }

    void fill_rect(std::vector<uint8_t> &px, int buf_w, int buf_h, int x0, int y0, int w, int h, RgbaColor c) {
      const int rx0 = std::max(0, x0);
      const int ry0 = std::max(0, y0);
      const int rx1 = std::min(buf_w, x0 + w);
      const int ry1 = std::min(buf_h, y0 + h);
      for (int y = ry0; y < ry1; ++y) {
        uint8_t *row = px.data() + static_cast<size_t>(y * buf_w) * 4u;
        for (int x = rx0; x < rx1; ++x) {
          blend_pixel_over(row + static_cast<size_t>(x) * 4u, c);
        }
      }
    }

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
                fill_rect(pixels, buf_w, buf_h, cursor_x + col * scale, y + row * scale, scale, scale, color);
              }
            }
          }
        }
        cursor_x += GLYPH_ADV * scale;
      }
    }

    SDL_Texture *create_overlay_texture(SDL_Renderer *renderer, int width, int height) {
      const SDL_PropertiesID props = SDL_CreateProperties();
      if (props == 0) {
        return nullptr;
      }
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, static_cast<Sint64>(SDL_PIXELFORMAT_RGBA32));
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, width);
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, height);
      SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, static_cast<Sint64>(SDL_COLORSPACE_SRGB));
      SDL_Texture *tex = SDL_CreateTextureWithProperties(renderer, props);
      SDL_DestroyProperties(props);
      if (tex != nullptr) {
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
      }
      return tex;
    }

    float normalized_stick_axis(int16_t raw, int16_t deadzone) {
      const int mag = std::abs(static_cast<int>(raw));
      if (mag <= deadzone) {
        return 0.0f;
      }
      const float norm = static_cast<float>(mag - deadzone) / static_cast<float>(32767 - deadzone);
      const float clamped = std::clamp(norm, 0.0f, 1.0f);
      // Quadratic curve gives fine control near center and snappy travel at edges.
      const float curved = clamped * clamped;
      return raw < 0 ? -curved : curved;
    }

  }  // namespace

  void GamepadOverlayController::open() {
    open_ = true;
    selected_index_ = 0;
    stick_dir_ = 0;
    next_repeat_at_ = {};
  }

  void GamepadOverlayController::close() {
    open_ = false;
    stick_dir_ = 0;
    next_repeat_at_ = {};
  }

  void GamepadOverlayController::toggle() {
    if (open_) {
      close();
    } else {
      open();
    }
  }

  void GamepadOverlayController::move_selection(int delta) {
    selected_index_ = (selected_index_ + delta + kItemCount) % kItemCount;
  }

  GamepadOverlayAction GamepadOverlayController::on_button_event(SDL_GamepadButton button, bool is_down) {
    if (!open_ || !is_down) {
      return GamepadOverlayAction::None;
    }
    switch (button) {
      case SDL_GAMEPAD_BUTTON_DPAD_UP:
        move_selection(-1);
        return GamepadOverlayAction::None;
      case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        move_selection(1);
        return GamepadOverlayAction::None;
      case SDL_GAMEPAD_BUTTON_EAST:  // B button
        close();
        return GamepadOverlayAction::Close;
      case SDL_GAMEPAD_BUTTON_SOUTH:  // A button
        switch (selected_item()) {
          case GamepadOverlayItem::QuitStream:
            close();
            return GamepadOverlayAction::QuitStream;
          case GamepadOverlayItem::ToggleStatsHud:
            return GamepadOverlayAction::ToggleStatsHud;
          case GamepadOverlayItem::ToggleMic:
            return GamepadOverlayAction::ToggleMic;
          case GamepadOverlayItem::ToggleGamepadMouse:
            return GamepadOverlayAction::ToggleGamepadMouse;
          case GamepadOverlayItem::Resume:
            close();
            return GamepadOverlayAction::Close;
        }
        return GamepadOverlayAction::None;
      default:
        return GamepadOverlayAction::None;
    }
  }

  bool GamepadOverlayController::on_axis_event(SDL_GamepadAxis axis, int16_t value, TimePoint now) {
    if (!open_ || axis != SDL_GAMEPAD_AXIS_LEFTY) {
      return false;
    }
    int next_dir = 0;
    if (value <= -kStickDeadzone) {
      next_dir = -1;
    } else if (value >= kStickDeadzone) {
      next_dir = 1;
    }

    if (next_dir == 0) {
      stick_dir_ = 0;
      next_repeat_at_ = {};
      return false;
    }
    if (next_dir != stick_dir_) {
      stick_dir_ = next_dir;
      next_repeat_at_ = now + kInitialRepeatDelay;
      move_selection(next_dir);
      return true;
    }
    return false;
  }

  bool GamepadOverlayController::tick(TimePoint now) {
    if (!open_ || stick_dir_ == 0 || next_repeat_at_ == TimePoint {}) {
      return false;
    }
    if (now >= next_repeat_at_) {
      next_repeat_at_ = now + kRepeatInterval;
      move_selection(stick_dir_);
      return true;
    }
    return false;
  }

  std::string GamepadOverlayController::format_item_label(GamepadOverlayItem item, const GamepadOverlaySnapshot &snap) {
    switch (item) {
      case GamepadOverlayItem::QuitStream:
        return "QUIT STREAM";
      case GamepadOverlayItem::ToggleStatsHud:
        return snap.stats_hud_enabled ? "PERF HUD: ON" : "PERF HUD: OFF";
      case GamepadOverlayItem::ToggleMic:
        if (!snap.mic_supported) {
          return "MICROPHONE: N/A";
        }
        if (snap.mic_muted) {
          return "MICROPHONE: MUTED";
        }
        return snap.mic_active ? "MICROPHONE: ON" : "MICROPHONE: AUTO";
      case GamepadOverlayItem::ToggleGamepadMouse:
        return snap.gamepad_mouse_enabled ? "PAD MOUSE: ON" : "PAD MOUSE: OFF";
      case GamepadOverlayItem::Resume:
        return "RESUME GAME";
    }
    return "";
  }

  std::string GamepadOverlayController::format_status_footer(const GamepadOverlaySnapshot &snap) {
    char buf[128];
    const char *codec = snap.codec_label.empty() ? "VIDEO" : snap.codec_label.c_str();
    std::snprintf(
      buf,
      sizeof(buf),
      "%dx%d %.0fFPS  %s %s  RTT %uMS",
      snap.width,
      snap.height,
      std::max(0.0, snap.fps),
      codec,
      snap.hardware_decode ? "HW" : "SW",
      static_cast<unsigned int>(snap.rtt_ms)
    );
    return std::string(buf);
  }

  void GamepadMouseState::set_enabled(bool enabled) {
    enabled_ = enabled;
    if (!enabled_) {
      reset_motion();
    }
  }

  void GamepadMouseState::set_stick(int16_t rx, int16_t ry) {
    rx_ = rx;
    ry_ = ry;
  }

  void GamepadMouseState::update_triggers(
    uint8_t left_trigger,
    uint8_t right_trigger,
    int &left_click_changed,
    int &right_click_changed
  ) {
    left_click_changed = 0;
    right_click_changed = 0;
    if (!enabled_) {
      return;
    }

    if (!left_down_ && right_trigger >= kTriggerPressThreshold) {
      left_down_ = true;
      left_click_changed = 1;
    } else if (left_down_ && right_trigger <= kTriggerReleaseThreshold) {
      left_down_ = false;
      left_click_changed = -1;
    }

    if (!right_down_ && left_trigger >= kTriggerPressThreshold) {
      right_down_ = true;
      right_click_changed = 1;
    } else if (right_down_ && left_trigger <= kTriggerReleaseThreshold) {
      right_down_ = false;
      right_click_changed = -1;
    }
  }

  bool GamepadMouseState::step_cursor(float dt_sec, int &dx_out, int &dy_out) {
    dx_out = 0;
    dy_out = 0;
    if (!enabled_ || dt_sec <= 0.0f) {
      return false;
    }
    const float dt = std::min(dt_sec, 0.1f);
    const float vx = normalized_stick_axis(rx_, kStickDeadzone) * kMaxSpeedPxPerSec;
    const float vy = normalized_stick_axis(ry_, kStickDeadzone) * kMaxSpeedPxPerSec;
    if (vx == 0.0f && vy == 0.0f) {
      return false;
    }
    acc_x_ += vx * dt;
    acc_y_ += vy * dt;
    dx_out = static_cast<int>(std::trunc(acc_x_));
    dy_out = static_cast<int>(std::trunc(acc_y_));
    acc_x_ -= static_cast<float>(dx_out);
    acc_y_ -= static_cast<float>(dy_out);
    return dx_out != 0 || dy_out != 0;
  }

  void GamepadMouseState::reset_motion() {
    rx_ = 0;
    ry_ = 0;
    acc_x_ = 0.0f;
    acc_y_ = 0.0f;
    left_down_ = false;
    right_down_ = false;
  }

  GamepadOverlayCache::~GamepadOverlayCache() {
    reset();
  }

  void GamepadOverlayCache::reset() {
    if (texture_ != nullptr) {
      SDL_DestroyTexture(texture_);
      texture_ = nullptr;
    }
    renderer_ = nullptr;
    panel_w_ = 0;
    panel_h_ = 0;
    scale_ = 0;
    cached_selected_ = -1;
    cached_lines_.clear();
  }

  void GamepadOverlayCache::render(
    SDL_Renderer *renderer,
    int output_w,
    int output_h,
    int selected_index,
    const GamepadOverlaySnapshot &snap
  ) {
    if (renderer == nullptr || output_w <= 0 || output_h <= 0) {
      return;
    }

    // Full-screen translucent scrim so the menu pops cleanly over live gameplay.
    SDL_BlendMode prev_blend = SDL_BLENDMODE_NONE;
    SDL_GetRenderDrawBlendMode(renderer, &prev_blend);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 148);
    const SDL_FRect full {0.0f, 0.0f, static_cast<float>(output_w), static_cast<float>(output_h)};
    SDL_RenderFillRect(renderer, &full);
    SDL_SetRenderDrawBlendMode(renderer, prev_blend);

    std::vector<std::string> lines;
    lines.reserve(7);
    lines.push_back("SIDELANTERN MENU");
    for (int i = 0; i < GamepadOverlayController::kItemCount; ++i) {
      lines.push_back(GamepadOverlayController::format_item_label(static_cast<GamepadOverlayItem>(i), snap));
    }
    lines.push_back(GamepadOverlayController::format_status_footer(snap));
    lines.push_back("A: SELECT   B: BACK");

    size_t max_chars = 0;
    for (const auto &l : lines) {
      max_chars = std::max(max_chars, l.size());
    }

    const int max_scale = (output_h >= 1200) ? 3 : 2;
    int scale = 1;
    for (int candidate = max_scale; candidate >= 1; --candidate) {
      const int req_w = (static_cast<int>(max_chars) * GLYPH_ADV + 44) * candidate;
      const int req_h = (static_cast<int>(lines.size()) * 16 + 34) * candidate;
      if (req_w <= output_w - 32 && req_h <= output_h - 32) {
        scale = candidate;
        break;
      }
    }

    const int pad_x = 18 * scale;
    const int pad_y = 14 * scale;
    const int header_h = 16 * scale;
    const int row_h = 16 * scale;
    const int sep_gap = 8 * scale;
    const int footer_h = 12 * scale;
    const int panel_w = std::min(static_cast<int>(max_chars) * GLYPH_ADV * scale + pad_x * 2 + 12 * scale, std::max(0, output_w - 24));
    const int panel_h = std::min(
      pad_y * 2 + header_h + sep_gap + GamepadOverlayController::kItemCount * row_h + sep_gap + footer_h * 2 + 4 * scale,
      std::max(0, output_h - 24)
    );
    if (panel_w <= 0 || panel_h <= 0) {
      return;
    }

    const bool needs_new = (texture_ == nullptr || renderer_ != renderer || panel_w_ != panel_w || panel_h_ != panel_h);
    const bool needs_upload = needs_new || scale_ != scale || cached_selected_ != selected_index || cached_lines_ != lines;

    if (needs_new) {
      if (texture_ != nullptr) {
        SDL_DestroyTexture(texture_);
        texture_ = nullptr;
      }
      renderer_ = renderer;
      texture_ = create_overlay_texture(renderer, panel_w, panel_h);
      if (texture_ == nullptr) {
        return;
      }
      panel_w_ = panel_w;
      panel_h_ = panel_h;
    }

    if (needs_upload) {
      std::vector<uint8_t> pixels(static_cast<size_t>(panel_w) * static_cast<size_t>(panel_h) * 4u, 0);
      // Dark-glass background: rgba(16, 22, 20, 236).
      for (size_t i = 0; i < pixels.size(); i += 4u) {
        pixels[i + 0] = 16;
        pixels[i + 1] = 22;
        pixels[i + 2] = 20;
        pixels[i + 3] = 236;
      }
      constexpr RgbaColor kBorder {148, 212, 172, 110};
      constexpr RgbaColor kTitle {245, 216, 148, 255};
      constexpr RgbaColor kItemNormal {224, 236, 228, 235};
      constexpr RgbaColor kItemSelected {255, 255, 255, 255};
      constexpr RgbaColor kSelectBg {52, 152, 102, 92};
      constexpr RgbaColor kSelectBar {130, 232, 168, 255};
      constexpr RgbaColor kQuitBar {245, 118, 98, 255};
      constexpr RgbaColor kFooter {162, 184, 172, 215};
      constexpr RgbaColor kDivider {255, 255, 255, 34};

      // Border
      fill_rect(pixels, panel_w, panel_h, 0, 0, panel_w, scale, kBorder);
      fill_rect(pixels, panel_w, panel_h, 0, panel_h - scale, panel_w, scale, kBorder);
      fill_rect(pixels, panel_w, panel_h, 0, 0, scale, panel_h, kBorder);
      fill_rect(pixels, panel_w, panel_h, panel_w - scale, 0, scale, panel_h, kBorder);

      int y = pad_y;
      rasterize_text(pixels, panel_w, panel_h, pad_x, y + 3 * scale, scale, lines[0], kTitle);
      y += header_h;
      fill_rect(pixels, panel_w, panel_h, pad_x, y + (sep_gap / 2), panel_w - pad_x * 2, std::max(1, scale / 2), kDivider);
      y += sep_gap;

      for (int i = 0; i < GamepadOverlayController::kItemCount; ++i) {
        const bool is_sel = (i == selected_index);
        if (is_sel) {
          fill_rect(pixels, panel_w, panel_h, pad_x - 6 * scale, y, panel_w - (pad_x - 6 * scale) * 2, row_h - 2 * scale, kSelectBg);
          const RgbaColor bar = (i == static_cast<int>(GamepadOverlayItem::QuitStream)) ? kQuitBar : kSelectBar;
          fill_rect(pixels, panel_w, panel_h, pad_x - 6 * scale, y, 3 * scale, row_h - 2 * scale, bar);
          rasterize_text(pixels, panel_w, panel_h, pad_x, y + 3 * scale, scale, ">", bar);
        }
        const RgbaColor fg = is_sel ? kItemSelected : kItemNormal;
        rasterize_text(pixels, panel_w, panel_h, pad_x + 10 * scale, y + 3 * scale, scale, lines[static_cast<size_t>(i + 1)], fg);
        y += row_h;
      }

      fill_rect(pixels, panel_w, panel_h, pad_x, y + (sep_gap / 2), panel_w - pad_x * 2, std::max(1, scale / 2), kDivider);
      y += sep_gap;
      rasterize_text(pixels, panel_w, panel_h, pad_x, y + 2 * scale, scale, lines[6], kFooter);
      y += footer_h + 2 * scale;
      rasterize_text(pixels, panel_w, panel_h, pad_x, y + 2 * scale, scale, lines[7], kTitle);

      if (!SDL_UpdateTexture(texture_, nullptr, pixels.data(), panel_w * 4)) {
        return;
      }
      scale_ = scale;
      cached_selected_ = selected_index;
      cached_lines_ = lines;
      ++rebuild_count_;
    }

    const SDL_FRect dst {
      static_cast<float>((output_w - panel_w) / 2),
      static_cast<float>((output_h - panel_h) / 2),
      static_cast<float>(panel_w),
      static_cast<float>(panel_h),
    };
    SDL_RenderTexture(renderer, texture_, nullptr, &dst);
  }

}  // namespace sidelantern::player
