#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <math.h>
#import <stdio.h>
#import "VirtualGamepadLayout.h"
#import "SLVirtualGamepadMacroEngine.h"
#import "SLVirtualGamepadArt.h"
#import "SLStreamRadialMenuView.h"
#import "SLGravityOrientationMonitor.h"

static void Require(BOOL condition, NSString *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message.UTF8String);
        exit(1);
    }
}

static BOOL NearEqual(CGFloat a, CGFloat b, CGFloat eps) {
    return fabs((double)a - (double)b) <= (double)eps;
}

#pragma mark - Deterministic Virtual-Clock Scheduler

@interface SLManualScheduledTimer : NSObject
@property (nonatomic) SLMacroTimerToken token;
@property (nonatomic) NSInteger fireTimeMs;
@property (nonatomic) NSUInteger order;
@property (nonatomic, copy) dispatch_block_t block;
@end

@implementation SLManualScheduledTimer
@end

@interface SLManualMacroTimerScheduler : NSObject <SLMacroTimerScheduler>
@property (nonatomic, readonly) NSInteger nowMs;
@property (nonatomic, readonly) NSUInteger pendingCount;
- (void)advanceByMilliseconds:(NSInteger)deltaMs;
@end

@implementation SLManualMacroTimerScheduler {
    NSInteger _nowMs;
    SLMacroTimerToken _nextToken;
    NSUInteger _nextOrder;
    NSMutableArray<SLManualScheduledTimer *> *_timers;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _nextToken = 1;
        _nextOrder = 1;
        _timers = [NSMutableArray array];
    }
    return self;
}

- (NSUInteger)pendingCount {
    return _timers.count;
}

- (int64_t)nowMilliseconds {
    return (int64_t)_nowMs;
}

- (SLMacroTimerToken)scheduleAfterMilliseconds:(NSInteger)delayMs block:(dispatch_block_t)block {
    SLManualScheduledTimer *entry = [[SLManualScheduledTimer alloc] init];
    entry.token = _nextToken++;
    entry.order = _nextOrder++;
    entry.fireTimeMs = _nowMs + MAX(0, delayMs);
    entry.block = block;
    [_timers addObject:entry];
    return entry.token;
}

- (void)cancelTimer:(SLMacroTimerToken)token {
    for (NSUInteger i = 0; i < _timers.count; i++) {
        if (_timers[i].token == token) {
            [_timers removeObjectAtIndex:i];
            return;
        }
    }
}

- (void)cancelAllTimers {
    [_timers removeAllObjects];
}

- (void)advanceByMilliseconds:(NSInteger)deltaMs {
    NSInteger targetTime = _nowMs + MAX(0, deltaMs);
    while (YES) {
        SLManualScheduledTimer *next = nil;
        NSUInteger nextIdx = NSNotFound;
        for (NSUInteger i = 0; i < _timers.count; i++) {
            SLManualScheduledTimer *cand = _timers[i];
            if (cand.fireTimeMs <= targetTime) {
                if (next == nil ||
                    cand.fireTimeMs < next.fireTimeMs ||
                    (cand.fireTimeMs == next.fireTimeMs && cand.order < next.order)) {
                    next = cand;
                    nextIdx = i;
                }
            }
        }
        if (next == nil) {
            break;
        }
        [_timers removeObjectAtIndex:nextIdx];
        _nowMs = next.fireTimeMs;
        if (next.block != nil) {
            next.block();
        }
    }
    _nowMs = targetTime;
}

@end

#pragma mark - Tests

static void TestJSONRoundTripAndBackwardCompat(void) {
    // 1) Legacy v1 JSON without "macros" key must load cleanly with empty macros array
    NSString *legacyJSON =
        @"{\"version\":1,\"profiles\":{\"landscape\":{\"globalOpacity\":0.75,\"preset\":\"custom\","
         "\"elements\":{\"a\":{\"cx\":0.85,\"cy\":0.65,\"scale\":1.1,\"opacity\":null,\"visible\":true}}}}}";
    VirtualGamepadLayout *legacy = [VirtualGamepadLayout layoutFromJSONString:legacyJSON];
    Require(legacy.landscapeProfile.macros != nil && legacy.landscapeProfile.macros.count == 0,
            @"Legacy v1 JSON without macros key must produce empty macros array");
    Require(legacy.portraitProfile.macros != nil && legacy.portraitProfile.macros.count == 0,
            @"Missing portrait profile must default to empty macros array");
    Require(NearEqual(legacy.landscapeProfile.globalOpacity, 0.75, 1e-3),
            @"Legacy globalOpacity must be preserved");

    // 2) Full round-trip of chord & sequence macros
    VirtualGamepadLayout *layout = [VirtualGamepadLayout defaultLayout];
    VirtualGamepadMacroButton *chord = [[VirtualGamepadMacroButton alloc] initWithId:@"macro-poe-1"
                                                                               label:@"副技能1"
                                                                                mode:VirtualGamepadMacroModeChord
                                                                         chordInputs:@[@"l2", @"x", @"l2", @"invalid_tok"]
                                                                      modifierLeadMs:20
                                                                               steps:nil
                                                                     repeatWhileHeld:NO
                                                                   hideSourceButtons:YES
                                                                                  cx:0.72
                                                                                  cy:0.42
                                                                               scale:1.25
                                                                             opacity:nil
                                                                             visible:YES];
    Require([chord.chordInputs isEqualToArray:@[@"l2", @"x"]], @"chordInputs must deduplicate and drop invalid tokens");

    VirtualGamepadMacroStep *step1 = [[VirtualGamepadMacroStep alloc] initWithInputs:@[@"l2", @"b"]
                                                                              holdMs:60
                                                                        delayAfterMs:100];
    VirtualGamepadMacroStep *step2 = [[VirtualGamepadMacroStep alloc] initWithInputs:@[@"x"]
                                                                              holdMs:80
                                                                        delayAfterMs:0];
    VirtualGamepadMacroButton *seq = [[VirtualGamepadMacroButton alloc] initWithId:@"macro-combo-1"
                                                                             label:@"连招"
                                                                              mode:VirtualGamepadMacroModeSequence
                                                                       chordInputs:nil
                                                                    modifierLeadMs:25
                                                                             steps:@[step1, step2]
                                                                   repeatWhileHeld:YES
                                                                 hideSourceButtons:NO
                                                                                cx:0.60
                                                                                cy:0.35
                                                                             scale:0.9
                                                                           opacity:@(0.88)
                                                                           visible:YES];

    Require([layout.landscapeProfile addOrUpdateMacro:chord], @"Should add chord macro");
    Require([layout.landscapeProfile addOrUpdateMacro:seq], @"Should add sequence macro");
    Require(layout.landscapeProfile.macros.count == 2, @"Expected 2 macros in landscape profile");
    Require(layout.portraitProfile.macros.count == 0, @"Portrait profile macros must stay isolated");

    NSString *json = [layout toJSONString];
    Require(json.length > 0, @"Serialized JSON must not be empty");
    VirtualGamepadLayout *decoded = [VirtualGamepadLayout layoutFromJSONString:json];
    Require([decoded isEqual:layout], @"Decoded layout with macros must equal original");
    Require(decoded.hash == layout.hash, @"Equal layouts must have equal hash");

    VirtualGamepadMacroButton *decodedChord = [decoded.landscapeProfile macroWithId:@"macro-poe-1"];
    Require(decodedChord != nil, @"Chord macro must survive JSON round-trip");
    Require([decodedChord.label isEqualToString:@"副技能1"], @"CJK label must survive JSON round-trip");
    Require(decodedChord.mode == VirtualGamepadMacroModeChord, @"Chord mode mismatch");
    Require([decodedChord.chordInputs isEqualToArray:@[@"l2", @"x"]], @"Chord inputs mismatch");
    Require(decodedChord.modifierLeadMs == 20, @"modifierLeadMs mismatch");
    Require(decodedChord.hideSourceButtons == YES, @"hideSourceButtons mismatch");
    Require(decodedChord.opacity == nil, @"nil opacity must survive round-trip");

    VirtualGamepadMacroButton *decodedSeq = [decoded.landscapeProfile macroWithId:@"macro-combo-1"];
    Require(decodedSeq != nil, @"Sequence macro must survive JSON round-trip");
    Require(decodedSeq.mode == VirtualGamepadMacroModeSequence, @"Sequence mode mismatch");
    Require(decodedSeq.steps.count == 2, @"Sequence steps count mismatch");
    Require([decodedSeq.steps[0].inputs isEqualToArray:@[@"l2", @"b"]], @"Step 0 inputs mismatch");
    Require(decodedSeq.steps[0].holdMs == 60 && decodedSeq.steps[0].delayAfterMs == 100, @"Step 0 timings mismatch");
    Require(decodedSeq.repeatWhileHeld == YES, @"repeatWhileHeld mismatch");
    Require(decodedSeq.opacity != nil && NearEqual(decodedSeq.opacity.doubleValue, 0.88, 1e-3), @"Macro opacity mismatch");

    // 3) Clamping & limits (max 12 macros, max 12 steps, label 1..8 chars, lead 0..100 default 40, hold 20..2000, delay 0..3000)
    Require(kVirtualGamepadDefaultModifierLeadMs == 40, @"kVirtualGamepadDefaultModifierLeadMs must be 40");
    Require(kVirtualGamepadMinModifierLeadMs == 0 && kVirtualGamepadMaxModifierLeadMs == 100,
            @"modifierLeadMs bounds must be [0, 100]");
    Require(kSLChordMinPrimaryHoldMs == 60, @"kSLChordMinPrimaryHoldMs must be 60");

    // Backward-compatible JSON round-trip: omitted defaults to 40, legacy 20, custom 60, and 0 are preserved exactly
    VirtualGamepadMacroButton *omittedLead = [VirtualGamepadMacroButton fromJSONDictionary:@{
        @"id": @"lead-omitted",
        @"label": @"Def",
        @"mode": @"chord",
        @"chordInputs": @[@"l2", @"x"],
    }];
    Require(omittedLead != nil && omittedLead.modifierLeadMs == 40, @"Omitted modifierLeadMs must default to 40");

    VirtualGamepadMacroButton *legacy20 = [VirtualGamepadMacroButton fromJSONDictionary:@{
        @"id": @"lead-20",
        @"label": @"L20",
        @"mode": @"chord",
        @"chordInputs": @[@"l2", @"x"],
        @"modifierLeadMs": @(20),
    }];
    Require(legacy20 != nil && legacy20.modifierLeadMs == 20, @"Legacy modifierLeadMs=20 must be preserved exactly");

    VirtualGamepadMacroButton *custom60 = [VirtualGamepadMacroButton fromJSONDictionary:@{
        @"id": @"lead-60",
        @"label": @"L60",
        @"mode": @"chord",
        @"chordInputs": @[@"l2", @"x"],
        @"modifierLeadMs": @(60),
    }];
    Require(custom60 != nil && custom60.modifierLeadMs == 60, @"Custom modifierLeadMs=60 must be preserved exactly");

    VirtualGamepadMacroButton *custom0 = [VirtualGamepadMacroButton fromJSONDictionary:@{
        @"id": @"lead-0",
        @"label": @"L0",
        @"mode": @"chord",
        @"chordInputs": @[@"l2", @"x"],
        @"modifierLeadMs": @(0),
    }];
    Require(custom0 != nil && custom0.modifierLeadMs == 0, @"Custom modifierLeadMs=0 must be preserved exactly");

    // Round-trip through JSON serialization preserves 20, 60, and 0 untouched
    VirtualGamepadMacroButton *rt20 = [VirtualGamepadMacroButton fromJSONDictionary:[legacy20 toJSONDictionary]];
    VirtualGamepadMacroButton *rt60 = [VirtualGamepadMacroButton fromJSONDictionary:[custom60 toJSONDictionary]];
    VirtualGamepadMacroButton *rt0 = [VirtualGamepadMacroButton fromJSONDictionary:[custom0 toJSONDictionary]];
    Require(rt20.modifierLeadMs == 20 && rt60.modifierLeadMs == 60 && rt0.modifierLeadMs == 0,
            @"JSON round-trip must preserve legacy 20ms, custom 60ms, and 0ms exactly");

    VirtualGamepadMacroStep *clampedStep = [[VirtualGamepadMacroStep alloc] initWithInputs:@[@"a"] holdMs:5 delayAfterMs:9999];
    Require(clampedStep.holdMs == 20, @"holdMs must clamp to min 20");
    Require(clampedStep.delayAfterMs == 3000, @"delayAfterMs must clamp to max 3000");
    clampedStep.holdMs = 5000;
    clampedStep.delayAfterMs = -10;
    Require(clampedStep.holdMs == 2000, @"holdMs must clamp to max 2000");
    Require(clampedStep.delayAfterMs == 0, @"delayAfterMs must clamp to min 0");

    NSMutableArray<VirtualGamepadMacroStep *> *tooManySteps = [NSMutableArray array];
    for (int i = 0; i < 20; i++) {
        [tooManySteps addObject:[[VirtualGamepadMacroStep alloc] initWithInputs:@[@"a"] holdMs:60 delayAfterMs:50]];
    }
    VirtualGamepadMacroButton *clampedMacro = [[VirtualGamepadMacroButton alloc] initWithId:@"clamp-id"
                                                                                      label:@"一二三四五六七八九十"
                                                                                       mode:VirtualGamepadMacroModeSequence
                                                                                chordInputs:nil
                                                                             modifierLeadMs:500
                                                                                      steps:tooManySteps
                                                                            repeatWhileHeld:NO
                                                                          hideSourceButtons:NO
                                                                                         cx:-2.0
                                                                                         cy:5.0
                                                                                      scale:9.0
                                                                                    opacity:@(0.01)
                                                                                    visible:YES];
    Require([clampedMacro.label isEqualToString:@"一二三四五六七八"], @"Label must clamp cleanly to 8 composed chars");
    Require(clampedMacro.modifierLeadMs == 100, @"modifierLeadMs must clamp to max 100");
    Require(clampedMacro.steps.count == 12, @"steps must cap at 12");
    Require(NearEqual(clampedMacro.cx, 0.0, 1e-4) && NearEqual(clampedMacro.cy, 1.0, 1e-4), @"cx/cy must clamp to [0,1]");
    Require(NearEqual(clampedMacro.scale, kVirtualGamepadMaxScale, 1e-4), @"scale must clamp to max");
    Require(NearEqual(clampedMacro.opacity.doubleValue, kVirtualGamepadMinOpacity, 1e-4), @"opacity must clamp to min");

    VirtualGamepadMacroButton *blankLabel = [[VirtualGamepadMacroButton alloc] initWithId:nil
                                                                                    label:@"   \n "
                                                                                     mode:VirtualGamepadMacroModeChord
                                                                              chordInputs:@[@"a"]
                                                                           modifierLeadMs:-5
                                                                                    steps:nil
                                                                          repeatWhileHeld:NO
                                                                        hideSourceButtons:NO
                                                                                       cx:0.5
                                                                                       cy:0.5
                                                                                    scale:1.0
                                                                                  opacity:nil
                                                                                  visible:YES];
    Require(blankLabel.macroId.length > 0, @"Blank macroId must auto-generate UUID");
    Require([blankLabel.label isEqualToString:@"Macro"], @"Blank label must fall back to Macro");
    Require(blankLabel.modifierLeadMs == 0, @"Negative modifierLeadMs must clamp to 0");

    // Truncated label with trailing whitespace before cutoff must re-trim cleanly
    VirtualGamepadMacroButton *retrimLabel = [[VirtualGamepadMacroButton alloc] initWithId:@"retrim"
                                                                                     label:@"1234567   abc"
                                                                                      mode:VirtualGamepadMacroModeChord
                                                                               chordInputs:@[@"a"]
                                                                            modifierLeadMs:0
                                                                                     steps:nil
                                                                           repeatWhileHeld:NO
                                                                         hideSourceButtons:NO
                                                                                        cx:0.5 cy:0.5 scale:1.0 opacity:nil visible:YES];
    Require([retrimLabel.label isEqualToString:@"1234567"], @"Truncated label must re-trim trailing whitespace");

    // Extreme JSON numbers must clamp without llround overflow UB
    VirtualGamepadMacroStep *extremeStep = [VirtualGamepadMacroStep fromJSONDictionary:@{
        @"inputs": @[@"a"],
        @"holdMs": @(1e30),
        @"delayAfterMs": @(-1e30),
    }];
    Require(extremeStep != nil && extremeStep.holdMs == 2000 && extremeStep.delayAfterMs == 0,
            @"Extreme numeric JSON values must clamp safely before llround");

    // Max 12 macros per profile
    VirtualGamepadProfile *fullProfile = [VirtualGamepadLayout presetProfile:VirtualGamepadPresetDefault
                                                              forOrientation:VirtualGamepadOrientationLandscape];
    for (int i = 0; i < 12; i++) {
        VirtualGamepadMacroButton *m = [[VirtualGamepadMacroButton alloc] initWithId:[NSString stringWithFormat:@"m-%d", i]
                                                                               label:[NSString stringWithFormat:@"M%d", i]
                                                                                mode:VirtualGamepadMacroModeChord
                                                                         chordInputs:@[@"a"]
                                                                      modifierLeadMs:20
                                                                               steps:nil
                                                                     repeatWhileHeld:NO
                                                                   hideSourceButtons:NO
                                                                                  cx:0.5 cy:0.5 scale:1.0 opacity:nil visible:YES];
        Require([fullProfile addOrUpdateMacro:m], @"Should allow up to 12 macros");
    }
    VirtualGamepadMacroButton *thirteenth = [[VirtualGamepadMacroButton alloc] initWithId:@"m-13"
                                                                                    label:@"M13"
                                                                                     mode:VirtualGamepadMacroModeChord
                                                                              chordInputs:@[@"b"]
                                                                           modifierLeadMs:20
                                                                                    steps:nil
                                                                          repeatWhileHeld:NO
                                                                        hideSourceButtons:NO
                                                                                       cx:0.5 cy:0.5 scale:1.0 opacity:nil visible:YES];
    Require(![fullProfile addOrUpdateMacro:thirteenth], @"13th macro must be rejected");
    Require(fullProfile.macros.count == 12, @"Profile macro count must remain 12");

    // Safe-area geometry clamping
    CGRect safeBounds = CGRectMake(59, 0, 726, 369);
    CGRect frame = [VirtualGamepadLayout frameForMacro:clampedMacro inSafeBounds:safeBounds];
    Require(!CGRectIsEmpty(frame), @"Macro frame must be non-empty");
    Require(CGRectGetMinX(frame) >= CGRectGetMinX(safeBounds) - 0.05 &&
            CGRectGetMaxX(frame) <= CGRectGetMaxX(safeBounds) + 0.05 &&
            CGRectGetMinY(frame) >= CGRectGetMinY(safeBounds) - 0.05 &&
            CGRectGetMaxY(frame) <= CGRectGetMaxY(safeBounds) + 0.05,
            @"Macro frame must stay strictly inside safe bounds");

    puts("PASS: TestJSONRoundTripAndBackwardCompat");
}

