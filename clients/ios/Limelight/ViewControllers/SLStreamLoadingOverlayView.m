#import "SLStreamLoadingOverlayView.h"
#if TARGET_OS_IPHONE
#import <QuartzCore/QuartzCore.h>
#endif
#include <math.h>

const CGFloat kSLBeaconStageSize = 148.0;
const CGFloat kSLBeaconGlowSize = 112.0;
const CGFloat kSLBeaconRippleBaseSize = 66.0;
const CGFloat kSLBeaconRippleLineWidth = 1.5;
const CGFloat kSLBeaconOuterArcDiameter = 112.0;
const CGFloat kSLBeaconOuterArcRadius = 52.0;
const CGFloat kSLBeaconOuterPrimaryArcDegrees = 65.0;
const CGFloat kSLBeaconOuterSecondaryArcDegrees = 65.0;
const CGFloat kSLBeaconOuterPrimaryLineWidth = 2.2;
const CGFloat kSLBeaconOuterSecondaryLineWidth = 1.6;
const CGFloat kSLBeaconOuterTrackLineWidth = 1.0;
const CGFloat kSLBeaconInnerArcDiameter = 84.0;
const CGFloat kSLBeaconInnerArcRadius = 38.0;
const CGFloat kSLBeaconInnerArcDegrees = 60.0;
const CGFloat kSLBeaconInnerLineWidth = 1.4;
const CGFloat kSLBeaconCoreDiameter = 48.0;
const CGFloat kSLBeaconWickDiameter = 9.0;
const CGFloat kSLBeaconLanternSize = 26.0;
const CGFloat kSLBeaconLanternDesignBox = 32.0;

const NSTimeInterval kSLBeaconBreatheDuration = 2.4;
const NSTimeInterval kSLBeaconRippleDuration = 2.4;
const NSTimeInterval kSLBeaconRipplePhaseOffset = 1.2;
const NSTimeInterval kSLBeaconOuterSpinDuration = 3.2;
const NSTimeInterval kSLBeaconInnerSpinDuration = 2.2;
const NSTimeInterval kSLBeaconWickPulseDuration = 1.6;
const NSTimeInterval kSLBeaconRevealDuration = 0.28;
const CGFloat kSLBeaconRevealEndScale = 1.36;

CGFloat SLStreamLoadingScaleForStageBounds(CGSize boundsSize) {
    CGFloat minSide = MIN(boundsSize.width, boundsSize.height);
    if (minSide <= 0.0) {
        return 1.0;
    }
    CGFloat paddedStage = kSLBeaconStageSize + 16.0;
    if (minSide >= paddedStage) {
        return 1.0;
    }
    CGFloat scaled = minSide / paddedStage;
    return MAX(0.5, scaled);
}

BOOL SLStreamLoadingCanStartFirstFrameReveal(SLStreamLoadingState state) {
    return state == SLStreamLoadingStateActive;
}

BOOL SLStreamLoadingShouldResumeAnimationsOnForeground(SLStreamLoadingState state) {
    return state == SLStreamLoadingStateActive;
}

BOOL SLStreamLoadingShouldResumeAnimations(SLStreamLoadingState state,
                                         BOOL isHidden,
                                         BOOL hasWindow,
                                         BOOL isPaused) {
    return SLStreamLoadingShouldResumeAnimationsOnForeground(state) &&
           !isHidden &&
           hasWindow &&
           !isPaused;
}

CGFloat SLStreamLoadingVeilCenterAlpha(BOOL translucentScrim) {
    return translucentScrim ? 0.50 : 1.0;
}

CGFloat SLStreamLoadingVeilOuterAlpha(BOOL translucentScrim) {
    return translucentScrim ? 0.70 : 1.0;
}

static void SLBeaconAddRect(CGMutablePathRef path, CGFloat x, CGFloat y, CGFloat w, CGFloat h, CGFloat sx, CGFloat sy) {
    CGPathMoveToPoint(path, NULL, x * sx, y * sy);
    CGPathAddLineToPoint(path, NULL, (x + w) * sx, y * sy);
    CGPathAddLineToPoint(path, NULL, (x + w) * sx, (y + h) * sy);
    CGPathAddLineToPoint(path, NULL, x * sx, (y + h) * sy);
    CGPathCloseSubpath(path);
}

