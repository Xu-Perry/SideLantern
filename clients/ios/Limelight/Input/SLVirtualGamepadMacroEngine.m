//
//  SLVirtualGamepadMacroEngine.m
//  Moonlight
//

#import "SLVirtualGamepadMacroEngine.h"

const NSInteger kSLChordMinPrimaryHoldMs = 60;

#pragma mark - SLGCDMacroTimerScheduler

@implementation SLGCDMacroTimerScheduler {
    dispatch_queue_t _queue;
    SLMacroTimerToken _nextToken;
    NSMutableDictionary<NSNumber *, dispatch_source_t> *_timers;
}

- (instancetype)init {
    return [self initWithQueue:dispatch_get_main_queue()];
}

- (instancetype)initWithQueue:(dispatch_queue_t)queue {
    self = [super init];
    if (self) {
        _queue = queue ?: dispatch_get_main_queue();
        _nextToken = 1;
        _timers = [NSMutableDictionary dictionary];
    }
    return self;
}

- (void)dealloc {
    [self cancelAllTimers];
}

- (int64_t)nowMilliseconds {
    return (int64_t)(NSProcessInfo.processInfo.systemUptime * 1000.0);
}

- (SLMacroTimerToken)scheduleAfterMilliseconds:(NSInteger)delayMs block:(dispatch_block_t)block {
    if (block == nil) {
        return 0;
    }
    NSInteger clampedDelay = MAX(0, delayMs);
    SLMacroTimerToken token = _nextToken++;
    if (token == 0) {
        token = _nextToken++;
    }
    NSNumber *key = @(token);

    dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, _queue);
    dispatch_time_t start = dispatch_time(DISPATCH_TIME_NOW, (int64_t)clampedDelay * (int64_t)NSEC_PER_MSEC);
    dispatch_source_set_timer(timer, start, DISPATCH_TIME_FOREVER, 1 * NSEC_PER_MSEC);

    __weak typeof(self) weakSelf = self;
    dispatch_block_t blockCopy = [block copy];
    dispatch_source_set_event_handler(timer, ^{
        SLGCDMacroTimerScheduler *strongSelf = weakSelf;
        if (strongSelf == nil) {
            dispatch_source_cancel(timer);
            return;
        }
        if (strongSelf->_timers[key] == nil) {
            dispatch_source_cancel(timer);
            return;
        }
        [strongSelf->_timers removeObjectForKey:key];
        dispatch_source_cancel(timer);
        blockCopy();
    });

    _timers[key] = timer;
    dispatch_resume(timer);
    return token;
}

- (void)cancelTimer:(SLMacroTimerToken)token {
    if (token == 0) return;
    NSNumber *key = @(token);
    dispatch_source_t timer = _timers[key];
    if (timer != nil) {
        [_timers removeObjectForKey:key];
        dispatch_source_cancel(timer);
    }
}

- (void)cancelAllTimers {
    NSArray<dispatch_source_t> *allTimers = _timers.allValues;
    [_timers removeAllObjects];
    for (dispatch_source_t timer in allTimers) {
        dispatch_source_cancel(timer);
    }
}

@end

#pragma mark - Active Macro Runtime Records

typedef NS_ENUM(NSInteger, SLSequencePhase) {
    SLSequencePhasePressingModifiers = 0,
    SLSequencePhaseHolding = 1,
    SLSequencePhaseReleasingModifiers = 2,
    SLSequencePhaseDelayAfter = 3,
};

@interface SLActiveChordExecution : NSObject
@property (nonatomic, copy) NSString *macroId;
@property (nonatomic, copy) NSArray<NSString *> *modifiers;
@property (nonatomic, copy) NSArray<NSString *> *primaries;
@property (nonatomic) NSInteger modifierLeadMs;
@property (nonatomic) BOOL primariesPressed;
@property (nonatomic) int64_t primariesPressedAtMs;
@property (nonatomic) BOOL releasePending;
@property (nonatomic) BOOL inModifierReleaseTail;
@property (nonatomic) SLMacroTimerToken pendingTimer;
@property (nonatomic, strong) NSMutableSet<NSString *> *heldTokens;
@end

@implementation SLActiveChordExecution
- (instancetype)init {
    self = [super init];
    if (self) {
        _heldTokens = [NSMutableSet set];
    }
    return self;
}
@end

