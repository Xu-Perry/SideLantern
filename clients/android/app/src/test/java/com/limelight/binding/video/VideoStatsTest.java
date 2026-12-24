package com.limelight.binding.video;

import com.limelight.nvstream.jni.MoonBridge;

import org.junit.Test;
import org.w3c.dom.Document;
import org.w3c.dom.Element;
import org.w3c.dom.NodeList;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

import javax.xml.parsers.DocumentBuilderFactory;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

public class VideoStatsTest {

    private static final double EPSILON = 1e-6;

    @Test
    public void computeBitrateMbpsHandlesNormalAndHighThroughputIntervals() {
        // 2,500,000 bytes in 1.0 s = 20,000,000 bits/s = 20.0 Mbps
        assertEquals(20.0, VideoStats.computeBitrateMbps(2_500_000L, 1.0), EPSILON);
        // 1,250,000 bytes in 2.0 s = 5.0 Mbps
        assertEquals(5.0, VideoStats.computeBitrateMbps(1_250_000L, 2.0), EPSILON);
        // Fractional interval: 375,000 bytes in 0.5 s = 6.0 Mbps
        assertEquals(6.0, VideoStats.computeBitrateMbps(375_000L, 0.5), EPSILON);
        // High throughput (> 32-bit bits count): 500,000,000 bytes in 20.0 s = 200.0 Mbps
        assertEquals(200.0, VideoStats.computeBitrateMbps(500_000_000L, 20.0), EPSILON);
    }

    @Test
    public void computeBitrateMbpsGuardsZeroAndInvalidInputs() {
        assertEquals(0.0, VideoStats.computeBitrateMbps(0L, 1.0), EPSILON);
        assertEquals(0.0, VideoStats.computeBitrateMbps(-1024L, 1.0), EPSILON);
        assertEquals(0.0, VideoStats.computeBitrateMbps(2_500_000L, 0.0), EPSILON);
        assertEquals(0.0, VideoStats.computeBitrateMbps(2_500_000L, -0.5), EPSILON);
        assertEquals(0.0, VideoStats.computeBitrateMbps(2_500_000L, Double.NaN), EPSILON);
        assertEquals(0.0, VideoStats.computeBitrateMbps(2_500_000L, Double.POSITIVE_INFINITY), EPSILON);
        assertEquals(0.0, VideoStats.computeBitrateMbps(2_500_000L, Double.NEGATIVE_INFINITY), EPSILON);
    }

    @Test
    public void getBitrateMbpsGuardsUnsetOrZeroDurationTimestamps() {
        VideoStats stats = new VideoStats();
        stats.recordBytesReceived(1_250_000);

        // Unset measurementStartTimestamp (0) -> 0.0
        assertEquals(0.0, stats.getBitrateMbps(5_000L), EPSILON);

        // Zero or negative elapsed duration -> 0.0
        stats.measurementStartTimestamp = 5_000L;
        assertEquals(0.0, stats.getBitrateMbps(5_000L), EPSILON);
        assertEquals(0.0, stats.getBitrateMbps(4_500L), EPSILON);

        // Positive elapsed duration -> exact Mbps
        assertEquals(10.0, stats.getBitrateMbps(6_000L), EPSILON);
    }

