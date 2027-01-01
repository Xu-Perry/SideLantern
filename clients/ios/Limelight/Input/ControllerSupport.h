//
//  ControllerSupport.h
//  Moonlight
//
//  Created by Cameron Gutman on 10/20/14.
//  Copyright (c) 2014 Moonlight Stream. All rights reserved.
//

#import "StreamConfiguration.h"
#import "Controller.h"
#include <math.h>
#include <stdint.h>
#if !TARGET_OS_TV
#import <UIKit/UIKit.h>
#endif

@class OnScreenControls;

/// NSUserDefaults key for device-sensor gamepad motion emulation (defaults to NO, matching Android).
#define kSideLanternGamepadMotionFallbackKey @"SideLantern.GamepadMotionFallbackToDevice"

/**
 * @brief Load the device-sensor gamepad motion emulation preference (defaults to NO).
 *
 * @param defaults Optional NSUserDefaults suite; pass nil for standardUserDefaults.
 * @return YES when device-sensor motion fallback is enabled.
 */
static inline BOOL SLGamepadMotionFallbackLoadPreference(NSUserDefaults *defaults) {
    NSUserDefaults *store = defaults ?: NSUserDefaults.standardUserDefaults;
    if ([store objectForKey:kSideLanternGamepadMotionFallbackKey] == nil) {
        return NO;
    }
    return [store boolForKey:kSideLanternGamepadMotionFallbackKey];
}

/**
 * @brief Persist the device-sensor gamepad motion emulation preference.
 *
 * @param enabled Whether built-in device motion sensors should emulate missing gamepad motion sensors.
 * @param defaults Optional NSUserDefaults suite; pass nil for standardUserDefaults.
 */
static inline void SLGamepadMotionFallbackSavePreference(BOOL enabled, NSUserDefaults *defaults) {
    NSUserDefaults *store = defaults ?: NSUserDefaults.standardUserDefaults;
    [store setBool:enabled forKey:kSideLanternGamepadMotionFallbackKey];
}

/**
 * @brief Three-axis motion vector used when converting Apple motion samples to Moonlight units.
 */
typedef struct {
    float x;
    float y;
    float z;
} SLMotionVector3;

/**
 * @brief Clamp a requested device motion report rate to a safe range (matching Android's 200 Hz cap).
 *
 * @param requestedHz Report rate requested by the host (0 disables reporting).
 * @return 0 if disabled, otherwise clamped to [1, 200] Hz.
 */
static inline uint16_t SLClampDeviceMotionReportRateHz(uint16_t requestedHz) {
    if (requestedHz == 0) {
        return 0;
    }
    return requestedHz > 200 ? 200 : requestedHz;
}

/**
 * @brief Decide whether Player 1 should fall back to built-in device motion sensors.
 *
 * Matches Android ControllerHandler: fallback applies only to Player 1 (index 0) when
 * enabled, when the controller lacks built-in accel and gyro, and when the host device
 * provides at least one motion sensor. Controllers with native GCMotion keep using it.
 */
static inline BOOL SLShouldUseDeviceMotionFallback(BOOL fallbackEnabled,
                                                   int playerIndex,
                                                   BOOL hasNativeAccel,
                                                   BOOL hasNativeGyro,
                                                   BOOL deviceHasAccel,
                                                   BOOL deviceHasGyro) {
    if (!fallbackEnabled || playerIndex != 0) {
        return NO;
    }
    if (hasNativeAccel || hasNativeGyro) {
        return NO;
    }
    return deviceHasAccel || deviceHasGyro;
}

/**
 * @brief Resolve the controller type reported in LiSendControllerArrivalEvent.
 *
 * On Sunshine/SideLanternHID, reporting LI_CTYPE_XBOX (0x01) locks the virtual gamepad to
 * Xbox where motion sensors are ignored. When emulating motion sensors on a non-PlayStation,
 * non-Nintendo controller, report LI_CTYPE_UNKNOWN (0x00) so the host can promote it via
 * motion_as_ds4 (matching Android ControllerHandler).
 */
static inline uint8_t SLResolveReportedControllerType(uint8_t detectedType, BOOL usesDeviceMotionFallback) {
    const uint8_t kTypeUnknown = 0x00;
    const uint8_t kTypePlayStation = 0x02;
    const uint8_t kTypeNintendo = 0x03;
    if (usesDeviceMotionFallback && detectedType != kTypePlayStation && detectedType != kTypeNintendo) {
        return kTypeUnknown;
    }
    return detectedType;
}

