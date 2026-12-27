/**
 * @file tests/unit/test_rtsp.cpp
 * @brief Verify RTSP response handlers through their common dispatcher signature.
 */

// local includes
// Include before test helpers so transitive atomic includes cannot hide C++ templates inside C linkage.
#include <src/compat/moonlight.h>

// test includes
#include "../tests_common.h"

// standard includes
#include <array>
#include <string>
#include <utility>
#include <vector>

// lib includes
#include <boost/asio.hpp>
extern "C" {
#include <moonlight-common-c/src/Rtsp.h>
}

// local includes
#include <src/audio.h>
#include <src/display_device.h>
#include <src/rtsp.h>

/**
 * @brief The Moonlight compatibility header can be included first before using the C RTSP parser.
 */
TEST(RtspHeaderTest, MoonlightCompatibilityHeaderCanPrecedeRtspParser) {
  char request[] = "OPTIONS rtsp://localhost RTSP/1.0\r\nCSeq: 42\r\n\r\n";
  RTSP_MESSAGE message {};
  ASSERT_EQ(parseRtspMessage(&message, request, sizeof(request) - 1), RTSP_ERROR_SUCCESS);
  const auto cleanup = util::fail_guard([&message]() {
    freeMessage(&message);
  });

  EXPECT_EQ(message.type, TYPE_REQUEST);
  EXPECT_EQ(message.sequenceNumber, 42);
  EXPECT_STREQ(message.message.request.command, "OPTIONS");
}

/**
 * @brief Const RTSP wire headers decode network-order lengths independently of encryption flags.
 */
TEST(RtspHeaderTest, ConstAccessorsPreserveTheSerializedHeader) {
  using rtsp_stream::encrypted_rtsp_header_t;
  for (const auto length : {0U, 1U, 0x7fffffffU}) {
    for (const bool encrypted : {false, true}) {
      const auto flags = encrypted ? encrypted_rtsp_header_t::ENCRYPTED_MESSAGE_TYPE_BIT : 0U;
      const encrypted_rtsp_header_t header {util::endian::big(length | flags), 0, {}};
      EXPECT_EQ(header.payload_length(), length);
      EXPECT_EQ(header.is_encrypted(), encrypted);
      EXPECT_EQ(header.typeAndLength, util::endian::big(length | flags));
    }
  }
}

namespace rtsp_stream {
  class rtsp_server_t;

  /**
   * @brief Release a parsed RTSP message and its allocation.
   * @param message Message to release.
   */
  void free_msg(PRTSP_MESSAGE message);

  /**
   * @brief Owning RTSP message type used by the dispatcher.
   */
  using msg_t = util::safe_ptr<RTSP_MESSAGE, &free_msg>;

  /**
   * @brief Respond to OPTIONS through the common dispatcher signature.
   * @param sock Connected client socket.
   * @param session Launch session.
   * @param req Request to handle.
   */
  void cmd_option(rtsp_server_t *, boost::asio::ip::tcp::socket &sock, launch_session_t &session, msg_t &&req);

  /**
   * @brief Respond to DESCRIBE through the common dispatcher signature.
   * @param sock Connected client socket.
   * @param session Launch session.
   * @param req Request to handle.
   */
  void cmd_describe(rtsp_server_t *, boost::asio::ip::tcp::socket &sock, launch_session_t &session, msg_t &&req);

  /**
   * @brief Respond to PLAY through the common dispatcher signature.
   * @param sock Connected client socket.
   * @param session Launch session.
   * @param req Request to handle.
   */
  void cmd_play(rtsp_server_t *, boost::asio::ip::tcp::socket &sock, launch_session_t &session, msg_t &&req);
}  // namespace rtsp_stream

/**
 * @brief All three handlers respond with the request's sequence even without a server instance.
 */