static void TestTokensDisplayNamesAndHideSources(void) {
    Require([VirtualGamepadLayout allCanonicalTokens].count == 17, @"Expected 17 canonical tokens");
    Require([VirtualGamepadLayout isModifierToken:@"l1"], @"l1 is modifier");
    Require([VirtualGamepadLayout isModifierToken:@"r1"], @"r1 is modifier");
    Require([VirtualGamepadLayout isModifierToken:@"l2"], @"l2 is modifier");
    Require([VirtualGamepadLayout isModifierToken:@"r2"], @"r2 is modifier");
    Require(![VirtualGamepadLayout isModifierToken:@"x"], @"x is not modifier");
    Require(![VirtualGamepadLayout isModifierToken:@"dpad_up"], @"dpad_up is not modifier");

    Require([[VirtualGamepadLayout displayNameForToken:@"a" swapABXY:NO] isEqualToString:@"A"], @"A normal");
    Require([[VirtualGamepadLayout displayNameForToken:@"a" swapABXY:YES] isEqualToString:@"B"], @"A swapped -> B");
    Require([[VirtualGamepadLayout displayNameForToken:@"b" swapABXY:YES] isEqualToString:@"A"], @"B swapped -> A");
    Require([[VirtualGamepadLayout displayNameForToken:@"x" swapABXY:YES] isEqualToString:@"Y"], @"X swapped -> Y");
    Require([[VirtualGamepadLayout displayNameForToken:@"y" swapABXY:YES] isEqualToString:@"X"], @"Y swapped -> X");

    Require([[VirtualGamepadLayout layoutElementKeyForToken:@"dpad_up"] isEqualToString:@"dpad"], @"dpad_up -> dpad");
    Require([[VirtualGamepadLayout layoutElementKeyForToken:@"dpad_down"] isEqualToString:@"dpad"], @"dpad_down -> dpad");
    Require([[VirtualGamepadLayout layoutElementKeyForToken:@"dpad_left"] isEqualToString:@"dpad"], @"dpad_left -> dpad");
    Require([[VirtualGamepadLayout layoutElementKeyForToken:@"dpad_right"] isEqualToString:@"dpad"], @"dpad_right -> dpad");
    Require([[VirtualGamepadLayout layoutElementKeyForToken:@"l2"] isEqualToString:@"l2"], @"l2 -> l2");
    Require([VirtualGamepadLayout layoutElementKeyForToken:@"unknown"] == nil, @"unknown token -> nil");

    VirtualGamepadProfile *profile = [VirtualGamepadLayout presetProfile:VirtualGamepadPresetDefault
                                                          forOrientation:VirtualGamepadOrientationLandscape];
    Require([profile elementForKey:kVirtualGamepadElementDpad].visible == YES, @"dpad starts visible");
    Require([profile elementForKey:kVirtualGamepadElementL2].visible == YES, @"l2 starts visible");
    Require([profile elementForKey:kVirtualGamepadElementX].visible == YES, @"x starts visible");
    Require([profile elementForKey:kVirtualGamepadElementA].visible == YES, @"a starts visible");

    VirtualGamepadMacroStep *s1 = [[VirtualGamepadMacroStep alloc] initWithInputs:@[@"l2", @"dpad_up"] holdMs:60 delayAfterMs:50];
    VirtualGamepadMacroStep *s2 = [[VirtualGamepadMacroStep alloc] initWithInputs:@[@"x"] holdMs:60 delayAfterMs:50];
    VirtualGamepadMacroButton *macro = [[VirtualGamepadMacroButton alloc] initWithId:@"hide-test"
                                                                               label:@"Test"
                                                                                mode:VirtualGamepadMacroModeSequence
                                                                         chordInputs:nil
                                                                      modifierLeadMs:20
                                                                               steps:@[s1, s2]
                                                                     repeatWhileHeld:NO
                                                                   hideSourceButtons:YES
                                                                                  cx:0.5 cy:0.5 scale:1.0 opacity:nil visible:YES];

    [VirtualGamepadLayout hideSourceElementsForMacro:macro inProfile:profile];
    Require([profile elementForKey:kVirtualGamepadElementDpad] != nil &&
            [profile elementForKey:kVirtualGamepadElementDpad].visible == NO,
            @"dpad_up must hide dpad element without deleting it");
    Require([profile elementForKey:kVirtualGamepadElementL2] != nil &&
            [profile elementForKey:kVirtualGamepadElementL2].visible == NO,
            @"l2 must be hidden");
    Require([profile elementForKey:kVirtualGamepadElementX] != nil &&
            [profile elementForKey:kVirtualGamepadElementX].visible == NO,
            @"x must be hidden");
    Require([profile elementForKey:kVirtualGamepadElementA].visible == YES,
            @"Unreferenced element a must remain visible");

    puts("PASS: TestTokensDisplayNamesAndHideSources");
}

