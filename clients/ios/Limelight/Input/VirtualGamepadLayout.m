//
//  VirtualGamepadLayout.m
//  Moonlight
//

#import "VirtualGamepadLayout.h"
#import <math.h>

NSString *const kVirtualGamepadLayoutUserDefaultsKey = @"SideLantern.VirtualGamepadLayout.v1";
NSNotificationName const VirtualGamepadLayoutDidChangeNotification = @"SideLantern.VirtualGamepadLayoutDidChangeNotification";

const NSInteger kVirtualGamepadLayoutSchemaVersion = 1;
const CGFloat kVirtualGamepadMinScale = 0.6;
const CGFloat kVirtualGamepadMaxScale = 1.8;
const CGFloat kVirtualGamepadDefaultScale = 1.0;
const CGFloat kVirtualGamepadMinOpacity = 0.05;
const CGFloat kVirtualGamepadMaxOpacity = 1.0;
const CGFloat kVirtualGamepadDefaultOpacity = 0.85;

const NSUInteger kVirtualGamepadMaxMacrosPerProfile = 12;
const NSUInteger kVirtualGamepadMaxMacroSteps = 12;
const NSUInteger kVirtualGamepadMaxMacroLabelLength = 8;
const NSInteger kVirtualGamepadMinModifierLeadMs = 0;
const NSInteger kVirtualGamepadMaxModifierLeadMs = 100;
const NSInteger kVirtualGamepadDefaultModifierLeadMs = 40;
const NSInteger kVirtualGamepadMinStepHoldMs = 20;
const NSInteger kVirtualGamepadMaxStepHoldMs = 2000;
const NSInteger kVirtualGamepadDefaultStepHoldMs = 60;
const NSInteger kVirtualGamepadMinStepDelayMs = 0;
const NSInteger kVirtualGamepadMaxStepDelayMs = 3000;
const NSInteger kVirtualGamepadDefaultStepDelayMs = 100;

const NSUInteger kVirtualGamepadMaxCustomPresets = 12;
const NSUInteger kVirtualGamepadMaxCustomPresetNameLength = 24;
NSString *const kVirtualGamepadPresetFileFormat = @"sidelantern-gamepad-preset";
const NSInteger kVirtualGamepadPresetFileVersion = 1;
const NSUInteger kVirtualGamepadPresetFileMaxBytes = 256 * 1024;
NSErrorDomain const VirtualGamepadPresetErrorDomain = @"SideLantern.VirtualGamepadPresetErrorDomain";

NSString *const kVirtualGamepadElementDpad = @"dpad";
NSString *const kVirtualGamepadElementA = @"a";
NSString *const kVirtualGamepadElementB = @"b";
NSString *const kVirtualGamepadElementX = @"x";
NSString *const kVirtualGamepadElementY = @"y";
NSString *const kVirtualGamepadElementLS = @"ls";
NSString *const kVirtualGamepadElementRS = @"rs";
NSString *const kVirtualGamepadElementL1 = @"l1";
NSString *const kVirtualGamepadElementR1 = @"r1";
NSString *const kVirtualGamepadElementL2 = @"l2";
NSString *const kVirtualGamepadElementR2 = @"r2";
NSString *const kVirtualGamepadElementL3 = @"l3";
NSString *const kVirtualGamepadElementR3 = @"r3";
NSString *const kVirtualGamepadElementStart = @"start";
NSString *const kVirtualGamepadElementSelect = @"select";
NSString *const kVirtualGamepadElementGuide = @"guide";

NSString *const kVirtualGamepadTokenA = @"a";
NSString *const kVirtualGamepadTokenB = @"b";
NSString *const kVirtualGamepadTokenX = @"x";
NSString *const kVirtualGamepadTokenY = @"y";
NSString *const kVirtualGamepadTokenL1 = @"l1";
NSString *const kVirtualGamepadTokenR1 = @"r1";
NSString *const kVirtualGamepadTokenL2 = @"l2";
NSString *const kVirtualGamepadTokenR2 = @"r2";
NSString *const kVirtualGamepadTokenL3 = @"l3";
NSString *const kVirtualGamepadTokenR3 = @"r3";
NSString *const kVirtualGamepadTokenStart = @"start";
NSString *const kVirtualGamepadTokenSelect = @"select";
NSString *const kVirtualGamepadTokenGuide = @"guide";
NSString *const kVirtualGamepadTokenDpadUp = @"dpad_up";
NSString *const kVirtualGamepadTokenDpadDown = @"dpad_down";
NSString *const kVirtualGamepadTokenDpadLeft = @"dpad_left";
NSString *const kVirtualGamepadTokenDpadRight = @"dpad_right";

static const CGFloat kVirtualGamepadMaxBaseUnit = 460.0;

static CGFloat ClampFinite(CGFloat value, CGFloat minValue, CGFloat maxValue, CGFloat fallback) {
    if (!isfinite((double)value)) {
        return fallback;
    }
    if (value < minValue) return minValue;
    if (value > maxValue) return maxValue;
    return value;
}

static NSInteger ClampInt(NSInteger value, NSInteger minValue, NSInteger maxValue) {
    if (value < minValue) return minValue;
    if (value > maxValue) return maxValue;
    return value;
}

static CGFloat ParseFiniteFloat(id _Nullable raw, CGFloat minValue, CGFloat maxValue, CGFloat fallback) {
    if (![raw isKindOfClass:NSNumber.class]) {
        return fallback;
    }
    // Reject booleans parsed from JSON (CFBoolean is bridged to NSNumber)
    if (CFGetTypeID((__bridge CFTypeRef)raw) == CFBooleanGetTypeID()) {
        return fallback;
    }
    return ClampFinite([(NSNumber *)raw doubleValue], minValue, maxValue, fallback);
}

static NSInteger ParseInt(id _Nullable raw, NSInteger minValue, NSInteger maxValue, NSInteger fallback) {
    if (![raw isKindOfClass:NSNumber.class]) {
        return fallback;
    }
    if (CFGetTypeID((__bridge CFTypeRef)raw) == CFBooleanGetTypeID()) {
        return fallback;
    }
    double val = [(NSNumber *)raw doubleValue];
    if (!isfinite(val)) {
        return fallback;
    }
    if (val <= (double)minValue) {
        return minValue;
    }
    if (val >= (double)maxValue) {
        return maxValue;
    }
    return ClampInt((NSInteger)llround(val), minValue, maxValue);
}

static BOOL ParseBool(id _Nullable raw, BOOL fallback) {
    if (![raw isKindOfClass:NSNumber.class]) {
        return fallback;
    }
    return [(NSNumber *)raw boolValue];
}

