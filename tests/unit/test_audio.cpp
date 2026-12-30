/**
 * @file tests/unit/test_audio.cpp
 * @brief Test src/audio.*.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <cmath>
#include <numbers>

// local includes
#include <src/audio.h>
#include <src/rtsp.h>
#include <src/stream.h>

namespace audio {
  void encodeThread(std::shared_ptr<safe::queue_t<std::vector<float>>> samples, config_t config, stream::session_t *channel_data);
}

using namespace audio;

TEST(AudioLayoutTest, CustomMappingRemainsContiguousAndUsesAllEightChannels) {
  const stream_params_t params {8, 6, 2, {0, 1, 4, 5, 2, 3, 6, 7}};
  auto copy = params;
  EXPECT_EQ(copy.channelCount, 8);
  EXPECT_EQ(copy.streams, 6);
  EXPECT_EQ(copy.coupledStreams, 2);
  EXPECT_EQ(copy.mapping.size(), 8U);
  EXPECT_EQ(copy.mapping.back(), 7);
  EXPECT_EQ(copy.mapping.data() + 7, &copy.mapping[7]);
  copy.mapping[0] = 7;
  EXPECT_EQ(params.mapping[0], 0);
  EXPECT_EQ(stream_configs.size(), MAX_STREAM_CONFIG);
  EXPECT_EQ(stream_configs[HIGH_SURROUND71].channelCount, 8);
}

TEST(AudioPacketSessionTest, EncoderPreservesTheReceivingSession) {
  stream::config_t stream_config {};
  rtsp_stream::launch_session_t launch_session {};
  launch_session.gcm_key.resize(16);
  launch_session.iv.resize(16);
  auto session = stream::session::alloc(stream_config, launch_session);
  ASSERT_NE(session.get(), nullptr);
  config_t config {.packetDuration = 5, .channels = 2, .mask = 0x3};
  auto samples = std::make_shared<safe::queue_t<std::vector<float>>>();
  auto packets = mail::man->queue<packet_t>(mail::audio_packets);
  std::jthread worker([&samples, &config, &session] {
    audio::encodeThread(samples, config, session.get());
  });
  auto stop_worker = util::fail_guard([&samples] {
    samples->stop();
  });
  ASSERT_TRUE(samples->raise(std::vector<float>(480, 0.0F)));
  auto packet = packets->pop(2s);
  ASSERT_TRUE(packet);
  EXPECT_EQ(packet->first, session.get());
  EXPECT_GT(packet->second.size(), 0U);
}

struct AudioTest: PlatformTestSuite, testing::WithParamInterface<std::tuple<std::basic_string_view<char>, config_t>> {
  void SetUp() override {
    BaseTest::SetUp();
    m_config = std::get<1>(GetParam());
  }

  config_t m_config;
};

constexpr std::bitset<config_t::MAX_FLAGS> config_flags(const int flag = -1) {
  auto result = std::bitset<config_t::MAX_FLAGS>();
  if (flag >= 0) {
    result.set(flag);
  }
  return result;
}

INSTANTIATE_TEST_SUITE_P(
  Configurations,
  AudioTest,
  testing::Values(
    std::make_tuple("HIGH_STEREO", config_t {.packetDuration = 5, .channels = 2, .mask = 0x3, .customStreamParams = {}, .flags = config_flags(config_t::HIGH_QUALITY)}),
    std::make_tuple("SURROUND51", config_t {.packetDuration = 5, .channels = 6, .mask = 0x3F, .customStreamParams = {}, .flags = config_flags()}),
    std::make_tuple("SURROUND71", config_t {.packetDuration = 5, .channels = 8, .mask = 0x63F, .customStreamParams = {}, .flags = config_flags()}),
    std::make_tuple("SURROUND51_CUSTOM", config_t {5, 6, 0x3F, {6, 4, 2, {0, 1, 4, 5, 2, 3}}, config_flags(config_t::CUSTOM_SURROUND_PARAMS)})
  ),
  [](const auto &info) {
    return std::string(std::get<0>(info.param));
  }
);

TEST_P(AudioTest, TestEncode) {
  // Drive encodeThread directly instead of audio::capture() so Opus encoding is
  // actually verified for every configuration without hitting CoreAudio system
  // audio taps that stall for 180-390s per test on headless macOS CI runners.
  constexpr int sample_rate = 48000;
  constexpr int num_frames = 4;
  const int channels = m_config.flags[config_t::CUSTOM_SURROUND_PARAMS] ? m_config.customStreamParams.channelCount : m_config.channels;
  const int frame_size = m_config.packetDuration * sample_rate / 1000;

  auto packets = mail::man->queue<packet_t>(mail::audio_packets);
  ASSERT_TRUE(packets->running());
  while (packets->pop(0ms)) {
  }

  auto samples = std::make_shared<safe::queue_t<std::vector<float>>>();
  std::jthread worker([&samples, this] {
    audio::encodeThread(samples, m_config, nullptr);
  });
  auto stop_worker = util::fail_guard([&samples] {
    samples->stop();
  });

  for (int frame = 0; frame < num_frames; ++frame) {
    std::vector<float> pcm(static_cast<std::size_t>(frame_size * channels));
    for (int i = 0; i < frame_size; ++i) {
      const float t = static_cast<float>(frame * frame_size + i) / static_cast<float>(sample_rate);
      for (int ch = 0; ch < channels; ++ch) {
        const float freq = 220.0F * static_cast<float>(ch + 1);
        pcm[static_cast<std::size_t>(i * channels + ch)] = 0.25F * std::sin(2.0F * std::numbers::pi_v<float> * freq * t);
      }
    }
    ASSERT_TRUE(samples->raise(std::move(pcm)));
  }

  for (int frame = 0; frame < num_frames; ++frame) {
    auto packet = packets->pop(2s);
    ASSERT_TRUE(packet) << "Timed out waiting for encoded Opus packet " << frame;
    EXPECT_EQ(packet->first, nullptr);
    EXPECT_GT(packet->second.size(), 0U);
  }
}