CGPathRef SLBeaconCreateLanternPath(CGSize targetSize) {
    CGFloat width = MAX(0.0, targetSize.width);
    CGFloat height = MAX(0.0, targetSize.height);
    CGFloat sx = width / kSLBeaconLanternDesignBox;
    CGFloat sy = height / kSLBeaconLanternDesignBox;

    CGMutablePathRef path = CGPathCreateMutable();
    // Top cap: M13,7 L19,7 L19,11 L13,11 Z
    SLBeaconAddRect(path, 13.0, 7.0, 6.0, 4.0, sx, sy);
    // Hollow body outer: M10,11 L22,11 L22,21 L10,21 Z
    SLBeaconAddRect(path, 10.0, 11.0, 12.0, 10.0, sx, sy);
    // Hollow body inner cutout: M13,13 L19,13 L19,19 L13,19 Z (even-odd)
    SLBeaconAddRect(path, 13.0, 13.0, 6.0, 6.0, sx, sy);
    // Base: M9,22 L23,22 L23,25 L9,25 Z
    SLBeaconAddRect(path, 9.0, 22.0, 14.0, 3.0, sx, sy);
    return path;
}

#if TARGET_OS_IPHONE

static NSString *const kSLBeaconAnimGlowBreathe = @"beacon.glow.breathe";
static NSString *const kSLBeaconAnimRipple = @"beacon.ripple";
static NSString *const kSLBeaconAnimOuterSpin = @"beacon.outer.spin";
static NSString *const kSLBeaconAnimInnerSpin = @"beacon.inner.spin";
static NSString *const kSLBeaconAnimCoreBreathe = @"beacon.core.breathe";
static NSString *const kSLBeaconAnimWickPulse = @"beacon.wick.pulse";

static UIColor *SLBeaconRGBA(CGFloat r, CGFloat g, CGFloat b, CGFloat a) {
    return [UIColor colorWithRed:r / 255.0 green:g / 255.0 blue:b / 255.0 alpha:a];
}

@implementation SLStreamLoadingOverlayView {
    SLStreamLoadingState _loadingState;
    BOOL _translucentScrim;
    NSUInteger _transitionToken;
    BOOL _animationsPaused;

    UIView *_veilView;
    CAGradientLayer *_veilGradientLayer;

    UIView *_stageView;
    CAGradientLayer *_glowLayer;
    CAShapeLayer *_rippleLayerA;
    CAShapeLayer *_rippleLayerB;
    CAShapeLayer *_outerTrackLayer;
    CALayer *_outerSpinLayer;
    CALayer *_innerSpinLayer;
    CALayer *_coreContainerLayer;
    CAGradientLayer *_coreGlassLayer;
    CAGradientLayer *_wickLayer;
    CAShapeLayer *_lanternLayer;

    UIViewPropertyAnimator *_revealAnimator;
}

+ (UIColor *)forestBaseBackgroundColor {
    return SLBeaconRGBA(7.0, 10.0, 9.0, 1.0); // #070A09
}

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        _loadingState = SLStreamLoadingStateActive;
        self.userInteractionEnabled = NO;
        self.backgroundColor = [UIColor clearColor];
        self.opaque = NO;
        self.accessibilityIdentifier = @"stream-loading-beacon";
        self.isAccessibilityElement = NO;

        [self buildLayers];
        [self applyScrimAppearance:NO];
        [self updateLayerGeometryForBounds:self.bounds];
        [self attachRepeatingAnimations];
        [self registerForegroundObserver];
    }
    return self;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [_revealAnimator stopAnimation:YES];
    _revealAnimator = nil;
    [self removeAllBeaconAnimations];
}

- (SLStreamLoadingState)loadingState {
    return _loadingState;
}

- (BOOL)isTranslucentScrim {
    return _translucentScrim;
}

- (void)applyScrimAppearance:(BOOL)translucentScrim {
    _translucentScrim = translucentScrim;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    if (translucentScrim) {
        _veilView.backgroundColor = [UIColor clearColor];
        CGFloat centerAlpha = SLStreamLoadingVeilCenterAlpha(YES);
        CGFloat outerAlpha = SLStreamLoadingVeilOuterAlpha(YES);
        _veilGradientLayer.colors = @[
            (__bridge id)SLBeaconRGBA(10.0, 16.0, 14.0, centerAlpha).CGColor,
            (__bridge id)SLBeaconRGBA(7.0, 10.0, 9.0, outerAlpha).CGColor,
            (__bridge id)SLBeaconRGBA(7.0, 10.0, 9.0, outerAlpha).CGColor,
        ];
    } else {
        _veilView.backgroundColor = [SLStreamLoadingOverlayView forestBaseBackgroundColor];
        _veilGradientLayer.colors = @[
            (__bridge id)SLBeaconRGBA(13.0, 22.0, 19.0, SLStreamLoadingVeilCenterAlpha(NO)).CGColor, // #0D1613
            (__bridge id)SLBeaconRGBA(7.0, 10.0, 9.0, SLStreamLoadingVeilOuterAlpha(NO)).CGColor,     // #070A09
            (__bridge id)SLBeaconRGBA(7.0, 10.0, 9.0, SLStreamLoadingVeilOuterAlpha(NO)).CGColor,
        ];
    }
    _veilGradientLayer.locations = @[@0.0, @0.72, @1.0];
    [CATransaction commit];
}

