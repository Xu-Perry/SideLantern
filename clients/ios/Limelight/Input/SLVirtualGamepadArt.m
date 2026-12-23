//
//  SLVirtualGamepadArt.m
//  Moonlight
//

#import "SLVirtualGamepadArt.h"
#import "VirtualGamepadLayout.h"
#import <CoreText/CoreText.h>
#import <math.h>

const uint32_t kSLGamepadColorIdleFill          = 0x94101614;
const uint32_t kSLGamepadColorIdleRim           = 0x88FFFFFF;
const uint32_t kSLGamepadColorIdleHighlight     = 0x2AFFFFFF;
const uint32_t kSLGamepadColorPressedFill       = 0xB8206850;
const uint32_t kSLGamepadColorPressedRim        = 0xCC34D399;
const uint32_t kSLGamepadColorPressedHighlight  = 0x44A7F3D0;
const uint32_t kSLGamepadColorLabelIdle         = 0xEBFFFFFF;
const uint32_t kSLGamepadColorLabelPressed      = 0xFFFFFFFF;
const uint32_t kSLGamepadColorEmeraldAccentRGB  = 0x34D399;

const uint32_t kSLGamepadFaceAAccentRGB         = 0x34D399;
const uint32_t kSLGamepadFaceBAccentRGB         = 0xF87171;
const uint32_t kSLGamepadFaceXAccentRGB         = 0x60A5FA;
const uint32_t kSLGamepadFaceYAccentRGB         = 0xFBBF24;

const uint32_t kSLGamepadFaceAPressedFill       = 0xB8206850;
const uint32_t kSLGamepadFaceBPressedFill       = 0xB86B2429;
const uint32_t kSLGamepadFaceXPressedFill       = 0xB81E4976;
const uint32_t kSLGamepadFaceYPressedFill       = 0xB86E4F14;

const CGFloat kSLAnalogStickCapLayerRatio       = 0.42;

static const uint32_t kFaceIdleRingAlpha        = 0x8C;
static const uint32_t kFacePressedRingAlpha     = 0xEB;
static const uint32_t kFacePressedSheen         = 0x48FFFFFF;
static const uint32_t kShoulderIdleSheen        = 0x3AFFFFFF;
static const uint32_t kStickClickBevelIdle      = 0x36FFFFFF;
static const uint32_t kStickClickBevelPressed   = 0x58A7F3D0;

static const uint32_t kDpadDimpleFill           = 0x52060A08;
static const uint32_t kDpadDimpleRim            = 0x28FFFFFF;
static const uint32_t kDpadArrowIdle            = 0x9EEAF4EE;
static const uint32_t kDpadArrowGlow            = 0x7034D399;
static const uint32_t kDpadCenterActive         = 0x66206850;

static const uint32_t kStickBaseFillIdle        = 0x58101614;
static const uint32_t kStickBaseFillClicked     = 0x78206850;
static const uint32_t kStickBaseRimActive       = 0xAAFFFFFF;
static const uint32_t kStickTickIdle            = 0x4CFFFFFF;
static const uint32_t kStickDeadzoneRing        = 0x28FFFFFF;
static const uint32_t kStickCapShadow           = 0x40000000;
static const uint32_t kStickCapFillIdle         = 0xCC1C2623;
static const uint32_t kStickCapFillActive       = 0xD41D352C;
static const uint32_t kStickCapFillClicked      = 0xDC206850;
static const uint32_t kStickCapRimIdle          = 0xCCFFFFFF;
static const uint32_t kStickCapRimActive        = 0xEB34D399;
static const uint32_t kStickCapBevelIdle        = 0x38FFFFFF;
static const uint32_t kStickCapBevelActive      = 0x58A7F3D0;

static const NSUInteger kArtCacheCountLimit     = 160;
static const CGFloat kMaxBitmapDimensionPx      = 1024.0;

typedef NS_ENUM(NSInteger, SLButtonVisualStyle) {
    SLButtonVisualStyleFace = 0,
    SLButtonVisualStyleShoulderLeft,
    SLButtonVisualStyleShoulderRight,
    SLButtonVisualStyleStickClick,
    SLButtonVisualStyleStart,
    SLButtonVisualStyleSelect,
    SLButtonVisualStyleGuide,
    SLButtonVisualStyleGeneric,
};

@interface SLCachedCGImage : NSObject
@property (nonatomic, readonly) CGImageRef image;
- (instancetype)initWithCGImage:(CGImageRef)image;
@end

@implementation SLCachedCGImage

- (instancetype)initWithCGImage:(CGImageRef)image {
    self = [super init];
    if (self) {
        _image = CGImageRetain(image);
    }
    return self;
}

- (void)dealloc {
    if (_image != NULL) {
        CGImageRelease(_image);
        _image = NULL;
    }
}

@end

#pragma mark - Helpers

static inline CGFloat SLDegToRad(CGFloat deg) {
    return deg * (CGFloat)(M_PI / 180.0);
}

static inline CGFloat SLClampScale(CGFloat scale) {
    if (!isfinite((double)scale) || scale <= 0.0) {
        return 2.0;
    }
    return MIN(MAX(scale, 1.0), 4.0);
}

static inline CGFloat SLClampStroke(CGFloat targetPt, CGFloat minDimPt) {
    CGFloat maxAllowed = MAX(0.75, minDimPt * 0.08);
    return MAX(0.75, MIN(targetPt, maxAllowed));
}

static CGColorSpaceRef SLSharedSRGBColorSpace(void) {
    static CGColorSpaceRef space = NULL;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (space == NULL) {
            space = CGColorSpaceCreateDeviceRGB();
        }
    });
    return space;
}

static inline void SLSetFillARGB(CGContextRef ctx, uint32_t argb) {
    CGFloat a = (CGFloat)((argb >> 24) & 0xFF) / 255.0;
    CGFloat r = (CGFloat)((argb >> 16) & 0xFF) / 255.0;
    CGFloat g = (CGFloat)((argb >> 8) & 0xFF) / 255.0;
    CGFloat b = (CGFloat)(argb & 0xFF) / 255.0;
    CGContextSetRGBFillColor(ctx, r, g, b, a);
}

static inline void SLSetStrokeARGB(CGContextRef ctx, uint32_t argb) {
    CGFloat a = (CGFloat)((argb >> 24) & 0xFF) / 255.0;
    CGFloat r = (CGFloat)((argb >> 16) & 0xFF) / 255.0;
    CGFloat g = (CGFloat)((argb >> 8) & 0xFF) / 255.0;
    CGFloat b = (CGFloat)(argb & 0xFF) / 255.0;
    CGContextSetRGBStrokeColor(ctx, r, g, b, a);
}

static CGColorRef SLCreateCGColorFromARGB(uint32_t argb) CF_RETURNS_RETAINED {
    CGFloat components[4] = {
        (CGFloat)((argb >> 16) & 0xFF) / 255.0,
        (CGFloat)((argb >> 8) & 0xFF) / 255.0,
        (CGFloat)(argb & 0xFF) / 255.0,
        (CGFloat)((argb >> 24) & 0xFF) / 255.0,
    };
    return CGColorCreate(SLSharedSRGBColorSpace(), components);
}

static void SLFillCircle(CGContextRef ctx, CGFloat cx, CGFloat cy, CGFloat radius, uint32_t argb) {
    if (radius <= 0.0) {
        return;
    }
    SLSetFillARGB(ctx, argb);
    CGContextFillEllipseInRect(ctx, CGRectMake(cx - radius, cy - radius, radius * 2.0, radius * 2.0));
}

static void SLStrokeCircle(CGContextRef ctx, CGFloat cx, CGFloat cy, CGFloat radius, CGFloat strokeWidth, uint32_t argb) {
    if (radius <= 0.0 || strokeWidth <= 0.0) {
        return;
    }
    SLSetStrokeARGB(ctx, argb);
    CGContextSetLineWidth(ctx, strokeWidth);
    CGContextStrokeEllipseInRect(ctx, CGRectMake(cx - radius, cy - radius, radius * 2.0, radius * 2.0));
}

