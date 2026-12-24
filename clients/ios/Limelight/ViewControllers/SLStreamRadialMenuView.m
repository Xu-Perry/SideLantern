#import "SLStreamRadialMenuView.h"
#include <math.h>

const CGFloat kSLRadialMenuDefaultOuterDiameter = 236.0;
const CGFloat kSLRadialMenuMinOuterDiameter     = 188.0;
const CGFloat kSLRadialMenuDefaultMargin        = 16.0;
const CGFloat kSLRadialMenuDeadzoneRadius       = 30.0;
const CGFloat kSLRadialMenuMaxReachRadius       = 210.0;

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
@property (nonatomic, copy, nullable) void (^onAccessibilityActivate)(SLStreamRadialSlot slot);
- (instancetype)initWithSlot:(SLStreamRadialSlot)slot title:(NSString *)title;
@end

@implementation SLRadialSlotItemView

- (instancetype)initWithSlot:(SLStreamRadialSlot)slot title:(NSString *)title {
    if ((self = [super initWithFrame:CGRectMake(0.0, 0.0, 62.0, 60.0)])) {
        _slot = slot;
        self.userInteractionEnabled = NO;
        self.backgroundColor = UIColor.clearColor;

        _iconCircle = [[UIView alloc] initWithFrame:CGRectMake(9.0, 0.0, 44.0, 44.0)];
        _iconCircle.layer.cornerRadius = 22.0;
        _iconCircle.layer.borderWidth = 0.75;
        _iconCircle.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.16].CGColor;
        _iconCircle.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.08];
        [self addSubview:_iconCircle];

        _iconView = [[UIImageView alloc] initWithFrame:CGRectMake(11.0, 11.0, 22.0, 22.0)];
        _iconView.contentMode = UIViewContentModeScaleAspectFit;
        [_iconCircle addSubview:_iconView];

        _titleLabel = [[UILabel alloc] initWithFrame:CGRectMake(0.0, 46.0, 62.0, 14.0)];
        _titleLabel.text = title;
        _titleLabel.font = [UIFont systemFontOfSize:10.5 weight:UIFontWeightMedium];
        _titleLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.88];
        _titleLabel.textAlignment = NSTextAlignmentCenter;
        _titleLabel.adjustsFontSizeToFitWidth = YES;
        _titleLabel.minimumScaleFactor = 0.78;
        _titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
        [self addSubview:_titleLabel];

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

    UISelectionFeedbackGenerator *_selectionFeedback;

    BOOL _presented;
    BOOL _slideMode;
    BOOL _slideEngaged;
    CGPoint _slideStartPoint;
    CGPoint _anchorCenter;
    CGPoint _resolvedCenter;
    CGRect _safeBounds;
    CGFloat _outerDiameter;
    CGFloat _orbitRadius;

    NSInteger _hoveredSlot;
    BOOL _hoveringCenter;
    BOOL _hasArcAngle;
    CGFloat _currentArcAngle;

    UITouch *_tapTouch;
    BOOL _tapStartedOnWheel;
}