@interface SLActiveSequenceExecution : NSObject
@property (nonatomic, copy) NSString *macroId;
@property (nonatomic, copy) NSArray<VirtualGamepadMacroStep *> *steps;
@property (nonatomic) NSInteger modifierLeadMs;
@property (nonatomic) BOOL repeatWhileHeld;
@property (nonatomic) BOOL isHeld;
@property (nonatomic) NSUInteger stepIndex;
@property (nonatomic) SLSequencePhase phase;
@property (nonatomic) SLMacroTimerToken pendingTimer;
@property (nonatomic, strong) NSMutableSet<NSString *> *heldTokens;
@property (nonatomic, copy) NSArray<NSString *> *currentModifiers;
@property (nonatomic, copy) NSArray<NSString *> *currentPrimaries;
@property (nonatomic) NSInteger currentLeadMs;
@end

@implementation SLActiveSequenceExecution
- (instancetype)init {
    self = [super init];
    if (self) {
        _heldTokens = [NSMutableSet set];
    }
    return self;
}
@end

#pragma mark - SLVirtualGamepadMacroEngine

@implementation SLVirtualGamepadMacroEngine {
    id<SLMacroTimerScheduler> _scheduler;
    NSMutableDictionary<NSString *, NSNumber *> *_macroRefCounts;
    NSMutableDictionary<NSString *, SLActiveChordExecution *> *_activeChords;
    NSMutableDictionary<NSString *, SLActiveSequenceExecution *> *_activeSequences;

    uint32_t _nativeButtonFlags;
    uint8_t _nativeLeftTrigger;
    uint8_t _nativeRightTrigger;

    uint32_t _macroButtonFlags;
    uint8_t _macroLeftTrigger;
    uint8_t _macroRightTrigger;

    SLGamepadOutputState _lastEmittedState;
    BOOL _hasEmittedState;
    NSInteger _batchDepth;
    BOOL _needsEmitAfterBatch;
}

+ (uint32_t)buttonFlagForToken:(NSString *)token swapABXY:(BOOL)swapABXY {
    if (![token isKindOfClass:NSString.class]) {
        return SLGamepadButtonNone;
    }
    if ([token isEqualToString:kVirtualGamepadTokenA]) return swapABXY ? SLGamepadButtonB : SLGamepadButtonA;
    if ([token isEqualToString:kVirtualGamepadTokenB]) return swapABXY ? SLGamepadButtonA : SLGamepadButtonB;
    if ([token isEqualToString:kVirtualGamepadTokenX]) return swapABXY ? SLGamepadButtonY : SLGamepadButtonX;
    if ([token isEqualToString:kVirtualGamepadTokenY]) return swapABXY ? SLGamepadButtonX : SLGamepadButtonY;
    if ([token isEqualToString:kVirtualGamepadTokenL1]) return SLGamepadButtonLB;
    if ([token isEqualToString:kVirtualGamepadTokenR1]) return SLGamepadButtonRB;
    if ([token isEqualToString:kVirtualGamepadTokenL3]) return SLGamepadButtonLSClick;
    if ([token isEqualToString:kVirtualGamepadTokenR3]) return SLGamepadButtonRSClick;
    if ([token isEqualToString:kVirtualGamepadTokenStart]) return SLGamepadButtonPlay;
    if ([token isEqualToString:kVirtualGamepadTokenSelect]) return SLGamepadButtonBack;
    if ([token isEqualToString:kVirtualGamepadTokenGuide]) return SLGamepadButtonSpecial;
    if ([token isEqualToString:kVirtualGamepadTokenDpadUp]) return SLGamepadButtonUp;
    if ([token isEqualToString:kVirtualGamepadTokenDpadDown]) return SLGamepadButtonDown;
    if ([token isEqualToString:kVirtualGamepadTokenDpadLeft]) return SLGamepadButtonLeft;
    if ([token isEqualToString:kVirtualGamepadTokenDpadRight]) return SLGamepadButtonRight;
    return SLGamepadButtonNone;
}

- (instancetype)init {
    return [self initWithScheduler:[[SLGCDMacroTimerScheduler alloc] init]];
}