static void SLStrokeArc(CGContextRef ctx,
                        CGFloat cx,
                        CGFloat cy,
                        CGFloat radius,
                        CGFloat startDeg,
                        CGFloat sweepDeg,
                        CGFloat strokeWidth,
                        uint32_t argb) {
    if (radius <= 0.0 || strokeWidth <= 0.0) {
        return;
    }
    CGContextSaveGState(ctx);
    SLSetStrokeARGB(ctx, argb);
    CGContextSetLineWidth(ctx, strokeWidth);
    CGContextSetLineCap(ctx, kCGLineCapRound);
    CGContextBeginPath(ctx);
    // In a y-down flipped CGContext, clockwise=0 sweeps in increasing angle (205 -> 270(top) -> 335).
    CGContextAddArc(ctx, cx, cy, radius, SLDegToRad(startDeg), SLDegToRad(startDeg + sweepDeg), 0);
    CGContextStrokePath(ctx);
    CGContextRestoreGState(ctx);
}

static void SLFillRoundedRect(CGContextRef ctx, CGRect rect, CGFloat cornerRadius, uint32_t argb) {
    if (rect.size.width <= 0.0 || rect.size.height <= 0.0) {
        return;
    }
    CGFloat cr = MIN(MAX(0.0, cornerRadius), MIN(rect.size.width, rect.size.height) * 0.5);
    CGPathRef path = CGPathCreateWithRoundedRect(rect, cr, cr, NULL);
    SLSetFillARGB(ctx, argb);
    CGContextAddPath(ctx, path);
    CGContextFillPath(ctx);
    CGPathRelease(path);
}

static void SLStrokeRoundedRect(CGContextRef ctx, CGRect rect, CGFloat cornerRadius, CGFloat strokeWidth, uint32_t argb) {
    if (rect.size.width <= 0.0 || rect.size.height <= 0.0 || strokeWidth <= 0.0) {
        return;
    }
    CGFloat cr = MIN(MAX(0.0, cornerRadius), MIN(rect.size.width, rect.size.height) * 0.5);
    CGPathRef path = CGPathCreateWithRoundedRect(rect, cr, cr, NULL);
    SLSetStrokeARGB(ctx, argb);
    CGContextSetLineWidth(ctx, strokeWidth);
    CGContextSetLineJoin(ctx, kCGLineJoinRound);
    CGContextAddPath(ctx, path);
    CGContextStrokePath(ctx);
    CGPathRelease(path);
}

static void SLDrawCenteredLabel(CGContextRef ctx,
                                NSString *label,
                                CGFloat cx,
                                CGFloat cy,
                                CGFloat fontSize,
                                uint32_t argb) {
    if (label.length == 0 || fontSize <= 1.0) {
        return;
    }

    CTFontRef font = NULL;
    BOOL mustReleaseFont = NO;
#if TARGET_OS_IPHONE
    UIFont *uiFont = [UIFont systemFontOfSize:fontSize weight:UIFontWeightBold];
    font = (__bridge CTFontRef)uiFont;
#else
    CTFontRef sysFont = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, fontSize, NULL);
    if (sysFont != NULL) {
        CTFontRef boldFont = CTFontCreateCopyWithSymbolicTraits(sysFont, fontSize, NULL, kCTFontTraitBold, kCTFontTraitBold);
        if (boldFont != NULL) {
            font = boldFont;
            CFRelease(sysFont);
        } else {
            font = sysFont;
        }
        mustReleaseFont = YES;
    }
#endif
    if (font == NULL) {
        return;
    }

    CGColorRef textColor = SLCreateCGColorFromARGB(argb);
    NSDictionary *attrs = @{
        (__bridge id)kCTFontAttributeName: (__bridge id)font,
        (__bridge id)kCTForegroundColorAttributeName: (__bridge id)textColor,
    };
    NSAttributedString *attrStr = [[NSAttributedString alloc] initWithString:label attributes:attrs];
    CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)attrStr);
    if (line != NULL) {
        CGFloat ascent = 0.0;
        CGFloat descent = 0.0;
        CGFloat leading = 0.0;
        double lineWidth = CTLineGetTypographicBounds(line, &ascent, &descent, &leading);
        CGFloat capHeight = CTFontGetCapHeight(font);
        CGFloat baselineY = (capHeight > 0.0)
            ? (cy + capHeight * 0.5)
            : (cy + (ascent - descent) * 0.5);
        CGFloat originX = cx - (CGFloat)lineWidth * 0.5;

        CGContextSaveGState(ctx);
        CGContextSetTextMatrix(ctx, CGAffineTransformMakeScale(1.0, -1.0));
        CGContextSetTextPosition(ctx, originX, baselineY);
        CTLineDraw(line, ctx);
        CGContextRestoreGState(ctx);
        CFRelease(line);
    }

    CGColorRelease(textColor);
    if (mustReleaseFont) {
        CFRelease(font);
    }
}

static SLButtonVisualStyle SLResolveButtonStyle(NSString *elementKey) {
    if ([elementKey isEqualToString:kVirtualGamepadElementA] ||
        [elementKey isEqualToString:kVirtualGamepadElementB] ||
        [elementKey isEqualToString:kVirtualGamepadElementX] ||
        [elementKey isEqualToString:kVirtualGamepadElementY]) {
        return SLButtonVisualStyleFace;
    }
    if ([elementKey isEqualToString:kVirtualGamepadElementL1] ||
        [elementKey isEqualToString:kVirtualGamepadElementL2]) {
        return SLButtonVisualStyleShoulderLeft;
    }
    if ([elementKey isEqualToString:kVirtualGamepadElementR1] ||
        [elementKey isEqualToString:kVirtualGamepadElementR2]) {
        return SLButtonVisualStyleShoulderRight;
    }
    if ([elementKey isEqualToString:kVirtualGamepadElementL3] ||
        [elementKey isEqualToString:kVirtualGamepadElementR3]) {
        return SLButtonVisualStyleStickClick;
    }
    if ([elementKey isEqualToString:kVirtualGamepadElementStart]) {
        return SLButtonVisualStyleStart;
    }
    if ([elementKey isEqualToString:kVirtualGamepadElementSelect]) {
        return SLButtonVisualStyleSelect;
    }
    if ([elementKey isEqualToString:kVirtualGamepadElementGuide]) {
        return SLButtonVisualStyleGuide;
    }
    return SLButtonVisualStyleGeneric;
}

#pragma mark - Vector Drawing Routines

static void SLDrawFaceButton(CGContextRef ctx, CGFloat w, CGFloat h, NSString *label, BOOL pressed) {
    CGFloat minDim = MIN(w, h);
    CGFloat idleStroke = SLClampStroke(1.5, minDim);
    CGFloat activeStroke = SLClampStroke(2.0, minDim);
    CGFloat cx = w * 0.5;
    CGFloat cy = h * 0.5;
    CGFloat radius = minDim * 0.5 - activeStroke * 0.5 - 1.0;
    if (radius <= 1.0) {
        return;
    }

    uint32_t accentRGB = [SLVirtualGamepadArt faceAccentRGBForDisplayedLabel:label];
    uint32_t pressedFill = [SLVirtualGamepadArt facePressedFillARGBForDisplayedLabel:label];

    // Translucent obsidian disc (or accent-tinted glass when pressed)
    SLFillCircle(ctx, cx, cy, radius, pressed ? pressedFill : kSLGamepadColorIdleFill);

    // Subtle upper inner specular glass sheen
    CGFloat hlRadius = radius - idleStroke * 1.15;
    if (hlRadius > 2.0) {
        SLStrokeArc(ctx, cx, cy, hlRadius, 205.0, 130.0,
                    SLClampStroke(1.1, minDim),
                    pressed ? kFacePressedSheen : kSLGamepadColorIdleHighlight);
    }

    // Restrained face-button accent ring (brighter on press)
    uint32_t ringAlpha = pressed ? kFacePressedRingAlpha : kFaceIdleRingAlpha;
    uint32_t ringColor = (ringAlpha << 24) | (accentRGB & 0x00FFFFFF);
    SLStrokeCircle(ctx, cx, cy, radius, pressed ? activeStroke : idleStroke, ringColor);

    // Crisp bold centered label
    SLDrawCenteredLabel(ctx, label, cx, cy, radius * 0.94,
                        pressed ? kSLGamepadColorLabelPressed : kSLGamepadColorLabelIdle);
}

