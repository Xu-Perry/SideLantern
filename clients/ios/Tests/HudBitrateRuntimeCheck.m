#import <UIKit/UIKit.h>
#import <math.h>
#import <stdint.h>
#import <unistd.h>

// Loaded into the simulator's Debug app to verify live video stats accumulation
// and the localized performance HUD formatting/layout.

typedef struct {
    CFTimeInterval startTime;
    CFTimeInterval endTime;
    int totalFrames;
    int receivedFrames;
    int renderedFrames;
    int networkDroppedFrames;
    int totalHostProcessingLatency;
    int framesWithHostProcessingLatency;
    int maxHostProcessingLatency;
    int minHostProcessingLatency;
    uint64_t receivedBytes;
    double decoderTimeMs;
} HudCheckVideoStats;

@protocol HudCheckConnectionClass <NSObject>
+ (void)resetVideoStats;
+ (void)recordVideoDecodeUnitWithFrameNumber:(int)frameNumber
                                  fullLength:(int)fullLength
                       hostProcessingLatency:(uint16_t)hostProcessingLatency
                                      atTime:(CFTimeInterval)timestamp;
+ (void)recordVideoFrameRenderedWithEnqueueTimeUs:(uint64_t)enqueueTimeUs
                                     renderTimeUs:(uint64_t)renderTimeUs;
+ (BOOL)getVideoStats:(HudCheckVideoStats *)stats atTime:(CFTimeInterval)timestamp;
+ (double)bitrateMbpsForVideoStats:(const HudCheckVideoStats *)stats;
@end

@protocol HudCheckStreamManagerClass <NSObject>
+ (NSString *)formatStatsOverlayTextWithStats:(const HudCheckVideoStats *)stats
                                        width:(int)width
                                       height:(int)height
                                    codecName:(NSString *)codecName
                                       hasRtt:(BOOL)hasRtt
                                        rttMs:(uint32_t)rttMs
                                   varianceMs:(uint32_t)varianceMs;
@end

@protocol HudCheckStreamFrameClass <NSObject>
+ (UIFont *)hudOverlayFont;
+ (void)configureHudOverlayTextView:(UITextView *)textView font:(UIFont *)font;
+ (CGRect)hudOverlayFrameForTextView:(UITextView *)textView inBounds:(CGRect)bounds;
@end

@protocol HudCheckLanguageManager <NSObject>
+ (instancetype)sharedManager;
- (void)installBundleOverride;
- (void)setSelectedLanguageCode:(NSString *)code;
@end

static void Require(BOOL condition, NSString *message) {
    if (!condition) {
        @throw [NSException exceptionWithName:@"HudBitrateCheckFailed" reason:message userInfo:nil];
    }
}

static void RequireApprox(double actual, double expected, double tolerance, NSString *message) {
    if (!isfinite(actual) || fabs(actual - expected) > tolerance) {
        NSString *detail = [NSString stringWithFormat:@"%@ (actual=%.6f expected=%.6f)", message, actual, expected];
        @throw [NSException exceptionWithName:@"HudBitrateCheckFailed" reason:detail userInfo:nil];
    }
}

static uint64_t RenderTimeForTime(CFTimeInterval now) {
    return (uint64_t)llround(now * 1000000.0);
}

static uint64_t EnqueueTimeForDelta(CFTimeInterval now, double deltaMs) {
    return (uint64_t)llround(now * 1000000.0 - deltaMs * 1000.0);
}

static void CheckBitrateMath(Class<HudCheckConnectionClass> connClass) {
    RequireApprox([connClass bitrateMbpsForVideoStats:NULL], 0.0, 1e-9, @"NULL stats must return 0.0 Mbps");

    HudCheckVideoStats stats = {0};
    stats.startTime = 10.0;
    stats.endTime = 11.0;
    stats.receivedBytes = 4050000;
    RequireApprox([connClass bitrateMbpsForVideoStats:&stats], 32.4, 1e-6, @"Normal 1.0s interval bitrate mismatch");

    stats.startTime = 20.0;
    stats.endTime = 20.5;
    stats.receivedBytes = 1250000;
    RequireApprox([connClass bitrateMbpsForVideoStats:&stats], 20.0, 1e-6, @"Sub-second interval bitrate mismatch");

    // 64-bit byte accumulator (> 4 GB over 60 seconds = 800 Mbps)
    stats.startTime = 0.0;
    stats.endTime = 60.0;
    stats.receivedBytes = 6000000000ULL;
    RequireApprox([connClass bitrateMbpsForVideoStats:&stats], 800.0, 1e-6, @"64-bit receivedBytes bitrate mismatch");

    // Zero bytes
    stats.startTime = 30.0;
    stats.endTime = 31.0;
    stats.receivedBytes = 0;
    RequireApprox([connClass bitrateMbpsForVideoStats:&stats], 0.0, 1e-9, @"Zero-byte interval must return 0.0 Mbps");

    // Zero duration guard
    stats.startTime = 40.0;
    stats.endTime = 40.0;
    stats.receivedBytes = 4050000;
    RequireApprox([connClass bitrateMbpsForVideoStats:&stats], 0.0, 1e-9, @"Zero-duration interval must return 0.0 Mbps");

    // Negative duration guard
    stats.startTime = 41.0;
    stats.endTime = 40.5;
    stats.receivedBytes = 4050000;
    RequireApprox([connClass bitrateMbpsForVideoStats:&stats], 0.0, 1e-9, @"Negative-duration interval must return 0.0 Mbps");

    // Non-finite duration guard
    stats.startTime = 0.0;
    stats.endTime = NAN;
    stats.receivedBytes = 4050000;
    RequireApprox([connClass bitrateMbpsForVideoStats:&stats], 0.0, 1e-9, @"NaN duration must return 0.0 Mbps");

    puts("HudBitrateRuntimeCheck: bitrate math and guards passed");
}

