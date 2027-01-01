#import <Foundation/Foundation.h>
@import CoreHaptics;
@import GameController;
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#import "HapticContext.h"

@interface HapticContext (Testing)
-(nullable instancetype) initWithGamepad:(nullable GCController*)gamepad
                                locality:(GCHapticsLocality)locality
                           engineFactory:(nullable id _Nullable (^)(GCController* controller, GCHapticsLocality locality))engineFactory
                           clockProvider:(nullable NSTimeInterval (^)(void))clockProvider;
@end

static void Require(BOOL condition, NSString* message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message.UTF8String);
        exit(1);
    }
}

@interface FakeHapticPlayer : NSObject
@property (nonatomic) NSUInteger sendCount;
@property (nonatomic) NSUInteger startCount;
@property (nonatomic) NSUInteger stopCount;
@property (nonatomic) NSUInteger cancelCount;
@property (nonatomic) float lastIntensity;
@property (nonatomic, strong, nullable) NSError* sendError;
@property (nonatomic, strong, nullable) NSError* startError;
@property (nonatomic, strong, nullable) NSError* stopError;
@end

@implementation FakeHapticPlayer

-(BOOL) sendParameters:(NSArray<CHHapticDynamicParameter*>*)parameters
                atTime:(NSTimeInterval)time
                 error:(NSError* __autoreleasing *)outError {
    (void)time;
    @synchronized(self) {
        self.sendCount++;
        if (self.sendError != nil) {
            if (outError != nil) {
                *outError = self.sendError;
            }
            return NO;
        }
        if (parameters.count > 0) {
            self.lastIntensity = parameters.firstObject.value;
        }
    }
    return YES;
}

-(BOOL) startAtTime:(NSTimeInterval)time error:(NSError* __autoreleasing *)outError {
    (void)time;
    @synchronized(self) {
        self.startCount++;
        if (self.startError != nil) {
            if (outError != nil) {
                *outError = self.startError;
            }
            return NO;
        }
    }
    return YES;
}

-(BOOL) stopAtTime:(NSTimeInterval)time error:(NSError* __autoreleasing *)outError {
    (void)time;
    @synchronized(self) {
        self.stopCount++;
        if (self.stopError != nil) {
            if (outError != nil) {
                *outError = self.stopError;
            }
            return NO;
        }
    }
    return YES;
}

-(BOOL) cancelAndReturnError:(NSError* __autoreleasing *)outError {
    (void)outError;
    @synchronized(self) {
        self.cancelCount++;
    }
    return YES;
}

@end

@interface FakeHapticEngine : NSObject
@property (nonatomic) BOOL playsHapticsOnly;
@property (nonatomic, copy, nullable) CHHapticEngineStoppedHandler stoppedHandler;
@property (nonatomic, copy, nullable) CHHapticEngineResetHandler resetHandler;
@property (nonatomic) NSUInteger startCount;
@property (nonatomic) NSUInteger stopCount;
@property (nonatomic) NSUInteger createPlayerCount;
@property (nonatomic, strong, nullable) NSError* startError;
@property (nonatomic) BOOL failStartWithoutError;
@property (nonatomic, strong, nullable) NSError* createPlayerError;
@property (nonatomic, strong, nullable) FakeHapticPlayer* nextPlayer;
@property (nonatomic, strong, readonly) NSMutableArray<FakeHapticPlayer*>* createdPlayers;
@end

@implementation FakeHapticEngine

-(instancetype) init {
    self = [super init];
    if (self != nil) {
        _createdPlayers = [NSMutableArray array];
    }
    return self;
}

-(BOOL) startAndReturnError:(NSError* __autoreleasing *)outError {
    @synchronized(self) {
        self.startCount++;
        if (self.startError != nil) {
            if (outError != nil) {
                *outError = self.startError;
            }
            return NO;
        }
        if (self.failStartWithoutError) {
            return NO;
        }
    }
    return YES;
}

-(void) stopWithCompletionHandler:(CHHapticCompletionHandler)completionHandler {
    @synchronized(self) {
        self.stopCount++;
    }
    if (completionHandler != nil) {
        completionHandler(nil);
    }
}