TEST(RtspResponseTest, CommonDispatcherPreservesResponsesWithoutServerContext) {
  using boost::asio::ip::tcp;
  const std::array handlers {
    &rtsp_stream::cmd_option,
    &rtsp_stream::cmd_describe,
    &rtsp_stream::cmd_play,
  };

  for (const auto handler : handlers) {
    boost::asio::io_context io;
    tcp::acceptor acceptor {io, {boost::asio::ip::address_v4::loopback(), 0}};
    tcp::socket client {io};
    client.connect(acceptor.local_endpoint());
    auto server_socket = acceptor.accept();

    rtsp_stream::launch_session_t session {};
    rtsp_stream::msg_t request {new RTSP_MESSAGE {}};
    request->sequenceNumber = 42;
    handler(nullptr, server_socket, session, std::move(request));
    server_socket.shutdown(tcp::socket::shutdown_send);

    std::string response;
    boost::system::error_code read_error;
    boost::asio::read(client, boost::asio::dynamic_buffer(response), read_error);
    ASSERT_EQ(read_error, boost::asio::error::eof);
    EXPECT_TRUE(response.starts_with("RTSP/1.0 200 OK\r\n"));
    EXPECT_NE(response.find("CSeq: 42\r\n"), std::string::npos);

    if (handler == &rtsp_stream::cmd_describe) {
      EXPECT_NE(response.find("a=x-ss-general.featureFlags:"), std::string::npos);
      EXPECT_NE(response.find("a=x-ss-general.encryptionSupported:"), std::string::npos);
      EXPECT_NE(response.find("a=fmtp:97 surround-params="), std::string::npos);
    } else {
      EXPECT_TRUE(response.ends_with("\r\n\r\n"));
    }
  }
}

/**
 * @brief Surround mappings compensate for the client swap over the channels of each layout, so every
 * speaker lands on its own position once the client applies its rotation.
 */
TEST(RtspDescribeTest, SurroundParamsCompensateClientRotationForEveryStreamConfig) {
  using boost::asio::ip::tcp;

  boost::asio::io_context io;
  tcp::acceptor acceptor {io, {boost::asio::ip::address_v4::loopback(), 0}};
  tcp::socket client {io};
  client.connect(acceptor.local_endpoint());
  auto server_socket = acceptor.accept();

  rtsp_stream::launch_session_t session {};
  rtsp_stream::msg_t request {new RTSP_MESSAGE {}};
  rtsp_stream::cmd_describe(nullptr, server_socket, session, std::move(request));
  server_socket.shutdown(tcp::socket::shutdown_send);

  std::string response;
  boost::system::error_code read_error;
  boost::asio::read(client, boost::asio::dynamic_buffer(response), read_error);
  ASSERT_EQ(read_error, boost::asio::error::eof);

  const std::string params_prefix = "a=fmtp:97 surround-params=";
  std::vector<std::string> advertised;
  for (auto start = response.find(params_prefix); start != std::string::npos;
       start = response.find(params_prefix, start + params_prefix.size())) {
    const auto end = response.find('\n', start);
    advertised.push_back(response.substr(start + params_prefix.size(), end - start - params_prefix.size()));
  }

  // moonlight-common-c moves the last speaker of a surround layout to index 3 and shifts the rest up,
  // so the compensation must cover the channels of the layout being advertised rather than a fixed range.
  const std::vector<std::pair<int, std::string>> expected {
    {audio::STEREO, "21101"},
    {audio::HIGH_STEREO, "21101"},
    {audio::SURROUND51, "642012453"},
    {audio::HIGH_SURROUND51, "660012345"},
    {audio::SURROUND71, "85301245673"},
    {audio::HIGH_SURROUND71, "88001234567"},
  };

  ASSERT_EQ(advertised.size(), expected.size());
  for (std::size_t x = 0; x < expected.size(); ++x) {
    EXPECT_EQ(advertised[x], expected[x].second) << "stream config " << expected[x].first;
  }
}