static NSString *SanitizeMacroLabel(NSString * _Nullable raw) {
    if (![raw isKindOfClass:NSString.class]) {
        return @"Macro";
    }
    NSString *trimmed = [raw stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (trimmed.length == 0) {
        return @"Macro";
    }
    NSMutableString *result = [NSMutableString string];
    __block NSUInteger count = 0;
    [trimmed enumerateSubstringsInRange:NSMakeRange(0, trimmed.length)
                                options:NSStringEnumerationByComposedCharacterSequences
                             usingBlock:^(NSString * _Nullable substring, NSRange substringRange, NSRange enclosingRange, BOOL * _Nonnull stop) {
        (void)substringRange;
        (void)enclosingRange;
        if (substring != nil) {
            [result appendString:substring];
            count++;
            if (count >= kVirtualGamepadMaxMacroLabelLength) {
                *stop = YES;
            }
        }
    }];
    NSString *finalLabel = [result stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    return finalLabel.length > 0 ? finalLabel : @"Macro";
}

static NSString *TruncateComposedCharacters(NSString *str, NSUInteger maxChars) {
    if (str.length == 0 || maxChars == 0) {
        return @"";
    }
    NSMutableString *result = [NSMutableString string];
    __block NSUInteger count = 0;
    [str enumerateSubstringsInRange:NSMakeRange(0, str.length)
                            options:NSStringEnumerationByComposedCharacterSequences
                         usingBlock:^(NSString * _Nullable substring, NSRange substringRange, NSRange enclosingRange, BOOL * _Nonnull stop) {
        (void)substringRange;
        (void)enclosingRange;
        if (substring != nil) {
            [result appendString:substring];
            count++;
            if (count >= maxChars) {
                *stop = YES;
            }
        }
    }];
    return [result copy];
}

static NSString * _Nullable SanitizeCustomPresetName(NSString * _Nullable raw, BOOL allowFallback) {
    if (![raw isKindOfClass:NSString.class]) {
        return allowFallback ? @"Preset" : nil;
    }
    NSString *trimmed = [raw stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (trimmed.length == 0) {
        return allowFallback ? @"Preset" : nil;
    }
    NSString *clamped = TruncateComposedCharacters(trimmed, kVirtualGamepadMaxCustomPresetNameLength);
    NSString *finalName = [clamped stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (finalName.length == 0) {
        return allowFallback ? @"Preset" : nil;
    }
    return finalName;
}

static NSError *MakePresetImportError(VirtualGamepadPresetErrorCode code, NSString *description) {
    return [NSError errorWithDomain:VirtualGamepadPresetErrorDomain
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey: description ?: @"Invalid preset file."}];
}

static NSString *GenerateCustomPresetId(void) {
    NSString *hex = [[NSUUID.UUID.UUIDString stringByReplacingOccurrencesOfString:@"-" withString:@""] lowercaseString];
    NSString *shortHex = hex.length >= 8 ? [hex substringToIndex:8] : hex;
    return [NSString stringWithFormat:@"preset_%@", shortHex];
}

static NSUInteger ComposedCharacterCount(NSString *str) {
    __block NSUInteger count = 0;
    [str enumerateSubstringsInRange:NSMakeRange(0, str.length)
                            options:NSStringEnumerationByComposedCharacterSequences
                         usingBlock:^(NSString * _Nullable substring, NSRange substringRange, NSRange enclosingRange, BOOL * _Nonnull stop) {
        (void)substring;
        (void)substringRange;
        (void)enclosingRange;
        (void)stop;
        count++;
    }];
    return count;
}

static NSArray<NSString *> *SanitizeCanonicalTokens(id _Nullable raw) {
    if (![raw isKindOfClass:NSArray.class]) {
        return @[];
    }
    NSMutableArray<NSString *> *cleaned = [NSMutableArray array];
    NSMutableSet<NSString *> *seen = [NSMutableSet set];
    for (id item in (NSArray *)raw) {
        if (![item isKindOfClass:NSString.class]) {
            continue;
        }
        NSString *token = [(NSString *)item lowercaseString];
        if ([VirtualGamepadLayout isValidCanonicalToken:token] && ![seen containsObject:token]) {
            [seen addObject:token];
            [cleaned addObject:token];
        }
    }
    return [cleaned copy];
}

static NSString *MacroModeToString(VirtualGamepadMacroMode mode) {
    return (mode == VirtualGamepadMacroModeSequence) ? @"sequence" : @"chord";
}

static VirtualGamepadMacroMode MacroModeFromRaw(id _Nullable raw) {
    if ([raw isKindOfClass:NSString.class]) {
        NSString *lower = [(NSString *)raw lowercaseString];
        if ([lower isEqualToString:@"sequence"]) {
            return VirtualGamepadMacroModeSequence;
        }
    }
    return VirtualGamepadMacroModeChord;
}

static VirtualGamepadElementLayout *MakeElem(CGFloat cx, CGFloat cy, CGFloat scale, BOOL visible) {
    return [[VirtualGamepadElementLayout alloc] initWithCX:cx cy:cy scale:scale opacity:nil visible:visible];
}

#pragma mark - VirtualGamepadElementLayout

@implementation VirtualGamepadElementLayout

- (instancetype)initWithCX:(CGFloat)cx
                        cy:(CGFloat)cy
                     scale:(CGFloat)scale
                   opacity:(nullable NSNumber *)opacity
                   visible:(BOOL)visible {
    self = [super init];
    if (self) {
        _cx = ClampFinite(cx, 0.0, 1.0, 0.5);
        _cy = ClampFinite(cy, 0.0, 1.0, 0.5);
        _scale = ClampFinite(scale, kVirtualGamepadMinScale, kVirtualGamepadMaxScale, kVirtualGamepadDefaultScale);
        self.opacity = opacity;
        _visible = visible;
    }
    return self;
}

- (void)setCx:(CGFloat)cx {
    _cx = ClampFinite(cx, 0.0, 1.0, 0.5);
}

- (void)setCy:(CGFloat)cy {
    _cy = ClampFinite(cy, 0.0, 1.0, 0.5);
}

- (void)setScale:(CGFloat)scale {
    _scale = ClampFinite(scale, kVirtualGamepadMinScale, kVirtualGamepadMaxScale, kVirtualGamepadDefaultScale);
}

- (void)setOpacity:(nullable NSNumber *)opacity {
    if (opacity == nil || (id)opacity == [NSNull null] || ![opacity isKindOfClass:NSNumber.class]) {
        _opacity = nil;
        return;
    }
    if (CFGetTypeID((__bridge CFTypeRef)opacity) == CFBooleanGetTypeID()) {
        _opacity = nil;
        return;
    }
    CGFloat val = [opacity doubleValue];
    if (!isfinite((double)val)) {
        _opacity = nil;
        return;
    }
    _opacity = @(ClampFinite(val, kVirtualGamepadMinOpacity, kVirtualGamepadMaxOpacity, kVirtualGamepadDefaultOpacity));
}

- (CGFloat)effectiveOpacityWithGlobalOpacity:(CGFloat)globalOpacity {
    CGFloat clampedGlobal = ClampFinite(globalOpacity, kVirtualGamepadMinOpacity, kVirtualGamepadMaxOpacity, kVirtualGamepadDefaultOpacity);
    if (_opacity != nil) {
        return ClampFinite(_opacity.doubleValue, kVirtualGamepadMinOpacity, kVirtualGamepadMaxOpacity, clampedGlobal);
    }
    return clampedGlobal;
}

- (id)copyWithZone:(nullable NSZone *)zone {
    return [[VirtualGamepadElementLayout allocWithZone:zone] initWithCX:_cx
                                                                     cy:_cy
                                                                  scale:_scale
                                                                opacity:_opacity
                                                                visible:_visible];
}

static long Quantize4(CGFloat v) {
    return llround((double)v * 10000.0);
}

static long Quantize3(CGFloat v) {
    return llround((double)v * 1000.0);
}

- (BOOL)isEqual:(id)object {
    if (self == object) return YES;
    if (![object isKindOfClass:VirtualGamepadElementLayout.class]) return NO;
    VirtualGamepadElementLayout *other = (VirtualGamepadElementLayout *)object;
    BOOL opacityMatch = (_opacity == nil && other->_opacity == nil) ||
        (_opacity != nil && other->_opacity != nil && Quantize3(_opacity.doubleValue) == Quantize3(other->_opacity.doubleValue));
    return Quantize4(_cx) == Quantize4(other->_cx) &&
        Quantize4(_cy) == Quantize4(other->_cy) &&
        Quantize3(_scale) == Quantize3(other->_scale) &&
        _visible == other->_visible &&
        opacityMatch;
}

- (NSUInteger)hash {
    NSUInteger h = (NSUInteger)Quantize4(_cx);
    h = h * 31u + (NSUInteger)Quantize4(_cy);
    h = h * 31u + (NSUInteger)Quantize3(_scale);
    h = h * 31u + (_visible ? 1231u : 1237u);
    h = h * 31u + (_opacity != nil ? (NSUInteger)(Quantize3(_opacity.doubleValue) + 1) : 0u);
    return h;
}

- (NSDictionary<NSString *, id> *)toJSONDictionary {
    NSMutableDictionary<NSString *, id> *dict = [NSMutableDictionary dictionaryWithCapacity:5];
    dict[@"cx"] = @(round(_cx * 10000.0) / 10000.0);
    dict[@"cy"] = @(round(_cy * 10000.0) / 10000.0);
    dict[@"scale"] = @(round(_scale * 1000.0) / 1000.0);
    dict[@"visible"] = @(_visible);
    if (_opacity != nil) {
        dict[@"opacity"] = @(round(_opacity.doubleValue * 1000.0) / 1000.0);
    } else {
        dict[@"opacity"] = [NSNull null];
    }
    return [dict copy];
}

+ (instancetype)fromJSONDictionary:(nullable NSDictionary *)dict
                          fallback:(VirtualGamepadElementLayout *)fallback {
    if (![dict isKindOfClass:NSDictionary.class]) {
        return [fallback copy];
    }
    CGFloat cx = ParseFiniteFloat(dict[@"cx"], 0.0, 1.0, fallback.cx);
    CGFloat cy = ParseFiniteFloat(dict[@"cy"], 0.0, 1.0, fallback.cy);
    CGFloat scale = ParseFiniteFloat(dict[@"scale"], kVirtualGamepadMinScale, kVirtualGamepadMaxScale, fallback.scale);
    BOOL visible = ParseBool(dict[@"visible"], fallback.visible);
    NSNumber *opacity = nil;
    id rawOpacity = dict[@"opacity"];
    if (rawOpacity != nil && rawOpacity != [NSNull null]) {
        if ([rawOpacity isKindOfClass:NSNumber.class] &&
            CFGetTypeID((__bridge CFTypeRef)rawOpacity) != CFBooleanGetTypeID()) {
            double val = [(NSNumber *)rawOpacity doubleValue];
            if (isfinite(val)) {
                opacity = @(ClampFinite(val, kVirtualGamepadMinOpacity, kVirtualGamepadMaxOpacity, kVirtualGamepadDefaultOpacity));
            }
        }
    }
    return [[VirtualGamepadElementLayout alloc] initWithCX:cx cy:cy scale:scale opacity:opacity visible:visible];
}

@end

#pragma mark - VirtualGamepadMacroStep

@implementation VirtualGamepadMacroStep

- (instancetype)initWithInputs:(NSArray<NSString *> *)inputs
                        holdMs:(NSInteger)holdMs
                  delayAfterMs:(NSInteger)delayAfterMs {
    self = [super init];
    if (self) {
        _inputs = SanitizeCanonicalTokens(inputs);
        _holdMs = ClampInt(holdMs, kVirtualGamepadMinStepHoldMs, kVirtualGamepadMaxStepHoldMs);
        _delayAfterMs = ClampInt(delayAfterMs, kVirtualGamepadMinStepDelayMs, kVirtualGamepadMaxStepDelayMs);
    }
    return self;
}

- (void)setInputs:(NSArray<NSString *> *)inputs {
    _inputs = SanitizeCanonicalTokens(inputs);
}

- (void)setHoldMs:(NSInteger)holdMs {
    _holdMs = ClampInt(holdMs, kVirtualGamepadMinStepHoldMs, kVirtualGamepadMaxStepHoldMs);
}

- (void)setDelayAfterMs:(NSInteger)delayAfterMs {
    _delayAfterMs = ClampInt(delayAfterMs, kVirtualGamepadMinStepDelayMs, kVirtualGamepadMaxStepDelayMs);
}

- (id)copyWithZone:(nullable NSZone *)zone {
    return [[VirtualGamepadMacroStep allocWithZone:zone] initWithInputs:_inputs
                                                                 holdMs:_holdMs
                                                           delayAfterMs:_delayAfterMs];
}

- (BOOL)isEqual:(id)object {
    if (self == object) return YES;
    if (![object isKindOfClass:VirtualGamepadMacroStep.class]) return NO;
    VirtualGamepadMacroStep *other = (VirtualGamepadMacroStep *)object;
    return _holdMs == other->_holdMs &&
        _delayAfterMs == other->_delayAfterMs &&
        [_inputs isEqualToArray:other->_inputs];
}

- (NSUInteger)hash {
    NSUInteger h = (NSUInteger)_holdMs;
    h = h * 31u + (NSUInteger)_delayAfterMs;
    h = h * 31u + _inputs.hash;
    return h;
}

- (NSDictionary<NSString *, id> *)toJSONDictionary {
    return @{
        @"inputs": _inputs ?: @[],
        @"holdMs": @(_holdMs),
        @"delayAfterMs": @(_delayAfterMs),
    };
}

+ (nullable instancetype)fromJSONDictionary:(nullable NSDictionary *)dict {
    if (![dict isKindOfClass:NSDictionary.class]) {
        return nil;
    }
    NSArray<NSString *> *inputs = SanitizeCanonicalTokens(dict[@"inputs"]);
    NSInteger holdMs = ParseInt(dict[@"holdMs"],
                                kVirtualGamepadMinStepHoldMs,
                                kVirtualGamepadMaxStepHoldMs,
                                kVirtualGamepadDefaultStepHoldMs);
    NSInteger delayAfterMs = ParseInt(dict[@"delayAfterMs"],
                                      kVirtualGamepadMinStepDelayMs,
                                      kVirtualGamepadMaxStepDelayMs,
                                      kVirtualGamepadDefaultStepDelayMs);
    return [[VirtualGamepadMacroStep alloc] initWithInputs:inputs
                                                    holdMs:holdMs
                                              delayAfterMs:delayAfterMs];
}

@end

#pragma mark - VirtualGamepadMacroButton

@implementation VirtualGamepadMacroButton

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
                   visible:(BOOL)visible {
    self = [super init];
    if (self) {
        NSString *trimmedId = [macroId isKindOfClass:NSString.class]
            ? [macroId stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]
            : nil;
        _macroId = trimmedId.length > 0 ? [trimmedId copy] : NSUUID.UUID.UUIDString;
        _label = SanitizeMacroLabel(label);
        _mode = (mode == VirtualGamepadMacroModeSequence) ? VirtualGamepadMacroModeSequence : VirtualGamepadMacroModeChord;
        _chordInputs = SanitizeCanonicalTokens(chordInputs);
        _modifierLeadMs = ClampInt(modifierLeadMs, kVirtualGamepadMinModifierLeadMs, kVirtualGamepadMaxModifierLeadMs);
        self.steps = steps ?: @[];
        _repeatWhileHeld = repeatWhileHeld;
        _hideSourceButtons = hideSourceButtons;
        _cx = ClampFinite(cx, 0.0, 1.0, 0.5);
        _cy = ClampFinite(cy, 0.0, 1.0, 0.5);
        _scale = ClampFinite(scale, kVirtualGamepadMinScale, kVirtualGamepadMaxScale, kVirtualGamepadDefaultScale);
        self.opacity = opacity;
        _visible = visible;
    }
    return self;
}

- (void)setMacroId:(NSString *)macroId {
    NSString *trimmed = [macroId isKindOfClass:NSString.class]
        ? [macroId stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]
        : nil;
    _macroId = trimmed.length > 0 ? [trimmed copy] : NSUUID.UUID.UUIDString;
}

- (void)setLabel:(NSString *)label {
    _label = SanitizeMacroLabel(label);
}

- (void)setChordInputs:(NSArray<NSString *> *)chordInputs {
    _chordInputs = SanitizeCanonicalTokens(chordInputs);
}

- (void)setModifierLeadMs:(NSInteger)modifierLeadMs {
    _modifierLeadMs = ClampInt(modifierLeadMs, kVirtualGamepadMinModifierLeadMs, kVirtualGamepadMaxModifierLeadMs);
}

- (void)setSteps:(NSArray<VirtualGamepadMacroStep *> *)steps {
    if (![steps isKindOfClass:NSArray.class]) {
        _steps = @[];
        return;
    }
    NSMutableArray<VirtualGamepadMacroStep *> *cleaned = [NSMutableArray arrayWithCapacity:MIN(steps.count, kVirtualGamepadMaxMacroSteps)];
    for (id item in steps) {
        if (cleaned.count >= kVirtualGamepadMaxMacroSteps) {
            break;
        }
        if ([item isKindOfClass:VirtualGamepadMacroStep.class]) {
            [cleaned addObject:[(VirtualGamepadMacroStep *)item copy]];
        }
    }
    _steps = [cleaned copy];
}

- (void)setCx:(CGFloat)cx {
    _cx = ClampFinite(cx, 0.0, 1.0, 0.5);
}

- (void)setCy:(CGFloat)cy {
    _cy = ClampFinite(cy, 0.0, 1.0, 0.5);
}

- (void)setScale:(CGFloat)scale {
    _scale = ClampFinite(scale, kVirtualGamepadMinScale, kVirtualGamepadMaxScale, kVirtualGamepadDefaultScale);
}

- (void)setOpacity:(nullable NSNumber *)opacity {
    if (opacity == nil || (id)opacity == [NSNull null] || ![opacity isKindOfClass:NSNumber.class]) {
        _opacity = nil;
        return;
    }
    if (CFGetTypeID((__bridge CFTypeRef)opacity) == CFBooleanGetTypeID()) {
        _opacity = nil;
        return;
    }
    CGFloat val = [opacity doubleValue];
    if (!isfinite((double)val)) {
        _opacity = nil;
        return;
    }
    _opacity = @(ClampFinite(val, kVirtualGamepadMinOpacity, kVirtualGamepadMaxOpacity, kVirtualGamepadDefaultOpacity));
}

- (CGFloat)effectiveOpacityWithGlobalOpacity:(CGFloat)globalOpacity {
    CGFloat clampedGlobal = ClampFinite(globalOpacity, kVirtualGamepadMinOpacity, kVirtualGamepadMaxOpacity, kVirtualGamepadDefaultOpacity);
    if (_opacity != nil) {
        return ClampFinite(_opacity.doubleValue, kVirtualGamepadMinOpacity, kVirtualGamepadMaxOpacity, clampedGlobal);
    }
    return clampedGlobal;
}

- (NSSet<NSString *> *)referencedCanonicalTokens {
    NSMutableSet<NSString *> *tokens = [NSMutableSet set];
    if (_mode == VirtualGamepadMacroModeSequence) {
        for (VirtualGamepadMacroStep *step in _steps) {
            [tokens addObjectsFromArray:step.inputs];
        }
    } else {
        [tokens addObjectsFromArray:_chordInputs];
    }
    return [tokens copy];
}

- (id)copyWithZone:(nullable NSZone *)zone {
    return [[VirtualGamepadMacroButton allocWithZone:zone] initWithId:_macroId
                                                                label:_label
                                                                 mode:_mode
                                                          chordInputs:_chordInputs
                                                       modifierLeadMs:_modifierLeadMs
                                                                steps:_steps
                                                      repeatWhileHeld:_repeatWhileHeld
                                                    hideSourceButtons:_hideSourceButtons
                                                                   cx:_cx
                                                                   cy:_cy
                                                                scale:_scale
                                                              opacity:_opacity
                                                              visible:_visible];
}

- (BOOL)isEqual:(id)object {
    if (self == object) return YES;
    if (![object isKindOfClass:VirtualGamepadMacroButton.class]) return NO;
    VirtualGamepadMacroButton *other = (VirtualGamepadMacroButton *)object;
    BOOL opacityMatch = (_opacity == nil && other->_opacity == nil) ||
        (_opacity != nil && other->_opacity != nil && Quantize3(_opacity.doubleValue) == Quantize3(other->_opacity.doubleValue));
    return [_macroId isEqualToString:other->_macroId] &&
        [_label isEqualToString:other->_label] &&
        _mode == other->_mode &&
        [_chordInputs isEqualToArray:other->_chordInputs] &&
        _modifierLeadMs == other->_modifierLeadMs &&
        [_steps isEqualToArray:other->_steps] &&
        _repeatWhileHeld == other->_repeatWhileHeld &&
        _hideSourceButtons == other->_hideSourceButtons &&
        Quantize4(_cx) == Quantize4(other->_cx) &&
        Quantize4(_cy) == Quantize4(other->_cy) &&
        Quantize3(_scale) == Quantize3(other->_scale) &&
        _visible == other->_visible &&
        opacityMatch;
}

- (NSUInteger)hash {
    NSUInteger h = _macroId.hash;
    h = h * 31u + _label.hash;
    h = h * 31u + (NSUInteger)_mode;
    h = h * 31u + _chordInputs.hash;
    h = h * 31u + (NSUInteger)_modifierLeadMs;
    h = h * 31u + _steps.hash;
    h = h * 31u + (_repeatWhileHeld ? 1231u : 1237u);
    h = h * 31u + (_hideSourceButtons ? 1231u : 1237u);
    h = h * 31u + (NSUInteger)Quantize4(_cx);
    h = h * 31u + (NSUInteger)Quantize4(_cy);
    h = h * 31u + (NSUInteger)Quantize3(_scale);
    h = h * 31u + (_visible ? 1231u : 1237u);
    h = h * 31u + (_opacity != nil ? (NSUInteger)(Quantize3(_opacity.doubleValue) + 1) : 0u);
    return h;
}

- (NSDictionary<NSString *, id> *)toJSONDictionary {
    NSMutableArray<NSDictionary<NSString *, id> *> *stepsJSON = [NSMutableArray arrayWithCapacity:_steps.count];
    for (VirtualGamepadMacroStep *step in _steps) {
        [stepsJSON addObject:[step toJSONDictionary]];
    }
    NSMutableDictionary<NSString *, id> *dict = [NSMutableDictionary dictionaryWithCapacity:13];
    dict[@"id"] = _macroId;
    dict[@"label"] = _label;
    dict[@"mode"] = MacroModeToString(_mode);
    dict[@"chordInputs"] = _chordInputs ?: @[];
    dict[@"modifierLeadMs"] = @(_modifierLeadMs);
    dict[@"steps"] = stepsJSON;
    dict[@"repeatWhileHeld"] = @(_repeatWhileHeld);
    dict[@"hideSourceButtons"] = @(_hideSourceButtons);
    dict[@"cx"] = @(round(_cx * 10000.0) / 10000.0);
    dict[@"cy"] = @(round(_cy * 10000.0) / 10000.0);
    dict[@"scale"] = @(round(_scale * 1000.0) / 1000.0);
    dict[@"visible"] = @(_visible);
    if (_opacity != nil) {
        dict[@"opacity"] = @(round(_opacity.doubleValue * 1000.0) / 1000.0);
    } else {
        dict[@"opacity"] = [NSNull null];
    }
    return [dict copy];
}

+ (nullable instancetype)fromJSONDictionary:(nullable NSDictionary *)dict {
    if (![dict isKindOfClass:NSDictionary.class]) {
        return nil;
    }
    NSString *macroId = [dict[@"id"] isKindOfClass:NSString.class] ? dict[@"id"] : nil;
    NSString *label = [dict[@"label"] isKindOfClass:NSString.class] ? dict[@"label"] : @"Macro";
    VirtualGamepadMacroMode mode = MacroModeFromRaw(dict[@"mode"]);
    NSArray<NSString *> *chordInputs = SanitizeCanonicalTokens(dict[@"chordInputs"]);
    NSInteger modifierLeadMs = ParseInt(dict[@"modifierLeadMs"],
                                        kVirtualGamepadMinModifierLeadMs,
                                        kVirtualGamepadMaxModifierLeadMs,
                                        kVirtualGamepadDefaultModifierLeadMs);
    NSMutableArray<VirtualGamepadMacroStep *> *steps = [NSMutableArray array];
    if ([dict[@"steps"] isKindOfClass:NSArray.class]) {
        for (id rawStep in (NSArray *)dict[@"steps"]) {
            if (steps.count >= kVirtualGamepadMaxMacroSteps) {
                break;
            }
            VirtualGamepadMacroStep *step = [VirtualGamepadMacroStep fromJSONDictionary:rawStep];
            if (step != nil) {
                [steps addObject:step];
            }
        }
    }
    BOOL repeatWhileHeld = ParseBool(dict[@"repeatWhileHeld"], NO);
    BOOL hideSourceButtons = ParseBool(dict[@"hideSourceButtons"], NO);
    CGFloat cx = ParseFiniteFloat(dict[@"cx"], 0.0, 1.0, 0.5);
    CGFloat cy = ParseFiniteFloat(dict[@"cy"], 0.0, 1.0, 0.5);
    CGFloat scale = ParseFiniteFloat(dict[@"scale"], kVirtualGamepadMinScale, kVirtualGamepadMaxScale, kVirtualGamepadDefaultScale);
    BOOL visible = ParseBool(dict[@"visible"], YES);
    NSNumber *opacity = nil;
    id rawOpacity = dict[@"opacity"];
    if (rawOpacity != nil && rawOpacity != [NSNull null]) {
        if ([rawOpacity isKindOfClass:NSNumber.class] &&
            CFGetTypeID((__bridge CFTypeRef)rawOpacity) != CFBooleanGetTypeID()) {
            double val = [(NSNumber *)rawOpacity doubleValue];
            if (isfinite(val)) {
                opacity = @(ClampFinite(val, kVirtualGamepadMinOpacity, kVirtualGamepadMaxOpacity, kVirtualGamepadDefaultOpacity));
            }
        }
    }
    return [[VirtualGamepadMacroButton alloc] initWithId:macroId
                                                   label:label
                                                    mode:mode
                                             chordInputs:chordInputs
                                          modifierLeadMs:modifierLeadMs
                                                   steps:steps
                                         repeatWhileHeld:repeatWhileHeld
                                       hideSourceButtons:hideSourceButtons
                                                      cx:cx
                                                      cy:cy
                                                   scale:scale
                                                 opacity:opacity
                                                 visible:visible];
}

@end

#pragma mark - VirtualGamepadProfile

@implementation VirtualGamepadProfile

- (instancetype)initWithGlobalOpacity:(CGFloat)globalOpacity
                     presetIdentifier:(NSString *)presetIdentifier
                             elements:(NSDictionary<NSString *, VirtualGamepadElementLayout *> *)elements {
    return [self initWithGlobalOpacity:globalOpacity
                      presetIdentifier:presetIdentifier
                              elements:elements
                                macros:nil];
}

- (instancetype)initWithGlobalOpacity:(CGFloat)globalOpacity
                     presetIdentifier:(NSString *)presetIdentifier
                             elements:(NSDictionary<NSString *, VirtualGamepadElementLayout *> *)elements
                               macros:(nullable NSArray<VirtualGamepadMacroButton *> *)macros {
    self = [super init];
    if (self) {
        _globalOpacity = ClampFinite(globalOpacity, kVirtualGamepadMinOpacity, kVirtualGamepadMaxOpacity, kVirtualGamepadDefaultOpacity);
        _presetIdentifier = presetIdentifier.length > 0 ? [presetIdentifier copy] : @"default";
        _elements = [NSMutableDictionary dictionaryWithCapacity:elements.count];
        for (NSString *key in elements) {
            VirtualGamepadElementLayout *elem = elements[key];
            if ([elem isKindOfClass:VirtualGamepadElementLayout.class]) {
                _elements[key] = [elem copy];
            }
        }
        _macros = [NSMutableArray array];
        if ([macros isKindOfClass:NSArray.class]) {
            NSMutableSet<NSString *> *seenIds = [NSMutableSet set];
            for (id item in macros) {
                if (_macros.count >= kVirtualGamepadMaxMacrosPerProfile) {
                    break;
                }
                if ([item isKindOfClass:VirtualGamepadMacroButton.class]) {
                    VirtualGamepadMacroButton *copy = [(VirtualGamepadMacroButton *)item copy];
                    if (![seenIds containsObject:copy.macroId]) {
                        [seenIds addObject:copy.macroId];
                        [_macros addObject:copy];
                    }
                }
            }
        }
    }
    return self;
}

- (void)setGlobalOpacity:(CGFloat)globalOpacity {
    _globalOpacity = ClampFinite(globalOpacity, kVirtualGamepadMinOpacity, kVirtualGamepadMaxOpacity, kVirtualGamepadDefaultOpacity);
}

- (nullable VirtualGamepadElementLayout *)elementForKey:(NSString *)key {
    if (key.length == 0) return nil;
    return _elements[key];
}

- (void)setElement:(VirtualGamepadElementLayout *)element forKey:(NSString *)key {
    if (key.length == 0 || element == nil) return;
    _elements[key] = [element copy];
}

- (nullable VirtualGamepadMacroButton *)macroWithId:(NSString *)macroId {
    if (macroId.length == 0) return nil;
    for (VirtualGamepadMacroButton *macro in _macros) {
        if ([macro.macroId isEqualToString:macroId]) {
            return macro;
        }
    }
    return nil;
}

- (BOOL)addOrUpdateMacro:(VirtualGamepadMacroButton *)macro {
    if (macro == nil) return NO;
    for (NSUInteger i = 0; i < _macros.count; i++) {
        if ([_macros[i].macroId isEqualToString:macro.macroId]) {
            _macros[i] = [macro copy];
            return YES;
        }
    }
    if (_macros.count >= kVirtualGamepadMaxMacrosPerProfile) {
        return NO;
    }
    [_macros addObject:[macro copy]];
    return YES;
}

- (void)removeMacroWithId:(NSString *)macroId {
    if (macroId.length == 0) return;
    for (NSUInteger i = 0; i < _macros.count; i++) {
        if ([_macros[i].macroId isEqualToString:macroId]) {
            [_macros removeObjectAtIndex:i];
            return;
        }
    }
}

- (id)copyWithZone:(nullable NSZone *)zone {
    return [[VirtualGamepadProfile allocWithZone:zone] initWithGlobalOpacity:_globalOpacity
                                                            presetIdentifier:_presetIdentifier
                                                                    elements:_elements
                                                                      macros:_macros];
}

- (BOOL)isEqual:(id)object {
    if (self == object) return YES;
    if (![object isKindOfClass:VirtualGamepadProfile.class]) return NO;
    VirtualGamepadProfile *other = (VirtualGamepadProfile *)object;
    return Quantize3(_globalOpacity) == Quantize3(other->_globalOpacity) &&
        [_presetIdentifier isEqualToString:other->_presetIdentifier] &&
        [_elements isEqualToDictionary:other->_elements] &&
        [_macros isEqualToArray:other->_macros];
}

- (NSUInteger)hash {
    NSUInteger h = (NSUInteger)Quantize3(_globalOpacity);
    h = h * 31u + _presetIdentifier.hash;
    NSUInteger elementsHash = _elements.count;
    for (NSString *key in _elements) {
        elementsHash ^= (key.hash * 31u + _elements[key].hash);
    }
    h = h * 31u + elementsHash;
    h = h * 31u + _macros.hash;
    return h;
}

- (NSDictionary<NSString *, id> *)toJSONDictionary {
    NSMutableDictionary<NSString *, id> *elementsJSON = [NSMutableDictionary dictionaryWithCapacity:_elements.count];
    for (NSString *key in [VirtualGamepadLayout allElementKeys]) {
        VirtualGamepadElementLayout *elem = _elements[key];
        if (elem != nil) {
            elementsJSON[key] = [elem toJSONDictionary];
        }
    }
    NSMutableArray<NSDictionary<NSString *, id> *> *macrosJSON = [NSMutableArray arrayWithCapacity:_macros.count];
    for (VirtualGamepadMacroButton *macro in _macros) {
        [macrosJSON addObject:[macro toJSONDictionary]];
    }
    return @{
        @"globalOpacity": @(round(_globalOpacity * 1000.0) / 1000.0),
        @"preset": _presetIdentifier ?: @"custom",
        @"elements": elementsJSON,
        @"macros": macrosJSON,
    };
}

+ (instancetype)fromJSONDictionary:(nullable NSDictionary *)dict
                          fallback:(VirtualGamepadProfile *)fallback {
    if (![dict isKindOfClass:NSDictionary.class]) {
        return [fallback copy];
    }
    CGFloat globalOpacity = ParseFiniteFloat(dict[@"globalOpacity"],
                                             kVirtualGamepadMinOpacity,
                                             kVirtualGamepadMaxOpacity,
                                             fallback.globalOpacity);
    NSString *presetId = [dict[@"preset"] isKindOfClass:NSString.class] && ((NSString *)dict[@"preset"]).length > 0
        ? dict[@"preset"]
        : fallback.presetIdentifier;

    NSDictionary *rawElements = [dict[@"elements"] isKindOfClass:NSDictionary.class] ? dict[@"elements"] : nil;
    NSMutableDictionary<NSString *, VirtualGamepadElementLayout *> *parsed = [NSMutableDictionary dictionary];
    for (NSString *key in [VirtualGamepadLayout allElementKeys]) {
        VirtualGamepadElementLayout *fallbackElem = fallback.elements[key] ?: MakeElem(0.5, 0.5, 1.0, NO);
        NSDictionary *rawElem = [rawElements[key] isKindOfClass:NSDictionary.class] ? rawElements[key] : nil;
        parsed[key] = [VirtualGamepadElementLayout fromJSONDictionary:rawElem fallback:fallbackElem];
    }

    NSMutableArray<VirtualGamepadMacroButton *> *parsedMacros = [NSMutableArray array];
    if ([dict[@"macros"] isKindOfClass:NSArray.class]) {
        NSMutableSet<NSString *> *seenIds = [NSMutableSet set];
        for (id rawMacro in (NSArray *)dict[@"macros"]) {
            if (parsedMacros.count >= kVirtualGamepadMaxMacrosPerProfile) {
                break;
            }
            VirtualGamepadMacroButton *macro = [VirtualGamepadMacroButton fromJSONDictionary:rawMacro];
            if (macro != nil && ![seenIds containsObject:macro.macroId]) {
                [seenIds addObject:macro.macroId];
                [parsedMacros addObject:macro];
            }
        }
    }

    return [[VirtualGamepadProfile alloc] initWithGlobalOpacity:globalOpacity
                                               presetIdentifier:presetId
                                                       elements:parsed
                                                         macros:parsedMacros];
}

@end

#pragma mark - VirtualGamepadCustomPreset

@implementation VirtualGamepadCustomPreset

- (instancetype)initWithPresetId:(nullable NSString *)presetId
                            name:(NSString *)name
                landscapeProfile:(VirtualGamepadProfile *)landscapeProfile
                 portraitProfile:(VirtualGamepadProfile *)portraitProfile {
    self = [super init];
    if (self) {
        NSString *trimmedId = [presetId isKindOfClass:NSString.class]
            ? [presetId stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]
            : nil;
        _presetId = trimmedId.length > 0 ? [trimmedId copy] : GenerateCustomPresetId();
        _name = SanitizeCustomPresetName(name, YES);
        _landscapeProfile = landscapeProfile != nil
            ? [landscapeProfile copy]
            : [VirtualGamepadLayout presetProfile:VirtualGamepadPresetDefault forOrientation:VirtualGamepadOrientationLandscape];
        _portraitProfile = portraitProfile != nil
            ? [portraitProfile copy]
            : [VirtualGamepadLayout presetProfile:VirtualGamepadPresetDefault forOrientation:VirtualGamepadOrientationPortrait];
    }
    return self;
}

- (void)setPresetId:(NSString *)presetId {
    NSString *trimmed = [presetId isKindOfClass:NSString.class]
        ? [presetId stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]
        : nil;
    _presetId = trimmed.length > 0 ? [trimmed copy] : GenerateCustomPresetId();
}

- (void)setName:(NSString *)name {
    _name = SanitizeCustomPresetName(name, YES);
}

- (void)setLandscapeProfile:(VirtualGamepadProfile *)landscapeProfile {
    if (landscapeProfile != nil) {
        _landscapeProfile = [landscapeProfile copy];
    }
}

- (void)setPortraitProfile:(VirtualGamepadProfile *)portraitProfile {
    if (portraitProfile != nil) {
        _portraitProfile = [portraitProfile copy];
    }
}

- (id)copyWithZone:(nullable NSZone *)zone {
    return [[VirtualGamepadCustomPreset allocWithZone:zone] initWithPresetId:_presetId
                                                                        name:_name
                                                            landscapeProfile:_landscapeProfile
                                                             portraitProfile:_portraitProfile];
}

- (BOOL)isEqual:(id)object {
    if (self == object) return YES;
    if (![object isKindOfClass:VirtualGamepadCustomPreset.class]) return NO;
    VirtualGamepadCustomPreset *other = (VirtualGamepadCustomPreset *)object;
    return [_presetId isEqualToString:other->_presetId] &&
        [_name isEqualToString:other->_name] &&
        [_landscapeProfile isEqual:other->_landscapeProfile] &&
        [_portraitProfile isEqual:other->_portraitProfile];
}

- (NSUInteger)hash {
    NSUInteger h = _presetId.hash;
    h = h * 31u + _name.hash;
    h = h * 31u + _landscapeProfile.hash;
    h = h * 31u + _portraitProfile.hash;
    return h;
}

- (NSDictionary<NSString *, id> *)toJSONDictionary {
    return @{
        @"id": _presetId,
        @"name": _name,
        @"landscape": [_landscapeProfile toJSONDictionary],
        @"portrait": [_portraitProfile toJSONDictionary],
    };
}

+ (nullable instancetype)fromJSONDictionary:(nullable NSDictionary *)dict
                          fallbackLandscape:(VirtualGamepadProfile *)fallbackLandscape
                           fallbackPortrait:(VirtualGamepadProfile *)fallbackPortrait {
    if (![dict isKindOfClass:NSDictionary.class]) {
        return nil;
    }
    NSString *presetId = [dict[@"id"] isKindOfClass:NSString.class] ? dict[@"id"] : nil;
    NSString *name = [dict[@"name"] isKindOfClass:NSString.class] ? dict[@"name"] : @"Preset";
    VirtualGamepadProfile *landscape = [VirtualGamepadProfile fromJSONDictionary:dict[@"landscape"]
                                                                        fallback:fallbackLandscape];
    VirtualGamepadProfile *portrait = [VirtualGamepadProfile fromJSONDictionary:dict[@"portrait"]
                                                                       fallback:fallbackPortrait];
    return [[VirtualGamepadCustomPreset alloc] initWithPresetId:presetId
                                                           name:name
                                               landscapeProfile:landscape
                                                portraitProfile:portrait];
}

+ (nullable NSData *)exportDataFromPresetName:(NSString *)name
                                    landscape:(VirtualGamepadProfile *)landscape
                                     portrait:(VirtualGamepadProfile *)portrait {
    NSString *safeName = SanitizeCustomPresetName(name, YES);
    VirtualGamepadProfile *land = landscape != nil
        ? landscape
        : [VirtualGamepadLayout presetProfile:VirtualGamepadPresetDefault forOrientation:VirtualGamepadOrientationLandscape];
    VirtualGamepadProfile *port = portrait != nil
        ? portrait
        : [VirtualGamepadLayout presetProfile:VirtualGamepadPresetDefault forOrientation:VirtualGamepadOrientationPortrait];

    NSISO8601DateFormatter *formatter = [[NSISO8601DateFormatter alloc] init];
    formatter.timeZone = [NSTimeZone timeZoneWithAbbreviation:@"UTC"];
    formatter.formatOptions = NSISO8601DateFormatWithInternetDateTime;
    NSString *exportedAt = [formatter stringFromDate:[NSDate date]] ?: @"1970-01-01T00:00:00Z";

    NSDictionary<NSString *, id> *envelope = @{
        @"format": kVirtualGamepadPresetFileFormat,
        @"version": @(kVirtualGamepadPresetFileVersion),
        @"name": safeName,
        @"exportedAt": exportedAt,
        @"landscape": [land toJSONDictionary],
        @"portrait": [port toJSONDictionary],
    };

    NSError *jsonError = nil;
    NSData *data = [NSJSONSerialization dataWithJSONObject:envelope
                                                   options:(NSJSONWritingPrettyPrinted | NSJSONWritingSortedKeys)
                                                     error:&jsonError];
    if (jsonError != nil || data == nil || data.length > kVirtualGamepadPresetFileMaxBytes) {
        return nil;
    }
    return data;
}

+ (nullable instancetype)importFromJSONData:(nullable NSData *)data
                                      error:(NSError * _Nullable * _Nullable)error {
    if (data == nil || data.length == 0) {
        if (error != NULL) {
            *error = MakePresetImportError(VirtualGamepadPresetErrorInvalidJSON, @"Preset file is empty or unreadable.");
        }
        return nil;
    }
    if (data.length > kVirtualGamepadPresetFileMaxBytes) {
        if (error != NULL) {
            *error = MakePresetImportError(VirtualGamepadPresetErrorFileTooLarge, @"Preset file exceeds the 256 KiB size limit.");
        }
        return nil;
    }

    NSError *jsonError = nil;
    id parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:&jsonError];
    if (jsonError != nil || ![parsed isKindOfClass:NSDictionary.class]) {
        if (error != NULL) {
            *error = MakePresetImportError(VirtualGamepadPresetErrorInvalidJSON, @"Preset file is not valid JSON.");
        }
        return nil;
    }
    NSDictionary *dict = (NSDictionary *)parsed;

    id rawFormat = dict[@"format"];
    if (![rawFormat isKindOfClass:NSString.class] ||
        ![(NSString *)rawFormat isEqualToString:kVirtualGamepadPresetFileFormat]) {
        if (error != NULL) {
            *error = MakePresetImportError(VirtualGamepadPresetErrorInvalidFormat, @"Unsupported file format. Expected a SideLantern .slgamepad preset.");
        }
        return nil;
    }

    id rawVersion = dict[@"version"];
    BOOL validVersion = NO;
    if ([rawVersion isKindOfClass:NSNumber.class] &&
        CFGetTypeID((__bridge CFTypeRef)rawVersion) != CFBooleanGetTypeID()) {
        double v = [(NSNumber *)rawVersion doubleValue];
        if (isfinite(v) && floor(v) == v && v >= 1.0 && v <= (double)kVirtualGamepadPresetFileVersion) {
            validVersion = YES;
        }
    }
    if (!validVersion) {
        if (error != NULL) {
            *error = MakePresetImportError(VirtualGamepadPresetErrorUnsupportedVersion, @"Unsupported preset file version.");
        }
        return nil;
    }

    NSDictionary *landscapeDict = [dict[@"landscape"] isKindOfClass:NSDictionary.class] ? dict[@"landscape"] : nil;
    NSDictionary *portraitDict = [dict[@"portrait"] isKindOfClass:NSDictionary.class] ? dict[@"portrait"] : nil;
    if (landscapeDict == nil && portraitDict == nil) {
        if (error != NULL) {
            *error = MakePresetImportError(VirtualGamepadPresetErrorMissingProfiles, @"Preset file does not contain a landscape or portrait layout.");
        }
        return nil;
    }

    VirtualGamepadProfile *fallbackLand = [VirtualGamepadLayout presetProfile:VirtualGamepadPresetDefault
                                                               forOrientation:VirtualGamepadOrientationLandscape];
    VirtualGamepadProfile *fallbackPort = [VirtualGamepadLayout presetProfile:VirtualGamepadPresetDefault
                                                               forOrientation:VirtualGamepadOrientationPortrait];
    VirtualGamepadProfile *landscape = landscapeDict != nil
        ? [VirtualGamepadProfile fromJSONDictionary:landscapeDict fallback:fallbackLand]
        : fallbackLand;
    VirtualGamepadProfile *portrait = portraitDict != nil
        ? [VirtualGamepadProfile fromJSONDictionary:portraitDict fallback:fallbackPort]
        : fallbackPort;

    NSString *rawName = [dict[@"name"] isKindOfClass:NSString.class] ? dict[@"name"] : @"Preset";
    return [[VirtualGamepadCustomPreset alloc] initWithPresetId:nil
                                                           name:rawName
                                               landscapeProfile:landscape
                                                portraitProfile:portrait];
}

+ (NSString *)sanitizedFilenameForPresetName:(NSString *)name {
    NSString *safeName = SanitizeCustomPresetName(name, YES);
    NSCharacterSet *illegal = [NSCharacterSet characterSetWithCharactersInString:@"/\\:*?\"<>|\r\n\t"];
    NSMutableString *cleaned = [NSMutableString stringWithCapacity:safeName.length];
    for (NSUInteger i = 0; i < safeName.length; i++) {
        unichar ch = [safeName characterAtIndex:i];
        if ([illegal characterIsMember:ch] || ch < 0x20) {
            [cleaned appendString:@"_"];
        } else {
            [cleaned appendFormat:@"%C", ch];
        }
    }
    NSCharacterSet *trimSet = [NSCharacterSet characterSetWithCharactersInString:@" ."];
    NSString *trimmed = [cleaned stringByTrimmingCharactersInSet:trimSet];
    if (trimmed.length == 0) {
        trimmed = @"SideLantern-Preset";
    }
    return [trimmed stringByAppendingString:@".slgamepad"];
}

@end

#pragma mark - VirtualGamepadLayout

@implementation VirtualGamepadLayout

+ (NSArray<NSString *> *)allElementKeys {
    static NSArray<NSString *> *keys = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        keys = @[
            kVirtualGamepadElementDpad,
            kVirtualGamepadElementA,
            kVirtualGamepadElementB,
            kVirtualGamepadElementX,
            kVirtualGamepadElementY,
            kVirtualGamepadElementLS,
            kVirtualGamepadElementRS,
            kVirtualGamepadElementL1,
            kVirtualGamepadElementR1,
            kVirtualGamepadElementL2,
            kVirtualGamepadElementR2,
            kVirtualGamepadElementL3,
            kVirtualGamepadElementR3,
            kVirtualGamepadElementStart,
            kVirtualGamepadElementSelect,
            kVirtualGamepadElementGuide,
        ];
    });
    return keys;
}

