/**
 * @file tests/unit/test_nvhttp_client_auth.cpp
 * @brief Test exact paired-client certificate authorization and persistence.
 */

// test includes
#include "../certificate_test_utils.h"
#include "../tests_common.h"

// standard includes
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <thread>
#include <type_traits>
#include <vector>

// lib includes
#include <boost/asio/error.hpp>
#include <boost/asio/ssl/error.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/xml_parser.hpp>
#include <boost/system/system_error.hpp>
#include <nlohmann/json.hpp>
#include <Simple-Web-Server/client_https.hpp>

// local includes
#include <src/config.h>
#include <src/display_device.h>
#include <src/manual_video_settings.h>
#include <src/nvhttp.h>
#include <src/platform/common.h>
#ifdef __APPLE__
  #include <src/platform/macos/misc.h>
  #include <src/platform/macos/virtual_display.h>
#endif
#include <src/rtsp.h>
#include <src/stream_congestion.h>

namespace fs = std::filesystem;

static_assert(std::is_same_v<decltype(&nvhttp::pin), bool (*)(std::string_view, const std::string &, std::string)>);

/**
 * @brief Isolate paired-client authorization tests from the user's Sunshine state.
 */
class ClientAuthorizationTest: public BaseTest {
protected:
  /**
   * @brief Redirect persisted client state to the test build directory.
   */
  void SetUp() override {
    BaseTest::SetUp();
    original_state_file = config::nvhttp.file_state;
    original_fresh_state = config::sunshine.flags[config::flag::FRESH_STATE];
    state_file = fs::path {SUNSHINE_TEST_BIN_DIR} / "client_authorization_state.json";

    config::nvhttp.file_state = state_file.string();
    config::sunshine.flags[config::flag::FRESH_STATE] = false;
    nvhttp::test_support::reset_client_state();

    std::error_code remove_error;
    fs::remove(state_file, remove_error);
  }

  /**
   * @brief Remove test state and restore the caller's configuration.
   */
  void TearDown() override {
    nvhttp::test_support::reset_client_state();
    std::error_code remove_error;
    fs::remove(state_file, remove_error);

    config::nvhttp.file_state = original_state_file;
    config::sunshine.flags[config::flag::FRESH_STATE] = original_fresh_state;
    BaseTest::TearDown();
  }

private:
  fs::path state_file;  ///< Task-specific persisted state fixture.
  std::string original_state_file;  ///< State-file setting restored after each test.
  bool original_fresh_state;  ///< Fresh-state flag restored after each test.
};

TEST_F(ClientAuthorizationTest, CanonicalIdentityFailsClosedAndTracksEnableState) {
  const auto paired_credentials = test_utils::certificates::generate_ca_credentials();
  const auto crlf_certificate = test_utils::certificates::to_crlf_pem(paired_credentials.x509);
  const auto unknown_credentials = crypto::gen_creds("Sunshine Unknown Client", 2048);
  const auto uuid = nvhttp::test_support::add_client("paired", crlf_certificate, true);

  EXPECT_TRUE(nvhttp::test_support::add_client("invalid", "not a certificate", true).empty());
  ASSERT_FALSE(uuid.empty());
  EXPECT_EQ(nvhttp::get_cert_by_uuid(uuid), paired_credentials.x509);
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(paired_credentials.x509));
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(crlf_certificate));
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(unknown_credentials.x509));
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate("not a certificate"));

  ASSERT_TRUE(nvhttp::set_client_enabled(uuid, false));
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(paired_credentials.x509));
  ASSERT_TRUE(nvhttp::set_client_enabled(uuid, true));
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(paired_credentials.x509));
}

TEST_F(ClientAuthorizationTest, DerivedLeafDoesNotInheritPairedAuthorization) {
  const auto paired_credentials = test_utils::certificates::generate_ca_credentials();
  const auto derived_credentials = test_utils::certificates::generate_derived_leaf(paired_credentials);
  const auto uuid = nvhttp::test_support::add_client("paired issuer", paired_credentials.x509, true);

  ASSERT_FALSE(uuid.empty());
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(paired_credentials.x509));
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(derived_credentials.x509));

  ASSERT_TRUE(nvhttp::set_client_enabled(uuid, false));
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(paired_credentials.x509));
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(derived_credentials.x509));
}