    @Test
    public void multiFrameAccumulationAndRolloverReset() {
        VideoStats active = new VideoStats();
        VideoStats last = new VideoStats();
        VideoStats global = new VideoStats();

        active.measurementStartTimestamp = 10_000L;

        // Simulate IDR frame (SPS + PPS + PICDATA) + P-frames across first 1s window
        active.recordBytesReceived(32);     // SPS
        active.recordBytesReceived(16);     // PPS
        active.recordBytesReceived(0);      // ignored
        active.recordBytesReceived(-50);    // ignored
        active.recordBytesReceived(99_952); // IDR picdata -> subtotal 100,000 bytes
        active.totalFramesReceived++;
        active.totalFrames++;

        // 59 P-frames * 40,000 bytes = 2,360,000 bytes; total = 2,460,000 bytes
        for (int i = 0; i < 59; i++) {
            active.recordBytesReceived(40_000);
            active.totalFramesReceived++;
            active.totalFrames++;
        }
        assertEquals(2_460_000L, active.totalBytesReceived);

        // Before 1000ms has elapsed -> no rollover
        assertNull(VideoStats.rolloverIfDue(active, last, global, 10_999L, 1_000L, true));
        assertEquals(2_460_000L, active.totalBytesReceived);

        // Rollover #1 at t = 11,000ms (1.0s elapsed) -> 2,460,000 * 8 / 1e6 = 19.68 Mbps
        VideoStats snap1 = VideoStats.rolloverIfDue(active, last, global, 11_000L, 1_000L, true);
        assertNotNull(snap1);
        assertEquals(19.68, snap1.getBitrateMbps(11_000L), EPSILON);
        assertEquals(60.0f, snap1.getFps(11_000L).receivedFps, 1e-4f);

        // Active window must be cleanly reset for the next interval
        assertEquals(0L, active.totalBytesReceived);
        assertEquals(0, active.totalFramesReceived);
        assertEquals(11_000L, active.measurementStartTimestamp);
        assertEquals(2_460_000L, last.totalBytesReceived);
        assertEquals(2_460_000L, global.totalBytesReceived);

        // Window #2: lower bitrate (1,290,000 bytes in 1.0s = 10.32 Mbps)
        active.recordBytesReceived(1_290_000);
        active.totalFramesReceived = 60;
        active.totalFrames = 60;

        // Rollover #2 at t = 12,000ms -> 2s rolling window = (2,460,000 + 1,290,000) * 8 / 2e6 = 15.0 Mbps
        VideoStats snap2 = VideoStats.rolloverIfDue(active, last, global, 12_000L, 1_000L, true);
        assertNotNull(snap2);
        assertEquals(15.0, snap2.getBitrateMbps(12_000L), EPSILON);
        assertEquals(0L, active.totalBytesReceived);
        assertEquals(12_000L, active.measurementStartTimestamp);
        assertEquals(1_290_000L, last.totalBytesReceived);
        assertEquals(3_750_000L, global.totalBytesReceived);
    }

    @Test
    public void zeroByteIdleAndStallIntervalsDropToZeroMbps() {
        VideoStats active = new VideoStats();
        VideoStats last = new VideoStats();
        VideoStats global = new VideoStats();

        // Active streaming for 1s at 20.0 Mbps
        active.measurementStartTimestamp = 1_000L;
        active.recordBytesReceived(2_500_000);
        active.totalFramesReceived = 60;
        active.totalFrames = 60;
        active.minHostProcessingLatency = 25;

        VideoStats snapActive = VideoStats.rolloverIfDue(active, last, global, 2_000L, 1_000L, true);
        assertNotNull(snapActive);
        assertEquals(20.0, snapActive.getBitrateMbps(2_000L), EPSILON);

        // Stall interval #1 (t = 2,000..3,000ms, 0 bytes received): 2s rolling average halves to 10.0 Mbps
        VideoStats snapStall1 = VideoStats.rolloverIfDue(active, last, global, 3_000L, 1_000L, true);
        assertNotNull(snapStall1);
        assertEquals(10.0, snapStall1.getBitrateMbps(3_000L), EPSILON);
        assertEquals(25, snapStall1.minHostProcessingLatency);

        // Stall interval #2 (t = 3,000..4,000ms, 0 bytes received): drops cleanly to 0.0 Mbps (not stale!)
        VideoStats snapStall2 = VideoStats.rolloverIfDue(active, last, global, 4_000L, 1_000L, true);
        assertNotNull(snapStall2);
        assertEquals(0.0, snapStall2.getBitrateMbps(4_000L), EPSILON);
        assertEquals(0.0f, snapStall2.getFps(4_000L).receivedFps, 1e-4f);
    }

    @Test
    public void longStallGapDiscardsStalePreviousWindowImmediately() {
        VideoStats active = new VideoStats();
        VideoStats last = new VideoStats();
        VideoStats global = new VideoStats();

        active.measurementStartTimestamp = 1_000L;
        active.recordBytesReceived(2_500_000);
        VideoStats.rolloverIfDue(active, last, global, 2_000L, 1_000L, false);
        assertEquals(2_500_000L, last.totalBytesReceived);

        // No packets and no rollover for 3 full seconds (t = 2,000..5,000ms >= 2 * windowDurationMs)
        VideoStats snapAfterLongStall = VideoStats.rolloverIfDue(active, last, global, 5_000L, 1_000L, true);
        assertNotNull(snapAfterLongStall);
        assertEquals(0.0, snapAfterLongStall.getBitrateMbps(5_000L), EPSILON);

        // When traffic resumes at 20.0 Mbps for 1s (t = 5,000..6,000ms), recovery is not diluted by the 3s gap
        active.recordBytesReceived(2_500_000);
        VideoStats snapRecovered = VideoStats.rolloverIfDue(active, last, global, 6_000L, 1_000L, true);
        assertNotNull(snapRecovered);
        assertEquals(20.0, snapRecovered.getBitrateMbps(6_000L), EPSILON);
    }