static void CheckRenderedFrameAndDecodeTimeGuards(Class<HudCheckConnectionClass> connClass) {
    HudCheckVideoStats snapshot = {0};

    // Rendered stats must not create a fake session after reset/cleanup.
    [connClass resetVideoStats];
    [connClass recordVideoFrameRenderedWithEnqueueTimeUs:EnqueueTimeForDelta(10.0, 5.0) renderTimeUs:RenderTimeForTime(10.0)];
    Require(![connClass getVideoStats:&snapshot atTime:10.5], @"Rendered-only record must not create a stats session");

    [connClass resetVideoStats];
    [connClass recordVideoDecodeUnitWithFrameNumber:1 fullLength:1000 hostProcessingLatency:0 atTime:10.0];
    [connClass recordVideoFrameRenderedWithEnqueueTimeUs:EnqueueTimeForDelta(10.0, 5.0) renderTimeUs:RenderTimeForTime(10.0)];
    // Negative delta must be ignored
    [connClass recordVideoFrameRenderedWithEnqueueTimeUs:(uint64_t)llround(10.0 * 1000000.0 + 1000.0) renderTimeUs:RenderTimeForTime(10.0)];
    // Exactly 1000ms must be ignored
    [connClass recordVideoFrameRenderedWithEnqueueTimeUs:EnqueueTimeForDelta(10.0, 1000.0) renderTimeUs:RenderTimeForTime(10.0)];
    // 999ms is inside the accepted range
    [connClass recordVideoFrameRenderedWithEnqueueTimeUs:EnqueueTimeForDelta(10.0, 999.0) renderTimeUs:RenderTimeForTime(10.0)];
    // Zero delta is accepted
    [connClass recordVideoFrameRenderedWithEnqueueTimeUs:EnqueueTimeForDelta(10.0, 0.0) renderTimeUs:RenderTimeForTime(10.0)];

    // Rollover copies rendered/decode stats into the completed window
    [connClass recordVideoDecodeUnitWithFrameNumber:2 fullLength:1000 hostProcessingLatency:0 atTime:11.0];
    Require([connClass getVideoStats:&snapshot atTime:11.1], @"Completed window must be available");
    Require(snapshot.receivedFrames == 1, @"First window received frame count mismatch");
    Require(snapshot.renderedFrames == 5, @"Rendered frame count mismatch");
    RequireApprox(snapshot.decoderTimeMs, 1004.0, 1e-6, @"Decode time sample gating removed valid samples");
    RequireApprox(snapshot.decoderTimeMs / snapshot.receivedFrames, 1004.0, 1e-6, @"Decode time average baseline mismatch");

    [connClass resetVideoStats];
    puts("HudBitrateRuntimeCheck: rendered frames and decode time guards passed");
}

static void CheckAccumulationRolloverIdleAndReset(Class<HudCheckConnectionClass> connClass) {
    HudCheckVideoStats snapshot = {0};

    [connClass resetVideoStats];
    Require(![connClass getVideoStats:&snapshot atTime:10.0], @"Fresh reset must not report stats before frames arrive");

    // Accumulate multiple decode units across a 1.0s interval
    [connClass recordVideoDecodeUnitWithFrameNumber:1 fullLength:1000000 hostProcessingLatency:30 atTime:10.00];
    [connClass recordVideoFrameRenderedWithEnqueueTimeUs:EnqueueTimeForDelta(10.00, 4.0) renderTimeUs:RenderTimeForTime(10.00)];
    [connClass recordVideoDecodeUnitWithFrameNumber:2 fullLength:1500000 hostProcessingLatency:50 atTime:10.25];
    [connClass recordVideoFrameRenderedWithEnqueueTimeUs:EnqueueTimeForDelta(10.25, 6.0) renderTimeUs:RenderTimeForTime(10.25)];
    [connClass recordVideoDecodeUnitWithFrameNumber:3 fullLength:1550000 hostProcessingLatency:40 atTime:10.50];
    [connClass recordVideoFrameRenderedWithEnqueueTimeUs:EnqueueTimeForDelta(10.50, 8.0) renderTimeUs:RenderTimeForTime(10.50)];
    // Negative fullLength must not underflow receivedBytes; paused frame is received but not rendered
    [connClass recordVideoDecodeUnitWithFrameNumber:4 fullLength:-100 hostProcessingLatency:0 atTime:10.75];

    Require(![connClass getVideoStats:&snapshot atTime:10.80], @"Incomplete first interval must not report stats yet");

    // Frame 5 at t=11.00 triggers rollover of [10.00, 11.00]
    [connClass recordVideoDecodeUnitWithFrameNumber:5 fullLength:500000 hostProcessingLatency:0 atTime:11.00];
    Require([connClass getVideoStats:&snapshot atTime:11.20], @"Completed interval must be available after rollover");
    Require(snapshot.receivedBytes == 4050000ULL, @"Multi-unit receivedBytes accumulation mismatch");
    Require(snapshot.receivedFrames == 4 && snapshot.totalFrames == 4, @"Multi-unit frame count mismatch");
    Require(snapshot.renderedFrames == 3, @"Rendered frame count must exclude unsubmitted frames");
    RequireApprox(snapshot.decoderTimeMs, 18.0, 1e-6, @"Decode time accumulation mismatch");
    Require(snapshot.minHostProcessingLatency == 30 && snapshot.maxHostProcessingLatency == 50, @"Host latency min/max mismatch");
    RequireApprox([connClass bitrateMbpsForVideoStats:&snapshot], 32.4, 1e-6, @"Rolled interval bitrate mismatch");

    // Next interval must start fresh with only Frame 5 + Frame 6 (1,000,000 bytes = 8.0 Mbps)
    [connClass recordVideoFrameRenderedWithEnqueueTimeUs:EnqueueTimeForDelta(11.00, 3.0) renderTimeUs:RenderTimeForTime(11.00)];
    [connClass recordVideoDecodeUnitWithFrameNumber:6 fullLength:500000 hostProcessingLatency:0 atTime:11.50];
    [connClass recordVideoFrameRenderedWithEnqueueTimeUs:EnqueueTimeForDelta(11.50, 4.0) renderTimeUs:RenderTimeForTime(11.50)];
    [connClass recordVideoDecodeUnitWithFrameNumber:7 fullLength:250000 hostProcessingLatency:0 atTime:12.00];
    Require([connClass getVideoStats:&snapshot atTime:12.10], @"Second interval must be available after rollover");
    Require(snapshot.receivedBytes == 1000000ULL, @"Second interval must reset accumulated bytes cleanly");
    Require(snapshot.receivedFrames == 2 && snapshot.renderedFrames == 2, @"Second interval frame counters mismatch");
    RequireApprox(snapshot.decoderTimeMs, 7.0, 1e-6, @"Second interval decode time must reset cleanly");
    RequireApprox([connClass bitrateMbpsForVideoStats:&snapshot], 8.0, 1e-6, @"Second interval bitrate mismatch");

    // Stream stalls after Frame 7 (250,000 bytes at t=12.00):
    // t=13.00 rolls [12.00, 13.00] with Frame 7 (2.0 Mbps)
    Require([connClass getVideoStats:&snapshot atTime:13.00], @"First stall poll should roll pending window");
    Require(snapshot.receivedBytes == 250000ULL, @"Pending window byte count mismatch");
    Require(snapshot.renderedFrames == 0 && snapshot.decoderTimeMs == 0.0, @"Unrendered pending interval mismatch");
    RequireApprox([connClass bitrateMbpsForVideoStats:&snapshot], 2.0, 1e-6, @"Pending window bitrate mismatch");

    // t=14.00 has zero received bytes during [13.00, 14.00] -> must drop to 0.0 Mbps (not hold stale value!)
    Require([connClass getVideoStats:&snapshot atTime:14.00], @"Idle interval should report completed zero-byte window");
    Require(snapshot.receivedBytes == 0ULL && snapshot.totalFrames == 0, @"Idle interval must report zero bytes and frames");
    Require(snapshot.renderedFrames == 0 && snapshot.decoderTimeMs == 0.0, @"Idle interval must report zero rendered/decode stats");
    RequireApprox([connClass bitrateMbpsForVideoStats:&snapshot], 0.0, 1e-9, @"Idle interval must drop to 0.0 Mbps");

    // Continued stall at t=15.00 stays at 0.0 Mbps
    Require([connClass getVideoStats:&snapshot atTime:15.00], @"Continued stall should stay valid at 0.0 Mbps");
    RequireApprox([connClass bitrateMbpsForVideoStats:&snapshot], 0.0, 1e-9, @"Continued stall must stay at 0.0 Mbps");

    // Immediate stall after timer-driven rollover
    [connClass resetVideoStats];
    Require(![connClass getVideoStats:&snapshot atTime:19.0], @"resetVideoStats must clear previous session stats");

    [connClass recordVideoDecodeUnitWithFrameNumber:1 fullLength:2500000 hostProcessingLatency:0 atTime:20.0];
    [connClass recordVideoFrameRenderedWithEnqueueTimeUs:EnqueueTimeForDelta(20.0, 10.0) renderTimeUs:RenderTimeForTime(20.0)];
    Require([connClass getVideoStats:&snapshot atTime:21.0], @"Timer rollover after 1.0s should complete first window");
    RequireApprox([connClass bitrateMbpsForVideoStats:&snapshot], 20.0, 1e-6, @"Timer-rolled window bitrate mismatch");
    Require(snapshot.renderedFrames == 1, @"Timer-rolled rendered count mismatch");
    RequireApprox(snapshot.decoderTimeMs, 10.0, 1e-6, @"Timer-rolled decode time mismatch");

    Require([connClass getVideoStats:&snapshot atTime:22.0], @"Subsequent idle tick must roll zero-byte window");
    RequireApprox([connClass bitrateMbpsForVideoStats:&snapshot], 0.0, 1e-9, @"Zero-byte idle tick must report 0.0 Mbps");

    // Final reset clears all state
    [connClass resetVideoStats];
    Require(![connClass getVideoStats:&snapshot atTime:23.0], @"Post-cleanup poll must return NO");

    puts("HudBitrateRuntimeCheck: accumulation, rollover, idle 0.0 Mbps drop, and reset passed");
}

