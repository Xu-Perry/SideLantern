#import <Foundation/Foundation.h>
#import "SLMeshProvider.h"
#import "SLNetworkRouter.h"
#import "TailscaleState.h"
#import "TailscaleManager.h"
#import "SLEasyTierState.h"
#import "SLEasyTierManager.h"
#import "Utils.h"
#include <assert.h>

// Minimal runtime stubs for compiling real TailscaleManager & SLEasyTierManager on macOS.
void Log(LogLevel level, NSString *fmt, ...) { (void)level; (void)fmt; }
void LogTag(LogLevel level, NSString *tag, NSString *fmt, ...) { (void)level; (void)tag; (void)fmt; }

@interface TailscaleManager (ListenPortTestHooks)
- (void)publishState:(TailscaleState *)newState;
- (BOOL)drainRecoveryCompletionsIfIdleWithError:(nullable NSError *)error;
@end

@interface SLEasyTierManager (ListenPortTestHooks)
- (BOOL)drainRecoveryCompletionsIfIdleWithError:(nullable NSError *)error;
@end

@interface MockAvailableTailscaleManager : TailscaleManager
@end

@implementation MockAvailableTailscaleManager
- (BOOL)isAvailable { return YES; }
@end

@interface MockAvailableEasyTierManager : SLEasyTierManager
@end

@implementation MockAvailableEasyTierManager
- (BOOL)isAvailable { return YES; }
@end

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wincomplete-implementation"
@implementation Utils
+ (BOOL)isAddressOnLocalEnInterface:(NSString *)address { (void)address; return NO; }
@end
#pragma clang diagnostic pop

@interface MockLegacyTsnetClient : NSObject
@end

@implementation MockLegacyTsnetClient
@end

@interface MockV050TsnetClient : NSObject
@property (nonatomic) BOOL called;
@property (nonatomic) long receivedPort;
@property (nonatomic) BOOL shouldFail;
@property (nonatomic) BOOL omitErrorOnFailure;
- (BOOL)setListenPort:(long)port error:(NSError * _Nullable * _Nullable)error;
@end

@implementation MockV050TsnetClient
- (BOOL)setListenPort:(long)port error:(NSError * _Nullable * _Nullable)error {
    self.called = YES;
    self.receivedPort = port;
    if (self.shouldFail) {
        if (!self.omitErrorOnFailure && error != NULL) {
            *error = [NSError errorWithDomain:@"MockTsnet" code:400 userInfo:@{NSLocalizedDescriptionKey: @"mock reject"}];
        }
        return NO;
    }
    return YES;
}
@end

@interface TestListenPortSecretStore : NSObject <SLEasyTierSecretStore>
@property (nonatomic, strong) NSMutableDictionary<NSString *, NSString *> *storage;
@end

@implementation TestListenPortSecretStore
- (instancetype)init {
    if ((self = [super init])) {
        _storage = [NSMutableDictionary dictionary];
    }
    return self;
}
- (nullable NSString *)loadSecretForAccount:(NSString *)account status:(OSStatus * _Nullable)statusOut {
    NSString *value = _storage[account];
    if (statusOut) *statusOut = value.length > 0 ? errSecSuccess : errSecItemNotFound;
    return value;
}
- (BOOL)saveSecret:(NSString *)secret forAccount:(NSString *)account {
    _storage[account] = [secret copy];
    return YES;
}
- (void)deleteSecretForAccount:(NSString *)account {
    [_storage removeObjectForKey:account];
}
@end

