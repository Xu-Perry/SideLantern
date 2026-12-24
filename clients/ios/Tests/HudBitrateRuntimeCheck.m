#import <UIKit/UIKit.h>
#import <math.h>
#import <stdint.h>
#import <unistd.h>

// Loaded into the simulator's Debug app to verify live incoming video bitrate
// accumulation, idle/stall rollover to 0.0 Mbps, zero-duration guards, reset
// semantics, thread-safety, and HUD overlay formatting.

typedef struct {
    CFTimeInterval startTime;
    CFTimeInterval endTime;
    int totalFrames;
    int receivedFrames;
    int networkDroppedFrames;
    int totalHostProcessingLatency;
    int framesWithHostProcessingLatency;
    int maxHostProcessingLatency;
    int minHostProcessingLatency;
    uint64_t receivedBytes;
} HudCheckVideoStats;

@protocol HudCheckConnectionClass <NSObject>
+ (void)resetVideoStats;
+ (void)recordVideoDecodeUnitWithFrameNumber:(int)frameNumber
                                  fullLength:(int)fullLength
                       hostProcessingLatency:(uint16_t)hostProcessingLatency
                                      atTime:(CFTimeInterval)timestamp;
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

static void CheckAccumulationRolloverIdleAndReset(Class<HudCheckConnectionClass> connClass) {
    HudCheckVideoStats snapshot = {0};

    [connClass resetVideoStats];
    Require(![connClass getVideoStats:&snapshot atTime:10.0], @"Fresh reset must not report stats before frames arrive");

    // Accumulate multiple decode units across a 1.0s interval
    [connClass recordVideoDecodeUnitWithFrameNumber:1 fullLength:1000000 hostProcessingLatency:30 atTime:10.00];
    [connClass recordVideoDecodeUnitWithFrameNumber:2 fullLength:1500000 hostProcessingLatency:50 atTime:10.25];
    [connClass recordVideoDecodeUnitWithFrameNumber:3 fullLength:1550000 hostProcessingLatency:40 atTime:10.50];
    // Negative fullLength must not underflow receivedBytes
    [connClass recordVideoDecodeUnitWithFrameNumber:4 fullLength:-100 hostProcessingLatency:0 atTime:10.75];

    Require(![connClass getVideoStats:&snapshot atTime:10.80], @"Incomplete first interval must not report stats yet");

    // Frame 5 at t=11.00 triggers rollover of [10.00, 11.00]
    [connClass recordVideoDecodeUnitWithFrameNumber:5 fullLength:500000 hostProcessingLatency:0 atTime:11.00];
    Require([connClass getVideoStats:&snapshot atTime:11.20], @"Completed interval must be available after rollover");
    Require(snapshot.receivedBytes == 4050000ULL, @"Multi-unit receivedBytes accumulation mismatch");
    Require(snapshot.receivedFrames == 4 && snapshot.totalFrames == 4, @"Multi-unit frame count mismatch");
    Require(snapshot.minHostProcessingLatency == 30 && snapshot.maxHostProcessingLatency == 50, @"Host latency min/max mismatch");
    RequireApprox([connClass bitrateMbpsForVideoStats:&snapshot], 32.4, 1e-6, @"Rolled interval bitrate mismatch");

    // Next interval must start fresh with only Frame 5 + Frame 6 (1,000,000 bytes = 8.0 Mbps)
    [connClass recordVideoDecodeUnitWithFrameNumber:6 fullLength:500000 hostProcessingLatency:0 atTime:11.50];
    [connClass recordVideoDecodeUnitWithFrameNumber:7 fullLength:250000 hostProcessingLatency:0 atTime:12.00];
    Require([connClass getVideoStats:&snapshot atTime:12.10], @"Second interval must be available after rollover");
    Require(snapshot.receivedBytes == 1000000ULL, @"Second interval must reset accumulated bytes cleanly");
    RequireApprox([connClass bitrateMbpsForVideoStats:&snapshot], 8.0, 1e-6, @"Second interval bitrate mismatch");

    // Stream stalls after Frame 7 (250,000 bytes at t=12.00):
    // t=13.00 rolls [12.00, 13.00] with Frame 7 (2.0 Mbps)
    Require([connClass getVideoStats:&snapshot atTime:13.00], @"First stall poll should roll pending window");
    Require(snapshot.receivedBytes == 250000ULL, @"Pending window byte count mismatch");
    RequireApprox([connClass bitrateMbpsForVideoStats:&snapshot], 2.0, 1e-6, @"Pending window bitrate mismatch");

    // t=14.00 has zero received bytes during [13.00, 14.00] -> must drop to 0.0 Mbps (not hold stale value!)
    Require([connClass getVideoStats:&snapshot atTime:14.00], @"Idle interval should report completed zero-byte window");
    Require(snapshot.receivedBytes == 0ULL && snapshot.totalFrames == 0, @"Idle interval must report zero bytes and frames");
    RequireApprox([connClass bitrateMbpsForVideoStats:&snapshot], 0.0, 1e-9, @"Idle interval must drop to 0.0 Mbps");

    // Continued stall at t=15.00 stays at 0.0 Mbps
    Require([connClass getVideoStats:&snapshot atTime:15.00], @"Continued stall should stay valid at 0.0 Mbps");
    RequireApprox([connClass bitrateMbpsForVideoStats:&snapshot], 0.0, 1e-9, @"Continued stall must stay at 0.0 Mbps");

    // Immediate stall after timer-driven rollover
    [connClass resetVideoStats];
    Require(![connClass getVideoStats:&snapshot atTime:19.0], @"resetVideoStats must clear previous session stats");

    [connClass recordVideoDecodeUnitWithFrameNumber:1 fullLength:2500000 hostProcessingLatency:0 atTime:20.0];
    Require([connClass getVideoStats:&snapshot atTime:21.0], @"Timer rollover after 1.0s should complete first window");
    RequireApprox([connClass bitrateMbpsForVideoStats:&snapshot], 20.0, 1e-6, @"Timer-rolled window bitrate mismatch");

    Require([connClass getVideoStats:&snapshot atTime:22.0], @"Subsequent idle tick must roll zero-byte window");
    RequireApprox([connClass bitrateMbpsForVideoStats:&snapshot], 0.0, 1e-9, @"Zero-byte idle tick must report 0.0 Mbps");

    // Final reset clears all state
    [connClass resetVideoStats];
    Require(![connClass getVideoStats:&snapshot atTime:23.0], @"Post-cleanup poll must return NO");

    puts("HudBitrateRuntimeCheck: accumulation, rollover, idle 0.0 Mbps drop, and reset passed");
}

