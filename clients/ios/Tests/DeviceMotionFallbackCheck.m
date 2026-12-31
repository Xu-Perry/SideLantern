#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#import "ControllerSupport.h"

static void Require(BOOL condition, NSString *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message.UTF8String);
        exit(1);
    }
}

static BOOL NearlyEqual(float a, float b, float eps) {
    return fabsf(a - b) <= eps;
}

static void RequireVec3(SLMotionVector3 actual, float ex, float ey, float ez, float eps, NSString *label) {
    Require(NearlyEqual(actual.x, ex, eps) &&
            NearlyEqual(actual.y, ey, eps) &&
            NearlyEqual(actual.z, ez, eps),
            [NSString stringWithFormat:@"%@ mismatch: got (%.5f, %.5f, %.5f), expected (%.5f, %.5f, %.5f)",
             label, actual.x, actual.y, actual.z, ex, ey, ez]);
}

static void TestPreferencesAndRateClamp(void) {
    NSString *suiteName = [NSString stringWithFormat:@"com.sidelantern.devicemotion.test.%@", NSUUID.UUID.UUIDString];
    NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:suiteName];
    [defaults removePersistentDomainForName:suiteName];

    Require(!SLGamepadMotionFallbackLoadPreference(defaults), @"default preference must be NO (aligned with Android)");

    SLGamepadMotionFallbackSavePreference(YES, defaults);
    Require(SLGamepadMotionFallbackLoadPreference(defaults), @"saved YES preference must read back YES");

    SLGamepadMotionFallbackSavePreference(NO, defaults);
    Require(!SLGamepadMotionFallbackLoadPreference(defaults), @"saved NO preference must read back NO");

    [defaults removePersistentDomainForName:suiteName];

    Require(SLClampDeviceMotionReportRateHz(0) == 0, @"0 Hz must stay 0");
    Require(SLClampDeviceMotionReportRateHz(1) == 1, @"1 Hz must stay 1");
    Require(SLClampDeviceMotionReportRateHz(100) == 100, @"100 Hz must stay 100");
    Require(SLClampDeviceMotionReportRateHz(200) == 200, @"200 Hz must stay 200");
    Require(SLClampDeviceMotionReportRateHz(250) == 200, @"250 Hz must clamp to 200 Hz");
    Require(SLClampDeviceMotionReportRateHz(1000) == 200, @"1000 Hz must clamp to 200 Hz");
}

static void TestFallbackEligibilityAndTypeResolution(void) {
    // Toggle OFF: never use fallback
    Require(!SLShouldUseDeviceMotionFallback(NO, 0, NO, NO, YES, YES), @"toggle OFF must disable fallback for Xbox/OSC");
    Require(!SLShouldUseDeviceMotionFallback(NO, 0, YES, YES, YES, YES), @"toggle OFF must disable fallback for DualSense");

    // Native DualSense/DS4 keeps native GCMotion even when toggle is ON
    Require(!SLShouldUseDeviceMotionFallback(YES, 0, YES, YES, YES, YES), @"DualSense with native accel+gyro must not use fallback");
    Require(!SLShouldUseDeviceMotionFallback(YES, 0, YES, NO, YES, YES), @"controller with native accel must not mix frames");
    Require(!SLShouldUseDeviceMotionFallback(YES, 0, NO, YES, YES, YES), @"controller with native gyro must not mix frames");

    // Xbox / MFi / Backbone / virtual OSC (no native sensors) at Player 1
    Require(SLShouldUseDeviceMotionFallback(YES, 0, NO, NO, YES, YES), @"Player 1 without native motion must use fallback when enabled");
    Require(SLShouldUseDeviceMotionFallback(YES, 0, NO, NO, YES, NO), @"Player 1 must use fallback if device has accel only");
    Require(SLShouldUseDeviceMotionFallback(YES, 0, NO, NO, NO, YES), @"Player 1 must use fallback if device has gyro only");
    Require(!SLShouldUseDeviceMotionFallback(YES, 0, NO, NO, NO, NO), @"must not use fallback if device has no sensors");

    // Player 2+ never uses device motion fallback (aligned with Android controllerNumber == 0)
    Require(!SLShouldUseDeviceMotionFallback(YES, 1, NO, NO, YES, YES), @"Player 2 must not use device fallback");
    Require(!SLShouldUseDeviceMotionFallback(YES, 2, NO, NO, YES, YES), @"Player 3 must not use device fallback");
    Require(!SLShouldUseDeviceMotionFallback(YES, 3, NO, NO, YES, YES), @"Player 4 must not use device fallback");

    // Type resolution matches Android ControllerHandler + Sunshine/SideLanternHID host contract
    const uint8_t kUnknown = 0x00;
    const uint8_t kXbox = 0x01;
    const uint8_t kPlayStation = 0x02;
    const uint8_t kNintendo = 0x03;

    Require(SLResolveReportedControllerType(kXbox, NO) == kXbox, @"Xbox without fallback stays Xbox");
    Require(SLResolveReportedControllerType(kPlayStation, NO) == kPlayStation, @"PS without fallback stays PS");
    Require(SLResolveReportedControllerType(kNintendo, NO) == kNintendo, @"Nintendo without fallback stays Nintendo");
    Require(SLResolveReportedControllerType(kUnknown, NO) == kUnknown, @"Unknown without fallback stays Unknown");

    Require(SLResolveReportedControllerType(kXbox, YES) == kUnknown, @"Xbox with fallback must report Unknown for host promotion");
    Require(SLResolveReportedControllerType(kUnknown, YES) == kUnknown, @"Unknown with fallback stays Unknown");
    Require(SLResolveReportedControllerType(kPlayStation, YES) == kPlayStation, @"PS with fallback stays PS");
    Require(SLResolveReportedControllerType(kNintendo, YES) == kNintendo, @"Nintendo with fallback stays Nintendo");
}

