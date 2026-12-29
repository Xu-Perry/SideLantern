/**
 * @file tests/unit/platform/macos/test_vt_encoder.mm
 * @brief Unit tests for src/platform/macos/vt_encoder.*.
 */
// Only compile these tests on macOS
#ifdef __APPLE__
  // test includes
  #include "../../../tests_common.h"

  // standard includes
  #include <chrono>
  #include <cmath>
  #include <cstdarg>
  #include <cstdint>
  #include <cstring>
  #include <limits>
  #include <memory>
  #include <mutex>
  #include <string>
  #include <type_traits>
  #include <vector>

  // lib includes
  #import <CoreMedia/CoreMedia.h>
  #import <CoreVideo/CoreVideo.h>
  #import <VideoToolbox/VideoToolbox.h>
extern "C" {
  #include <libavcodec/avcodec.h>
  #include <libavutil/frame.h>
  #include <libavutil/log.h>
  #include <libavutil/opt.h>
}

  // local includes
  #include <src/platform/macos/av_img_t.h>
  #include <src/platform/macos/vt_encoder.h>
  #include <src/video.h>

namespace {
  /**
   * @brief Releases a CoreFoundation object owned by a unique pointer.
   */
  struct cf_release_t {
    /**
     * @brief Release the object.
     *
     * @param object CoreFoundation object to release.
     */
    void operator()(CFTypeRef object) const {
      CFRelease(object);
    }
  };

  /**
   * @brief Owning pointer for a CoreFoundation object.
   */
  template<class T>
  using cf_ptr = std::unique_ptr<std::remove_pointer_t<T>, cf_release_t>;

  using bytes_t = std::vector<uint8_t>;

  // Parameter sets of a 64x64 stream produced by the VideoToolbox hardware encoder.
  const bytes_t h264_sps = {0x27, 0x64, 0x00, 0x0b, 0xac, 0x56, 0x2c, 0x30, 0xde, 0x04, 0x18, 0x45};
  const bytes_t h264_pps = {0x28, 0xee, 0x3c, 0xb0};
  const bytes_t hevc_vps = {0x40, 0x01, 0x0c, 0x01, 0xff, 0xff, 0x01, 0x60, 0x00, 0x00, 0x03, 0x00, 0xb0, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x1e, 0x15, 0xc0, 0x90};
  const bytes_t hevc_sps = {0x42, 0x01, 0x01, 0x01, 0x60, 0x00, 0x00, 0x03, 0x00, 0xb0, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x1e, 0xa0, 0x14, 0x20, 0x41, 0xc1, 0x8f, 0x88, 0x15, 0xee, 0x45, 0x95, 0x10};
  const bytes_t hevc_pps = {0x44, 0x01, 0xc0, 0x2c, 0xbc, 0x14, 0xc9};

  const bytes_t h264_idr_slice = {0x65, 0x88, 0x84, 0x00};
  const bytes_t h264_inter_slice = {0x41, 0x9a, 0x02};
  const bytes_t h264_sei = {0x06, 0x05, 0x01, 0x80};
  const bytes_t hevc_idr_slice = {0x26, 0x01, 0xaf, 0x13};

  /**
   * @brief Create an H.264 format description from parameter sets.
   *
   * @param parameter_sets Parameter sets in the order they are stored.
   * @param nal_length_size Size of the AVCC NAL length prefix in bytes.
   * @return Format description.
   */
  cf_ptr<CMFormatDescriptionRef> make_h264_format(const std::vector<bytes_t> &parameter_sets, int nal_length_size = 4) {
    std::vector<const uint8_t *> pointers;
    std::vector<size_t> sizes;
    for (const auto &parameter_set : parameter_sets) {
      pointers.push_back(parameter_set.data());
      sizes.push_back(parameter_set.size());
    }
    CMFormatDescriptionRef format = nullptr;
    EXPECT_EQ(CMVideoFormatDescriptionCreateFromH264ParameterSets(kCFAllocatorDefault, pointers.size(), pointers.data(), sizes.data(), nal_length_size, &format), noErr);
    return cf_ptr<CMFormatDescriptionRef> {format};
  }

  /**
   * @brief Create an HEVC format description from the VPS, SPS and PPS fixtures.
   *
   * @return Format description.
   */
  cf_ptr<CMFormatDescriptionRef> make_hevc_format() {
    const uint8_t *pointers[] = {hevc_vps.data(), hevc_sps.data(), hevc_pps.data()};
    const size_t sizes[] = {hevc_vps.size(), hevc_sps.size(), hevc_pps.size()};
    CMFormatDescriptionRef format = nullptr;
    EXPECT_EQ(CMVideoFormatDescriptionCreateFromHEVCParameterSets(kCFAllocatorDefault, 3, pointers, sizes, 4, nullptr, &format), noErr);
    return cf_ptr<CMFormatDescriptionRef> {format};
  }

  /**
   * @brief Frame NAL units with big-endian length prefixes.
   *
   * @param nals NAL units to frame.
   * @param nal_length_size Size of each length prefix in bytes.
   * @return AVCC payload.
   */
  bytes_t avcc(const std::vector<bytes_t> &nals, int nal_length_size = 4) {
    bytes_t payload;
    for (const auto &nal : nals) {
      for (int shift = (nal_length_size - 1) * 8; shift >= 0; shift -= 8) {
        payload.push_back(static_cast<uint8_t>(nal.size() >> shift));
      }
      payload.insert(payload.end(), nal.begin(), nal.end());
    }
    return payload;
  }

  /**
   * @brief Frame NAL units with Annex-B start codes.
   *
   * @param nals NAL units to frame.
   * @return Annex-B byte stream.
   */
  bytes_t annexb(const std::vector<bytes_t> &nals) {
    bytes_t stream;
    for (const auto &nal : nals) {
      stream.insert(stream.end(), {0, 0, 0, 1});
      stream.insert(stream.end(), nal.begin(), nal.end());
    }
    return stream;
  }

  /**
   * @brief Create a block buffer holding a copy of the given bytes.
   *
   * @param bytes Bytes to copy.
   * @return Block buffer.
   */
  cf_ptr<CMBlockBufferRef> make_block(const bytes_t &bytes) {
    CMBlockBufferRef block = nullptr;
    EXPECT_EQ(CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, bytes.size(), kCFAllocatorDefault, nullptr, 0, bytes.size(), 0, &block), kCMBlockBufferNoErr);
    EXPECT_EQ(CMBlockBufferReplaceDataBytes(bytes.data(), block, 0, bytes.size()), kCMBlockBufferNoErr);
    return cf_ptr<CMBlockBufferRef> {block};
  }

  /**
   * @brief Create a single-sample buffer as delivered by a compression session.
   *
   * @param format Format description, or null.
   * @param payload AVCC payload; no data buffer is attached when empty.
   * @param split When nonzero, store the payload in two memory blocks split at this offset.
   * @return Sample buffer.
   */
  cf_ptr<CMSampleBufferRef> make_sample(CMFormatDescriptionRef format, const bytes_t &payload, size_t split = 0) {
    cf_ptr<CMBlockBufferRef> block;
    if (split) {
      CMBlockBufferRef parent = nullptr;
      EXPECT_EQ(CMBlockBufferCreateEmpty(kCFAllocatorDefault, 2, 0, &parent), kCMBlockBufferNoErr);
      block.reset(parent);
      for (const auto &part : {bytes_t(payload.begin(), payload.begin() + split), bytes_t(payload.begin() + split, payload.end())}) {
        auto child = make_block(part);
        EXPECT_EQ(CMBlockBufferAppendBufferReference(parent, child.get(), 0, part.size(), 0), kCMBlockBufferNoErr);
      }
    } else if (!payload.empty()) {
      block = make_block(payload);
    }

    CMSampleBufferRef sample = nullptr;
    const size_t sample_size = payload.size();
    EXPECT_EQ(CMSampleBufferCreateReady(kCFAllocatorDefault, block.get(), format, block ? 1 : 0, 0, nullptr, block ? 1 : 0, block ? &sample_size : nullptr, &sample), noErr);
    return cf_ptr<CMSampleBufferRef> {sample};
  }

  /**
   * @brief Create an IOSurface-backed NV12 image matching macOS capture buffers.
   *
   * @param width Image width in pixels.
   * @param height Image height in pixels.
   * @return Populated av_img_t wrapping the CoreMedia sample buffer.
   */
  std::unique_ptr<platf::av_img_t> make_nv12_av_img(int width, int height) {
    CFMutableDictionaryRef io_surface_props = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    cf_ptr<CFDictionaryRef> io_surface_props_guard {io_surface_props};
    CFMutableDictionaryRef pixel_attrs = CFDictionaryCreateMutable(kCFAllocatorDefault, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    cf_ptr<CFDictionaryRef> pixel_attrs_guard {pixel_attrs};
    CFDictionarySetValue(pixel_attrs, kCVPixelBufferIOSurfacePropertiesKey, io_surface_props);

    CVPixelBufferRef raw_pixel_buffer = nullptr;
    EXPECT_EQ(CVPixelBufferCreate(kCFAllocatorDefault, width, height, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, pixel_attrs, &raw_pixel_buffer), kCVReturnSuccess);
    cf_ptr<CVPixelBufferRef> pixel_buffer {raw_pixel_buffer};

    if (CVPixelBufferLockBaseAddress(raw_pixel_buffer, 0) == kCVReturnSuccess) {
      for (size_t plane = 0; plane < CVPixelBufferGetPlaneCount(raw_pixel_buffer); ++plane) {
        auto *base = static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(raw_pixel_buffer, plane));
        const size_t bytes_per_row = CVPixelBufferGetBytesPerRowOfPlane(raw_pixel_buffer, plane);
        const size_t plane_height = CVPixelBufferGetHeightOfPlane(raw_pixel_buffer, plane);
        std::fill_n(base, bytes_per_row * plane_height, static_cast<uint8_t>(plane == 0 ? 16 : 128));
      }
      CVPixelBufferUnlockBaseAddress(raw_pixel_buffer, 0);
    }

    CMVideoFormatDescriptionRef raw_format = nullptr;
    EXPECT_EQ(CMVideoFormatDescriptionCreateForImageBuffer(kCFAllocatorDefault, raw_pixel_buffer, &raw_format), noErr);
    cf_ptr<CMFormatDescriptionRef> format {raw_format};

    CMSampleTimingInfo timing = {kCMTimeInvalid, kCMTimeInvalid, kCMTimeInvalid};
    CMSampleBufferRef raw_sample = nullptr;
    EXPECT_EQ(CMSampleBufferCreateForImageBuffer(kCFAllocatorDefault, raw_pixel_buffer, true, nullptr, nullptr, raw_format, &timing, &raw_sample), noErr);
    cf_ptr<CMSampleBufferRef> sample {raw_sample};

    auto img = std::make_unique<platf::av_img_t>();
    img->sample_buffer = std::make_shared<platf::av_sample_buf_t>(raw_sample);
    img->pixel_buffer = std::make_shared<platf::av_pixel_buf_t>(img->sample_buffer->buf);
    img->data = nullptr;
    img->width = width;
    img->height = height;
    img->row_pitch = static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(img->pixel_buffer->buf, 0));
    img->pixel_pitch = 1;
    return img;
  }
}  // namespace

