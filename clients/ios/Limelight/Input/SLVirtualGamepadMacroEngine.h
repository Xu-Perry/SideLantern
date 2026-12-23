//
//  SLVirtualGamepadMacroEngine.h
//  Moonlight
//

#import <Foundation/Foundation.h>
#import "VirtualGamepadLayout.h"

NS_ASSUME_NONNULL_BEGIN

// Matches Limelight.h button flag bitmasks exactly (verified via static_assert in OnScreenControls.m).
typedef NS_OPTIONS(uint32_t, SLGamepadButtonMask) {
    SLGamepadButtonNone    = 0,
    SLGamepadButtonUp      = 0x0001,
    SLGamepadButtonDown    = 0x0002,
    SLGamepadButtonLeft    = 0x0004,
    SLGamepadButtonRight   = 0x0008,
    SLGamepadButtonPlay    = 0x0010,
    SLGamepadButtonBack    = 0x0020,
    SLGamepadButtonLSClick = 0x0040,
    SLGamepadButtonRSClick = 0x0080,
    SLGamepadButtonLB      = 0x0100,
    SLGamepadButtonRB      = 0x0200,
    SLGamepadButtonSpecial = 0x0400,
    SLGamepadButtonA       = 0x1000,
    SLGamepadButtonB       = 0x2000,
    SLGamepadButtonX       = 0x4000,
    SLGamepadButtonY       = 0x8000,
};

typedef struct {
    uint32_t buttonFlags;
    uint8_t leftTrigger;
    uint8_t rightTrigger;
} SLGamepadOutputState;

static inline BOOL SLGamepadOutputStateEqual(SLGamepadOutputState a, SLGamepadOutputState b) {
    return a.buttonFlags == b.buttonFlags &&
        a.leftTrigger == b.leftTrigger &&
        a.rightTrigger == b.rightTrigger;
}

typedef NSUInteger SLMacroTimerToken;

extern const NSInteger kSLChordMinPrimaryHoldMs;

@protocol SLMacroTimerScheduler <NSObject>
- (int64_t)nowMilliseconds;
- (SLMacroTimerToken)scheduleAfterMilliseconds:(NSInteger)delayMs block:(dispatch_block_t)block;
- (void)cancelTimer:(SLMacroTimerToken)token;
- (void)cancelAllTimers;
@end

@interface SLGCDMacroTimerScheduler : NSObject <SLMacroTimerScheduler>
- (instancetype)initWithQueue:(dispatch_queue_t)queue;
@end

@interface SLVirtualGamepadMacroEngine : NSObject

@property (nonatomic) BOOL swapABXY;

@property (nonatomic, readonly) SLGamepadOutputState effectiveState;
@property (nonatomic, readonly) uint32_t nativeButtonFlags;
@property (nonatomic, readonly) uint8_t nativeLeftTrigger;
@property (nonatomic, readonly) uint8_t nativeRightTrigger;
@property (nonatomic, readonly) uint32_t macroButtonFlags;
@property (nonatomic, readonly) uint8_t macroLeftTrigger;
@property (nonatomic, readonly) uint8_t macroRightTrigger;
@property (nonatomic, readonly) NSSet<NSString *> *runningMacroIds;

@property (nonatomic, copy, nullable) void (^onOutputStateChanged)(SLGamepadOutputState state);
@property (nonatomic, copy, nullable) void (^onRunningMacrosChanged)(NSSet<NSString *> *runningMacroIds);

+ (uint32_t)buttonFlagForToken:(NSString *)token swapABXY:(BOOL)swapABXY;

- (instancetype)init;
- (instancetype)initWithScheduler:(id<SLMacroTimerScheduler>)scheduler NS_DESIGNATED_INITIALIZER;

// Batching coalesces multiple native/macro mutations into a single onOutputStateChanged callback.
- (void)beginBatchUpdates;
- (void)endBatchUpdates;

// Native virtual controller state merged with active macros via ref-counted union.
- (void)setNativeButtonFlags:(uint32_t)flags;
- (void)clearNativeButtonFlags:(uint32_t)flags;
- (void)setNativeLeftTrigger:(uint8_t)value;
- (void)setNativeRightTrigger:(uint8_t)value;
- (void)clearAllNativeInputs;

// Macro execution lifecycle.
- (void)pressMacro:(VirtualGamepadMacroButton *)macro;
- (void)releaseMacroWithId:(NSString *)macroId;
- (void)cancelMacroWithId:(NSString *)macroId;
- (void)cancelAll;

- (BOOL)isMacroRunning:(NSString *)macroId;
- (NSInteger)macroRefCountForToken:(NSString *)token;

@end

NS_ASSUME_NONNULL_END