-(id) createPlayerWithPattern:(CHHapticPattern*)pattern error:(NSError* __autoreleasing *)outError {
    (void)pattern;
    @synchronized(self) {
        self.createPlayerCount++;
        if (self.createPlayerError != nil) {
            if (outError != nil) {
                *outError = self.createPlayerError;
            }
            return nil;
        }
        FakeHapticPlayer* player = self.nextPlayer ?: [[FakeHapticPlayer alloc] init];
        self.nextPlayer = nil;
        [self.createdPlayers addObject:player];
        return player;
    }
}

@end

@interface FakeDeviceHaptics : NSObject
@property (nonatomic, copy) NSSet<GCHapticsLocality>* supportedLocalities;
@end

@implementation FakeDeviceHaptics
@end

@interface FakeGamepad : NSObject
@property (nonatomic) GCControllerPlayerIndex playerIndex;
@property (nonatomic, strong, nullable) FakeDeviceHaptics* haptics;
@end

@implementation FakeGamepad
@end

@interface RecordingHapticContext : HapticContext
@property (nonatomic, strong) NSMutableArray<NSNumber*>* amplitudes;
@end

@implementation RecordingHapticContext
-(instancetype) init {
    self = [super init];
    if (self != nil) {
        _amplitudes = [NSMutableArray array];
    }
    return self;
}
-(void) setMotorAmplitude:(unsigned short)amplitude {
    [self.amplitudes addObject:@(amplitude)];
}
@end

static FakeGamepad* MakeGamepad(NSSet<GCHapticsLocality>* localities) {
    FakeDeviceHaptics* haptics = [[FakeDeviceHaptics alloc] init];
    haptics.supportedLocalities = localities;
    FakeGamepad* gamepad = [[FakeGamepad alloc] init];
    gamepad.playerIndex = GCControllerPlayerIndex1;
    gamepad.haptics = haptics;
    return gamepad;
}

static void TestStoppedRecoveryAndZeroAmplitudeNoOp(void) {
    __block NSTimeInterval now = 10.0;
    NSMutableArray<FakeHapticEngine*>* engines = [NSMutableArray array];

    FakeGamepad* gamepad = MakeGamepad([NSSet setWithObjects:GCHapticsLocalityLeftHandle, nil]);
    HapticContext* ctx = [[HapticContext alloc] initWithGamepad:(GCController*)gamepad
                                                       locality:GCHapticsLocalityLeftHandle
                                                  engineFactory:^id(GCController* controller, GCHapticsLocality locality) {
                                                      (void)controller;
                                                      Require([locality isEqualToString:GCHapticsLocalityLeftHandle], @"expected LeftHandle locality");
                                                      FakeHapticEngine* eng = [[FakeHapticEngine alloc] init];
                                                      [engines addObject:eng];
                                                      return eng;
                                                  }
                                                  clockProvider:^NSTimeInterval { return now; }];
    Require(ctx != nil, @"HapticContext init should succeed");
    Require(engines.count == 1, @"initial engine must be created");
    Require(engines[0].playsHapticsOnly, @"initial engine must set playsHapticsOnly = YES");
    Require(engines[0].startCount == 1, @"initial engine must start once");

    // Simulate AVAudioSession interruption stopping engine 0.05s after init.
    now = 10.05;
    FakeHapticEngine* firstEngine = engines[0];
    CHHapticEngineStoppedHandler staleStopped = firstEngine.stoppedHandler;
    CHHapticEngineResetHandler staleReset = firstEngine.resetHandler;
    Require(staleStopped != nil && staleReset != nil, @"handlers must be attached");
    staleStopped(CHHapticEngineStoppedReasonAudioSessionInterrupt);

    // Zero amplitude must NOT recreate/restart engine.
    [ctx setMotorAmplitude:0];
    Require(engines.count == 1, @"amplitude 0 must not recreate stopped engine");

    // Non-zero amplitude must recover immediately (initial start succeeded).
    [ctx setMotorAmplitude:32768];
    Require(engines.count == 2, @"non-zero rumble must recreate stopped engine");
    FakeHapticEngine* secondEngine = engines[1];
    Require(secondEngine.playsHapticsOnly, @"recreated engine must set playsHapticsOnly = YES");
    Require(secondEngine.startCount == 1, @"recreated engine must start once");
    Require(secondEngine.createdPlayers.count == 1, @"recreated engine must create player");
    FakeHapticPlayer* player = secondEngine.createdPlayers[0];
    Require(fabsf(player.lastIntensity - (32768.0f / 65535.0f)) < 1e-4f, @"intensity mismatch");
    Require(player.startCount == 1, @"player must start playing");

    // Stale callbacks from engine #1 must not affect engine #2.
    staleStopped(CHHapticEngineStoppedReasonApplicationSuspended);
    staleReset();
    [ctx setMotorAmplitude:65535];
    Require(engines.count == 2, @"stale callbacks must not recreate engine #2");
    Require(secondEngine.startCount == 1, @"stale reset must not restart engine #2");

    // Stopping sends stopAtTime:0 once; repeated 0 is a no-op.
    [ctx setMotorAmplitude:0];
    [ctx setMotorAmplitude:0];
    Require(player.stopCount == 1, @"repeated amplitude 0 must stop player only once");

    [ctx cleanup];
}

