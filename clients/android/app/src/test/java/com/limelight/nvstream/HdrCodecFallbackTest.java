package com.limelight.nvstream;

import com.limelight.nvstream.jni.MoonBridge;

import org.junit.Test;

import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

public class HdrCodecFallbackTest {
    private static final int SCM_H264 = 0x1;
    private static final int SCM_HEVC = 0x100;
    private static final int SCM_HEVC_MAIN10 = 0x200;
    private static final int SCM_AV1_MAIN10 = 0x20000;

    @Test
    public void shouldEnableHdrRequiresMatching10BitCodec() {
        assertFalse(NvConnection.shouldEnableHdr(MoonBridge.VIDEO_FORMAT_H264, SCM_HEVC_MAIN10 | SCM_AV1_MAIN10));
        assertFalse(NvConnection.shouldEnableHdr(MoonBridge.VIDEO_FORMAT_H264 | MoonBridge.VIDEO_FORMAT_H265, SCM_HEVC_MAIN10));

        // Legacy/0-capability host must disable HDR to match original Moonlight Android behavior
        assertFalse(NvConnection.shouldEnableHdr(MoonBridge.VIDEO_FORMAT_H264 | MoonBridge.VIDEO_FORMAT_H265_MAIN10, 0));
        assertFalse(NvConnection.shouldEnableHdr(MoonBridge.VIDEO_FORMAT_H264 | MoonBridge.VIDEO_FORMAT_AV1_MAIN10, 0));
        assertFalse(NvConnection.shouldEnableHdr(MoonBridge.VIDEO_FORMAT_H264 | MoonBridge.VIDEO_FORMAT_H265_MAIN10, SCM_H264 | SCM_HEVC));

        // Disjoint 10-bit codecs must not negotiate HDR
        assertFalse(NvConnection.shouldEnableHdr(MoonBridge.VIDEO_FORMAT_H264 | MoonBridge.VIDEO_FORMAT_H265_MAIN10, SCM_AV1_MAIN10));
        assertFalse(NvConnection.shouldEnableHdr(MoonBridge.VIDEO_FORMAT_H264 | MoonBridge.VIDEO_FORMAT_AV1_MAIN10, SCM_HEVC_MAIN10));

        assertTrue(NvConnection.shouldEnableHdr(MoonBridge.VIDEO_FORMAT_H264 | MoonBridge.VIDEO_FORMAT_H265_MAIN10, SCM_HEVC_MAIN10));
        assertTrue(NvConnection.shouldEnableHdr(MoonBridge.VIDEO_FORMAT_H264 | MoonBridge.VIDEO_FORMAT_AV1_MAIN10, SCM_AV1_MAIN10));
    }

    @Test
    public void shouldSendHdrModeQueryRejectsNon10BitFormats() {
        assertFalse(NvConnection.shouldSendHdrModeQuery(false, MoonBridge.VIDEO_FORMAT_H265_MAIN10));
        assertFalse(NvConnection.shouldSendHdrModeQuery(true, MoonBridge.VIDEO_FORMAT_H264));
        assertFalse(NvConnection.shouldSendHdrModeQuery(true, MoonBridge.VIDEO_FORMAT_H264 | MoonBridge.VIDEO_FORMAT_H265));
        assertTrue(NvConnection.shouldSendHdrModeQuery(true, MoonBridge.VIDEO_FORMAT_H264 | MoonBridge.VIDEO_FORMAT_H265_MAIN10));
        assertTrue(NvConnection.shouldSendHdrModeQuery(true, MoonBridge.VIDEO_FORMAT_AV1_MAIN10));
    }
}
