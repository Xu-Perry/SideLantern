/**
 * @file player/src/stats_overlay.h
 * @brief Lightweight zero-dependency SDL3 bitmap-font performance overlay for sidelantern-player.
 */
#pragma once

#include "mic_forwarder.h"

#include <cstdint>
#include <SDL3/SDL.h>
#include <string>
#include <vector>

namespace sidelantern::player {

  /**
   * @brief Snapshot of live stream metrics rendered by the performance overlay.
   */
  struct OverlayMetrics {
    int width = 0;  ///< Active video frame width in pixels.
    int height = 0;  ///< Active video frame height in pixels.
    double rx_fps = 0.0;  ///< Received frames per second.
    double dec_fps = 0.0;  ///< Decoded frames per second.
    int pending_frames = 0;  ///< Pending video frames queued in moonlight-common-c.
    uint32_t rtt_ms = 0;  ///< Estimated ENet round-trip time in milliseconds.
    uint32_t rtt_variance_ms = 0;  ///< Estimated ENet RTT jitter/variance in milliseconds.
    double bitrate_mbps = 0.0;  ///< Measured incoming video bitrate in Mbps (or target fallback).
    double frame_loss_pct = 0.0;  ///< Frame loss percentage over the latest stats interval.
    uint64_t total_dropped_frames = 0;  ///< Cumulative network-dropped frames in the session.
    double rtp_video_pps = 0.0;  ///< Incoming RTP video packets per second.
    double rtp_fec_pps = 0.0;  ///< Incoming RTP FEC parity packets per second.
    bool stall_detected = false;  ///< `true` when RTP video packets arrived with zero assembled frames.
    double host_latency_ms = -1.0;  ///< Average host capture/encode latency in ms (`< 0` if unavailable).
    double decode_latency_ms = 0.0;  ///< Average client decode + transfer latency in ms.
    double render_latency_ms = 0.0;  ///< Average client texture upload, draw, HUD, and present/VSync latency in ms.
    std::string codec_label = "H.264";  ///< Active codec display label (`H.264`, `HEVC`, `AV1`).
    bool hardware_decode = false;  ///< `true` when hardware decoding is active.
    bool hdr_active = false;  ///< `true` when host HDR10 output mode is active.
    bool is_10bit = false;  ///< `true` when decoding a 10-bit (P010) video stream.
  };

  /**
   * @brief Map a `moonlight-common-c` `VIDEO_FORMAT_*` constant to a concise HUD codec label.
   *
   * @param video_format Negotiated `VIDEO_FORMAT_*` value.
   * @return Human-readable codec string (`"H.264"`, `"HEVC"`, `"AV1"`, or `"VIDEO"`).
   */
  std::string video_format_label(int video_format);

  /**
   * @brief Format live metrics into concise uppercase ASCII lines for the HUD overlay.
   *
   * @param metrics Current performance metrics snapshot.
   * @return Ordered lines rendered top-to-bottom in the overlay box.
   */
  std::vector<std::string> format_stats_overlay_lines(const OverlayMetrics &metrics);

  /**
   * @brief Cached single-texture renderer for the 6-line performance overlay.
   *
   * Rasterizes the HUD panel, border, and 5x7 bitmap glyphs into an RGBA32 sRGB `SDL_Texture`
   * only when the renderer, output layout dimensions, loss-alert color state, or formatted text
   * changes (typically ~1 Hz). Every other frame renders the entire overlay with a single
   * `SDL_RenderTexture()` call, avoiding per-pixel CPU vertex color conversion under linear HDR.
   */
  class StatsOverlayCache {
  public:
    /**
     * @brief Construct an empty overlay texture cache.
     */
    StatsOverlayCache() = default;

    /**
     * @brief Destroy the cache and release any owned `SDL_Texture`.
     */
    ~StatsOverlayCache();

    StatsOverlayCache(const StatsOverlayCache &) = delete;
    StatsOverlayCache &operator=(const StatsOverlayCache &) = delete;

    /**
     * @brief Render the performance overlay onto `renderer`, rebuilding the cached texture only when dirty.
     *
     * @param renderer Active SDL3 renderer.
     * @param output_w Current renderer output width in pixels.
     * @param output_h Current renderer output height in pixels.
     * @param metrics Current performance metrics snapshot.
     */
    void render(SDL_Renderer *renderer, int output_w, int output_h, const OverlayMetrics &metrics);

    /**
     * @brief Destroy the cached `SDL_Texture` and clear all cached layout/text state.
     *
     * Safe to call repeatedly. Must be invoked before destroying the owning `SDL_Renderer`.
     */
    void reset();

    /**
     * @brief Return the total number of texture builds/uploads performed by this cache.
     *
     * @return Cumulative rebuild count.
     */
    uint64_t rebuild_count() const;

    /**
     * @brief Return whether a cached `SDL_Texture` is currently allocated.
     *
     * @return `true` if a texture is currently held.
     */
    bool has_texture() const;

    /**
     * @brief Return the cached panel texture width in pixels.
     *
     * @return Texture width, or `0` when empty.
     */
    int texture_width() const;

    /**
     * @brief Return the cached panel texture height in pixels.
     *
     * @return Texture height, or `0` when empty.
     */
    int texture_height() const;

    /**
     * @brief Return the cached `SDL_Texture` handle (for read-only diagnostics/tests).
     *
     * @return Texture pointer, or `nullptr` when empty.
     */
    SDL_Texture *texture() const;

  private:
    SDL_Renderer *renderer_ = nullptr;  ///< Renderer that owns `texture_`.
    SDL_Texture *texture_ = nullptr;  ///< Cached RGBA32 sRGB overlay panel texture.
    int panel_w_ = 0;  ///< Cached panel width in pixels.
    int panel_h_ = 0;  ///< Cached panel height in pixels.
    int scale_ = 0;  ///< Cached integer glyph scale factor.
    bool loss_alert_ = false;  ///< Cached alert-highlighting state for NET/RTP lines.
    std::vector<std::string> cached_lines_;  ///< Last formatted HUD lines uploaded to `texture_`.
    uint64_t rebuild_count_ = 0;  ///< Total texture rebuild/upload count for diagnostics and tests.
  };

  /**
   * @brief Render the semi-transparent performance overlay onto the active SDL3 renderer.
   *
   * Convenience wrapper for one-off callers; long-lived render loops should use `StatsOverlayCache`
   * so the overlay is uploaded only when its text or layout changes.
   *
   * Must be invoked on the main thread before `SDL_RenderPresent`.
   *
   * @param renderer Active SDL3 renderer.
   * @param output_w Current renderer output width in pixels.
   * @param output_h Current renderer output height in pixels.
   * @param metrics Current performance metrics snapshot.
   */
  void render_stats_overlay(SDL_Renderer *renderer, int output_w, int output_h, const OverlayMetrics &metrics);

  /**
   * @brief Render the compact top-right microphone status pill when the host supports `/sidelantern/v1/mic`.
   *
   * @param renderer Active SDL3 renderer.
   * @param output_w Current renderer output width in pixels.
   * @param output_h Current renderer output height in pixels.
   * @param status Current microphone forwarder snapshot.
   * @return Rendered pill bounds in renderer output coordinates (empty rect when hidden).
   */
  SDL_FRect render_mic_hud_pill(SDL_Renderer *renderer, int output_w, int output_h, const MicStatusSnapshot &status);

}  // namespace sidelantern::player
