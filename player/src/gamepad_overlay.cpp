/**
 * @file player/src/gamepad_overlay.cpp
 * @brief Right-edge bilingual glass slide-over sidebar, gamepad-mouse, and trackpad-mouse implementation.
 */
#include "gamepad_overlay.h"

#include "sidebar_font.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <Limelight.h>
#include <vector>

namespace sidelantern::player {

  namespace {

    struct RgbaColor {
      uint8_t r;
      uint8_t g;
      uint8_t b;
      uint8_t a;
    };

    void blend_pixel_over(uint8_t *dst, RgbaColor src, uint8_t alpha_scale = 255) {
      const float sa = (static_cast<float>(src.a) * static_cast<float>(alpha_scale)) / (255.0f * 255.0f);
      if (sa <= 0.0f) {
        return;
      }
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

    /**
     * @brief Signed distance to an axis-aligned rounded rectangle (negative inside).
     */
    float rounded_box_sdf(float px, float py, float cx, float cy, float half_w, float half_h, float radius) {
      const float qx = std::fabs(px - cx) - (half_w - radius);
      const float qy = std::fabs(py - cy) - (half_h - radius);
      const float outside = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f));
      const float inside = std::min(std::max(qx, qy), 0.0f);
      return outside + inside - radius;
    }

    void fill_rounded_rect(
      std::vector<uint8_t> &px,
      int buf_w,
      int buf_h,
      float x0,
      float y0,
      float w,
      float h,
      float radius,
      RgbaColor color
    ) {
      if (w <= 0.0f || h <= 0.0f) {
        return;
      }
      const float r = std::clamp(radius, 0.0f, std::min(w, h) * 0.5f);
      const float cx = x0 + w * 0.5f;
      const float cy = y0 + h * 0.5f;
      const float hw = w * 0.5f;
      const float hh = h * 0.5f;
      const int ix0 = std::max(0, static_cast<int>(std::floor(x0 - 1.0f)));
      const int iy0 = std::max(0, static_cast<int>(std::floor(y0 - 1.0f)));
      const int ix1 = std::min(buf_w, static_cast<int>(std::ceil(x0 + w + 1.0f)));
      const int iy1 = std::min(buf_h, static_cast<int>(std::ceil(y0 + h + 1.0f)));
      for (int y = iy0; y < iy1; ++y) {
        uint8_t *row = px.data() + static_cast<size_t>(y * buf_w) * 4u;
        const float py = static_cast<float>(y) + 0.5f;
        for (int x = ix0; x < ix1; ++x) {
          const float px_f = static_cast<float>(x) + 0.5f;
          const float d = rounded_box_sdf(px_f, py, cx, cy, hw, hh, r);
          const float coverage = std::clamp(0.5f - d, 0.0f, 1.0f);
          if (coverage > 0.0f) {
            blend_pixel_over(row + static_cast<size_t>(x) * 4u, color, static_cast<uint8_t>(std::lround(coverage * 255.0f)));
          }
        }
      }
    }

    void stroke_rounded_rect(
      std::vector<uint8_t> &px,
      int buf_w,
      int buf_h,
      float x0,
      float y0,
      float w,
      float h,
      float radius,
      float thickness,
      RgbaColor color
    ) {
      if (w <= 0.0f || h <= 0.0f || thickness <= 0.0f) {
        return;
      }
      const float r = std::clamp(radius, 0.0f, std::min(w, h) * 0.5f);
      const float cx = x0 + w * 0.5f;
      const float cy = y0 + h * 0.5f;
      const float hw = w * 0.5f;
      const float hh = h * 0.5f;
      const float half_t = thickness * 0.5f;
      const int ix0 = std::max(0, static_cast<int>(std::floor(x0 - thickness - 1.0f)));
      const int iy0 = std::max(0, static_cast<int>(std::floor(y0 - thickness - 1.0f)));
      const int ix1 = std::min(buf_w, static_cast<int>(std::ceil(x0 + w + thickness + 1.0f)));
      const int iy1 = std::min(buf_h, static_cast<int>(std::ceil(y0 + h + thickness + 1.0f)));
      for (int y = iy0; y < iy1; ++y) {
        uint8_t *row = px.data() + static_cast<size_t>(y * buf_w) * 4u;
        const float py = static_cast<float>(y) + 0.5f;
        for (int x = ix0; x < ix1; ++x) {
          const float px_f = static_cast<float>(x) + 0.5f;
          const float d = std::fabs(rounded_box_sdf(px_f, py, cx, cy, hw, hh, r)) - half_t;
          const float coverage = std::clamp(0.5f - d, 0.0f, 1.0f);
          if (coverage > 0.0f) {
            blend_pixel_over(row + static_cast<size_t>(x) * 4u, color, static_cast<uint8_t>(std::lround(coverage * 255.0f)));
          }
        }
      }
    }