TEST(VTEncoder, H264IdrPrependsParameterSets) {
  auto format = make_h264_format({h264_sps, h264_pps});
  auto sample = make_sample(format.get(), avcc({h264_sei, h264_idr_slice}));

  bytes_t out;
  ASSERT_TRUE(platf::vt::append_annexb(sample.get(), true, out));
  EXPECT_EQ(out, annexb({h264_sps, h264_pps, h264_sei, h264_idr_slice}));
}

TEST(VTEncoder, H264InterFrameOmitsParameterSets) {
  auto format = make_h264_format({h264_sps, h264_pps});
  auto sample = make_sample(format.get(), avcc({h264_inter_slice, h264_inter_slice}));

  bytes_t out;
  ASSERT_TRUE(platf::vt::append_annexb(sample.get(), false, out));
  EXPECT_EQ(out, annexb({h264_inter_slice, h264_inter_slice}));
}

TEST(VTEncoder, HevcIdrPrependsVpsSpsPps) {
  auto format = make_hevc_format();
  auto sample = make_sample(format.get(), avcc({hevc_idr_slice}));

  bytes_t out;
  ASSERT_TRUE(platf::vt::append_annexb(sample.get(), true, out));
  EXPECT_EQ(out, annexb({hevc_vps, hevc_sps, hevc_pps, hevc_idr_slice}));
}

TEST(VTEncoder, HonorsTwoByteNalLengths) {
  auto format = make_h264_format({h264_sps, h264_pps}, 2);
  auto sample = make_sample(format.get(), avcc({h264_sei, h264_inter_slice}, 2));

  bytes_t out;
  ASSERT_TRUE(platf::vt::append_annexb(sample.get(), false, out));
  EXPECT_EQ(out, annexb({h264_sei, h264_inter_slice}));
}

TEST(VTEncoder, ConvertsNoncontiguousBlockBuffers) {
  auto format = make_h264_format({h264_sps, h264_pps});
  const auto payload = avcc({h264_sei, h264_idr_slice});
  // Split inside the second length prefix so neither block holds a whole NAL unit.
  auto sample = make_sample(format.get(), payload, 4 + h264_sei.size() + 2);

  bytes_t out;
  ASSERT_TRUE(platf::vt::append_annexb(sample.get(), true, out));
  EXPECT_EQ(out, annexb({h264_sps, h264_pps, h264_sei, h264_idr_slice}));
}

TEST(VTEncoder, AppendsAfterExistingOutput) {
  auto format = make_h264_format({h264_sps, h264_pps});
  auto sample = make_sample(format.get(), avcc({h264_inter_slice}));

  bytes_t out = {0xaa, 0xbb};
  ASSERT_TRUE(platf::vt::append_annexb(sample.get(), false, out));
  auto expected = annexb({h264_inter_slice});
  expected.insert(expected.begin(), {0xaa, 0xbb});
  EXPECT_EQ(out, expected);
}

TEST(VTEncoder, RejectsTruncatedNal) {
  auto format = make_h264_format({h264_sps, h264_pps});
  // The second length prefix promises three bytes, but only two follow.
  auto payload = avcc({h264_inter_slice});
  payload.insert(payload.end(), {0, 0, 0, 3, 0x41, 0x9a});
  auto sample = make_sample(format.get(), payload);

  bytes_t out = {0xaa};
  EXPECT_FALSE(platf::vt::append_annexb(sample.get(), true, out));
  EXPECT_EQ(out, bytes_t {0xaa});
}

TEST(VTEncoder, RejectsZeroLengthNal) {
  auto format = make_h264_format({h264_sps, h264_pps});
  auto payload = avcc({h264_inter_slice});
  payload.insert(payload.end(), {0, 0, 0, 0});
  auto sample = make_sample(format.get(), payload);

  bytes_t out;
  EXPECT_FALSE(platf::vt::append_annexb(sample.get(), false, out));
  EXPECT_TRUE(out.empty());
}

TEST(VTEncoder, RejectsTrailingPartialLengthPrefix) {
  auto format = make_h264_format({h264_sps, h264_pps});
  auto payload = avcc({h264_inter_slice});
  payload.insert(payload.end(), {0, 0});
  auto sample = make_sample(format.get(), payload);

  bytes_t out;
  EXPECT_FALSE(platf::vt::append_annexb(sample.get(), false, out));
  EXPECT_TRUE(out.empty());
}

TEST(VTEncoder, RejectsSampleWithoutFormatDescription) {
  auto sample = make_sample(nullptr, avcc({h264_inter_slice}));

  bytes_t out;
  EXPECT_FALSE(platf::vt::append_annexb(sample.get(), false, out));
  EXPECT_TRUE(out.empty());
}

TEST(VTEncoder, RejectsFormatWithoutParameterSets) {
  CMVideoFormatDescriptionRef raw_format = nullptr;
  ASSERT_EQ(CMVideoFormatDescriptionCreate(kCFAllocatorDefault, kCMVideoCodecType_H264, 64, 64, nullptr, &raw_format), noErr);
  cf_ptr<CMFormatDescriptionRef> format {raw_format};
  auto sample = make_sample(format.get(), avcc({h264_inter_slice}));

  bytes_t out;
  EXPECT_FALSE(platf::vt::append_annexb(sample.get(), false, out));
  EXPECT_TRUE(out.empty());
}

TEST(VTEncoder, RejectsSampleWithoutDataBuffer) {
  auto format = make_h264_format({h264_sps, h264_pps});
  auto sample = make_sample(format.get(), {});

  bytes_t out;
  EXPECT_FALSE(platf::vt::append_annexb(sample.get(), true, out));
  EXPECT_TRUE(out.empty());
}

TEST(VTEncoder, TriesLowLatencyFirstExceptForHevcOnIntel) {
  EXPECT_TRUE(platf::vt::try_low_latency(kCMVideoCodecType_H264, true));
  EXPECT_TRUE(platf::vt::try_low_latency(kCMVideoCodecType_HEVC, true));
  EXPECT_TRUE(platf::vt::try_low_latency(kCMVideoCodecType_H264, false));
  EXPECT_FALSE(platf::vt::try_low_latency(kCMVideoCodecType_HEVC, false));
}