static void TestAccelAllOrientations(void) {
    const float kG = 9.80665f;

    // Flat face-up (0, 0, -1) g must map to Moonlight (0, +9.80665, 0) m/s^2 in every orientation
    UIInterfaceOrientation all[] = {
        UIInterfaceOrientationUnknown,
        UIInterfaceOrientationPortrait,
        UIInterfaceOrientationPortraitUpsideDown,
        UIInterfaceOrientationLandscapeRight,
        UIInterfaceOrientationLandscapeLeft,
    };
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        SLMotionVector3 flat = SLConvertDeviceAccelerationToMoonlight(0.0, 0.0, -1.0, all[i]);
        RequireVec3(flat, 0.0f, kG, 0.0f, 1e-4f,
                    [NSString stringWithFormat:@"flat face-up orientation=%ld", (long)all[i]]);
    }

    // Screen held upright (gravity pulls toward screen bottom -> Moonlight (0, 0, -G))
    RequireVec3(SLConvertDeviceAccelerationToMoonlight( 0.0, -1.0, 0.0, UIInterfaceOrientationPortrait),
                0.0f, 0.0f, -kG, 1e-4f, @"Portrait upright");
    RequireVec3(SLConvertDeviceAccelerationToMoonlight( 0.0,  1.0, 0.0, UIInterfaceOrientationPortraitUpsideDown),
                0.0f, 0.0f, -kG, 1e-4f, @"PortraitUpsideDown upright");
    RequireVec3(SLConvertDeviceAccelerationToMoonlight(-1.0,  0.0, 0.0, UIInterfaceOrientationLandscapeRight),
                0.0f, 0.0f, -kG, 1e-4f, @"LandscapeRight upright (camera left, home right)");
    RequireVec3(SLConvertDeviceAccelerationToMoonlight( 1.0,  0.0, 0.0, UIInterfaceOrientationLandscapeLeft),
                0.0f, 0.0f, -kG, 1e-4f, @"LandscapeLeft upright (camera right, home left)");

    // Screen right edge tilted down (gravity pulls toward screen right -> Moonlight (-G, 0, 0))
    RequireVec3(SLConvertDeviceAccelerationToMoonlight( 1.0,  0.0, 0.0, UIInterfaceOrientationPortrait),
                -kG, 0.0f, 0.0f, 1e-4f, @"Portrait right-edge down");
    RequireVec3(SLConvertDeviceAccelerationToMoonlight(-1.0,  0.0, 0.0, UIInterfaceOrientationPortraitUpsideDown),
                -kG, 0.0f, 0.0f, 1e-4f, @"PortraitUpsideDown right-edge down");
    RequireVec3(SLConvertDeviceAccelerationToMoonlight( 0.0, -1.0, 0.0, UIInterfaceOrientationLandscapeRight),
                -kG, 0.0f, 0.0f, 1e-4f, @"LandscapeRight right-edge down");
    RequireVec3(SLConvertDeviceAccelerationToMoonlight( 0.0,  1.0, 0.0, UIInterfaceOrientationLandscapeLeft),
                -kG, 0.0f, 0.0f, 1e-4f, @"LandscapeLeft right-edge down");

    // Asymmetric vector verifies all 3 axes simultaneously in every orientation
    RequireVec3(SLConvertDeviceAccelerationToMoonlight(0.2, -0.4, 0.8, UIInterfaceOrientationPortrait),
                -0.2f * kG, -0.8f * kG, -0.4f * kG, 1e-3f, @"Portrait mixed accel");
    RequireVec3(SLConvertDeviceAccelerationToMoonlight(0.2, -0.4, 0.8, UIInterfaceOrientationPortraitUpsideDown),
                 0.2f * kG, -0.8f * kG,  0.4f * kG, 1e-3f, @"PortraitUpsideDown mixed accel");
    RequireVec3(SLConvertDeviceAccelerationToMoonlight(0.2, -0.4, 0.8, UIInterfaceOrientationLandscapeRight),
                -0.4f * kG, -0.8f * kG,  0.2f * kG, 1e-3f, @"LandscapeRight mixed accel");
    RequireVec3(SLConvertDeviceAccelerationToMoonlight(0.2, -0.4, 0.8, UIInterfaceOrientationLandscapeLeft),
                 0.4f * kG, -0.8f * kG, -0.2f * kG, 1e-3f, @"LandscapeLeft mixed accel");

    // Portrait matches existing GCMotion helper
    SLMotionVector3 gcAccel = SLConvertGCMotionAccelerationToMoonlight(0.2, -0.4, 0.8);
    SLMotionVector3 devAccel = SLConvertDeviceAccelerationToMoonlight(0.2, -0.4, 0.8, UIInterfaceOrientationPortrait);
    RequireVec3(devAccel, gcAccel.x, gcAccel.y, gcAccel.z, 1e-5f, @"Portrait device accel matches GCMotion accel");
}