- (instancetype)initWithScheduler:(id<SLMacroTimerScheduler>)scheduler {
    self = [super init];
    if (self) {
        _scheduler = scheduler ?: [[SLGCDMacroTimerScheduler alloc] init];
        _macroRefCounts = [NSMutableDictionary dictionary];
        _activeChords = [NSMutableDictionary dictionary];
        _activeSequences = [NSMutableDictionary dictionary];
        _lastEmittedState = (SLGamepadOutputState){0, 0, 0};
        _hasEmittedState = YES;
    }
    return self;
}

- (void)dealloc {
    [_scheduler cancelAllTimers];
}

#pragma mark - Partition & State Helpers

static void PartitionTokens(NSArray<NSString *> *tokens,
                            NSMutableArray<NSString *> *modifiersOut,
                            NSMutableArray<NSString *> *primariesOut) {
    for (NSString *token in tokens) {
        if (![VirtualGamepadLayout isValidCanonicalToken:token]) {
            continue;
        }
        if ([VirtualGamepadLayout isModifierToken:token]) {
            [modifiersOut addObject:token];
        } else {
            [primariesOut addObject:token];
        }
    }
}

- (SLGamepadOutputState)effectiveState {
    SLGamepadOutputState state;
    state.buttonFlags = _nativeButtonFlags | _macroButtonFlags;
    state.leftTrigger = MAX(_nativeLeftTrigger, _macroLeftTrigger);
    state.rightTrigger = MAX(_nativeRightTrigger, _macroRightTrigger);
    return state;
}

- (uint32_t)nativeButtonFlags { return _nativeButtonFlags; }
- (uint8_t)nativeLeftTrigger { return _nativeLeftTrigger; }
- (uint8_t)nativeRightTrigger { return _nativeRightTrigger; }
- (uint32_t)macroButtonFlags { return _macroButtonFlags; }
- (uint8_t)macroLeftTrigger { return _macroLeftTrigger; }
- (uint8_t)macroRightTrigger { return _macroRightTrigger; }

- (NSSet<NSString *> *)runningMacroIds {
    return [NSSet setWithArray:_activeSequences.allKeys];
}

- (BOOL)isMacroRunning:(NSString *)macroId {
    if (macroId.length == 0) return NO;
    return _activeSequences[macroId] != nil;
}

- (NSInteger)macroRefCountForToken:(NSString *)token {
    if (token.length == 0) return 0;
    return [_macroRefCounts[token] integerValue];
}

- (void)setSwapABXY:(BOOL)swapABXY {
    if (_swapABXY == swapABXY) {
        return;
    }
    _swapABXY = swapABXY;
    [self recomputeMacroStateAndEmit];
}

- (void)beginBatchUpdates {
    _batchDepth++;
}

- (void)endBatchUpdates {
    if (_batchDepth <= 0) {
        _batchDepth = 0;
        return;
    }
    _batchDepth--;
    if (_batchDepth == 0 && _needsEmitAfterBatch) {
        _needsEmitAfterBatch = NO;
        [self emitIfChanged];
    }
}

- (void)emitIfChanged {
    if (_batchDepth > 0) {
        _needsEmitAfterBatch = YES;
        return;
    }
    SLGamepadOutputState current = self.effectiveState;
    if (!_hasEmittedState || !SLGamepadOutputStateEqual(current, _lastEmittedState)) {
        _lastEmittedState = current;
        _hasEmittedState = YES;
        if (self.onOutputStateChanged != nil) {
            self.onOutputStateChanged(current);
        }
    }
}

- (void)recomputeMacroStateAndEmit {
    uint32_t flags = 0;
    uint8_t lt = 0;
    uint8_t rt = 0;
    for (NSString *token in _macroRefCounts) {
        if ([_macroRefCounts[token] integerValue] <= 0) {
            continue;
        }
        if ([token isEqualToString:kVirtualGamepadTokenL2]) {
            lt = 0xFF;
        } else if ([token isEqualToString:kVirtualGamepadTokenR2]) {
            rt = 0xFF;
        } else {
            flags |= [SLVirtualGamepadMacroEngine buttonFlagForToken:token swapABXY:_swapABXY];
        }
    }
    _macroButtonFlags = flags;
    _macroLeftTrigger = lt;
    _macroRightTrigger = rt;
    [self emitIfChanged];
}

- (void)notifyRunningMacrosChanged {
    if (self.onRunningMacrosChanged != nil) {
        self.onRunningMacrosChanged([self runningMacroIds]);
    }
}