TEST(RtspPacketsizeTest, ClampsOverlayToMtuSafeCeilingWithoutLoweringSmallerLimits) {
  using rtsp_stream::DEFAULT_OVERLAY_MAX_PACKETSIZE;
  using rtsp_stream::TAILSCALE_MAX_PACKETSIZE;
  using rtsp_stream::test_support::clamp_packetsize;

  EXPECT_EQ(TAILSCALE_MAX_PACKETSIZE, DEFAULT_OVERLAY_MAX_PACKETSIZE);
  // Stock Moonlight clients (`via_overlay == false`) preserve their announced packetSize untouched
  // so server and client FEC shard sizes remain strictly matched across LAN, WAN, and external overlays.
  EXPECT_EQ(clamp_packetsize(1392, 0, false), 1392);
  EXPECT_EQ(clamp_packetsize(1184, 0, false), 1184);
  EXPECT_EQ(clamp_packetsize(1024, 0, false), 1024);
  EXPECT_EQ(clamp_packetsize(1392, 1000, false), 1000);
  // Controlled embedded overlay proxy sessions (`via_overlay == true`) clamp to overlay_max_packetsize.
  EXPECT_EQ(clamp_packetsize(1392, 0, true), DEFAULT_OVERLAY_MAX_PACKETSIZE);
  EXPECT_EQ(clamp_packetsize(1024, 0, true), 1024);
  EXPECT_EQ(clamp_packetsize(1392, 1000, true), 1000);
  EXPECT_EQ(clamp_packetsize(1392, 1300, true), DEFAULT_OVERLAY_MAX_PACKETSIZE);
  EXPECT_EQ(clamp_packetsize(1392, 0, true, 1200), 1200);
  EXPECT_EQ(clamp_packetsize(1392, 0, true, 0), DEFAULT_OVERLAY_MAX_PACKETSIZE);
}

TEST(RtspLifecycleTest, TerminateSessionsClearsPendingLaunchAndReleasesDisplayClaim) {
  auto claim = display_device::prepare_stream_display(
    display_device::stream_mode_e::primary,
    display_device::stream_display_t {.device_id = "primary-test", .display_name = "primary-test"}
  );
  ASSERT_TRUE(claim);
  EXPECT_TRUE(display_device::stream_display_claimed());

  auto ticket = std::make_shared<rtsp_stream::launch_session_t>();
  ticket->id = 4242;
  ticket->unique_id = "rtsp-terminate-test";
  ticket->display_claim = std::move(claim);
  rtsp_stream::launch_session_raise(std::move(ticket));
  ASSERT_TRUE(rtsp_stream::test_support::pending_launch());

  rtsp_stream::terminate_sessions();
  EXPECT_FALSE(rtsp_stream::test_support::pending_launch());
  EXPECT_FALSE(display_device::stream_display_claimed());
}

TEST(RtspLifecycleTest, ConcurrentPendingLaunchesDoNotCollideAndTargetedTakeoverPreservesExtend) {
  auto cleanup = util::fail_guard([] {
    rtsp_stream::terminate_sessions();
  });

  auto ticket_a = std::make_shared<rtsp_stream::launch_session_t>();
  ticket_a->id = 5101;
  ticket_a->unique_id = "client-a";
  ticket_a->client_uuid = "uuid-a";
  ticket_a->client_name = "Alice iPad";
  ticket_a->stream_mode = "extend";
  ticket_a->client_address = "127.0.0.1";

  auto ticket_b = std::make_shared<rtsp_stream::launch_session_t>();
  ticket_b->id = 5102;
  ticket_b->unique_id = "client-b";
  ticket_b->client_uuid = "uuid-b";
  ticket_b->client_name = "Bob Phone";
  ticket_b->stream_mode = "primary";
  ticket_b->client_address = "127.0.0.2";

  rtsp_stream::launch_session_raise(ticket_a);
  rtsp_stream::launch_session_raise(ticket_b);
  EXPECT_EQ(rtsp_stream::test_support::pending_launch_count(), 2u);

  const auto summary_before = rtsp_stream::active_session_summary();
  EXPECT_TRUE(summary_before.primary_active);
  EXPECT_EQ(summary_before.primary_viewers, "Bob Phone");
  EXPECT_FALSE(summary_before.exclusive_secondary_active);

  // Targeted takeover clears only primary ticket(s), leaving extend ticket intact.
  EXPECT_EQ(rtsp_stream::terminate_primary_sessions(), 1u);
  EXPECT_EQ(rtsp_stream::test_support::pending_launch_count(), 1u);
  const auto remaining = rtsp_stream::test_support::pending_launch();
  ASSERT_TRUE(remaining);
  EXPECT_EQ(remaining->id, 5101u);

  const auto summary_after = rtsp_stream::active_session_summary();
  EXPECT_FALSE(summary_after.primary_active);
  EXPECT_TRUE(summary_after.primary_viewers.empty());
  EXPECT_FALSE(summary_after.exclusive_secondary_active);

  rtsp_stream::launch_session_clear(5101);
  EXPECT_EQ(rtsp_stream::test_support::pending_launch_count(), 0u);
}

