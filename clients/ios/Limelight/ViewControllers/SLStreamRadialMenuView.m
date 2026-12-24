#import "SLStreamRadialMenuView.h"
#include <math.h>

const CGFloat kSLRadialMenuDefaultOuterDiameter     = 224.0;
const CGFloat kSLRadialMenuMinOuterDiameter         = 176.0;
const CGFloat kSLRadialMenuDefaultMargin            = 14.0;
const CGFloat kSLRadialMenuDeadzoneRadius           = 30.0;
const CGFloat kSLRadialMenuMaxReachRadius           = 220.0;
const CGFloat kSLRadialMenuOuterOrbitRadius         = 144.0;
const CGFloat kSLRadialMenuOuterSatelliteHalfExtent = 26.0;
const CGFloat kSLRadialMenuInnerOuterBoundaryRadius = 112.0;

enum { kSLRadialMaxOuterSatellites = 8 };

static double SLWrapAngleToPi(double angle) {
    double twoPi = 2.0 * M_PI;
    double wrapped = fmod(angle + M_PI, twoPi);
    if (wrapped < 0.0) {
        wrapped += twoPi;
    }
    return wrapped - M_PI;
}

CGPoint SLRadialMenuClampCenter(CGPoint anchor, CGRect bounds, CGFloat wheelRadius, CGFloat margin) {
    if (CGRectIsNull(bounds) || CGRectIsEmpty(bounds)) {
        return anchor;
    }
    CGFloat safeRadius = (isfinite(wheelRadius) && wheelRadius > 0.0) ? wheelRadius : 0.0;
    CGFloat safeMargin = (isfinite(margin) && margin > 0.0) ? margin : 0.0;
    CGFloat extent = safeRadius + safeMargin;

    CGFloat ax = isfinite(anchor.x) ? anchor.x : CGRectGetMidX(bounds);
    CGFloat ay = isfinite(anchor.y) ? anchor.y : CGRectGetMidY(bounds);

    CGFloat clampedX;
    if (CGRectGetWidth(bounds) <= extent * 2.0) {
        clampedX = CGRectGetMidX(bounds);
    } else {
        CGFloat minX = CGRectGetMinX(bounds) + extent;
        CGFloat maxX = CGRectGetMaxX(bounds) - extent;
        clampedX = MIN(maxX, MAX(minX, ax));
    }

    CGFloat clampedY;
    if (CGRectGetHeight(bounds) <= extent * 2.0) {
        clampedY = CGRectGetMidY(bounds);
    } else {
        CGFloat minY = CGRectGetMinY(bounds) + extent;
        CGFloat maxY = CGRectGetMaxY(bounds) - extent;
        clampedY = MIN(maxY, MAX(minY, ay));
    }

    return CGPointMake(clampedX, clampedY);
}

CGPoint SLRadialMenuClampCenterForDualRing(CGPoint anchor,
                                           CGRect bounds,
                                           CGFloat innerWheelRadius,
                                           CGFloat outerArcReach,
                                           CGFloat margin) {
    CGFloat safeInner = (isfinite(innerWheelRadius) && innerWheelRadius > 0.0) ? innerWheelRadius : 0.0;
    CGFloat safeOuter = (isfinite(outerArcReach) && outerArcReach > 0.0) ? outerArcReach : 0.0;
    CGFloat effectiveRadius = MAX(safeInner, safeOuter);
    return SLRadialMenuClampCenter(anchor, bounds, effectiveRadius, margin);
}

NSInteger SLRadialMenuSlotIndexForVector(CGVector delta,
                                         CGFloat deadzoneRadius,
                                         CGFloat maxReachRadius,
                                         NSInteger slotCount) {
    if (slotCount <= 0 || !isfinite(delta.dx) || !isfinite(delta.dy)) {
        return -1;
    }
    double dist = hypot((double)delta.dx, (double)delta.dy);
    double deadzone = (isfinite(deadzoneRadius) && deadzoneRadius > 0.0) ? (double)deadzoneRadius : 0.0;
    if (dist < deadzone) {
        return -1;
    }
    if (isfinite(maxReachRadius) && maxReachRadius > 0.0 && dist > (double)maxReachRadius) {
        return -1;
    }

    double twoPi = 2.0 * M_PI;
    double sector = twoPi / (double)slotCount;
    double angle = atan2((double)delta.dy, (double)delta.dx);
    // Slot 0 sits directly at top (-90 deg = -pi/2), increasing clockwise in screen coordinates (+y down).
    double shifted = angle + M_PI_2 + (sector * 0.5);
    shifted = fmod(shifted, twoPi);
    if (shifted < 0.0) {
        shifted += twoPi;
    }
    NSInteger index = (NSInteger)floor(shifted / sector);
    if (index < 0) index = 0;
    if (index >= slotCount) index = index % slotCount;
    return index;
}

static double SLOuterArcMaxBoundaryViolation(double centerAngleRad,
                                             double deltaRad,
                                             NSInteger count,
                                             double spacingRad,
                                             CGPoint wheelCenter,
                                             double outerRadius,
                                             double minX,
                                             double maxX,
                                             double minY,
                                             double maxY) {
    double maxViolation = 0.0;
    double halfCountOffset = 0.5 * (double)(count - 1);
    for (NSInteger i = 0; i < count; i++) {
        double angle = centerAngleRad + deltaRad + ((double)i - halfCountOffset) * spacingRad;
        double px = (double)wheelCenter.x + outerRadius * cos(angle);
        double py = (double)wheelCenter.y + outerRadius * sin(angle);
        if (px < minX) maxViolation = fmax(maxViolation, minX - px);
        if (px > maxX) maxViolation = fmax(maxViolation, px - maxX);
        if (py < minY) maxViolation = fmax(maxViolation, minY - py);
        if (py > maxY) maxViolation = fmax(maxViolation, py - maxY);
    }
    return maxViolation;
}

NSInteger SLRadialMenuOuterSlotAngles(CGFloat centerAngleRad,
                                      NSInteger count,
                                      CGFloat spacingRad,
                                      CGPoint wheelCenter,
                                      CGFloat outerRadius,
                                      CGFloat satelliteHalfExtent,
                                      CGRect safeBounds,
                                      CGFloat margin,
                                      CGFloat *outAngles) {
    if (outAngles == NULL || count <= 0 || count > kSLRadialMaxOuterSatellites ||
        !isfinite(centerAngleRad) || !isfinite(spacingRad) || spacingRad <= 0.0) {
        return 0;
    }

    double bestDelta = 0.0;
    BOOL hasBounds = (!CGRectIsNull(safeBounds) && !CGRectIsEmpty(safeBounds) &&
                      isfinite(wheelCenter.x) && isfinite(wheelCenter.y) &&
                      isfinite(outerRadius) && outerRadius > 0.0);

    if (hasBounds) {
        double safeHalf = (isfinite(satelliteHalfExtent) && satelliteHalfExtent > 0.0) ? (double)satelliteHalfExtent : 0.0;
        double safeMargin = (isfinite(margin) && margin > 0.0) ? (double)margin : 0.0;
        double inset = safeHalf + safeMargin;

        double minX = (double)CGRectGetMinX(safeBounds) + inset;
        double maxX = (double)CGRectGetMaxX(safeBounds) - inset;
        if (minX > maxX) {
            minX = maxX = (double)CGRectGetMidX(safeBounds);
        }
        double minY = (double)CGRectGetMinY(safeBounds) + inset;
        double maxY = (double)CGRectGetMaxY(safeBounds) - inset;
        if (minY > maxY) {
            minY = maxY = (double)CGRectGetMidY(safeBounds);
        }

        double bestViolation = SLOuterArcMaxBoundaryViolation((double)centerAngleRad, 0.0, count, (double)spacingRad,
                                                              wheelCenter, (double)outerRadius,
                                                              minX, maxX, minY, maxY);
        if (bestViolation > 0.01) {
            // Search smallest angular shift (up to +/-90 deg in 2-deg steps) that keeps every satellite inside safeBounds.
            const double stepRad = 2.0 * M_PI / 180.0;
            for (int step = 1; step <= 45; step++) {
                double candidateDeltas[2] = { step * stepRad, -step * stepRad };
                BOOL foundFit = NO;
                for (int c = 0; c < 2; c++) {
                    double cand = candidateDeltas[c];
                    double v = SLOuterArcMaxBoundaryViolation((double)centerAngleRad, cand, count, (double)spacingRad,
                                                              wheelCenter, (double)outerRadius,
                                                              minX, maxX, minY, maxY);
                    if (v < bestViolation - 0.001) {
                        bestViolation = v;
                        bestDelta = cand;
                    }
                    if (v <= 0.01) {
                        bestDelta = cand;
                        foundFit = YES;
                        break;
                    }
                }
                if (foundFit) {
                    break;
                }
            }
        }
    }

    double halfCountOffset = 0.5 * (double)(count - 1);
    for (NSInteger i = 0; i < count; i++) {
        double angle = (double)centerAngleRad + bestDelta + ((double)i - halfCountOffset) * (double)spacingRad;
        outAngles[i] = (CGFloat)angle;
    }
    return count;
}

NSInteger SLRadialMenuOuterSlotIndexForPoint(CGPoint point,
                                             CGPoint wheelCenter,
                                             const CGFloat *outerAngles,
                                             NSInteger count,
                                             CGFloat outerRadius,
                                             CGFloat innerBoundaryRadius,
                                             CGFloat maxReachRadius,
                                             CGFloat maxAngularDistanceRad) {
    (void)outerRadius;
    if (outerAngles == NULL || count <= 0 ||
        !isfinite(point.x) || !isfinite(point.y) ||
        !isfinite(wheelCenter.x) || !isfinite(wheelCenter.y)) {
        return -1;
    }

    double dx = (double)point.x - (double)wheelCenter.x;
    double dy = (double)point.y - (double)wheelCenter.y;
    double dist = hypot(dx, dy);

    double innerBound = (isfinite(innerBoundaryRadius) && innerBoundaryRadius > 0.0) ? (double)innerBoundaryRadius : 0.0;
    if (dist < innerBound) {
        return -1;
    }
    if (isfinite(maxReachRadius) && maxReachRadius > 0.0 && dist > (double)maxReachRadius) {
        return -1;
    }

    double pointAngle = atan2(dy, dx);
    double maxAngular = (isfinite(maxAngularDistanceRad) && maxAngularDistanceRad > 0.0)
        ? (double)maxAngularDistanceRad
        : (28.0 * M_PI / 180.0);

    NSInteger bestIndex = -1;
    double bestAbsDiff = maxAngular + 1e-6;
    for (NSInteger i = 0; i < count; i++) {
        if (!isfinite(outerAngles[i])) continue;
        double diff = fabs(SLWrapAngleToPi(pointAngle - (double)outerAngles[i]));
        if (diff <= maxAngular && diff < bestAbsDiff) {
            bestAbsDiff = diff;
            bestIndex = i;
        }
    }
    return bestIndex;
}