- (void)acquireTokens:(NSArray<NSString *> *)tokens intoHeldSet:(NSMutableSet<NSString *> *)heldSet {
    BOOL changed = NO;
    for (NSString *token in tokens) {
        if (![VirtualGamepadLayout isValidCanonicalToken:token] || [heldSet containsObject:token]) {
            continue;
        }
        [heldSet addObject:token];
        NSInteger count = [_macroRefCounts[token] integerValue] + 1;
        _macroRefCounts[token] = @(count);
        changed = YES;
    }
    if (changed) {
        [self recomputeMacroStateAndEmit];
    }
}

- (void)releaseTokens:(NSArray<NSString *> *)tokens fromHeldSet:(NSMutableSet<NSString *> *)heldSet {
    BOOL changed = NO;
    for (NSString *token in tokens) {
        if (![heldSet containsObject:token]) {
            continue;
        }
        [heldSet removeObject:token];
        NSInteger count = [_macroRefCounts[token] integerValue] - 1;
        if (count <= 0) {
            [_macroRefCounts removeObjectForKey:token];
        } else {
            _macroRefCounts[token] = @(count);
        }
        changed = YES;
    }
    if (changed) {
        [self recomputeMacroStateAndEmit];
    }
}

- (void)releaseAllTokensInHeldSet:(NSMutableSet<NSString *> *)heldSet {
    if (heldSet.count == 0) {
        return;
    }
    [self releaseTokens:heldSet.allObjects fromHeldSet:heldSet];
}

#pragma mark - Native Input Merging

- (void)setNativeButtonFlags:(uint32_t)flags {
    uint32_t next = _nativeButtonFlags | flags;
    if (next == _nativeButtonFlags) return;
    _nativeButtonFlags = next;
    [self emitIfChanged];
}

- (void)clearNativeButtonFlags:(uint32_t)flags {
    uint32_t next = _nativeButtonFlags & ~flags;
    if (next == _nativeButtonFlags) return;
    _nativeButtonFlags = next;
    [self emitIfChanged];
}

- (void)setNativeLeftTrigger:(uint8_t)value {
    if (_nativeLeftTrigger == value) return;
    _nativeLeftTrigger = value;
    [self emitIfChanged];
}

- (void)setNativeRightTrigger:(uint8_t)value {
    if (_nativeRightTrigger == value) return;
    _nativeRightTrigger = value;
    [self emitIfChanged];
}

- (void)clearAllNativeInputs {
    if (_nativeButtonFlags == 0 && _nativeLeftTrigger == 0 && _nativeRightTrigger == 0) {
        return;
    }
    _nativeButtonFlags = 0;
    _nativeLeftTrigger = 0;
    _nativeRightTrigger = 0;
    [self emitIfChanged];
}

#pragma mark - Macro Execution Entry Points

- (void)pressMacro:(VirtualGamepadMacroButton *)macro {
    if (macro == nil || macro.macroId.length == 0) {
        return;
    }
    if (macro.mode == VirtualGamepadMacroModeSequence) {
        [self pressSequenceMacro:macro];
    } else {
        [self pressChordMacro:macro];
    }
}

- (void)releaseMacroWithId:(NSString *)macroId {
    if (macroId.length == 0) {
        return;
    }
    SLActiveChordExecution *chord = _activeChords[macroId];
    if (chord != nil) {
        [self releaseChordExecution:chord];
    }
    SLActiveSequenceExecution *seq = _activeSequences[macroId];
    if (seq != nil) {
        [self releaseSequenceExecution:seq];
    }
}

- (void)cancelMacroWithId:(NSString *)macroId {
    if (macroId.length == 0) {
        return;
    }
    SLActiveChordExecution *chord = _activeChords[macroId];
    if (chord != nil) {
        [self cancelChordExecution:chord];
    }
    SLActiveSequenceExecution *seq = _activeSequences[macroId];
    if (seq != nil) {
        [self cancelSequenceExecution:seq notify:YES];
    }
}