TEST(RtspLifecycleTest, PrimaryAndSecondaryCaptureQueriesAndTargetedSecondaryTakeover) {
  auto cleanup = util::fail_guard([] {
    rtsp_stream::terminate_sessions();
  });

  auto ext_claim = std::make_shared<platf::deinit_t>();
  auto sec_claim = std::make_shared<platf::deinit_t>();
  auto pri_claim = std::make_shared<platf::deinit_t>();

  auto ext_ticket = std::make_shared<rtsp_stream::launch_session_t>();
  ext_ticket->id = 5301;
  ext_ticket->client_uuid = "uuid-ext";
  ext_ticket->client_name = "Extend Tablet";
  ext_ticket->stream_mode = "extend";
  ext_ticket->required_display_id = "vdd:ext";
  ext_ticket->display_claim = ext_claim;
  rtsp_stream::launch_session_raise(ext_ticket);

  // When only extend is active, primary and secondary capture lookups must return nullopt (never extend).
  EXPECT_FALSE(rtsp_stream::current_primary_capture_display().has_value());
  EXPECT_FALSE(rtsp_stream::current_secondary_capture_display().has_value());

  auto sec_ticket = std::make_shared<rtsp_stream::launch_session_t>();
  sec_ticket->id = 5302;
  sec_ticket->client_uuid = "uuid-sec";
  sec_ticket->client_name = "Secondary Phone";
  sec_ticket->stream_mode = "secondary";
  sec_ticket->required_display_id = "vdd:sec";
  sec_ticket->display_claim = sec_claim;
  rtsp_stream::launch_session_raise(sec_ticket);

  const auto sec_summary = rtsp_stream::active_session_summary();
  EXPECT_TRUE(sec_summary.secondary_active);
  EXPECT_TRUE(sec_summary.exclusive_secondary_active);
  EXPECT_EQ(sec_summary.secondary_viewers, "Secondary Phone");
  const auto sec_capture = rtsp_stream::current_secondary_capture_display();
  ASSERT_TRUE(sec_capture);
  EXPECT_EQ(sec_capture->required_display_id, "vdd:sec");
  EXPECT_EQ(sec_capture->display_claim, sec_claim);

  // Targeted secondary takeover terminates only secondary tickets, leaving extend intact.
  EXPECT_EQ(rtsp_stream::terminate_secondary_sessions(), 1u);
  EXPECT_EQ(rtsp_stream::test_support::pending_launch_count(), 1u);
  EXPECT_FALSE(rtsp_stream::active_session_summary().secondary_active);
  EXPECT_TRUE(rtsp_stream::active_session_summary().secondary_viewers.empty());

  auto pri_ticket = std::make_shared<rtsp_stream::launch_session_t>();
  pri_ticket->id = 5303;
  pri_ticket->client_uuid = "uuid-pri";
  pri_ticket->client_name = "Primary Desktop";
  pri_ticket->stream_mode = "primary";
  pri_ticket->required_display_id = "phys:primary";
  pri_ticket->display_claim = pri_claim;
  rtsp_stream::launch_session_raise(pri_ticket);

  // Even when extend was raised first, current_primary_capture_display returns the primary display.
  const auto pri_capture = rtsp_stream::current_primary_capture_display();
  ASSERT_TRUE(pri_capture);
  EXPECT_EQ(pri_capture->required_display_id, "phys:primary");
  EXPECT_EQ(pri_capture->display_claim, pri_claim);

  rtsp_stream::launch_session_clear(5301);
  rtsp_stream::launch_session_clear(5303);
}

