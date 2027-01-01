/**
 * @file player/tests/test_player.cpp
 * @brief Unit tests for sidelantern-player IPC, stream config, input mapping, and lifecycle.
 */
#include "audio_player.h"
#include "gamepad_overlay.h"
#include "input_map.h"
#include "ipc.h"
#include "linux_vaapi_presenter.h"
#include "macos_key_capture_logic.h"
#include "mic_forwarder.h"
#include "player_app.h"
#include "sidebar_font.h"
#include "stats_overlay.h"
#include "stream_config.h"
#include "video_decoder.h"
#include "windows_d3d11_presenter.h"

#if defined(__APPLE__)
  #include "macos_key_capture.h"
  #include "macos_metal_presenter.h"

  #include <CoreFoundation/CoreFoundation.h>
  #include <CoreVideo/CoreVideo.h>
  #include <IOSurface/IOSurface.h>
#endif

#include <array>
#include <atomic>
#include <chrono>
#if !defined(_WIN32)
  #include <csignal>
#endif
#include <cstring>
#include <iostream>
#include <limits>
#include <cmath>
#include <nlohmann/json.hpp>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#ifndef _WIN32
  #include <arpa/inet.h>
  #include <netinet/in.h>
  #include <sys/socket.h>
  #include <unistd.h>
#endif

namespace {

  using namespace sidelantern::player;

  int g_failures = 0;

  /**
   * @brief Record a failed assertion with source line and diagnostic message.
   *
   * @param expr Stringified failing expression.
   * @param line Source line number.
   */
  void fail_check(const char *expr, int line) {
    std::cerr << "FAIL [line " << line << "]: " << expr << '\n';
    ++g_failures;
  }

#define CHECK(expr) \
  do { \
    if (!(expr)) { \
      fail_check(#expr, __LINE__); \
    } \
  } while (false)

  /**
   * @brief Verify hexadecimal 16-byte key decoding and error rejection.
   */
  void test_decode_hex_key_16() {
    std::array<uint8_t, 16> out {};
    std::string err;

    CHECK(decode_hex_key_16("00112233445566778899AABBCCDDEEFF", out, err));
    const std::array<uint8_t, 16> expected {
      0x00,
      0x11,
      0x22,
      0x33,
      0x44,
      0x55,
      0x66,
      0x77,
      0x88,
      0x99,
      0xAA,
      0xBB,
      0xCC,
      0xDD,
      0xEE,
      0xFF,
    };
    CHECK(out == expected);

    CHECK(decode_hex_key_16("deadbeef0123456789abcdefCAFEBABE", out, err));
    CHECK(out[0] == 0xDE && out[1] == 0xAD && out[14] == 0xBA && out[15] == 0xBE);

    CHECK(!decode_hex_key_16("", out, err));
    CHECK(!err.empty());
    CHECK(!decode_hex_key_16("00112233", out, err));
    CHECK(!decode_hex_key_16("00112233445566778899AABBCCDDEEFF00", out, err));
    CHECK(!decode_hex_key_16("00112233445566778899AABBCCDDEEFG", out, err));
  }

  /**
   * @brief Verify NDJSON command parsing, defaults, validation, and secret line cleansing.
   */
  void test_parse_ipc_commands() {
    IpcCommand cmd;
    std::string code;
    std::string msg;

    std::string start_line = R"({
      "type": "start",
      "hostAddress": "127.0.0.1",
      "httpPort": 51001,
      "httpsPort": 51002,
      "rtspSessionUrl": "rtsp://127.0.0.1:51003",
      "appVersion": "7.1.431.-1",
      "gfeVersion": "3.23.0.74",
      "serverCodecModeSupport": 257,
      "width": 2560,
      "height": 1440,
      "fps": 120,
      "bitrateKbps": 45000,
      "codec": "HEVC",
      "hdr": true,
      "riKeyHex": "0123456789ABCDEF0123456789ABCDEF",
      "riKeyId": 305419896,
      "route": "LAN",
      "packetSize": 1392,
      "captureSystemKeys": true,
      "mouseMode": "ABSOLUTE",
      "fullscreen": true,
      "title": "Studio PC · Desktop"
    })";

    CHECK(parse_ipc_command(start_line, cmd, code, msg));
    // Raw line containing riKeyHex must be cleansed.
    CHECK(start_line.empty());
    CHECK(cmd.type == IpcCommandType::Start);
    CHECK(cmd.start.host_address == "127.0.0.1");
    CHECK(cmd.start.http_port == 51001);
    CHECK(cmd.start.https_port == 51002);
    CHECK(cmd.start.rtsp_session_url == "rtsp://127.0.0.1:51003");
    CHECK(cmd.start.server_codec_mode_support == 257);
    CHECK(cmd.start.width == 2560);
    CHECK(cmd.start.height == 1440);
    CHECK(cmd.start.fps == 120);
    CHECK(cmd.start.bitrate_kbps == 45000);
    CHECK(cmd.start.codec == "hevc");
    CHECK(cmd.start.hdr);
    CHECK(cmd.start.ri_key[0] == 0x01 && cmd.start.ri_key[7] == 0xEF && cmd.start.ri_key[15] == 0xEF);
    CHECK(cmd.start.ri_key_id == 0x12345678U);
    CHECK(cmd.start.route == "lan");
    CHECK(cmd.start.packet_size == 1392);
    CHECK(cmd.start.capture_system_keys);
    CHECK(cmd.start.mouse_mode == "absolute");
    CHECK(cmd.start.fullscreen);
    CHECK(cmd.start.title == "Studio PC · Desktop");

    // Minimal valid start command checks defaults.
    std::string minimal_start =
      R"({"type":"start","hostAddress":"192.168.1.5","rtspSessionUrl":"rtsp://192.168.1.5:48010","riKeyHex":"00000000000000000000000000000000"})";
    CHECK(parse_ipc_command(minimal_start, cmd, code, msg));
    CHECK(cmd.start.width == 1920);
    CHECK(cmd.start.height == 1080);
    CHECK(cmd.start.fps == 60);
    CHECK(cmd.start.bitrate_kbps == 20000);
    CHECK(cmd.start.codec == "auto");
    CHECK(!cmd.start.hdr);
    CHECK(cmd.start.mouse_mode == "relative");
    CHECK(cmd.start.route == "auto");
    CHECK(cmd.start.packet_size == 0);
    CHECK(!cmd.start.capture_system_keys);
    CHECK(!cmd.start.fullscreen);

    // set_capture_keys
    std::string cap_on = R"({"type":"set_capture_keys","enabled":true})";
    CHECK(parse_ipc_command(cap_on, cmd, code, msg));
    CHECK(cmd.type == IpcCommandType::SetCaptureKeys);
    CHECK(cmd.capture_keys_enabled);

    std::string cap_bad = R"({"type":"set_capture_keys","enabled":"yes"})";
    CHECK(!parse_ipc_command(cap_bad, cmd, code, msg));
    CHECK(code == "INVALID_COMMAND");

    // stop
    std::string stop_line = R"({"type":"stop"})";
    CHECK(parse_ipc_command(stop_line, cmd, code, msg));
    CHECK(cmd.type == IpcCommandType::Stop);

    // Error cases
    std::string bad_json = "{not json";
    CHECK(!parse_ipc_command(bad_json, cmd, code, msg));
    CHECK(code == "INVALID_JSON");

    std::string unknown_type = R"({"type":"ping"})";
    CHECK(!parse_ipc_command(unknown_type, cmd, code, msg));
    CHECK(code == "UNKNOWN_COMMAND");

    std::string bad_key =
      R"({"type":"start","hostAddress":"127.0.0.1","rtspSessionUrl":"rtsp://127.0.0.1:48010","riKeyHex":"short"})";
    CHECK(!parse_ipc_command(bad_key, cmd, code, msg));
    CHECK(code == "INVALID_RI_KEY");

    std::string bad_codec =
      R"({"type":"start","hostAddress":"127.0.0.1","rtspSessionUrl":"rtsp://127.0.0.1:48010","riKeyHex":"00112233445566778899AABBCCDDEEFF","codec":"vp9"})";
    CHECK(!parse_ipc_command(bad_codec, cmd, code, msg));
    CHECK(code == "INVALID_CODEC");

    std::string bad_dims =
      R"({"type":"start","hostAddress":"127.0.0.1","rtspSessionUrl":"rtsp://127.0.0.1:48010","riKeyHex":"00112233445566778899AABBCCDDEEFF","width":0})";
    CHECK(!parse_ipc_command(bad_dims, cmd, code, msg));
    CHECK(code == "INVALID_START_PARAMS");

    std::string bad_mouse_mode =
      R"({"type":"start","hostAddress":"127.0.0.1","rtspSessionUrl":"rtsp://127.0.0.1:48010","riKeyHex":"00112233445566778899AABBCCDDEEFF","mouseMode":"touchpad"})";
    CHECK(!parse_ipc_command(bad_mouse_mode, cmd, code, msg));
    CHECK(code == "INVALID_START_PARAMS");

    std::string bad_hdr =
      R"({"type":"start","hostAddress":"127.0.0.1","rtspSessionUrl":"rtsp://127.0.0.1:48010","riKeyHex":"00112233445566778899AABBCCDDEEFF","hdr":"yes"})";
    CHECK(!parse_ipc_command(bad_hdr, cmd, code, msg));
    CHECK(code == "INVALID_START_PARAMS");