+ (NSArray<NSString *> *)abxyElementKeys {
    static NSArray<NSString *> *keys = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        keys = @[
            kVirtualGamepadElementA,
            kVirtualGamepadElementB,
            kVirtualGamepadElementX,
            kVirtualGamepadElementY,
        ];
    });
    return keys;
}

+ (NSArray<NSString *> *)allCanonicalTokens {
    static NSArray<NSString *> *tokens = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        tokens = @[
            kVirtualGamepadTokenA,
            kVirtualGamepadTokenB,
            kVirtualGamepadTokenX,
            kVirtualGamepadTokenY,
            kVirtualGamepadTokenL1,
            kVirtualGamepadTokenR1,
            kVirtualGamepadTokenL2,
            kVirtualGamepadTokenR2,
            kVirtualGamepadTokenL3,
            kVirtualGamepadTokenR3,
            kVirtualGamepadTokenDpadUp,
            kVirtualGamepadTokenDpadDown,
            kVirtualGamepadTokenDpadLeft,
            kVirtualGamepadTokenDpadRight,
            kVirtualGamepadTokenStart,
            kVirtualGamepadTokenSelect,
            kVirtualGamepadTokenGuide,
        ];
    });
    return tokens;
}

+ (NSSet<NSString *> *)canonicalTokenSet {
    static NSSet<NSString *> *set = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        set = [NSSet setWithArray:[self allCanonicalTokens]];
    });
    return set;
}

