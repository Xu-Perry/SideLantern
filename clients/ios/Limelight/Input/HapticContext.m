//
//  HapticContext.m
//  Moonlight
//
//  Created by Cameron Gutman on 9/17/20.
//  Copyright © 2020 Moonlight Game Streaming Project. All rights reserved.
//

#import "HapticContext.h"

@import CoreHaptics;
@import GameController;

static const NSTimeInterval kHapticRecoveryBackoffSeconds = 0.5;

typedef id _Nullable (^SLHapticEngineFactory)(GCController* controller, GCHapticsLocality locality);
typedef NSTimeInterval (^SLHapticClockProvider)(void);

static BOOL SLIsEngineUnavailableError(NSError* error) API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0)) {
    if (error == nil) {
        return NO;
    }
    if (![error.domain isEqualToString:CoreHapticsErrorDomain]) {
        return NO;
    }
    switch (error.code) {
        case CHHapticErrorCodeEngineNotRunning:
        case CHHapticErrorCodeEngineStartTimeout:
        case CHHapticErrorCodeServerInterrupted:
        case CHHapticErrorCodeInvalidAudioSession:
            return YES;
        default:
            return NO;
    }
}

@implementation HapticContext {
    __weak GCController* _controller;
    GCControllerPlayerIndex _playerIndex;
    GCHapticsLocality _locality;
    CHHapticEngine* _hapticEngine API_AVAILABLE(ios(13.0), tvos(14.0), macos(11.0));
    id<CHHapticPatternPlayer> _hapticPlayer API_AVAILABLE(ios(13.0), tvos(14.0), macos(11.0));
    BOOL _playing;
    BOOL _needsRestart;
    BOOL _recovering;
    BOOL _cleanedUp;
    NSUInteger _engineGeneration;
    BOOL _hasFailedRecoveryAttempt;
    NSTimeInterval _lastRecoveryAttemptTime;
    SLHapticEngineFactory _engineFactory;
    SLHapticClockProvider _clockProvider;
}

-(GCHapticsLocality)locality API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0)) {
    return _locality;
}

-(NSTimeInterval)currentTime {
    if (_clockProvider != nil) {
        return _clockProvider();
    }
    return NSProcessInfo.processInfo.systemUptime;
}

-(CHHapticEngine*)createEngineForController:(GCController*)controller
                                   locality:(GCHapticsLocality)locality API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0)) {
    if (_engineFactory != nil) {
        return _engineFactory(controller, locality);
    }
    return [controller.haptics createEngineWithLocality:locality];
}

-(void)attachHandlersToEngine:(CHHapticEngine*)engine
                   generation:(NSUInteger)engineGeneration API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0)) {
    __weak typeof(self) weakSelf = self;
    engine.stoppedHandler = ^(CHHapticEngineStoppedReason stoppedReason) {
        HapticContext* me = weakSelf;
        if (me == nil) {
            return;
        }
        [me handleEngineStoppedForGeneration:engineGeneration reason:stoppedReason];
    };
    engine.resetHandler = ^{
        HapticContext* me = weakSelf;
        if (me == nil) {
            return;
        }
        [me handleEngineResetForGeneration:engineGeneration];
    };
}

-(void)handleEngineStoppedForGeneration:(NSUInteger)engineGeneration
                                 reason:(CHHapticEngineStoppedReason)stoppedReason API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0)) {
    GCControllerPlayerIndex playerIndex;
    @synchronized(self) {
        if (_cleanedUp || _engineGeneration != engineGeneration) {
            return;
        }
        playerIndex = _playerIndex;
        // Advance generation so any in-flight start or stale callback is ignored.
        _engineGeneration++;
        _hapticPlayer = nil;
        _hapticEngine = nil;
        _playing = NO;
        _needsRestart = YES;
    }
    Log(LOG_W, @"Controller %ld: Haptic engine stopped: %ld (will recreate on next rumble)",
        (long)playerIndex, (long)stoppedReason);
}