- (void)registerForegroundObserver {
    [NSNotificationCenter.defaultCenter removeObserver:self
                                                  name:UIApplicationWillEnterForegroundNotification
                                                object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(handleWillEnterForeground:)
                                               name:UIApplicationWillEnterForegroundNotification
                                             object:nil];
}

- (void)activateWithTranslucentScrim:(BOOL)translucentScrim {
    _transitionToken += 1;
    [_revealAnimator stopAnimation:YES];
    _revealAnimator = nil;

    _loadingState = SLStreamLoadingStateActive;
    _animationsPaused = NO;
    [self applyScrimAppearance:translucentScrim];

    self.hidden = NO;
    _stageView.alpha = 1.0;
    _veilView.alpha = 1.0;
    [self updateLayerGeometryForBounds:self.bounds];
    if (CGRectIsEmpty(self.bounds)) {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        _stageView.bounds = CGRectMake(0.0, 0.0, kSLBeaconStageSize, kSLBeaconStageSize);
        _stageView.transform = CGAffineTransformIdentity;
        [CATransaction commit];
    }
    [self registerForegroundObserver];
    [self attachRepeatingAnimations];
}

- (void)showInView:(UIView *)container translucentScrim:(BOOL)translucentScrim {
    if (container == nil) {
        return;
    }
    if (_loadingState == SLStreamLoadingStateActive &&
        self.superview == container &&
        !self.hidden &&
        _translucentScrim == translucentScrim) {
        [self resumeAnimationsIfActive];
        return;
    }

    if (self.superview != container) {
        [container addSubview:self];
    }
    self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    self.frame = container.bounds;
    [self activateWithTranslucentScrim:translucentScrim];
}

- (void)showWithTranslucentScrim:(BOOL)translucentScrim {
    if (self.superview != nil) {
        [self showInView:self.superview translucentScrim:translucentScrim];
        return;
    }
    [self activateWithTranslucentScrim:translucentScrim];
}