#if TARGET_OS_IPHONE && !TARGET_OS_TV

static const CGFloat kSLRadialSlideEngageDistance = 12.0;

static NSString *RadialLocalized(NSString *key) {
    return NSLocalizedStringFromTable(key, @"StreamTarget", nil);
}

static UIColor *RadialEmerald(void) {
    return [UIColor colorWithRed:52.0 / 255.0 green:211.0 / 255.0 blue:153.0 / 255.0 alpha:1.0]; // #34D399
}

static UIColor *RadialAmber(void) {
    return [UIColor colorWithRed:245.0 / 255.0 green:158.0 / 255.0 blue:11.0 / 255.0 alpha:1.0]; // #F59E0B
}

static UIColor *RadialCoral(void) {
    return [UIColor colorWithRed:248.0 / 255.0 green:113.0 / 255.0 blue:113.0 / 255.0 alpha:1.0]; // #F87171
}

static CGFloat SLInnerSlotAngleRad(SLStreamRadialSlot slot) {
    return (CGFloat)(-M_PI_2) + (CGFloat)slot * (CGFloat)((2.0 * M_PI) / (double)SLStreamRadialSlotCount);
}

static BOOL SLInnerSlotHasOuterArc(SLStreamRadialSlot slot) {
    switch (slot) {
        case SLStreamRadialSlotGamepad:
        case SLStreamRadialSlotDisplay:
        case SLStreamRadialSlotControls:
        case SLStreamRadialSlotMic:
            return YES;
        case SLStreamRadialSlotKeyboard:
        case SLStreamRadialSlotDisconnect:
        case SLStreamRadialSlotCount:
            return NO;
    }
}

static SLStreamRadialAction SLPrimaryActionForInnerSlot(SLStreamRadialSlot slot) {
    switch (slot) {
        case SLStreamRadialSlotKeyboard:   return SLStreamRadialActionToggleKeyboard;
        case SLStreamRadialSlotGamepad:    return SLStreamRadialActionGamepadToggle;
        case SLStreamRadialSlotDisplay:    return SLStreamRadialActionDisplayQuality;
        case SLStreamRadialSlotDisconnect: return SLStreamRadialActionDisconnect;
        case SLStreamRadialSlotControls:   return SLStreamRadialActionControlsShortcuts;
        case SLStreamRadialSlotMic:        return SLStreamRadialActionMicToggle;
        case SLStreamRadialSlotCount:      return SLStreamRadialActionToggleKeyboard;
    }
}

@interface SLRadialOuterSpec : NSObject
@property (nonatomic) SLStreamRadialAction action;
@property (nonatomic, copy) NSString *title;
@property (nonatomic, copy) NSString *symbolName;
@property (nonatomic, copy) NSString *accessibilityId;
@property (nonatomic) BOOL active;
@property (nonatomic, strong, nullable) UIColor *accentColor;
@end

@implementation SLRadialOuterSpec
@end

@interface SLRadialCenterHubView : UIView
@property (nonatomic, copy, nullable) void (^onAccessibilityActivate)(void);
@end

@implementation SLRadialCenterHubView

- (BOOL)accessibilityActivate {
    if (self.onAccessibilityActivate) {
        self.onAccessibilityActivate();
        return YES;
    }
    return NO;
}

@end

@interface SLRadialSlotItemView : UIView
@property (nonatomic, readonly) SLStreamRadialSlot slot;
@property (nonatomic, readonly) UIView *iconCircle;
@property (nonatomic, readonly) UIImageView *iconView;
@property (nonatomic, readonly) UILabel *titleLabel;
@property (nonatomic, readonly) UIView *outerArcDot;
@property (nonatomic, copy, nullable) void (^onAccessibilityActivate)(SLStreamRadialSlot slot);
- (instancetype)initWithSlot:(SLStreamRadialSlot)slot title:(NSString *)title;
@end

@implementation SLRadialSlotItemView

- (instancetype)initWithSlot:(SLStreamRadialSlot)slot title:(NSString *)title {
    if ((self = [super initWithFrame:CGRectMake(0.0, 0.0, 62.0, 58.0)])) {
        _slot = slot;
        self.userInteractionEnabled = NO;
        self.backgroundColor = UIColor.clearColor;

        _iconCircle = [[UIView alloc] initWithFrame:CGRectMake(10.0, 0.0, 42.0, 42.0)];
        _iconCircle.layer.cornerRadius = 21.0;
        _iconCircle.layer.borderWidth = 0.75;
        _iconCircle.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.16].CGColor;
        _iconCircle.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.08];
        [self addSubview:_iconCircle];

        _iconView = [[UIImageView alloc] initWithFrame:CGRectMake(10.0, 10.0, 22.0, 22.0)];
        _iconView.contentMode = UIViewContentModeScaleAspectFit;
        [_iconCircle addSubview:_iconView];

        _titleLabel = [[UILabel alloc] initWithFrame:CGRectMake(0.0, 44.0, 62.0, 14.0)];
        _titleLabel.text = title;
        _titleLabel.font = [UIFont systemFontOfSize:10.5 weight:UIFontWeightMedium];
        _titleLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.88];
        _titleLabel.textAlignment = NSTextAlignmentCenter;
        _titleLabel.adjustsFontSizeToFitWidth = YES;
        _titleLabel.minimumScaleFactor = 0.78;
        _titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
        [self addSubview:_titleLabel];

        // Subtle 4pt rim dot signaling expandable outer satellite arc
        _outerArcDot = [[UIView alloc] initWithFrame:CGRectMake(0.0, 0.0, 4.5, 4.5)];
        _outerArcDot.layer.cornerRadius = 2.25;
        _outerArcDot.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.55];
        _outerArcDot.hidden = !SLInnerSlotHasOuterArc(slot);
        [self addSubview:_outerArcDot];

        CGFloat angle = SLInnerSlotAngleRad(slot);
        CGPoint circleCenter = _iconCircle.center;
        _outerArcDot.center = CGPointMake(circleCenter.x + 25.0 * cos(angle),
                                          circleCenter.y + 25.0 * sin(angle));

        self.isAccessibilityElement = YES;
        self.accessibilityTraits = UIAccessibilityTraitButton;
        self.accessibilityLabel = title;
    }
    return self;
}

- (BOOL)accessibilityActivate {
    if (self.onAccessibilityActivate) {
        self.onAccessibilityActivate(_slot);
        return YES;
    }
    return NO;
}

@end

@interface SLRadialOuterSatelliteView : UIView
@property (nonatomic, readonly) SLStreamRadialAction action;
@property (nonatomic, readonly) UIView *pillCircle;
@property (nonatomic, readonly) UIImageView *iconView;
@property (nonatomic, readonly) UILabel *titleLabel;
@property (nonatomic, copy, nullable) void (^onAccessibilityActivate)(SLStreamRadialAction action);
- (instancetype)initWithSpec:(SLRadialOuterSpec *)spec;
@end

@implementation SLRadialOuterSatelliteView

- (instancetype)initWithSpec:(SLRadialOuterSpec *)spec {
    if ((self = [super initWithFrame:CGRectMake(0.0, 0.0, 56.0, 54.0)])) {
        _action = spec.action;
        self.userInteractionEnabled = NO;
        self.backgroundColor = UIColor.clearColor;
        self.clipsToBounds = NO;

        _pillCircle = [[UIView alloc] initWithFrame:CGRectMake(8.0, 0.0, 40.0, 40.0)];
        _pillCircle.layer.cornerRadius = 20.0;
        _pillCircle.layer.borderWidth = 0.75;
        _pillCircle.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.24].CGColor;
        _pillCircle.backgroundColor = [UIColor colorWithRed:14.0 / 255.0 green:21.0 / 255.0 blue:19.0 / 255.0 alpha:0.88];
        _pillCircle.layer.shadowColor = UIColor.blackColor.CGColor;
        _pillCircle.layer.shadowOpacity = 0.42;
        _pillCircle.layer.shadowRadius = 10.0;
        _pillCircle.layer.shadowOffset = CGSizeMake(0.0, 4.0);
        [self addSubview:_pillCircle];

        _iconView = [[UIImageView alloc] initWithFrame:CGRectMake(10.0, 10.0, 20.0, 20.0)];
        _iconView.contentMode = UIViewContentModeScaleAspectFit;
        [_pillCircle addSubview:_iconView];

        _titleLabel = [[UILabel alloc] initWithFrame:CGRectMake(-2.0, 41.0, 60.0, 13.0)];
        _titleLabel.text = spec.title;
        _titleLabel.font = [UIFont systemFontOfSize:10.0 weight:UIFontWeightSemibold];
        _titleLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.94];
        _titleLabel.textAlignment = NSTextAlignmentCenter;
        _titleLabel.adjustsFontSizeToFitWidth = YES;
        _titleLabel.minimumScaleFactor = 0.75;
        _titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
        _titleLabel.layer.shadowColor = UIColor.blackColor.CGColor;
        _titleLabel.layer.shadowOpacity = 0.85;
        _titleLabel.layer.shadowRadius = 3.0;
        _titleLabel.layer.shadowOffset = CGSizeMake(0.0, 1.0);
        [self addSubview:_titleLabel];

        self.isAccessibilityElement = YES;
        self.accessibilityTraits = UIAccessibilityTraitButton | (spec.active ? UIAccessibilityTraitSelected : 0);
        self.accessibilityLabel = spec.title;
        self.accessibilityIdentifier = spec.accessibilityId;
    }
    return self;
}

- (BOOL)accessibilityActivate {
    if (self.onAccessibilityActivate) {
        self.onAccessibilityActivate(_action);
        return YES;
    }
    return NO;
}

@end