#if !TARGET_OS_TV
/**
 * @brief Convert an Apple CoreMotion CMAcceleration sample (in g) into Moonlight/DS4/SDL
 *        coordinates (in m/s^2), rotating for the active UIInterfaceOrientation.
 *
 * CoreMotion reports acceleration opposite to Android's Sensor.TYPE_ACCELEROMETER (flat face-up
 * gives (0, 0, -1) g). Moonlight/DS4/SDL expects (X=screen right, Y=out of screen, Z=screen down)
 * in m/s^2, so flat face-up converts to (0, +9.80665, 0) m/s^2 in every orientation.
 */
static inline SLMotionVector3 SLConvertDeviceAccelerationToMoonlight(double x,
                                                                     double y,
                                                                     double z,
                                                                     UIInterfaceOrientation orientation) {
    const float kGravityMps2 = 9.80665f;
    SLMotionVector3 out;
    switch (orientation) {
        case UIInterfaceOrientationPortraitUpsideDown:
            // Android ROTATION_180
            out.x = (float)( x * kGravityMps2);
            out.y = (float)(-z * kGravityMps2);
            out.z = (float)(-y * kGravityMps2);
            break;
        case UIInterfaceOrientationLandscapeRight:
            // Top/camera left, home bar right (Android ROTATION_90)
            out.x = (float)( y * kGravityMps2);
            out.y = (float)(-z * kGravityMps2);
            out.z = (float)( x * kGravityMps2);
            break;
        case UIInterfaceOrientationLandscapeLeft:
            // Top/camera right, home bar left (Android ROTATION_270)
            out.x = (float)(-y * kGravityMps2);
            out.y = (float)(-z * kGravityMps2);
            out.z = (float)(-x * kGravityMps2);
            break;
        case UIInterfaceOrientationPortrait:
        case UIInterfaceOrientationUnknown:
        default:
            // Android ROTATION_0
            out.x = (float)(-x * kGravityMps2);
            out.y = (float)(-z * kGravityMps2);
            out.z = (float)( y * kGravityMps2);
            break;
    }
    return out;
}

/**
 * @brief Convert an Apple CoreMotion CMRotationRate sample (in rad/s) into Moonlight/DS4/SDL
 *        coordinates (in deg/s), rotating for the active UIInterfaceOrientation.
 *
 * CoreMotion angular velocity matches Android Sensor.TYPE_GYROSCOPE right-handed device axes.
 */
static inline SLMotionVector3 SLConvertDeviceRotationRateToMoonlight(double x,
                                                                     double y,
                                                                     double z,
                                                                     UIInterfaceOrientation orientation) {
    const float kRadToDeg = 57.2957795f;
    SLMotionVector3 out;
    switch (orientation) {
        case UIInterfaceOrientationPortraitUpsideDown:
            // Android ROTATION_180
            out.x = (float)(-x * kRadToDeg);
            out.y = (float)( z * kRadToDeg);
            out.z = (float)( y * kRadToDeg);
            break;
        case UIInterfaceOrientationLandscapeRight:
            // Top/camera left, home bar right (Android ROTATION_90)
            out.x = (float)(-y * kRadToDeg);
            out.y = (float)( z * kRadToDeg);
            out.z = (float)(-x * kRadToDeg);
            break;
        case UIInterfaceOrientationLandscapeLeft:
            // Top/camera right, home bar left (Android ROTATION_270)
            out.x = (float)( y * kRadToDeg);
            out.y = (float)( z * kRadToDeg);
            out.z = (float)( x * kRadToDeg);
            break;
        case UIInterfaceOrientationPortrait:
        case UIInterfaceOrientationUnknown:
        default:
            // Android ROTATION_0
            out.x = (float)( x * kRadToDeg);
            out.y = (float)( z * kRadToDeg);
            out.z = (float)(-y * kRadToDeg);
            break;
    }
    return out;
}
#endif

/**
 * @brief Convert an Apple GCMotion acceleration sample (in g) into Moonlight/DS4/SDL coordinates (in m/s^2).
 *
 * Apple GCMotion uses (X=right, Y=forward/USB-C, Z=up); Moonlight/DS4/SDL expects (X=right, Y=up, Z=back).
 * Flat face-up gravity (0, 0, -1) g converts to (0, +9.80665, 0) m/s^2.
 */