static void TestChordModeWithModifierLeadAndQuickTap(void) {
    SLManualMacroTimerScheduler *scheduler = [[SLManualMacroTimerScheduler alloc] init];
    SLVirtualGamepadMacroEngine *engine = [[SLVirtualGamepadMacroEngine alloc] initWithScheduler:scheduler];

    NSMutableArray<NSValue *> *events = [NSMutableArray array];
    engine.onOutputStateChanged = ^(SLGamepadOutputState state) {
        [events addObject:[NSValue valueWithBytes:&state objCType:@encode(SLGamepadOutputState)]];
    };

    VirtualGamepadMacroButton *chord = [[VirtualGamepadMacroButton alloc] initWithId:@"poe-r2-x"
                                                                               label:@"副技能1"
                                                                                mode:VirtualGamepadMacroModeChord
                                                                         chordInputs:@[@"r2", @"x"]
                                                                      modifierLeadMs:20
                                                                               steps:nil
                                                                     repeatWhileHeld:NO
                                                                   hideSourceButtons:NO
                                                                                  cx:0.5 cy:0.5 scale:1.0 opacity:nil visible:YES];

    // 1) Long hold (200ms): x releases immediately at t=200ms (0ms extra wait), r2 at t=220ms
    [engine pressMacro:chord];
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"At t=0 only r2 modifier should be pressed");

    [scheduler advanceByMilliseconds:19];
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"At t=19ms x must not be pressed yet");

    [scheduler advanceByMilliseconds:1]; // t=20
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"At t=20ms both r2 and x must be pressed");

    [scheduler advanceByMilliseconds:180]; // t=200 (x held 180ms >= 50ms)
    [engine releaseMacroWithId:chord.macroId];
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"Long hold release at t=200ms must clear x immediately with 0ms extra wait while r2 trails 20ms");

    [scheduler advanceByMilliseconds:19]; // t=219
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"At t=219ms r2 must still be held");

    [scheduler advanceByMilliseconds:1]; // t=220
    Require(engine.effectiveState.rightTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"At t=220ms r2 must release cleanly");
    Require(scheduler.pendingCount == 0, @"No timers should remain after chord release");
    Require([engine macroRefCountForToken:@"r2"] == 0 && [engine macroRefCountForToken:@"x"] == 0,
            @"Ref counts must return to 0");

    // 2) Ultra-quick tap (10ms < 20ms modifierLeadMs): x STILL presses at t+20, holds 60ms (t+20..t+80), releases at t+80, r2 releases at t+100
    [events removeAllObjects];
    [engine pressMacro:chord]; // t=0 (relative)
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"Ultra-quick tap press should press r2 immediately");
    [scheduler advanceByMilliseconds:10]; // t=10
    [engine releaseMacroWithId:chord.macroId];
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"Ultra-quick tap release at t=10ms must keep r2 held and NOT cancel pending x press");
    Require(scheduler.pendingCount == 1, @"Pending primary press timer must stay scheduled");

    [scheduler advanceByMilliseconds:9]; // t=19
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"At t=19ms x must still wait for modifierLeadMs");

    [scheduler advanceByMilliseconds:1]; // t=20
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"At t=20ms x MUST press despite finger already lifted at t=10ms");

    [scheduler advanceByMilliseconds:59]; // t=79
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"At t=79ms x must still be held for full 60ms minimum floor");

    [scheduler advanceByMilliseconds:1]; // t=80
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"At t=80ms x must release while r2 trails 20ms");

    [scheduler advanceByMilliseconds:19]; // t=99
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"At t=99ms r2 must still be held");

    [scheduler advanceByMilliseconds:1]; // t=100
    Require(engine.effectiveState.rightTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"At t=100ms r2 must release cleanly");
    Require(scheduler.pendingCount == 0, @"No timers should remain after ultra-quick tap completes");

    // 3) Short tap (30ms, so x held only 10ms): defers x release by 50ms (total 60ms hold), then r2 releases 20ms later
    [engine pressMacro:chord]; // t=0 (relative)
    [scheduler advanceByMilliseconds:20]; // t=20: x pressed
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"Short tap: r2+x pressed at t=20ms");
    [scheduler advanceByMilliseconds:10]; // t=30: x held 10ms
    [engine releaseMacroWithId:chord.macroId];
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"Short tap release at t=30ms must keep x held for remaining 50ms");

    [scheduler advanceByMilliseconds:49]; // t=79
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"Short tap: x must remain held through t=79ms");

    [scheduler advanceByMilliseconds:1]; // t=80
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"Short tap: x must release at t=80ms after full 60ms hold");

    [scheduler advanceByMilliseconds:20]; // t=100
    Require(engine.effectiveState.rightTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"Short tap: r2 must release 20ms after x at t=100ms");
    Require(scheduler.pendingCount == 0, @"No timers should remain after short tap completes");

    // 4) cancelAll() mid-quick-tap cancels immediately with 0 stuck buttons/triggers
    // 4a) Cancel during pre-primary quick-tap window (t=15ms)
    [engine pressMacro:chord];
    [scheduler advanceByMilliseconds:10];
    [engine releaseMacroWithId:chord.macroId];
    [scheduler advanceByMilliseconds:5]; // t=15
    [engine cancelAll];
    Require(engine.effectiveState.rightTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"cancelAll mid-quick-tap (pre-primary) must clear immediately");
    Require(scheduler.pendingCount == 0, @"cancelAll must cancel pending quick-tap timers");
    [scheduler advanceByMilliseconds:200];
    Require(engine.effectiveState.rightTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"Nothing may fire after cancelAll mid-quick-tap");

    // 4b) Cancel during deferred 60ms primary hold floor (t=40ms)
    [engine pressMacro:chord];
    [scheduler advanceByMilliseconds:30];
    [engine releaseMacroWithId:chord.macroId];
    [scheduler advanceByMilliseconds:10]; // t=40 (in deferred 50ms hold tail)
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"Expected r2+x held during deferred release tail before cancelAll");
    [engine cancelAll];
    Require(engine.effectiveState.rightTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"cancelAll mid-quick-tap (deferred hold tail) must release all buttons/triggers immediately");
    Require(scheduler.pendingCount == 0, @"cancelAll must leave zero pending timers");
    [scheduler advanceByMilliseconds:200];
    Require(engine.effectiveState.rightTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"Nothing may fire after cancelAll during deferred hold tail");

    // 5) Re-pressing same chord during pre-primary quick-tap window (NOT modifier-release tail) keeps normal modifierLeadMs
    [events removeAllObjects];
    [engine pressMacro:chord];
    [scheduler advanceByMilliseconds:10];
    [engine releaseMacroWithId:chord.macroId];
    [scheduler advanceByMilliseconds:5]; // t=15, r2 held, NOT in modifier release tail yet
    [engine pressMacro:chord]; // re-press resets lead cleanly while keeping r2 seamless
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"Re-press mid-quick-tap must keep r2 held seamlessly");
    [scheduler advanceByMilliseconds:20];
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"Re-pressed chord must press x after fresh modifierLeadMs");
    [scheduler advanceByMilliseconds:60];
    [engine releaseMacroWithId:chord.macroId];
    [scheduler advanceByMilliseconds:20];
    Require(engine.effectiveState.rightTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"Re-pressed chord must release cleanly");
    Require(scheduler.pendingCount == 0, @"No timers should remain after re-pressed chord completes");

    // 5b) Rapid re-tap DURING modifier-release tail skips redundant modifier lead with ZERO modifier drop/flicker!
    VirtualGamepadMacroButton *chord40 = [[VirtualGamepadMacroButton alloc] initWithId:@"poe-r2-x-40"
                                                                                 label:@"副技能40"
                                                                                  mode:VirtualGamepadMacroModeChord
                                                                           chordInputs:@[@"r2", @"x"]
                                                                        modifierLeadMs:40
                                                                                 steps:nil
                                                                       repeatWhileHeld:NO
                                                                     hideSourceButtons:NO
                                                                                    cx:0.5 cy:0.5 scale:1.0 opacity:nil visible:YES];
    [events removeAllObjects];
    [engine pressMacro:chord40];
    [scheduler advanceByMilliseconds:40]; // r2 + x down
    [scheduler advanceByMilliseconds:60]; // held 60ms >= floor
    [engine releaseMacroWithId:chord40.macroId]; // x releases immediately, enters 40ms modifier-release tail
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"In modifier-release tail: r2 held, x released");
    [scheduler advanceByMilliseconds:15]; // 15ms into 40ms tail
    NSUInteger eventsBeforeRapidRetap = events.count;
    [engine pressMacro:chord40]; // rapid re-tap!
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"Rapid re-tap during modifier-release tail MUST press x immediately (0ms redundant lead)");
    Require(events.count == eventsBeforeRapidRetap + 1,
            @"Rapid re-tap must emit exactly 1 event (r2+x) with zero intermediate r2=0 drop/flicker");
    SLGamepadOutputState rapidState;
    [events.lastObject getValue:&rapidState];
    Require(rapidState.rightTrigger == 255 && rapidState.buttonFlags == SLGamepadButtonX,
            @"Emitted state must keep rightTrigger=255 continuously with x pressed");
    Require(scheduler.pendingCount == 0, @"No redundant modifier lead timer should be pending");

    // Releasing rapid re-tap after 10ms still enforces 60ms primary hold floor and 40ms modifier trail
    [scheduler advanceByMilliseconds:10];
    [engine releaseMacroWithId:chord40.macroId];
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"Rapid re-tap quick release must still honor 60ms minimum primary hold floor");
    [scheduler advanceByMilliseconds:49];
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"x must stay held through 59ms of rapid re-tap");
    [scheduler advanceByMilliseconds:1]; // 60ms total -> x up, r2 trails 40ms
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"x releases at 60ms while r2 enters 40ms trail");

    // A 3rd rapid re-tap during THAT tail ALSO skips redundant lead cleanly
    [scheduler advanceByMilliseconds:20];
    NSUInteger eventsBeforeThird = events.count;
    [engine pressMacro:chord40];
    Require(engine.effectiveState.rightTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"Third rapid re-tap during modifier-release tail must also press x immediately");
    Require(events.count == eventsBeforeThird + 1, @"Third rapid re-tap must have zero modifier flicker");
    [scheduler advanceByMilliseconds:60];
    [engine releaseMacroWithId:chord40.macroId];
    [scheduler advanceByMilliseconds:40];
    Require(engine.effectiveState.rightTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"Final release after rapid re-taps must clear completely");
    Require(scheduler.pendingCount == 0, @"Zero timers remaining after rapid re-tap sequence");

    // 5c) Re-tap during tail when a NEW modifier is required (not already held) keeps normal modifierLeadMs
    VirtualGamepadMacroButton *chord40DifferentMod = [[VirtualGamepadMacroButton alloc] initWithId:@"poe-r2-x-40"
                                                                                             label:@"SwitchMod"
                                                                                              mode:VirtualGamepadMacroModeChord
                                                                                       chordInputs:@[@"l2", @"x"]
                                                                                    modifierLeadMs:40
                                                                                             steps:nil
                                                                                   repeatWhileHeld:NO
                                                                                 hideSourceButtons:NO
                                                                                                cx:0.5 cy:0.5 scale:1.0 opacity:nil visible:YES];
    [engine pressMacro:chord40];
    [scheduler advanceByMilliseconds:100];
    [engine releaseMacroWithId:chord40.macroId]; // r2 in tail
    [scheduler advanceByMilliseconds:10];
    [engine pressMacro:chord40DifferentMod]; // requires l2 which is NOT held -> must wait 40ms lead
    Require(engine.effectiveState.leftTrigger == 255 && engine.effectiveState.rightTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"When new modifier is not already held, must keep normal modifierLeadMs wait");
    [scheduler advanceByMilliseconds:40];
    Require(engine.effectiveState.leftTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"Primary x presses after normal 40ms modifierLeadMs for unheld modifier");
    [engine cancelAll];

    // 6) No-lead chord + swapABXY check: quick tap honors 60ms floor, long hold releases immediately
    engine.swapABXY = YES;
    VirtualGamepadMacroButton *abxyChord = [[VirtualGamepadMacroButton alloc] initWithId:@"swap-chord"
                                                                                   label:@"Swap"
                                                                                    mode:VirtualGamepadMacroModeChord
                                                                             chordInputs:@[@"a", @"x"]
                                                                          modifierLeadMs:20
                                                                                   steps:nil
                                                                         repeatWhileHeld:NO
                                                                       hideSourceButtons:NO
                                                                                      cx:0.5 cy:0.5 scale:1.0 opacity:nil visible:YES];
    [engine pressMacro:abxyChord];
    Require(engine.effectiveState.buttonFlags == (SLGamepadButtonB | SLGamepadButtonY),
            @"With swapABXY=YES, canonical a+x must emit B_FLAG|Y_FLAG immediately (no modifiers)");
    Require(scheduler.pendingCount == 0, @"Homogeneous non-modifier chord must not schedule lead timer");
    [scheduler advanceByMilliseconds:10];
    [engine releaseMacroWithId:abxyChord.macroId];
    Require(engine.effectiveState.buttonFlags == (SLGamepadButtonB | SLGamepadButtonY),
            @"No-lead chord quick tap (10ms) must stay held for remaining 50ms");
    [scheduler advanceByMilliseconds:49];
    Require(engine.effectiveState.buttonFlags == (SLGamepadButtonB | SLGamepadButtonY),
            @"No-lead chord must stay held through 59ms");
    [scheduler advanceByMilliseconds:1];
    Require(engine.effectiveState.buttonFlags == 0, @"No-lead chord must release at 60ms");
    Require(scheduler.pendingCount == 0, @"No timers after no-lead quick tap completes");

    // No-lead chord long hold (>= 60ms) releases immediately on lift
    [engine pressMacro:abxyChord];
    [scheduler advanceByMilliseconds:60];
    [engine releaseMacroWithId:abxyChord.macroId];
    Require(engine.effectiveState.buttonFlags == 0, @"No-lead chord held >= 60ms must release immediately on lift");
    Require(scheduler.pendingCount == 0, @"No timers after no-lead long hold release");

    puts("PASS: TestChordModeWithModifierLeadAndQuickTap");
}

static void TestSequenceModeRepeatInterruptAndCancelAll(void) {
    SLManualMacroTimerScheduler *scheduler = [[SLManualMacroTimerScheduler alloc] init];
    SLVirtualGamepadMacroEngine *engine = [[SLVirtualGamepadMacroEngine alloc] initWithScheduler:scheduler];

    // 1) Multi-step sequence: step 0 = l2 + b (hold 60, delay 100), step 1 = x (hold 60, delay 100), modifierLeadMs = 20
    VirtualGamepadMacroStep *step0 = [[VirtualGamepadMacroStep alloc] initWithInputs:@[@"l2", @"b"] holdMs:60 delayAfterMs:100];
    VirtualGamepadMacroStep *step1 = [[VirtualGamepadMacroStep alloc] initWithInputs:@[@"x"] holdMs:60 delayAfterMs:100];
    VirtualGamepadMacroButton *seq = [[VirtualGamepadMacroButton alloc] initWithId:@"seq-1"
                                                                             label:@"连招"
                                                                              mode:VirtualGamepadMacroModeSequence
                                                                       chordInputs:nil
                                                                    modifierLeadMs:20
                                                                             steps:@[step0, step1]
                                                                   repeatWhileHeld:NO
                                                                 hideSourceButtons:NO
                                                                                cx:0.5 cy:0.5 scale:1.0 opacity:nil visible:YES];

    [engine pressMacro:seq];
    [engine releaseMacroWithId:seq.macroId]; // one-shot sequence continues after tap release
    Require([engine isMacroRunning:seq.macroId], @"Sequence should be running after tap");
    Require(engine.effectiveState.leftTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"t=0: l2 down first");

    [scheduler advanceByMilliseconds:20]; // t=20
    Require(engine.effectiveState.leftTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonB,
            @"t=20: b down with l2 held");

    [scheduler advanceByMilliseconds:60]; // t=80
    Require(engine.effectiveState.leftTrigger == 255 && engine.effectiveState.buttonFlags == 0,
            @"t=80: b up first, l2 trails by 20ms");

    [scheduler advanceByMilliseconds:20]; // t=100
    Require(engine.effectiveState.leftTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"t=100: l2 up, entering 100ms inter-step delay");

    [scheduler advanceByMilliseconds:99]; // t=199
    Require(engine.effectiveState.buttonFlags == 0, @"t=199: step 1 must not start yet");

    [scheduler advanceByMilliseconds:1]; // t=200
    Require(engine.effectiveState.buttonFlags == SLGamepadButtonX && engine.effectiveState.leftTrigger == 0,
            @"t=200: step 1 presses x");

    [scheduler advanceByMilliseconds:60]; // t=260
    Require(engine.effectiveState.buttonFlags == 0 && engine.effectiveState.leftTrigger == 0,
            @"t=260: step 1 releases x");
    Require(![engine isMacroRunning:seq.macroId], @"One-shot sequence must finish after last step");
    Require(scheduler.pendingCount == 0, @"No timers should remain after sequence finishes");

    // 2) Re-tap interruption mid-step
    [engine pressMacro:seq];
    [scheduler advanceByMilliseconds:20]; // l2 + b currently held
    Require(engine.effectiveState.leftTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonB,
            @"Expected l2+b held mid-sequence");
    [engine pressMacro:seq]; // re-tap interrupts!
    Require(![engine isMacroRunning:seq.macroId], @"Re-tap must interrupt running sequence");
    Require(engine.effectiveState.leftTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"Re-tap interruption must immediately release all held buttons/triggers");
    Require(scheduler.pendingCount == 0, @"Re-tap interruption must cancel all pending timers");
    [scheduler advanceByMilliseconds:500];
    Require(engine.effectiveState.leftTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"Interrupted sequence must stay completely silent");

    // 3) repeatWhileHeld looping & clean release stop
    VirtualGamepadMacroStep *loopStep0 = [[VirtualGamepadMacroStep alloc] initWithInputs:@[@"a"] holdMs:40 delayAfterMs:60];
    VirtualGamepadMacroStep *loopStep1 = [[VirtualGamepadMacroStep alloc] initWithInputs:@[@"y"] holdMs:40 delayAfterMs:60];
    VirtualGamepadMacroButton *loopSeq = [[VirtualGamepadMacroButton alloc] initWithId:@"seq-loop"
                                                                                 label:@"循环"
                                                                                  mode:VirtualGamepadMacroModeSequence
                                                                           chordInputs:nil
                                                                        modifierLeadMs:0
                                                                                 steps:@[loopStep0, loopStep1]
                                                                       repeatWhileHeld:YES
                                                                     hideSourceButtons:NO
                                                                                    cx:0.5 cy:0.5 scale:1.0 opacity:nil visible:YES];

    [engine pressMacro:loopSeq];
    Require(engine.effectiveState.buttonFlags == SLGamepadButtonA, @"Loop 1 step 0: A down");
    [scheduler advanceByMilliseconds:40]; // A up
    Require(engine.effectiveState.buttonFlags == 0, @"Loop 1 step 0: A up");
    [scheduler advanceByMilliseconds:60]; // Y down
    Require(engine.effectiveState.buttonFlags == SLGamepadButtonY, @"Loop 1 step 1: Y down");
    [scheduler advanceByMilliseconds:40]; // Y up
    Require(engine.effectiveState.buttonFlags == 0, @"Loop 1 step 1: Y up");
    [scheduler advanceByMilliseconds:60]; // Loop 2 step 0: A down!
    Require(engine.effectiveState.buttonFlags == SLGamepadButtonA && [engine isMacroRunning:loopSeq.macroId],
            @"While held, repeatWhileHeld must loop back to step 0");

    // Release finger mid-step 0 of loop 2 -> step 0 finishes cleanly, then stops!
    [scheduler advanceByMilliseconds:10];
    [engine releaseMacroWithId:loopSeq.macroId];
    Require(engine.effectiveState.buttonFlags == SLGamepadButtonA, @"In-flight step should finish cleanly");
    [scheduler advanceByMilliseconds:30]; // finishes step 0
    Require(engine.effectiveState.buttonFlags == 0, @"Step 0 must release A cleanly");
    Require(![engine isMacroRunning:loopSeq.macroId], @"Sequence must stop after current step once unheld");
    Require(scheduler.pendingCount == 0, @"No timers should remain after repeat loop stops");

    // 4) cancelAll teardown with active chord + active sequence
    VirtualGamepadMacroButton *chord = [[VirtualGamepadMacroButton alloc] initWithId:@"c-cancel"
                                                                               label:@"C"
                                                                                mode:VirtualGamepadMacroModeChord
                                                                         chordInputs:@[@"r2", @"x"]
                                                                      modifierLeadMs:20
                                                                               steps:nil
                                                                     repeatWhileHeld:NO
                                                                   hideSourceButtons:NO
                                                                                  cx:0.5 cy:0.5 scale:1.0 opacity:nil visible:YES];
    [engine pressMacro:chord];
    [engine pressMacro:seq];
    [scheduler advanceByMilliseconds:20];
    Require(engine.effectiveState.rightTrigger == 255 &&
            engine.effectiveState.leftTrigger == 255 &&
            engine.effectiveState.buttonFlags == (SLGamepadButtonX | SLGamepadButtonB),
            @"Expected concurrent chord + sequence inputs active");

    [engine cancelAll];
    Require(engine.effectiveState.buttonFlags == 0 &&
            engine.effectiveState.leftTrigger == 0 &&
            engine.effectiveState.rightTrigger == 0,
            @"cancelAll must release every macro-held button and trigger immediately");
    Require(engine.runningMacroIds.count == 0, @"cancelAll must clear runningMacroIds");
    Require(scheduler.pendingCount == 0, @"cancelAll must invalidate all pending timers");
    [scheduler advanceByMilliseconds:1000];
    Require(engine.effectiveState.buttonFlags == 0 &&
            engine.effectiveState.leftTrigger == 0 &&
            engine.effectiveState.rightTrigger == 0,
            @"Nothing must fire after cancelAll");

    puts("PASS: TestSequenceModeRepeatInterruptAndCancelAll");
}