@implementation SLStreamRadialMenuView {
    UIView *_scrimView;
    UIView *_wheelContainer;
    UIView *_glassDisc;
    UIVisualEffectView *_blurView;
    UIView *_tintOverlay;
    CAShapeLayer *_innerRingLayer;
    CAShapeLayer *_activeArcLayer;
    SLRadialCenterHubView *_centerHub;
    UIImageView *_centerCloseGlyph;
    NSArray<SLRadialSlotItemView *> *_slotViews;

    UIView *_outerArcHost;
    NSArray<SLRadialOuterSatelliteView *> *_outerSatelliteViews;
    NSArray<SLRadialOuterSpec *> *_outerSpecs;
    CGFloat _outerAngles[kSLRadialMaxOuterSatellites];
    NSInteger _outerCount;
    NSUInteger _outerGeneration;

    UISelectionFeedbackGenerator *_selectionFeedback;

    BOOL _presented;
    BOOL _pendingDismissCompletion;
    BOOL _slideMode;
    BOOL _slideEngaged;
    CGPoint _slideStartPoint;
    CGPoint _anchorCenter;
    CGPoint _resolvedCenter;
    CGRect _safeBounds;

    CGFloat _outerDiameter;
    CGFloat _innerOrbitRadius;
    CGFloat _outerOrbitRadius;
    CGFloat _outerSatelliteHalfExtent;
    CGFloat _innerOuterBoundaryRadius;
    CGFloat _outerMaxReachRadius;

    NSInteger _hoveredInnerSlot;
    NSInteger _expandedInnerSlot;
    NSInteger _hoveredOuterIndex;
    BOOL _hoveringCenter;
    BOOL _hasArcAngle;
    CGFloat _currentArcAngle;

    UITouch *_tapTouch;
    CGPoint _tapTouchDownPoint;
    BOOL _tapStartedOnInteractive;
    NSInteger _expandedSlotAtTouchDown;
    NSInteger _initialInnerSlotAtTouchDown;
    BOOL _touchMovedToOuter;
}

- (instancetype)initWithFrame:(CGRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.backgroundColor = UIColor.clearColor;
        self.hidden = YES;
        self.accessibilityIdentifier = @"stream-radial-menu-overlay";
        self.accessibilityViewIsModal = YES;

        _hoveredInnerSlot = -1;
        _expandedInnerSlot = -1;
        _hoveredOuterIndex = -1;
        _expandedSlotAtTouchDown = -1;
        _initialInnerSlotAtTouchDown = -1;

        _outerDiameter = kSLRadialMenuDefaultOuterDiameter;
        _innerOrbitRadius = 78.0;
        _outerOrbitRadius = kSLRadialMenuOuterOrbitRadius;
        _outerSatelliteHalfExtent = kSLRadialMenuOuterSatelliteHalfExtent;
        _innerOuterBoundaryRadius = kSLRadialMenuInnerOuterBoundaryRadius;
        _outerMaxReachRadius = kSLRadialMenuMaxReachRadius;
        _selectionFeedback = [[UISelectionFeedbackGenerator alloc] init];

        // 1. Subtle dark scrim
        _scrimView = [[UIView alloc] initWithFrame:self.bounds];
        _scrimView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        _scrimView.backgroundColor = [UIColor colorWithWhite:0.0 alpha:0.26];
        _scrimView.alpha = 0.0;
        _scrimView.userInteractionEnabled = NO;
        [self addSubview:_scrimView];

        // 2. Wheel container (hosts inner dark-glass disc + outer satellite layer)
        _wheelContainer = [[UIView alloc] initWithFrame:CGRectMake(0.0, 0.0, _outerDiameter, _outerDiameter)];
        _wheelContainer.backgroundColor = UIColor.clearColor;
        _wheelContainer.clipsToBounds = NO;
        _wheelContainer.layer.shadowColor = UIColor.blackColor.CGColor;
        _wheelContainer.layer.shadowOpacity = 0.44;
        _wheelContainer.layer.shadowRadius = 22.0;
        _wheelContainer.layer.shadowOffset = CGSizeMake(0.0, 8.0);
        _wheelContainer.accessibilityIdentifier = @"stream-radial-wheel";
        [self addSubview:_wheelContainer];

        _glassDisc = [[UIView alloc] initWithFrame:_wheelContainer.bounds];
        _glassDisc.userInteractionEnabled = NO;
        _glassDisc.clipsToBounds = YES;
        _glassDisc.layer.borderWidth = 0.75;
        _glassDisc.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.18].CGColor;
        [_wheelContainer addSubview:_glassDisc];

        _blurView = [[UIVisualEffectView alloc] initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemUltraThinMaterialDark]];
        _blurView.frame = _glassDisc.bounds;
        _blurView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        [_glassDisc addSubview:_blurView];

        _tintOverlay = [[UIView alloc] initWithFrame:_glassDisc.bounds];
        _tintOverlay.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        _tintOverlay.backgroundColor = [UIColor colorWithRed:14.0 / 255.0 green:20.0 / 255.0 blue:18.0 / 255.0 alpha:0.60];
        [_glassDisc addSubview:_tintOverlay];

        // Subtle inner separator ring separating center hub from slot orbit
        _innerRingLayer = [CAShapeLayer layer];
        _innerRingLayer.fillColor = UIColor.clearColor.CGColor;
        _innerRingLayer.strokeColor = [UIColor colorWithWhite:1.0 alpha:0.10].CGColor;
        _innerRingLayer.lineWidth = 0.75;
        [_wheelContainer.layer addSublayer:_innerRingLayer];

        // Dynamic 60-degree emerald active arc tracking hovered/expanded inner slot
        _activeArcLayer = [CAShapeLayer layer];
        _activeArcLayer.fillColor = UIColor.clearColor.CGColor;
        _activeArcLayer.strokeColor = RadialEmerald().CGColor;
        _activeArcLayer.lineWidth = 3.0;
        _activeArcLayer.lineCap = kCALineCapRound;
        _activeArcLayer.shadowColor = RadialEmerald().CGColor;
        _activeArcLayer.shadowRadius = 7.0;
        _activeArcLayer.shadowOpacity = 0.85;
        _activeArcLayer.shadowOffset = CGSizeZero;
        _activeArcLayer.opacity = 0.0;
        [_wheelContainer.layer addSublayer:_activeArcLayer];

        // Outer satellite arc host (unclipped, centered on _wheelContainer)
        _outerArcHost = [[UIView alloc] initWithFrame:_wheelContainer.bounds];
        _outerArcHost.backgroundColor = UIColor.clearColor;
        _outerArcHost.clipsToBounds = NO;
        _outerArcHost.userInteractionEnabled = NO;
        [_wheelContainer addSubview:_outerArcHost];

        // Pure minimalist center hub (44x44pt, ONLY xmark glyph, NO center text label)
        __weak typeof(self) weakSelf = self;
        _centerHub = [[SLRadialCenterHubView alloc] initWithFrame:CGRectMake(0.0, 0.0, 44.0, 44.0)];
        _centerHub.userInteractionEnabled = NO;
        _centerHub.backgroundColor = [UIColor colorWithRed:20.0 / 255.0 green:28.0 / 255.0 blue:25.0 / 255.0 alpha:0.86];
        _centerHub.layer.cornerRadius = 22.0;
        _centerHub.layer.borderWidth = 0.75;
        _centerHub.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.20].CGColor;
        _centerHub.accessibilityIdentifier = @"stream-radial-center-close";
        _centerHub.isAccessibilityElement = YES;
        _centerHub.accessibilityTraits = UIAccessibilityTraitButton;
        _centerHub.accessibilityLabel = RadialLocalized(@"radial.close.accessibility");
        _centerHub.onAccessibilityActivate = ^{
            [weakSelf dismissAnimated:YES];
        };
        [_wheelContainer addSubview:_centerHub];

        UIImageSymbolConfiguration *closeConfig = [UIImageSymbolConfiguration configurationWithPointSize:15.0 weight:UIImageSymbolWeightSemibold];
        _centerCloseGlyph = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"xmark" withConfiguration:closeConfig]];
        _centerCloseGlyph.tintColor = [UIColor colorWithWhite:1.0 alpha:0.88];
        _centerCloseGlyph.contentMode = UIViewContentModeScaleAspectFit;
        _centerCloseGlyph.frame = CGRectMake(13.0, 13.0, 18.0, 18.0);
        [_centerHub addSubview:_centerCloseGlyph];

        // 6 clockwise inner slots from top (-90 deg)
        NSArray<NSString *> *titles = @[
            RadialLocalized(@"radial.slot.keyboard"),
            RadialLocalized(@"radial.slot.gamepad"),
            RadialLocalized(@"radial.slot.display"),
            RadialLocalized(@"radial.slot.disconnect"),
            RadialLocalized(@"radial.slot.controls"),
            RadialLocalized(@"radial.slot.mic"),
        ];
        NSArray<NSString *> *ids = @[
            @"radial-slot-keyboard",
            @"radial-slot-gamepad",
            @"radial-slot-display",
            @"radial-slot-disconnect",
            @"radial-slot-controls",
            @"radial-slot-mic",
        ];
        NSMutableArray<SLRadialSlotItemView *> *items = [NSMutableArray arrayWithCapacity:SLStreamRadialSlotCount];
        for (NSInteger i = 0; i < SLStreamRadialSlotCount; i++) {
            SLRadialSlotItemView *item = [[SLRadialSlotItemView alloc] initWithSlot:(SLStreamRadialSlot)i title:titles[i]];
            item.accessibilityIdentifier = ids[i];
            item.onAccessibilityActivate = ^(SLStreamRadialSlot selectedSlot) {
                SLStreamRadialMenuView *strongSelf = weakSelf;
                if (!strongSelf || !strongSelf->_presented) return;
                if (SLInnerSlotHasOuterArc(selectedSlot) && strongSelf->_expandedInnerSlot != selectedSlot) {
                    [strongSelf expandOuterArcForSlot:selectedSlot animated:YES];
                    [strongSelf refreshAllAppearancesAnimated:YES];
                } else {
                    [strongSelf triggerActionAndDismiss:SLPrimaryActionForInnerSlot(selectedSlot)];
                }
            };
            [_wheelContainer addSubview:item];
            [items addObject:item];
        }
        _slotViews = items;

        [self rebuildWheelGeometryForSafeBounds:CGRectMake(0.0, 0.0, 400.0, 800.0)];
        [self refreshAllAppearancesAnimated:NO];
    }
    return self;
}

- (BOOL)isPresented {
    return _presented;
}

#pragma mark - Dual-Ring Geometry & Scaling