static inline SLMotionVector3 SLConvertGCMotionAccelerationToMoonlight(double x, double y, double z) {
    const float kGravityMps2 = 9.80665f;
    SLMotionVector3 out = {
        (float)(x * -kGravityMps2),
        (float)(z * -kGravityMps2),
        (float)(y *  kGravityMps2)
    };
    return out;
}

/**
 * @brief Convert an Apple GCMotion rotationRate sample (in rad/s) into Moonlight/DS4/SDL coordinates (in deg/s).
 *
 * Applies basis rotation (x, z, -y) and converts rad/s to deg/s.
 */
static inline SLMotionVector3 SLConvertGCMotionRotationRateToMoonlight(double x, double y, double z) {
    const float kRadToDeg = 57.2957795f;
    SLMotionVector3 out = {
        (float)(x *  kRadToDeg),
        (float)(z *  kRadToDeg),
        (float)(y * -kRadToDeg)
    };
    return out;
}

/**
 * @brief Convert an Apple GCControllerDirectionPad touchpad coordinate in [-1, 1] (Y-up)
 *        into a clamped Moonlight touchpad coordinate in [0, 1] (Y-down).
 */
static inline void SLConvertControllerTouchpadPoint(float axisX, float axisY, float *outX, float *outY) {
    float safeX = isfinite(axisX) ? axisX : 0.0f;
    float safeY = isfinite(axisY) ? axisY : 0.0f;
    float nx = (1.0f + safeX) * 0.5f;
    float ny = 1.0f - (1.0f + safeY) * 0.5f;
    if (nx < 0.0f) nx = 0.0f;
    else if (nx > 1.0f) nx = 1.0f;
    if (ny < 0.0f) ny = 0.0f;
    else if (ny > 1.0f) ny = 1.0f;
    if (outX) *outX = nx;
    if (outY) *outY = ny;
}

/**
 * @brief Return the Moonlight pressure value for a controller touchpad event type.
 *        UP/CANCEL (0x02/0x04) report 0.0f; active DOWN/MOVE report 1.0f.
 */
static inline float SLControllerTouchpadPressureForEvent(uint8_t eventType) {
    return (eventType == 0x02 || eventType == 0x04) ? 0.0f : 1.0f;
}

/**
 * @brief Translated Apple GCDualSenseAdaptiveTrigger action decoded from a raw DualSense 11-byte effect block.
 */
typedef NS_ENUM(NSInteger, SLDualSenseAdaptiveTriggerAction) {
    SLDualSenseAdaptiveTriggerActionIgnore = 0,
    SLDualSenseAdaptiveTriggerActionOff = 1,
    SLDualSenseAdaptiveTriggerActionFeedback = 2,
    SLDualSenseAdaptiveTriggerActionPositionalFeedback = 3,
    SLDualSenseAdaptiveTriggerActionWeapon = 4,
    SLDualSenseAdaptiveTriggerActionVibration = 5,
    SLDualSenseAdaptiveTriggerActionPositionalVibration = 6,
};

/**
 * @brief Normalized parameters for applying a DualSense trigger effect to GCDualSenseAdaptiveTrigger.
 *
 * Positional modes populate both `positionalValues[10]` (for iOS/tvOS 15.4+ native 10-zone APIs)
 * and scalar `startPosition` / `strength` fallbacks (for iOS/tvOS 15.0–15.3).
 */
typedef struct {
    SLDualSenseAdaptiveTriggerAction action;
    float startPosition;
    float endPosition;
    float strength;
    float frequency;
    float positionalValues[10];
} SLDualSenseAdaptiveTriggerCommand;

static inline float SLClampTriggerUnitFloat(float value) {
    if (!isfinite(value) || value < 0.0f) {
        return 0.0f;
    }
    return value > 1.0f ? 1.0f : value;
}

/**
 * @brief Decode a DualSense 11-byte trigger effect (`mode` + 10-byte `params`) into Apple
 *        GCDualSenseAdaptiveTrigger normalized parameters.
 *
 * Supports DualSense modes:
 * - `0x00` / `0x05`: Off
 * - `0x01`: Continuous resistance -> Feedback
 * - `0x02`: Section resistance -> Weapon (or Feedback when end <= start)
 * - `0x06`: Legacy vibration -> Vibration
 * - `0x21`: 10-zone Feedback / Slope / Multi-position -> PositionalFeedback (+ scalar fallback)
 * - `0x22`: Bow -> Weapon (or Feedback when degenerate)
 * - `0x23`: Galloping -> Vibration
 * - `0x25`: Weapon (semi-auto) -> Weapon (or Feedback when degenerate)
 * - `0x26`: 10-zone Vibration -> PositionalVibration (+ scalar fallback)
 * - `0x27`: Machine -> PositionalVibration (+ scalar fallback)
 * Unknown modes return `SLDualSenseAdaptiveTriggerActionIgnore`.
 */
