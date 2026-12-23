//
//  VirtualGamepadLayout.h
//  Moonlight
//

#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>

NS_ASSUME_NONNULL_BEGIN

extern NSString *const kVirtualGamepadLayoutUserDefaultsKey;
extern NSNotificationName const VirtualGamepadLayoutDidChangeNotification;

extern const NSInteger kVirtualGamepadLayoutSchemaVersion;
extern const CGFloat kVirtualGamepadMinScale;
extern const CGFloat kVirtualGamepadMaxScale;
extern const CGFloat kVirtualGamepadDefaultScale;
extern const CGFloat kVirtualGamepadMinOpacity;
extern const CGFloat kVirtualGamepadMaxOpacity;
extern const CGFloat kVirtualGamepadDefaultOpacity;

// Macro constraints
extern const NSUInteger kVirtualGamepadMaxMacrosPerProfile;
extern const NSUInteger kVirtualGamepadMaxMacroSteps;
extern const NSUInteger kVirtualGamepadMaxMacroLabelLength;
extern const NSInteger kVirtualGamepadMinModifierLeadMs;
extern const NSInteger kVirtualGamepadMaxModifierLeadMs;
extern const NSInteger kVirtualGamepadDefaultModifierLeadMs;
extern const NSInteger kVirtualGamepadMinStepHoldMs;
extern const NSInteger kVirtualGamepadMaxStepHoldMs;
extern const NSInteger kVirtualGamepadDefaultStepHoldMs;
extern const NSInteger kVirtualGamepadMinStepDelayMs;
extern const NSInteger kVirtualGamepadMaxStepDelayMs;
extern const NSInteger kVirtualGamepadDefaultStepDelayMs;

// Custom named preset constraints & .slgamepad file envelope
extern const NSUInteger kVirtualGamepadMaxCustomPresets;
extern const NSUInteger kVirtualGamepadMaxCustomPresetNameLength;
extern NSString *const kVirtualGamepadPresetFileFormat;
extern const NSInteger kVirtualGamepadPresetFileVersion;
extern const NSUInteger kVirtualGamepadPresetFileMaxBytes;
extern NSErrorDomain const VirtualGamepadPresetErrorDomain;

typedef NS_ERROR_ENUM(VirtualGamepadPresetErrorDomain, VirtualGamepadPresetErrorCode) {
    VirtualGamepadPresetErrorFileTooLarge = 1,
    VirtualGamepadPresetErrorInvalidJSON = 2,
    VirtualGamepadPresetErrorInvalidFormat = 3,
    VirtualGamepadPresetErrorUnsupportedVersion = 4,
    VirtualGamepadPresetErrorMissingProfiles = 5,
};

// Canonical cross-platform v1 element keys
extern NSString *const kVirtualGamepadElementDpad;
extern NSString *const kVirtualGamepadElementA;
extern NSString *const kVirtualGamepadElementB;
extern NSString *const kVirtualGamepadElementX;
extern NSString *const kVirtualGamepadElementY;
extern NSString *const kVirtualGamepadElementLS;
extern NSString *const kVirtualGamepadElementRS;
extern NSString *const kVirtualGamepadElementL1;
extern NSString *const kVirtualGamepadElementR1;
extern NSString *const kVirtualGamepadElementL2;
extern NSString *const kVirtualGamepadElementR2;
extern NSString *const kVirtualGamepadElementL3;
extern NSString *const kVirtualGamepadElementR3;
extern NSString *const kVirtualGamepadElementStart;
extern NSString *const kVirtualGamepadElementSelect;
extern NSString *const kVirtualGamepadElementGuide;

// Canonical cross-platform macro input tokens
extern NSString *const kVirtualGamepadTokenA;
extern NSString *const kVirtualGamepadTokenB;
extern NSString *const kVirtualGamepadTokenX;
extern NSString *const kVirtualGamepadTokenY;
extern NSString *const kVirtualGamepadTokenL1;
extern NSString *const kVirtualGamepadTokenR1;
extern NSString *const kVirtualGamepadTokenL2;
extern NSString *const kVirtualGamepadTokenR2;
extern NSString *const kVirtualGamepadTokenL3;
extern NSString *const kVirtualGamepadTokenR3;
extern NSString *const kVirtualGamepadTokenStart;
extern NSString *const kVirtualGamepadTokenSelect;
extern NSString *const kVirtualGamepadTokenGuide;
extern NSString *const kVirtualGamepadTokenDpadUp;
extern NSString *const kVirtualGamepadTokenDpadDown;
extern NSString *const kVirtualGamepadTokenDpadLeft;
extern NSString *const kVirtualGamepadTokenDpadRight;