- (instancetype)initWithFrame:(CGRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.backgroundColor = UIColor.clearColor;
        self.hidden = YES;
        self.accessibilityIdentifier = @"stream-radial-menu-overlay";
        self.accessibilityViewIsModal = YES;

        _hoveredSlot = -1;
        _outerDiameter = kSLRadialMenuDefaultOuterDiameter;
        _orbitRadius = 80.0;
        _selectionFeedback = [[UISelectionFeedbackGenerator alloc] init];

        // 1. Subtle dark scrim
        _scrimView = [[UIView alloc] initWithFrame:self.bounds];
        _scrimView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        _scrimView.backgroundColor = [UIColor colorWithWhite:0.0 alpha:0.24];
        _scrimView.alpha = 0.0;
        _scrimView.userInteractionEnabled = NO;
        [self addSubview:_scrimView];

        // 2. Wheel container (hosts drop shadow + frosted glass disc + active arc + center hub + 6 slots)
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
        _tintOverlay.backgroundColor = [UIColor colorWithRed:14.0 / 255.0 green:20.0 / 255.0 blue:18.0 / 255.0 alpha:0.58];
        [_glassDisc addSubview:_tintOverlay];

        // Subtle inner separator ring separating center hub from slot orbit
        _innerRingLayer = [CAShapeLayer layer];
        _innerRingLayer.fillColor = UIColor.clearColor.CGColor;
        _innerRingLayer.strokeColor = [UIColor colorWithWhite:1.0 alpha:0.10].CGColor;
        _innerRingLayer.lineWidth = 0.75;
        [_wheelContainer.layer addSublayer:_innerRingLayer];

        // Dynamic 60-degree emerald active arc tracking hovered slot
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

        // Pure minimalist center hub (44x44pt, ONLY xmark glyph, NO center text label)
        __weak typeof(self) weakSelf = self;
        _centerHub = [[SLRadialCenterHubView alloc] initWithFrame:CGRectMake(0.0, 0.0, 44.0, 44.0)];
        _centerHub.userInteractionEnabled = NO;
        _centerHub.backgroundColor = [UIColor colorWithRed:20.0 / 255.0 green:28.0 / 255.0 blue:25.0 / 255.0 alpha:0.84];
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

        // 6 clockwise slots from top (-90 deg)
        NSArray<NSString *> *titles = @[
            RadialLocalized(@"radial.slot.keyboard"),
            RadialLocalized(@"radial.slot.gamepad"),
            RadialLocalized(@"radial.slot.settings"),
            RadialLocalized(@"radial.slot.disconnect"),
            RadialLocalized(@"radial.slot.shortcuts"),
            RadialLocalized(@"radial.slot.mic"),
        ];
        NSArray<NSString *> *ids = @[
            @"radial-slot-keyboard",
            @"radial-slot-gamepad",
            @"radial-slot-settings",
            @"radial-slot-disconnect",
            @"radial-slot-shortcuts",
            @"radial-slot-mic",
        ];
        NSMutableArray<SLRadialSlotItemView *> *items = [NSMutableArray arrayWithCapacity:SLStreamRadialSlotCount];
        for (NSInteger i = 0; i < SLStreamRadialSlotCount; i++) {
            SLRadialSlotItemView *item = [[SLRadialSlotItemView alloc] initWithSlot:(SLStreamRadialSlot)i title:titles[i]];
            item.accessibilityIdentifier = ids[i];
            item.onAccessibilityActivate = ^(SLStreamRadialSlot selectedSlot) {
                SLStreamRadialMenuView *strongSelf = weakSelf;
                if (!strongSelf || !strongSelf->_presented) return;
                void (^onSelectCopy)(SLStreamRadialSlot) = strongSelf.onSelectSlot;
                [strongSelf dismissAnimated:YES];
                if (onSelectCopy) {
                    onSelectCopy(selectedSlot);
                }
            };
            [_wheelContainer addSubview:item];
            [items addObject:item];
        }
        _slotViews = items;

        [self rebuildWheelGeometryForDiameter:_outerDiameter];
        [self refreshSlotAppearancesAnimated:NO];
    }
    return self;
}

- (BOOL)isPresented {
    return _presented;
}

- (CGFloat)resolvedDiameterForSafeBounds:(CGRect)safeBounds {
    CGFloat minDim = MIN(CGRectGetWidth(safeBounds), CGRectGetHeight(safeBounds));
    if (minDim <= 0.0) {
        return kSLRadialMenuDefaultOuterDiameter;
    }
    CGFloat available = minDim - (kSLRadialMenuDefaultMargin * 2.0);
    return MIN(kSLRadialMenuDefaultOuterDiameter, MAX(kSLRadialMenuMinOuterDiameter, floor(available)));
}