static void SLDrawShoulderButton(CGContextRef ctx, CGFloat w, CGFloat h, NSString *label, BOOL pressed, BOOL leftSide) {
    CGFloat minDim = MIN(w, h);
    CGFloat idleStroke = SLClampStroke(1.5, minDim);
    CGFloat activeStroke = SLClampStroke(1.9, minDim);
    CGFloat stroke = pressed ? activeStroke : idleStroke;
    CGFloat inset = activeStroke * 0.5 + 1.25;

    CGFloat availW = w - inset * 2.0;
    CGFloat availH = h - inset * 2.0;
    if (availW <= 2.0 || availH <= 2.0) {
        return;
    }

    // Inside iOS's square L1/R1/L2/R2 frames, sculpt a sleek horizontal shoulder capsule (~1.38:1)
    // centered vertically so existing saved user layouts remain 100% untouched.
    CGFloat capsuleW = availW;
    CGFloat capsuleH = availH;
    if (capsuleW <= capsuleH * 1.25) {
        capsuleH = MIN(availH, MAX(availH * 0.68, capsuleW / 1.38));
    }
    CGRect rect = CGRectMake((w - capsuleW) * 0.5, (h - capsuleH) * 0.5, capsuleW, capsuleH);
    CGFloat cornerRadius = MIN(rect.size.width, rect.size.height) * 0.38;

    // Rounded shoulder capsule fill
    SLFillRoundedRect(ctx, rect, cornerRadius, pressed ? kSLGamepadColorPressedFill : kSLGamepadColorIdleFill);

    // Subtle angled top rim highlight evoking physical shoulder bumpers/triggers
    CGFloat padX = MIN(rect.size.width * 0.35, MAX(cornerRadius * 0.58, 6.0));
    CGFloat rectLeft = CGRectGetMinX(rect);
    CGFloat rectRight = CGRectGetMaxX(rect);
    CGFloat rectTop = CGRectGetMinY(rect);
    CGFloat rectCenterX = CGRectGetMidX(rect);
    if (rectRight - padX > rectLeft + padX) {
        CGFloat highY = rectTop + stroke * 1.15 + 0.75;
        CGFloat slope = MIN(2.5, rect.size.height * 0.045);
        CGContextSaveGState(ctx);
        SLSetStrokeARGB(ctx, pressed ? kSLGamepadColorPressedHighlight : kShoulderIdleSheen);
        CGContextSetLineWidth(ctx, SLClampStroke(1.25, minDim));
        CGContextSetLineCap(ctx, kCGLineCapRound);
        CGContextBeginPath(ctx);
        if (leftSide) {
            CGContextMoveToPoint(ctx, rectLeft + padX, highY + slope);
            CGContextAddQuadCurveToPoint(ctx, rectCenterX, highY - slope * 0.15, rectRight - padX, highY);
        } else {
            CGContextMoveToPoint(ctx, rectLeft + padX, highY);
            CGContextAddQuadCurveToPoint(ctx, rectCenterX, highY - slope * 0.15, rectRight - padX, highY + slope);
        }
        CGContextStrokePath(ctx);
        CGContextRestoreGState(ctx);
    }

    // Crisp hairline capsule outline
    SLStrokeRoundedRect(ctx, rect, cornerRadius, stroke,
                        pressed ? kSLGamepadColorPressedRim : kSLGamepadColorIdleRim);

    // Bold centered shoulder label (L1/R1/L2/R2)
    CGFloat textSize = MIN(rect.size.height * 0.48, rect.size.width * 0.34);
    SLDrawCenteredLabel(ctx, label, CGRectGetMidX(rect), CGRectGetMidY(rect), textSize,
                        pressed ? kSLGamepadColorLabelPressed : kSLGamepadColorLabelIdle);
}

static void SLDrawStickClickButton(CGContextRef ctx, CGFloat w, CGFloat h, NSString *label, BOOL pressed) {
    CGFloat minDim = MIN(w, h);
    CGFloat idleStroke = SLClampStroke(1.5, minDim);
    CGFloat activeStroke = SLClampStroke(1.9, minDim);
    CGFloat cx = w * 0.5;
    CGFloat cy = h * 0.5;
    CGFloat radius = minDim * 0.5 - activeStroke * 0.5 - 1.0;
    if (radius <= 1.0) {
        return;
    }

    // Sleek dark circular disc
    SLFillCircle(ctx, cx, cy, radius, pressed ? kSLGamepadColorPressedFill : kSLGamepadColorIdleFill);

    // Subtle upper inner specular glass sheen
    CGFloat hlRadius = radius - idleStroke * 1.15;
    if (hlRadius > 2.0) {
        SLStrokeArc(ctx, cx, cy, hlRadius, 205.0, 130.0,
                    SLClampStroke(1.0, minDim),
                    pressed ? kSLGamepadColorPressedHighlight : kSLGamepadColorIdleHighlight);
    }

    // Subtle inner concentric ring evoking thumbstick top bevel
    SLStrokeCircle(ctx, cx, cy, radius * 0.78,
                   SLClampStroke(1.0, minDim),
                   pressed ? kStickClickBevelPressed : kStickClickBevelIdle);

    // Outer rim
    SLStrokeCircle(ctx, cx, cy, radius,
                   pressed ? activeStroke : idleStroke,
                   pressed ? kSLGamepadColorPressedRim : kSLGamepadColorIdleRim);

    // Bold L3 / R3 label
    SLDrawCenteredLabel(ctx, label, cx, cy, radius * 0.72,
                        pressed ? kSLGamepadColorLabelPressed : kSLGamepadColorLabelIdle);
}