TEST(VTEncoder, ShouldTryLowLatencyRcSkipsHighPixelRateHevcOnly) {
  // HEVC at or below 4K60 (497,664,000 pixels/s) keeps low-latency rate control.
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(1920, 1080, 60, true));
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(1920, 1080, 120, true));
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(2560, 1440, 60, true));
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(2560, 1440, 120, true));
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(3840, 2160, 60, true));

  // HEVC strictly above 4K60 starts directly on standard rate control + speed priority.
  EXPECT_FALSE(platf::vt::should_try_low_latency_rc(3840, 2160, 61, true));
  EXPECT_FALSE(platf::vt::should_try_low_latency_rc(3840, 2160, 90, true));
  EXPECT_FALSE(platf::vt::should_try_low_latency_rc(3840, 2160, 120, true));
  EXPECT_FALSE(platf::vt::should_try_low_latency_rc(5120, 2880, 60, true));

  // H.264 is unaffected regardless of resolution or frame rate.
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(3840, 2160, 90, false));
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(3840, 2160, 120, false));
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(5120, 2880, 60, false));

  // Non-positive dimensions or frame rate preserve the default without crashing.
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(0, 2160, 120, true));
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(3840, 0, 120, true));
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(3840, 2160, 0, true));
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(-3840, 2160, 120, true));
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(3840, -2160, 120, true));
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(3840, 2160, -120, true));
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(std::numeric_limits<int>::min(), 2160, 120, true));

  // Large positive inputs must not overflow uint64_t and wrap below the threshold.
  EXPECT_FALSE(platf::vt::should_try_low_latency_rc(std::numeric_limits<int>::max(), std::numeric_limits<int>::max(), 60, true));
  EXPECT_FALSE(platf::vt::should_try_low_latency_rc(std::numeric_limits<int>::max(), std::numeric_limits<int>::max(), std::numeric_limits<int>::max(), true));
  EXPECT_TRUE(platf::vt::should_try_low_latency_rc(std::numeric_limits<int>::max(), std::numeric_limits<int>::max(), 60, false));
}

TEST(VTEncoder, Hevc4K120StartsDirectlyOnStandardRateControl) {
  auto device = platf::vt::make_encode_device(platf::pix_fmt_e::nv12, nullptr, nullptr);
  ASSERT_NE(device, nullptr);
  EXPECT_FALSE(platf::vt::using_low_latency_rc(*device));

  video::config_t config {};
  config.width = 3840;
  config.height = 2160;
  config.framerate = 120;
  config.bitrate = 40000;
  config.videoFormat = 1;  // HEVC
  const video::sunshine_colorspace_t colorspace {video::colorspace_e::rec709, false, 8};

  if (!device->init_encoder(config, colorspace)) {
    GTEST_SKIP() << "Hardware VideoToolbox HEVC encoder unavailable in this environment";
  }

  // Must start on standard RC immediately on creation without waiting for drop fallback.
  EXPECT_FALSE(platf::vt::using_low_latency_rc(*device));

  // 1080p60 HEVC stays on low-latency RC when hardware supports it.
  auto ll_device = platf::vt::make_encode_device(platf::pix_fmt_e::nv12, nullptr, nullptr);
  ASSERT_NE(ll_device, nullptr);
  video::config_t ll_config = config;
  ll_config.width = 1920;
  ll_config.height = 1080;
  ll_config.framerate = 60;
  ll_config.bitrate = 20000;
  if (!ll_device->init_encoder(ll_config, colorspace)) {
    GTEST_SKIP() << "Hardware VideoToolbox HEVC 1080p60 encoder unavailable in this environment";
  }
  #if defined(__arm64__) || defined(__aarch64__)
  EXPECT_TRUE(platf::vt::using_low_latency_rc(*ll_device));
  #else
  EXPECT_FALSE(platf::vt::using_low_latency_rc(*ll_device));
  #endif
}

TEST(VTEncoder, CoderSettingMapsToH264EntropyMode) {
  EXPECT_EQ(platf::vt::h264_entropy_mode(1), kVTH264EntropyMode_CABAC);
  EXPECT_EQ(platf::vt::h264_entropy_mode(2), kVTH264EntropyMode_CAVLC);
  // auto parses to 0; the built-in default is -1.
  EXPECT_EQ(platf::vt::h264_entropy_mode(0), nullptr);
  EXPECT_EQ(platf::vt::h264_entropy_mode(-1), nullptr);
}

TEST(VTEncoder, H264ExpectedFrameRateIsCappedAtLevel52) {
  // 3840x2160 is 32400 macroblocks; level 5.2 allows 2073600 per second.
  EXPECT_EQ(platf::vt::expected_frame_rate(kCMVideoCodecType_H264, 3840, 2160, 120), 64);
  EXPECT_EQ(platf::vt::expected_frame_rate(kCMVideoCodecType_H264, 3840, 2160, 90), 64);
  // 2560x1440 is 14400 macroblocks.
  EXPECT_EQ(platf::vt::expected_frame_rate(kCMVideoCodecType_H264, 2560, 1440, 240), 144);
}

TEST(VTEncoder, H264ExpectedFrameRateWithinLevel52IsUnchanged) {
  EXPECT_EQ(platf::vt::expected_frame_rate(kCMVideoCodecType_H264, 3840, 2160, 60), 60);
  EXPECT_EQ(platf::vt::expected_frame_rate(kCMVideoCodecType_H264, 1920, 1080, 120), 120);
  // Partial macroblocks round up: 1920x1080 is 120x68 macroblocks.
  EXPECT_EQ(platf::vt::expected_frame_rate(kCMVideoCodecType_H264, 1920, 1080, 300), 254);
}

TEST(VTEncoder, OtherCodecsAndInvalidSizesAreNotCapped) {
  EXPECT_EQ(platf::vt::expected_frame_rate(kCMVideoCodecType_HEVC, 3840, 2160, 120), 120);
  EXPECT_EQ(platf::vt::expected_frame_rate(kCMVideoCodecType_H264, 0, 2160, 120), 120);
}

TEST(VTEncoder, ScalesMismatchedPixelBufferAndEncodesIdr) {
  int configured_width = 0;
  int configured_height = 0;
  int configured_fps = 0;
  int selected_pixel_format = 0;

  auto device = platf::vt::make_encode_device(
    platf::pix_fmt_e::nv12,
    [&](int width, int height, int frame_rate) {
      configured_width = width;
      configured_height = height;
      configured_fps = frame_rate;
    },
    [&](int pixel_format) {
      selected_pixel_format = pixel_format;
    }
  );
  ASSERT_NE(device, nullptr);
  EXPECT_EQ(selected_pixel_format, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);

  video::config_t config {};
  config.width = 640;
  config.height = 360;
  config.framerate = 30;
  config.bitrate = 4000;
  config.videoFormat = 0;
  const video::sunshine_colorspace_t colorspace {video::colorspace_e::rec709, false, 8};

  if (!device->init_encoder(config, colorspace)) {
    GTEST_SKIP() << "Hardware VideoToolbox H.264 encoder unavailable in this environment";
  }

  EXPECT_EQ(configured_width, 640);
  EXPECT_EQ(configured_height, 360);
  EXPECT_EQ(configured_fps, 30);

  auto mismatched = make_nv12_av_img(1280, 720);
  ASSERT_EQ(device->convert(*mismatched), 0);
  const auto scaled_frame = device->encode_frame(1, true);
  EXPECT_FALSE(scaled_frame.data.empty());
  EXPECT_EQ(scaled_frame.frame_index, 1u);
  EXPECT_TRUE(scaled_frame.idr);

  auto matching = make_nv12_av_img(640, 360);
  ASSERT_EQ(device->convert(*matching), 0);
  const auto native_frame = device->encode_frame(2, false);
  EXPECT_FALSE(native_frame.data.empty());
  EXPECT_EQ(native_frame.frame_index, 2u);
}

TEST(VTEncoder, FailedInitDoesNotMutateCaptureConfig) {
  bool capture_configured = false;
  auto device = platf::vt::make_encode_device(
    platf::pix_fmt_e::nv12,
    [&](int, int, int) {
      capture_configured = true;
    },
    nullptr
  );
  ASSERT_NE(device, nullptr);

  video::config_t config {};
  config.width = 1920;
  config.height = 1080;
  config.framerate = 60;
  config.bitrate = 10000;
  config.videoFormat = 2;  // AV1 is unsupported by the native VideoToolbox backend.
  const video::sunshine_colorspace_t colorspace {video::colorspace_e::rec709, false, 8};

  EXPECT_FALSE(device->init_encoder(config, colorspace));
  EXPECT_FALSE(capture_configured);
}