- (void)cancelAll {
    BOOL hadRunningSequences = (_activeSequences.count > 0);
    [self beginBatchUpdates];
    [_scheduler cancelAllTimers];

    for (SLActiveChordExecution *chord in _activeChords.allValues) {
        chord.pendingTimer = 0;
        [chord.heldTokens removeAllObjects];
    }
    [_activeChords removeAllObjects];

    for (SLActiveSequenceExecution *seq in _activeSequences.allValues) {
        seq.pendingTimer = 0;
        [seq.heldTokens removeAllObjects];
    }
    [_activeSequences removeAllObjects];

    [_macroRefCounts removeAllObjects];
    [self recomputeMacroStateAndEmit];
    [self endBatchUpdates];

    if (hadRunningSequences) {
        [self notifyRunningMacrosChanged];
    }
}

#pragma mark - Chord Mode

- (void)pressChordMacro:(VirtualGamepadMacroButton *)macro {
    NSArray<NSString *> *inputs = macro.chordInputs;
    if (inputs.count == 0) {
        return;
    }
    NSMutableArray<NSString *> *modifiers = [NSMutableArray array];
    NSMutableArray<NSString *> *primaries = [NSMutableArray array];
    PartitionTokens(inputs, modifiers, primaries);
    if (modifiers.count == 0 && primaries.count == 0) {
        return;
    }

    [self beginBatchUpdates];

    // If a previous execution (e.g. pending modifier release tail) exists for this macro, inspect it
    // before canceling inside the batch. During the modifier-release tail, if every required modifier
    // is already held, skip the redundant modifierLeadMs wait and press primaries immediately with zero flicker.
    SLActiveChordExecution *existing = _activeChords[macro.macroId];
    NSInteger effectiveLeadMs = (modifiers.count > 0 && primaries.count > 0) ? MAX(0, macro.modifierLeadMs) : 0;
    BOOL canSkipModifierLead = NO;
    if (existing != nil && existing.inModifierReleaseTail && effectiveLeadMs > 0) {
        canSkipModifierLead = YES;
        for (NSString *mod in modifiers) {
            if (![existing.heldTokens containsObject:mod] && [self macroRefCountForToken:mod] <= 0) {
                canSkipModifierLead = NO;
                break;
            }
        }
    }
    if (existing != nil) {
        [self cancelChordExecution:existing];
    }

    SLActiveChordExecution *exec = [[SLActiveChordExecution alloc] init];
    exec.macroId = macro.macroId;
    exec.modifiers = [modifiers copy];
    exec.primaries = [primaries copy];
    exec.modifierLeadMs = effectiveLeadMs;
    _activeChords[macro.macroId] = exec;

    if (exec.modifierLeadMs > 0 && !canSkipModifierLead) {
        [self acquireTokens:exec.modifiers intoHeldSet:exec.heldTokens];
        __weak typeof(self) weakSelf = self;
        __weak SLActiveChordExecution *weakExec = exec;
        exec.pendingTimer = [_scheduler scheduleAfterMilliseconds:exec.modifierLeadMs block:^{
            SLVirtualGamepadMacroEngine *strongSelf = weakSelf;
            SLActiveChordExecution *strongExec = weakExec;
            if (strongSelf == nil || strongExec == nil || strongSelf->_activeChords[strongExec.macroId] != strongExec) {
                return;
            }
            strongExec.pendingTimer = 0;
            strongExec.primariesPressed = YES;
            strongExec.primariesPressedAtMs = [strongSelf->_scheduler nowMilliseconds];
            [strongSelf acquireTokens:strongExec.primaries intoHeldSet:strongExec.heldTokens];
            if (strongExec.releasePending) {
                [strongSelf scheduleDeferredChordRelease:strongExec delayMs:kSLChordMinPrimaryHoldMs];
            }
        }];
    } else {
        exec.primariesPressed = YES;
        exec.primariesPressedAtMs = [_scheduler nowMilliseconds];
        NSMutableArray<NSString *> *all = [NSMutableArray arrayWithArray:modifiers];
        [all addObjectsFromArray:primaries];
        [self acquireTokens:all intoHeldSet:exec.heldTokens];
    }

    [self endBatchUpdates];
}