typedef NS_ENUM(NSInteger, VirtualGamepadOrientation) {
    VirtualGamepadOrientationLandscape = 0,
    VirtualGamepadOrientationPortrait = 1,
};

typedef NS_ENUM(NSInteger, VirtualGamepadPreset) {
    VirtualGamepadPresetDefault = 0,
    VirtualGamepadPresetCompact = 1,
    VirtualGamepadPresetFPSAction = 2,
    VirtualGamepadPresetMinimal = 3,
};

typedef NS_ENUM(NSInteger, VirtualGamepadMacroMode) {
    VirtualGamepadMacroModeChord = 0,
    VirtualGamepadMacroModeSequence = 1,
};

@interface VirtualGamepadElementLayout : NSObject <NSCopying>

@property (nonatomic) CGFloat cx;
@property (nonatomic) CGFloat cy;
@property (nonatomic) CGFloat scale;
@property (nonatomic, nullable) NSNumber *opacity; // nil inherits profile globalOpacity
@property (nonatomic) BOOL visible;

- (instancetype)initWithCX:(CGFloat)cx
                        cy:(CGFloat)cy
                     scale:(CGFloat)scale
                   opacity:(nullable NSNumber *)opacity
                   visible:(BOOL)visible;

- (CGFloat)effectiveOpacityWithGlobalOpacity:(CGFloat)globalOpacity;
- (NSDictionary<NSString *, id> *)toJSONDictionary;
+ (instancetype)fromJSONDictionary:(nullable NSDictionary *)dict
                          fallback:(VirtualGamepadElementLayout *)fallback;

@end

@interface VirtualGamepadMacroStep : NSObject <NSCopying>

@property (nonatomic, copy) NSArray<NSString *> *inputs;
@property (nonatomic) NSInteger holdMs;
@property (nonatomic) NSInteger delayAfterMs;

- (instancetype)initWithInputs:(NSArray<NSString *> *)inputs
                        holdMs:(NSInteger)holdMs
                  delayAfterMs:(NSInteger)delayAfterMs;

- (NSDictionary<NSString *, id> *)toJSONDictionary;
+ (nullable instancetype)fromJSONDictionary:(nullable NSDictionary *)dict;

@end

@interface VirtualGamepadMacroButton : NSObject <NSCopying>

@property (nonatomic, copy) NSString *macroId;
@property (nonatomic, copy) NSString *label;
@property (nonatomic) VirtualGamepadMacroMode mode;
@property (nonatomic, copy) NSArray<NSString *> *chordInputs;
@property (nonatomic) NSInteger modifierLeadMs;
@property (nonatomic, copy) NSArray<VirtualGamepadMacroStep *> *steps;
@property (nonatomic) BOOL repeatWhileHeld;
@property (nonatomic) BOOL hideSourceButtons;

@property (nonatomic) CGFloat cx;
@property (nonatomic) CGFloat cy;
@property (nonatomic) CGFloat scale;
@property (nonatomic, nullable) NSNumber *opacity; // nil inherits profile globalOpacity
@property (nonatomic) BOOL visible;

- (instancetype)initWithId:(nullable NSString *)macroId
                     label:(NSString *)label
                      mode:(VirtualGamepadMacroMode)mode
               chordInputs:(nullable NSArray<NSString *> *)chordInputs
            modifierLeadMs:(NSInteger)modifierLeadMs
                     steps:(nullable NSArray<VirtualGamepadMacroStep *> *)steps
           repeatWhileHeld:(BOOL)repeatWhileHeld
         hideSourceButtons:(BOOL)hideSourceButtons
                        cx:(CGFloat)cx
                        cy:(CGFloat)cy
                     scale:(CGFloat)scale
                   opacity:(nullable NSNumber *)opacity
                   visible:(BOOL)visible;

