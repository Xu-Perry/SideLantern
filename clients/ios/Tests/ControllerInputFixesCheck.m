#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#include <math.h>
#include <stdio.h>

#import "ControllerSupport.h"
#import "KeyboardSupport.h"

typedef struct {
    short keyCode;
    char keyAction;
    char modifiers;
} RecordedKeyEvent;

static NSMutableArray<NSValue *> *gRecordedKeyEvents = nil;

int LiSendKeyboardEvent(short keyCode, char keyAction, char modifiers) {
    RecordedKeyEvent ev = { keyCode, keyAction, modifiers };
    [gRecordedKeyEvents addObject:[NSValue valueWithBytes:&ev objCType:@encode(RecordedKeyEvent)]];
    return 0;
}

@interface FakeUIKey : NSObject
@property (nonatomic) UIKeyboardHIDUsage keyCode;
@property (nonatomic) UIKeyModifierFlags modifierFlags;
@end

@implementation FakeUIKey
@end

@interface FakeUIPress : NSObject
@property (nonatomic) UIPressType type;
@property (nonatomic, strong, nullable) FakeUIKey *key;
@end

@implementation FakeUIPress
@end

static void Require(BOOL condition, NSString *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message.UTF8String);
        exit(1);
    }
}

static BOOL NearlyEqual(float a, float b, float eps) {
    return fabsf(a - b) <= eps;
}

static void TestAccelConversion(void) {
    const float kG = 9.80665f;

    // Flat face-up: Apple gravity (0, 0, -1) g -> Moonlight (0, +9.80665, 0) m/s^2
    SLMotionVector3 flat = SLConvertGCMotionAccelerationToMoonlight(0.0, 0.0, -1.0);
    Require(NearlyEqual(flat.x, 0.0f, 1e-4f) &&
            NearlyEqual(flat.y, kG, 1e-4f) &&
            NearlyEqual(flat.z, 0.0f, 1e-4f),
            [NSString stringWithFormat:@"flat accel wrong: (%.5f, %.5f, %.5f)", flat.x, flat.y, flat.z]);

    // Vertical USB-C edge up: Apple (0, -1, 0) g -> Moonlight (0, 0, -9.80665) m/s^2
    SLMotionVector3 noseUp = SLConvertGCMotionAccelerationToMoonlight(0.0, -1.0, 0.0);
    Require(NearlyEqual(noseUp.x, 0.0f, 1e-4f) &&
            NearlyEqual(noseUp.y, 0.0f, 1e-4f) &&
            NearlyEqual(noseUp.z, -kG, 1e-4f),
            [NSString stringWithFormat:@"noseUp accel wrong: (%.5f, %.5f, %.5f)", noseUp.x, noseUp.y, noseUp.z]);

    // Right side down: Apple (+1, 0, 0) g -> Moonlight (-9.80665, 0, 0) m/s^2
    SLMotionVector3 rightDown = SLConvertGCMotionAccelerationToMoonlight(1.0, 0.0, 0.0);
    Require(NearlyEqual(rightDown.x, -kG, 1e-4f) &&
            NearlyEqual(rightDown.y, 0.0f, 1e-4f) &&
            NearlyEqual(rightDown.z, 0.0f, 1e-4f),
            [NSString stringWithFormat:@"rightDown accel wrong: (%.5f, %.5f, %.5f)", rightDown.x, rightDown.y, rightDown.z]);

    // Asymmetric vector checks all three axes simultaneously
    SLMotionVector3 mixed = SLConvertGCMotionAccelerationToMoonlight(0.25, -0.5, 0.75);
    Require(NearlyEqual(mixed.x, -0.25f * kG, 1e-3f) &&
            NearlyEqual(mixed.y, -0.75f * kG, 1e-3f) &&
            NearlyEqual(mixed.z, -0.5f * kG, 1e-3f),
            [NSString stringWithFormat:@"mixed accel wrong: (%.5f, %.5f, %.5f)", mixed.x, mixed.y, mixed.z]);
}

static void TestGyroConversion(void) {
    const float kRadToDeg = 57.2957795f;

    SLMotionVector3 pitch = SLConvertGCMotionRotationRateToMoonlight(1.0, 0.0, 0.0);
    Require(NearlyEqual(pitch.x, kRadToDeg, 1e-4f) &&
            NearlyEqual(pitch.y, 0.0f, 1e-4f) &&
            NearlyEqual(pitch.z, 0.0f, 1e-4f),
            @"gyro pitch axis wrong");

    SLMotionVector3 yaw = SLConvertGCMotionRotationRateToMoonlight(0.0, 0.0, 1.0);
    Require(NearlyEqual(yaw.x, 0.0f, 1e-4f) &&
            NearlyEqual(yaw.y, kRadToDeg, 1e-4f) &&
            NearlyEqual(yaw.z, 0.0f, 1e-4f),
            @"gyro yaw axis wrong");

    SLMotionVector3 roll = SLConvertGCMotionRotationRateToMoonlight(0.0, 1.0, 0.0);
    Require(NearlyEqual(roll.x, 0.0f, 1e-4f) &&
            NearlyEqual(roll.y, 0.0f, 1e-4f) &&
            NearlyEqual(roll.z, -kRadToDeg, 1e-4f),
            @"gyro roll axis wrong");
}