static void TestResetRecoveryAndFailedResetRecreates(void) {
    __block NSTimeInterval now = 20.0;
    NSMutableArray<FakeHapticEngine*>* engines = [NSMutableArray array];

    FakeGamepad* gamepad = MakeGamepad([NSSet setWithObjects:GCHapticsLocalityRightHandle, nil]);
    HapticContext* ctx = [[HapticContext alloc] initWithGamepad:(GCController*)gamepad
                                                       locality:GCHapticsLocalityRightHandle
                                                  engineFactory:^id(GCController* controller, GCHapticsLocality locality) {
                                                      (void)controller; (void)locality;
                                                      FakeHapticEngine* eng = [[FakeHapticEngine alloc] init];
                                                      [engines addObject:eng];
                                                      return eng;
                                                  }
                                                  clockProvider:^NSTimeInterval { return now; }];
    Require(ctx != nil && engines.count == 1, @"init must succeed");

    // First reset succeeds on the same engine.
    [ctx setMotorAmplitude:16384];
    Require(engines[0].createdPlayers.count == 1, @"initial player created");
    engines[0].resetHandler();
    Require(engines.count == 1, @"successful reset must reuse existing engine");
    Require(engines[0].startCount == 2, @"reset must call start on existing engine");

    [ctx setMotorAmplitude:24576];
    Require(engines[0].createdPlayers.count == 2, @"after reset, a fresh player must be created");
    Require(engines[0].createdPlayers[1].startCount == 1, @"fresh player must start");

    // Second reset fails -> throttled for 0.5s, then recreates fresh engine.
    now = 21.0;
    engines[0].startError = [NSError errorWithDomain:CoreHapticsErrorDomain code:CHHapticErrorCodeServerInitFailed userInfo:nil];
    engines[0].resetHandler();
    Require(engines[0].startCount == 3, @"failed reset attempted restart");

    now = 21.2;
    [ctx setMotorAmplitude:50000];
    Require(engines.count == 1, @"retry must be throttled inside 0.5s backoff");

    now = 21.5;
    [ctx setMotorAmplitude:50000];
    Require(engines.count == 2, @"after 0.5s backoff, a fresh engine must be created");
    Require(engines[1].playsHapticsOnly, @"fresh engine after failed reset must set playsHapticsOnly = YES");
    Require(engines[1].createdPlayers.count == 1, @"fresh engine must play rumble");

    [ctx cleanup];
}

