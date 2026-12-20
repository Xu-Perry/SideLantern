/**
 * @file SLMicForwarder.m
 * @brief iOS/iPadOS mTLS WebSocket microphone forwarder, AVAudioEngine VoiceProcessingIO capture, and Opus encoder.
 */

#import "SLMicForwarder.h"
#import "HttpManager.h"
#import "HttpRequest.h"
#import "StreamModesResponse.h"
#if !TARGET_OS_TV
#import "Connection.h"
#import <AVFoundation/AVFoundation.h>
#endif

#include <mach/mach_time.h>
#include <math.h>
#include <stdatomic.h>
#include "opus.h"

static _Atomic BOOL SLMicCaptureActiveFlag = NO;

static NSTimeInterval SLMicMonotonicNow(void) {
    static mach_timebase_info_data_t timebase;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        mach_timebase_info(&timebase);
    });
    uint64_t ticks = mach_continuous_time();
    uint64_t ns = (ticks / timebase.denom) * timebase.numer + ((ticks % timebase.denom) * timebase.numer) / timebase.denom;
    return (NSTimeInterval)ns / 1000000000.0;
}

#if !TARGET_OS_TV
@interface SLMicForwarder () <NSURLSessionDelegate, NSURLSessionTaskDelegate, NSURLSessionWebSocketDelegate>
@end
#endif

@implementation SLMicForwarder {
    NSString *_hostAddress;
    unsigned short _httpsPort;
    NSData *_serverCert;
    BOOL _remoteRoute;

    dispatch_queue_t _queue;
    dispatch_queue_t _audioQueue;
    dispatch_queue_t _callbackQueue;

    SLMicStateMachine *_stateMachine;
    BOOL _keepBluetoothA2DP;
    BOOL _started;
    BOOL _stopped;
    BOOL _pausedForBackground;
    BOOL _probing;
    BOOL _wsConnecting;
    BOOL _wsConnected;
    BOOL _shouldCapture;
    BOOL _wasCapturing;
    BOOL _sentInitialState;
    SLMicMode _lastSentMode;
    BOOL _permissionRequestInFlight;
    NSInteger _reconnectAttempt;
    uint16_t _seq;
    NSTimeInterval _streamEpoch;
    NSUInteger _lastDispatchedLevelFrameCount;

    HttpManager *_httpManager;
    NSURLSession *_wsSession;
    NSURLSessionWebSocketTask *_wsTask;
    dispatch_source_t _pingTimer;
    dispatch_source_t _holdTimer;
    dispatch_source_t _reconnectTimer;
    dispatch_source_t _disabledReprobeTimer;

    SLMicStatusSnapshot *_latestSnapshot;
    _Atomic float _smoothedInputLevel;
    _Atomic uint64_t _captureGeneration;

#if !TARGET_OS_TV
    AVAudioEngine *_audioEngine;
    NSMutableData *_pcmAccumulator;
    OpusEncoder *_opusEncoder;
    BOOL _audioCapturing;
    BOOL _selfInitiatedSessionChange;
    BOOL _observersRegistered;
#endif
}

+ (BOOL)isAudioCaptureActive {
    return atomic_load(&SLMicCaptureActiveFlag);
}

+ (BOOL)evaluatePinnedServerTrust:(nullable SecTrustRef)serverTrust
                  expectedDERCert:(nullable NSData *)expectedCert {
    if (serverTrust == NULL || expectedCert.length == 0) {
        return NO;
    }
    NSArray *chain = CFBridgingRelease(SecTrustCopyCertificateChain(serverTrust));
    if (chain.count != 1) {
        return NO;
    }
    SecCertificateRef leaf = (__bridge SecCertificateRef)chain.firstObject;
    if (leaf == NULL) {
        return NO;
    }
    NSData *actualCertData = CFBridgingRelease(SecCertificateCopyData(leaf));
    if (actualCertData.length == 0) {
        return NO;
    }
    return [actualCertData isEqualToData:expectedCert];
}

- (instancetype)initWithHostAddress:(NSString *)hostAddress
                          httpsPort:(unsigned short)httpsPort
                         serverCert:(nullable NSData *)serverCert
                        remoteRoute:(BOOL)remoteRoute {
    self = [super init];
    if (self) {
        _hostAddress = [hostAddress copy];
        _httpsPort = httpsPort;
        _serverCert = [serverCert copy];
        _remoteRoute = remoteRoute;

        _queue = dispatch_queue_create("com.sidelantern.mic.forwarder", DISPATCH_QUEUE_SERIAL);
        _audioQueue = dispatch_queue_create("com.sidelantern.mic.audio", DISPATCH_QUEUE_SERIAL);
        _callbackQueue = dispatch_get_main_queue();

        SLMicMode initialMode = SLMicLoadModePreference(nil);
        _keepBluetoothA2DP = SLMicLoadKeepBluetoothA2DPPreference(nil);
        _stateMachine = [[SLMicStateMachine alloc] initWithInitialMode:initialMode];
        _lastSentMode = initialMode;
        _streamEpoch = SLMicMonotonicNow();
        _latestSnapshot = [_stateMachine snapshotAtTime:_streamEpoch inputLevel:0.0f];
        atomic_init(&_smoothedInputLevel, 0.0f);
        atomic_init(&_captureGeneration, 0);

        if (_hostAddress.length > 0 && _serverCert.length > 0) {
            _httpManager = [[HttpManager alloc] initWithAddress:_hostAddress
                                                      httpsPort:_httpsPort
                                                     serverCert:_serverCert];
            _httpManager.remoteRoute = _remoteRoute;
        }
#if !TARGET_OS_TV
        _pcmAccumulator = [NSMutableData dataWithCapacity:SLMicFrameSamples * sizeof(float) * 4];
        [self registerAudioSessionObservers];
#endif
    }
    return self;
}

- (void)dealloc {
#if !TARGET_OS_TV
    [self unregisterAudioSessionObservers];
#endif
    [self cancelTimersOnQueue];
    if (_wsTask != nil) {
        [_wsTask cancelWithCloseCode:NSURLSessionWebSocketCloseCodeNormalClosure reason:nil];
        _wsTask = nil;
    }
    if (_wsSession != nil) {
        [_wsSession invalidateAndCancel];
        _wsSession = nil;
    }
#if !TARGET_OS_TV
    if (_audioEngine != nil) {
        [_audioEngine.inputNode removeTapOnBus:0];
        [_audioEngine stop];
        _audioEngine = nil;
    }
    if (_opusEncoder != NULL) {
        opus_encoder_destroy(_opusEncoder);
        _opusEncoder = NULL;
    }
    if (atomic_exchange(&SLMicCaptureActiveFlag, NO)) {
        [[AVAudioSession sharedInstance] setCategory:AVAudioSessionCategoryPlayback
                                         withOptions:AVAudioSessionCategoryOptionMixWithOthers
                                               error:nil];
    }
#endif
}