static void SLDrawMenuPillButton(CGContextRef ctx, CGFloat w, CGFloat h, BOOL pressed, BOOL isStart) {
    CGFloat minDim = MIN(w, h);
    CGFloat idleStroke = SLClampStroke(1.5, minDim);
    CGFloat activeStroke = SLClampStroke(1.9, minDim);
    CGFloat stroke = pressed ? activeStroke : idleStroke;
    CGFloat inset = activeStroke * 0.5 + 1.25;
    CGRect rect = CGRectMake(inset, inset, w - inset * 2.0, h - inset * 2.0);
    if (rect.size.width <= 2.0 || rect.size.height <= 2.0) {
        return;
    }

    CGFloat pillRadius = MIN(rect.size.width, rect.size.height) * 0.5;

    // Compact pill fill
    SLFillRoundedRect(ctx, rect, pillRadius, pressed ? kSLGamepadColorPressedFill : kSLGamepadColorIdleFill);

    // Subtle top glass sheen along straight top edge
    CGFloat sheenPad = pillRadius * 0.85;
    CGFloat rectLeft = CGRectGetMinX(rect);
    CGFloat rectRight = CGRectGetMaxX(rect);
    CGFloat rectTop = CGRectGetMinY(rect);
    if (rectRight - sheenPad > rectLeft + sheenPad) {
        CGFloat sheenY = rectTop + stroke * 1.1 + 0.5;
        CGContextSaveGState(ctx);
        SLSetStrokeARGB(ctx, pressed ? kSLGamepadColorPressedHighlight : kSLGamepadColorIdleHighlight);
        CGContextSetLineWidth(ctx, SLClampStroke(1.0, minDim));
        CGContextSetLineCap(ctx, kCGLineCapRound);
        CGContextBeginPath(ctx);
        CGContextMoveToPoint(ctx, rectLeft + sheenPad, sheenY);
        CGContextAddLineToPoint(ctx, rectRight - sheenPad, sheenY);
        CGContextStrokePath(ctx);
        CGContextRestoreGState(ctx);
    }

    // Crisp pill outline
    SLStrokeRoundedRect(ctx, rect, pillRadius, stroke,
                        pressed ? kSLGamepadColorPressedRim : kSLGamepadColorIdleRim);

    CGFloat cx = CGRectGetMidX(rect);
    CGFloat cy = CGRectGetMidY(rect);
    uint32_t glyphColor = pressed ? kSLGamepadColorLabelPressed : kSLGamepadColorLabelIdle;

    CGContextSaveGState(ctx);
    SLSetStrokeARGB(ctx, glyphColor);
    CGContextSetLineCap(ctx, kCGLineCapRound);
    CGContextSetLineJoin(ctx, kCGLineJoinRound);

    if (isStart) {
        // Start: 3 clean horizontal menu bars
        CGFloat glyphH = rect.size.height * 0.42;
        CGFloat barW = MIN(rect.size.width * 0.28, glyphH * 1.45);
        CGFloat halfBarW = barW * 0.5;
        CGFloat step = glyphH * 0.36;
        CGContextSetLineWidth(ctx, SLClampStroke(MAX(1.6, glyphH * 0.14), minDim));

        CGContextBeginPath(ctx);
        CGContextMoveToPoint(ctx, cx - halfBarW, cy - step);
        CGContextAddLineToPoint(ctx, cx + halfBarW, cy - step);
        CGContextMoveToPoint(ctx, cx - halfBarW, cy);
        CGContextAddLineToPoint(ctx, cx + halfBarW, cy);
        CGContextMoveToPoint(ctx, cx - halfBarW, cy + step);
        CGContextAddLineToPoint(ctx, cx + halfBarW, cy + step);
        CGContextStrokePath(ctx);
    } else {
        // Select / Back: two overlapping mini rounded rectangles (non-overlapping open back L-path)
        CGFloat glyphH = rect.size.height * 0.44;
        CGFloat boxW = glyphH * 0.86;
        CGFloat boxH = glyphH * 0.66;
        CGFloat offset = glyphH * 0.28;
        CGFloat boxCr = MAX(1.25, boxH * 0.18);
        CGFloat glyphStroke = SLClampStroke(MAX(1.45, glyphH * 0.11), minDim);

        CGFloat bx1 = cx - (boxW + offset) * 0.5;
        CGFloat by1 = cy - (boxH + offset) * 0.5;
        CGFloat bx2 = bx1 + boxW;
        CGFloat by2 = by1 + boxH;

        CGFloat fx1 = bx1 + offset;
        CGFloat fy1 = by1 + offset;

        CGFloat stopX = MAX(bx1 + boxCr, fx1 - glyphStroke * 0.85);
        CGFloat stopY = MAX(by1 + boxCr, fy1 - glyphStroke * 0.85);

        CGContextSetLineWidth(ctx, glyphStroke);
        CGContextBeginPath(ctx);
        CGContextMoveToPoint(ctx, stopX, by2);
        CGContextAddLineToPoint(ctx, bx1 + boxCr, by2);
        CGContextAddQuadCurveToPoint(ctx, bx1, by2, bx1, by2 - boxCr);
        CGContextAddLineToPoint(ctx, bx1, by1 + boxCr);
        CGContextAddQuadCurveToPoint(ctx, bx1, by1, bx1 + boxCr, by1);
        CGContextAddLineToPoint(ctx, bx2 - boxCr, by1);
        CGContextAddQuadCurveToPoint(ctx, bx2, by1, bx2, by1 + boxCr);
        CGContextAddLineToPoint(ctx, bx2, stopY);
        CGContextStrokePath(ctx);

        CGRect frontRect = CGRectMake(fx1, fy1, boxW, boxH);
        SLStrokeRoundedRect(ctx, frontRect, boxCr, glyphStroke, glyphColor);
    }

    CGContextRestoreGState(ctx);
}

static void SLDrawGuideButton(CGContextRef ctx, CGFloat w, CGFloat h, BOOL pressed) {
    CGFloat minDim = MIN(w, h);
    CGFloat idleStroke = SLClampStroke(1.5, minDim);
    CGFloat activeStroke = SLClampStroke(1.9, minDim);
    CGFloat cx = w * 0.5;
    CGFloat cy = h * 0.5;
    CGFloat radius = minDim * 0.5 - activeStroke * 0.5 - 1.0;
    if (radius <= 1.0) {
        return;
    }

    // Sleek circular obsidian disc
    SLFillCircle(ctx, cx, cy, radius, pressed ? kSLGamepadColorPressedFill : kSLGamepadColorIdleFill);

    // Subtle upper specular highlight arc
    CGFloat hlRadius = radius - idleStroke * 1.15;
    if (hlRadius > 2.0) {
        SLStrokeArc(ctx, cx, cy, hlRadius, 205.0, 130.0,
                    SLClampStroke(1.0, minDim),
                    pressed ? kSLGamepadColorPressedHighlight : kSLGamepadColorIdleHighlight);
    }

    // Outer rim
    SLStrokeCircle(ctx, cx, cy, radius,
                   pressed ? activeStroke : idleStroke,
                   pressed ? kSLGamepadColorPressedRim : kSLGamepadColorIdleRim);

    // Clean geometric SideLantern home/lantern ring mark: outer white ring + emerald core jewel
    SLStrokeCircle(ctx, cx, cy, radius * 0.44,
                   SLClampStroke(MAX(1.5, radius * 0.11), minDim),
                   pressed ? kSLGamepadColorLabelPressed : kSLGamepadColorLabelIdle);

    uint32_t jewelColor = pressed
        ? kSLGamepadColorLabelPressed
        : (0xE6000000u | (kSLGamepadColorEmeraldAccentRGB & 0x00FFFFFFu));
    SLFillCircle(ctx, cx, cy, radius * 0.17, jewelColor);
}

static void SLDrawGenericButton(CGContextRef ctx, CGFloat w, CGFloat h, NSString *label, BOOL pressed) {
    CGFloat minDim = MIN(w, h);
    CGFloat idleStroke = SLClampStroke(1.5, minDim);
    CGFloat activeStroke = SLClampStroke(1.9, minDim);
    CGFloat stroke = pressed ? activeStroke : idleStroke;
    CGFloat cx = w * 0.5;
    CGFloat cy = h * 0.5;

    if (w > h * 1.15) {
        CGFloat inset = activeStroke * 0.5 + 1.25;
        CGRect rect = CGRectMake(inset, inset, w - inset * 2.0, h - inset * 2.0);
        CGFloat cr = MIN(rect.size.width, rect.size.height) * 0.38;
        SLFillRoundedRect(ctx, rect, cr, pressed ? kSLGamepadColorPressedFill : kSLGamepadColorIdleFill);
        SLStrokeRoundedRect(ctx, rect, cr, stroke, pressed ? kSLGamepadColorPressedRim : kSLGamepadColorIdleRim);
    } else {
        CGFloat radius = minDim * 0.5 - activeStroke * 0.5 - 1.0;
        if (radius <= 1.0) {
            return;
        }
        SLFillCircle(ctx, cx, cy, radius, pressed ? kSLGamepadColorPressedFill : kSLGamepadColorIdleFill);
        SLStrokeCircle(ctx, cx, cy, radius, stroke, pressed ? kSLGamepadColorPressedRim : kSLGamepadColorIdleRim);
    }

    SLDrawCenteredLabel(ctx, label, cx, cy, minDim * 0.38,
                        pressed ? kSLGamepadColorLabelPressed : kSLGamepadColorLabelIdle);
}

static void SLDrawDirectionalArrow(CGContextRef ctx,
                                   CGPoint p0,
                                   CGPoint p1,
                                   CGPoint p2,
                                   BOOL pressed,
                                   CGFloat minDim) {
    CGMutablePathRef path = CGPathCreateMutable();
    CGPathMoveToPoint(path, NULL, p0.x, p0.y);
    CGPathAddLineToPoint(path, NULL, p1.x, p1.y);
    CGPathAddLineToPoint(path, NULL, p2.x, p2.y);
    CGPathCloseSubpath(path);

    CGContextSaveGState(ctx);
    CGContextSetLineJoin(ctx, kCGLineJoinRound);
    CGContextSetLineCap(ctx, kCGLineCapRound);

    if (pressed) {
        // Soft emerald glow halo behind active arrow
        SLSetStrokeARGB(ctx, kDpadArrowGlow);
        CGContextSetLineWidth(ctx, SLClampStroke(2.5, minDim));
        CGContextAddPath(ctx, path);
        CGContextStrokePath(ctx);

        SLSetFillARGB(ctx, kSLGamepadColorLabelPressed);
        CGContextAddPath(ctx, path);
        CGContextFillPath(ctx);
    } else {
        SLSetFillARGB(ctx, kDpadArrowIdle);
        CGContextAddPath(ctx, path);
        CGContextFillPath(ctx);
    }

    CGContextRestoreGState(ctx);
    CGPathRelease(path);
}