static void TestRefCountedMergingWithNativeButtons(void) {
    SLManualMacroTimerScheduler *scheduler = [[SLManualMacroTimerScheduler alloc] init];
    SLVirtualGamepadMacroEngine *engine = [[SLVirtualGamepadMacroEngine alloc] initWithScheduler:scheduler];

    VirtualGamepadMacroButton *macro1 = [[VirtualGamepadMacroButton alloc] initWithId:@"m1"
                                                                                label:@"L2+X"
                                                                                 mode:VirtualGamepadMacroModeChord
                                                                          chordInputs:@[@"l2", @"x"]
                                                                       modifierLeadMs:20
                                                                                steps:nil
                                                                      repeatWhileHeld:NO
                                                                    hideSourceButtons:NO
                                                                                   cx:0.5 cy:0.5 scale:1.0 opacity:nil visible:YES];
    VirtualGamepadMacroButton *macro2 = [[VirtualGamepadMacroButton alloc] initWithId:@"m2"
                                                                                label:@"L2+Y"
                                                                                 mode:VirtualGamepadMacroModeChord
                                                                          chordInputs:@[@"l2", @"y"]
                                                                       modifierLeadMs:20
                                                                                steps:nil
                                                                      repeatWhileHeld:NO
                                                                    hideSourceButtons:NO
                                                                                   cx:0.5 cy:0.5 scale:1.0 opacity:nil visible:YES];

    // Native L2 and native X are held
    [engine setNativeLeftTrigger:0xFF];
    [engine setNativeButtonFlags:SLGamepadButtonX];
    Require(engine.effectiveState.leftTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"Native L2 + X should be active");

    // Press macro1 (l2 + x) and release it after holding >= 60ms -> native L2 and native X MUST remain held!
    [engine pressMacro:macro1];
    [scheduler advanceByMilliseconds:80];
    Require([engine macroRefCountForToken:@"l2"] == 1 && [engine macroRefCountForToken:@"x"] == 1,
            @"Macro1 ref counts should be 1");
    [engine releaseMacroWithId:macro1.macroId];
    [scheduler advanceByMilliseconds:20];
    Require([engine macroRefCountForToken:@"l2"] == 0 && [engine macroRefCountForToken:@"x"] == 0,
            @"Macro1 ref counts must drop to 0");
    Require(engine.effectiveState.leftTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonX,
            @"Releasing macro1 must NEVER prematurely clear native L2 or native X");

    // Release native inputs -> now clears to 0
    [engine setNativeLeftTrigger:0];
    [engine clearNativeButtonFlags:SLGamepadButtonX];
    Require(engine.effectiveState.leftTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"Releasing native inputs must clear to 0");

    // Concurrent macros sharing l2
    [engine pressMacro:macro1];
    [engine pressMacro:macro2];
    [scheduler advanceByMilliseconds:80];
    Require([engine macroRefCountForToken:@"l2"] == 2, @"Shared l2 ref count must be 2");
    Require(engine.effectiveState.leftTrigger == 255 &&
            engine.effectiveState.buttonFlags == (SLGamepadButtonX | SLGamepadButtonY),
            @"Both macros active together");

    [engine releaseMacroWithId:macro1.macroId];
    [scheduler advanceByMilliseconds:20];
    Require([engine macroRefCountForToken:@"l2"] == 1, @"Shared l2 ref count must decrement to 1");
    Require(engine.effectiveState.leftTrigger == 255 && engine.effectiveState.buttonFlags == SLGamepadButtonY,
            @"Shared l2 must remain held while macro2 is still held");

    [engine releaseMacroWithId:macro2.macroId];
    [scheduler advanceByMilliseconds:20];
    Require([engine macroRefCountForToken:@"l2"] == 0, @"Shared l2 ref count must reach 0");
    Require(engine.effectiveState.leftTrigger == 0 && engine.effectiveState.buttonFlags == 0,
            @"All buttons/triggers must clear once both macros release");

    puts("PASS: TestRefCountedMergingWithNativeButtons");
}

static void TestCustomPresetsAndMacroPreservation(void) {
    // 1) Backward compatibility: v1 JSON without customPresets / activeCustomPresetId loads cleanly
    NSString *legacyV1 = @"{\"version\":1,\"profiles\":{\"landscape\":{\"globalOpacity\":0.8,\"preset\":\"default\",\"elements\":{}},\"portrait\":{\"globalOpacity\":0.8,\"preset\":\"default\",\"elements\":{}}}}";
    VirtualGamepadLayout *legacy = [VirtualGamepadLayout layoutFromJSONString:legacyV1];
    Require(legacy.customPresets.count == 0, @"Legacy layout must have empty customPresets");
    Require(legacy.activeCustomPresetId == nil, @"Legacy layout must have nil activeCustomPresetId");

    // 2) applyPreset: preserves existing macros, while resetProfileForOrientation: clears them
    VirtualGamepadLayout *layout = [VirtualGamepadLayout defaultLayout];
    VirtualGamepadMacroButton *poeMacro = [[VirtualGamepadMacroButton alloc] initWithId:@"poe_1"
                                                                                  label:@"副技能1"
                                                                                   mode:VirtualGamepadMacroModeChord
                                                                            chordInputs:@[@"l2", @"x"]
                                                                         modifierLeadMs:20
                                                                                  steps:nil
                                                                        repeatWhileHeld:NO
                                                                      hideSourceButtons:YES
                                                                                     cx:0.70 cy:0.42 scale:1.0 opacity:nil visible:YES];
    Require([layout.landscapeProfile addOrUpdateMacro:poeMacro], @"Should add PoE macro");
    [layout applyPreset:VirtualGamepadPresetCompact forOrientation:VirtualGamepadOrientationLandscape];
    Require([layout.landscapeProfile.presetIdentifier isEqualToString:@"compact"], @"Preset should switch to compact");
    Require(layout.landscapeProfile.macros.count == 1 && [layout.landscapeProfile macroWithId:@"poe_1"] != nil,
            @"applyPreset: MUST preserve existing macros on that orientation");

    // Save current as custom preset "PoE 2"
    VirtualGamepadCustomPreset *poePreset = [layout saveCurrentAsCustomPresetNamed:@"  PoE 2  "];
    Require(poePreset != nil, @"Should save PoE 2 custom preset");
    Require([poePreset.name isEqualToString:@"PoE 2"], @"Preset name should be trimmed");
    Require([poePreset.presetId hasPrefix:@"preset_"], @"Generated presetId should use preset_ prefix");
    Require([layout.activeCustomPresetId isEqualToString:poePreset.presetId], @"activeCustomPresetId must point to saved preset");

    // Switch to another layout + macro and save as CJK preset "怪物猎人"
    [layout resetProfileForOrientation:VirtualGamepadOrientationLandscape];
    Require(layout.landscapeProfile.macros.count == 0, @"resetProfileForOrientation: must clear macros");
    Require(layout.activeCustomPresetId == nil, @"resetProfileForOrientation: must clear activeCustomPresetId");

    VirtualGamepadMacroButton *mhMacro = [[VirtualGamepadMacroButton alloc] initWithId:@"mh_1"
                                                                                 label:@"登龙"
                                                                                  mode:VirtualGamepadMacroModeChord
                                                                           chordInputs:@[@"r2", @"y"]
                                                                        modifierLeadMs:20
                                                                                 steps:nil
                                                                       repeatWhileHeld:NO
                                                                     hideSourceButtons:NO
                                                                                    cx:0.65 cy:0.45 scale:1.1 opacity:nil visible:YES];
    [layout.landscapeProfile addOrUpdateMacro:mhMacro];
    VirtualGamepadCustomPreset *mhPreset = [layout saveCurrentAsCustomPresetNamed:@"怪物猎人"];
    Require(mhPreset != nil && [mhPreset.name isEqualToString:@"怪物猎人"], @"CJK preset name must be supported");
    Require(layout.customPresets.count == 2, @"Should have 2 saved custom presets");

    // Deep-copy isolation: mutating active layout must NOT mutate saved preset snapshot
    [layout.landscapeProfile removeMacroWithId:@"mh_1"];
    Require([layout customPresetWithId:mhPreset.presetId].landscapeProfile.macros.count == 1,
            @"Mutating active layout must not mutate saved custom preset snapshot");

    // Update active preset snapshot with a new macro
    VirtualGamepadMacroButton *mhMacro2 = [[VirtualGamepadMacroButton alloc] initWithId:@"mh_2"
                                                                                  label:@"居合"
                                                                                   mode:VirtualGamepadMacroModeChord
                                                                            chordInputs:@[@"r2", @"a"]
                                                                         modifierLeadMs:20
                                                                                  steps:nil
                                                                        repeatWhileHeld:NO
                                                                      hideSourceButtons:NO
                                                                                     cx:0.60 cy:0.45 scale:1.0 opacity:nil visible:YES];
    [layout.landscapeProfile addOrUpdateMacro:mhMacro2];
    Require([layout updateActiveCustomPreset], @"updateActiveCustomPreset must succeed");
    Require([[layout customPresetWithId:mhPreset.presetId].landscapeProfile macroWithId:@"mh_2"] != nil,
            @"Updated active preset must contain mh_2");

    // Switch back to PoE 2 -> restores PoE 2 macros and removes MH macros from active profile
    Require([layout applyCustomPresetWithId:poePreset.presetId], @"Should apply PoE 2 preset");
    Require([layout.activeCustomPresetId isEqualToString:poePreset.presetId], @"activeCustomPresetId must update on apply");
    Require(layout.landscapeProfile.macros.count == 1 && [layout.landscapeProfile macroWithId:@"poe_1"] != nil,
            @"Applying PoE 2 preset must restore its separate macro set");

    // JSON round-trip with customPresets + activeCustomPresetId
    NSString *json = [layout toJSONString];
    Require(json.length > 0, @"Serialized JSON must be non-empty");
    VirtualGamepadLayout *reloaded = [VirtualGamepadLayout layoutFromJSONString:json];
    Require([reloaded isEqual:layout], @"Round-tripped layout with customPresets must equal original");
    Require(reloaded.customPresets.count == 2, @"Round-tripped layout must preserve 2 custom presets");
    Require([reloaded.activeCustomPresetId isEqualToString:poePreset.presetId],
            @"Round-tripped layout must preserve activeCustomPresetId");
    Require([[reloaded customPresetWithId:mhPreset.presetId].landscapeProfile macroWithId:@"mh_2"] != nil,
            @"Round-tripped custom preset must preserve its macros");

    // Delete active preset clears activeCustomPresetId while keeping other presets
    Require([reloaded deleteCustomPresetWithId:poePreset.presetId], @"Should delete PoE 2 preset");
    Require(reloaded.activeCustomPresetId == nil, @"Deleting active preset must clear activeCustomPresetId");
    Require(reloaded.customPresets.count == 1, @"Other presets must remain after deletion");

    // Max 12 cap enforcement (and updating existing name at cap still works!)
    VirtualGamepadLayout *capLayout = [VirtualGamepadLayout defaultLayout];
    for (NSUInteger i = 0; i < kVirtualGamepadMaxCustomPresets; i++) {
        NSString *name = [NSString stringWithFormat:@"Game %lu", (unsigned long)(i + 1)];
        Require([capLayout saveCurrentAsCustomPresetNamed:name] != nil, @"Should allow up to 12 presets");
    }
    Require(capLayout.customPresets.count == kVirtualGamepadMaxCustomPresets, @"Count must be 12");
    Require([capLayout saveCurrentAsCustomPresetNamed:@"Game 13"] == nil, @"13th distinct preset must be rejected");
    Require([capLayout saveCurrentAsCustomPresetNamed:@"Game 1"] != nil, @"Overwriting existing name at cap must succeed");
    Require(capLayout.customPresets.count == kVirtualGamepadMaxCustomPresets, @"Count must stay capped at 12");
    Require([capLayout saveCurrentAsCustomPresetNamed:@"   "] == nil, @"Blank preset name must be rejected");

    // Orphan activeCustomPresetId in JSON is cleared safely on load
    NSMutableDictionary *tampered = [[layout toJSONDictionary] mutableCopy];
    tampered[@"activeCustomPresetId"] = @"preset_missing";
    VirtualGamepadLayout *sanitized = [VirtualGamepadLayout layoutFromJSONDictionary:tampered];
    Require(sanitized.activeCustomPresetId == nil, @"Orphan activeCustomPresetId must sanitize to nil");

    // VirtualGamepadLayoutStore round-trip persistence
    NSString *suite = [NSString stringWithFormat:@"SideLantern.MacroPresetTest.%@", NSUUID.UUID.UUIDString];
    NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:suite];
    VirtualGamepadLayoutStore *store = [[VirtualGamepadLayoutStore alloc] initWithUserDefaults:defaults key:@"test_layout"];
    [store saveLayout:layout];
    VirtualGamepadLayout *fromStore = [store loadLayout];
    Require([fromStore isEqual:layout], @"VirtualGamepadLayoutStore must persist and reload macros + customPresets identically");
    [defaults removePersistentDomainForName:suite];

    puts("PASS: TestCustomPresetsAndMacroPreservation");
}