static NSArray<NSString *> *ExtractFormatSpecifiers(NSString *format) {
    NSError *error = nil;
    NSRegularExpression *regex = [NSRegularExpression regularExpressionWithPattern:@"%%|%(?:[0-9]+\\$)?[-+ #0]*[0-9]*(?:\\.[0-9]+)?(?:hh|h|ll|l|q|L|z|t|j)?[@dDuUxXoOfeEgGcCsSpaA]"
                                                                           options:0
                                                                             error:&error];
    Require(regex != nil && error == nil, [NSString stringWithFormat:@"Regex compile failed: %@", error]);

    NSMutableArray<NSString *> *tokens = [NSMutableArray array];
    NSArray<NSTextCheckingResult *> *matches = [regex matchesInString:format options:0 range:NSMakeRange(0, format.length)];
    for (NSTextCheckingResult *match in matches) {
        [tokens addObject:[format substringWithRange:match.range]];
    }
    return tokens;
}

static void ValidatePositionalPlaceholders(NSString *format, NSString *key) {
    NSArray<NSString *> *tokens = ExtractFormatSpecifiers(format);
    NSRegularExpression *positional = [NSRegularExpression regularExpressionWithPattern:@"^%(?:([0-9]+)\\$)"
                                                                               options:0
                                                                                 error:nil];
    NSUInteger expectedIndex = 1;
    for (NSString *token in tokens) {
        if ([token isEqualToString:@"%%"]) {
            continue;
        }
        NSTextCheckingResult *match = [positional firstMatchInString:token options:0 range:NSMakeRange(0, token.length)];
        Require(match != nil && [match rangeAtIndex:1].location != NSNotFound,
                [NSString stringWithFormat:@"Missing positional index for %@ in %@", token, key]);
        NSString *indexString = [token substringWithRange:[match rangeAtIndex:1]];
        Require(indexString.integerValue == (NSInteger)expectedIndex,
                [NSString stringWithFormat:@"Non-contiguous placeholder index in %@: %@", key, token]);
        expectedIndex++;
    }
}