- (void)rebuildWheelGeometryForSafeBounds:(CGRect)safeBounds {
    CGFloat minDim = MIN(CGRectGetWidth(safeBounds), CGRectGetHeight(safeBounds));
    CGFloat scale = 1.0;
    if (minDim > 0.0) {
        CGFloat nominalReach = kSLRadialMenuOuterOrbitRadius + kSLRadialMenuOuterSatelliteHalfExtent; // 170pt
        CGFloat availableReach = (minDim - kSLRadialMenuDefaultMargin * 2.0) * 0.5;
        if (availableReach < nominalReach) {
            scale = MIN(1.0, MAX(0.76, availableReach / nominalReach));
        }
    }

    _outerDiameter = MIN(kSLRadialMenuDefaultOuterDiameter,
                         MAX(kSLRadialMenuMinOuterDiameter, round(kSLRadialMenuDefaultOuterDiameter * scale)));
    CGFloat innerRadius = _outerDiameter * 0.5;
    _innerOrbitRadius = round(78.0 * (_outerDiameter / kSLRadialMenuDefaultOuterDiameter));
    _outerSatelliteHalfExtent = round(kSLRadialMenuOuterSatelliteHalfExtent * scale);
    _outerOrbitRadius = MAX(innerRadius + 26.0, round(kSLRadialMenuOuterOrbitRadius * scale));
    _innerOuterBoundaryRadius = innerRadius;
    _outerMaxReachRadius = MAX(_outerOrbitRadius + 56.0, round(kSLRadialMenuMaxReachRadius * scale));

    _wheelContainer.bounds = CGRectMake(0.0, 0.0, _outerDiameter, _outerDiameter);
    _wheelContainer.layer.shadowPath = [UIBezierPath bezierPathWithOvalInRect:_wheelContainer.bounds].CGPath;
    _outerArcHost.frame = _wheelContainer.bounds;

    _glassDisc.frame = _wheelContainer.bounds;
    _glassDisc.layer.cornerRadius = innerRadius;

    CGPoint mid = CGPointMake(innerRadius, innerRadius);

    CGFloat innerRingRadius = round(innerRadius * 0.34);
    _innerRingLayer.frame = _wheelContainer.bounds;
    _innerRingLayer.path = [UIBezierPath bezierPathWithArcCenter:mid
                                                          radius:innerRingRadius
                                                      startAngle:0.0
                                                        endAngle:(CGFloat)(2.0 * M_PI)
                                                       clockwise:YES].CGPath;

    CGFloat arcRadius = innerRadius - 2.0;
    CGFloat halfSweep = (CGFloat)((54.0 * M_PI / 180.0) * 0.5);
    _activeArcLayer.bounds = _wheelContainer.bounds;
    _activeArcLayer.position = mid;
    _activeArcLayer.path = [UIBezierPath bezierPathWithArcCenter:mid
                                                          radius:arcRadius
                                                      startAngle:(CGFloat)(-M_PI_2) - halfSweep
                                                        endAngle:(CGFloat)(-M_PI_2) + halfSweep
                                                       clockwise:YES].CGPath;

    _centerHub.center = mid;

    for (NSInteger i = 0; i < (NSInteger)_slotViews.count; i++) {
        CGFloat angle = SLInnerSlotAngleRad((SLStreamRadialSlot)i);
        _slotViews[i].center = CGPointMake(mid.x + _innerOrbitRadius * cos(angle),
                                           mid.y + _innerOrbitRadius * sin(angle));
    }
}

- (CGFloat)dualRingOuterReach {
    return _outerOrbitRadius + _outerSatelliteHalfExtent;
}

#pragma mark - Outer Satellite Specifications & Lifecycle

- (NSArray<SLRadialOuterSpec *> *)outerSpecsForSlot:(SLStreamRadialSlot)slot {
    NSMutableArray<SLRadialOuterSpec *> *specs = [NSMutableArray array];
    SLRadialOuterSpec * (^makeSpec)(SLStreamRadialAction, NSString *, NSString *, NSString *, BOOL, UIColor *) =
        ^SLRadialOuterSpec *(SLStreamRadialAction action, NSString *title, NSString *symbol, NSString *a11yId, BOOL active, UIColor *accent) {
            SLRadialOuterSpec *s = [[SLRadialOuterSpec alloc] init];
            s.action = action;
            s.title = title;
            s.symbolName = symbol;
            s.accessibilityId = a11yId;
            s.active = active;
            s.accentColor = accent;
            return s;
        };

    switch (slot) {
        case SLStreamRadialSlotGamepad:
            [specs addObject:makeSpec(SLStreamRadialActionGamepadToggle,
                                      RadialLocalized(@"radial.outer.gamepad_toggle"),
                                      _gamepadActive ? @"eye.fill" : @"eye.slash.fill",
                                      @"radial-outer-gamepad-toggle",
                                      _gamepadActive,
                                      RadialEmerald())];
            [specs addObject:makeSpec(SLStreamRadialActionGamepadPresets,
                                      RadialLocalized(@"radial.outer.gamepad_presets"),
                                      @"square.grid.2x2",
                                      @"radial-outer-gamepad-presets",
                                      NO,
                                      RadialEmerald())];
            [specs addObject:makeSpec(SLStreamRadialActionGamepadLayout,
                                      RadialLocalized(@"radial.outer.gamepad_layout"),
                                      @"square.and.pencil",
                                      @"radial-outer-gamepad-layout",
                                      NO,
                                      RadialEmerald())];
            break;

        case SLStreamRadialSlotDisplay:
            [specs addObject:makeSpec(SLStreamRadialActionDisplayQuality,
                                      RadialLocalized(@"radial.outer.display_quality"),
                                      @"slider.horizontal.3",
                                      @"radial-outer-display-quality",
                                      NO,
                                      RadialEmerald())];
            [specs addObject:makeSpec(SLStreamRadialActionDisplayStatsToggle,
                                      RadialLocalized(@"radial.outer.display_stats"),
                                      @"speedometer",
                                      @"radial-outer-display-stats",
                                      _statsOverlayActive,
                                      RadialEmerald())];
            [specs addObject:makeSpec(SLStreamRadialActionDisplayRotateScreen,
                                      RadialLocalized(@"radial.outer.display_rotate"),
                                      @"rotate.right",
                                      @"radial-outer-display-rotate",
                                      NO,
                                      RadialEmerald())];
            [specs addObject:makeSpec(SLStreamRadialActionDisplayAutoRotate,
                                      RadialLocalized(@"radial.outer.display_autorotate"),
                                      @"arrow.triangle.2.circlepath",
                                      @"radial-outer-display-autorotate",
                                      _gravityAutoRotateActive,
                                      RadialEmerald())];
            break;

        case SLStreamRadialSlotControls:
            [specs addObject:makeSpec(SLStreamRadialActionControlsShortcuts,
                                      RadialLocalized(@"radial.outer.controls_shortcuts"),
                                      @"command",
                                      @"radial-outer-controls-shortcuts",
                                      NO,
                                      RadialEmerald())];
            [specs addObject:makeSpec(SLStreamRadialActionControlsTouch,
                                      RadialLocalized(@"radial.outer.controls_touch"),
                                      @"hand.draw.fill",
                                      @"radial-outer-controls-touch",
                                      NO,
                                      RadialEmerald())];
            [specs addObject:makeSpec(SLStreamRadialActionControlsShowDesktop,
                                      RadialLocalized(@"radial.outer.controls_desktop"),
                                      @"macwindow",
                                      @"radial-outer-controls-desktop",
                                      NO,
                                      RadialEmerald())];
            [specs addObject:makeSpec(SLStreamRadialActionControlsClipboard,
                                      RadialLocalized(@"radial.outer.controls_clipboard"),
                                      @"doc.on.clipboard",
                                      @"radial-outer-controls-clipboard",
                                      NO,
                                      RadialEmerald())];
            break;

        case SLStreamRadialSlotMic: {
            SLMicStatusSnapshot *snap = _micStatusSnapshot;
            BOOL isCapturing = (snap != nil && snap.capturing);
            BOOL isMuted = (snap != nil && (snap.muted || snap.uiState == SLMicUiStateMuted));
            BOOL isError = (snap != nil && (snap.uiState == SLMicUiStateError || snap.uiState == SLMicUiStateDriverMissing));
            NSString *micTitle = isCapturing
                ? RadialLocalized(@"radial.outer.mic_mute")
                : RadialLocalized(@"radial.outer.mic_unmute");
            NSString *micSymbol = isCapturing ? @"mic.slash.fill" : @"mic.fill";
            UIColor *micAccent = isError ? RadialCoral() : (isMuted ? RadialAmber() : RadialEmerald());
            [specs addObject:makeSpec(SLStreamRadialActionMicToggle,
                                      micTitle,
                                      micSymbol,
                                      @"radial-outer-mic-toggle",
                                      isCapturing || isMuted,
                                      micAccent)];
            [specs addObject:makeSpec(SLStreamRadialActionMicSettings,
                                      RadialLocalized(@"radial.outer.mic_settings"),
                                      @"slider.horizontal.3",
                                      @"radial-outer-mic-settings",
                                      NO,
                                      RadialEmerald())];
            break;
        }

        case SLStreamRadialSlotKeyboard:
        case SLStreamRadialSlotDisconnect:
        case SLStreamRadialSlotCount:
            break;
    }
    return specs;
}

- (CGFloat)outerSpacingRadForCount:(NSInteger)count {
    if (count >= 4) {
        return (CGFloat)(28.5 * M_PI / 180.0);
    }
    if (count == 3) {
        return (CGFloat)(30.0 * M_PI / 180.0);
    }
    return (CGFloat)(32.0 * M_PI / 180.0);
}

- (void)collapseOuterArcAnimated:(BOOL)animated {
    _outerGeneration++;
    NSArray<SLRadialOuterSatelliteView *> *oldViews = _outerSatelliteViews;
    NSInteger oldSlot = _expandedInnerSlot;
    _expandedInnerSlot = -1;
    _hoveredOuterIndex = -1;
    _outerSatelliteViews = @[];
    _outerSpecs = @[];
    _outerCount = 0;

    if (oldViews.count == 0) return;

    CGPoint collapseTarget = CGPointMake(_outerDiameter * 0.5, _outerDiameter * 0.5);
    if (oldSlot >= 0 && oldSlot < (NSInteger)_slotViews.count) {
        collapseTarget = _slotViews[oldSlot].center;
    }

    if (!animated) {
        for (UIView *v in oldViews) {
            [v removeFromSuperview];
        }
        return;
    }

    [UIView animateWithDuration:0.12
                          delay:0.0
                        options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionCurveEaseIn
                     animations:^{
        for (UIView *v in oldViews) {
            v.center = collapseTarget;
            v.transform = CGAffineTransformMakeScale(0.35, 0.35);
            v.alpha = 0.0;
        }
    } completion:^(BOOL finished) {
        (void)finished;
        for (UIView *v in oldViews) {
            [v removeFromSuperview];
        }
    }];
}