- (void)buildLayers {
    // Full-screen radial dark-forest veil: #0D1613 -> #070A09 @ 72%.
    _veilView = [[UIView alloc] initWithFrame:self.bounds];
    _veilView.userInteractionEnabled = NO;
    _veilView.backgroundColor = [SLStreamLoadingOverlayView forestBaseBackgroundColor];
    _veilView.clipsToBounds = YES;
    [self addSubview:_veilView];

    _veilGradientLayer = [CAGradientLayer layer];
    _veilGradientLayer.type = kCAGradientLayerRadial;
    _veilGradientLayer.startPoint = CGPointMake(0.5, 0.5);
    _veilGradientLayer.endPoint = CGPointMake(1.0, 1.0);
    [_veilView.layer addSublayer:_veilGradientLayer];

    // Logical 148x148 centered optical stage.
    _stageView = [[UIView alloc] initWithFrame:CGRectMake(0.0, 0.0, kSLBeaconStageSize, kSLBeaconStageSize)];
    _stageView.userInteractionEnabled = NO;
    _stageView.backgroundColor = [UIColor clearColor];
    [self addSubview:_stageView];

    CGPoint stageCenter = CGPointMake(kSLBeaconStageSize * 0.5, kSLBeaconStageSize * 0.5);

    // Layer 1: Center breathing glow (112x112).
    _glowLayer = [CAGradientLayer layer];
    _glowLayer.type = kCAGradientLayerRadial;
    _glowLayer.bounds = CGRectMake(0.0, 0.0, kSLBeaconGlowSize, kSLBeaconGlowSize);
    _glowLayer.position = stageCenter;
    _glowLayer.startPoint = CGPointMake(0.5, 0.5);
    _glowLayer.endPoint = CGPointMake(1.0, 1.0);
    _glowLayer.colors = @[
        (__bridge id)SLBeaconRGBA(52.0, 211.0, 153.0, 0.34).CGColor,
        (__bridge id)SLBeaconRGBA(255.0, 226.0, 158.0, 0.10).CGColor,
        (__bridge id)SLBeaconRGBA(52.0, 211.0, 153.0, 0.0).CGColor,
        (__bridge id)SLBeaconRGBA(52.0, 211.0, 153.0, 0.0).CGColor,
    ];
    _glowLayer.locations = @[@0.0, @0.38, @0.70, @1.0];
    [_stageView.layer addSublayer:_glowLayer];

    // Layer 2: Dual staggered optical ripple rings (base 66pt, lineWidth 1.5pt).
    _rippleLayerA = [self makeRippleLayerCenteredAt:stageCenter];
    _rippleLayerB = [self makeRippleLayerCenteredAt:stageCenter];
    [_stageView.layer addSublayer:_rippleLayerA];
    [_stageView.layer addSublayer:_rippleLayerB];

    // Layer 3: Outer sweeping dual light arcs (112pt, r = 52pt).
    _outerTrackLayer = [CAShapeLayer layer];
    _outerTrackLayer.bounds = CGRectMake(0.0, 0.0, kSLBeaconOuterArcDiameter, kSLBeaconOuterArcDiameter);
    _outerTrackLayer.position = stageCenter;
    CGPoint outerCenter = CGPointMake(kSLBeaconOuterArcDiameter * 0.5, kSLBeaconOuterArcDiameter * 0.5);
    UIBezierPath *trackPath = [UIBezierPath bezierPathWithArcCenter:outerCenter
                                                             radius:kSLBeaconOuterArcRadius
                                                         startAngle:0.0
                                                           endAngle:(CGFloat)(M_PI * 2.0)
                                                          clockwise:YES];
    _outerTrackLayer.path = trackPath.CGPath;
    _outerTrackLayer.fillColor = [UIColor clearColor].CGColor;
    _outerTrackLayer.strokeColor = SLBeaconRGBA(255.0, 255.0, 255.0, 0.06).CGColor;
    _outerTrackLayer.lineWidth = kSLBeaconOuterTrackLineWidth;
    [_stageView.layer addSublayer:_outerTrackLayer];

    _outerSpinLayer = [CALayer layer];
    _outerSpinLayer.bounds = CGRectMake(0.0, 0.0, kSLBeaconOuterArcDiameter, kSLBeaconOuterArcDiameter);
    _outerSpinLayer.position = stageCenter;
    [_stageView.layer addSublayer:_outerSpinLayer];

    CALayer *primaryArc = [self makeTrailingArcLayerWithDiameter:kSLBeaconOuterArcDiameter
                                                          radius:kSLBeaconOuterArcRadius
                                                      arcDegrees:kSLBeaconOuterPrimaryArcDegrees
                                                       lineWidth:kSLBeaconOuterPrimaryLineWidth
                                                       peakAlpha:0.95
                                                   rotationAngle:0.0];
    CALayer *secondaryArc = [self makeTrailingArcLayerWithDiameter:kSLBeaconOuterArcDiameter
                                                            radius:kSLBeaconOuterArcRadius
                                                        arcDegrees:kSLBeaconOuterSecondaryArcDegrees
                                                         lineWidth:kSLBeaconOuterSecondaryLineWidth
                                                         peakAlpha:0.52
                                                     rotationAngle:(CGFloat)M_PI];
    [_outerSpinLayer addSublayer:primaryArc];
    [_outerSpinLayer addSublayer:secondaryArc];

    // Layer 4: Inner counter-rotating faint arc (84pt, r = 38pt).
    _innerSpinLayer = [CALayer layer];
    _innerSpinLayer.bounds = CGRectMake(0.0, 0.0, kSLBeaconInnerArcDiameter, kSLBeaconInnerArcDiameter);
    _innerSpinLayer.position = stageCenter;
    CGPoint innerCenter = CGPointMake(kSLBeaconInnerArcDiameter * 0.5, kSLBeaconInnerArcDiameter * 0.5);
    CAShapeLayer *innerArcShape = [CAShapeLayer layer];
    innerArcShape.bounds = _innerSpinLayer.bounds;
    innerArcShape.position = innerCenter;
    UIBezierPath *innerPath = [UIBezierPath bezierPathWithArcCenter:innerCenter
                                                             radius:kSLBeaconInnerArcRadius
                                                         startAngle:(CGFloat)(-M_PI_2)
                                                           endAngle:(CGFloat)(-M_PI_2 + (kSLBeaconInnerArcDegrees * M_PI / 180.0))
                                                          clockwise:YES];
    innerArcShape.path = innerPath.CGPath;
    innerArcShape.fillColor = [UIColor clearColor].CGColor;
    innerArcShape.strokeColor = SLBeaconRGBA(235.0, 250.0, 233.0, 0.50).CGColor;
    innerArcShape.lineWidth = kSLBeaconInnerLineWidth;
    innerArcShape.lineCap = kCALineCapRound;
    [_innerSpinLayer addSublayer:innerArcShape];
    [_stageView.layer addSublayer:_innerSpinLayer];

    // Layer 5: Center lantern core (48pt glass disc + warm wick + SideLantern glyph).
    _coreContainerLayer = [CALayer layer];
    _coreContainerLayer.bounds = CGRectMake(0.0, 0.0, kSLBeaconCoreDiameter, kSLBeaconCoreDiameter);
    _coreContainerLayer.position = stageCenter;
    _coreContainerLayer.shadowColor = SLBeaconRGBA(52.0, 211.0, 153.0, 1.0).CGColor;
    _coreContainerLayer.shadowOpacity = 0.28f;
    _coreContainerLayer.shadowRadius = 12.0;
    _coreContainerLayer.shadowOffset = CGSizeZero;
    UIBezierPath *coreShadowPath = [UIBezierPath bezierPathWithOvalInRect:_coreContainerLayer.bounds];
    _coreContainerLayer.shadowPath = coreShadowPath.CGPath;
    [_stageView.layer addSublayer:_coreContainerLayer];

    CGPoint coreCenter = CGPointMake(kSLBeaconCoreDiameter * 0.5, kSLBeaconCoreDiameter * 0.5);

    _coreGlassLayer = [CAGradientLayer layer];
    _coreGlassLayer.type = kCAGradientLayerRadial;
    _coreGlassLayer.bounds = _coreContainerLayer.bounds;
    _coreGlassLayer.position = coreCenter;
    _coreGlassLayer.cornerRadius = kSLBeaconCoreDiameter * 0.5;
    _coreGlassLayer.masksToBounds = YES;
    _coreGlassLayer.borderWidth = 1.0;
    _coreGlassLayer.borderColor = SLBeaconRGBA(52.0, 211.0, 153.0, 0.36).CGColor;
    _coreGlassLayer.startPoint = CGPointMake(0.5, 0.44);
    _coreGlassLayer.endPoint = CGPointMake(1.0, 0.94);
    _coreGlassLayer.colors = @[
        (__bridge id)SLBeaconRGBA(36.0, 87.0, 66.0, 0.72).CGColor,
        (__bridge id)SLBeaconRGBA(14.0, 22.0, 19.0, 0.92).CGColor,
    ];
    _coreGlassLayer.locations = @[@0.0, @1.0];
    [_coreContainerLayer addSublayer:_coreGlassLayer];

    // Warm wick glow (9pt) centered behind the hollow lantern window.
    _wickLayer = [CAGradientLayer layer];
    _wickLayer.type = kCAGradientLayerRadial;
    _wickLayer.bounds = CGRectMake(0.0, 0.0, kSLBeaconWickDiameter, kSLBeaconWickDiameter);
    _wickLayer.position = coreCenter;
    _wickLayer.startPoint = CGPointMake(0.5, 0.5);
    _wickLayer.endPoint = CGPointMake(1.0, 1.0);
    _wickLayer.colors = @[
        (__bridge id)SLBeaconRGBA(255.0, 247.0, 214.0, 1.0).CGColor, // #FFF7D6
        (__bridge id)SLBeaconRGBA(52.0, 211.0, 153.0, 1.0).CGColor,  // #34D399 @ 68%
        (__bridge id)SLBeaconRGBA(52.0, 211.0, 153.0, 0.0).CGColor,
    ];
    _wickLayer.locations = @[@0.0, @0.68, @1.0];
    [_coreContainerLayer addSublayer:_wickLayer];

    // Minimalist SideLantern glyph (26x26 from 32x32 design coordinates, even-odd fill).
    _lanternLayer = [CAShapeLayer layer];
    _lanternLayer.bounds = CGRectMake(0.0, 0.0, kSLBeaconLanternSize, kSLBeaconLanternSize);
    _lanternLayer.position = coreCenter;
    CGPathRef lanternPath = SLBeaconCreateLanternPath(CGSizeMake(kSLBeaconLanternSize, kSLBeaconLanternSize));
    _lanternLayer.path = lanternPath;
    CGPathRelease(lanternPath);
    _lanternLayer.fillColor = SLBeaconRGBA(235.0, 250.0, 233.0, 1.0).CGColor; // #EBFAE9
    _lanternLayer.fillRule = kCAFillRuleEvenOdd;
    [_coreContainerLayer addSublayer:_lanternLayer];
}