TEST(VTEncoder, LowLatencyDropTrackerIgnoresSingleAndSpacedDrops) {
  using namespace std::chrono_literals;
  platf::vt::low_latency_drop_tracker_t tracker;
  const auto t0 = platf::vt::low_latency_drop_tracker_t::time_point_t {};
  const auto after_warmup = t0 + platf::vt::low_latency_drop_tracker_t::STARTUP_GRACE_PERIOD;

  EXPECT_TRUE(tracker.in_warmup(t0));
  EXPECT_FALSE(tracker.should_fallback());
  EXPECT_EQ(tracker.recent_drops(), 0u);

  // Start the warm-up clock and advance past the grace period.
  EXPECT_FALSE(tracker.record(false, t0));
  EXPECT_FALSE(tracker.in_warmup(after_warmup));

  EXPECT_FALSE(tracker.record(false, after_warmup));
  EXPECT_FALSE(tracker.record(true, after_warmup + 1ms));
  EXPECT_EQ(tracker.recent_drops(), 1u);
  EXPECT_EQ(tracker.consecutive_drops, 1u);
  EXPECT_FALSE(tracker.should_fallback());

  for (int i = 0; i < 14; ++i) {
    EXPECT_FALSE(tracker.record(false, after_warmup + std::chrono::milliseconds(i + 2)));
  }
  EXPECT_EQ(tracker.recent_drops(), 1u);
  EXPECT_EQ(tracker.consecutive_drops, 0u);

  // Pushing one more non-dropped frame shifts the old drop out of the 15-frame window.
  EXPECT_FALSE(tracker.record(false, after_warmup + 16ms));
  EXPECT_EQ(tracker.recent_drops(), 0u);

  // Two drops within the window still do not trigger fallback.
  EXPECT_FALSE(tracker.record(true, after_warmup + 17ms));
  EXPECT_FALSE(tracker.record(false, after_warmup + 18ms));
  EXPECT_FALSE(tracker.record(true, after_warmup + 19ms));
  EXPECT_EQ(tracker.recent_drops(), 2u);
  EXPECT_FALSE(tracker.should_fallback());
}

TEST(VTEncoder, LowLatencyDropTrackerIgnoresStartupBurstDropsDuringWarmup) {
  using namespace std::chrono_literals;
  platf::vt::low_latency_drop_tracker_t tracker;
  const auto t0 = platf::vt::low_latency_drop_tracker_t::time_point_t {};

  // Reproduce live 4K120 immediate_idr startup burst: 3-4 drops within warm-up must NOT trigger fallback.
  EXPECT_FALSE(tracker.record(true, t0));
  EXPECT_FALSE(tracker.record(true, t0 + 7ms));
  EXPECT_FALSE(tracker.record(true, t0 + 15ms));
  EXPECT_FALSE(tracker.record(true, t0 + 22ms));
  EXPECT_TRUE(tracker.in_warmup(t0 + 22ms));
  EXPECT_EQ(tracker.recent_drops(), 0u);
  EXPECT_EQ(tracker.consecutive_drops, 0u);
  EXPECT_EQ(tracker.warmup_zero_encode_drops, 4u);
  EXPECT_FALSE(tracker.should_fallback());

  // Startup burst drops must not pollute the post-warm-up sliding window either.
  const auto after_grace = t0 + platf::vt::low_latency_drop_tracker_t::STARTUP_GRACE_PERIOD;
  EXPECT_FALSE(tracker.in_warmup(after_grace));
  EXPECT_FALSE(tracker.record(true, after_grace));
  EXPECT_EQ(tracker.recent_drops(), 1u);
  EXPECT_FALSE(tracker.should_fallback());
  EXPECT_FALSE(tracker.record(true, after_grace + 8ms));
  EXPECT_EQ(tracker.recent_drops(), 2u);
  EXPECT_FALSE(tracker.should_fallback());
  EXPECT_TRUE(tracker.record(true, after_grace + 16ms));
  EXPECT_EQ(tracker.recent_drops(), 3u);
  EXPECT_TRUE(tracker.should_fallback());
}

TEST(VTEncoder, LowLatencyDropTrackerFallsBackOnZeroEncodeStartupDrops) {
  using namespace std::chrono_literals;
  platf::vt::low_latency_drop_tracker_t tracker;
  const auto t0 = platf::vt::low_latency_drop_tracker_t::time_point_t {};

  // Sustained zero-encoded-frame drops must fall back within validate_config()'s probe budget (5 drops).
  for (std::size_t i = 0; i + 1 < platf::vt::low_latency_drop_tracker_t::STARTUP_ZERO_ENCODE_FALLBACK_DROPS; ++i) {
    EXPECT_FALSE(tracker.record(true, t0 + std::chrono::milliseconds(i * 5)));
    EXPECT_FALSE(tracker.should_fallback());
  }
  EXPECT_TRUE(tracker.in_warmup(t0 + 25ms));
  EXPECT_TRUE(tracker.record(true, t0 + 25ms));
  EXPECT_TRUE(tracker.should_fallback());
  EXPECT_EQ(tracker.warmup_zero_encode_drops, platf::vt::low_latency_drop_tracker_t::STARTUP_ZERO_ENCODE_FALLBACK_DROPS);

  // Once at least one frame encodes during warm-up, transient bursts stay protected throughout warm-up.
  tracker.reset(t0);
  EXPECT_EQ(tracker.warmup_zero_encode_drops, 0u);
  EXPECT_FALSE(tracker.record(true, t0));
  EXPECT_FALSE(tracker.record(true, t0 + 5ms));
  EXPECT_FALSE(tracker.record(true, t0 + 10ms));
  EXPECT_FALSE(tracker.record(true, t0 + 15ms));
  EXPECT_FALSE(tracker.record(false, t0 + 20ms));
  EXPECT_EQ(tracker.warmup_encoded_frames, 1u);
  EXPECT_EQ(tracker.warmup_zero_encode_drops, 0u);
  for (int i = 0; i < 8; ++i) {
    EXPECT_FALSE(tracker.record(true, t0 + std::chrono::milliseconds(25 + i * 5)));
    EXPECT_FALSE(tracker.should_fallback());
  }
}

TEST(VTEncoder, LowLatencyDropTrackerEndsWarmupAfterSettledFrames) {
  using namespace std::chrono_literals;
  platf::vt::low_latency_drop_tracker_t tracker;
  const auto t0 = platf::vt::low_latency_drop_tracker_t::time_point_t {};

  // Encoding STARTUP_WARMUP_FRAMES non-dropped frames ends warm-up even before STARTUP_GRACE_PERIOD elapses.
  for (std::size_t i = 0; i < platf::vt::low_latency_drop_tracker_t::STARTUP_WARMUP_FRAMES; ++i) {
    EXPECT_TRUE(tracker.in_warmup(t0 + std::chrono::milliseconds(i * 5)));
    EXPECT_FALSE(tracker.record(false, t0 + std::chrono::milliseconds(i * 5)));
  }

  const auto settled_time = t0 + 200ms;
  EXPECT_LT(settled_time - t0, platf::vt::low_latency_drop_tracker_t::STARTUP_GRACE_PERIOD);
  EXPECT_FALSE(tracker.in_warmup(settled_time));

  EXPECT_FALSE(tracker.record(true, settled_time));
  EXPECT_FALSE(tracker.record(true, settled_time + 8ms));
  EXPECT_TRUE(tracker.record(true, settled_time + 16ms));
  EXPECT_TRUE(tracker.should_fallback());
}