TEST_F(ClientAuthorizationTest, InterleavedHttpsRequestsUseTheirOwnPairedIdentity) {
  const auto server_credentials = crypto::gen_creds("Sunshine test host", 2048);
  const auto first_credentials = test_utils::certificates::generate_ca_credentials("Sunshine first client");
  const auto second_credentials = test_utils::certificates::generate_ca_credentials("Sunshine second client");
  const auto first_id = nvhttp::test_support::add_client("first", first_credentials.x509, true);
  const auto second_id = nvhttp::test_support::add_client("second", second_credentials.x509, true);
  ASSERT_FALSE(first_id.empty());
  ASSERT_FALSE(second_id.empty());

  const auto directory = fs::path {SUNSHINE_TEST_BIN_DIR} / "https_paired_client_identity";
  ASSERT_TRUE(fs::create_directories(directory) || fs::is_directory(directory));
  auto cleanup = util::fail_guard([&] {
    std::error_code error;
    fs::remove_all(directory, error);
  });
  std::ofstream {directory / "host.cert"} << server_credentials.x509;
  std::ofstream {directory / "host.key"} << server_credentials.pkey;
  std::ofstream {directory / "first.cert"} << first_credentials.x509;
  std::ofstream {directory / "first.key"} << first_credentials.pkey;
  std::ofstream {directory / "second.cert"} << second_credentials.x509;
  std::ofstream {directory / "second.key"} << second_credentials.pkey;

  std::shared_ptr<SimpleWeb::ScopeRunner> scope;
  fs::path file_transfer_settings;
#ifdef _WIN32
  file_transfer_settings = directory / "file-transfer.json";
  std::ofstream {file_transfer_settings} << nlohmann::json {
    {"inbox", directory.generic_string()},
    {"devices", nlohmann::json::array({first_id, second_id})}
  };
#endif
  auto server = nvhttp::test_support::make_https_server(
    (directory / "host.cert").string(),
    (directory / "host.key").string(),
    scope,
    true,
    file_transfer_settings
  );
  server->io_service = std::make_shared<boost::asio::io_context>();
  server->config.address = "127.0.0.1";
  server->config.port = 0;
  unsigned short port = 0;
  server->start([&](const unsigned short assigned) {
    port = assigned;
  });
  // With an external io_context, the listener's readiness callback runs when the test polls it.
  ASSERT_EQ(server->io_service->poll_one(), 1);
  ASSERT_NE(port, 0);
  std::jthread worker {[&] {
    server->io_service->run();
  }};
  auto stop = util::fail_guard([&] {
    server->stop();
  });

  const auto address = "127.0.0.1:" + std::to_string(port);
  SimpleWeb::Client<SimpleWeb::HTTPS> first {address, false, (directory / "first.cert").string(), (directory / "first.key").string()};
  SimpleWeb::Client<SimpleWeb::HTTPS> second {address, false, (directory / "second.cert").string(), (directory / "second.key").string()};
  first.config.timeout = first.config.timeout_connect = 2;
  second.config.timeout = second.config.timeout_connect = 2;
  EXPECT_EQ(first.request("GET", "/test-verified-client")->content.string(), first_id);
#ifdef _WIN32
  constexpr auto upload_path = "/sidelantern/v1/files/uploads";
  const auto files = first.request("GET", "/sidelantern/v1/files");
  ASSERT_EQ(files->status_code, "200 OK");
  const auto file_capabilities = nlohmann::json::parse(files->content.string());
  EXPECT_EQ(file_capabilities.at("upload"), true);
  EXPECT_FALSE(file_capabilities.at("roots").empty());
  EXPECT_EQ(file_capabilities.at("roots").front().at("kind"), "drive");
  const auto file_name = "tls-test-" + first_id + ".bin";
  const auto upload = first.request("POST", upload_path, nlohmann::json {{"name", file_name}, {"size", 2}}.dump(), {{"Content-Type", "application/json"}});
  ASSERT_EQ(upload->status_code, "201 Created");
  const auto id = nlohmann::json::parse(upload->content.string()).at("id").get<std::string>();
  const auto owned_path = std::string(upload_path) + "?id=" + id;
  EXPECT_EQ(second.request("GET", owned_path)->status_code, "404 Not Found");
  const auto bytes = std::string("x\0", 2);
  EXPECT_EQ(first.request("PUT", owned_path + "&offset=0", bytes, {{"Content-Type", "application/octet-stream"}})->status_code, "200 OK");
  EXPECT_EQ(first.request("POST", std::string(upload_path) + "/complete?id=" + id)->status_code, "200 OK");
  std::ifstream file {directory / file_name, std::ios::binary};
  EXPECT_EQ(std::string(std::istreambuf_iterator<char>(file), {}), bytes);
#endif
  EXPECT_EQ(second.request("GET", "/test-verified-client")->content.string(), second_id);
  EXPECT_EQ(first.request("GET", "/test-verified-client")->content.string(), first_id);
  {
    SimpleWeb::Client<SimpleWeb::HTTPS> upload {address, false, (directory / "second.cert").string(), (directory / "second.key").string()};
    upload.config.timeout = upload.config.timeout_connect = 2;
    // An oversized Content-Length must be rejected before the client sends its body.
    const SimpleWeb::CaseInsensitiveMultimap headers {{"Content-Length", "2097153"}, {"Expect", "100-continue"}};
    try {
      const auto oversized = upload.request("POST", "/sidelantern/v1/manual-video", std::string {}, headers);
      EXPECT_TRUE(oversized->status_code.starts_with("413 "));
    } catch (const boost::system::system_error &error) {
      // The HTTP library can close the socket before flushing the oversize response.
      EXPECT_TRUE(error.code() == boost::asio::error::eof || error.code() == boost::asio::ssl::error::stream_truncated) << error.what();
    }
  }
  ASSERT_TRUE(nvhttp::unpair_client(first_id));
#ifdef _WIN32
  EXPECT_EQ(first.request("GET", "/sidelantern/v1/files")->status_code, "401 Unauthorized");
#endif
  EXPECT_EQ(first.request("GET", "/test-verified-client")->status_code, "401 Unauthorized");
  EXPECT_EQ(second.request("GET", "/test-verified-client")->content.string(), second_id);

  // GameStream XML endpoints close the TLS connection after each response.
  const auto request_mode = [&](const std::string &path, const std::string &peer = "second", const std::string &method = "GET") {
    SimpleWeb::Client<SimpleWeb::HTTPS> client {address, false, (directory / (peer + ".cert")).string(), (directory / (peer + ".key")).string()};
    client.config.timeout = client.config.timeout_connect = 2;
    const auto response = client.request(method, path);
    return std::pair {response->status_code, response->content.string()};
  };
  const auto modes = request_mode("/sidelantern/v1/stream-modes").second;
  const bool multi_vd = display_device::supports_multi_virtual_display();
  EXPECT_NE(modes.find("version=\"1\""), std::string::npos);
  EXPECT_NE(modes.find("join_current=\"0\""), std::string::npos);
  EXPECT_NE(modes.find(std::string {"multi_virtual_display=\""} + (multi_vd ? "1\"" : "0\"")), std::string::npos) << modes;
  EXPECT_NE(modes.find("active_sessions=\"0\""), std::string::npos) << modes;
  EXPECT_NE(modes.find("primary_active=\"0\""), std::string::npos) << modes;
  EXPECT_NE(modes.find("primary_viewers=\"\""), std::string::npos) << modes;
#if defined(_WIN32) || defined(__APPLE__)
  EXPECT_NE(modes.find("manual_video_version=\"1\""), std::string::npos);
#endif
  for (const auto *id : {"primary", "secondary", "extend"}) {
    EXPECT_NE(modes.find(std::string {"id=\""} + id + '"'), std::string::npos);
  }
  EXPECT_NE(modes.find("is_virtual=\""), std::string::npos) << modes;
#ifdef __APPLE__
  if (platf::macos::virtual_display::is_available()) {
    EXPECT_EQ(modes.find("<mode id=\"secondary\" available=\"0\" reason=\"unsupported_platform\""), std::string::npos) << modes;
    if (modes.find("<mode id=\"primary\" available=\"1\"") != std::string::npos) {
      EXPECT_NE(modes.find("<mode id=\"secondary\" available=\"1\" reason=\"\" is_virtual=\"1\"/>"), std::string::npos) << modes;
    } else {
      EXPECT_NE(modes.find("<mode id=\"secondary\" available=\"0\" reason=\"secondary_display_unavailable\" is_virtual=\"0\"/>"), std::string::npos) << modes;
    }
  } else {
    EXPECT_NE(modes.find("<mode id=\"secondary\" available=\"0\" reason=\"unsupported_platform\" is_virtual=\"0\"/>"), std::string::npos) << modes;
  }
#endif
  for (const auto *path : {"/launch?sidelantern_mode=invalid", "/resume?sidelantern_mode=invalid"}) {
    const auto rejected = request_mode(path).second;
    EXPECT_NE(rejected.find("status_code=\"400\""), std::string::npos);
    EXPECT_NE(rejected.find("unknown_mode"), std::string::npos);
  }
  for (const auto *path : {"/launch?sidelantern_join_policy=invalid", "/resume?sidelantern_join_policy=invalid"}) {
    const auto rejected = request_mode(path).second;
    EXPECT_NE(rejected.find("status_code=\"400\""), std::string::npos);
    EXPECT_NE(rejected.find("unknown_join_policy"), std::string::npos);
  }
  {
    auto layout = std::make_shared<platf::deinit_t>();
    const std::weak_ptr<platf::deinit_t> lifetime = layout;
    auto active = rtsp_stream::test_support::insert_session(first_id, "Virtual display client", true, {}, {"virtual", std::move(layout)});
    auto clear = util::fail_guard([&] {
      rtsp_stream::test_support::remove_session(active);
    });
    const auto playing = request_mode("/sidelantern/v1/stream-modes").second;
    EXPECT_NE(playing.find("join_current=\"1\""), std::string::npos);
    EXPECT_NE(playing.find("active_sessions=\"1\""), std::string::npos) << playing;
    EXPECT_NE(playing.find("primary_active=\"1\""), std::string::npos) << playing;
    EXPECT_NE(playing.find("primary_viewers=\"Virtual display client\""), std::string::npos) << playing;
    EXPECT_NE(playing.find("id=\"primary\" available=\"1\""), std::string::npos) << playing;
    EXPECT_NE(playing.find("id=\"extend\" available=\"1\""), std::string::npos) << playing;
    if (multi_vd) {
      EXPECT_NE(playing.find("id=\"secondary\" available=\"0\" reason=\"capture_busy\""), std::string::npos) << playing;
    } else {
      EXPECT_NE(playing.find("id=\"secondary\" available=\"1\""), std::string::npos) << playing;
    }
    const auto sec_rejected = request_mode("/launch?sidelantern_mode=secondary&appid=0&localAudioPlayMode=1&rikeyid=1&rikey=46464646464646464646464646464646").second;
    EXPECT_NE(sec_rejected.find("status_code=\"503\""), std::string::npos) << sec_rejected;
    EXPECT_NE(sec_rejected.find("capture_busy"), std::string::npos) << sec_rejected;
    const auto incomplete = request_mode("/launch?sidelantern_mode=extend").second;
    EXPECT_NE(incomplete.find("Missing a required launch parameter"), std::string::npos);
    const auto sessions = rtsp_stream::active_sessions();
    ASSERT_EQ(sessions.size(), 1);
    EXPECT_EQ(sessions.front().device_id, first_id);
    const auto joined = request_mode("/launch?sidelantern_mode=primary&appid=0&localAudioPlayMode=1&rikeyid=1&rikey=46464646464646464646464646464646").second;
    auto ticket = rtsp_stream::test_support::pending_launch();
    ASSERT_TRUE(ticket) << joined;
    const auto ticket_id = ticket->id;
    auto clear_ticket = util::fail_guard([ticket_id] {
      rtsp_stream::launch_session_clear(ticket_id);
    });
    EXPECT_NE(joined.find("status_code=\"200\""), std::string::npos);
    EXPECT_EQ(ticket->required_display_id, "virtual");
    EXPECT_EQ(ticket->display_claim, lifetime.lock());
    clear.disable();
    rtsp_stream::test_support::remove_session(active);
    active.reset();
    ticket.reset();
    EXPECT_FALSE(lifetime.expired());
    rtsp_stream::launch_session_clear(ticket_id);
    clear_ticket.disable();
    EXPECT_TRUE(lifetime.expired());

    nvhttp::set_remote_access({
      "100.64.0.10",
      "macbook.tailnet.ts.net",
      {
        {.provider = "tailscale", .ip = "100.64.0.10", .dns_name = "macbook.tailnet.ts.net", .cidr = {}, .max_packetsize = 1168},
        {.provider = "easytier", .ip = "10.126.126.1", .dns_name = "macbook.easytier.local", .cidr = "10.126.126.0/24", .max_packetsize = 1200},
      },
    });
    auto clear_remote_access = util::fail_guard([] {
      nvhttp::set_remote_access({});
    });
    auto ts_session = rtsp_stream::test_support::insert_session(first_id, "Virtual display client", true, {}, {"virtual", std::make_shared<platf::deinit_t>()});
    auto clear_ts_session = util::fail_guard([&] {
      rtsp_stream::test_support::remove_session(ts_session);
    });
    const auto request_with_host = [&](const std::string &host_header) {
      boost::asio::io_context io;
      boost::asio::ssl::context ctx {boost::asio::ssl::context::tlsv12_client};
      ctx.use_certificate_chain_file((directory / "second.cert").string());
      ctx.use_private_key_file((directory / "second.key").string(), boost::asio::ssl::context::pem);
      ctx.set_verify_mode(boost::asio::ssl::verify_none);

      boost::asio::ssl::stream<boost::asio::ip::tcp::socket> stream {io, ctx};
      boost::asio::ip::tcp::endpoint endpoint {boost::asio::ip::make_address_v4("127.0.0.1"), port};
      stream.lowest_layer().connect(endpoint);
      stream.handshake(boost::asio::ssl::stream_base::client);

      const std::string raw_request =
        "GET /launch?sidelantern_mode=primary&appid=0&localAudioPlayMode=1&rikeyid=1&rikey=46464646464646464646464646464646 HTTP/1.1\r\n"
        "Host: " +
        host_header +
        "\r\n"
        "Connection: close\r\n\r\n";
      boost::asio::write(stream, boost::asio::buffer(raw_request));

      std::string raw_response;
      boost::system::error_code ec;
      boost::asio::read(stream, boost::asio::dynamic_buffer(raw_response), ec);
      return raw_response;
    };

    const auto by_ip = request_with_host("100.64.0.10:47984");
    auto ts_ip_ticket = rtsp_stream::test_support::pending_launch();
    ASSERT_TRUE(ts_ip_ticket) << by_ip;
    EXPECT_NE(by_ip.find("100.64.0.10:"), std::string::npos);
    EXPECT_TRUE(ts_ip_ticket->via_overlay);
    EXPECT_EQ(ts_ip_ticket->overlay_max_packetsize, 1168);
    rtsp_stream::launch_session_clear(ts_ip_ticket->id);

    const auto by_dns = request_with_host("MACBOOK.tailnet.ts.net.:47984");
    auto ts_dns_ticket = rtsp_stream::test_support::pending_launch();
    ASSERT_TRUE(ts_dns_ticket) << by_dns;
    EXPECT_NE(by_dns.find("100.64.0.10:"), std::string::npos);
    EXPECT_TRUE(ts_dns_ticket->via_overlay);
    EXPECT_EQ(ts_dns_ticket->overlay_max_packetsize, 1168);
    rtsp_stream::launch_session_clear(ts_dns_ticket->id);

    const auto by_custom_overlay = request_with_host("10.126.126.1:47984");
    auto custom_overlay_ticket = rtsp_stream::test_support::pending_launch();
    ASSERT_TRUE(custom_overlay_ticket) << by_custom_overlay;
    EXPECT_NE(by_custom_overlay.find("10.126.126.1:"), std::string::npos);
    EXPECT_TRUE(custom_overlay_ticket->via_overlay);
    EXPECT_EQ(custom_overlay_ticket->overlay_max_packetsize, 1200);
    rtsp_stream::launch_session_clear(custom_overlay_ticket->id);

    const auto by_local = request_with_host("127.0.0.1:47984");
    auto local_ticket = rtsp_stream::test_support::pending_launch();
    ASSERT_TRUE(local_ticket) << by_local;
    EXPECT_NE(by_local.find("127.0.0.1:"), std::string::npos);
    EXPECT_FALSE(local_ticket->via_overlay);
    rtsp_stream::launch_session_clear(local_ticket->id);

    // Takeover terminates only primary tickets/sessions and leaves independent extend sessions intact.
    clear_ts_session.disable();
    rtsp_stream::test_support::remove_session(ts_session);
    auto extend_ticket = std::make_shared<rtsp_stream::launch_session_t>();
    extend_ticket->id = 9911;
    extend_ticket->client_uuid = "extend-client-uuid";
    extend_ticket->client_name = "iPad Pro";
    extend_ticket->stream_mode = "extend";
    rtsp_stream::launch_session_raise(extend_ticket);
    auto primary_ticket = std::make_shared<rtsp_stream::launch_session_t>();
    primary_ticket->id = 9912;
    primary_ticket->client_uuid = first_id;
    primary_ticket->client_name = "MacBook";
    primary_ticket->stream_mode = "primary";
    rtsp_stream::launch_session_raise(primary_ticket);
    auto clear_multi_tickets = util::fail_guard([] {
      rtsp_stream::launch_session_clear(9911);
      rtsp_stream::launch_session_clear(9912);
    });

    const auto takeover_resp = request_mode("/launch?sidelantern_mode=primary&sidelantern_join_policy=takeover&appid=0&localAudioPlayMode=1&rikeyid=1&rikey=46464646464646464646464646464646").second;
    // Deferred takeover must preserve existing primary ticket 9912 when /launch fails preconditions
    // (e.g. 503 primary_display_unavailable without a display settings manager), and only terminate
    // primary tickets when /launch succeeds with 200 — always preserving extend ticket 9911.
    const bool takeover_succeeded = takeover_resp.find("status_code=\"200\"") != std::string::npos;
    EXPECT_GE(rtsp_stream::test_support::pending_launch_count(), 2u);
    bool found_extend = false;
    bool found_old_primary = false;
    while (const auto latest = rtsp_stream::test_support::pending_launch()) {
      if (latest->id == 9911) {
        found_extend = true;
      }
      if (latest->id == 9912) {
        found_old_primary = true;
      }
      rtsp_stream::launch_session_clear(latest->id);
    }
    EXPECT_TRUE(found_extend) << takeover_resp;
    EXPECT_EQ(found_old_primary, !takeover_succeeded) << takeover_resp;
  }
  {
    // While only an extend session is active, multi_vd hosts allow secondary (turning off physical only)
    // and extend (new independent virtual display), while non-multi_vd hosts reject secondary as capture_busy.
    auto extend_active = rtsp_stream::test_support::insert_session(
      first_id,
      "Extend client",
      true,
      {},
      {"macos-virtual-sidelantern:ext-only", std::make_shared<platf::deinit_t>()},
      "extend"
    );
    auto clear_extend = util::fail_guard([&] {
      rtsp_stream::test_support::remove_session(extend_active);
    });
    const auto modes_with_extend = request_mode("/sidelantern/v1/stream-modes").second;
    EXPECT_NE(modes_with_extend.find("active_sessions=\"1\""), std::string::npos) << modes_with_extend;
    EXPECT_NE(modes_with_extend.find("primary_active=\"0\""), std::string::npos) << modes_with_extend;
    EXPECT_NE(modes_with_extend.find("secondary_active=\"0\""), std::string::npos) << modes_with_extend;
    EXPECT_NE(modes_with_extend.find("secondary_viewers=\"\""), std::string::npos) << modes_with_extend;
    if (multi_vd) {
      EXPECT_NE(modes_with_extend.find("id=\"extend\" available=\"1\""), std::string::npos) << modes_with_extend;
      EXPECT_EQ(modes_with_extend.find("id=\"secondary\" available=\"0\" reason=\"capture_busy\""), std::string::npos) << modes_with_extend;
      if (modes_with_extend.find("id=\"primary\" available=\"1\"") != std::string::npos) {
        EXPECT_NE(modes_with_extend.find("id=\"secondary\" available=\"1\""), std::string::npos) << modes_with_extend;
      } else {
        EXPECT_NE(modes_with_extend.find("id=\"secondary\" available=\"0\" reason=\"secondary_display_unavailable\""), std::string::npos) << modes_with_extend;
      }
    } else {
      const auto sec_while_extend = request_mode("/launch?sidelantern_mode=secondary&appid=0&localAudioPlayMode=1&rikeyid=1&rikey=46464646464646464646464646464646").second;
      EXPECT_NE(sec_while_extend.find("status_code=\"503\""), std::string::npos) << sec_while_extend;
      EXPECT_NE(sec_while_extend.find("capture_busy"), std::string::npos) << sec_while_extend;
    }

    // With extend first and then primary active, a second primary viewer must join primary (not extend).
    auto primary_layout = std::make_shared<platf::deinit_t>();
    auto primary_active = rtsp_stream::test_support::insert_session(
      second_id,
      "Primary client",
      true,
      {},
      {"physical-primary", primary_layout},
      "primary"
    );
    auto clear_primary = util::fail_guard([&] {
      rtsp_stream::test_support::remove_session(primary_active);
    });
    const auto joined_pri = request_mode("/launch?sidelantern_mode=primary&appid=0&localAudioPlayMode=1&rikeyid=1&rikey=46464646464646464646464646464646").second;
    auto pri_ticket = rtsp_stream::test_support::pending_launch();
    ASSERT_TRUE(pri_ticket) << joined_pri;
    const auto pri_ticket_id = pri_ticket->id;
    auto clear_pri_ticket = util::fail_guard([pri_ticket_id] {
      rtsp_stream::launch_session_clear(pri_ticket_id);
    });
    EXPECT_EQ(pri_ticket->required_display_id, "physical-primary");
    EXPECT_EQ(pri_ticket->display_claim, primary_layout);
  }
  {
    // While secondary is active, primary is rejected with 503 capture_busy, extend remains available
    // on multi_vd hosts, and a second secondary viewer shares the existing display and claim.
    auto sec_claim = std::make_shared<platf::deinit_t>();
    const std::weak_ptr<platf::deinit_t> sec_claim_weak = sec_claim;
    auto sec_active = rtsp_stream::test_support::insert_session(
      first_id,
      "Secondary host viewer",
      true,
      {},
      {"macos-virtual-sidelantern", sec_claim},
      "secondary"
    );
    auto clear_sec = util::fail_guard([&] {
      rtsp_stream::test_support::remove_session(sec_active);
    });
    const auto modes_with_sec = request_mode("/sidelantern/v1/stream-modes").second;
    EXPECT_NE(modes_with_sec.find("secondary_active=\"1\""), std::string::npos) << modes_with_sec;
    EXPECT_NE(modes_with_sec.find("secondary_viewers=\"Secondary host viewer\""), std::string::npos) << modes_with_sec;
    if (multi_vd) {
      EXPECT_NE(modes_with_sec.find("id=\"primary\" available=\"0\" reason=\"capture_busy\""), std::string::npos) << modes_with_sec;
      EXPECT_NE(modes_with_sec.find("id=\"secondary\" available=\"1\" reason=\"\" is_virtual=\"1\""), std::string::npos) << modes_with_sec;
      EXPECT_NE(modes_with_sec.find("id=\"extend\" available=\"1\" reason=\"\" is_virtual=\"1\""), std::string::npos) << modes_with_sec;
    }
    const auto pri_while_sec = request_mode("/launch?sidelantern_mode=primary&appid=0&localAudioPlayMode=1&rikeyid=1&rikey=46464646464646464646464646464646").second;
    EXPECT_NE(pri_while_sec.find("status_code=\"503\""), std::string::npos) << pri_while_sec;
    EXPECT_NE(pri_while_sec.find("capture_busy"), std::string::npos) << pri_while_sec;

    const auto sec_join = request_mode("/launch?sidelantern_mode=secondary&appid=0&localAudioPlayMode=1&rikeyid=1&rikey=46464646464646464646464646464646").second;
    auto sec_ticket = rtsp_stream::test_support::pending_launch();
    ASSERT_TRUE(sec_ticket) << sec_join;
    const auto sec_ticket_id = sec_ticket->id;
    auto clear_sec_ticket = util::fail_guard([sec_ticket_id] {
      rtsp_stream::launch_session_clear(sec_ticket_id);
    });
    EXPECT_NE(sec_join.find("status_code=\"200\""), std::string::npos) << sec_join;
    EXPECT_EQ(sec_ticket->required_display_id, "macos-virtual-sidelantern");
    EXPECT_EQ(sec_ticket->display_claim, sec_claim);

    // Releasing the first secondary viewer keeps the shared claim alive until the second leaves.
    clear_sec.disable();
    rtsp_stream::test_support::remove_session(sec_active);
    sec_active.reset();
    sec_claim.reset();
    sec_ticket.reset();
    EXPECT_FALSE(sec_claim_weak.expired());
    rtsp_stream::launch_session_clear(sec_ticket_id);
    clear_sec_ticket.disable();
    EXPECT_TRUE(sec_claim_weak.expired());
  }
  {
    // While secondary is active and no physical primary is present (only the virtual display is active),
    // /resume?sidelantern_mode=extend on multi_vd hosts synthesizes a keyed virtual display target
    // instead of failing with 503 secondary_display_unavailable.
    auto sec_claim = std::make_shared<platf::deinit_t>();
    auto sec_active = rtsp_stream::test_support::insert_session(
      first_id,
      "Secondary host viewer",
      true,
      {},
      {"macos-virtual-sidelantern", sec_claim},
      "secondary"
    );
    auto clear_sec = util::fail_guard([&] {
      rtsp_stream::test_support::remove_session(sec_active);
    });
    if (multi_vd) {
      boost::property_tree::ptree tree;
      const auto expected_keyed = display_device::multi_virtual_display_id_for_client("ext-client-key");
      ASSERT_FALSE(expected_keyed.empty());
      const auto validated = nvhttp::test_support::validate_stream_request(
        {{"sidelantern_mode", "extend"}, {"uniqueid", "ext-client-key"}},
        tree
      );
      EXPECT_TRUE(validated.accepted) << tree.get<std::string>("root.sidelantern_reason", "");
      EXPECT_EQ(validated.device_id, expected_keyed);

      const auto resume_resp = request_mode("/resume?sidelantern_mode=extend&rikeyid=1&rikey=46464646464646464646464646464646").second;
      EXPECT_EQ(resume_resp.find("secondary_display_unavailable"), std::string::npos) << resume_resp;
      EXPECT_EQ(resume_resp.find("capture_busy"), std::string::npos) << resume_resp;
    }
  }
  {
    // Rejected takeover request missing required launch params must not terminate active primary tickets.
    auto p_ticket = std::make_shared<rtsp_stream::launch_session_t>();
    p_ticket->id = 9920;
    p_ticket->client_uuid = first_id;
    p_ticket->client_name = "Primary Viewer";
    p_ticket->stream_mode = "primary";
    rtsp_stream::launch_session_raise(p_ticket);
    auto clear_p = util::fail_guard([] {
      rtsp_stream::launch_session_clear(9920);
    });
    const auto bad_takeover = request_mode("/launch?sidelantern_mode=primary&sidelantern_join_policy=takeover").second;
    EXPECT_NE(bad_takeover.find("status_code=\"400\""), std::string::npos) << bad_takeover;
    EXPECT_EQ(rtsp_stream::test_support::pending_launch_count(), 1u);
    ASSERT_TRUE(rtsp_stream::test_support::pending_launch());
    EXPECT_EQ(rtsp_stream::test_support::pending_launch()->id, 9920u);
  }
  EXPECT_EQ(request_mode("/sidelantern/v1/stream-modes", "first").first, "401 Unauthorized");
  const std::string manual_path = "/sidelantern/v1/manual-video";
  EXPECT_NE(request_mode(manual_path).second.find("no_manual_video_session"), std::string::npos);
  const auto settings = std::make_shared<video::manual_video_settings_t>(video::video_settings_t {1920, 1080, 60, 12000});
  {
    auto other = rtsp_stream::test_support::insert_session(first_id, "Another client", true, settings);
    auto clear = util::fail_guard([&] {
      rtsp_stream::test_support::remove_session(other);
    });
    EXPECT_NE(request_mode(manual_path).second.find("no_manual_video_session"), std::string::npos);
  }
  {
    auto active = rtsp_stream::test_support::insert_session(second_id, "Manual client", true, settings);
    auto clear = util::fail_guard([&] {
      rtsp_stream::test_support::remove_session(active);
    });
    const auto args = "&width=1280&height=720&fps=30&bitrate_kbps=7000";
    EXPECT_EQ(request_mode(manual_path, "first").first, "401 Unauthorized");
    EXPECT_NE(request_mode(manual_path + "?session_id=41" + args, "second", "POST").second.find("stale_session"), std::string::npos);
    EXPECT_NE(request_mode(manual_path + "?session_id=42" + args + "&fps=6", "second", "POST").second.find("invalid_video_settings"), std::string::npos);
    EXPECT_NE(request_mode(manual_path + "?session_id=42" + args, "second", "POST").second.find("status_code=\"202\""), std::string::npos);
    EXPECT_NE(request_mode(manual_path).second.find("<status>pending</status>"), std::string::npos);
    settings->finish(true);
    const auto applied = request_mode(manual_path).second;
    EXPECT_NE(applied.find("<width>1280</width>"), std::string::npos);
    EXPECT_NE(applied.find("<fps>30</fps>"), std::string::npos);
    EXPECT_NE(applied.find("<bitrate_kbps>7000</bitrate_kbps>"), std::string::npos);

    // Re-applying the same target bitrate while ABR is backed off must still queue an encoder restore.
    const auto manual_session = rtsp_stream::manual_video_session(second_id);
    ASSERT_TRUE(manual_session);
    ASSERT_NE(manual_session->congestion, nullptr);
    manual_session->congestion->on_user_target_bitrate_changed(7000);
    manual_session->congestion->on_encoder_bitrate_applied(4500);
    const auto reapply = request_mode(manual_path + "?session_id=42" + args, "second", "POST").second;
    EXPECT_NE(reapply.find("status_code=\"202\""), std::string::npos);
    EXPECT_NE(reapply.find("<status>pending</status>"), std::string::npos);
    EXPECT_TRUE(settings->pending().has_value());
    settings->finish(true);
  }
}