-(void)handleEngineResetForGeneration:(NSUInteger)engineGeneration API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0)) {
    CHHapticEngine* engineToRestart = nil;
    GCControllerPlayerIndex playerIndex;
    @synchronized(self) {
        if (_cleanedUp || _engineGeneration != engineGeneration) {
            return;
        }
        playerIndex = _playerIndex;
        _hapticPlayer = nil;
        _playing = NO;
        _needsRestart = YES;
        if (_recovering) {
            // Let the in-flight recovery abort cleanly and leave _needsRestart = YES.
            _engineGeneration++;
            return;
        }
        engineToRestart = _hapticEngine;
        if (engineToRestart == nil) {
            return;
        }
        _recovering = YES;
        _lastRecoveryAttemptTime = [self currentTime];
    }

    Log(LOG_W, @"Controller %ld: Haptic engine reset (attempting restart)", (long)playerIndex);

    NSError* error = nil;
    BOOL started = [engineToRestart startAndReturnError:&error];
    BOOL shouldStop = NO;
    @synchronized(self) {
        _recovering = NO;
        if (_cleanedUp || _engineGeneration != engineGeneration) {
            shouldStop = started;
        }
        else if (!started || error != nil) {
            _hapticEngine = nil;
            _hapticPlayer = nil;
            _playing = NO;
            _needsRestart = YES;
            _hasFailedRecoveryAttempt = YES;
            _lastRecoveryAttemptTime = [self currentTime];
            Log(LOG_W, @"Controller %ld: Haptic engine restart after reset failed: %@",
                (long)playerIndex, error);
        }
        else {
            _hasFailedRecoveryAttempt = NO;
            _needsRestart = NO;
        }
    }

    if (shouldStop) {
        [engineToRestart stopWithCompletionHandler:nil];
    }
}

-(BOOL)ensureEngineRunningAllowImmediate:(BOOL)allowImmediate API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0)) {
    CHHapticEngine* existingEngine = nil;
    GCController* controller = nil;
    GCHapticsLocality locality = nil;
    GCControllerPlayerIndex playerIndex;
    NSUInteger targetGeneration = 0;
    BOOL needsCreate = NO;

    @synchronized(self) {
        if (_cleanedUp) {
            return NO;
        }
        if (_hapticEngine != nil && !_needsRestart) {
            return YES;
        }
        if (_recovering) {
            return NO;
        }

        NSTimeInterval now = [self currentTime];
        if (!allowImmediate && _hasFailedRecoveryAttempt &&
            (now - _lastRecoveryAttemptTime) < kHapticRecoveryBackoffSeconds) {
            return NO;
        }

        existingEngine = _hapticEngine;
        controller = _controller;
        locality = _locality;
        playerIndex = _playerIndex;
        needsCreate = (existingEngine == nil);
        if (needsCreate && controller == nil) {
            return NO;
        }

        if (needsCreate) {
            targetGeneration = ++_engineGeneration;
            _hapticPlayer = nil;
            _playing = NO;
            _needsRestart = YES;
        }
        else {
            targetGeneration = _engineGeneration;
            _hapticPlayer = nil;
            _playing = NO;
        }

        _recovering = YES;
        _lastRecoveryAttemptTime = now;
    }

    CHHapticEngine* engine = existingEngine;
    if (needsCreate) {
        engine = [self createEngineForController:controller locality:locality];
        if (engine == nil) {
            @synchronized(self) {
                _recovering = NO;
                if (!_cleanedUp && _engineGeneration == targetGeneration) {
                    _hapticEngine = nil;
                    _hapticPlayer = nil;
                    _playing = NO;
                    _needsRestart = YES;
                    _hasFailedRecoveryAttempt = YES;
                    _lastRecoveryAttemptTime = [self currentTime];
                }
            }
            Log(LOG_W, @"Controller %ld: Failed to create haptic engine for locality %@",
                (long)playerIndex, locality);
            return NO;
        }

        engine.playsHapticsOnly = YES;
        [self attachHandlersToEngine:engine generation:targetGeneration];

        BOOL stale = NO;
        @synchronized(self) {
            if (_cleanedUp || _engineGeneration != targetGeneration) {
                _recovering = NO;
                stale = YES;
            }
            else {
                _hapticEngine = engine;
            }
        }
        if (stale) {
            [engine stopWithCompletionHandler:nil];
            return NO;
        }
    }

    NSError* error = nil;
    BOOL started = [engine startAndReturnError:&error];
    BOOL shouldStop = NO;
    BOOL succeeded = NO;

    @synchronized(self) {
        _recovering = NO;
        if (_cleanedUp || _engineGeneration != targetGeneration) {
            shouldStop = started;
            succeeded = NO;
        }
        else if (!started || error != nil) {
            _hapticEngine = nil;
            _hapticPlayer = nil;
            _playing = NO;
            _needsRestart = YES;
            _hasFailedRecoveryAttempt = YES;
            _lastRecoveryAttemptTime = [self currentTime];
            succeeded = NO;
        }
        else {
            _hapticEngine = engine;
            _hasFailedRecoveryAttempt = NO;
            _needsRestart = NO;
            succeeded = YES;
        }
    }

    if (shouldStop) {
        [engine stopWithCompletionHandler:nil];
    }
    else if (!succeeded) {
        Log(LOG_W, @"Controller %ld: Haptic engine failed to start: %@", (long)playerIndex, error);
    }

    return succeeded;
}