- (CAShapeLayer *)makeRippleLayerCenteredAt:(CGPoint)center {
    CAShapeLayer *layer = [CAShapeLayer layer];
    layer.bounds = CGRectMake(0.0, 0.0, kSLBeaconRippleBaseSize, kSLBeaconRippleBaseSize);
    layer.position = center;
    layer.path = [UIBezierPath bezierPathWithOvalInRect:layer.bounds].CGPath;
    layer.fillColor = [UIColor clearColor].CGColor;
    layer.strokeColor = SLBeaconRGBA(52.0, 211.0, 153.0, 0.65).CGColor;
    layer.lineWidth = kSLBeaconRippleLineWidth;
    layer.opacity = 0.0f;
    return layer;
}

- (CALayer *)makeTrailingArcLayerWithDiameter:(CGFloat)diameter
                                       radius:(CGFloat)radius
                                   arcDegrees:(CGFloat)arcDegrees
                                    lineWidth:(CGFloat)lineWidth
                                    peakAlpha:(CGFloat)peakAlpha
                                rotationAngle:(CGFloat)rotationAngle {
    CGRect bounds = CGRectMake(0.0, 0.0, diameter, diameter);
    CGPoint center = CGPointMake(diameter * 0.5, diameter * 0.5);
    const CGFloat startFraction = 0.02;
    const CGFloat arcFraction = arcDegrees / 360.0;
    const CGFloat endFraction = startFraction + arcFraction;

    CAGradientLayer *gradient = [CAGradientLayer layer];
    gradient.type = kCAGradientLayerConic;
    gradient.bounds = bounds;
    gradient.position = center;
    gradient.startPoint = CGPointMake(0.5, 0.5);
    gradient.endPoint = CGPointMake(1.0, 0.5); // 0 rad at 3 o'clock, sweeps clockwise in UIKit coordinates.
    gradient.colors = @[
        (__bridge id)SLBeaconRGBA(52.0, 211.0, 153.0, 0.0).CGColor,
        (__bridge id)SLBeaconRGBA(52.0, 211.0, 153.0, 0.0).CGColor,
        (__bridge id)SLBeaconRGBA(52.0, 211.0, 153.0, peakAlpha).CGColor,
        (__bridge id)SLBeaconRGBA(52.0, 211.0, 153.0, peakAlpha).CGColor,
        (__bridge id)SLBeaconRGBA(52.0, 211.0, 153.0, 0.0).CGColor,
        (__bridge id)SLBeaconRGBA(52.0, 211.0, 153.0, 0.0).CGColor,
    ];
    gradient.locations = @[
        @0.0,
        @(startFraction),
        @(endFraction),
        @(endFraction + 0.025),
        @(endFraction + 0.03),
        @1.0,
    ];

    CAShapeLayer *mask = [CAShapeLayer layer];
    mask.bounds = bounds;
    mask.position = center;
    UIBezierPath *arcPath = [UIBezierPath bezierPathWithArcCenter:center
                                                           radius:radius
                                                       startAngle:(CGFloat)(startFraction * M_PI * 2.0)
                                                         endAngle:(CGFloat)(endFraction * M_PI * 2.0)
                                                        clockwise:YES];
    mask.path = arcPath.CGPath;
    mask.fillColor = [UIColor clearColor].CGColor;
    mask.strokeColor = [UIColor whiteColor].CGColor;
    mask.lineWidth = lineWidth;
    mask.lineCap = kCALineCapRound;
    gradient.mask = mask;

    if (rotationAngle != 0.0) {
        gradient.transform = CATransform3DMakeRotation(rotationAngle, 0.0, 0.0, 1.0);
    }
    return gradient;
}