- (SLMicStatusSnapshot *)statusSnapshot {
    __block SLMicStatusSnapshot *snap = nil;
    dispatch_sync(_queue, ^{
        snap = [self->_latestSnapshot copy];
    });
    return snap;
}

- (void)start {
#if TARGET_OS_TV
    return;
#else
    dispatch_async(_queue, ^{
        if (self->_stopped || self->_started) {
            return;
        }
        if (self->_hostAddress.length == 0 || self->_serverCert.length == 0 || self->_httpManager == nil) {
            Log(LOG_W, @"Mic forwarder skipped start: missing host address or pinned server certificate");
            return;
        }
        self->_started = YES;
        self->_pausedForBackground = NO;
        [self probeCapabilitiesOnQueue];
    });
#endif
}

- (void)stop {
#if TARGET_OS_TV
    return;
#else
    dispatch_async(_queue, ^{
        if (self->_stopped) {
            return;
        }
        self->_stopped = YES;
        self->_started = NO;
        [self cancelTimersOnQueue];
        [self->_httpManager cancelActiveRequests];
        [self tearDownWebSocketOnQueueWithCode:NSURLSessionWebSocketCloseCodeNormalClosure reason:@"stream_ended"];
        [self->_stateMachine setWsConnected:NO];
        [self stopAudioCaptureIfNeededOnQueueSendEOU:NO];
        [self publishSnapshotOnQueue];
    });
#endif
}

- (void)pauseForBackground {
#if TARGET_OS_TV
    return;
#else
    dispatch_async(_queue, ^{
        if (self->_stopped || self->_pausedForBackground) {
            return;
        }
        self->_pausedForBackground = YES;
        [self cancelTimersOnQueue];
        [self stopAudioCaptureIfNeededOnQueueSendEOU:YES];
        if (self->_wsConnected && self->_wsTask != nil) {
            NSString *stateJSON = SLMicBuildMicStateJSON(NO, self->_stateMachine.mode);
            NSURLSessionWebSocketMessage *msg = [[NSURLSessionWebSocketMessage alloc] initWithString:stateJSON];
            [self->_wsTask sendMessage:msg completionHandler:^(NSError * _Nullable error) {
                (void)error;
            }];
        }
        [self tearDownWebSocketOnQueueWithCode:NSURLSessionWebSocketCloseCodeNormalClosure reason:@"background"];
        [self->_stateMachine setWsConnected:NO];
        [self publishSnapshotOnQueue];
    });
#endif
}

- (void)resumeFromBackground {
#if TARGET_OS_TV
    return;
#else
    dispatch_async(_queue, ^{
        if (self->_stopped || !self->_started || !self->_pausedForBackground) {
            return;
        }
        self->_pausedForBackground = NO;
        self->_reconnectAttempt = 0;
        if (self->_stateMachine.supported) {
            [self connectWebSocketOnQueue];
        } else if (!self->_probing) {
            [self probeCapabilitiesOnQueue];
        }
    });
#endif
}

- (void)setMode:(SLMicMode)mode {
    SLMicSaveModePreference(mode, nil);
#if !TARGET_OS_TV
    dispatch_async(_queue, ^{
        [self->_stateMachine setMode:mode];
        if (mode != SLMicModeOff && self->_stateMachine.permissionDenied) {
            AVAudioSessionRecordPermission perm = [AVAudioSession sharedInstance].recordPermission;
            if (perm == AVAudioSessionRecordPermissionGranted) {
                [self->_stateMachine setPermissionDenied:NO];
            }
        }
        [self evaluateStateAndSyncOnQueue];
    });
#endif
}

- (void)toggleMuteOrManual {
#if !TARGET_OS_TV
    dispatch_async(_queue, ^{
        [self->_stateMachine toggleMuteOrManual];
        SLMicSaveModePreference(self->_stateMachine.mode, nil);
        if (self->_stateMachine.permissionDenied) {
            AVAudioSessionRecordPermission perm = [AVAudioSession sharedInstance].recordPermission;
            if (perm == AVAudioSessionRecordPermissionGranted) {
                [self->_stateMachine setPermissionDenied:NO];
            }
        }
        [self evaluateStateAndSyncOnQueue];
    });
#endif
}

- (void)setKeepBluetoothA2DP:(BOOL)keepA2DP {
    SLMicSaveKeepBluetoothA2DPPreference(keepA2DP, nil);
#if !TARGET_OS_TV
    dispatch_async(_queue, ^{
        if (self->_keepBluetoothA2DP == keepA2DP) {
            return;
        }
        self->_keepBluetoothA2DP = keepA2DP;
        if (self->_shouldCapture) {
            __weak typeof(self) weakSelf = self;
            dispatch_async(self->_audioQueue, ^{
                SLMicForwarder *strongSelf = weakSelf;
                if (strongSelf == nil || !strongSelf->_audioCapturing) {
                    return;
                }
                [strongSelf restartAudioCaptureForOptionsChangeOnAudioQueueWithKeepA2DP:keepA2DP];
            });
        }
    });
#endif
}

#if !TARGET_OS_TV

#pragma mark - Capability Probe & WSS Connection (on _queue)

- (void)probeCapabilitiesOnQueue {
    if (_stopped || _pausedForBackground || _probing) {
        return;
    }
    _probing = YES;
    HttpManager *http = _httpManager;
    __weak typeof(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        StreamModesResponse *modes = [[StreamModesResponse alloc] init];
        NSURLRequest *req = [http newStreamModesRequest];
        if (req != nil) {
            [http executeRequestSynchronously:[HttpRequest requestForResponse:modes withUrlRequest:req]];
        }
        SLMicForwarder *strongSelf = weakSelf;
        if (strongSelf == nil) {
            return;
        }
        dispatch_async(strongSelf->_queue, ^{
            strongSelf->_probing = NO;
            if (strongSelf->_stopped) {
                return;
            }
            if (!modes.supportsMicForwarding) {
                // Stock Sunshine host or endpoint without mic_version: silently disable with zero error UI.
                [strongSelf->_stateMachine setSupported:NO hostEnabled:NO driverReady:NO autoTrigger:NO];
                [strongSelf publishSnapshotOnQueue];
                return;
            }
            [strongSelf->_stateMachine setSupported:YES
                                        hostEnabled:modes.micEnabled
                                        driverReady:modes.micDriverReady
                                        autoTrigger:modes.micAutoTrigger];
            [strongSelf publishSnapshotOnQueue];
            if (strongSelf->_pausedForBackground) {
                return;
            }
            if (modes.micEnabled) {
                [strongSelf connectWebSocketOnQueue];
            } else {
                [strongSelf scheduleDisabledReprobeOnQueue];
            }
        });
    });
}