    @Test
    public void clearAndCopyPreserveAndResetBytesReceived() {
        VideoStats source = new VideoStats();
        source.measurementStartTimestamp = 2_000L;
        source.recordBytesReceived(500_000);

        VideoStats copy = new VideoStats();
        copy.copy(source);
        assertEquals(500_000L, copy.totalBytesReceived);
        assertEquals(4.0, copy.getBitrateMbps(3_000L), EPSILON);

        copy.clear();
        assertEquals(0L, copy.totalBytesReceived);
        assertEquals(0L, copy.measurementStartTimestamp);
        assertEquals(0.0, copy.getBitrateMbps(4_000L), EPSILON);
    }

    @Test
    public void formatBitrateFormatsLocalizedStringsSafely() {
        assertEquals("Incoming bitrate: 24.5 Mbps",
                VideoStats.formatBitrate(Locale.US, "Incoming bitrate: %1$.1f Mbps", 24.54));
        assertEquals("Incoming bitrate: 0.0 Mbps",
                VideoStats.formatBitrate(Locale.US, "Incoming bitrate: %1$.1f Mbps", 0.0));
        assertEquals("Incoming bitrate: 0.0 Mbps",
                VideoStats.formatBitrate(Locale.US, "Incoming bitrate: %1$.1f Mbps", -3.2));
        assertEquals("Incoming bitrate: 0.0 Mbps",
                VideoStats.formatBitrate(Locale.US, "Incoming bitrate: %1$.1f Mbps", Double.NaN));
        assertEquals("Incoming bitrate: 0.0 Mbps",
                VideoStats.formatBitrate(Locale.US, "Incoming bitrate: %1$.1f Mbps", Double.POSITIVE_INFINITY));
        assertEquals("实时码率：15.0 Mbps",
                VideoStats.formatBitrate(Locale.SIMPLIFIED_CHINESE, "实时码率：%1$.1f Mbps", 15.0));
        assertEquals("实时码率：0.0 Mbps",
                VideoStats.formatBitrate(Locale.SIMPLIFIED_CHINESE, "实时码率：%1$.1f Mbps", 0.0));
    }

    @Test
    public void perfOverlayStringsMatchKeysPlaceholdersAndTypography() throws Exception {
        File enFile = resolveAndroidFile("src/main/res/values/strings.xml");
        File zhFile = resolveAndroidFile("src/main/res/values-zh-rCN/strings.xml");
        assertTrue("Missing EN strings.xml at " + enFile.getPath(), enFile.exists());
        assertTrue("Missing zh-rCN strings.xml at " + zhFile.getPath(), zhFile.exists());

        Map<String, String> enStrings = parseStrings(enFile);
        Map<String, String> zhStrings = parseStrings(zhFile);

        Set<String> expectedKeys = new HashSet<>(Arrays.asList(
                "perf_overlay_streamdetails",
                "perf_overlay_decoder",
                "perf_overlay_unknown",
                "perf_overlay_incomingfps",
                "perf_overlay_renderingfps",
                "perf_overlay_bitrate",
                "perf_overlay_netdrops",
                "perf_overlay_netlatency",
                "perf_overlay_hostprocessinglatency",
                "perf_overlay_dectime"
        ));

        Map<String, String> enPerf = filterByPrefix(enStrings, "perf_overlay_");
        Map<String, String> zhPerf = filterByPrefix(zhStrings, "perf_overlay_");

        assertEquals(expectedKeys, enPerf.keySet());
        assertEquals(expectedKeys, zhPerf.keySet());

        for (String key : expectedKeys) {
            String enVal = enPerf.get(key);
            String zhVal = zhPerf.get(key);
            assertEquals("Placeholder mismatch for " + key,
                    extractPlaceholders(enVal), extractPlaceholders(zhVal));
            assertFalse("Unexpected space after full-width colon in " + key + ": " + zhVal,
                    zhVal.contains("： "));
            assertFalse("Unexpected ASCII colon in " + key + ": " + zhVal,
                    zhVal.contains(":"));
            assertFalse("Unexpected ASCII parentheses in " + key + ": " + zhVal,
                    zhVal.contains("(") || zhVal.contains(")"));
        }

        assertEquals("Unknown", enStrings.get("perf_overlay_unknown"));
        assertEquals("未知", zhStrings.get("perf_overlay_unknown"));
        assertEquals("启用性能信息", zhStrings.get("title_enable_perf_overlay"));
        assertEquals("在串流中显示实时性能信息", zhStrings.get("summary_enable_perf_overlay"));
    }

