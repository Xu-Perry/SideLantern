/**
 * @file SLMicForwarder.h
 * @brief iOS/iPadOS mTLS WebSocket microphone forwarder, AVAudioEngine VoiceProcessingIO capture, and Opus encoder.
 */

#import <Foundation/Foundation.h>
#import <Security/Security.h>
#import "SLMicProtocol.h"

NS_ASSUME_NONNULL_BEGIN

/**
 * @brief Manages `/sidelantern/v1/stream-modes` capability probing, pinned mTLS WSS `/sidelantern/v1/mic`
 *        transport, on-demand Opus capture, hardware AEC, and AirPods A2DP/HFP protection.
 */
@interface SLMicForwarder : NSObject

@property (nonatomic, readonly) SLMicStatusSnapshot *statusSnapshot;
@property (nonatomic, copy, nullable) void (^statusChangedHandler)(SLMicStatusSnapshot *snapshot);

/**
 * @brief Returns YES while microphone capture is actively holding `AVAudioSessionCategoryPlayAndRecord`.
 */
+ (BOOL)isAudioCaptureActive;

/**
 * @brief Verify a TLS server trust against an exact pinned DER certificate (fail-closed).
 *
 * @param serverTrust Server trust object from `NSURLAuthenticationChallenge`.
 * @param expectedCert Expected DER-encoded host certificate bytes.
 * @return YES only when `expectedCert` is non-empty and matches the single presented leaf certificate.
 */
+ (BOOL)evaluatePinnedServerTrust:(nullable SecTrustRef)serverTrust
                  expectedDERCert:(nullable NSData *)expectedCert;

/**
 * @brief Initialize a microphone forwarder for an active stream session.
 *
 * @param hostAddress Target host address (LAN IP, overlay IP, or loopback proxy address).
 * @param httpsPort Target GameStream HTTPS port.
 * @param serverCert Pinned DER-encoded host certificate.
 * @param remoteRoute YES when streaming over an overlay or remote transport.
 * @return Initialized forwarder instance.
 */
- (instancetype)initWithHostAddress:(NSString *)hostAddress
                          httpsPort:(unsigned short)httpsPort
                         serverCert:(nullable NSData *)serverCert
                        remoteRoute:(BOOL)remoteRoute NS_DESIGNATED_INITIALIZER;

- (instancetype)init NS_UNAVAILABLE;

/**
 * @brief Probe host capability and start `/sidelantern/v1/mic` WSS forwarding if supported.
 */
- (void)start;

/**
 * @brief Gracefully stop capture, close the WSS session, and restore playback audio session.
 */
- (void)stop;

/**
 * @brief Immediately stop capture and pause WSS when entering background.
 */
- (void)pauseForBackground;

/**
 * @brief Reconnect WSS and resume normal mode behavior when returning to foreground.
 */
- (void)resumeFromBackground;

/**
 * @brief Update user microphone mode (`Auto`, `Manual`, or `Off`) live and persist preference.
 */
- (void)setMode:(SLMicMode)mode;

/**
 * @brief Toggle mute (in Auto) or active capture (in Manual), or switch from Off to active Manual.
 */
- (void)toggleMuteOrManual;

/**
 * @brief Update preference to keep Bluetooth A2DP output (using built-in device microphone).
 */
- (void)setKeepBluetoothA2DP:(BOOL)keepA2DP;

@end

NS_ASSUME_NONNULL_END
