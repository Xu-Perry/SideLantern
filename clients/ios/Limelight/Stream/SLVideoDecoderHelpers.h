#ifndef SLVideoDecoderHelpers_h
#define SLVideoDecoderHelpers_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static inline bool SLVideoShouldResetParameterSets(bool hasFrameNumber,
                                                   int lastFrameNumber,
                                                   int currentFrameNumber) {
    return hasFrameNumber && (lastFrameNumber != currentFrameNumber);
}

static inline bool SLVideoShouldReinitializeDisplayLayer(int oldWidth,
                                                         int oldHeight,
                                                         int newWidth,
                                                         int newHeight,
                                                         bool layerFailed) {
    if (layerFailed) {
        return true;
    }
    return (newWidth > 0 && newHeight > 0) &&
           (oldWidth != newWidth || oldHeight != newHeight);
}

static inline int SLVideoParameterSetStartCodeLength(const uint8_t *data, int length) {
    if (data == NULL || length < 4) {
        return 0;
    }
    if (data[0] == 0x00 && data[1] == 0x00 && data[2] == 0x01) {
        return 3;
    }
    if (length >= 5 && data[0] == 0x00 && data[1] == 0x00 && data[2] == 0x00 && data[3] == 0x01) {
        return 4;
    }
    return 0;
}

static inline bool SLVideoHasParameterSets(size_t count) {
    return count > 0;
}

/**
 * @brief Mirror of TemporarySettings.preferredCodec values for standalone helper checks.
 */
enum {
    SLVideoCodecPrefAuto = 0,
    SLVideoCodecPrefH264 = 1,
    SLVideoCodecPrefHevc = 2,
    SLVideoCodecPrefAv1 = 3,
};

/**
 * @brief Mirror of Limelight.h video format and server codec mode flags.
 *
 * Verified at compile time via _Static_assert in translation units that include Limelight.h.
 */
enum {
    SL_VIDEO_FORMAT_H264 = 0x0001,
    SL_VIDEO_FORMAT_H265 = 0x0100,
    SL_VIDEO_FORMAT_H265_MAIN10 = 0x0200,
    SL_VIDEO_FORMAT_H265_REXT10_444 = 0x0800,
    SL_VIDEO_FORMAT_AV1_MAIN8 = 0x1000,
    SL_VIDEO_FORMAT_AV1_MAIN10 = 0x2000,
    SL_VIDEO_FORMAT_AV1_HIGH10_444 = 0x8000,
    SL_VIDEO_FORMAT_MASK_H265 = 0x0F00,
    SL_VIDEO_FORMAT_MASK_AV1 = 0xF000,
    SL_VIDEO_FORMAT_MASK_10BIT = 0xAA00,

    SL_SCM_HEVC_MAIN10 = 0x00000200,
    SL_SCM_AV1_MAIN10 = 0x00020000,
    SL_SCM_HEVC_REXT10_444 = 0x00100000,
    SL_SCM_AV1_HIGH10_444 = 0x00400000,
};

/**
 * @brief Compute supportedVideoFormats for a stream launch based on user preference and hardware capabilities.
 *
 * @param preferredCodec One of SLVideoCodecPref*.
 * @param width Stream width in pixels.
 * @param height Stream height in pixels.
 * @param enableHdr Whether HDR is requested.
 * @param hevcHwDecode Whether the device supports hardware HEVC decoding.
 * @param av1HwDecode Whether the device supports hardware AV1 decoding.
 * @param displaySupportsHdr10 Whether the display supports HDR10 output.
 * @return Bitmask of VIDEO_FORMAT_* flags.
 */
static inline int SLComputeSupportedVideoFormats(int preferredCodec,
                                                 int width,
                                                 int height,
                                                 bool enableHdr,
                                                 bool hevcHwDecode,
                                                 bool av1HwDecode,
                                                 bool displaySupportsHdr10) {
    int formats = 0;

    switch (preferredCodec) {
        case SLVideoCodecPrefAv1:
            if (av1HwDecode) {
                formats |= SL_VIDEO_FORMAT_AV1_MAIN8;
            }
            // Fall-through
        case SLVideoCodecPrefAuto:
        case SLVideoCodecPrefHevc:
            if (hevcHwDecode) {
                formats |= SL_VIDEO_FORMAT_H265;
            }
            // Fall-through
        case SLVideoCodecPrefH264:
        default:
            formats |= SL_VIDEO_FORMAT_H264;
            break;
    }

    if ((width > 4096 || height > 4096 || enableHdr) && hevcHwDecode) {
        formats |= SL_VIDEO_FORMAT_H265;
        if (enableHdr && displaySupportsHdr10) {
            formats |= SL_VIDEO_FORMAT_H265_MAIN10;
        }
    }

    if ((formats & SL_VIDEO_FORMAT_MASK_AV1) && enableHdr && av1HwDecode && displaySupportsHdr10) {
        formats |= SL_VIDEO_FORMAT_AV1_MAIN10;
    }

    return formats;
}

