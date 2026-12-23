//
//  SLVirtualGamepadArt.h
//  Moonlight
//

#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#if TARGET_OS_IPHONE
#import <UIKit/UIKit.h>
#endif

NS_ASSUME_NONNULL_BEGIN

typedef NS_OPTIONS(NSUInteger, SLDpadDirectionMask) {
    SLDpadDirectionNone  = 0,
    SLDpadDirectionLeft  = 1 << 0,
    SLDpadDirectionUp    = 1 << 1,
    SLDpadDirectionRight = 1 << 2,
    SLDpadDirectionDown  = 1 << 3,
};

typedef NS_ENUM(NSInteger, SLAnalogStickVisualState) {
    SLAnalogStickVisualStateIdle = 0,
    SLAnalogStickVisualStateActive = 1,
    SLAnalogStickVisualStateClicked = 2,
};

// Shared translucent dark-glass palette (1:1 with Android PR #67)
extern const uint32_t kSLGamepadColorIdleFill;          // 0x94101614
extern const uint32_t kSLGamepadColorIdleRim;           // 0x88FFFFFF
extern const uint32_t kSLGamepadColorIdleHighlight;     // 0x2AFFFFFF
extern const uint32_t kSLGamepadColorPressedFill;       // 0xB8206850
extern const uint32_t kSLGamepadColorPressedRim;        // 0xCC34D399
extern const uint32_t kSLGamepadColorPressedHighlight;  // 0x44A7F3D0
extern const uint32_t kSLGamepadColorLabelIdle;         // 0xEBFFFFFF
extern const uint32_t kSLGamepadColorLabelPressed;      // 0xFFFFFFFF
extern const uint32_t kSLGamepadColorEmeraldAccentRGB;  // 0x34D399

extern const uint32_t kSLGamepadFaceAAccentRGB;         // 0x34D399
extern const uint32_t kSLGamepadFaceBAccentRGB;         // 0xF87171
extern const uint32_t kSLGamepadFaceXAccentRGB;         // 0x60A5FA
extern const uint32_t kSLGamepadFaceYAccentRGB;         // 0xFBBF24

extern const uint32_t kSLGamepadFaceAPressedFill;       // 0xB8206850
extern const uint32_t kSLGamepadFaceBPressedFill;       // 0xB86B2429
extern const uint32_t kSLGamepadFaceXPressedFill;       // 0xB81E4976
extern const uint32_t kSLGamepadFaceYPressedFill;       // 0xB86E4F14

/// Ratio of the moving thumbstick cap layer size to the outer base layer size.
extern const CGFloat kSLAnalogStickCapLayerRatio;

@interface SLVirtualGamepadArt : NSObject

/// Resolves the displayed label for a native element key (respecting swapABXY for A/B/X/Y).
+ (NSString *)displayedLabelForElementKey:(NSString *)elementKey swapABXY:(BOOL)swapABXY;

/// Returns the 24-bit RGB face accent color for a displayed face label ("A", "B", "X", "Y").
+ (uint32_t)faceAccentRGBForDisplayedLabel:(NSString *)label;

/// Returns the 32-bit ARGB pressed fill color for a displayed face label ("A", "B", "X", "Y").
+ (uint32_t)facePressedFillARGBForDisplayedLabel:(NSString *)label;

/// Computes the maximum visual travel radius of the cap center within an outer base of `outerSize`.
+ (CGFloat)analogStickMaxVisualTravelForOuterSize:(CGFloat)outerSize;

/// Cached CoreGraphics renderers (available on iOS, tvOS, and macOS). Caller owns returned CGImageRef.
+ (nullable CGImageRef)copyButtonCGImageForElementKey:(NSString *)elementKey
                                                 size:(CGSize)size
                                                scale:(CGFloat)scale
                                              pressed:(BOOL)pressed
                                             swapABXY:(BOOL)swapABXY CF_RETURNS_RETAINED;

+ (nullable CGImageRef)copyDpadCGImageForSize:(CGSize)size
                                        scale:(CGFloat)scale
                                directionMask:(SLDpadDirectionMask)directionMask CF_RETURNS_RETAINED;

+ (nullable CGImageRef)copyAnalogStickBaseCGImageForSize:(CGSize)size
                                                   scale:(CGFloat)scale
                                                   state:(SLAnalogStickVisualState)state CF_RETURNS_RETAINED;

+ (nullable CGImageRef)copyAnalogStickCapCGImageForSize:(CGSize)size
                                                  scale:(CGFloat)scale
                                                  state:(SLAnalogStickVisualState)state CF_RETURNS_RETAINED;

/// Clears the internal rendered image cache.
+ (void)clearCache;

#if TARGET_OS_IPHONE
+ (nullable UIImage *)buttonImageForElementKey:(NSString *)elementKey
                                          size:(CGSize)size
                                         scale:(CGFloat)scale
                                       pressed:(BOOL)pressed
                                      swapABXY:(BOOL)swapABXY;

+ (nullable UIImage *)dpadImageForSize:(CGSize)size
                                 scale:(CGFloat)scale
                         directionMask:(SLDpadDirectionMask)directionMask;

+ (nullable UIImage *)analogStickBaseImageForSize:(CGSize)size
                                            scale:(CGFloat)scale
                                            state:(SLAnalogStickVisualState)state;

+ (nullable UIImage *)analogStickCapImageForSize:(CGSize)size
                                           scale:(CGFloat)scale
                                           state:(SLAnalogStickVisualState)state;
#endif

@end

NS_ASSUME_NONNULL_END