TEST(VTEncoder, LowLatencyDropTrackerTriggersFallbackOnConsecutiveOrFrequentDrops) {
  using namespace std::chrono_literals;
  const auto t0 = platf::vt::low_latency_drop_tracker_t::time_point_t {};
  const auto after_warmup = t0 + platf::vt::low_latency_drop_tracker_t::STARTUP_GRACE_PERIOD;

  platf::vt::low_latency_drop_tracker_t consecutive;
  consecutive.reset(t0);
  EXPECT_FALSE(consecutive.record(true, after_warmup));
  EXPECT_FALSE(consecutive.record(true, after_warmup + 8ms));
  EXPECT_TRUE(consecutive.record(true, after_warmup + 16ms));
  EXPECT_EQ(consecutive.consecutive_drops, 3u);
  EXPECT_TRUE(consecutive.should_fallback());

  // Resetting clears history and restores startup warm-up for the new session.
  const auto t1 = after_warmup + 500ms;
  consecutive.reset(t1);
  EXPECT_FALSE(consecutive.should_fallback());
  EXPECT_EQ(consecutive.recent_drops(), 0u);
  EXPECT_EQ(consecutive.consecutive_drops, 0u);
  EXPECT_EQ(consecutive.warmup_encoded_frames, 0u);
  EXPECT_TRUE(consecutive.in_warmup(t1));
  EXPECT_FALSE(consecutive.record(true, t1 + 5ms));
  EXPECT_FALSE(consecutive.record(true, t1 + 10ms));
  EXPECT_FALSE(consecutive.record(true, t1 + 15ms));

  platf::vt::low_latency_drop_tracker_t spaced;
  spaced.reset(t0);
  EXPECT_FALSE(spaced.record(true, after_warmup));
  EXPECT_FALSE(spaced.record(false, after_warmup + 8ms));
  EXPECT_FALSE(spaced.record(false, after_warmup + 16ms));
  EXPECT_FALSE(spaced.record(true, after_warmup + 24ms));
  EXPECT_FALSE(spaced.record(false, after_warmup + 32ms));
  EXPECT_TRUE(spaced.record(true, after_warmup + 40ms));
  EXPECT_EQ(spaced.recent_drops(), 3u);
  EXPECT_TRUE(spaced.should_fallback());
}

TEST(VTEncoder, AvPixelBufLocksLazilyAndMovesSafely) {
  // Null sample buffer stays unlocked and rejects CPU access.
  platf::av_pixel_buf_t empty {nullptr};
  EXPECT_EQ(empty.cv_pixel_buffer(), nullptr);
  EXPECT_FALSE(empty.is_locked());
  EXPECT_FALSE(empty.lock_readonly());
  EXPECT_EQ(empty.data(), nullptr);
  EXPECT_EQ(empty.row_pitch(), 0u);

  auto img1 = make_nv12_av_img(64, 64);
  ASSERT_NE(img1->pixel_buffer, nullptr);
  EXPECT_EQ(img1->data, nullptr);
  EXPECT_NE(img1->pixel_buffer->cv_pixel_buffer(), nullptr);
  EXPECT_FALSE(img1->pixel_buffer->is_locked());

  // Move-constructing an unlocked wrapper keeps it unlocked.
  platf::av_pixel_buf_t moved_unlocked {std::move(*img1->pixel_buffer)};
  EXPECT_EQ(img1->pixel_buffer->cv_pixel_buffer(), nullptr);
  EXPECT_FALSE(img1->pixel_buffer->is_locked());
  EXPECT_NE(moved_unlocked.cv_pixel_buffer(), nullptr);
  EXPECT_FALSE(moved_unlocked.is_locked());

  // CPU access acquires the read-only lock once and subsequent calls stay idempotent.
  EXPECT_GT(moved_unlocked.row_pitch(), 0u);
  EXPECT_TRUE(moved_unlocked.is_locked());
  EXPECT_TRUE(moved_unlocked.lock_readonly());
  EXPECT_TRUE(moved_unlocked.is_locked());
  auto *base_addr = moved_unlocked.data();
  EXPECT_NE(base_addr, nullptr);
  EXPECT_TRUE(moved_unlocked.is_locked());

  // Move-assignment unlocks the previous locked buffer and transfers the new wrapper's state.
  auto img2 = make_nv12_av_img(64, 64);
  EXPECT_FALSE(img2->pixel_buffer->is_locked());
  moved_unlocked = std::move(*img2->pixel_buffer);
  EXPECT_NE(moved_unlocked.cv_pixel_buffer(), nullptr);
  EXPECT_FALSE(moved_unlocked.is_locked());
  EXPECT_EQ(img2->pixel_buffer->cv_pixel_buffer(), nullptr);
  EXPECT_FALSE(img2->pixel_buffer->is_locked());

  // Pure VideoToolbox encode path never acquires a CPU lock.
  auto img_vt = make_nv12_av_img(320, 180);
  EXPECT_FALSE(img_vt->pixel_buffer->is_locked());
  auto device = platf::vt::make_encode_device(platf::pix_fmt_e::nv12, nullptr, nullptr);
  ASSERT_NE(device, nullptr);
  video::config_t config {};
  config.width = 320;
  config.height = 180;
  config.framerate = 60;
  config.bitrate = 4000;
  config.videoFormat = 1;
  const video::sunshine_colorspace_t colorspace {video::colorspace_e::rec709, false, 8};
  if (device->init_encoder(config, colorspace)) {
    ASSERT_EQ(device->convert(*img_vt), 0);
    const auto encoded = device->encode_frame(1, true);
    EXPECT_FALSE(encoded.data.empty());
    EXPECT_FALSE(img_vt->pixel_buffer->is_locked());
  }
}