- (void)releaseChordExecution:(SLActiveChordExecution *)exec {
    if (exec.releasePending) {
        return;
    }
    exec.releasePending = YES;

    if (!exec.primariesPressed) {
        // Quick tap (< modifierLeadMs): keep the pending primary press timer alive so primaries
        // still fire and hold for kSLChordMinPrimaryHoldMs before releasing.
        return;
    }

    int64_t nowMs = [_scheduler nowMilliseconds];
    int64_t elapsedMs = MAX((int64_t)0, nowMs - exec.primariesPressedAtMs);
    NSInteger remainingHoldMs = (elapsedMs >= kSLChordMinPrimaryHoldMs)
        ? 0
        : (NSInteger)(kSLChordMinPrimaryHoldMs - elapsedMs);

    if (remainingHoldMs > 0) {
        [self scheduleDeferredChordRelease:exec delayMs:remainingHoldMs];
    } else {
        [self finishChordPrimaryRelease:exec];
    }
}

- (void)scheduleDeferredChordRelease:(SLActiveChordExecution *)exec delayMs:(NSInteger)delayMs {
    if (exec.pendingTimer != 0) {
        [_scheduler cancelTimer:exec.pendingTimer];
        exec.pendingTimer = 0;
    }
    __weak typeof(self) weakSelf = self;
    __weak SLActiveChordExecution *weakExec = exec;
    exec.pendingTimer = [_scheduler scheduleAfterMilliseconds:delayMs block:^{
        SLVirtualGamepadMacroEngine *strongSelf = weakSelf;
        SLActiveChordExecution *strongExec = weakExec;
        if (strongSelf == nil || strongExec == nil || strongSelf->_activeChords[strongExec.macroId] != strongExec) {
            return;
        }
        strongExec.pendingTimer = 0;
        [strongSelf finishChordPrimaryRelease:strongExec];
    }];
}

- (void)finishChordPrimaryRelease:(SLActiveChordExecution *)exec {
    if (_activeChords[exec.macroId] != exec) {
        return;
    }
    if (exec.pendingTimer != 0) {
        [_scheduler cancelTimer:exec.pendingTimer];
        exec.pendingTimer = 0;
    }

    if (exec.modifierLeadMs > 0 && exec.modifiers.count > 0) {
        // Release primaries now, then release modifiers after modifierLeadMs.
        [self releaseTokens:exec.primaries fromHeldSet:exec.heldTokens];
        exec.inModifierReleaseTail = YES;
        __weak typeof(self) weakSelf = self;
        __weak SLActiveChordExecution *weakExec = exec;
        exec.pendingTimer = [_scheduler scheduleAfterMilliseconds:exec.modifierLeadMs block:^{
            SLVirtualGamepadMacroEngine *strongSelf = weakSelf;
            SLActiveChordExecution *strongExec = weakExec;
            if (strongSelf == nil || strongExec == nil || strongSelf->_activeChords[strongExec.macroId] != strongExec) {
                return;
            }
            strongExec.pendingTimer = 0;
            strongExec.inModifierReleaseTail = NO;
            [strongSelf->_activeChords removeObjectForKey:strongExec.macroId];
            [strongSelf releaseAllTokensInHeldSet:strongExec.heldTokens];
        }];
    } else {
        // No modifier-lead: release everything now.
        exec.inModifierReleaseTail = NO;
        [_activeChords removeObjectForKey:exec.macroId];
        [self releaseAllTokensInHeldSet:exec.heldTokens];
    }
}

- (void)cancelChordExecution:(SLActiveChordExecution *)exec {
    exec.inModifierReleaseTail = NO;
    if (exec.pendingTimer != 0) {
        [_scheduler cancelTimer:exec.pendingTimer];
        exec.pendingTimer = 0;
    }
    if (_activeChords[exec.macroId] == exec) {
        [_activeChords removeObjectForKey:exec.macroId];
    }
    [self releaseAllTokensInHeldSet:exec.heldTokens];
}

#pragma mark - Sequence Mode

- (void)pressSequenceMacro:(VirtualGamepadMacroButton *)macro {
    // Re-tap while running -> interrupt and stop cleanly without restarting.
    SLActiveSequenceExecution *existing = _activeSequences[macro.macroId];
    if (existing != nil) {
        [self cancelSequenceExecution:existing notify:YES];
        return;
    }

    NSMutableArray<VirtualGamepadMacroStep *> *validSteps = [NSMutableArray array];
    for (VirtualGamepadMacroStep *step in macro.steps) {
        if (step.inputs.count > 0) {
            [validSteps addObject:[step copy]];
        }
    }
    if (validSteps.count == 0) {
        return;
    }

    SLActiveSequenceExecution *exec = [[SLActiveSequenceExecution alloc] init];
    exec.macroId = macro.macroId;
    exec.steps = [validSteps copy];
    exec.modifierLeadMs = MAX(0, macro.modifierLeadMs);
    exec.repeatWhileHeld = macro.repeatWhileHeld;
    exec.isHeld = YES;
    exec.stepIndex = 0;
    _activeSequences[macro.macroId] = exec;
    [self notifyRunningMacrosChanged];

    [self startCurrentStepForSequence:exec];
}

