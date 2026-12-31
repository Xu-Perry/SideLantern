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

+(int) getConnectedGamepadMask:(StreamConfiguration*)streamConfig;

-(NSUInteger) getConnectedGamepadCount;

@end