static inline SLDualSenseAdaptiveTriggerCommand SLDecodeDualSenseAdaptiveTriggerEffect(uint8_t mode,
                                                                                       const uint8_t *params,
                                                                                       size_t paramsLength) {
    SLDualSenseAdaptiveTriggerCommand cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.action = SLDualSenseAdaptiveTriggerActionIgnore;

    uint8_t p[10];
    memset(p, 0, sizeof(p));
    if (params != NULL && paramsLength > 0) {
        size_t copyLen = paramsLength < sizeof(p) ? paramsLength : sizeof(p);
        memcpy(p, params, copyLen);
    }

    switch (mode) {
        case 0x00:
        case 0x05: {
            cmd.action = SLDualSenseAdaptiveTriggerActionOff;
            return cmd;
        }
        case 0x01: {
            // Continuous resistance: p[0]=start (0..255), p[1]=force (0..255).
            if (p[1] == 0) {
                cmd.action = SLDualSenseAdaptiveTriggerActionOff;
                return cmd;
            }
            cmd.action = SLDualSenseAdaptiveTriggerActionFeedback;
            cmd.startPosition = SLClampTriggerUnitFloat((float)p[0] / 255.0f);
            cmd.strength = SLClampTriggerUnitFloat((float)p[1] / 255.0f);
            return cmd;
        }
        case 0x02: {
            // Section resistance: p[0]=start (0..255), p[1]=end (0..255), p[2]=force (0..255).
            if (p[2] == 0) {
                cmd.action = SLDualSenseAdaptiveTriggerActionOff;
                return cmd;
            }
            float startPos = SLClampTriggerUnitFloat((float)p[0] / 255.0f);
            float endPos = SLClampTriggerUnitFloat((float)p[1] / 255.0f);
            float strength = SLClampTriggerUnitFloat((float)p[2] / 255.0f);
            if (endPos > startPos) {
                cmd.action = SLDualSenseAdaptiveTriggerActionWeapon;
                cmd.startPosition = startPos;
                cmd.endPosition = endPos;
                cmd.strength = strength;
            } else {
                // Apple's setModeWeapon requires endPosition > startPosition strictly.
                cmd.action = SLDualSenseAdaptiveTriggerActionFeedback;
                cmd.startPosition = startPos;
                cmd.strength = strength;
            }
            return cmd;
        }
        case 0x06: {
            // Legacy vibration: p[0]=frequency (0..255), p[1]=amplitude (0..255), p[2]=start (0..255).
            if (p[0] == 0 || p[1] == 0) {
                cmd.action = SLDualSenseAdaptiveTriggerActionOff;
                return cmd;
            }
            cmd.action = SLDualSenseAdaptiveTriggerActionVibration;
            cmd.frequency = SLClampTriggerUnitFloat((float)p[0] / 255.0f);
            cmd.strength = SLClampTriggerUnitFloat((float)p[1] / 255.0f);
            cmd.startPosition = SLClampTriggerUnitFloat((float)p[2] / 255.0f);
            return cmd;
        }
        case 0x21: {
            // 10-zone Feedback / Slope / Multi-position Feedback:
            // p[0..1] = 10-bit active zone mask; p[2..5] = packed 3-bit strengths (raw 0..7 => (raw+1)/8).
            uint16_t zoneMask = (uint16_t)p[0] | (uint16_t)(((uint16_t)(p[1] & 0x03U)) << 8);
            uint32_t forcePack = (uint32_t)p[2] |
                                 ((uint32_t)p[3] << 8) |
                                 ((uint32_t)p[4] << 16) |
                                 ((uint32_t)p[5] << 24);
            int firstZone = -1;
            int activeCount = 0;
            float sum = 0.0f;
            for (int i = 0; i < 10; i++) {
                if (((zoneMask >> i) & 1U) != 0) {
                    uint8_t raw = (uint8_t)((forcePack >> (3 * i)) & 0x07U);
                    float val = (float)(raw + 1U) / 8.0f;
                    cmd.positionalValues[i] = val;
                    if (firstZone < 0) {
                        firstZone = i;
                    }
                    sum += val;
                    activeCount++;
                }
            }
            if (activeCount == 0) {
                cmd.action = SLDualSenseAdaptiveTriggerActionOff;
                return cmd;
            }
            cmd.action = SLDualSenseAdaptiveTriggerActionPositionalFeedback;
            cmd.startPosition = SLClampTriggerUnitFloat((float)firstZone / 9.0f);
            cmd.strength = SLClampTriggerUnitFloat(sum / (float)activeCount);
            return cmd;
        }
        case 0x22:
        case 0x25: {
            // Bow (0x22) and Semi-auto Weapon (0x25):
            // p[0..1] = 10-bit zone mask (lowest bit = start, highest bit = end);
            // p[2] bits 0..2 = strength - 1 (0..7 => (raw+1)/8).
            uint16_t zoneMask = (uint16_t)p[0] | (uint16_t)(((uint16_t)(p[1] & 0x03U)) << 8);
            if (zoneMask == 0) {
                cmd.action = SLDualSenseAdaptiveTriggerActionOff;
                return cmd;
            }
            int firstZone = -1;
            int lastZone = -1;
            for (int i = 0; i < 10; i++) {
                if (((zoneMask >> i) & 1U) != 0) {
                    if (firstZone < 0) {
                        firstZone = i;
                    }
                    lastZone = i;
                }
            }
            float strength = SLClampTriggerUnitFloat((float)((p[2] & 0x07U) + 1U) / 8.0f);
            float startPos = SLClampTriggerUnitFloat((float)firstZone / 9.0f);
            if (lastZone > firstZone) {
                cmd.action = SLDualSenseAdaptiveTriggerActionWeapon;
                cmd.startPosition = startPos;
                cmd.endPosition = SLClampTriggerUnitFloat((float)lastZone / 9.0f);
                cmd.strength = strength;
            } else {
                cmd.action = SLDualSenseAdaptiveTriggerActionFeedback;
                cmd.startPosition = startPos;
                cmd.strength = strength;
            }
            return cmd;
        }
        case 0x23: {
            // Galloping: p[0..1] = 10-bit zone mask, p[3] = frequency (0..255).
            uint16_t zoneMask = (uint16_t)p[0] | (uint16_t)(((uint16_t)(p[1] & 0x03U)) << 8);
            if (zoneMask == 0 || p[3] == 0) {
                cmd.action = SLDualSenseAdaptiveTriggerActionOff;
                return cmd;
            }
            int firstZone = 0;
            for (int i = 0; i < 10; i++) {
                if (((zoneMask >> i) & 1U) != 0) {
                    firstZone = i;
                    break;
                }
            }
            cmd.action = SLDualSenseAdaptiveTriggerActionVibration;
            cmd.startPosition = SLClampTriggerUnitFloat((float)firstZone / 9.0f);
            cmd.strength = 0.5f;
            cmd.frequency = SLClampTriggerUnitFloat((float)p[3] / 255.0f);
            return cmd;
        }
        case 0x26: {
            // 10-zone Vibration / Multi-position Vibration:
            // p[0..1] = 10-bit active zone mask; p[2..5] = packed 3-bit amplitudes; p[8] = frequency (0..255).
            uint16_t zoneMask = (uint16_t)p[0] | (uint16_t)(((uint16_t)(p[1] & 0x03U)) << 8);
            if (zoneMask == 0 || p[8] == 0) {
                cmd.action = SLDualSenseAdaptiveTriggerActionOff;
                return cmd;
            }
            uint32_t ampPack = (uint32_t)p[2] |
                               ((uint32_t)p[3] << 8) |
                               ((uint32_t)p[4] << 16) |
                               ((uint32_t)p[5] << 24);
            int firstZone = -1;
            int activeCount = 0;
            float sum = 0.0f;
            for (int i = 0; i < 10; i++) {
                if (((zoneMask >> i) & 1U) != 0) {
                    uint8_t raw = (uint8_t)((ampPack >> (3 * i)) & 0x07U);
                    float val = (float)(raw + 1U) / 8.0f;
                    cmd.positionalValues[i] = val;
                    if (firstZone < 0) {
                        firstZone = i;
                    }
                    sum += val;
                    activeCount++;
                }
            }
            if (activeCount == 0) {
                cmd.action = SLDualSenseAdaptiveTriggerActionOff;
                return cmd;
            }
            cmd.action = SLDualSenseAdaptiveTriggerActionPositionalVibration;
            cmd.startPosition = SLClampTriggerUnitFloat((float)firstZone / 9.0f);
            cmd.strength = SLClampTriggerUnitFloat(sum / (float)activeCount);
            cmd.frequency = SLClampTriggerUnitFloat((float)p[8] / 255.0f);
            return cmd;
        }
        case 0x27: {
            // Machine: p[0..1] = 10-bit start/end zone mask; p[2] bits 0..2 = ampA-1, bits 3..5 = ampB-1; p[3] = frequency.
            uint16_t zoneMask = (uint16_t)p[0] | (uint16_t)(((uint16_t)(p[1] & 0x03U)) << 8);
            if (zoneMask == 0 || p[3] == 0) {
                cmd.action = SLDualSenseAdaptiveTriggerActionOff;
                return cmd;
            }
            int firstZone = -1;
            int lastZone = -1;
            for (int i = 0; i < 10; i++) {
                if (((zoneMask >> i) & 1U) != 0) {
                    if (firstZone < 0) {
                        firstZone = i;
                    }
                    lastZone = i;
                }
            }
            uint8_t ampA = (uint8_t)(p[2] & 0x07U);
            uint8_t ampB = (uint8_t)((p[2] >> 3) & 0x07U);
            uint8_t maxRaw = ampA > ampB ? ampA : ampB;
            float amp = SLClampTriggerUnitFloat((float)(maxRaw + 1U) / 8.0f);
            for (int i = firstZone; i <= lastZone; i++) {
                cmd.positionalValues[i] = amp;
            }
            cmd.action = SLDualSenseAdaptiveTriggerActionPositionalVibration;
            cmd.startPosition = SLClampTriggerUnitFloat((float)firstZone / 9.0f);
            cmd.strength = amp;
            cmd.frequency = SLClampTriggerUnitFloat((float)p[3] / 255.0f);
            return cmd;
        }
        default:
            return cmd;
    }
}