static void TestBackoffThrottlingAndInitialFailureRecovery(void) {
    __block NSTimeInterval now = 100.0;
    __block NSUInteger factoryCalls = 0;
    __block BOOL shouldReturnNil = NO;
    __block BOOL shouldFailStart = YES;
    NSMutableArray<FakeHapticEngine*>* engines = [NSMutableArray array];

    FakeGamepad* gamepad = MakeGamepad([NSSet setWithObjects:GCHapticsLocalityDefault, nil]);
    HapticContext* ctx = [[HapticContext alloc] initWithGamepad:(GCController*)gamepad
                                                       locality:GCHapticsLocalityDefault
                                                  engineFactory:^id(GCController* controller, GCHapticsLocality locality) {
                                                      (void)controller; (void)locality;
                                                      factoryCalls++;
                                                      if (shouldReturnNil) {
                                                          return nil;
                                                      }
                                                      FakeHapticEngine* eng = [[FakeHapticEngine alloc] init];
                                                      if (shouldFailStart) {
                                                          eng.startError = [NSError errorWithDomain:CoreHapticsErrorDomain
                                                                                               code:CHHapticErrorCodeInvalidAudioSession
                                                                                           userInfo:nil];
                                                      }
                                                      [engines addObject:eng];
                                                      return eng;
                                                  }
                                                  clockProvider:^NSTimeInterval { return now; }];
    Require(ctx != nil, @"context must stay alive if initial start fails transiently");
    Require(factoryCalls == 1, @"initial start attempted once");

    // Zero amplitude never retries.
    now = 101.0;
    [ctx setMotorAmplitude:0];
    Require(factoryCalls == 1, @"amplitude 0 must not retry failed start");

    // Retry with nil engine factory at t=101.0 fails and arms backoff.
    shouldReturnNil = YES;
    [ctx setMotorAmplitude:10000];
    Require(factoryCalls == 2, @"first retry after backoff elapsed");

    // Continuous packets inside 0.5s must be throttled.
    now = 101.1;
    [ctx setMotorAmplitude:10000];
    now = 101.49;
    [ctx setMotorAmplitude:20000];
    Require(factoryCalls == 2, @"continuous packets inside 0.5s must be throttled");

    // At exactly 0.5s, retry runs and succeeds.
    shouldReturnNil = NO;
    shouldFailStart = NO;
    now = 101.50;
    [ctx setMotorAmplitude:30000];
    Require(factoryCalls == 3, @"retry must run after 0.5s backoff");
    Require(engines.lastObject.createdPlayers.count == 1, @"recovered engine must play");

    // After a successful start, an immediate stop must recover without waiting 0.5s.
    now = 101.55;
    engines.lastObject.stoppedHandler(CHHapticEngineStoppedReasonAudioSessionInterrupt);
    [ctx setMotorAmplitude:40000];
    Require(factoryCalls == 4, @"successful recovery must clear failure backoff");

    [ctx cleanup];
}

static void TestPlayerEngineDownErrorTriggersRecovery(void) {
    __block NSTimeInterval now = 50.0;
    NSMutableArray<FakeHapticEngine*>* engines = [NSMutableArray array];

    FakeGamepad* gamepad = MakeGamepad([NSSet setWithObjects:GCHapticsLocalityHandles, nil]);
    HapticContext* ctx = [[HapticContext alloc] initWithGamepad:(GCController*)gamepad
                                                       locality:GCHapticsLocalityHandles
                                                  engineFactory:^id(GCController* controller, GCHapticsLocality locality) {
                                                      (void)controller; (void)locality;
                                                      FakeHapticEngine* eng = [[FakeHapticEngine alloc] init];
                                                      [engines addObject:eng];
                                                      return eng;
                                                  }
                                                  clockProvider:^NSTimeInterval { return now; }];
    Require(ctx != nil && engines.count == 1, @"init must succeed");

    // sendParameters error indicating engine not running -> next rumble restarts engine.
    FakeHapticPlayer* failingSend = [[FakeHapticPlayer alloc] init];
    failingSend.sendError = [NSError errorWithDomain:CoreHapticsErrorDomain
                                                code:CHHapticErrorCodeEngineNotRunning
                                            userInfo:nil];
    engines[0].nextPlayer = failingSend;
    [ctx setMotorAmplitude:32000];
    Require(engines[0].startCount == 1, @"first send failure does not start mid-call");

    // startAtTime error indicating server interrupted -> created after restart, fails start, triggers restart on next rumble.
    FakeHapticPlayer* failingStart = [[FakeHapticPlayer alloc] init];
    failingStart.startError = [NSError errorWithDomain:CoreHapticsErrorDomain
                                                  code:CHHapticErrorCodeServerInterrupted
                                              userInfo:nil];
    engines[0].nextPlayer = failingStart;
    [ctx setMotorAmplitude:32000];
    Require(engines[0].startCount == 2, @"EngineNotRunning on send must restart engine on next rumble");
    Require(failingStart.startCount == 1, @"failingStart player must have been attempted");

    // createPlayer error indicating invalid audio session -> restart succeeds, createPlayer fails, next rumble restarts again.
    engines[0].createPlayerError = [NSError errorWithDomain:CoreHapticsErrorDomain
                                                       code:CHHapticErrorCodeInvalidAudioSession
                                                   userInfo:nil];
    [ctx setMotorAmplitude:32000];
    Require(engines[0].startCount == 3, @"ServerInterrupted on start must restart engine on next rumble");

    engines[0].createPlayerError = nil;
    [ctx setMotorAmplitude:32000];
    Require(engines[0].startCount == 4, @"InvalidAudioSession on createPlayer must restart engine on next rumble");

    [ctx cleanup];
}