- (void)scheduleDisabledReprobeOnQueue {
    if (_stopped || _pausedForBackground) {
        return;
    }
    if (_disabledReprobeTimer != nil) {
        dispatch_source_cancel(_disabledReprobeTimer);
        _disabledReprobeTimer = nil;
    }
    dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, _queue);
    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(3.5 * NSEC_PER_SEC)), DISPATCH_TIME_FOREVER, (uint64_t)(0.3 * NSEC_PER_SEC));
    __weak typeof(self) weakSelf = self;
    dispatch_source_set_event_handler(timer, ^{
        SLMicForwarder *strongSelf = weakSelf;
        if (strongSelf == nil) {
            return;
        }
        if (strongSelf->_disabledReprobeTimer == timer) {
            dispatch_source_cancel(timer);
            strongSelf->_disabledReprobeTimer = nil;
        }
        [strongSelf probeCapabilitiesOnQueue];
    });
    _disabledReprobeTimer = timer;
    dispatch_resume(timer);
}

- (void)connectWebSocketOnQueue {
    if (_stopped || _pausedForBackground || _wsConnecting || _wsConnected) {
        return;
    }
    if (_serverCert.length == 0) {
        Log(LOG_E, @"Mic WSS refused: missing pinned server certificate");
        return;
    }
    NSURL *wsURL = [_httpManager micWebSocketURL];
    if (wsURL == nil) {
        Log(LOG_W, @"Mic WSS refused: could not build WSS URL");
        return;
    }

    [self tearDownWebSocketOnQueueWithCode:NSURLSessionWebSocketCloseCodeNormalClosure reason:nil];

    NSURLSessionConfiguration *config = [HttpManager ephemeralDirectSessionConfiguration];
    config.URLCache = nil;
    config.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
    config.timeoutIntervalForRequest = _remoteRoute ? 12.0 : 5.0;

    _wsSession = [NSURLSession sessionWithConfiguration:config delegate:self delegateQueue:nil];
    NSURLRequest *request = [NSURLRequest requestWithURL:wsURL
                                             cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                         timeoutInterval:_remoteRoute ? 12.0 : 5.0];
    NSURLSessionWebSocketTask *task = [_wsSession webSocketTaskWithRequest:request];
    task.maximumMessageSize = 65536;
    _wsTask = task;
    _wsConnecting = YES;
    _sentInitialState = NO;
    [self armReceiveLoopForTask:task];
    [task resume];
}

- (void)armReceiveLoopForTask:(NSURLSessionWebSocketTask *)task {
    __weak typeof(self) weakSelf = self;
    __weak NSURLSessionWebSocketTask *weakTask = task;
    [task receiveMessageWithCompletionHandler:^(NSURLSessionWebSocketMessage * _Nullable message, NSError * _Nullable error) {
        SLMicForwarder *strongSelf = weakSelf;
        if (strongSelf == nil) {
            return;
        }
        dispatch_async(strongSelf->_queue, ^{
            NSURLSessionWebSocketTask *strongTask = weakTask;
            if (strongSelf->_stopped || strongTask == nil || strongSelf->_wsTask != strongTask) {
                return;
            }
            if (error != nil) {
                [strongSelf handleWebSocketDisconnectedOnQueueForTask:strongTask error:error closeCode:NSURLSessionWebSocketCloseCodeAbnormalClosure reason:nil];
                return;
            }
            if (message.type == NSURLSessionWebSocketMessageTypeString && message.string != nil) {
                [strongSelf handleInboundTextMessageOnQueue:message.string];
            }
            [strongSelf armReceiveLoopForTask:strongTask];
        });
    }];
}

- (void)tearDownWebSocketOnQueueWithCode:(NSURLSessionWebSocketCloseCode)code reason:(nullable NSString *)reason {
    if (_pingTimer != nil) {
        dispatch_source_cancel(_pingTimer);
        _pingTimer = nil;
    }
    _wsConnecting = NO;
    _wsConnected = NO;
    NSURLSessionWebSocketTask *task = _wsTask;
    NSURLSession *session = _wsSession;
    _wsTask = nil;
    _wsSession = nil;
    if (task != nil) {
        NSData *reasonData = reason.length > 0 ? [reason dataUsingEncoding:NSUTF8StringEncoding] : nil;
        [task cancelWithCloseCode:code reason:reasonData];
    }
    if (session != nil) {
        [session invalidateAndCancel];
    }
}

- (void)cancelTimersOnQueue {
    if (_pingTimer != nil) {
        dispatch_source_cancel(_pingTimer);
        _pingTimer = nil;
    }
    if (_holdTimer != nil) {
        dispatch_source_cancel(_holdTimer);
        _holdTimer = nil;
    }
    if (_reconnectTimer != nil) {
        dispatch_source_cancel(_reconnectTimer);
        _reconnectTimer = nil;
    }
    if (_disabledReprobeTimer != nil) {
        dispatch_source_cancel(_disabledReprobeTimer);
        _disabledReprobeTimer = nil;
    }
}

- (void)startPingTimerOnQueue {
    if (_pingTimer != nil) {
        dispatch_source_cancel(_pingTimer);
        _pingTimer = nil;
    }
    dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, _queue);
    uint64_t intervalNs = (uint64_t)(SLMicPingIntervalSeconds * NSEC_PER_SEC);
    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, (int64_t)intervalNs), intervalNs, intervalNs / 10);
    __weak typeof(self) weakSelf = self;
    dispatch_source_set_event_handler(timer, ^{
        SLMicForwarder *strongSelf = weakSelf;
        if (strongSelf == nil || strongSelf->_stopped || !strongSelf->_wsConnected || strongSelf->_wsTask == nil) {
            return;
        }
        uint64_t tsMs = (uint64_t)(NSDate.date.timeIntervalSince1970 * 1000.0);
        NSString *pingJSON = SLMicBuildPingJSON(tsMs);
        NSURLSessionWebSocketMessage *msg = [[NSURLSessionWebSocketMessage alloc] initWithString:pingJSON];
        [strongSelf->_wsTask sendMessage:msg completionHandler:^(NSError * _Nullable error) {
            if (error != nil) {
                Log(LOG_D, @"Mic WSS ping send failed: %@", error.localizedDescription);
            }
        }];
    });
    _pingTimer = timer;
    dispatch_resume(timer);
}