- (CGFloat)effectiveOpacityWithGlobalOpacity:(CGFloat)globalOpacity;
- (NSSet<NSString *> *)referencedCanonicalTokens;
- (NSDictionary<NSString *, id> *)toJSONDictionary;
+ (nullable instancetype)fromJSONDictionary:(nullable NSDictionary *)dict;

@end

@interface VirtualGamepadProfile : NSObject <NSCopying>

@property (nonatomic) CGFloat globalOpacity;
@property (nonatomic, copy) NSString *presetIdentifier;
@property (nonatomic, strong) NSMutableDictionary<NSString *, VirtualGamepadElementLayout *> *elements;
@property (nonatomic, strong) NSMutableArray<VirtualGamepadMacroButton *> *macros;

- (instancetype)initWithGlobalOpacity:(CGFloat)globalOpacity
                     presetIdentifier:(NSString *)presetIdentifier
                             elements:(NSDictionary<NSString *, VirtualGamepadElementLayout *> *)elements;

- (instancetype)initWithGlobalOpacity:(CGFloat)globalOpacity
                     presetIdentifier:(NSString *)presetIdentifier
                             elements:(NSDictionary<NSString *, VirtualGamepadElementLayout *> *)elements
                               macros:(nullable NSArray<VirtualGamepadMacroButton *> *)macros;

- (nullable VirtualGamepadElementLayout *)elementForKey:(NSString *)key;
- (void)setElement:(VirtualGamepadElementLayout *)element forKey:(NSString *)key;
- (nullable VirtualGamepadMacroButton *)macroWithId:(NSString *)macroId;
- (BOOL)addOrUpdateMacro:(VirtualGamepadMacroButton *)macro;
- (void)removeMacroWithId:(NSString *)macroId;
- (NSDictionary<NSString *, id> *)toJSONDictionary;
+ (instancetype)fromJSONDictionary:(nullable NSDictionary *)dict
                          fallback:(VirtualGamepadProfile *)fallback;

@end

@interface VirtualGamepadCustomPreset : NSObject <NSCopying>

@property (nonatomic, copy) NSString *presetId;
@property (nonatomic, copy) NSString *name;
@property (nonatomic, strong) VirtualGamepadProfile *landscapeProfile;
@property (nonatomic, strong) VirtualGamepadProfile *portraitProfile;

- (instancetype)initWithPresetId:(nullable NSString *)presetId
                            name:(NSString *)name
                landscapeProfile:(VirtualGamepadProfile *)landscapeProfile
                 portraitProfile:(VirtualGamepadProfile *)portraitProfile;

- (NSDictionary<NSString *, id> *)toJSONDictionary;
+ (nullable instancetype)fromJSONDictionary:(nullable NSDictionary *)dict
                          fallbackLandscape:(VirtualGamepadProfile *)fallbackLandscape
                           fallbackPortrait:(VirtualGamepadProfile *)fallbackPortrait;

// Cross-platform .slgamepad preset file export / import (pure Foundation, zero UIKit dependency)
+ (nullable NSData *)exportDataFromPresetName:(NSString *)name
                                    landscape:(VirtualGamepadProfile *)landscape
                                     portrait:(VirtualGamepadProfile *)portrait;
+ (nullable instancetype)importFromJSONData:(nullable NSData *)data
                                      error:(NSError * _Nullable * _Nullable)error;
+ (NSString *)sanitizedFilenameForPresetName:(NSString *)name;

@end

@interface VirtualGamepadLayout : NSObject <NSCopying>

@property (nonatomic, readonly) NSInteger version;
@property (nonatomic, strong) VirtualGamepadProfile *landscapeProfile;
@property (nonatomic, strong) VirtualGamepadProfile *portraitProfile;
@property (nonatomic, strong) NSMutableArray<VirtualGamepadCustomPreset *> *customPresets;
@property (nonatomic, copy, nullable) NSString *activeCustomPresetId;

+ (NSArray<NSString *> *)allElementKeys;
+ (NSArray<NSString *> *)abxyElementKeys;
+ (NSArray<NSString *> *)allCanonicalTokens;
+ (BOOL)isValidCanonicalToken:(NSString *)token;
+ (BOOL)isModifierToken:(NSString *)token;
+ (NSString *)displayNameForToken:(NSString *)token swapABXY:(BOOL)swapABXY;
+ (nullable NSString *)layoutElementKeyForToken:(NSString *)token;
+ (void)hideSourceElementsForMacro:(VirtualGamepadMacroButton *)macro
                         inProfile:(VirtualGamepadProfile *)profile;