static NSArray<NSString *> *ExtractFormatSpecifiers(NSString *format) {
    NSError *error = nil;
    NSRegularExpression *regex = [NSRegularExpression regularExpressionWithPattern:@"%%|%[-+ #0]*[0-9]*(?:\\.[0-9]+)?(?:hh|h|ll|l|q|L|z|t|j)?[@dDuUxXoOfeEgGcCsSpaA]"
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

    NSArray<NSString *> *requiredKeys = @[
        @"stream.hud.video_stream",
        @"stream.hud.codec_unknown",
        @"stream.hud.bitrate",
        @"stream.hud.network_drops",
        @"stream.hud.network_latency",
        @"stream.hud.network_latency_value",
        @"stream.hud.network_latency_na",
        @"stream.hud.host_latency",
    ];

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

    for (NSString *key in requiredKeys) {
        Require([enHudKeys containsObject:key],
                [NSString stringWithFormat:@"Missing required stream.hud.* key: %@", key]);
    }

    for (NSString *key in enHudKeys) {
        NSString *enVal = enStrings[key];
        NSString *zhVal = zhStrings[key];
        Require([enVal isKindOfClass:[NSString class]] && enVal.length > 0,
                [NSString stringWithFormat:@"Missing or empty en key: %@", key]);
        Require([zhVal isKindOfClass:[NSString class]] && zhVal.length > 0,
                [NSString stringWithFormat:@"Missing or empty zh-Hans key: %@", key]);

        NSArray<NSString *> *enSpecifiers = ExtractFormatSpecifiers(enVal);
        NSArray<NSString *> *zhSpecifiers = ExtractFormatSpecifiers(zhVal);
        Require([enSpecifiers isEqualToArray:zhSpecifiers],
                [NSString stringWithFormat:@"Format specifier mismatch for %@: en=%@ zh-Hans=%@", key, enSpecifiers, zhSpecifiers]);
        Require(![zhVal containsString:@"： "],
                [NSString stringWithFormat:@"Unexpected ASCII space after fullwidth colon in zh-Hans key %@", key]);
    }

    puts("HudBitrateRuntimeCheck: en/zh-Hans stream.hud.* completeness and format specifiers passed");
}

static void CheckOverlayFormattingAndPortraitFit(Class<HudCheckStreamManagerClass> streamManagerClass) {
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
        active.endTime = 11.0;
        active.totalFrames = 60;
        active.receivedFrames = 60;
        active.networkDroppedFrames = 0;
        active.minHostProcessingLatency = 30;
        active.maxHostProcessingLatency = 50;
        active.totalHostProcessingLatency = 120;
        active.framesWithHostProcessingLatency = 3;
        active.receivedBytes = 4050000ULL;

        NSString *overlay = [streamManagerClass formatStatsOverlayTextWithStats:&active
                                                                          width:1920
                                                                         height:1080
                                                                      codecName:@"HEVC"
                                                                         hasRtt:YES
                                                                          rttMs:12
                                                                     varianceMs:2];
        Require(overlay != nil, @"Active overlay text must not be nil");
        Require([overlay containsString:@"Video stream: 1920x1080 60.00 FPS (Codec: HEVC)"], @"Missing video stream line");
        Require([overlay containsString:@"Bitrate: 32.4 Mbps"], @"Missing formatted live bitrate line");
        Require([overlay containsString:@"Frames dropped by your network connection: 0.00%"], @"Missing dropped frames line");
        Require([overlay containsString:@"Average network latency: 12 ms (variance: 2 ms)"], @"Missing RTT line");
        Require([overlay containsString:@"Host processing latency min/max/avg: 3.0/5.0/4.0 ms"], @"Missing host latency line");

        // Verify unknown / empty / nil codec fallback in English
        for (id codecInput in @[NSNull.null, @"", @"   ", @"UNKNOWN"]) {
            NSString *codec = (codecInput == NSNull.null) ? nil : codecInput;
            NSString *unknownOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&active
                                                                                     width:1920
                                                                                    height:1080
                                                                                 codecName:codec
                                                                                    hasRtt:YES
                                                                                     rttMs:12
                                                                                varianceMs:2];
            Require([unknownOverlay containsString:@"(Codec: Unknown)"],
                    [NSString stringWithFormat:@"Expected Unknown codec fallback for input %@", codecInput]);
        }

        // Verify zero-byte idle overlay text
        HudCheckVideoStats idle = {0};
        idle.startTime = 13.0;
        idle.endTime = 14.0;
        idle.receivedBytes = 0;
        NSString *idleOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&idle
                                                                              width:1920
                                                                             height:1080
                                                                          codecName:@"HEVC"
                                                                             hasRtt:NO
                                                                              rttMs:0
                                                                         varianceMs:0];
        Require([idleOverlay containsString:@"Bitrate: 0.0 Mbps"], @"Idle overlay must show 0.0 Mbps");
        Require([idleOverlay containsString:@"0.00 FPS"], @"Idle overlay must show 0.00 FPS");
        Require([idleOverlay containsString:@"Average network latency: N/A"], @"Missing N/A RTT fallback");
        Require(![idleOverlay.lowercaseString containsString:@"nan"] && ![idleOverlay.lowercaseString containsString:@"inf"],
                @"Idle overlay must never contain NaN or Inf");

        // Verify zero-duration guard in overlay formatting
        HudCheckVideoStats zeroDur = {0};
        zeroDur.startTime = 5.0;
        zeroDur.endTime = 5.0;
        zeroDur.totalFrames = 60;
        zeroDur.receivedBytes = 4050000ULL;
        NSString *zeroDurOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&zeroDur
                                                                                 width:1920
                                                                                height:1080
                                                                             codecName:@"H.264"
                                                                                hasRtt:NO
                                                                                 rttMs:0
                                                                            varianceMs:0];
        Require([zeroDurOverlay containsString:@"Bitrate: 0.0 Mbps"], @"Zero-duration overlay must show 0.0 Mbps");
        Require([zeroDurOverlay containsString:@"0.00 FPS"], @"Zero-duration overlay must show 0.00 FPS");
        Require(![zeroDurOverlay.lowercaseString containsString:@"nan"] && ![zeroDurOverlay.lowercaseString containsString:@"inf"],
                @"Zero-duration overlay must never contain NaN or Inf");

        NSString *zhOverlay = nil;
        if (langManager != nil) {
            [langManager setSelectedLanguageCode:@"zh-Hans"];
            zhOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&active
                                                                      width:1920
                                                                     height:1080
                                                                  codecName:@"HEVC"
                                                                     hasRtt:YES
                                                                      rttMs:12
                                                                 varianceMs:2];
            Require([zhOverlay containsString:@"视频流：1920x1080 60.00 FPS（编码：HEVC）"], @"Missing zh-Hans video stream line");
            Require([zhOverlay containsString:@"实时码率：32.4 Mbps"], @"Missing zh-Hans bitrate line");
            Require([zhOverlay containsString:@"网络丢帧率：0.00%"], @"Missing zh-Hans dropped frames line");
            Require([zhOverlay containsString:@"平均网络延迟：12 ms（抖动：2 ms）"], @"Missing zh-Hans RTT line");
            Require([zhOverlay containsString:@"主机处理延迟（最小/最大/平均）：3.0/5.0/4.0 ms"], @"Missing zh-Hans host latency line");

            NSString *zhIdleOverlay = [streamManagerClass formatStatsOverlayTextWithStats:&idle
                                                                                  width:1920
                                                                                 height:1080
                                                                              codecName:@"UNKNOWN"
                                                                                 hasRtt:NO
                                                                                  rttMs:0
                                                                             varianceMs:0];
            Require([zhIdleOverlay containsString:@"（编码：未知）"], @"Missing zh-Hans unknown codec fallback");
            Require([zhIdleOverlay containsString:@"平均网络延迟：暂无"], @"Missing zh-Hans N/A RTT fallback");
        }

        // Verify narrow portrait (375pt) UITextView layout does not overflow
        dispatch_sync(dispatch_get_main_queue(), ^{
            UITextView *overlayView = [[UITextView alloc] initWithFrame:CGRectMake(0, 0, 375.0, 200.0)];
            overlayView.font = [UIFont systemFontOfSize:12.0];
            overlayView.scrollEnabled = NO;
            overlayView.text = overlay;
            [overlayView sizeToFit];
            Require(overlayView.frame.size.width <= 375.0, @"Stats overlay overflowed 375pt portrait width");

            if (zhOverlay != nil) {
                overlayView.frame = CGRectMake(0, 0, 375.0, 200.0);
                overlayView.text = zhOverlay;
                [overlayView sizeToFit];
                Require(overlayView.frame.size.width <= 375.0, @"zh-Hans stats overlay overflowed 375pt portrait width");
            }

            CGSize bitrateLineSize = [@"Bitrate: 150.0 Mbps" sizeWithAttributes:@{NSFontAttributeName: overlayView.font}];
            Require(bitrateLineSize.width < 200.0, @"Bitrate HUD line unexpectedly wide for narrow portrait screen");
        });

        puts("HudBitrateRuntimeCheck: overlay formatting and narrow portrait layout passed");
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
            [connClass recordVideoDecodeUnitWithFrameNumber:i
                                                 fullLength:40000
                                      hostProcessingLatency:25
                                                     atTime:100.0 + (double)i * 0.016];
        }
    });

    __block BOOL sawValidSnapshot = NO;
    dispatch_group_async(group, reader, ^{
        HudCheckVideoStats snapshot = {0};
        for (int i = 0; i < 120; i++) {
            if ([connClass getVideoStats:&snapshot atTime:100.0 + (double)i * 0.05]) {
                double mbps = [connClass bitrateMbpsForVideoStats:&snapshot];
                Require(isfinite(mbps) && mbps >= 0.0, @"Concurrent bitrate snapshot was invalid");
                sawValidSnapshot = YES;
            }
        }
    });

    dispatch_group_wait(group, DISPATCH_TIME_FOREVER);

    HudCheckVideoStats finalSnapshot = {0};
    Require([connClass getVideoStats:&finalSnapshot atTime:106.0], @"Final post-stress snapshot must succeed");
    Require(isfinite([connClass bitrateMbpsForVideoStats:&finalSnapshot]), @"Final bitrate must be finite");
    (void)sawValidSnapshot;

    [connClass resetVideoStats];
    puts("HudBitrateRuntimeCheck: concurrent accumulation and snapshot thread-safety passed");
}

static void RunChecks(void) {
    Class<HudCheckConnectionClass> connClass = NSClassFromString(@"Connection");
    Class<HudCheckStreamManagerClass> streamManagerClass = NSClassFromString(@"StreamManager");
    Require(connClass != Nil, @"Connection class not found in Moonlight binary");
    Require(streamManagerClass != Nil, @"StreamManager class not found in Moonlight binary");

    CheckBitrateMath(connClass);
    CheckAccumulationRolloverIdleAndReset(connClass);
    CheckHudLocalizationStrings();
    CheckOverlayFormattingAndPortraitFit(streamManagerClass);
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