    float sample_glyph_bilinear(const sidebar_font::GlyphMetrics &glyph, float sx, float sy) {
      if (sx < -0.5f || sy < -0.5f || sx >= static_cast<float>(glyph.width) - 0.5f || sy >= static_cast<float>(glyph.height) - 0.5f) {
        return 0.0f;
      }
      const int x0 = static_cast<int>(std::floor(sx));
      const int y0 = static_cast<int>(std::floor(sy));
      const float fx = sx - static_cast<float>(x0);
      const float fy = sy - static_cast<float>(y0);
      const float a00 = static_cast<float>(sidebar_font::sample_alpha(glyph, x0, y0));
      const float a10 = static_cast<float>(sidebar_font::sample_alpha(glyph, x0 + 1, y0));
      const float a01 = static_cast<float>(sidebar_font::sample_alpha(glyph, x0, y0 + 1));
      const float a11 = static_cast<float>(sidebar_font::sample_alpha(glyph, x0 + 1, y0 + 1));
      const float top = a00 + (a10 - a00) * fx;
      const float bot = a01 + (a11 - a01) * fx;
      return top + (bot - top) * fy;
    }

    float measure_text_width(const std::string &utf8, float em_px) {
      const float s = em_px / static_cast<float>(sidebar_font::kFontEmSize);
      float w = 0.0f;
      const char *ptr = utf8.data();
      const char *end = ptr + utf8.size();
      while (ptr < end) {
        const uint32_t cp = sidebar_font::next_utf8_codepoint(ptr, end);
        const auto *g = sidebar_font::find_glyph(cp);
        if (g == nullptr) {
          g = sidebar_font::find_glyph('?');
        }
        if (g != nullptr) {
          w += static_cast<float>(g->advance) * s;
        }
      }
      return w;
    }

    void draw_text_utf8(
      std::vector<uint8_t> &px,
      int buf_w,
      int buf_h,
      float x,
      float y_top,
      float em_px,
      const std::string &utf8,
      RgbaColor color,
      float max_width = 0.0f
    ) {
      if (utf8.empty() || em_px <= 0.0f) {
        return;
      }
      const float s = em_px / static_cast<float>(sidebar_font::kFontEmSize);
      const float inv_s = 1.0f / s;
      float pen_x = x;
      const char *ptr = utf8.data();
      const char *end = ptr + utf8.size();
      while (ptr < end) {
        const uint32_t cp = sidebar_font::next_utf8_codepoint(ptr, end);
        const auto *g = sidebar_font::find_glyph(cp);
        if (g == nullptr) {
          g = sidebar_font::find_glyph('?');
        }
        if (g == nullptr) {
          continue;
        }
        const float adv = static_cast<float>(g->advance) * s;
        if (max_width > 0.0f && (pen_x - x) + adv > max_width) {
          break;
        }
        if (g->width > 0 && g->height > 0) {
          const float gx0 = pen_x + static_cast<float>(g->x_offset) * s;
          const float gy0 = y_top + static_cast<float>(g->y_offset) * s;
          const float gw = static_cast<float>(g->width) * s;
          const float gh = static_cast<float>(g->height) * s;
          const int ix0 = std::max(0, static_cast<int>(std::floor(gx0)));
          const int iy0 = std::max(0, static_cast<int>(std::floor(gy0)));
          const int ix1 = std::min(buf_w, static_cast<int>(std::ceil(gx0 + gw)));
          const int iy1 = std::min(buf_h, static_cast<int>(std::ceil(gy0 + gh)));
          for (int py = iy0; py < iy1; ++py) {
            uint8_t *row = px.data() + static_cast<size_t>(py * buf_w) * 4u;
            const float sy = (static_cast<float>(py) + 0.5f - gy0) * inv_s - 0.5f;
            for (int pxi = ix0; pxi < ix1; ++pxi) {
              const float sx = (static_cast<float>(pxi) + 0.5f - gx0) * inv_s - 0.5f;
              const float alpha_f = sample_glyph_bilinear(*g, sx, sy);
              if (alpha_f > 1.0f) {
                blend_pixel_over(
                  row + static_cast<size_t>(pxi) * 4u,
                  color,
                  static_cast<uint8_t>(std::lround(std::clamp(alpha_f, 0.0f, 255.0f)))
                );
              }
            }
          }
        }
        pen_x += adv;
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
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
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
      // Quadratic curve gives fine precision near center and responsive travel at full deflection.
      const float curved = clamped * clamped;
      return raw < 0 ? -curved : curved;
    }

    int update_source_bit(uint8_t &sources, uint8_t bit, bool pressed) {
      const bool was_down = (sources != 0);
      if (pressed) {
        sources |= bit;
      } else {
        sources &= static_cast<uint8_t>(~bit);
      }
      const bool is_down = (sources != 0);
      if (!was_down && is_down) {
        return 1;
      }
      if (was_down && !is_down) {
        return -1;
      }
      return 0;
    }

    bool point_in_rect(const SDL_FRect &r, float x, float y) {
      return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h;
    }

  }  // namespace

  int GamepadOverlayLayout::hit_test(float x, float y) const {
    if (!point_in_rect(panel_rect, x, y)) {
      return kHitScrim;
    }
    for (int i = 0; i < static_cast<int>(item_rects.size()); ++i) {
      if (point_in_rect(item_rects[static_cast<size_t>(i)], x, y)) {
        return i;
      }
    }
    return kHitPanel;
  }