- (void)layoutSubviews {
    [super layoutSubviews];
    [self updateLayerGeometryForBounds:self.bounds];
}

- (void)updateLayerGeometryForBounds:(CGRect)bounds {
    if (CGRectIsEmpty(bounds)) {
        return;
    }
    [CATransaction begin];
    [CATransaction setDisableActions:YES];

    _veilView.frame = bounds;
    CGFloat maxSide = MAX(CGRectGetWidth(bounds), CGRectGetHeight(bounds));
    _veilGradientLayer.bounds = CGRectMake(0.0, 0.0, maxSide, maxSide);
    _veilGradientLayer.position = CGPointMake(CGRectGetWidth(bounds) * 0.5, CGRectGetHeight(bounds) * 0.5);

    _stageView.center = CGPointMake(CGRectGetMidX(bounds), CGRectGetMidY(bounds));
    if (_loadingState == SLStreamLoadingStateActive) {
        _stageView.bounds = CGRectMake(0.0, 0.0, kSLBeaconStageSize, kSLBeaconStageSize);
        CGFloat scale = SLStreamLoadingScaleForStageBounds(bounds.size);
        _stageView.transform = (scale == 1.0) ? CGAffineTransformIdentity : CGAffineTransformMakeScale(scale, scale);
    }

    [CATransaction commit];
}

