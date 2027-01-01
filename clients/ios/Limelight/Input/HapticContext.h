//
//  HapticContext.h
//  Moonlight
//
//  Created by Cameron Gutman on 9/17/20.
//  Copyright © 2020 Moonlight Game Streaming Project. All rights reserved.
//

@import CoreHaptics;
@import GameController;

/**
 * @brief Combine low-frequency and high-frequency motor amplitudes for a shared haptic locality.
 *
 * @param lowFreqMotor Low-frequency motor amplitude (0..65535).
 * @param highFreqMotor High-frequency motor amplitude (0..65535).
 * @return The maximum amplitude so neither motor cancels the other out.
 */
static inline unsigned short SLCombineSharedRumbleAmplitude(unsigned short lowFreqMotor, unsigned short highFreqMotor) {
    return lowFreqMotor > highFreqMotor ? lowFreqMotor : highFreqMotor;
}

@interface HapticContext : NSObject

@property (nonatomic, readonly, copy, nullable) GCHapticsLocality locality API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0));

-(void)setMotorAmplitude:(unsigned short)amplitude;
-(void)cleanup;

+(nullable GCHapticsLocality) resolveMotorLocalityFromSupportedLocalities:(nullable NSSet<GCHapticsLocality>*)supportedLocalities
                                                                  preferred:(nonnull GCHapticsLocality)preferred API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0));
+(nullable GCHapticsLocality) resolveMotorLocalityForGamepad:(nullable GCController*)gamepad
                                                   preferred:(nonnull GCHapticsLocality)preferred API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0));
+(nullable HapticContext*) createContextForGamepad:(nullable GCController*)gamepad
                                          locality:(nullable GCHapticsLocality)locality API_AVAILABLE(ios(14.0), tvos(14.0), macos(11.0));
+(void) applyLowFreqAmplitude:(unsigned short)lowFreqMotor
            highFreqAmplitude:(unsigned short)highFreqMotor
                   toLowMotor:(nullable HapticContext*)lowMotor
                    highMotor:(nullable HapticContext*)highMotor;

+(nullable HapticContext*) createContextForHighFreqMotor:(nullable GCController*)gamepad;
+(nullable HapticContext*) createContextForLowFreqMotor:(nullable GCController*)gamepad;
+(nullable HapticContext*) createContextForLeftTrigger:(nullable GCController*)gamepad;
+(nullable HapticContext*) createContextForRightTrigger:(nullable GCController*)gamepad;

@end