  GamepadOverlayLayout compute_sidebar_layout(int output_w, int output_h) {
    GamepadOverlayLayout layout;
    if (output_w <= 0 || output_h <= 0) {
      return layout;
    }
    const float s = std::clamp(static_cast<float>(output_h) / 800.0f, 0.68f, 2.2f);
    layout.scale = s;

    const float target_w = 368.0f * s;
    const float panel_w = std::min(target_w, std::max(220.0f, static_cast<float>(output_w) * 0.82f));
    const float panel_x = static_cast<float>(output_w) - panel_w;
    layout.panel_rect = SDL_FRect {panel_x, 0.0f, panel_w, static_cast<float>(output_h)};

    const float pad_x = 22.0f * s;
    const float card_w = std::max(40.0f, panel_w - pad_x * 2.0f);
    const float header_bottom = 104.0f * s;
    const float card_gap = 12.0f * s;
    const float normal_card_h = 62.0f * s;
    const float subtitle_card_h = 84.0f * s;
    const float quit_card_h = 56.0f * s;
    const float footer_area_h = 58.0f * s;

    float y = header_bottom;
    layout.item_rects[0] = SDL_FRect {panel_x + pad_x, y, card_w, normal_card_h};
    y += normal_card_h + card_gap;
    layout.item_rects[1] = SDL_FRect {panel_x + pad_x, y, card_w, normal_card_h};
    y += normal_card_h + card_gap;
    layout.item_rects[2] = SDL_FRect {panel_x + pad_x, y, card_w, subtitle_card_h};

    const float quit_y_floor = y + subtitle_card_h + card_gap;
    const float quit_y_bottom = static_cast<float>(output_h) - footer_area_h - quit_card_h;
    const float quit_y = std::max(quit_y_floor, quit_y_bottom);
    layout.item_rects[3] = SDL_FRect {panel_x + pad_x, quit_y, card_w, quit_card_h};

    return layout;
  }

  bool GamepadOverlayController::set_selected_index(int index) {
    if (index < 0 || index >= kItemCount || index == selected_index_) {
      return false;
    }
    selected_index_ = index;
    return true;
  }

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