- (CAAnimationGroup *)makeBreatheGroupWithDuration:(CFTimeInterval)duration
                                        scaleStart:(CGFloat)scaleStart
                                          scaleEnd:(CGFloat)scaleEnd
                                      opacityStart:(CGFloat)opacityStart
                                        opacityEnd:(CGFloat)opacityEnd
                                    includeOpacity:(BOOL)includeOpacity {
    CAMediaTimingFunction *ease = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut];

    CAKeyframeAnimation *scaleAnim = [CAKeyframeAnimation animationWithKeyPath:@"transform.scale"];
    scaleAnim.keyTimes = @[@0.0, @0.5, @1.0];
    scaleAnim.values = @[@(scaleStart), @(scaleEnd), @(scaleStart)];
    scaleAnim.timingFunctions = @[ease, ease];

    NSMutableArray<CAAnimation *> *animations = [NSMutableArray arrayWithObject:scaleAnim];
    if (includeOpacity) {
        CAKeyframeAnimation *opacityAnim = [CAKeyframeAnimation animationWithKeyPath:@"opacity"];
        opacityAnim.keyTimes = @[@0.0, @0.5, @1.0];
        opacityAnim.values = @[@(opacityStart), @(opacityEnd), @(opacityStart)];
        opacityAnim.timingFunctions = @[ease, ease];
        [animations addObject:opacityAnim];
    }

    CAAnimationGroup *group = [CAAnimationGroup animation];
    group.animations = animations;
    group.duration = duration;
    group.repeatCount = HUGE_VALF;
    group.removedOnCompletion = NO;
    group.fillMode = kCAFillModeBoth;
    return group;
}

- (CAAnimationGroup *)makeRippleGroupWithTimeOffset:(CFTimeInterval)timeOffset {
    CAMediaTimingFunction *curve = [CAMediaTimingFunction functionWithControlPoints:0.18f :0.85f :0.32f :1.0f];

    CABasicAnimation *scaleAnim = [CABasicAnimation animationWithKeyPath:@"transform.scale"];
    scaleAnim.fromValue = @0.75;
    scaleAnim.toValue = @2.05;

    CABasicAnimation *opacityAnim = [CABasicAnimation animationWithKeyPath:@"opacity"];
    opacityAnim.fromValue = @0.78;
    opacityAnim.toValue = @0.0;

    CAAnimationGroup *group = [CAAnimationGroup animation];
    group.animations = @[scaleAnim, opacityAnim];
    group.duration = kSLBeaconRippleDuration;
    group.timeOffset = timeOffset;
    group.timingFunction = curve;
    group.repeatCount = HUGE_VALF;
    group.removedOnCompletion = NO;
    group.fillMode = kCAFillModeBoth;
    return group;
}

- (CABasicAnimation *)makeSpinAnimationWithDuration:(CFTimeInterval)duration clockwise:(BOOL)clockwise {
    CABasicAnimation *spin = [CABasicAnimation animationWithKeyPath:@"transform.rotation.z"];
    spin.fromValue = @0.0;
    spin.toValue = @(clockwise ? (M_PI * 2.0) : (-M_PI * 2.0));
    spin.duration = duration;
    spin.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionLinear];
    spin.repeatCount = HUGE_VALF;
    spin.removedOnCompletion = NO;
    spin.fillMode = kCAFillModeBoth;
    return spin;
}

- (void)attachRepeatingAnimations {
    _animationsPaused = NO;

    CAAnimationGroup *glowGroup = [self makeBreatheGroupWithDuration:kSLBeaconBreatheDuration
                                                          scaleStart:0.92
                                                            scaleEnd:1.16
                                                        opacityStart:0.70
                                                          opacityEnd:1.0
                                                      includeOpacity:YES];
    [_glowLayer addAnimation:glowGroup forKey:kSLBeaconAnimGlowBreathe];

    [_rippleLayerA addAnimation:[self makeRippleGroupWithTimeOffset:0.0] forKey:kSLBeaconAnimRipple];
    [_rippleLayerB addAnimation:[self makeRippleGroupWithTimeOffset:kSLBeaconRipplePhaseOffset] forKey:kSLBeaconAnimRipple];

    [_outerSpinLayer addAnimation:[self makeSpinAnimationWithDuration:kSLBeaconOuterSpinDuration clockwise:YES]
                           forKey:kSLBeaconAnimOuterSpin];
    [_innerSpinLayer addAnimation:[self makeSpinAnimationWithDuration:kSLBeaconInnerSpinDuration clockwise:NO]
                           forKey:kSLBeaconAnimInnerSpin];

    CAAnimationGroup *coreGroup = [self makeBreatheGroupWithDuration:kSLBeaconBreatheDuration
                                                          scaleStart:0.98
                                                            scaleEnd:1.04
                                                        opacityStart:1.0
                                                          opacityEnd:1.0
                                                      includeOpacity:NO];
    [_coreContainerLayer addAnimation:coreGroup forKey:kSLBeaconAnimCoreBreathe];

    CAAnimationGroup *wickGroup = [self makeBreatheGroupWithDuration:kSLBeaconWickPulseDuration
                                                          scaleStart:0.85
                                                            scaleEnd:1.25
                                                        opacityStart:0.75
                                                          opacityEnd:1.0
                                                      includeOpacity:YES];
    [_wickLayer addAnimation:wickGroup forKey:kSLBeaconAnimWickPulse];
}