static void SLDrawDpad(CGContextRef ctx, CGFloat w, CGFloat h, SLDpadDirectionMask directionMask) {
    CGFloat minDim = MIN(w, h);
    CGFloat stroke = SLClampStroke(1.5, minDim);
    CGFloat pad = MAX(2.0, stroke + 0.75);

    CGFloat padLeft = pad;
    CGFloat padTop = pad;
    CGFloat padRight = w - pad;
    CGFloat padBottom = h - pad;
    CGFloat usableW = MAX(4.0, padRight - padLeft);
    CGFloat usableH = MAX(4.0, padBottom - padTop);
    CGFloat centerX = (padLeft + padRight) * 0.5;
    CGFloat centerY = (padTop + padBottom) * 0.5;

    CGFloat armW = usableW * 0.34;
    CGFloat armH = usableH * 0.34;
    CGFloat armMin = MIN(armW, armH);

    CGFloat vx1 = centerX - armW * 0.5;
    CGFloat vx2 = centerX + armW * 0.5;
    CGFloat hy1 = centerY - armH * 0.5;
    CGFloat hy2 = centerY + armH * 0.5;

    CGFloat outerCornerRadius = armMin * 0.16;
    CGFloat innerFillet = armMin * 0.10;
    CGFloat dimpleRadius = armMin * 0.27;

    // Unified sculpted rounded cross path (clockwise from top-left of top arm)
    CGMutablePathRef crossPath = CGPathCreateMutable();
    CGPathMoveToPoint(crossPath, NULL, vx1 + outerCornerRadius, padTop);
    CGPathAddLineToPoint(crossPath, NULL, vx2 - outerCornerRadius, padTop);
    CGPathAddQuadCurveToPoint(crossPath, NULL, vx2, padTop, vx2, padTop + outerCornerRadius);
    CGPathAddLineToPoint(crossPath, NULL, vx2, hy1 - innerFillet);
    CGPathAddQuadCurveToPoint(crossPath, NULL, vx2, hy1, vx2 + innerFillet, hy1);
    CGPathAddLineToPoint(crossPath, NULL, padRight - outerCornerRadius, hy1);
    CGPathAddQuadCurveToPoint(crossPath, NULL, padRight, hy1, padRight, hy1 + outerCornerRadius);
    CGPathAddLineToPoint(crossPath, NULL, padRight, hy2 - outerCornerRadius);
    CGPathAddQuadCurveToPoint(crossPath, NULL, padRight, hy2, padRight - outerCornerRadius, hy2);
    CGPathAddLineToPoint(crossPath, NULL, vx2 + innerFillet, hy2);
    CGPathAddQuadCurveToPoint(crossPath, NULL, vx2, hy2, vx2, hy2 + innerFillet);
    CGPathAddLineToPoint(crossPath, NULL, vx2, padBottom - outerCornerRadius);
    CGPathAddQuadCurveToPoint(crossPath, NULL, vx2, padBottom, vx2 - outerCornerRadius, padBottom);
    CGPathAddLineToPoint(crossPath, NULL, vx1 + outerCornerRadius, padBottom);
    CGPathAddQuadCurveToPoint(crossPath, NULL, vx1, padBottom, vx1, padBottom - outerCornerRadius);
    CGPathAddLineToPoint(crossPath, NULL, vx1, hy2 + innerFillet);
    CGPathAddQuadCurveToPoint(crossPath, NULL, vx1, hy2, vx1 - innerFillet, hy2);
    CGPathAddLineToPoint(crossPath, NULL, padLeft + outerCornerRadius, hy2);
    CGPathAddQuadCurveToPoint(crossPath, NULL, padLeft, hy2, padLeft, hy2 - outerCornerRadius);
    CGPathAddLineToPoint(crossPath, NULL, padLeft, hy1 + outerCornerRadius);
    CGPathAddQuadCurveToPoint(crossPath, NULL, padLeft, hy1, padLeft + outerCornerRadius, hy1);
    CGPathAddLineToPoint(crossPath, NULL, vx1 - innerFillet, hy1);
    CGPathAddQuadCurveToPoint(crossPath, NULL, vx1, hy1, vx1, hy1 - innerFillet);
    CGPathAddLineToPoint(crossPath, NULL, vx1, padTop + outerCornerRadius);
    CGPathAddQuadCurveToPoint(crossPath, NULL, vx1, padTop, vx1 + outerCornerRadius, padTop);
    CGPathCloseSubpath(crossPath);

    BOOL upPressed = (directionMask & SLDpadDirectionUp) != 0;
    BOOL downPressed = (directionMask & SLDpadDirectionDown) != 0;
    BOOL leftPressed = (directionMask & SLDpadDirectionLeft) != 0;
    BOOL rightPressed = (directionMask & SLDpadDirectionRight) != 0;
    BOOL anyPressed = (directionMask != SLDpadDirectionNone);

    // 1. Unified sculpted cross base fill (translucent dark glass)
    SLSetFillARGB(ctx, kSLGamepadColorIdleFill);
    CGContextAddPath(ctx, crossPath);
    CGContextFillPath(ctx);

    // 2. Highlighted arm glow for active cardinal or diagonal directions (clipped cleanly to cross)
    if (anyPressed) {
        CGContextSaveGState(ctx);
        CGContextAddPath(ctx, crossPath);
        CGContextClip(ctx);

        SLSetFillARGB(ctx, kSLGamepadColorPressedFill);
        if (upPressed) {
            CGContextFillRect(ctx, CGRectMake(vx1, padTop, vx2 - vx1, hy1 - padTop));
        }
        if (downPressed) {
            CGContextFillRect(ctx, CGRectMake(vx1, hy2, vx2 - vx1, padBottom - hy2));
        }
        if (leftPressed) {
            CGContextFillRect(ctx, CGRectMake(padLeft, hy1, vx1 - padLeft, hy2 - hy1));
        }
        if (rightPressed) {
            CGContextFillRect(ctx, CGRectMake(vx2, hy1, padRight - vx2, hy2 - hy1));
        }

        // Seamlessly bridge concave inner fillets when a diagonal pair is pressed
        if (upPressed && leftPressed) {
            CGContextFillRect(ctx, CGRectMake(vx1 - innerFillet, hy1 - innerFillet, innerFillet, innerFillet));
        }
        if (upPressed && rightPressed) {
            CGContextFillRect(ctx, CGRectMake(vx2, hy1 - innerFillet, innerFillet, innerFillet));
        }
        if (downPressed && leftPressed) {
            CGContextFillRect(ctx, CGRectMake(vx1 - innerFillet, hy2, innerFillet, innerFillet));
        }
        if (downPressed && rightPressed) {
            CGContextFillRect(ctx, CGRectMake(vx2, hy2, innerFillet, innerFillet));
        }

        // Subtle emerald tie-in across the center hub (drawn once so diagonals never double-blend)
        SLSetFillARGB(ctx, kDpadCenterActive);
        CGContextFillRect(ctx, CGRectMake(vx1, hy1, vx2 - vx1, hy2 - hy1));

        CGContextRestoreGState(ctx);
    }

    // 3. Subtle upper-edge glass sheen along top edges of top, left, and right arms
    CGFloat sheenInset = stroke * 1.15 + 0.5;
    CGContextSaveGState(ctx);
    SLSetStrokeARGB(ctx, anyPressed ? kSLGamepadColorPressedHighlight : kSLGamepadColorIdleHighlight);
    CGContextSetLineWidth(ctx, SLClampStroke(1.0, minDim));
    CGContextSetLineCap(ctx, kCGLineCapRound);
    CGContextBeginPath(ctx);
    if (vx2 - outerCornerRadius > vx1 + outerCornerRadius) {
        CGContextMoveToPoint(ctx, vx1 + outerCornerRadius, padTop + sheenInset);
        CGContextAddLineToPoint(ctx, vx2 - outerCornerRadius, padTop + sheenInset);
    }
    if (vx1 - innerFillet > padLeft + outerCornerRadius) {
        CGContextMoveToPoint(ctx, padLeft + outerCornerRadius, hy1 + sheenInset);
        CGContextAddLineToPoint(ctx, vx1 - innerFillet, hy1 + sheenInset);
    }
    if (padRight - outerCornerRadius > vx2 + innerFillet) {
        CGContextMoveToPoint(ctx, vx2 + innerFillet, hy1 + sheenInset);
        CGContextAddLineToPoint(ctx, padRight - outerCornerRadius, hy1 + sheenInset);
    }
    CGContextStrokePath(ctx);
    CGContextRestoreGState(ctx);

    // 4. Crisp hairline cross silhouette outline
    CGContextSaveGState(ctx);
    SLSetStrokeARGB(ctx, anyPressed ? kSLGamepadColorPressedRim : kSLGamepadColorIdleRim);
    CGContextSetLineWidth(ctx, stroke);
    CGContextSetLineJoin(ctx, kCGLineJoinRound);
    CGContextSetLineCap(ctx, kCGLineCapRound);
    CGContextAddPath(ctx, crossPath);
    CGContextStrokePath(ctx);
    CGContextRestoreGState(ctx);

    CGPathRelease(crossPath);

    // 5. Subtle recessed circular center dimple
    SLFillCircle(ctx, centerX, centerY, dimpleRadius, kDpadDimpleFill);
    SLStrokeCircle(ctx, centerX, centerY, dimpleRadius, SLClampStroke(1.0, minDim), kDpadDimpleRim);

    // 6. Four crisp directional triangle arrows
    CGFloat arrowHalfW = armMin * 0.21;
    CGFloat arrowH = armMin * 0.19;

    CGFloat upCy = padTop + (hy1 - padTop) * 0.48;
    SLDrawDirectionalArrow(ctx,
                           CGPointMake(centerX, upCy - arrowH * 0.55),
                           CGPointMake(centerX - arrowHalfW, upCy + arrowH * 0.45),
                           CGPointMake(centerX + arrowHalfW, upCy + arrowH * 0.45),
                           upPressed, minDim);

    CGFloat downCy = hy2 + (padBottom - hy2) * 0.52;
    SLDrawDirectionalArrow(ctx,
                           CGPointMake(centerX, downCy + arrowH * 0.55),
                           CGPointMake(centerX - arrowHalfW, downCy - arrowH * 0.45),
                           CGPointMake(centerX + arrowHalfW, downCy - arrowH * 0.45),
                           downPressed, minDim);

    CGFloat leftCx = padLeft + (vx1 - padLeft) * 0.48;
    SLDrawDirectionalArrow(ctx,
                           CGPointMake(leftCx - arrowH * 0.55, centerY),
                           CGPointMake(leftCx + arrowH * 0.45, centerY - arrowHalfW),
                           CGPointMake(leftCx + arrowH * 0.45, centerY + arrowHalfW),
                           leftPressed, minDim);

    CGFloat rightCx = vx2 + (padRight - vx2) * 0.52;
    SLDrawDirectionalArrow(ctx,
                           CGPointMake(rightCx + arrowH * 0.55, centerY),
                           CGPointMake(rightCx - arrowH * 0.45, centerY - arrowHalfW),
                           CGPointMake(rightCx - arrowH * 0.45, centerY + arrowHalfW),
                           rightPressed, minDim);
}