  GamepadOverlayAction GamepadOverlayController::activate_item(GamepadOverlayItem item) {
    switch (item) {
      case GamepadOverlayItem::ToggleStatsHud:
        return GamepadOverlayAction::ToggleStatsHud;
      case GamepadOverlayItem::ToggleMic:
        return GamepadOverlayAction::ToggleMic;
      case GamepadOverlayItem::ToggleGamepadMouse:
        return GamepadOverlayAction::ToggleGamepadMouse;
      case GamepadOverlayItem::QuitStream:
        close();
        return GamepadOverlayAction::QuitStream;
    }
    return GamepadOverlayAction::None;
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
        return activate_item(selected_item());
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

  std::string GamepadOverlayController::format_title(OverlayLanguage lang) {
    return lang == OverlayLanguage::ZhCN ? "串流设置" : "Stream Menu";
  }

  std::string GamepadOverlayController::format_item_label(GamepadOverlayItem item, const GamepadOverlaySnapshot &snap) {
    const bool zh = (snap.language == OverlayLanguage::ZhCN);
    switch (item) {
      case GamepadOverlayItem::ToggleStatsHud:
        return zh ? "性能监控" : "Performance HUD";
      case GamepadOverlayItem::ToggleMic:
        return zh ? "麦克风转发" : "Microphone";
      case GamepadOverlayItem::ToggleGamepadMouse:
        return zh ? "手柄模拟鼠标" : "Gamepad Mouse";
      case GamepadOverlayItem::QuitStream:
        return zh ? "退出串流" : "Quit Stream";
    }
    return "";
  }

  std::string GamepadOverlayController::format_item_subtitle(GamepadOverlayItem item, OverlayLanguage lang) {
    if (item != GamepadOverlayItem::ToggleGamepadMouse) {
      return "";
    }
    return lang == OverlayLanguage::ZhCN
             ? "A/RT 左键 · B/LT 右键 · 右摇杆滚轮"
             : "A/RT Left · B/LT Right · RS Scroll";
  }

  std::string GamepadOverlayController::format_item_badge(GamepadOverlayItem item, const GamepadOverlaySnapshot &snap) {
    const bool zh = (snap.language == OverlayLanguage::ZhCN);
    switch (item) {
      case GamepadOverlayItem::ToggleStatsHud:
        return snap.stats_hud_enabled ? (zh ? "开" : "ON") : (zh ? "关" : "OFF");
      case GamepadOverlayItem::ToggleMic:
        if (!snap.mic_supported) {
          return zh ? "不可用" : "N/A";
        }
        if (snap.mic_muted) {
          return zh ? "已静音" : "MUTED";
        }
        return snap.mic_active ? (zh ? "开" : "ON") : (zh ? "自动" : "AUTO");
      case GamepadOverlayItem::ToggleGamepadMouse:
        return snap.gamepad_mouse_enabled ? (zh ? "开" : "ON") : (zh ? "关" : "OFF");
      case GamepadOverlayItem::QuitStream:
        return "";
    }
    return "";
  }

  std::string GamepadOverlayController::format_status_footer(const GamepadOverlaySnapshot &snap) {
    char buf[128];
    const char *codec = snap.codec_label.empty() ? "VIDEO" : snap.codec_label.c_str();
    std::snprintf(
      buf,
      sizeof(buf),
      "%dx%d · %.0fFPS · %s %s · %ums",
      snap.width,
      snap.height,
      std::max(0.0, snap.fps),
      codec,
      snap.hardware_decode ? "HW" : "SW",
      static_cast<unsigned int>(snap.rtt_ms)
    );
    return std::string(buf);
  }

  std::string GamepadOverlayController::format_footer_hint(OverlayLanguage lang) {
    return lang == OverlayLanguage::ZhCN
             ? "A 确认 · B 关闭 · 方向键选择"
             : "A Select · B Close · D-Pad Navigate";
  }

  void GamepadMouseState::set_enabled(bool enabled) {
    enabled_ = enabled;
    if (!enabled_) {
      reset_motion();
    }
  }

  void GamepadMouseState::set_move_stick(int16_t lx, int16_t ly) {
    lx_ = lx;
    ly_ = ly;
  }

  void GamepadMouseState::set_scroll_stick(int16_t rx, int16_t ry) {
    rx_ = rx;
    ry_ = ry;
  }

  GamepadMouseButtonEvent GamepadMouseState::update_button(SDL_GamepadButton button, bool is_down) {
    GamepadMouseButtonEvent ev;
    if (!enabled_) {
      return ev;
    }
    switch (button) {
      case SDL_GAMEPAD_BUTTON_SOUTH:  // A -> Left Click
        ev.consumed = true;
        ev.li_button = BUTTON_LEFT;
        ev.action = update_source_bit(left_sources_, kSourceButton, is_down);
        return ev;
      case SDL_GAMEPAD_BUTTON_EAST:  // B -> Right Click
        ev.consumed = true;
        ev.li_button = BUTTON_RIGHT;
        ev.action = update_source_bit(right_sources_, kSourceButton, is_down);
        return ev;
      case SDL_GAMEPAD_BUTTON_WEST:  // X -> Middle Click
        ev.consumed = true;
        ev.li_button = BUTTON_MIDDLE;
        ev.action = update_source_bit(middle_sources_, kSourceButton, is_down);
        return ev;
      default:
        return ev;
    }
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

    if (!r2_trigger_down_ && right_trigger >= kTriggerPressThreshold) {
      r2_trigger_down_ = true;
      left_click_changed = update_source_bit(left_sources_, kSourceTrigger, true);
    } else if (r2_trigger_down_ && right_trigger <= kTriggerReleaseThreshold) {
      r2_trigger_down_ = false;
      left_click_changed = update_source_bit(left_sources_, kSourceTrigger, false);
    }

    if (!l2_trigger_down_ && left_trigger >= kTriggerPressThreshold) {
      l2_trigger_down_ = true;
      right_click_changed = update_source_bit(right_sources_, kSourceTrigger, true);
    } else if (l2_trigger_down_ && left_trigger <= kTriggerReleaseThreshold) {
      l2_trigger_down_ = false;
      right_click_changed = update_source_bit(right_sources_, kSourceTrigger, false);
    }
  }

  bool GamepadMouseState::step_cursor(float dt_sec, int &dx_out, int &dy_out) {
    dx_out = 0;
    dy_out = 0;
    if (!enabled_ || dt_sec <= 0.0f) {
      return false;
    }
    const float dt = std::min(dt_sec, 0.1f);
    const float vx = normalized_stick_axis(lx_, kStickDeadzone) * kMaxSpeedPxPerSec;
    const float vy = normalized_stick_axis(ly_, kStickDeadzone) * kMaxSpeedPxPerSec;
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

  bool GamepadMouseState::step_scroll(float dt_sec, int &v_scroll_out, int &h_scroll_out) {
    v_scroll_out = 0;
    h_scroll_out = 0;
    if (!enabled_ || dt_sec <= 0.0f) {
      return false;
    }
    const float dt = std::min(dt_sec, 0.1f);
    // Stick UP (negative SDL ry) scrolls UP (positive Moonlight high-res scroll).
    const float sv = -normalized_stick_axis(ry_, kStickDeadzone) * kMaxScrollUnitsPerSec;
    const float sh = normalized_stick_axis(rx_, kStickDeadzone) * kMaxScrollUnitsPerSec;
    if (sv == 0.0f && sh == 0.0f) {
      return false;
    }
    scroll_acc_v_ += sv * dt;
    scroll_acc_h_ += sh * dt;
    v_scroll_out = static_cast<int>(std::trunc(scroll_acc_v_));
    h_scroll_out = static_cast<int>(std::trunc(scroll_acc_h_));
    scroll_acc_v_ -= static_cast<float>(v_scroll_out);
    scroll_acc_h_ -= static_cast<float>(h_scroll_out);
    return v_scroll_out != 0 || h_scroll_out != 0;
  }

  void GamepadMouseState::reset_motion() {
    lx_ = 0;
    ly_ = 0;
    rx_ = 0;
    ry_ = 0;
    acc_x_ = 0.0f;
    acc_y_ = 0.0f;
    scroll_acc_v_ = 0.0f;
    scroll_acc_h_ = 0.0f;
    left_sources_ = 0;
    right_sources_ = 0;
    middle_sources_ = 0;
    r2_trigger_down_ = false;
    l2_trigger_down_ = false;
  }

  int GamepadTouchpadMouse::PadState::active_count() const {
    int count = 0;
    for (const auto &f : fingers) {
      if (f.active) {
        ++count;
      }
    }
    return count;
  }

  void GamepadTouchpadMouse::on_touch_down(int touchpad, int finger, float x, float y, uint64_t timestamp_ns) {
    if (touchpad < 0 || touchpad >= kMaxTouchpads || finger < 0 || finger >= kMaxFingers) {
      return;
    }
    auto &pad = pads_[static_cast<size_t>(touchpad)];
    const int before = pad.active_count();
    if (before == 0) {
      pad.max_simultaneous = 0;
      pad.tap_disqualified = false;
      pad.move_acc_x = 0.0f;
      pad.move_acc_y = 0.0f;
      pad.scroll_acc_v = 0.0f;
      pad.scroll_acc_h = 0.0f;
    }
    auto &f = pad.fingers[static_cast<size_t>(finger)];
    f.active = true;
    f.start_x = x;
    f.start_y = y;
    f.last_x = x;
    f.last_y = y;
    f.travel = 0.0f;
    f.down_time_ns = timestamp_ns;

    const int after = pad.active_count();
    pad.max_simultaneous = std::max(pad.max_simultaneous, after);
  }

  TouchpadMouseOutput GamepadTouchpadMouse::on_touch_motion(
    int touchpad,
    int finger,
    float x,
    float y,
    uint64_t timestamp_ns
  ) {
    TouchpadMouseOutput out;
    if (touchpad < 0 || touchpad >= kMaxTouchpads || finger < 0 || finger >= kMaxFingers) {
      return out;
    }
    auto &pad = pads_[static_cast<size_t>(touchpad)];
    auto &f = pad.fingers[static_cast<size_t>(finger)];
    if (!f.active) {
      return out;
    }
    const float dx = x - f.last_x;
    const float dy = y - f.last_y;
    f.last_x = x;
    f.last_y = y;

    if (std::fabs(dx) > kMaxDeltaJump || std::fabs(dy) > kMaxDeltaJump) {
      return out;
    }

    f.travel += std::hypot(dx, dy);
    if (f.travel > kTapMaxTravel || (timestamp_ns > f.down_time_ns && (timestamp_ns - f.down_time_ns) > kTapMaxDurationNs)) {
      pad.tap_disqualified = true;
    }

    const int active = pad.active_count();
    if (active == 1) {
      pad.move_acc_x += dx * kMoveSensitivityPx;
      pad.move_acc_y += dy * kMoveSensitivityPx;
      out.move_dx = static_cast<int>(std::trunc(pad.move_acc_x));
      out.move_dy = static_cast<int>(std::trunc(pad.move_acc_y));
      pad.move_acc_x -= static_cast<float>(out.move_dx);
      pad.move_acc_y -= static_cast<float>(out.move_dy);
    } else if (active >= 2) {
      // Average movement across active fingers so two-finger scroll stays smooth.
      const float inv_n = 1.0f / static_cast<float>(active);
      // Natural scroll: moving fingers down (+dy) scrolls content up (+scroll_v).
      pad.scroll_acc_v += dy * kScrollSensitivityUnits * inv_n;
      pad.scroll_acc_h += -dx * kScrollSensitivityUnits * inv_n;
      out.scroll_v = static_cast<int>(std::trunc(pad.scroll_acc_v));
      out.scroll_h = static_cast<int>(std::trunc(pad.scroll_acc_h));
      pad.scroll_acc_v -= static_cast<float>(out.scroll_v);
      pad.scroll_acc_h -= static_cast<float>(out.scroll_h);
    }
    return out;
  }

  TouchpadMouseOutput GamepadTouchpadMouse::on_touch_up(
    int touchpad,
    int finger,
    float x,
    float y,
    uint64_t timestamp_ns
  ) {
    TouchpadMouseOutput out;
    if (touchpad < 0 || touchpad >= kMaxTouchpads || finger < 0 || finger >= kMaxFingers) {
      return out;
    }
    auto &pad = pads_[static_cast<size_t>(touchpad)];
    auto &f = pad.fingers[static_cast<size_t>(finger)];
    if (!f.active) {
      return out;
    }
    const float final_dx = x - f.last_x;
    const float final_dy = y - f.last_y;
    if (std::fabs(final_dx) <= kMaxDeltaJump && std::fabs(final_dy) <= kMaxDeltaJump) {
      f.travel += std::hypot(final_dx, final_dy);
    }
    const uint64_t held_ns = timestamp_ns >= f.down_time_ns ? (timestamp_ns - f.down_time_ns) : 0;
    if (f.travel > kTapMaxTravel || held_ns > kTapMaxDurationNs) {
      pad.tap_disqualified = true;
    }

    f.active = false;
    if (pad.active_count() == 0) {
      if (!pad.tap_disqualified) {
        if (pad.max_simultaneous == 1) {
          out.left_click = true;
        } else if (pad.max_simultaneous >= 2) {
          out.right_click = true;
        }
      }
      pad.max_simultaneous = 0;
      pad.tap_disqualified = false;
      pad.move_acc_x = 0.0f;
      pad.move_acc_y = 0.0f;
      pad.scroll_acc_v = 0.0f;
      pad.scroll_acc_h = 0.0f;
    }
    return out;
  }

  bool GamepadTouchpadMouse::has_active_touch() const {
    for (const auto &pad : pads_) {
      if (pad.active_count() > 0) {
        return true;
      }
    }
    return false;
  }

  int GamepadTouchpadMouse::max_active_fingers_on_pad() const {
    int best = 0;
    for (const auto &pad : pads_) {
      best = std::max(best, pad.active_count());
    }
    return best;
  }

  void GamepadTouchpadMouse::reset() {
    pads_ = {};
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
    cached_selected_ = -1;
    cached_signature_.clear();
  }

  GamepadOverlayLayout GamepadOverlayCache::render(
    SDL_Renderer *renderer,
    int output_w,
    int output_h,
    int selected_index,
    const GamepadOverlaySnapshot &snap
  ) {
    const GamepadOverlayLayout layout = compute_sidebar_layout(output_w, output_h);
    if (renderer == nullptr || output_w <= 0 || output_h <= 0) {
      return layout;
    }

    const int panel_w = std::max(1, static_cast<int>(std::lround(layout.panel_rect.w)));
    const int panel_h = std::max(1, static_cast<int>(std::lround(layout.panel_rect.h)));
    const float panel_x = layout.panel_rect.x;
    const float s = layout.scale;

    // Translucent dark scrim over the stream area to the left of the sidebar.
    SDL_BlendMode prev_blend = SDL_BLENDMODE_NONE;
    SDL_GetRenderDrawBlendMode(renderer, &prev_blend);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 6, 10, 12, 126);
    const SDL_FRect scrim {0.0f, 0.0f, panel_x, static_cast<float>(output_h)};
    SDL_RenderFillRect(renderer, &scrim);
    SDL_SetRenderDrawBlendMode(renderer, prev_blend);

    const std::string title = GamepadOverlayController::format_title(snap.language);
    const std::string telemetry = GamepadOverlayController::format_status_footer(snap);
    const std::string footer_hint = GamepadOverlayController::format_footer_hint(snap.language);

    std::string signature = title + "\n" + telemetry + "\n" + footer_hint;
    std::array<std::string, GamepadOverlayController::kItemCount> labels;
    std::array<std::string, GamepadOverlayController::kItemCount> subtitles;
    std::array<std::string, GamepadOverlayController::kItemCount> badges;
    std::array<bool, GamepadOverlayController::kItemCount> switch_on {
      snap.stats_hud_enabled,
      snap.mic_supported && !snap.mic_muted && snap.mic_active,
      snap.gamepad_mouse_enabled,
      false,
    };
    for (int i = 0; i < GamepadOverlayController::kItemCount; ++i) {
      const auto item = static_cast<GamepadOverlayItem>(i);
      labels[static_cast<size_t>(i)] = GamepadOverlayController::format_item_label(item, snap);
      subtitles[static_cast<size_t>(i)] = GamepadOverlayController::format_item_subtitle(item, snap.language);
      badges[static_cast<size_t>(i)] = GamepadOverlayController::format_item_badge(item, snap);
      signature += "\n" + labels[static_cast<size_t>(i)] + "|" + subtitles[static_cast<size_t>(i)] + "|" +
                   badges[static_cast<size_t>(i)] + "|" + (switch_on[static_cast<size_t>(i)] ? "1" : "0");
    }

    const bool needs_new = (texture_ == nullptr || renderer_ != renderer || panel_w_ != panel_w || panel_h_ != panel_h);
    const bool needs_upload = needs_new || cached_selected_ != selected_index || cached_lang_ != snap.language ||
                              cached_signature_ != signature;

    if (needs_new) {
      if (texture_ != nullptr) {
        SDL_DestroyTexture(texture_);
        texture_ = nullptr;
      }
      renderer_ = renderer;
      texture_ = create_overlay_texture(renderer, panel_w, panel_h);
      if (texture_ == nullptr) {
        return layout;
      }
      panel_w_ = panel_w;
      panel_h_ = panel_h;
    }

    if (needs_upload) {
      std::vector<uint8_t> pixels(static_cast<size_t>(panel_w) * static_cast<size_t>(panel_h) * 4u, 0);

      // Vertical frosted dark-glass gradient: subtle teal-slate top fading into deep charcoal bottom.
      for (int y = 0; y < panel_h; ++y) {
        const float t = static_cast<float>(y) / static_cast<float>(std::max(1, panel_h - 1));
        const uint8_t r = static_cast<uint8_t>(std::lround(17.0f - 5.0f * t));
        const uint8_t g = static_cast<uint8_t>(std::lround(26.0f - 8.0f * t));
        const uint8_t b = static_cast<uint8_t>(std::lround(29.0f - 9.0f * t));
        const uint8_t a = static_cast<uint8_t>(std::lround(230.0f + 10.0f * t));
        uint8_t *row = pixels.data() + static_cast<size_t>(y * panel_w) * 4u;
        for (int x = 0; x < panel_w; ++x) {
          row[static_cast<size_t>(x) * 4u + 0] = r;
          row[static_cast<size_t>(x) * 4u + 1] = g;
          row[static_cast<size_t>(x) * 4u + 2] = b;
          row[static_cast<size_t>(x) * 4u + 3] = a;
        }
      }

      // Crisp left-edge glass highlight border.
      const int border_w = std::max(1, static_cast<int>(std::lround(1.5f * s)));
      fill_rect(pixels, panel_w, panel_h, 0, 0, border_w, panel_h, RgbaColor {126, 224, 206, 92});

      constexpr RgbaColor kTitle {244, 250, 249, 255};
      constexpr RgbaColor kTelemetry {152, 184, 180, 225};
      constexpr RgbaColor kDivider {255, 255, 255, 28};
      constexpr RgbaColor kCardNormalBg {255, 255, 255, 16};
      constexpr RgbaColor kCardNormalBorder {255, 255, 255, 22};
      constexpr RgbaColor kCardSelectedBg {44, 198, 174, 54};
      constexpr RgbaColor kCardSelectedBorder {84, 232, 208, 165};
      constexpr RgbaColor kAccentBar {64, 228, 202, 255};
      constexpr RgbaColor kQuitBg {230, 84, 72, 34};
      constexpr RgbaColor kQuitBorder {245, 108, 94, 96};
      constexpr RgbaColor kQuitSelectedBg {232, 86, 74, 82};
      constexpr RgbaColor kQuitSelectedBorder {255, 134, 120, 220};
      constexpr RgbaColor kQuitText {255, 168, 158, 255};
      constexpr RgbaColor kQuitTextSelected {255, 236, 232, 255};
      constexpr RgbaColor kLabelNormal {226, 238, 236, 240};
      constexpr RgbaColor kLabelSelected {255, 255, 255, 255};
      constexpr RgbaColor kSubtitle {168, 194, 190, 220};
      constexpr RgbaColor kFooterHint {174, 198, 194, 215};
      constexpr RgbaColor kTrackOff {255, 255, 255, 42};
      constexpr RgbaColor kTrackOn {48, 204, 176, 235};
      constexpr RgbaColor kKnob {250, 254, 253, 255};
      constexpr RgbaColor kBadgePillBg {255, 255, 255, 28};

      const float pad_x = 22.0f * s;
      // Title & live telemetry line
      draw_text_utf8(pixels, panel_w, panel_h, pad_x, 26.0f * s, 23.0f * s, title, kTitle, static_cast<float>(panel_w) - pad_x * 2.0f);
      draw_text_utf8(pixels, panel_w, panel_h, pad_x, 62.0f * s, 12.5f * s, telemetry, kTelemetry, static_cast<float>(panel_w) - pad_x * 2.0f);
      fill_rect(
        pixels,
        panel_w,
        panel_h,
        static_cast<int>(std::lround(pad_x)),
        static_cast<int>(std::lround(88.0f * s)),
        std::max(1, static_cast<int>(std::lround(static_cast<float>(panel_w) - pad_x * 2.0f))),
        std::max(1, static_cast<int>(std::lround(1.0f * s))),
        kDivider
      );

      // Interactive cards
      for (int i = 0; i < GamepadOverlayController::kItemCount; ++i) {
        const auto item = static_cast<GamepadOverlayItem>(i);
        const bool is_sel = (i == selected_index);
        const bool is_quit = (item == GamepadOverlayItem::QuitStream);
        const SDL_FRect &global_r = layout.item_rects[static_cast<size_t>(i)];
        const float rx = global_r.x - panel_x;
        const float ry = global_r.y;
        const float rw = global_r.w;
        const float rh = global_r.h;
        const float radius = 14.0f * s;

        const RgbaColor bg = is_quit
                               ? (is_sel ? kQuitSelectedBg : kQuitBg)
                               : (is_sel ? kCardSelectedBg : kCardNormalBg);
        const RgbaColor border = is_quit
                                   ? (is_sel ? kQuitSelectedBorder : kQuitBorder)
                                   : (is_sel ? kCardSelectedBorder : kCardNormalBorder);
        fill_rounded_rect(pixels, panel_w, panel_h, rx, ry, rw, rh, radius, bg);
        stroke_rounded_rect(pixels, panel_w, panel_h, rx, ry, rw, rh, radius, is_sel ? 1.5f * s : 1.0f * s, border);

        if (is_sel) {
          const float bar_w = 4.0f * s;
          const float bar_h = rh - 20.0f * s;
          fill_rounded_rect(
            pixels,
            panel_w,
            panel_h,
            rx + 4.0f * s,
            ry + (rh - bar_h) * 0.5f,
            bar_w,
            bar_h,
            bar_w * 0.5f,
            is_quit ? kQuitSelectedBorder : kAccentBar
          );
        }

        const std::string &label = labels[static_cast<size_t>(i)];
        const std::string &subtitle = subtitles[static_cast<size_t>(i)];
        const std::string &badge = badges[static_cast<size_t>(i)];
        const float label_em = 17.5f * s;
        const float text_x = rx + 18.0f * s;

        if (is_quit) {
          const float tw = measure_text_width(label, label_em);
          const float tx = rx + (rw - tw) * 0.5f;
          const float ty = ry + (rh - label_em * 1.15f) * 0.5f;
          draw_text_utf8(pixels, panel_w, panel_h, tx, ty, label_em, label, is_sel ? kQuitTextSelected : kQuitText);
          continue;
        }

        const bool has_subtitle = !subtitle.empty();
        const float label_y = has_subtitle ? (ry + 16.0f * s) : (ry + (rh - label_em * 1.15f) * 0.5f);
        draw_text_utf8(
          pixels,
          panel_w,
          panel_h,
          text_x,
          label_y,
          label_em,
          label,
          is_sel ? kLabelSelected : kLabelNormal,
          rw - 118.0f * s
        );

        if (has_subtitle) {
          draw_text_utf8(
            pixels,
            panel_w,
            panel_h,
            text_x,
            ry + 49.0f * s,
            12.0f * s,
            subtitle,
            kSubtitle,
            rw - 34.0f * s
          );
        }

        // Right-side toggle switch or muted/N/A/auto pill badge
        const bool is_mic_special = (item == GamepadOverlayItem::ToggleMic && (!snap.mic_supported || snap.mic_muted || !snap.mic_active));
        const float center_y = has_subtitle ? (ry + 27.0f * s) : (ry + rh * 0.5f);
        if (is_mic_special) {
          const float badge_em = 12.5f * s;
          const float bw = std::max(46.0f * s, measure_text_width(badge, badge_em) + 20.0f * s);
          const float bh = 26.0f * s;
          const float bx = rx + rw - 16.0f * s - bw;
          const float by = center_y - bh * 0.5f;
          fill_rounded_rect(pixels, panel_w, panel_h, bx, by, bw, bh, bh * 0.5f, kBadgePillBg);
          const float tw = measure_text_width(badge, badge_em);
          draw_text_utf8(
            pixels,
            panel_w,
            panel_h,
            bx + (bw - tw) * 0.5f,
            by + (bh - badge_em * 1.18f) * 0.5f,
            badge_em,
            badge,
            is_sel ? kLabelSelected : kLabelNormal
          );
        } else {
          const bool on = switch_on[static_cast<size_t>(i)];
          const float sw = 60.0f * s;
          const float sh = 28.0f * s;
          const float sx = rx + rw - 16.0f * s - sw;
          const float sy = center_y - sh * 0.5f;
          fill_rounded_rect(pixels, panel_w, panel_h, sx, sy, sw, sh, sh * 0.5f, on ? kTrackOn : kTrackOff);
          const float knob_d = 22.0f * s;
          const float knob_x = on ? (sx + sw - knob_d - 3.0f * s) : (sx + 3.0f * s);
          const float knob_y = sy + (sh - knob_d) * 0.5f;
          fill_rounded_rect(pixels, panel_w, panel_h, knob_x, knob_y, knob_d, knob_d, knob_d * 0.5f, kKnob);

          // Crisp ON/OFF / 开/关 label nestled inside the open side of the switch track
          const float b_em = 11.0f * s;
          const float b_tw = measure_text_width(badge, b_em);
          const float open_w = sw - knob_d - 6.0f * s;
          const float b_x = on ? (sx + 3.0f * s + (open_w - b_tw) * 0.5f) : (sx + knob_d + 3.0f * s + (open_w - b_tw) * 0.5f);
          draw_text_utf8(
            pixels,
            panel_w,
            panel_h,
            b_x,
            sy + (sh - b_em * 1.18f) * 0.5f,
            b_em,
            badge,
            on ? RgbaColor {12, 34, 30, 240} : RgbaColor {230, 240, 238, 225}
          );
        }
      }

      // Bottom divider + gamepad legend hint
      const float footer_y = static_cast<float>(panel_h) - 44.0f * s;
      fill_rect(
        pixels,
        panel_w,
        panel_h,
        static_cast<int>(std::lround(pad_x)),
        static_cast<int>(std::lround(footer_y)),
        std::max(1, static_cast<int>(std::lround(static_cast<float>(panel_w) - pad_x * 2.0f))),
        std::max(1, static_cast<int>(std::lround(1.0f * s))),
        kDivider
      );
      const float hint_em = 12.5f * s;
      const float hint_w = measure_text_width(footer_hint, hint_em);
      const float hint_x = std::max(pad_x, (static_cast<float>(panel_w) - hint_w) * 0.5f);
      draw_text_utf8(
        pixels,
        panel_w,
        panel_h,
        hint_x,
        footer_y + 13.0f * s,
        hint_em,
        footer_hint,
        kFooterHint,
        static_cast<float>(panel_w) - pad_x * 1.5f
      );

      if (!SDL_UpdateTexture(texture_, nullptr, pixels.data(), panel_w * 4)) {
        return layout;
      }
      cached_selected_ = selected_index;
      cached_lang_ = snap.language;
      cached_signature_ = signature;
      ++rebuild_count_;
    }

    SDL_RenderTexture(renderer, texture_, nullptr, &layout.panel_rect);
    return layout;
  }

}  // namespace sidelantern::player
