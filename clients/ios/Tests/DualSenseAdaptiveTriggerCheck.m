#import <Foundation/Foundation.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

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

static void TestOffAndUnknownModes(void) {
    uint8_t dummy[10] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };

    SLDualSenseAdaptiveTriggerCommand off05 = SLDecodeDualSenseAdaptiveTriggerEffect(0x05, dummy, sizeof(dummy));
    Require(off05.action == SLDualSenseAdaptiveTriggerActionOff, @"mode 0x05 should decode to Off");

    SLDualSenseAdaptiveTriggerCommand off00 = SLDecodeDualSenseAdaptiveTriggerEffect(0x00, NULL, 0);
    Require(off00.action == SLDualSenseAdaptiveTriggerActionOff, @"mode 0x00 should decode to Off");

    SLDualSenseAdaptiveTriggerCommand unknown = SLDecodeDualSenseAdaptiveTriggerEffect(0x99, dummy, sizeof(dummy));
    Require(unknown.action == SLDualSenseAdaptiveTriggerActionIgnore, @"unknown mode should decode to Ignore");
}

static void TestLegacyContinuousSectionAndVibration(void) {
    // 0x01 Continuous resistance
    uint8_t p1[10] = { 128, 255, 0 };
    SLDualSenseAdaptiveTriggerCommand c1 = SLDecodeDualSenseAdaptiveTriggerEffect(0x01, p1, sizeof(p1));
    Require(c1.action == SLDualSenseAdaptiveTriggerActionFeedback, @"0x01 should decode to Feedback");
    Require(NearlyEqual(c1.startPosition, 128.0f / 255.0f, 1e-5f), @"0x01 startPosition mismatch");
    Require(NearlyEqual(c1.strength, 1.0f, 1e-5f), @"0x01 strength mismatch");

    uint8_t p1Zero[10] = { 64, 0, 0 };
    SLDualSenseAdaptiveTriggerCommand c1Zero = SLDecodeDualSenseAdaptiveTriggerEffect(0x01, p1Zero, sizeof(p1Zero));
    Require(c1Zero.action == SLDualSenseAdaptiveTriggerActionOff, @"0x01 zero force should decode to Off");

    // 0x02 Section resistance (valid start < end)
    uint8_t p2[10] = { 51, 204, 153 };
    SLDualSenseAdaptiveTriggerCommand c2 = SLDecodeDualSenseAdaptiveTriggerEffect(0x02, p2, sizeof(p2));
    Require(c2.action == SLDualSenseAdaptiveTriggerActionWeapon, @"0x02 should decode to Weapon");
    Require(NearlyEqual(c2.startPosition, 51.0f / 255.0f, 1e-5f), @"0x02 startPosition mismatch");
    Require(NearlyEqual(c2.endPosition, 204.0f / 255.0f, 1e-5f), @"0x02 endPosition mismatch");
    Require(NearlyEqual(c2.strength, 153.0f / 255.0f, 1e-5f), @"0x02 strength mismatch");

    // 0x02 Degenerate (end <= start) must fall back to Feedback rather than violating Apple's end > start precondition
    uint8_t p2Deg[10] = { 180, 120, 200 };
    SLDualSenseAdaptiveTriggerCommand c2Deg = SLDecodeDualSenseAdaptiveTriggerEffect(0x02, p2Deg, sizeof(p2Deg));
    Require(c2Deg.action == SLDualSenseAdaptiveTriggerActionFeedback, @"0x02 end<=start should fallback to Feedback");
    Require(NearlyEqual(c2Deg.startPosition, 180.0f / 255.0f, 1e-5f), @"0x02 degenerate startPosition mismatch");
    Require(NearlyEqual(c2Deg.strength, 200.0f / 255.0f, 1e-5f), @"0x02 degenerate strength mismatch");

    // 0x06 Legacy vibration
    uint8_t p6[10] = { 40, 200, 64 };
    SLDualSenseAdaptiveTriggerCommand c6 = SLDecodeDualSenseAdaptiveTriggerEffect(0x06, p6, sizeof(p6));
    Require(c6.action == SLDualSenseAdaptiveTriggerActionVibration, @"0x06 should decode to Vibration");
    Require(NearlyEqual(c6.frequency, 40.0f / 255.0f, 1e-5f), @"0x06 frequency mismatch");
    Require(NearlyEqual(c6.strength, 200.0f / 255.0f, 1e-5f), @"0x06 amplitude mismatch");
    Require(NearlyEqual(c6.startPosition, 64.0f / 255.0f, 1e-5f), @"0x06 startPosition mismatch");
}