TEST(VTEncoder, SoftwareEncoderLazilyLocksUnlockedAvImg) {
  constexpr int w = 320;
  constexpr int h = 240;

  CFMutableDictionaryRef io_surface_props = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  cf_ptr<CFDictionaryRef> io_surface_props_guard {io_surface_props};
  CFMutableDictionaryRef pixel_attrs = CFDictionaryCreateMutable(kCFAllocatorDefault, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  cf_ptr<CFDictionaryRef> pixel_attrs_guard {pixel_attrs};
  CFDictionarySetValue(pixel_attrs, kCVPixelBufferIOSurfacePropertiesKey, io_surface_props);

  CVPixelBufferRef raw_pixel_buffer = nullptr;
  ASSERT_EQ(CVPixelBufferCreate(kCFAllocatorDefault, w, h, kCVPixelFormatType_32BGRA, pixel_attrs, &raw_pixel_buffer), kCVReturnSuccess);
  cf_ptr<CVPixelBufferRef> pixel_buffer {raw_pixel_buffer};

  CMVideoFormatDescriptionRef raw_format = nullptr;
  ASSERT_EQ(CMVideoFormatDescriptionCreateForImageBuffer(kCFAllocatorDefault, raw_pixel_buffer, &raw_format), noErr);
  cf_ptr<CMFormatDescriptionRef> format {raw_format};

  CMSampleTimingInfo timing = {kCMTimeInvalid, kCMTimeInvalid, kCMTimeInvalid};
  CMSampleBufferRef raw_sample = nullptr;
  ASSERT_EQ(CMSampleBufferCreateForImageBuffer(kCFAllocatorDefault, raw_pixel_buffer, true, nullptr, nullptr, raw_format, &timing, &raw_sample), noErr);
  cf_ptr<CMSampleBufferRef> sample {raw_sample};

  platf::av_img_t img {};
  img.sample_buffer = std::make_shared<platf::av_sample_buf_t>(raw_sample);
  img.pixel_buffer = std::make_shared<platf::av_pixel_buf_t>(img.sample_buffer->buf);
  img.data = nullptr;
  img.width = w;
  img.height = h;
  img.row_pitch = static_cast<int>(CVPixelBufferGetBytesPerRow(img.pixel_buffer->buf));
  img.pixel_pitch = img.row_pitch / w;
  ASSERT_FALSE(img.pixel_buffer->is_locked());

  AVFrame *frame = av_frame_alloc();
  ASSERT_NE(frame, nullptr);
  frame->width = w;
  frame->height = h;
  frame->format = AV_PIX_FMT_YUV420P;

  video::avcodec_software_encode_device_t device;
  ASSERT_EQ(device.init(w, h, frame, AV_PIX_FMT_YUV420P, false), 0);
  // set_frame() takes ownership of the frame; the device frees it on destruction.
  ASSERT_EQ(device.set_frame(frame, nullptr), 0);

  EXPECT_EQ(device.convert(img), 0);
  EXPECT_NE(img.data, nullptr);
  EXPECT_TRUE(img.pixel_buffer->is_locked());
}

TEST(VTEncoder, HevcLowBitrateHighResolutionEncodesWithoutFatalErrors) {
  struct case_t {
    int width;  ///< Target stream width in pixels.
    int height;  ///< Target stream height in pixels.
    int bitrate_kbps;  ///< Target bitrate in kbps.
  };

  const std::vector<case_t> cases {
    {3840, 2160, 10000},
    {3840, 2160, 15000},
    {3840, 2160, 18000},
    {3440, 1440, 6000},
  };

  const video::sunshine_colorspace_t colorspace {video::colorspace_e::rec709, false, 8};

  for (const auto &tc : cases) {
    auto device = platf::vt::make_encode_device(platf::pix_fmt_e::nv12, nullptr, nullptr);
    ASSERT_NE(device, nullptr);

    video::config_t config {};
    config.width = tc.width;
    config.height = tc.height;
    config.framerate = 60;
    config.bitrate = tc.bitrate_kbps;
    config.videoFormat = 1;  // HEVC

    if (!device->init_encoder(config, colorspace)) {
      GTEST_SKIP() << "Hardware VideoToolbox HEVC encoder unavailable in this environment";
    }

    auto frame_img = make_nv12_av_img(tc.width, tc.height);
    ASSERT_EQ(device->convert(*frame_img), 0);

    int encoded_count = 0;
    int dropped_count = 0;
    uint64_t next_frame_index = 1;
    bool need_idr = true;

    for (int attempt = 0; attempt < 10; ++attempt) {
      const auto out = device->encode_frame(next_frame_index, need_idr);
      if (out.dropped) {
        EXPECT_TRUE(out.data.empty());
        ++dropped_count;
        continue;
      }
      ASSERT_FALSE(out.data.empty()) << "Fatal empty packet at " << tc.width << "x" << tc.height
                                     << " @ " << tc.bitrate_kbps << " kbps (attempt " << attempt << ")";
      EXPECT_EQ(out.frame_index, next_frame_index);
      if (need_idr) {
        EXPECT_TRUE(out.idr);
        need_idr = false;
      }
      ++encoded_count;
      ++next_frame_index;
    }

    EXPECT_GE(encoded_count, 7) << "Too few frames encoded at " << tc.width << "x" << tc.height
                                << " @ " << tc.bitrate_kbps << " kbps (dropped=" << dropped_count << ")";
  }
}

TEST(VTEncoder, MaxKeyFrameIntervalBoundsHevcStandardRateControlOnly) {
  EXPECT_EQ(
    platf::vt::max_key_frame_interval(kCMVideoCodecType_HEVC, false),
    platf::vt::HEVC_STANDARD_MAX_KEYFRAME_INTERVAL
  );
  EXPECT_LT(platf::vt::HEVC_STANDARD_MAX_KEYFRAME_INTERVAL, 2048);
  EXPECT_EQ(
    platf::vt::max_key_frame_interval(kCMVideoCodecType_HEVC, true),
    std::numeric_limits<int>::max()
  );
  EXPECT_EQ(
    platf::vt::max_key_frame_interval(kCMVideoCodecType_H264, false),
    std::numeric_limits<int>::max()
  );
  EXPECT_EQ(
    platf::vt::max_key_frame_interval(kCMVideoCodecType_H264, true),
    std::numeric_limits<int>::max()
  );
}

TEST(VTEncoder, KeyframeIntervalTrackerEnforcesBoundedGopAndResetsOnIdr) {
  platf::vt::keyframe_interval_tracker_t tracker;

  // Unbounded configurations never request periodic IDRs.
  for (int unbounded : {std::numeric_limits<int>::max(), 0, -5}) {
    tracker.configure(unbounded);
    EXPECT_EQ(tracker.max_interval, 0);
    EXPECT_FALSE(tracker.should_force_idr());
    tracker.record_encoded(true);
    for (int i = 0; i < 10; ++i) {
      tracker.record_encoded(false);
      EXPECT_FALSE(tracker.should_force_idr());
    }
  }

  // Bounded configuration requests an IDR once `max_interval` frames have elapsed since the last IDR.
  tracker.configure(4);
  EXPECT_FALSE(tracker.should_force_idr());
  // Drops before any GOP starts do not advance the counter.
  tracker.record_dropped();
  EXPECT_EQ(tracker.frames_in_gop, 0);
  EXPECT_FALSE(tracker.should_force_idr());

  tracker.record_encoded(true);  // Frame 0 (IDR)
  EXPECT_EQ(tracker.frames_in_gop, 1);
  EXPECT_FALSE(tracker.should_force_idr());

  tracker.record_encoded(false);  // Frame 1 (P)
  EXPECT_EQ(tracker.frames_in_gop, 2);
  EXPECT_FALSE(tracker.should_force_idr());

  tracker.record_encoded(false);  // Frame 2 (P)
  EXPECT_EQ(tracker.frames_in_gop, 3);
  EXPECT_FALSE(tracker.should_force_idr());

  tracker.record_encoded(false);  // Frame 3 (P)
  EXPECT_EQ(tracker.frames_in_gop, 4);
  EXPECT_TRUE(tracker.should_force_idr());  // Frame 4 must force IDR

  // If the encoder fails to honor the forced IDR, subsequent frames keep requesting one.
  tracker.record_encoded(false);
  EXPECT_EQ(tracker.frames_in_gop, 5);
  EXPECT_TRUE(tracker.should_force_idr());

  // Emitting an IDR resets the GOP counter to 1.
  tracker.record_encoded(true);
  EXPECT_EQ(tracker.frames_in_gop, 1);
  EXPECT_FALSE(tracker.should_force_idr());

  // Drops conservatively advance the GOP counter so dropped inputs cannot delay the forced IDR.
  tracker.record_dropped();
  tracker.record_dropped();
  EXPECT_EQ(tracker.frames_in_gop, 3);
  EXPECT_FALSE(tracker.should_force_idr());
  tracker.record_dropped();
  EXPECT_EQ(tracker.frames_in_gop, 4);
  EXPECT_TRUE(tracker.should_force_idr());

  // A spontaneous or client-requested early IDR resets the counter cleanly.
  tracker.record_encoded(true);
  EXPECT_EQ(tracker.frames_in_gop, 1);
  EXPECT_FALSE(tracker.should_force_idr());
}

namespace {
  std::mutex g_hevc_ffmpeg_log_mutex;
  int g_hevc_ffmpeg_error_count = 0;
  std::string g_hevc_ffmpeg_first_error;

  /**
   * @brief Capture FFmpeg error logs emitted during HEVC long-run decode verification.
   *
   * @param ptr FFmpeg AVClass context pointer.
   * @param level FFmpeg log severity level.
   * @param fmt printf-style format string.
   * @param vl Format arguments.
   */
  void capture_hevc_ffmpeg_log(void *ptr, int level, const char *fmt, va_list vl) {
    if (level > AV_LOG_ERROR) {
      return;
    }
    char line[512] = {};
    int print_prefix = 1;
    av_log_format_line(ptr, level, fmt, vl, line, sizeof(line), &print_prefix);
    std::lock_guard<std::mutex> lock(g_hevc_ffmpeg_log_mutex);
    ++g_hevc_ffmpeg_error_count;
    if (g_hevc_ffmpeg_first_error.empty()) {
      g_hevc_ffmpeg_first_error = line;
    }
  }
}  // namespace

TEST(VTEncoder, HevcStandardRateControlDecodesPastPoc2048WithoutErrors) {
  // Explicitly request standard rate control so this test deterministically exercises the
  // HEVC standard-RC + DataRateLimits path (where unbounded MaxKeyFrameInterval previously
  // failed at POC 2048 with missing ref POC 2045) instead of relying on transient startup drops.
  auto device = platf::vt::make_encode_device(platf::pix_fmt_e::nv12, nullptr, nullptr, false);
  ASSERT_NE(device, nullptr);

  video::config_t config {};
  config.width = 2560;
  config.height = 1440;
  config.framerate = 60;
  config.bitrate = 4000;
  config.videoFormat = 1;  // HEVC
  const video::sunshine_colorspace_t colorspace {video::colorspace_e::rec709, false, 8};

  if (!device->init_encoder(config, colorspace)) {
    GTEST_SKIP() << "Hardware VideoToolbox HEVC encoder unavailable in this environment";
  }

  // Look up by name rather than AV_CODEC_ID_HEVC so machines with Homebrew FFmpeg headers
  // ahead of Sunshine's bundled FFmpeg include directory cannot hit codec-ID enum drift.
  const AVCodec *decoder_codec = avcodec_find_decoder_by_name("hevc");
  ASSERT_NE(decoder_codec, nullptr);
  AVCodecContext *decoder_ctx = avcodec_alloc_context3(decoder_codec);
  ASSERT_NE(decoder_ctx, nullptr);
  av_opt_set(decoder_ctx, "flags", "low_delay", 0);
  av_opt_set(decoder_ctx, "thread_type", "slice", 0);
  av_opt_set_int(decoder_ctx, "threads", 4, 0);
  ASSERT_EQ(avcodec_open2(decoder_ctx, decoder_codec, nullptr), 0);

  AVPacket *packet = av_packet_alloc();
  AVFrame *decoded_frame = av_frame_alloc();
  ASSERT_NE(packet, nullptr);
  ASSERT_NE(decoded_frame, nullptr);

  {
    std::lock_guard<std::mutex> lock(g_hevc_ffmpeg_log_mutex);
    g_hevc_ffmpeg_error_count = 0;
    g_hevc_ffmpeg_first_error.clear();
  }
  const int prev_log_level = av_log_get_level();
  av_log_set_level(AV_LOG_ERROR);
  av_log_set_callback(&capture_hevc_ffmpeg_log);

  auto cleanup_ffmpeg = util::fail_guard([&] {
    av_log_set_callback(&av_log_default_callback);
    av_log_set_level(prev_log_level);
    av_frame_free(&decoded_frame);
    av_packet_free(&packet);
    avcodec_free_context(&decoder_ctx);
  });

  // Prepare an IOSurface-backed NV12 image with a smooth gradient so the initial low-latency
  // session hits its bitrate floor and falls back to standard rate control quickly while
  // keeping encoded frame sizes modest for fast decode verification.
  auto frame_img = make_nv12_av_img(config.width, config.height);
  CVPixelBufferRef pb = frame_img->pixel_buffer->buf;
  if (CVPixelBufferLockBaseAddress(pb, 0) == kCVReturnSuccess) {
    auto *y_base = static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
    const size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
    for (int y = 0; y < config.height; ++y) {
      for (int x = 0; x < config.width; ++x) {
        y_base[static_cast<size_t>(y) * y_stride + static_cast<size_t>(x)] =
          static_cast<uint8_t>(16 + (((x / 16) + (y / 16)) % 200));
      }
    }
    CVPixelBufferUnlockBaseAddress(pb, 0);
  }
  ASSERT_EQ(device->convert(*frame_img), 0);

  // Encode > 3000 non-dropped frames (well past POC 2048) and decode every single packet.
  constexpr int target_encoded_frames = 3050;
  int encoded_frames = 0;
  int decoded_frames = 0;
  int idr_frames = 0;
  int dropped_frames = 0;
  int zero_output_frames = 0;
  uint64_t next_frame_index = 1;
  bool request_idr = true;
  std::vector<uint8_t> padded_buf;

  for (int attempt = 0; encoded_frames < target_encoded_frames && attempt < target_encoded_frames + 200; ++attempt) {
    // Slightly perturb a small stripe every frame to exercise inter-frame motion/RPS.
    if (CVPixelBufferLockBaseAddress(pb, 0) == kCVReturnSuccess) {
      auto *y_base = static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
      const size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
      const int row = (attempt * 7) % config.height;
      const int col = (attempt * 13) % (config.width - 64);
      std::memset(y_base + static_cast<size_t>(row) * y_stride + static_cast<size_t>(col), static_cast<uint8_t>((attempt * 29) & 0xff), 64);
      CVPixelBufferUnlockBaseAddress(pb, 0);
    }

    const auto out = device->encode_frame(next_frame_index, request_idr);
    if (out.dropped) {
      ++dropped_frames;
      continue;
    }
    ASSERT_FALSE(out.data.empty()) << "Fatal VideoToolbox encode error at attempt " << attempt;
    if (out.idr) {
      ++idr_frames;
      request_idr = false;
    }
    ++encoded_frames;
    ++next_frame_index;

    padded_buf.resize(out.data.size() + AV_INPUT_BUFFER_PADDING_SIZE);
    std::memcpy(padded_buf.data(), out.data.data(), out.data.size());
    std::memset(padded_buf.data() + out.data.size(), 0, AV_INPUT_BUFFER_PADDING_SIZE);

    av_packet_unref(packet);
    packet->data = padded_buf.data();
    packet->size = static_cast<int>(out.data.size());
    packet->pts = static_cast<int64_t>(encoded_frames);
    if (out.idr) {
      packet->flags |= AV_PKT_FLAG_KEY;
    }

    const int send_rc = avcodec_send_packet(decoder_ctx, packet);
    if (send_rc != 0) {
      std::lock_guard<std::mutex> lock(g_hevc_ffmpeg_log_mutex);
      FAIL() << "avcodec_send_packet failed at frame " << encoded_frames
             << " (rc=" << send_rc << ", idr=" << out.idr << ", size=" << out.data.size()
             << ", err=" << g_hevc_ffmpeg_first_error << ")";
    }
    int outputs_for_packet = 0;
    while (true) {
      av_frame_unref(decoded_frame);
      const int recv = avcodec_receive_frame(decoder_ctx, decoded_frame);
      if (recv == AVERROR(EAGAIN) || recv == AVERROR_EOF) {
        break;
      }
      ASSERT_EQ(recv, 0) << "avcodec_receive_frame failed at frame " << encoded_frames;
      ++decoded_frames;
      ++outputs_for_packet;
    }
    if (outputs_for_packet == 0) {
      ++zero_output_frames;
    }
  }

  int ffmpeg_errors = 0;
  std::string first_error;
  {
    std::lock_guard<std::mutex> lock(g_hevc_ffmpeg_log_mutex);
    ffmpeg_errors = g_hevc_ffmpeg_error_count;
    first_error = g_hevc_ffmpeg_first_error;
  }

  EXPECT_EQ(encoded_frames, target_encoded_frames) << "dropped=" << dropped_frames;
  EXPECT_EQ(decoded_frames, encoded_frames) << "zero_output_frames=" << zero_output_frames;
  EXPECT_EQ(zero_output_frames, 0);
  EXPECT_EQ(ffmpeg_errors, 0) << "First FFmpeg HEVC decode error: " << first_error;
  EXPECT_GE(idr_frames, 2) << "Expected at least one periodic IDR within " << target_encoded_frames << " frames";
}

namespace {
  /**
   * @brief Populate an NV12 pixel buffer with a synthetic high-detail desktop and textured viewport frame.
   *
   * Produces realistic sharp edges, text-like scanlines, and smooth moving gradients so unconstrained
   * keyframes naturally spike to ~200-350 KB at 1080p60 without degenerating into pure white noise.
   *
   * @param pb Unlocked NV12 pixel buffer to fill.
   * @param width Frame width in pixels.
   * @param height Frame height in pixels.
   * @param frame_idx Frame index used to introduce realistic inter-frame motion.
   */
  void fill_detailed_desktop_nv12(CVPixelBufferRef pb, int width, int height, int frame_idx) {
    if (CVPixelBufferLockBaseAddress(pb, 0) != kCVReturnSuccess) {
      return;
    }
    auto *y_plane = static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
    const size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
    for (int r = 0; r < height; ++r) {
      for (int c = 0; c < width; ++c) {
        int val = 32 + ((c * 90) / width) + ((r * 60) / height);
        if (r > 60 && r < height - 60 && c > 80 && c < width - 80) {
          if (c < width / 2) {
            const int line = r / 18;
            const int in_line = r % 18;
            const int char_col = (c + frame_idx * 2) / 9;
            const bool glyph = (in_line >= 3 && in_line <= 13) && (((line * 37 + char_col * 17) % 11) < 6) && (((r + c) % 3) != 0);
            val = glyph ? 210 : 34;
          } else {
            const int dx = c - (3 * width / 4) + (frame_idx * 4);
            const int dy = r - (height / 2) + (frame_idx * 2);
            const int rings = static_cast<int>(
              std::sin(dx * 0.06) * 50.0 + std::cos(dy * 0.07) * 50.0 + std::sin((dx + dy) * 0.15) * 30.0
            );
            val = 120 + rings;
          }
        }
        val = std::clamp(val, 16, 235);
        y_plane[static_cast<size_t>(r) * y_stride + static_cast<size_t>(c)] = static_cast<uint8_t>(val);
      }
    }

    auto *uv_plane = static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
    const size_t uv_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
    for (int r = 0; r < height / 2; ++r) {
      for (int c = 0; c < width; c += 2) {
        const int u = 128 + ((c < width / 2) ? -12 : ((r * 2 + frame_idx * 3) % 60) - 30);
        const int v = 128 + ((c < width / 2) ? 8 : ((c / 4 + frame_idx * 2) % 60) - 30);
        uv_plane[static_cast<size_t>(r) * uv_stride + static_cast<size_t>(c)] = static_cast<uint8_t>(u);
        uv_plane[static_cast<size_t>(r) * uv_stride + static_cast<size_t>(c + 1)] = static_cast<uint8_t>(v);
      }
    }
    CVPixelBufferUnlockBaseAddress(pb, 0);
  }

  /**
   * @brief Summary of one live VideoToolbox recovery-IDR encode run.
   */
  struct vt_recovery_run_t {
    size_t initial_idr_bytes = 0;  ///< Encoded byte size of the initial startup IDR.
    size_t midstream_idr_bytes = 0;  ///< Encoded byte size of the mid-stream recovery IDR.
    size_t post_unrestricted_idr_bytes = 0;  ///< Encoded byte size of a later unrestricted IDR confirming full restoration.
    size_t post_pframe_avg_bytes = 0;  ///< Average encoded byte size of P-frames immediately following the recovery IDR.
    int recovery_and_post_drops = 0;  ///< Dropped frames observed during or after the mid-stream recovery IDR.
  };

  /**
   * @brief Encode a deterministic desktop sequence through real VideoToolbox hardware.
   *
   * @param video_format Video codec format (`0 = H.264`, `1 = HEVC`).
   * @param width Frame width in pixels.
   * @param height Frame height in pixels.
   * @param bitrate_kbps Session target bitrate in kbps.
   * @param is_wan_or_overlay True for WAN/overlay sessions, false for LAN sessions.
   * @param mark_midstream_as_recovery True to pass `recovery_idr = true` on the mid-stream IDR.
   * @param warmup_frames Number of warmup frames encoded before the mid-stream recovery IDR.
   * @return Measured frame sizes and drop counts, or nullopt if hardware encoding is unavailable.
   */
  std::optional<vt_recovery_run_t> run_vt_recovery_idr_sequence(
    int video_format,
    int width,
    int height,
    int bitrate_kbps,
    bool is_wan_or_overlay,
    bool mark_midstream_as_recovery,
    int warmup_frames = 30
  ) {
    auto device = platf::vt::make_encode_device(platf::pix_fmt_e::nv12, nullptr, nullptr);
    if (!device) {
      return std::nullopt;
    }

    video::config_t config {};
    config.width = width;
    config.height = height;
    config.framerate = 60;
    config.bitrate = bitrate_kbps;
    config.videoFormat = video_format;
    config.is_wan_or_overlay = is_wan_or_overlay;

    const auto colorspace = video::colorspace_from_client_config(config, false);
    if (!device->init_encoder(config, colorspace)) {
      return std::nullopt;
    }

    auto img = make_nv12_av_img(config.width, config.height);
    vt_recovery_run_t stats {};
    uint64_t frame_index = 1;

    // Encode warmup frames (first half static to let rate control stabilize, then moving frames so
    // any low-latency -> standard RC fallback settles cleanly before measuring the recovery IDR).
    const int static_frames = warmup_frames / 2;
    for (int i = 0; i < warmup_frames; ++i) {
      fill_detailed_desktop_nv12(img->pixel_buffer->buf, config.width, config.height, i < static_frames ? 0 : i);
      EXPECT_EQ(device->convert(*img), 0);
      const bool initial = (i == 0);
      auto out = device->encode_frame(frame_index, initial, false);
      if (out.dropped) {
        continue;
      }
      EXPECT_FALSE(out.data.empty());
      if (initial) {
        EXPECT_TRUE(out.idr);
        stats.initial_idr_bytes = out.data.size();
      }
      ++frame_index;
    }

    // Mid-stream forced IDR (recovery or unrestricted depending on `mark_midstream_as_recovery`).
    fill_detailed_desktop_nv12(img->pixel_buffer->buf, config.width, config.height, warmup_frames);
    EXPECT_EQ(device->convert(*img), 0);
    auto mid_out = device->encode_frame(frame_index, true, mark_midstream_as_recovery);
    if (mid_out.dropped) {
      ++stats.recovery_and_post_drops;
      mid_out = device->encode_frame(frame_index, true, mark_midstream_as_recovery);
    }
    EXPECT_FALSE(mid_out.data.empty());
    EXPECT_TRUE(mid_out.idr);
    stats.midstream_idr_bytes = mid_out.data.size();
    ++frame_index;

    // 19 steady-state P-frames confirming normal encoding resumes immediately.
    size_t post_p_sum = 0;
    int post_p_count = 0;
    for (int i = warmup_frames + 1; i < warmup_frames + 20; ++i) {
      fill_detailed_desktop_nv12(img->pixel_buffer->buf, config.width, config.height, i);
      EXPECT_EQ(device->convert(*img), 0);
      const auto out = device->encode_frame(frame_index, false, false);
      if (out.dropped) {
        ++stats.recovery_and_post_drops;
        continue;
      }
      EXPECT_FALSE(out.data.empty());
      post_p_sum += out.data.size();
      ++post_p_count;
      ++frame_index;
    }
    stats.post_pframe_avg_bytes = post_p_count > 0 ? (post_p_sum / static_cast<size_t>(post_p_count)) : 0U;

    // Later unrestricted IDR (`recovery_idr = false`) confirming QP floor and rate limits were fully restored.
    fill_detailed_desktop_nv12(img->pixel_buffer->buf, config.width, config.height, warmup_frames + 20);
    EXPECT_EQ(device->convert(*img), 0);
    const auto final_idr = device->encode_frame(frame_index, true, false);
    if (final_idr.dropped) {
      ++stats.recovery_and_post_drops;
    }
    EXPECT_FALSE(final_idr.data.empty());
    EXPECT_TRUE(final_idr.idr);
    stats.post_unrestricted_idr_bytes = final_idr.data.size();

    return stats;
  }
}  // namespace

TEST(VTEncoder, WanRecoveryIdrReducesKeyframeBurstWithoutDropsOrLanRegression) {
  struct codec_case_t {
    int video_format;  ///< `0 = H.264`, `1 = HEVC`.
    int width;  ///< Frame width in pixels.
    int height;  ///< Frame height in pixels.
    int bitrate_kbps;  ///< Target stream bitrate in kbps.
    int warmup_frames;  ///< Warmup frames before testing the mid-stream recovery IDR.
    const char *label;  ///< Human-readable test case label.
  };

  const std::array cases {
    codec_case_t {0, 1280, 720, 10000, 30, "H264_720p_10Mbps_LL"},
    codec_case_t {0, 1920, 1080, 10000, 60, "H264_1080p_10Mbps_STD"},
    codec_case_t {0, 1920, 1080, 15000, 30, "H264_1080p_15Mbps_LL"},
    codec_case_t {1, 1920, 1080, 10000, 30, "HEVC_1080p_10Mbps_LL"},
    codec_case_t {1, 1920, 1080, 15000, 30, "HEVC_1080p_15Mbps_LL"},
  };

  for (const auto &tc : cases) {
    const auto lan_unrestricted = run_vt_recovery_idr_sequence(tc.video_format, tc.width, tc.height, tc.bitrate_kbps, false, false, tc.warmup_frames);
    if (!lan_unrestricted) {
      GTEST_SKIP() << "VideoToolbox hardware encoder unavailable for " << tc.label;
    }
    const auto lan_with_recovery_flag = run_vt_recovery_idr_sequence(tc.video_format, tc.width, tc.height, tc.bitrate_kbps, false, true, tc.warmup_frames);
    const auto wan_recovery = run_vt_recovery_idr_sequence(tc.video_format, tc.width, tc.height, tc.bitrate_kbps, true, true, tc.warmup_frames);
    ASSERT_TRUE(lan_with_recovery_flag.has_value());
    ASSERT_TRUE(wan_recovery.has_value());

    // 1. LAN sessions must be 100% untouched even when recovery_idr == true.
    EXPECT_EQ(lan_with_recovery_flag->initial_idr_bytes, lan_unrestricted->initial_idr_bytes) << tc.label;
    EXPECT_EQ(lan_with_recovery_flag->midstream_idr_bytes, lan_unrestricted->midstream_idr_bytes) << tc.label;
    EXPECT_EQ(lan_with_recovery_flag->post_unrestricted_idr_bytes, lan_unrestricted->post_unrestricted_idr_bytes) << tc.label;

    // 2. WAN initial startup IDR must NOT be degraded compared to LAN.
    EXPECT_EQ(wan_recovery->initial_idr_bytes, lan_unrestricted->initial_idr_bytes) << tc.label;

    // 3. WAN mid-stream recovery IDR must be meaningfully smaller than the unconstrained LAN IDR
    //    with zero dropped frames during or after recovery.
    EXPECT_EQ(wan_recovery->recovery_and_post_drops, 0) << tc.label;
    EXPECT_LT(
      wan_recovery->midstream_idr_bytes,
      static_cast<size_t>(static_cast<double>(lan_unrestricted->midstream_idr_bytes) * 0.85)
    ) << tc.label
      << " wan_idr=" << wan_recovery->midstream_idr_bytes
      << " lan_idr=" << lan_unrestricted->midstream_idr_bytes;

    // 4. Subsequent P-frames and later unrestricted IDR must immediately resume full normal quality
    //    (proving MinAllowedFrameQP / DataRateLimits / AverageBitRate were completely restored).
    EXPECT_GT(wan_recovery->post_pframe_avg_bytes, 0U) << tc.label;
    EXPECT_GE(
      wan_recovery->post_unrestricted_idr_bytes,
      static_cast<size_t>(static_cast<double>(lan_unrestricted->post_unrestricted_idr_bytes) * 0.90)
    ) << tc.label
      << " wan_post_idr=" << wan_recovery->post_unrestricted_idr_bytes
      << " lan_post_idr=" << lan_unrestricted->post_unrestricted_idr_bytes;
  }
}
#endif