@protocol ControllerSupportDelegate <NSObject>

- (void) gamepadPresenceChanged;
- (void) mousePresenceChanged;
- (void) streamExitRequested;

@end

@interface ControllerSupport : NSObject

-(id) initWithConfig:(StreamConfiguration*)streamConfig delegate:(id<ControllerSupportDelegate>)delegate;
-(void) connectionEstablished;

-(void) initAutoOnScreenControlMode:(OnScreenControls*)osc;
-(void)setOnScreenControlsEnabled:(BOOL)enabled;
-(void) cleanup;
-(Controller*) getOscController;

-(void) updateLeftStick:(Controller*)controller x:(short)x y:(short)y;
-(void) updateRightStick:(Controller*)controller x:(short)x y:(short)y;

-(void) updateLeftTrigger:(Controller*)controller left:(unsigned char)left;
-(void) updateRightTrigger:(Controller*)controller right:(unsigned char)right;
-(void) updateTriggers:(Controller*)controller left:(unsigned char)left right:(unsigned char)right;

-(void) updateButtonFlags:(Controller*)controller flags:(int)flags;
-(void) setButtonFlag:(Controller*)controller flags:(int)flags;
-(void) clearButtonFlag:(Controller*)controller flags:(int)flags;

-(void) updateFinished:(Controller*)controller;

-(void) rumble:(unsigned short)controllerNumber lowFreqMotor:(unsigned short)lowFreqMotor highFreqMotor:(unsigned short)highFreqMotor;
-(void) rumbleTriggers:(uint16_t)controllerNumber leftTrigger:(uint16_t)leftTrigger rightTrigger:(uint16_t)rightTrigger;
-(void) setMotionEventState:(uint16_t)controllerNumber motionType:(uint8_t)motionType reportRateHz:(uint16_t)reportRateHz;
-(void) setControllerLed:(uint16_t)controllerNumber r:(uint8_t)r g:(uint8_t)g b:(uint8_t)b;
-(void) setAdaptiveTriggers:(uint16_t)controllerNumber
                 eventFlags:(uint8_t)eventFlags
                   typeLeft:(uint8_t)typeLeft
                  typeRight:(uint8_t)typeRight
                       left:(NSData*)left
                      right:(NSData*)right;

+(int) getConnectedGamepadMask:(StreamConfiguration*)streamConfig;

-(NSUInteger) getConnectedGamepadCount;

@end