- (void)scheduleHoldEvaluationTimerOnQueueWithMs:(uint32_t)holdMs {
    if (_holdTimer != nil) {
        dispatch_source_cancel(_holdTimer);
        _holdTimer = nil;
    }
    if (holdMs == 0) {
        return;
    }
    dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, _queue);
    uint64_t delayNs = (uint64_t)holdMs * NSEC_PER_MSEC + 20 * NSEC_PER_MSEC;
    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, (int64_t)delayNs), DISPATCH_TIME_FOREVER, 20 * NSEC_PER_MSEC);
    __weak typeof(self) weakSelf = self;
    dispatch_source_set_event_handler(timer, ^{
        SLMicForwarder *strongSelf = weakSelf;
        if (strongSelf == nil) {
            return;
        }
        if (strongSelf->_holdTimer == timer) {
            dispatch_source_cancel(timer);
            strongSelf->_holdTimer = nil;
        }
        [strongSelf evaluateStateAndSyncOnQueue];
    });
    _holdTimer = timer;
    dispatch_resume(timer);
}

- (void)scheduleReconnectOnQueue {
    if (_stopped || _pausedForBackground || _reconnectTimer != nil) {
        return;
    }
    if (!_stateMachine.supported || !_stateMachine.hostEnabled) {
        return;
    }
    NSTimeInterval delay = MIN(5.0, 0.5 * pow(2.0, (double)MIN(_reconnectAttempt, 4)));
    _reconnectAttempt++;
    dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, _queue);
    uint64_t delayNs = (uint64_t)(delay * NSEC_PER_SEC);
    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, (int64_t)delayNs), DISPATCH_TIME_FOREVER, delayNs / 10);
    __weak typeof(self) weakSelf = self;
    dispatch_source_set_event_handler(timer, ^{
        SLMicForwarder *strongSelf = weakSelf;
        if (strongSelf == nil) {
            return;
        }
        if (strongSelf->_reconnectTimer == timer) {
            dispatch_source_cancel(timer);
            strongSelf->_reconnectTimer = nil;
        }
        [strongSelf connectWebSocketOnQueue];
    });
    _reconnectTimer = timer;
    dispatch_resume(timer);
}

- (void)handleInboundTextMessageOnQueue:(NSString *)text {
    SLMicControlMessage *msg = [SLMicControlMessage parseJSONString:text];
    if (msg == nil) {
        return;
    }
    switch (msg.type) {
        case SLMicControlMessageTypeHello: {
            BOOL driverReady = msg.hasDriverReady ? msg.driverReady : _stateMachine.driverReady;
            BOOL autoTrigger = msg.hasAutoTrigger ? msg.autoTrigger : _stateMachine.autoTrigger;
            [_stateMachine setSupported:YES hostEnabled:YES driverReady:driverReady autoTrigger:autoTrigger];
            [self evaluateStateAndSyncOnQueue];
            break;
        }
        case SLMicControlMessageTypeMicDemand: {
            NSTimeInterval now = SLMicMonotonicNow();
            [_stateMachine onHostDemandActive:msg.demandActive holdHintMs:msg.holdHintMs atTime:now];
            if (!msg.demandActive && msg.holdHintMs > 0) {
                [self scheduleHoldEvaluationTimerOnQueueWithMs:msg.holdHintMs];
            } else if (msg.demandActive && _holdTimer != nil) {
                dispatch_source_cancel(_holdTimer);
                _holdTimer = nil;
            }
            [self evaluateStateAndSyncOnQueue];
            break;
        }
        case SLMicControlMessageTypeStatus: {
            if ([msg.statusState isEqualToString:@"driver_missing"]) {
                [_stateMachine setSupported:YES hostEnabled:YES driverReady:NO autoTrigger:_stateMachine.autoTrigger];
                [self evaluateStateAndSyncOnQueue];
            } else if ([msg.statusState isEqualToString:@"streaming"] || [msg.statusState isEqualToString:@"idle"]) {
                if (!_stateMachine.driverReady) {
                    [_stateMachine setSupported:YES hostEnabled:YES driverReady:YES autoTrigger:_stateMachine.autoTrigger];
                    [self evaluateStateAndSyncOnQueue];
                }
            }
            break;
        }
        case SLMicControlMessageTypePong:
        case SLMicControlMessageTypeUnknown:
            break;
    }
}

- (void)handleWebSocketDisconnectedOnQueueForTask:(NSURLSessionWebSocketTask *)task
                                            error:(nullable NSError *)error
                                        closeCode:(NSURLSessionWebSocketCloseCode)closeCode
                                           reason:(nullable NSData *)reasonData {
    if (_wsTask != task) {
        return;
    }
    NSInteger httpStatus = 0;
    if ([task.response isKindOfClass:NSHTTPURLResponse.class]) {
        httpStatus = [(NSHTTPURLResponse *)task.response statusCode];
    }
    NSString *closeReason = reasonData.length > 0
        ? [[NSString alloc] initWithData:reasonData encoding:NSUTF8StringEncoding]
        : nil;

    [self tearDownWebSocketOnQueueWithCode:NSURLSessionWebSocketCloseCodeNormalClosure reason:nil];
    [_stateMachine setWsConnected:NO];
    [self stopAudioCaptureIfNeededOnQueueSendEOU:NO];

    if (_stopped || _pausedForBackground) {
        [self publishSnapshotOnQueue];
        return;
    }

    if (httpStatus == 404 || httpStatus == 401) {
        [_stateMachine setSupported:NO hostEnabled:NO driverReady:NO autoTrigger:NO];
        [self publishSnapshotOnQueue];
        return;
    }
    if (httpStatus == 403 || [closeReason isEqualToString:@"mic_disabled"]) {
        [_stateMachine setSupported:YES hostEnabled:NO driverReady:_stateMachine.driverReady autoTrigger:_stateMachine.autoTrigger];
        [self publishSnapshotOnQueue];
        [self scheduleDisabledReprobeOnQueue];
        return;
    }

    (void)error;
    (void)closeCode;
    [self publishSnapshotOnQueue];
    [self scheduleReconnectOnQueue];
}

#pragma mark - State Evaluation & Audio Coordination (on _queue)