TEST_F(ClientAuthorizationTest, MultipleClientsPersistAndUnpairIndependently) {
  const auto enabled_credentials = test_utils::certificates::generate_ca_credentials("Sunshine Enabled Client");
  const auto disabled_credentials = crypto::gen_creds("Sunshine Disabled Client", 2048);
  const auto expired_credentials = test_utils::certificates::expire_credentials(
    test_utils::certificates::generate_ca_credentials("Sunshine Expired Client")
  );

  const auto enabled_uuid = nvhttp::test_support::add_client("enabled", enabled_credentials.x509, true);
  const auto disabled_uuid = nvhttp::test_support::add_client("disabled", disabled_credentials.x509, false);
  const auto expired_uuid = nvhttp::test_support::add_client("expired", expired_credentials.x509, true);
  ASSERT_FALSE(enabled_uuid.empty());
  ASSERT_FALSE(disabled_uuid.empty());
  ASSERT_FALSE(expired_uuid.empty());
  EXPECT_EQ(nvhttp::get_all_clients().size(), 3);

  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(enabled_credentials.x509));
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(disabled_credentials.x509));
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(expired_credentials.x509));
  EXPECT_TRUE(nvhttp::is_authorized_stream_client(enabled_uuid, enabled_credentials.x509));
  EXPECT_FALSE(nvhttp::is_authorized_stream_client(expired_uuid, enabled_credentials.x509));
  EXPECT_FALSE(nvhttp::is_authorized_stream_client(disabled_uuid, disabled_credentials.x509));

  nvhttp::test_support::reset_client_state();
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(enabled_credentials.x509));
  nvhttp::test_support::reload_client_state();

  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(enabled_credentials.x509));
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(disabled_credentials.x509));
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(expired_credentials.x509));

  ASSERT_TRUE(nvhttp::set_client_enabled(disabled_uuid, true));
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(disabled_credentials.x509));
  ASSERT_TRUE(nvhttp::unpair_client(enabled_uuid));
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(enabled_credentials.x509));
  EXPECT_FALSE(nvhttp::is_authorized_stream_client(enabled_uuid, enabled_credentials.x509));
  EXPECT_TRUE(nvhttp::is_authorized_stream_client(expired_uuid, expired_credentials.x509));

  nvhttp::erase_all_clients();
  nvhttp::test_support::reset_client_state();
  nvhttp::test_support::reload_client_state();
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(disabled_credentials.x509));
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(expired_credentials.x509));
}