static NSDictionary<NSString *, NSString *> *LoadStreamTargetStrings(NSString *localization) {
    NSBundle *bundle = [NSBundle mainBundle];
    NSString *lprojPath = [bundle pathForResource:localization ofType:@"lproj"];
    NSBundle *locBundle = lprojPath.length > 0 ? [NSBundle bundleWithPath:lprojPath] : nil;
    NSString *stringsPath = [locBundle pathForResource:@"StreamTarget" ofType:@"strings"];
    if (stringsPath.length == 0) {
        stringsPath = [bundle pathForResource:@"StreamTarget" ofType:@"strings" inDirectory:nil forLocalization:localization];
    }
    Require(stringsPath.length > 0, [NSString stringWithFormat:@"Missing %@.lproj/StreamTarget.strings", localization]);

    NSDictionary<NSString *, NSString *> *dict = [NSDictionary dictionaryWithContentsOfFile:stringsPath];
    Require([dict isKindOfClass:[NSDictionary class]], [NSString stringWithFormat:@"Failed to parse %@", stringsPath]);
    return dict;
}

static void CheckHudLocalizationStrings(void) {
    NSDictionary<NSString *, NSString *> *enStrings = LoadStreamTargetStrings(@"en");
    NSDictionary<NSString *, NSString *> *zhStrings = LoadStreamTargetStrings(@"zh-Hans");

    NSDictionary<NSString *, NSString *> *expectedEn = @{
        @"stream.hud.video_stream": @"Video stream: %1$@ %2$.2f FPS",
        @"stream.hud.decoder": @"Decoder: %1$@",
        @"stream.hud.codec_unknown": @"Unknown",
        @"stream.hud.incoming_fps": @"Incoming frame rate from network: %1$.2f FPS",
        @"stream.hud.rendering_fps": @"Rendering frame rate: %1$.2f FPS",
        @"stream.hud.bitrate": @"Incoming bitrate: %1$.1f Mbps",
        @"stream.hud.network_drops": @"Frames dropped by your network connection: %1$.2f%%",
        @"stream.hud.network_latency": @"Average network latency: %1$u ms (variance: %2$u ms)",
        @"stream.hud.network_latency_na": @"Average network latency: N/A",
        @"stream.hud.host_latency": @"Host processing latency min/max/average: %1$.1f/%2$.1f/%3$.1f ms",
        @"stream.hud.decode_time": @"Average decoding time: %1$.2f ms",
    };
    NSDictionary<NSString *, NSString *> *expectedZh = @{
        @"stream.hud.video_stream": @"视频流：%1$@ %2$.2f FPS",
        @"stream.hud.decoder": @"解码器：%1$@",
        @"stream.hud.codec_unknown": @"未知",
        @"stream.hud.incoming_fps": @"网络接收帧率：%1$.2f FPS",
        @"stream.hud.rendering_fps": @"渲染帧率：%1$.2f FPS",
        @"stream.hud.bitrate": @"实时码率：%1$.1f Mbps",
        @"stream.hud.network_drops": @"网络丢帧率：%1$.2f%%",
        @"stream.hud.network_latency": @"平均网络延迟：%1$u ms（抖动：%2$u ms）",
        @"stream.hud.network_latency_na": @"平均网络延迟：暂无",
        @"stream.hud.host_latency": @"主机处理延迟（最小/最大/平均）：%1$.1f/%2$.1f/%3$.1f ms",
        @"stream.hud.decode_time": @"平均解码耗时：%1$.2f ms",
    };

    NSMutableSet<NSString *> *enHudKeys = [NSMutableSet set];
    NSMutableSet<NSString *> *zhHudKeys = [NSMutableSet set];
    for (NSString *key in enStrings) {
        if ([key hasPrefix:@"stream.hud."]) {
            [enHudKeys addObject:key];
        }
    }
    for (NSString *key in zhStrings) {
        if ([key hasPrefix:@"stream.hud."]) {
            [zhHudKeys addObject:key];
        }
    }

    Require([enHudKeys isEqualToSet:zhHudKeys],
            [NSString stringWithFormat:@"Mismatched stream.hud.* key sets between en (%@) and zh-Hans (%@)", enHudKeys, zhHudKeys]);
    Require([enHudKeys isEqualToSet:[NSSet setWithArray:expectedEn.allKeys]],
            [NSString stringWithFormat:@"Unexpected stream.hud.* key set: %@", enHudKeys]);
    Require(![enHudKeys containsObject:@"stream.hud.network_latency_value"],
            @"Unused stream.hud.network_latency_value key must be removed");

    for (NSString *key in expectedEn) {
        NSString *enVal = enStrings[key];
        NSString *zhVal = zhStrings[key];
        Require([enVal isEqualToString:expectedEn[key]],
                [NSString stringWithFormat:@"Unexpected en value for %@: %@", key, enVal]);
        Require([zhVal isEqualToString:expectedZh[key]],
                [NSString stringWithFormat:@"Unexpected zh-Hans value for %@: %@", key, zhVal]);
        Require([ExtractFormatSpecifiers(enVal) isEqualToArray:ExtractFormatSpecifiers(zhVal)],
                [NSString stringWithFormat:@"Format specifier mismatch for %@: en=%@ zh-Hans=%@", key, enVal, zhVal]);
        ValidatePositionalPlaceholders(enVal, [key stringByAppendingString:@" (en)"]);
        ValidatePositionalPlaceholders(zhVal, [key stringByAppendingString:@" (zh-Hans)"]);
        Require(![zhVal containsString:@"： "],
                [NSString stringWithFormat:@"Unexpected ASCII space after fullwidth colon in zh-Hans key %@", key]);
        Require(![zhVal containsString:@":"],
                [NSString stringWithFormat:@"Unexpected ASCII colon in zh-Hans key %@", key]);
        Require(![zhVal containsString:@"("] && ![zhVal containsString:@")"],
                [NSString stringWithFormat:@"Unexpected ASCII parentheses in zh-Hans key %@", key]);
    }

    puts("HudBitrateRuntimeCheck: en/zh-Hans stream.hud.* completeness and format specifiers passed");
}

static NSArray<NSString *> *OverlayLines(NSString *overlay) {
    return overlay != nil ? [overlay componentsSeparatedByString:@"\n"] : @[];
}

static void RequireOverlayLines(NSString *overlay, NSArray<NSString *> *expected, NSString *context) {
    Require(overlay != nil, [NSString stringWithFormat:@"%@: overlay is nil", context]);
    NSArray<NSString *> *actual = OverlayLines(overlay);
    Require([actual isEqualToArray:expected],
            [NSString stringWithFormat:@"%@: overlay mismatch\nactual=%@\nexpected=%@", context, actual, expected]);
}