+ (BOOL)isValidCanonicalToken:(NSString *)token {
    if (![token isKindOfClass:NSString.class] || token.length == 0) {
        return NO;
    }
    return [[self canonicalTokenSet] containsObject:token];
}

+ (BOOL)isModifierToken:(NSString *)token {
    if (![token isKindOfClass:NSString.class]) {
        return NO;
    }
    return [token isEqualToString:kVirtualGamepadTokenL1] ||
        [token isEqualToString:kVirtualGamepadTokenR1] ||
        [token isEqualToString:kVirtualGamepadTokenL2] ||
        [token isEqualToString:kVirtualGamepadTokenR2];
}

+ (NSString *)displayNameForToken:(NSString *)token swapABXY:(BOOL)swapABXY {
    if (![token isKindOfClass:NSString.class]) {
        return @"";
    }
    if ([token isEqualToString:kVirtualGamepadTokenA]) return swapABXY ? @"B" : @"A";
    if ([token isEqualToString:kVirtualGamepadTokenB]) return swapABXY ? @"A" : @"B";
    if ([token isEqualToString:kVirtualGamepadTokenX]) return swapABXY ? @"Y" : @"X";
    if ([token isEqualToString:kVirtualGamepadTokenY]) return swapABXY ? @"X" : @"Y";
    if ([token isEqualToString:kVirtualGamepadTokenL1]) return @"LB";
    if ([token isEqualToString:kVirtualGamepadTokenR1]) return @"RB";
    if ([token isEqualToString:kVirtualGamepadTokenL2]) return @"LT";
    if ([token isEqualToString:kVirtualGamepadTokenR2]) return @"RT";
    if ([token isEqualToString:kVirtualGamepadTokenL3]) return @"L3";
    if ([token isEqualToString:kVirtualGamepadTokenR3]) return @"R3";
    if ([token isEqualToString:kVirtualGamepadTokenStart]) return @"Start";
    if ([token isEqualToString:kVirtualGamepadTokenSelect]) return @"Select";
    if ([token isEqualToString:kVirtualGamepadTokenGuide]) return @"Guide";
    if ([token isEqualToString:kVirtualGamepadTokenDpadUp]) return @"↑";
    if ([token isEqualToString:kVirtualGamepadTokenDpadDown]) return @"↓";
    if ([token isEqualToString:kVirtualGamepadTokenDpadLeft]) return @"←";
    if ([token isEqualToString:kVirtualGamepadTokenDpadRight]) return @"→";
    return token.uppercaseString;
}