static void TestCleanupAndNoRetainCycles(void) {
    __block NSTimeInterval now = 5.0;
    NSMutableArray<FakeHapticEngine*>* engines = [NSMutableArray array];
    __weak HapticContext* weakCtx = nil;
    __weak FakeGamepad* weakGamepad = nil;

    @autoreleasepool {
        HapticContext* ctx = nil;
        @autoreleasepool {
            FakeGamepad* gamepad = MakeGamepad([NSSet setWithObjects:GCHapticsLocalityLeftHandle, nil]);
            weakGamepad = gamepad;
            ctx = [[HapticContext alloc] initWithGamepad:(GCController*)gamepad
                                                locality:GCHapticsLocalityLeftHandle
                                           engineFactory:^id(GCController* controller, GCHapticsLocality locality) {
                                               (void)controller; (void)locality;
                                               FakeHapticEngine* eng = [[FakeHapticEngine alloc] init];
                                               [engines addObject:eng];
                                               return eng;
                                           }
                                           clockProvider:^NSTimeInterval { return now; }];
            weakCtx = ctx;
            [ctx setMotorAmplitude:40000];
        }
        // Inner pool drained while ctx is still alive -> ctx must not strongly retain controller.
        Require(weakGamepad == nil, @"HapticContext must hold only a weak reference to GCController");

        // Drop ctx without calling cleanup -> handlers must not create retain cycle.
        ctx = nil;
    }
    Require(weakCtx == nil, @"HapticContext must not leak via engine handler retain cycles");

    // Explicit cleanup is idempotent and prevents resurrection.
    [engines removeAllObjects];
    FakeGamepad* gamepad2 = MakeGamepad([NSSet setWithObjects:GCHapticsLocalityLeftHandle, nil]);
    HapticContext* ctx2 = [[HapticContext alloc] initWithGamepad:(GCController*)gamepad2
                                                        locality:GCHapticsLocalityLeftHandle
                                                   engineFactory:^id(GCController* controller, GCHapticsLocality locality) {
                                                       (void)controller; (void)locality;
                                                       FakeHapticEngine* eng = [[FakeHapticEngine alloc] init];
                                                       [engines addObject:eng];
                                                       return eng;
                                                   }
                                                   clockProvider:^NSTimeInterval { return now; }];
    [ctx2 setMotorAmplitude:25000];
    FakeHapticEngine* eng2 = engines[0];
    FakeHapticPlayer* player2 = eng2.createdPlayers[0];
    [ctx2 cleanup];
    [ctx2 cleanup];
    Require(player2.cancelCount == 1, @"cleanup must cancel player exactly once");
    Require(eng2.stopCount == 1, @"cleanup must stop engine exactly once");

    eng2.stoppedHandler(CHHapticEngineStoppedReasonAudioSessionInterrupt);
    eng2.resetHandler();
    [ctx2 setMotorAmplitude:65535];
    Require(engines.count == 1 && eng2.startCount == 1, @"cleanup must permanently prevent engine recreation/restart");
}