    std::string bad_route =
      R"({"type":"start","hostAddress":"127.0.0.1","rtspSessionUrl":"rtsp://127.0.0.1:48010","riKeyHex":"00112233445566778899AABBCCDDEEFF","route":"bluetooth"})";
    CHECK(!parse_ipc_command(bad_route, cmd, code, msg));
    CHECK(code == "INVALID_START_PARAMS");
  }

  /**
   * @brief Verify NDJSON event serialization and IpcEmitter formatting.
   */
  void test_event_serialization() {
    auto state_json = nlohmann::json::parse(serialize_state_event("streaming", "Streaming"));
    CHECK(state_json["type"] == "state");
    CHECK(state_json["phase"] == "streaming");
    CHECK(state_json["message"] == "Streaming");

    auto err_json = nlohmann::json::parse(serialize_error_event("STAGE_FAILED", "RTSP handshake failed"));
    CHECK(err_json["type"] == "error");
    CHECK(err_json["code"] == "STAGE_FAILED");
    CHECK(err_json["message"] == "RTSP handshake failed");

    PlayerStats stats {59.94, 59.86, 12, 1920, 1080};
    stats.rtt_variance_ms = 2;
    stats.bitrate_mbps = 45.26;
    stats.frame_loss_pct = 1.24;
    stats.dropped_frames = 3;
    stats.rtp_video_pps = 4820.4;
    stats.rtp_fec_pps = 964.2;
    stats.pending_frames = 2;
    stats.host_latency_ms = 3.66;
    stats.decode_latency_ms = 1.44;
    stats.render_latency_ms = 0.52;
    auto stats_json = nlohmann::json::parse(serialize_stats_event(stats));
    CHECK(stats_json["type"] == "stats");
    CHECK(stats_json["fps"] == 59.9);
    CHECK(stats_json["decodedFps"] == 59.9);
    CHECK(stats_json["rttMs"] == 12);
    CHECK(stats_json["rttVarianceMs"] == 2);
    CHECK(stats_json["bitrateMbps"] == 45.3);
    CHECK(stats_json["frameLossPct"] == 1.2);
    CHECK(stats_json["droppedFrames"] == 3);
    CHECK(stats_json["rtpVideoPps"] == 4820.0);
    CHECK(stats_json["rtpFecPps"] == 964.0);
    CHECK(stats_json["pendingFrames"] == 2);
    CHECK(stats_json["hostLatencyMs"] == 3.7);
    CHECK(stats_json["decodeLatencyMs"] == 1.4);
    CHECK(stats_json["renderLatencyMs"] == 0.5);
    CHECK(stats_json["width"] == 1920);
    CHECK(stats_json["height"] == 1080);

    std::ostringstream oss;
    IpcEmitter emitter(oss);
    emitter.emit_state("connecting", "Connecting");
    emitter.emit_error("TEST_ERR", "Boom");
    emitter.emit_stats(stats);

    std::istringstream iss(oss.str());
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(iss, line)) {
      lines.push_back(line);
    }
    CHECK(lines.size() == 3);
    CHECK(nlohmann::json::parse(lines[0])["type"] == "state");
    CHECK(nlohmann::json::parse(lines[1])["type"] == "error");
    CHECK(nlohmann::json::parse(lines[2])["type"] == "stats");
  }

  /**
   * @brief Verify CLI argument parsing defaults VSync off and supports optional `--vsync`.
   */
  void test_cli_options() {
    PlayerCliOptions opts;
    const char *argv_default[] = {"sidelantern-player", "--ipc-stdio"};
    CHECK(parse_player_cli_options(2, argv_default, opts));
    CHECK(opts.ipc_stdio);
    CHECK(!opts.vsync);
    CHECK(!opts.show_help);

    const char *argv_vsync[] = {"sidelantern-player", "--ipc-stdio", "--vsync"};
    CHECK(parse_player_cli_options(3, argv_vsync, opts));
    CHECK(opts.ipc_stdio);
    CHECK(opts.vsync);
    CHECK(!opts.show_help);

    const char *argv_help[] = {"sidelantern-player", "--help"};
    CHECK(parse_player_cli_options(2, argv_help, opts));
    CHECK(opts.show_help);

    const char *argv_unknown[] = {"sidelantern-player", "--ipc-stdio", "--bogus"};
    CHECK(!parse_player_cli_options(3, argv_unknown, opts));
    CHECK(!opts.error_message.empty());

    const char *argv_lang_zh[] = {"sidelantern-player", "--ipc-stdio", "--lang", "zh-CN"};
    CHECK(parse_player_cli_options(4, argv_lang_zh, opts));
    CHECK(opts.lang == "zh-CN");

    const char *argv_lang_en_eq[] = {"sidelantern-player", "--ipc-stdio", "--lang=en-US"};
    CHECK(parse_player_cli_options(3, argv_lang_en_eq, opts));
    CHECK(opts.lang == "en");

    const char *argv_lang_bad[] = {"sidelantern-player", "--ipc-stdio", "--lang", "fr"};
    CHECK(!parse_player_cli_options(4, argv_lang_bad, opts));

    const char *argv_lang_missing[] = {"sidelantern-player", "--ipc-stdio", "--lang"};
    CHECK(!parse_player_cli_options(3, argv_lang_missing, opts));

    // resolve_overlay_language precedence: CLI > LC_ALL > LC_MESSAGES > LANG > En.
    CHECK(resolve_overlay_language("zh-CN", "en_US.UTF-8", nullptr, nullptr) == OverlayLanguage::ZhCN);
    CHECK(resolve_overlay_language("en", "zh_CN.UTF-8", nullptr, nullptr) == OverlayLanguage::En);
    CHECK(resolve_overlay_language("", "zh_CN.UTF-8", "en_US.UTF-8", "en_US.UTF-8") == OverlayLanguage::ZhCN);
    CHECK(resolve_overlay_language("", "en_US.UTF-8", "zh_CN.UTF-8", "zh_CN.UTF-8") == OverlayLanguage::En);
    CHECK(resolve_overlay_language("", nullptr, "zh_HK.UTF-8", "en_US.UTF-8") == OverlayLanguage::ZhCN);
    CHECK(resolve_overlay_language("", nullptr, nullptr, "zh_TW.UTF-8") == OverlayLanguage::ZhCN);
    CHECK(resolve_overlay_language("", nullptr, nullptr, "C.UTF-8") == OverlayLanguage::En);
    CHECK(resolve_overlay_language("", nullptr, nullptr, nullptr) == OverlayLanguage::En);
  }

  /**
   * @brief Verify codec selection and moonlight-common-c stream/server config builders.
   */
  void test_stream_configuration() {
    CHECK(select_supported_video_formats("h264", SCM_HEVC | SCM_H264) == VIDEO_FORMAT_H264);
    CHECK(select_supported_video_formats("hevc", SCM_H264) == VIDEO_FORMAT_H265);
    CHECK(select_supported_video_formats("h265", 0) == VIDEO_FORMAT_H265);
    CHECK(select_supported_video_formats("av1", SCM_AV1_MAIN8) == VIDEO_FORMAT_AV1_MAIN8);
    CHECK(select_supported_video_formats("auto", SCM_H264 | SCM_HEVC) == (VIDEO_FORMAT_H265 | VIDEO_FORMAT_H264));
    CHECK(select_supported_video_formats("auto", SCM_H264) == VIDEO_FORMAT_H264);
    CHECK(select_supported_video_formats("auto", 0) == VIDEO_FORMAT_H264);

    // HDR10 10-bit format negotiation
    CHECK(select_supported_video_formats("h264", SCM_HEVC_MAIN10 | SCM_H264, true) == VIDEO_FORMAT_H264);
    CHECK(
      select_supported_video_formats("hevc", SCM_H264, true) ==
      (VIDEO_FORMAT_H265_MAIN10 | VIDEO_FORMAT_H265 | VIDEO_FORMAT_H264)
    );
    CHECK(
      select_supported_video_formats("h265", 0, true) ==
      (VIDEO_FORMAT_H265_MAIN10 | VIDEO_FORMAT_H265 | VIDEO_FORMAT_H264)
    );
    CHECK(
      select_supported_video_formats("av1", SCM_AV1_MAIN10, true) ==
      (VIDEO_FORMAT_AV1_MAIN10 | VIDEO_FORMAT_AV1_MAIN8 | VIDEO_FORMAT_H265_MAIN10 | VIDEO_FORMAT_H265 | VIDEO_FORMAT_H264)
    );
    CHECK(
      select_supported_video_formats("auto", SCM_H264 | SCM_HEVC | SCM_HEVC_MAIN10, true) ==
      (VIDEO_FORMAT_H265_MAIN10 | VIDEO_FORMAT_H265 | VIDEO_FORMAT_H264)
    );
    CHECK(
      select_supported_video_formats("auto", SCM_H264 | SCM_HEVC_MAIN10 | SCM_AV1_MAIN10, true) ==
      (VIDEO_FORMAT_AV1_MAIN10 | VIDEO_FORMAT_H265_MAIN10 | VIDEO_FORMAT_H265 | VIDEO_FORMAT_H264)
    );

    StartCommand cmd;
    cmd.host_address = "100.64.0.42";
    cmd.rtsp_session_url = "rtsp://127.0.0.1:52010";
    cmd.app_version = "7.1.431.-1";
    cmd.gfe_version = "3.23.0.74";
    cmd.server_codec_mode_support = SCM_H264 | SCM_HEVC;
    cmd.width = 1920;
    cmd.height = 1080;
    cmd.fps = 60;
    cmd.bitrate_kbps = 25000;
    cmd.codec = "auto";
    cmd.packet_size = 1024;
    cmd.ri_key = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 0x90, 0xA0, 0xB0, 0xC0, 0xD0, 0xE0, 0xF0, 0x01};
    cmd.ri_key_id = 0x12345678U;

    STREAM_CONFIGURATION sc {};
    populate_stream_configuration(cmd, sc);
    CHECK(sc.width == 1920);
    CHECK(sc.height == 1080);
    CHECK(sc.fps == 60);
    CHECK(sc.bitrate == 25000);
    CHECK(sc.packetSize == 1024);
    CHECK(sc.audioConfiguration == AUDIO_CONFIGURATION_STEREO);
    CHECK(sc.supportedVideoFormats == (VIDEO_FORMAT_H265 | VIDEO_FORMAT_H264));
    CHECK(sc.colorSpace == COLORSPACE_REC_709);
    CHECK(sc.colorRange == COLOR_RANGE_LIMITED);
    CHECK(sc.clientRefreshRateX100 == 6000);
    CHECK(sc.encryptionFlags == ENCFLG_ALL);
    CHECK(std::memcmp(sc.remoteInputAesKey, cmd.ri_key.data(), 16) == 0);
    CHECK(static_cast<uint8_t>(sc.remoteInputAesIv[0]) == 0x12);
    CHECK(static_cast<uint8_t>(sc.remoteInputAesIv[1]) == 0x34);
    CHECK(static_cast<uint8_t>(sc.remoteInputAesIv[2]) == 0x56);
    CHECK(static_cast<uint8_t>(sc.remoteInputAesIv[3]) == 0x78);
    for (int i = 4; i < 16; ++i) {
      CHECK(sc.remoteInputAesIv[i] == 0);
    }

    SERVER_INFORMATION si {};
    populate_server_information(cmd, si);
    CHECK(std::string(si.address) == "100.64.0.42");
    CHECK(std::string(si.rtspSessionUrl) == "rtsp://127.0.0.1:52010");
    CHECK(std::string(si.serverInfoAppVersion) == "7.1.431.-1");
    CHECK(std::string(si.serverInfoGfeVersion) == "3.23.0.74");
    CHECK(si.serverCodecModeSupport == (SCM_H264 | SCM_HEVC));

    // HDR10 stream configuration populates Rec. 2020 + 10-bit profiles
    cmd.hdr = true;
    cmd.server_codec_mode_support = SCM_H264 | SCM_HEVC_MAIN10 | SCM_AV1_MAIN10;
    STREAM_CONFIGURATION hdr_sc {};
    populate_stream_configuration(cmd, hdr_sc);
    CHECK((hdr_sc.supportedVideoFormats & VIDEO_FORMAT_H265_MAIN10) != 0);
    CHECK((hdr_sc.supportedVideoFormats & VIDEO_FORMAT_AV1_MAIN10) != 0);
    CHECK(hdr_sc.colorSpace == COLORSPACE_REC_2020);
    CHECK(hdr_sc.colorRange == COLOR_RANGE_LIMITED);

    // Tailscale loopback proxy (127.0.0.1) MUST use STREAM_CFG_REMOTE + 1024B packets even if 1392B was requested
    StartCommand ts_proxy_cmd;
    ts_proxy_cmd.host_address = "127.0.0.1";
    ts_proxy_cmd.rtsp_session_url = "rtsp://127.0.0.1:52010";
    ts_proxy_cmd.route = "tailscale";
    ts_proxy_cmd.packet_size = 1392;
    STREAM_CONFIGURATION ts_proxy_sc {};
    populate_stream_configuration(ts_proxy_cmd, ts_proxy_sc);
    CHECK(is_remote_stream_route(ts_proxy_cmd));
    CHECK(ts_proxy_sc.streamingRemotely == STREAM_CFG_REMOTE);
    CHECK(ts_proxy_sc.packetSize == kRemotePacketSize);

    // Loopback proxy without explicit route must still resolve to STREAM_CFG_REMOTE + 1024B (never misclassified as LAN)
    StartCommand loopback_auto_cmd;
    loopback_auto_cmd.host_address = "127.0.0.1";
    loopback_auto_cmd.route = "auto";
    STREAM_CONFIGURATION loopback_auto_sc {};
    populate_stream_configuration(loopback_auto_cmd, loopback_auto_sc);
    CHECK(is_remote_stream_route(loopback_auto_cmd));
    CHECK(loopback_auto_sc.streamingRemotely == STREAM_CFG_REMOTE);
    CHECK(loopback_auto_sc.packetSize == kRemotePacketSize);

    // Direct Tailscale CGNAT IPv4 and Tailscale ULA IPv6 resolve to STREAM_CFG_REMOTE + 1024B
    StartCommand ts_cgnat_cmd;
    ts_cgnat_cmd.host_address = "100.100.12.34";
    ts_cgnat_cmd.route = "manual";
    STREAM_CONFIGURATION ts_cgnat_sc {};
    populate_stream_configuration(ts_cgnat_cmd, ts_cgnat_sc);
    CHECK(ts_cgnat_sc.streamingRemotely == STREAM_CFG_REMOTE);
    CHECK(ts_cgnat_sc.packetSize == kRemotePacketSize);

    StartCommand ts_ula_cmd;
    ts_ula_cmd.host_address = "[fd7a:115c:a1e0::42]";
    ts_ula_cmd.route = "auto";
    STREAM_CONFIGURATION ts_ula_sc {};
    populate_stream_configuration(ts_ula_cmd, ts_ula_sc);
    CHECK(ts_ula_sc.streamingRemotely == STREAM_CFG_REMOTE);
    CHECK(ts_ula_sc.packetSize == kRemotePacketSize);

    // Public WAN address resolves to STREAM_CFG_REMOTE + 1024B
    StartCommand wan_cmd;
    wan_cmd.host_address = "203.0.113.10";
    wan_cmd.route = "manual";
    STREAM_CONFIGURATION wan_sc {};
    populate_stream_configuration(wan_cmd, wan_sc);
    CHECK(wan_sc.streamingRemotely == STREAM_CFG_REMOTE);
    CHECK(wan_sc.packetSize == kRemotePacketSize);

    // Generic overlay / mesh:* routes also resolve to STREAM_CFG_REMOTE + 1024B
    StartCommand overlay_cmd;
    overlay_cmd.host_address = "10.126.126.1";
    overlay_cmd.route = "overlay";
    overlay_cmd.packet_size = 1392;
    STREAM_CONFIGURATION overlay_sc {};
    populate_stream_configuration(overlay_cmd, overlay_sc);
    CHECK(is_remote_stream_route(overlay_cmd));
    CHECK(overlay_sc.streamingRemotely == STREAM_CFG_REMOTE);
    CHECK(overlay_sc.packetSize == kRemotePacketSize);

    StartCommand mesh_cmd;
    mesh_cmd.host_address = "10.126.126.2";
    mesh_cmd.route = "mesh:easytier";
    STREAM_CONFIGURATION mesh_sc {};
    populate_stream_configuration(mesh_cmd, mesh_sc);
    CHECK(is_remote_stream_route(mesh_cmd));
    CHECK(mesh_sc.streamingRemotely == STREAM_CFG_REMOTE);
    CHECK(mesh_sc.packetSize == kRemotePacketSize);

    // Direct LAN connection (explicit route or RFC1918 auto) keeps STREAM_CFG_LOCAL + 1392B packets
    StartCommand lan_cmd;
    lan_cmd.host_address = "192.168.1.28";
    lan_cmd.route = "lan";
    STREAM_CONFIGURATION lan_sc {};
    populate_stream_configuration(lan_cmd, lan_sc);
    CHECK(!is_remote_stream_route(lan_cmd));
    CHECK(lan_sc.streamingRemotely == STREAM_CFG_LOCAL);
    CHECK(lan_sc.packetSize == kLanPacketSize);

    StartCommand lan_auto_cmd;
    lan_auto_cmd.host_address = "10.0.0.42";
    lan_auto_cmd.route = "auto";
    STREAM_CONFIGURATION lan_auto_sc {};
    populate_stream_configuration(lan_auto_cmd, lan_auto_sc);
    CHECK(!is_remote_stream_route(lan_auto_cmd));
    CHECK(lan_auto_sc.streamingRemotely == STREAM_CFG_LOCAL);
    CHECK(lan_auto_sc.packetSize == kLanPacketSize);
  }

  /**
   * @brief Verify SDL scancode -> Windows VK mapping, modifiers, hotkeys, mouse/gamepad maps, and aspect math.
   */
  void test_input_mapping_and_layout() {
    auto a = sdl_scancode_to_vk(SDL_SCANCODE_A);
    CHECK(a.vk == 0x41 && !a.extended);
    auto z = sdl_scancode_to_vk(SDL_SCANCODE_Z);
    CHECK(z.vk == 0x5A && !z.extended);
    auto d0 = sdl_scancode_to_vk(SDL_SCANCODE_0);
    CHECK(d0.vk == 0x30 && !d0.extended);
    auto d9 = sdl_scancode_to_vk(SDL_SCANCODE_9);
    CHECK(d9.vk == 0x39 && !d9.extended);
    auto f1 = sdl_scancode_to_vk(SDL_SCANCODE_F1);
    CHECK(f1.vk == 0x70 && !f1.extended);
    auto f12 = sdl_scancode_to_vk(SDL_SCANCODE_F12);
    CHECK(f12.vk == 0x7B && !f12.extended);
    auto ret = sdl_scancode_to_vk(SDL_SCANCODE_RETURN);
    CHECK(ret.vk == 0x0D && !ret.extended);
    auto kp_ret = sdl_scancode_to_vk(SDL_SCANCODE_KP_ENTER);
    CHECK(kp_ret.vk == 0x0D && kp_ret.extended);
    auto left = sdl_scancode_to_vk(SDL_SCANCODE_LEFT);
    CHECK(left.vk == 0x25 && left.extended);
    auto rctrl = sdl_scancode_to_vk(SDL_SCANCODE_RCTRL);
    CHECK(rctrl.vk == 0xA3 && rctrl.extended);
    auto lshift = sdl_scancode_to_vk(SDL_SCANCODE_LSHIFT);
    CHECK(lshift.vk == 0xA0 && !lshift.extended);
    auto unk = sdl_scancode_to_vk(SDL_SCANCODE_UNKNOWN);
    CHECK(unk.vk == 0 && !unk.extended);

    const char mods = sdl_keymod_to_li_modifiers(SDL_KMOD_LCTRL | SDL_KMOD_RSHIFT | SDL_KMOD_LALT | SDL_KMOD_LGUI, true);
    CHECK(mods == (MODIFIER_CTRL | MODIFIER_SHIFT | MODIFIER_ALT | MODIFIER_META | MODIFIER_EXTENDED));

    const uint16_t chord = SDL_KMOD_LCTRL | SDL_KMOD_LALT | SDL_KMOD_LSHIFT;
    CHECK(detect_local_hotkey(SDL_SCANCODE_Q, chord) == LocalHotkey::Quit);
    CHECK(detect_local_hotkey(SDL_SCANCODE_Z, chord) == LocalHotkey::ToggleGrab);
    CHECK(detect_local_hotkey(SDL_SCANCODE_F, chord) == LocalHotkey::ToggleFullscreen);
    CHECK(detect_local_hotkey(SDL_SCANCODE_Q, SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT) == LocalHotkey::None);
    CHECK(detect_local_hotkey(SDL_SCANCODE_A, chord) == LocalHotkey::None);

    CHECK(sdl_mouse_button_to_li(SDL_BUTTON_LEFT) == BUTTON_LEFT);
    CHECK(sdl_mouse_button_to_li(SDL_BUTTON_RIGHT) == BUTTON_RIGHT);
    CHECK(sdl_mouse_button_to_li(SDL_BUTTON_MIDDLE) == BUTTON_MIDDLE);
    CHECK(sdl_mouse_button_to_li(SDL_BUTTON_X1) == BUTTON_X1);
    CHECK(sdl_mouse_button_to_li(SDL_BUTTON_X2) == BUTTON_X2);
    CHECK(sdl_mouse_button_to_li(99) == 0);

    CHECK(sdl_controller_button_to_li_flag(SDL_GAMEPAD_BUTTON_SOUTH) == A_FLAG);
    CHECK(sdl_controller_button_to_li_flag(SDL_GAMEPAD_BUTTON_EAST) == B_FLAG);
    CHECK(sdl_controller_button_to_li_flag(SDL_GAMEPAD_BUTTON_WEST) == X_FLAG);
    CHECK(sdl_controller_button_to_li_flag(SDL_GAMEPAD_BUTTON_NORTH) == Y_FLAG);
    CHECK(sdl_controller_button_to_li_flag(SDL_GAMEPAD_BUTTON_START) == PLAY_FLAG);
    CHECK(sdl_controller_button_to_li_flag(SDL_GAMEPAD_BUTTON_DPAD_UP) == UP_FLAG);
    CHECK(sdl_controller_button_to_li_flag(SDL_GAMEPAD_BUTTON_GUIDE) == SPECIAL_FLAG);

    // Aspect-ratio-preserving dst rect tests
    auto fit = compute_video_dst_rect(1920, 1080, 1920, 1080);
    CHECK(fit.x == 0 && fit.y == 0 && fit.w == 1920 && fit.h == 1080);

    auto letterbox = compute_video_dst_rect(1920, 1200, 1920, 1080);
    CHECK(letterbox.x == 0 && letterbox.y == 60 && letterbox.w == 1920 && letterbox.h == 1080);

    auto pillarbox = compute_video_dst_rect(2560, 1080, 1920, 1080);
    CHECK(pillarbox.x == 320 && pillarbox.y == 0 && pillarbox.w == 1920 && pillarbox.h == 1080);

    // Fullscreen keeps full display bounds (never shrunk to 90% usable -> no 4-sided black borders on Deck).
    auto deck_fs = compute_initial_window_size(1280, 800, true, 1280, 800, 1280, 800);
    CHECK(deck_fs.width == 1280 && deck_fs.height == 800);
    auto deck_fs_1080 = compute_initial_window_size(1920, 1080, true, 1280, 800, 1280, 800);
    CHECK(deck_fs_1080.width == 1280 && deck_fs_1080.height == 800);
    auto fs_fallback = compute_initial_window_size(1280, 800, true, 0, 0, 1280, 800);
    CHECK(fs_fallback.width == 1280 && fs_fallback.height == 800);

    // Windowed keeps the desktop 90% usable-bounds clamp.
    auto deck_win = compute_initial_window_size(1280, 800, false, 1280, 800, 1280, 800);
    CHECK(deck_win.width == 1152 && deck_win.height == 720);
    auto desk_win = compute_initial_window_size(2560, 1440, false, 1920, 1080, 1920, 1080);
    CHECK(desk_win.width == 1728 && desk_win.height == 972);
  }

  /**
   * @brief Verify headless PlayerApp IPC handling for invalid commands and clean stop/EOF exit.
   */
  void test_player_app_headless_ipc() {
    {
      std::istringstream in("{bad-json}\n{\"type\":\"set_capture_keys\",\"enabled\":true}\n{\"type\":\"stop\"}\n");
      std::ostringstream out;
      PlayerApp app(in, out);
      CHECK(app.run() == 0);

      std::istringstream lines(out.str());
      std::string line1;
      std::string line2;
      CHECK(static_cast<bool>(std::getline(lines, line1)));
      CHECK(static_cast<bool>(std::getline(lines, line2)));
      auto ev1 = nlohmann::json::parse(line1);
      auto ev2 = nlohmann::json::parse(line2);
      CHECK(ev1["type"] == "error" && ev1["code"] == "INVALID_JSON");
      CHECK(ev2["type"] == "state" && ev2["phase"] == "stopped");
    }

    {
      std::istringstream in("");
      std::ostringstream out;
      PlayerApp app(in, out);
      CHECK(app.run() == 0);
      auto ev = nlohmann::json::parse(out.str());
      CHECK(ev["type"] == "state" && ev["phase"] == "stopped");
    }
  }

  /**
   * @brief Verify FFmpeg decoder initialization for H.264, HEVC, AV1, and invalid format handling.
   */
  void test_video_decoder_setup() {
    VideoDecoder decoder;
    CHECK(decoder.setup(0, 1920, 1080, 60) != 0);

    CHECK(decoder.setup(VIDEO_FORMAT_H264, 1920, 1080, 60) == 0);
    CHECK(decoder.active_width() == 1920);
    CHECK(decoder.active_height() == 1080);
    CHECK(!decoder.is_10bit());
    decoder.cleanup();

    CHECK(decoder.setup(VIDEO_FORMAT_H265, 2560, 1440, 60) == 0);
    CHECK(decoder.active_width() == 2560);
    CHECK(decoder.active_height() == 1440);
    CHECK(!decoder.is_10bit());
    decoder.cleanup();

    CHECK(decoder.setup(VIDEO_FORMAT_H265_MAIN10, 3840, 2160, 60) == 0);
    CHECK(decoder.active_width() == 3840);
    CHECK(decoder.active_height() == 2160);
    CHECK(decoder.is_10bit());
    decoder.cleanup();
    CHECK(!decoder.is_10bit());

    CHECK(decoder.setup(VIDEO_FORMAT_AV1_MAIN8, 1920, 1080, 60) == 0);
    CHECK(!decoder.is_10bit());
    if (VideoDecoder::supports_hardware_decode(VIDEO_FORMAT_AV1_MAIN8)) {
      CHECK(decoder.using_hardware());
    }
    decoder.cleanup();

    CHECK(decoder.setup(VIDEO_FORMAT_AV1_MAIN10, 2560, 1440, 60) == 0);
    CHECK(decoder.is_10bit());
    if (VideoDecoder::supports_hardware_decode(VIDEO_FORMAT_AV1_MAIN10)) {
      CHECK(decoder.using_hardware());
    }
    decoder.cleanup();

    // Verify VideoDecoder::take_stats() tracks frame gaps, bytes, host latency, and resets on cleanup.
    CHECK(decoder.setup(VIDEO_FORMAT_H264, 1280, 720, 60) == 0);
    char dummy_nal[8] = {0, 0, 0, 1, 0x09, 0x10, 0, 0};
    LENTRY entry {};
    entry.data = dummy_nal;
    entry.length = static_cast<int>(sizeof(dummy_nal));

    DECODE_UNIT du1 {};
    du1.frameNumber = 10;
    du1.frameHostProcessingLatency = 40;  // 4.0 ms
    du1.fullLength = entry.length;
    du1.bufferList = &entry;
    (void) decoder.submit_decode_unit(&du1);

    DECODE_UNIT du2 {};
    du2.frameNumber = 14;  // 3 frames dropped (11, 12, 13)
    du2.frameHostProcessingLatency = 60;  // 6.0 ms
    du2.fullLength = entry.length;
    du2.bufferList = &entry;
    (void) decoder.submit_decode_unit(&du2);

    const VideoDecodeStats snap1 = decoder.take_stats();
    CHECK(snap1.received_frames == 2);
    CHECK(snap1.received_bytes == static_cast<uint64_t>(sizeof(dummy_nal) * 2));
    CHECK(snap1.dropped_frames == 3);
    CHECK(snap1.total_dropped_frames == 3);
    CHECK(snap1.host_latency_ms > 4.9 && snap1.host_latency_ms < 5.1);

    const VideoDecodeStats snap2 = decoder.take_stats();
    CHECK(snap2.received_frames == 0);
    CHECK(snap2.dropped_frames == 0);
    CHECK(snap2.total_dropped_frames == 3);
    CHECK(snap2.host_latency_ms < 0.0);

    decoder.cleanup();
    const VideoDecodeStats snap_after_cleanup = decoder.take_stats();
    CHECK(snap_after_cleanup.total_dropped_frames == 0);
    CHECK(snap_after_cleanup.received_frames == 0);
  }

  /**
   * @brief Verify DecoderRecoveryTracker state transitions and live VideoDecoder zero-output IDR recovery.
   */
  void test_video_decoder_recovery() {
    // 1. Normal 1-2 frame initial buffering does not false-trigger DR_NEED_IDR.
    {
      DecoderRecoveryTracker tracker;
      CHECK(tracker.on_zero_output_unit(true, false) == DecoderRecoveryAction::None);
      CHECK(tracker.on_zero_output_unit(true, false) == DecoderRecoveryAction::None);
      CHECK(tracker.consecutive_zero_output == 2);
      tracker.on_frame_published();
      CHECK(tracker.consecutive_zero_output == 0);
      CHECK(tracker.consecutive_zero_output_stalls == 0);
    }

    // 2. Consecutive zero-output frames trigger FlushAndRequestIdr at exact threshold and reset on publish.
    {
      DecoderRecoveryTracker tracker;
      for (uint32_t i = 1; i < DecoderRecoveryTracker::kZeroOutputIdrThreshold; ++i) {
        CHECK(tracker.on_zero_output_unit(true, true) == DecoderRecoveryAction::None);
      }
      CHECK(tracker.on_zero_output_unit(true, true) == DecoderRecoveryAction::FlushAndRequestIdr);
      CHECK(tracker.consecutive_zero_output == 0);
      CHECK(tracker.consecutive_zero_output_stalls == 1);
      // Subsequent single zero-output unit does not spam DR_NEED_IDR.
      CHECK(tracker.on_zero_output_unit(true, true) == DecoderRecoveryAction::None);
      // Publishing a decoded frame clears all stall counters.
      tracker.on_frame_published();
      CHECK(tracker.consecutive_zero_output == 0);
      CHECK(tracker.consecutive_zero_output_stalls == 0);
    }

    // 3. Persistent zero-output HW stalls escalate: FlushAndRequestIdr -> ReopenHardware -> FallbackToSoftware.
    {
      DecoderRecoveryTracker tracker;
      for (uint32_t cycle = 1; cycle < DecoderRecoveryTracker::kZeroOutputStallReopenThreshold; ++cycle) {
        for (uint32_t i = 1; i < DecoderRecoveryTracker::kZeroOutputIdrThreshold; ++i) {
          CHECK(tracker.on_zero_output_unit(true, true) == DecoderRecoveryAction::None);
        }
        CHECK(tracker.on_zero_output_unit(true, true) == DecoderRecoveryAction::FlushAndRequestIdr);
      }
      for (uint32_t i = 1; i < DecoderRecoveryTracker::kZeroOutputIdrThreshold; ++i) {
        CHECK(tracker.on_zero_output_unit(true, true) == DecoderRecoveryAction::None);
      }
      CHECK(tracker.on_zero_output_unit(true, true) == DecoderRecoveryAction::ReopenHardware);
      tracker.on_hw_reopened();
      CHECK(tracker.hw_reopen_attempted_without_output);

      // If reopened HW still stalls without producing a frame, escalate to software fallback.
      for (uint32_t i = 1; i < DecoderRecoveryTracker::kZeroOutputIdrThreshold; ++i) {
        CHECK(tracker.on_zero_output_unit(true, false) == DecoderRecoveryAction::None);
      }
      CHECK(tracker.on_zero_output_unit(true, false) == DecoderRecoveryAction::FallbackToSoftware);
      tracker.on_sw_fallback();
      CHECK(!tracker.hw_reopen_attempted_without_output);
    }

    // 4. Startup HW error immediately falls back to software; mid-stream HW errors flush then escalate on persistence.
    {
      DecoderRecoveryTracker tracker;
      CHECK(tracker.on_decode_error(true, false, true) == DecoderRecoveryAction::FallbackToSoftware);

      // Transient mid-stream HW error flushes and requests IDR; publishing a frame resets counters.
      tracker.reset();
      CHECK(tracker.on_decode_error(true, true, false) == DecoderRecoveryAction::FlushAndRequestIdr);
      CHECK(tracker.consecutive_midstream_errors == 1);
      CHECK(tracker.consecutive_idr_errors == 0);
      tracker.on_frame_published();
      CHECK(tracker.consecutive_midstream_errors == 0);

      // Persistent mid-stream IDR errors escalate to HW reopen, then SW fallback if reopen fails.
      for (uint32_t i = 1; i < DecoderRecoveryTracker::kMidstreamIdrErrorReopenThreshold; ++i) {
        CHECK(tracker.on_decode_error(true, true, true) == DecoderRecoveryAction::FlushAndRequestIdr);
      }
      CHECK(tracker.on_decode_error(true, true, true) == DecoderRecoveryAction::ReopenHardware);
      tracker.on_hw_reopened();
      // Freshly reopened HW decoder has has_decoded_hw_frame == false; another error immediately falls back to SW.
      CHECK(tracker.on_decode_error(true, false, true) == DecoderRecoveryAction::FallbackToSoftware);
      tracker.on_sw_fallback();

      // Persistent non-IDR mid-stream HW errors also escalate at kMidstreamErrorReopenThreshold.
      tracker.reset();
      for (uint32_t i = 1; i < DecoderRecoveryTracker::kMidstreamErrorReopenThreshold; ++i) {
        CHECK(tracker.on_decode_error(true, true, false) == DecoderRecoveryAction::FlushAndRequestIdr);
      }
      CHECK(tracker.on_decode_error(true, true, false) == DecoderRecoveryAction::ReopenHardware);

      // Software-mode errors always flush and request IDR (no HW reopen/fallback).
      tracker.reset();
      for (uint32_t i = 0; i < DecoderRecoveryTracker::kMidstreamErrorReopenThreshold + 2; ++i) {
        CHECK(tracker.on_decode_error(false, false, true) == DecoderRecoveryAction::FlushAndRequestIdr);
      }
    }

    // 5. Live VideoDecoder integration: consecutive zero-output HEVC units trigger DR_NEED_IDR at threshold.
    {
      VideoDecoder decoder;
      CHECK(decoder.setup(VIDEO_FORMAT_H265, 640, 360, 60) == 0);

      // HEVC Access Unit Delimiter (NAL type 35): avcodec_send_packet succeeds (0) and
      // avcodec_receive_frame returns AVERROR(EAGAIN), matching FFmpeg skipping undecodable NALUs.
      char hevc_aud_nal[7] = {0, 0, 0, 1, 0x46, 0x01, 0x50};
      LENTRY entry {};
      entry.data = hevc_aud_nal;
      entry.length = static_cast<int>(sizeof(hevc_aud_nal));

      for (uint32_t i = 1; i < DecoderRecoveryTracker::kZeroOutputIdrThreshold; ++i) {
        DECODE_UNIT du {};
        du.frameNumber = static_cast<int>(i);
        du.frameType = (i == 1) ? FRAME_TYPE_IDR : FRAME_TYPE_PFRAME;
        du.fullLength = entry.length;
        du.bufferList = &entry;
        CHECK(decoder.submit_decode_unit(&du) == DR_OK);
      }

      DECODE_UNIT trigger_du {};
      trigger_du.frameNumber = static_cast<int>(DecoderRecoveryTracker::kZeroOutputIdrThreshold);
      trigger_du.frameType = FRAME_TYPE_PFRAME;
      trigger_du.fullLength = entry.length;
      trigger_du.bufferList = &entry;
      CHECK(decoder.submit_decode_unit(&trigger_du) == DR_NEED_IDR);

      // Next unit after recovery trigger does not immediately spam DR_NEED_IDR.
      DECODE_UNIT post_du {};
      post_du.frameNumber = static_cast<int>(DecoderRecoveryTracker::kZeroOutputIdrThreshold + 1);
      post_du.frameType = FRAME_TYPE_PFRAME;
      post_du.fullLength = entry.length;
      post_du.bufferList = &entry;
      CHECK(decoder.submit_decode_unit(&post_du) == DR_OK);

      decoder.cleanup();
    }

    // 6. Live VideoDecoder integration: decoding a real HEVC IDR resets the zero-output streak,
    //    and a subsequent mid-stream error triggers flush + DR_NEED_IDR.
    {
      const AVCodec *enc = avcodec_find_encoder(AV_CODEC_ID_HEVC);
      if (enc != nullptr) {
        AVCodecContext *enc_ctx = avcodec_alloc_context3(enc);
        AVFrame *src = av_frame_alloc();
        AVPacket *pkt = av_packet_alloc();
        if (enc_ctx != nullptr && src != nullptr && pkt != nullptr) {
          enc_ctx->width = 128;
          enc_ctx->height = 128;
          enc_ctx->time_base = AVRational {1, 60};
          enc_ctx->framerate = AVRational {60, 1};
          enc_ctx->pix_fmt = AV_PIX_FMT_YUV420P;
          enc_ctx->gop_size = 1;
          enc_ctx->max_b_frames = 0;
          if (avcodec_open2(enc_ctx, enc, nullptr) == 0) {
            src->format = AV_PIX_FMT_YUV420P;
            src->width = 128;
            src->height = 128;
            if (av_frame_get_buffer(src, 32) == 0) {
              std::memset(src->data[0], 80, static_cast<size_t>(src->linesize[0]) * 128);
              std::memset(src->data[1], 128, static_cast<size_t>(src->linesize[1]) * 64);
              std::memset(src->data[2], 128, static_cast<size_t>(src->linesize[2]) * 64);
              src->pts = 0;
              src->pict_type = AV_PICTURE_TYPE_I;
              std::vector<uint8_t> idr_bytes;
              if (avcodec_send_frame(enc_ctx, src) == 0) {
                avcodec_send_frame(enc_ctx, nullptr);
                if (avcodec_receive_packet(enc_ctx, pkt) == 0 && pkt->size > 0) {
                  idr_bytes.assign(pkt->data, pkt->data + pkt->size);
                }
              }

              if (!idr_bytes.empty()) {
                VideoDecoder decoder;
                CHECK(decoder.setup(VIDEO_FORMAT_H265, 128, 128, 60) == 0);
                char hevc_aud[7] = {0, 0, 0, 1, 0x46, 0x01, 0x50};
                LENTRY aud_entry {};
                aud_entry.data = hevc_aud;
                aud_entry.length = static_cast<int>(sizeof(hevc_aud));

                // Submit 5 zero-output units (below threshold).
                for (int i = 1; i <= 5; ++i) {
                  DECODE_UNIT du {};
                  du.frameNumber = i;
                  du.frameType = FRAME_TYPE_PFRAME;
                  du.fullLength = aud_entry.length;
                  du.bufferList = &aud_entry;
                  CHECK(decoder.submit_decode_unit(&du) == DR_OK);
                }

                // Submit valid HEVC IDR frame; should publish and reset the zero-output counter.
                LENTRY idr_entry {};
                idr_entry.data = reinterpret_cast<char *>(idr_bytes.data());
                idr_entry.length = static_cast<int>(idr_bytes.size());
                DECODE_UNIT idr_du {};
                idr_du.frameNumber = 6;
                idr_du.frameType = FRAME_TYPE_IDR;
                idr_du.fullLength = idr_entry.length;
                idr_du.bufferList = &idr_entry;
                const int idr_rc = decoder.submit_decode_unit(&idr_du);
                if (idr_rc == DR_NEED_IDR) {
                  idr_du.frameNumber = 7;
                  CHECK(decoder.submit_decode_unit(&idr_du) == DR_OK);
                } else {
                  CHECK(idr_rc == DR_OK);
                }

                DecodedFrame out_frame;
                CHECK(decoder.consume_latest_frame(out_frame));
                CHECK(out_frame.width == 128 && out_frame.height == 128);
#if defined(__APPLE__)
                if (decoder.using_hardware() && decoder.zero_copy_enabled()) {
                  CHECK(out_frame.has_pixel_buffer());
                  CHECK(out_frame.y_plane.empty());
                  CHECK(out_frame.u_or_uv_plane.empty());
                }
#endif

                // After a published frame, a full kZeroOutputIdrThreshold streak is required before DR_NEED_IDR.
                for (uint32_t i = 1; i < DecoderRecoveryTracker::kZeroOutputIdrThreshold; ++i) {
                  DECODE_UNIT du {};
                  du.frameNumber = static_cast<int>(7 + i);
                  du.frameType = FRAME_TYPE_PFRAME;
                  du.fullLength = aud_entry.length;
                  du.bufferList = &aud_entry;
                  CHECK(decoder.submit_decode_unit(&du) == DR_OK);
                }
                DECODE_UNIT final_du {};
                final_du.frameNumber = static_cast<int>(7 + DecoderRecoveryTracker::kZeroOutputIdrThreshold);
                final_du.frameType = FRAME_TYPE_PFRAME;
                final_du.fullLength = aud_entry.length;
                final_du.bufferList = &aud_entry;
                CHECK(decoder.submit_decode_unit(&final_du) == DR_NEED_IDR);

                decoder.cleanup();
              }
            }
          }
        }
        if (pkt != nullptr) {
          av_packet_free(&pkt);
        }
        if (src != nullptr) {
          av_frame_free(&src);
        }
        if (enc_ctx != nullptr) {
          avcodec_free_context(&enc_ctx);
        }
      }
    }
  }

  /**
   * @brief Verify stats overlay IPC parsing, hotkey detection, and HUD line formatting.
   */
  void test_stats_overlay() {
    IpcCommand cmd;
    std::string code;
    std::string msg;
    std::string raw_ok = R"({"type":"set_stats_overlay","enabled":true})";
    CHECK(parse_ipc_command(raw_ok, cmd, code, msg));
    CHECK(cmd.type == IpcCommandType::SetStatsOverlay);
    CHECK(cmd.stats_overlay_enabled);
    std::string raw_bad = R"({"type":"set_stats_overlay","enabled":"yes"})";
    CHECK(!parse_ipc_command(raw_bad, cmd, code, msg));

    CHECK(
      detect_local_hotkey(SDL_SCANCODE_S, static_cast<uint16_t>(SDL_KMOD_LCTRL | SDL_KMOD_LALT | SDL_KMOD_LSHIFT)) ==
      LocalHotkey::ToggleStatsOverlay
    );
    const uint16_t physical_only_mod = combine_physical_modifier_mask(0, 0, true, true, true);
    CHECK(detect_local_hotkey(SDL_SCANCODE_Q, physical_only_mod) == LocalHotkey::Quit);
    CHECK(detect_local_hotkey(SDL_SCANCODE_Z, physical_only_mod) == LocalHotkey::ToggleGrab);
    CHECK(detect_local_hotkey(SDL_SCANCODE_S, physical_only_mod) == LocalHotkey::ToggleStatsOverlay);
    CHECK(detect_local_hotkey(SDL_SCANCODE_Q, combine_physical_modifier_mask(0, 0, true, true, false)) == LocalHotkey::None);

    CHECK(video_format_label(VIDEO_FORMAT_H264) == "H.264");
    CHECK(video_format_label(VIDEO_FORMAT_H265) == "HEVC");
    CHECK(video_format_label(VIDEO_FORMAT_H265_MAIN10) == "HEVC");
    CHECK(video_format_label(VIDEO_FORMAT_AV1_MAIN8) == "AV1");
    CHECK(video_format_label(VIDEO_FORMAT_AV1_MAIN10) == "AV1");

    OverlayMetrics metrics;
    metrics.width = 2560;
    metrics.height = 1440;
    metrics.rx_fps = 60.0;
    metrics.dec_fps = 59.8;
    metrics.pending_frames = 1;
    metrics.rtt_ms = 3;
    metrics.rtt_variance_ms = 1;
    metrics.bitrate_mbps = 22.5;
    metrics.frame_loss_pct = 0.5;
    metrics.total_dropped_frames = 4;
    metrics.rtp_video_pps = 4820.0;
    metrics.rtp_fec_pps = 960.0;
    metrics.host_latency_ms = 4.2;
    metrics.decode_latency_ms = 1.8;
    metrics.render_latency_ms = 0.6;
    metrics.codec_label = "HEVC";
    metrics.hardware_decode = true;
    const auto lines = format_stats_overlay_lines(metrics);
    CHECK(lines.size() == 6);
    CHECK(lines[0] == "VIDEO  2560x1440  60.0 / 59.8 FPS  Q:1");
    CHECK(lines[1] == "CODEC  HEVC (HW)  22.5 MBPS");
    CHECK(lines[2] == "NET    RTT 3 +/-1 MS  LOSS 0.5% (DROP 4)");
    CHECK(lines[3] == "RTP    4820 PKT/S  FEC 960/S");
    CHECK(lines[4] == "LAT    HOST 4.2 MS  DEC 1.8 MS  REND 0.6 MS");

    metrics.is_10bit = true;
    metrics.host_latency_ms = -1.0;
    metrics.stall_detected = true;
    const auto lines_10b = format_stats_overlay_lines(metrics);
    CHECK(lines_10b[1] == "CODEC  HEVC 10B (HW)  22.5 MBPS");
    CHECK(lines_10b[3] == "RTP    4820 PKT/S  FEC 960/S  STALL");
    CHECK(lines_10b[4] == "LAT    HOST --  DEC 1.8 MS  REND 0.6 MS");

    metrics.hdr_active = true;
    const auto lines_hdr = format_stats_overlay_lines(metrics);
    CHECK(lines_hdr[1] == "CODEC  HEVC 10B HDR (HW)  22.5 MBPS");
  }

  /**
   * @brief Verify StatsOverlayCache dirty/clean tracking, SDR/HDR Metal rendering, and teardown safety.
   */
  void test_stats_overlay_cache() {
    StatsOverlayCache empty_cache;
    CHECK(!empty_cache.has_texture());
    CHECK(empty_cache.rebuild_count() == 0);
    CHECK(empty_cache.texture() == nullptr);
    CHECK(empty_cache.texture_width() == 0);
    CHECK(empty_cache.texture_height() == 0);
    empty_cache.reset();

    OverlayMetrics metrics;
    metrics.width = 2560;
    metrics.height = 1440;
    metrics.rx_fps = 120.0;
    metrics.dec_fps = 120.0;
    metrics.pending_frames = 0;
    metrics.rtt_ms = 2;
    metrics.rtt_variance_ms = 1;
    metrics.bitrate_mbps = 40.0;
    metrics.frame_loss_pct = 0.0;
    metrics.total_dropped_frames = 0;
    metrics.rtp_video_pps = 5200.0;
    metrics.rtp_fec_pps = 800.0;
    metrics.host_latency_ms = 2.5;
    metrics.decode_latency_ms = 0.9;
    metrics.render_latency_ms = 0.3;
    metrics.codec_label = "HEVC";
    metrics.hardware_decode = true;

    // Null renderer and zero output dimensions must fail cleanly without allocating.
    empty_cache.render(nullptr, 1920, 1080, metrics);
    CHECK(!empty_cache.has_texture());
    CHECK(empty_cache.rebuild_count() == 0);

    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
      std::cout << "[skip] SDL_INIT_VIDEO unavailable for StatsOverlayCache render test\n";
      return;
    }

    const auto exercise_renderer = [&](SDL_Colorspace output_cs, const char *label) {
      OverlayMetrics m = metrics;
      SDL_Window *win = SDL_CreateWindow("hud-cache-test", 1280, 720, SDL_WINDOW_HIDDEN);
      if (win == nullptr) {
        return;
      }
      SDL_PropertiesID rprops = SDL_CreateProperties();
      SDL_SetPointerProperty(rprops, SDL_PROP_RENDERER_CREATE_WINDOW_POINTER, win);
      SDL_SetNumberProperty(rprops, SDL_PROP_RENDERER_CREATE_PRESENT_VSYNC_NUMBER, 0);
      SDL_SetNumberProperty(rprops, SDL_PROP_RENDERER_CREATE_OUTPUT_COLORSPACE_NUMBER, static_cast<Sint64>(output_cs));
      SDL_Renderer *ren = SDL_CreateRendererWithProperties(rprops);
      SDL_DestroyProperties(rprops);
      if (ren == nullptr) {
        SDL_DestroyWindow(win);
        return;
      }

      StatsOverlayCache cache;
      CHECK(SDL_RenderClear(ren));
      cache.render(ren, 1920, 1080, m);
      CHECK(cache.has_texture());
      CHECK(cache.rebuild_count() == 1);
      CHECK(cache.texture_width() > 0 && cache.texture_height() > 0);
      SDL_Texture *first_tex = cache.texture();
      CHECK(first_tex != nullptr);

      // Verify explicit sRGB colorspace + blend mode so linear HDR never blows out the HUD.
      const SDL_PropertiesID tex_props = SDL_GetTextureProperties(first_tex);
      const Sint64 tex_cs = SDL_GetNumberProperty(tex_props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, 0);
      CHECK(tex_cs == 0 || static_cast<SDL_Colorspace>(tex_cs) == SDL_COLORSPACE_SRGB);
      SDL_BlendMode bm = SDL_BLENDMODE_NONE;
      CHECK(SDL_GetTextureBlendMode(first_tex, &bm));
      CHECK(bm == SDL_BLENDMODE_BLEND);

      // Repeated identical frames must reuse the exact same texture with zero rebuilds.
      for (int i = 0; i < 60; ++i) {
        cache.render(ren, 1920, 1080, m);
      }
      CHECK(cache.rebuild_count() == 1);
      CHECK(cache.texture() == first_tex);

      // Changing stats text uploads once and reuses the existing texture handle.
      m.rtt_ms = 5;
      cache.render(ren, 1920, 1080, m);
      CHECK(cache.rebuild_count() == 2);
      CHECK(cache.texture() == first_tex);

      // Crossing the loss-alert threshold triggers a rebuild.
      m.frame_loss_pct = 2.5;
      cache.render(ren, 1920, 1080, m);
      CHECK(cache.rebuild_count() == 3);

      // Changing resolution/scale rebuilds cleanly with larger panel dimensions.
      const int w_1080 = cache.texture_width();
      cache.render(ren, 2560, 1440, m);
      CHECK(cache.rebuild_count() == 4);
      CHECK(cache.texture_width() > w_1080);

      // Switching renderer rebuilds cleanly on the new renderer.
      SDL_Window *win2 = SDL_CreateWindow("hud-cache-test-2", 640, 360, SDL_WINDOW_HIDDEN);
      if (win2 != nullptr) {
        SDL_Renderer *ren2 = SDL_CreateRenderer(win2, nullptr);
        if (ren2 != nullptr) {
          cache.render(ren2, 1920, 1080, m);
          CHECK(cache.rebuild_count() == 5);
          cache.reset();
          SDL_DestroyRenderer(ren2);
        }
        SDL_DestroyWindow(win2);
      }

      // Measure cached steady-state HUD draw cost (excluding present).
      cache.render(ren, 1920, 1080, m);
      const uint64_t before_bench = cache.rebuild_count();
      constexpr int kBenchIters = 200;
      const auto t0 = std::chrono::steady_clock::now();
      for (int i = 0; i < kBenchIters; ++i) {
        cache.render(ren, 1920, 1080, m);
      }
      const auto t1 = std::chrono::steady_clock::now();
      CHECK(cache.rebuild_count() == before_bench);
      const double avg_ms = std::chrono::duration<double, std::milli>(t1 - t0).count() / static_cast<double>(kBenchIters);
      std::cout << "[bench] StatsOverlayCache (" << label << ", " << SDL_GetRendererName(ren)
                << "): " << avg_ms << " ms/frame (rebuilds=" << cache.rebuild_count() << ")\n";

      // Reset releases texture cleanly and is idempotent before renderer destruction.
      cache.reset();
      CHECK(!cache.has_texture());
      CHECK(cache.texture() == nullptr);
      cache.reset();

      SDL_DestroyRenderer(ren);
      SDL_DestroyWindow(win);
    };

    exercise_renderer(SDL_COLORSPACE_SRGB, "sdr");
    exercise_renderer(SDL_COLORSPACE_SRGB_LINEAR, "srgb-linear-hdr");
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
  }

  /**
   * @brief Verify macOS non-blocking drawable/present gate pacing, display switching, and stall backoff.
   */
  void test_macos_present_gate() {
#if defined(__APPLE__)
    using Clock = MacosPresentGate::Clock;
    const auto t0 = Clock::now();
    const auto ms = [&](double offset_ms) {
      return t0 + std::chrono::microseconds(static_cast<int64_t>(offset_ms * 1000.0));
    };

    MacosPresentGate gate;

    // 1. VSync enabled disables gating completely.
    gate.configure(true, 60.0, 120.0);
    CHECK(!gate.is_proactive_gating_active());
    CHECK(gate.allow_present(t0));
    gate.record_present(t0, 16000);
    CHECK(gate.allow_present(ms(1.0)));
    CHECK(gate.remaining_wait_ms(ms(1.0)) == 0);

    // 2. Unknown display refresh rate never throttles.
    gate.configure(false, 0.0, 120.0);
    CHECK(!gate.is_proactive_gating_active());
    CHECK(gate.allow_present(t0));
    gate.record_present(t0, 300);
    CHECK(gate.allow_present(ms(2.0)));

    // 3. 120 Hz display streaming 120 fps has zero proactive throttling.
    gate.configure(false, 120.0, 120.0);
    CHECK(!gate.is_proactive_gating_active());
    for (int i = 0; i < 120; ++i) {
      const auto now = ms(static_cast<double>(i) * (1000.0 / 120.0));
      CHECK(gate.allow_present(now));
      gate.record_present(now, 400);
    }

    // 4. 60 Hz display streaming 60 fps has zero proactive throttling.
    gate.configure(false, 60.0, 60.0);
    CHECK(!gate.is_proactive_gating_active());
    for (int i = 0; i < 60; ++i) {
      const auto now = ms(static_cast<double>(i) * (1000.0 / 60.0));
      CHECK(gate.allow_present(now));
      gate.record_present(now, 400);
    }

    // 5. 60 Hz display streaming 120 fps gates smoothly to ~60 presents/sec without blocking.
    gate.configure(false, 60.0, 120.0);
    CHECK(gate.is_proactive_gating_active());
    int presented = 0;
    int skipped = 0;
    for (int i = 0; i < 120; ++i) {
      const auto now = ms(static_cast<double>(i) * (1000.0 / 120.0));
      if (gate.allow_present(now)) {
        ++presented;
        gate.record_present(now, 350);
      } else {
        ++skipped;
        CHECK(gate.remaining_wait_ms(now) > 0);
      }
    }
    CHECK(presented >= 58 && presented <= 62);
    CHECK(skipped >= 58 && skipped <= 62);

    // 6. Dynamic display switch 60 Hz -> 120 Hz unthrottles immediately.
    gate.configure(false, 60.0, 120.0);
    CHECK(gate.allow_present(t0));
    gate.record_present(t0, 350);
    CHECK(!gate.allow_present(ms(4.0)));
    gate.set_display_hz(120.0);
    CHECK(!gate.is_proactive_gating_active());
    CHECK(gate.allow_present(ms(4.0)));
    CHECK(gate.remaining_wait_ms(ms(4.0)) == 0);

    // 7. Dynamic display switch 120 Hz -> 60 Hz re-enables proactive gating immediately.
    gate.set_display_hz(60.0);
    CHECK(gate.is_proactive_gating_active());
    CHECK(gate.allow_present(ms(10.0)));
    gate.record_present(ms(10.0), 350);
    CHECK(!gate.allow_present(ms(18.0)));

    // 8. Adaptive stall cooldown activates only after two consecutive slow presents and clears on recovery.
    gate.configure(false, 60.0, 60.0);
    CHECK(!gate.is_stall_cooldown_active());
    gate.record_present(t0, 12000);
    CHECK(!gate.is_stall_cooldown_active());
    gate.record_present(ms(16.0), 14000);
    CHECK(gate.is_stall_cooldown_active());
    CHECK(!gate.allow_present(ms(35.0)));
    CHECK(gate.allow_present(ms(50.0)));
    gate.record_present(ms(50.0), 500);
    CHECK(!gate.is_stall_cooldown_active());

    // 9. Display refresh query null safety + live display check.
    CHECK(query_window_display_refresh_hz(nullptr) == 0.0);
    if (SDL_InitSubSystem(SDL_INIT_VIDEO)) {
      SDL_Window *win = SDL_CreateWindow("display-hz-test", 128, 72, SDL_WINDOW_HIDDEN);
      if (win != nullptr) {
        const double hz = query_window_display_refresh_hz(win);
        std::cout << "[info] query_window_display_refresh_hz=" << hz << " Hz\n";
        CHECK(hz >= 0.0);
        SDL_DestroyWindow(win);
      }
      SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
#endif
  }

  /**
   * @brief Verify macOS CGKeyCode/CGEventFlags translation, system-shortcut interception rules,
   *        key-up consistency tracking, capture activation truth table, and CapsLock tap handling.
   */
  void test_macos_key_capture_logic() {
    // 1. Keycode -> SDL_Scancode mapping across ANSI/ISO/Apple keys.
    CHECK(macos_keycode_to_sdl_scancode(0x00) == SDL_SCANCODE_A);
    CHECK(macos_keycode_to_sdl_scancode(0x0B) == SDL_SCANCODE_B);
    CHECK(macos_keycode_to_sdl_scancode(0x08) == SDL_SCANCODE_C);
    CHECK(macos_keycode_to_sdl_scancode(0x06) == SDL_SCANCODE_Z);
    CHECK(macos_keycode_to_sdl_scancode(0x1D) == SDL_SCANCODE_0);
    CHECK(macos_keycode_to_sdl_scancode(0x12) == SDL_SCANCODE_1);
    CHECK(macos_keycode_to_sdl_scancode(0x19) == SDL_SCANCODE_9);
    CHECK(macos_keycode_to_sdl_scancode(0x31) == SDL_SCANCODE_SPACE);
    CHECK(macos_keycode_to_sdl_scancode(0x30) == SDL_SCANCODE_TAB);
    CHECK(macos_keycode_to_sdl_scancode(0x24) == SDL_SCANCODE_RETURN);
    CHECK(macos_keycode_to_sdl_scancode(0x35) == SDL_SCANCODE_ESCAPE);
    CHECK(macos_keycode_to_sdl_scancode(0x33) == SDL_SCANCODE_BACKSPACE);
    CHECK(macos_keycode_to_sdl_scancode(0x75) == SDL_SCANCODE_DELETE);
    CHECK(macos_keycode_to_sdl_scancode(0x39) == SDL_SCANCODE_CAPSLOCK);
    CHECK(macos_keycode_to_sdl_scancode(0x37) == SDL_SCANCODE_LGUI);
    CHECK(macos_keycode_to_sdl_scancode(0x36) == SDL_SCANCODE_RGUI);
    CHECK(macos_keycode_to_sdl_scancode(0x38) == SDL_SCANCODE_LSHIFT);
    CHECK(macos_keycode_to_sdl_scancode(0x3C) == SDL_SCANCODE_RSHIFT);
    CHECK(macos_keycode_to_sdl_scancode(0x3A) == SDL_SCANCODE_LALT);
    CHECK(macos_keycode_to_sdl_scancode(0x3D) == SDL_SCANCODE_RALT);
    CHECK(macos_keycode_to_sdl_scancode(0x3B) == SDL_SCANCODE_LCTRL);
    CHECK(macos_keycode_to_sdl_scancode(0x3E) == SDL_SCANCODE_RCTRL);
    CHECK(macos_keycode_to_sdl_scancode(0x7B) == SDL_SCANCODE_LEFT);
    CHECK(macos_keycode_to_sdl_scancode(0x7C) == SDL_SCANCODE_RIGHT);
    CHECK(macos_keycode_to_sdl_scancode(0x7D) == SDL_SCANCODE_DOWN);
    CHECK(macos_keycode_to_sdl_scancode(0x7E) == SDL_SCANCODE_UP);
    CHECK(macos_keycode_to_sdl_scancode(0x73) == SDL_SCANCODE_HOME);
    CHECK(macos_keycode_to_sdl_scancode(0x77) == SDL_SCANCODE_END);
    CHECK(macos_keycode_to_sdl_scancode(0x74) == SDL_SCANCODE_PAGEUP);
    CHECK(macos_keycode_to_sdl_scancode(0x79) == SDL_SCANCODE_PAGEDOWN);
    CHECK(macos_keycode_to_sdl_scancode(0x7A) == SDL_SCANCODE_F1);
    CHECK(macos_keycode_to_sdl_scancode(0x78) == SDL_SCANCODE_F2);
    CHECK(macos_keycode_to_sdl_scancode(0x63) == SDL_SCANCODE_F3);
    CHECK(macos_keycode_to_sdl_scancode(0x76) == SDL_SCANCODE_F4);
    CHECK(macos_keycode_to_sdl_scancode(0x60) == SDL_SCANCODE_F5);
    CHECK(macos_keycode_to_sdl_scancode(0x61) == SDL_SCANCODE_F6);
    CHECK(macos_keycode_to_sdl_scancode(0x62) == SDL_SCANCODE_F7);
    CHECK(macos_keycode_to_sdl_scancode(0x64) == SDL_SCANCODE_F8);
    CHECK(macos_keycode_to_sdl_scancode(0x65) == SDL_SCANCODE_F9);
    CHECK(macos_keycode_to_sdl_scancode(0x6D) == SDL_SCANCODE_F10);
    CHECK(macos_keycode_to_sdl_scancode(0x67) == SDL_SCANCODE_F11);
    CHECK(macos_keycode_to_sdl_scancode(0x6F) == SDL_SCANCODE_F12);
    // Apple special top-row CGKeyCodes emitted when standard F-keys is OFF.
    CHECK(macos_keycode_to_sdl_scancode(145) == SDL_SCANCODE_F1);  // 0x91 Brightness Down
    CHECK(macos_keycode_to_sdl_scancode(144) == SDL_SCANCODE_F2);  // 0x90 Brightness Up
    CHECK(macos_keycode_to_sdl_scancode(160) == SDL_SCANCODE_F3);  // 0xA0 Mission Control
    CHECK(macos_keycode_to_sdl_scancode(131) == SDL_SCANCODE_F4);  // 0x83 Launchpad
    CHECK(macos_keycode_to_sdl_scancode(177) == SDL_SCANCODE_F4);  // 0xB1 Spotlight
    CHECK(macos_keycode_to_sdl_scancode(130) == SDL_SCANCODE_F4);  // 0x82 Dashboard
    CHECK(macos_keycode_to_sdl_scancode(176) == SDL_SCANCODE_F5);  // 0xB0 Dictation
    CHECK(macos_keycode_to_sdl_scancode(178) == SDL_SCANCODE_F6);  // 0xB2 Do Not Disturb / Focus
    // Legacy HIToolbox volume/mute keycodes remain backward-compatible.
    CHECK(macos_keycode_to_sdl_scancode(0x48) == SDL_SCANCODE_VOLUMEUP);
    CHECK(macos_keycode_to_sdl_scancode(0x49) == SDL_SCANCODE_VOLUMEDOWN);
    CHECK(macos_keycode_to_sdl_scancode(0x4A) == SDL_SCANCODE_MUTE);
    CHECK(macos_keycode_to_sdl_scancode(0x1B) == SDL_SCANCODE_MINUS);
    CHECK(macos_keycode_to_sdl_scancode(0x18) == SDL_SCANCODE_EQUALS);
    CHECK(macos_keycode_to_sdl_scancode(0x21) == SDL_SCANCODE_LEFTBRACKET);
    CHECK(macos_keycode_to_sdl_scancode(0x1E) == SDL_SCANCODE_RIGHTBRACKET);
    CHECK(macos_keycode_to_sdl_scancode(0x2A) == SDL_SCANCODE_BACKSLASH);
    CHECK(macos_keycode_to_sdl_scancode(0x29) == SDL_SCANCODE_SEMICOLON);
    CHECK(macos_keycode_to_sdl_scancode(0x27) == SDL_SCANCODE_APOSTROPHE);
    CHECK(macos_keycode_to_sdl_scancode(0x2B) == SDL_SCANCODE_COMMA);
    CHECK(macos_keycode_to_sdl_scancode(0x2F) == SDL_SCANCODE_PERIOD);
    CHECK(macos_keycode_to_sdl_scancode(0x2C) == SDL_SCANCODE_SLASH);
    CHECK(macos_keycode_to_sdl_scancode(0x32) == SDL_SCANCODE_GRAVE);
    CHECK(macos_keycode_to_sdl_scancode(0x52) == SDL_SCANCODE_KP_0);
    CHECK(macos_keycode_to_sdl_scancode(0x4C) == SDL_SCANCODE_KP_ENTER);
    CHECK(macos_keycode_to_sdl_scancode(0xFFFF) == SDL_SCANCODE_UNKNOWN);

    // 2. CGEventFlags -> SDL_Keymod conversion (both generic and left/right device masks).
    CHECK(macos_flags_to_sdl_mod(0) == SDL_KMOD_NONE);
    CHECK(macos_flags_to_sdl_mod(kMacosFlagCommand) == SDL_KMOD_LGUI);
    CHECK(macos_flags_to_sdl_mod(kMacosFlagCommand | kMacosDeviceRightCommand) == SDL_KMOD_RGUI);
    CHECK(macos_flags_to_sdl_mod(kMacosFlagShift | kMacosDeviceRightShift) == SDL_KMOD_RSHIFT);
    CHECK(macos_flags_to_sdl_mod(kMacosFlagControl | kMacosDeviceRightControl) == SDL_KMOD_RCTRL);
    CHECK(macos_flags_to_sdl_mod(kMacosFlagAlternate | kMacosDeviceRightAlternate) == SDL_KMOD_RALT);
    CHECK(
      macos_flags_to_sdl_mod(kMacosFlagCommand | kMacosFlagShift | kMacosFlagAlphaShift) ==
      static_cast<uint16_t>(SDL_KMOD_LGUI | SDL_KMOD_LSHIFT | SDL_KMOD_CAPS)
    );

    // 3. System shortcut interception rules.
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_SPACE, SDL_KMOD_LGUI, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_TAB, SDL_KMOD_LGUI, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_TAB, SDL_KMOD_LGUI | SDL_KMOD_LSHIFT, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_Q, SDL_KMOD_LGUI, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_H, SDL_KMOD_LGUI, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_M, SDL_KMOD_LGUI, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_GRAVE, SDL_KMOD_RGUI, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_SPACE, SDL_KMOD_LCTRL, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_LEFT, SDL_KMOD_LCTRL, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_RIGHT, SDL_KMOD_RCTRL, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_UP, SDL_KMOD_LCTRL, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_DOWN, SDL_KMOD_LCTRL, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_F2, SDL_KMOD_LCTRL, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_TAB, SDL_KMOD_LALT, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_SPACE, SDL_KMOD_LALT, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_ESCAPE, SDL_KMOD_RALT, false));
    // All standard top-row F1-F12 keys (unmodified or with Shift/Alt/Ctrl/Cmd) must be intercepted.
    const std::array<uint16_t, 5> fkey_mods {
      SDL_KMOD_NONE,
      SDL_KMOD_LSHIFT,
      SDL_KMOD_LALT,
      SDL_KMOD_LCTRL,
      SDL_KMOD_LGUI,
    };
    for (int sc = static_cast<int>(SDL_SCANCODE_F1); sc <= static_cast<int>(SDL_SCANCODE_F12); ++sc) {
      const auto f_scancode = static_cast<SDL_Scancode>(sc);
      for (const uint16_t mod : fkey_mods) {
        CHECK(should_macos_tap_intercept_key(f_scancode, mod, false));
      }
      CHECK(
        should_macos_tap_intercept_key(
          f_scancode,
          static_cast<uint16_t>(SDL_KMOD_LCTRL | SDL_KMOD_LALT | SDL_KMOD_LSHIFT),
          false
        )
      );
    }
    // Apple special top-row keycodes also resolve to F1-F6 and are intercepted.
    for (const uint16_t special_kc : {130U, 131U, 144U, 145U, 160U, 176U, 177U, 178U}) {
      const SDL_Scancode mapped = macos_keycode_to_sdl_scancode(special_kc);
      CHECK(mapped >= SDL_SCANCODE_F1 && mapped <= SDL_SCANCODE_F6);
      CHECK(should_macos_tap_intercept_key(mapped, SDL_KMOD_NONE, false));
      CHECK(should_macos_tap_intercept_key(mapped, SDL_KMOD_LSHIFT, false));
      CHECK(decide_macos_tap_key_down(mapped, SDL_KMOD_NONE, false) == TapKeyDownDecision::InterceptAndForward);
      CHECK(decide_macos_tap_key_down(mapped, SDL_KMOD_NONE, true) == TapKeyDownDecision::SwallowRepeat);
    }
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_CAPSLOCK, SDL_KMOD_NONE, false));
    CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_CAPSLOCK, SDL_KMOD_NONE, true));

    // SideLantern local escape hotkeys must NEVER be swallowed (even if Command is held too).
    const uint16_t escape_chord = SDL_KMOD_LCTRL | SDL_KMOD_LALT | SDL_KMOD_LSHIFT;
    const uint16_t escape_with_gui = static_cast<uint16_t>(escape_chord | SDL_KMOD_LGUI);
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_Q, escape_chord, false));
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_Z, escape_chord, false));
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_F, escape_chord, false));
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_S, escape_chord, false));
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_Q, escape_with_gui, false));
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_Z, escape_with_gui, false));
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_F, escape_with_gui, false));
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_S, escape_with_gui, false));

    // Non-CapsLock FlagsChanged and normal typing must pass through untouched to SDL.
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_LGUI, SDL_KMOD_LGUI, true));
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_LCTRL, SDL_KMOD_LCTRL, true));
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_A, SDL_KMOD_NONE, false));
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_SPACE, SDL_KMOD_NONE, false));
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_A, SDL_KMOD_LSHIFT, false));
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_RETURN, SDL_KMOD_NONE, false));
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_C, SDL_KMOD_LCTRL, false));
    CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_UNKNOWN, SDL_KMOD_LGUI, false));

    // 3b. NX_SYSDEFINED (type 14) subtype 8 aux control button decoder.
    {
      const auto make_data1 = [](uint16_t key_type, uint8_t key_state, bool is_repeat) -> int64_t {
        const uint32_t flags = (static_cast<uint32_t>(key_state) << 8) | (is_repeat ? 1U : 0U);
        return static_cast<int64_t>((static_cast<uint32_t>(key_type) << 16) | flags);
      };

      const std::array<std::pair<uint16_t, SDL_Scancode>, 12> aux_map {{
        {3, SDL_SCANCODE_F1},   // NX_KEYTYPE_BRIGHTNESS_DOWN
        {2, SDL_SCANCODE_F2},   // NX_KEYTYPE_BRIGHTNESS_UP
        {22, SDL_SCANCODE_F5},  // NX_KEYTYPE_ILLUMINATION_DOWN
        {21, SDL_SCANCODE_F6},  // NX_KEYTYPE_ILLUMINATION_UP
        {18, SDL_SCANCODE_F7},  // NX_KEYTYPE_PREVIOUS
        {20, SDL_SCANCODE_F7},  // NX_KEYTYPE_REWIND
        {16, SDL_SCANCODE_F8},  // NX_KEYTYPE_PLAY
        {17, SDL_SCANCODE_F9},  // NX_KEYTYPE_NEXT
        {19, SDL_SCANCODE_F9},  // NX_KEYTYPE_FAST
        {7, SDL_SCANCODE_F10},  // NX_KEYTYPE_MUTE
        {1, SDL_SCANCODE_F11},  // NX_KEYTYPE_SOUND_DOWN
        {0, SDL_SCANCODE_F12},  // NX_KEYTYPE_SOUND_UP
      }};

      for (const auto &[key_type, expected_scancode] : aux_map) {
        MacosSysDefinedKeyEvent ev {};
        // Key down (0x0A), non-repeat
        CHECK(decode_macos_sysdefined_aux_key(8, make_data1(key_type, 0x0A, false), ev));
        CHECK(ev.scancode == expected_scancode);
        CHECK(ev.pressed);
        CHECK(!ev.is_repeat);

        // Key down (0x0A), repeat
        CHECK(decode_macos_sysdefined_aux_key(8, make_data1(key_type, 0x0A, true), ev));
        CHECK(ev.scancode == expected_scancode);
        CHECK(ev.pressed);
        CHECK(ev.is_repeat);

        // Key up (0x0B), non-repeat
        CHECK(decode_macos_sysdefined_aux_key(8, make_data1(key_type, 0x0B, false), ev));
        CHECK(ev.scancode == expected_scancode);
        CHECK(!ev.pressed);
        CHECK(!ev.is_repeat);
      }

      // Non-aux subtype must be ignored.
      MacosSysDefinedKeyEvent ignored {};
      CHECK(!decode_macos_sysdefined_aux_key(7, make_data1(0, 0x0A, false), ignored));
      CHECK(!decode_macos_sysdefined_aux_key(0, make_data1(3, 0x0A, false), ignored));
      CHECK(ignored.scancode == SDL_SCANCODE_UNKNOWN);

      // Unknown key types (power=6, eject=14, illumination_toggle=23, high-bit=0x8001) must be ignored.
      for (const uint16_t unknown_key : {6U, 14U, 23U, 0x8001U, 0xFFFFU}) {
        CHECK(!decode_macos_sysdefined_aux_key(8, make_data1(unknown_key, 0x0A, false), ignored));
        CHECK(ignored.scancode == SDL_SCANCODE_UNKNOWN);
      }

      // Invalid key states must be ignored.
      for (const uint8_t bad_state : {0x00U, 0x01U, 0x09U, 0x0CU, 0xFFU}) {
        CHECK(!decode_macos_sysdefined_aux_key(8, make_data1(0, bad_state, false), ignored));
        CHECK(ignored.scancode == SDL_SCANCODE_UNKNOWN);
      }
    }

    // 4. Tap-intercepted KeyUp consistency when modifier is released before the main key.
    {
      TapInterceptedScancodeSet tracked;
      // Cmd+Space Down intercepted -> Space marked.
      CHECK(should_macos_tap_intercept_key(SDL_SCANCODE_SPACE, SDL_KMOD_LGUI, false));
      tracked.mark(SDL_SCANCODE_SPACE);
      CHECK(tracked.contains(SDL_SCANCODE_SPACE));
      // User releases Cmd first; Space Up arrives with sdl_mod == 0.
      CHECK(!should_macos_tap_intercept_key(SDL_SCANCODE_SPACE, SDL_KMOD_NONE, false));
      CHECK(tracked.take(SDL_SCANCODE_SPACE));
      CHECK(!tracked.contains(SDL_SCANCODE_SPACE));
      CHECK(!tracked.take(SDL_SCANCODE_SPACE));

      // Non-intercepted key Up must return false.
      CHECK(!tracked.take(SDL_SCANCODE_A));
      // Clear resets all pending tracked keys.
      tracked.mark(SDL_SCANCODE_TAB);
      tracked.mark(SDL_SCANCODE_F11);
      tracked.clear();
      CHECK(!tracked.contains(SDL_SCANCODE_TAB));
      CHECK(!tracked.contains(SDL_SCANCODE_F11));
      // Out-of-range / unknown scancodes are ignored safely.
      tracked.mark(SDL_SCANCODE_UNKNOWN);
      CHECK(!tracked.take(SDL_SCANCODE_UNKNOWN));
    }

    // 5. Exhaustive truth table for macos_should_capture_system_keys().
    for (int mask = 0; mask < 32; ++mask) {
      const bool streaming = (mask & 1) != 0;
      const bool capture_system_keys = (mask & 2) != 0;
      const bool window_focused = (mask & 4) != 0;
      const bool absolute_mouse_mode = (mask & 8) != 0;
      const bool mouse_captured = (mask & 16) != 0;
      const bool expected = streaming && capture_system_keys && window_focused && (absolute_mouse_mode || mouse_captured);
      CHECK(
        macos_should_capture_system_keys(
          streaming,
          capture_system_keys,
          window_focused,
          absolute_mouse_mode,
          mouse_captured
        ) == expected
      );
    }

    // 6. MacosCapsLockTracker edge cases (exactly 1 pulse per physical tap).
    {
      MacosCapsLockTracker tracker;
      // Case A: Press+release pairs where AlphaShift stays latched across release.
      tracker.reset(false);
      CHECK(tracker.on_event(false, false, true, true, kMacosFlagAlphaShift));
      CHECK(!tracker.on_event(false, false, true, false, kMacosFlagAlphaShift));
      CHECK(tracker.on_event(false, false, true, true, 0));
      CHECK(!tracker.on_event(false, false, true, false, 0));

      // Case B: Toggle-only FlagsChanged with HID down on each press.
      tracker.reset(false);
      CHECK(tracker.on_event(false, false, true, true, kMacosFlagAlphaShift));
      CHECK(tracker.on_event(false, false, true, true, 0));

      // Case B2: Standard toggle-only mode (ABC-switch OFF):
      // Press 1 (hid=true, alpha=true) -> pulse; Press 2 (hid=false, alpha=false) -> pulse.
      tracker.reset(false);
      CHECK(tracker.on_event(false, false, true, true, kMacosFlagAlphaShift));
      CHECK(tracker.on_event(false, false, true, false, 0));
      CHECK(tracker.on_event(false, false, true, true, kMacosFlagAlphaShift));
      CHECK(tracker.on_event(false, false, true, false, 0));

      // Case B3: CapsLock starts ON at focus gain (reset(true)): first press (hid=false, alpha=false) -> pulse.
      tracker.reset(true);
      CHECK(tracker.on_event(false, false, true, false, 0));
      CHECK(tracker.on_event(false, false, true, true, kMacosFlagAlphaShift));

      // Case C: Chinese IME "Use Caps Lock key to switch to and from ABC" stateless short tap.
      tracker.reset(false);
      CHECK(tracker.on_event(false, false, true, true, kMacosDeviceAlphaShiftStateless));
      CHECK(!tracker.on_event(false, false, true, false, 0));

      // Case D: Long-press ON transition from stateless ABC flag to held AlphaShift does not double-fire.
      tracker.reset(false);
      CHECK(tracker.on_event(false, false, true, true, kMacosDeviceAlphaShiftStateless));
      CHECK(!tracker.on_event(false, false, true, true, kMacosFlagAlphaShift));
      CHECK(!tracker.on_event(false, false, true, false, kMacosFlagAlphaShift));

      // Case D2: Long-press OFF in ABC-switch mode when CapsLock starts ON does not double-fire.
      tracker.reset(true);
      CHECK(tracker.on_event(false, false, true, true, kMacosDeviceAlphaShiftStateless | kMacosFlagAlphaShift));
      CHECK(!tracker.on_event(false, false, true, true, 0));
      CHECK(!tracker.on_event(false, false, true, false, 0));

      // Case D3: Device-independent kMacosFlagAlphaShiftStateless (0x01000000ULL) behaves identically to 0x80ULL.
      CHECK(kMacosFlagAlphaShiftStateless == 0x01000000ULL);
      tracker.reset(false);
      CHECK(tracker.on_event(false, false, true, true, kMacosFlagAlphaShiftStateless));
      CHECK(!tracker.on_event(false, false, true, false, 0));
      tracker.reset(false);
      CHECK(tracker.on_event(false, false, true, false, kMacosFlagAlphaShiftStateless));
      CHECK(!tracker.on_event(false, false, true, false, 0));
      tracker.reset(false);
      CHECK(tracker.on_event(false, false, true, true, kMacosFlagAlphaShiftStateless));
      CHECK(!tracker.on_event(false, false, true, true, kMacosFlagAlphaShift));
      CHECK(!tracker.on_event(false, false, true, false, kMacosFlagAlphaShift));
      tracker.reset(true);
      CHECK(tracker.on_event(false, false, true, true, kMacosFlagAlphaShiftStateless | kMacosFlagAlphaShift));
      CHECK(!tracker.on_event(false, false, true, true, 0));
      CHECK(!tracker.on_event(false, false, true, false, 0));

      // Case E: Ultra-fast tap where HID is already up when FlagsChanged runs.
      tracker.reset(false);
      CHECK(tracker.on_event(false, false, true, false, kMacosDeviceAlphaShiftStateless));
      CHECK(!tracker.on_event(false, false, true, false, 0));
      CHECK(tracker.on_event(false, false, true, false, kMacosFlagAlphaShift));
      CHECK(tracker.on_event(false, false, true, false, 0));

      // Case F: Explicit KeyDown (with repeat) + KeyUp.
      tracker.reset(false);
      CHECK(tracker.on_event(true, false, false, true, 0));
      CHECK(!tracker.on_event(true, false, false, true, 0));
      CHECK(!tracker.on_event(false, true, false, false, 0));
      CHECK(tracker.on_event(true, false, false, true, 0));
    }

    // 7. SDL user event pack/unpack round-trip.
    {
      SDL_Event ev {};
      const CapturedKeyEvent original {SDL_SCANCODE_SPACE, CapturedKeyAction::Down, SDL_KMOD_LGUI | SDL_KMOD_LSHIFT};
      pack_captured_key_user_event(ev, 0x8123, original);
      CHECK(ev.type == 0x8123);
      const CapturedKeyEvent decoded = unpack_captured_key_user_event(ev);
      CHECK(decoded.scancode == original.scancode);
      CHECK(decoded.action == original.action);
      CHECK(decoded.sdl_mod == original.sdl_mod);

      pack_captured_key_user_event(ev, 0x8123, {SDL_SCANCODE_CAPSLOCK, CapturedKeyAction::CapsLockTap, 0});
      const CapturedKeyEvent caps_decoded = unpack_captured_key_user_event(ev);
      CHECK(caps_decoded.scancode == SDL_SCANCODE_CAPSLOCK);
      CHECK(caps_decoded.action == CapturedKeyAction::CapsLockTap);
      CHECK(caps_decoded.sdl_mod == 0);
    }

    // 8. CapsLock pulse helper emits paired VK_CAPITAL DOWN + UP without sticking in pressed_keys.
    {
      struct SentEvent {
        short key_code;
        char action;
        char modifiers;
        char flags;
      };

      std::vector<SentEvent> sent;
      std::unordered_map<int, KeyMapping> pressed_keys;
      emit_capslock_tap_pulse([&](short key_code, char action, char modifiers, char flags) {
        sent.push_back({key_code, action, modifiers, flags});
      });
      CHECK(sent.size() == 2);
      CHECK(sent[0].key_code == static_cast<short>(0x8000 | kVkCapital));
      CHECK(sent[0].action == KEY_ACTION_DOWN);
      CHECK(sent[0].modifiers == 0 && sent[0].flags == 0);
      CHECK(sent[1].key_code == static_cast<short>(0x8000 | kVkCapital));
      CHECK(sent[1].action == KEY_ACTION_UP);
      CHECK(sent[1].modifiers == 0 && sent[1].flags == 0);
      CHECK(pressed_keys.empty());
    }

    // 9. Modifier release helper clears exact side, clears opposite side when group is cleared,
    //    and stays idempotent when a key is not in pressed_keys.
    {
      CHECK(should_macos_tap_emit_modifier_up(SDL_SCANCODE_LGUI, SDL_KMOD_NONE));
      CHECK(should_macos_tap_emit_modifier_up(SDL_SCANCODE_RGUI, SDL_KMOD_LGUI));
      CHECK(!should_macos_tap_emit_modifier_up(SDL_SCANCODE_LGUI, SDL_KMOD_LGUI));
      CHECK(should_macos_tap_emit_modifier_up(SDL_SCANCODE_LCTRL, SDL_KMOD_NONE));
      CHECK(!should_macos_tap_emit_modifier_up(SDL_SCANCODE_RCTRL, SDL_KMOD_RCTRL));
      CHECK(should_macos_tap_emit_modifier_up(SDL_SCANCODE_LSHIFT, SDL_KMOD_NONE));
      CHECK(!should_macos_tap_emit_modifier_up(SDL_SCANCODE_RSHIFT, SDL_KMOD_RSHIFT));
      CHECK(should_macos_tap_emit_modifier_up(SDL_SCANCODE_LALT, SDL_KMOD_NONE));
      CHECK(!should_macos_tap_emit_modifier_up(SDL_SCANCODE_RALT, SDL_KMOD_RALT));
      CHECK(!should_macos_tap_emit_modifier_up(SDL_SCANCODE_SPACE, SDL_KMOD_NONE));

      std::unordered_map<int, KeyMapping> pressed_keys;
      std::vector<SDL_Scancode> released;
      const auto release_from_map = [&](SDL_Scancode sc, uint16_t /*mod*/) {
        if (pressed_keys.erase(static_cast<int>(sc)) > 0) {
          released.push_back(sc);
        }
      };

      // Exact side release while opposite side remains held: only RGUI is released.
      pressed_keys[static_cast<int>(SDL_SCANCODE_LGUI)] = sdl_scancode_to_vk(SDL_SCANCODE_LGUI);
      pressed_keys[static_cast<int>(SDL_SCANCODE_RGUI)] = sdl_scancode_to_vk(SDL_SCANCODE_RGUI);
      release_captured_key_up(SDL_SCANCODE_RGUI, SDL_KMOD_LGUI, release_from_map);
      CHECK(released.size() == 1 && released[0] == SDL_SCANCODE_RGUI);
      CHECK(pressed_keys.count(static_cast<int>(SDL_SCANCODE_LGUI)) == 1);
      CHECK(pressed_keys.count(static_cast<int>(SDL_SCANCODE_RGUI)) == 0);

      // Device-independent fallback mismatch: LGUI was synthetically inserted by sync_missing_modifiers_down,
      // user releases RGUI with SDL_KMOD_GUI now cleared -> LGUI is released too.
      released.clear();
      release_captured_key_up(SDL_SCANCODE_RGUI, SDL_KMOD_NONE, release_from_map);
      CHECK(released.size() == 1 && released[0] == SDL_SCANCODE_LGUI);
      CHECK(pressed_keys.empty());

      // Full group clear when both sides are present releases both exact and opposite sides.
      released.clear();
      pressed_keys[static_cast<int>(SDL_SCANCODE_LCTRL)] = sdl_scancode_to_vk(SDL_SCANCODE_LCTRL);
      pressed_keys[static_cast<int>(SDL_SCANCODE_RCTRL)] = sdl_scancode_to_vk(SDL_SCANCODE_RCTRL);
      pressed_keys[static_cast<int>(SDL_SCANCODE_LSHIFT)] = sdl_scancode_to_vk(SDL_SCANCODE_LSHIFT);
      release_captured_key_up(SDL_SCANCODE_RCTRL, SDL_KMOD_LSHIFT, release_from_map);
      CHECK(released.size() == 2);
      CHECK(released[0] == SDL_SCANCODE_RCTRL && released[1] == SDL_SCANCODE_LCTRL);
      CHECK(pressed_keys.size() == 1 && pressed_keys.count(static_cast<int>(SDL_SCANCODE_LSHIFT)) == 1);

      // Idempotency: releasing a key/group not in pressed_keys emits zero UP events.
      released.clear();
      release_captured_key_up(SDL_SCANCODE_LALT, SDL_KMOD_NONE, release_from_map);
      release_captured_key_up(SDL_SCANCODE_RGUI, SDL_KMOD_NONE, release_from_map);
      CHECK(released.empty());
      CHECK(pressed_keys.size() == 1 && pressed_keys.count(static_cast<int>(SDL_SCANCODE_LSHIFT)) == 1);
    }

    // 10. Autorepeat of a non-intercepted key while a modifier is held must NOT mark tracked
    //     intercepted scancodes or steal KeyUp from SDL.
    {
      TapInterceptedScancodeSet tracked;
      // Space pressed without modifiers -> PassThrough (owned by SDL, not marked in tracked).
      CHECK(decide_macos_tap_key_down(SDL_SCANCODE_SPACE, SDL_KMOD_NONE, false) == TapKeyDownDecision::PassThrough);
      CHECK(!tracked.contains(SDL_SCANCODE_SPACE));

      // User presses Cmd while still holding Space; autorepeat Space Down arrives with LGUI held.
      const TapKeyDownDecision repeat_decision =
        decide_macos_tap_key_down(SDL_SCANCODE_SPACE, SDL_KMOD_LGUI, true);
      CHECK(repeat_decision == TapKeyDownDecision::SwallowRepeat);
      if (repeat_decision == TapKeyDownDecision::InterceptAndForward) {
        tracked.mark(SDL_SCANCODE_SPACE);
      }
      // Space must remain unmarked so SDL still receives the matching KeyUp.
      CHECK(!tracked.contains(SDL_SCANCODE_SPACE));
      CHECK(!tracked.take(SDL_SCANCODE_SPACE));

      // Conversely, a fresh intercepted Cmd+Space Down IS marked, autorepeat keeps it marked,
      // and matching Space Up is taken by the tap.
      const TapKeyDownDecision fresh_chord =
        decide_macos_tap_key_down(SDL_SCANCODE_SPACE, SDL_KMOD_LGUI, false);
      CHECK(fresh_chord == TapKeyDownDecision::InterceptAndForward);
      if (fresh_chord == TapKeyDownDecision::InterceptAndForward) {
        tracked.mark(SDL_SCANCODE_SPACE);
      }
      CHECK(decide_macos_tap_key_down(SDL_SCANCODE_SPACE, SDL_KMOD_LGUI, true) == TapKeyDownDecision::SwallowRepeat);
      CHECK(tracked.contains(SDL_SCANCODE_SPACE));
      CHECK(tracked.take(SDL_SCANCODE_SPACE));

      // Non-intercepted autorepeat and local escape hotkeys always pass through.
      CHECK(decide_macos_tap_key_down(SDL_SCANCODE_A, SDL_KMOD_NONE, true) == TapKeyDownDecision::PassThrough);
      CHECK(
        decide_macos_tap_key_down(
          SDL_SCANCODE_Q,
          static_cast<uint16_t>(SDL_KMOD_LCTRL | SDL_KMOD_LALT | SDL_KMOD_LSHIFT),
          false
        ) == TapKeyDownDecision::PassThrough
      );
    }

    // 11. IPC set_capture_keys(false) releases held keys strictly before apply_input_grab().
    {
      bool capture_system_keys = true;
      std::vector<std::string> call_order;
      std::unordered_map<int, KeyMapping> pressed_keys;
      pressed_keys[static_cast<int>(SDL_SCANCODE_SPACE)] = sdl_scancode_to_vk(SDL_SCANCODE_SPACE);

      apply_capture_keys_toggle(
        capture_system_keys,
        false,
        [&]() {
          call_order.push_back("release_pressed_keys");
          pressed_keys.clear();
        },
        [&]() {
          call_order.push_back("apply_input_grab");
          CHECK(!capture_system_keys);
          CHECK(pressed_keys.empty());
        }
      );
      CHECK(!capture_system_keys);
      CHECK(call_order.size() == 2);
      CHECK(call_order[0] == "release_pressed_keys");
      CHECK(call_order[1] == "apply_input_grab");

      // Transitions other than true -> false must not spuriously call release_pressed_keys().
      for (const bool next : {false, true, true}) {
        call_order.clear();
        apply_capture_keys_toggle(
          capture_system_keys,
          next,
          [&]() {
            call_order.push_back("release_pressed_keys");
          },
          [&]() {
            call_order.push_back("apply_input_grab");
          }
        );
        CHECK(capture_system_keys == next);
        CHECK(call_order.size() == 1 && call_order[0] == "apply_input_grab");
      }
    }