TEST(RtspLifecycleTest, PrimaryViewersSummaryCapsLengthAt128Chars) {
  auto cleanup = util::fail_guard([] {
    rtsp_stream::terminate_sessions();
  });

  const std::string long_name(180, 'V');
  auto ticket = std::make_shared<rtsp_stream::launch_session_t>();
  ticket->id = 5201;
  ticket->client_uuid = "uuid-long";
  ticket->client_name = long_name;
  ticket->stream_mode = "primary";
  rtsp_stream::launch_session_raise(ticket);

  const auto summary = rtsp_stream::active_session_summary();
  EXPECT_TRUE(summary.primary_active);
  EXPECT_EQ(summary.primary_viewers.size(), 128u);

  // Verify UTF-8 truncation never splits 2-byte, 3-byte, or 4-byte codepoints.
  const auto is_valid_utf8 = [](std::string_view s) {
    std::size_t i = 0;
    while (i < s.size()) {
      const auto c = static_cast<unsigned char>(s[i]);
      std::size_t seq_len = 0;
      if ((c & 0x80U) == 0U) {
        seq_len = 1;
      } else if ((c & 0xE0U) == 0xC0U) {
        seq_len = 2;
      } else if ((c & 0xF0U) == 0xE0U) {
        seq_len = 3;
      } else if ((c & 0xF8U) == 0xF0U) {
        seq_len = 4;
      } else {
        return false;
      }
      if (i + seq_len > s.size()) {
        return false;
      }
      for (std::size_t j = 1; j < seq_len; ++j) {
        if ((static_cast<unsigned char>(s[i + j]) & 0xC0U) != 0x80U) {
          return false;
        }
      }
      i += seq_len;
    }
    return true;
  };

  for (const std::string &unit : {std::string {"é"}, std::string {"汉"}, std::string {"😀"}}) {
    rtsp_stream::terminate_sessions();
    std::string multi_name = "a";
    while (multi_name.size() <= 140) {
      multi_name += unit;
    }
    auto utf8_ticket = std::make_shared<rtsp_stream::launch_session_t>();
    utf8_ticket->id = 5202;
    utf8_ticket->client_uuid = "uuid-utf8";
    utf8_ticket->client_name = multi_name;
    utf8_ticket->stream_mode = "primary";
    rtsp_stream::launch_session_raise(utf8_ticket);
    const auto utf8_summary = rtsp_stream::active_session_summary();
    EXPECT_LE(utf8_summary.primary_viewers.size(), 128u);
    EXPECT_TRUE(is_valid_utf8(utf8_summary.primary_viewers)) << utf8_summary.primary_viewers;
  }
}

TEST(RtspLifecycleTest, PendingLaunchMatchingNormalizesIpv4MappedIpv6RejectsUnknownAndUsesFifo) {
  auto cleanup = util::fail_guard([] {
    rtsp_stream::terminate_sessions();
  });

  // Single ticket with an explicit IP must reject unrelated peers and accept IPv4-mapped IPv6.
  auto single = std::make_shared<rtsp_stream::launch_session_t>();
  single->id = 6001;
  single->client_uuid = "uuid-single";
  single->client_address = "::ffff:192.168.1.50";
  rtsp_stream::launch_session_raise(single);

  EXPECT_FALSE(rtsp_stream::test_support::match_pending_launch_for_peer("10.0.0.99"));
  const auto mapped_match = rtsp_stream::test_support::match_pending_launch_for_peer("192.168.1.50");
  ASSERT_TRUE(mapped_match);
  EXPECT_EQ(mapped_match->id, 6001u);

  // Two tickets on the same normalized IP must match FIFO (oldest first).
  auto same_ip_second = std::make_shared<rtsp_stream::launch_session_t>();
  same_ip_second->id = 6002;
  same_ip_second->client_uuid = "uuid-second";
  same_ip_second->client_address = "192.168.1.50";
  rtsp_stream::launch_session_raise(same_ip_second);

  EXPECT_FALSE(rtsp_stream::test_support::match_pending_launch_for_peer("10.0.0.99"));
  const auto fifo_first = rtsp_stream::test_support::match_pending_launch_for_peer("::ffff:192.168.1.50");
  ASSERT_TRUE(fifo_first);
  EXPECT_EQ(fifo_first->id, 6001u);

  rtsp_stream::launch_session_clear(6001);
  const auto fifo_next = rtsp_stream::test_support::match_pending_launch_for_peer("192.168.1.50");
  ASSERT_TRUE(fifo_next);
  EXPECT_EQ(fifo_next->id, 6002u);

  // Sole ticket with empty client_address preserves legacy vanilla fallback.
  rtsp_stream::terminate_sessions();
  auto legacy = std::make_shared<rtsp_stream::launch_session_t>();
  legacy->id = 6003;
  legacy->client_uuid = "uuid-legacy";
  rtsp_stream::launch_session_raise(legacy);
  const auto legacy_match = rtsp_stream::test_support::match_pending_launch_for_peer("10.0.0.99");
  ASSERT_TRUE(legacy_match);
  EXPECT_EQ(legacy_match->id, 6003u);
}