+ (nullable NSString *)layoutElementKeyForToken:(NSString *)token {
    if (![self isValidCanonicalToken:token]) {
        return nil;
    }
    if ([token isEqualToString:kVirtualGamepadTokenDpadUp] ||
        [token isEqualToString:kVirtualGamepadTokenDpadDown] ||
        [token isEqualToString:kVirtualGamepadTokenDpadLeft] ||
        [token isEqualToString:kVirtualGamepadTokenDpadRight]) {
        return kVirtualGamepadElementDpad;
    }
    return token;
}

+ (void)hideSourceElementsForMacro:(VirtualGamepadMacroButton *)macro
                         inProfile:(VirtualGamepadProfile *)profile {
    if (macro == nil || profile == nil) {
        return;
    }
    NSSet<NSString *> *tokens = [macro referencedCanonicalTokens];
    for (NSString *token in tokens) {
        NSString *elementKey = [self layoutElementKeyForToken:token];
        if (elementKey.length == 0) {
            continue;
        }
        VirtualGamepadElementLayout *elem = [profile elementForKey:elementKey];
        if (elem != nil) {
            elem.visible = NO;
        }
    }
}

+ (NSString *)presetIdentifierForPreset:(VirtualGamepadPreset)preset {
    switch (preset) {
        case VirtualGamepadPresetDefault:   return @"default";
        case VirtualGamepadPresetCompact:   return @"compact";
        case VirtualGamepadPresetFPSAction: return @"fps_action";
        case VirtualGamepadPresetMinimal:   return @"minimal";
    }
    return @"default";
}

+ (VirtualGamepadOrientation)orientationForSize:(CGSize)size {
    if (size.width <= 0.0 || size.height <= 0.0) {
        return VirtualGamepadOrientationLandscape;
    }
    return (size.width >= size.height) ? VirtualGamepadOrientationLandscape : VirtualGamepadOrientationPortrait;
}