- (void)evaluateStateAndSyncOnQueue {
    NSTimeInterval now = SLMicMonotonicNow();
    BOOL wantCapture = [_stateMachine evaluateCaptureAtTime:now];
    _shouldCapture = wantCapture;

    if (wantCapture && !_wasCapturing) {
        [self requestPermissionAndStartCaptureOnQueue];
    } else if (!wantCapture && _wasCapturing) {
        [self stopAudioCaptureIfNeededOnQueueSendEOU:YES];
    }

    if (_wsConnected && _wsTask != nil && (!_sentInitialState || _lastSentMode != _stateMachine.mode)) {
        [self sendMicStateOnQueue:_wasCapturing];
    }

    [self publishSnapshotOnQueue];
}

- (void)requestPermissionAndStartCaptureOnQueue {
    AVAudioSessionRecordPermission perm = [AVAudioSession sharedInstance].recordPermission;
    if (perm == AVAudioSessionRecordPermissionDenied) {
        [_stateMachine setPermissionDenied:YES];
        [self publishSnapshotOnQueue];
        return;
    }
    if (perm == AVAudioSessionRecordPermissionUndetermined) {
        if (_permissionRequestInFlight) {
            return;
        }
        _permissionRequestInFlight = YES;
        __weak typeof(self) weakSelf = self;
        [[AVAudioSession sharedInstance] requestRecordPermission:^(BOOL granted) {
            SLMicForwarder *strongSelf = weakSelf;
            if (strongSelf == nil) {
                return;
            }
            dispatch_async(strongSelf->_queue, ^{
                strongSelf->_permissionRequestInFlight = NO;
                if (strongSelf->_stopped) {
                    return;
                }
                [strongSelf->_stateMachine setPermissionDenied:!granted];
                if (granted && [strongSelf->_stateMachine evaluateCaptureAtTime:SLMicMonotonicNow()]) {
                    [strongSelf startAudioCaptureOnQueue];
                } else {
                    [strongSelf publishSnapshotOnQueue];
                }
            });
        }];
        return;
    }
    [_stateMachine setPermissionDenied:NO];
    [self startAudioCaptureOnQueue];
}

- (void)startAudioCaptureOnQueue {
    if (_stopped || _pausedForBackground || _wasCapturing) {
        return;
    }
    _wasCapturing = YES;
    [_stateMachine setCaptureError:NO];
    if (_wsConnected && _wsTask != nil) {
        [self sendMicStateOnQueue:YES];
    }
    [self publishSnapshotOnQueue];

    BOOL keepA2DP = _keepBluetoothA2DP;
    uint64_t gen = atomic_fetch_add(&_captureGeneration, 1) + 1;
    __weak typeof(self) weakSelf = self;
    dispatch_async(_audioQueue, ^{
        SLMicForwarder *strongSelf = weakSelf;
        if (strongSelf == nil) {
            return;
        }
        BOOL ok = [strongSelf startCaptureEngineOnAudioQueueWithKeepA2DP:keepA2DP captureGeneration:gen];
        if (!ok) {
            dispatch_async(strongSelf->_queue, ^{
                if (strongSelf->_stopped) {
                    return;
                }
                strongSelf->_wasCapturing = NO;
                [strongSelf->_stateMachine setCaptureError:YES];
                if (strongSelf->_wsConnected && strongSelf->_wsTask != nil) {
                    [strongSelf sendMicStateOnQueue:NO];
                }
                [strongSelf publishSnapshotOnQueue];
            });
        }
    });
}

- (void)stopAudioCaptureIfNeededOnQueueSendEOU:(BOOL)sendEOU {
    if (!_wasCapturing) {
        return;
    }
    _wasCapturing = NO;
    atomic_store(&_smoothedInputLevel, 0.0f);
    atomic_fetch_add(&_captureGeneration, 1);

    dispatch_async(_audioQueue, ^{
        [self stopCaptureEngineOnAudioQueue];
    });

    if (sendEOU && _wsConnected && _wsTask != nil) {
        uint32_t tsMs = (uint32_t)((SLMicMonotonicNow() - _streamEpoch) * 1000.0);
        NSData *eouFrame = SLMicBuildAudioFrame(SLMicFlagDtxSilence | SLMicFlagEndOfUtterance, _seq++, tsMs, nil);
        NSURLSessionWebSocketMessage *audioMsg = [[NSURLSessionWebSocketMessage alloc] initWithData:eouFrame];
        [_wsTask sendMessage:audioMsg completionHandler:^(NSError * _Nullable error) {
            (void)error;
        }];
        [self sendMicStateOnQueue:NO];
    }
}

- (void)sendMicStateOnQueue:(BOOL)capturing {
    if (!_wsConnected || _wsTask == nil) {
        return;
    }
    _sentInitialState = YES;
    _lastSentMode = _stateMachine.mode;
    NSString *json = SLMicBuildMicStateJSON(capturing, _stateMachine.mode);
    NSURLSessionWebSocketMessage *msg = [[NSURLSessionWebSocketMessage alloc] initWithString:json];
    [_wsTask sendMessage:msg completionHandler:^(NSError * _Nullable error) {
        if (error != nil) {
            Log(LOG_D, @"Mic WSS mic_state send failed: %@", error.localizedDescription);
        }
    }];
}

- (void)publishSnapshotOnQueue {
    float level = atomic_load(&_smoothedInputLevel);
    SLMicStatusSnapshot *snap = [_stateMachine snapshotAtTime:SLMicMonotonicNow() inputLevel:level];
    _latestSnapshot = snap;
    void (^handler)(SLMicStatusSnapshot *) = self.statusChangedHandler;
    if (handler != nil) {
        SLMicStatusSnapshot *copy = [snap copy];
        dispatch_async(_callbackQueue, ^{
            handler(copy);
        });
    }
}

- (void)sendEncodedOpusPacketOnQueue:(NSData *)opusPacket
                     normalizedLevel:(float)normLevel
                   captureGeneration:(uint64_t)gen {
    if (_stopped || _pausedForBackground || !_wasCapturing || !_wsConnected || _wsTask == nil) {
        return;
    }
    if (gen != atomic_load(&_captureGeneration)) {
        return;
    }
    uint8_t flags = (normLevel > 0.015f) ? SLMicFlagVadSpeech : 0;
    if (opusPacket.length <= 2) {
        flags |= SLMicFlagDtxSilence;
    }
    uint32_t tsMs = (uint32_t)MAX(0.0, (SLMicMonotonicNow() - _streamEpoch) * 1000.0);
    NSData *frame = SLMicBuildAudioFrame(flags, _seq++, tsMs, opusPacket);
    NSURLSessionWebSocketMessage *msg = [[NSURLSessionWebSocketMessage alloc] initWithData:frame];
    [_wsTask sendMessage:msg completionHandler:^(NSError * _Nullable error) {
        if (error != nil) {
            Log(LOG_D, @"Mic WSS audio frame send failed: %@", error.localizedDescription);
        }
    }];
    _lastDispatchedLevelFrameCount++;
    if (_lastDispatchedLevelFrameCount >= 5) {
        _lastDispatchedLevelFrameCount = 0;
        [self publishSnapshotOnQueue];
    }
}