    @Test
    public void resolveDecoderNameUsesLocalizedUnknownFallback() {
        assertEquals("OMX.avc", MediaCodecDecoderRenderer.resolveDecoderName(
                MoonBridge.VIDEO_FORMAT_H264, "OMX.avc", "OMX.hevc", "OMX.av1", "Unknown"));
        assertEquals("Unknown", MediaCodecDecoderRenderer.resolveDecoderName(
                MoonBridge.VIDEO_FORMAT_H264, null, "OMX.hevc", "OMX.av1", "Unknown"));

        assertEquals("OMX.hevc", MediaCodecDecoderRenderer.resolveDecoderName(
                MoonBridge.VIDEO_FORMAT_H265, "OMX.avc", "OMX.hevc", "OMX.av1", "未知"));
        assertEquals("未知", MediaCodecDecoderRenderer.resolveDecoderName(
                MoonBridge.VIDEO_FORMAT_H265, "OMX.avc", null, "OMX.av1", "未知"));

        assertEquals("OMX.av1", MediaCodecDecoderRenderer.resolveDecoderName(
                MoonBridge.VIDEO_FORMAT_AV1_MAIN8, "OMX.avc", "OMX.hevc", "OMX.av1", "Unknown"));
        assertEquals("未知", MediaCodecDecoderRenderer.resolveDecoderName(
                MoonBridge.VIDEO_FORMAT_AV1_MAIN10, "OMX.avc", "OMX.hevc", null, "未知"));

        assertEquals("未知", MediaCodecDecoderRenderer.resolveDecoderName(
                0, "OMX.avc", "OMX.hevc", "OMX.av1", "未知"));

        File rendererFile = resolveAndroidFile(
                "src/main/java/com/limelight/binding/video/MediaCodecDecoderRenderer.java");
        assertTrue("Missing MediaCodecDecoderRenderer.java at " + rendererFile.getPath(),
                rendererFile.exists());
        try {
            String source = new String(Files.readAllBytes(rendererFile.toPath()), StandardCharsets.UTF_8);
            assertFalse("MediaCodecDecoderRenderer must not hardcode \"(unknown)\"",
                    source.contains("\"(unknown)\""));
        } catch (Exception e) {
            throw new AssertionError("Failed to read " + rendererFile.getPath(), e);
        }
    }

    private static File resolveAndroidFile(String relativePath) {
        File file = new File(relativePath);
        if (!file.exists()) {
            file = new File("app/" + relativePath);
        }
        return file;
    }

    private static Map<String, String> parseStrings(File xmlFile) throws Exception {
        DocumentBuilderFactory factory = DocumentBuilderFactory.newInstance();
        factory.setExpandEntityReferences(false);
        Document doc = factory.newDocumentBuilder().parse(xmlFile);
        NodeList nodes = doc.getElementsByTagName("string");
        Map<String, String> map = new TreeMap<>();
        for (int i = 0; i < nodes.getLength(); i++) {
            Element el = (Element) nodes.item(i);
            map.put(el.getAttribute("name"), el.getTextContent());
        }
        return map;
    }

    private static Map<String, String> filterByPrefix(Map<String, String> source, String prefix) {
        Map<String, String> filtered = new TreeMap<>();
        for (Map.Entry<String, String> entry : source.entrySet()) {
            if (entry.getKey().startsWith(prefix)) {
                filtered.put(entry.getKey(), entry.getValue());
            }
        }
        return filtered;
    }

    private static List<String> extractPlaceholders(String format) {
        Pattern pattern = Pattern.compile("%(?:[0-9]+\\$)?[-#+ 0,(]*[0-9]*(?:\\.[0-9]+)?[a-zA-Z%]");
        Matcher matcher = pattern.matcher(format);
        List<String> placeholders = new ArrayList<>();
        while (matcher.find()) {
            placeholders.add(matcher.group());
        }
        Collections.sort(placeholders);
        return placeholders;
    }
}