#if defined(__APPLE__)
    // 12. Native MacosKeyCapture start/set_active/stop lifecycle smoke test (safe with or without Accessibility).
    {
      MacosKeyCapture capture;
      CHECK(!capture.is_available());
      const bool started = capture.start([](const CapturedKeyEvent &) {
      });
      CHECK(capture.is_available() == started);
      capture.set_active(true);
      capture.clear_intercepted_keys();
      capture.set_active(false);
      capture.stop();
      CHECK(!capture.is_available());
    }
#endif
    if (g_failures == 0) {
      std::cout << "PASS: macos_key_capture_logic\n";
    }
  }

  /**
   * @brief Verify MicForwarder protocol framing, stream-modes parsing, hold window, ducking, and mic IPC.
   */
  void test_mic_forwarding_and_ducking() {
    // 1. Stream-modes XML capability parsing (stock Sunshine vs SideLantern host).
    const auto stock_caps = parse_stream_modes_mic_caps(R"(<root status_code="200" version="1"></root>)");
    CHECK(!stock_caps.supported);

    const auto sl_caps = parse_stream_modes_mic_caps(
      R"(<root status_code="200" mic_version="1" mic_enabled="1" mic_driver_ready="1" mic_auto_trigger="1"></root>)"
    );
    CHECK(sl_caps.supported);
    CHECK(sl_caps.version == 1);
    CHECK(sl_caps.enabled);
    CHECK(sl_caps.driver_ready);
    CHECK(sl_caps.auto_trigger);

    // 2. Binary audio frame header & WebSocket client framing / server parser.
    const auto frame = build_mic_audio_frame(kMicFlagVadSpeech, 0x0102, 0x01020304U, "opus");
    CHECK(frame.size() == 12);
    CHECK(static_cast<uint8_t>(frame[0]) == 0x11);
    CHECK(static_cast<uint8_t>(frame[2]) == 0x01 && static_cast<uint8_t>(frame[3]) == 0x02);
    CHECK(static_cast<uint8_t>(frame[4]) == 0x01 && static_cast<uint8_t>(frame[7]) == 0x04);

    const auto masked = encode_client_ws_frame(0x2, frame, 0x11223344U);
    CHECK(masked.size() == 2 + 4 + frame.size());
    CHECK((static_cast<uint8_t>(masked[1]) & 0x80U) != 0);

    CHECK(compute_client_ws_accept("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    // Fragmented unmasked server frame parser.
    ClientWsParser parser;
    std::vector<ClientWsParser::Message> msgs;
    std::string frag1;
    frag1.push_back(0x01);  // FIN=0, text
    frag1.push_back(0x05);
    frag1.append("hello");
    std::string frag2;
    frag2.push_back(static_cast<char>(0x80));  // FIN=1, continuation
    frag2.push_back(0x06);
    frag2.append("_world");
    CHECK(parser.feed(frag1, msgs));
    CHECK(msgs.empty());
    CHECK(parser.feed(frag2, msgs));
    CHECK(msgs.size() == 1);
    CHECK(msgs[0].opcode == 0x1 && msgs[0].payload == "hello_world");

    // 3. MicStateMachine Auto hold window, Manual toggle, Off, Mute, and ducking.
    MicStateMachine sm(MicMode::Auto);
    sm.set_host_caps(true, true, true, true);
    sm.set_ws_connected(true);
    const auto t0 = MicStateMachine::clock_t::now();
    CHECK(!sm.evaluate_capture(t0));

    sm.on_host_demand(true, 10000, t0);
    CHECK(sm.evaluate_capture(t0));
    auto snap = sm.snapshot(t0, 0.5f);
    CHECK(snap.ui_state == MicUiState::DemandedActive);
    CHECK(snap.ducking_active);
    CHECK(snap.first_auto_banner);

    // Demand stops -> remains capturing for 10s hold window, stops after hold expires.
    sm.on_host_demand(false, 10000, t0 + std::chrono::milliseconds(500));
    CHECK(sm.evaluate_capture(t0 + std::chrono::milliseconds(5000)));
    CHECK(!sm.evaluate_capture(t0 + std::chrono::milliseconds(10500)));

    // Mute suppresses capture while demand is active.
    sm.on_host_demand(true, 10000, t0 + std::chrono::milliseconds(11000));
    sm.toggle_mute_or_manual();
    CHECK(!sm.evaluate_capture(t0 + std::chrono::milliseconds(11000)));
    CHECK(sm.snapshot(t0 + std::chrono::milliseconds(11000)).ui_state == MicUiState::Muted);

    // Manual mode toggles independently of host demand.
    sm.set_mode(MicMode::Manual);
    CHECK(!sm.evaluate_capture(t0 + std::chrono::milliseconds(12000)));
    sm.toggle_mute_or_manual();
    CHECK(sm.evaluate_capture(t0 + std::chrono::milliseconds(12000)));
    CHECK(sm.snapshot(t0 + std::chrono::milliseconds(12000)).ui_state == MicUiState::ManualActive);

    // Off mode disables capture completely.
    sm.set_mode(MicMode::Off);
    CHECK(!sm.evaluate_capture(t0 + std::chrono::milliseconds(12000)));
    CHECK(sm.snapshot(t0 + std::chrono::milliseconds(12000)).ui_state == MicUiState::Disabled);

    // 4. AudioPlayer auto-ducking gain ramp (-15 dB ~ 0.1778).
    float gain = 1.0f;
    for (int i = 0; i < 48000; ++i) {
      gain = AudioPlayer::step_ducking_gain(gain, true, 48000);
    }
    CHECK(gain > 0.17f && gain < 0.185f);
    for (int i = 0; i < 48000; ++i) {
      gain = AudioPlayer::step_ducking_gain(gain, false, 48000);
    }
    CHECK(gain > 0.999f && gain <= 1.0f);

    // 5. Hotkey & IPC commands for mic forwarding + secret cleansing.
    CHECK(detect_local_hotkey(SDL_SCANCODE_M, SDL_KMOD_LCTRL | SDL_KMOD_LALT | SDL_KMOD_LSHIFT) == LocalHotkey::ToggleMic);

    std::string line = R"({
      "type":"start",
      "hostAddress":"127.0.0.1",
      "rtspSessionUrl":"rtsp://127.0.0.1:48010",
      "riKeyHex":"0123456789ABCDEF0123456789ABCDEF",
      "clientCertPem":"CERT",
      "clientKeyPem":"SECRET_KEY_MATERIAL",
      "serverCertPem":"SRV",
      "hostHeader":"127.0.0.1:47984",
      "micMode":"manual"
    })";
    IpcCommand cmd;
    std::string code;
    std::string msg;
    CHECK(parse_ipc_command(line, cmd, code, msg));
    CHECK(line.empty());
    CHECK(cmd.start.client_cert_pem == "CERT");
    CHECK(cmd.start.client_key_pem == "SECRET_KEY_MATERIAL");
    CHECK(cmd.start.server_cert_pem == "SRV");
    CHECK(cmd.start.host_header == "127.0.0.1:47984");
    CHECK(cmd.start.mic_mode == "manual");

    std::string set_mode_line = R"({"type":"set_mic_mode","mode":"off"})";
    CHECK(parse_ipc_command(set_mode_line, cmd, code, msg));
    CHECK(cmd.type == IpcCommandType::SetMicMode && cmd.mic_mode == "off");

    std::string toggle_line = R"({"type":"toggle_mic_mute"})";
    CHECK(parse_ipc_command(toggle_line, cmd, code, msg));
    CHECK(cmd.type == IpcCommandType::ToggleMicMute);

#ifndef _WIN32
    // 6. Live mTLS HTTPS -> /sidelantern/v1/stream-modes -> WSS /sidelantern/v1/mic loopback via MicForwarder.
    {
      auto gen_pem_pair = [](const char *cn, std::string &cert_pem, std::string &key_pem) -> bool {
        EVP_PKEY *pkey = EVP_RSA_gen(2048);
        if (!pkey) {
          return false;
        }
        X509 *x509 = X509_new();
        ASN1_INTEGER_set(X509_get_serialNumber(x509), 1);
        X509_gmtime_adj(X509_get_notBefore(x509), 0);
        X509_gmtime_adj(X509_get_notAfter(x509), 31536000L);
        X509_set_pubkey(x509, pkey);
        X509_NAME *name = X509_NAME_new();
        X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char *>(cn), -1, -1, 0);
        X509_set_subject_name(x509, name);
        X509_set_issuer_name(x509, name);
        X509_NAME_free(name);
        X509_sign(x509, pkey, EVP_sha256());

        BIO *cbio = BIO_new(BIO_s_mem());
        PEM_write_bio_X509(cbio, x509);
        char *cdata = nullptr;
        const long clen = BIO_get_mem_data(cbio, &cdata);
        cert_pem.assign(cdata, static_cast<size_t>(clen));
        BIO_free(cbio);

        BIO *kbio = BIO_new(BIO_s_mem());
        PEM_write_bio_PrivateKey(kbio, pkey, nullptr, nullptr, 0, nullptr, nullptr);
        char *kdata = nullptr;
        const long klen = BIO_get_mem_data(kbio, &kdata);
        key_pem.assign(kdata, static_cast<size_t>(klen));
        BIO_free(kbio);

        X509_free(x509);
        EVP_PKEY_free(pkey);
        return true;
      };

      std::string srv_cert, srv_key, cli_cert, cli_key;
      CHECK(gen_pem_pair("SideLantern Loopback Server", srv_cert, srv_key));
      CHECK(gen_pem_pair("SideLantern Loopback Client", cli_cert, cli_key));

      SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
      CHECK(ctx != nullptr);
      BIO *sc_bio = BIO_new_mem_buf(srv_cert.data(), static_cast<int>(srv_cert.size()));
      X509 *sx = PEM_read_bio_X509(sc_bio, nullptr, nullptr, nullptr);
      SSL_CTX_use_certificate(ctx, sx);
      X509_free(sx);
      BIO_free(sc_bio);
      BIO *sk_bio = BIO_new_mem_buf(srv_key.data(), static_cast<int>(srv_key.size()));
      EVP_PKEY *sp = PEM_read_bio_PrivateKey(sk_bio, nullptr, nullptr, nullptr);
      SSL_CTX_use_PrivateKey(ctx, sp);
      EVP_PKEY_free(sp);
      BIO_free(sk_bio);
      SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, [](int, X509_STORE_CTX *) {
        return 1;
      });

      const int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
      CHECK(listen_fd >= 0);
      int yes = 1;
      setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
      sockaddr_in addr {};
      addr.sin_family = AF_INET;
      addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      addr.sin_port = 0;
      CHECK(bind(listen_fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0);
      CHECK(listen(listen_fd, 4) == 0);
      socklen_t addr_len = sizeof(addr);
      CHECK(getsockname(listen_fd, reinterpret_cast<sockaddr *>(&addr), &addr_len) == 0);
      const int port = ntohs(addr.sin_port);

      // 6a. Empty server_cert_pem must fail closed without contacting any server.
      {
        MicForwarder fail_closed;
        MicForwarderConfig bad_cfg;
        bad_cfg.host_address = "127.0.0.1";
        bad_cfg.https_port = port;
        bad_cfg.client_cert_pem = cli_cert;
        bad_cfg.client_key_pem = cli_key;
        bad_cfg.server_cert_pem.clear();
        std::atomic<int> bad_status_calls {0};
        fail_closed.start(
          std::move(bad_cfg),
          [](bool) {
          },
          [&]() {
            bad_status_calls.fetch_add(1);
          }
        );
        SDL_Delay(60);
        CHECK(!fail_closed.status().ws_connected);
        CHECK(!fail_closed.status().supported);
        fail_closed.stop();
        // Only the final stop() notification should run; no probe or WS connection happened.
        CHECK(bad_status_calls.load() <= 1);
      }

      std::atomic<bool> got_client_mic_state {false};
      std::atomic<bool> saw_client_cert {false};
      std::thread srv_thread([&]() {
        auto make_server_ws_text = [](std::string_view payload) {
          std::string out;
          out.push_back(static_cast<char>(0x81));
          if (payload.size() < 126) {
            out.push_back(static_cast<char>(payload.size()));
          } else {
            out.push_back(static_cast<char>(126));
            out.push_back(static_cast<char>((payload.size() >> 8) & 0xFF));
            out.push_back(static_cast<char>(payload.size() & 0xFF));
          }
          out.append(payload);
          return out;
        };

        // Connection 1: /sidelantern/v1/stream-modes, Connection 2: WSS /sidelantern/v1/mic.
        for (int conn_idx = 0; conn_idx < 2; ++conn_idx) {
          const int cfd = accept(listen_fd, nullptr, nullptr);
          if (cfd < 0) {
            break;
          }
          SSL *ssl = SSL_new(ctx);
          SSL_set_fd(ssl, cfd);
          if (SSL_accept(ssl) != 1) {
            SSL_free(ssl);
            close(cfd);
            break;
          }
          X509 *peer = SSL_get1_peer_certificate(ssl);
          if (peer) {
            saw_client_cert.store(true);
            X509_free(peer);
          }

          std::string req;
          char rbuf[2048];
          while (req.find("\r\n\r\n") == std::string::npos) {
            const int n = SSL_read(ssl, rbuf, sizeof(rbuf));
            if (n <= 0) {
              break;
            }
            req.append(rbuf, static_cast<size_t>(n));
          }

          if (req.find("GET /sidelantern/v1/stream-modes") != std::string::npos) {
            const std::string body =
              R"(<?xml version="1.0"?><root status_code="200" mic_version="1" mic_enabled="1" mic_driver_ready="1" mic_auto_trigger="1"/>)";
            const std::string resp =
              "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
            SSL_write(ssl, resp.data(), static_cast<int>(resp.size()));
            SSL_shutdown(ssl);
            SSL_free(ssl);
            close(cfd);
            continue;
          }

          const auto key_pos = req.find("Sec-WebSocket-Key: ");
          std::string ws_key;
          if (key_pos != std::string::npos) {
            const auto line_end = req.find("\r\n", key_pos);
            ws_key = req.substr(key_pos + 19, line_end - (key_pos + 19));
          }
          const std::string accept_key = compute_client_ws_accept(ws_key);
          const std::string hs =
            "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
            accept_key + "\r\n\r\n";
          SSL_write(ssl, hs.data(), static_cast<int>(hs.size()));

          const auto hello_f = make_server_ws_text(R"({"type":"hello","version":1,"driver_ready":true,"auto_trigger":true})");
          const auto demand_f = make_server_ws_text(R"({"type":"mic_demand","active":true,"hold_hint_ms":10000})");
          SSL_write(ssl, hello_f.data(), static_cast<int>(hello_f.size()));
          SSL_write(ssl, demand_f.data(), static_cast<int>(demand_f.size()));

          // Wait briefly for client's mic_state frame, then hold WSS open until client stops.
          char ws_buf[2048];
          while (true) {
            const int n = SSL_read(ssl, ws_buf, sizeof(ws_buf));
            if (n <= 0) {
              break;
            }
            if (n > 6) {
              const uint8_t b1 = static_cast<uint8_t>(ws_buf[1]);
              const size_t plen = b1 & 0x7FU;
              if ((b1 & 0x80U) != 0 && static_cast<size_t>(n) >= 6 + plen) {
                std::string decoded(plen, '\0');
                for (size_t i = 0; i < plen; ++i) {
                  decoded[i] = static_cast<char>(static_cast<uint8_t>(ws_buf[6 + i]) ^ static_cast<uint8_t>(ws_buf[2 + (i & 3U)]));
                }
                if (decoded.find("mic_state") != std::string::npos) {
                  got_client_mic_state.store(true);
                }
              }
            }
          }
          SSL_shutdown(ssl);
          SSL_free(ssl);
          close(cfd);
        }
      });

      MicForwarder forwarder;
      MicForwarderConfig cfg;
      cfg.host_address = "127.0.0.1";
      cfg.https_port = port;
      cfg.client_cert_pem = cli_cert;
      cfg.client_key_pem = cli_key;
      cfg.server_cert_pem = srv_cert;
      cfg.initial_mode = MicMode::Auto;

      std::atomic<int> status_updates {0};
      forwarder.start(
        std::move(cfg),
        [](bool) {
        },
        [&]() {
          status_updates.fetch_add(1);
        }
      );

      for (int i = 0; i < 60 && !got_client_mic_state.load(); ++i) {
        SDL_Delay(25);
      }
      const auto live_snap = forwarder.status();
      CHECK(saw_client_cert.load());
      CHECK(got_client_mic_state.load());
      CHECK(live_snap.supported);
      CHECK(live_snap.driver_ready);
      CHECK(live_snap.auto_trigger);
      // Audio subsystem is uninitialized in unit tests so SDL recording fails cleanly with UiState::Error & no ducking.
      CHECK(live_snap.ui_state == MicUiState::Error);
      CHECK(!live_snap.capturing);
      CHECK(!live_snap.ducking_active);
      CHECK(status_updates.load() > 0);

      forwarder.stop();
      srv_thread.join();
      close(listen_fd);
      SSL_CTX_free(ctx);
    }

    // 7. Security & state hardening: ClientWsParser fragmentation caps, capture-error HUD, and case-sensitive Sec-WebSocket-Accept.
    {
      const auto err_now = MicStateMachine::clock_t::now();
      MicStateMachine err_sm(MicMode::Auto);
      err_sm.set_host_caps(true, true, true, true);
      err_sm.set_ws_connected(true);
      err_sm.on_host_demand(true, 10000, err_now);
      err_sm.set_capture_error(true);
      const auto err_snap = err_sm.snapshot(err_now, 0.8f);
      CHECK(err_snap.ui_state == MicUiState::Error);
      CHECK(!err_snap.capturing);
      CHECK(!err_snap.ducking_active);
      CHECK(err_snap.input_level == 0.0f);
      err_sm.set_capture_error(false);
      CHECK(err_sm.snapshot(err_now, 0.5f).ui_state == MicUiState::DemandedActive);
      CHECK(err_sm.snapshot(err_now, 0.5f).ducking_active);

      ClientWsParser parser;
      std::vector<ClientWsParser::Message> msgs;
      // Reserved opcode 0x3 rejected.
      CHECK(!parser.feed(std::string("\x83\x00", 2), msgs));
      parser.reset();
      // Fragmented control frame (!fin ping) rejected.
      CHECK(!parser.feed(std::string("\x09\x00", 2), msgs));
      parser.reset();
      // Oversized control frame (126-byte ping) rejected.
      std::string big_ping("\x89\x7E\x00\x7E", 4);
      big_ping.append(126, 'p');
      CHECK(!parser.feed(big_ping, msgs));
      parser.reset();
      // Fragmented continuation total > 65536 rejected.
      std::string frag1("\x01\x7E", 2);
      frag1.push_back(static_cast<char>((40000 >> 8) & 0xFF));
      frag1.push_back(static_cast<char>(40000 & 0xFF));
      frag1.append(40000, 'a');
      std::string frag2("\x80\x7E", 2);
      frag2.push_back(static_cast<char>((25537 >> 8) & 0xFF));
      frag2.push_back(static_cast<char>(25537 & 0xFF));
      frag2.append(25537, 'b');
      CHECK(parser.feed(frag1, msgs));
      CHECK(msgs.empty());
      CHECK(!parser.feed(frag2, msgs));
    }

    // 8. Transient initial probe retry + case-sensitive Sec-WebSocket-Accept + disabled re-probe without deadlock.
    {
      auto gen_pem_pair = [](const char *cn, std::string &cert_pem, std::string &key_pem) -> bool {
        EVP_PKEY *pkey = EVP_RSA_gen(2048);
        if (!pkey) {
          return false;
        }
        X509 *x509 = X509_new();
        ASN1_INTEGER_set(X509_get_serialNumber(x509), 2);
        X509_gmtime_adj(X509_get_notBefore(x509), 0);
        X509_gmtime_adj(X509_get_notAfter(x509), 31536000L);
        X509_set_pubkey(x509, pkey);
        X509_NAME *name = X509_NAME_new();
        X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char *>(cn), -1, -1, 0);
        X509_set_subject_name(x509, name);
        X509_set_issuer_name(x509, name);
        X509_NAME_free(name);
        X509_sign(x509, pkey, EVP_sha256());

        BIO *cbio = BIO_new(BIO_s_mem());
        PEM_write_bio_X509(cbio, x509);
        char *cdata = nullptr;
        const long clen = BIO_get_mem_data(cbio, &cdata);
        cert_pem.assign(cdata, static_cast<size_t>(clen));
        BIO_free(cbio);

        BIO *kbio = BIO_new(BIO_s_mem());
        PEM_write_bio_PrivateKey(kbio, pkey, nullptr, nullptr, 0, nullptr, nullptr);
        char *kdata = nullptr;
        const long klen = BIO_get_mem_data(kbio, &kdata);
        key_pem.assign(kdata, static_cast<size_t>(klen));
        BIO_free(kbio);

        X509_free(x509);
        EVP_PKEY_free(pkey);
        return true;
      };

      std::string srv_cert, srv_key, cli_cert, cli_key;
      CHECK(gen_pem_pair("SideLantern Retry Server", srv_cert, srv_key));
      CHECK(gen_pem_pair("SideLantern Retry Client", cli_cert, cli_key));

      SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
      CHECK(ctx != nullptr);
      BIO *sc_bio = BIO_new_mem_buf(srv_cert.data(), static_cast<int>(srv_cert.size()));
      X509 *sx = PEM_read_bio_X509(sc_bio, nullptr, nullptr, nullptr);
      SSL_CTX_use_certificate(ctx, sx);
      X509_free(sx);
      BIO_free(sc_bio);
      BIO *sk_bio = BIO_new_mem_buf(srv_key.data(), static_cast<int>(srv_key.size()));
      EVP_PKEY *sp = PEM_read_bio_PrivateKey(sk_bio, nullptr, nullptr, nullptr);
      SSL_CTX_use_PrivateKey(ctx, sp);
      EVP_PKEY_free(sp);
      BIO_free(sk_bio);
      SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, [](int, X509_STORE_CTX *) {
        return 1;
      });

      const int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
      CHECK(listen_fd >= 0);
      int yes = 1;
      setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
      sockaddr_in addr {};
      addr.sin_family = AF_INET;
      addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      addr.sin_port = 0;
      CHECK(bind(listen_fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0);
      CHECK(listen(listen_fd, 4) == 0);
      socklen_t addr_len = sizeof(addr);
      CHECK(getsockname(listen_fd, reinterpret_cast<sockaddr *>(&addr), &addr_len) == 0);
      const int port = ntohs(addr.sin_port);

      std::atomic<bool> saw_bad_case_reject {false};
      std::atomic<bool> connected_after_retry {false};
      std::thread srv_thread([&]() {
        // Conn 0: drop immediately (simulates transient initial probe failure).
        // Conn 1: /stream-modes succeeds.
        // Conn 2: WS upgrade with lowercased Sec-WebSocket-Accept (must be rejected!).
        // Conn 3: WS upgrade with exact Sec-WebSocket-Accept (succeeds).
        for (int idx = 0; idx < 4; ++idx) {
          const int cfd = accept(listen_fd, nullptr, nullptr);
          if (cfd < 0) {
            break;
          }
          if (idx == 0) {
            close(cfd);
            continue;
          }
          SSL *ssl = SSL_new(ctx);
          SSL_set_fd(ssl, cfd);
          if (SSL_accept(ssl) != 1) {
            SSL_free(ssl);
            close(cfd);
            continue;
          }
          std::string req;
          char rbuf[2048];
          while (req.find("\r\n\r\n") == std::string::npos) {
            const int n = SSL_read(ssl, rbuf, sizeof(rbuf));
            if (n <= 0) {
              break;
            }
            req.append(rbuf, static_cast<size_t>(n));
          }
          if (req.find("GET /sidelantern/v1/stream-modes") != std::string::npos) {
            const std::string body =
              R"(<?xml version="1.0"?><root status_code="200" mic_version="1" mic_enabled="1" mic_driver_ready="1" mic_auto_trigger="1"/>)";
            const std::string resp =
              "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
            SSL_write(ssl, resp.data(), static_cast<int>(resp.size()));
            SSL_shutdown(ssl);
            SSL_free(ssl);
            close(cfd);
            continue;
          }
          const auto key_pos = req.find("Sec-WebSocket-Key: ");
          std::string ws_key;
          if (key_pos != std::string::npos) {
            const auto line_end = req.find("\r\n", key_pos);
            ws_key = req.substr(key_pos + 19, line_end - (key_pos + 19));
          }
          std::string accept_key = compute_client_ws_accept(ws_key);
          if (idx == 2) {
            for (char &ch : accept_key) {
              ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            saw_bad_case_reject.store(true);
          } else {
            connected_after_retry.store(true);
          }
          const std::string hs =
            "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
            accept_key + "\r\n\r\n";
          SSL_write(ssl, hs.data(), static_cast<int>(hs.size()));
          if (idx == 3) {
            const std::string hello = "\x81\x10{\"type\":\"hello\"}";
            SSL_write(ssl, hello.data(), static_cast<int>(hello.size()));
            char tmp[256];
            SSL_read(ssl, tmp, sizeof(tmp));
          }
          SSL_shutdown(ssl);
          SSL_free(ssl);
          close(cfd);
        }
      });

      MicForwarder forwarder;
      MicForwarderConfig cfg;
      cfg.host_address = "127.0.0.1";
      cfg.https_port = port;
      cfg.client_cert_pem = cli_cert;
      cfg.client_key_pem = cli_key;
      cfg.server_cert_pem = srv_cert;
      forwarder.start(std::move(cfg), {}, {});

      for (int i = 0; i < 120 && !connected_after_retry.load(); ++i) {
        SDL_Delay(25);
      }
      CHECK(saw_bad_case_reject.load());
      CHECK(connected_after_retry.load());
      forwarder.stop();
      srv_thread.join();
      close(listen_fd);
      SSL_CTX_free(ctx);
    }
#endif
  }

  /**
   * @brief Verify colorspace selection, zero-copy `DecodedFrame` ownership, Metal plane binding, and SW fallback.
   */
  void test_metal_zero_copy_and_colorspace() {
    // 1. Cross-platform colorspace selection & format/matrix labels.
    {
      CHECK(std::strcmp(frame_pixel_format_label(FramePixelFormat::NV12), "nv12") == 0);
      CHECK(std::strcmp(frame_pixel_format_label(FramePixelFormat::P010), "p010") == 0);
      CHECK(std::strcmp(frame_pixel_format_label(FramePixelFormat::YUV420P), "yuv420p") == 0);
      CHECK(std::strcmp(frame_pixel_format_label(FramePixelFormat::None), "none") == 0);
      CHECK(std::strcmp(frame_color_matrix_label(FrameColorMatrix::BT601), "bt601") == 0);
      CHECK(std::strcmp(frame_color_matrix_label(FrameColorMatrix::BT709), "bt709") == 0);
      CHECK(std::strcmp(frame_color_matrix_label(FrameColorMatrix::BT2020), "bt2020") == 0);
      CHECK(std::strcmp(frame_color_matrix_label(FrameColorMatrix::Unspecified), "unspecified") == 0);

      DecodedFrame frame;
      frame.format = FramePixelFormat::NV12;
      frame.color_matrix = FrameColorMatrix::Unspecified;
      frame.full_range = false;
      CHECK(select_video_colorspace(frame, false) == SDL_COLORSPACE_BT709_LIMITED);
      frame.full_range = true;
      CHECK(select_video_colorspace(frame, false) == SDL_COLORSPACE_BT709_FULL);

      frame.color_matrix = FrameColorMatrix::BT601;
      frame.full_range = false;
      CHECK(select_video_colorspace(frame, false) == SDL_COLORSPACE_BT601_LIMITED);
      frame.full_range = true;
      CHECK(select_video_colorspace(frame, true) == SDL_COLORSPACE_BT601_FULL);

      frame.color_matrix = FrameColorMatrix::BT709;
      frame.full_range = false;
      CHECK(select_video_colorspace(frame, false) == SDL_COLORSPACE_BT709_LIMITED);

      frame.format = FramePixelFormat::P010;
      frame.color_matrix = FrameColorMatrix::Unspecified;
      frame.full_range = false;
      CHECK(select_video_colorspace(frame, true) == SDL_COLORSPACE_BT2020_LIMITED);
      frame.full_range = true;
      CHECK(select_video_colorspace(frame, true) == SDL_COLORSPACE_BT2020_FULL);

      frame.full_range = false;
      frame.is_pq_hdr = true;
      CHECK(select_video_colorspace(frame, false) == SDL_COLORSPACE_BT2020_LIMITED);

      frame.is_pq_hdr = false;
      frame.color_matrix = FrameColorMatrix::BT2020;
      const SDL_Colorspace bt2020_sdr_lim = select_video_colorspace(frame, false);
      CHECK(SDL_COLORSPACEPRIMARIES(bt2020_sdr_lim) == SDL_COLOR_PRIMARIES_BT2020);
      CHECK(SDL_COLORSPACEMATRIX(bt2020_sdr_lim) == SDL_MATRIX_COEFFICIENTS_BT2020_NCL);
      CHECK(SDL_COLORSPACETRANSFER(bt2020_sdr_lim) == SDL_TRANSFER_CHARACTERISTICS_BT2020_10BIT);
      CHECK(SDL_ISCOLORSPACE_LIMITED_RANGE(bt2020_sdr_lim));
      CHECK(bt2020_sdr_lim != SDL_COLORSPACE_BT2020_LIMITED);

      frame.full_range = true;
      const SDL_Colorspace bt2020_sdr_full = select_video_colorspace(frame, false);
      CHECK(SDL_COLORSPACEPRIMARIES(bt2020_sdr_full) == SDL_COLOR_PRIMARIES_BT2020);
      CHECK(SDL_COLORSPACETRANSFER(bt2020_sdr_full) == SDL_TRANSFER_CHARACTERISTICS_BT2020_10BIT);
      CHECK(SDL_ISCOLORSPACE_FULL_RANGE(bt2020_sdr_full));
      CHECK(bt2020_sdr_full != SDL_COLORSPACE_BT2020_FULL);

      // PQ/HDR10 BT.2020 must still use ST.2084 PQ transfer (trc=16).
      frame.full_range = false;
      CHECK(SDL_COLORSPACETRANSFER(select_video_colorspace(frame, true)) == SDL_TRANSFER_CHARACTERISTICS_PQ);
      frame.is_pq_hdr = true;
      CHECK(SDL_COLORSPACETRANSFER(select_video_colorspace(frame, false)) == SDL_TRANSFER_CHARACTERISTICS_PQ);
    }

    // 2. Fallback toggle defaults and software DecodedFrame semantics.
    {
      VideoDecoder decoder;
#if defined(__APPLE__)
      CHECK(decoder.zero_copy_enabled());
      decoder.set_zero_copy_enabled(false);
      CHECK(!decoder.zero_copy_enabled());
      decoder.set_zero_copy_enabled(true);
      CHECK(decoder.zero_copy_enabled());
#elif defined(_WIN32) || (defined(__linux__) && defined(SIDELANTERN_HAVE_LINUX_VAAPI) && defined(SIDELANTERN_HAVE_LINUX_EGL_DMABUF))
      CHECK(!decoder.zero_copy_enabled());
      decoder.set_zero_copy_enabled(true);
      CHECK(decoder.zero_copy_enabled());
      decoder.set_zero_copy_enabled(false);
      CHECK(!decoder.zero_copy_enabled());
#else
      CHECK(!decoder.zero_copy_enabled());
      decoder.set_zero_copy_enabled(true);
      CHECK(!decoder.zero_copy_enabled());
#endif
      CHECK(decoder.p010_output_supported());
      CHECK(should_downconvert_p010_to_nv12(AV_PIX_FMT_P010LE, false));
      CHECK(should_downconvert_p010_to_nv12(AV_PIX_FMT_YUV420P10LE, false));
      CHECK(!should_downconvert_p010_to_nv12(AV_PIX_FMT_P010LE, true));
      CHECK(!should_downconvert_p010_to_nv12(AV_PIX_FMT_NV12, false));
      CHECK(!should_downconvert_p010_to_nv12(AV_PIX_FMT_YUV420P, false));
      decoder.set_p010_output_supported(false);
      CHECK(!decoder.p010_output_supported());
      decoder.set_p010_output_supported(true);
      CHECK(decoder.p010_output_supported());
      DecodedFrame sw;
      sw.format = FramePixelFormat::NV12;
      sw.width = 64;
      sw.height = 64;
      sw.y_plane.assign(64 * 64, 16);
      sw.u_or_uv_plane.assign(64 * 32, 128);
      CHECK(!sw.has_pixel_buffer());
      DecodedFrame moved(std::move(sw));
      CHECK(!moved.has_pixel_buffer());
      CHECK(moved.width == 64 && moved.y_plane.size() == 64 * 64);
    }

#if defined(__APPLE__)
    auto make_cv_pb = [](OSType fmt, int w, int h, bool iosurface_backed) -> CVPixelBufferRef {
      CFMutableDictionaryRef attrs = CFDictionaryCreateMutable(
        kCFAllocatorDefault,
        1,
        &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks
      );
      if (iosurface_backed) {
        CFMutableDictionaryRef io_props = CFDictionaryCreateMutable(
          kCFAllocatorDefault,
          0,
          &kCFTypeDictionaryKeyCallBacks,
          &kCFTypeDictionaryValueCallBacks
        );
        CFDictionarySetValue(attrs, kCVPixelBufferIOSurfacePropertiesKey, io_props);
        CFRelease(io_props);
      }
      CVPixelBufferRef pb = nullptr;
      const CVReturn cr = CVPixelBufferCreate(kCFAllocatorDefault, w, h, fmt, attrs, &pb);
      CFRelease(attrs);
      return cr == kCVReturnSuccess ? pb : nullptr;
    };

    // 3. DecodedFrame CVPixelBufferRef retain/overwrite/move/release lifecycle.
    {
      CVPixelBufferRef pb1 = make_cv_pb(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, 128, 72, true);
      CVPixelBufferRef pb2 = make_cv_pb(kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange, 128, 72, true);
      CHECK(pb1 != nullptr && pb2 != nullptr);
      CHECK(CFGetRetainCount(pb1) == 1);
      CHECK(CFGetRetainCount(pb2) == 1);

      {
        DecodedFrame f1;
        f1.set_pixel_buffer(pb1);
        CHECK(f1.has_pixel_buffer());
        CHECK(f1.pixel_buffer() == pb1);
        CHECK(CFGetRetainCount(pb1) == 2);

        // Self-replacement must retain before releasing (never drops to 0).
        f1.set_pixel_buffer(pb1);
        CHECK(CFGetRetainCount(pb1) == 2);

        // Overwrite releases pb1 and retains pb2 immediately.
        f1.set_pixel_buffer(pb2);
        CHECK(f1.pixel_buffer() == pb2);
        CHECK(CFGetRetainCount(pb1) == 1);
        CHECK(CFGetRetainCount(pb2) == 2);

        // Move constructor transfers ownership without extra retain.
        DecodedFrame f2(std::move(f1));
        CHECK(!f1.has_pixel_buffer());
        CHECK(f2.pixel_buffer() == pb2);
        CHECK(CFGetRetainCount(pb2) == 2);

        // Move assignment releases previous buffer on destination.
        DecodedFrame f3;
        f3.set_pixel_buffer(pb1);
        CHECK(CFGetRetainCount(pb1) == 2);
        f3 = std::move(f2);
        CHECK(!f2.has_pixel_buffer());
        CHECK(f3.pixel_buffer() == pb2);
        CHECK(CFGetRetainCount(pb1) == 1);
        CHECK(CFGetRetainCount(pb2) == 2);
      }

      // Destructor released pb2 cleanly.
      CHECK(CFGetRetainCount(pb1) == 1);
      CHECK(CFGetRetainCount(pb2) == 1);
      CFRelease(pb1);
      CFRelease(pb2);
    }

    // 3b. MacosInFlightPixelBufferRing retention depth, eviction timing, SW aging, and teardown cleanup.
    {
      CVPixelBufferRef pbs[4] {};
      for (auto &pb : pbs) {
        pb = make_cv_pb(kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange, 64, 64, true);
        CHECK(pb != nullptr);
        CHECK(CFGetRetainCount(pb) == 1);
      }

      // Depth 2 (--vsync off): keep previous 2 frames alive across presents; evict only on trim() after present.
      {
        MacosInFlightPixelBufferRing ring(2);
        CHECK(ring.max_depth() == 2);
        CHECK(ring.size() == 0 && ring.retained_count() == 0);

        ring.push_previous(nullptr);  // empty ring ignores null sentinel
        CHECK(ring.size() == 0);

        ring.push_previous(pbs[0]);
        CHECK(CFGetRetainCount(pbs[0]) == 2);
        ring.trim();
        CHECK(ring.size() == 1 && ring.retained_count() == 1);

        ring.push_previous(pbs[1]);
        CHECK(CFGetRetainCount(pbs[0]) == 2 && CFGetRetainCount(pbs[1]) == 2);
        ring.trim();
        CHECK(ring.size() == 2 && ring.retained_count() == 2);

        // Before trim() (while frame 3's SDL_RenderPresent is acquiring drawable 3), pbs[0] stays retained.
        ring.push_previous(pbs[2]);
        CHECK(ring.size() == 3 && ring.retained_count() == 3);
        CHECK(CFGetRetainCount(pbs[0]) == 2);
        CHECK(CFGetRetainCount(pbs[1]) == 2);
        CHECK(CFGetRetainCount(pbs[2]) == 2);

        // After trim(), only the oldest (pbs[0]) is released.
        ring.trim();
        CHECK(ring.size() == 2 && ring.retained_count() == 2);
        CHECK(CFGetRetainCount(pbs[0]) == 1);
        CHECK(CFGetRetainCount(pbs[1]) == 2);
        CHECK(CFGetRetainCount(pbs[2]) == 2);

        // Software frames push aging sentinels so retained HW surfaces drain cleanly.
        ring.push_previous(nullptr);
        ring.trim();
        CHECK(ring.size() == 2 && ring.retained_count() == 1);
        CHECK(CFGetRetainCount(pbs[1]) == 1);
        CHECK(CFGetRetainCount(pbs[2]) == 2);

        ring.push_previous(nullptr);
        ring.trim();
        CHECK(ring.size() == 2 && ring.retained_count() == 0);
        CHECK(CFGetRetainCount(pbs[2]) == 1);
      }

      // Depth 3 (--vsync on) + clamp on 0 + clear() teardown releases every handle.
      {
        MacosInFlightPixelBufferRing ring(3);
        ring.push_previous(pbs[0]);
        ring.push_previous(pbs[1]);
        ring.push_previous(pbs[2]);
        ring.trim();
        CHECK(ring.retained_count() == 3);
        ring.push_previous(pbs[3]);
        ring.trim();
        CHECK(CFGetRetainCount(pbs[0]) == 1);
        CHECK(CFGetRetainCount(pbs[1]) == 2);
        CHECK(CFGetRetainCount(pbs[2]) == 2);
        CHECK(CFGetRetainCount(pbs[3]) == 2);

        ring.set_max_depth(0);  // clamps to 1
        CHECK(ring.max_depth() == 1);
        CHECK(ring.retained_count() == 1);
        CHECK(CFGetRetainCount(pbs[1]) == 1 && CFGetRetainCount(pbs[2]) == 1 && CFGetRetainCount(pbs[3]) == 2);

        ring.clear();
        CHECK(ring.size() == 0 && ring.retained_count() == 0);
        CHECK(CFGetRetainCount(pbs[3]) == 1);
      }

      for (CVPixelBufferRef pb : pbs) {
        CHECK(CFGetRetainCount(pb) == 1);
        CFRelease(pb);
      }
    }

    // 4. macOS Metal zero-copy inspection + CVMetalTextureCache binding (NV12 SDR & P010 HDR10).
    {
      constexpr uint32_t kMtlR8Unorm = 10U;
      constexpr uint32_t kMtlR16Unorm = 20U;
      constexpr uint32_t kMtlRG8Unorm = 30U;
      constexpr uint32_t kMtlRG16Unorm = 60U;

      // 8-bit NV12 SDR (limited & full range).
      CVPixelBufferRef nv12_lim = make_cv_pb(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, 128, 72, true);
      CHECK(nv12_lim != nullptr);
      CVBufferSetAttachment(nv12_lim, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
      const MacosPixelBufferInfo nv12_info = inspect_macos_pixel_buffer(nv12_lim);
      CHECK(nv12_info.supported && nv12_info.is_iosurface_backed);
      CHECK(!nv12_info.is_10bit && !nv12_info.full_range && !nv12_info.is_pq_hdr);
      CHECK(nv12_info.format == FramePixelFormat::NV12);
      CHECK(nv12_info.color_matrix == FrameColorMatrix::BT709);
      CHECK(nv12_info.width == 128 && nv12_info.height == 72);

      const MacosMetalPlaneProbe nv12_probe = probe_cv_pixel_buffer_metal_planes(nv12_lim);
      CHECK(nv12_probe.ok);
      CHECK(nv12_probe.y_pixel_format == kMtlR8Unorm);
      CHECK(nv12_probe.uv_pixel_format == kMtlRG8Unorm);
      CHECK(nv12_probe.y_width == 128 && nv12_probe.y_height == 72);
      CHECK(nv12_probe.uv_width == 64 && nv12_probe.uv_height == 36);

      CVPixelBufferRef nv12_full = make_cv_pb(kCVPixelFormatType_420YpCbCr8BiPlanarFullRange, 64, 64, true);
      CHECK(nv12_full != nullptr);
      CVBufferSetAttachment(nv12_full, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_601_4, kCVAttachmentMode_ShouldPropagate);
      const MacosPixelBufferInfo nv12_full_info = inspect_macos_pixel_buffer(nv12_full);
      CHECK(nv12_full_info.supported && nv12_full_info.full_range);
      CHECK(nv12_full_info.color_matrix == FrameColorMatrix::BT601);

      // 10-bit P010 HDR10 (video & full range).
      CVPixelBufferRef p010_lim = make_cv_pb(kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange, 128, 72, true);
      CHECK(p010_lim != nullptr);
      CVBufferSetAttachment(p010_lim, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_2020, kCVAttachmentMode_ShouldPropagate);
      CVBufferSetAttachment(p010_lim, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ, kCVAttachmentMode_ShouldPropagate);
      const MacosPixelBufferInfo p010_info = inspect_macos_pixel_buffer(p010_lim);
      CHECK(p010_info.supported && p010_info.is_iosurface_backed);
      CHECK(p010_info.is_10bit && !p010_info.full_range && p010_info.is_pq_hdr);
      CHECK(p010_info.format == FramePixelFormat::P010);
      CHECK(p010_info.color_matrix == FrameColorMatrix::BT2020);

      const MacosMetalPlaneProbe p010_probe = probe_cv_pixel_buffer_metal_planes(p010_lim);
      CHECK(p010_probe.ok);
      CHECK(p010_probe.y_pixel_format == kMtlR16Unorm);
      CHECK(p010_probe.uv_pixel_format == kMtlRG16Unorm);
      CHECK(p010_probe.y_width == 128 && p010_probe.y_height == 72);
      CHECK(p010_probe.uv_width == 64 && p010_probe.uv_height == 36);

      CVPixelBufferRef p010_full = make_cv_pb(kCVPixelFormatType_420YpCbCr10BiPlanarFullRange, 64, 64, true);
      CHECK(p010_full != nullptr);
      const MacosPixelBufferInfo p010_full_info = inspect_macos_pixel_buffer(p010_full);
      CHECK(p010_full_info.supported && p010_full_info.is_10bit && p010_full_info.full_range);

      // Non-IOSurface buffer must be rejected so decoder falls back safely to CPU transfer.
      CVPixelBufferRef non_io = make_cv_pb(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, 64, 64, false);
      CHECK(non_io != nullptr);
      const MacosPixelBufferInfo non_io_info = inspect_macos_pixel_buffer(non_io);
      CHECK(!non_io_info.is_iosurface_backed && !non_io_info.supported);
      CHECK(!probe_cv_pixel_buffer_metal_planes(non_io).ok);

      // Null safety.
      CHECK(!inspect_macos_pixel_buffer(nullptr).supported);
      CHECK(retain_macos_pixel_buffer(nullptr) == nullptr);
      release_macos_pixel_buffer(nullptr);

      // 5. SDL3 Metal renderer layer configuration & zero-copy texture binding smoke test.
      if (SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        SDL_Window *win = SDL_CreateWindow("zerocopy-smoke", 128, 72, SDL_WINDOW_HIDDEN);
        if (win != nullptr) {
          SDL_PropertiesID rprops = SDL_CreateProperties();
          SDL_SetPointerProperty(rprops, SDL_PROP_RENDERER_CREATE_WINDOW_POINTER, win);
          SDL_SetNumberProperty(rprops, SDL_PROP_RENDERER_CREATE_PRESENT_VSYNC_NUMBER, 0);
          SDL_SetNumberProperty(rprops, SDL_PROP_RENDERER_CREATE_OUTPUT_COLORSPACE_NUMBER, static_cast<Sint64>(SDL_COLORSPACE_SRGB_LINEAR));
          SDL_Renderer *ren = SDL_CreateRendererWithProperties(rprops);
          SDL_DestroyProperties(rprops);
          if (ren != nullptr && SDL_GetRendererName(ren) != nullptr && std::strcmp(SDL_GetRendererName(ren), "metal") == 0) {
            uint32_t max_drawables = 0;
            bool edr = false;
            CHECK(configure_metal_layer_low_latency(ren, false, max_drawables, edr));
            CHECK(max_drawables == 2);
            CHECK(edr);

            CHECK(configure_metal_layer_low_latency(ren, true, max_drawables, edr));
            CHECK(max_drawables == 3);

            CHECK(configure_metal_layer_low_latency(ren, false, max_drawables, edr));
            CHECK(max_drawables == 2);

            IOSurfaceRef nv12_ios = CVPixelBufferGetIOSurface(nv12_lim);
            const CFIndex nv12_ios_before = CFGetRetainCount(nv12_ios);
            SDL_Texture *nv12_tex_idle = create_metal_zero_copy_texture(ren, nv12_lim, 128, 72, SDL_PIXELFORMAT_NV12, SDL_COLORSPACE_BT709_LIMITED);
            CHECK(nv12_tex_idle != nullptr);
            SDL_DestroyTexture(nv12_tex_idle);
            CHECK(CFGetRetainCount(nv12_ios) == nv12_ios_before);

            SDL_Texture *nv12_tex = create_metal_zero_copy_texture(ren, nv12_lim, 128, 72, SDL_PIXELFORMAT_NV12, SDL_COLORSPACE_BT709_LIMITED);
            CHECK(nv12_tex != nullptr);
            CHECK(SDL_RenderClear(ren) && SDL_RenderTexture(ren, nv12_tex, nullptr, nullptr));
            CHECK(SDL_RenderPresent(ren));
            SDL_DestroyTexture(nv12_tex);

            IOSurfaceRef p010_ios = CVPixelBufferGetIOSurface(p010_lim);
            const CFIndex p010_ios_before = CFGetRetainCount(p010_ios);
            SDL_Texture *p010_tex_idle = create_metal_zero_copy_texture(ren, p010_lim, 128, 72, SDL_PIXELFORMAT_P010, SDL_COLORSPACE_BT2020_LIMITED);
            CHECK(p010_tex_idle != nullptr);
            SDL_DestroyTexture(p010_tex_idle);
            CHECK(CFGetRetainCount(p010_ios) == p010_ios_before);

            SDL_Texture *p010_tex = create_metal_zero_copy_texture(ren, p010_lim, 128, 72, SDL_PIXELFORMAT_P010, SDL_COLORSPACE_BT2020_LIMITED);
            CHECK(p010_tex != nullptr);
            CHECK(SDL_RenderClear(ren) && SDL_RenderTexture(ren, p010_tex, nullptr, nullptr));
            CHECK(SDL_RenderPresent(ren));
            SDL_DestroyTexture(p010_tex);

            // Non-IOSurface buffer must fail cleanly.
            CHECK(create_metal_zero_copy_texture(ren, non_io, 64, 64, SDL_PIXELFORMAT_NV12, SDL_COLORSPACE_BT709_LIMITED) == nullptr);

            // Flushing and tearing down the renderer must release all GPU-retained IOSurface refs.
            SDL_DestroyRenderer(ren);
            ren = nullptr;
            for (int wait_i = 0; wait_i < 20 && (CFGetRetainCount(nv12_ios) != nv12_ios_before || CFGetRetainCount(p010_ios) != p010_ios_before); ++wait_i) {
              SDL_Delay(5);
            }
            CHECK(CFGetRetainCount(nv12_ios) == nv12_ios_before);
            CHECK(CFGetRetainCount(p010_ios) == p010_ios_before);
          }
          if (ren != nullptr) {
            SDL_DestroyRenderer(ren);
          }
          SDL_DestroyWindow(win);
        }
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
      }

      CFRelease(non_io);
      CFRelease(p010_full);
      CFRelease(p010_lim);
      CFRelease(nv12_full);
      CFRelease(nv12_lim);
    }
#endif
  }

  /**
   * @brief Verify Windows D3D11VA zero-copy pure helpers (DXGI format, alignment, crop rect, and 3-slot ring invariants).
   */
  void test_windows_d3d11_zero_copy_helpers() {
    // 1. DXGI format classification: only NV12 (103) and P010 (104) are zero-copy eligible.
    CHECK(classify_d3d11_dxgi_format(kDxgiFormatNV12) == WindowsD3D11DxgiFormatKind::NV12);
    CHECK(classify_d3d11_dxgi_format(kDxgiFormatP010) == WindowsD3D11DxgiFormatKind::P010);
    CHECK(classify_d3d11_dxgi_format(0) == WindowsD3D11DxgiFormatKind::Unsupported);
    CHECK(classify_d3d11_dxgi_format(28) == WindowsD3D11DxgiFormatKind::Unsupported);  // DXGI_FORMAT_R8G8B8A8_UNORM
    CHECK(classify_d3d11_dxgi_format(87) == WindowsD3D11DxgiFormatKind::Unsupported);  // DXGI_FORMAT_B8G8R8A8_UNORM
    CHECK(classify_d3d11_dxgi_format(105) == WindowsD3D11DxgiFormatKind::Unsupported);  // DXGI_FORMAT_P016

    // 2. Even dimension alignment matching SDL3 NV12/P010 D3D11 texture rules.
    CHECK(align_d3d11_even_dimension(0) == 0);
    CHECK(align_d3d11_even_dimension(-4) == 0);
    CHECK(align_d3d11_even_dimension(1920) == 1920);
    CHECK(align_d3d11_even_dimension(1919) == 1920);
    CHECK(align_d3d11_even_dimension(3840) == 3840);
    CHECK(align_d3d11_even_dimension(2161) == 2162);

    // 3. Coded vs display crop rect selection (1088 -> 1080, 2176 -> 2160, exact match, invalid).
    const WindowsD3D11CropRect exact = compute_d3d11_crop_rect(3840, 2160, 3840, 2160);
    CHECK(!exact.needs_crop && exact.x == 0 && exact.y == 0 && exact.w == 3840 && exact.h == 2160);

    const WindowsD3D11CropRect cropped_1080 = compute_d3d11_crop_rect(1920, 1080, 1920, 1088);
    CHECK(cropped_1080.needs_crop && cropped_1080.x == 0 && cropped_1080.y == 0 && cropped_1080.w == 1920 && cropped_1080.h == 1080);

    const WindowsD3D11CropRect cropped_4k = compute_d3d11_crop_rect(3840, 2160, 3840, 2176);
    CHECK(cropped_4k.needs_crop && cropped_4k.w == 3840 && cropped_4k.h == 2160);

    const WindowsD3D11CropRect clamped = compute_d3d11_crop_rect(4000, 2200, 3840, 2160);
    CHECK(!clamped.needs_crop && clamped.w == 3840 && clamped.h == 2160);

    const WindowsD3D11CropRect invalid = compute_d3d11_crop_rect(0, 1080, 1920, 1088);
    CHECK(!invalid.needs_crop && invalid.w == 0 && invalid.h == 0);

    // 4. 3-slot ring invariants: never overwrite presented_slot or previous_slot, handle bursts & resets.
    WindowsD3D11SlotRing ring;
    CHECK(ring.presented_slot() == WindowsD3D11SlotRing::kInvalidSlot);
    CHECK(ring.previous_slot() == WindowsD3D11SlotRing::kInvalidSlot);
    CHECK(ring.pending_slot() == WindowsD3D11SlotRing::kInvalidSlot);

    uint64_t g1 = 0;
    const int s1 = ring.acquire_write_slot(g1);
    CHECK(s1 == 0 && g1 > 0);
    // Before publish, pending remains unset (simulates failed CopySubresourceRegion).
    CHECK(ring.pending_slot() == WindowsD3D11SlotRing::kInvalidSlot);
    CHECK(ring.publish_write_slot(s1, g1));
    CHECK(ring.pending_slot() == s1);
    CHECK(ring.consume_slot(s1, g1));
    CHECK(ring.presented_slot() == s1);
    CHECK(ring.previous_slot() == WindowsD3D11SlotRing::kInvalidSlot);
    CHECK(ring.pending_slot() == WindowsD3D11SlotRing::kInvalidSlot);

    // Second frame must not touch presented slot s1.
    uint64_t g2 = 0;
    const int s2 = ring.acquire_write_slot(g2);
    CHECK(s2 != s1 && g2 > g1);
    CHECK(ring.publish_write_slot(s2, g2));
    CHECK(ring.consume_slot(s2, g2));
    CHECK(ring.presented_slot() == s2);
    CHECK(ring.previous_slot() == s1);

    // With s2 presented and s1 previous, decode thread must choose the 3rd idle slot.
    uint64_t g3 = 0;
    const int s3 = ring.acquire_write_slot(g3);
    CHECK(s3 != s1 && s3 != s2 && g3 > g2);
    CHECK(ring.publish_write_slot(s3, g3));
    CHECK(ring.pending_slot() == s3);

    // Burst frame arriving before main thread consumes s3 must replace pending slot s3
    // rather than overwriting presented (s2) or previous (s1), invalidating g3.
    uint64_t g4 = 0;
    const int s4 = ring.acquire_write_slot(g4);
    CHECK(s4 == s3 && s4 != s1 && s4 != s2 && g4 > g3);
    CHECK(!ring.publish_write_slot(s3, g3));  // stale publish rejected
    CHECK(!ring.consume_slot(s3, g3));  // stale consume rejected
    CHECK(ring.publish_write_slot(s4, g4));
    CHECK(ring.consume_slot(s4, g4));
    CHECK(ring.presented_slot() == s4);
    CHECK(ring.previous_slot() == s2);

    // Now s1 is retired and safely reusable.
    uint64_t g5 = 0;
    const int s5 = ring.acquire_write_slot(g5);
    CHECK(s5 == s1 && s5 != s2 && s5 != s4 && g5 > g4);

    // Failed copy (never published) must leave presented/previous/pending unchanged.
    CHECK(ring.presented_slot() == s4);
    CHECK(ring.previous_slot() == s2);
    CHECK(ring.pending_slot() == WindowsD3D11SlotRing::kInvalidSlot);

    // Reset clears slots while keeping generations strictly monotonic.
    ring.reset();
    CHECK(ring.presented_slot() == WindowsD3D11SlotRing::kInvalidSlot);
    CHECK(ring.previous_slot() == WindowsD3D11SlotRing::kInvalidSlot);
    CHECK(ring.pending_slot() == WindowsD3D11SlotRing::kInvalidSlot);
    CHECK(!ring.consume_slot(s4, g4));
    uint64_t g6 = 0;
    const int s6 = ring.acquire_write_slot(g6);
    CHECK(s6 >= 0 && g6 > g5);

    // 5. DecodedFrame D3D11 slot move/clear semantics.
    DecodedFrame f1;
    CHECK(!f1.has_d3d11_slot());
    f1.set_d3d11_slot(2, 42);
    CHECK(f1.has_d3d11_slot() && f1.d3d11_slot_index() == 2 && f1.d3d11_slot_generation() == 42);
    DecodedFrame f2 = std::move(f1);
    CHECK(!f1.has_d3d11_slot());
    CHECK(f2.has_d3d11_slot() && f2.d3d11_slot_index() == 2 && f2.d3d11_slot_generation() == 42);
    DecodedFrame f3;
    f3 = std::move(f2);
    CHECK(!f2.has_d3d11_slot());
    CHECK(f3.has_d3d11_slot() && f3.d3d11_slot_index() == 2 && f3.d3d11_slot_generation() == 42);
    f3.clear_d3d11_slot();
    CHECK(!f3.has_d3d11_slot());
  }

  /**
   * @brief Verify Windows D3D11VA teardown ordering (destroy_sdl_textures -> shutdown -> SDL_DestroyRenderer) and idempotency.
   */
  void test_windows_d3d11_teardown_order() {
#if defined(_WIN32)
    // Exercise the real SDL3 direct3d11 -> WindowsD3D11Presenter -> VideoDecoder teardown sequence
    // twice in a row so CI catches 0xC0000005 from SDL_UnloadObject(d3d11.dll) ordering regressions.
    // Skips cleanly when headless runners lack a video or direct3d11 renderer.
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
      std::cout << "[skip] SDL_INIT_VIDEO unavailable for Windows D3D11 teardown test\n";
      return;
    }

    SDL_SetHint(SDL_HINT_RENDER_DIRECT3D_THREADSAFE, "1");
    for (int iter = 0; iter < 2; ++iter) {
      SDL_Window *win = SDL_CreateWindow("d3d11-teardown-test", 128, 72, SDL_WINDOW_HIDDEN);
      if (win == nullptr) {
        std::cout << "[skip] SDL_CreateWindow unavailable for Windows D3D11 teardown test\n";
        break;
      }

      SDL_PropertiesID rprops = SDL_CreateProperties();
      SDL_SetPointerProperty(rprops, SDL_PROP_RENDERER_CREATE_WINDOW_POINTER, win);
      SDL_SetNumberProperty(rprops, SDL_PROP_RENDERER_CREATE_PRESENT_VSYNC_NUMBER, 0);
      SDL_Renderer *ren = SDL_CreateRendererWithProperties(rprops);
      SDL_DestroyProperties(rprops);
      if (ren == nullptr || SDL_GetRendererName(ren) == nullptr || std::strcmp(SDL_GetRendererName(ren), "direct3d11") != 0) {
        if (ren != nullptr) {
          SDL_DestroyRenderer(ren);
        }
        SDL_DestroyWindow(win);
        std::cout << "[skip] direct3d11 renderer unavailable for Windows D3D11 teardown test\n";
        break;
      }

      auto presenter = std::make_shared<WindowsD3D11Presenter>();
      std::string init_err;
      if (!presenter->initialize(ren, init_err)) {
        std::cout << "[skip] WindowsD3D11Presenter::initialize skipped: " << init_err << "\n";
        presenter->destroy_sdl_textures();
        presenter->shutdown();
        presenter.reset();
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        break;
      }

      CHECK(presenter->is_ready());
      AVBufferRef *borrowed = presenter->borrow_hw_device_ctx();
      CHECK(borrowed != nullptr);
      av_buffer_unref(&borrowed);

      VideoDecoder decoder;
      decoder.set_d3d11_presenter(presenter);
      decoder.set_zero_copy_enabled(true);

      // Strict Windows teardown order matching PlayerApp::shutdown_sdl_session():
      // 1) detach & cleanup decoder, 2) destroy wrapped SDL textures, 3) shutdown presenter
      // while renderer still keeps d3d11.dll/dxgi.dll loaded, 4) destroy renderer & window.
      decoder.set_d3d11_presenter(nullptr);
      decoder.cleanup();
      presenter->destroy_sdl_textures();
      presenter->shutdown();
      CHECK(!presenter->is_ready());
      // Idempotency checks after shutdown.
      presenter->destroy_sdl_textures();
      presenter->shutdown();
      presenter.reset();
      SDL_DestroyRenderer(ren);
      SDL_DestroyWindow(win);
    }

    SDL_QuitSubSystem(SDL_INIT_VIDEO);
#else
    // Non-Windows platforms still verify decoder zero-copy toggle & cleanup idempotency.
    VideoDecoder decoder;
    decoder.set_zero_copy_enabled(true);
    decoder.cleanup();
    decoder.cleanup();
#endif
  }

  /**
   * @brief Verify Linux VA-API DMA-BUF helpers, FD RAII wrapper, EGL attrib builder, and 3-slot ring.
   */
  void test_linux_vaapi_zero_copy_helpers() {
    CHECK(classify_drm_fourcc(kDrmFormatNV12) == LinuxVaapiFormatKind::NV12);
    CHECK(classify_drm_fourcc(kDrmFormatP010) == LinuxVaapiFormatKind::P010);
    CHECK(classify_drm_fourcc(kDrmFormatR8) == LinuxVaapiFormatKind::Unsupported);
    CHECK(classify_drm_fourcc(0) == LinuxVaapiFormatKind::Unsupported);

    // Crop rect helper.
    const auto exact_crop = compute_vaapi_crop_rect(1280, 800, 1280, 800);
    CHECK(!exact_crop.needs_crop && exact_crop.w == 1280 && exact_crop.h == 800);
    const auto padded_crop = compute_vaapi_crop_rect(1280, 720, 1280, 736);
    CHECK(padded_crop.needs_crop && padded_crop.x == 0 && padded_crop.y == 0 && padded_crop.w == 1280 && padded_crop.h == 720);
    const auto empty_crop = compute_vaapi_crop_rect(0, 720, 1280, 720);
    CHECK(!empty_crop.needs_crop && empty_crop.w == 0 && empty_crop.h == 0);

    // VA-API profile matching (H.264, HEVC 8/10-bit, AV1).
    CHECK(vaapi_profile_matches_codec(LinuxVaapiCodecKind::H264, 6));
    CHECK(vaapi_profile_matches_codec(LinuxVaapiCodecKind::H264, 7));
    CHECK(vaapi_profile_matches_codec(LinuxVaapiCodecKind::H264, 13));
    CHECK(!vaapi_profile_matches_codec(LinuxVaapiCodecKind::H264, 17));
    CHECK(vaapi_profile_matches_codec(LinuxVaapiCodecKind::HEVC, 17));
    CHECK(vaapi_profile_matches_codec(LinuxVaapiCodecKind::HEVC, 18));
    CHECK(!vaapi_profile_matches_codec(LinuxVaapiCodecKind::HEVC10, 17));
    CHECK(vaapi_profile_matches_codec(LinuxVaapiCodecKind::HEVC10, 18));
    CHECK(vaapi_profile_matches_codec(LinuxVaapiCodecKind::AV1, 32));
    CHECK(!vaapi_profile_matches_codec(LinuxVaapiCodecKind::AV1, 18));
    CHECK(!vaapi_profile_matches_codec(LinuxVaapiCodecKind::Unknown, 7));

    // BasicScopedFd RAII close semantics.
    struct RecordingCloser {
      std::vector<int> *closed = nullptr;
      void operator()(int fd) const {
        if (closed != nullptr) {
          closed->push_back(fd);
        }
      }
    };
    std::vector<int> closed_fds;
    RecordingCloser recorder {&closed_fds};
    {
      BasicScopedFd<RecordingCloser> empty(-1, recorder);
      CHECK(!empty.valid());
      CHECK(empty.get() == -1);
      BasicScopedFd<RecordingCloser> fd1(42, recorder);
      CHECK(fd1.valid() && fd1.get() == 42);
      BasicScopedFd<RecordingCloser> fd2(std::move(fd1));
      CHECK(!fd1.valid() && fd2.valid() && fd2.get() == 42);
      BasicScopedFd<RecordingCloser> fd3(99, recorder);
      fd3 = std::move(fd2);
      CHECK(closed_fds.size() == 1 && closed_fds[0] == 99);
      fd3.reset(77);
      CHECK(closed_fds.size() == 2 && closed_fds[1] == 42);
      const int leaked_by_release = fd3.release();
      CHECK(leaked_by_release == 77 && !fd3.valid());
    }
    CHECK(closed_fds.size() == 2);

    // DRM PRIME export layout classification (composed single layer or flattenable separate layers).
    CHECK(classify_drm_prime_export_layout(1, 2, 0) == LinuxVaapiExportLayout::ComposedSingleLayer);
    CHECK(classify_drm_prime_export_layout(1, 3, 0) == LinuxVaapiExportLayout::ComposedSingleLayer);
    CHECK(classify_drm_prime_export_layout(1, 4, 0) == LinuxVaapiExportLayout::ComposedSingleLayer);
    CHECK(classify_drm_prime_export_layout(1, 1, 0) == LinuxVaapiExportLayout::Unsupported);
    CHECK(classify_drm_prime_export_layout(1, 5, 0) == LinuxVaapiExportLayout::Unsupported);
    CHECK(classify_drm_prime_export_layout(2, 1, 1) == LinuxVaapiExportLayout::SeparateTwoLayers);
    CHECK(classify_drm_prime_export_layout(2, 2, 1) == LinuxVaapiExportLayout::Unsupported);
    CHECK(classify_drm_prime_export_layout(2, 1, 2) == LinuxVaapiExportLayout::Unsupported);
    CHECK(classify_drm_prime_export_layout(2, 0, 1) == LinuxVaapiExportLayout::Unsupported);
    CHECK(classify_drm_prime_export_layout(3, 1, 1) == LinuxVaapiExportLayout::Unsupported);
    CHECK(classify_drm_prime_export_layout(0, 0, 0) == LinuxVaapiExportLayout::Unsupported);

    // Separate Y/UV layers flatten into a composed NV12/P010 surface.
    LinuxVaapiLayerPlane y_nv12 {10, 0, 1280, kDrmFormatR8, kDrmFormatModInvalid};
    LinuxVaapiLayerPlane uv_nv12 {11, 1024000, 1280, kDrmFormatGR88, kDrmFormatModInvalid};
    LinuxVaapiComposedSurface composed_nv12;
    std::string err;
    CHECK(compose_separate_layers_surface(kDrmFormatNV12, 1280, 800, y_nv12, uv_nv12, composed_nv12, &err));
    CHECK(composed_nv12.fourcc == kDrmFormatNV12);
    CHECK(composed_nv12.width == 1280 && composed_nv12.height == 800);
    CHECK(composed_nv12.num_planes == 2);
    CHECK(composed_nv12.planes[0].fd == 10 && composed_nv12.planes[0].offset == 0 && composed_nv12.planes[0].pitch == 1280);
    CHECK(composed_nv12.planes[1].fd == 11 && composed_nv12.planes[1].offset == 1024000 && composed_nv12.planes[1].pitch == 1280);
    CHECK(composed_nv12.planes[0].modifier == kDrmFormatModInvalid);
    CHECK(composed_nv12.planes[1].modifier == kDrmFormatModInvalid);

    constexpr uint64_t kP010Modifier = 0x0200000000001803ULL;
    LinuxVaapiLayerPlane y_p010 {12, 0, 2560, kDrmFormatR16, kP010Modifier};
    LinuxVaapiLayerPlane uv_p010 {13, 2048000, 2560, kDrmFormatGR1616, kP010Modifier};
    LinuxVaapiComposedSurface composed_p010;
    CHECK(compose_separate_layers_surface(kDrmFormatP010, 1280, 800, y_p010, uv_p010, composed_p010, &err));
    CHECK(composed_p010.fourcc == kDrmFormatP010 && composed_p010.num_planes == 2);
    CHECK(composed_p010.planes[0].pitch == 2560 && composed_p010.planes[1].pitch == 2560);
    CHECK(composed_p010.planes[0].modifier == kP010Modifier && composed_p010.planes[1].modifier == kP010Modifier);

    // Separate-layer rejection cases.
    LinuxVaapiComposedSurface rejected_surface;
    CHECK(!compose_separate_layers_surface(kDrmFormatR8, 1280, 800, y_nv12, uv_nv12, rejected_surface, &err));
    CHECK(!err.empty());
    CHECK(!compose_separate_layers_surface(kDrmFormatNV12, 1279, 800, y_nv12, uv_nv12, rejected_surface, &err));
    CHECK(!compose_separate_layers_surface(kDrmFormatNV12, 1280, 800, y_nv12, uv_p010, rejected_surface, &err));
    LinuxVaapiLayerPlane bad_fd = y_nv12;
    bad_fd.fd = -1;
    CHECK(!compose_separate_layers_surface(kDrmFormatNV12, 1280, 800, bad_fd, uv_nv12, rejected_surface, &err));
    LinuxVaapiLayerPlane bad_pitch = y_nv12;
    bad_pitch.pitch = 0;
    CHECK(!compose_separate_layers_surface(kDrmFormatNV12, 1280, 800, bad_pitch, uv_nv12, rejected_surface, &err));
    LinuxVaapiLayerPlane mismatched_modifier = uv_nv12;
    mismatched_modifier.modifier = kP010Modifier;
    CHECK(!compose_separate_layers_surface(kDrmFormatNV12, 1280, 800, y_nv12, mismatched_modifier, rejected_surface, &err));

    // Composed surface validation (2-plane NV12/P010 plus optional aux plane with uniform modifier).
    CHECK(validate_composed_vaapi_surface(composed_nv12, 1280, 800, &err));
    CHECK(validate_composed_vaapi_surface(composed_p010, 1280, 800, &err));
    LinuxVaapiComposedSurface aux_surface = composed_p010;
    aux_surface.num_planes = 3;
    aux_surface.planes[2] = LinuxVaapiComposedPlane {14, 4096000, 1280, kP010Modifier};
    CHECK(validate_composed_vaapi_surface(aux_surface, 1280, 800, &err));

    LinuxVaapiComposedSurface invalid_surface = composed_nv12;
    invalid_surface.fourcc = kDrmFormatR8;
    CHECK(!validate_composed_vaapi_surface(invalid_surface, 1280, 800, &err));
    invalid_surface = composed_nv12;
    invalid_surface.width = 1279;
    CHECK(!validate_composed_vaapi_surface(invalid_surface, 1280, 800, &err));
    invalid_surface = composed_nv12;
    CHECK(!validate_composed_vaapi_surface(invalid_surface, 0, 800, &err));
    CHECK(!validate_composed_vaapi_surface(invalid_surface, 1280, 801, &err));
    invalid_surface = composed_nv12;
    invalid_surface.num_planes = 1;
    CHECK(!validate_composed_vaapi_surface(invalid_surface, 1280, 800, &err));
    invalid_surface = composed_nv12;
    invalid_surface.num_planes = 5;
    CHECK(!validate_composed_vaapi_surface(invalid_surface, 1280, 800, &err));
    invalid_surface = composed_nv12;
    invalid_surface.planes[0].fd = -1;
    CHECK(!validate_composed_vaapi_surface(invalid_surface, 1280, 800, &err));
    invalid_surface = composed_nv12;
    invalid_surface.planes[1].pitch = 0;
    CHECK(!validate_composed_vaapi_surface(invalid_surface, 1280, 800, &err));
    invalid_surface = composed_nv12;
    invalid_surface.planes[0].modifier = kP010Modifier;
    CHECK(!validate_composed_vaapi_surface(invalid_surface, 1280, 800, &err));
    invalid_surface = composed_nv12;
    invalid_surface.planes[0].modifier = kP010Modifier;
    invalid_surface.planes[1].modifier = kP010Modifier + 1;
    CHECK(!validate_composed_vaapi_surface(invalid_surface, 1280, 800, &err));

    // SDL colorspace -> EGL YUV hint mapping (Mesa defaults to BT.601 unless hints are supplied).
    LinuxVaapiYuvHints hints = make_vaapi_yuv_hints(SDL_COLORSPACE_BT709_LIMITED);
    CHECK(hints.color_space == LinuxVaapiYuvColorSpace::BT709);
    CHECK(!hints.full_range);
    CHECK(hints.has_chroma_siting && !hints.chroma_h_center && hints.chroma_v_center);

    hints = make_vaapi_yuv_hints(SDL_COLORSPACE_BT601_FULL);
    CHECK(hints.color_space == LinuxVaapiYuvColorSpace::BT601 && hints.full_range);
    hints = make_vaapi_yuv_hints(SDL_COLORSPACE_BT2020_LIMITED);
    CHECK(hints.color_space == LinuxVaapiYuvColorSpace::BT2020 && !hints.full_range);
    hints = make_vaapi_yuv_hints(SDL_COLORSPACE_UNKNOWN);
    CHECK(hints.color_space == LinuxVaapiYuvColorSpace::Unspecified && !hints.has_chroma_siting);

    const SDL_Colorspace center_chroma = static_cast<SDL_Colorspace>(SDL_DEFINE_COLORSPACE(
      SDL_COLOR_TYPE_YCBCR,
      SDL_COLOR_RANGE_LIMITED,
      SDL_COLOR_PRIMARIES_BT709,
      SDL_TRANSFER_CHARACTERISTICS_BT709,
      SDL_MATRIX_COEFFICIENTS_BT709,
      SDL_CHROMA_LOCATION_CENTER
    ));
    hints = make_vaapi_yuv_hints(center_chroma);
    CHECK(hints.has_chroma_siting && hints.chroma_h_center && hints.chroma_v_center);
    const SDL_Colorspace topleft_chroma = static_cast<SDL_Colorspace>(SDL_DEFINE_COLORSPACE(
      SDL_COLOR_TYPE_YCBCR,
      SDL_COLOR_RANGE_LIMITED,
      SDL_COLOR_PRIMARIES_BT709,
      SDL_TRANSFER_CHARACTERISTICS_BT709,
      SDL_MATRIX_COEFFICIENTS_BT709,
      SDL_CHROMA_LOCATION_TOPLEFT
    ));
    hints = make_vaapi_yuv_hints(topleft_chroma);
    CHECK(hints.has_chroma_siting && !hints.chroma_h_center && !hints.chroma_v_center);

    // EGL DMA-BUF attribute builder for composed NV12/P010 (without & with modifiers and hints).
    const auto find_attr = [](const std::vector<intptr_t> &list, intptr_t key) -> const intptr_t * {
      for (size_t i = 0; i + 1 < list.size(); i += 2) {
        if (list[i] == kEglNone) {
          break;
        }
        if (list[i] == key) {
          return &list[i + 1];
        }
      }
      return nullptr;
    };

    std::vector<intptr_t> attrs;
    build_egl_dmabuf_attribs(composed_nv12, make_vaapi_yuv_hints(SDL_COLORSPACE_BT709_LIMITED), true, attrs);
    CHECK(!attrs.empty() && attrs.back() == kEglNone);
    CHECK(find_attr(attrs, kEglWidth) != nullptr && *find_attr(attrs, kEglWidth) == 1280);
    CHECK(find_attr(attrs, kEglHeight) != nullptr && *find_attr(attrs, kEglHeight) == 800);
    CHECK(find_attr(attrs, kEglLinuxDrmFourccExt) != nullptr && *find_attr(attrs, kEglLinuxDrmFourccExt) == kDrmFormatNV12);
    CHECK(find_attr(attrs, kEglDmaBufPlane0FdExt) != nullptr && *find_attr(attrs, kEglDmaBufPlane0FdExt) == 10);
    CHECK(find_attr(attrs, kEglDmaBufPlane0OffsetExt) != nullptr && *find_attr(attrs, kEglDmaBufPlane0OffsetExt) == 0);
    CHECK(find_attr(attrs, kEglDmaBufPlane0PitchExt) != nullptr && *find_attr(attrs, kEglDmaBufPlane0PitchExt) == 1280);
    CHECK(find_attr(attrs, kEglDmaBufPlane1FdExt) != nullptr && *find_attr(attrs, kEglDmaBufPlane1FdExt) == 11);
    CHECK(find_attr(attrs, kEglDmaBufPlane1OffsetExt) != nullptr && *find_attr(attrs, kEglDmaBufPlane1OffsetExt) == 1024000);
    CHECK(find_attr(attrs, kEglDmaBufPlane1PitchExt) != nullptr && *find_attr(attrs, kEglDmaBufPlane1PitchExt) == 1280);
    CHECK(find_attr(attrs, kEglDmaBufPlane0ModifierLoExt) == nullptr);
    CHECK(find_attr(attrs, kEglYuvColorSpaceHintExt) != nullptr && *find_attr(attrs, kEglYuvColorSpaceHintExt) == kEglItuRec709Ext);
    CHECK(find_attr(attrs, kEglSampleRangeHintExt) != nullptr && *find_attr(attrs, kEglSampleRangeHintExt) == kEglYuvNarrowRangeExt);
    CHECK(find_attr(attrs, kEglYuvChromaHorizontalSitingHintExt) != nullptr && *find_attr(attrs, kEglYuvChromaHorizontalSitingHintExt) == kEglYuvChromaSiting0Ext);
    CHECK(find_attr(attrs, kEglYuvChromaVerticalSitingHintExt) != nullptr && *find_attr(attrs, kEglYuvChromaVerticalSitingHintExt) == kEglYuvChromaSiting05Ext);

    LinuxVaapiYuvHints p010_hints;
    p010_hints.color_space = LinuxVaapiYuvColorSpace::BT2020;
    p010_hints.full_range = true;
    p010_hints.has_chroma_siting = false;
    build_egl_dmabuf_attribs(composed_p010, p010_hints, true, attrs);
    CHECK(find_attr(attrs, kEglDmaBufPlane0ModifierLoExt) != nullptr);
    CHECK(static_cast<uint64_t>(*find_attr(attrs, kEglDmaBufPlane0ModifierLoExt)) == 0x00001803ULL);
    CHECK(find_attr(attrs, kEglDmaBufPlane0ModifierHiExt) != nullptr);
    CHECK(static_cast<uint64_t>(*find_attr(attrs, kEglDmaBufPlane0ModifierHiExt)) == 0x02000000ULL);
    CHECK(find_attr(attrs, kEglDmaBufPlane1ModifierLoExt) != nullptr);
    CHECK(find_attr(attrs, kEglDmaBufPlane1ModifierHiExt) != nullptr);
    CHECK(find_attr(attrs, kEglYuvColorSpaceHintExt) != nullptr && *find_attr(attrs, kEglYuvColorSpaceHintExt) == kEglItuRec2020Ext);
    CHECK(find_attr(attrs, kEglSampleRangeHintExt) != nullptr && *find_attr(attrs, kEglSampleRangeHintExt) == kEglYuvFullRangeExt);
    CHECK(find_attr(attrs, kEglYuvChromaHorizontalSitingHintExt) == nullptr);
    CHECK(find_attr(attrs, kEglYuvChromaVerticalSitingHintExt) == nullptr);

    build_egl_dmabuf_attribs(composed_p010, p010_hints, false, attrs);
    CHECK(find_attr(attrs, kEglDmaBufPlane0ModifierLoExt) == nullptr);
    CHECK(find_attr(attrs, kEglDmaBufPlane1ModifierLoExt) == nullptr);

    build_egl_dmabuf_attribs(aux_surface, p010_hints, true, attrs);
    CHECK(find_attr(attrs, kEglDmaBufPlane2FdExt) != nullptr && *find_attr(attrs, kEglDmaBufPlane2FdExt) == 14);
    CHECK(find_attr(attrs, kEglDmaBufPlane2OffsetExt) != nullptr && *find_attr(attrs, kEglDmaBufPlane2OffsetExt) == 4096000);
    CHECK(find_attr(attrs, kEglDmaBufPlane2PitchExt) != nullptr && *find_attr(attrs, kEglDmaBufPlane2PitchExt) == 1280);
    CHECK(find_attr(attrs, kEglDmaBufPlane2ModifierLoExt) != nullptr && *find_attr(attrs, kEglDmaBufPlane2ModifierLoExt) == 0x00001803ULL);

    build_egl_dmabuf_attribs(composed_nv12, make_vaapi_yuv_hints(SDL_COLORSPACE_UNKNOWN), true, attrs);
    CHECK(find_attr(attrs, kEglYuvColorSpaceHintExt) == nullptr);
    CHECK(find_attr(attrs, kEglSampleRangeHintExt) != nullptr);

    // Extension token matching, environment toggle, and renderer format list helpers.
    CHECK(has_extension_name("EGL_EXT_image_dma_buf_import EGL_KHR_image", "EGL_EXT_image_dma_buf_import"));
    CHECK(has_extension_name("EGL_KHR_image EGL_EXT_image_dma_buf_import_modifiers", "EGL_EXT_image_dma_buf_import_modifiers"));
    CHECK(!has_extension_name("EGL_EXT_image_dma_buf_import_modifiers", "EGL_EXT_image_dma_buf_import"));
    CHECK(has_extension_name("EGL_EXT_image_dma_buf_import", "EGL_EXT_image_dma_buf_import"));
    CHECK(!has_extension_name(nullptr, "EGL_EXT_image_dma_buf_import"));
    CHECK(!has_extension_name("", "EGL_EXT_image_dma_buf_import"));
    CHECK(!has_extension_name("EGL_EXT_image_dma_buf_import", nullptr));
    CHECK(!has_extension_name("EGL_EXT_image_dma_buf_import", ""));

    CHECK(!vaapi_zerocopy_disabled_by_env(nullptr));
    CHECK(!vaapi_zerocopy_disabled_by_env(""));
    CHECK(!vaapi_zerocopy_disabled_by_env("   "));
    CHECK(!vaapi_zerocopy_disabled_by_env("0"));
    CHECK(!vaapi_zerocopy_disabled_by_env("false"));
    CHECK(!vaapi_zerocopy_disabled_by_env("no"));
    CHECK(!vaapi_zerocopy_disabled_by_env("off"));
    CHECK(vaapi_zerocopy_disabled_by_env("1"));
    CHECK(vaapi_zerocopy_disabled_by_env("true"));
    CHECK(vaapi_zerocopy_disabled_by_env("TRUE"));
    CHECK(vaapi_zerocopy_disabled_by_env("yes"));
    CHECK(vaapi_zerocopy_disabled_by_env("on"));
    CHECK(vaapi_zerocopy_disabled_by_env(" 1 "));

    // Default Linux VA-API EGL hint behavior (preserves explicit user env override).
    {
      SDL_Environment *sdl_env = SDL_GetEnvironment();
      const char *orig_env_raw = SDL_GetEnvironmentVariable(sdl_env, SDL_HINT_VIDEO_FORCE_EGL);
      const bool had_orig_env = (orig_env_raw != nullptr);
      const std::string orig_env = had_orig_env ? orig_env_raw : "";
      const auto restore_env = [&]() {
        if (had_orig_env) {
          SDL_SetEnvironmentVariable(sdl_env, SDL_HINT_VIDEO_FORCE_EGL, orig_env.c_str(), true);
        } else {
          SDL_UnsetEnvironmentVariable(sdl_env, SDL_HINT_VIDEO_FORCE_EGL);
        }
        SDL_ResetHint(SDL_HINT_VIDEO_FORCE_EGL);
      };

      // (a) Default (no disable env, no user override) sets SDL_HINT_VIDEO_FORCE_EGL=1.
      SDL_UnsetEnvironmentVariable(sdl_env, SDL_HINT_VIDEO_FORCE_EGL);
      SDL_ResetHint(SDL_HINT_VIDEO_FORCE_EGL);
      CHECK(apply_linux_vaapi_egl_hint(nullptr));
      const char *egl_hint = SDL_GetHint(SDL_HINT_VIDEO_FORCE_EGL);
      CHECK(egl_hint != nullptr && std::strcmp(egl_hint, "1") == 0);

      // (b) SIDELANTERN_DISABLE_VAAPI_ZEROCOPY=1 skips forcing EGL.
      SDL_ResetHint(SDL_HINT_VIDEO_FORCE_EGL);
      CHECK(!apply_linux_vaapi_egl_hint("1"));
      CHECK(SDL_GetHint(SDL_HINT_VIDEO_FORCE_EGL) == nullptr);

      // (c) Explicit user SDL_VIDEO_FORCE_EGL=0 environment override is preserved.
      SDL_SetEnvironmentVariable(sdl_env, SDL_HINT_VIDEO_FORCE_EGL, "0", true);
      SDL_ResetHint(SDL_HINT_VIDEO_FORCE_EGL);
      CHECK(!apply_linux_vaapi_egl_hint(nullptr));
      const char *override_hint = SDL_GetHint(SDL_HINT_VIDEO_FORCE_EGL);
      CHECK(override_hint != nullptr && std::strcmp(override_hint, "0") == 0);

      restore_env();
    }

    const SDL_PixelFormat format_list[] = {
      SDL_PIXELFORMAT_BGRA32,
      SDL_PIXELFORMAT_NV12,
      SDL_PIXELFORMAT_EXTERNAL_OES,
      SDL_PIXELFORMAT_UNKNOWN,
    };
    CHECK(pixel_format_list_contains(format_list, SDL_PIXELFORMAT_NV12));
    CHECK(pixel_format_list_contains(format_list, SDL_PIXELFORMAT_EXTERNAL_OES));
    CHECK(!pixel_format_list_contains(format_list, SDL_PIXELFORMAT_P010));
    CHECK(!pixel_format_list_contains(nullptr, SDL_PIXELFORMAT_NV12));

    // 3-slot retention ring lifecycle.
    LinuxVaapiSlotRing ring;
    uint64_t g0 = 0, g1 = 0, g2 = 0, g3 = 0;
    const int s0 = ring.acquire_write_slot(g0);
    CHECK(s0 == 0 && g0 == 1);
    CHECK(ring.publish_write_slot(s0, g0));
    CHECK(ring.consume_slot(s0, g0));
    CHECK(ring.presented_slot() == 0 && ring.previous_slot() == -1);

    const int s1 = ring.acquire_write_slot(g1);
    CHECK(s1 == 1 && ring.publish_write_slot(s1, g1));
    CHECK(ring.consume_slot(s1, g1));
    CHECK(ring.presented_slot() == 1 && ring.previous_slot() == 0);

    // With slots 1 (presented) and 0 (previous) pinned, next write MUST pick slot 2.
    const int s2 = ring.acquire_write_slot(g2);
    CHECK(s2 == 2 && ring.publish_write_slot(s2, g2));
    // Overwriting unconsumed pending slot must keep slots 0 and 1 intact (latest-wins).
    const int s3 = ring.acquire_write_slot(g3);
    CHECK(s3 == 2 && g3 > g2);
    CHECK(!ring.publish_write_slot(s2, g2));  // stale rejected
    CHECK(!ring.consume_slot(s2, g2));  // stale rejected
    CHECK(ring.publish_write_slot(s3, g3));
    CHECK(ring.consume_slot(s3, g3));
    CHECK(ring.presented_slot() == 2 && ring.previous_slot() == 1);

    // Reset keeps generation tokens monotonic.
    ring.reset();
    CHECK(ring.presented_slot() == -1 && ring.previous_slot() == -1 && ring.pending_slot() == -1);
    uint64_t g_after = 0;
    (void) ring.acquire_write_slot(g_after);
    CHECK(g_after > g3);
  }

  /**
   * @brief Verify renderer candidate ordering, Linux HDR-to-SDR fallback, and opengles2 zero-copy preference.
   */
  void test_renderer_candidate_plan() {
    const auto driver_is = [](const RendererCandidate &candidate, const char *expected) {
      if (expected == nullptr) {
        return candidate.driver_name == nullptr;
      }
      return candidate.driver_name != nullptr && std::strcmp(candidate.driver_name, expected) == 0;
    };
    const auto label_is = [](const RendererCandidate &candidate, const char *expected) {
      return candidate.colorspace_label != nullptr && std::strcmp(candidate.colorspace_label, expected) == 0;
    };

    // Non-Linux HDR: try HDR10, then extended linear HDR, then SDR using SDL's default driver order.
    const RendererPlan generic_hdr = build_renderer_plan(true, false, false, false);
    CHECK(!generic_hdr.linux_hdr_sdr_fallback);
    CHECK(generic_hdr.candidates.size() == 3);
    CHECK(generic_hdr.candidates[0].output_colorspace == SDL_COLORSPACE_HDR10);
    CHECK(driver_is(generic_hdr.candidates[0], nullptr));
    CHECK(label_is(generic_hdr.candidates[0], "hdr10"));
    CHECK(generic_hdr.candidates[1].output_colorspace == SDL_COLORSPACE_SRGB_LINEAR);
    CHECK(driver_is(generic_hdr.candidates[1], nullptr));
    CHECK(label_is(generic_hdr.candidates[1], "srgb-linear-hdr"));
    CHECK(generic_hdr.candidates[2].output_colorspace == SDL_COLORSPACE_UNKNOWN);
    CHECK(driver_is(generic_hdr.candidates[2], nullptr));
    CHECK(label_is(generic_hdr.candidates[2], "sdr"));

    // Non-Linux SDR: one default SDR attempt even when the Linux EGL flag is passed.
    const RendererPlan generic_sdr = build_renderer_plan(false, false, true, false);
    CHECK(!generic_sdr.linux_hdr_sdr_fallback);
    CHECK(generic_sdr.candidates.size() == 1);
    CHECK(generic_sdr.candidates[0].output_colorspace == SDL_COLORSPACE_UNKNOWN);
    CHECK(driver_is(generic_sdr.candidates[0], nullptr));
    CHECK(label_is(generic_sdr.candidates[0], "sdr"));

    // Linux VA-API EGL + HDR10 request (Steam Deck Game Mode HDR10 crash):
    // never request HDR10/SRGB_LINEAR on the shared window; prefer SDR opengles2, then default SDR.
    const RendererPlan linux_vaapi_hdr = build_renderer_plan(true, true, true, false);
    CHECK(linux_vaapi_hdr.linux_hdr_sdr_fallback);
    CHECK(linux_vaapi_hdr.candidates.size() == 2);
    CHECK(driver_is(linux_vaapi_hdr.candidates[0], "opengles2"));
    CHECK(label_is(linux_vaapi_hdr.candidates[0], "sdr"));
    CHECK(driver_is(linux_vaapi_hdr.candidates[1], nullptr));
    CHECK(label_is(linux_vaapi_hdr.candidates[1], "sdr"));
    for (const auto &candidate : linux_vaapi_hdr.candidates) {
      CHECK(candidate.output_colorspace == SDL_COLORSPACE_UNKNOWN);
      CHECK(candidate.output_colorspace != SDL_COLORSPACE_HDR10);
      CHECK(candidate.output_colorspace != SDL_COLORSPACE_SRGB_LINEAR);
    }

    // Linux VA-API EGL SDR request keeps opengles2 zero-copy as the primary renderer.
    const RendererPlan linux_vaapi_sdr = build_renderer_plan(false, true, true, false);
    CHECK(!linux_vaapi_sdr.linux_hdr_sdr_fallback);
    CHECK(linux_vaapi_sdr.candidates.size() == 2);
    CHECK(driver_is(linux_vaapi_sdr.candidates[0], "opengles2"));
    CHECK(linux_vaapi_sdr.candidates[0].output_colorspace == SDL_COLORSPACE_UNKNOWN);
    CHECK(driver_is(linux_vaapi_sdr.candidates[1], nullptr));
    CHECK(linux_vaapi_sdr.candidates[1].output_colorspace == SDL_COLORSPACE_UNKNOWN);

    // Linux VA-API EGL with user SDL_HINT_RENDER_DRIVER override: respect override, still SDR.
    const RendererPlan linux_override_hdr = build_renderer_plan(true, true, true, true);
    CHECK(linux_override_hdr.linux_hdr_sdr_fallback);
    CHECK(linux_override_hdr.candidates.size() == 1);
    CHECK(driver_is(linux_override_hdr.candidates[0], nullptr));
    CHECK(label_is(linux_override_hdr.candidates[0], "sdr"));
    CHECK(linux_override_hdr.candidates[0].output_colorspace == SDL_COLORSPACE_UNKNOWN);

    // Linux without VA-API EGL + HDR10 request: SDR default renderer with diagnostic flag.
    const RendererPlan linux_generic_hdr = build_renderer_plan(true, true, false, false);
    CHECK(linux_generic_hdr.linux_hdr_sdr_fallback);
    CHECK(linux_generic_hdr.candidates.size() == 1);
    CHECK(driver_is(linux_generic_hdr.candidates[0], nullptr));
    CHECK(label_is(linux_generic_hdr.candidates[0], "sdr"));
    CHECK(linux_generic_hdr.candidates[0].output_colorspace == SDL_COLORSPACE_UNKNOWN);

    // Default present VSync is disabled (0) across all platforms including Linux Gamescope;
    // explicit --vsync requests interval 1.
    CHECK(resolve_present_vsync_mode(false, false, nullptr) == SDL_RENDERER_VSYNC_DISABLED);
    CHECK(resolve_present_vsync_mode(false, true, nullptr) == SDL_RENDERER_VSYNC_DISABLED);
    CHECK(resolve_present_vsync_mode(false, true, "gamescope-0") == SDL_RENDERER_VSYNC_DISABLED);
    CHECK(resolve_present_vsync_mode(true, false, nullptr) == 1);
    CHECK(resolve_present_vsync_mode(true, true, nullptr) == 1);
    CHECK(resolve_present_vsync_mode(true, true, "gamescope-0") == 1);
  }

  /**
   * @brief Verify gamepad overlay toggle chord, menu navigation, actions, and pad mouse mode.
   */
  void test_gamepad_overlay_and_chords() {
    // Chord detector: LB + RB + Back + Start (never Guide).
    GamepadChordDetector chord;
    CHECK(!GamepadChordDetector::is_chord_button(SDL_GAMEPAD_BUTTON_GUIDE));
    CHECK(GamepadChordDetector::is_chord_button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER));
    CHECK(GamepadChordDetector::is_chord_button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER));
    CHECK(GamepadChordDetector::is_chord_button(SDL_GAMEPAD_BUTTON_BACK));
    CHECK(GamepadChordDetector::is_chord_button(SDL_GAMEPAD_BUTTON_START));

    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true) == GamepadChordAction::Forward);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true) == GamepadChordAction::Forward);
    // Once LB+RB are both held, Back/View is immediately suppressed so it cannot start
    // Sunshine's BACK->HOME/Guide timer on the Windows host.
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_BACK, true) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.is_suppressing());
    CHECK((chord.suppressed_li_button_mask() & (BACK_FLAG | PLAY_FLAG | SPECIAL_FLAG | MISC_FLAG)) == (BACK_FLAG | PLAY_FLAG | SPECIAL_FLAG | MISC_FLAG));
    // Guide and Share/MISC1 are never forwarded while suppressed.
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_GUIDE, true) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_MISC1, true) == GamepadChordAction::SwallowSuppressed);
    // 4th button triggers chord once and latches.
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_START, true) == GamepadChordAction::TriggeredOpenOrToggle);
    // Holding/repeating suppressed button is swallowed.
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_START, true) == GamepadChordAction::SwallowSuppressed);
    // Releasing all 4 chord buttons swallows every release so nothing sticks on host.
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_START, false) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_BACK, false) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, false) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, false) == GamepadChordAction::SwallowSuppressed);
    CHECK(!chord.is_suppressing());
    // After release, normal forwarding resumes.
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_START, true) == GamepadChordAction::Forward);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_START, false) == GamepadChordAction::Forward);

    // Stagger order: View+Menu (Back+Start / Option+Start) pressed BEFORE LB+RB.
    // Must suppress Back+Start (never leaking BACK+PLAY or SPECIAL_FLAG) and still open sidebar.
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_BACK, true) == GamepadChordAction::Forward);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_START, true) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.is_suppressing());
    CHECK((chord.suppressed_li_button_mask() & (BACK_FLAG | PLAY_FLAG | SPECIAL_FLAG)) == (BACK_FLAG | PLAY_FLAG | SPECIAL_FLAG));
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_GUIDE, true) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true) == GamepadChordAction::TriggeredOpenOrToggle);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_BACK, false) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_START, false) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, false) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, false) == GamepadChordAction::SwallowSuppressed);
    CHECK(!chord.is_suppressing());

    // Standalone View+Menu (Option+Start) without shoulders is suppressed and cleanly cleared on release.
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_BACK, true) == GamepadChordAction::Forward);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_START, true) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_BACK, false) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_START, false) == GamepadChordAction::SwallowSuppressed);
    CHECK(!chord.is_suppressing());
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_BACK, true) == GamepadChordAction::Forward);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_BACK, false) == GamepadChordAction::Forward);

    // Disconnect / focus-loss reset while holding LB+RB or Back+Start clears suppression cleanly
    // so dropped OS button-up events never leave Back/Start/Guide permanently swallowed.
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true) == GamepadChordAction::Forward);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true) == GamepadChordAction::Forward);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_BACK, true) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.is_suppressing());
    chord.reset();
    CHECK(!chord.is_suppressing());
    CHECK(chord.suppressed_li_button_mask() == 0);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_BACK, true) == GamepadChordAction::Forward);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_BACK, false) == GamepadChordAction::Forward);

    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_BACK, true) == GamepadChordAction::Forward);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_START, true) == GamepadChordAction::SwallowSuppressed);
    CHECK(chord.is_suppressing());
    chord.reset();
    CHECK(!chord.is_suppressing());
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_GUIDE, true) == GamepadChordAction::Forward);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_BACK, true) == GamepadChordAction::Forward);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_START, false) == GamepadChordAction::Forward);
    CHECK(chord.on_button(SDL_GAMEPAD_BUTTON_BACK, false) == GamepadChordAction::Forward);

    // Overlay state machine: 4-item right-edge sidebar, defaults to ToggleStatsHud (index 0).
    GamepadOverlayController overlay;
    CHECK(!overlay.is_open());
    overlay.open();
    CHECK(overlay.is_open());
    CHECK(overlay.selected_index() == 0);
    CHECK(overlay.selected_item() == GamepadOverlayItem::ToggleStatsHud);

    // D-Pad wrap up -> QuitStream (last item).
    CHECK(overlay.on_button_event(SDL_GAMEPAD_BUTTON_DPAD_UP, true) == GamepadOverlayAction::None);
    CHECK(overlay.selected_item() == GamepadOverlayItem::QuitStream);
    // D-Pad down -> ToggleStatsHud.
    CHECK(overlay.on_button_event(SDL_GAMEPAD_BUTTON_DPAD_DOWN, true) == GamepadOverlayAction::None);
    CHECK(overlay.selected_item() == GamepadOverlayItem::ToggleStatsHud);

    // Left-stick navigation with deadzone, initial delay (360ms), and repeat (140ms).
    const auto t0 = GamepadOverlayController::Clock::now();
    CHECK(!overlay.on_axis_event(SDL_GAMEPAD_AXIS_LEFTY, 5000, t0));
    CHECK(overlay.on_axis_event(SDL_GAMEPAD_AXIS_LEFTY, 25000, t0));
    CHECK(overlay.selected_item() == GamepadOverlayItem::ToggleMic);
    CHECK(!overlay.tick(t0 + std::chrono::milliseconds(200)));
    CHECK(overlay.tick(t0 + std::chrono::milliseconds(370)));
    CHECK(overlay.selected_item() == GamepadOverlayItem::ToggleGamepadMouse);
    CHECK(!overlay.tick(t0 + std::chrono::milliseconds(450)));
    CHECK(overlay.tick(t0 + std::chrono::milliseconds(520)));
    CHECK(overlay.selected_item() == GamepadOverlayItem::QuitStream);
    // Returning stick inside deadzone clears repeat.
    CHECK(!overlay.on_axis_event(SDL_GAMEPAD_AXIS_LEFTY, 0, t0 + std::chrono::milliseconds(530)));
    CHECK(!overlay.tick(t0 + std::chrono::milliseconds(1000)));

    // Hover selection helper.
    CHECK(overlay.set_selected_index(2));
    CHECK(!overlay.set_selected_index(2));
    CHECK(!overlay.set_selected_index(-1));
    CHECK(!overlay.set_selected_index(99));

    // Activate toggles with A (stays open for toggles, closes for QuitStream).
    CHECK(overlay.on_button_event(SDL_GAMEPAD_BUTTON_SOUTH, true) == GamepadOverlayAction::ToggleGamepadMouse);
    CHECK(overlay.is_open());
    overlay.on_button_event(SDL_GAMEPAD_BUTTON_DPAD_UP, true);
    CHECK(overlay.on_button_event(SDL_GAMEPAD_BUTTON_SOUTH, true) == GamepadOverlayAction::ToggleMic);
    CHECK(overlay.is_open());
    overlay.on_button_event(SDL_GAMEPAD_BUTTON_DPAD_UP, true);
    CHECK(overlay.on_button_event(SDL_GAMEPAD_BUTTON_SOUTH, true) == GamepadOverlayAction::ToggleStatsHud);
    CHECK(overlay.is_open());
    // B closes overlay.
    CHECK(overlay.on_button_event(SDL_GAMEPAD_BUTTON_EAST, true) == GamepadOverlayAction::Close);
    CHECK(!overlay.is_open());
    // QuitStream closes and returns QuitStream.
    overlay.open();
    CHECK(overlay.set_selected_index(static_cast<int>(GamepadOverlayItem::QuitStream)));
    CHECK(overlay.on_button_event(SDL_GAMEPAD_BUTTON_SOUTH, true) == GamepadOverlayAction::QuitStream);
    CHECK(!overlay.is_open());

    // Sidebar layout & hit-testing (right-edge flush, Steam Deck 1280x800).
    const GamepadOverlayLayout layout = compute_sidebar_layout(1280, 800);
    CHECK(layout.panel_rect.y == 0.0f);
    CHECK(layout.panel_rect.h == 800.0f);
    CHECK(layout.panel_rect.x + layout.panel_rect.w == 1280.0f);
    CHECK(layout.panel_rect.w >= 340.0f && layout.panel_rect.w <= 380.0f);
    CHECK(layout.hit_test(100.0f, 400.0f) == GamepadOverlayLayout::kHitScrim);
    CHECK(layout.hit_test(layout.panel_rect.x + 8.0f, 10.0f) == GamepadOverlayLayout::kHitPanel);
    for (int i = 0; i < GamepadOverlayController::kItemCount; ++i) {
      const auto &r = layout.item_rects[static_cast<size_t>(i)];
      CHECK(layout.hit_test(r.x + r.w * 0.5f, r.y + r.h * 0.5f) == i);
    }

    // Bilingual formatting helpers + glyph atlas completeness check (zero missing glyphs).
    const auto check_all_glyphs_present = [](const std::string &utf8) {
      const char *ptr = utf8.data();
      const char *end = ptr + utf8.size();
      while (ptr < end) {
        const uint32_t cp = sidebar_font::next_utf8_codepoint(ptr, end);
        CHECK(sidebar_font::find_glyph(cp) != nullptr);
      }
    };

    GamepadOverlaySnapshot snap_zh;
    snap_zh.language = OverlayLanguage::ZhCN;
    snap_zh.stats_hud_enabled = true;
    snap_zh.mic_supported = true;
    snap_zh.mic_muted = true;
    snap_zh.gamepad_mouse_enabled = true;
    snap_zh.width = 1280;
    snap_zh.height = 800;
    snap_zh.fps = 90.0;
    snap_zh.rtt_ms = 12;
    snap_zh.codec_label = "HEVC";
    snap_zh.hardware_decode = true;

    CHECK(GamepadOverlayController::format_title(OverlayLanguage::ZhCN) == "串流设置");
    CHECK(GamepadOverlayController::format_item_label(GamepadOverlayItem::ToggleStatsHud, snap_zh) == "性能监控");
    CHECK(GamepadOverlayController::format_item_badge(GamepadOverlayItem::ToggleStatsHud, snap_zh) == "开");
    CHECK(GamepadOverlayController::format_item_label(GamepadOverlayItem::ToggleMic, snap_zh) == "麦克风转发");
    CHECK(GamepadOverlayController::format_item_badge(GamepadOverlayItem::ToggleMic, snap_zh) == "已静音");
    CHECK(GamepadOverlayController::format_item_label(GamepadOverlayItem::ToggleGamepadMouse, snap_zh) == "手柄模拟鼠标");
    CHECK(GamepadOverlayController::format_item_badge(GamepadOverlayItem::ToggleGamepadMouse, snap_zh) == "开");
    CHECK(GamepadOverlayController::format_item_label(GamepadOverlayItem::QuitStream, snap_zh) == "退出串流");
    CHECK(GamepadOverlayController::format_status_footer(snap_zh) == "1280x800 · 90FPS · HEVC HW · 12ms");

    check_all_glyphs_present(GamepadOverlayController::format_title(OverlayLanguage::ZhCN));
    check_all_glyphs_present(GamepadOverlayController::format_footer_hint(OverlayLanguage::ZhCN));
    check_all_glyphs_present(GamepadOverlayController::format_status_footer(snap_zh));
    for (int i = 0; i < GamepadOverlayController::kItemCount; ++i) {
      const auto item = static_cast<GamepadOverlayItem>(i);
      check_all_glyphs_present(GamepadOverlayController::format_item_label(item, snap_zh));
      check_all_glyphs_present(GamepadOverlayController::format_item_subtitle(item, OverlayLanguage::ZhCN));
      check_all_glyphs_present(GamepadOverlayController::format_item_badge(item, snap_zh));
    }
    // Also verify off / unsupported / auto Chinese badges exist in the atlas.
    GamepadOverlaySnapshot snap_variants = snap_zh;
    snap_variants.stats_hud_enabled = false;
    snap_variants.mic_supported = false;
    check_all_glyphs_present(GamepadOverlayController::format_item_badge(GamepadOverlayItem::ToggleStatsHud, snap_variants));
    check_all_glyphs_present(GamepadOverlayController::format_item_badge(GamepadOverlayItem::ToggleMic, snap_variants));
    snap_variants.mic_supported = true;
    snap_variants.mic_muted = false;
    snap_variants.mic_active = false;
    check_all_glyphs_present(GamepadOverlayController::format_item_badge(GamepadOverlayItem::ToggleMic, snap_variants));

    GamepadOverlaySnapshot snap_en = snap_zh;
    snap_en.language = OverlayLanguage::En;
    CHECK(GamepadOverlayController::format_title(OverlayLanguage::En) == "Stream Menu");
    CHECK(GamepadOverlayController::format_item_label(GamepadOverlayItem::ToggleStatsHud, snap_en) == "Performance HUD");
    CHECK(GamepadOverlayController::format_item_badge(GamepadOverlayItem::ToggleStatsHud, snap_en) == "ON");
    CHECK(GamepadOverlayController::format_item_label(GamepadOverlayItem::ToggleMic, snap_en) == "Microphone");
    CHECK(GamepadOverlayController::format_item_badge(GamepadOverlayItem::ToggleMic, snap_en) == "MUTED");
    CHECK(GamepadOverlayController::format_item_label(GamepadOverlayItem::ToggleGamepadMouse, snap_en) == "Gamepad Mouse");
    CHECK(GamepadOverlayController::format_item_label(GamepadOverlayItem::QuitStream, snap_en) == "Quit Stream");

    // Gamepad mouse mode: LS move, RS scroll, A/R2 left click, B/L2 right click, X middle click.
    GamepadMouseState pad_mouse;
    CHECK(!pad_mouse.is_enabled());
    int dx = 0, dy = 0, sv = 0, sh = 0, lc = 0, rc = 0;
    pad_mouse.set_move_stick(32767, 0);
    CHECK(!pad_mouse.step_cursor(0.016f, dx, dy));
    CHECK(!pad_mouse.update_button(SDL_GAMEPAD_BUTTON_SOUTH, true).consumed);

    pad_mouse.set_enabled(true);
    pad_mouse.set_move_stick(3000, -3000);  // inside deadzone
    CHECK(!pad_mouse.step_cursor(0.05f, dx, dy));
    pad_mouse.set_move_stick(32767, -32767);
    CHECK(pad_mouse.step_cursor(0.016f, dx, dy));
    CHECK(dx > 0 && dy < 0);

    // Right stick scrolls: up (-ry) -> positive vertical, right (+rx) -> positive horizontal.
    pad_mouse.set_scroll_stick(32767, -32767);
    CHECK(pad_mouse.step_scroll(0.05f, sv, sh));
    CHECK(sv > 0 && sh > 0);
    pad_mouse.set_scroll_stick(0, 0);

    // A + R2 share left click cleanly (releasing one keeps left button held).
    auto btn_a_down = pad_mouse.update_button(SDL_GAMEPAD_BUTTON_SOUTH, true);
    CHECK(btn_a_down.consumed && btn_a_down.li_button == BUTTON_LEFT && btn_a_down.action == 1);
    CHECK(pad_mouse.left_button_down());
    pad_mouse.update_triggers(0, 120, lc, rc);  // R2 also pressed -> no duplicate press edge
    CHECK(lc == 0 && rc == 0 && pad_mouse.left_button_down());
    auto btn_a_up = pad_mouse.update_button(SDL_GAMEPAD_BUTTON_SOUTH, false);
    CHECK(btn_a_up.consumed && btn_a_up.action == 0 && pad_mouse.left_button_down());
    pad_mouse.update_triggers(0, 70, lc, rc);  // inside hysteresis band -> stays held
    CHECK(lc == 0 && pad_mouse.left_button_down());
    pad_mouse.update_triggers(0, 40, lc, rc);  // released -> emits -1 release
    CHECK(lc == -1 && !pad_mouse.left_button_down());

    // B + L2 share right click cleanly.
    auto btn_b_down = pad_mouse.update_button(SDL_GAMEPAD_BUTTON_EAST, true);
    CHECK(btn_b_down.consumed && btn_b_down.li_button == BUTTON_RIGHT && btn_b_down.action == 1);
    pad_mouse.update_triggers(130, 0, lc, rc);
    CHECK(rc == 0 && pad_mouse.right_button_down());
    pad_mouse.update_button(SDL_GAMEPAD_BUTTON_EAST, false);
    CHECK(pad_mouse.right_button_down());
    pad_mouse.update_triggers(20, 0, lc, rc);
    CHECK(rc == -1 && !pad_mouse.right_button_down());

    // X maps to middle click; disabling clears held states.
    auto btn_x_down = pad_mouse.update_button(SDL_GAMEPAD_BUTTON_WEST, true);
    CHECK(btn_x_down.consumed && btn_x_down.li_button == BUTTON_MIDDLE && btn_x_down.action == 1);
    CHECK(pad_mouse.middle_button_down());
    pad_mouse.set_enabled(false);
    CHECK(!pad_mouse.right_button_down() && !pad_mouse.left_button_down() && !pad_mouse.middle_button_down());

    // Steam Deck / DualSense touchpad-to-mouse state machine.
    GamepadTouchpadMouse tp;
    CHECK(!tp.has_active_touch());

    // 1. Single-finger quick tap -> left click.
    tp.on_touch_down(0, 0, 0.50f, 0.50f, 100000000ULL);
    CHECK(tp.has_active_touch() && tp.max_active_fingers_on_pad() == 1);
    auto tap_up = tp.on_touch_up(0, 0, 0.505f, 0.504f, 180000000ULL);
    CHECK(tap_up.left_click && !tap_up.right_click && !tp.has_active_touch());

    // 2. Single-finger drag -> relative mouse motion, NOT a tap.
    tp.on_touch_down(1, 0, 0.40f, 0.40f, 200000000ULL);
    auto drag = tp.on_touch_motion(1, 0, 0.50f, 0.45f, 250000000ULL);
    CHECK(drag.move_dx > 0 && drag.move_dy > 0);
    auto drag_up = tp.on_touch_up(1, 0, 0.50f, 0.45f, 260000000ULL);
    CHECK(!drag_up.left_click && !drag_up.right_click);

    // 3. Long press (>260ms) -> NOT a tap.
    tp.on_touch_down(0, 0, 0.50f, 0.50f, 300000000ULL);
    auto hold_up = tp.on_touch_up(0, 0, 0.50f, 0.50f, 700000000ULL);
    CHECK(!hold_up.left_click && !hold_up.right_click);

    // 4. Two-finger drag -> smooth high-res scroll.
    tp.on_touch_down(0, 0, 0.40f, 0.50f, 800000000ULL);
    tp.on_touch_down(0, 1, 0.60f, 0.50f, 805000000ULL);
    CHECK(tp.max_active_fingers_on_pad() == 2);
    auto sc = tp.on_touch_motion(0, 0, 0.40f, 0.60f, 850000000ULL);
    CHECK(sc.scroll_v > 0 && sc.move_dx == 0 && sc.move_dy == 0);
    auto sc_up0 = tp.on_touch_up(0, 0, 0.40f, 0.60f, 880000000ULL);
    auto sc_up1 = tp.on_touch_up(0, 1, 0.60f, 0.50f, 890000000ULL);
    CHECK(!sc_up0.left_click && !sc_up0.right_click && !sc_up1.left_click && !sc_up1.right_click);

    // 5. Two-finger quick tap -> right click.
    tp.on_touch_down(0, 0, 0.40f, 0.50f, 1000000000ULL);
    tp.on_touch_down(0, 1, 0.60f, 0.50f, 1010000000ULL);
    auto two_up0 = tp.on_touch_up(0, 0, 0.40f, 0.50f, 1080000000ULL);
    CHECK(!two_up0.right_click);  // waits until both fingers lift
    auto two_up1 = tp.on_touch_up(0, 1, 0.60f, 0.50f, 1090000000ULL);
    CHECK(two_up1.right_click && !two_up1.left_click && !tp.has_active_touch());

    // 6. Reset clears active touches safely.
    tp.on_touch_down(1, 0, 0.50f, 0.50f, 1200000000ULL);
    CHECK(tp.has_active_touch());
    tp.reset();
    CHECK(!tp.has_active_touch() && tp.max_active_fingers_on_pad() == 0);
  }

  /**
   * @brief Verify gamepad type mapping, capability masks, battery, motion conversion, feedback queue, and PS touchpad routing.
   */
  void test_gamepad_types_capabilities_motion_and_touchpad() {
    // 1. SDL_GamepadType -> LI_CTYPE_*
    CHECK(sdl_gamepad_type_to_li(SDL_GAMEPAD_TYPE_PS3) == LI_CTYPE_PS);
    CHECK(sdl_gamepad_type_to_li(SDL_GAMEPAD_TYPE_PS4) == LI_CTYPE_PS);
    CHECK(sdl_gamepad_type_to_li(SDL_GAMEPAD_TYPE_PS5) == LI_CTYPE_PS);
    CHECK(sdl_gamepad_type_to_li(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO) == LI_CTYPE_NINTENDO);
    CHECK(sdl_gamepad_type_to_li(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT) == LI_CTYPE_NINTENDO);
    CHECK(sdl_gamepad_type_to_li(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT) == LI_CTYPE_NINTENDO);
    CHECK(sdl_gamepad_type_to_li(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR) == LI_CTYPE_NINTENDO);
    CHECK(sdl_gamepad_type_to_li(SDL_GAMEPAD_TYPE_XBOX360) == LI_CTYPE_XBOX);
    CHECK(sdl_gamepad_type_to_li(SDL_GAMEPAD_TYPE_XBOXONE) == LI_CTYPE_XBOX);
    CHECK(sdl_gamepad_type_to_li(SDL_GAMEPAD_TYPE_STANDARD) == LI_CTYPE_XBOX);
    CHECK(sdl_gamepad_type_to_li(SDL_GAMEPAD_TYPE_UNKNOWN) == LI_CTYPE_XBOX);
    CHECK(std::string(li_gamepad_type_label(LI_CTYPE_PS)) == "ps");
    CHECK(std::string(li_gamepad_type_label(LI_CTYPE_NINTENDO)) == "nintendo");
    CHECK(std::string(li_gamepad_type_label(LI_CTYPE_XBOX)) == "xbox");

    // 2. Capability bitmask builder
    {
      // PS5 DualSense: analog triggers, rumble, accel, gyro, touchpad, RGB LED, battery
      GamepadCapabilityInputs ps5_in;
      ps5_in.sdl_type = SDL_GAMEPAD_TYPE_PS5;
      ps5_in.has_left_trigger_axis = true;
      ps5_in.has_right_trigger_axis = true;
      ps5_in.has_rumble = true;
      ps5_in.has_accel = true;
      ps5_in.has_gyro = true;
      ps5_in.num_touchpads = 1;
      ps5_in.has_rgb_led = true;
      ps5_in.power_state = SDL_POWERSTATE_ON_BATTERY;
      const GamepadMetadata ps5 = compute_gamepad_metadata(ps5_in);
      CHECK(ps5.li_type == LI_CTYPE_PS);
      CHECK(ps5.has_accel && ps5.has_gyro && ps5.has_touchpad && ps5.has_rgb_led && ps5.has_battery);
      CHECK(ps5.capabilities == (LI_CCAP_ANALOG_TRIGGERS | LI_CCAP_RUMBLE | LI_CCAP_ACCEL | LI_CCAP_GYRO | LI_CCAP_TOUCHPAD | LI_CCAP_RGB_LED | LI_CCAP_BATTERY_STATE));

      // Xbox One/Series: analog triggers, rumble, trigger rumble, no gyro/touchpad/LED
      GamepadCapabilityInputs xbox_in;
      xbox_in.sdl_type = SDL_GAMEPAD_TYPE_XBOXONE;
      xbox_in.has_left_trigger_axis = true;
      xbox_in.has_right_trigger_axis = true;
      xbox_in.has_rumble = true;
      xbox_in.has_trigger_rumble = true;
      xbox_in.power_state = SDL_POWERSTATE_NO_BATTERY;
      const GamepadMetadata xbox = compute_gamepad_metadata(xbox_in);
      CHECK(xbox.li_type == LI_CTYPE_XBOX);
      CHECK(!xbox.has_accel && !xbox.has_gyro && !xbox.has_touchpad && !xbox.has_rgb_led && xbox.has_battery);
      CHECK(xbox.capabilities == (LI_CCAP_ANALOG_TRIGGERS | LI_CCAP_RUMBLE | LI_CCAP_TRIGGER_RUMBLE | LI_CCAP_BATTERY_STATE));

      // Switch Pro: digital triggers must NOT advertise LI_CCAP_ANALOG_TRIGGERS even if SDL reports trigger axes
      GamepadCapabilityInputs sw_in;
      sw_in.sdl_type = SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO;
      sw_in.has_left_trigger_axis = true;
      sw_in.has_right_trigger_axis = true;
      sw_in.has_rumble = true;
      sw_in.has_accel = true;
      sw_in.has_gyro = true;
      sw_in.power_state = SDL_POWERSTATE_CHARGING;
      const GamepadMetadata sw = compute_gamepad_metadata(sw_in);
      CHECK(sw.li_type == LI_CTYPE_NINTENDO);
      CHECK((sw.capabilities & LI_CCAP_ANALOG_TRIGGERS) == 0);
      CHECK(sw.capabilities == (LI_CCAP_RUMBLE | LI_CCAP_ACCEL | LI_CCAP_GYRO | LI_CCAP_BATTERY_STATE));

      // Non-PS controller with touchpads (e.g. Steam Deck) MUST NOT advertise LI_CCAP_TOUCHPAD
      GamepadCapabilityInputs deck_in;
      deck_in.sdl_type = SDL_GAMEPAD_TYPE_STANDARD;
      deck_in.has_left_trigger_axis = true;
      deck_in.has_right_trigger_axis = true;
      deck_in.has_rumble = true;
      deck_in.has_accel = true;
      deck_in.has_gyro = true;
      deck_in.num_touchpads = 2;
      deck_in.power_state = SDL_POWERSTATE_UNKNOWN;
      const GamepadMetadata deck = compute_gamepad_metadata(deck_in);
      CHECK(deck.li_type == LI_CTYPE_XBOX);
      CHECK(!deck.has_touchpad);
      CHECK((deck.capabilities & LI_CCAP_TOUCHPAD) == 0);
      CHECK(!deck.has_battery);
      CHECK((deck.capabilities & LI_CCAP_BATTERY_STATE) == 0);
#if SDL_VERSION_ATLEAST(3, 4, 0)
      deck_in.sdl_type = SDL_GAMEPAD_TYPE_STEAM;
      const GamepadMetadata steam_deck = compute_gamepad_metadata(deck_in);
      CHECK(steam_deck.li_type == LI_CTYPE_XBOX);
      CHECK(!steam_deck.has_touchpad);
      CHECK((steam_deck.capabilities & LI_CCAP_TOUCHPAD) == 0);
#endif
    }

    // 3. Supported button flags builder
    {
      CHECK(compute_supported_button_flags(nullptr) == 0);
      const uint32_t subset = compute_supported_button_flags([](SDL_GamepadButton b) {
        return b == SDL_GAMEPAD_BUTTON_SOUTH ||
               b == SDL_GAMEPAD_BUTTON_NORTH ||
               b == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER ||
               b == SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1 ||
               b == SDL_GAMEPAD_BUTTON_LEFT_PADDLE2 ||
               b == SDL_GAMEPAD_BUTTON_MISC1 ||
               b == SDL_GAMEPAD_BUTTON_TOUCHPAD;
      });
      CHECK(subset == (A_FLAG | Y_FLAG | LB_FLAG | PADDLE1_FLAG | PADDLE4_FLAG | MISC_FLAG | TOUCHPAD_FLAG));
    }

    // 4. Battery state conversion & percentage clamping
    {
      const auto discharging = sdl_power_state_to_li_battery(SDL_POWERSTATE_ON_BATTERY, 73);
      CHECK(discharging.state == LI_BATTERY_STATE_DISCHARGING && discharging.percentage == 73);
      const auto charging = sdl_power_state_to_li_battery(SDL_POWERSTATE_CHARGING, 105);
      CHECK(charging.state == LI_BATTERY_STATE_CHARGING && charging.percentage == LI_BATTERY_PERCENTAGE_UNKNOWN);
      const auto charged = sdl_power_state_to_li_battery(SDL_POWERSTATE_CHARGED, 100);
      CHECK(charged.state == LI_BATTERY_STATE_FULL && charged.percentage == 100);
      const auto none = sdl_power_state_to_li_battery(SDL_POWERSTATE_NO_BATTERY, -1);
      CHECK(none.state == LI_BATTERY_STATE_NOT_PRESENT && none.percentage == LI_BATTERY_PERCENTAGE_UNKNOWN);
      const auto err = sdl_power_state_to_li_battery(SDL_POWERSTATE_ERROR, 50);
      CHECK(err.state == LI_BATTERY_STATE_UNKNOWN && err.percentage == 50);
    }

    // 5. Gyro rad/s -> deg/s and Accel m/s^2 conversion + NaN/Inf safety
    {
      constexpr float kPi = 3.14159265358979323846f;
      uint8_t mtype = 0;
      MotionVector3 vec {};

      CHECK(convert_sdl_sensor_to_li_motion(SDL_SENSOR_GYRO, kPi, -kPi * 0.5f, 0.0f, mtype, vec));
      CHECK(mtype == LI_MOTION_TYPE_GYRO);
      CHECK(std::abs(vec.x - 180.0f) < 0.001f);
      CHECK(std::abs(vec.y - (-90.0f)) < 0.001f);
      CHECK(std::abs(vec.z) < 0.001f);

      CHECK(convert_sdl_sensor_to_li_motion(SDL_SENSOR_ACCEL, -1.25f, 9.80665f, 0.5f, mtype, vec));
      CHECK(mtype == LI_MOTION_TYPE_ACCEL);
      CHECK(std::abs(vec.x - (-1.25f)) < 0.0001f);
      CHECK(std::abs(vec.y - 9.80665f) < 0.0001f);
      CHECK(std::abs(vec.z - 0.5f) < 0.0001f);

      const float nan_val = std::numeric_limits<float>::quiet_NaN();
      const float inf_val = std::numeric_limits<float>::infinity();
      CHECK(!convert_sdl_sensor_to_li_motion(SDL_SENSOR_GYRO, nan_val, 0.0f, 0.0f, mtype, vec));
      CHECK(!convert_sdl_sensor_to_li_motion(SDL_SENSOR_ACCEL, 0.0f, inf_val, 0.0f, mtype, vec));
      CHECK(!convert_sdl_sensor_to_li_motion(SDL_SENSOR_UNKNOWN, 1.0f, 2.0f, 3.0f, mtype, vec));
    }

    // 6. Motion & LED feedback queue dispatch and reconnect retention
    {
      GamepadFeedbackQueue q;
      CHECK(!q.set_motion_request(16, LI_MOTION_TYPE_GYRO, 100));
      CHECK(!q.set_motion_request(0, 99, 100));
      CHECK(!q.set_led_request(16, 1, 2, 3));

      CHECK(q.set_motion_request(0, LI_MOTION_TYPE_GYRO, 100));
      CHECK(q.set_motion_request(0, LI_MOTION_TYPE_ACCEL, 50));
      CHECK(q.set_led_request(0, 10, 20, 30));
      CHECK(q.set_led_request(0, 40, 50, 60));  // coalesces to latest RGB
      CHECK(q.desired_gyro_enabled(0) && q.desired_accel_enabled(0));

      const auto pending1 = q.take_pending(0);
      CHECK(pending1.has_gyro_update && pending1.gyro_rate_hz == 100);
      CHECK(pending1.has_accel_update && pending1.accel_rate_hz == 50);
      CHECK(pending1.has_led_update && pending1.led_r == 40 && pending1.led_g == 50 && pending1.led_b == 60);

      // Subsequent take_pending is empty until another host request arrives.
      const auto empty_pending = q.take_pending(0);
      CHECK(!empty_pending.has_gyro_update && !empty_pending.has_accel_update && !empty_pending.has_led_update);

      // Reconnect arrival consumes full desired state cleanly.
      const auto arrival = q.consume_desired_for_arrival(0);
      CHECK(arrival.has_gyro_update && arrival.gyro_rate_hz == 100);
      CHECK(arrival.has_accel_update && arrival.accel_rate_hz == 50);
      CHECK(arrival.has_led_update && arrival.led_r == 40 && arrival.led_g == 50 && arrival.led_b == 60);

      // Disable gyro only; accel remains enabled.
      CHECK(q.set_motion_request(0, LI_MOTION_TYPE_GYRO, 0));
      CHECK(!q.desired_gyro_enabled(0) && q.desired_accel_enabled(0));
      const auto disable_gyro = q.take_pending(0);
      CHECK(disable_gyro.has_gyro_update && disable_gyro.gyro_rate_hz == 0);
      CHECK(!disable_gyro.has_accel_update);

      q.reset_all();
      CHECK(!q.desired_gyro_enabled(0) && !q.desired_accel_enabled(0));
    }

    // 6b. DualSense adaptive trigger metadata, DS5EffectsState_t packing, and queue coalescing
    {
      GamepadCapabilityInputs ps5_in;
      ps5_in.sdl_type = SDL_GAMEPAD_TYPE_PS5;
      CHECK(compute_gamepad_metadata(ps5_in).has_adaptive_triggers);

      GamepadCapabilityInputs ps4_in;
      ps4_in.sdl_type = SDL_GAMEPAD_TYPE_PS4;
      CHECK(!compute_gamepad_metadata(ps4_in).has_adaptive_triggers);

      GamepadCapabilityInputs xbox_in;
      xbox_in.sdl_type = SDL_GAMEPAD_TYPE_XBOXONE;
      CHECK(!compute_gamepad_metadata(xbox_in).has_adaptive_triggers);

      // Verify DS5EffectsState_t packing: right trigger at [10..20], left trigger at [21..31],
      // and rumble/LED flags untouched.
      const std::array<uint8_t, 10> left_p {0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A};
      const std::array<uint8_t, 10> right_p {0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A};
      std::array<uint8_t, kDualSenseEffectsStateSize> effect {};

      CHECK(!build_dualsense_adaptive_trigger_effect(0x00, 0x25, 0x26, left_p.data(), right_p.data(), effect));
      CHECK(!build_dualsense_adaptive_trigger_effect(0xF3, 0x25, 0x26, left_p.data(), right_p.data(), effect));

      // Left-only update (0x08 -> bytes [21..31], right bytes stay 0)
      CHECK(build_dualsense_adaptive_trigger_effect(
        static_cast<uint8_t>(kDualSenseTriggerFlagLeft | 0xF0),
        0x25,
        0x26,
        left_p.data(),
        right_p.data(),
        effect
      ));
      CHECK(effect[0] == kDualSenseTriggerFlagLeft);
      CHECK(effect[1] == 0 && effect[2] == 0 && effect[3] == 0);
      CHECK(effect[10] == 0 && effect[11] == 0);
      CHECK(effect[21] == 0x25);
      for (std::size_t idx = 0; idx < left_p.size(); ++idx) {
        CHECK(effect[22 + idx] == left_p[idx]);
      }

      // Right-only update (0x04 -> bytes [10..20], left bytes stay 0)
      CHECK(build_dualsense_adaptive_trigger_effect(
        kDualSenseTriggerFlagRight,
        0x25,
        0x26,
        left_p.data(),
        right_p.data(),
        effect
      ));
      CHECK(effect[0] == kDualSenseTriggerFlagRight);
      CHECK(effect[10] == 0x26);
      for (std::size_t idx = 0; idx < right_p.size(); ++idx) {
        CHECK(effect[11 + idx] == right_p[idx]);
      }
      CHECK(effect[21] == 0 && effect[22] == 0);

      // Both triggers + reset helper
      CHECK(build_dualsense_adaptive_trigger_effect(
        static_cast<uint8_t>(kDualSenseTriggerFlagLeft | kDualSenseTriggerFlagRight),
        0x21,
        0x22,
        left_p.data(),
        right_p.data(),
        effect
      ));
      CHECK(effect[0] == 0x0C);
      CHECK(effect[10] == 0x22 && effect[11] == 0x21 && effect[20] == 0x2A);
      CHECK(effect[21] == 0x21 && effect[22] == 0x11 && effect[31] == 0x1A);
      CHECK(effect[1] == 0 && effect[44] == 0 && effect[45] == 0 && effect[46] == 0);

      const auto reset = build_dualsense_adaptive_trigger_reset_effect();
      CHECK(reset[0] == 0x0C);
      CHECK(reset[10] == kDualSenseTriggerModeOff && reset[11] == 0);
      CHECK(reset[21] == kDualSenseTriggerModeOff && reset[22] == 0);
      CHECK(reset[1] == 0 && reset[2] == 0 && reset[3] == 0);

      // Feedback queue per-side coalescing and arrival replay
      GamepadFeedbackQueue q;
      CHECK(!q.set_adaptive_triggers_request(16, 0x0C, 0x25, 0x26, left_p.data(), right_p.data()));
      CHECK(!q.set_adaptive_triggers_request(0, 0x00, 0x25, 0x26, left_p.data(), right_p.data()));

      CHECK(q.set_adaptive_triggers_request(0, kDualSenseTriggerFlagLeft, 0x25, 0x00, left_p.data(), nullptr));
      CHECK(q.set_adaptive_triggers_request(0, kDualSenseTriggerFlagRight, 0x00, 0x26, nullptr, right_p.data()));

      const auto coalesced = q.take_pending(0);
      CHECK(coalesced.adaptive_trigger_flags == 0x0C);
      CHECK(coalesced.adaptive_trigger_left_type == 0x25 && coalesced.adaptive_trigger_left_params == left_p);
      CHECK(coalesced.adaptive_trigger_right_type == 0x26 && coalesced.adaptive_trigger_right_params == right_p);

      const auto empty_after = q.take_pending(0);
      CHECK(empty_after.adaptive_trigger_flags == 0);

      const auto arrival = q.consume_desired_for_arrival(0);
      CHECK(arrival.adaptive_trigger_flags == 0x0C);
      CHECK(arrival.adaptive_trigger_left_type == 0x25 && arrival.adaptive_trigger_left_params == left_p);
      CHECK(arrival.adaptive_trigger_right_type == 0x26 && arrival.adaptive_trigger_right_params == right_p);

      q.reset_all();
      const auto after_reset = q.consume_desired_for_arrival(0);
      CHECK(after_reset.adaptive_trigger_flags == 0);
    }

    // 7. Native PS touchpad vs local touchpad_mouse_ routing + pointerId uniqueness + clamping
    {
      CHECK(should_use_native_ps_touchpad(LI_CTYPE_PS, true, false, false, true));
      CHECK(!should_use_native_ps_touchpad(LI_CTYPE_PS, false, false, false, true));
      CHECK(!should_use_native_ps_touchpad(LI_CTYPE_PS, true, true, false, true));  // gamepad mouse ON
      CHECK(!should_use_native_ps_touchpad(LI_CTYPE_PS, true, false, true, true));  // overlay open
      CHECK(!should_use_native_ps_touchpad(LI_CTYPE_PS, true, false, false, false));  // not streaming
      CHECK(!should_use_native_ps_touchpad(LI_CTYPE_XBOX, true, false, false, true));  // non-PS
      CHECK(!should_use_native_ps_touchpad(LI_CTYPE_NINTENDO, true, false, false, true));  // non-PS

      const uint32_t p00 = make_controller_touch_pointer_id(0, 0, 0);
      const uint32_t p01 = make_controller_touch_pointer_id(0, 0, 1);
      const uint32_t p10 = make_controller_touch_pointer_id(1, 0, 0);
      const uint32_t p_pad1 = make_controller_touch_pointer_id(0, 1, 0);
      CHECK(p00 != p01 && p00 != p10 && p00 != p_pad1 && p01 != p10);

      CHECK(clamp_touch_unit(-0.5f) == 0.0f);
      CHECK(clamp_touch_unit(0.42f) == 0.42f);
      CHECK(clamp_touch_unit(1.7f) == 1.0f);
      CHECK(clamp_touch_unit(std::numeric_limits<float>::quiet_NaN()) == 0.0f);
      CHECK(clamp_touch_unit(std::numeric_limits<float>::infinity()) == 0.0f);
    }
  }

  /**
   * @brief Verify Alt+F4 and fullscreen Alt+Tab SDL3 hints follow captureSystemKeys state cleanly.
   */
  void test_system_key_capture_hints() {
    SDL_Environment *sdl_env = SDL_GetEnvironment();
    const auto save_env = [&](const char *name) {
      const char *raw = SDL_GetEnvironmentVariable(sdl_env, name);
      return std::pair<bool, std::string>(raw != nullptr, raw != nullptr ? raw : "");
    };
    const auto restore_env_and_hint = [&](const char *name, const std::pair<bool, std::string> &saved) {
      if (saved.first) {
        SDL_SetEnvironmentVariable(sdl_env, name, saved.second.c_str(), true);
      } else {
        SDL_UnsetEnvironmentVariable(sdl_env, name);
      }
      SDL_ResetHint(name);
    };

    const auto saved_alt_f4 = save_env(SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4);
    const auto saved_alt_tab = save_env(SDL_HINT_ALLOW_ALT_TAB_WHILE_GRABBED);

    const auto check_hints = [](const char *expected) {
      const char *alt_f4 = SDL_GetHint(SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4);
      const char *alt_tab = SDL_GetHint(SDL_HINT_ALLOW_ALT_TAB_WHILE_GRABBED);
      CHECK(alt_f4 != nullptr && std::strcmp(alt_f4, expected) == 0);
      CHECK(alt_tab != nullptr && std::strcmp(alt_tab, expected) == 0);
    };

    SDL_UnsetEnvironmentVariable(sdl_env, SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4);
    SDL_UnsetEnvironmentVariable(sdl_env, SDL_HINT_ALLOW_ALT_TAB_WHILE_GRABBED);
    SDL_ResetHint(SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4);
    SDL_ResetHint(SDL_HINT_ALLOW_ALT_TAB_WHILE_GRABBED);

    apply_system_key_capture_hints(true);
    check_hints("0");

    apply_system_key_capture_hints(false);
    check_hints("1");

    // Verify dynamic toggling true -> false -> true updates both hints reliably.
    apply_system_key_capture_hints(true);
    check_hints("0");
    apply_system_key_capture_hints(false);
    check_hints("1");
    apply_system_key_capture_hints(true);
    check_hints("0");

    // Verify explicit override still updates both hints even if environment variables are set.
    SDL_SetEnvironmentVariable(sdl_env, SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4, "1", true);
    SDL_SetEnvironmentVariable(sdl_env, SDL_HINT_ALLOW_ALT_TAB_WHILE_GRABBED, "1", true);
    apply_system_key_capture_hints(true);
    check_hints("0");
    apply_system_key_capture_hints(false);
    check_hints("1");

    restore_env_and_hint(SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4, saved_alt_f4);
    restore_env_and_hint(SDL_HINT_ALLOW_ALT_TAB_WHILE_GRABBED, saved_alt_tab);
  }

}  // namespace

