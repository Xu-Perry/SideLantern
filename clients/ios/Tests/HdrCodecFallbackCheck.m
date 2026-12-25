#import <Foundation/Foundation.h>
#import "SLVideoDecoderHelpers.h"
#include <assert.h>
#include <stdio.h>

static void testSupportedVideoFormats(void) {
    // M1 iPad: HEVC HW decode = true, AV1 HW decode = false, HDR10 display = true
    int m1AutoHdr = SLComputeSupportedVideoFormats(SLVideoCodecPrefAuto, 2388, 1668, true, true, false, true);
    assert((m1AutoHdr & SL_VIDEO_FORMAT_H264) != 0);
    assert((m1AutoHdr & SL_VIDEO_FORMAT_H265) != 0);
    assert((m1AutoHdr & SL_VIDEO_FORMAT_H265_MAIN10) != 0);
    assert((m1AutoHdr & SL_VIDEO_FORMAT_MASK_AV1) == 0);

    // M1 iPad with legacy saved H.264 + HDR=ON must still expose HEVC Main10 (never H.264-only + HDR)
    int m1H264WithHdr = SLComputeSupportedVideoFormats(SLVideoCodecPrefH264, 2388, 1668, true, true, false, true);
    assert((m1H264WithHdr & SL_VIDEO_FORMAT_H265) != 0);
    assert((m1H264WithHdr & SL_VIDEO_FORMAT_H265_MAIN10) != 0);
    assert((m1H264WithHdr & SL_VIDEO_FORMAT_MASK_AV1) == 0);

    // M1 iPad with H.264 + HDR=OFF stays H.264 only
    int m1H264Sdr = SLComputeSupportedVideoFormats(SLVideoCodecPrefH264, 2388, 1668, false, true, false, true);
    assert(m1H264Sdr == SL_VIDEO_FORMAT_H264);

    // M1 iPad with migrated/stale AV1 + HDR=ON falls back to HEVC Main10 without AV1 flags
    int m1Av1Hdr = SLComputeSupportedVideoFormats(SLVideoCodecPrefAv1, 2388, 1668, true, true, false, true);
    assert((m1Av1Hdr & SL_VIDEO_FORMAT_H265_MAIN10) != 0);
    assert((m1Av1Hdr & SL_VIDEO_FORMAT_MASK_AV1) == 0);

    // AV1-capable device with AV1 + HDR=ON enables both HEVC Main10 and AV1 Main10
    int av1Hdr = SLComputeSupportedVideoFormats(SLVideoCodecPrefAv1, 2556, 1179, true, true, true, true);
    assert((av1Hdr & SL_VIDEO_FORMAT_H265_MAIN10) != 0);
    assert((av1Hdr & SL_VIDEO_FORMAT_AV1_MAIN8) != 0);
    assert((av1Hdr & SL_VIDEO_FORMAT_AV1_MAIN10) != 0);

    // Device without HEVC HW decode or HDR10 display never advertises 10-bit formats
    int noHevc = SLComputeSupportedVideoFormats(SLVideoCodecPrefAuto, 1920, 1080, true, false, false, true);
    assert(noHevc == SL_VIDEO_FORMAT_H264);
    assert((noHevc & SL_VIDEO_FORMAT_MASK_10BIT) == 0);

    int noHdrDisplay = SLComputeSupportedVideoFormats(SLVideoCodecPrefAuto, 2388, 1668, true, true, false, false);
    assert((noHdrDisplay & SL_VIDEO_FORMAT_H265) != 0);
    assert((noHdrDisplay & SL_VIDEO_FORMAT_MASK_10BIT) == 0);
}

static void testShouldRequestHdrMode(void) {
    // H.264-only client formats must never send hdrMode=1
    assert(!SLShouldRequestHdrMode(SL_VIDEO_FORMAT_H264, 0));
    assert(!SLShouldRequestHdrMode(SL_VIDEO_FORMAT_H264, SL_SCM_HEVC_MAIN10 | SL_SCM_AV1_MAIN10));
    assert(!SLShouldRequestHdrMode(SL_VIDEO_FORMAT_H264 | SL_VIDEO_FORMAT_H265, SL_SCM_HEVC_MAIN10));

    // Legacy caller with unknown serverCodecModeSupport (0) still honors client 10-bit mask
    assert(SLShouldRequestHdrMode(SL_VIDEO_FORMAT_H264 | SL_VIDEO_FORMAT_H265_MAIN10, 0));

    // Host without 10-bit support (H.264/HEVC 8-bit only) must suppress hdrMode=1
    assert(!SLShouldRequestHdrMode(SL_VIDEO_FORMAT_H264 | SL_VIDEO_FORMAT_H265 | SL_VIDEO_FORMAT_H265_MAIN10, 0x101));

    // Disjoint 10-bit codecs (client HEVC Main10 only, host AV1 Main10 only) must suppress hdrMode=1
    assert(!SLShouldRequestHdrMode(SL_VIDEO_FORMAT_H264 | SL_VIDEO_FORMAT_H265_MAIN10, SL_SCM_AV1_MAIN10));
    assert(!SLShouldRequestHdrMode(SL_VIDEO_FORMAT_H264 | SL_VIDEO_FORMAT_AV1_MAIN10, SL_SCM_HEVC_MAIN10));

    // Matching 10-bit codec allows hdrMode=1
    assert(SLShouldRequestHdrMode(SL_VIDEO_FORMAT_H264 | SL_VIDEO_FORMAT_H265_MAIN10, SL_SCM_HEVC_MAIN10));
    assert(SLShouldRequestHdrMode(SL_VIDEO_FORMAT_H264 | SL_VIDEO_FORMAT_AV1_MAIN10, SL_SCM_AV1_MAIN10));
    assert(SLShouldRequestHdrMode(SL_VIDEO_FORMAT_H265_REXT10_444, SL_SCM_HEVC_REXT10_444));
    assert(SLShouldRequestHdrMode(SL_VIDEO_FORMAT_AV1_HIGH10_444, SL_SCM_AV1_HIGH10_444));
}