static void waitForMainQueue(void) {
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:0.2];
    while (deadline.timeIntervalSinceNow > 0) {
        [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    }
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        // 1. Constants & strict port validation
        {
            assert(SLMeshTailscaleDefaultListenPort == 41643);
            assert(TailscaleDefaultListenPort == 41643);
            assert(SLMeshEasyTierDefaultListenPort == 11013);
            assert(SLEasyTierDefaultListenPort == 11013);
            assert(SLMeshMinCustomListenPort == 1024);
            assert(SLMeshMaxCustomListenPort == 65535);

            NSError *err = nil;
            assert(SLValidateCustomListenPort(0, &err) && err == nil);
            assert(SLValidateCustomListenPort(1024, &err) && err == nil);
            assert(SLValidateCustomListenPort(41643, &err) && err == nil);
            assert(SLValidateCustomListenPort(11013, &err) && err == nil);
            assert(SLValidateCustomListenPort(65535, &err) && err == nil);

            assert(!SLValidateCustomListenPort(-1, &err) && err.localizedDescription.length > 0);
            err = nil;
            assert(!SLValidateCustomListenPort(1, &err) && err.localizedDescription.length > 0);
            err = nil;
            assert(!SLValidateCustomListenPort(1023, &err) && err.localizedDescription.length > 0);
            err = nil;
            assert(!SLValidateCustomListenPort(65536, &err) && err.localizedDescription.length > 0);

            NSInteger parsed = -1;
            err = nil;
            assert(SLValidateCustomListenPortString(nil, &parsed, &err) && parsed == 0 && err == nil);
            assert(SLValidateCustomListenPortString(@"", &parsed, &err) && parsed == 0 && err == nil);
            assert(SLValidateCustomListenPortString(@"   \n\t ", &parsed, &err) && parsed == 0 && err == nil);
            assert(SLValidateCustomListenPortString(@"0", &parsed, &err) && parsed == 0 && err == nil);
            assert(SLValidateCustomListenPortString(@" 0 ", &parsed, &err) && parsed == 0 && err == nil);
            assert(SLValidateCustomListenPortString(@"1024", &parsed, &err) && parsed == 1024 && err == nil);
            assert(SLValidateCustomListenPortString(@" 41643 ", &parsed, &err) && parsed == 41643 && err == nil);
            assert(SLValidateCustomListenPortString(@"65535", &parsed, &err) && parsed == 65535 && err == nil);

            NSArray<NSString *> *badInputs = @[
                @"-1", @"+41643", @"1", @"1023", @"65536", @"99999",
                @"999999999999999999999999", @"41643.5", @"abc", @"41643a", @"11 013"
            ];
            for (NSString *bad in badInputs) {
                err = nil;
                parsed = 999;
                assert(!SLValidateCustomListenPortString(bad, &parsed, &err));
                assert(err != nil && err.localizedDescription.length > 0);
                assert(parsed == 999);
            }
        }

        // 2. TailscaleState JSON parsing & state transforms
        {
            TailscaleState *stopped = [TailscaleState stoppedState];
            assert(stopped.customListenPort == 0);
            assert(stopped.listenPort == 0);
            assert(!stopped.listenPortFallback);

            TailscaleState *legacy = [TailscaleState stateFromJSONString:@"{\"phase\":\"running\",\"ip\":\"100.64.1.2\",\"peers\":[]}"];
            assert(legacy.listenPort == 0 && !legacy.listenPortFallback);

            TailscaleState *fixed = [TailscaleState stateFromJSONString:@"{\"phase\":\"running\",\"ip\":\"100.64.1.2\",\"listenPort\":41643,\"listenPortFallback\":false,\"peers\":[]}"];
            assert(fixed.listenPort == 41643 && !fixed.listenPortFallback);

            TailscaleState *fallback = [TailscaleState stateFromJSONString:@"{\"phase\":\"running\",\"ip\":\"100.64.1.2\",\"listenPort\":54321,\"listenPortFallback\":true,\"peers\":[]}"];
            assert(fallback.listenPort == 54321 && fallback.listenPortFallback);

            TailscaleState *fallbackZero = [TailscaleState stateFromJSONString:@"{\"phase\":\"starting\",\"listenPort\":0,\"listenPortFallback\":true,\"peers\":[]}"];
            assert(fallbackZero.listenPort == 0 && fallbackZero.listenPortFallback);

            TailscaleState *boolPort = [TailscaleState stateFromJSONString:@"{\"phase\":\"running\",\"ip\":\"100.64.1.2\",\"listenPort\":true,\"peers\":[]}"];
            assert(boolPort.listenPort == 0);

            TailscaleState *badPort = [TailscaleState stateFromJSONString:@"{\"phase\":\"running\",\"ip\":\"100.64.1.2\",\"listenPort\":70000,\"peers\":[]}"];
            assert(badPort.listenPort == 0);

            TailscaleState *withCustom = [fallback stateWithCustomListenPort:45000];
            assert(withCustom.customListenPort == 45000);
            assert(withCustom.listenPort == 54321);
            assert(withCustom.listenPortFallback);

            TailscaleState *recovering = [withCustom stateWithPhase:TailscalePhaseRecovering phaseString:@"recovering"];
            assert(recovering.customListenPort == 45000);
            assert(recovering.listenPort == 54321);
            assert(recovering.listenPortFallback);

            TailscaleState *errored = [withCustom stateWithPhase:TailscalePhaseError phaseString:@"error" errorMessage:@"restart failed"];
            assert(errored.phase == TailscalePhaseError);
            assert([errored.errorMessage isEqualToString:@"restart failed"]);
            assert(errored.customListenPort == 45000);
            assert(errored.listenPort == 54321);
            assert(errored.listenPortFallback);
        }

        // 3. SLEasyTierState JSON parsing & state transforms
        {
            SLEasyTierState *stopped = [SLEasyTierState stoppedState];
            assert(stopped.customListenPort == 0);
            assert(stopped.listenPort == 0);
            assert(!stopped.listenPortFallback);

            SLEasyTierState *startingFallback = [SLEasyTierState stateFromJSONString:@"{\"phase\":\"starting\",\"signalingConnected\":false,\"listenPort\":0,\"listenPortFallback\":true,\"peers\":[]}"];
            assert(startingFallback.phase == SLEasyTierPhaseStarting);
            assert(startingFallback.listenPort == 0);
            assert(startingFallback.listenPortFallback);

            // False-green gate still preserves reported listenPort / listenPortFallback
            SLEasyTierState *gated = [SLEasyTierState stateFromJSONString:@"{\"phase\":\"running\",\"signalingConnected\":false,\"ip\":\"10.126.126.4\",\"listenPort\":11013,\"listenPortFallback\":false,\"peers\":[]}"];
            assert(!gated.isConnected);
            assert(gated.listenPort == 11013);
            assert(!gated.listenPortFallback);

            SLEasyTierState *connected = [SLEasyTierState stateFromJSONString:@"{\"phase\":\"running\",\"signalingConnected\":true,\"ip\":\"10.126.126.4\",\"listenPort\":12345,\"listenPortFallback\":true,\"peers\":[]}"];
            assert(connected.isConnected);
            assert(connected.listenPort == 12345);
            assert(connected.listenPortFallback);

            SLEasyTierState *boolPort = [SLEasyTierState stateFromJSONString:@"{\"phase\":\"running\",\"signalingConnected\":true,\"ip\":\"10.126.126.4\",\"listenPort\":true,\"peers\":[]}"];
            assert(boolPort.listenPort == 0);

            SLEasyTierState *withCustom = [connected stateWithCustomListenPort:22000];
            assert(withCustom.customListenPort == 22000);
            assert(withCustom.listenPort == 12345);
            assert(withCustom.listenPortFallback);

            SLEasyTierState *errored = [withCustom stateWithPhase:SLEasyTierPhaseError phaseString:@"error" error:@"boom"];
            assert(errored.customListenPort == 22000);
            assert(errored.listenPort == 12345);
            assert(errored.listenPortFallback);
        }

        // 4. EasyTier start config JSON includes listenPort and validates it
        {
            NSError *err = nil;
            NSString *defaultJSON = SLEasyTierBuildStartConfigJSON(@"sl-net", @"secret", @[@"tcp://node.example.com:11010"], @"iphone-sl-ios", 0, &err);
            assert(defaultJSON.length > 0 && err == nil);
            NSDictionary *defaultDict = [NSJSONSerialization JSONObjectWithData:[defaultJSON dataUsingEncoding:NSUTF8StringEncoding] options:0 error:nil];
            assert([defaultDict[@"listenPort"] isKindOfClass:NSNumber.class]);
            assert([defaultDict[@"listenPort"] integerValue] == 0);

            NSString *customJSON = SLEasyTierBuildStartConfigJSON(@"sl-net", @"secret", @[@"tcp://node.example.com:11010"], @"iphone-sl-ios", 15000, &err);
            assert(customJSON.length > 0 && err == nil);
            NSDictionary *customDict = [NSJSONSerialization JSONObjectWithData:[customJSON dataUsingEncoding:NSUTF8StringEncoding] options:0 error:nil];
            assert([customDict[@"listenPort"] integerValue] == 15000);

            err = nil;
            assert(SLEasyTierBuildStartConfigJSON(@"sl-net", @"secret", @[@"tcp://node.example.com:11010"], @"iphone-sl-ios", 80, &err) == nil);
            assert(err != nil);
        }

        // 5. Runtime selector dispatch compatibility (v0.4.1 legacy vs v0.5.0)
        {
            NSError *err = nil;
            assert(TailscaleApplyListenPortIfSupported(nil, 41643, &err) && err == nil);
            assert(!TailscaleApplyListenPortIfSupported(nil, 80, &err) && err != nil);

            err = nil;
            MockLegacyTsnetClient *legacyClient = [[MockLegacyTsnetClient alloc] init];
            assert(TailscaleApplyListenPortIfSupported(legacyClient, 41643, &err) && err == nil);
            assert(TailscaleApplyListenPortIfSupported(legacyClient, 0, &err) && err == nil);

            err = nil;
            MockV050TsnetClient *v050Client = [[MockV050TsnetClient alloc] init];
            assert(TailscaleApplyListenPortIfSupported(v050Client, 45678, &err) && err == nil);
            assert(v050Client.called && v050Client.receivedPort == 45678);

            v050Client.called = NO;
            assert(TailscaleApplyListenPortIfSupported(v050Client, 0, &err) && err == nil);
            assert(v050Client.called && v050Client.receivedPort == 0);

            v050Client.shouldFail = YES;
            err = nil;
            assert(!TailscaleApplyListenPortIfSupported(v050Client, 45678, &err));
            assert(err != nil && [err.localizedDescription isEqualToString:@"mock reject"]);

            // Fallback NSError is populated when native setListenPort:error: returns NO without setting error
            v050Client.omitErrorOnFailure = YES;
            err = nil;
            assert(!TailscaleApplyListenPortIfSupported(v050Client, 45678, &err));
            assert(err != nil && err.localizedDescription.length > 0);
        }

        // 6. TailscaleManager & SLEasyTierManager persistence & state stamping
        {
            NSString *suite = [NSString stringWithFormat:@"sl.mesh-listen-port.test.%@", NSUUID.UUID.UUIDString];
            NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:suite];

            // Corrupted persisted values sanitize to 0
            [defaults setInteger:80 forKey:@"SideLanternTailscaleCustomListenPort"];
            [defaults setInteger:70000 forKey:@"SideLanternEasyTierCustomListenPort"];

            TailscaleManager *ts = [[TailscaleManager alloc] initWithUserDefaults:defaults enableSystemObservers:NO];
            assert(ts.customListenPort == 0 && ts.state.customListenPort == 0);

            NSError *err = nil;
            assert(![ts setCustomListenPort:1023 error:&err completion:nil] && err != nil);
            assert(ts.customListenPort == 0);

            err = nil;
            __block BOOL tsDone = NO;
            assert([ts setCustomListenPort:42000 error:&err completion:^(NSError * _Nullable restartError) {
                assert(restartError == nil);
                tsDone = YES;
            }]);
            assert(err == nil && ts.customListenPort == 42000 && ts.state.customListenPort == 42000);
            assert([defaults integerForKey:@"SideLanternTailscaleCustomListenPort"] == 42000);
            waitForMainQueue();
            assert(tsDone);

            // Re-init reads persisted custom listen port
            TailscaleManager *tsReloaded = [[TailscaleManager alloc] initWithUserDefaults:defaults enableSystemObservers:NO];
            assert(tsReloaded.customListenPort == 42000 && tsReloaded.state.customListenPort == 42000);

            // publishState: preserves customListenPort from manager alongside native listenPort/fallback
            TailscaleState *tsNative = [TailscaleState stateFromJSONString:@"{\"phase\":\"running\",\"ip\":\"100.64.1.2\",\"listenPort\":52000,\"listenPortFallback\":true,\"peers\":[]}"];
            [tsReloaded publishState:tsNative];
            assert(tsReloaded.state.customListenPort == 42000);
            assert(tsReloaded.state.listenPort == 52000);
            assert(tsReloaded.state.listenPortFallback);

            // Reset Tailscale custom listen port to default (0)
            assert([tsReloaded setCustomListenPort:0 error:&err completion:nil]);
            assert(tsReloaded.customListenPort == 0 && tsReloaded.state.customListenPort == 0);
            assert([defaults integerForKey:@"SideLanternTailscaleCustomListenPort"] == 0);

            // EasyTierManager
            TestListenPortSecretStore *secretStore = [[TestListenPortSecretStore alloc] init];
            SLNetworkRouter *router = [[SLNetworkRouter alloc] initWithUserDefaults:defaults];
            SLEasyTierManager *et = [[SLEasyTierManager alloc] initWithUserDefaults:defaults
                                                                        secretStore:secretStore
                                                                             router:router
                                                              enableSystemObservers:NO];
            assert(et.customListenPort == 0 && et.state.customListenPort == 0);

            err = nil;
            assert(![et setCustomListenPort:65536 error:&err completion:nil] && err != nil);
            assert(et.customListenPort == 0);

            err = nil;
            __block BOOL etDone = NO;
            assert([et setCustomListenPort:18888 error:&err completion:^(NSError * _Nullable restartError) {
                assert(restartError == nil);
                etDone = YES;
            }]);
            assert(err == nil && et.customListenPort == 18888 && et.state.customListenPort == 18888);
            assert([defaults integerForKey:@"SideLanternEasyTierCustomListenPort"] == 18888);
            waitForMainQueue();
            assert(etDone);

            // publishState: preserves customListenPort from manager alongside native listenPort/fallback
            SLEasyTierState *native = [SLEasyTierState stateFromJSONString:@"{\"phase\":\"running\",\"signalingConnected\":true,\"ip\":\"10.126.126.4\",\"listenPort\":51000,\"listenPortFallback\":true,\"peers\":[]}"];
            [et publishState:native];
            assert(et.state.customListenPort == 18888);
            assert(et.state.listenPort == 51000);
            assert(et.state.listenPortFallback);

            SLEasyTierManager *etReloaded = [[SLEasyTierManager alloc] initWithUserDefaults:defaults
                                                                                secretStore:secretStore
                                                                                     router:router
                                                                      enableSystemObservers:NO];
            assert(etReloaded.customListenPort == 18888 && etReloaded.state.customListenPort == 18888);

            // Reset to default (0)
            assert([et setCustomListenPort:0 error:&err completion:nil]);
            assert(et.customListenPort == 0 && et.state.customListenPort == 0);
            assert([defaults integerForKey:@"SideLanternEasyTierCustomListenPort"] == 0);

            // CR round 1 & 2 regression: atomic _pendingListenPortRestart check inside drain lock
            {
                MockAvailableTailscaleManager *tsAvail = [[MockAvailableTailscaleManager alloc] initWithUserDefaults:defaults enableSystemObservers:NO];
                [tsAvail setValue:@YES forKey:@"_enabled"];
                [tsAvail setValue:@YES forKey:@"_isRecovering"];
                [tsAvail setValue:@YES forKey:@"_pendingListenPortRestart"];
                __block NSInteger tsCallbackCount = 0;
                __block NSError *tsSeenErr = nil;
                void (^cb1)(NSError *) = ^(NSError *e) { tsCallbackCount++; tsSeenErr = e; };
                void (^cb2)(NSError *) = ^(NSError *e) { tsCallbackCount++; (void)e; };
                NSMutableArray *tsQueue = [tsAvail valueForKey:@"_recoveryCompletions"];
                [tsQueue addObject:[cb1 copy]];
                [tsQueue addObject:[cb2 copy]];
                NSError *expectedTsErr = [NSError errorWithDomain:@"Test" code:503 userInfo:@{NSLocalizedDescriptionKey: @"ts restart fail"}];
                // First drain sees _pendingListenPortRestart==YES: clears it, keeps _isRecovering==YES, does NOT drain callbacks
                assert(![tsAvail drainRecoveryCompletionsIfIdleWithError:nil]);
                assert([[tsAvail valueForKey:@"_isRecovering"] boolValue]);
                assert(![[tsAvail valueForKey:@"_pendingListenPortRestart"] boolValue]);
                assert([[tsAvail valueForKey:@"_recoveryCompletions"] count] == 2);
                waitForMainQueue();
                assert(tsCallbackCount == 0);
                // Second drain sees _pendingListenPortRestart==NO: clears _isRecovering and drains all callbacks
                assert([tsAvail drainRecoveryCompletionsIfIdleWithError:expectedTsErr]);
                assert(![[tsAvail valueForKey:@"_isRecovering"] boolValue]);
                assert(![[tsAvail valueForKey:@"_pendingListenPortRestart"] boolValue]);
                assert([[tsAvail valueForKey:@"_recoveryCompletions"] count] == 0);
                waitForMainQueue();
                assert(tsCallbackCount == 2);
                assert([tsSeenErr.localizedDescription isEqualToString:@"ts restart fail"]);

                // EasyTier atomic drain check (also guards on _customPeers.count > 0 && !_shutdown)
                MockAvailableEasyTierManager *etAvail = [[MockAvailableEasyTierManager alloc] initWithUserDefaults:defaults
                                                                                                         secretStore:secretStore
                                                                                                              router:router
                                                                                               enableSystemObservers:NO];
                [etAvail setValue:@[@"tcp://node.example.com:11010"] forKey:@"_customPeers"];
                [etAvail setValue:@YES forKey:@"_enabled"];
                [etAvail setValue:@YES forKey:@"_isRecovering"];
                [etAvail setValue:@YES forKey:@"_pendingListenPortRestart"];
                __block NSInteger etCallbackCount = 0;
                __block NSError *etSeenErr = nil;
                void (^etCb1)(NSError *) = ^(NSError *e) { etCallbackCount++; etSeenErr = e; };
                void (^etCb2)(NSError *) = ^(NSError *e) { etCallbackCount++; (void)e; };
                NSMutableArray *etQueue = [etAvail valueForKey:@"_recoveryCompletions"];
                [etQueue addObject:[etCb1 copy]];
                [etQueue addObject:[etCb2 copy]];
                NSError *expectedEtErr = [NSError errorWithDomain:@"Test" code:503 userInfo:@{NSLocalizedDescriptionKey: @"et restart fail"}];
                assert(![etAvail drainRecoveryCompletionsIfIdleWithError:nil]);
                assert([[etAvail valueForKey:@"_isRecovering"] boolValue]);
                assert(![[etAvail valueForKey:@"_pendingListenPortRestart"] boolValue]);
                assert([[etAvail valueForKey:@"_recoveryCompletions"] count] == 2);
                waitForMainQueue();
                assert(etCallbackCount == 0);
                assert([etAvail drainRecoveryCompletionsIfIdleWithError:expectedEtErr]);
                assert(![[etAvail valueForKey:@"_isRecovering"] boolValue]);
                assert(![[etAvail valueForKey:@"_pendingListenPortRestart"] boolValue]);
                assert([[etAvail valueForKey:@"_recoveryCompletions"] count] == 0);
                waitForMainQueue();
                assert(etCallbackCount == 2);
                assert([etSeenErr.localizedDescription isEqualToString:@"et restart fail"]);

                // Disabled/shutdown managers do not defer drain on pending restart
                [tsAvail setValue:@NO forKey:@"_enabled"];
                [tsAvail setValue:@YES forKey:@"_isRecovering"];
                [tsAvail setValue:@YES forKey:@"_pendingListenPortRestart"];
                assert([tsAvail drainRecoveryCompletionsIfIdleWithError:nil]);
                assert(![[tsAvail valueForKey:@"_isRecovering"] boolValue]);
                assert(![[tsAvail valueForKey:@"_pendingListenPortRestart"] boolValue]);

                [etAvail setValue:@YES forKey:@"_shutdown"];
                [etAvail setValue:@YES forKey:@"_isRecovering"];
                [etAvail setValue:@YES forKey:@"_pendingListenPortRestart"];
                assert([etAvail drainRecoveryCompletionsIfIdleWithError:nil]);
                assert(![[etAvail valueForKey:@"_isRecovering"] boolValue]);
                assert(![[etAvail valueForKey:@"_pendingListenPortRestart"] boolValue]);
            }

            [defaults removePersistentDomainForName:suite];
        }

        // 7. Localized strings parity & presence check
        if (argc >= 2) {
            NSString *iosRoot = [NSString stringWithUTF8String:argv[1]];
            NSString *enPath = [iosRoot stringByAppendingPathComponent:@"Limelight/en.lproj/Devices.strings"];
            NSString *zhPath = [iosRoot stringByAppendingPathComponent:@"Limelight/zh-Hans.lproj/Devices.strings"];
            NSDictionary *enDict = [NSDictionary dictionaryWithContentsOfFile:enPath];
            NSDictionary *zhDict = [NSDictionary dictionaryWithContentsOfFile:zhPath];
            assert(enDict != nil && zhDict != nil);
            NSArray<NSString *> *requiredKeys = @[
                @"mesh.listen_port.active",
                @"mesh.listen_port.custom",
                @"mesh.listen_port.apply",
                @"mesh.listen_port.default_value",
                @"mesh.listen_port.placeholder",
                @"mesh.listen_port.udp",
                @"mesh.listen_port.udp_fallback",
                @"mesh.listen_port.udp_tcp",
                @"mesh.listen_port.udp_tcp_fallback",
                @"mesh.listen_port.fallback_unknown",
                @"mesh.listen_port.fallback_notice",
                @"mesh.listen_port.invalid",
                @"tailscale.listen_port.message",
                @"easytier.listen_port.message",
            ];
            for (NSString *key in requiredKeys) {
                assert([enDict[key] isKindOfClass:NSString.class] && [enDict[key] length] > 0);
                assert([zhDict[key] isKindOfClass:NSString.class] && [zhDict[key] length] > 0);
            }
            assert(enDict.count == zhDict.count);
        }

        puts("MeshListenPortCheck passed!");
    }
    return 0;
}