- (void)expandOuterArcForSlot:(SLStreamRadialSlot)slot animated:(BOOL)animated {
    if (!SLInnerSlotHasOuterArc(slot)) {
        [self collapseOuterArcAnimated:animated];
        return;
    }
    if (_expandedInnerSlot == (NSInteger)slot && _outerSatelliteViews.count > 0) {
        [self repositionExpandedOuterSatellitesAnimated:animated];
        return;
    }

    [self collapseOuterArcAnimated:animated];

    NSArray<SLRadialOuterSpec *> *specs = [self outerSpecsForSlot:slot];
    if (specs.count == 0) return;

    _expandedInnerSlot = (NSInteger)slot;
    _hoveredOuterIndex = -1;
    _outerSpecs = specs;
    _outerGeneration++;
    NSUInteger generation = _outerGeneration;

    CGFloat parentAngle = SLInnerSlotAngleRad(slot);
    CGFloat spacingRad = [self outerSpacingRadForCount:(NSInteger)specs.count];
    _outerCount = SLRadialMenuOuterSlotAngles(parentAngle,
                                              (NSInteger)specs.count,
                                              spacingRad,
                                              _resolvedCenter,
                                              _outerOrbitRadius,
                                              _outerSatelliteHalfExtent,
                                              _safeBounds,
                                              kSLRadialMenuDefaultMargin,
                                              _outerAngles);

    CGPoint mid = CGPointMake(_outerDiameter * 0.5, _outerDiameter * 0.5);
    CGPoint originPoint = _slotViews[slot].center;

    __weak typeof(self) weakSelf = self;
    NSMutableArray<SLRadialOuterSatelliteView *> *created = [NSMutableArray arrayWithCapacity:specs.count];
    for (NSInteger i = 0; i < _outerCount; i++) {
        SLRadialOuterSpec *spec = specs[(NSUInteger)i];
        SLRadialOuterSatelliteView *sat = [[SLRadialOuterSatelliteView alloc] initWithSpec:spec];
        sat.onAccessibilityActivate = ^(SLStreamRadialAction action) {
            [weakSelf triggerActionAndDismiss:action];
        };
        CGPoint targetCenter = CGPointMake(mid.x + _outerOrbitRadius * cos(_outerAngles[i]),
                                           mid.y + _outerOrbitRadius * sin(_outerAngles[i]));
        [_outerArcHost addSubview:sat];
        [created addObject:sat];

        if (animated) {
            sat.center = originPoint;
            sat.transform = CGAffineTransformMakeScale(0.35, 0.35);
            sat.alpha = 0.0;
            NSTimeInterval stagger = 0.015 * (NSTimeInterval)i;
            [UIView animateWithDuration:0.24
                                  delay:stagger
                 usingSpringWithDamping:0.76
                  initialSpringVelocity:0.65
                                options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionAllowUserInteraction
                             animations:^{
                if (self->_outerGeneration != generation) return;
                sat.center = targetCenter;
                sat.transform = CGAffineTransformIdentity;
                sat.alpha = 1.0;
            } completion:nil];
        } else {
            sat.center = targetCenter;
            sat.transform = CGAffineTransformIdentity;
            sat.alpha = 1.0;
        }
    }
    _outerSatelliteViews = created;
    [self refreshOuterSatelliteAppearancesAnimated:NO];
}

- (void)repositionExpandedOuterSatellitesAnimated:(BOOL)animated {
    if (_expandedInnerSlot < 0 || _outerSatelliteViews.count == 0) return;
    SLStreamRadialSlot slot = (SLStreamRadialSlot)_expandedInnerSlot;
    CGFloat parentAngle = SLInnerSlotAngleRad(slot);
    CGFloat spacingRad = [self outerSpacingRadForCount:(NSInteger)_outerSatelliteViews.count];
    _outerCount = SLRadialMenuOuterSlotAngles(parentAngle,
                                              (NSInteger)_outerSatelliteViews.count,
                                              spacingRad,
                                              _resolvedCenter,
                                              _outerOrbitRadius,
                                              _outerSatelliteHalfExtent,
                                              _safeBounds,
                                              kSLRadialMenuDefaultMargin,
                                              _outerAngles);
    CGPoint mid = CGPointMake(_outerDiameter * 0.5, _outerDiameter * 0.5);
    void (^move)(void) = ^{
        for (NSInteger i = 0; i < self->_outerCount && i < (NSInteger)self->_outerSatelliteViews.count; i++) {
            self->_outerSatelliteViews[(NSUInteger)i].center = CGPointMake(mid.x + self->_outerOrbitRadius * cos(self->_outerAngles[i]),
                                                                           mid.y + self->_outerOrbitRadius * sin(self->_outerAngles[i]));
        }
    };
    if (animated) {
        [UIView animateWithDuration:0.18 animations:move];
    } else {
        move();
    }
}

#pragma mark - State Updates & Styling

- (void)setKeyboardActive:(BOOL)keyboardActive {
    if (_keyboardActive == keyboardActive) return;
    _keyboardActive = keyboardActive;
    [self refreshAllAppearancesAnimated:NO];
}

- (void)setGamepadActive:(BOOL)gamepadActive {
    if (_gamepadActive == gamepadActive) return;
    _gamepadActive = gamepadActive;
    [self refreshOuterSpecsIfExpanded];
    [self refreshAllAppearancesAnimated:NO];
}

- (void)setStatsOverlayActive:(BOOL)statsOverlayActive {
    if (_statsOverlayActive == statsOverlayActive) return;
    _statsOverlayActive = statsOverlayActive;
    [self refreshOuterSpecsIfExpanded];
    [self refreshAllAppearancesAnimated:NO];
}

- (void)setGravityAutoRotateActive:(BOOL)gravityAutoRotateActive {
    if (_gravityAutoRotateActive == gravityAutoRotateActive) return;
    _gravityAutoRotateActive = gravityAutoRotateActive;
    [self refreshOuterSpecsIfExpanded];
    [self refreshAllAppearancesAnimated:NO];
}

- (void)setMicStatusSnapshot:(SLMicStatusSnapshot *)micStatusSnapshot {
    _micStatusSnapshot = [micStatusSnapshot copy];
    [self refreshOuterSpecsIfExpanded];
    [self refreshAllAppearancesAnimated:NO];
}

- (void)refreshOuterSpecsIfExpanded {
    if (_expandedInnerSlot >= 0 && _expandedInnerSlot < SLStreamRadialSlotCount && _outerSatelliteViews.count > 0) {
        _outerSpecs = [self outerSpecsForSlot:(SLStreamRadialSlot)_expandedInnerSlot];
        for (NSUInteger i = 0; i < _outerSatelliteViews.count && i < _outerSpecs.count; i++) {
            _outerSatelliteViews[i].titleLabel.text = _outerSpecs[i].title;
            _outerSatelliteViews[i].accessibilityLabel = _outerSpecs[i].title;
        }
    }
}

- (UIColor *)accentColorForSlot:(SLStreamRadialSlot)slot {
    switch (slot) {
        case SLStreamRadialSlotDisconnect:
            return RadialCoral();
        case SLStreamRadialSlotMic: {
            SLMicStatusSnapshot *snap = self.micStatusSnapshot;
            if (snap != nil && (snap.uiState == SLMicUiStateError || snap.uiState == SLMicUiStateDriverMissing)) {
                return RadialCoral();
            }
            if (snap != nil && (snap.muted || snap.uiState == SLMicUiStateMuted)) {
                return RadialAmber();
            }
            return RadialEmerald();
        }
        default:
            return RadialEmerald();
    }
}

- (void)refreshOuterSatelliteAppearancesAnimated:(BOOL)animated {
    if (_outerSatelliteViews.count == 0) return;
    UIImageSymbolConfiguration *iconCfg = [UIImageSymbolConfiguration configurationWithPointSize:16.0 weight:UIImageSymbolWeightMedium];

    void (^apply)(void) = ^{
        BOOL hasOuterHover = (self->_hoveredOuterIndex >= 0 && self->_hoveredOuterIndex < (NSInteger)self->_outerSatelliteViews.count);
        for (NSInteger i = 0; i < (NSInteger)self->_outerSatelliteViews.count && i < (NSInteger)self->_outerSpecs.count; i++) {
            SLRadialOuterSatelliteView *sat = self->_outerSatelliteViews[(NSUInteger)i];
            SLRadialOuterSpec *spec = self->_outerSpecs[(NSUInteger)i];
            BOOL isHovered = (self->_hoveredOuterIndex == i);
            UIColor *accent = spec.accentColor ?: RadialEmerald();

            sat.iconView.image = [UIImage systemImageNamed:spec.symbolName withConfiguration:iconCfg];
            sat.accessibilityTraits = UIAccessibilityTraitButton | (spec.active ? UIAccessibilityTraitSelected : 0);

            if (isHovered) {
                sat.iconView.tintColor = UIColor.whiteColor;
                sat.pillCircle.backgroundColor = [accent colorWithAlphaComponent:0.42];
                sat.pillCircle.layer.borderColor = accent.CGColor;
                sat.pillCircle.layer.borderWidth = 1.6;
                sat.pillCircle.layer.shadowColor = accent.CGColor;
                sat.pillCircle.layer.shadowOpacity = 0.72;
                sat.pillCircle.layer.shadowRadius = 12.0;
                sat.titleLabel.textColor = UIColor.whiteColor;
                sat.transform = CGAffineTransformMakeScale(1.15, 1.15);
                sat.alpha = 1.0;
            } else if (spec.active) {
                sat.iconView.tintColor = accent;
                sat.pillCircle.backgroundColor = [UIColor colorWithRed:18.0 / 255.0 green:36.0 / 255.0 blue:30.0 / 255.0 alpha:0.92];
                sat.pillCircle.layer.borderColor = [accent colorWithAlphaComponent:0.72].CGColor;
                sat.pillCircle.layer.borderWidth = 1.1;
                sat.pillCircle.layer.shadowColor = UIColor.blackColor.CGColor;
                sat.pillCircle.layer.shadowOpacity = 0.42;
                sat.pillCircle.layer.shadowRadius = 10.0;
                sat.titleLabel.textColor = accent;
                sat.transform = CGAffineTransformIdentity;
                sat.alpha = hasOuterHover ? 0.64 : 1.0;
            } else {
                sat.iconView.tintColor = [UIColor colorWithWhite:1.0 alpha:0.92];
                sat.pillCircle.backgroundColor = [UIColor colorWithRed:14.0 / 255.0 green:21.0 / 255.0 blue:19.0 / 255.0 alpha:0.88];
                sat.pillCircle.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.24].CGColor;
                sat.pillCircle.layer.borderWidth = 0.75;
                sat.pillCircle.layer.shadowColor = UIColor.blackColor.CGColor;
                sat.pillCircle.layer.shadowOpacity = 0.42;
                sat.pillCircle.layer.shadowRadius = 10.0;
                sat.titleLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.90];
                sat.transform = CGAffineTransformIdentity;
                sat.alpha = hasOuterHover ? 0.60 : 1.0;
            }
        }
    };

    if (animated) {
        [UIView animateWithDuration:0.16
                              delay:0.0
             usingSpringWithDamping:0.80
              initialSpringVelocity:0.6
                            options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionAllowUserInteraction
                         animations:apply
                         completion:nil];
    } else {
        apply();
    }
}