TEST_F(ClientAuthorizationTest, DuplicateCertificateIdentityFailsClosed) {
  const auto credentials = test_utils::certificates::generate_ca_credentials();
  const auto uuid = nvhttp::test_support::add_client("first", credentials.x509, true);
  ASSERT_FALSE(uuid.empty());
  EXPECT_FALSE(nvhttp::test_support::duplicate_client("missing"));
  ASSERT_TRUE(nvhttp::test_support::duplicate_client(uuid));

  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(credentials.x509));
}

TEST_F(ClientAuthorizationTest, RePairingReplacesDuplicateCertificateIdentity) {
  const auto paired_credentials = test_utils::certificates::generate_ca_credentials();
  const auto other_credentials = test_utils::certificates::generate_ca_credentials("Sunshine Other Client");
  const auto original_uuid = nvhttp::test_support::add_client("original", paired_credentials.x509, true);
  const auto other_uuid = nvhttp::test_support::add_client("other", other_credentials.x509, true);
  ASSERT_FALSE(original_uuid.empty());
  ASSERT_FALSE(other_uuid.empty());
  ASSERT_TRUE(nvhttp::test_support::duplicate_client(original_uuid));
  ASSERT_EQ(nvhttp::get_all_clients().size(), 3);
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(paired_credentials.x509));

  const auto repaired_uuid = nvhttp::test_support::add_client(
    "repaired",
    test_utils::certificates::to_crlf_pem(paired_credentials.x509),
    true
  );

  ASSERT_FALSE(repaired_uuid.empty());
  EXPECT_NE(repaired_uuid, original_uuid);
  EXPECT_EQ(nvhttp::get_all_clients().size(), 2);
  EXPECT_EQ(nvhttp::get_cert_by_uuid(repaired_uuid), paired_credentials.x509);
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(paired_credentials.x509));
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(other_credentials.x509));

  nvhttp::test_support::reset_client_state();
  nvhttp::test_support::reload_client_state();
  EXPECT_EQ(nvhttp::get_all_clients().size(), 2);
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(paired_credentials.x509));
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(other_credentials.x509));
}