static void TestTenZoneFeedback0x21(void) {
    // Active zones: 2, 5, 9 with raw strengths 0 (1/8), 3 (4/8), 7 (8/8).
    uint16_t mask = (uint16_t)((1U << 2) | (1U << 5) | (1U << 9));
    uint32_t pack = (0U << (3 * 2)) | (3U << (3 * 5)) | (7U << (3 * 9));
    uint8_t p[10] = {
        (uint8_t)(mask & 0xFF),
        (uint8_t)((mask >> 8) & 0x03),
        (uint8_t)(pack & 0xFF),
        (uint8_t)((pack >> 8) & 0xFF),
        (uint8_t)((pack >> 16) & 0xFF),
        (uint8_t)((pack >> 24) & 0xFF),
        0, 0, 0, 0
    };

    SLDualSenseAdaptiveTriggerCommand cmd = SLDecodeDualSenseAdaptiveTriggerEffect(0x21, p, sizeof(p));
    Require(cmd.action == SLDualSenseAdaptiveTriggerActionPositionalFeedback, @"0x21 should decode to PositionalFeedback");
    Require(NearlyEqual(cmd.positionalValues[0], 0.0f, 1e-5f), @"zone 0 should be inactive");
    Require(NearlyEqual(cmd.positionalValues[2], 1.0f / 8.0f, 1e-5f), @"zone 2 strength mismatch");
    Require(NearlyEqual(cmd.positionalValues[5], 4.0f / 8.0f, 1e-5f), @"zone 5 strength mismatch");
    Require(NearlyEqual(cmd.positionalValues[9], 8.0f / 8.0f, 1e-5f), @"zone 9 strength mismatch");
    // Scalar fallback for iOS 15.0–15.3
    Require(NearlyEqual(cmd.startPosition, 2.0f / 9.0f, 1e-5f), @"0x21 scalar fallback startPosition mismatch");
    Require(NearlyEqual(cmd.strength, (1.0f + 4.0f + 8.0f) / (3.0f * 8.0f), 1e-5f), @"0x21 scalar fallback strength mismatch");

    // Empty zone mask -> Off
    uint8_t empty[10] = { 0 };
    SLDualSenseAdaptiveTriggerCommand offCmd = SLDecodeDualSenseAdaptiveTriggerEffect(0x21, empty, sizeof(empty));
    Require(offCmd.action == SLDualSenseAdaptiveTriggerActionOff, @"0x21 with empty mask should decode to Off");
}