- (void)removeAllBeaconAnimations {
    [_glowLayer removeAllAnimations];
    [_rippleLayerA removeAllAnimations];
    [_rippleLayerB removeAllAnimations];
    [_outerSpinLayer removeAllAnimations];
    [_innerSpinLayer removeAllAnimations];
    [_coreContainerLayer removeAllAnimations];
    [_wickLayer removeAllAnimations];
    [_stageView.layer removeAllAnimations];
    [_veilView.layer removeAllAnimations];
}

- (void)resumeAnimationsIfAllowedForceReattach:(BOOL)force {
    if (!SLStreamLoadingShouldResumeAnimations(_loadingState,
                                               self.hidden,
                                               self.window != nil,
                                               _animationsPaused)) {
        return;
    }
    if (force || [_glowLayer animationForKey:kSLBeaconAnimGlowBreathe] == nil) {
        [self attachRepeatingAnimations];
    }
}

- (void)resumeAnimationsIfActive {
    [self resumeAnimationsIfAllowedForceReattach:NO];
}

- (void)resumeAnimationsAfterAppearance {
    if (_loadingState != SLStreamLoadingStateActive || self.hidden || self.superview == nil) {
        return;
    }
    BOOL wasPaused = _animationsPaused;
    _animationsPaused = NO;
    if (wasPaused || [_glowLayer animationForKey:kSLBeaconAnimGlowBreathe] == nil) {
        [self attachRepeatingAnimations];
    }
}

- (void)pauseAnimationsIfActive {
    if (_loadingState != SLStreamLoadingStateActive) {
        return;
    }
    _animationsPaused = YES;
    [self removeAllBeaconAnimations];
}

- (void)handleWillEnterForeground:(NSNotification *)notification {
    (void)notification;
    [self resumeAnimationsIfAllowedForceReattach:YES];
}

- (void)dismissWithFirstFrameRevealCompletion:(nullable dispatch_block_t)completion {
    if (!SLStreamLoadingCanStartFirstFrameReveal(_loadingState)) {
        if (_loadingState == SLStreamLoadingStateDismissed && completion != nil) {
            completion();
        }
        return;
    }

    _loadingState = SLStreamLoadingStateRevealing;
    _transitionToken += 1;
    NSUInteger token = _transitionToken;

    CGFloat baseScale = SLStreamLoadingScaleForStageBounds(self.bounds.size);
    CGFloat endScale = baseScale * kSLBeaconRevealEndScale;

    UICubicTimingParameters *timing = [[UICubicTimingParameters alloc] initWithControlPoint1:CGPointMake(0.22, 1.0)
                                                                               controlPoint2:CGPointMake(0.36, 1.0)];
    UIViewPropertyAnimator *animator = [[UIViewPropertyAnimator alloc] initWithDuration:kSLBeaconRevealDuration
                                                                       timingParameters:timing];
    __weak typeof(self) weakSelf = self;
    [animator addAnimations:^{
        SLStreamLoadingOverlayView *strongSelf = weakSelf;
        if (!strongSelf) {
            return;
        }
        strongSelf->_stageView.transform = CGAffineTransformMakeScale(endScale, endScale);
        strongSelf->_stageView.alpha = 0.0;
        strongSelf->_veilView.alpha = 0.0;
    }];
    [animator addCompletion:^(UIViewAnimatingPosition finalPosition) {
        (void)finalPosition;
        SLStreamLoadingOverlayView *strongSelf = weakSelf;
        if (!strongSelf || strongSelf->_transitionToken != token || strongSelf->_loadingState != SLStreamLoadingStateRevealing) {
            return;
        }
        [strongSelf finalizeDismissal];
        if (completion != nil) {
            completion();
        }
    }];
    _revealAnimator = animator;
    [animator startAnimation];
}

- (void)dismissImmediately {
    if (_loadingState == SLStreamLoadingStateDismissed) {
        return;
    }
    _transitionToken += 1;
    [_revealAnimator stopAnimation:YES];
    _revealAnimator = nil;
    [self finalizeDismissal];
}

- (void)finalizeDismissal {
    _loadingState = SLStreamLoadingStateDismissed;
    _animationsPaused = NO;
    _revealAnimator = nil;
    [NSNotificationCenter.defaultCenter removeObserver:self
                                                  name:UIApplicationWillEnterForegroundNotification
                                                object:nil];
    [self removeAllBeaconAnimations];
    self.hidden = YES;
    UIView *parent = self.superview;
    [self removeFromSuperview];
    [parent setNeedsLayout];
}

@end

#endif