static void testReconcileCodecAndHdr(void) {
    // Toggling HDR ON while H.264 is selected switches codec to Auto
    int codec = SLVideoCodecPrefH264;
    bool hdr = true;
    SLReconcileCodecAndHdr(&codec, &hdr, true, false, true, true);
    assert(codec == SLVideoCodecPrefAuto);
    assert(hdr == true);

    // Switching codec to H.264 while HDR is ON turns HDR OFF
    codec = SLVideoCodecPrefH264;
    hdr = true;
    SLReconcileCodecAndHdr(&codec, &hdr, true, false, true, false);
    assert(codec == SLVideoCodecPrefH264);
    assert(hdr == false);

    // M1 iPad (no AV1) normalizes saved AV1 preference to Auto while keeping HDR ON
    codec = SLVideoCodecPrefAv1;
    hdr = true;
    SLReconcileCodecAndHdr(&codec, &hdr, true, false, true, true);
    assert(codec == SLVideoCodecPrefAuto);
    assert(hdr == true);

    // AV1-capable device preserves AV1 + HDR ON
    codec = SLVideoCodecPrefAv1;
    hdr = true;
    SLReconcileCodecAndHdr(&codec, &hdr, true, true, true, false);
    assert(codec == SLVideoCodecPrefAv1);
    assert(hdr == true);

    // Explicit HEVC + HDR ON stays HEVC + HDR ON
    codec = SLVideoCodecPrefHevc;
    hdr = true;
    SLReconcileCodecAndHdr(&codec, &hdr, true, false, true, false);
    assert(codec == SLVideoCodecPrefHevc);
    assert(hdr == true);

    // Unsupported device disables HDR and normalizes HEVC/AV1 to Auto
    codec = SLVideoCodecPrefHevc;
    hdr = true;
    SLReconcileCodecAndHdr(&codec, &hdr, false, false, false, true);
    assert(codec == SLVideoCodecPrefAuto);
    assert(hdr == false);

    // Null pointer safety
    SLReconcileCodecAndHdr(NULL, &hdr, true, false, true, true);
    SLReconcileCodecAndHdr(&codec, NULL, true, false, true, true);
}

static void testHevcHdrMetadataHelpers(void) {
    // Single-field CLLI must be preserved (|| instead of &&)
    assert(!SLHasContentLightLevelInfo(0, 0));
    assert(SLHasContentLightLevelInfo(1000, 0));
    assert(SLHasContentLightLevelInfo(0, 400));
    assert(SLHasContentLightLevelInfo(1000, 400));

    // HEVC HDR color extensions apply only to 10-bit HEVC with HDR mode active
    assert(SLVideoShouldApplyHevcHdrColorExtensions(SL_VIDEO_FORMAT_H265_MAIN10, true));
    assert(SLVideoShouldApplyHevcHdrColorExtensions(SL_VIDEO_FORMAT_H265_REXT10_444, true));
    assert(!SLVideoShouldApplyHevcHdrColorExtensions(SL_VIDEO_FORMAT_H265_MAIN10, false));
    assert(!SLVideoShouldApplyHevcHdrColorExtensions(SL_VIDEO_FORMAT_H265, true));
    assert(!SLVideoShouldApplyHevcHdrColorExtensions(SL_VIDEO_FORMAT_H264, true));
    assert(!SLVideoShouldApplyHevcHdrColorExtensions(SL_VIDEO_FORMAT_AV1_MAIN10, true));
}

int main(void) {
    @autoreleasepool {
        testSupportedVideoFormats();
        testShouldRequestHdrMode();
        testReconcileCodecAndHdr();
        testHevcHdrMetadataHelpers();
        printf("PASS: HdrCodecFallbackCheck\n");
    }
    return 0;
}