/**
 * @brief Decide whether the client should send hdrMode=1 on /launch or /resume.
 *
 * Requires at least one 10-bit client format and, when serverCodecModeSupport is known (non-zero),
 * a matching 10-bit codec advertised by the host so the host is not switched to HDR before RTSP
 * falls back to 8-bit SDR.
 *
 * @param supportedVideoFormats Client supportedVideoFormats bitmask.
 * @param serverCodecModeSupport Host ServerCodecModeSupport bitmask (0 if unknown).
 * @return True if hdrMode=1 should be sent.
 */
static inline bool SLShouldRequestHdrMode(int supportedVideoFormats,
                                          int serverCodecModeSupport) {
    if ((supportedVideoFormats & SL_VIDEO_FORMAT_MASK_10BIT) == 0) {
        return false;
    }
    if (serverCodecModeSupport == 0) {
        return true;
    }
    bool hevc10 = ((supportedVideoFormats & SL_VIDEO_FORMAT_H265_MAIN10) != 0 &&
                   (serverCodecModeSupport & SL_SCM_HEVC_MAIN10) != 0) ||
                  ((supportedVideoFormats & SL_VIDEO_FORMAT_H265_REXT10_444) != 0 &&
                   (serverCodecModeSupport & SL_SCM_HEVC_REXT10_444) != 0);
    bool av110 = ((supportedVideoFormats & SL_VIDEO_FORMAT_AV1_MAIN10) != 0 &&
                  (serverCodecModeSupport & SL_SCM_AV1_MAIN10) != 0) ||
                 ((supportedVideoFormats & SL_VIDEO_FORMAT_AV1_HIGH10_444) != 0 &&
                  (serverCodecModeSupport & SL_SCM_AV1_HIGH10_444) != 0);
    return hevc10 || av110;
}

/**
 * @brief Keep preferred codec and HDR settings mutually consistent.
 *
 * @param preferredCodec In/out preferred codec (SLVideoCodecPref*).
 * @param enableHdr In/out HDR toggle.
 * @param hevcHwDecode Whether hardware HEVC decode is supported.
 * @param av1HwDecode Whether hardware AV1 decode is supported.
 * @param displaySupportsHdr10 Whether the display supports HDR10 output.
 * @param hdrWasChanged True when the user enabled/loaded HDR (prefer switching codec to Auto);
 *                      false when the user chose H.264 (turn HDR off).
 */
static inline void SLReconcileCodecAndHdr(int *preferredCodec,
                                          bool *enableHdr,
                                          bool hevcHwDecode,
                                          bool av1HwDecode,
                                          bool displaySupportsHdr10,
                                          bool hdrWasChanged) {
    if (preferredCodec == NULL || enableHdr == NULL) {
        return;
    }

    if (*preferredCodec == SLVideoCodecPrefAv1 && !av1HwDecode) {
        *preferredCodec = SLVideoCodecPrefAuto;
    }
    if (*preferredCodec == SLVideoCodecPrefHevc && !hevcHwDecode) {
        *preferredCodec = SLVideoCodecPrefAuto;
    }

    if (!hevcHwDecode || !displaySupportsHdr10) {
        *enableHdr = false;
        return;
    }

    if (*enableHdr && *preferredCodec == SLVideoCodecPrefH264) {
        if (hdrWasChanged) {
            *preferredCodec = SLVideoCodecPrefAuto;
        } else {
            *enableHdr = false;
        }
    }
}

/**
 * @brief Return whether CLLI metadata should be attached when at least one light level field is non-zero.
 */
static inline bool SLHasContentLightLevelInfo(uint16_t maxContentLightLevel,
                                              uint16_t maxFrameAverageLightLevel) {
    return maxContentLightLevel != 0 || maxFrameAverageLightLevel != 0;
}

/**
 * @brief Return whether explicit BT.2020/PQ/BT.2020_NCL extensions should be added for HEVC Main10 HDR.
 */
static inline bool SLVideoShouldApplyHevcHdrColorExtensions(int videoFormat,
                                                            bool hdrModeEnabled) {
    return hdrModeEnabled &&
           ((videoFormat & SL_VIDEO_FORMAT_MASK_H265) != 0) &&
           ((videoFormat & SL_VIDEO_FORMAT_MASK_10BIT) != 0);
}

#endif /* SLVideoDecoderHelpers_h */