static void TestWeapon0x25AndBow0x22(void) {
    // Weapon 0x25: start=2, end=6, raw strength=5 => (5+1)/8 = 0.75
    uint16_t mask = (uint16_t)((1U << 2) | (1U << 6));
    uint8_t p[10] = { (uint8_t)(mask & 0xFF), (uint8_t)((mask >> 8) & 0x03), 5, 0 };
    SLDualSenseAdaptiveTriggerCommand w = SLDecodeDualSenseAdaptiveTriggerEffect(0x25, p, sizeof(p));
    Require(w.action == SLDualSenseAdaptiveTriggerActionWeapon, @"0x25 should decode to Weapon");
    Require(NearlyEqual(w.startPosition, 2.0f / 9.0f, 1e-5f), @"0x25 startPosition mismatch");
    Require(NearlyEqual(w.endPosition, 6.0f / 9.0f, 1e-5f), @"0x25 endPosition mismatch");
    Require(NearlyEqual(w.strength, 6.0f / 8.0f, 1e-5f), @"0x25 strength mismatch");

    // Bow 0x22: start=1, end=8, raw strength=7 (max), snapForce=4 in bits 3..5
    uint16_t bowMask = (uint16_t)((1U << 1) | (1U << 8));
    uint8_t pb[10] = { (uint8_t)(bowMask & 0xFF), (uint8_t)((bowMask >> 8) & 0x03), (uint8_t)(7U | (4U << 3)), 0 };
    SLDualSenseAdaptiveTriggerCommand b = SLDecodeDualSenseAdaptiveTriggerEffect(0x22, pb, sizeof(pb));
    Require(b.action == SLDualSenseAdaptiveTriggerActionWeapon, @"0x22 should decode to Weapon");
    Require(NearlyEqual(b.startPosition, 1.0f / 9.0f, 1e-5f), @"0x22 startPosition mismatch");
    Require(NearlyEqual(b.endPosition, 8.0f / 9.0f, 1e-5f), @"0x22 endPosition mismatch");
    Require(NearlyEqual(b.strength, 1.0f, 1e-5f), @"0x22 strength mismatch");

    // Single-bit mask (start == end) must fall back to Feedback
    uint8_t pSingle[10] = { (uint8_t)(1U << 4), 0, 3, 0 };
    SLDualSenseAdaptiveTriggerCommand s = SLDecodeDualSenseAdaptiveTriggerEffect(0x25, pSingle, sizeof(pSingle));
    Require(s.action == SLDualSenseAdaptiveTriggerActionFeedback, @"0x25 single-bit mask should fallback to Feedback");
    Require(NearlyEqual(s.startPosition, 4.0f / 9.0f, 1e-5f), @"0x25 single-bit startPosition mismatch");
    Require(NearlyEqual(s.strength, 4.0f / 8.0f, 1e-5f), @"0x25 single-bit strength mismatch");
}

