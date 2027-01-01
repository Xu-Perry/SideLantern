//
//  ControllerSupport.m
//  Moonlight
//
//  Created by Cameron Gutman on 10/20/14.
//  Copyright (c) 2014 Moonlight Stream. All rights reserved.
//

#import "ControllerSupport.h"
#import "Controller.h"

#import "OnScreenControls.h"

#import "DataManager.h"
#import "SLTrackpadEngine.h"
#include "Limelight.h"

@import GameController;
@import AudioToolbox;
#if !TARGET_OS_TV
#import <CoreMotion/CoreMotion.h>
#endif

static const double MOUSE_SPEED_DIVISOR = 1.25;

_Static_assert(LI_TOUCH_EVENT_UP == 0x02, "LI_TOUCH_EVENT_UP mismatch");
_Static_assert(LI_TOUCH_EVENT_CANCEL == 0x04, "LI_TOUCH_EVENT_CANCEL mismatch");
_Static_assert(LI_CTYPE_UNKNOWN == 0x00, "LI_CTYPE_UNKNOWN mismatch");
_Static_assert(LI_CTYPE_XBOX == 0x01, "LI_CTYPE_XBOX mismatch");
_Static_assert(LI_CTYPE_PS == 0x02, "LI_CTYPE_PS mismatch");
_Static_assert(LI_CTYPE_NINTENDO == 0x03, "LI_CTYPE_NINTENDO mismatch");
_Static_assert(DS_EFFECT_PAYLOAD_SIZE == 10, "DS_EFFECT_PAYLOAD_SIZE mismatch");
_Static_assert(DS_EFFECT_RIGHT_TRIGGER == 0x04, "DS_EFFECT_RIGHT_TRIGGER mismatch");
_Static_assert(DS_EFFECT_LEFT_TRIGGER == 0x08, "DS_EFFECT_LEFT_TRIGGER mismatch");

API_AVAILABLE(ios(14.5), tvos(14.5))
static void SLApplyDualSenseAdaptiveTriggerCommand(GCDualSenseAdaptiveTrigger *trigger,
                                                   SLDualSenseAdaptiveTriggerCommand cmd) {
    if (trigger == nil) {
        return;
    }
    switch (cmd.action) {
        case SLDualSenseAdaptiveTriggerActionIgnore:
            return;
        case SLDualSenseAdaptiveTriggerActionOff:
            [trigger setModeOff];
            return;
        case SLDualSenseAdaptiveTriggerActionFeedback:
            [trigger setModeFeedbackWithStartPosition:cmd.startPosition resistiveStrength:cmd.strength];
            return;
        case SLDualSenseAdaptiveTriggerActionPositionalFeedback:
            if (@available(iOS 15.4, tvOS 15.4, *)) {
                GCDualSenseAdaptiveTriggerPositionalResistiveStrengths strengths;
                for (int i = 0; i < GCDualSenseAdaptiveTriggerDiscretePositionCount; i++) {
                    strengths.values[i] = cmd.positionalValues[i];
                }
                [trigger setModeFeedbackWithResistiveStrengths:strengths];
            } else {
                [trigger setModeFeedbackWithStartPosition:cmd.startPosition resistiveStrength:cmd.strength];
            }
            return;
        case SLDualSenseAdaptiveTriggerActionWeapon:
            [trigger setModeWeaponWithStartPosition:cmd.startPosition
                                        endPosition:cmd.endPosition
                                  resistiveStrength:cmd.strength];
            return;
        case SLDualSenseAdaptiveTriggerActionVibration:
            [trigger setModeVibrationWithStartPosition:cmd.startPosition
                                             amplitude:cmd.strength
                                             frequency:cmd.frequency];
            return;
        case SLDualSenseAdaptiveTriggerActionPositionalVibration:
            if (@available(iOS 15.4, tvOS 15.4, *)) {
                GCDualSenseAdaptiveTriggerPositionalAmplitudes amplitudes;
                for (int i = 0; i < GCDualSenseAdaptiveTriggerDiscretePositionCount; i++) {
                    amplitudes.values[i] = cmd.positionalValues[i];
                }
                [trigger setModeVibrationWithAmplitudes:amplitudes frequency:cmd.frequency];
            } else {
                [trigger setModeVibrationWithStartPosition:cmd.startPosition
                                                 amplitude:cmd.strength
                                                 frequency:cmd.frequency];
            }
            return;
    }
}

static inline void SLRunOnMainQueue(dispatch_block_t block) {
    if (block == nil) {
        return;
    }
    if ([NSThread isMainThread]) {
        block();
    } else {
        dispatch_async(dispatch_get_main_queue(), block);
    }
}

@implementation ControllerSupport {
    id _controllerConnectObserver;
    id _controllerDisconnectObserver;
    id _mouseConnectObserver;
    id _mouseDisconnectObserver;
    id _keyboardConnectObserver;
    id _keyboardDisconnectObserver;
    
    NSLock *_controllerStreamLock;
    NSMutableDictionary *_controllers;
    id<ControllerSupportDelegate> _delegate;
    
    float accumulatedDeltaX;
    float accumulatedDeltaY;
    float accumulatedScrollX;
    float accumulatedScrollY;
    
    OnScreenControls *_osc;
    Controller *_oscController;
    
#define EMULATING_SELECT     0x1
#define EMULATING_SPECIAL    0x2
    
    bool _oscEnabled;
    char _controllerNumbers;
    bool _multiController;
    bool _swapABXYButtons;
#if !TARGET_OS_TV
    CMMotionManager *_deviceMotionManager;
    BOOL _deviceMotionFallbackEnabled;
    BOOL _deviceHasAccelerometer;
    BOOL _deviceHasGyroscope;
    BOOL _deviceAccelStarted;
    BOOL _deviceGyroStarted;
    BOOL _appInBackground;
    uint16_t _deviceAccelReportRateHz;
    uint16_t _deviceGyroReportRateHz;
    uint16_t _deviceMotionControllerNumber;
    Controller *_deviceMotionController;
    id _enterBackgroundObserver;
    id _enterForegroundObserver;
#endif
}

// UPDATE_BUTTON_FLAG(controller, flag, pressed)
#define UPDATE_BUTTON_FLAG(controller, x, y) \
((y) ? [self setButtonFlag:controller flags:x] : [self clearButtonFlag:controller flags:x])

#define MAX_MAGNITUDE(x, y) (abs(x) > abs(y) ? (x) : (y))

-(void) rumble:(unsigned short)controllerNumber lowFreqMotor:(unsigned short)lowFreqMotor highFreqMotor:(unsigned short)highFreqMotor
{
    Controller* controller = [_controllers objectForKey:[NSNumber numberWithInteger:controllerNumber]];
    if (controller == nil && controllerNumber == 0 && _oscEnabled) {
        // TODO: Rumble emulation for OSC
    }
    if (controller == nil) {
        // No connected controller for this player
        return;
    }
    
    [HapticContext applyLowFreqAmplitude:lowFreqMotor
                        highFreqAmplitude:highFreqMotor
                               toLowMotor:controller.lowFreqMotor
                                highMotor:controller.highFreqMotor];
}

-(void) rumbleTriggers:(uint16_t)controllerNumber leftTrigger:(uint16_t)leftTrigger rightTrigger:(uint16_t)rightTrigger
{
    Controller* controller = [_controllers objectForKey:[NSNumber numberWithInteger:controllerNumber]];
    if (controller == nil && controllerNumber == 0 && _oscEnabled) {
        // TODO: Trigger rumble emulation for OSC
    }
    if (controller == nil) {
        // No connected controller for this player
        return;
    }
    
    [controller.leftTriggerMotor setMotorAmplitude:leftTrigger];
    [controller.rightTriggerMotor setMotorAmplitude:rightTrigger];
}

#if !TARGET_OS_TV
- (UIInterfaceOrientation)currentInterfaceOrientation {
    if (@available(iOS 13.0, *)) {
        UIWindowScene *fallbackScene = nil;
        for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
            if (![scene isKindOfClass:[UIWindowScene class]]) {
                continue;
            }
            UIWindowScene *windowScene = (UIWindowScene *)scene;
            UIInterfaceOrientation orientation = windowScene.interfaceOrientation;
            if (windowScene.activationState == UISceneActivationStateForegroundActive &&
                orientation != UIInterfaceOrientationUnknown) {
                return orientation;
            }
            if (fallbackScene == nil && orientation != UIInterfaceOrientationUnknown) {
                fallbackScene = windowScene;
            }
        }
        if (fallbackScene != nil) {
            return fallbackScene.interfaceOrientation;
        }
    }
    return UIInterfaceOrientationPortrait;
}

- (void)stopDeviceMotionUpdatesForController:(Controller *)controller clearRequest:(BOOL)clearRequest {
    if (controller != nil) {
        [controller.accelTimer invalidate];
        controller.accelTimer = nil;
        [controller.gyroTimer invalidate];
        controller.gyroTimer = nil;
    }

    if (controller == nil || controller == _deviceMotionController) {
        if (_deviceAccelStarted) {
            [_deviceMotionManager stopAccelerometerUpdates];
            _deviceAccelStarted = NO;
        }
        if (_deviceGyroStarted) {
            [_deviceMotionManager stopGyroUpdates];
            _deviceGyroStarted = NO;
            LiSendControllerMotionEvent((uint8_t)_deviceMotionControllerNumber, LI_MOTION_TYPE_GYRO, 0.f, 0.f, 0.f);
        }
        if (clearRequest) {
            _deviceAccelReportRateHz = 0;
            _deviceGyroReportRateHz = 0;
            _deviceMotionController = nil;
            _deviceMotionControllerNumber = 0;
        }
    }
}