static CGFloat SLAnalogStickOuterRadius(CGFloat minDim) {
    CGFloat clickedStroke = SLClampStroke(2.0, minDim);
    return MAX(0.0, minDim * 0.5 - clickedStroke * 0.5 - 1.5);
}

static CGFloat SLAnalogStickCapVisualRadius(CGFloat capLayerMinDim) {
    CGFloat capRimStroke = SLClampStroke(1.75, capLayerMinDim);
    CGFloat margin = MAX(2.5, capRimStroke * 0.5 + 1.5);
    return MAX(0.0, capLayerMinDim * 0.5 - margin);
}

static void SLDrawAnalogStickBase(CGContextRef ctx, CGFloat w, CGFloat h, SLAnalogStickVisualState state) {
    CGFloat minDim = MIN(w, h);
    CGFloat cx = w * 0.5;
    CGFloat cy = h * 0.5;
    CGFloat outerStroke = SLClampStroke(1.5, minDim);
    CGFloat clickedStroke = SLClampStroke(2.0, minDim);
    CGFloat radiusComplete = SLAnalogStickOuterRadius(minDim);
    if (radiusComplete <= 1.0) {
        return;
    }
    CGFloat radiusDeadZone = minDim * 0.5 * 0.30;

    BOOL active = (state == SLAnalogStickVisualStateActive || state == SLAnalogStickVisualStateClicked);
    BOOL clicked = (state == SLAnalogStickVisualStateClicked);

    // 1. Outer base: soft translucent dark disc
    SLFillCircle(ctx, cx, cy, radiusComplete, clicked ? kStickBaseFillClicked : kStickBaseFillIdle);

    // 2. Outer base hairline ring
    uint32_t rimColor = clicked
        ? kSLGamepadColorPressedRim
        : (active ? kStickBaseRimActive : kSLGamepadColorIdleRim);
    SLStrokeCircle(ctx, cx, cy, radiusComplete, clicked ? clickedStroke : outerStroke, rimColor);

    // 3. Four subtle cardinal tick marks (N / S / E / W)
    CGFloat tickOuter = radiusComplete - outerStroke * 0.5 - 2.0;
    CGFloat tickLen = MAX(4.0, radiusComplete * 0.065);
    CGFloat tickInner = MAX(radiusDeadZone + 2.0, tickOuter - tickLen);
    if (tickOuter > tickInner) {
        CGContextSaveGState(ctx);
        SLSetStrokeARGB(ctx, clicked ? kSLGamepadColorPressedRim : kStickTickIdle);
        CGContextSetLineWidth(ctx, SLClampStroke(1.25, minDim));
        CGContextSetLineCap(ctx, kCGLineCapRound);
        CGContextBeginPath(ctx);
        // North
        CGContextMoveToPoint(ctx, cx, cy - tickOuter);
        CGContextAddLineToPoint(ctx, cx, cy - tickInner);
        // South
        CGContextMoveToPoint(ctx, cx, cy + tickOuter);
        CGContextAddLineToPoint(ctx, cx, cy + tickInner);
        // West
        CGContextMoveToPoint(ctx, cx - tickOuter, cy);
        CGContextAddLineToPoint(ctx, cx - tickInner, cy);
        // East
        CGContextMoveToPoint(ctx, cx + tickOuter, cy);
        CGContextAddLineToPoint(ctx, cx + tickInner, cy);
        CGContextStrokePath(ctx);
        CGContextRestoreGState(ctx);
    }

    // 4. Ultra-subtle deadzone indicator ring
    if (radiusDeadZone > 1.0) {
        SLStrokeCircle(ctx, cx, cy, radiusDeadZone, SLClampStroke(1.0, minDim), kStickDeadzoneRing);
    }
}

static void SLDrawAnalogStickCap(CGContextRef ctx, CGFloat w, CGFloat h, SLAnalogStickVisualState state) {
    CGFloat minDim = MIN(w, h);
    CGFloat cx = w * 0.5;
    CGFloat cy = h * 0.5;
    CGFloat capRimStroke = SLClampStroke(1.75, minDim);
    CGFloat visualCapRadius = SLAnalogStickCapVisualRadius(minDim);
    if (visualCapRadius <= 1.0) {
        return;
    }

    BOOL active = (state == SLAnalogStickVisualStateActive || state == SLAnalogStickVisualStateClicked);
    BOOL clicked = (state == SLAnalogStickVisualStateClicked);

    // Subtle elevation shadow beneath cap
    SLFillCircle(ctx, cx, cy + 1.5, visualCapRadius + 0.75, kStickCapShadow);

    // Frosted dark circular cap fill
    uint32_t capFillColor = clicked
        ? kStickCapFillClicked
        : (active ? kStickCapFillActive : kStickCapFillIdle);
    SLFillCircle(ctx, cx, cy, visualCapRadius, capFillColor);

    // Subtle top specular sheen arc on cap
    CGFloat sheenRadius = visualCapRadius - capRimStroke * 1.15;
    if (sheenRadius > 2.0) {
        SLStrokeArc(ctx, cx, cy, sheenRadius, 210.0, 120.0,
                    SLClampStroke(1.0, minDim),
                    active ? kSLGamepadColorPressedHighlight : kSLGamepadColorIdleHighlight);
    }

    // Subtle inner concave bevel ring
    CGFloat bevelRadius = visualCapRadius * 0.66;
    if (bevelRadius > 2.0) {
        SLStrokeCircle(ctx, cx, cy, bevelRadius,
                       SLClampStroke(1.1, minDim),
                       active ? kStickCapBevelActive : kStickCapBevelIdle);
    }

    // Crisp thumbstick cap rim (emerald when active or L3/R3 clicked)
    SLStrokeCircle(ctx, cx, cy, visualCapRadius, capRimStroke,
                   active ? kStickCapRimActive : kStickCapRimIdle);
}