static void VerifyHudOverlayLayout(Class<HudCheckStreamFrameClass> frameClass,
                                   NSString *text,
                                   CGRect bounds,
                                   UIFont *font,
                                   NSString *context) {
    dispatch_sync(dispatch_get_main_queue(), ^{
        UITextView *overlayView = [[UITextView alloc] initWithFrame:CGRectZero];
        [frameClass configureHudOverlayTextView:overlayView font:font];
        overlayView.text = text;
        CGRect frame = [frameClass hudOverlayFrameForTextView:overlayView inBounds:bounds];
        overlayView.frame = frame;
        [overlayView layoutIfNeeded];

        Require(CGRectGetWidth(frame) > 0.0 && CGRectGetHeight(frame) > 0.0,
                [NSString stringWithFormat:@"%@: overlay frame is empty", context]);
        Require(CGRectGetMinX(frame) >= CGRectGetMinX(bounds) - 0.5 &&
                CGRectGetMaxX(frame) <= CGRectGetMaxX(bounds) + 0.5 &&
                CGRectGetMinY(frame) >= CGRectGetMinY(bounds) - 0.5 &&
                CGRectGetMaxY(frame) <= CGRectGetMaxY(bounds) + 0.5,
                [NSString stringWithFormat:@"%@: overlay frame %@ overflows bounds %@", context, NSStringFromCGRect(frame), NSStringFromCGRect(bounds)]);

        NSLayoutManager *layoutManager = overlayView.layoutManager;
        NSTextContainer *textContainer = overlayView.textContainer;
        [layoutManager ensureLayoutForTextContainer:textContainer];
        NSUInteger glyphCount = layoutManager.numberOfGlyphs;
        Require(glyphCount > 0, [NSString stringWithFormat:@"%@: overlay has no glyphs", context]);
        NSRange visibleGlyphs = [layoutManager glyphRangeForTextContainer:textContainer];
        Require(visibleGlyphs.length == glyphCount,
                [NSString stringWithFormat:@"%@: overlay truncated (%lu of %lu glyphs visible)", context,
                 (unsigned long)visibleGlyphs.length, (unsigned long)glyphCount]);

        CGRect usedRect = [layoutManager usedRectForTextContainer:textContainer];
        Require(usedRect.size.width <= textContainer.size.width + 0.5 &&
                usedRect.size.height <= textContainer.size.height + 0.5,
                [NSString stringWithFormat:@"%@: text layout %@ exceeds text container %@", context,
                 NSStringFromCGRect(usedRect), NSStringFromCGSize(textContainer.size)]);
        CGFloat renderedHeight = usedRect.size.height + overlayView.textContainerInset.top + overlayView.textContainerInset.bottom;
        Require(renderedHeight <= CGRectGetHeight(frame) + 0.5,
                [NSString stringWithFormat:@"%@: rendered text height %.2f exceeds overlay frame height %.2f", context, renderedHeight, CGRectGetHeight(frame)]);

        NSUInteger lineCount = 0;
        NSUInteger glyphIndex = 0;
        while (glyphIndex < glyphCount) {
            NSRange lineGlyphRange = NSMakeRange(0, 0);
            [layoutManager lineFragmentRectForGlyphAtIndex:glyphIndex effectiveRange:&lineGlyphRange];
            Require(lineGlyphRange.length > 0, [NSString stringWithFormat:@"%@: zero-length line fragment", context]);
            lineCount++;
            glyphIndex = NSMaxRange(lineGlyphRange);
        }
        Require(lineCount == 9, [NSString stringWithFormat:@"%@: expected 9 lines, got %lu", context, (unsigned long)lineCount]);
    });
}