+ (VirtualGamepadProfile *)landscapePreset:(VirtualGamepadPreset)preset {
    switch (preset) {
        case VirtualGamepadPresetDefault: {
            return [[VirtualGamepadProfile alloc] initWithGlobalOpacity:kVirtualGamepadDefaultOpacity
                                                       presetIdentifier:@"default"
                                                               elements:@{
                kVirtualGamepadElementDpad:   MakeElem(0.13, 0.58, 1.0, YES),
                kVirtualGamepadElementA:      MakeElem(0.87, 0.70, 1.0, YES),
                kVirtualGamepadElementB:      MakeElem(0.94, 0.58, 1.0, YES),
                kVirtualGamepadElementX:      MakeElem(0.80, 0.58, 1.0, YES),
                kVirtualGamepadElementY:      MakeElem(0.87, 0.46, 1.0, YES),
                kVirtualGamepadElementLS:     MakeElem(0.30, 0.76, 1.0, YES),
                kVirtualGamepadElementRS:     MakeElem(0.70, 0.76, 1.0, YES),
                kVirtualGamepadElementL1:     MakeElem(0.10, 0.29, 1.0, YES),
                kVirtualGamepadElementR1:     MakeElem(0.90, 0.29, 1.0, YES),
                kVirtualGamepadElementL2:     MakeElem(0.10, 0.12, 1.0, YES),
                kVirtualGamepadElementR2:     MakeElem(0.90, 0.12, 1.0, YES),
                kVirtualGamepadElementL3:     MakeElem(0.24, 0.38, 1.0, NO),
                kVirtualGamepadElementR3:     MakeElem(0.76, 0.38, 1.0, NO),
                kVirtualGamepadElementSelect: MakeElem(0.42, 0.92, 1.0, YES),
                kVirtualGamepadElementStart:  MakeElem(0.58, 0.92, 1.0, YES),
                kVirtualGamepadElementGuide:  MakeElem(0.50, 0.76, 1.0, NO),
            }];
        }
        case VirtualGamepadPresetCompact: {
            return [[VirtualGamepadProfile alloc] initWithGlobalOpacity:0.72
                                                       presetIdentifier:@"compact"
                                                               elements:@{
                kVirtualGamepadElementDpad:   MakeElem(0.11, 0.65, 0.84, YES),
                kVirtualGamepadElementA:      MakeElem(0.89, 0.76, 0.84, YES),
                kVirtualGamepadElementB:      MakeElem(0.95, 0.65, 0.84, YES),
                kVirtualGamepadElementX:      MakeElem(0.83, 0.65, 0.84, YES),
                kVirtualGamepadElementY:      MakeElem(0.89, 0.54, 0.84, YES),
                kVirtualGamepadElementLS:     MakeElem(0.27, 0.81, 0.84, YES),
                kVirtualGamepadElementRS:     MakeElem(0.73, 0.81, 0.84, YES),
                kVirtualGamepadElementL1:     MakeElem(0.08, 0.38, 0.84, YES),
                kVirtualGamepadElementR1:     MakeElem(0.92, 0.38, 0.84, YES),
                kVirtualGamepadElementL2:     MakeElem(0.08, 0.21, 0.84, YES),
                kVirtualGamepadElementR2:     MakeElem(0.92, 0.21, 0.84, YES),
                kVirtualGamepadElementL3:     MakeElem(0.24, 0.50, 0.84, NO),
                kVirtualGamepadElementR3:     MakeElem(0.76, 0.50, 0.84, NO),
                kVirtualGamepadElementSelect: MakeElem(0.43, 0.93, 0.85, YES),
                kVirtualGamepadElementStart:  MakeElem(0.57, 0.93, 0.85, YES),
                kVirtualGamepadElementGuide:  MakeElem(0.50, 0.80, 0.84, NO),
            }];
        }
        case VirtualGamepadPresetFPSAction: {
            return [[VirtualGamepadProfile alloc] initWithGlobalOpacity:0.80
                                                       presetIdentifier:@"fps_action"
                                                               elements:@{
                kVirtualGamepadElementDpad:   MakeElem(0.11, 0.48, 0.86, YES),
                kVirtualGamepadElementA:      MakeElem(0.89, 0.62, 0.95, YES),
                kVirtualGamepadElementB:      MakeElem(0.955, 0.50, 0.95, YES),
                kVirtualGamepadElementX:      MakeElem(0.825, 0.50, 0.95, YES),
                kVirtualGamepadElementY:      MakeElem(0.89, 0.38, 0.95, YES),
                kVirtualGamepadElementLS:     MakeElem(0.23, 0.78, 1.15, YES),
                kVirtualGamepadElementRS:     MakeElem(0.77, 0.78, 1.18, YES),
                kVirtualGamepadElementL1:     MakeElem(0.22, 0.16, 1.08, YES),
                kVirtualGamepadElementR1:     MakeElem(0.78, 0.16, 1.08, YES),
                kVirtualGamepadElementL2:     MakeElem(0.09, 0.17, 1.12, YES),
                kVirtualGamepadElementR2:     MakeElem(0.91, 0.17, 1.12, YES),
                kVirtualGamepadElementL3:     MakeElem(0.38, 0.77, 0.92, YES),
                kVirtualGamepadElementR3:     MakeElem(0.62, 0.77, 0.92, YES),
                kVirtualGamepadElementSelect: MakeElem(0.43, 0.93, 0.88, YES),
                kVirtualGamepadElementStart:  MakeElem(0.57, 0.93, 0.88, YES),
                kVirtualGamepadElementGuide:  MakeElem(0.50, 0.77, 0.85, NO),
            }];
        }
        case VirtualGamepadPresetMinimal: {
            return [[VirtualGamepadProfile alloc] initWithGlobalOpacity:0.75
                                                       presetIdentifier:@"minimal"
                                                               elements:@{
                kVirtualGamepadElementDpad:   MakeElem(0.13, 0.58, 1.0, NO),
                kVirtualGamepadElementA:      MakeElem(0.87, 0.70, 1.0, NO),
                kVirtualGamepadElementB:      MakeElem(0.94, 0.58, 1.0, NO),
                kVirtualGamepadElementX:      MakeElem(0.80, 0.58, 1.0, NO),
                kVirtualGamepadElementY:      MakeElem(0.87, 0.46, 1.0, NO),
                kVirtualGamepadElementLS:     MakeElem(0.30, 0.76, 1.0, NO),
                kVirtualGamepadElementRS:     MakeElem(0.70, 0.76, 1.0, NO),
                kVirtualGamepadElementL1:     MakeElem(0.10, 0.29, 1.0, NO),
                kVirtualGamepadElementR1:     MakeElem(0.90, 0.29, 1.0, NO),
                kVirtualGamepadElementL2:     MakeElem(0.10, 0.12, 1.0, NO),
                kVirtualGamepadElementR2:     MakeElem(0.90, 0.12, 1.0, NO),
                kVirtualGamepadElementL3:     MakeElem(0.20, 0.86, 1.05, YES),
                kVirtualGamepadElementR3:     MakeElem(0.80, 0.86, 1.05, YES),
                kVirtualGamepadElementSelect: MakeElem(0.37, 0.90, 1.0, YES),
                kVirtualGamepadElementStart:  MakeElem(0.63, 0.90, 1.0, YES),
                kVirtualGamepadElementGuide:  MakeElem(0.50, 0.90, 0.95, YES),
            }];
        }
    }
    return [self landscapePreset:VirtualGamepadPresetDefault];
}

+ (VirtualGamepadProfile *)portraitPreset:(VirtualGamepadPreset)preset {
    switch (preset) {
        case VirtualGamepadPresetDefault: {
            return [[VirtualGamepadProfile alloc] initWithGlobalOpacity:kVirtualGamepadDefaultOpacity
                                                       presetIdentifier:@"default"
                                                               elements:@{
                kVirtualGamepadElementDpad:   MakeElem(0.20, 0.75, 0.92, YES),
                kVirtualGamepadElementA:      MakeElem(0.80, 0.82, 0.92, YES),
                kVirtualGamepadElementB:      MakeElem(0.925, 0.75, 0.92, YES),
                kVirtualGamepadElementX:      MakeElem(0.675, 0.75, 0.92, YES),
                kVirtualGamepadElementY:      MakeElem(0.80, 0.68, 0.92, YES),
                kVirtualGamepadElementLS:     MakeElem(0.30, 0.92, 0.90, YES),
                kVirtualGamepadElementRS:     MakeElem(0.70, 0.92, 0.90, YES),
                kVirtualGamepadElementL1:     MakeElem(0.12, 0.60, 0.92, YES),
                kVirtualGamepadElementR1:     MakeElem(0.88, 0.60, 0.92, YES),
                kVirtualGamepadElementL2:     MakeElem(0.12, 0.51, 0.92, YES),
                kVirtualGamepadElementR2:     MakeElem(0.88, 0.51, 0.92, YES),
                kVirtualGamepadElementL3:     MakeElem(0.09, 0.92, 0.85, NO),
                kVirtualGamepadElementR3:     MakeElem(0.91, 0.92, 0.85, NO),
                kVirtualGamepadElementSelect: MakeElem(0.37, 0.53, 0.90, YES),
                kVirtualGamepadElementStart:  MakeElem(0.63, 0.53, 0.90, YES),
                kVirtualGamepadElementGuide:  MakeElem(0.50, 0.61, 0.85, NO),
            }];
        }
        case VirtualGamepadPresetCompact: {
            return [[VirtualGamepadProfile alloc] initWithGlobalOpacity:0.72
                                                       presetIdentifier:@"compact"
                                                               elements:@{
                kVirtualGamepadElementDpad:   MakeElem(0.18, 0.78, 0.82, YES),
                kVirtualGamepadElementA:      MakeElem(0.82, 0.84, 0.82, YES),
                kVirtualGamepadElementB:      MakeElem(0.93, 0.78, 0.82, YES),
                kVirtualGamepadElementX:      MakeElem(0.71, 0.78, 0.82, YES),
                kVirtualGamepadElementY:      MakeElem(0.82, 0.72, 0.82, YES),
                kVirtualGamepadElementLS:     MakeElem(0.31, 0.93, 0.82, YES),
                kVirtualGamepadElementRS:     MakeElem(0.69, 0.93, 0.82, YES),
                kVirtualGamepadElementL1:     MakeElem(0.11, 0.64, 0.82, YES),
                kVirtualGamepadElementR1:     MakeElem(0.89, 0.64, 0.82, YES),
                kVirtualGamepadElementL2:     MakeElem(0.11, 0.55, 0.82, YES),
                kVirtualGamepadElementR2:     MakeElem(0.89, 0.55, 0.82, YES),
                kVirtualGamepadElementL3:     MakeElem(0.09, 0.93, 0.80, NO),
                kVirtualGamepadElementR3:     MakeElem(0.91, 0.93, 0.80, NO),
                kVirtualGamepadElementSelect: MakeElem(0.37, 0.57, 0.82, YES),
                kVirtualGamepadElementStart:  MakeElem(0.63, 0.57, 0.82, YES),
                kVirtualGamepadElementGuide:  MakeElem(0.50, 0.64, 0.80, NO),
            }];
        }
        case VirtualGamepadPresetFPSAction: {
            return [[VirtualGamepadProfile alloc] initWithGlobalOpacity:0.80
                                                       presetIdentifier:@"fps_action"
                                                               elements:@{
                kVirtualGamepadElementDpad:   MakeElem(0.16, 0.71, 0.82, YES),
                kVirtualGamepadElementA:      MakeElem(0.82, 0.77, 0.84, YES),
                kVirtualGamepadElementB:      MakeElem(0.935, 0.71, 0.84, YES),
                kVirtualGamepadElementX:      MakeElem(0.705, 0.71, 0.84, YES),
                kVirtualGamepadElementY:      MakeElem(0.82, 0.65, 0.84, YES),
                kVirtualGamepadElementLS:     MakeElem(0.24, 0.90, 1.08, YES),
                kVirtualGamepadElementRS:     MakeElem(0.76, 0.90, 1.10, YES),
                kVirtualGamepadElementL1:     MakeElem(0.27, 0.54, 1.00, YES),
                kVirtualGamepadElementR1:     MakeElem(0.73, 0.54, 1.00, YES),
                kVirtualGamepadElementL2:     MakeElem(0.11, 0.54, 1.05, YES),
                kVirtualGamepadElementR2:     MakeElem(0.89, 0.54, 1.05, YES),
                kVirtualGamepadElementL3:     MakeElem(0.43, 0.79, 0.82, YES),
                kVirtualGamepadElementR3:     MakeElem(0.57, 0.79, 0.82, YES),
                kVirtualGamepadElementSelect: MakeElem(0.39, 0.62, 0.82, YES),
                kVirtualGamepadElementStart:  MakeElem(0.61, 0.62, 0.82, YES),
                kVirtualGamepadElementGuide:  MakeElem(0.50, 0.70, 0.80, NO),
            }];
        }
        case VirtualGamepadPresetMinimal: {
            return [[VirtualGamepadProfile alloc] initWithGlobalOpacity:0.75
                                                       presetIdentifier:@"minimal"
                                                               elements:@{
                kVirtualGamepadElementDpad:   MakeElem(0.20, 0.75, 0.92, NO),
                kVirtualGamepadElementA:      MakeElem(0.80, 0.82, 0.92, NO),
                kVirtualGamepadElementB:      MakeElem(0.925, 0.75, 0.92, NO),
                kVirtualGamepadElementX:      MakeElem(0.675, 0.75, 0.92, NO),
                kVirtualGamepadElementY:      MakeElem(0.80, 0.68, 0.92, NO),
                kVirtualGamepadElementLS:     MakeElem(0.30, 0.92, 0.90, NO),
                kVirtualGamepadElementRS:     MakeElem(0.70, 0.92, 0.90, NO),
                kVirtualGamepadElementL1:     MakeElem(0.12, 0.60, 0.92, NO),
                kVirtualGamepadElementR1:     MakeElem(0.88, 0.60, 0.92, NO),
                kVirtualGamepadElementL2:     MakeElem(0.12, 0.51, 0.92, NO),
                kVirtualGamepadElementR2:     MakeElem(0.88, 0.51, 0.92, NO),
                kVirtualGamepadElementL3:     MakeElem(0.20, 0.85, 0.95, YES),
                kVirtualGamepadElementR3:     MakeElem(0.80, 0.85, 0.95, YES),
                kVirtualGamepadElementSelect: MakeElem(0.31, 0.95, 0.92, YES),
                kVirtualGamepadElementStart:  MakeElem(0.69, 0.95, 0.92, YES),
                kVirtualGamepadElementGuide:  MakeElem(0.50, 0.92, 0.90, YES),
            }];
        }
    }
    return [self portraitPreset:VirtualGamepadPresetDefault];
}