#pragma mark - Bitmap Rendering & Cache

static NSCache<NSString *, SLCachedCGImage *> *SLCGImageCache(void) {
    static NSCache<NSString *, SLCachedCGImage *> *cache = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        cache = [[NSCache alloc] init];
        cache.countLimit = kArtCacheCountLimit;
    });
    return cache;
}

#if TARGET_OS_IPHONE
static NSCache<NSString *, UIImage *> *SLUIImageCache(void) {
    static NSCache<NSString *, UIImage *> *cache = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        cache = [[NSCache alloc] init];
        cache.countLimit = kArtCacheCountLimit;
    });
    return cache;
}
#endif

static CGImageRef _Nullable SLRenderOrFetchCachedCGImage(NSString *cacheKey,
                                                         CGSize size,
                                                         CGFloat scale,
                                                         void (^drawBlock)(CGContextRef ctx, CGFloat w, CGFloat h)) CF_RETURNS_RETAINED {
    if (!isfinite((double)size.width) || !isfinite((double)size.height) ||
        size.width <= 0.5 || size.height <= 0.5) {
        return NULL;
    }

    CGFloat clampedScale = SLClampScale(scale);
    NSInteger pixelW = (NSInteger)llround((double)(size.width * clampedScale));
    NSInteger pixelH = (NSInteger)llround((double)(size.height * clampedScale));
    if (pixelW < 1 || pixelH < 1) {
        return NULL;
    }
    if ((CGFloat)pixelW > kMaxBitmapDimensionPx) {
        pixelW = (NSInteger)kMaxBitmapDimensionPx;
    }
    if ((CGFloat)pixelH > kMaxBitmapDimensionPx) {
        pixelH = (NSInteger)kMaxBitmapDimensionPx;
    }

    NSCache<NSString *, SLCachedCGImage *> *cache = SLCGImageCache();
    SLCachedCGImage *hit = [cache objectForKey:cacheKey];
    if (hit != nil && hit.image != NULL) {
        return CGImageRetain(hit.image);
    }

    CGBitmapInfo bitmapInfo = (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big;
    CGContextRef ctx = CGBitmapContextCreate(NULL,
                                             (size_t)pixelW,
                                             (size_t)pixelH,
                                             8,
                                             (size_t)pixelW * 4,
                                             SLSharedSRGBColorSpace(),
                                             bitmapInfo);
    if (ctx == NULL) {
        return NULL;
    }

    CGContextSetAllowsAntialiasing(ctx, true);
    CGContextSetShouldAntialias(ctx, true);
    CGContextClearRect(ctx, CGRectMake(0.0, 0.0, (CGFloat)pixelW, (CGFloat)pixelH));

    // Flip to y-down logical points matching Android Canvas & UIKit geometry 1:1
    CGContextTranslateCTM(ctx, 0.0, (CGFloat)pixelH);
    CGContextScaleCTM(ctx, clampedScale, -clampedScale);

    CGFloat logicalW = (CGFloat)pixelW / clampedScale;
    CGFloat logicalH = (CGFloat)pixelH / clampedScale;
    drawBlock(ctx, logicalW, logicalH);

    CGImageRef image = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    if (image == NULL) {
        return NULL;
    }

    SLCachedCGImage *entry = [[SLCachedCGImage alloc] initWithCGImage:image];
    [cache setObject:entry forKey:cacheKey];
    return image;
}

static NSString *SLQuantizedSizeKey(CGSize size, CGFloat scale) {
    CGFloat clampedScale = SLClampScale(scale);
    NSInteger pixelW = MAX(1, MIN((NSInteger)kMaxBitmapDimensionPx, (NSInteger)llround((double)(size.width * clampedScale))));
    NSInteger pixelH = MAX(1, MIN((NSInteger)kMaxBitmapDimensionPx, (NSInteger)llround((double)(size.height * clampedScale))));
    NSInteger scaleInt = (NSInteger)llround((double)(clampedScale * 100.0));
    return [NSString stringWithFormat:@"%ldx%ld@%ld", (long)pixelW, (long)pixelH, (long)scaleInt];
}

@implementation SLVirtualGamepadArt

+ (NSString *)displayedLabelForElementKey:(NSString *)elementKey swapABXY:(BOOL)swapABXY {
    if (elementKey.length == 0) {
        return @"";
    }
    NSString *key = elementKey.lowercaseString;
    if ([key isEqualToString:kVirtualGamepadElementA]) return swapABXY ? @"B" : @"A";
    if ([key isEqualToString:kVirtualGamepadElementB]) return swapABXY ? @"A" : @"B";
    if ([key isEqualToString:kVirtualGamepadElementX]) return swapABXY ? @"Y" : @"X";
    if ([key isEqualToString:kVirtualGamepadElementY]) return swapABXY ? @"X" : @"Y";
    if ([key isEqualToString:kVirtualGamepadElementL1]) return @"L1";
    if ([key isEqualToString:kVirtualGamepadElementR1]) return @"R1";
    if ([key isEqualToString:kVirtualGamepadElementL2]) return @"L2";
    if ([key isEqualToString:kVirtualGamepadElementR2]) return @"R2";
    if ([key isEqualToString:kVirtualGamepadElementL3]) return @"L3";
    if ([key isEqualToString:kVirtualGamepadElementR3]) return @"R3";
    if ([key isEqualToString:kVirtualGamepadElementStart]) return @"START";
    if ([key isEqualToString:kVirtualGamepadElementSelect]) return @"SELECT";
    if ([key isEqualToString:kVirtualGamepadElementGuide]) return @"GUIDE";
    return elementKey.uppercaseString;
}

+ (uint32_t)faceAccentRGBForDisplayedLabel:(NSString *)label {
    NSString *trimmed = [label stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet].uppercaseString;
    if ([trimmed isEqualToString:@"B"]) return kSLGamepadFaceBAccentRGB;
    if ([trimmed isEqualToString:@"X"]) return kSLGamepadFaceXAccentRGB;
    if ([trimmed isEqualToString:@"Y"]) return kSLGamepadFaceYAccentRGB;
    return kSLGamepadFaceAAccentRGB;
}

+ (uint32_t)facePressedFillARGBForDisplayedLabel:(NSString *)label {
    NSString *trimmed = [label stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet].uppercaseString;
    if ([trimmed isEqualToString:@"B"]) return kSLGamepadFaceBPressedFill;
    if ([trimmed isEqualToString:@"X"]) return kSLGamepadFaceXPressedFill;
    if ([trimmed isEqualToString:@"Y"]) return kSLGamepadFaceYPressedFill;
    return kSLGamepadFaceAPressedFill;
}

+ (CGFloat)analogStickMaxVisualTravelForOuterSize:(CGFloat)outerSize {
    if (!isfinite((double)outerSize) || outerSize <= 0.0) {
        return 0.0;
    }
    CGFloat outerRadius = SLAnalogStickOuterRadius(outerSize);
    CGFloat capLayerSize = outerSize * kSLAnalogStickCapLayerRatio;
    CGFloat capRimStroke = SLClampStroke(1.75, capLayerSize);
    CGFloat visualCapRadius = SLAnalogStickCapVisualRadius(capLayerSize);
    return MAX(0.0, outerRadius - visualCapRadius - capRimStroke * 0.5);
}

+ (nullable CGImageRef)copyButtonCGImageForElementKey:(NSString *)elementKey
                                                 size:(CGSize)size
                                                scale:(CGFloat)scale
                                              pressed:(BOOL)pressed
                                             swapABXY:(BOOL)swapABXY {
    if (elementKey.length == 0) {
        return NULL;
    }
    NSString *key = elementKey.lowercaseString;
    SLButtonVisualStyle style = SLResolveButtonStyle(key);
    NSString *label = [self displayedLabelForElementKey:key swapABXY:swapABXY];
    NSString *cacheKey = [NSString stringWithFormat:@"btn:%@:%@:%d:%@",
                          key, label, pressed ? 1 : 0, SLQuantizedSizeKey(size, scale)];

    return SLRenderOrFetchCachedCGImage(cacheKey, size, scale, ^(CGContextRef ctx, CGFloat w, CGFloat h) {
        switch (style) {
            case SLButtonVisualStyleFace:
                SLDrawFaceButton(ctx, w, h, label, pressed);
                break;
            case SLButtonVisualStyleShoulderLeft:
                SLDrawShoulderButton(ctx, w, h, label, pressed, YES);
                break;
            case SLButtonVisualStyleShoulderRight:
                SLDrawShoulderButton(ctx, w, h, label, pressed, NO);
                break;
            case SLButtonVisualStyleStickClick:
                SLDrawStickClickButton(ctx, w, h, label, pressed);
                break;
            case SLButtonVisualStyleStart:
                SLDrawMenuPillButton(ctx, w, h, pressed, YES);
                break;
            case SLButtonVisualStyleSelect:
                SLDrawMenuPillButton(ctx, w, h, pressed, NO);
                break;
            case SLButtonVisualStyleGuide:
                SLDrawGuideButton(ctx, w, h, pressed);
                break;
            case SLButtonVisualStyleGeneric:
            default:
                SLDrawGenericButton(ctx, w, h, label, pressed);
                break;
        }
    });
}

+ (nullable CGImageRef)copyDpadCGImageForSize:(CGSize)size
                                        scale:(CGFloat)scale
                                directionMask:(SLDpadDirectionMask)directionMask {
    SLDpadDirectionMask masked = directionMask & (SLDpadDirectionLeft | SLDpadDirectionUp | SLDpadDirectionRight | SLDpadDirectionDown);
    NSString *cacheKey = [NSString stringWithFormat:@"dpad:%lu:%@",
                          (unsigned long)masked, SLQuantizedSizeKey(size, scale)];
    return SLRenderOrFetchCachedCGImage(cacheKey, size, scale, ^(CGContextRef ctx, CGFloat w, CGFloat h) {
        SLDrawDpad(ctx, w, h, masked);
    });
}

+ (nullable CGImageRef)copyAnalogStickBaseCGImageForSize:(CGSize)size
                                                   scale:(CGFloat)scale
                                                   state:(SLAnalogStickVisualState)state {
    NSString *cacheKey = [NSString stringWithFormat:@"stick_base:%ld:%@",
                          (long)state, SLQuantizedSizeKey(size, scale)];
    return SLRenderOrFetchCachedCGImage(cacheKey, size, scale, ^(CGContextRef ctx, CGFloat w, CGFloat h) {
        SLDrawAnalogStickBase(ctx, w, h, state);
    });
}

+ (nullable CGImageRef)copyAnalogStickCapCGImageForSize:(CGSize)size
                                                  scale:(CGFloat)scale
                                                  state:(SLAnalogStickVisualState)state {
    NSString *cacheKey = [NSString stringWithFormat:@"stick_cap:%ld:%@",
                          (long)state, SLQuantizedSizeKey(size, scale)];
    return SLRenderOrFetchCachedCGImage(cacheKey, size, scale, ^(CGContextRef ctx, CGFloat w, CGFloat h) {
        SLDrawAnalogStickCap(ctx, w, h, state);
    });
}

+ (void)clearCache {
    [SLCGImageCache() removeAllObjects];
#if TARGET_OS_IPHONE
    [SLUIImageCache() removeAllObjects];
#endif
}

#if TARGET_OS_IPHONE
+ (nullable UIImage *)buttonImageForElementKey:(NSString *)elementKey
                                          size:(CGSize)size
                                         scale:(CGFloat)scale
                                       pressed:(BOOL)pressed
                                      swapABXY:(BOOL)swapABXY {
    if (elementKey.length == 0) {
        return nil;
    }
    CGFloat clampedScale = SLClampScale(scale);
    NSString *key = elementKey.lowercaseString;
    NSString *label = [self displayedLabelForElementKey:key swapABXY:swapABXY];
    NSString *cacheKey = [NSString stringWithFormat:@"btn:%@:%@:%d:%@",
                          key, label, pressed ? 1 : 0, SLQuantizedSizeKey(size, clampedScale)];
    NSCache<NSString *, UIImage *> *cache = SLUIImageCache();
    UIImage *cached = [cache objectForKey:cacheKey];
    if (cached != nil) {
        return cached;
    }
    CGImageRef cg = [self copyButtonCGImageForElementKey:key size:size scale:clampedScale pressed:pressed swapABXY:swapABXY];
    if (cg == NULL) {
        return nil;
    }
    UIImage *img = [UIImage imageWithCGImage:cg scale:clampedScale orientation:UIImageOrientationUp];
    CGImageRelease(cg);
    if (img != nil) {
        [cache setObject:img forKey:cacheKey];
    }
    return img;
}

+ (nullable UIImage *)dpadImageForSize:(CGSize)size
                                 scale:(CGFloat)scale
                         directionMask:(SLDpadDirectionMask)directionMask {
    CGFloat clampedScale = SLClampScale(scale);
    SLDpadDirectionMask masked = directionMask & (SLDpadDirectionLeft | SLDpadDirectionUp | SLDpadDirectionRight | SLDpadDirectionDown);
    NSString *cacheKey = [NSString stringWithFormat:@"dpad:%lu:%@",
                          (unsigned long)masked, SLQuantizedSizeKey(size, clampedScale)];
    NSCache<NSString *, UIImage *> *cache = SLUIImageCache();
    UIImage *cached = [cache objectForKey:cacheKey];
    if (cached != nil) {
        return cached;
    }
    CGImageRef cg = [self copyDpadCGImageForSize:size scale:clampedScale directionMask:masked];
    if (cg == NULL) {
        return nil;
    }
    UIImage *img = [UIImage imageWithCGImage:cg scale:clampedScale orientation:UIImageOrientationUp];
    CGImageRelease(cg);
    if (img != nil) {
        [cache setObject:img forKey:cacheKey];
    }
    return img;
}

+ (nullable UIImage *)analogStickBaseImageForSize:(CGSize)size
                                            scale:(CGFloat)scale
                                            state:(SLAnalogStickVisualState)state {
    CGFloat clampedScale = SLClampScale(scale);
    NSString *cacheKey = [NSString stringWithFormat:@"stick_base:%ld:%@",
                          (long)state, SLQuantizedSizeKey(size, clampedScale)];
    NSCache<NSString *, UIImage *> *cache = SLUIImageCache();
    UIImage *cached = [cache objectForKey:cacheKey];
    if (cached != nil) {
        return cached;
    }
    CGImageRef cg = [self copyAnalogStickBaseCGImageForSize:size scale:clampedScale state:state];
    if (cg == NULL) {
        return nil;
    }
    UIImage *img = [UIImage imageWithCGImage:cg scale:clampedScale orientation:UIImageOrientationUp];
    CGImageRelease(cg);
    if (img != nil) {
        [cache setObject:img forKey:cacheKey];
    }
    return img;
}

+ (nullable UIImage *)analogStickCapImageForSize:(CGSize)size
                                           scale:(CGFloat)scale
                                           state:(SLAnalogStickVisualState)state {
    CGFloat clampedScale = SLClampScale(scale);
    NSString *cacheKey = [NSString stringWithFormat:@"stick_cap:%ld:%@",
                          (long)state, SLQuantizedSizeKey(size, clampedScale)];
    NSCache<NSString *, UIImage *> *cache = SLUIImageCache();
    UIImage *cached = [cache objectForKey:cacheKey];
    if (cached != nil) {
        return cached;
    }
    CGImageRef cg = [self copyAnalogStickCapCGImageForSize:size scale:clampedScale state:state];
    if (cg == NULL) {
        return nil;
    }
    UIImage *img = [UIImage imageWithCGImage:cg scale:clampedScale orientation:UIImageOrientationUp];
    CGImageRelease(cg);
    if (img != nil) {
        [cache setObject:img forKey:cacheKey];
    }
    return img;
}
#endif

@end