static void TestPresetFileExportImportAndMinOpacity(void) {
    // 1) Min opacity lowered to 0.05 on both native elements and macros
    Require(NearEqual(kVirtualGamepadMinOpacity, 0.05, 1e-6), @"kVirtualGamepadMinOpacity must be 0.05");
    VirtualGamepadElementLayout *elemLow = [[VirtualGamepadElementLayout alloc] initWithCX:0.5 cy:0.5 scale:1.0 opacity:@(0.01) visible:YES];
    Require(elemLow.opacity != nil && NearEqual(elemLow.opacity.doubleValue, 0.05, 1e-4), @"Native element opacity below 0.05 must clamp to 0.05");
    VirtualGamepadElementLayout *elem08 = [[VirtualGamepadElementLayout alloc] initWithCX:0.5 cy:0.5 scale:1.0 opacity:@(0.08) visible:YES];
    Require(elem08.opacity != nil && NearEqual(elem08.opacity.doubleValue, 0.08, 1e-4), @"Native element opacity 0.08 must be preserved without clamping to 0.15");

    VirtualGamepadMacroButton *macroLow = [[VirtualGamepadMacroButton alloc] initWithId:@"op-low"
                                                                                  label:@"Low"
                                                                                   mode:VirtualGamepadMacroModeChord
                                                                            chordInputs:@[@"l2", @"x"]
                                                                         modifierLeadMs:20
                                                                                  steps:nil
                                                                        repeatWhileHeld:NO
                                                                      hideSourceButtons:NO
                                                                                     cx:0.4 cy:0.4 scale:1.0 opacity:@(0.01) visible:YES];
    Require(macroLow.opacity != nil && NearEqual(macroLow.opacity.doubleValue, 0.05, 1e-4), @"Macro opacity below 0.05 must clamp to 0.05");
    macroLow.opacity = @(0.05);
    Require(NearEqual(macroLow.opacity.doubleValue, 0.05, 1e-4), @"Macro opacity 0.05 must stay 0.05");
    macroLow.opacity = @(0.10);
    Require(NearEqual(macroLow.opacity.doubleValue, 0.10, 1e-4), @"Macro opacity 0.10 must stay 0.10");

    // 2) Full .slgamepad export / import round-trip
    VirtualGamepadLayout *src = [VirtualGamepadLayout defaultLayout];
    src.landscapeProfile.globalOpacity = 0.72;
    [src.landscapeProfile elementForKey:kVirtualGamepadElementA].opacity = @(0.05);
    [src.landscapeProfile elementForKey:kVirtualGamepadElementB].visible = NO;
    [src.portraitProfile elementForKey:kVirtualGamepadElementX].opacity = @(0.12);

    VirtualGamepadMacroStep *step0 = [[VirtualGamepadMacroStep alloc] initWithInputs:@[@"l2", @"b"] holdMs:70 delayAfterMs:110];
    VirtualGamepadMacroStep *step1 = [[VirtualGamepadMacroStep alloc] initWithInputs:@[@"x"] holdMs:50 delayAfterMs:0];
    VirtualGamepadMacroButton *seq = [[VirtualGamepadMacroButton alloc] initWithId:@"export-seq"
                                                                             label:@"连招1"
                                                                              mode:VirtualGamepadMacroModeSequence
                                                                       chordInputs:nil
                                                                    modifierLeadMs:20
                                                                             steps:@[step0, step1]
                                                                   repeatWhileHeld:YES
                                                                 hideSourceButtons:YES
                                                                                cx:0.66 cy:0.38 scale:1.25 opacity:@(0.05) visible:YES];
    Require([src.landscapeProfile addOrUpdateMacro:seq], @"Should add sequence macro for export");

    NSData *exported = [VirtualGamepadCustomPreset exportDataFromPresetName:@"PoE 2"
                                                                  landscape:src.landscapeProfile
                                                                   portrait:src.portraitProfile];
    Require(exported != nil && exported.length > 0 && exported.length <= kVirtualGamepadPresetFileMaxBytes,
            @"Exported .slgamepad data must be non-empty and within 256 KiB");

    NSError *jsonErr = nil;
    NSDictionary *envelope = [NSJSONSerialization JSONObjectWithData:exported options:0 error:&jsonErr];
    Require(jsonErr == nil && [envelope isKindOfClass:NSDictionary.class], @"Exported data must be valid JSON object");
    Require([envelope[@"format"] isEqualToString:kVirtualGamepadPresetFileFormat], @"Envelope format must match sidelantern-gamepad-preset");
    Require([envelope[@"version"] integerValue] == 1, @"Envelope version must be 1");
    Require([envelope[@"name"] isEqualToString:@"PoE 2"], @"Envelope name must match");
    Require([envelope[@"exportedAt"] isKindOfClass:NSString.class] && [(NSString *)envelope[@"exportedAt"] hasSuffix:@"Z"],
            @"Envelope exportedAt must be ISO-8601 UTC string");
    Require([envelope[@"landscape"] isKindOfClass:NSDictionary.class] && [envelope[@"portrait"] isKindOfClass:NSDictionary.class],
            @"Envelope must include landscape and portrait profiles");

    NSError *importErr = nil;
    VirtualGamepadCustomPreset *imported = [VirtualGamepadCustomPreset importFromJSONData:exported error:&importErr];
    Require(imported != nil && importErr == nil, @"Valid exported .slgamepad must import cleanly");
    Require([imported.name isEqualToString:@"PoE 2"], @"Imported name mismatch");
    Require([imported.presetId hasPrefix:@"preset_"], @"Imported preset must have fresh preset_ ID");
    Require(NearEqual([imported.landscapeProfile elementForKey:kVirtualGamepadElementA].opacity.doubleValue, 0.05, 1e-4),
            @"Imported per-element 0.05 opacity must survive round-trip");
    Require([imported.landscapeProfile elementForKey:kVirtualGamepadElementB].visible == NO,
            @"Imported hidden element must survive round-trip");
    Require(NearEqual([imported.portraitProfile elementForKey:kVirtualGamepadElementX].opacity.doubleValue, 0.12, 1e-4),
            @"Imported portrait 0.12 opacity must survive round-trip");
    VirtualGamepadMacroButton *impSeq = [imported.landscapeProfile macroWithId:@"export-seq"];
    Require(impSeq != nil && impSeq.steps.count == 2 && impSeq.repeatWhileHeld && impSeq.hideSourceButtons,
            @"Imported macro steps & flags must survive round-trip");
    Require(impSeq.opacity != nil && NearEqual(impSeq.opacity.doubleValue, 0.05, 1e-4),
            @"Imported macro 0.05 opacity must survive round-trip");

    // Cross-platform compatibility: Android-style profile without per-profile globalOpacity + single orientation
    NSString *androidStyle = @"{\"format\":\"sidelantern-gamepad-preset\",\"version\":1,\"name\":\"Android PoE\",\"landscape\":{\"preset\":\"custom\",\"elements\":{\"a\":{\"cx\":0.7,\"cy\":0.6,\"scale\":1.1,\"opacity\":0.05,\"visible\":false}},\"macros\":[]}}";
    NSError *androidErr = nil;
    VirtualGamepadCustomPreset *fromAndroid = [VirtualGamepadCustomPreset importFromJSONData:[androidStyle dataUsingEncoding:NSUTF8StringEncoding]
                                                                                       error:&androidErr];
    Require(fromAndroid != nil && androidErr == nil, @"Android-style .slgamepad with only landscape must import cleanly");
    Require([fromAndroid.landscapeProfile elementForKey:kVirtualGamepadElementA].visible == NO, @"Android element visibility preserved");
    Require(NearEqual([fromAndroid.landscapeProfile elementForKey:kVirtualGamepadElementA].opacity.doubleValue, 0.05, 1e-4),
            @"Android element 0.05 opacity preserved");

    // 3) Validation rejections: corrupt JSON, wrong format, unsupported version, missing profiles, >256 KiB
    NSError *err = nil;
    Require([VirtualGamepadCustomPreset importFromJSONData:[@"{corrupt" dataUsingEncoding:NSUTF8StringEncoding] error:&err] == nil &&
            err.code == VirtualGamepadPresetErrorInvalidJSON, @"Corrupt JSON must fail with InvalidJSON");

    err = nil;
    Require([VirtualGamepadCustomPreset importFromJSONData:[@"[1,2,3]" dataUsingEncoding:NSUTF8StringEncoding] error:&err] == nil &&
            err.code == VirtualGamepadPresetErrorInvalidJSON, @"JSON array root must fail with InvalidJSON");

    err = nil;
    NSString *wrongFormat = @"{\"format\":\"other-app\",\"version\":1,\"landscape\":{}}";
    Require([VirtualGamepadCustomPreset importFromJSONData:[wrongFormat dataUsingEncoding:NSUTF8StringEncoding] error:&err] == nil &&
            err.code == VirtualGamepadPresetErrorInvalidFormat, @"Wrong format must fail with InvalidFormat");

    err = nil;
    NSString *unsupportedVer = @"{\"format\":\"sidelantern-gamepad-preset\",\"version\":2,\"landscape\":{}}";
    Require([VirtualGamepadCustomPreset importFromJSONData:[unsupportedVer dataUsingEncoding:NSUTF8StringEncoding] error:&err] == nil &&
            err.code == VirtualGamepadPresetErrorUnsupportedVersion, @"Version > 1 must fail with UnsupportedVersion");

    err = nil;
    NSString *boolVer = @"{\"format\":\"sidelantern-gamepad-preset\",\"version\":true,\"landscape\":{}}";
    Require([VirtualGamepadCustomPreset importFromJSONData:[boolVer dataUsingEncoding:NSUTF8StringEncoding] error:&err] == nil &&
            err.code == VirtualGamepadPresetErrorUnsupportedVersion, @"Boolean version must fail with UnsupportedVersion");

    err = nil;
    NSString *missingProfiles = @"{\"format\":\"sidelantern-gamepad-preset\",\"version\":1,\"name\":\"Empty\"}";
    Require([VirtualGamepadCustomPreset importFromJSONData:[missingProfiles dataUsingEncoding:NSUTF8StringEncoding] error:&err] == nil &&
            err.code == VirtualGamepadPresetErrorMissingProfiles, @"Missing both profiles must fail with MissingProfiles");

    err = nil;
    NSMutableData *oversized = [NSMutableData dataWithLength:(kVirtualGamepadPresetFileMaxBytes + 1)];
    memset(oversized.mutableBytes, ' ', oversized.length);
    Require([VirtualGamepadCustomPreset importFromJSONData:oversized error:&err] == nil &&
            err.code == VirtualGamepadPresetErrorFileTooLarge, @"Payload > 256 KiB must fail with FileTooLarge");

    // 4) Duplicate preset name suffixing ("PoE 2" -> "PoE 2 (2)" -> "PoE 2 (3)") & 24-char clamp & cap-12 draft load
    VirtualGamepadLayout *dest = [VirtualGamepadLayout defaultLayout];
    BOOL saved = NO;
    VirtualGamepadCustomPreset *imp1 = [dest importCustomPreset:imported savedToList:&saved];
    Require(imp1 != nil && saved && [imp1.name isEqualToString:@"PoE 2"], @"First import keeps original name");
    Require([dest.landscapeProfile elementForKey:kVirtualGamepadElementB].visible == NO,
            @"Import must apply landscape profile immediately to active draft");

    VirtualGamepadCustomPreset *imp2 = [dest importCustomPreset:imported savedToList:&saved];
    Require(imp2 != nil && saved && [imp2.name isEqualToString:@"PoE 2 (2)"], @"Second import appends (2)");
    Require(![imp2.presetId isEqualToString:imp1.presetId], @"Second import gets fresh unique ID");

    VirtualGamepadCustomPreset *imp3 = [dest importCustomPreset:imported savedToList:&saved];
    Require(imp3 != nil && saved && [imp3.name isEqualToString:@"PoE 2 (3)"], @"Third import appends (3)");

    // 24-char duplicate name clamping
    NSString *maxLenName = @"ABCDEFGHIJKLMNOPQRSTUVWX"; // 24 chars
    VirtualGamepadCustomPreset *longPreset = [[VirtualGamepadCustomPreset alloc] initWithPresetId:nil
                                                                                             name:maxLenName
                                                                                 landscapeProfile:src.landscapeProfile
                                                                                  portraitProfile:src.portraitProfile];
    VirtualGamepadCustomPreset *long1 = [dest importCustomPreset:longPreset savedToList:&saved];
    Require(long1 != nil && [long1.name isEqualToString:maxLenName], @"24-char name fits on first import");
    VirtualGamepadCustomPreset *long2 = [dest importCustomPreset:longPreset savedToList:&saved];
    Require(long2 != nil && [long2.name isEqualToString:@"ABCDEFGHIJKLMNOPQRST (2)"] && long2.name.length == 24,
            @"24-char duplicate must clamp prefix and append (2) within 24 chars");

    // Cap of 12: still loads landscape/portrait into active draft, reports savedToList == NO
    VirtualGamepadLayout *full = [VirtualGamepadLayout defaultLayout];
    for (NSUInteger i = 0; i < kVirtualGamepadMaxCustomPresets; i++) {
        Require([full saveCurrentAsCustomPresetNamed:[NSString stringWithFormat:@"Slot %lu", (unsigned long)(i + 1)]] != nil,
                @"Fill up to 12 presets");
    }
    BOOL fullSaved = YES;
    VirtualGamepadCustomPreset *loadedAtCap = [full importCustomPreset:imported savedToList:&fullSaved];
    Require(loadedAtCap != nil && !fullSaved, @"Import at cap of 12 must report savedToList = NO");
    Require(full.customPresets.count == kVirtualGamepadMaxCustomPresets, @"Cap of 12 must not be exceeded");
    Require(full.activeCustomPresetId == nil, @"Active custom preset ID should clear when imported at cap");
    Require([full.landscapeProfile macroWithId:@"export-seq"] != nil,
            @"Imported macros must still load into active draft at cap of 12");

    // Filename sanitization
    Require([[VirtualGamepadCustomPreset sanitizedFilenameForPresetName:@"PoE 2 / Boss:Run"] isEqualToString:@"PoE 2 _ Boss_Run.slgamepad"],
            @"Sanitized filename must replace illegal path characters and append .slgamepad");

    puts("PASS: TestPresetFileExportImportAndMinOpacity");
}