static void TestLocalityFallbackAndSharedMotorDispatch(void) {
    // Full DualSense / Xbox style localities keep left/right separate.
    NSSet<GCHapticsLocality>* fullSet = [NSSet setWithObjects:GCHapticsLocalityLeftHandle,
                                                              GCHapticsLocalityRightHandle,
                                                              GCHapticsLocalityHandles,
                                                              GCHapticsLocalityDefault, nil];
    Require([[HapticContext resolveMotorLocalityFromSupportedLocalities:fullSet preferred:GCHapticsLocalityLeftHandle]
             isEqualToString:GCHapticsLocalityLeftHandle], @"prefer LeftHandle");
    Require([[HapticContext resolveMotorLocalityFromSupportedLocalities:fullSet preferred:GCHapticsLocalityRightHandle]
             isEqualToString:GCHapticsLocalityRightHandle], @"prefer RightHandle");

    // Handles-only fallback maps both motors to Handles.
    NSSet<GCHapticsLocality>* handlesOnly = [NSSet setWithObjects:GCHapticsLocalityHandles, GCHapticsLocalityDefault, nil];
    Require([[HapticContext resolveMotorLocalityFromSupportedLocalities:handlesOnly preferred:GCHapticsLocalityLeftHandle]
             isEqualToString:GCHapticsLocalityHandles], @"low falls back to Handles");
    Require([[HapticContext resolveMotorLocalityFromSupportedLocalities:handlesOnly preferred:GCHapticsLocalityRightHandle]
             isEqualToString:GCHapticsLocalityHandles], @"high falls back to Handles");

    // Default-only fallback maps both motors to Default.
    NSSet<GCHapticsLocality>* defaultOnly = [NSSet setWithObjects:GCHapticsLocalityDefault, nil];
    Require([[HapticContext resolveMotorLocalityFromSupportedLocalities:defaultOnly preferred:GCHapticsLocalityLeftHandle]
             isEqualToString:GCHapticsLocalityDefault], @"low falls back to Default");
    Require([[HapticContext resolveMotorLocalityFromSupportedLocalities:defaultOnly preferred:GCHapticsLocalityRightHandle]
             isEqualToString:GCHapticsLocalityDefault], @"high falls back to Default");

    // Unsupported sets return nil.
    Require([HapticContext resolveMotorLocalityFromSupportedLocalities:[NSSet set] preferred:GCHapticsLocalityLeftHandle] == nil,
            @"empty set returns nil");
    Require([HapticContext resolveMotorLocalityFromSupportedLocalities:nil preferred:GCHapticsLocalityRightHandle] == nil,
            @"nil set returns nil");

    // Trigger factories must not fall back to Handles/Default.
    FakeGamepad* defaultGamepad = MakeGamepad(defaultOnly);
    Require([HapticContext createContextForLeftTrigger:(GCController*)defaultGamepad] == nil,
            @"left trigger must not fall back to Default");
    Require([HapticContext createContextForRightTrigger:(GCController*)defaultGamepad] == nil,
            @"right trigger must not fall back to Default");

    // Shared amplitude combine + dispatch.
    Require(SLCombineSharedRumbleAmplitude(0, 0) == 0, @"max(0,0)==0");
    Require(SLCombineSharedRumbleAmplitude(12345, 54321) == 54321, @"max(low,high)==high");
    Require(SLCombineSharedRumbleAmplitude(54321, 12345) == 54321, @"max(low,high)==low");

    RecordingHapticContext* shared = [[RecordingHapticContext alloc] init];
    [HapticContext applyLowFreqAmplitude:50000 highFreqAmplitude:0 toLowMotor:shared highMotor:shared];
    Require(shared.amplitudes.count == 1 && shared.amplitudes[0].unsignedShortValue == 50000,
            @"shared motor must send single max(low, high) without canceling");

    RecordingHapticContext* low = [[RecordingHapticContext alloc] init];
    RecordingHapticContext* high = [[RecordingHapticContext alloc] init];
    [HapticContext applyLowFreqAmplitude:11111 highFreqAmplitude:22222 toLowMotor:low highMotor:high];
    Require(low.amplitudes.count == 1 && low.amplitudes[0].unsignedShortValue == 11111,
            @"distinct low motor receives low amplitude");
    Require(high.amplitudes.count == 1 && high.amplitudes[0].unsignedShortValue == 22222,
            @"distinct high motor receives high amplitude");
}