TEST_F(ClientAuthorizationTest, ConcurrentStateChangesRemainConsistent) {
  const auto credentials = test_utils::certificates::generate_ca_credentials();
  const auto uuid = nvhttp::test_support::add_client("concurrent", credentials.x509, true);
  ASSERT_FALSE(uuid.empty());

  std::atomic_bool operations_succeeded {true};
  std::vector<std::jthread> workers;
  for (std::size_t worker = 0; worker < 4; ++worker) {
    workers.emplace_back([&operations_succeeded, uuid, certificate = credentials.x509, worker]() {
      for (std::size_t iteration = 0; iteration < 8; ++iteration) {
        if (!nvhttp::set_client_enabled(uuid, (worker + iteration) % 2 == 0)) {
          operations_succeeded = false;
        }
        static_cast<void>(nvhttp::test_support::authorize_client_certificate(certificate));
      }
    });
  }
  workers.clear();

  EXPECT_TRUE(operations_succeeded);
  ASSERT_TRUE(nvhttp::set_client_enabled(uuid, false));
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(credentials.x509));
}

TEST_F(ClientAuthorizationTest, ServerInfoExposesHostPlatform) {
  const auto server_credentials = crypto::gen_creds("Sunshine test host", 2048);
  const auto client_credentials = test_utils::certificates::generate_ca_credentials("Sunshine serverinfo client");
  const auto client_id = nvhttp::test_support::add_client("client", client_credentials.x509, true);
  ASSERT_FALSE(client_id.empty());

  const auto directory = fs::path {SUNSHINE_TEST_BIN_DIR} / "nvhttp_serverinfo_platform_test";
  std::error_code ec;
  fs::remove_all(directory, ec);
  ASSERT_TRUE(fs::create_directories(directory));
  auto cleanup_directory = util::fail_guard([&directory] {
    std::error_code remove_error;
    fs::remove_all(directory, remove_error);
  });

  const auto write_pem = [&directory](const char *name, const std::string &content) {
    const auto path = directory / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << content;
    return path.string();
  };

  const auto server_cert = write_pem("server.cert", server_credentials.x509);
  const auto server_key = write_pem("server.key", server_credentials.pkey);
  const auto client_cert = write_pem("client.cert", client_credentials.x509);
  const auto client_key = write_pem("client.key", client_credentials.pkey);

  std::shared_ptr<SimpleWeb::ScopeRunner> handler_scope;
  auto server = nvhttp::test_support::make_https_server(server_cert, server_key, handler_scope, true);
  server->config.address = "127.0.0.1";
  server->config.port = 0;

  std::promise<unsigned short> port_promise;
  auto port_future = port_promise.get_future();
  std::thread server_thread([&server, &port_promise] {
    server->start([&port_promise](unsigned short bound_port) {
      port_promise.set_value(bound_port);
    });
  });
  auto stop_server = util::fail_guard([&server, &server_thread] {
    server->stop();
    if (server_thread.joinable()) {
      server_thread.join();
    }
  });

  const auto port = port_future.get();
  SimpleWeb::Client<SimpleWeb::HTTPS> client("127.0.0.1:" + std::to_string(port), false, client_cert, client_key);
  const auto response = client.request("GET", "/serverinfo?uniqueid=0123456789ABCDEF");
  ASSERT_NE(response, nullptr);
  const std::string body(std::istreambuf_iterator<char>(response->content), {});

#ifdef __APPLE__
  constexpr auto expected_platform = "<HostPlatform>macos</HostPlatform>";
#elif defined(_WIN32)
  constexpr auto expected_platform = "<HostPlatform>windows</HostPlatform>";
#else
  constexpr auto expected_platform = "<HostPlatform>linux</HostPlatform>";
#endif
  EXPECT_NE(body.find(expected_platform), std::string::npos) << body;
}