#pragma mark - Audio Capture & Opus Encoding (on _audioQueue)

- (BOOL)ensureOpusEncoderOnAudioQueue {
    if (_opusEncoder != NULL) {
        opus_encoder_ctl(_opusEncoder, OPUS_RESET_STATE);
        return YES;
    }
    int err = OPUS_OK;
    OpusEncoder *encoder = opus_encoder_create(SLMicSampleRateHz, SLMicChannels, OPUS_APPLICATION_VOIP, &err);
    if (encoder == NULL || err != OPUS_OK) {
        Log(LOG_E, @"Mic Opus encoder creation failed (%d)", err);
        return NO;
    }
    opus_encoder_ctl(encoder, OPUS_SET_BITRATE(SLMicOpusBitrateBps));
    opus_encoder_ctl(encoder, OPUS_SET_VBR(1));
    opus_encoder_ctl(encoder, OPUS_SET_VBR_CONSTRAINT(1));
    opus_encoder_ctl(encoder, OPUS_SET_INBAND_FEC(1));
    opus_encoder_ctl(encoder, OPUS_SET_DTX(1));
    opus_encoder_ctl(encoder, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    _opusEncoder = encoder;
    return YES;
}

- (AVAudioSessionCategoryOptions)audioSessionOptionsWithKeepA2DP:(BOOL)keepA2DP {
    AVAudioSessionCategoryOptions options = AVAudioSessionCategoryOptionDefaultToSpeaker;
    if (keepA2DP) {
        options |= AVAudioSessionCategoryOptionAllowBluetoothA2DP;
    } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        options |= AVAudioSessionCategoryOptionAllowBluetooth;
#pragma clang diagnostic pop
    }
    return options;
}

- (BOOL)startCaptureEngineOnAudioQueueWithKeepA2DP:(BOOL)keepA2DP captureGeneration:(uint64_t)gen {
    if (gen != atomic_load(&_captureGeneration)) {
        return NO;
    }
    if (![self ensureOpusEncoderOnAudioQueue]) {
        return NO;
    }
    [_pcmAccumulator setLength:0];

    [Connection prepareAudioForSessionChange];
    atomic_store(&SLMicCaptureActiveFlag, YES);
    BOOL started = NO;
    AVAudioEngine *engine = nil;
    @try {
        _selfInitiatedSessionChange = YES;
        AVAudioSession *session = [AVAudioSession sharedInstance];
        NSError *sessionError = nil;
        AVAudioSessionCategoryOptions options = [self audioSessionOptionsWithKeepA2DP:keepA2DP];
        if (![session setCategory:AVAudioSessionCategoryPlayAndRecord
                             mode:AVAudioSessionModeVoiceChat
                          options:options
                            error:&sessionError]) {
            Log(LOG_E, @"Mic failed to set AVAudioSession PlayAndRecord/VoiceChat: %@", sessionError);
            return NO;
        }
        NSError *activeError = nil;
        if (![session setActive:YES error:&activeError]) {
            Log(LOG_E, @"Mic failed to activate AVAudioSession: %@", activeError);
            return NO;
        }

        engine = [[AVAudioEngine alloc] init];
        AVAudioInputNode *inputNode = engine.inputNode;
        NSError *vpError = nil;
        if (![inputNode setVoiceProcessingEnabled:YES error:&vpError]) {
            Log(LOG_W, @"Mic VoiceProcessingIO unavailable (falling back to standard input): %@", vpError);
        }

        AVAudioFormat *inputFormat = [inputNode outputFormatForBus:0];
        if (inputFormat == nil || inputFormat.sampleRate <= 0 || inputFormat.channelCount == 0) {
            Log(LOG_E, @"Mic input node returned invalid format: %@", inputFormat);
            return NO;
        }

        AVAudioFormat *targetFormat = [[AVAudioFormat alloc] initWithCommonFormat:AVAudioPCMFormatFloat32
                                                                       sampleRate:(double)SLMicSampleRateHz
                                                                         channels:(AVAudioChannelCount)SLMicChannels
                                                                      interleaved:NO];
        if (targetFormat == nil) {
            return NO;
        }

        BOOL needsConvert = (fabs(inputFormat.sampleRate - targetFormat.sampleRate) > 0.5) ||
                            (inputFormat.channelCount != targetFormat.channelCount) ||
                            (inputFormat.commonFormat != AVAudioPCMFormatFloat32) ||
                            inputFormat.isInterleaved;
        AVAudioConverter *converter = needsConvert
            ? [[AVAudioConverter alloc] initFromFormat:inputFormat toFormat:targetFormat]
            : nil;
        if (needsConvert && converter == nil) {
            Log(LOG_E, @"Mic failed to initialize AVAudioConverter from %@ to %@", inputFormat, targetFormat);
            return NO;
        }

        AVAudioFrameCount tapFrames = (AVAudioFrameCount)MAX(256, lround(inputFormat.sampleRate * 0.02));
        __weak typeof(self) weakSelf = self;
        [inputNode installTapOnBus:0
                        bufferSize:tapFrames
                            format:inputFormat
                             block:^(AVAudioPCMBuffer * _Nonnull buffer, AVAudioTime * _Nonnull when) {
            (void)when;
            if (buffer.frameLength == 0) {
                return;
            }
            NSData *pcmData = nil;
            if (!needsConvert && buffer.floatChannelData != NULL) {
                pcmData = [NSData dataWithBytes:buffer.floatChannelData[0]
                                         length:(NSUInteger)buffer.frameLength * sizeof(float)];
            } else if (converter != nil) {
                AVAudioFrameCount outCapacity = (AVAudioFrameCount)ceil((double)buffer.frameLength * (targetFormat.sampleRate / MAX(1.0, buffer.format.sampleRate))) + 64;
                AVAudioPCMBuffer *outBuffer = [[AVAudioPCMBuffer alloc] initWithPCMFormat:targetFormat frameCapacity:outCapacity];
                __block BOOL fed = NO;
                NSError *convError = nil;
                AVAudioConverterOutputStatus status = [converter convertToBuffer:outBuffer
                                                                           error:&convError
                                                              withInputFromBlock:^AVAudioBuffer * _Nullable(AVAudioPacketCount inNumPackets, AVAudioConverterInputStatus * _Nonnull outStatus) {
                    (void)inNumPackets;
                    if (!fed) {
                        fed = YES;
                        *outStatus = AVAudioConverterInputStatus_HaveData;
                        return buffer;
                    }
                    *outStatus = AVAudioConverterInputStatus_NoDataNow;
                    return nil;
                }];
                if (status == AVAudioConverterOutputStatus_Error ||
                    outBuffer.frameLength == 0 ||
                    outBuffer.floatChannelData == NULL) {
                    return;
                }
                pcmData = [NSData dataWithBytes:outBuffer.floatChannelData[0]
                                         length:(NSUInteger)outBuffer.frameLength * sizeof(float)];
            }
            if (pcmData.length == 0) {
                return;
            }
            SLMicForwarder *strongSelf = weakSelf;
            if (strongSelf == nil) {
                return;
            }
            dispatch_async(strongSelf->_audioQueue, ^{
                [strongSelf encodeAndEmitPCMDataOnAudioQueue:pcmData captureGeneration:gen];
            });
        }];

        [engine prepare];
        NSError *startError = nil;
        if (![engine startAndReturnError:&startError]) {
            Log(LOG_E, @"Mic failed to start AVAudioEngine: %@", startError);
            [inputNode removeTapOnBus:0];
            [engine stop];
            return NO;
        }

        _audioEngine = engine;
        _audioCapturing = YES;
        started = YES;
    } @catch (NSException *exception) {
        Log(LOG_E, @"Mic audio capture exception: %@", exception.reason);
        if (engine != nil) {
            [engine.inputNode removeTapOnBus:0];
            [engine stop];
        }
        started = NO;
    } @finally {
        _selfInitiatedSessionChange = NO;
        if (!started) {
            _audioCapturing = NO;
            _audioEngine = nil;
            atomic_store(&SLMicCaptureActiveFlag, NO);
            [[AVAudioSession sharedInstance] setCategory:AVAudioSessionCategoryPlayback
                                             withOptions:AVAudioSessionCategoryOptionMixWithOthers
                                                   error:nil];
            [[AVAudioSession sharedInstance] setActive:YES error:nil];
        }
        [Connection resumeAudioAfterSessionChange];
    }
    return started;
}