- (void)startCurrentStepForSequence:(SLActiveSequenceExecution *)exec {
    if (_activeSequences[exec.macroId] != exec || exec.stepIndex >= exec.steps.count) {
        [self finishSequenceExecution:exec];
        return;
    }
    VirtualGamepadMacroStep *step = exec.steps[exec.stepIndex];
    NSMutableArray<NSString *> *modifiers = [NSMutableArray array];
    NSMutableArray<NSString *> *primaries = [NSMutableArray array];
    PartitionTokens(step.inputs, modifiers, primaries);
    exec.currentModifiers = [modifiers copy];
    exec.currentPrimaries = [primaries copy];
    exec.currentLeadMs = (modifiers.count > 0 && primaries.count > 0) ? exec.modifierLeadMs : 0;

    __weak typeof(self) weakSelf = self;
    __weak SLActiveSequenceExecution *weakExec = exec;

    if (exec.currentLeadMs > 0) {
        exec.phase = SLSequencePhasePressingModifiers;
        [self acquireTokens:exec.currentModifiers intoHeldSet:exec.heldTokens];
        exec.pendingTimer = [_scheduler scheduleAfterMilliseconds:exec.currentLeadMs block:^{
            SLVirtualGamepadMacroEngine *strongSelf = weakSelf;
            SLActiveSequenceExecution *strongExec = weakExec;
            if (strongSelf == nil || strongExec == nil || strongSelf->_activeSequences[strongExec.macroId] != strongExec) {
                return;
            }
            strongExec.pendingTimer = 0;
            [strongSelf enterHoldPhaseForSequence:strongExec];
        }];
    } else {
        NSMutableArray<NSString *> *all = [NSMutableArray arrayWithArray:modifiers];
        [all addObjectsFromArray:primaries];
        [self acquireTokens:all intoHeldSet:exec.heldTokens];
        [self scheduleHoldReleaseForSequence:exec];
    }
}

- (void)enterHoldPhaseForSequence:(SLActiveSequenceExecution *)exec {
    if (_activeSequences[exec.macroId] != exec) {
        return;
    }
    [self acquireTokens:exec.currentPrimaries intoHeldSet:exec.heldTokens];
    [self scheduleHoldReleaseForSequence:exec];
}

- (void)scheduleHoldReleaseForSequence:(SLActiveSequenceExecution *)exec {
    if (_activeSequences[exec.macroId] != exec || exec.stepIndex >= exec.steps.count) {
        return;
    }
    VirtualGamepadMacroStep *step = exec.steps[exec.stepIndex];
    exec.phase = SLSequencePhaseHolding;

    __weak typeof(self) weakSelf = self;
    __weak SLActiveSequenceExecution *weakExec = exec;
    exec.pendingTimer = [_scheduler scheduleAfterMilliseconds:step.holdMs block:^{
        SLVirtualGamepadMacroEngine *strongSelf = weakSelf;
        SLActiveSequenceExecution *strongExec = weakExec;
        if (strongSelf == nil || strongExec == nil || strongSelf->_activeSequences[strongExec.macroId] != strongExec) {
            return;
        }
        strongExec.pendingTimer = 0;
        [strongSelf releaseCurrentStepForSequence:strongExec];
    }];
}