- (void)rebuildWheelGeometryForDiameter:(CGFloat)diameter {
    _outerDiameter = diameter;
    CGFloat radius = diameter * 0.5;
    CGFloat scale = diameter / kSLRadialMenuDefaultOuterDiameter;
    _orbitRadius = round(80.0 * scale);

    _wheelContainer.bounds = CGRectMake(0.0, 0.0, diameter, diameter);
    _wheelContainer.layer.shadowPath = [UIBezierPath bezierPathWithOvalInRect:_wheelContainer.bounds].CGPath;

    _glassDisc.frame = _wheelContainer.bounds;
    _glassDisc.layer.cornerRadius = radius;

    CGPoint mid = CGPointMake(radius, radius);

    CGFloat innerRingRadius = round(radius * 0.34);
    _innerRingLayer.frame = _wheelContainer.bounds;
    _innerRingLayer.path = [UIBezierPath bezierPathWithArcCenter:mid
                                                          radius:innerRingRadius
                                                      startAngle:0.0
                                                        endAngle:(CGFloat)(2.0 * M_PI)
                                                       clockwise:YES].CGPath;

    // 60-degree arc centered at -90 deg (top); rotated smoothly via transform.rotation.z around wheel center
    CGFloat arcRadius = radius - 2.0;
    CGFloat halfSweep = (CGFloat)((54.0 * M_PI / 180.0) * 0.5);
    _activeArcLayer.bounds = _wheelContainer.bounds;
    _activeArcLayer.position = mid;
    _activeArcLayer.path = [UIBezierPath bezierPathWithArcCenter:mid
                                                          radius:arcRadius
                                                      startAngle:(CGFloat)(-M_PI_2) - halfSweep
                                                        endAngle:(CGFloat)(-M_PI_2) + halfSweep
                                                       clockwise:YES].CGPath;

    _centerHub.center = mid;

    CGFloat sector = (CGFloat)((2.0 * M_PI) / (double)SLStreamRadialSlotCount);
    for (NSInteger i = 0; i < (NSInteger)_slotViews.count; i++) {
        CGFloat angle = (CGFloat)(-M_PI_2) + sector * (CGFloat)i;
        CGPoint itemCenter = CGPointMake(mid.x + _orbitRadius * cos(angle),
                                         mid.y + _orbitRadius * sin(angle));
        _slotViews[i].center = itemCenter;
    }
}

#pragma mark - State Updates & Slot Styling

- (void)setKeyboardActive:(BOOL)keyboardActive {
    if (_keyboardActive == keyboardActive) return;
    _keyboardActive = keyboardActive;
    [self refreshSlotAppearancesAnimated:NO];
}

- (void)setGamepadActive:(BOOL)gamepadActive {
    if (_gamepadActive == gamepadActive) return;
    _gamepadActive = gamepadActive;
    [self refreshSlotAppearancesAnimated:NO];
}