TEST_F(ClientAuthorizationTest, ServerInfoExposesTrackpadPreferencesAndPreservesMoonlightXml) {
  const auto server_credentials = crypto::gen_creds("Sunshine test host", 2048);
  const auto client_credentials = test_utils::certificates::generate_ca_credentials("Sunshine trackpad prefs client");
  const auto client_id = nvhttp::test_support::add_client("client", client_credentials.x509, true);
  ASSERT_FALSE(client_id.empty());

  const auto directory = fs::path {SUNSHINE_TEST_BIN_DIR} / "nvhttp_serverinfo_trackpad_test";
  std::error_code ec;
  fs::remove_all(directory, ec);
  ASSERT_TRUE(fs::create_directories(directory));
  auto cleanup_directory = util::fail_guard([&directory] {
    std::error_code remove_error;
    fs::remove_all(directory, remove_error);
  });

  const auto write_pem = [&directory](const char *name, const std::string &content) {
    const auto path = directory / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << content;
    return path.string();
  };

  const auto server_cert = write_pem("server.cert", server_credentials.x509);
  const auto server_key = write_pem("server.key", server_credentials.pkey);
  const auto client_cert = write_pem("client.cert", client_credentials.x509);
  const auto client_key = write_pem("client.key", client_credentials.pkey);

  std::shared_ptr<SimpleWeb::ScopeRunner> handler_scope;
  auto server = nvhttp::test_support::make_https_server(server_cert, server_key, handler_scope, true);
  server->config.address = "127.0.0.1";
  server->config.port = 0;

  std::promise<unsigned short> port_promise;
  auto port_future = port_promise.get_future();
  std::thread server_thread([&server, &port_promise] {
    server->start([&port_promise](unsigned short bound_port) {
      port_promise.set_value(bound_port);
    });
  });
  auto stop_server = util::fail_guard([&server, &server_thread] {
    server->stop();
    if (server_thread.joinable()) {
      server_thread.join();
    }
  });

  const auto port = port_future.get();
  SimpleWeb::Client<SimpleWeb::HTTPS> client("127.0.0.1:" + std::to_string(port), false, client_cert, client_key);
  const auto response = client.request("GET", "/serverinfo?uniqueid=0123456789ABCDEF");
  ASSERT_NE(response, nullptr);
  const std::string body(std::istreambuf_iterator<char>(response->content), {});

  boost::property_tree::ptree tree;
  std::istringstream xml_stream(body);
  ASSERT_NO_THROW(boost::property_tree::read_xml(xml_stream, tree)) << body;

  EXPECT_EQ(tree.get<int>("root.<xmlattr>.status_code"), 200);
  EXPECT_TRUE(tree.get_optional<std::string>("root.hostname").has_value());
  EXPECT_TRUE(tree.get_optional<std::string>("root.appversion").has_value());
  EXPECT_TRUE(tree.get_optional<std::string>("root.GfeVersion").has_value());
  EXPECT_TRUE(tree.get_optional<std::string>("root.uniqueid").has_value());
  EXPECT_TRUE(tree.get_optional<int>("root.HttpsPort").has_value());
  EXPECT_TRUE(tree.get_optional<int>("root.ExternalPort").has_value());
  EXPECT_EQ(tree.get<int>("root.PairStatus"), 1);
  EXPECT_TRUE(tree.get_optional<int>("root.currentgame").has_value());
  EXPECT_TRUE(tree.get_optional<std::string>("root.state").has_value());

  const auto three_finger_drag = tree.get_optional<std::string>("root.HostTrackpadThreeFingerDrag");
  const auto natural_scroll = tree.get_optional<std::string>("root.HostNaturalScroll");
  ASSERT_TRUE(three_finger_drag.has_value()) << body;
  ASSERT_TRUE(natural_scroll.has_value()) << body;
  EXPECT_TRUE(*three_finger_drag == "0" || *three_finger_drag == "1") << *three_finger_drag;
  EXPECT_TRUE(*natural_scroll == "0" || *natural_scroll == "1") << *natural_scroll;

#ifdef __APPLE__
  const auto expected_prefs = platf::macos::read_trackpad_preferences();
  EXPECT_EQ(*three_finger_drag, expected_prefs.three_finger_drag ? "1" : "0");
  EXPECT_EQ(*natural_scroll, expected_prefs.natural_scroll ? "1" : "0");
#else
  EXPECT_EQ(*three_finger_drag, "0");
  EXPECT_EQ(*natural_scroll, "0");
#endif
}

#ifdef __APPLE__
TEST(MacosTrackpadPreferencesTest, ResolvesDefaultsAndOverrides) {
  const auto defaults = platf::macos::resolve_trackpad_preferences(std::nullopt, std::nullopt, std::nullopt);
  EXPECT_FALSE(defaults.three_finger_drag);
  EXPECT_TRUE(defaults.natural_scroll);

  const auto builtin_only = platf::macos::resolve_trackpad_preferences(true, std::nullopt, false);
  EXPECT_TRUE(builtin_only.three_finger_drag);
  EXPECT_FALSE(builtin_only.natural_scroll);

  const auto bluetooth_only = platf::macos::resolve_trackpad_preferences(false, true, true);
  EXPECT_TRUE(bluetooth_only.three_finger_drag);
  EXPECT_TRUE(bluetooth_only.natural_scroll);

  const auto explicitly_disabled = platf::macos::resolve_trackpad_preferences(false, false, false);
  EXPECT_FALSE(explicitly_disabled.three_finger_drag);
  EXPECT_FALSE(explicitly_disabled.natural_scroll);
}
#endif