- (void)releaseCurrentStepForSequence:(SLActiveSequenceExecution *)exec {
    if (_activeSequences[exec.macroId] != exec) {
        return;
    }
    if (exec.currentLeadMs > 0 && exec.currentModifiers.count > 0) {
        exec.phase = SLSequencePhaseReleasingModifiers;
        [self releaseTokens:exec.currentPrimaries fromHeldSet:exec.heldTokens];
        __weak typeof(self) weakSelf = self;
        __weak SLActiveSequenceExecution *weakExec = exec;
        exec.pendingTimer = [_scheduler scheduleAfterMilliseconds:exec.currentLeadMs block:^{
            SLVirtualGamepadMacroEngine *strongSelf = weakSelf;
            SLActiveSequenceExecution *strongExec = weakExec;
            if (strongSelf == nil || strongExec == nil || strongSelf->_activeSequences[strongExec.macroId] != strongExec) {
                return;
            }
            strongExec.pendingTimer = 0;
            [strongSelf releaseAllTokensInHeldSet:strongExec.heldTokens];
            [strongSelf completeCurrentStepForSequence:strongExec];
        }];
    } else {
        [self releaseAllTokensInHeldSet:exec.heldTokens];
        [self completeCurrentStepForSequence:exec];
    }
}

- (void)completeCurrentStepForSequence:(SLActiveSequenceExecution *)exec {
    if (_activeSequences[exec.macroId] != exec || exec.stepIndex >= exec.steps.count) {
        [self finishSequenceExecution:exec];
        return;
    }
    VirtualGamepadMacroStep *step = exec.steps[exec.stepIndex];

    // If repeatWhileHeld is enabled and user has released the button, stop cleanly after this step.
    if (exec.repeatWhileHeld && !exec.isHeld) {
        [self finishSequenceExecution:exec];
        return;
    }

    BOOL hasNextStep = (exec.stepIndex + 1 < exec.steps.count);
    BOOL shouldLoop = (!hasNextStep && exec.repeatWhileHeld && exec.isHeld);
    if (!hasNextStep && !shouldLoop) {
        [self finishSequenceExecution:exec];
        return;
    }

    NSUInteger nextStepIndex = hasNextStep ? (exec.stepIndex + 1) : 0;
    exec.phase = SLSequencePhaseDelayAfter;

    __weak typeof(self) weakSelf = self;
    __weak SLActiveSequenceExecution *weakExec = exec;
    exec.pendingTimer = [_scheduler scheduleAfterMilliseconds:step.delayAfterMs block:^{
        SLVirtualGamepadMacroEngine *strongSelf = weakSelf;
        SLActiveSequenceExecution *strongExec = weakExec;
        if (strongSelf == nil || strongExec == nil || strongSelf->_activeSequences[strongExec.macroId] != strongExec) {
            return;
        }
        strongExec.pendingTimer = 0;
        if (strongExec.repeatWhileHeld && !strongExec.isHeld) {
            [strongSelf finishSequenceExecution:strongExec];
            return;
        }
        strongExec.stepIndex = nextStepIndex;
        [strongSelf startCurrentStepForSequence:strongExec];
    }];
}

- (void)releaseSequenceExecution:(SLActiveSequenceExecution *)exec {
    exec.isHeld = NO;
    // If repeatWhileHeld is active and we are sitting idle in delayAfterMs, finish immediately.
    if (exec.repeatWhileHeld && exec.phase == SLSequencePhaseDelayAfter) {
        if (exec.pendingTimer != 0) {
            [_scheduler cancelTimer:exec.pendingTimer];
            exec.pendingTimer = 0;
        }
        [self finishSequenceExecution:exec];
    }
}

- (void)finishSequenceExecution:(SLActiveSequenceExecution *)exec {
    if (exec.pendingTimer != 0) {
        [_scheduler cancelTimer:exec.pendingTimer];
        exec.pendingTimer = 0;
    }
    BOOL removed = NO;
    if (_activeSequences[exec.macroId] == exec) {
        [_activeSequences removeObjectForKey:exec.macroId];
        removed = YES;
    }
    [self releaseAllTokensInHeldSet:exec.heldTokens];
    if (removed) {
        [self notifyRunningMacrosChanged];
    }
}

- (void)cancelSequenceExecution:(SLActiveSequenceExecution *)exec notify:(BOOL)notify {
    if (exec.pendingTimer != 0) {
        [_scheduler cancelTimer:exec.pendingTimer];
        exec.pendingTimer = 0;
    }
    BOOL removed = NO;
    if (_activeSequences[exec.macroId] == exec) {
        [_activeSequences removeObjectForKey:exec.macroId];
        removed = YES;
    }
    [self releaseAllTokensInHeldSet:exec.heldTokens];
    if (removed && notify) {
        [self notifyRunningMacrosChanged];
    }
}

@end