- (void)applyDeviceMotionSensorState:(Controller *)controller
                    controllerNumber:(uint16_t)controllerNumber
                          motionType:(uint8_t)motionType
                        reportRateHz:(uint16_t)reportRateHz {
    __weak typeof(self) weakSelf = self;
    switch (motionType) {
        case LI_MOTION_TYPE_ACCEL: {
            [controller.accelTimer invalidate];
            controller.accelTimer = nil;
            if (_deviceAccelStarted) {
                [_deviceMotionManager stopAccelerometerUpdates];
                _deviceAccelStarted = NO;
            }

            if (reportRateHz > 0 && !_appInBackground && _deviceHasAccelerometer) {
                controller.hasLastDeviceAccelSample = NO;
                controller.hasLoggedFirstAccelSample = NO;
                _deviceMotionManager.accelerometerUpdateInterval = 1.0 / reportRateHz;
                [_deviceMotionManager startAccelerometerUpdates];
                _deviceAccelStarted = YES;

                NSTimer *timer = [NSTimer timerWithTimeInterval:1.0 / reportRateHz repeats:YES block:^(NSTimer * _Nonnull t) {
                    ControllerSupport *timerSelf = weakSelf;
                    if (timerSelf == nil || timerSelf->_appInBackground || timerSelf->_deviceMotionController != controller) {
                        [t invalidate];
                        return;
                    }
                    if (controller != timerSelf->_oscController &&
                        [timerSelf->_controllers objectForKey:@(controllerNumber)] != controller) {
                        [t invalidate];
                        return;
                    }
                    CMAccelerometerData *data = timerSelf->_deviceMotionManager.accelerometerData;
                    if (data == nil) {
                        return;
                    }
                    CMAcceleration sample = data.acceleration;
                    if (controller.hasLastDeviceAccelSample &&
                        sample.x == controller.lastDeviceAccelX &&
                        sample.y == controller.lastDeviceAccelY &&
                        sample.z == controller.lastDeviceAccelZ) {
                        return;
                    }
                    controller.hasLastDeviceAccelSample = YES;
                    controller.lastDeviceAccelX = sample.x;
                    controller.lastDeviceAccelY = sample.y;
                    controller.lastDeviceAccelZ = sample.z;

                    UIInterfaceOrientation orientation = [timerSelf currentInterfaceOrientation];
                    SLMotionVector3 converted = SLConvertDeviceAccelerationToMoonlight(sample.x, sample.y, sample.z, orientation);
                    if (!controller.hasLoggedFirstAccelSample) {
                        controller.hasLoggedFirstAccelSample = YES;
                        Log(LOG_I, @"Controller %u first device-emulated accel: raw=(%.3f, %.3f, %.3f) g -> sent=(%.3f, %.3f, %.3f) m/s^2 (orientation=%ld rate=%uHz)",
                            controllerNumber,
                            sample.x, sample.y, sample.z,
                            converted.x, converted.y, converted.z,
                            (long)orientation,
                            reportRateHz);
                    }

                    LiSendControllerMotionEvent((uint8_t)controllerNumber,
                                                LI_MOTION_TYPE_ACCEL,
                                                converted.x,
                                                converted.y,
                                                converted.z);
                }];
                controller.accelTimer = timer;
                [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
            }
            break;
        }

        case LI_MOTION_TYPE_GYRO: {
            [controller.gyroTimer invalidate];
            controller.gyroTimer = nil;
            BOOL wasGyroStarted = _deviceGyroStarted;
            if (_deviceGyroStarted) {
                [_deviceMotionManager stopGyroUpdates];
                _deviceGyroStarted = NO;
            }

            if (reportRateHz > 0 && !_appInBackground && _deviceHasGyroscope) {
                controller.hasLastDeviceGyroSample = NO;
                controller.hasLoggedFirstGyroSample = NO;
                _deviceMotionManager.gyroUpdateInterval = 1.0 / reportRateHz;
                [_deviceMotionManager startGyroUpdates];
                _deviceGyroStarted = YES;

                NSTimer *timer = [NSTimer timerWithTimeInterval:1.0 / reportRateHz repeats:YES block:^(NSTimer * _Nonnull t) {
                    ControllerSupport *timerSelf = weakSelf;
                    if (timerSelf == nil || timerSelf->_appInBackground || timerSelf->_deviceMotionController != controller) {
                        [t invalidate];
                        return;
                    }
                    if (controller != timerSelf->_oscController &&
                        [timerSelf->_controllers objectForKey:@(controllerNumber)] != controller) {
                        [t invalidate];
                        return;
                    }
                    CMGyroData *data = timerSelf->_deviceMotionManager.gyroData;
                    if (data == nil) {
                        return;
                    }
                    CMRotationRate sample = data.rotationRate;
                    if (controller.hasLastDeviceGyroSample &&
                        sample.x == controller.lastDeviceGyroX &&
                        sample.y == controller.lastDeviceGyroY &&
                        sample.z == controller.lastDeviceGyroZ) {
                        return;
                    }
                    controller.hasLastDeviceGyroSample = YES;
                    controller.lastDeviceGyroX = sample.x;
                    controller.lastDeviceGyroY = sample.y;
                    controller.lastDeviceGyroZ = sample.z;

                    UIInterfaceOrientation orientation = [timerSelf currentInterfaceOrientation];
                    SLMotionVector3 converted = SLConvertDeviceRotationRateToMoonlight(sample.x, sample.y, sample.z, orientation);
                    if (!controller.hasLoggedFirstGyroSample) {
                        controller.hasLoggedFirstGyroSample = YES;
                        Log(LOG_I, @"Controller %u first device-emulated gyro: raw=(%.3f, %.3f, %.3f) rad/s -> sent=(%.3f, %.3f, %.3f) deg/s (orientation=%ld rate=%uHz)",
                            controllerNumber,
                            sample.x, sample.y, sample.z,
                            converted.x, converted.y, converted.z,
                            (long)orientation,
                            reportRateHz);
                    }

                    LiSendControllerMotionEvent((uint8_t)controllerNumber,
                                                LI_MOTION_TYPE_GYRO,
                                                converted.x,
                                                converted.y,
                                                converted.z);
                }];
                controller.gyroTimer = timer;
                [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
            } else if (wasGyroStarted && reportRateHz == 0) {
                LiSendControllerMotionEvent((uint8_t)controllerNumber, LI_MOTION_TYPE_GYRO, 0.f, 0.f, 0.f);
            }
            break;
        }
    }
}

- (void)setDeviceMotionEventStateForController:(Controller *)controller
                              controllerNumber:(uint16_t)controllerNumber
                                    motionType:(uint8_t)motionType
                                  reportRateHz:(uint16_t)reportRateHz {
    uint16_t clampedHz = SLClampDeviceMotionReportRateHz(reportRateHz);
    if (_deviceMotionController != nil && _deviceMotionController != controller) {
        [self stopDeviceMotionUpdatesForController:_deviceMotionController clearRequest:YES];
    }

    _deviceMotionController = controller;
    _deviceMotionControllerNumber = controllerNumber;
    if (motionType == LI_MOTION_TYPE_ACCEL) {
        _deviceAccelReportRateHz = clampedHz;
    } else if (motionType == LI_MOTION_TYPE_GYRO) {
        _deviceGyroReportRateHz = clampedHz;
    }

    [self applyDeviceMotionSensorState:controller
                      controllerNumber:controllerNumber
                            motionType:motionType
                          reportRateHz:clampedHz];

    if (_deviceAccelReportRateHz == 0 && _deviceGyroReportRateHz == 0) {
        _deviceMotionController = nil;
        _deviceMotionControllerNumber = 0;
    }
}
#endif

- (void) setMotionEventState:(uint16_t)controllerNumber motionType:(uint8_t)motionType reportRateHz:(uint16_t)reportRateHz
{
    if (@available(iOS 14.0, tvOS 14.0, *)) {
        __weak typeof(self) weakSelf = self;
        SLRunOnMainQueue(^{
            ControllerSupport *strongSelf = weakSelf;
            if (strongSelf == nil) {
                return;
            }
            Controller* controller = [strongSelf->_controllers objectForKey:[NSNumber numberWithInteger:controllerNumber]];
#if !TARGET_OS_TV
            if (controller == nil && controllerNumber == 0 &&
                strongSelf->_oscController.usesDeviceMotionFallback &&
                (strongSelf->_oscEnabled || strongSelf->_oscController.reportedArrival)) {
                controller = strongSelf->_oscController;
            }
            if (controller != nil && controller.usesDeviceMotionFallback) {
                [strongSelf setDeviceMotionEventStateForController:controller
                                                  controllerNumber:controllerNumber
                                                        motionType:motionType
                                                      reportRateHz:reportRateHz];
                return;
            }
#endif
            if (controller == nil || controller.gamepad.motion == nil) {
                return;
            }

            switch (motionType) {
                case LI_MOTION_TYPE_ACCEL:
                    [controller.accelTimer invalidate];
                    controller.accelTimer = nil;

                    if (reportRateHz && controller.gamepad.motion.hasGravityAndUserAcceleration) {
                        // Reset the last motion sample and one-shot diagnostic flag
                        GCAcceleration emptyAccelSample = {};
                        controller.lastAccelSample = emptyAccelSample;
                        controller.hasLoggedFirstAccelSample = NO;

                        NSTimer *timer = [NSTimer timerWithTimeInterval:1.0 / reportRateHz repeats:YES block:^(NSTimer * _Nonnull t) {
                            ControllerSupport *timerSelf = weakSelf;
                            if (timerSelf == nil || [timerSelf->_controllers objectForKey:@(controllerNumber)] != controller) {
                                [t invalidate];
                                return;
                            }
                            GCMotion *motion = controller.gamepad.motion;
                            if (motion == nil) {
                                return;
                            }
                            // Don't send duplicate samples
                            GCAcceleration lastAccelSample = controller.lastAccelSample;
                            GCAcceleration accelSample = motion.acceleration;
                            if (memcmp(&accelSample, &lastAccelSample, sizeof(accelSample)) == 0) {
                                return;
                            }
                            controller.lastAccelSample = accelSample;

                            SLMotionVector3 converted = SLConvertGCMotionAccelerationToMoonlight(accelSample.x, accelSample.y, accelSample.z);
                            if (!controller.hasLoggedFirstAccelSample) {
                                controller.hasLoggedFirstAccelSample = YES;
                                Log(LOG_I, @"Controller %u first accel: raw=(%.3f, %.3f, %.3f) g -> sent=(%.3f, %.3f, %.3f) m/s^2 (manual=%d active=%d)",
                                    controllerNumber,
                                    accelSample.x, accelSample.y, accelSample.z,
                                    converted.x, converted.y, converted.z,
                                    motion.sensorsRequireManualActivation ? 1 : 0,
                                    motion.sensorsActive ? 1 : 0);
                            }

                            LiSendControllerMotionEvent((uint8_t)controllerNumber,
                                                        LI_MOTION_TYPE_ACCEL,
                                                        converted.x,
                                                        converted.y,
                                                        converted.z);
                        }];
                        controller.accelTimer = timer;
                        [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
                    }
                    break;

                case LI_MOTION_TYPE_GYRO:
                    [controller.gyroTimer invalidate];
                    controller.gyroTimer = nil;

                    if (reportRateHz && controller.gamepad.motion.hasRotationRate) {
                        // Reset the last motion sample and one-shot diagnostic flag
                        GCRotationRate emptyGyroSample = {};
                        controller.lastGyroSample = emptyGyroSample;
                        controller.hasLoggedFirstGyroSample = NO;

                        NSTimer *timer = [NSTimer timerWithTimeInterval:1.0 / reportRateHz repeats:YES block:^(NSTimer * _Nonnull t) {
                            ControllerSupport *timerSelf = weakSelf;
                            if (timerSelf == nil || [timerSelf->_controllers objectForKey:@(controllerNumber)] != controller) {
                                [t invalidate];
                                return;
                            }
                            GCMotion *motion = controller.gamepad.motion;
                            if (motion == nil) {
                                return;
                            }
                            // Don't send duplicate samples
                            GCRotationRate lastGyroSample = controller.lastGyroSample;
                            GCRotationRate gyroSample = motion.rotationRate;
                            if (memcmp(&gyroSample, &lastGyroSample, sizeof(gyroSample)) == 0) {
                                return;
                            }
                            controller.lastGyroSample = gyroSample;

                            SLMotionVector3 converted = SLConvertGCMotionRotationRateToMoonlight(gyroSample.x, gyroSample.y, gyroSample.z);
                            if (!controller.hasLoggedFirstGyroSample) {
                                controller.hasLoggedFirstGyroSample = YES;
                                Log(LOG_I, @"Controller %u first gyro: raw=(%.3f, %.3f, %.3f) rad/s -> sent=(%.3f, %.3f, %.3f) deg/s (manual=%d active=%d)",
                                    controllerNumber,
                                    gyroSample.x, gyroSample.y, gyroSample.z,
                                    converted.x, converted.y, converted.z,
                                    motion.sensorsRequireManualActivation ? 1 : 0,
                                    motion.sensorsActive ? 1 : 0);
                            }

                            LiSendControllerMotionEvent((uint8_t)controllerNumber,
                                                        LI_MOTION_TYPE_GYRO,
                                                        converted.x,
                                                        converted.y,
                                                        converted.z);
                        }];
                        controller.gyroTimer = timer;
                        [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
                    }
                    break;
            }

            // Set the motion sensor state if they require manual activation
            if (controller.gamepad.motion.sensorsRequireManualActivation) {
                controller.gamepad.motion.sensorsActive = (controller.gyroTimer != nil || controller.accelTimer != nil);
            }
        });
    }
}

-(void) setControllerLed:(uint16_t)controllerNumber r:(uint8_t)r g:(uint8_t)g b:(uint8_t)b {
    if (@available(iOS 14.0, tvOS 14.0, *)) {
        Controller* controller = [_controllers objectForKey:[NSNumber numberWithInteger:controllerNumber]];
        if (controller == nil) {
            // No connected controller for this player
            return;
        }
        
        if (controller.gamepad.light == nil) {
            // No LED control supported for this controller
            return;
        }
        
        controller.gamepad.light.color = [[GCColor alloc] initWithRed:(r / 255.0f) green:(g / 255.0f) blue:(b / 255.0f)];
    }
}

-(void) setAdaptiveTriggers:(uint16_t)controllerNumber
                 eventFlags:(uint8_t)eventFlags
                   typeLeft:(uint8_t)typeLeft
                  typeRight:(uint8_t)typeRight
                       left:(NSData*)left
                      right:(NSData*)right {
    const uint8_t maskedFlags = (uint8_t)(eventFlags & (DS_EFFECT_RIGHT_TRIGGER | DS_EFFECT_LEFT_TRIGGER));
    if (maskedFlags == 0) {
        return;
    }
    if (@available(iOS 14.5, tvOS 14.5, *)) {
        NSData *leftCopy = [left copy];
        NSData *rightCopy = [right copy];
        __weak typeof(self) weakSelf = self;
        SLRunOnMainQueue(^{
            ControllerSupport *strongSelf = weakSelf;
            if (strongSelf == nil) {
                return;
            }
            Controller *controller = [strongSelf->_controllers objectForKey:@(controllerNumber)];
            if (controller == nil || controller.gamepad == nil) {
                return;
            }
            if (![controller.gamepad.extendedGamepad isKindOfClass:[GCDualSenseGamepad class]]) {
                return;
            }
            GCDualSenseGamepad *dualSense = (GCDualSenseGamepad *)controller.gamepad.extendedGamepad;
#if !TARGET_OS_TV
            BOOL pausedInBackground = strongSelf->_appInBackground;
#else
            BOOL pausedInBackground = NO;
#endif
            if ((maskedFlags & DS_EFFECT_LEFT_TRIGGER) != 0) {
                SLDualSenseAdaptiveTriggerCommand cmd = SLDecodeDualSenseAdaptiveTriggerEffect(
                    typeLeft,
                    (const uint8_t *)leftCopy.bytes,
                    leftCopy.length
                );
                if (cmd.action != SLDualSenseAdaptiveTriggerActionIgnore) {
                    controller.lastLeftAdaptiveTriggerType = typeLeft;
                    controller.lastLeftAdaptiveTriggerParams = leftCopy;
                    controller.leftAdaptiveTriggerActive = (cmd.action != SLDualSenseAdaptiveTriggerActionOff);
                    if (!pausedInBackground) {
                        SLApplyDualSenseAdaptiveTriggerCommand(dualSense.leftTrigger, cmd);
                    }
                }
            }
            if ((maskedFlags & DS_EFFECT_RIGHT_TRIGGER) != 0) {
                SLDualSenseAdaptiveTriggerCommand cmd = SLDecodeDualSenseAdaptiveTriggerEffect(
                    typeRight,
                    (const uint8_t *)rightCopy.bytes,
                    rightCopy.length
                );
                if (cmd.action != SLDualSenseAdaptiveTriggerActionIgnore) {
                    controller.lastRightAdaptiveTriggerType = typeRight;
                    controller.lastRightAdaptiveTriggerParams = rightCopy;
                    controller.rightAdaptiveTriggerActive = (cmd.action != SLDualSenseAdaptiveTriggerActionOff);
                    if (!pausedInBackground) {
                        SLApplyDualSenseAdaptiveTriggerCommand(dualSense.rightTrigger, cmd);
                    }
                }
            }
        });
    }
}

-(void) cleanupControllerAdaptiveTriggers:(Controller*) controller clearState:(BOOL)clearState {
    if (controller == nil) {
        return;
    }
    if (@available(iOS 14.5, tvOS 14.5, *)) {
        SLRunOnMainQueue(^{
            if ((controller.leftAdaptiveTriggerActive || controller.rightAdaptiveTriggerActive) &&
                [controller.gamepad.extendedGamepad isKindOfClass:[GCDualSenseGamepad class]]) {
                GCDualSenseGamepad *dualSense = (GCDualSenseGamepad *)controller.gamepad.extendedGamepad;
                [dualSense.leftTrigger setModeOff];
                [dualSense.rightTrigger setModeOff];
            }
            if (clearState) {
                controller.leftAdaptiveTriggerActive = NO;
                controller.rightAdaptiveTriggerActive = NO;
                controller.lastLeftAdaptiveTriggerType = 0;
                controller.lastRightAdaptiveTriggerType = 0;
                controller.lastLeftAdaptiveTriggerParams = nil;
                controller.lastRightAdaptiveTriggerParams = nil;
            }
        });
    }
}

#if !TARGET_OS_TV
-(void) restoreControllerAdaptiveTriggers:(Controller*) controller {
    if (controller == nil) {
        return;
    }
    if (@available(iOS 14.5, *)) {
        if (![controller.gamepad.extendedGamepad isKindOfClass:[GCDualSenseGamepad class]]) {
            return;
        }
        GCDualSenseGamepad *dualSense = (GCDualSenseGamepad *)controller.gamepad.extendedGamepad;
        if (controller.leftAdaptiveTriggerActive) {
            NSData *leftParams = controller.lastLeftAdaptiveTriggerParams;
            SLDualSenseAdaptiveTriggerCommand cmd = SLDecodeDualSenseAdaptiveTriggerEffect(
                controller.lastLeftAdaptiveTriggerType,
                (const uint8_t *)leftParams.bytes,
                leftParams.length
            );
            SLApplyDualSenseAdaptiveTriggerCommand(dualSense.leftTrigger, cmd);
        }
        if (controller.rightAdaptiveTriggerActive) {
            NSData *rightParams = controller.lastRightAdaptiveTriggerParams;
            SLDualSenseAdaptiveTriggerCommand cmd = SLDecodeDualSenseAdaptiveTriggerEffect(
                controller.lastRightAdaptiveTriggerType,
                (const uint8_t *)rightParams.bytes,
                rightParams.length
            );
            SLApplyDualSenseAdaptiveTriggerCommand(dualSense.rightTrigger, cmd);
        }
    }
}
#endif

-(void) updateLeftStick:(Controller*)controller x:(short)x y:(short)y
{
    @synchronized(controller) {
        controller.lastLeftStickX = x;
        controller.lastLeftStickY = y;
    }
}

-(void) updateRightStick:(Controller*)controller x:(short)x y:(short)y
{
    @synchronized(controller) {
        controller.lastRightStickX = x;
        controller.lastRightStickY = y;
    }
}

-(void) updateLeftTrigger:(Controller*)controller left:(unsigned char)left
{
    @synchronized(controller) {
        controller.lastLeftTrigger = left;
    }
}

-(void) updateRightTrigger:(Controller*)controller right:(unsigned char)right
{
    @synchronized(controller) {
        controller.lastRightTrigger = right;
    }
}

-(void) updateTriggers:(Controller*) controller left:(unsigned char)left right:(unsigned char)right
{
    @synchronized(controller) {
        controller.lastLeftTrigger = left;
        controller.lastRightTrigger = right;
    }
}

-(void) handleSpecialCombosReleased:(Controller*)controller releasedButtons:(int)releasedButtons
{
    if ((controller.emulatingButtonFlags & EMULATING_SELECT) && (releasedButtons & (LB_FLAG | PLAY_FLAG))) {
        controller.lastButtonFlags &= ~BACK_FLAG;
        controller.emulatingButtonFlags &= ~EMULATING_SELECT;
    }
    
    if (controller.emulatingButtonFlags & EMULATING_SPECIAL) {
        // If Select is emulated, we use RB+Start to emulate special, otherwise we use Start+Select
        if (controller.supportedEmulationFlags & EMULATING_SELECT) {
            if (releasedButtons & (RB_FLAG | PLAY_FLAG)) {
                controller.lastButtonFlags &= ~SPECIAL_FLAG;
                controller.emulatingButtonFlags &= ~EMULATING_SPECIAL;
            }
        }
        else {
            if (releasedButtons & (BACK_FLAG | PLAY_FLAG)) {
                controller.lastButtonFlags &= ~SPECIAL_FLAG;
                controller.emulatingButtonFlags &= ~EMULATING_SPECIAL;
            }
        }
    }
}

-(void) handleSpecialCombosPressed:(Controller*)controller pressedButtons:(int)pressedButtons
{
    // Special button combos for select and special
    if (controller.lastButtonFlags & PLAY_FLAG) {
        // If LB and start are down, trigger select
        if (controller.lastButtonFlags & LB_FLAG) {
            if (controller.supportedEmulationFlags & EMULATING_SELECT) {
                controller.lastButtonFlags |= BACK_FLAG;
                controller.lastButtonFlags &= ~(pressedButtons & (PLAY_FLAG | LB_FLAG));
                controller.emulatingButtonFlags |= EMULATING_SELECT;
            }
        }
        else if (controller.supportedEmulationFlags & EMULATING_SPECIAL) {
            // If Select is emulated too, use RB+Start to emulate special
            if (controller.supportedEmulationFlags & EMULATING_SELECT) {
                if (controller.lastButtonFlags & RB_FLAG) {
                    controller.lastButtonFlags |= SPECIAL_FLAG;
                    controller.lastButtonFlags &= ~(pressedButtons & (PLAY_FLAG | RB_FLAG));
                    controller.emulatingButtonFlags |= EMULATING_SPECIAL;
                }
            }
            else {
                // If Select is physical, use Start+Select to emulate special
                if (controller.lastButtonFlags & BACK_FLAG) {
                    controller.lastButtonFlags |= SPECIAL_FLAG;
                    controller.lastButtonFlags &= ~(pressedButtons & (PLAY_FLAG | BACK_FLAG));
                    controller.emulatingButtonFlags |= EMULATING_SPECIAL;
                }
            }
        }
    }
}

-(void) updateButtonFlags:(Controller*)controller flags:(int)flags
{
    @synchronized(controller) {
        // Compute button deltas before overwriting lastButtonFlags
        int previousFlags = controller.lastButtonFlags;
        int releasedButtons = (previousFlags ^ flags) & ~flags;
        int pressedButtons = (previousFlags ^ flags) & flags;
        controller.lastButtonFlags = flags;
        
        [self handleSpecialCombosReleased:controller releasedButtons:releasedButtons];
        
        [self handleSpecialCombosPressed:controller pressedButtons:pressedButtons];
    }
}

-(void) setButtonFlag:(Controller*)controller flags:(int)flags
{
    @synchronized(controller) {
        controller.lastButtonFlags |= flags;
        [self handleSpecialCombosPressed:controller pressedButtons:flags];
    }
}

-(void) clearButtonFlag:(Controller*)controller flags:(int)flags
{
    @synchronized(controller) {
        controller.lastButtonFlags &= ~flags;
        [self handleSpecialCombosReleased:controller releasedButtons:flags];
    }
}

-(uint16_t) getActiveGamepadMask
{
    return (_multiController ? _controllerNumbers : 1) | (_oscEnabled ? 1 : 0);
}

-(void) updateFinished:(Controller*)controller
{
    if (controller == nil) {
        return;
    }
    BOOL exitRequested = NO;
    
    [_controllerStreamLock lock];
    @synchronized(controller) {
        // Handle Start+Select+L1+R1 gamepad quit combo
        if (controller.lastButtonFlags == (PLAY_FLAG | BACK_FLAG | LB_FLAG | RB_FLAG)) {
            controller.lastButtonFlags = 0;
            exitRequested = YES;
        }
        
        // Only send controller events if we successfully reported controller arrival
        if ([self reportControllerArrival:controller]) {
            uint32_t buttonFlags = controller.lastButtonFlags;
            uint8_t leftTrigger = controller.lastLeftTrigger;
            uint8_t rightTrigger = controller.lastRightTrigger;
            int16_t leftStickX = controller.lastLeftStickX;
            int16_t leftStickY = controller.lastLeftStickY;
            int16_t rightStickX = controller.lastRightStickX;
            int16_t rightStickY = controller.lastRightStickY;
            
            // If this is merged with another controller, combine the inputs
            if (controller.mergedWithController) {
                buttonFlags |= controller.mergedWithController.lastButtonFlags;
                leftTrigger = MAX(leftTrigger, controller.mergedWithController.lastLeftTrigger);
                rightTrigger = MAX(rightTrigger, controller.mergedWithController.lastRightTrigger);
                leftStickX = MAX_MAGNITUDE(leftStickX, controller.mergedWithController.lastLeftStickX);
                leftStickY = MAX_MAGNITUDE(leftStickY, controller.mergedWithController.lastLeftStickY);
                rightStickX = MAX_MAGNITUDE(rightStickX, controller.mergedWithController.lastRightStickX);
                rightStickY = MAX_MAGNITUDE(rightStickY, controller.mergedWithController.lastRightStickY);
            }
            
            // Player 1 is always present for OSC
            LiSendMultiControllerEvent(_multiController ? controller.playerIndex : 0, [self getActiveGamepadMask],
                                       buttonFlags, leftTrigger, rightTrigger,
                                       leftStickX, leftStickY, rightStickX, rightStickY);
        }
    }
    [_controllerStreamLock unlock];
    
    if (exitRequested) {
        // Invoke the delegate callback on the main thread
        dispatch_async(dispatch_get_main_queue(), ^{
            [self->_delegate streamExitRequested];
        });
    }
}

+(BOOL) hasKeyboardOrMouse {
    if (@available(iOS 14.0, tvOS 14.0, *)) {
        return GCMouse.mice.count > 0 || GCKeyboard.coalescedKeyboard != nil;
    }
    else {
        return NO;
    }
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

-(void) unregisterControllerCallbacks:(GCController*) controller
{
    if (controller != NULL) {
        controller.controllerPausedHandler = NULL;
        
        if (controller.extendedGamepad != NULL) {
            // Re-enable system gestures on the gamepad buttons now
            if (@available(iOS 14.0, tvOS 14.0, *)) {
                for (GCControllerElement* element in controller.physicalInputProfile.allElements) {
                    element.preferredSystemGestureState = GCSystemGestureStateEnabled;
                }
            }
            
            controller.extendedGamepad.valueChangedHandler = NULL;
        }
    }
}

-(void) initializeControllerHaptics:(Controller*) controller
{
    if (@available(iOS 14.0, tvOS 14.0, *)) {
        GCHapticsLocality lowLocality = [HapticContext resolveMotorLocalityForGamepad:controller.gamepad
                                                                            preferred:GCHapticsLocalityLeftHandle];
        GCHapticsLocality highLocality = [HapticContext resolveMotorLocalityForGamepad:controller.gamepad
                                                                             preferred:GCHapticsLocalityRightHandle];
        if (lowLocality != nil && highLocality != nil && [lowLocality isEqualToString:highLocality]) {
            // Share one HapticContext when both motors map to the same fallback locality so
            // low/high packets combine with max(low, high) instead of overwriting each other.
            HapticContext *sharedMotor = [HapticContext createContextForGamepad:controller.gamepad
                                                                       locality:lowLocality];
            controller.lowFreqMotor = sharedMotor;
            controller.highFreqMotor = sharedMotor;
        }
        else {
            controller.lowFreqMotor = [HapticContext createContextForLowFreqMotor:controller.gamepad];
            controller.highFreqMotor = [HapticContext createContextForHighFreqMotor:controller.gamepad];
        }
        controller.leftTriggerMotor = [HapticContext createContextForLeftTrigger:controller.gamepad];
        controller.rightTriggerMotor = [HapticContext createContextForRightTrigger:controller.gamepad];
    }
    else {
        controller.lowFreqMotor = nil;
        controller.highFreqMotor = nil;
        controller.leftTriggerMotor = nil;
        controller.rightTriggerMotor = nil;
    }
}

-(void) cleanupControllerHaptics:(Controller*) controller
{
    HapticContext *lowMotor = controller.lowFreqMotor;
    HapticContext *highMotor = controller.highFreqMotor;
    HapticContext *leftTriggerMotor = controller.leftTriggerMotor;
    HapticContext *rightTriggerMotor = controller.rightTriggerMotor;

    controller.lowFreqMotor = nil;
    controller.highFreqMotor = nil;
    controller.leftTriggerMotor = nil;
    controller.rightTriggerMotor = nil;

    [lowMotor cleanup];
    if (highMotor != lowMotor) {
        [highMotor cleanup];
    }
    [leftTriggerMotor cleanup];
    [rightTriggerMotor cleanup];
}

-(void) cleanupControllerMotion:(Controller*) controller
{
    if (@available(iOS 14.0, tvOS 14.0, *)) {
        if (controller == nil) {
            return;
        }
        SLRunOnMainQueue(^{
#if !TARGET_OS_TV
            if (controller.usesDeviceMotionFallback) {
                [self stopDeviceMotionUpdatesForController:controller clearRequest:YES];
                return;
            }
#endif
            // Stop sensor sampling timers
            [controller.gyroTimer invalidate];
            controller.gyroTimer = nil;
            [controller.accelTimer invalidate];
            controller.accelTimer = nil;

            // Disable motion sensors if they require manual activation
            if (controller.gamepad && controller.gamepad.motion && controller.gamepad.motion.sensorsRequireManualActivation) {
                controller.gamepad.motion.sensorsActive = NO;
            }
        });
    }
}

-(void) initializeControllerBattery:(Controller*) controller
{
    if (@available(iOS 14.0, tvOS 14.0, *)) {
        if (controller.gamepad.battery) {
            // Poll for updated battery status every 30 seconds
            controller.batteryTimer = [NSTimer scheduledTimerWithTimeInterval:30 repeats:YES block:^(NSTimer *timer) {
                if (controller.lastBatteryState != controller.gamepad.battery.batteryState ||
                    controller.lastBatteryLevel != controller.gamepad.battery.batteryLevel) {
                    uint8_t batteryState;
                    
                    switch (controller.gamepad.battery.batteryState) {
                        case GCDeviceBatteryStateFull:
                            batteryState = LI_BATTERY_STATE_FULL;
                            break;
                        case GCDeviceBatteryStateCharging:
                            batteryState = LI_BATTERY_STATE_CHARGING;
                            break;
                        case GCDeviceBatteryStateDischarging:
                            batteryState = LI_BATTERY_STATE_DISCHARGING;
                            break;
                        case GCDeviceBatteryStateUnknown:
                        default:
                            batteryState = LI_BATTERY_STATE_UNKNOWN;
                            break;
                    }
                    
                    LiSendControllerBatteryEvent(controller.playerIndex, batteryState, (uint8_t)(controller.gamepad.battery.batteryLevel * 100));
                    
                    controller.lastBatteryState = controller.gamepad.battery.batteryState;
                    controller.lastBatteryLevel = controller.gamepad.battery.batteryLevel;
                }
            }];
            
            // Fire the timer immediately to send the initial battery state
            [controller.batteryTimer fire];
        }
    }
}

-(void) cleanupControllerBattery:(Controller*) controller
{
    if (@available(iOS 14.0, tvOS 14.0, *)) {
        [controller.batteryTimer invalidate];
    }
}

-(BOOL) reportControllerArrival:(Controller*) limeController
{
    if (limeController == nil) {
        return NO;
    }
    // Only report arrival once
    if (limeController.reportedArrival) {
        return YES;
    }
    
    uint8_t type = LI_CTYPE_UNKNOWN;
    uint16_t capabilities = 0;
    uint32_t supportedButtonFlags = 0;
    
    GCController *controller = limeController.gamepad;
    if (controller) {
        // This is a physical controller with a corresponding GCController object
        
        // Start is always present
        supportedButtonFlags |= PLAY_FLAG;
        
        // Detect buttons present in the GCExtendedGamepad profile
        if (controller.extendedGamepad.dpad) {
            supportedButtonFlags |= UP_FLAG | DOWN_FLAG | LEFT_FLAG | RIGHT_FLAG;
        }
        if (controller.extendedGamepad.leftShoulder) {
            supportedButtonFlags |= LB_FLAG;
        }
        if (controller.extendedGamepad.rightShoulder) {
            supportedButtonFlags |= RB_FLAG;
        }
        if (@available(iOS 13.0, tvOS 13.0, *)) {
            if (controller.extendedGamepad.buttonOptions) {
                supportedButtonFlags |= BACK_FLAG;
            }
        }
        if (@available(iOS 14.0, tvOS 14.0, *)) {
            if (controller.extendedGamepad.buttonHome) {
                supportedButtonFlags |= SPECIAL_FLAG;
            }
        }
        if (controller.extendedGamepad.buttonA) {
            supportedButtonFlags |= A_FLAG;
        }
        if (controller.extendedGamepad.buttonB) {
            supportedButtonFlags |= B_FLAG;
        }
        if (controller.extendedGamepad.buttonX) {
            supportedButtonFlags |= X_FLAG;
        }
        if (controller.extendedGamepad.buttonY) {
            supportedButtonFlags |= Y_FLAG;
        }
        if (@available(iOS 12.1, tvOS 12.1, *)) {
            if (controller.extendedGamepad.leftThumbstickButton) {
                supportedButtonFlags |= LS_CLK_FLAG;
            }
            if (controller.extendedGamepad.rightThumbstickButton) {
                supportedButtonFlags |= RS_CLK_FLAG;
            }
        }
        if (controller.extendedGamepad.leftTrigger || controller.extendedGamepad.rightTrigger) {
            capabilities |= LI_CCAP_ANALOG_TRIGGERS;
        }
        
        if (@available(iOS 14.0, tvOS 14.0, *)) {
            // Xbox One/Series controller
            if (controller.physicalInputProfile.buttons[GCInputXboxPaddleOne]) {
                supportedButtonFlags |= PADDLE1_FLAG;
            }
            if (controller.physicalInputProfile.buttons[GCInputXboxPaddleTwo]) {
                supportedButtonFlags |= PADDLE2_FLAG;
            }
            if (controller.physicalInputProfile.buttons[GCInputXboxPaddleThree]) {
                supportedButtonFlags |= PADDLE3_FLAG;
            }
            if (controller.physicalInputProfile.buttons[GCInputXboxPaddleFour]) {
                supportedButtonFlags |= PADDLE4_FLAG;
            }
            if (@available(iOS 15.0, tvOS 15.0, *)) {
                if (controller.physicalInputProfile.buttons[GCInputButtonShare]) {
                    supportedButtonFlags |= MISC_FLAG;
                }
            }
            
            // DualShock/DualSense controller
            if (controller.physicalInputProfile.buttons[GCInputDualShockTouchpadButton]) {
                supportedButtonFlags |= TOUCHPAD_FLAG;
            }
            if (controller.physicalInputProfile.dpads[GCInputDualShockTouchpadOne]) {
                capabilities |= LI_CCAP_TOUCHPAD;
            }
            
            if ([controller.extendedGamepad isKindOfClass:[GCXboxGamepad class]]) {
                type = LI_CTYPE_XBOX;
            }
            else if ([controller.extendedGamepad isKindOfClass:[GCDualShockGamepad class]]) {
                type = LI_CTYPE_PS;
            }
            
            if (@available(iOS 14.5, tvOS 14.5, *)) {
                if ([controller.extendedGamepad isKindOfClass:[GCDualSenseGamepad class]]) {
                    type = LI_CTYPE_PS;
                }
            }
            
            // Detect supported haptics localities
            if (controller.haptics) {
                NSSet<GCHapticsLocality> *localities = controller.haptics.supportedLocalities;
                if ([HapticContext resolveMotorLocalityFromSupportedLocalities:localities preferred:GCHapticsLocalityLeftHandle] != nil ||
                    [HapticContext resolveMotorLocalityFromSupportedLocalities:localities preferred:GCHapticsLocalityRightHandle] != nil) {
                    capabilities |= LI_CCAP_RUMBLE;
                }
                if ([localities containsObject:GCHapticsLocalityTriggers] ||
                    [localities containsObject:GCHapticsLocalityLeftTrigger] ||
                    [localities containsObject:GCHapticsLocalityRightTrigger]) {
                    capabilities |= LI_CCAP_TRIGGER_RUMBLE;
                }
            }
            
            // Detect supported motion sensors
            BOOL hasNativeAccel = NO;
            BOOL hasNativeGyro = NO;
            if (controller.motion) {
                if (controller.motion.hasGravityAndUserAcceleration) {
                    capabilities |= LI_CCAP_ACCEL;
                    hasNativeAccel = YES;
                }
                if (controller.motion.hasRotationRate) {
                    capabilities |= LI_CCAP_GYRO;
                    hasNativeGyro = YES;
                }
            }
#if !TARGET_OS_TV
            if (SLShouldUseDeviceMotionFallback(_deviceMotionFallbackEnabled,
                                                limeController.playerIndex,
                                                hasNativeAccel,
                                                hasNativeGyro,
                                                _deviceHasAccelerometer,
                                                _deviceHasGyroscope)) {
                if (_deviceHasAccelerometer) {
                    capabilities |= LI_CCAP_ACCEL;
                }
                if (_deviceHasGyroscope) {
                    capabilities |= LI_CCAP_GYRO;
                }
                uint8_t resolvedType = SLResolveReportedControllerType(type, YES);
                Log(LOG_I, @"Controller %d enabling device-emulated motion fallback (detectedType=%u -> reportedType=%u, caps=0x%x)",
                    limeController.playerIndex, type, resolvedType, capabilities);
                type = resolvedType;
                limeController.usesDeviceMotionFallback = YES;
            }
#endif
            
            // Detect RGB LED support
            if (controller.light) {
                capabilities |= LI_CCAP_RGB_LED;
            }
            
            // Detect battery support
            if (controller.battery) {
                capabilities |= LI_CCAP_BATTERY_STATE;
            }
        }
    }
    else {
        // This is a virtual controller corresponding to our OSC

        // TODO: Support various layouts and button labels on the OSC
        type = LI_CTYPE_XBOX;
        capabilities = 0;
        supportedButtonFlags =
            PLAY_FLAG | BACK_FLAG | UP_FLAG | DOWN_FLAG | LEFT_FLAG | RIGHT_FLAG |
            LB_FLAG | RB_FLAG | LS_CLK_FLAG | RS_CLK_FLAG | A_FLAG | B_FLAG | X_FLAG | Y_FLAG;
#if !TARGET_OS_TV
        if ([_controllers objectForKey:@(0)] == nil &&
            SLShouldUseDeviceMotionFallback(_deviceMotionFallbackEnabled,
                                            limeController.playerIndex,
                                            NO,
                                            NO,
                                            _deviceHasAccelerometer,
                                            _deviceHasGyroscope)) {
            if (_deviceHasAccelerometer) {
                capabilities |= LI_CCAP_ACCEL;
            }
            if (_deviceHasGyroscope) {
                capabilities |= LI_CCAP_GYRO;
            }
            uint8_t resolvedType = SLResolveReportedControllerType(type, YES);
            Log(LOG_I, @"OSC controller %d enabling device-emulated motion fallback (detectedType=%u -> reportedType=%u, caps=0x%x)",
                limeController.playerIndex, type, resolvedType, capabilities);
            type = resolvedType;
            limeController.usesDeviceMotionFallback = YES;
        }
#endif
    }

    // Report the new controller to the host
    // NB: This will fail if the connection hasn't been fully established yet
    // and we will try again later.
    if (LiSendControllerArrivalEvent(limeController.playerIndex,
                                     [self getActiveGamepadMask],
                                     type,
                                     supportedButtonFlags,
                                     capabilities) != 0) {
        return NO;
    }
    
    // Begin polling for battery status on physical controllers
    if (controller != nil) {
        [self initializeControllerBattery:limeController];
    }
    
    // Remember that we've reported arrival already
    limeController.reportedArrival = YES;
    return YES;
}

-(void) handleControllerTouchpad:(Controller*)controller touch:(GCControllerDirectionPad*)touch index:(int)index
{
    controller_touch_context_t context = index == 0 ? controller.primaryTouch : controller.secondaryTouch;
    
    // Clamp normalized coordinates to [0, 1] and invert Y to match Moonlight/SDL conventions
    float normalizedX = 0.0f;
    float normalizedY = 0.0f;
    SLConvertControllerTouchpadPoint(touch.xAxis.value, touch.yAxis.value, &normalizedX, &normalizedY);
    
    // If we went from a touch to no touch, generate a touch up event
    if ((context.lastX || context.lastY) && (!touch.xAxis.value && !touch.yAxis.value)) {
        LiSendControllerTouchEvent(controller.playerIndex, LI_TOUCH_EVENT_UP, index, normalizedX, normalizedY, SLControllerTouchpadPressureForEvent(LI_TOUCH_EVENT_UP));
    }
    else if (touch.xAxis.value || touch.yAxis.value) {
        // If we went from no touch to a touch, generate a touch down event
        if (!context.lastX && !context.lastY) {
            LiSendControllerTouchEvent(controller.playerIndex, LI_TOUCH_EVENT_DOWN, index, normalizedX, normalizedY, SLControllerTouchpadPressureForEvent(LI_TOUCH_EVENT_DOWN));
        }
        else if (context.lastX != touch.xAxis.value || context.lastY != touch.yAxis.value) {
            // Otherwise it's just a move
            LiSendControllerTouchEvent(controller.playerIndex, LI_TOUCH_EVENT_MOVE, index, normalizedX, normalizedY, SLControllerTouchpadPressureForEvent(LI_TOUCH_EVENT_MOVE));
        }
    }
    
    // We have to assign the whole struct because this is a property rather than a standard
    // field that we could modify through a pointer.
    if (index == 0) {
        controller.primaryTouch = (controller_touch_context_t) {
            touch.xAxis.value,
            touch.yAxis.value
        };
    }
    else {
        controller.secondaryTouch = (controller_touch_context_t) {
            touch.xAxis.value,
            touch.yAxis.value
        };
    }
}

-(void) registerControllerCallbacks:(GCController*) controller
{
    if (controller != NULL) {
        // iOS 13 allows the Start button to behave like a normal button, however
        // older MFi controllers can send an instant down+up event for the start button
        // which means the button will not be down long enough to register on the PC.
        // To work around this issue, use the old controllerPausedHandler if the controller
        // doesn't have a Select button (which indicates it probably doesn't have a proper
        // Start button either).
        BOOL useLegacyPausedHandler = YES;
        if (@available(iOS 13.0, tvOS 13.0, *)) {
            if (controller.extendedGamepad != nil &&
                controller.extendedGamepad.buttonOptions != nil) {
                useLegacyPausedHandler = NO;
            }
        }
        
        if (useLegacyPausedHandler) {
            controller.controllerPausedHandler = ^(GCController *controller) {
                NSInteger playerIndex = controller.playerIndex;
                if (playerIndex < 0 || playerIndex >= 4) {
                    return;
                }
                Controller* limeController = [self->_controllers objectForKey:[NSNumber numberWithInteger:playerIndex]];
                if (limeController == nil) {
                    return;
                }
                
                // Get off the main thread
                dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_HIGH, 0), ^{
                    [self setButtonFlag:limeController flags:PLAY_FLAG];
                    [self updateFinished:limeController];
                    
                    // Pause for 100 ms
                    usleep(100 * 1000);
                    
                    [self clearButtonFlag:limeController flags:PLAY_FLAG];
                    [self updateFinished:limeController];
                });
            };
        }
        
        if (controller.extendedGamepad != NULL) {
            // Disable system gestures on the gamepad to avoid interfering
            // with in-game controller actions
            if (@available(iOS 14.0, tvOS 14.0, *)) {
                for (GCControllerElement* element in controller.physicalInputProfile.allElements) {
                    element.preferredSystemGestureState = GCSystemGestureStateDisabled;
                }
            }
            
            controller.extendedGamepad.valueChangedHandler = ^(GCExtendedGamepad *gamepad, GCControllerElement *element) {
                NSInteger playerIndex = gamepad.controller.playerIndex;
                if (playerIndex < 0 || playerIndex >= 4) {
                    return;
                }
                Controller* limeController = [self->_controllers objectForKey:[NSNumber numberWithInteger:playerIndex]];
                if (limeController == nil) {
                    return;
                }
                short leftStickX, leftStickY;
                short rightStickX, rightStickY;
                unsigned char leftTrigger, rightTrigger;
                
                if (self->_swapABXYButtons) {
                    UPDATE_BUTTON_FLAG(limeController, B_FLAG, gamepad.buttonA.pressed);
                    UPDATE_BUTTON_FLAG(limeController, A_FLAG, gamepad.buttonB.pressed);
                    UPDATE_BUTTON_FLAG(limeController, Y_FLAG, gamepad.buttonX.pressed);
                    UPDATE_BUTTON_FLAG(limeController, X_FLAG, gamepad.buttonY.pressed);
                }
                else {
                    UPDATE_BUTTON_FLAG(limeController, A_FLAG, gamepad.buttonA.pressed);
                    UPDATE_BUTTON_FLAG(limeController, B_FLAG, gamepad.buttonB.pressed);
                    UPDATE_BUTTON_FLAG(limeController, X_FLAG, gamepad.buttonX.pressed);
                    UPDATE_BUTTON_FLAG(limeController, Y_FLAG, gamepad.buttonY.pressed);
                }
                
                UPDATE_BUTTON_FLAG(limeController, UP_FLAG, gamepad.dpad.up.pressed);
                UPDATE_BUTTON_FLAG(limeController, DOWN_FLAG, gamepad.dpad.down.pressed);
                UPDATE_BUTTON_FLAG(limeController, LEFT_FLAG, gamepad.dpad.left.pressed);
                UPDATE_BUTTON_FLAG(limeController, RIGHT_FLAG, gamepad.dpad.right.pressed);
                
                UPDATE_BUTTON_FLAG(limeController, LB_FLAG, gamepad.leftShoulder.pressed);
                UPDATE_BUTTON_FLAG(limeController, RB_FLAG, gamepad.rightShoulder.pressed);
                
                // Yay, iOS 12.1 now supports analog stick buttons
                if (@available(iOS 12.1, tvOS 12.1, *)) {
                    if (gamepad.leftThumbstickButton != nil) {
                        UPDATE_BUTTON_FLAG(limeController, LS_CLK_FLAG, gamepad.leftThumbstickButton.pressed);
                    }
                    if (gamepad.rightThumbstickButton != nil) {
                        UPDATE_BUTTON_FLAG(limeController, RS_CLK_FLAG, gamepad.rightThumbstickButton.pressed);
                    }
                }
                
                if (@available(iOS 13.0, tvOS 13.0, *)) {
                    // Options button is optional (only present on Xbox One S and PS4 gamepads)
                    if (gamepad.buttonOptions != nil) {
                        UPDATE_BUTTON_FLAG(limeController, BACK_FLAG, gamepad.buttonOptions.pressed);

                        // For older MFi gamepads, the menu button will already be handled by
                        // the controllerPausedHandler.
                        UPDATE_BUTTON_FLAG(limeController, PLAY_FLAG, gamepad.buttonMenu.pressed);
                    }
                }
                
                if (@available(iOS 14.0, tvOS 14.0, *)) {
                    // Home/Guide button is optional (only present on Xbox One S and PS4 gamepads)
                    if (gamepad.buttonHome != nil) {
                        UPDATE_BUTTON_FLAG(limeController, SPECIAL_FLAG, gamepad.buttonHome.pressed);
                    }
                    
                    // Xbox One/Series controllers
                    if (gamepad.controller.physicalInputProfile.buttons[GCInputXboxPaddleOne]) {
                        UPDATE_BUTTON_FLAG(limeController, PADDLE1_FLAG, gamepad.controller.physicalInputProfile.buttons[GCInputXboxPaddleOne].pressed);
                    }
                    if (gamepad.controller.physicalInputProfile.buttons[GCInputXboxPaddleTwo]) {
                        UPDATE_BUTTON_FLAG(limeController, PADDLE2_FLAG, gamepad.controller.physicalInputProfile.buttons[GCInputXboxPaddleTwo].pressed);
                    }
                    if (gamepad.controller.physicalInputProfile.buttons[GCInputXboxPaddleThree]) {
                        UPDATE_BUTTON_FLAG(limeController, PADDLE3_FLAG, gamepad.controller.physicalInputProfile.buttons[GCInputXboxPaddleThree].pressed);
                    }
                    if (gamepad.controller.physicalInputProfile.buttons[GCInputXboxPaddleFour]) {
                        UPDATE_BUTTON_FLAG(limeController, PADDLE4_FLAG, gamepad.controller.physicalInputProfile.buttons[GCInputXboxPaddleFour].pressed);
                    }
                    if (@available(iOS 15.0, tvOS 15.0, *)) {
                        if (gamepad.controller.physicalInputProfile.buttons[GCInputButtonShare]) {
                            UPDATE_BUTTON_FLAG(limeController, MISC_FLAG, gamepad.controller.physicalInputProfile.buttons[GCInputButtonShare].pressed);
                        }
                    }
                    
                    // DualShock/DualSense controllers
                    if (gamepad.controller.physicalInputProfile.buttons[GCInputDualShockTouchpadButton]) {
                        UPDATE_BUTTON_FLAG(limeController, TOUCHPAD_FLAG, gamepad.controller.physicalInputProfile.buttons[GCInputDualShockTouchpadButton].pressed);
                    }
                    if (gamepad.controller.physicalInputProfile.dpads[GCInputDualShockTouchpadOne]) {
                        [self handleControllerTouchpad:limeController
                                                 touch:gamepad.controller.physicalInputProfile.dpads[GCInputDualShockTouchpadOne]
                                                 index:0];
                    }
                    if (gamepad.controller.physicalInputProfile.dpads[GCInputDualShockTouchpadTwo]) {
                        [self handleControllerTouchpad:limeController
                                                 touch:gamepad.controller.physicalInputProfile.dpads[GCInputDualShockTouchpadTwo]
                                                 index:1];
                    }
                }
                
                leftStickX = gamepad.leftThumbstick.xAxis.value * 0x7FFE;
                leftStickY = gamepad.leftThumbstick.yAxis.value * 0x7FFE;
                
                rightStickX = gamepad.rightThumbstick.xAxis.value * 0x7FFE;
                rightStickY = gamepad.rightThumbstick.yAxis.value * 0x7FFE;
                
                leftTrigger = gamepad.leftTrigger.value * 0xFF;
                rightTrigger = gamepad.rightTrigger.value * 0xFF;
                
                [self updateLeftStick:limeController x:leftStickX y:leftStickY];
                [self updateRightStick:limeController x:rightStickX y:rightStickY];
                [self updateTriggers:limeController left:leftTrigger right:rightTrigger];
                [self updateFinished:limeController];
            };
        }
    } else {
        Log(LOG_W, @"Tried to register controller callbacks on NULL controller");
    }
}

-(void) unregisterMouseCallbacks:(GCMouse*)mouse API_AVAILABLE(ios(14.0)) {
    mouse.mouseInput.mouseMovedHandler = nil;
    
    mouse.mouseInput.leftButton.pressedChangedHandler = nil;
    mouse.mouseInput.middleButton.pressedChangedHandler = nil;
    mouse.mouseInput.rightButton.pressedChangedHandler = nil;
    
    for (GCControllerButtonInput* auxButton in mouse.mouseInput.auxiliaryButtons) {
        auxButton.pressedChangedHandler = nil;
    }
    
#if TARGET_OS_TV
    mouse.mouseInput.scroll.xAxis.valueChangedHandler = nil;
    mouse.mouseInput.scroll.yAxis.valueChangedHandler = nil;
#endif
}

-(void) registerMouseCallbacks:(GCMouse*) mouse API_AVAILABLE(ios(14.0)) {
    mouse.mouseInput.mouseMovedHandler = ^(GCMouseInput * _Nonnull mouse, float deltaX, float deltaY) {
        self->accumulatedDeltaX += deltaX / MOUSE_SPEED_DIVISOR;
        self->accumulatedDeltaY += -deltaY / MOUSE_SPEED_DIVISOR;
        
        short truncatedDeltaX = (short)self->accumulatedDeltaX;
        short truncatedDeltaY = (short)self->accumulatedDeltaY;
        
        if (truncatedDeltaX != 0 || truncatedDeltaY != 0) {
            LiSendMouseMoveEvent(truncatedDeltaX, truncatedDeltaY);
            
            self->accumulatedDeltaX -= truncatedDeltaX;
            self->accumulatedDeltaY -= truncatedDeltaY;
        }
    };
    
    mouse.mouseInput.leftButton.pressedChangedHandler = ^(GCControllerButtonInput * _Nonnull button, float value, BOOL pressed) {
        LiSendMouseButtonEvent(pressed ? BUTTON_ACTION_PRESS : BUTTON_ACTION_RELEASE, BUTTON_LEFT);
    };
    mouse.mouseInput.middleButton.pressedChangedHandler = ^(GCControllerButtonInput * _Nonnull button, float value, BOOL pressed) {
        LiSendMouseButtonEvent(pressed ? BUTTON_ACTION_PRESS : BUTTON_ACTION_RELEASE, BUTTON_MIDDLE);
    };
    mouse.mouseInput.rightButton.pressedChangedHandler = ^(GCControllerButtonInput * _Nonnull button, float value, BOOL pressed) {
        LiSendMouseButtonEvent(pressed ? BUTTON_ACTION_PRESS : BUTTON_ACTION_RELEASE, BUTTON_RIGHT);
    };
    
    if (mouse.mouseInput.auxiliaryButtons != nil) {
        if (mouse.mouseInput.auxiliaryButtons.count >= 1) {
            mouse.mouseInput.auxiliaryButtons[0].pressedChangedHandler = ^(GCControllerButtonInput * _Nonnull button, float value, BOOL pressed) {
                LiSendMouseButtonEvent(pressed ? BUTTON_ACTION_PRESS : BUTTON_ACTION_RELEASE, BUTTON_X1);
            };
        }
        if (mouse.mouseInput.auxiliaryButtons.count >= 2) {
            mouse.mouseInput.auxiliaryButtons[1].pressedChangedHandler = ^(GCControllerButtonInput * _Nonnull button, float value, BOOL pressed) {
                LiSendMouseButtonEvent(pressed ? BUTTON_ACTION_PRESS : BUTTON_ACTION_RELEASE, BUTTON_X2);
            };
        }
    }
    
    // We use UIPanGestureRecognizer on iPadOS because it allows us to distinguish
    // between discrete and continuous scroll events and also works around a bug
    // in iPadOS 15 where discrete scroll events are dropped. tvOS only supports
    // GCMouse for mice, so we will have to just use it and hope for the best.
#if TARGET_OS_TV
    mouse.mouseInput.scroll.xAxis.valueChangedHandler = ^(GCControllerAxisInput * _Nonnull axis, float value) {
        self->accumulatedScrollX += value;
        
        short truncatedScrollX = (short)self->accumulatedScrollX;
        
        if (truncatedScrollX != 0) {
            // Direction is reversed from vertical scrolling
            LiSendHighResHScrollEvent(-truncatedScrollX * 20);
            
            self->accumulatedScrollX -= truncatedScrollX;
        }
    };
    mouse.mouseInput.scroll.yAxis.valueChangedHandler = ^(GCControllerAxisInput * _Nonnull axis, float value) {
        self->accumulatedScrollY += value;
        
        short truncatedScrollY = (short)self->accumulatedScrollY;
        
        if (truncatedScrollY != 0) {
            LiSendHighResScrollEvent(truncatedScrollY * 20);
            
            self->accumulatedScrollY -= truncatedScrollY;
        }
    };
#endif
}

-(void) updateAutoOnScreenControlMode
{
    // Auto on-screen control support may not be enabled
    if (_osc == NULL) {
        return;
    }
    
    OnScreenControlsLevel level = OnScreenControlsLevelFull;
    
    // We currently stop after the first controller we find.
    // Maybe we'll want to change that logic later.
    for (int i = 0; i < [[GCController controllers] count]; i++) {
        GCController *controller = [GCController controllers][i];
        
        if (controller != NULL) {
            if (controller.extendedGamepad != NULL) {
                level = OnScreenControlsLevelAutoGCExtendedGamepad;
                if (@available(iOS 12.1, tvOS 12.1, *)) {
                    if (controller.extendedGamepad.leftThumbstickButton != nil &&
                        controller.extendedGamepad.rightThumbstickButton != nil) {
                        level = OnScreenControlsLevelAutoGCExtendedGamepadWithStickButtons;
                        if (@available(iOS 13.0, tvOS 13.0, *)) {
                            if (controller.extendedGamepad.buttonOptions != nil) {
                                // Has L3/R3 and Select, so we can show nothing :)
                                level = OnScreenControlsLevelOff;
                            }
                        }
                    }
                }
                break;
            }
        }
    }
    
    // If we didn't find a gamepad present and we have a keyboard or mouse, turn
    // the on-screen controls off to get the overlays out of the way.
    if (level == OnScreenControlsLevelFull && [ControllerSupport hasKeyboardOrMouse]) {
        level = OnScreenControlsLevelOff;
        
        // Ensure the virtual gamepad disappears to avoid confusing some games.
        // If the mouse and keyboard disconnect later, it will reappear when the
        // first OSC input is received.
        LiSendMultiControllerEvent(0, 0, 0, 0, 0, 0, 0, 0, 0);
    }
    
    [_osc setLevel:level];
}

-(void) initAutoOnScreenControlMode:(OnScreenControls*)osc
{
    _osc = osc;
    
    [self updateAutoOnScreenControlMode];
}

-(void)setOnScreenControlsEnabled:(BOOL)enabled {
    _oscEnabled = enabled;
}

-(Controller*) assignController:(GCController*)controller {
    for (int i = 0; i < 4; i++) {
        if (!(_controllerNumbers & (1 << i))) {
            _controllerNumbers |= (1 << i);
            controller.playerIndex = i;
            
            Controller* limeController = [[Controller alloc] init];
            limeController.playerIndex = i;
            limeController.supportedEmulationFlags = EMULATING_SPECIAL | EMULATING_SELECT;
            limeController.gamepad = controller;

            // If this is player 0, it shares state with the OSC
            if (i == 0) {
#if !TARGET_OS_TV
                if (_deviceMotionController == _oscController && _oscController != nil) {
                    [self cleanupControllerMotion:_oscController];
                }
#endif
                limeController.mergedWithController = _oscController;
                _oscController.mergedWithController = limeController;
            }
            
            if (@available(iOS 13.0, tvOS 13.0, *)) {
                if (controller.extendedGamepad != nil &&
                    controller.extendedGamepad.buttonOptions != nil) {
                    // Disable select button emulation since we have a physical select button
                    limeController.supportedEmulationFlags &= ~EMULATING_SELECT;
                }
            }
            
            if (@available(iOS 14.0, tvOS 14.0, *)) {
                if (controller.extendedGamepad != nil &&
                    controller.extendedGamepad.buttonHome != nil) {
                    // Disable special button emulation since we have a physical special button
                    limeController.supportedEmulationFlags &= ~EMULATING_SPECIAL;
                }
            }
            
            // Prepare controller haptics for use
            [self initializeControllerHaptics:limeController];

            [_controllers setObject:limeController forKey:[NSNumber numberWithInteger:controller.playerIndex]];
            
            BOOL hasMotion = NO;
            NSString *productCategory = @"unknown";
            if (@available(iOS 14.0, tvOS 14.0, *)) {
                hasMotion = (controller.motion != nil);
                if (controller.productCategory.length > 0) {
                    productCategory = controller.productCategory;
                }
            }
            Log(LOG_I, @"Assigning controller index: %d (vendor=%@, category=%@, profile=%@, motion=%d)",
                i,
                controller.vendorName ?: @"unknown",
                productCategory,
                NSStringFromClass([controller.extendedGamepad class]) ?: @"none",
                hasMotion ? 1 : 0);
            return limeController;
        }
    }
    
    return nil;
}

-(Controller*) getOscController {
    return _oscController;
}

+(bool) isSupportedGamepad:(GCController*) controller {
    return controller.extendedGamepad != nil;
}

#pragma clang diagnostic pop

+(int) getGamepadCount {
    int count = 0;
    
    for (GCController* controller in [GCController controllers]) {
        if ([ControllerSupport isSupportedGamepad:controller]) {
            count++;
        }
    }
    
    return count;
}

+(int) getConnectedGamepadMask:(StreamConfiguration*)streamConfig {
    int mask = 0;
    
    if (streamConfig.multiController) {
        int i = 0;
        for (GCController* controller in [GCController controllers]) {
            if ([ControllerSupport isSupportedGamepad:controller]) {
                mask |= 1 << i++;
            }
        }
    }
    else {
        // Some games don't deal with having controller reconnected
        // properly so always report controller 1 if not in MC mode
        mask = 0x1;
    }
    
    DataManager* dataMan = [[DataManager alloc] init];
    TemporarySettings* settings = [dataMan getSettings];
    OnScreenControlsLevel level = (OnScreenControlsLevel)[settings.onscreenControls integerValue];
    
    // Even if no gamepads are present, we will always count one if OSC is enabled,
    // or it's set to auto and no keyboard or mouse is present. Absolute touch mode
    // disables the OSC.
    TouchMode effectiveTouchMode = (TouchMode)SLEffectiveTouchModeValueForHostPlatform(settings.touchMode, streamConfig.settingsHost.hostPlatform, NULL);
    if (level != OnScreenControlsLevelOff && (![ControllerSupport hasKeyboardOrMouse] || level != OnScreenControlsLevelAuto) && effectiveTouchMode == TouchModeRelative) {
        mask |= 0x1;
    }
    
    return mask;
}

-(NSUInteger) getConnectedGamepadCount
{
    return _controllers.count;
}

-(id) initWithConfig:(StreamConfiguration*)streamConfig delegate:(id<ControllerSupportDelegate>)delegate
{
    self = [super init];
    
    _controllerStreamLock = [[NSLock alloc] init];
    _controllers = [[NSMutableDictionary alloc] init];
    _controllerNumbers = 0;
    _multiController = streamConfig.multiController;
    _swapABXYButtons = streamConfig.swapABXYButtons;
    _delegate = delegate;

    _oscController = [[Controller alloc] init];
    _oscController.playerIndex = 0;

    DataManager* dataMan = [[DataManager alloc] init];
    _oscEnabled = (OnScreenControlsLevel)[[dataMan getSettings].onscreenControls integerValue] != OnScreenControlsLevelOff;
#if !TARGET_OS_TV
    _deviceMotionManager = [[CMMotionManager alloc] init];
    _deviceMotionFallbackEnabled = SLGamepadMotionFallbackLoadPreference(nil);
    _deviceHasAccelerometer = _deviceMotionManager.accelerometerAvailable;
    _deviceHasGyroscope = _deviceMotionManager.gyroAvailable;
    if (_deviceMotionFallbackEnabled) {
        Log(LOG_I, @"Device motion fallback enabled (accelAvailable=%d, gyroAvailable=%d)",
            _deviceHasAccelerometer ? 1 : 0, _deviceHasGyroscope ? 1 : 0);
    }
    __weak typeof(self) weakSelf = self;
    _enterBackgroundObserver = [[NSNotificationCenter defaultCenter] addObserverForName:UIApplicationDidEnterBackgroundNotification object:nil queue:[NSOperationQueue mainQueue] usingBlock:^(NSNotification *note) {
        ControllerSupport *strongSelf = weakSelf;
        if (strongSelf == nil) {
            return;
        }
        strongSelf->_appInBackground = YES;
        for (Controller *activeController in [strongSelf->_controllers allValues]) {
            [strongSelf cleanupControllerAdaptiveTriggers:activeController clearState:NO];
        }
        if (strongSelf->_deviceMotionController != nil) {
            [strongSelf stopDeviceMotionUpdatesForController:strongSelf->_deviceMotionController clearRequest:NO];
        }
    }];
    _enterForegroundObserver = [[NSNotificationCenter defaultCenter] addObserverForName:UIApplicationWillEnterForegroundNotification object:nil queue:[NSOperationQueue mainQueue] usingBlock:^(NSNotification *note) {
        ControllerSupport *strongSelf = weakSelf;
        if (strongSelf == nil) {
            return;
        }
        strongSelf->_appInBackground = NO;
        for (Controller *activeController in [strongSelf->_controllers allValues]) {
            [strongSelf restoreControllerAdaptiveTriggers:activeController];
        }
        Controller *motionController = strongSelf->_deviceMotionController;
        if (motionController == nil) {
            return;
        }
        if (motionController != strongSelf->_oscController &&
            [strongSelf->_controllers objectForKey:@(strongSelf->_deviceMotionControllerNumber)] != motionController) {
            strongSelf->_deviceMotionController = nil;
            return;
        }
        if (strongSelf->_deviceAccelReportRateHz > 0) {
            [strongSelf applyDeviceMotionSensorState:motionController
                                    controllerNumber:strongSelf->_deviceMotionControllerNumber
                                          motionType:LI_MOTION_TYPE_ACCEL
                                        reportRateHz:strongSelf->_deviceAccelReportRateHz];
        }
        if (strongSelf->_deviceGyroReportRateHz > 0) {
            [strongSelf applyDeviceMotionSensorState:motionController
                                    controllerNumber:strongSelf->_deviceMotionControllerNumber
                                          motionType:LI_MOTION_TYPE_GYRO
                                        reportRateHz:strongSelf->_deviceGyroReportRateHz];
        }
    }];
#endif
    
    Log(LOG_I, @"Number of supported controllers connected: %d", [ControllerSupport getGamepadCount]);
    Log(LOG_I, @"Multi-controller: %d", _multiController);
    
    for (GCController* controller in [GCController controllers]) {
        if ([ControllerSupport isSupportedGamepad:controller]) {
            [self assignController:controller];
            [self registerControllerCallbacks:controller];
            
            // Note: We cannot report controller arrival to the host here,
            // because the connection has not been established yet.
        }
    }
    
    if (@available(iOS 14.0, tvOS 14.0, *)) {
        for (GCMouse* mouse in [GCMouse mice]) {
            Log(LOG_I, @"Pre-existing mouse detected (vendor=%@, category=%@)",
                mouse.vendorName ?: @"unknown",
                mouse.productCategory ?: @"unknown");
            [self registerMouseCallbacks:mouse];
        }
        GCKeyboard *keyboard = [GCKeyboard coalescedKeyboard];
        if (keyboard != nil) {
            Log(LOG_I, @"Pre-existing keyboard detected (vendor=%@, category=%@)",
                keyboard.vendorName ?: @"unknown",
                keyboard.productCategory ?: @"unknown");
        }
    }
    
    _controllerConnectObserver = [[NSNotificationCenter defaultCenter] addObserverForName:GCControllerDidConnectNotification object:nil queue:[NSOperationQueue mainQueue] usingBlock:^(NSNotification *note) {
        Log(LOG_I, @"Controller connected!");
        
        GCController* controller = note.object;
        
        if (![ControllerSupport isSupportedGamepad:controller]) {
            // Ignore micro gamepads and motion controllers
            return;
        }
        
        Controller* limeController = [self assignController:controller];
        if (limeController) {
            // Register callbacks on the new controller
            [self registerControllerCallbacks:controller];
            
            // Report the controller arrival to the host if we're connected
            [self reportControllerArrival:limeController];
            
            // Re-evaluate the on-screen control mode
            [self updateAutoOnScreenControlMode];
            
            // Notify the delegate
            [self->_delegate gamepadPresenceChanged];
        }
    }];
    _controllerDisconnectObserver = [[NSNotificationCenter defaultCenter] addObserverForName:GCControllerDidDisconnectNotification object:nil queue:[NSOperationQueue mainQueue] usingBlock:^(NSNotification *note) {
        Log(LOG_I, @"Controller disconnected!");
        
        GCController* controller = note.object;
        
        if (![ControllerSupport isSupportedGamepad:controller]) {
            // Ignore micro gamepads and motion controllers
            return;
        }
        
        [self unregisterControllerCallbacks:controller];
        NSInteger playerIndex = controller.playerIndex;
        if (playerIndex < 0 || playerIndex >= 4) {
            Log(LOG_W, @"Ignoring disconnect for controller with invalid playerIndex: %ld", (long)playerIndex);
            return;
        }
        self->_controllerNumbers &= ~(1 << playerIndex);
        Log(LOG_I, @"Unassigning controller index: %ld", (long)playerIndex);
        
        Controller* limeController = [self->_controllers objectForKey:[NSNumber numberWithInteger:playerIndex]];
        if (limeController) {
            // Stop haptics on this controller
            [self cleanupControllerHaptics:limeController];

            // Reset adaptive triggers on this controller
            [self cleanupControllerAdaptiveTriggers:limeController clearState:YES];

            // Stop motion reports on this controller
            [self cleanupControllerMotion:limeController];
            
            // Stop battery reports on this controller
            [self cleanupControllerBattery:limeController];
            
            // Disassociate this controller from any controllers merged with it
            if (limeController.mergedWithController) {
                assert(limeController.mergedWithController.mergedWithController == limeController);
                limeController.mergedWithController.mergedWithController = nil;
            }
            
            // Inform the server of the updated active gamepads before removing this controller
            [self updateFinished:limeController];
            [self->_controllers removeObjectForKey:[NSNumber numberWithInteger:playerIndex]];
            
            // Re-evaluate the on-screen control mode
            [self updateAutoOnScreenControlMode];
            
            // Notify the delegate
            [self->_delegate gamepadPresenceChanged];
        }
    }];
    
    if (@available(iOS 14.0, tvOS 14.0, *)) {
        _mouseConnectObserver = [[NSNotificationCenter defaultCenter] addObserverForName:GCMouseDidConnectNotification object:nil queue:[NSOperationQueue mainQueue] usingBlock:^(NSNotification *note) {
            GCMouse* mouse = note.object;
            Log(LOG_I, @"Mouse connected! (vendor=%@, category=%@)",
                mouse.vendorName ?: @"unknown",
                mouse.productCategory ?: @"unknown");
            
            // Register for mouse events
            [self registerMouseCallbacks: mouse];

            // Re-evaluate the on-screen control mode
            [self updateAutoOnScreenControlMode];
            
            // Notify the delegate
            [self->_delegate mousePresenceChanged];
        }];
        _mouseDisconnectObserver = [[NSNotificationCenter defaultCenter] addObserverForName:GCMouseDidDisconnectNotification object:nil queue:[NSOperationQueue mainQueue] usingBlock:^(NSNotification *note) {
            GCMouse* mouse = note.object;
            Log(LOG_I, @"Mouse disconnected! (vendor=%@, category=%@)",
                mouse.vendorName ?: @"unknown",
                mouse.productCategory ?: @"unknown");
            
            // Unregister for mouse events
            [self unregisterMouseCallbacks: mouse];

            // Re-evaluate the on-screen control mode
            [self updateAutoOnScreenControlMode];
            
            // Notify the delegate
            [self->_delegate mousePresenceChanged];
        }];
        _keyboardConnectObserver = [[NSNotificationCenter defaultCenter] addObserverForName:GCKeyboardDidConnectNotification object:nil queue:[NSOperationQueue mainQueue] usingBlock:^(NSNotification *note) {
            GCKeyboard *keyboard = note.object;
            Log(LOG_I, @"Keyboard connected! (vendor=%@, category=%@)",
                keyboard.vendorName ?: @"unknown",
                keyboard.productCategory ?: @"unknown");
            
            // Re-evaluate the on-screen control mode
            [self updateAutoOnScreenControlMode];
        }];
        _keyboardDisconnectObserver = [[NSNotificationCenter defaultCenter] addObserverForName:GCKeyboardDidDisconnectNotification object:nil queue:[NSOperationQueue mainQueue] usingBlock:^(NSNotification *note) {
            GCKeyboard *keyboard = note.object;
            Log(LOG_I, @"Keyboard disconnected! (vendor=%@, category=%@)",
                keyboard.vendorName ?: @"unknown",
                keyboard.productCategory ?: @"unknown");

            // Re-evaluate the on-screen control mode
            [self updateAutoOnScreenControlMode];
        }];
    }
    
    return self;
}

-(void) connectionEstablished
{
    for (Controller* controller in [_controllers allValues]) {
        // Report the controller arrival to the host if we haven't done so yet
        [self reportControllerArrival:controller];
    }
}

-(void) cleanup
{
    [[NSNotificationCenter defaultCenter] removeObserver:_controllerConnectObserver];
    [[NSNotificationCenter defaultCenter] removeObserver:_controllerDisconnectObserver];
    [[NSNotificationCenter defaultCenter] removeObserver:_mouseConnectObserver];
    [[NSNotificationCenter defaultCenter] removeObserver:_mouseDisconnectObserver];
    [[NSNotificationCenter defaultCenter] removeObserver:_keyboardConnectObserver];
    [[NSNotificationCenter defaultCenter] removeObserver:_keyboardDisconnectObserver];
    
    _controllerConnectObserver = nil;
    _controllerDisconnectObserver = nil;
    _mouseConnectObserver = nil;
    _mouseDisconnectObserver = nil;
    _keyboardConnectObserver = nil;
    _keyboardDisconnectObserver = nil;
#if !TARGET_OS_TV
    [[NSNotificationCenter defaultCenter] removeObserver:_enterBackgroundObserver];
    [[NSNotificationCenter defaultCenter] removeObserver:_enterForegroundObserver];
    _enterBackgroundObserver = nil;
    _enterForegroundObserver = nil;
    [self stopDeviceMotionUpdatesForController:nil clearRequest:YES];
    if (_oscController != nil) {
        [self stopDeviceMotionUpdatesForController:_oscController clearRequest:YES];
    }
#endif
    
    _controllerNumbers = 0;
    
    for (Controller* controller in [_controllers allValues]) {
        [self cleanupControllerHaptics:controller];
        [self cleanupControllerAdaptiveTriggers:controller clearState:YES];
        [self cleanupControllerMotion:controller];
        [self cleanupControllerBattery:controller];
    }
    [_controllers removeAllObjects];
    
    for (GCController* controller in [GCController controllers]) {
        if ([ControllerSupport isSupportedGamepad:controller]) {
            [self unregisterControllerCallbacks:controller];
        }
    }
    
    if (@available(iOS 14.0, tvOS 14.0, *)) {
        for (GCMouse* mouse in [GCMouse mice]) {
            [self unregisterMouseCallbacks:mouse];
        }
    }
}

@end