static void TestGyroAllOrientations(void) {
    const float kR = 57.2957795f;

    // Screen yaw (+Z out of screen) always maps to Moonlight +Y
    UIInterfaceOrientation all[] = {
        UIInterfaceOrientationUnknown,
        UIInterfaceOrientationPortrait,
        UIInterfaceOrientationPortraitUpsideDown,
        UIInterfaceOrientationLandscapeRight,
        UIInterfaceOrientationLandscapeLeft,
    };
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        RequireVec3(SLConvertDeviceRotationRateToMoonlight(0.0, 0.0, 1.0, all[i]),
                    0.0f, kR, 0.0f, 1e-4f,
                    [NSString stringWithFormat:@"yaw orientation=%ld", (long)all[i]]);
    }

    // Screen pitch (rotation around screen-right axis -> Moonlight +X)
    RequireVec3(SLConvertDeviceRotationRateToMoonlight( 1.0,  0.0, 0.0, UIInterfaceOrientationPortrait),
                kR, 0.0f, 0.0f, 1e-4f, @"Portrait pitch");
    RequireVec3(SLConvertDeviceRotationRateToMoonlight(-1.0,  0.0, 0.0, UIInterfaceOrientationPortraitUpsideDown),
                kR, 0.0f, 0.0f, 1e-4f, @"PortraitUpsideDown pitch");
    RequireVec3(SLConvertDeviceRotationRateToMoonlight( 0.0, -1.0, 0.0, UIInterfaceOrientationLandscapeRight),
                kR, 0.0f, 0.0f, 1e-4f, @"LandscapeRight pitch");
    RequireVec3(SLConvertDeviceRotationRateToMoonlight( 0.0,  1.0, 0.0, UIInterfaceOrientationLandscapeLeft),
                kR, 0.0f, 0.0f, 1e-4f, @"LandscapeLeft pitch");

    // Screen roll (rotation around screen-top axis -> Moonlight -Z)
    RequireVec3(SLConvertDeviceRotationRateToMoonlight( 0.0,  1.0, 0.0, UIInterfaceOrientationPortrait),
                0.0f, 0.0f, -kR, 1e-4f, @"Portrait roll");
    RequireVec3(SLConvertDeviceRotationRateToMoonlight( 0.0, -1.0, 0.0, UIInterfaceOrientationPortraitUpsideDown),
                0.0f, 0.0f, -kR, 1e-4f, @"PortraitUpsideDown roll");
    RequireVec3(SLConvertDeviceRotationRateToMoonlight( 1.0,  0.0, 0.0, UIInterfaceOrientationLandscapeRight),
                0.0f, 0.0f, -kR, 1e-4f, @"LandscapeRight roll");
    RequireVec3(SLConvertDeviceRotationRateToMoonlight(-1.0,  0.0, 0.0, UIInterfaceOrientationLandscapeLeft),
                0.0f, 0.0f, -kR, 1e-4f, @"LandscapeLeft roll");

    // Asymmetric vector verifies all 3 axes simultaneously in every orientation
    RequireVec3(SLConvertDeviceRotationRateToMoonlight(0.3, -0.5, 0.7, UIInterfaceOrientationPortrait),
                 0.3f * kR, 0.7f * kR,  0.5f * kR, 1e-3f, @"Portrait mixed gyro");
    RequireVec3(SLConvertDeviceRotationRateToMoonlight(0.3, -0.5, 0.7, UIInterfaceOrientationPortraitUpsideDown),
                -0.3f * kR, 0.7f * kR, -0.5f * kR, 1e-3f, @"PortraitUpsideDown mixed gyro");
    RequireVec3(SLConvertDeviceRotationRateToMoonlight(0.3, -0.5, 0.7, UIInterfaceOrientationLandscapeRight),
                 0.5f * kR, 0.7f * kR, -0.3f * kR, 1e-3f, @"LandscapeRight mixed gyro");
    RequireVec3(SLConvertDeviceRotationRateToMoonlight(0.3, -0.5, 0.7, UIInterfaceOrientationLandscapeLeft),
                -0.5f * kR, 0.7f * kR,  0.3f * kR, 1e-3f, @"LandscapeLeft mixed gyro");

    // Portrait matches existing GCMotion helper
    SLMotionVector3 gcGyro = SLConvertGCMotionRotationRateToMoonlight(0.3, -0.5, 0.7);
    SLMotionVector3 devGyro = SLConvertDeviceRotationRateToMoonlight(0.3, -0.5, 0.7, UIInterfaceOrientationPortrait);
    RequireVec3(devGyro, gcGyro.x, gcGyro.y, gcGyro.z, 1e-5f, @"Portrait device gyro matches GCMotion gyro");
}