- (void)refreshAllAppearancesAnimated:(BOOL)animated {
    UIImageSymbolConfiguration *iconConfig = [UIImageSymbolConfiguration configurationWithPointSize:17.5 weight:UIImageSymbolWeightMedium];
    NSInteger activeArcSlot = (_hoveredInnerSlot >= 0) ? _hoveredInnerSlot : _expandedInnerSlot;

    void (^apply)(void) = ^{
        BOOL hasFocus = (self->_hoveredInnerSlot >= 0 || self->_expandedInnerSlot >= 0);
        BOOL hoveringOuter = (self->_hoveredOuterIndex >= 0);

        for (NSInteger i = 0; i < (NSInteger)self->_slotViews.count; i++) {
            SLRadialSlotItemView *item = self->_slotViews[i];
            SLStreamRadialSlot slot = (SLStreamRadialSlot)i;
            BOOL isHoveredInner = (self->_hoveredInnerSlot == i && !hoveringOuter);
            BOOL isExpandedParent = (self->_expandedInnerSlot == i);

            NSString *symbolName = @"circle";
            UIColor *baseTint = [UIColor colorWithWhite:1.0 alpha:0.92];
            UIColor *baseFill = [UIColor colorWithWhite:1.0 alpha:0.08];
            UIColor *baseBorder = [UIColor colorWithWhite:1.0 alpha:0.16];
            UIColor *labelColor = [UIColor colorWithWhite:1.0 alpha:0.86];
            BOOL slotActive = NO;
            NSString *a11yValue = nil;

            switch (slot) {
                case SLStreamRadialSlotKeyboard:
                    symbolName = @"keyboard";
                    if (self->_keyboardActive) {
                        slotActive = YES;
                        baseTint = RadialEmerald();
                        baseFill = [RadialEmerald() colorWithAlphaComponent:0.20];
                        baseBorder = [RadialEmerald() colorWithAlphaComponent:0.55];
                        labelColor = RadialEmerald();
                    }
                    break;
                case SLStreamRadialSlotGamepad:
                    symbolName = @"gamecontroller.fill";
                    if (self->_gamepadActive) {
                        slotActive = YES;
                        baseTint = RadialEmerald();
                        baseFill = [RadialEmerald() colorWithAlphaComponent:0.20];
                        baseBorder = [RadialEmerald() colorWithAlphaComponent:0.55];
                        labelColor = RadialEmerald();
                    }
                    break;
                case SLStreamRadialSlotDisplay:
                    symbolName = @"display";
                    break;
                case SLStreamRadialSlotDisconnect:
                    symbolName = @"power";
                    baseTint = RadialCoral();
                    baseFill = [RadialCoral() colorWithAlphaComponent:0.14];
                    baseBorder = [RadialCoral() colorWithAlphaComponent:0.38];
                    labelColor = [RadialCoral() colorWithAlphaComponent:0.95];
                    break;
                case SLStreamRadialSlotControls:
                    symbolName = @"command";
                    break;
                case SLStreamRadialSlotMic: {
                    SLMicStatusSnapshot *snap = self->_micStatusSnapshot;
                    if (snap != nil && (snap.uiState == SLMicUiStateError || snap.uiState == SLMicUiStateDriverMissing)) {
                        symbolName = @"exclamationmark.triangle.fill";
                        baseTint = RadialCoral();
                        baseFill = [RadialCoral() colorWithAlphaComponent:0.18];
                        baseBorder = [RadialCoral() colorWithAlphaComponent:0.50];
                        labelColor = RadialCoral();
                        a11yValue = RadialLocalized(snap.uiState == SLMicUiStateDriverMissing ? @"mic.hud.driver_missing" : @"mic.hud.error");
                    } else if (snap != nil && (snap.muted || snap.uiState == SLMicUiStateMuted)) {
                        symbolName = @"mic.slash.fill";
                        baseTint = RadialAmber();
                        baseFill = [RadialAmber() colorWithAlphaComponent:0.18];
                        baseBorder = [RadialAmber() colorWithAlphaComponent:0.52];
                        labelColor = RadialAmber();
                        a11yValue = RadialLocalized(@"mic.hud.muted");
                    } else if (snap != nil && snap.capturing) {
                        slotActive = YES;
                        symbolName = @"mic.fill";
                        baseTint = RadialEmerald();
                        baseFill = [RadialEmerald() colorWithAlphaComponent:0.22];
                        baseBorder = [RadialEmerald() colorWithAlphaComponent:0.60];
                        labelColor = RadialEmerald();
                        a11yValue = RadialLocalized(@"mic.hud.live");
                    } else {
                        symbolName = @"mic";
                        baseTint = [UIColor colorWithWhite:1.0 alpha:0.68];
                        labelColor = [UIColor colorWithWhite:1.0 alpha:0.70];
                        a11yValue = RadialLocalized(@"mic.hud.standby");
                    }
                    break;
                }
                case SLStreamRadialSlotCount:
                    break;
            }

            item.accessibilityTraits = UIAccessibilityTraitButton | ((slotActive || isExpandedParent) ? UIAccessibilityTraitSelected : 0);
            item.accessibilityValue = a11yValue;
            item.iconView.image = [UIImage systemImageNamed:symbolName withConfiguration:iconConfig];

            UIColor *accent = [self accentColorForSlot:slot];
            if (isHoveredInner) {
                item.iconView.tintColor = (slot == SLStreamRadialSlotDisconnect) ? RadialCoral() : UIColor.whiteColor;
                item.iconCircle.backgroundColor = [accent colorWithAlphaComponent:0.34];
                item.iconCircle.layer.borderColor = accent.CGColor;
                item.iconCircle.layer.borderWidth = 1.5;
                item.titleLabel.textColor = UIColor.whiteColor;
                item.outerArcDot.backgroundColor = accent;
                item.transform = CGAffineTransformMakeScale(1.15, 1.15);
                item.alpha = 1.0;
            } else if (isExpandedParent) {
                item.iconView.tintColor = accent;
                item.iconCircle.backgroundColor = [accent colorWithAlphaComponent:0.24];
                item.iconCircle.layer.borderColor = accent.CGColor;
                item.iconCircle.layer.borderWidth = 1.25;
                item.titleLabel.textColor = accent;
                item.outerArcDot.backgroundColor = accent;
                item.transform = CGAffineTransformMakeScale(1.06, 1.06);
                item.alpha = hoveringOuter ? 0.88 : 1.0;
            } else {
                item.iconView.tintColor = baseTint;
                item.iconCircle.backgroundColor = baseFill;
                item.iconCircle.layer.borderColor = baseBorder.CGColor;
                item.iconCircle.layer.borderWidth = 0.75;
                item.titleLabel.textColor = labelColor;
                item.outerArcDot.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.50];
                item.transform = CGAffineTransformIdentity;
                item.alpha = hasFocus ? 0.52 : 1.0;
            }
        }

        // Subtle center hub highlight when finger returns to center cancel deadzone
        if (self->_hoveringCenter) {
            self->_centerHub.transform = CGAffineTransformMakeScale(1.07, 1.07);
            self->_centerHub.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.46].CGColor;
            self->_centerHub.backgroundColor = [UIColor colorWithRed:32.0 / 255.0 green:42.0 / 255.0 blue:38.0 / 255.0 alpha:0.92];
            self->_centerCloseGlyph.tintColor = UIColor.whiteColor;
        } else {
            self->_centerHub.transform = CGAffineTransformIdentity;
            self->_centerHub.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.20].CGColor;
            self->_centerHub.backgroundColor = [UIColor colorWithRed:20.0 / 255.0 green:28.0 / 255.0 blue:25.0 / 255.0 alpha:0.86];
            self->_centerCloseGlyph.tintColor = [UIColor colorWithWhite:1.0 alpha:0.88];
        }
    };

    if (animated) {
        [UIView animateWithDuration:0.18
                              delay:0.0
             usingSpringWithDamping:0.78
              initialSpringVelocity:0.6
                            options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionAllowUserInteraction
                         animations:apply
                         completion:nil];
    } else {
        apply();
    }

    [self refreshOuterSatelliteAppearancesAnimated:animated];
    [self updateActiveArcForSlot:activeArcSlot animated:animated];
}

- (void)updateActiveArcForSlot:(NSInteger)slot animated:(BOOL)animated {
    if (slot < 0 || slot >= SLStreamRadialSlotCount) {
        [CATransaction begin];
        [CATransaction setAnimationDuration:animated ? 0.14 : 0.0];
        _activeArcLayer.opacity = 0.0;
        [CATransaction commit];
        return;
    }

    UIColor *arcColor = (slot == SLStreamRadialSlotDisconnect) ? RadialCoral() : RadialEmerald();
    CGFloat targetAngle = (CGFloat)slot * (CGFloat)((2.0 * M_PI) / (double)SLStreamRadialSlotCount);

    CGFloat resolvedAngle = targetAngle;
    if (_hasArcAngle) {
        double diff = SLWrapAngleToPi((double)(targetAngle - _currentArcAngle));
        resolvedAngle = _currentArcAngle + (CGFloat)diff;
    }
    _currentArcAngle = resolvedAngle;
    _hasArcAngle = YES;

    [CATransaction begin];
    [CATransaction setAnimationDuration:animated ? 0.16 : 0.0];
    [CATransaction setAnimationTimingFunction:[CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut]];
    _activeArcLayer.strokeColor = arcColor.CGColor;
    _activeArcLayer.shadowColor = arcColor.CGColor;
    _activeArcLayer.transform = CATransform3DMakeRotation(resolvedAngle, 0.0, 0.0, 1.0);
    _activeArcLayer.opacity = 1.0;
    [CATransaction commit];
}

- (void)triggerActionAndDismiss:(SLStreamRadialAction)action {
    void (^onSelectCopy)(SLStreamRadialAction) = self.onSelectAction;
    [self dismissAnimated:YES];
    if (onSelectCopy) {
        onSelectCopy(action);
    }
}

#pragma mark - Presentation & Layout

- (void)presentFromAnchor:(CGPoint)anchorCenter inSafeBounds:(CGRect)safeBounds slideMode:(BOOL)slideMode {
    [self presentFromAnchor:anchorCenter
          initialTouchPoint:anchorCenter
               inSafeBounds:safeBounds
                  slideMode:slideMode];
}