-(void)cleanup API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0)) {
    id<CHHapticPatternPlayer> playerToCancel = nil;
    CHHapticEngine* engineToStop = nil;

    @synchronized(self) {
        _cleanedUp = YES;
        _engineGeneration++;
        playerToCancel = _hapticPlayer;
        _hapticPlayer = nil;
        engineToStop = _hapticEngine;
        _hapticEngine = nil;
        _playing = NO;
        _needsRestart = NO;
        _controller = nil;
    }

    if (playerToCancel != nil) {
        [playerToCancel cancelAndReturnError:nil];
    }
    if (engineToStop != nil) {
        [engineToStop stopWithCompletionHandler:nil];
    }
}

-(void)setMotorAmplitude:(unsigned short)amplitude API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0)) {
    BOOL needsRecovery = NO;

    @synchronized(self) {
        if (_cleanedUp) {
            return;
        }

        // Stop the effect entirely if the amplitude is 0 without recreating/restarting an engine
        if (amplitude == 0) {
            if (_playing && _hapticPlayer != nil) {
                NSError* error = nil;
                [_hapticPlayer stopAtTime:0 error:&error];
                _playing = NO;
                if (error != nil) {
                    _hapticPlayer = nil;
                    if (SLIsEngineUnavailableError(error)) {
                        _needsRestart = YES;
                    }
                }
            }
            return;
        }

        needsRecovery = (_hapticEngine == nil || _needsRestart);
    }

    if (needsRecovery) {
        if (![self ensureEngineRunningAllowImmediate:NO]) {
            return;
        }
    }

    @synchronized(self) {
        if (_cleanedUp || _hapticEngine == nil || _needsRestart) {
            return;
        }

        NSError* error = nil;
        if (_hapticPlayer == nil) {
            // We must initialize the intensity to 1.0f because the dynamic parameters are multiplied by this value before being applied
            CHHapticEventParameter* intensityParameter = [[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticIntensity value:1.0f];
            CHHapticEvent* hapticEvent = [[CHHapticEvent alloc] initWithEventType:CHHapticEventTypeHapticContinuous parameters:[NSArray arrayWithObject:intensityParameter] relativeTime:0 duration:GCHapticDurationInfinite];
            CHHapticPattern* hapticPattern = [[CHHapticPattern alloc] initWithEvents:[NSArray arrayWithObject:hapticEvent] parameters:[[NSArray alloc] init] error:&error];
            if (error != nil || hapticPattern == nil) {
                Log(LOG_W, @"Controller %ld: Haptic pattern creation failed: %@", (long)_playerIndex, error);
                return;
            }

            _hapticPlayer = [_hapticEngine createPlayerWithPattern:hapticPattern error:&error];
            if (error != nil || _hapticPlayer == nil) {
                _hapticPlayer = nil;
                _playing = NO;
                if (SLIsEngineUnavailableError(error)) {
                    _needsRestart = YES;
                }
                Log(LOG_W, @"Controller %ld: Haptic player creation failed: %@", (long)_playerIndex, error);
                return;
            }
        }

        CHHapticDynamicParameter* intensityParameter = [[CHHapticDynamicParameter alloc] initWithParameterID:CHHapticDynamicParameterIDHapticIntensityControl value:amplitude / 65535.0f relativeTime:0];
        [_hapticPlayer sendParameters:[NSArray arrayWithObject:intensityParameter] atTime:CHHapticTimeImmediate error:&error];
        if (error != nil) {
            _hapticPlayer = nil;
            _playing = NO;
            if (SLIsEngineUnavailableError(error)) {
                _needsRestart = YES;
            }
            Log(LOG_W, @"Controller %ld: Haptic player parameter update failed: %@", (long)_playerIndex, error);
            return;
        }

        if (!_playing) {
            [_hapticPlayer startAtTime:0 error:&error];
            if (error != nil) {
                _hapticPlayer = nil;
                _playing = NO;
                if (SLIsEngineUnavailableError(error)) {
                    _needsRestart = YES;
                }
                Log(LOG_W, @"Controller %ld: Haptic playback start failed: %@", (long)_playerIndex, error);
                return;
            }

            _playing = YES;
        }
    }
}

-(nullable instancetype) initWithGamepad:(nullable GCController*)gamepad
                                locality:(GCHapticsLocality)locality
                           engineFactory:(nullable SLHapticEngineFactory)engineFactory
                           clockProvider:(nullable SLHapticClockProvider)clockProvider API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0)) {
    if (gamepad == nil || gamepad.haptics == nil) {
        Log(LOG_W, @"Controller %ld does not support haptics", (long)(gamepad ? gamepad.playerIndex : -1));
        return nil;
    }

    if (![[gamepad.haptics supportedLocalities] containsObject:locality]) {
        Log(LOG_W, @"Controller %ld does not support haptic locality: %@", (long)gamepad.playerIndex, locality);
        return nil;
    }

    self = [super init];
    if (self == nil) {
        return nil;
    }

    _controller = gamepad;
    _playerIndex = gamepad.playerIndex;
    _locality = [locality copy];
    _engineFactory = [engineFactory copy];
    _clockProvider = [clockProvider copy];
    _needsRestart = YES;

    // Attempt initial start eagerly, but keep the context alive so transient audio-session
    // failures at stream startup can recover cleanly on the next non-zero rumble packet.
    [self ensureEngineRunningAllowImmediate:YES];

    return self;
}