static void CheckOverlayFormattingAndLayout(Class<HudCheckStreamManagerClass> streamManagerClass,
                                            Class<HudCheckStreamFrameClass> frameClass) {
    Class<HudCheckLanguageManager> langManagerClass = NSClassFromString(@"SLLanguageManager");
    id<HudCheckLanguageManager> langManager = langManagerClass != Nil ? [langManagerClass sharedManager] : nil;
    NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
    id savedAppLanguage = [defaults objectForKey:@"SideLanternAppLanguage"];
    id savedAppleLanguages = [defaults objectForKey:@"AppleLanguages"];

    @try {
        if (langManager != nil) {
            [langManager installBundleOverride];
            [langManager setSelectedLanguageCode:@"en"];
        }

        HudCheckVideoStats active = {0};
        active.startTime = 10.0;
        active.endTime = 12.0;
        active.totalFrames = 120;
        active.receivedFrames = 100;
        active.renderedFrames = 80;
        active.networkDroppedFrames = 20;
        active.minHostProcessingLatency = 30;
        active.maxHostProcessingLatency = 50;
        active.totalHostProcessingLatency = 120;
        active.framesWithHostProcessingLatency = 3;
        active.receivedBytes = 8100000ULL;
        active.decoderTimeMs = 245.0;

        NSString *overlay = [streamManagerClass formatStatsOverlayTextWithStats:&active
                                                                          width:1920
                                                                         height:1080
                                                                      codecName:@"HEVC"
                                                                         hasRtt:YES
                                                                          rttMs:12
                                                                     varianceMs:2];
        NSArray<NSString *> *expectedEnLines = @[
            @"Video stream: 1920x1080 60.00 FPS",
            @"Decoder: HEVC",
            @"Incoming frame rate from network: 50.00 FPS",
            @"Rendering frame rate: 40.00 FPS",
            @"Incoming bitrate: 32.4 Mbps",
            @"Frames dropped by your network connection: 16.67%",
            @"Average network latency: 12 ms (variance: 2 ms)",
            @"Host processing latency min/max/average: 3.0/5.0/4.0 ms",
            @"Average decoding time: 2.45 ms",
        ];
        RequireOverlayLines(overlay, expectedEnLines, @"active en overlay");
        Require(![overlay containsString:@"10.00%"],
                @"Dropped frame rate must be a percentage of totalFrames, not dropped/interval");
        Require(![overlay containsString:@"(Codec:"] && ![overlay containsString:@"Codec:"],
                @"Codec must be on its own Decoder line");

        // Unknown / empty / nil codec fallback in English
        for (id codecInput in @[NSNull.null, @"", @"   ", @"UNKNOWN", @"unknown"]) {
            NSString *codec = (codecInput == NSNull.null) ? nil : codecInput;
            NSString *unknownOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&active
                                                                                     width:1920
                                                                                    height:1080
                                                                                 codecName:codec
                                                                                    hasRtt:YES
                                                                                     rttMs:12
                                                                                varianceMs:2];
            NSArray<NSString *> *lines = OverlayLines(unknownOverlay);
            Require(lines.count == 9, @"Unknown codec overlay must keep 9 lines");
            Require([lines[0] isEqualToString:@"Video stream: 1920x1080 60.00 FPS"], @"Video stream line changed for unknown codec");
            Require([lines[1] isEqualToString:@"Decoder: Unknown"],
                    [NSString stringWithFormat:@"Expected Unknown codec fallback for input %@", codecInput]);
        }
        NSString *trimmedCodecOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&active
                                                                                      width:1920
                                                                                     height:1080
                                                                                  codecName:@"  HEVC  "
                                                                                     hasRtt:YES
                                                                                      rttMs:12
                                                                                 varianceMs:2];
        Require([OverlayLines(trimmedCodecOverlay)[1] isEqualToString:@"Decoder: HEVC"], @"Codec name must be trimmed");

        // Conditional host processing latency row
        HudCheckVideoStats noHost = active;
        noHost.framesWithHostProcessingLatency = 0;
        noHost.minHostProcessingLatency = 0;
        noHost.maxHostProcessingLatency = 0;
        noHost.totalHostProcessingLatency = 0;
        NSString *noHostOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&noHost
                                                                                width:1920
                                                                               height:1080
                                                                            codecName:@"HEVC"
                                                                               hasRtt:YES
                                                                                rttMs:12
                                                                           varianceMs:2];
        NSArray<NSString *> *expectedNoHostLines = @[
            @"Video stream: 1920x1080 60.00 FPS",
            @"Decoder: HEVC",
            @"Incoming frame rate from network: 50.00 FPS",
            @"Rendering frame rate: 40.00 FPS",
            @"Incoming bitrate: 32.4 Mbps",
            @"Frames dropped by your network connection: 16.67%",
            @"Average network latency: 12 ms (variance: 2 ms)",
            @"Average decoding time: 2.45 ms",
        ];
        RequireOverlayLines(noHostOverlay, expectedNoHostLines, @"no-host en overlay");

        // Missing RTT fallback must not fake 0 ms
        NSString *idleOverlay = nil;
        HudCheckVideoStats idle = {0};
        idle.startTime = 13.0;
        idle.endTime = 14.0;
        idleOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&idle
                                                                     width:1920
                                                                    height:1080
                                                                 codecName:@"HEVC"
                                                                    hasRtt:NO
                                                                     rttMs:0
                                                                varianceMs:0];
        NSArray<NSString *> *expectedIdleLines = @[
            @"Video stream: 1920x1080 0.00 FPS",
            @"Decoder: HEVC",
            @"Incoming frame rate from network: 0.00 FPS",
            @"Rendering frame rate: 0.00 FPS",
            @"Incoming bitrate: 0.0 Mbps",
            @"Frames dropped by your network connection: 0.00%",
            @"Average network latency: N/A",
            @"Average decoding time: 0.00 ms",
        ];
        RequireOverlayLines(idleOverlay, expectedIdleLines, @"idle en overlay");
        Require(![idleOverlay containsString:@"Average network latency: 0 ms"],
                @"Missing RTT must not display a fake 0 ms latency");
        Require(![idleOverlay.lowercaseString containsString:@"nan"] && ![idleOverlay.lowercaseString containsString:@"inf"],
                @"Idle overlay must never contain NaN or Inf");

        // Zero-duration guard
        HudCheckVideoStats zeroDur = {0};
        zeroDur.startTime = 5.0;
        zeroDur.endTime = 5.0;
        zeroDur.totalFrames = 60;
        zeroDur.receivedFrames = 60;
        zeroDur.renderedFrames = 60;
        zeroDur.receivedBytes = 4050000ULL;
        NSString *zeroDurOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&zeroDur
                                                                                 width:1920
                                                                                height:1080
                                                                             codecName:@"H.264"
                                                                                hasRtt:NO
                                                                                 rttMs:0
                                                                            varianceMs:0];
        NSArray<NSString *> *zeroDurLines = OverlayLines(zeroDurOverlay);
        Require(zeroDurLines.count == 8, @"Zero-duration overlay must omit conditional host row");
        Require([zeroDurLines[0] isEqualToString:@"Video stream: 1920x1080 0.00 FPS"], @"Zero-duration total FPS mismatch");
        Require([zeroDurLines[2] isEqualToString:@"Incoming frame rate from network: 0.00 FPS"], @"Zero-duration received FPS mismatch");
        Require([zeroDurLines[3] isEqualToString:@"Rendering frame rate: 0.00 FPS"], @"Zero-duration rendered FPS mismatch");
        Require([zeroDurLines[4] isEqualToString:@"Incoming bitrate: 0.0 Mbps"], @"Zero-duration bitrate mismatch");
        Require([zeroDurLines[7] isEqualToString:@"Average decoding time: 0.00 ms"], @"Zero-duration decode time mismatch");
        Require(![zeroDurOverlay.lowercaseString containsString:@"nan"] && ![zeroDurOverlay.lowercaseString containsString:@"inf"],
                @"Zero-duration overlay must never contain NaN or Inf");

        // No frames but stray decode time must still display a safe 0.00 ms average
        HudCheckVideoStats noFrames = {0};
        noFrames.startTime = 1.0;
        noFrames.endTime = 2.0;
        noFrames.decoderTimeMs = 50.0;
        NSString *noFramesOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&noFrames
                                                                                  width:1920
                                                                                 height:1080
                                                                              codecName:nil
                                                                                 hasRtt:NO
                                                                                  rttMs:0
                                                                             varianceMs:0];
        NSArray<NSString *> *noFramesLines = OverlayLines(noFramesOverlay);
        Require(noFramesLines.count == 8, @"No-frame overlay must omit conditional host row");
        Require([noFramesLines[1] isEqualToString:@"Decoder: Unknown"], @"No-frame overlay unknown codec mismatch");
        Require([noFramesLines[7] isEqualToString:@"Average decoding time: 0.00 ms"], @"No-frame average decode time must be 0.00 ms");

        // Non-finite decode accumulator must sanitize to 0.00 ms
        HudCheckVideoStats nanDecode = active;
        nanDecode.decoderTimeMs = NAN;
        NSString *nanDecodeOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&nanDecode
                                                                                   width:1920
                                                                                  height:1080
                                                                               codecName:@"HEVC"
                                                                                  hasRtt:YES
                                                                                   rttMs:12
                                                                              varianceMs:2];
        Require([OverlayLines(nanDecodeOverlay)[8] isEqualToString:@"Average decoding time: 0.00 ms"], @"NaN decode time must display 0.00 ms");
        Require(![nanDecodeOverlay.lowercaseString containsString:@"nan"], @"NaN must not leak into overlay text");

        // Decode average divides by receivedFrames rather than totalFrames
        HudCheckVideoStats decodeDenominator = active;
        decodeDenominator.totalFrames = 200;
        decodeDenominator.receivedFrames = 50;
        decodeDenominator.renderedFrames = 25;
        decodeDenominator.decoderTimeMs = 100.0;
        NSString *decodeDenomOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&decodeDenominator
                                                                                     width:1920
                                                                                    height:1080
                                                                                 codecName:@"HEVC"
                                                                                    hasRtt:YES
                                                                                     rttMs:12
                                                                                varianceMs:2];
        Require([OverlayLines(decodeDenomOverlay)[8] isEqualToString:@"Average decoding time: 2.00 ms"], @"Decode average must divide by receivedFrames");

        // Generate worst-case width strings for layout verification
        HudCheckVideoStats worst = {0};
        worst.startTime = 0.0;
        worst.endTime = 1.0;
        worst.totalFrames = 240;
        worst.receivedFrames = 240;
        worst.renderedFrames = 240;
        worst.minHostProcessingLatency = 9999;
        worst.maxHostProcessingLatency = 9999;
        worst.totalHostProcessingLatency = 29997;
        worst.framesWithHostProcessingLatency = 3;
        worst.receivedBytes = 124987500ULL;
        worst.decoderTimeMs = 240.0 * 999.99;
        NSString *worstEnOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&worst
                                                                                 width:3840
                                                                                height:2160
                                                                             codecName:@"HEVC Main 10 HDR (4:4:4)"
                                                                                hasRtt:YES
                                                                                 rttMs:999
                                                                            varianceMs:999];
        Require(OverlayLines(worstEnOverlay).count == 9, @"Worst-case en overlay must have 9 lines");

        // Chinese overlay copy and punctuation
        NSString *zhOverlay = nil;
        NSString *zhIdleOverlay = nil;
        NSString *worstZhOverlay = nil;
        if (langManager != nil) {
            [langManager setSelectedLanguageCode:@"zh-Hans"];
            zhOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&active
                                                                      width:1920
                                                                     height:1080
                                                                  codecName:@"HEVC"
                                                                     hasRtt:YES
                                                                      rttMs:12
                                                                 varianceMs:2];
            NSArray<NSString *> *expectedZhLines = @[
                @"视频流：1920x1080 60.00 FPS",
                @"解码器：HEVC",
                @"网络接收帧率：50.00 FPS",
                @"渲染帧率：40.00 FPS",
                @"实时码率：32.4 Mbps",
                @"网络丢帧率：16.67%",
                @"平均网络延迟：12 ms（抖动：2 ms）",
                @"主机处理延迟（最小/最大/平均）：3.0/5.0/4.0 ms",
                @"平均解码耗时：2.45 ms",
            ];
            RequireOverlayLines(zhOverlay, expectedZhLines, @"active zh-Hans overlay");

            zhIdleOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&idle
                                                                          width:1920
                                                                         height:1080
                                                                      codecName:@"UNKNOWN"
                                                                         hasRtt:NO
                                                                          rttMs:0
                                                                     varianceMs:0];
            NSArray<NSString *> *expectedZhIdleLines = @[
                @"视频流：1920x1080 0.00 FPS",
                @"解码器：未知",
                @"网络接收帧率：0.00 FPS",
                @"渲染帧率：0.00 FPS",
                @"实时码率：0.0 Mbps",
                @"网络丢帧率：0.00%",
                @"平均网络延迟：暂无",
                @"平均解码耗时：0.00 ms",
            ];
            RequireOverlayLines(zhIdleOverlay, expectedZhIdleLines, @"idle zh-Hans overlay");

            worstZhOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&worst
                                                                           width:3840
                                                                          height:2160
                                                                       codecName:@"HEVC Main 10 HDR (4:4:4)"
                                                                          hasRtt:YES
                                                                           rttMs:999
                                                                      varianceMs:999];
            Require(OverlayLines(worstZhOverlay).count == 9, @"Worst-case zh-Hans overlay must have 9 lines");
        }

        // Layout must fit 9 rows without truncation on iPhone portrait, iPad, and tvOS sizes
        UIFont *iosFont = [frameClass hudOverlayFont];
        Require(iosFont != nil && fabs(iosFont.pointSize - 11.0) < 0.01, @"iOS HUD font must remain 11pt");
        UIFont *tvFont = [UIFont systemFontOfSize:24.0];

        CGRect iPhonePortrait = CGRectMake(0.0, 0.0, 375.0, 667.0);
        VerifyHudOverlayLayout(frameClass, overlay, iPhonePortrait, iosFont, @"en iPhone 375pt");
        VerifyHudOverlayLayout(frameClass, worstEnOverlay, iPhonePortrait, iosFont, @"worst-en iPhone 375pt");
        if (zhOverlay != nil) {
            VerifyHudOverlayLayout(frameClass, zhOverlay, iPhonePortrait, iosFont, @"zh-Hans iPhone 375pt");
            VerifyHudOverlayLayout(frameClass, worstZhOverlay, iPhonePortrait, iosFont, @"worst-zh-Hans iPhone 375pt");
        }

        CGRect iPadPortrait = CGRectMake(0.0, 0.0, 768.0, 1024.0);
        CGRect iPadLandscape = CGRectMake(0.0, 0.0, 1024.0, 768.0);
        VerifyHudOverlayLayout(frameClass, worstEnOverlay, iPadPortrait, iosFont, @"en iPad portrait");
        VerifyHudOverlayLayout(frameClass, worstEnOverlay, iPadLandscape, iosFont, @"en iPad landscape");
        if (worstZhOverlay != nil) {
            VerifyHudOverlayLayout(frameClass, worstZhOverlay, iPadPortrait, iosFont, @"zh-Hans iPad portrait");
            VerifyHudOverlayLayout(frameClass, worstZhOverlay, iPadLandscape, iosFont, @"zh-Hans iPad landscape");
        }

        CGRect tvBounds = CGRectMake(0.0, 0.0, 1920.0, 1080.0);
        VerifyHudOverlayLayout(frameClass, worstEnOverlay, tvBounds, tvFont, @"en tvOS 1080p");
        if (worstZhOverlay != nil) {
            VerifyHudOverlayLayout(frameClass, worstZhOverlay, tvBounds, tvFont, @"zh-Hans tvOS 1080p");
        }

        puts("HudBitrateRuntimeCheck: overlay formatting and 9-row layout passed");
    } @finally {
        if (savedAppLanguage != nil) {
            [defaults setObject:savedAppLanguage forKey:@"SideLanternAppLanguage"];
        } else {
            [defaults removeObjectForKey:@"SideLanternAppLanguage"];
        }
        if (savedAppleLanguages != nil) {
            [defaults setObject:savedAppleLanguages forKey:@"AppleLanguages"];
        } else {
            [defaults removeObjectForKey:@"AppleLanguages"];
        }
        if (langManager != nil) {
            [langManager setSelectedLanguageCode:[savedAppLanguage isKindOfClass:[NSString class]] ? savedAppLanguage : @"system"];
            if (savedAppLanguage == nil) {
                [defaults removeObjectForKey:@"SideLanternAppLanguage"];
            }
            if (savedAppleLanguages == nil) {
                [defaults removeObjectForKey:@"AppleLanguages"];
            }
        }
        [defaults synchronize];
    }
}