- (void)setMicStatusSnapshot:(SLMicStatusSnapshot *)micStatusSnapshot {
    _micStatusSnapshot = [micStatusSnapshot copy];
    [self refreshSlotAppearancesAnimated:NO];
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

- (void)refreshSlotAppearancesAnimated:(BOOL)animated {
    UIImageSymbolConfiguration *iconConfig = [UIImageSymbolConfiguration configurationWithPointSize:18.0 weight:UIImageSymbolWeightMedium];

    void (^apply)(void) = ^{
        BOOL hasHover = (self->_hoveredSlot >= 0 && self->_hoveredSlot < SLStreamRadialSlotCount);
        for (NSInteger i = 0; i < (NSInteger)self->_slotViews.count; i++) {
            SLRadialSlotItemView *item = self->_slotViews[i];
            SLStreamRadialSlot slot = (SLStreamRadialSlot)i;
            BOOL isHovered = (self->_hoveredSlot == i);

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
                case SLStreamRadialSlotSettings:
                    symbolName = @"slider.horizontal.3";
                    break;
                case SLStreamRadialSlotDisconnect:
                    symbolName = @"power";
                    baseTint = RadialCoral();
                    baseFill = [RadialCoral() colorWithAlphaComponent:0.14];
                    baseBorder = [RadialCoral() colorWithAlphaComponent:0.38];
                    labelColor = [RadialCoral() colorWithAlphaComponent:0.95];
                    break;
                case SLStreamRadialSlotShortcuts:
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

            item.accessibilityTraits = UIAccessibilityTraitButton | (slotActive ? UIAccessibilityTraitSelected : 0);
            item.accessibilityValue = a11yValue;
            item.iconView.image = [UIImage systemImageNamed:symbolName withConfiguration:iconConfig];

            if (isHovered) {
                UIColor *accent = [self accentColorForSlot:slot];
                item.iconView.tintColor = (slot == SLStreamRadialSlotDisconnect) ? RadialCoral() : UIColor.whiteColor;
                item.iconCircle.backgroundColor = [accent colorWithAlphaComponent:0.32];
                item.iconCircle.layer.borderColor = accent.CGColor;
                item.iconCircle.layer.borderWidth = 1.5;
                item.titleLabel.textColor = UIColor.whiteColor;
                item.transform = CGAffineTransformMakeScale(1.15, 1.15);
                item.alpha = 1.0;
            } else {
                item.iconView.tintColor = baseTint;
                item.iconCircle.backgroundColor = baseFill;
                item.iconCircle.layer.borderColor = baseBorder.CGColor;
                item.iconCircle.layer.borderWidth = 0.75;
                item.titleLabel.textColor = labelColor;
                item.transform = CGAffineTransformIdentity;
                item.alpha = hasHover ? 0.58 : 1.0;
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
            self->_centerHub.backgroundColor = [UIColor colorWithRed:20.0 / 255.0 green:28.0 / 255.0 blue:25.0 / 255.0 alpha:0.84];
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

    [self updateActiveArcForSlot:_hoveredSlot animated:animated];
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

    // Choose shortest angular path so sweeping between slot 5 and slot 0 never spins 300 degrees
    CGFloat resolvedAngle = targetAngle;
    if (_hasArcAngle) {
        double diff = fmod((double)(targetAngle - _currentArcAngle), 2.0 * M_PI);
        if (diff > M_PI) diff -= 2.0 * M_PI;
        if (diff < -M_PI) diff += 2.0 * M_PI;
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

- (void)setHoveredSlot:(NSInteger)slot hoveringCenter:(BOOL)hoveringCenter animated:(BOOL)animated {
    BOOL slotChanged = (_hoveredSlot != slot);
    BOOL centerChanged = (_hoveringCenter != hoveringCenter);
    if (!slotChanged && !centerChanged) return;

    _hoveredSlot = slot;
    _hoveringCenter = hoveringCenter;
    if (slotChanged && slot >= 0) {
        [_selectionFeedback selectionChanged];
        [_selectionFeedback prepare];
    }
    [self refreshSlotAppearancesAnimated:animated];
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
    _anchorCenter = anchorCenter;
    _safeBounds = safeBounds;
    _slideMode = slideMode;
    _slideEngaged = NO;
    _slideStartPoint = (isfinite(initialTouchPoint.x) && isfinite(initialTouchPoint.y)) ? initialTouchPoint : anchorCenter;
    _presented = YES;
    _hoveredSlot = -1;
    _hoveringCenter = NO;
    _hasArcAngle = NO;
    _currentArcAngle = 0.0;
    _tapTouch = nil;
    _tapStartedOnWheel = NO;

    CGFloat diameter = [self resolvedDiameterForSafeBounds:safeBounds];
    [self rebuildWheelGeometryForDiameter:diameter];

    CGFloat wheelRadius = diameter * 0.5;
    _resolvedCenter = SLRadialMenuClampCenter(anchorCenter, safeBounds, wheelRadius, kSLRadialMenuDefaultMargin);

    self.hidden = NO;
    self.userInteractionEnabled = YES;
    [_selectionFeedback prepare];
    [self refreshSlotAppearancesAnimated:NO];

    [_wheelContainer.layer removeAllAnimations];
    [_scrimView.layer removeAllAnimations];
    _wheelContainer.center = anchorCenter;
    _wheelContainer.transform = CGAffineTransformMakeScale(0.35, 0.35);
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
    CGFloat diameter = [self resolvedDiameterForSafeBounds:safeBounds];
    if (fabs(diameter - _outerDiameter) > 0.5) {
        [self rebuildWheelGeometryForDiameter:diameter];
    }
    _resolvedCenter = SLRadialMenuClampCenter(anchorCenter, safeBounds, diameter * 0.5, kSLRadialMenuDefaultMargin);
    _wheelContainer.center = _resolvedCenter;
}

- (void)dismissAnimated:(BOOL)animated {
    BOOL wasPresented = _presented;
    if (!wasPresented && self.hidden) return;
    _presented = NO;
    _slideMode = NO;
    _slideEngaged = NO;
    _tapTouch = nil;
    _tapStartedOnWheel = NO;
    _hoveredSlot = -1;
    _hoveringCenter = NO;
    self.userInteractionEnabled = NO;

    void (^onDismissCopy)(void) = self.onDismiss;

    if (!animated) {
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
        return;
    }

    [UIView animateWithDuration:0.16
                          delay:0.0
                        options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionCurveEaseIn
                     animations:^{
        self->_wheelContainer.center = self->_anchorCenter;
        self->_wheelContainer.transform = CGAffineTransformMakeScale(0.42, 0.42);
        self->_wheelContainer.alpha = 0.0;
        self->_scrimView.alpha = 0.0;
    } completion:^(BOOL finished) {
        (void)finished;
        if (!self->_presented) {
            self.hidden = YES;
            self->_wheelContainer.transform = CGAffineTransformIdentity;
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

    CGVector delta = CGVectorMake(localPoint.x - _resolvedCenter.x, localPoint.y - _resolvedCenter.y);
    CGFloat dist = hypot(delta.dx, delta.dy);
    NSInteger slot = SLRadialMenuSlotIndexForVector(delta, kSLRadialMenuDeadzoneRadius, kSLRadialMenuMaxReachRadius, SLStreamRadialSlotCount);
    BOOL inCenter = (slot == -1 && dist < kSLRadialMenuDeadzoneRadius);
    [self setHoveredSlot:slot hoveringCenter:inCenter animated:YES];
}

- (void)endSlideAtPoint:(CGPoint)pointInSuperview cancelled:(BOOL)cancelled {
    if (!_presented) return;
    if (!cancelled && _slideEngaged) {
        [self updateSlidePoint:pointInSuperview];
    }
    NSInteger selectedSlot = (!cancelled && _slideEngaged) ? _hoveredSlot : -1;
    void (^onSelectCopy)(SLStreamRadialSlot) = self.onSelectSlot;

    [self dismissAnimated:YES];

    if (selectedSlot >= 0 && selectedSlot < SLStreamRadialSlotCount && onSelectCopy) {
        onSelectCopy((SLStreamRadialSlot)selectedSlot);
    }
}

#pragma mark - Persistent Tap / Drag Mode Touch Handling

- (NSInteger)slotForTapPoint:(CGPoint)point inCenter:(BOOL *)inCenterOut {
    CGVector delta = CGVectorMake(point.x - _resolvedCenter.x, point.y - _resolvedCenter.y);
    CGFloat dist = hypot(delta.dx, delta.dy);
    if (dist < kSLRadialMenuDeadzoneRadius) {
        if (inCenterOut) *inCenterOut = YES;
        return -1;
    }
    if (inCenterOut) *inCenterOut = NO;
    return SLRadialMenuSlotIndexForVector(delta, kSLRadialMenuDeadzoneRadius, kSLRadialMenuMaxReachRadius, SLStreamRadialSlotCount);
}

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (!_presented || _slideMode || _tapTouch != nil) return;
    UITouch *touch = touches.anyObject;
    if (touch == nil) return;
    _tapTouch = touch;

    CGPoint point = [touch locationInView:self];
    CGFloat dist = hypot(point.x - _resolvedCenter.x, point.y - _resolvedCenter.y);
    CGFloat hitOuterRadius = (_outerDiameter * 0.5) + 22.0;

    if (dist <= hitOuterRadius) {
        _tapStartedOnWheel = YES;
        BOOL inCenter = NO;
        NSInteger slot = [self slotForTapPoint:point inCenter:&inCenter];
        [self setHoveredSlot:slot hoveringCenter:inCenter animated:YES];
    } else {
        _tapStartedOnWheel = NO;
    }
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (!_presented || _slideMode || _tapTouch == nil || ![touches containsObject:_tapTouch]) return;
    if (!_tapStartedOnWheel) return;

    CGPoint point = [_tapTouch locationInView:self];
    BOOL inCenter = NO;
    NSInteger slot = [self slotForTapPoint:point inCenter:&inCenter];
    [self setHoveredSlot:slot hoveringCenter:inCenter animated:YES];
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (!_presented || _slideMode || _tapTouch == nil || ![touches containsObject:_tapTouch]) return;

    CGPoint point = [_tapTouch locationInView:self];
    BOOL startedOnWheel = _tapStartedOnWheel;
    _tapTouch = nil;
    _tapStartedOnWheel = NO;

    if (!startedOnWheel) {
        // Scrim tap dismisses cleanly
        [self dismissAnimated:YES];
        return;
    }

    BOOL inCenter = NO;
    NSInteger slot = [self slotForTapPoint:point inCenter:&inCenter];
    void (^onSelectCopy)(SLStreamRadialSlot) = self.onSelectSlot;

    if (slot >= 0 && slot < SLStreamRadialSlotCount) {
        [self dismissAnimated:YES];
        if (onSelectCopy) onSelectCopy((SLStreamRadialSlot)slot);
    } else {
        // Center xmark tap or released outside max reach dismisses cleanly
        [self dismissAnimated:YES];
    }
}

- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_tapTouch != nil && [touches containsObject:_tapTouch]) {
        _tapTouch = nil;
        _tapStartedOnWheel = NO;
        [self setHoveredSlot:-1 hoveringCenter:NO animated:YES];
    }
}

- (BOOL)accessibilityPerformEscape {
    [self dismissAnimated:YES];
    return YES;
}

@end
#endif