static void TestTouchpadHelpers(void) {
    float x = -1.0f, y = -1.0f;

    SLConvertControllerTouchpadPoint(0.0f, 0.0f, &x, &y);
    Require(NearlyEqual(x, 0.5f, 1e-5f) && NearlyEqual(y, 0.5f, 1e-5f), @"center touchpad point wrong");

    SLConvertControllerTouchpadPoint(-1.0f, 1.0f, &x, &y);
    Require(NearlyEqual(x, 0.0f, 1e-5f) && NearlyEqual(y, 0.0f, 1e-5f), @"top-left touchpad point wrong");

    SLConvertControllerTouchpadPoint(1.0f, -1.0f, &x, &y);
    Require(NearlyEqual(x, 1.0f, 1e-5f) && NearlyEqual(y, 1.0f, 1e-5f), @"bottom-right touchpad point wrong");

    SLConvertControllerTouchpadPoint(-2.5f, 3.0f, &x, &y);
    Require(NearlyEqual(x, 0.0f, 1e-5f) && NearlyEqual(y, 0.0f, 1e-5f), @"out-of-range low/high clamp wrong");

    SLConvertControllerTouchpadPoint(2.5f, -3.0f, &x, &y);
    Require(NearlyEqual(x, 1.0f, 1e-5f) && NearlyEqual(y, 1.0f, 1e-5f), @"out-of-range high/low clamp wrong");

    SLConvertControllerTouchpadPoint(NAN, INFINITY, &x, &y);
    Require(NearlyEqual(x, 0.5f, 1e-5f) && NearlyEqual(y, 0.5f, 1e-5f), @"non-finite touchpad clamp wrong");

    Require(NearlyEqual(SLControllerTouchpadPressureForEvent(0x01), 1.0f, 1e-5f), @"DOWN pressure must be 1.0");
    Require(NearlyEqual(SLControllerTouchpadPressureForEvent(0x03), 1.0f, 1e-5f), @"MOVE pressure must be 1.0");
    Require(NearlyEqual(SLControllerTouchpadPressureForEvent(0x02), 0.0f, 1e-5f), @"UP pressure must be 0.0");
    Require(NearlyEqual(SLControllerTouchpadPressureForEvent(0x04), 0.0f, 1e-5f), @"CANCEL pressure must be 0.0");
}

static void TestKeyboardSupportNilKeyUIPressArrows(void) {
    gRecordedKeyEvents = [NSMutableArray array];

    UIPressType arrows[] = {
        UIPressTypeUpArrow,
        UIPressTypeDownArrow,
        UIPressTypeLeftArrow,
        UIPressTypeRightArrow,
        UIPressTypeSelect,
        UIPressTypeMenu
    };
    for (size_t i = 0; i < sizeof(arrows) / sizeof(arrows[0]); i++) {
        FakeUIPress *press = [[FakeUIPress alloc] init];
        press.type = arrows[i];
        press.key = nil;
        BOOL handledDown = [KeyboardSupport sendKeyEventForPress:(UIPress *)press down:YES];
        BOOL handledUp = [KeyboardSupport sendKeyEventForPress:(UIPress *)press down:NO];
        Require(!handledDown && !handledUp,
                [NSString stringWithFormat:@"nil-key UIPressType %ld must be ignored on iOS", (long)arrows[i]]);
    }
    Require(gRecordedKeyEvents.count == 0,
            @"nil-key UIPress arrow events must not emit LiSendKeyboardEvent on iOS");

    // Hardware keyboard UIKey arrows must still pass through
    struct {
        UIKeyboardHIDUsage usage;
        short expectedVk;
    } hwArrows[] = {
        { UIKeyboardHIDUsageKeyboardUpArrow,    0x26 },
        { UIKeyboardHIDUsageKeyboardDownArrow,  0x28 },
        { UIKeyboardHIDUsageKeyboardLeftArrow,  0x25 },
        { UIKeyboardHIDUsageKeyboardRightArrow, 0x27 },
    };
    for (size_t i = 0; i < sizeof(hwArrows) / sizeof(hwArrows[0]); i++) {
        [gRecordedKeyEvents removeAllObjects];
        FakeUIKey *key = [[FakeUIKey alloc] init];
        key.keyCode = hwArrows[i].usage;
        key.modifierFlags = 0;
        FakeUIPress *press = [[FakeUIPress alloc] init];
        press.type = UIPressTypeUpArrow;
        press.key = key;
        BOOL handled = [KeyboardSupport sendKeyEventForPress:(UIPress *)press down:YES];
        Require(handled, @"hardware UIKey arrow must still be handled");
        Require(gRecordedKeyEvents.count == 1, @"hardware UIKey arrow must emit exactly 1 event");
        RecordedKeyEvent ev;
        [gRecordedKeyEvents[0] getValue:&ev];
        Require((unsigned short)ev.keyCode == (unsigned short)(0x8000 | hwArrows[i].expectedVk),
                @"hardware UIKey arrow VK code mismatch");
    }
}

int main(void) {
    @autoreleasepool {
        TestAccelConversion();
        TestGyroConversion();
        TestTouchpadHelpers();
        TestKeyboardSupportNilKeyUIPressArrows();
        puts("ControllerInputFixesCheck passed: accel rotation, gyro axes, touchpad clamping/pressure, and iOS nil-key UIPress arrow suppression.");
    }
    return 0;
}