+ (NSString *)presetIdentifierForPreset:(VirtualGamepadPreset)preset;
+ (VirtualGamepadOrientation)orientationForSize:(CGSize)size;

+ (instancetype)defaultLayout;
+ (VirtualGamepadProfile *)presetProfile:(VirtualGamepadPreset)preset
                          forOrientation:(VirtualGamepadOrientation)orientation;

- (VirtualGamepadProfile *)profileForOrientation:(VirtualGamepadOrientation)orientation;
- (void)setProfile:(VirtualGamepadProfile *)profile forOrientation:(VirtualGamepadOrientation)orientation;
- (void)applyPreset:(VirtualGamepadPreset)preset forOrientation:(VirtualGamepadOrientation)orientation;
- (void)resetProfileForOrientation:(VirtualGamepadOrientation)orientation;

// Custom named presets
- (nullable VirtualGamepadCustomPreset *)customPresetWithId:(NSString *)presetId;
- (nullable VirtualGamepadCustomPreset *)activeCustomPreset;
- (nullable VirtualGamepadCustomPreset *)saveCurrentAsCustomPresetNamed:(NSString *)name;
- (BOOL)updateActiveCustomPreset;
- (BOOL)applyCustomPresetWithId:(NSString *)presetId;
- (BOOL)deleteCustomPresetWithId:(NSString *)presetId;
- (NSString *)deduplicatedCustomPresetNameForBaseName:(NSString *)baseName;
- (nullable VirtualGamepadCustomPreset *)importCustomPreset:(VirtualGamepadCustomPreset *)preset
                                                savedToList:(nullable BOOL *)savedToListOut;

// Safe-area geometry helpers shared by runtime rendering and the layout editor
+ (CGSize)baseSizeForElementKey:(NSString *)key inSafeBounds:(CGRect)safeBounds;
+ (CGSize)scaledSizeForElement:(VirtualGamepadElementLayout *)element
                           key:(NSString *)key
                  inSafeBounds:(CGRect)safeBounds;
+ (CGRect)frameForElement:(VirtualGamepadElementLayout *)element
                      key:(NSString *)key
             inSafeBounds:(CGRect)safeBounds;
+ (CGSize)baseSizeForMacro:(VirtualGamepadMacroButton *)macro inSafeBounds:(CGRect)safeBounds;
+ (CGSize)scaledSizeForMacro:(VirtualGamepadMacroButton *)macro inSafeBounds:(CGRect)safeBounds;
+ (CGRect)frameForMacro:(VirtualGamepadMacroButton *)macro inSafeBounds:(CGRect)safeBounds;
+ (CGPoint)clampedCenterPoint:(CGPoint)centerPoint
                  elementSize:(CGSize)elementSize
                 inSafeBounds:(CGRect)safeBounds;
+ (CGPoint)normalizedCenterForCenterPoint:(CGPoint)centerPoint
                              elementSize:(CGSize)elementSize
                             inSafeBounds:(CGRect)safeBounds;

// Cross-platform v1 JSON serialization
- (NSDictionary<NSString *, id> *)toJSONDictionary;
- (nullable NSString *)toJSONString;
+ (instancetype)layoutFromJSONDictionary:(nullable NSDictionary *)dict;
+ (instancetype)layoutFromJSONString:(nullable NSString *)jsonString;

@end

@interface VirtualGamepadLayoutStore : NSObject

@property (nonatomic, readonly) NSUserDefaults *userDefaults;
@property (nonatomic, copy, readonly) NSString *storageKey;

+ (instancetype)sharedStore;
- (instancetype)initWithUserDefaults:(NSUserDefaults *)defaults key:(NSString *)key;

- (VirtualGamepadLayout *)loadLayout;
- (void)saveLayout:(VirtualGamepadLayout *)layout;
- (VirtualGamepadLayout *)resetProfileForOrientation:(VirtualGamepadOrientation)orientation;
- (VirtualGamepadLayout *)resetAllProfiles;

@end

NS_ASSUME_NONNULL_END