- (void)stopCaptureEngineOnAudioQueue {
    _audioCapturing = NO;
    [_pcmAccumulator setLength:0];
    if (_audioEngine != nil) {
        [_audioEngine.inputNode removeTapOnBus:0];
        [_audioEngine stop];
        _audioEngine = nil;
    }
    BOOL wasActive = atomic_exchange(&SLMicCaptureActiveFlag, NO);
    if (!wasActive) {
        return;
    }

    [Connection prepareAudioForSessionChange];
    @try {
        _selfInitiatedSessionChange = YES;
        [[AVAudioSession sharedInstance] setCategory:AVAudioSessionCategoryPlayback
                                         withOptions:AVAudioSessionCategoryOptionMixWithOthers
                                               error:nil];
        [[AVAudioSession sharedInstance] setActive:YES error:nil];
    } @finally {
        _selfInitiatedSessionChange = NO;
        [Connection resumeAudioAfterSessionChange];
    }
}

- (void)restartAudioCaptureForOptionsChangeOnAudioQueueWithKeepA2DP:(BOOL)keepA2DP {
    uint64_t gen = atomic_load(&_captureGeneration);
    [self stopCaptureEngineOnAudioQueue];
    if (gen != atomic_load(&_captureGeneration)) {
        return;
    }
    if (![self startCaptureEngineOnAudioQueueWithKeepA2DP:keepA2DP captureGeneration:gen]) {
        dispatch_async(_queue, ^{
            if (self->_stopped) {
                return;
            }
            self->_wasCapturing = NO;
            [self->_stateMachine setCaptureError:YES];
            if (self->_wsConnected && self->_wsTask != nil) {
                [self sendMicStateOnQueue:NO];
            }
            [self publishSnapshotOnQueue];
        });
    }
}

- (void)encodeAndEmitPCMDataOnAudioQueue:(NSData *)pcmData captureGeneration:(uint64_t)gen {
    if (!_audioCapturing || _opusEncoder == NULL || gen != atomic_load(&_captureGeneration)) {
        return;
    }
    [_pcmAccumulator appendData:pcmData];

    const NSUInteger frameBytes = SLMicFrameSamples * sizeof(float);
    uint8_t opusOut[512];
    while (_pcmAccumulator.length >= frameBytes) {
        const float *samples = (const float *)_pcmAccumulator.bytes;
        double sumSq = 0.0;
        for (NSUInteger i = 0; i < SLMicFrameSamples; i++) {
            double s = (double)samples[i];
            sumSq += s * s;
        }
        float rms = (float)sqrt(sumSq / (double)SLMicFrameSamples);
        float normLevel = fminf(1.0f, fmaxf(0.0f, rms * 6.0f));
        float prevLevel = atomic_load(&_smoothedInputLevel);
        float smoothed = prevLevel * 0.6f + normLevel * 0.4f;
        atomic_store(&_smoothedInputLevel, smoothed);

        opus_int32 encodedBytes = opus_encode_float(_opusEncoder,
                                                    samples,
                                                    (int)SLMicFrameSamples,
                                                    opusOut,
                                                    (opus_int32)sizeof(opusOut));
        [_pcmAccumulator replaceBytesInRange:NSMakeRange(0, frameBytes) withBytes:NULL length:0];

        if (encodedBytes > 0) {
            NSData *packet = [NSData dataWithBytes:opusOut length:(NSUInteger)encodedBytes];
            __weak typeof(self) weakSelf = self;
            dispatch_async(_queue, ^{
                [weakSelf sendEncodedOpusPacketOnQueue:packet normalizedLevel:normLevel captureGeneration:gen];
            });
        }
    }
}

#pragma mark - AVAudioSession Notifications

- (void)registerAudioSessionObservers {
    if (_observersRegistered) {
        return;
    }
    _observersRegistered = YES;
    NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
    [nc addObserver:self
           selector:@selector(handleAudioRouteChange:)
               name:AVAudioSessionRouteChangeNotification
             object:nil];
    [nc addObserver:self
           selector:@selector(handleAudioInterruption:)
               name:AVAudioSessionInterruptionNotification
             object:nil];
}