static void TestVibration0x26Machine0x27Galloping0x23(void) {
    // 0x26 10-zone vibration: zones 3, 8; raw amps 2 (3/8), 6 (7/8); freq=32
    uint16_t mask = (uint16_t)((1U << 3) | (1U << 8));
    uint32_t pack = (2U << (3 * 3)) | (6U << (3 * 8));
    uint8_t p26[10] = {
        (uint8_t)(mask & 0xFF),
        (uint8_t)((mask >> 8) & 0x03),
        (uint8_t)(pack & 0xFF),
        (uint8_t)((pack >> 8) & 0xFF),
        (uint8_t)((pack >> 16) & 0xFF),
        (uint8_t)((pack >> 24) & 0xFF),
        0, 0, 32, 0
    };
    SLDualSenseAdaptiveTriggerCommand v = SLDecodeDualSenseAdaptiveTriggerEffect(0x26, p26, sizeof(p26));
    Require(v.action == SLDualSenseAdaptiveTriggerActionPositionalVibration, @"0x26 should decode to PositionalVibration");
    Require(NearlyEqual(v.positionalValues[3], 3.0f / 8.0f, 1e-5f), @"0x26 zone 3 amp mismatch");
    Require(NearlyEqual(v.positionalValues[8], 7.0f / 8.0f, 1e-5f), @"0x26 zone 8 amp mismatch");
    Require(NearlyEqual(v.positionalValues[4], 0.0f, 1e-5f), @"0x26 zone 4 should be 0");
    Require(NearlyEqual(v.startPosition, 3.0f / 9.0f, 1e-5f), @"0x26 fallback startPosition mismatch");
    Require(NearlyEqual(v.strength, 5.0f / 8.0f, 1e-5f), @"0x26 fallback strength mismatch");
    Require(NearlyEqual(v.frequency, 32.0f / 255.0f, 1e-5f), @"0x26 frequency mismatch");

    // 0x26 zero frequency -> Off
    p26[8] = 0;
    SLDualSenseAdaptiveTriggerCommand vOff = SLDecodeDualSenseAdaptiveTriggerEffect(0x26, p26, sizeof(p26));
    Require(vOff.action == SLDualSenseAdaptiveTriggerActionOff, @"0x26 zero frequency should decode to Off");

    // 0x27 Machine: start=2, end=5, ampA=1 (2/8), ampB=5 (6/8), freq=50
    uint16_t mMask = (uint16_t)((1U << 2) | (1U << 5));
    uint8_t p27[10] = { (uint8_t)(mMask & 0xFF), 0, (uint8_t)(1U | (5U << 3)), 50, 10 };
    SLDualSenseAdaptiveTriggerCommand m = SLDecodeDualSenseAdaptiveTriggerEffect(0x27, p27, sizeof(p27));
    Require(m.action == SLDualSenseAdaptiveTriggerActionPositionalVibration, @"0x27 should decode to PositionalVibration");
    Require(NearlyEqual(m.positionalValues[1], 0.0f, 1e-5f), @"0x27 zone 1 should be 0");
    Require(NearlyEqual(m.positionalValues[2], 6.0f / 8.0f, 1e-5f), @"0x27 zone 2 amp mismatch");
    Require(NearlyEqual(m.positionalValues[5], 6.0f / 8.0f, 1e-5f), @"0x27 zone 5 amp mismatch");
    Require(NearlyEqual(m.positionalValues[6], 0.0f, 1e-5f), @"0x27 zone 6 should be 0");
    Require(NearlyEqual(m.frequency, 50.0f / 255.0f, 1e-5f), @"0x27 frequency mismatch");

    // 0x23 Galloping: start=4, end=8, freq=25
    uint16_t gMask = (uint16_t)((1U << 4) | (1U << 8));
    uint8_t p23[10] = { (uint8_t)(gMask & 0xFF), (uint8_t)((gMask >> 8) & 0x03), 0x12, 25 };
    SLDualSenseAdaptiveTriggerCommand g = SLDecodeDualSenseAdaptiveTriggerEffect(0x23, p23, sizeof(p23));
    Require(g.action == SLDualSenseAdaptiveTriggerActionVibration, @"0x23 should decode to Vibration");
    Require(NearlyEqual(g.startPosition, 4.0f / 9.0f, 1e-5f), @"0x23 startPosition mismatch");
    Require(NearlyEqual(g.strength, 0.5f, 1e-5f), @"0x23 strength mismatch");
    Require(NearlyEqual(g.frequency, 25.0f / 255.0f, 1e-5f), @"0x23 frequency mismatch");

    // Short/null buffer tolerance
    uint8_t shortBuf[2] = { 0x80, 0xFF };
    SLDualSenseAdaptiveTriggerCommand cShort = SLDecodeDualSenseAdaptiveTriggerEffect(0x01, shortBuf, sizeof(shortBuf));
    Require(cShort.action == SLDualSenseAdaptiveTriggerActionFeedback, @"short buffer 0x01 should decode cleanly");
    Require(NearlyEqual(cShort.strength, 1.0f, 1e-5f), @"short buffer strength mismatch");
}

int main(int argc, const char *argv[]) {
    (void)argc;
    (void)argv;
    @autoreleasepool {
        TestOffAndUnknownModes();
        TestLegacyContinuousSectionAndVibration();
        TestTenZoneFeedback0x21();
        TestWeapon0x25AndBow0x22();
        TestVibration0x26Machine0x27Galloping0x23();
        printf("PASS: DualSenseAdaptiveTriggerCheck\n");
    }
    return 0;
}