static NSData *CopyRGBADataFromCGImage(CGImageRef image) {
    if (image == NULL) {
        return nil;
    }
    size_t w = CGImageGetWidth(image);
    size_t h = CGImageGetHeight(image);
    if (w == 0 || h == 0) {
        return nil;
    }
    NSMutableData *data = [NSMutableData dataWithLength:w * h * 4];
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(data.mutableBytes, w, h, 8, w * 4, space,
                                             (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(space);
    if (ctx == NULL) {
        return nil;
    }
    CGContextDrawImage(ctx, CGRectMake(0, 0, (CGFloat)w, (CGFloat)h), image);
    CGContextRelease(ctx);
    return data;
}

static BOOL ImageDataHasNonZeroPixels(NSData *data) {
    if (data.length == 0) return NO;
    const uint8_t *bytes = (const uint8_t *)data.bytes;
    for (NSUInteger i = 3; i < data.length; i += 4) {
        if (bytes[i] > 0) {
            return YES;
        }
    }
    return NO;
}

static void TestVirtualGamepadArtRenderer(void) {
    [SLVirtualGamepadArt clearCache];

    // 1) Palette constants match Android PR #67 1:1
    Require(kSLGamepadColorIdleFill == 0x94101614u, @"Idle fill must match Android 0x94101614");
    Require(kSLGamepadColorPressedFill == 0xB8206850u, @"Pressed fill must match Android 0xB8206850");
    Require(kSLGamepadColorPressedRim == 0xCC34D399u, @"Pressed rim must match Android 0xCC34D399");
    Require(kSLGamepadFaceAAccentRGB == 0x34D399u, @"A accent must be emerald 0x34D399");
    Require(kSLGamepadFaceBAccentRGB == 0xF87171u, @"B accent must be coral 0xF87171");
    Require(kSLGamepadFaceXAccentRGB == 0x60A5FAu, @"X accent must be sky 0x60A5FA");
    Require(kSLGamepadFaceYAccentRGB == 0xFBBF24u, @"Y accent must be amber 0xFBBF24");

    // 2) swapABXY displayed label & face accent mapping
    Require([[SLVirtualGamepadArt displayedLabelForElementKey:kVirtualGamepadElementA swapABXY:NO] isEqualToString:@"A"], @"A unswapped");
    Require([[SLVirtualGamepadArt displayedLabelForElementKey:kVirtualGamepadElementA swapABXY:YES] isEqualToString:@"B"], @"A swapped -> B");
    Require([[SLVirtualGamepadArt displayedLabelForElementKey:kVirtualGamepadElementB swapABXY:YES] isEqualToString:@"A"], @"B swapped -> A");
    Require([[SLVirtualGamepadArt displayedLabelForElementKey:kVirtualGamepadElementX swapABXY:YES] isEqualToString:@"Y"], @"X swapped -> Y");
    Require([[SLVirtualGamepadArt displayedLabelForElementKey:kVirtualGamepadElementY swapABXY:YES] isEqualToString:@"X"], @"Y swapped -> X");

    Require([SLVirtualGamepadArt faceAccentRGBForDisplayedLabel:@"A"] == 0x34D399u, @"Label A -> emerald");
    Require([SLVirtualGamepadArt faceAccentRGBForDisplayedLabel:@"B"] == 0xF87171u, @"Label B -> coral");
    Require([SLVirtualGamepadArt faceAccentRGBForDisplayedLabel:@"X"] == 0x60A5FAu, @"Label X -> sky");
    Require([SLVirtualGamepadArt faceAccentRGBForDisplayedLabel:@"Y"] == 0xFBBF24u, @"Label Y -> amber");
    Require([SLVirtualGamepadArt facePressedFillARGBForDisplayedLabel:@"B"] == 0xB86B2429u, @"Label B pressed fill");
    Require([SLVirtualGamepadArt facePressedFillARGBForDisplayedLabel:@"X"] == 0xB81E4976u, @"Label X pressed fill");
    Require([SLVirtualGamepadArt facePressedFillARGBForDisplayedLabel:@"Y"] == 0xB86E4F14u, @"Label Y pressed fill");

    // 3) Every native discrete button renders non-NULL, non-empty idle & pressed images that visually differ
    NSArray<NSString *> *buttonKeys = @[
        kVirtualGamepadElementA, kVirtualGamepadElementB, kVirtualGamepadElementX, kVirtualGamepadElementY,
        kVirtualGamepadElementL1, kVirtualGamepadElementR1, kVirtualGamepadElementL2, kVirtualGamepadElementR2,
        kVirtualGamepadElementL3, kVirtualGamepadElementR3,
        kVirtualGamepadElementStart, kVirtualGamepadElementSelect, kVirtualGamepadElementGuide,
    ];
    for (NSString *key in buttonKeys) {
        CGSize sz = ([key isEqualToString:kVirtualGamepadElementStart] || [key isEqualToString:kVirtualGamepadElementSelect])
            ? CGSizeMake(64.0, 28.0)
            : CGSizeMake(52.0, 52.0);
        CGImageRef idleImg = [SLVirtualGamepadArt copyButtonCGImageForElementKey:key size:sz scale:2.0 pressed:NO swapABXY:NO];
        CGImageRef pressedImg = [SLVirtualGamepadArt copyButtonCGImageForElementKey:key size:sz scale:2.0 pressed:YES swapABXY:NO];
        Require(idleImg != NULL && pressedImg != NULL, [NSString stringWithFormat:@"Button %@ must render idle and pressed", key]);
        Require(CGImageGetWidth(idleImg) == (size_t)llround(sz.width * 2.0) &&
                CGImageGetHeight(idleImg) == (size_t)llround(sz.height * 2.0),
                @"Rendered pixel dimensions must match size * scale");
        NSData *idlePixels = CopyRGBADataFromCGImage(idleImg);
        NSData *pressedPixels = CopyRGBADataFromCGImage(pressedImg);
        Require(ImageDataHasNonZeroPixels(idlePixels), @"Idle button must have visible pixels");
        Require(ImageDataHasNonZeroPixels(pressedPixels), @"Pressed button must have visible pixels");
        Require(![idlePixels isEqualToData:pressedPixels],
                [NSString stringWithFormat:@"Button %@ pressed image must visually differ from idle", key]);
        CGImageRelease(idleImg);
        CGImageRelease(pressedImg);
    }

    // 4) Swapped A renders identical accent+glyph pixels to unswapped B
    CGImageRef swappedA = [SLVirtualGamepadArt copyButtonCGImageForElementKey:kVirtualGamepadElementA
                                                                         size:CGSizeMake(50, 50)
                                                                        scale:2.0
                                                                      pressed:YES
                                                                     swapABXY:YES];
    CGImageRef normalB = [SLVirtualGamepadArt copyButtonCGImageForElementKey:kVirtualGamepadElementB
                                                                        size:CGSizeMake(50, 50)
                                                                       scale:2.0
                                                                     pressed:YES
                                                                    swapABXY:NO];
    Require(swappedA != NULL && normalB != NULL, @"Swapped A and normal B must render");
    Require([CopyRGBADataFromCGImage(swappedA) isEqualToData:CopyRGBADataFromCGImage(normalB)],
            @"Face button rendering with swapABXY=YES must match displayed letter's accent & label");
    CGImageRelease(swappedA);
    CGImageRelease(normalB);

    // 5) Unified rounded cross D-pad: idle, cardinals, and diagonals
    SLDpadDirectionMask dpadMasks[] = {
        SLDpadDirectionNone,
        SLDpadDirectionUp,
        SLDpadDirectionDown,
        SLDpadDirectionLeft,
        SLDpadDirectionRight,
        SLDpadDirectionUp | SLDpadDirectionLeft,
        SLDpadDirectionUp | SLDpadDirectionRight,
        SLDpadDirectionDown | SLDpadDirectionLeft,
        SLDpadDirectionDown | SLDpadDirectionRight,
    };
    CGImageRef idleDpad = [SLVirtualGamepadArt copyDpadCGImageForSize:CGSizeMake(100, 100) scale:2.0 directionMask:SLDpadDirectionNone];
    Require(idleDpad != NULL, @"Idle D-pad must render");
    NSData *idleDpadData = CopyRGBADataFromCGImage(idleDpad);
    Require(ImageDataHasNonZeroPixels(idleDpadData), @"Idle D-pad must have visible pixels");
    CGImageRelease(idleDpad);

    for (NSUInteger i = 1; i < sizeof(dpadMasks) / sizeof(*dpadMasks); i++) {
        CGImageRef activeDpad = [SLVirtualGamepadArt copyDpadCGImageForSize:CGSizeMake(100, 100) scale:2.0 directionMask:dpadMasks[i]];
        Require(activeDpad != NULL, @"Active D-pad must render");
        NSData *activeData = CopyRGBADataFromCGImage(activeDpad);
        Require(ImageDataHasNonZeroPixels(activeData), @"Active D-pad must have visible pixels");
        Require(![activeData isEqualToData:idleDpadData], @"Active D-pad arm/diagonal must visually differ from idle");
        CGImageRelease(activeDpad);
    }

    // 6) Sculpted Analog Stick base & cap across idle / active / clicked states
    CGFloat stickOuter = 90.0;
    CGFloat stickCap = stickOuter * kSLAnalogStickCapLayerRatio;
    CGFloat maxTravel = [SLVirtualGamepadArt analogStickMaxVisualTravelForOuterSize:stickOuter];
    Require(maxTravel > 10.0 && maxTravel < stickOuter * 0.5, @"Analog stick visual travel must stay inside outer base");

    CGImageRef baseIdle = [SLVirtualGamepadArt copyAnalogStickBaseCGImageForSize:CGSizeMake(stickOuter, stickOuter) scale:2.0 state:SLAnalogStickVisualStateIdle];
    CGImageRef baseActive = [SLVirtualGamepadArt copyAnalogStickBaseCGImageForSize:CGSizeMake(stickOuter, stickOuter) scale:2.0 state:SLAnalogStickVisualStateActive];
    CGImageRef baseClicked = [SLVirtualGamepadArt copyAnalogStickBaseCGImageForSize:CGSizeMake(stickOuter, stickOuter) scale:2.0 state:SLAnalogStickVisualStateClicked];
    Require(baseIdle != NULL && baseActive != NULL && baseClicked != NULL, @"All stick base states must render");
    NSData *baseIdleData = CopyRGBADataFromCGImage(baseIdle);
    NSData *baseActiveData = CopyRGBADataFromCGImage(baseActive);
    NSData *baseClickedData = CopyRGBADataFromCGImage(baseClicked);
    Require(![baseIdleData isEqualToData:baseActiveData] && ![baseActiveData isEqualToData:baseClickedData],
            @"Stick base idle/active/clicked states must visually differ");
    CGImageRelease(baseIdle);
    CGImageRelease(baseActive);
    CGImageRelease(baseClicked);

    CGImageRef capIdle = [SLVirtualGamepadArt copyAnalogStickCapCGImageForSize:CGSizeMake(stickCap, stickCap) scale:2.0 state:SLAnalogStickVisualStateIdle];
    CGImageRef capActive = [SLVirtualGamepadArt copyAnalogStickCapCGImageForSize:CGSizeMake(stickCap, stickCap) scale:2.0 state:SLAnalogStickVisualStateActive];
    CGImageRef capClicked = [SLVirtualGamepadArt copyAnalogStickCapCGImageForSize:CGSizeMake(stickCap, stickCap) scale:2.0 state:SLAnalogStickVisualStateClicked];
    Require(capIdle != NULL && capActive != NULL && capClicked != NULL, @"All stick cap states must render");
    NSData *capIdleData = CopyRGBADataFromCGImage(capIdle);
    NSData *capActiveData = CopyRGBADataFromCGImage(capActive);
    NSData *capClickedData = CopyRGBADataFromCGImage(capClicked);
    Require(![capIdleData isEqualToData:capActiveData] && ![capActiveData isEqualToData:capClickedData],
            @"Stick cap idle/active/clicked states must visually differ");
    CGImageRelease(capIdle);
    CGImageRelease(capActive);
    CGImageRelease(capClicked);

    // 7) Cache hit verification & degenerate size safety
    CGImageRef firstA = [SLVirtualGamepadArt copyButtonCGImageForElementKey:kVirtualGamepadElementA size:CGSizeMake(48, 48) scale:3.0 pressed:NO swapABXY:NO];
    CGImageRef secondA = [SLVirtualGamepadArt copyButtonCGImageForElementKey:kVirtualGamepadElementA size:CGSizeMake(48, 48) scale:3.0 pressed:NO swapABXY:NO];
    Require(firstA != NULL && firstA == secondA, @"Repeated identical requests must hit image cache");
    CGImageRelease(firstA);
    CGImageRelease(secondA);

    Require([SLVirtualGamepadArt copyButtonCGImageForElementKey:kVirtualGamepadElementA size:CGSizeZero scale:2.0 pressed:NO swapABXY:NO] == NULL,
            @"Zero size must safely return NULL");
    Require([SLVirtualGamepadArt copyDpadCGImageForSize:CGSizeMake(-10, 50) scale:2.0 directionMask:SLDpadDirectionUp] == NULL,
            @"Negative size must safely return NULL");
    Require([SLVirtualGamepadArt copyAnalogStickBaseCGImageForSize:CGSizeMake(NAN, 80) scale:2.0 state:SLAnalogStickVisualStateIdle] == NULL,
            @"NaN size must safely return NULL");

    [SLVirtualGamepadArt clearCache];
    puts("PASS: TestVirtualGamepadArtRenderer");
}

static void TestRadialControlHubGeometry(void) {
    const CGFloat deadzone = kSLRadialMenuDeadzoneRadius; // 30pt
    const CGFloat maxReach = kSLRadialMenuMaxReachRadius; // 229pt
    const NSInteger slots = SLStreamRadialSlotCount;      // 6

    // 1) All 6 exact clockwise slot center angles starting from top (-90 deg)
    const double slotAnglesDeg[6] = { -90.0, -30.0, 30.0, 90.0, 150.0, -150.0 };
    for (NSInteger i = 0; i < slots; i++) {
        double rad = slotAnglesDeg[i] * M_PI / 180.0;
        CGVector v = CGVectorMake((CGFloat)(80.0 * cos(rad)), (CGFloat)(80.0 * sin(rad)));
        NSInteger idx = SLRadialMenuSlotIndexForVector(v, deadzone, maxReach, slots);
        Require(idx == i, [NSString stringWithFormat:@"Angle %.0f deg must map to slot %ld (got %ld)",
                           slotAnglesDeg[i], (long)i, (long)idx]);

        // Also test +/- 25 deg within each 60-deg sector
        double radMinus = (slotAnglesDeg[i] - 25.0) * M_PI / 180.0;
        double radPlus  = (slotAnglesDeg[i] + 25.0) * M_PI / 180.0;
        Require(SLRadialMenuSlotIndexForVector(CGVectorMake((CGFloat)(90.0 * cos(radMinus)), (CGFloat)(90.0 * sin(radMinus))),
                                               deadzone, maxReach, slots) == i,
                [NSString stringWithFormat:@"Angle %.0f - 25 deg must stay in slot %ld", slotAnglesDeg[i], (long)i]);
        Require(SLRadialMenuSlotIndexForVector(CGVectorMake((CGFloat)(90.0 * cos(radPlus)), (CGFloat)(90.0 * sin(radPlus))),
                                               deadzone, maxReach, slots) == i,
                [NSString stringWithFormat:@"Angle %.0f + 25 deg must stay in slot %ld", slotAnglesDeg[i], (long)i]);
    }

    // 2) Wrap-around across +/-180 deg (pure left boundary between Controls (+150) and Mic (-150))
    Require(SLRadialMenuSlotIndexForVector(CGVectorMake(-80.0, 4.0), deadzone, maxReach, slots) == SLStreamRadialSlotControls,
            @"Slightly below pure left (+177 deg) must map to Controls (slot 4)");
    Require(SLRadialMenuSlotIndexForVector(CGVectorMake(-80.0, -4.0), deadzone, maxReach, slots) == SLStreamRadialSlotMic,
            @"Slightly above pure left (-177 deg) must map to Mic (slot 5)");
    Require(SLRadialMenuSlotIndexForVector(CGVectorMake(-4.0, -80.0), deadzone, maxReach, slots) == SLStreamRadialSlotKeyboard,
            @"Slightly left of top (-93 deg) must wrap cleanly into Keyboard (slot 0)");
    Require(SLRadialMenuSlotIndexForVector(CGVectorMake(4.0, -80.0), deadzone, maxReach, slots) == SLStreamRadialSlotKeyboard,
            @"Slightly right of top (-87 deg) must map to Keyboard (slot 0)");

    // 3) Center deadzone (< 30pt) and max reach (> 229pt)
    Require(SLRadialMenuSlotIndexForVector(CGVectorMake(0.0, 0.0), deadzone, maxReach, slots) == -1,
            @"Zero vector must be inside center deadzone");
    Require(SLRadialMenuSlotIndexForVector(CGVectorMake(0.0, -29.9), deadzone, maxReach, slots) == -1,
            @"29.9pt must stay inside 30pt deadzone");
    Require(SLRadialMenuSlotIndexForVector(CGVectorMake(0.0, -30.0), deadzone, maxReach, slots) == SLStreamRadialSlotKeyboard,
            @"30.0pt at top must trigger Keyboard");
    Require(SLRadialMenuSlotIndexForVector(CGVectorMake(0.0, maxReach), deadzone, maxReach, slots) == SLStreamRadialSlotDisconnect,
            @"maxReach at bottom must stay within max reach and trigger Disconnect");
    Require(SLRadialMenuSlotIndexForVector(CGVectorMake(0.0, maxReach + 0.1), deadzone, maxReach, slots) == -1,
            @"Beyond max reach must return -1");
    Require(SLRadialMenuSlotIndexForVector(CGVectorMake(300.0, 0.0), deadzone, 0.0, slots) != -1,
            @"maxReachRadius <= 0 disables outer reach cap");
    Require(SLRadialMenuSlotIndexForVector(CGVectorMake(NAN, 50.0), deadzone, maxReach, slots) == -1,
            @"NaN delta must safely return -1");
    Require(SLRadialMenuSlotIndexForVector(CGVectorMake(0.0, -80.0), deadzone, maxReach, 0) == -1,
            @"Zero slotCount must safely return -1");

    // 4) Edge clamping in normal iPhone portrait/landscape bounds
    const CGFloat wheelRadius = kSLRadialMenuDefaultOuterDiameter * 0.5; // 119pt
    const CGFloat margin = kSLRadialMenuDefaultMargin;                   // 14pt
    const CGFloat extent = wheelRadius + margin;                         // 133pt

    CGRect portraitSafe = CGRectMake(0.0, 59.0, 393.0, 759.0);
    // Right edge snapped near top -> glides inward & down cleanly
    CGPoint rightTop = SLRadialMenuClampCenter(CGPointMake(371.0, 90.0), portraitSafe, wheelRadius, margin);
    Require(NearEqual(rightTop.x, CGRectGetMaxX(portraitSafe) - extent, 0.01) &&
            NearEqual(rightTop.y, CGRectGetMinY(portraitSafe) + extent, 0.01),
            @"Top-right edge anchor must glide inward by wheelRadius + margin");
    // Left edge snapped near bottom -> glides inward & up cleanly
    CGPoint leftBottom = SLRadialMenuClampCenter(CGPointMake(22.0, 800.0), portraitSafe, wheelRadius, margin);
    Require(NearEqual(leftBottom.x, CGRectGetMinX(portraitSafe) + extent, 0.01) &&
            NearEqual(leftBottom.y, CGRectGetMaxY(portraitSafe) - extent, 0.01),
            @"Bottom-left edge anchor must glide inward by wheelRadius + margin");
    // Interior anchor remains untouched
    CGPoint interior = SLRadialMenuClampCenter(CGPointMake(200.0, 400.0), portraitSafe, wheelRadius, margin);
    Require(NearEqual(interior.x, 200.0, 0.01) && NearEqual(interior.y, 400.0, 0.01),
            @"Interior anchor must stay unchanged");

    // 5) Compact iPhone Duo hinged split bounds (lower operations area)
    CGRect duoSplitBounds = CGRectMake(0.0, 440.0, 393.0, 260.0);
    CGFloat compactRadius = 94.0; // 188pt diameter
    CGPoint duoRight = SLRadialMenuClampCenter(CGPointMake(371.0, 470.0), duoSplitBounds, compactRadius, margin);
    Require(NearEqual(duoRight.x, CGRectGetMaxX(duoSplitBounds) - (compactRadius + margin), 0.01),
            @"iPhone Duo split X must clamp inward inside right edge");
    Require(duoRight.y - compactRadius >= CGRectGetMinY(duoSplitBounds) + margin - 0.01 &&
            duoRight.y + compactRadius <= CGRectGetMaxY(duoSplitBounds) - margin + 0.01,
            @"iPhone Duo split Y must keep full wheel inside hinged operations bounds");

    // Ultra-tight split pane narrower than 2*(radius + margin) centers along constrained axis
    CGRect ultraTightSplit = CGRectMake(0.0, 500.0, 393.0, 220.0);
    CGPoint tightClamped = SLRadialMenuClampCenter(CGPointMake(380.0, 510.0), ultraTightSplit, wheelRadius, margin);
    Require(NearEqual(tightClamped.x, CGRectGetMaxX(ultraTightSplit) - extent, 0.01) &&
            NearEqual(tightClamped.y, CGRectGetMidY(ultraTightSplit), 0.01),
            @"When height <= 2*(wheelRadius + margin), Y must center cleanly at midY");

    // Degenerate bounds return anchor safely
    CGPoint emptyResult = SLRadialMenuClampCenter(CGPointMake(50.0, 60.0), CGRectZero, wheelRadius, margin);
    Require(NearEqual(emptyResult.x, 50.0, 0.01) && NearEqual(emptyResult.y, 60.0, 0.01),
            @"Empty bounds must return anchor safely");

    // 6) Dual-Ring Clamping (SLRadialMenuClampCenterForDualRing)
    const CGFloat outerReach = kSLRadialMenuOuterOrbitRadius + kSLRadialMenuOuterSatelliteHalfExtent; // 177pt
    const CGFloat dualExtent = outerReach + margin; // 191pt
    CGPoint dualRightTop = SLRadialMenuClampCenterForDualRing(CGPointMake(371.0, 90.0), portraitSafe, wheelRadius, outerReach, margin);
    Require(NearEqual(dualRightTop.x, CGRectGetMaxX(portraitSafe) - dualExtent, 0.01) &&
            NearEqual(dualRightTop.y, CGRectGetMinY(portraitSafe) + dualExtent, 0.01),
            @"Dual-ring clamp must inset by outerArcReach + margin so expanded outer satellites stay on-screen");

    // Tight iPhone Duo hinged operations area (393x260): height < 2 * dualExtent centers Y cleanly while clamping X
    CGPoint dualDuo = SLRadialMenuClampCenterForDualRing(CGPointMake(371.0, 460.0), duoSplitBounds, compactRadius, outerReach, margin);
    Require(NearEqual(dualDuo.x, CGRectGetMaxX(duoSplitBounds) - dualExtent, 0.01) &&
            NearEqual(dualDuo.y, CGRectGetMidY(duoSplitBounds), 0.01),
            @"Dual-ring clamp on tight iPhone Duo split must center Y and clamp X inward");

    // 7) Outer Satellite Arc Angles (SLRadialMenuOuterSlotAngles) - symmetric & bounds-aware edge shift
    CGFloat angles4[4] = {0};
    CGFloat displayCenterAngle = (CGFloat)(30.0 * M_PI / 180.0);
    CGFloat spacing30 = (CGFloat)(30.0 * M_PI / 180.0);
    NSInteger written4 = SLRadialMenuOuterSlotAngles(displayCenterAngle, 4, spacing30,
                                                     CGPointMake(500.0, 400.0),
                                                     kSLRadialMenuOuterOrbitRadius,
                                                     kSLRadialMenuOuterSatelliteHalfExtent,
                                                     CGRectMake(0.0, 0.0, 1000.0, 800.0),
                                                     margin,
                                                     angles4);
    Require(written4 == 4, @"Expected 4 outer angles for Display slot");
    // Symmetric fan around +30 deg with 30 deg spacing: -15, +15, +45, +75 deg
    const double expectedDeg4[4] = { -15.0, 15.0, 45.0, 75.0 };
    for (int i = 0; i < 4; i++) {
        Require(NearEqual(angles4[i], (CGFloat)(expectedDeg4[i] * M_PI / 180.0), 1e-4),
                [NSString stringWithFormat:@"Symmetric outer angle %d mismatch", i]);
    }

    // Tight vertical bounds near bottom edge: Display (+30 deg) outer arc must shift upward so NO satellite clips!
    CGRect tightBottomBounds = CGRectMake(0.0, 0.0, 420.0, 320.0);
    CGPoint nearBottomCenter = CGPointMake(210.0, 200.0);
    CGFloat shiftedAngles[4] = {0};
    NSInteger writtenShifted = SLRadialMenuOuterSlotAngles(displayCenterAngle, 4, (CGFloat)(28.0 * M_PI / 180.0),
                                                           nearBottomCenter, 120.0, 22.0,
                                                           tightBottomBounds, 10.0, shiftedAngles);
    Require(writtenShifted == 4, @"Shifted outer arc must still produce 4 angles");
    for (int i = 0; i < 4; i++) {
        CGFloat sx = nearBottomCenter.x + 120.0 * cos(shiftedAngles[i]);
        CGFloat sy = nearBottomCenter.y + 120.0 * sin(shiftedAngles[i]);
        Require(sx >= CGRectGetMinX(tightBottomBounds) + 31.9 &&
                sx <= CGRectGetMaxX(tightBottomBounds) - 31.9 &&
                sy >= CGRectGetMinY(tightBottomBounds) + 31.9 &&
                sy <= CGRectGetMaxY(tightBottomBounds) - 31.9,
                @"Edge-shifted outer satellite must stay strictly inside safe bounds with zero clipping");
    }
    Require(SLRadialMenuOuterSlotAngles(0.0, 0, spacing30, CGPointZero, kSLRadialMenuOuterOrbitRadius, kSLRadialMenuOuterSatelliteHalfExtent, CGRectNull, 14.0, angles4) == 0,
            @"Zero count must return 0 angles");
    Require(SLRadialMenuOuterSlotAngles(0.0, 3, spacing30, CGPointZero, kSLRadialMenuOuterOrbitRadius, kSLRadialMenuOuterSatelliteHalfExtent, CGRectNull, 14.0, NULL) == 0,
            @"NULL buffer must return 0 angles");

    // 8) Outer Satellite Hit-Testing (SLRadialMenuOuterSlotIndexForPoint)
    CGPoint wheelCenter = CGPointMake(200.0, 400.0);
    CGFloat boundary = kSLRadialMenuInnerOuterBoundaryRadius; // 119pt
    CGFloat outerOrbit = kSLRadialMenuOuterOrbitRadius;        // 151pt
    CGFloat maxAngular = (CGFloat)(26.0 * M_PI / 180.0);
    for (int i = 0; i < 4; i++) {
        CGPoint exactPt = CGPointMake(wheelCenter.x + outerOrbit * cos(angles4[i]),
                                      wheelCenter.y + outerOrbit * sin(angles4[i]));
        NSInteger hit = SLRadialMenuOuterSlotIndexForPoint(exactPt, wheelCenter, angles4, 4, outerOrbit, boundary, maxReach, maxAngular);
        Require(hit == i, [NSString stringWithFormat:@"Exact outer satellite point %d must hit index %d (got %ld)", i, i, (long)hit]);
    }
    // Inside inner ring (< 119pt) must return -1
    CGPoint innerPt = CGPointMake(wheelCenter.x + 90.0 * cos(angles4[1]), wheelCenter.y + 90.0 * sin(angles4[1]));
    Require(SLRadialMenuOuterSlotIndexForPoint(innerPt, wheelCenter, angles4, 4, outerOrbit, boundary, maxReach, maxAngular) == -1,
            @"Point inside inner boundary must not hit outer satellite");
    // Beyond maxReach (> 229pt) must return -1
    CGPoint tooFarPt = CGPointMake(wheelCenter.x + 235.0 * cos(angles4[1]), wheelCenter.y + 235.0 * sin(angles4[1]));
    Require(SLRadialMenuOuterSlotIndexForPoint(tooFarPt, wheelCenter, angles4, 4, outerOrbit, boundary, maxReach, maxAngular) == -1,
            @"Point beyond outer max reach must return -1");
    // Opposite side of wheel (far from angular span) must return -1
    CGPoint oppositePt = CGPointMake(wheelCenter.x - outerOrbit, wheelCenter.y);
    Require(SLRadialMenuOuterSlotIndexForPoint(oppositePt, wheelCenter, angles4, 4, outerOrbit, boundary, maxReach, maxAngular) == -1,
            @"Point outside active outer arc angular span must return -1");
    // Wrap-around across +/-180 deg (Controls +150 deg outer arc spanning into -168 deg)
    CGFloat wrapAngles[4] = {0};
    SLRadialMenuOuterSlotAngles((CGFloat)(150.0 * M_PI / 180.0), 4, (CGFloat)(28.0 * M_PI / 180.0),
                                wheelCenter, outerOrbit, 26.0, CGRectNull, 0.0, wrapAngles);
    // Satellite 3 is at 150 + 42 = +192 deg = -168 deg
    double testRad = -168.0 * M_PI / 180.0;
    CGPoint wrapPt = CGPointMake(wheelCenter.x + outerOrbit * cos(testRad), wheelCenter.y + outerOrbit * sin(testRad));
    Require(SLRadialMenuOuterSlotIndexForPoint(wrapPt, wheelCenter, wrapAngles, 4, outerOrbit, boundary, maxReach, maxAngular) == 3,
            @"Outer satellite hit-testing must wrap cleanly across +/-180 deg");
    Require(SLRadialMenuOuterSlotIndexForPoint(CGPointMake(NAN, 400.0), wheelCenter, angles4, 4, outerOrbit, boundary, maxReach, maxAngular) == -1,
            @"NaN point must safely return -1");

    // 9) Golden-symmetry 238pt inner disc outer + inner ring clearances (static 1.0x, expanded 1.06x, hover 1.15x)
    Require(NearEqual(kSLRadialMenuDefaultOuterDiameter, 238.0, 1e-4) &&
            NearEqual(kSLRadialMenuOuterOrbitRadius, 151.0, 1e-4) &&
            NearEqual(kSLRadialMenuInnerOuterBoundaryRadius, 119.0, 1e-4) &&
            NearEqual(kSLRadialMenuMaxReachRadius, 229.0, 1e-4),
            @"Dual-ring nominal constants must match golden-symmetry 238pt geometry");
    const CGFloat discR = kSLRadialMenuDefaultOuterDiameter * 0.5; // 119.0pt
    const CGFloat arcInnerR = discR - 2.0 - 1.5;                   // 115.5pt (arcCenter 117pt, lineWidth 3pt)
    const CGFloat innerRingR = discR * 0.275;                      // 32.725pt (10.725pt halo around 44pt hub)
    const CGFloat innerOrbit = 75.0;
    const CGFloat slotH = 57.0;
    const CGFloat iconR = 21.0;
    const CGFloat relIconCy = iconR - slotH * 0.5;
    const CGFloat relLabelTop = 43.0 - slotH * 0.5;
    const CGFloat relLabelBot = slotH - slotH * 0.5;
    // Upper-bound English label widths at 10.5pt Medium (CoreText measured + ~1pt buffer)
    const CGFloat labelWidths[6] = { 50.0, 50.0, 39.0, 59.0, 45.0, 20.0 };
    const CGFloat hoverScales[3] = { 1.0, 1.06, 1.15 };
    const CGFloat minOuterArcClearances[3] = { 5.5, 3.5, 0.5 };
    const CGFloat minInnerIconClearances[3] = { 13.0, 11.0, 9.0 };
    const CGFloat minInnerLabelClearances[3] = { 8.0, 6.0, 3.5 };
    for (int sIdx = 0; sIdx < 3; sIdx++) {
        CGFloat s = hoverScales[sIdx];
        for (int i = 0; i < 6; i++) {
            double rad = slotAnglesDeg[i] * M_PI / 180.0;
            double cx = innerOrbit * cos(rad);
            double cy = innerOrbit * sin(rad);
            double halfW = labelWidths[i] * 0.5 * s;
            double y0 = relLabelTop * s;
            double y1 = relLabelBot * s;
            double x0 = -halfW;
            double x1 = halfW;
            double maxCornerR = 0.0;
            maxCornerR = fmax(maxCornerR, hypot(cx + x0, cy + y0));
            maxCornerR = fmax(maxCornerR, hypot(cx + x1, cy + y0));
            maxCornerR = fmax(maxCornerR, hypot(cx + x0, cy + y1));
            maxCornerR = fmax(maxCornerR, hypot(cx + x1, cy + y1));
            CGFloat outerClearance = arcInnerR - (CGFloat)maxCornerR;
            Require(outerClearance >= minOuterArcClearances[sIdx],
                    [NSString stringWithFormat:@"Slot %d at scale %.2f label corner must clear active arc inner edge by >= %.1fpt (got %.2fpt)",
                     i, s, minOuterArcClearances[sIdx], outerClearance]);

            double iconCenterR = hypot(cx, cy + relIconCy * s);
            CGFloat innerIconClearance = (CGFloat)(iconCenterR - iconR * s) - innerRingR;
            Require(innerIconClearance >= minInnerIconClearances[sIdx],
                    [NSString stringWithFormat:@"Slot %d at scale %.2f icon circle must clear inner ring by >= %.1fpt (got %.2fpt)",
                     i, s, minInnerIconClearances[sIdx], innerIconClearance]);

            double closestX = fmax(cx + x0, fmin(0.0, cx + x1));
            double closestY = fmax(cy + y0, fmin(0.0, cy + y1));
            CGFloat innerLabelClearance = (CGFloat)hypot(closestX, closestY) - innerRingR;
            Require(innerLabelClearance >= minInnerLabelClearances[sIdx],
                    [NSString stringWithFormat:@"Slot %d at scale %.2f label must clear inner ring by >= %.1fpt (got %.2fpt)",
                     i, s, minInnerLabelClearances[sIdx], innerLabelClearance]);
        }
    }

    puts("PASS: TestRadialControlHubGeometry");
}

static void TestGravityOrientationMathAndPrefs(void) {
    // 1) Upright portrait (gravity along -Y)
    Require(SLGravityTargetOrientationForAcceleration(0.0, -0.98, 0.10, UIInterfaceOrientationLandscapeRight) == UIInterfaceOrientationPortrait,
            @"Upright portrait vector (0, -0.98, 0.10) must resolve to Portrait");

    // 2) LandscapeRight (device turned 90 deg CCW: top/camera left, home bar right -> gravity along -X)
    Require(SLGravityTargetOrientationForAcceleration(-0.96, 0.05, 0.12, UIInterfaceOrientationPortrait) == UIInterfaceOrientationLandscapeRight,
            @"Gravity along -X must resolve to UIInterfaceOrientationLandscapeRight");

    // 3) LandscapeLeft (device turned 90 deg CW: top/camera right, home bar left -> gravity along +X)
    Require(SLGravityTargetOrientationForAcceleration(0.96, -0.05, 0.10, UIInterfaceOrientationPortrait) == UIInterfaceOrientationLandscapeLeft,
            @"Gravity along +X must resolve to UIInterfaceOrientationLandscapeLeft");

    // 4) Flat-on-table / lying-face-up deadzone (|z| > 0.75) locks current orientation
    Require(SLGravityTargetOrientationForAcceleration(-0.70, 0.0, -0.76, UIInterfaceOrientationPortrait) == UIInterfaceOrientationPortrait,
            @"Face-up flat (z = -0.76) must preserve current Portrait orientation");
    Require(SLGravityTargetOrientationForAcceleration(0.0, -0.70, 0.80, UIInterfaceOrientationLandscapeRight) == UIInterfaceOrientationLandscapeRight,
            @"Face-down flat (z = +0.80) must preserve current LandscapeRight orientation");
    Require(SLGravityTargetOrientationForAcceleration(0.0, 0.0, -1.0, UIInterfaceOrientationLandscapeLeft) == UIInterfaceOrientationLandscapeLeft,
            @"Pure flat-on-table (0, 0, -1) must preserve current LandscapeLeft orientation");

    // 5) Diagonal / hysteresis deadzone holds current orientation cleanly without flipping
    Require(SLGravityTargetOrientationForAcceleration(-0.55, -0.55, 0.0, UIInterfaceOrientationPortrait) == UIInterfaceOrientationPortrait,
            @"45-deg diagonal (-0.55, -0.55, 0) must keep Portrait via hysteresis");
    Require(SLGravityTargetOrientationForAcceleration(-0.55, -0.55, 0.0, UIInterfaceOrientationLandscapeRight) == UIInterfaceOrientationLandscapeRight,
            @"45-deg diagonal (-0.55, -0.55, 0) must keep LandscapeRight via hysteresis");
    Require(SLGravityTargetOrientationForAcceleration(-0.72, -0.50, 0.0, UIInterfaceOrientationPortrait) == UIInterfaceOrientationPortrait,
            @"Secondary axis >= 0.45 must stay in hysteresis deadzone");
    Require(SLGravityTargetOrientationForAcceleration(0.50, -0.72, 0.0, UIInterfaceOrientationLandscapeLeft) == UIInterfaceOrientationLandscapeLeft,
            @"Portrait with |x| >= 0.45 must stay in hysteresis deadzone");

    // 6) Upside-down portrait is ignored (preserves current orientation on notched iPhones)
    Require(SLGravityTargetOrientationForAcceleration(0.0, 0.98, 0.05, UIInterfaceOrientationLandscapeRight) == UIInterfaceOrientationLandscapeRight,
            @"Upside-down portrait (0, +0.98, 0.05) must preserve current orientation");

    // 7) Non-finite input safely preserves current orientation
    Require(SLGravityTargetOrientationForAcceleration(NAN, -1.0, 0.0, UIInterfaceOrientationLandscapeLeft) == UIInterfaceOrientationLandscapeLeft,
            @"NaN acceleration must preserve current orientation");

    // 8) NSUserDefaults preference defaults to YES and persists cleanly
    NSString *suite = [NSString stringWithFormat:@"SideLantern.GravityTest.%@", NSUUID.UUID.UUIDString];
    NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:suite];
    Require(SLGravityAutoRotateLoadPreference(defaults) == YES, @"Gravity auto-rotate preference must default to YES");
    SLGravityAutoRotateSavePreference(NO, defaults);
    Require(SLGravityAutoRotateLoadPreference(defaults) == NO, @"Gravity auto-rotate preference must persist NO");
    SLGravityAutoRotateSavePreference(YES, defaults);
    Require(SLGravityAutoRotateLoadPreference(defaults) == YES, @"Gravity auto-rotate preference must persist YES");
    [defaults removePersistentDomainForName:suite];

    puts("PASS: TestGravityOrientationMathAndPrefs");
}

int main(void) {
    @autoreleasepool {
        TestJSONRoundTripAndBackwardCompat();
        TestTokensDisplayNamesAndHideSources();
        TestChordModeWithModifierLeadAndQuickTap();
        TestSequenceModeRepeatInterruptAndCancelAll();
        TestRefCountedMergingWithNativeButtons();
        TestCustomPresetsAndMacroPreservation();
        TestPresetFileExportImportAndMinOpacity();
        TestVirtualGamepadArtRenderer();
        TestRadialControlHubGeometry();
        TestGravityOrientationMathAndPrefs();
        puts("ALL GAMEPAD MACRO CHECKS PASSED");
    }
    return 0;
}