- (void)unregisterAudioSessionObservers {
    if (!_observersRegistered) {
        return;
    }
    _observersRegistered = NO;
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)handleAudioRouteChange:(NSNotification *)notification {
    AVAudioSessionRouteChangeReason reason = (AVAudioSessionRouteChangeReason)[notification.userInfo[AVAudioSessionRouteChangeReasonKey] unsignedIntegerValue];
    dispatch_async(_audioQueue, ^{
        if (self->_selfInitiatedSessionChange) {
            return;
        }
        [Connection ensureAudioPlaybackResumedAfterSessionChange];
        if (!self->_audioCapturing) {
            return;
        }
        if (reason == AVAudioSessionRouteChangeReasonNewDeviceAvailable ||
            reason == AVAudioSessionRouteChangeReasonOldDeviceUnavailable ||
            reason == AVAudioSessionRouteChangeReasonOverride ||
            reason == AVAudioSessionRouteChangeReasonRouteConfigurationChange ||
            !self->_audioEngine.isRunning) {
            BOOL keepA2DP = SLMicLoadKeepBluetoothA2DPPreference(nil);
            [self restartAudioCaptureForOptionsChangeOnAudioQueueWithKeepA2DP:keepA2DP];
        }
    });
}

- (void)handleAudioInterruption:(NSNotification *)notification {
    AVAudioSessionInterruptionType type = (AVAudioSessionInterruptionType)[notification.userInfo[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue];
    dispatch_async(_audioQueue, ^{
        if (type == AVAudioSessionInterruptionTypeBegan) {
            if (self->_audioEngine != nil && self->_audioEngine.isRunning) {
                [self->_audioEngine pause];
            }
        } else if (type == AVAudioSessionInterruptionTypeEnded) {
            [Connection ensureAudioPlaybackResumedAfterSessionChange];
            if (self->_audioCapturing) {
                BOOL keepA2DP = SLMicLoadKeepBluetoothA2DPPreference(nil);
                [self restartAudioCaptureForOptionsChangeOnAudioQueueWithKeepA2DP:keepA2DP];
            }
        }
    });
}

#pragma mark - NSURLSessionDelegate / NSURLSessionWebSocketDelegate

- (void)URLSession:(NSURLSession *)session
didReceiveChallenge:(NSURLAuthenticationChallenge *)challenge
 completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential * _Nullable))completionHandler {
    (void)session;
    [self handleAuthChallenge:challenge completionHandler:completionHandler];
}

- (void)URLSession:(NSURLSession *)session
              task:(NSURLSessionTask *)task
didReceiveChallenge:(NSURLAuthenticationChallenge *)challenge
 completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential * _Nullable))completionHandler {
    (void)session;
    (void)task;
    [self handleAuthChallenge:challenge completionHandler:completionHandler];
}

- (void)handleAuthChallenge:(NSURLAuthenticationChallenge *)challenge
          completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential * _Nullable))completionHandler {
    NSString *authMethod = challenge.protectionSpace.authenticationMethod;
    if ([authMethod isEqualToString:NSURLAuthenticationMethodServerTrust]) {
        SecTrustRef serverTrust = challenge.protectionSpace.serverTrust;
        if (![SLMicForwarder evaluatePinnedServerTrust:serverTrust expectedDERCert:_serverCert]) {
            Log(LOG_E, @"Mic WSS rejected server TLS certificate (pin missing or mismatch)");
            completionHandler(NSURLSessionAuthChallengeCancelAuthenticationChallenge, nil);
            return;
        }
        completionHandler(NSURLSessionAuthChallengeUseCredential,
                          [NSURLCredential credentialForTrust:serverTrust]);
        return;
    }
    if ([authMethod isEqualToString:NSURLAuthenticationMethodClientCertificate]) {
        SecIdentityRef identity = [_httpManager getClientCertificate];
        if (identity == NULL) {
            Log(LOG_E, @"Mic WSS missing client mTLS identity");
            completionHandler(NSURLSessionAuthChallengeCancelAuthenticationChallenge, nil);
            return;
        }
        NSArray *certArray = [_httpManager getCertificate:identity];
        NSURLCredential *credential = [NSURLCredential credentialWithIdentity:identity
                                                                 certificates:certArray
                                                                  persistence:NSURLCredentialPersistenceForSession];
        CFRelease(identity);
        completionHandler(NSURLSessionAuthChallengeUseCredential, credential);
        return;
    }
    completionHandler(NSURLSessionAuthChallengePerformDefaultHandling, nil);
}

- (void)URLSession:(NSURLSession *)session
              task:(NSURLSessionTask *)task
willPerformHTTPRedirection:(NSHTTPURLResponse *)response
        newRequest:(NSURLRequest *)request
 completionHandler:(void (^)(NSURLRequest * _Nullable))completionHandler {
    (void)session;
    (void)task;
    (void)response;
    (void)request;
    // Never follow HTTP redirects for paired mTLS mic endpoints.
    completionHandler(nil);
}

- (void)URLSession:(NSURLSession *)session
     webSocketTask:(NSURLSessionWebSocketTask *)webSocketTask
didOpenWithProtocol:(nullable NSString *)protocol {
    (void)session;
    (void)protocol;
    dispatch_async(_queue, ^{
        if (self->_stopped || self->_wsTask != webSocketTask) {
            return;
        }
        self->_wsConnecting = NO;
        self->_wsConnected = YES;
        self->_reconnectAttempt = 0;
        [self->_stateMachine setWsConnected:YES];
        [self startPingTimerOnQueue];
        [self evaluateStateAndSyncOnQueue];
    });
}

- (void)URLSession:(NSURLSession *)session
     webSocketTask:(NSURLSessionWebSocketTask *)webSocketTask
  didCloseWithCode:(NSURLSessionWebSocketCloseCode)closeCode
            reason:(nullable NSData *)reason {
    (void)session;
    dispatch_async(_queue, ^{
        [self handleWebSocketDisconnectedOnQueueForTask:webSocketTask
                                                    error:nil
                                                closeCode:closeCode
                                                   reason:reason];
    });
}

- (void)URLSession:(NSURLSession *)session
              task:(NSURLSessionTask *)task
didCompleteWithError:(nullable NSError *)error {
    (void)session;
    if (![task isKindOfClass:NSURLSessionWebSocketTask.class]) {
        return;
    }
    NSURLSessionWebSocketTask *wsTask = (NSURLSessionWebSocketTask *)task;
    dispatch_async(_queue, ^{
        [self handleWebSocketDisconnectedOnQueueForTask:wsTask
                                                    error:error
                                                closeCode:NSURLSessionWebSocketCloseCodeAbnormalClosure
                                                   reason:nil];
    });
}

#endif

@end
