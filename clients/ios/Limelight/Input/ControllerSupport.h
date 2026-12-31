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

@class OnScreenControls;

/**
 * @brief Three-axis motion vector used when converting Apple GCMotion samples to Moonlight units.
 */
typedef struct {
    float x;
    float y;
    float z;
} SLMotionVector3;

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