static void TestConcurrentStress(void) {
    NSLock* stateLock = [[NSLock alloc] init];
    NSMutableArray<FakeHapticEngine*>* engines = [NSMutableArray array];
    __block NSUInteger enginesCreatedAfterCleanup = 0;
    __block BOOL didCleanup = NO;

    FakeGamepad* gamepad = MakeGamepad([NSSet setWithObjects:GCHapticsLocalityLeftHandle, nil]);
    HapticContext* ctx = [[HapticContext alloc] initWithGamepad:(GCController*)gamepad
                                                       locality:GCHapticsLocalityLeftHandle
                                                  engineFactory:^id(GCController* controller, GCHapticsLocality locality) {
                                                      (void)controller; (void)locality;
                                                      FakeHapticEngine* eng = [[FakeHapticEngine alloc] init];
                                                      [stateLock lock];
                                                      if (didCleanup) {
                                                          enginesCreatedAfterCleanup++;
                                                      }
                                                      [engines addObject:eng];
                                                      [stateLock unlock];
                                                      return eng;
                                                  }
                                                  clockProvider:nil];
    Require(ctx != nil, @"stress init must succeed");

    dispatch_group_t group = dispatch_group_create();
    dispatch_queue_t q1 = dispatch_queue_create("com.sidelantern.haptics.test.rumble1", DISPATCH_QUEUE_CONCURRENT);
    dispatch_queue_t q2 = dispatch_queue_create("com.sidelantern.haptics.test.callbacks", DISPATCH_QUEUE_CONCURRENT);

    for (int t = 0; t < 4; t++) {
        dispatch_group_async(group, q1, ^{
            for (int i = 0; i < 200; i++) {
                [ctx setMotorAmplitude:(unsigned short)((i % 5 == 0) ? 0 : (10000 + (i * 173) % 55000))];
            }
        });
    }
    dispatch_group_async(group, q2, ^{
        for (int i = 0; i < 200; i++) {
            FakeHapticEngine* eng = nil;
            [stateLock lock];
            eng = engines.lastObject;
            [stateLock unlock];
            if (eng != nil) {
                CHHapticEngineStoppedHandler s = eng.stoppedHandler;
                CHHapticEngineResetHandler r = eng.resetHandler;
                if (i % 2 == 0 && s != nil) {
                    s(CHHapticEngineStoppedReasonAudioSessionInterrupt);
                } else if (r != nil) {
                    r();
                }
            }
        }
    });

    long waitResult = dispatch_group_wait(group, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC));
    Require(waitResult == 0, @"concurrent stress test must finish without deadlock");

    [ctx cleanup];
    [stateLock lock];
    didCleanup = YES;
    [stateLock unlock];
    [ctx setMotorAmplitude:65535];
    Require(enginesCreatedAfterCleanup == 0, @"no engine may be created after cleanup");
}

int main(int argc, const char* argv[]) {
    (void)argc;
    (void)argv;
    @autoreleasepool {
        TestStoppedRecoveryAndZeroAmplitudeNoOp();
        TestResetRecoveryAndFailedResetRecreates();
        TestBackoffThrottlingAndInitialFailureRecovery();
        TestPlayerEngineDownErrorTriggersRecovery();
        TestCleanupAndNoRetainCycles();
        TestLocalityFallbackAndSharedMotorDispatch();
        TestConcurrentStress();
        puts("HapticContextCheck passed: stop/reset recovery, playsHapticsOnly, zero-amp no-op, backoff throttle, player error recovery, cleanup/no-retain-cycle, locality fallback, shared max(low,high), and concurrency stress.");
    }
    return 0;
}