static void CheckConcurrentThreadSafety(Class<HudCheckConnectionClass> connClass) {
    [connClass resetVideoStats];

    dispatch_group_t group = dispatch_group_create();
    dispatch_queue_t writer = dispatch_queue_create("com.sidelantern.hudcheck.writer", DISPATCH_QUEUE_SERIAL);
    dispatch_queue_t reader = dispatch_queue_create("com.sidelantern.hudcheck.reader", DISPATCH_QUEUE_SERIAL);

    dispatch_group_async(group, writer, ^{
        for (int i = 1; i <= 300; i++) {
            double timestamp = 100.0 + (double)i * 0.016;
            [connClass recordVideoDecodeUnitWithFrameNumber:i
                                                 fullLength:40000
                                      hostProcessingLatency:25
                                                     atTime:timestamp];
            [connClass recordVideoFrameRenderedWithEnqueueTimeUs:EnqueueTimeForDelta(timestamp, 5.0)
                                                     renderTimeUs:RenderTimeForTime(timestamp)];
        }
    });

    __block BOOL sawValidSnapshot = NO;
    dispatch_group_async(group, reader, ^{
        HudCheckVideoStats snapshot = {0};
        for (int i = 0; i < 120; i++) {
            if ([connClass getVideoStats:&snapshot atTime:100.0 + (double)i * 0.05]) {
                double mbps = [connClass bitrateMbpsForVideoStats:&snapshot];
                Require(isfinite(mbps) && mbps >= 0.0, @"Concurrent bitrate snapshot was invalid");
                Require(snapshot.renderedFrames >= 0 && snapshot.renderedFrames <= snapshot.totalFrames,
                        @"Concurrent rendered frame count was invalid");
                Require(isfinite(snapshot.decoderTimeMs) && snapshot.decoderTimeMs >= 0.0,
                        @"Concurrent decode time was invalid");
                sawValidSnapshot = YES;
            }
        }
    });

    dispatch_group_wait(group, DISPATCH_TIME_FOREVER);

    HudCheckVideoStats finalSnapshot = {0};
    Require([connClass getVideoStats:&finalSnapshot atTime:106.0], @"Final post-stress snapshot must succeed");
    Require(isfinite([connClass bitrateMbpsForVideoStats:&finalSnapshot]), @"Final bitrate must be finite");
    Require(finalSnapshot.renderedFrames >= 0 && isfinite(finalSnapshot.decoderTimeMs), @"Final rendered/decode stats must be finite");
    (void)sawValidSnapshot;

    [connClass resetVideoStats];
    puts("HudBitrateRuntimeCheck: concurrent accumulation and snapshot thread-safety passed");
}