-(nullable instancetype) initWithGamepad:(nullable GCController*)gamepad
                                locality:(GCHapticsLocality)locality API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0)) {
    return [self initWithGamepad:gamepad locality:locality engineFactory:nil clockProvider:nil];
}

+(nullable GCHapticsLocality) resolveMotorLocalityFromSupportedLocalities:(nullable NSSet<GCHapticsLocality>*)supportedLocalities
                                                                  preferred:(GCHapticsLocality)preferred API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0)) {
    if (supportedLocalities == nil || supportedLocalities.count == 0) {
        return nil;
    }
    if (preferred != nil && [supportedLocalities containsObject:preferred]) {
        return preferred;
    }
    if ([supportedLocalities containsObject:GCHapticsLocalityHandles]) {
        return GCHapticsLocalityHandles;
    }
    if ([supportedLocalities containsObject:GCHapticsLocalityDefault]) {
        return GCHapticsLocalityDefault;
    }
    return nil;
}

+(nullable GCHapticsLocality) resolveMotorLocalityForGamepad:(nullable GCController*)gamepad
                                                   preferred:(GCHapticsLocality)preferred API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0)) {
    if (gamepad == nil || gamepad.haptics == nil) {
        return nil;
    }
    return [self resolveMotorLocalityFromSupportedLocalities:gamepad.haptics.supportedLocalities preferred:preferred];
}

+(nullable HapticContext*) createContextForGamepad:(nullable GCController*)gamepad
                                          locality:(GCHapticsLocality)locality API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0)) {
    if (locality == nil) {
        return nil;
    }
    return [[HapticContext alloc] initWithGamepad:gamepad locality:locality];
}

+(void) applyLowFreqAmplitude:(unsigned short)lowFreqMotor
            highFreqAmplitude:(unsigned short)highFreqMotor
                   toLowMotor:(nullable HapticContext*)lowMotor
                    highMotor:(nullable HapticContext*)highMotor {
    if (lowMotor != nil && lowMotor == highMotor) {
        [lowMotor setMotorAmplitude:SLCombineSharedRumbleAmplitude(lowFreqMotor, highFreqMotor)];
    }
    else {
        [lowMotor setMotorAmplitude:lowFreqMotor];
        [highMotor setMotorAmplitude:highFreqMotor];
    }
}

+(nullable HapticContext*) createContextForHighFreqMotor:(nullable GCController*)gamepad {
    if (@available(iOS 14.0, tvOS 14.0, macOS 11.0, *)) {
        GCHapticsLocality locality = [self resolveMotorLocalityForGamepad:gamepad preferred:GCHapticsLocalityRightHandle];
        return [self createContextForGamepad:gamepad locality:locality];
    }
    else {
        return nil;
    }
}

+(nullable HapticContext*) createContextForLowFreqMotor:(nullable GCController*)gamepad {
    if (@available(iOS 14.0, tvOS 14.0, macOS 11.0, *)) {
        GCHapticsLocality locality = [self resolveMotorLocalityForGamepad:gamepad preferred:GCHapticsLocalityLeftHandle];
        return [self createContextForGamepad:gamepad locality:locality];
    }
    else {
        return nil;
    }
}

+(nullable HapticContext*) createContextForLeftTrigger:(nullable GCController*)gamepad {
    if (@available(iOS 14.0, tvOS 14.0, macOS 11.0, *)) {
        return [[HapticContext alloc] initWithGamepad:gamepad locality:GCHapticsLocalityLeftTrigger];
    }
    else {
        return nil;
    }
}

+(nullable HapticContext*) createContextForRightTrigger:(nullable GCController*)gamepad {
    if (@available(iOS 14.0, tvOS 14.0, macOS 11.0, *)) {
        return [[HapticContext alloc] initWithGamepad:gamepad locality:GCHapticsLocalityRightTrigger];
    }
    else {
        return nil;
    }
}

@end