+ (VirtualGamepadProfile *)presetProfile:(VirtualGamepadPreset)preset
                          forOrientation:(VirtualGamepadOrientation)orientation {
    if (orientation == VirtualGamepadOrientationPortrait) {
        return [self portraitPreset:preset];
    }
    return [self landscapePreset:preset];
}

+ (instancetype)defaultLayout {
    VirtualGamepadLayout *layout = [[VirtualGamepadLayout alloc] init];
    return layout;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _version = kVirtualGamepadLayoutSchemaVersion;
        _landscapeProfile = [VirtualGamepadLayout presetProfile:VirtualGamepadPresetDefault
                                                 forOrientation:VirtualGamepadOrientationLandscape];
        _portraitProfile = [VirtualGamepadLayout presetProfile:VirtualGamepadPresetDefault
                                                forOrientation:VirtualGamepadOrientationPortrait];
        _customPresets = [NSMutableArray array];
        _activeCustomPresetId = nil;
    }
    return self;
}

- (VirtualGamepadProfile *)profileForOrientation:(VirtualGamepadOrientation)orientation {
    return (orientation == VirtualGamepadOrientationPortrait) ? _portraitProfile : _landscapeProfile;
}

- (void)setProfile:(VirtualGamepadProfile *)profile forOrientation:(VirtualGamepadOrientation)orientation {
    if (profile == nil) return;
    if (orientation == VirtualGamepadOrientationPortrait) {
        _portraitProfile = [profile copy];
    } else {
        _landscapeProfile = [profile copy];
    }
}

- (void)applyPreset:(VirtualGamepadPreset)preset forOrientation:(VirtualGamepadOrientation)orientation {
    VirtualGamepadProfile *existing = [self profileForOrientation:orientation];
    VirtualGamepadProfile *profile = [VirtualGamepadLayout presetProfile:preset forOrientation:orientation];
    if (existing != nil && existing.macros.count > 0) {
        for (VirtualGamepadMacroButton *macro in existing.macros) {
            [profile addOrUpdateMacro:macro];
        }
    }
    [self setProfile:profile forOrientation:orientation];
    _activeCustomPresetId = nil;
}

- (void)resetProfileForOrientation:(VirtualGamepadOrientation)orientation {
    VirtualGamepadProfile *profile = [VirtualGamepadLayout presetProfile:VirtualGamepadPresetDefault
                                                          forOrientation:orientation];
    [self setProfile:profile forOrientation:orientation];
    _activeCustomPresetId = nil;
}

#pragma mark - Custom Named Presets

- (nullable VirtualGamepadCustomPreset *)customPresetWithId:(NSString *)presetId {
    if (presetId.length == 0) return nil;
    for (VirtualGamepadCustomPreset *preset in _customPresets) {
        if ([preset.presetId isEqualToString:presetId]) {
            return preset;
        }
    }
    return nil;
}

- (nullable VirtualGamepadCustomPreset *)activeCustomPreset {
    if (_activeCustomPresetId.length == 0) return nil;
    return [self customPresetWithId:_activeCustomPresetId];
}

- (nullable VirtualGamepadCustomPreset *)saveCurrentAsCustomPresetNamed:(NSString *)name {
    NSString *sanitizedName = SanitizeCustomPresetName(name, NO);
    if (sanitizedName == nil) {
        return nil;
    }
    for (NSUInteger i = 0; i < _customPresets.count; i++) {
        VirtualGamepadCustomPreset *existing = _customPresets[i];
        if ([existing.name isEqualToString:sanitizedName]) {
            VirtualGamepadCustomPreset *updated = [[VirtualGamepadCustomPreset alloc] initWithPresetId:existing.presetId
                                                                                                  name:sanitizedName
                                                                                      landscapeProfile:_landscapeProfile
                                                                                       portraitProfile:_portraitProfile];
            _customPresets[i] = updated;
            _activeCustomPresetId = [updated.presetId copy];
            return updated;
        }
    }
    if (_customPresets.count >= kVirtualGamepadMaxCustomPresets) {
        return nil;
    }
    NSString *newId = GenerateCustomPresetId();
    while ([self customPresetWithId:newId] != nil) {
        newId = GenerateCustomPresetId();
    }
    VirtualGamepadCustomPreset *created = [[VirtualGamepadCustomPreset alloc] initWithPresetId:newId
                                                                                          name:sanitizedName
                                                                              landscapeProfile:_landscapeProfile
                                                                               portraitProfile:_portraitProfile];
    [_customPresets addObject:created];
    _activeCustomPresetId = [created.presetId copy];
    return created;
}

- (BOOL)updateActiveCustomPreset {
    if (_activeCustomPresetId.length == 0) return NO;
    for (NSUInteger i = 0; i < _customPresets.count; i++) {
        VirtualGamepadCustomPreset *existing = _customPresets[i];
        if ([existing.presetId isEqualToString:_activeCustomPresetId]) {
            VirtualGamepadCustomPreset *updated = [[VirtualGamepadCustomPreset alloc] initWithPresetId:existing.presetId
                                                                                                  name:existing.name
                                                                                      landscapeProfile:_landscapeProfile
                                                                                       portraitProfile:_portraitProfile];
            _customPresets[i] = updated;
            return YES;
        }
    }
    return NO;
}

- (BOOL)applyCustomPresetWithId:(NSString *)presetId {
    VirtualGamepadCustomPreset *preset = [self customPresetWithId:presetId];
    if (preset == nil) return NO;
    _landscapeProfile = [preset.landscapeProfile copy];
    _portraitProfile = [preset.portraitProfile copy];
    _activeCustomPresetId = [preset.presetId copy];
    return YES;
}

- (BOOL)deleteCustomPresetWithId:(NSString *)presetId {
    if (presetId.length == 0) return NO;
    for (NSUInteger i = 0; i < _customPresets.count; i++) {
        if ([_customPresets[i].presetId isEqualToString:presetId]) {
            [_customPresets removeObjectAtIndex:i];
            if ([_activeCustomPresetId isEqualToString:presetId]) {
                _activeCustomPresetId = nil;
            }
            return YES;
        }
    }
    return NO;
}

