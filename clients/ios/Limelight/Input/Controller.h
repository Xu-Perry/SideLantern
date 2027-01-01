//
//  Controller.h
//  Moonlight
//
//  Created by Cameron Gutman on 2/11/19.
//  Copyright © 2019 Moonlight Game Streaming Project. All rights reserved.
//

#import "HapticContext.h"

@import GameController;
@import CoreHaptics;

@interface Controller : NSObject

typedef struct {
    float lastX;
    float lastY;
} controller_touch_context_t;

@property (nullable, nonatomic, retain) GCController* gamepad;
@property (nonatomic)                   int playerIndex;
@property (nonatomic)                   int lastButtonFlags;
@property (nonatomic)                   int emulatingButtonFlags;
@property (nonatomic)                   int supportedEmulationFlags;
@property (nonatomic)                   unsigned char lastLeftTrigger;
@property (nonatomic)                   unsigned char lastRightTrigger;
@property (nonatomic)                   short lastLeftStickX;
@property (nonatomic)                   short lastLeftStickY;
@property (nonatomic)                   short lastRightStickX;
@property (nonatomic)                   short lastRightStickY;

@property (nonatomic)                   controller_touch_context_t primaryTouch;
@property (nonatomic)                   controller_touch_context_t secondaryTouch;

@property (nonatomic)                   HapticContext* _Nullable lowFreqMotor;
@property (nonatomic)                   HapticContext* _Nullable highFreqMotor;
@property (nonatomic)                   HapticContext* _Nullable leftTriggerMotor;
@property (nonatomic)                   HapticContext* _Nullable rightTriggerMotor;

@property (nonatomic)                   NSTimer* _Nullable accelTimer;
@property (nonatomic)                   GCAcceleration lastAccelSample;
@property (nonatomic)                   BOOL hasLoggedFirstAccelSample;
@property (nonatomic)                   NSTimer* _Nullable gyroTimer;
@property (nonatomic)                   GCRotationRate lastGyroSample;
@property (nonatomic)                   BOOL hasLoggedFirstGyroSample;

@property (nonatomic)                   BOOL usesDeviceMotionFallback;
@property (nonatomic)                   BOOL hasLastDeviceAccelSample;
@property (nonatomic)                   double lastDeviceAccelX;
@property (nonatomic)                   double lastDeviceAccelY;
@property (nonatomic)                   double lastDeviceAccelZ;
@property (nonatomic)                   BOOL hasLastDeviceGyroSample;
@property (nonatomic)                   double lastDeviceGyroX;
@property (nonatomic)                   double lastDeviceGyroY;
@property (nonatomic)                   double lastDeviceGyroZ;

@property (nonatomic)                   NSTimer* _Nullable batteryTimer;
@property (nonatomic)                   GCDeviceBatteryState lastBatteryState;
@property (nonatomic)                   float lastBatteryLevel;

@property (nonatomic)                   BOOL reportedArrival;
@property (nonatomic)                   Controller* _Nullable mergedWithController;

@property (nonatomic)                   BOOL leftAdaptiveTriggerActive;
@property (nonatomic)                   BOOL rightAdaptiveTriggerActive;
@property (nonatomic)                   uint8_t lastLeftAdaptiveTriggerType;
@property (nonatomic)                   uint8_t lastRightAdaptiveTriggerType;
@property (nullable, nonatomic, copy)   NSData* lastLeftAdaptiveTriggerParams;
@property (nullable, nonatomic, copy)   NSData* lastRightAdaptiveTriggerParams;

@end