static void RunChecks(void) {
    Class<HudCheckConnectionClass> connClass = NSClassFromString(@"Connection");
    Class<HudCheckStreamManagerClass> streamManagerClass = NSClassFromString(@"StreamManager");
    Class<HudCheckStreamFrameClass> frameClass = NSClassFromString(@"StreamFrameViewController");
    Require(connClass != Nil, @"Connection class not found in Moonlight binary");
    Require(streamManagerClass != Nil, @"StreamManager class not found in Moonlight binary");
    Require(frameClass != Nil, @"StreamFrameViewController class not found in Moonlight binary");

    CheckBitrateMath(connClass);
    CheckRenderedFrameAndDecodeTimeGuards(connClass);
    CheckAccumulationRolloverIdleAndReset(connClass);
    CheckHudLocalizationStrings();
    CheckOverlayFormattingAndLayout(streamManagerClass, frameClass);
    CheckConcurrentThreadSafety(connClass);
    puts("All HudBitrateRuntimeCheck assertions passed");
}

__attribute__((constructor)) static void StartHudBitrateRuntimeCheck(void) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        @try {
            RunChecks();
            fflush(stdout);
            _exit(0);
        } @catch (NSException *exception) {
            fprintf(stderr, "HudBitrateRuntimeCheck failed: %s\n", exception.description.UTF8String);
            fflush(stderr);
            _exit(1);
        }
    });
}