- (NSString *)deduplicatedCustomPresetNameForBaseName:(NSString *)baseName {
    NSString *sanitized = SanitizeCustomPresetName(baseName, YES);
    NSMutableSet<NSString *> *existingNames = [NSMutableSet setWithCapacity:_customPresets.count];
    for (VirtualGamepadCustomPreset *existing in _customPresets) {
        [existingNames addObject:existing.name];
    }
    if (![existingNames containsObject:sanitized]) {
        return sanitized;
    }
    for (NSUInteger n = 2; n < 10000; n++) {
        NSString *suffix = [NSString stringWithFormat:@" (%lu)", (unsigned long)n];
        NSUInteger suffixLen = ComposedCharacterCount(suffix);
        NSUInteger maxBaseLen = (kVirtualGamepadMaxCustomPresetNameLength > suffixLen)
            ? (kVirtualGamepadMaxCustomPresetNameLength - suffixLen)
            : 1;
        NSString *prefix = [TruncateComposedCharacters(sanitized, maxBaseLen)
                            stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        if (prefix.length == 0) {
            prefix = @"Preset";
        }
        NSString *candidate = [prefix stringByAppendingString:suffix];
        if (![existingNames containsObject:candidate]) {
            return candidate;
        }
    }
    return sanitized;
}

- (nullable VirtualGamepadCustomPreset *)importCustomPreset:(VirtualGamepadCustomPreset *)preset
                                                savedToList:(nullable BOOL *)savedToListOut {
    if (preset == nil) {
        if (savedToListOut != NULL) {
            *savedToListOut = NO;
        }
        return nil;
    }

    // Always load imported landscape & portrait profiles directly into the active draft
    _landscapeProfile = [preset.landscapeProfile copy];
    _portraitProfile = [preset.portraitProfile copy];

    NSString *uniqueName = [self deduplicatedCustomPresetNameForBaseName:preset.name];
    NSString *freshId = GenerateCustomPresetId();
    while ([self customPresetWithId:freshId] != nil) {
        freshId = GenerateCustomPresetId();
    }
    VirtualGamepadCustomPreset *importedCopy = [[VirtualGamepadCustomPreset alloc] initWithPresetId:freshId
                                                                                               name:uniqueName
                                                                                   landscapeProfile:_landscapeProfile
                                                                                    portraitProfile:_portraitProfile];
    if (_customPresets.count < kVirtualGamepadMaxCustomPresets) {
        [_customPresets addObject:importedCopy];
        _activeCustomPresetId = [importedCopy.presetId copy];
        if (savedToListOut != NULL) {
            *savedToListOut = YES;
        }
    } else {
        _activeCustomPresetId = nil;
        if (savedToListOut != NULL) {
            *savedToListOut = NO;
        }
    }
    return importedCopy;
}

- (id)copyWithZone:(nullable NSZone *)zone {
    VirtualGamepadLayout *copy = [[VirtualGamepadLayout allocWithZone:zone] init];
    copy.landscapeProfile = [_landscapeProfile copy];
    copy.portraitProfile = [_portraitProfile copy];
    NSMutableArray<VirtualGamepadCustomPreset *> *presetsCopy = [NSMutableArray arrayWithCapacity:_customPresets.count];
    for (VirtualGamepadCustomPreset *preset in _customPresets) {
        [presetsCopy addObject:[preset copy]];
    }
    copy.customPresets = presetsCopy;
    copy.activeCustomPresetId = _activeCustomPresetId;
    return copy;
}

- (BOOL)isEqual:(id)object {
    if (self == object) return YES;
    if (![object isKindOfClass:VirtualGamepadLayout.class]) return NO;
    VirtualGamepadLayout *other = (VirtualGamepadLayout *)object;
    BOOL activeIdMatch = (_activeCustomPresetId == nil && other->_activeCustomPresetId == nil) ||
        (_activeCustomPresetId != nil && other->_activeCustomPresetId != nil &&
         [_activeCustomPresetId isEqualToString:other->_activeCustomPresetId]);
    return _version == other->_version &&
        [_landscapeProfile isEqual:other->_landscapeProfile] &&
        [_portraitProfile isEqual:other->_portraitProfile] &&
        [_customPresets isEqualToArray:other->_customPresets] &&
        activeIdMatch;
}

- (NSUInteger)hash {
    NSUInteger h = (NSUInteger)_version;
    h = h * 31u + _landscapeProfile.hash;
    h = h * 31u + _portraitProfile.hash;
    h = h * 31u + _customPresets.hash;
    h = h * 31u + _activeCustomPresetId.hash;
    return h;
}

#pragma mark - Safe-Area Geometry

+ (CGSize)baseSizeForElementKey:(NSString *)key inSafeBounds:(CGRect)safeBounds {
    CGFloat minDim = MIN(MAX(0.0, safeBounds.size.width), MAX(0.0, safeBounds.size.height));
    if (minDim <= 0.0) {
        return CGSizeZero;
    }
    CGFloat baseUnit = MIN(minDim, kVirtualGamepadMaxBaseUnit);

    if ([key isEqualToString:kVirtualGamepadElementDpad]) {
        CGFloat d = baseUnit * 0.265;
        return CGSizeMake(d, d);
    }
    if ([key isEqualToString:kVirtualGamepadElementLS] || [key isEqualToString:kVirtualGamepadElementRS]) {
        CGFloat d = baseUnit * 0.22;
        return CGSizeMake(d, d);
    }
    if ([key isEqualToString:kVirtualGamepadElementL2] || [key isEqualToString:kVirtualGamepadElementR2]) {
        CGFloat d = baseUnit * 0.145;
        return CGSizeMake(d, d);
    }
    if ([key isEqualToString:kVirtualGamepadElementL3] || [key isEqualToString:kVirtualGamepadElementR3]) {
        CGFloat d = baseUnit * 0.14;
        return CGSizeMake(d, d);
    }
    if ([key isEqualToString:kVirtualGamepadElementStart] || [key isEqualToString:kVirtualGamepadElementSelect]) {
        CGFloat w = baseUnit * 0.155;
        return CGSizeMake(w, w / 2.25);
    }
    if ([key isEqualToString:kVirtualGamepadElementGuide]) {
        CGFloat d = baseUnit * 0.11;
        return CGSizeMake(d, d);
    }
    // A, B, X, Y, L1, R1
    CGFloat d = baseUnit * 0.115;
    return CGSizeMake(d, d);
}

+ (CGSize)scaledSizeForElement:(VirtualGamepadElementLayout *)element
                           key:(NSString *)key
                  inSafeBounds:(CGRect)safeBounds {
    CGSize base = [self baseSizeForElementKey:key inSafeBounds:safeBounds];
    if (base.width <= 0.0 || base.height <= 0.0) {
        return CGSizeZero;
    }
    CGFloat scale = element ? element.scale : kVirtualGamepadDefaultScale;
    CGFloat w = MIN(base.width * scale, safeBounds.size.width);
    CGFloat h = MIN(base.height * scale, safeBounds.size.height);
    return CGSizeMake(w, h);
}

+ (CGPoint)clampedCenterPoint:(CGPoint)centerPoint
                  elementSize:(CGSize)elementSize
                 inSafeBounds:(CGRect)safeBounds {
    if (CGRectIsEmpty(safeBounds)) {
        return CGPointZero;
    }
    CGFloat w = MIN(MAX(0.0, elementSize.width), safeBounds.size.width);
    CGFloat h = MIN(MAX(0.0, elementSize.height), safeBounds.size.height);
    CGFloat minX = CGRectGetMinX(safeBounds) + w * 0.5;
    CGFloat maxX = CGRectGetMaxX(safeBounds) - w * 0.5;
    CGFloat minY = CGRectGetMinY(safeBounds) + h * 0.5;
    CGFloat maxY = CGRectGetMaxY(safeBounds) - h * 0.5;
    CGFloat clampedX = (minX <= maxX) ? ClampFinite(centerPoint.x, minX, maxX, CGRectGetMidX(safeBounds)) : CGRectGetMidX(safeBounds);
    CGFloat clampedY = (minY <= maxY) ? ClampFinite(centerPoint.y, minY, maxY, CGRectGetMidY(safeBounds)) : CGRectGetMidY(safeBounds);
    return CGPointMake(clampedX, clampedY);
}

+ (CGRect)frameForElement:(VirtualGamepadElementLayout *)element
                      key:(NSString *)key
             inSafeBounds:(CGRect)safeBounds {
    if (element == nil || CGRectIsEmpty(safeBounds)) {
        return CGRectZero;
    }
    CGSize size = [self scaledSizeForElement:element key:key inSafeBounds:safeBounds];
    if (size.width <= 0.0 || size.height <= 0.0) {
        return CGRectZero;
    }
    CGPoint rawCenter = CGPointMake(CGRectGetMinX(safeBounds) + element.cx * safeBounds.size.width,
                                    CGRectGetMinY(safeBounds) + element.cy * safeBounds.size.height);
    CGPoint center = [self clampedCenterPoint:rawCenter elementSize:size inSafeBounds:safeBounds];
    return CGRectMake(center.x - size.width * 0.5, center.y - size.height * 0.5, size.width, size.height);
}

+ (CGSize)baseSizeForMacro:(VirtualGamepadMacroButton *)macro inSafeBounds:(CGRect)safeBounds {
    CGFloat minDim = MIN(MAX(0.0, safeBounds.size.width), MAX(0.0, safeBounds.size.height));
    if (minDim <= 0.0) {
        return CGSizeZero;
    }
    CGFloat baseUnit = MIN(minDim, kVirtualGamepadMaxBaseUnit);
    NSUInteger charCount = macro != nil ? ComposedCharacterCount(macro.label) : 2;
    CGFloat height = baseUnit * 0.125;
    CGFloat width;
    if (charCount <= 2) {
        width = baseUnit * 0.135;
    } else if (charCount <= 4) {
        width = baseUnit * 0.178;
    } else {
        width = baseUnit * 0.218;
    }
    return CGSizeMake(width, height);
}

+ (CGSize)scaledSizeForMacro:(VirtualGamepadMacroButton *)macro inSafeBounds:(CGRect)safeBounds {
    CGSize base = [self baseSizeForMacro:macro inSafeBounds:safeBounds];
    if (base.width <= 0.0 || base.height <= 0.0) {
        return CGSizeZero;
    }
    CGFloat scale = macro ? macro.scale : kVirtualGamepadDefaultScale;
    CGFloat w = MIN(base.width * scale, safeBounds.size.width);
    CGFloat h = MIN(base.height * scale, safeBounds.size.height);
    return CGSizeMake(w, h);
}

+ (CGRect)frameForMacro:(VirtualGamepadMacroButton *)macro inSafeBounds:(CGRect)safeBounds {
    if (macro == nil || CGRectIsEmpty(safeBounds)) {
        return CGRectZero;
    }
    CGSize size = [self scaledSizeForMacro:macro inSafeBounds:safeBounds];
    if (size.width <= 0.0 || size.height <= 0.0) {
        return CGRectZero;
    }
    CGPoint rawCenter = CGPointMake(CGRectGetMinX(safeBounds) + macro.cx * safeBounds.size.width,
                                    CGRectGetMinY(safeBounds) + macro.cy * safeBounds.size.height);
    CGPoint center = [self clampedCenterPoint:rawCenter elementSize:size inSafeBounds:safeBounds];
    return CGRectMake(center.x - size.width * 0.5, center.y - size.height * 0.5, size.width, size.height);
}

+ (CGPoint)normalizedCenterForCenterPoint:(CGPoint)centerPoint
                              elementSize:(CGSize)elementSize
                             inSafeBounds:(CGRect)safeBounds {
    if (CGRectIsEmpty(safeBounds) || safeBounds.size.width <= 0.0 || safeBounds.size.height <= 0.0) {
        return CGPointMake(0.5, 0.5);
    }
    CGPoint clamped = [self clampedCenterPoint:centerPoint elementSize:elementSize inSafeBounds:safeBounds];
    CGFloat cx = (clamped.x - CGRectGetMinX(safeBounds)) / safeBounds.size.width;
    CGFloat cy = (clamped.y - CGRectGetMinY(safeBounds)) / safeBounds.size.height;
    return CGPointMake(ClampFinite(cx, 0.0, 1.0, 0.5), ClampFinite(cy, 0.0, 1.0, 0.5));
}

#pragma mark - Serialization

- (NSDictionary<NSString *, id> *)toJSONDictionary {
    NSMutableArray<NSDictionary<NSString *, id> *> *presetsJSON = [NSMutableArray arrayWithCapacity:_customPresets.count];
    NSUInteger limit = MIN(_customPresets.count, kVirtualGamepadMaxCustomPresets);
    for (NSUInteger i = 0; i < limit; i++) {
        [presetsJSON addObject:[_customPresets[i] toJSONDictionary]];
    }
    return @{
        @"version": @(kVirtualGamepadLayoutSchemaVersion),
        @"profiles": @{
            @"landscape": [_landscapeProfile toJSONDictionary],
            @"portrait": [_portraitProfile toJSONDictionary],
        },
        @"activeCustomPresetId": _activeCustomPresetId ?: [NSNull null],
        @"customPresets": presetsJSON,
    };
}

- (nullable NSString *)toJSONString {
    NSDictionary *dict = [self toJSONDictionary];
    NSError *error = nil;
    NSData *data = [NSJSONSerialization dataWithJSONObject:dict options:NSJSONWritingSortedKeys error:&error];
    if (error != nil || data == nil) {
        return nil;
    }
    return [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
}

+ (instancetype)layoutFromJSONDictionary:(nullable NSDictionary *)dict {
    VirtualGamepadLayout *defaults = [VirtualGamepadLayout defaultLayout];
    if (![dict isKindOfClass:NSDictionary.class]) {
        return defaults;
    }
    id rawVersion = dict[@"version"];
    if (![rawVersion isKindOfClass:NSNumber.class] ||
        CFGetTypeID((__bridge CFTypeRef)rawVersion) == CFBooleanGetTypeID() ||
        [(NSNumber *)rawVersion integerValue] != kVirtualGamepadLayoutSchemaVersion) {
        return defaults;
    }
    NSDictionary *profiles = [dict[@"profiles"] isKindOfClass:NSDictionary.class] ? dict[@"profiles"] : nil;
    if (profiles == nil) {
        return defaults;
    }
    VirtualGamepadLayout *layout = [[VirtualGamepadLayout alloc] init];
    layout.landscapeProfile = [VirtualGamepadProfile fromJSONDictionary:profiles[@"landscape"]
                                                               fallback:defaults.landscapeProfile];
    layout.portraitProfile = [VirtualGamepadProfile fromJSONDictionary:profiles[@"portrait"]
                                                              fallback:defaults.portraitProfile];

    NSMutableArray<VirtualGamepadCustomPreset *> *parsedPresets = [NSMutableArray array];
    if ([dict[@"customPresets"] isKindOfClass:NSArray.class]) {
        NSMutableSet<NSString *> *seenIds = [NSMutableSet set];
        for (id rawPreset in (NSArray *)dict[@"customPresets"]) {
            if (parsedPresets.count >= kVirtualGamepadMaxCustomPresets) {
                break;
            }
            VirtualGamepadCustomPreset *preset = [VirtualGamepadCustomPreset fromJSONDictionary:rawPreset
                                                                              fallbackLandscape:defaults.landscapeProfile
                                                                               fallbackPortrait:defaults.portraitProfile];
            if (preset != nil && ![seenIds containsObject:preset.presetId]) {
                [seenIds addObject:preset.presetId];
                [parsedPresets addObject:preset];
            }
        }
    }
    layout.customPresets = parsedPresets;

    id rawActiveId = dict[@"activeCustomPresetId"];
    if ([rawActiveId isKindOfClass:NSString.class]) {
        NSString *trimmedActive = [(NSString *)rawActiveId stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        if (trimmedActive.length > 0 && [layout customPresetWithId:trimmedActive] != nil) {
            layout.activeCustomPresetId = trimmedActive;
        }
    }
    return layout;
}

+ (instancetype)layoutFromJSONString:(nullable NSString *)jsonString {
    if (![jsonString isKindOfClass:NSString.class] || jsonString.length == 0) {
        return [VirtualGamepadLayout defaultLayout];
    }
    NSData *data = [jsonString dataUsingEncoding:NSUTF8StringEncoding];
    if (data == nil) {
        return [VirtualGamepadLayout defaultLayout];
    }
    NSError *error = nil;
    id parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:&error];
    if (error != nil || ![parsed isKindOfClass:NSDictionary.class]) {
        return [VirtualGamepadLayout defaultLayout];
    }
    return [self layoutFromJSONDictionary:(NSDictionary *)parsed];
}

@end

#pragma mark - VirtualGamepadLayoutStore

@implementation VirtualGamepadLayoutStore

+ (instancetype)sharedStore {
    static VirtualGamepadLayoutStore *store = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        store = [[VirtualGamepadLayoutStore alloc] initWithUserDefaults:NSUserDefaults.standardUserDefaults
                                                                    key:kVirtualGamepadLayoutUserDefaultsKey];
    });
    return store;
}

- (instancetype)initWithUserDefaults:(NSUserDefaults *)defaults key:(NSString *)key {
    self = [super init];
    if (self) {
        _userDefaults = defaults ?: NSUserDefaults.standardUserDefaults;
        _storageKey = key.length > 0 ? [key copy] : kVirtualGamepadLayoutUserDefaultsKey;
    }
    return self;
}

- (VirtualGamepadLayout *)loadLayout {
    id raw = [_userDefaults objectForKey:_storageKey];
    if ([raw isKindOfClass:NSString.class]) {
        return [VirtualGamepadLayout layoutFromJSONString:(NSString *)raw];
    }
    if ([raw isKindOfClass:NSDictionary.class]) {
        return [VirtualGamepadLayout layoutFromJSONDictionary:(NSDictionary *)raw];
    }
    return [VirtualGamepadLayout defaultLayout];
}

- (void)saveLayout:(VirtualGamepadLayout *)layout {
    if (layout == nil) return;
    NSString *json = [layout toJSONString];
    if (json == nil) return;
    [_userDefaults setObject:json forKey:_storageKey];
    [_userDefaults synchronize];
    [NSNotificationCenter.defaultCenter postNotificationName:VirtualGamepadLayoutDidChangeNotification object:self];
}

- (VirtualGamepadLayout *)resetProfileForOrientation:(VirtualGamepadOrientation)orientation {
    VirtualGamepadLayout *layout = [self loadLayout];
    [layout resetProfileForOrientation:orientation];
    [self saveLayout:layout];
    return layout;
}

- (VirtualGamepadLayout *)resetAllProfiles {
    VirtualGamepadLayout *layout = [VirtualGamepadLayout defaultLayout];
    [self saveLayout:layout];
    return layout;
}

@end