static void TestLocalizationParity(NSString *iosRoot) {
    NSString *enPath = [iosRoot stringByAppendingPathComponent:@"Limelight/en.lproj/StreamTarget.strings"];
    NSString *zhPath = [iosRoot stringByAppendingPathComponent:@"Limelight/zh-Hans.lproj/StreamTarget.strings"];
    NSDictionary *en = [NSDictionary dictionaryWithContentsOfFile:enPath];
    NSDictionary *zh = [NSDictionary dictionaryWithContentsOfFile:zhPath];
    Require(en != nil && zh != nil, @"StreamTarget.strings must parse for both en and zh-Hans");

    NSArray<NSString *> *keys = @[
        @"settings.gamepad_motion_fallback",
        @"settings.gamepad_motion_fallback.description",
        @"settings.gamepad_motion_fallback.unavailable",
    ];
    for (NSString *key in keys) {
        Require([en[key] isKindOfClass:NSString.class] && [en[key] length] > 0,
                [NSString stringWithFormat:@"missing en key %@", key]);
        Require([zh[key] isKindOfClass:NSString.class] && [zh[key] length] > 0,
                [NSString stringWithFormat:@"missing zh-Hans key %@", key]);
    }
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        Require(argc >= 2, @"pass clients/ios path as argv[1]");
        NSString *iosRoot = [NSString stringWithUTF8String:argv[1]];
        TestPreferencesAndRateClamp();
        TestFallbackEligibilityAndTypeResolution();
        TestAccelAllOrientations();
        TestGyroAllOrientations();
        TestLocalizationParity(iosRoot);
        puts("DeviceMotionFallbackCheck passed: prefs, rate clamp, fallback eligibility, type resolution, 4-orientation accel/gyro, and en/zh-Hans parity.");
    }
    return 0;
}