- (void)presentFromAnchor:(CGPoint)anchorCenter
        initialTouchPoint:(CGPoint)initialTouchPoint
             inSafeBounds:(CGRect)safeBounds
                slideMode:(BOOL)slideMode {
    [self collapseOuterArcAnimated:NO];

    _anchorCenter = anchorCenter;
    _safeBounds = safeBounds;
    _slideMode = slideMode;
    _slideEngaged = NO;
    _slideStartPoint = (isfinite(initialTouchPoint.x) && isfinite(initialTouchPoint.y)) ? initialTouchPoint : anchorCenter;
    _presented = YES;
    _pendingDismissCompletion = NO;
    _hoveredInnerSlot = -1;
    _expandedInnerSlot = -1;
    _hoveredOuterIndex = -1;
    _hoveringCenter = NO;
    _hasArcAngle = NO;
    _currentArcAngle = 0.0;
    _tapTouch = nil;
    _tapStartedOnInteractive = NO;
    _expandedSlotAtTouchDown = -1;
    _initialInnerSlotAtTouchDown = -1;
    _touchMovedToOuter = NO;

    [self rebuildWheelGeometryForSafeBounds:safeBounds];
    _resolvedCenter = SLRadialMenuClampCenterForDualRing(anchorCenter,
                                                         safeBounds,
                                                         _outerDiameter * 0.5,
                                                         [self dualRingOuterReach],
                                                         kSLRadialMenuDefaultMargin);

    self.hidden = NO;
    self.userInteractionEnabled = YES;
    [_selectionFeedback prepare];
    [self refreshAllAppearancesAnimated:NO];

    [_wheelContainer.layer removeAllAnimations];
    [_scrimView.layer removeAllAnimations];
    _wheelContainer.center = anchorCenter;
    _wheelContainer.transform = CGAffineTransformMakeScale(0.32, 0.32);
    _wheelContainer.alpha = 0.0;
    _scrimView.alpha = 0.0;

    [UIView animateWithDuration:0.26
                          delay:0.0
         usingSpringWithDamping:0.82
          initialSpringVelocity:0.65
                        options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionAllowUserInteraction
                     animations:^{
        self->_wheelContainer.center = self->_resolvedCenter;
        self->_wheelContainer.transform = CGAffineTransformIdentity;
        self->_wheelContainer.alpha = 1.0;
        self->_scrimView.alpha = 1.0;
    } completion:nil];

    UIAccessibilityPostNotification(UIAccessibilityScreenChangedNotification, _wheelContainer);
}

- (void)updateLayoutInSafeBounds:(CGRect)safeBounds anchor:(CGPoint)anchorCenter {
    if (!_presented) return;
    _safeBounds = safeBounds;
    _anchorCenter = anchorCenter;
    [self rebuildWheelGeometryForSafeBounds:safeBounds];
    _resolvedCenter = SLRadialMenuClampCenterForDualRing(anchorCenter,
                                                         safeBounds,
                                                         _outerDiameter * 0.5,
                                                         [self dualRingOuterReach],
                                                         kSLRadialMenuDefaultMargin);
    _wheelContainer.center = _resolvedCenter;
    [self repositionExpandedOuterSatellitesAnimated:NO];
}

- (void)dismissAnimated:(BOOL)animated {
    BOOL wasPresented = _presented;
    if (!wasPresented && self.hidden) return;
    _presented = NO;
    _slideMode = NO;
    _slideEngaged = NO;
    _tapTouch = nil;
    _tapStartedOnInteractive = NO;
    _hoveredInnerSlot = -1;
    _hoveredOuterIndex = -1;
    _hoveringCenter = NO;
    self.userInteractionEnabled = NO;

    [self collapseOuterArcAnimated:animated];

    void (^onDismissCopy)(void) = self.onDismiss;
    void (^onCompletedCopy)(void) = self.onDismissAnimationCompleted;

    if (!animated) {
        BOOL shouldNotifyComplete = (wasPresented || _pendingDismissCompletion);
        _pendingDismissCompletion = NO;
        [_wheelContainer.layer removeAllAnimations];
        [_scrimView.layer removeAllAnimations];
        _wheelContainer.transform = CGAffineTransformIdentity;
        _wheelContainer.alpha = 0.0;
        _scrimView.alpha = 0.0;
        self.hidden = YES;
        if (wasPresented) {
            if (onDismissCopy) onDismissCopy();
            UIAccessibilityPostNotification(UIAccessibilityScreenChangedNotification, nil);
        }
        if (shouldNotifyComplete && onCompletedCopy) {
            onCompletedCopy();
        }
        return;
    }

    if (wasPresented) {
        _pendingDismissCompletion = YES;
    }

    __weak typeof(self) weakSelf = self;
    [UIView animateWithDuration:0.16
                          delay:0.0
                        options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionCurveEaseIn
                     animations:^{
        self->_wheelContainer.center = self->_anchorCenter;
        self->_wheelContainer.transform = CGAffineTransformMakeScale(0.38, 0.38);
        self->_wheelContainer.alpha = 0.0;
        self->_scrimView.alpha = 0.0;
    } completion:^(BOOL finished) {
        (void)finished;
        SLStreamRadialMenuView *strongSelf = weakSelf;
        if (strongSelf != nil && !strongSelf->_presented) {
            strongSelf.hidden = YES;
            strongSelf->_wheelContainer.transform = CGAffineTransformIdentity;
            if (strongSelf->_pendingDismissCompletion) {
                strongSelf->_pendingDismissCompletion = NO;
                if (onCompletedCopy) onCompletedCopy();
            }
        }
    }];

    if (wasPresented) {
        if (onDismissCopy) onDismissCopy();
        UIAccessibilityPostNotification(UIAccessibilityScreenChangedNotification, nil);
    }
}

- (void)dismissImmediately {
    [self dismissAnimated:NO];
}

#pragma mark - Unified Dual-Ring Pointer Evaluation

- (void)evaluatePointerAtLocalPoint:(CGPoint)localPoint allowExpandingOuterArc:(BOOL)allowExpand {
    CGVector delta = CGVectorMake(localPoint.x - _resolvedCenter.x, localPoint.y - _resolvedCenter.y);
    CGFloat dist = hypot(delta.dx, delta.dy);

    NSInteger prevInner = _hoveredInnerSlot;
    NSInteger prevOuter = _hoveredOuterIndex;
    BOOL prevCenter = _hoveringCenter;

    if (dist < kSLRadialMenuDeadzoneRadius) {
        _hoveredInnerSlot = -1;
        _hoveredOuterIndex = -1;
        _hoveringCenter = YES;
        if (_slideMode && _expandedInnerSlot >= 0) {
            [self collapseOuterArcAnimated:YES];
        }
    } else if (dist <= _innerOuterBoundaryRadius) {
        _hoveringCenter = NO;
        _hoveredOuterIndex = -1;
        NSInteger slot = SLRadialMenuSlotIndexForVector(delta, kSLRadialMenuDeadzoneRadius, _innerOuterBoundaryRadius + 1.0, SLStreamRadialSlotCount);
        _hoveredInnerSlot = slot;
        if (allowExpand && slot >= 0) {
            SLStreamRadialSlot radialSlot = (SLStreamRadialSlot)slot;
            if (SLInnerSlotHasOuterArc(radialSlot)) {
                [self expandOuterArcForSlot:radialSlot animated:YES];
            } else if (_slideMode) {
                [self collapseOuterArcAnimated:YES];
            }
        }
    } else if (dist <= _outerMaxReachRadius) {
        _hoveringCenter = NO;
        NSInteger outerHit = -1;
        if (_expandedInnerSlot >= 0 && _outerCount > 0) {
            outerHit = SLRadialMenuOuterSlotIndexForPoint(localPoint,
                                                          _resolvedCenter,
                                                          _outerAngles,
                                                          _outerCount,
                                                          _outerOrbitRadius,
                                                          _innerOuterBoundaryRadius,
                                                          _outerMaxReachRadius,
                                                          (CGFloat)(26.0 * M_PI / 180.0));
        }
        if (outerHit >= 0) {
            _hoveredInnerSlot = _expandedInnerSlot;
            _hoveredOuterIndex = outerHit;
        } else {
            // Swept outside the currently expanded arc's angular span: switch to the inner sector at this angle
            NSInteger sectorSlot = SLRadialMenuSlotIndexForVector(delta, kSLRadialMenuDeadzoneRadius, _outerMaxReachRadius, SLStreamRadialSlotCount);
            if (allowExpand && sectorSlot >= 0) {
                SLStreamRadialSlot radialSlot = (SLStreamRadialSlot)sectorSlot;
                if (SLInnerSlotHasOuterArc(radialSlot)) {
                    [self expandOuterArcForSlot:radialSlot animated:YES];
                    outerHit = SLRadialMenuOuterSlotIndexForPoint(localPoint,
                                                                  _resolvedCenter,
                                                                  _outerAngles,
                                                                  _outerCount,
                                                                  _outerOrbitRadius,
                                                                  _innerOuterBoundaryRadius,
                                                                  _outerMaxReachRadius,
                                                                  (CGFloat)(26.0 * M_PI / 180.0));
                    _hoveredInnerSlot = sectorSlot;
                    _hoveredOuterIndex = outerHit;
                } else {
                    if (_slideMode) {
                        [self collapseOuterArcAnimated:YES];
                    }
                    _hoveredInnerSlot = sectorSlot;
                    _hoveredOuterIndex = -1;
                }
            } else {
                _hoveredInnerSlot = -1;
                _hoveredOuterIndex = -1;
            }
        }
    } else {
        _hoveringCenter = NO;
        _hoveredInnerSlot = -1;
        _hoveredOuterIndex = -1;
    }

    BOOL innerChanged = (_hoveredInnerSlot != prevInner);
    BOOL outerChanged = (_hoveredOuterIndex != prevOuter);
    BOOL centerChanged = (_hoveringCenter != prevCenter);

    if ((outerChanged && _hoveredOuterIndex >= 0) || (innerChanged && _hoveredInnerSlot >= 0 && _hoveredOuterIndex < 0)) {
        [_selectionFeedback selectionChanged];
        [_selectionFeedback prepare];
    }

    if (innerChanged || outerChanged || centerChanged) {
        [self refreshAllAppearancesAnimated:YES];
    }
}

#pragma mark - Long-Press & Slide Mode (Driven by StreamSettingsButton)

- (void)updateSlidePoint:(CGPoint)pointInSuperview {
    if (!_presented || !_slideMode) return;
    CGPoint localPoint = (self.superview != nil) ? [self convertPoint:pointInSuperview fromView:self.superview] : pointInSuperview;

    if (!_slideEngaged) {
        CGFloat moved = hypot(localPoint.x - _slideStartPoint.x, localPoint.y - _slideStartPoint.y);
        if (moved < kSLRadialSlideEngageDistance) {
            return;
        }
        _slideEngaged = YES;
    }

    [self evaluatePointerAtLocalPoint:localPoint allowExpandingOuterArc:YES];
}