/**
 * @brief Run all sidelantern-player C++ unit tests.
 *
 * @return `0` if every test passes, `1` otherwise.
 */
int main() {
#if !defined(_WIN32)
  std::signal(SIGPIPE, SIG_IGN);
#endif
  test_decode_hex_key_16();
  test_parse_ipc_commands();
  test_event_serialization();
  test_cli_options();
  test_stream_configuration();
  test_input_mapping_and_layout();
  test_player_app_headless_ipc();
  test_video_decoder_setup();
  test_video_decoder_recovery();
  test_stats_overlay();
  test_stats_overlay_cache();
  test_macos_key_capture_logic();
  test_mic_forwarding_and_ducking();
  test_metal_zero_copy_and_colorspace();
  test_macos_present_gate();
  test_windows_d3d11_zero_copy_helpers();
  test_windows_d3d11_teardown_order();
  test_linux_vaapi_zero_copy_helpers();
  test_renderer_candidate_plan();
  test_gamepad_overlay_and_chords();
  test_gamepad_types_capabilities_motion_and_touchpad();
  test_system_key_capture_hints();

  if (g_failures == 0) {
    std::cout << "All sidelantern-player unit tests passed.\n";
    return 0;
  }
  std::cerr << g_failures << " sidelantern-player unit test assertion(s) failed.\n";
  return 1;
}