- (void)endSlideAtPoint:(CGPoint)pointInSuperview cancelled:(BOOL)cancelled {
    if (!_presented) return;
    if (!cancelled && _slideEngaged) {
        [self updateSlidePoint:pointInSuperview];
    }

    BOOL hasAction = NO;
    SLStreamRadialAction selectedAction = SLStreamRadialActionToggleKeyboard;
    if (!cancelled && _slideEngaged) {
        if (_hoveredOuterIndex >= 0 && _hoveredOuterIndex < (NSInteger)_outerSpecs.count) {
            selectedAction = _outerSpecs[(NSUInteger)_hoveredOuterIndex].action;
            hasAction = YES;
        } else if (_hoveredInnerSlot >= 0 && _hoveredInnerSlot < SLStreamRadialSlotCount) {
            selectedAction = SLPrimaryActionForInnerSlot((SLStreamRadialSlot)_hoveredInnerSlot);
            hasAction = YES;
        }
    }

    if (hasAction) {
        [self triggerActionAndDismiss:selectedAction];
    } else {
        [self dismissAnimated:YES];
    }
}

#pragma mark - Persistent Tap / Drag Mode Touch Handling

- (NSInteger)directOuterSatelliteHitAtPoint:(CGPoint)point {
    if (_expandedInnerSlot < 0 || _outerCount <= 0) return -1;
    // Check direct hit within any satellite circle or angular outer zone
    CGPoint mid = CGPointMake(_outerDiameter * 0.5, _outerDiameter * 0.5);
    NSInteger closest = -1;
    CGFloat bestDist = 30.0;
    for (NSInteger i = 0; i < _outerCount && i < (NSInteger)_outerSatelliteViews.count; i++) {
        CGPoint satCenterInSelf = CGPointMake(_resolvedCenter.x + (_outerSatelliteViews[(NSUInteger)i].center.x - mid.x),
                                              _resolvedCenter.y + (_outerSatelliteViews[(NSUInteger)i].center.y - mid.y));
        CGFloat d = hypot(point.x - satCenterInSelf.x, point.y - satCenterInSelf.y);
        if (d <= bestDist) {
            bestDist = d;
            closest = i;
        }
    }
    if (closest >= 0) {
        return closest;
    }
    return SLRadialMenuOuterSlotIndexForPoint(point,
                                              _resolvedCenter,
                                              _outerAngles,
                                              _outerCount,
                                              _outerOrbitRadius,
                                              _innerOuterBoundaryRadius,
                                              _outerMaxReachRadius,
                                              (CGFloat)(24.0 * M_PI / 180.0));
}

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (!_presented || _slideMode || _tapTouch != nil) return;
    UITouch *touch = touches.anyObject;
    if (touch == nil) return;
    _tapTouch = touch;

    CGPoint point = [touch locationInView:self];
    _tapTouchDownPoint = point;
    _expandedSlotAtTouchDown = _expandedInnerSlot;
    _initialInnerSlotAtTouchDown = -1;
    _touchMovedToOuter = NO;

    // 1. Check if touch started directly on an open outer satellite button
    NSInteger directOuter = [self directOuterSatelliteHitAtPoint:point];
    if (directOuter >= 0) {
        _tapStartedOnInteractive = YES;
        _touchMovedToOuter = YES;
        _hoveredInnerSlot = _expandedInnerSlot;
        _hoveredOuterIndex = directOuter;
        _hoveringCenter = NO;
        [_selectionFeedback selectionChanged];
        [self refreshAllAppearancesAnimated:YES];
        return;
    }

    // 2. Check if touch started on the inner wheel disc
    CGFloat dist = hypot(point.x - _resolvedCenter.x, point.y - _resolvedCenter.y);
    if (dist <= _innerOuterBoundaryRadius + 16.0) {
        _tapStartedOnInteractive = YES;
        if (dist < kSLRadialMenuDeadzoneRadius) {
            _hoveredInnerSlot = -1;
            _hoveredOuterIndex = -1;
            _hoveringCenter = YES;
            [self refreshAllAppearancesAnimated:YES];
        } else {
            CGVector delta = CGVectorMake(point.x - _resolvedCenter.x, point.y - _resolvedCenter.y);
            NSInteger slot = SLRadialMenuSlotIndexForVector(delta, kSLRadialMenuDeadzoneRadius, _innerOuterBoundaryRadius + 16.0, SLStreamRadialSlotCount);
            _initialInnerSlotAtTouchDown = slot;
            _hoveredInnerSlot = slot;
            _hoveredOuterIndex = -1;
            _hoveringCenter = NO;
            if (slot >= 0) {
                [_selectionFeedback selectionChanged];
                if (SLInnerSlotHasOuterArc((SLStreamRadialSlot)slot)) {
                    [self expandOuterArcForSlot:(SLStreamRadialSlot)slot animated:YES];
                } else {
                    [self collapseOuterArcAnimated:YES];
                }
            }
            [self refreshAllAppearancesAnimated:YES];
        }
    } else {
        _tapStartedOnInteractive = NO;
    }
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (!_presented || _slideMode || _tapTouch == nil || ![touches containsObject:_tapTouch]) return;
    if (!_tapStartedOnInteractive) return;

    CGPoint point = [_tapTouch locationInView:self];
    BOOL canHitOuter = _touchMovedToOuter ||
                       (_expandedSlotAtTouchDown >= 0 && _expandedSlotAtTouchDown == _expandedInnerSlot) ||
                       (hypot(point.x - _tapTouchDownPoint.x, point.y - _tapTouchDownPoint.y) >= 10.0);
    if (canHitOuter) {
        NSInteger directOuter = [self directOuterSatelliteHitAtPoint:point];
        if (directOuter >= 0) {
            _touchMovedToOuter = YES;
            if (_hoveredOuterIndex != directOuter) {
                _hoveredInnerSlot = _expandedInnerSlot;
                _hoveredOuterIndex = directOuter;
                _hoveringCenter = NO;
                [_selectionFeedback selectionChanged];
                [self refreshAllAppearancesAnimated:YES];
            }
            return;
        }
    }

    if (canHitOuter) {
        [self evaluatePointerAtLocalPoint:point allowExpandingOuterArc:YES];
        if (_hoveredOuterIndex >= 0) {
            _touchMovedToOuter = YES;
        }
    }
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (!_presented || _slideMode || _tapTouch == nil || ![touches containsObject:_tapTouch]) return;

    CGPoint point = [_tapTouch locationInView:self];
    BOOL startedInteractive = _tapStartedOnInteractive;
    NSInteger expandedAtDown = _expandedSlotAtTouchDown;
    NSInteger initialSlotAtDown = _initialInnerSlotAtTouchDown;
    NSInteger hoveredOuter = _hoveredOuterIndex;
    NSInteger hoveredInner = _hoveredInnerSlot;
    BOOL movedToOuter = _touchMovedToOuter;

    _tapTouch = nil;
    _tapStartedOnInteractive = NO;
    _expandedSlotAtTouchDown = -1;
    _initialInnerSlotAtTouchDown = -1;
    _touchMovedToOuter = NO;

    if (!startedInteractive) {
        // Scrim tap dismisses cleanly
        [self dismissAnimated:YES];
        return;
    }

    // 1. Released on an outer satellite button -> execute immediately & close
    // Guard: do NOT misfire an outer satellite on a stationary first tap that just expanded this inner slot.
    BOOL allowOuterRelease = movedToOuter || (expandedAtDown >= 0 && expandedAtDown == _expandedInnerSlot);
    NSInteger finalOuter = allowOuterRelease ? [self directOuterSatelliteHitAtPoint:point] : -1;
    if (allowOuterRelease && finalOuter < 0 && hoveredOuter >= 0) {
        CGFloat dist = hypot(point.x - _resolvedCenter.x, point.y - _resolvedCenter.y);
        if (dist >= _innerOuterBoundaryRadius && dist <= _outerMaxReachRadius) {
            finalOuter = hoveredOuter;
        }
    }
    if (finalOuter >= 0 && finalOuter < (NSInteger)_outerSpecs.count) {
        [self triggerActionAndDismiss:_outerSpecs[(NSUInteger)finalOuter].action];
        return;
    }

    // 2. Released inside center deadzone -> close wheel
    CGFloat dist = hypot(point.x - _resolvedCenter.x, point.y - _resolvedCenter.y);
    if (dist < kSLRadialMenuDeadzoneRadius) {
        [self dismissAnimated:YES];
        return;
    }

    // 3. Released on an inner slot
    if (hoveredInner >= 0 && hoveredInner < SLStreamRadialSlotCount) {
        SLStreamRadialSlot slot = (SLStreamRadialSlot)hoveredInner;
        if (!SLInnerSlotHasOuterArc(slot)) {
            // Pure action inner slot (Keyboard, Disconnect) -> execute immediately & close
            [self triggerActionAndDismiss:SLPrimaryActionForInnerSlot(slot)];
            return;
        }
        // Inner slot WITH outer arc:
        // - If this same slot was ALREADY expanded at touch-down (2nd tap), execute its primary action & close!
        // - Otherwise keep the wheel open with its outer satellite arc fanned out!
        if (expandedAtDown == hoveredInner && initialSlotAtDown == hoveredInner && !movedToOuter) {
            [self triggerActionAndDismiss:SLPrimaryActionForInnerSlot(slot)];
        } else {
            _hoveredInnerSlot = -1;
            _hoveredOuterIndex = -1;
            [self expandOuterArcForSlot:slot animated:YES];
            [self refreshAllAppearancesAnimated:YES];
        }
        return;
    }

    // Released outside max reach -> clear hover (keep open if an arc is expanded, or dismiss if none)
    if (_expandedInnerSlot >= 0) {
        _hoveredInnerSlot = -1;
        _hoveredOuterIndex = -1;
        [self refreshAllAppearancesAnimated:YES];
    } else {
        [self dismissAnimated:YES];
    }
}

- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_tapTouch != nil && [touches containsObject:_tapTouch]) {
        _tapTouch = nil;
        _tapStartedOnInteractive = NO;
        _hoveredInnerSlot = -1;
        _hoveredOuterIndex = -1;
        _hoveringCenter = NO;
        [self refreshAllAppearancesAnimated:YES];
    }
}

- (BOOL)accessibilityPerformEscape {
    [self dismissAnimated:YES];
    return YES;
}

@end
#endif
