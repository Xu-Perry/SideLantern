//
//  OnScreenControlsEditorView.m
//  Moonlight
//

#import "OnScreenControlsEditorView.h"
#import "OnScreenControls.h"
#import "SLGamepadMacroEditorView.h"
#import <QuartzCore/QuartzCore.h>

#if !TARGET_OS_TV

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

static const CGFloat kEditorSeparateTopInset = 64.0;
static const CGFloat kEditorTouchExpandPadding = 10.0;
static const CGFloat kNarrowHeaderWidthThreshold = 420.0;

static NSString *EditorText(NSString *key) {
    return NSLocalizedStringFromTable(key, @"StreamTarget", nil);
}

static UIColor *EditorAccentColor(void) {
    return [UIColor colorWithRed:116.0 / 255.0 green:214.0 / 255.0 blue:158.0 / 255.0 alpha:1.0];
}

static NSString *DisplayNameForElementKey(NSString *key) {
    if ([key isEqualToString:kVirtualGamepadElementDpad]) return @"D-Pad";
    if ([key isEqualToString:kVirtualGamepadElementA]) return @"A";
    if ([key isEqualToString:kVirtualGamepadElementB]) return @"B";
    if ([key isEqualToString:kVirtualGamepadElementX]) return @"X";
    if ([key isEqualToString:kVirtualGamepadElementY]) return @"Y";
    if ([key isEqualToString:kVirtualGamepadElementLS]) return @"LS";
    if ([key isEqualToString:kVirtualGamepadElementRS]) return @"RS";
    if ([key isEqualToString:kVirtualGamepadElementL1]) return @"L1";
    if ([key isEqualToString:kVirtualGamepadElementR1]) return @"R1";
    if ([key isEqualToString:kVirtualGamepadElementL2]) return @"L2";
    if ([key isEqualToString:kVirtualGamepadElementR2]) return @"R2";
    if ([key isEqualToString:kVirtualGamepadElementL3]) return @"L3";
    if ([key isEqualToString:kVirtualGamepadElementR3]) return @"R3";
    if ([key isEqualToString:kVirtualGamepadElementStart]) return @"Start";
    if ([key isEqualToString:kVirtualGamepadElementSelect]) return @"Select";
    if ([key isEqualToString:kVirtualGamepadElementGuide]) return @"Guide";
    return key.uppercaseString;
}

@interface EditorControlNodeView : UIView
@property (nonatomic, copy) NSString *elementKey;
@property (nonatomic) BOOL selectedNode;
@property (nonatomic) CGFloat controlOpacity;
@end

@implementation EditorControlNodeView {
    CALayer *_contentLayer;
    CALayer *_dpadUp;
    CALayer *_dpadDown;
    CALayer *_dpadLeft;
    CALayer *_dpadRight;
    CALayer *_stickKnob;
    UILabel *_badgeLabel;
}

- (instancetype)initWithElementKey:(NSString *)key {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        _elementKey = [key copy];
        _controlOpacity = 1.0;
        self.userInteractionEnabled = NO;
        self.backgroundColor = UIColor.clearColor;
        self.layer.cornerRadius = 10.0;
        self.layer.borderWidth = 1.0;
        self.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.22].CGColor;
        self.accessibilityIdentifier = [NSString stringWithFormat:@"gamepad-editor-node-%@", key];

        if ([key isEqualToString:kVirtualGamepadElementDpad]) {
            _dpadUp = [CALayer layer];
            _dpadUp.contents = (id)[UIImage imageNamed:@"UpButton"].CGImage;
            _dpadUp.contentsGravity = kCAGravityResizeAspect;
            _dpadDown = [CALayer layer];
            _dpadDown.contents = (id)[UIImage imageNamed:@"DownButton"].CGImage;
            _dpadDown.contentsGravity = kCAGravityResizeAspect;
            _dpadLeft = [CALayer layer];
            _dpadLeft.contents = (id)[UIImage imageNamed:@"LeftButton"].CGImage;
            _dpadLeft.contentsGravity = kCAGravityResizeAspect;
            _dpadRight = [CALayer layer];
            _dpadRight.contents = (id)[UIImage imageNamed:@"RightButton"].CGImage;
            _dpadRight.contentsGravity = kCAGravityResizeAspect;
            [self.layer addSublayer:_dpadUp];
            [self.layer addSublayer:_dpadDown];
            [self.layer addSublayer:_dpadLeft];
            [self.layer addSublayer:_dpadRight];
        } else if ([key isEqualToString:kVirtualGamepadElementLS] || [key isEqualToString:kVirtualGamepadElementRS]) {
            _contentLayer = [CALayer layer];
            _contentLayer.contents = (id)[UIImage imageNamed:@"StickOuter"].CGImage;
            _contentLayer.contentsGravity = kCAGravityResizeAspect;
            _stickKnob = [CALayer layer];
            _stickKnob.contents = (id)[UIImage imageNamed:@"StickInner"].CGImage;
            _stickKnob.contentsGravity = kCAGravityResizeAspect;
            [self.layer addSublayer:_contentLayer];
            [self.layer addSublayer:_stickKnob];
        } else {
            _contentLayer = [CALayer layer];
            _contentLayer.contents = (id)[self imageForElementKey:key].CGImage;
            _contentLayer.contentsGravity = kCAGravityResizeAspect;
            [self.layer addSublayer:_contentLayer];
        }

        _badgeLabel = [[UILabel alloc] init];
        _badgeLabel.text = DisplayNameForElementKey(key);
        _badgeLabel.font = [UIFont systemFontOfSize:10.0 weight:UIFontWeightBold];
        _badgeLabel.textColor = UIColor.blackColor;
        _badgeLabel.backgroundColor = EditorAccentColor();
        _badgeLabel.textAlignment = NSTextAlignmentCenter;
        _badgeLabel.layer.cornerRadius = 6.0;
        _badgeLabel.clipsToBounds = YES;
        _badgeLabel.hidden = YES;
        [self addSubview:_badgeLabel];
    }
    return self;
}

- (UIImage *)imageForElementKey:(NSString *)key {
    if ([key isEqualToString:kVirtualGamepadElementA]) return [UIImage imageNamed:@"AButton"];
    if ([key isEqualToString:kVirtualGamepadElementB]) return [UIImage imageNamed:@"BButton"];
    if ([key isEqualToString:kVirtualGamepadElementX]) return [UIImage imageNamed:@"XButton"];
    if ([key isEqualToString:kVirtualGamepadElementY]) return [UIImage imageNamed:@"YButton"];
    if ([key isEqualToString:kVirtualGamepadElementL1]) return [UIImage imageNamed:@"L1"];
    if ([key isEqualToString:kVirtualGamepadElementR1]) return [UIImage imageNamed:@"R1"];
    if ([key isEqualToString:kVirtualGamepadElementL2]) return [UIImage imageNamed:@"L2"];
    if ([key isEqualToString:kVirtualGamepadElementR2]) return [UIImage imageNamed:@"R2"];
    if ([key isEqualToString:kVirtualGamepadElementL3]) return [UIImage imageNamed:@"L3"];
    if ([key isEqualToString:kVirtualGamepadElementR3]) return [UIImage imageNamed:@"R3"];
    if ([key isEqualToString:kVirtualGamepadElementStart]) return [UIImage imageNamed:@"StartButton"];
    if ([key isEqualToString:kVirtualGamepadElementSelect]) return [UIImage imageNamed:@"SelectButton"];
    if ([key isEqualToString:kVirtualGamepadElementGuide]) return [OnScreenControls guideButtonImage];
    return nil;
}

- (void)setControlOpacity:(CGFloat)controlOpacity {
    _controlOpacity = controlOpacity;
    float alpha = (float)controlOpacity;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _contentLayer.opacity = alpha;
    _stickKnob.opacity = alpha;
    _dpadUp.opacity = alpha;
    _dpadDown.opacity = alpha;
    _dpadLeft.opacity = alpha;
    _dpadRight.opacity = alpha;
    [CATransaction commit];
}

- (void)setSelectedNode:(BOOL)selectedNode {
    _selectedNode = selectedNode;
    if (selectedNode) {
        self.layer.borderWidth = 2.5;
        self.layer.borderColor = EditorAccentColor().CGColor;
        self.backgroundColor = [EditorAccentColor() colorWithAlphaComponent:0.16];
        _badgeLabel.hidden = NO;
    } else {
        self.layer.borderWidth = 1.0;
        self.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.22].CGColor;
        self.backgroundColor = UIColor.clearColor;
        _badgeLabel.hidden = YES;
    }
}

- (void)layoutSubviews {
    [super layoutSubviews];
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    CGRect bounds = self.bounds;
    if (_dpadUp != nil) {
        CGFloat side = MIN(bounds.size.width, bounds.size.height);
        CGFloat midX = CGRectGetMidX(bounds);
        CGFloat midY = CGRectGetMidY(bounds);
        CGFloat armLong = side * 0.395;
        CGFloat armShort = side * 0.318;
        CGFloat gap = side * 0.105;
        _dpadUp.frame = CGRectMake(midX - armShort * 0.5, midY - gap - armLong, armShort, armLong);
        _dpadDown.frame = CGRectMake(midX - armShort * 0.5, midY + gap, armShort, armLong);
        _dpadLeft.frame = CGRectMake(midX - gap - armLong, midY - armShort * 0.5, armLong, armShort);
        _dpadRight.frame = CGRectMake(midX + gap, midY - armShort * 0.5, armLong, armShort);
    } else if (_stickKnob != nil) {
        CGFloat side = MIN(bounds.size.width, bounds.size.height);
        CGFloat inner = side * 0.60;
        CGFloat midX = CGRectGetMidX(bounds);
        CGFloat midY = CGRectGetMidY(bounds);
        _contentLayer.frame = CGRectMake(midX - side * 0.5, midY - side * 0.5, side, side);
        _stickKnob.frame = CGRectMake(midX - inner * 0.5, midY - inner * 0.5, inner, inner);
    } else {
        _contentLayer.frame = bounds;
    }
    [CATransaction commit];

    [_badgeLabel sizeToFit];
    CGFloat bw = MAX(24.0, _badgeLabel.bounds.size.width + 8.0);
    CGFloat bh = 15.0;
    _badgeLabel.frame = CGRectMake((bounds.size.width - bw) * 0.5, -bh - 2.0, bw, bh);
}

@end

@interface EditorMacroNodeView : UIView
@property (nonatomic, copy) NSString *macroId;
@property (nonatomic, copy) NSString *macroLabel;
@property (nonatomic) BOOL selectedNode;
@property (nonatomic) CGFloat controlOpacity;
@end

@implementation EditorMacroNodeView {
    UIView *_pillView;
    UILabel *_titleLabel;
    UILabel *_badgeLabel;
}

- (instancetype)initWithMacroId:(NSString *)macroId label:(NSString *)label {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        _macroId = [macroId copy];
        _macroLabel = [label copy] ?: @"Macro";
        _controlOpacity = 1.0;
        self.userInteractionEnabled = NO;
        self.backgroundColor = UIColor.clearColor;
        self.accessibilityIdentifier = [NSString stringWithFormat:@"gamepad-editor-macro-%@", macroId];

        _pillView = [[UIView alloc] initWithFrame:CGRectZero];
        _pillView.backgroundColor = [UIColor colorWithRed:14.0 / 255.0 green:26.0 / 255.0 blue:24.0 / 255.0 alpha:0.82];
        _pillView.layer.borderWidth = 1.6;
        _pillView.layer.borderColor = [UIColor colorWithRed:52.0 / 255.0 green:211.0 / 255.0 blue:153.0 / 255.0 alpha:0.85].CGColor;
        [self addSubview:_pillView];

        _titleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
        _titleLabel.text = _macroLabel;
        _titleLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.96];
        _titleLabel.textAlignment = NSTextAlignmentCenter;
        _titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
        [_pillView addSubview:_titleLabel];

        _badgeLabel = [[UILabel alloc] init];
        _badgeLabel.text = _macroLabel;
        _badgeLabel.font = [UIFont systemFontOfSize:10.0 weight:UIFontWeightBold];
        _badgeLabel.textColor = UIColor.blackColor;
        _badgeLabel.backgroundColor = EditorAccentColor();
        _badgeLabel.textAlignment = NSTextAlignmentCenter;
        _badgeLabel.layer.cornerRadius = 6.0;
        _badgeLabel.clipsToBounds = YES;
        _badgeLabel.hidden = YES;
        [self addSubview:_badgeLabel];
    }
    return self;
}

- (void)setMacroLabel:(NSString *)macroLabel {
    _macroLabel = [macroLabel copy] ?: @"Macro";
    _titleLabel.text = _macroLabel;
    _badgeLabel.text = _macroLabel;
    [self setNeedsLayout];
}

- (void)setControlOpacity:(CGFloat)controlOpacity {
    _controlOpacity = controlOpacity;
    _pillView.alpha = controlOpacity;
}

- (void)setSelectedNode:(BOOL)selectedNode {
    _selectedNode = selectedNode;
    if (selectedNode) {
        _pillView.layer.borderWidth = 2.6;
        _pillView.layer.borderColor = EditorAccentColor().CGColor;
        _pillView.backgroundColor = [EditorAccentColor() colorWithAlphaComponent:0.24];
        _badgeLabel.hidden = NO;
    } else {
        _pillView.layer.borderWidth = 1.6;
        _pillView.layer.borderColor = [UIColor colorWithRed:52.0 / 255.0 green:211.0 / 255.0 blue:153.0 / 255.0 alpha:0.85].CGColor;
        _pillView.backgroundColor = [UIColor colorWithRed:14.0 / 255.0 green:26.0 / 255.0 blue:24.0 / 255.0 alpha:0.82];
        _badgeLabel.hidden = YES;
    }
}

- (void)layoutSubviews {
    [super layoutSubviews];
    CGRect bounds = self.bounds;
    _pillView.frame = bounds;
    _pillView.layer.cornerRadius = MIN(bounds.size.width, bounds.size.height) * 0.44;
    CGFloat fontSize = MAX(10.0, MIN(15.0, bounds.size.height * 0.34));
    _titleLabel.font = [UIFont systemFontOfSize:fontSize weight:UIFontWeightBold];
    _titleLabel.frame = CGRectInset(bounds, 6.0, 2.0);

    [_badgeLabel sizeToFit];
    CGFloat bw = MAX(28.0, _badgeLabel.bounds.size.width + 8.0);
    CGFloat bh = 15.0;
    _badgeLabel.frame = CGRectMake((bounds.size.width - bw) * 0.5, -bh - 2.0, bw, bh);
}

@end

@interface OnScreenControlsEditorView () <UIGestureRecognizerDelegate, UIDocumentPickerDelegate>
@end

@implementation OnScreenControlsEditorView {
    VirtualGamepadLayout *_initialLayout;
    VirtualGamepadLayout *_draftLayout;
    VirtualGamepadOrientation _activeOrientation;
    BOOL _swapABXY;

    CAShapeLayer *_gridLayer;
    CAShapeLayer *_safeAreaLayer;
    UIView *_canvasView;
    NSMutableDictionary<NSString *, EditorControlNodeView *> *_nodeViews;
    NSMutableDictionary<NSString *, EditorMacroNodeView *> *_macroNodeViews;

    NSString *_selectedElementKey;
    NSString *_selectedMacroId;
    UITouch *_activeDragTouch;
    NSString *_draggingElementKey;
    NSString *_draggingMacroId;
    CGPoint _dragStartTouchPoint;
    NSDictionary<NSString *, NSValue *> *_dragStartCenters;
    CGPoint _dragStartMacroCenter;

    SLGamepadMacroEditorView *_activeMacroEditorModal;

    UIVisualEffectView *_inspectorView;
    UIStackView *_inspectorRootStack;
    UIStackView *_headerContainerStack;
    UIStackView *_headerPrimaryRow;
    UIStackView *_headerSecondaryRow;
    UIView *_primaryHeaderSpacer;
    UIView *_secondaryHeaderSpacer;
    BOOL _narrowHeaderMode;
    BOOL _headerLayoutConfigured;

    UIScrollView *_bodyScrollView;
    UIStackView *_bodyStack;
    NSLayoutConstraint *_bodyScrollHeightConstraint;

    UILabel *_profileBadgeLabel;
    UIButton *_presetButton;
    UIButton *_addMacroButton;
    UIButton *_collapseButton;
    UIButton *_resetButton;
    UIButton *_cancelButton;
    UIButton *_saveButton;

    UIView *_selectedRow;
    UILabel *_hintLabel;
    UILabel *_selectedNameLabel;
    UISlider *_scaleSlider;
    UILabel *_scaleValueLabel;
    UIButton *_groupABXYButton;
    UIStackView *_macroActionRow;
    UIButton *_editMacroButton;
    UIButton *_deleteMacroButton;
    UIButton *_hideButton;

    UISegmentedControl *_opacityScopeControl;
    UISlider *_opacitySlider;
    UILabel *_opacityValueLabel;
    UIButton *_inheritOpacityButton;

    UIView *_hiddenRow;
    UIScrollView *_hiddenChipsScroll;
    UIStackView *_hiddenChipsStack;
    NSMapTable<UIButton *, NSString *> *_restoreChipKeys;
    NSMapTable<UIButton *, NSString *> *_restoreChipMacroIds;
    NSArray<NSString *> *_lastHiddenDescriptors;

    BOOL _inspectorManuallyPositioned;
    CGPoint _inspectorManualCenter;
    CGRect _lastSafeBounds;
}

- (instancetype)initWithLayout:(VirtualGamepadLayout *)layout
                      swapABXY:(BOOL)swapABXY
       separateControlsSurface:(BOOL)separateControlsSurface {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        _draftLayout = layout ? [layout copy] : [VirtualGamepadLayout defaultLayout];
        _initialLayout = [_draftLayout copy];
        _swapABXY = swapABXY;
        _separateControlsSurface = separateControlsSurface;
        _groupABXYDrag = YES;
        _activeOrientation = VirtualGamepadOrientationLandscape;
        _lastSafeBounds = CGRectNull;
        _restoreChipKeys = [NSMapTable weakToStrongObjectsMapTable];
        _restoreChipMacroIds = [NSMapTable weakToStrongObjectsMapTable];
        _macroNodeViews = [NSMutableDictionary dictionary];

        self.backgroundColor = [UIColor colorWithWhite:0.0 alpha:0.44];
        self.multipleTouchEnabled = NO;
        self.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;
        self.accessibilityIdentifier = @"gamepad-layout-editor";

        _gridLayer = [CAShapeLayer layer];
        _gridLayer.strokeColor = [UIColor colorWithWhite:1.0 alpha:0.12].CGColor;
        _gridLayer.fillColor = UIColor.clearColor.CGColor;
        _gridLayer.lineWidth = 0.75;
        [self.layer addSublayer:_gridLayer];

        _safeAreaLayer = [CAShapeLayer layer];
        _safeAreaLayer.strokeColor = [EditorAccentColor() colorWithAlphaComponent:0.55].CGColor;
        _safeAreaLayer.fillColor = UIColor.clearColor.CGColor;
        _safeAreaLayer.lineWidth = 1.25;
        _safeAreaLayer.lineDashPattern = @[@6, @4];
        [self.layer addSublayer:_safeAreaLayer];

        _canvasView = [[UIView alloc] initWithFrame:CGRectZero];
        _canvasView.backgroundColor = UIColor.clearColor;
        _canvasView.userInteractionEnabled = NO;
        [self addSubview:_canvasView];

        _nodeViews = [NSMutableDictionary dictionary];
        for (NSString *key in [VirtualGamepadLayout allElementKeys]) {
            EditorControlNodeView *node = [[EditorControlNodeView alloc] initWithElementKey:key];
            _nodeViews[key] = node;
            [_canvasView addSubview:node];
        }

        [self buildInspectorView];
    }
    return self;
}

- (void)setSeparateControlsSurface:(BOOL)separateControlsSurface {
    if (_separateControlsSurface == separateControlsSurface) {
        return;
    }
    _separateControlsSurface = separateControlsSurface;
    _lastSafeBounds = CGRectNull;
    [self setNeedsLayout];
}

- (void)setInspectorCollapsed:(BOOL)inspectorCollapsed {
    if (_inspectorCollapsed == inspectorCollapsed) {
        return;
    }
    _inspectorCollapsed = inspectorCollapsed;
    [self updateCollapseAppearance];
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
}

- (VirtualGamepadLayout *)draftLayout {
    return _draftLayout;
}

- (VirtualGamepadOrientation)activeOrientation {
    return _activeOrientation;
}

- (NSString *)selectedElementKey {
    return _selectedElementKey;
}

- (NSString *)selectedMacroId {
    return _selectedMacroId;
}

- (NSString *)layoutKeyForVisualKey:(NSString *)visualKey {
    return [OnScreenControls effectiveLayoutKeyForElementKey:visualKey swapABXY:_swapABXY];
}

- (VirtualGamepadProfile *)currentProfile {
    return [_draftLayout profileForOrientation:_activeOrientation];
}

- (CGRect)safeLayoutBounds {
    CGRect area = UIEdgeInsetsInsetRect(self.bounds, self.safeAreaInsets);
    if (_separateControlsSurface) {
        area.origin.y += kEditorSeparateTopInset;
        area.size.height = MAX(0.0, area.size.height - kEditorSeparateTopInset);
    }
    return area;
}

#pragma mark - Inspector UI

- (UIButton *)makeCompactButtonWithTitle:(NSString *)title
                                  tint:(UIColor *)tint
                                filled:(BOOL)filled
                            identifier:(NSString *)identifier
                                action:(SEL)action {
    UIButton *button = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration *config = filled
        ? [UIButtonConfiguration filledButtonConfiguration]
        : [UIButtonConfiguration tintedButtonConfiguration];
    config.title = title;
    config.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    config.contentInsets = NSDirectionalEdgeInsetsMake(4.0, 8.0, 4.0, 8.0);
    if (filled) {
        config.baseBackgroundColor = tint;
        config.baseForegroundColor = UIColor.blackColor;
    } else {
        config.baseForegroundColor = tint;
        config.baseBackgroundColor = tint;
    }
    config.titleTextAttributesTransformer = ^NSDictionary<NSAttributedStringKey, id> *(NSDictionary<NSAttributedStringKey, id> *attrs) {
        NSMutableDictionary *copy = [attrs mutableCopy];
        copy[NSFontAttributeName] = [UIFont systemFontOfSize:11.5 weight:UIFontWeightSemibold];
        return copy;
    };
    button.configuration = config;
    button.accessibilityIdentifier = identifier;
    [button setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    if (action != nil) {
        [button addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    }
    return button;
}

- (void)buildInspectorView {
    UIBlurEffect *blur = [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemChromeMaterialDark];
    _inspectorView = [[UIVisualEffectView alloc] initWithEffect:blur];
    _inspectorView.layer.cornerRadius = 16.0;
    _inspectorView.clipsToBounds = YES;
    _inspectorView.layer.borderWidth = 1.0;
    _inspectorView.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.18].CGColor;
    _inspectorView.accessibilityIdentifier = @"gamepad-editor-inspector";
    [self addSubview:_inspectorView];

    UIView *grabberBar = [[UIView alloc] init];
    grabberBar.translatesAutoresizingMaskIntoConstraints = NO;
    UIView *grabberPill = [[UIView alloc] init];
    grabberPill.translatesAutoresizingMaskIntoConstraints = NO;
    grabberPill.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.35];
    grabberPill.layer.cornerRadius = 2.0;
    [grabberBar addSubview:grabberPill];
    [NSLayoutConstraint activateConstraints:@[
        [grabberBar.heightAnchor constraintEqualToConstant:10.0],
        [grabberPill.centerXAnchor constraintEqualToAnchor:grabberBar.centerXAnchor],
        [grabberPill.centerYAnchor constraintEqualToAnchor:grabberBar.centerYAnchor],
        [grabberPill.widthAnchor constraintEqualToConstant:36.0],
        [grabberPill.heightAnchor constraintEqualToConstant:4.0],
    ]];

    UIPanGestureRecognizer *pan = [[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(handleInspectorPan:)];
    pan.delegate = self;
    [_inspectorView addGestureRecognizer:pan];

    // Header elements (arranged dynamically as 1 row >= 360pt or 2 compact rows for 320pt Slide Over)
    _profileBadgeLabel = [[UILabel alloc] init];
    _profileBadgeLabel.font = [UIFont systemFontOfSize:11.0 weight:UIFontWeightBold];
    _profileBadgeLabel.textColor = EditorAccentColor();
    _profileBadgeLabel.backgroundColor = [EditorAccentColor() colorWithAlphaComponent:0.16];
    _profileBadgeLabel.textAlignment = NSTextAlignmentCenter;
    _profileBadgeLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    _profileBadgeLabel.layer.cornerRadius = 8.0;
    _profileBadgeLabel.clipsToBounds = YES;
    _profileBadgeLabel.accessibilityIdentifier = @"gamepad-editor-profile-badge";
    [_profileBadgeLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultHigh forAxis:UILayoutConstraintAxisHorizontal];
    [_profileBadgeLabel.widthAnchor constraintGreaterThanOrEqualToConstant:52.0].active = YES;
    [_profileBadgeLabel.widthAnchor constraintLessThanOrEqualToConstant:150.0].active = YES;
    [_profileBadgeLabel.heightAnchor constraintEqualToConstant:24.0].active = YES;

    _presetButton = [self makeCompactButtonWithTitle:EditorText(@"gamepad.layout.presets")
                                                tint:UIColor.whiteColor
                                              filled:NO
                                          identifier:@"gamepad-editor-preset"
                                              action:nil];
    _presetButton.showsMenuAsPrimaryAction = YES;
    _presetButton.menu = [self buildPresetMenu];

    _addMacroButton = [self makeCompactButtonWithTitle:EditorText(@"gamepad.macro.add")
                                                  tint:EditorAccentColor()
                                                filled:NO
                                            identifier:@"gamepad-editor-add-macro"
                                                action:@selector(addMacroTapped)];

    _resetButton = [self makeCompactButtonWithTitle:EditorText(@"gamepad.layout.reset")
                                               tint:UIColor.systemOrangeColor
                                             filled:NO
                                         identifier:@"gamepad-editor-reset"
                                             action:@selector(resetTapped)];

    _cancelButton = [self makeCompactButtonWithTitle:EditorText(@"gamepad.layout.cancel")
                                                tint:UIColor.secondaryLabelColor
                                              filled:NO
                                          identifier:@"gamepad-editor-cancel"
                                              action:@selector(cancelTapped)];

    _saveButton = [self makeCompactButtonWithTitle:EditorText(@"gamepad.layout.save")
                                              tint:EditorAccentColor()
                                            filled:YES
                                        identifier:@"gamepad-editor-save"
                                            action:@selector(saveTapped)];

    _collapseButton = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration *collapseConfig = [UIButtonConfiguration tintedButtonConfiguration];
    collapseConfig.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    collapseConfig.contentInsets = NSDirectionalEdgeInsetsMake(4.0, 6.0, 4.0, 6.0);
    collapseConfig.baseForegroundColor = UIColor.whiteColor;
    collapseConfig.baseBackgroundColor = [UIColor colorWithWhite:1.0 alpha:0.22];
    collapseConfig.image = [UIImage systemImageNamed:@"chevron.up"];
    collapseConfig.preferredSymbolConfigurationForImage = [UIImageSymbolConfiguration configurationWithPointSize:11.0 weight:UIImageSymbolWeightBold];
    _collapseButton.configuration = collapseConfig;
    _collapseButton.accessibilityIdentifier = @"gamepad-editor-collapse";
    [_collapseButton setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [_collapseButton addTarget:self action:@selector(toggleCollapseTapped) forControlEvents:UIControlEventTouchUpInside];

    _primaryHeaderSpacer = [[UIView alloc] init];
    [_primaryHeaderSpacer setContentHuggingPriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
    _secondaryHeaderSpacer = [[UIView alloc] init];
    [_secondaryHeaderSpacer setContentHuggingPriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];

    _headerPrimaryRow = [[UIStackView alloc] init];
    _headerPrimaryRow.axis = UILayoutConstraintAxisHorizontal;
    _headerPrimaryRow.alignment = UIStackViewAlignmentCenter;
    _headerPrimaryRow.spacing = 4.0;

    _headerSecondaryRow = [[UIStackView alloc] init];
    _headerSecondaryRow.axis = UILayoutConstraintAxisHorizontal;
    _headerSecondaryRow.alignment = UIStackViewAlignmentCenter;
    _headerSecondaryRow.spacing = 6.0;

    _headerContainerStack = [[UIStackView alloc] initWithArrangedSubviews:@[_headerPrimaryRow, _headerSecondaryRow]];
    _headerContainerStack.axis = UILayoutConstraintAxisVertical;
    _headerContainerStack.spacing = 5.0;

    [self applyHeaderLayoutNarrow:NO];

    // Hint label shown when no control is selected
    _hintLabel = [[UILabel alloc] init];
    _hintLabel.text = EditorText(@"gamepad.layout.hint");
    _hintLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightMedium];
    _hintLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.75];
    _hintLabel.textAlignment = NSTextAlignmentCenter;

    // Row 2: Selected control controls (Name + Size slider + Group ABXY + Hide)
    _selectedNameLabel = [[UILabel alloc] init];
    _selectedNameLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightBold];
    _selectedNameLabel.textColor = EditorAccentColor();
    [_selectedNameLabel setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];

    UILabel *sizeTitle = [[UILabel alloc] init];
    sizeTitle.text = EditorText(@"gamepad.layout.size");
    sizeTitle.font = [UIFont systemFontOfSize:11.0 weight:UIFontWeightMedium];
    sizeTitle.textColor = [UIColor colorWithWhite:1.0 alpha:0.72];
    [sizeTitle setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];

    _scaleSlider = [[UISlider alloc] init];
    _scaleSlider.minimumValue = (float)kVirtualGamepadMinScale;
    _scaleSlider.maximumValue = (float)kVirtualGamepadMaxScale;
    _scaleSlider.tintColor = EditorAccentColor();
    _scaleSlider.accessibilityIdentifier = @"gamepad-editor-scale-slider";
    _scaleSlider.accessibilityLabel = EditorText(@"gamepad.layout.size");
    [_scaleSlider addTarget:self action:@selector(scaleSliderChanged:) forControlEvents:UIControlEventValueChanged];

    _scaleValueLabel = [[UILabel alloc] init];
    _scaleValueLabel.font = [UIFont monospacedDigitSystemFontOfSize:11.0 weight:UIFontWeightSemibold];
    _scaleValueLabel.textColor = UIColor.whiteColor;
    _scaleValueLabel.textAlignment = NSTextAlignmentRight;
    [_scaleValueLabel.widthAnchor constraintEqualToConstant:34.0].active = YES;

    _groupABXYButton = [self makeCompactButtonWithTitle:EditorText(@"gamepad.layout.group_abxy")
                                                   tint:EditorAccentColor()
                                                 filled:YES
                                             identifier:@"gamepad-editor-group-abxy"
                                                 action:@selector(toggleGroupABXY)];

    _hideButton = [self makeCompactButtonWithTitle:EditorText(@"gamepad.layout.hide")
                                              tint:UIColor.systemRedColor
                                            filled:NO
                                        identifier:@"gamepad-editor-hide"
                                            action:@selector(hideSelectedTapped)];

    _editMacroButton = [self makeCompactButtonWithTitle:EditorText(@"gamepad.macro.edit")
                                                   tint:EditorAccentColor()
                                                 filled:NO
                                             identifier:@"gamepad-editor-edit-macro"
                                                 action:@selector(editSelectedMacroTapped)];

    _deleteMacroButton = [self makeCompactButtonWithTitle:EditorText(@"gamepad.macro.delete")
                                                     tint:UIColor.systemRedColor
                                                   filled:NO
                                               identifier:@"gamepad-editor-delete-macro"
                                                   action:@selector(deleteSelectedMacroTapped)];

    _macroActionRow = [[UIStackView alloc] initWithArrangedSubviews:@[_editMacroButton, _deleteMacroButton]];
    _macroActionRow.axis = UILayoutConstraintAxisHorizontal;
    _macroActionRow.distribution = UIStackViewDistributionFillEqually;
    _macroActionRow.spacing = 8.0;
    _macroActionRow.hidden = YES;

    UIStackView *selectedTopRow = [[UIStackView alloc] initWithArrangedSubviews:@[
        _selectedNameLabel, sizeTitle, _scaleSlider, _scaleValueLabel, _hideButton
    ]];
    selectedTopRow.axis = UILayoutConstraintAxisHorizontal;
    selectedTopRow.alignment = UIStackViewAlignmentCenter;
    selectedTopRow.spacing = 6.0;

    UIStackView *selectedContainer = [[UIStackView alloc] initWithArrangedSubviews:@[selectedTopRow, _groupABXYButton, _macroActionRow]];
    selectedContainer.axis = UILayoutConstraintAxisVertical;
    selectedContainer.alignment = UIStackViewAlignmentFill;
    selectedContainer.spacing = 6.0;
    _selectedRow = selectedContainer;

    // Row 3: Opacity scope header + full-width slider (keep _inheritOpacityButton on header row so slider never jumps mid-drag)
    _opacityScopeControl = [[UISegmentedControl alloc] initWithItems:@[
        EditorText(@"gamepad.layout.opacity.global"),
        EditorText(@"gamepad.layout.opacity.selected"),
    ]];
    _opacityScopeControl.selectedSegmentIndex = 0;
    _opacityScopeControl.accessibilityIdentifier = @"gamepad-editor-opacity-scope";
    _opacityScopeControl.accessibilityLabel = EditorText(@"gamepad.layout.opacity");
    [_opacityScopeControl setTitleTextAttributes:@{NSFontAttributeName: [UIFont systemFontOfSize:11.0 weight:UIFontWeightSemibold]}
                                        forState:UIControlStateNormal];
    [_opacityScopeControl addTarget:self action:@selector(opacityScopeChanged:) forControlEvents:UIControlEventValueChanged];
    [_opacityScopeControl setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];

    _inheritOpacityButton = [self makeCompactButtonWithTitle:EditorText(@"gamepad.layout.opacity.inherit")
                                                        tint:UIColor.whiteColor
                                                      filled:NO
                                                  identifier:@"gamepad-editor-opacity-inherit"
                                                      action:@selector(clearPerElementOpacity)];
    _inheritOpacityButton.hidden = YES;

    UIView *opacityHeaderSpacer = [[UIView alloc] init];
    [opacityHeaderSpacer setContentHuggingPriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];

    _opacityValueLabel = [[UILabel alloc] init];
    _opacityValueLabel.font = [UIFont monospacedDigitSystemFontOfSize:11.0 weight:UIFontWeightSemibold];
    _opacityValueLabel.textColor = UIColor.whiteColor;
    _opacityValueLabel.textAlignment = NSTextAlignmentRight;
    [_opacityValueLabel.widthAnchor constraintEqualToConstant:36.0].active = YES;

    UIStackView *opacityHeaderRow = [[UIStackView alloc] initWithArrangedSubviews:@[
        _opacityScopeControl, opacityHeaderSpacer, _inheritOpacityButton, _opacityValueLabel
    ]];
    opacityHeaderRow.axis = UILayoutConstraintAxisHorizontal;
    opacityHeaderRow.alignment = UIStackViewAlignmentCenter;
    opacityHeaderRow.spacing = 6.0;

    _opacitySlider = [[UISlider alloc] init];
    _opacitySlider.minimumValue = (float)kVirtualGamepadMinOpacity;
    _opacitySlider.maximumValue = (float)kVirtualGamepadMaxOpacity;
    _opacitySlider.tintColor = EditorAccentColor();
    _opacitySlider.accessibilityIdentifier = @"gamepad-editor-opacity-slider";
    _opacitySlider.accessibilityLabel = EditorText(@"gamepad.layout.opacity");
    [_opacitySlider addTarget:self action:@selector(opacitySliderChanged:) forControlEvents:UIControlEventValueChanged];

    UIStackView *opacityRow = [[UIStackView alloc] initWithArrangedSubviews:@[
        opacityHeaderRow, _opacitySlider
    ]];
    opacityRow.axis = UILayoutConstraintAxisVertical;
    opacityRow.alignment = UIStackViewAlignmentFill;
    opacityRow.spacing = 2.0;

    // Row 4: Hidden controls restore chips
    UILabel *hiddenTitle = [[UILabel alloc] init];
    hiddenTitle.text = EditorText(@"gamepad.layout.hidden_label");
    hiddenTitle.font = [UIFont systemFontOfSize:11.0 weight:UIFontWeightMedium];
    hiddenTitle.textColor = [UIColor colorWithWhite:1.0 alpha:0.72];
    [hiddenTitle setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];

    _hiddenChipsScroll = [[UIScrollView alloc] init];
    _hiddenChipsScroll.showsHorizontalScrollIndicator = NO;
    _hiddenChipsScroll.translatesAutoresizingMaskIntoConstraints = NO;
    [_hiddenChipsScroll.heightAnchor constraintEqualToConstant:28.0].active = YES;

    _hiddenChipsStack = [[UIStackView alloc] init];
    _hiddenChipsStack.axis = UILayoutConstraintAxisHorizontal;
    _hiddenChipsStack.alignment = UIStackViewAlignmentCenter;
    _hiddenChipsStack.spacing = 6.0;
    _hiddenChipsStack.translatesAutoresizingMaskIntoConstraints = NO;
    [_hiddenChipsScroll addSubview:_hiddenChipsStack];
    [NSLayoutConstraint activateConstraints:@[
        [_hiddenChipsStack.topAnchor constraintEqualToAnchor:_hiddenChipsScroll.contentLayoutGuide.topAnchor],
        [_hiddenChipsStack.bottomAnchor constraintEqualToAnchor:_hiddenChipsScroll.contentLayoutGuide.bottomAnchor],
        [_hiddenChipsStack.leadingAnchor constraintEqualToAnchor:_hiddenChipsScroll.contentLayoutGuide.leadingAnchor],
        [_hiddenChipsStack.trailingAnchor constraintEqualToAnchor:_hiddenChipsScroll.contentLayoutGuide.trailingAnchor],
        [_hiddenChipsStack.heightAnchor constraintEqualToAnchor:_hiddenChipsScroll.frameLayoutGuide.heightAnchor],
    ]];

    UIStackView *hiddenStack = [[UIStackView alloc] initWithArrangedSubviews:@[hiddenTitle, _hiddenChipsScroll]];
    hiddenStack.axis = UILayoutConstraintAxisHorizontal;
    hiddenStack.alignment = UIStackViewAlignmentCenter;
    hiddenStack.spacing = 6.0;
    _hiddenRow = hiddenStack;

    // Scrollable vertical body container for foldable (<230pt) and compact viewports
    _bodyStack = [[UIStackView alloc] initWithArrangedSubviews:@[
        _hintLabel, _selectedRow, opacityRow, _hiddenRow
    ]];
    _bodyStack.axis = UILayoutConstraintAxisVertical;
    _bodyStack.spacing = 8.0;
    _bodyStack.translatesAutoresizingMaskIntoConstraints = NO;

    _bodyScrollView = [[UIScrollView alloc] init];
    _bodyScrollView.translatesAutoresizingMaskIntoConstraints = NO;
    _bodyScrollView.showsVerticalScrollIndicator = YES;
    _bodyScrollView.showsHorizontalScrollIndicator = NO;
    _bodyScrollView.alwaysBounceVertical = NO;
    _bodyScrollView.accessibilityIdentifier = @"gamepad-editor-body-scroll";
    [_bodyScrollView addSubview:_bodyStack];

    _bodyScrollHeightConstraint = [_bodyScrollView.heightAnchor constraintEqualToConstant:0.0];
    _bodyScrollHeightConstraint.priority = UILayoutPriorityRequired;

    [NSLayoutConstraint activateConstraints:@[
        [_bodyStack.topAnchor constraintEqualToAnchor:_bodyScrollView.contentLayoutGuide.topAnchor],
        [_bodyStack.bottomAnchor constraintEqualToAnchor:_bodyScrollView.contentLayoutGuide.bottomAnchor],
        [_bodyStack.leadingAnchor constraintEqualToAnchor:_bodyScrollView.contentLayoutGuide.leadingAnchor],
        [_bodyStack.trailingAnchor constraintEqualToAnchor:_bodyScrollView.contentLayoutGuide.trailingAnchor],
        [_bodyStack.widthAnchor constraintEqualToAnchor:_bodyScrollView.frameLayoutGuide.widthAnchor],
        _bodyScrollHeightConstraint,
    ]];

    _inspectorRootStack = [[UIStackView alloc] initWithArrangedSubviews:@[
        grabberBar, _headerContainerStack, _bodyScrollView
    ]];
    _inspectorRootStack.axis = UILayoutConstraintAxisVertical;
    _inspectorRootStack.spacing = 6.0;
    _inspectorRootStack.translatesAutoresizingMaskIntoConstraints = NO;
    [_inspectorView.contentView addSubview:_inspectorRootStack];
    [NSLayoutConstraint activateConstraints:@[
        [_inspectorRootStack.topAnchor constraintEqualToAnchor:_inspectorView.contentView.topAnchor constant:6.0],
        [_inspectorRootStack.bottomAnchor constraintEqualToAnchor:_inspectorView.contentView.bottomAnchor constant:-8.0],
        [_inspectorRootStack.leadingAnchor constraintEqualToAnchor:_inspectorView.contentView.leadingAnchor constant:10.0],
        [_inspectorRootStack.trailingAnchor constraintEqualToAnchor:_inspectorView.contentView.trailingAnchor constant:-10.0],
    ]];
}

- (void)applyHeaderLayoutNarrow:(BOOL)narrow {
    if (_headerLayoutConfigured && _narrowHeaderMode == narrow) {
        return;
    }
    _headerLayoutConfigured = YES;
    _narrowHeaderMode = narrow;

    for (UIView *sub in _headerPrimaryRow.arrangedSubviews.copy) {
        [_headerPrimaryRow removeArrangedSubview:sub];
        [sub removeFromSuperview];
    }
    for (UIView *sub in _headerSecondaryRow.arrangedSubviews.copy) {
        [_headerSecondaryRow removeArrangedSubview:sub];
        [sub removeFromSuperview];
    }

    if (narrow) {
        for (UIView *v in @[_profileBadgeLabel, _presetButton, _addMacroButton, _primaryHeaderSpacer, _collapseButton]) {
            [_headerPrimaryRow addArrangedSubview:v];
        }
        for (UIView *v in @[_resetButton, _secondaryHeaderSpacer, _cancelButton, _saveButton]) {
            [_headerSecondaryRow addArrangedSubview:v];
        }
        _headerSecondaryRow.hidden = NO;
    } else {
        for (UIView *v in @[_profileBadgeLabel, _presetButton, _addMacroButton, _primaryHeaderSpacer,
                            _resetButton, _cancelButton, _saveButton, _collapseButton]) {
            [_headerPrimaryRow addArrangedSubview:v];
        }
        _headerSecondaryRow.hidden = YES;
    }
}

- (void)updateCollapseAppearance {
    _bodyScrollView.hidden = _inspectorCollapsed;
    UIButtonConfiguration *cfg = _collapseButton.configuration;
    cfg.image = [UIImage systemImageNamed:_inspectorCollapsed ? @"chevron.down" : @"chevron.up"];
    _collapseButton.configuration = cfg;
}

- (UIMenu *)buildPresetMenu {
    __weak typeof(self) weakSelf = self;
    NSMutableArray<UIMenuElement *> *sections = [NSMutableArray array];

    // Section 1: Save actions
    NSMutableArray<UIAction *> *saveActions = [NSMutableArray array];
    UIAction *saveNewAction = [UIAction actionWithTitle:EditorText(@"gamepad.preset.save_new")
                                                  image:[UIImage systemImageNamed:@"plus.circle"]
                                             identifier:nil
                                                handler:^(__kindof UIAction * _Nonnull act) {
        (void)act;
        [weakSelf promptSaveNewCustomPreset];
    }];
    [saveActions addObject:saveNewAction];

    VirtualGamepadCustomPreset *activeCustom = [_draftLayout activeCustomPreset];
    if (activeCustom != nil) {
        NSString *updateTitle = [NSString stringWithFormat:EditorText(@"gamepad.preset.update_active"), activeCustom.name];
        UIAction *updateAction = [UIAction actionWithTitle:updateTitle
                                                     image:[UIImage systemImageNamed:@"square.and.arrow.down"]
                                                identifier:nil
                                                   handler:^(__kindof UIAction * _Nonnull act) {
            (void)act;
            [weakSelf updateActiveCustomPresetTapped];
        }];
        [saveActions addObject:updateAction];
    }
    [sections addObject:[UIMenu menuWithTitle:@""
                                        image:nil
                                   identifier:nil
                                      options:UIMenuOptionsDisplayInline
                                     children:saveActions]];

    // Section 1b: Cross-platform .slgamepad Export / Import
    UIAction *exportAction = [UIAction actionWithTitle:EditorText(@"gamepad.preset.export")
                                                 image:[UIImage systemImageNamed:@"square.and.arrow.up"]
                                            identifier:nil
                                               handler:^(__kindof UIAction * _Nonnull act) {
        (void)act;
        [weakSelf exportCurrentPresetTapped];
    }];
    UIAction *importAction = [UIAction actionWithTitle:EditorText(@"gamepad.preset.import")
                                                 image:[UIImage systemImageNamed:@"tray.and.arrow.down"]
                                            identifier:nil
                                               handler:^(__kindof UIAction * _Nonnull act) {
        (void)act;
        [weakSelf importPresetTapped];
    }];
    [sections addObject:[UIMenu menuWithTitle:@""
                                        image:nil
                                   identifier:nil
                                      options:UIMenuOptionsDisplayInline
                                     children:@[exportAction, importAction]]];

    // Section 2: Saved custom presets + delete submenu
    if (_draftLayout.customPresets.count > 0) {
        NSMutableArray<UIMenuElement *> *customElements = [NSMutableArray array];
        NSMutableArray<UIAction *> *deleteActions = [NSMutableArray array];
        for (VirtualGamepadCustomPreset *preset in _draftLayout.customPresets) {
            NSString *presetId = [preset.presetId copy];
            BOOL isActive = (_draftLayout.activeCustomPresetId != nil &&
                             [_draftLayout.activeCustomPresetId isEqualToString:presetId]);
            UIAction *applyAction = [UIAction actionWithTitle:preset.name
                                                        image:nil
                                                   identifier:nil
                                                      handler:^(__kindof UIAction * _Nonnull act) {
                (void)act;
                [weakSelf applyCustomPresetWithId:presetId];
            }];
            applyAction.state = isActive ? UIMenuElementStateOn : UIMenuElementStateOff;
            [customElements addObject:applyAction];

            UIAction *deleteAction = [UIAction actionWithTitle:preset.name
                                                         image:[UIImage systemImageNamed:@"trash"]
                                                    identifier:nil
                                                       handler:^(__kindof UIAction * _Nonnull act) {
                (void)act;
                [weakSelf deleteCustomPresetWithId:presetId];
            }];
            deleteAction.attributes = UIMenuElementAttributesDestructive;
            [deleteActions addObject:deleteAction];
        }
        UIMenu *deleteSubmenu = [UIMenu menuWithTitle:EditorText(@"gamepad.preset.delete_menu")
                                                image:[UIImage systemImageNamed:@"trash"]
                                           identifier:nil
                                              options:UIMenuOptionsDestructive
                                             children:deleteActions];
        [customElements addObject:deleteSubmenu];

        [sections addObject:[UIMenu menuWithTitle:EditorText(@"gamepad.preset.my_presets")
                                            image:nil
                                       identifier:nil
                                          options:UIMenuOptionsDisplayInline
                                         children:customElements]];
    }

    // Section 3: Built-in templates (preserve current macros)
    VirtualGamepadProfile *currentProfile = [self currentProfile];
    NSArray<NSDictionary *> *presets = @[
        @{@"preset": @(VirtualGamepadPresetDefault), @"title": EditorText(@"gamepad.layout.preset.default")},
        @{@"preset": @(VirtualGamepadPresetCompact), @"title": EditorText(@"gamepad.layout.preset.compact")},
        @{@"preset": @(VirtualGamepadPresetFPSAction), @"title": EditorText(@"gamepad.layout.preset.fps_action")},
        @{@"preset": @(VirtualGamepadPresetMinimal), @"title": EditorText(@"gamepad.layout.preset.minimal")},
    ];
    NSMutableArray<UIAction *> *builtinActions = [NSMutableArray arrayWithCapacity:presets.count];
    for (NSDictionary *entry in presets) {
        VirtualGamepadPreset preset = (VirtualGamepadPreset)[entry[@"preset"] integerValue];
        NSString *title = entry[@"title"];
        NSString *presetKey = [VirtualGamepadLayout presetIdentifierForPreset:preset];
        BOOL isSelected = (_draftLayout.activeCustomPresetId == nil &&
                           [currentProfile.presetIdentifier isEqualToString:presetKey]);
        UIAction *action = [UIAction actionWithTitle:title image:nil identifier:nil handler:^(__kindof UIAction * _Nonnull act) {
            (void)act;
            [weakSelf applyPreset:preset];
        }];
        action.state = isSelected ? UIMenuElementStateOn : UIMenuElementStateOff;
        [builtinActions addObject:action];
    }
    [sections addObject:[UIMenu menuWithTitle:EditorText(@"gamepad.preset.builtin_templates")
                                        image:nil
                                   identifier:nil
                                      options:UIMenuOptionsDisplayInline
                                     children:builtinActions]];

    return [UIMenu menuWithTitle:EditorText(@"gamepad.layout.presets") children:sections];
}

#pragma mark - Layout & Rendering

- (void)layoutSubviews {
    [super layoutSubviews];
    _canvasView.frame = self.bounds;
    if (_activeMacroEditorModal != nil) {
        _activeMacroEditorModal.frame = self.bounds;
    }

    VirtualGamepadOrientation nextOrientation = [VirtualGamepadLayout orientationForSize:self.bounds.size];
    BOOL orientationChanged = (nextOrientation != _activeOrientation);
    _activeOrientation = nextOrientation;
    if (orientationChanged) {
        _inspectorManuallyPositioned = NO;
        _activeDragTouch = nil;
        _draggingElementKey = nil;
        _draggingMacroId = nil;
        _dragStartCenters = nil;
        _selectedElementKey = nil;
        _selectedMacroId = nil;
    }

    CGRect safeBounds = [self safeLayoutBounds];
    if (!CGRectEqualToRect(safeBounds, _lastSafeBounds)) {
        _lastSafeBounds = safeBounds;
        [self updateGridAndSafeAreaGuidesInBounds:safeBounds];
    }

    [self refreshControlNodes];
    [self refreshInspectorUI];
    [self positionInspectorInSafeBounds:safeBounds];
}

- (void)safeAreaInsetsDidChange {
    [super safeAreaInsetsDidChange];
    [self setNeedsLayout];
}

- (void)updateGridAndSafeAreaGuidesInBounds:(CGRect)safeBounds {
    _gridLayer.frame = self.bounds;
    _safeAreaLayer.frame = self.bounds;
    if (CGRectIsEmpty(safeBounds)) {
        _gridLayer.path = nil;
        _safeAreaLayer.path = nil;
        return;
    }

    UIBezierPath *safePath = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(safeBounds, 1.0, 1.0) cornerRadius:12.0];
    _safeAreaLayer.path = safePath.CGPath;

    UIBezierPath *gridPath = [UIBezierPath bezierPath];
    NSInteger cols = 8;
    NSInteger rows = 6;
    for (NSInteger c = 1; c < cols; c++) {
        CGFloat x = CGRectGetMinX(safeBounds) + safeBounds.size.width * ((CGFloat)c / (CGFloat)cols);
        [gridPath moveToPoint:CGPointMake(x, CGRectGetMinY(safeBounds))];
        [gridPath addLineToPoint:CGPointMake(x, CGRectGetMaxY(safeBounds))];
    }
    for (NSInteger r = 1; r < rows; r++) {
        CGFloat y = CGRectGetMinY(safeBounds) + safeBounds.size.height * ((CGFloat)r / (CGFloat)rows);
        [gridPath moveToPoint:CGPointMake(CGRectGetMinX(safeBounds), y)];
        [gridPath addLineToPoint:CGPointMake(CGRectGetMaxX(safeBounds), y)];
    }
    _gridLayer.path = gridPath.CGPath;
}

- (void)refreshControlNodes {
    CGRect safeBounds = [self safeLayoutBounds];
    VirtualGamepadProfile *profile = [self currentProfile];
    for (NSString *visualKey in [VirtualGamepadLayout allElementKeys]) {
        EditorControlNodeView *node = _nodeViews[visualKey];
        NSString *layoutKey = [self layoutKeyForVisualKey:visualKey];
        VirtualGamepadElementLayout *elem = [profile elementForKey:layoutKey];
        if (elem == nil || !elem.visible || CGRectIsEmpty(safeBounds)) {
            node.hidden = YES;
            node.frame = CGRectZero;
            node.selectedNode = NO;
            continue;
        }
        node.hidden = NO;
        node.frame = [VirtualGamepadLayout frameForElement:elem key:layoutKey inSafeBounds:safeBounds];
        node.controlOpacity = [elem effectiveOpacityWithGlobalOpacity:profile.globalOpacity];
        node.selectedNode = (_selectedElementKey != nil && [_selectedElementKey isEqualToString:visualKey]);
    }

    NSMutableSet<NSString *> *activeMacroIds = [NSMutableSet setWithCapacity:profile.macros.count];
    for (VirtualGamepadMacroButton *macro in profile.macros) {
        [activeMacroIds addObject:macro.macroId];
        EditorMacroNodeView *node = _macroNodeViews[macro.macroId];
        if (node == nil) {
            node = [[EditorMacroNodeView alloc] initWithMacroId:macro.macroId label:macro.label];
            _macroNodeViews[macro.macroId] = node;
            [_canvasView addSubview:node];
        } else {
            node.macroLabel = macro.label;
            [_canvasView bringSubviewToFront:node];
        }
        if (!macro.visible || CGRectIsEmpty(safeBounds)) {
            node.hidden = YES;
            node.frame = CGRectZero;
            node.selectedNode = NO;
            continue;
        }
        node.hidden = NO;
        node.frame = [VirtualGamepadLayout frameForMacro:macro inSafeBounds:safeBounds];
        node.controlOpacity = [macro effectiveOpacityWithGlobalOpacity:profile.globalOpacity];
        node.selectedNode = (_selectedMacroId != nil && [_selectedMacroId isEqualToString:macro.macroId]);
    }

    for (NSString *existingId in _macroNodeViews.allKeys.copy) {
        if (![activeMacroIds containsObject:existingId]) {
            EditorMacroNodeView *stale = _macroNodeViews[existingId];
            [stale removeFromSuperview];
            [_macroNodeViews removeObjectForKey:existingId];
        }
    }
}

- (void)updateSliderReadoutsAndInheritButton {
    VirtualGamepadProfile *profile = [self currentProfile];
    VirtualGamepadElementLayout *selectedElem = nil;
    VirtualGamepadMacroButton *selectedMacro = nil;
    if (_selectedMacroId != nil) {
        selectedMacro = [profile macroWithId:_selectedMacroId];
    } else if (_selectedElementKey != nil) {
        selectedElem = [profile elementForKey:[self layoutKeyForVisualKey:_selectedElementKey]];
    }

    if (selectedMacro != nil) {
        _scaleValueLabel.text = [NSString stringWithFormat:@"%.1fx", selectedMacro.scale];
    } else if (selectedElem != nil) {
        _scaleValueLabel.text = [NSString stringWithFormat:@"%.1fx", selectedElem.scale];
    }

    BOOL hasSelection = (selectedMacro != nil || selectedElem != nil);
    BOOL editSelectedOpacity = hasSelection && (_opacityScopeControl.selectedSegmentIndex == 1);
    CGFloat activeOpacity = profile.globalOpacity;
    BOOL hasPerItemOpacity = NO;
    if (editSelectedOpacity) {
        if (selectedMacro != nil) {
            activeOpacity = [selectedMacro effectiveOpacityWithGlobalOpacity:profile.globalOpacity];
            hasPerItemOpacity = (selectedMacro.opacity != nil);
        } else if (selectedElem != nil) {
            activeOpacity = [selectedElem effectiveOpacityWithGlobalOpacity:profile.globalOpacity];
            hasPerItemOpacity = (selectedElem.opacity != nil);
        }
    }
    _opacityValueLabel.text = [NSString stringWithFormat:@"%ld%%", (long)llround(activeOpacity * 100.0)];

    BOOL canInherit = editSelectedOpacity && hasPerItemOpacity;
    _inheritOpacityButton.hidden = !canInherit;
    _inheritOpacityButton.enabled = canInherit;
    _inheritOpacityButton.alpha = 1.0;
}

- (void)rebuildHiddenChipsIfNeeded {
    VirtualGamepadProfile *profile = [self currentProfile];
    NSMutableArray<NSString *> *hiddenKeys = [NSMutableArray array];
    NSMutableArray<VirtualGamepadMacroButton *> *hiddenMacros = [NSMutableArray array];
    NSMutableArray<NSString *> *descriptors = [NSMutableArray array];

    for (NSString *visualKey in [VirtualGamepadLayout allElementKeys]) {
        NSString *layoutKey = [self layoutKeyForVisualKey:visualKey];
        VirtualGamepadElementLayout *elem = [profile elementForKey:layoutKey];
        if (elem != nil && !elem.visible) {
            [hiddenKeys addObject:visualKey];
            [descriptors addObject:[NSString stringWithFormat:@"e:%@", visualKey]];
        }
    }
    for (VirtualGamepadMacroButton *macro in profile.macros) {
        if (!macro.visible) {
            [hiddenMacros addObject:macro];
            [descriptors addObject:[NSString stringWithFormat:@"m:%@:%@", macro.macroId, macro.label]];
        }
    }

    if (_lastHiddenDescriptors != nil && [_lastHiddenDescriptors isEqualToArray:descriptors]) {
        return;
    }
    _lastHiddenDescriptors = [descriptors copy];

    [_restoreChipKeys removeAllObjects];
    [_restoreChipMacroIds removeAllObjects];
    for (UIView *sub in _hiddenChipsStack.arrangedSubviews.copy) {
        [_hiddenChipsStack removeArrangedSubview:sub];
        [sub removeFromSuperview];
    }
    _hiddenRow.hidden = (descriptors.count == 0);

    for (NSString *visualKey in hiddenKeys) {
        NSString *title = [NSString stringWithFormat:@"+ %@", DisplayNameForElementKey(visualKey)];
        UIButton *chip = [self makeCompactButtonWithTitle:title
                                                     tint:EditorAccentColor()
                                                   filled:NO
                                               identifier:[NSString stringWithFormat:@"gamepad-editor-restore-%@", visualKey]
                                                   action:@selector(restoreChipTapped:)];
        chip.accessibilityLabel = title;
        [_restoreChipKeys setObject:visualKey forKey:chip];
        [_hiddenChipsStack addArrangedSubview:chip];
    }
    for (VirtualGamepadMacroButton *macro in hiddenMacros) {
        NSString *title = [NSString stringWithFormat:@"+ %@", macro.label];
        UIButton *chip = [self makeCompactButtonWithTitle:title
                                                     tint:EditorAccentColor()
                                                   filled:NO
                                               identifier:[NSString stringWithFormat:@"gamepad-editor-restore-macro-%@", macro.macroId]
                                                   action:@selector(restoreChipTapped:)];
        chip.accessibilityLabel = title;
        [_restoreChipMacroIds setObject:macro.macroId forKey:chip];
        [_hiddenChipsStack addArrangedSubview:chip];
    }
}

- (void)refreshInspectorUI {
    VirtualGamepadProfile *profile = [self currentProfile];
    NSString *orientationTitle = (_activeOrientation == VirtualGamepadOrientationPortrait)
        ? EditorText(@"gamepad.layout.profile.portrait")
        : EditorText(@"gamepad.layout.profile.landscape");
    VirtualGamepadCustomPreset *activeCustomPreset = [_draftLayout activeCustomPreset];
    if (activeCustomPreset != nil) {
        _profileBadgeLabel.text = [NSString stringWithFormat:@" %@ · %@ ", orientationTitle, activeCustomPreset.name];
    } else {
        _profileBadgeLabel.text = [NSString stringWithFormat:@" %@ ", orientationTitle];
    }
    _presetButton.menu = [self buildPresetMenu];

    BOOL canAddMacro = (profile.macros.count < kVirtualGamepadMaxMacrosPerProfile);
    _addMacroButton.enabled = canAddMacro;
    _addMacroButton.alpha = canAddMacro ? 1.0 : 0.4;

    VirtualGamepadMacroButton *selectedMacro = nil;
    if (_selectedMacroId != nil) {
        selectedMacro = [profile macroWithId:_selectedMacroId];
        if (selectedMacro == nil || !selectedMacro.visible) {
            _selectedMacroId = nil;
            selectedMacro = nil;
        }
    }

    VirtualGamepadElementLayout *selectedElem = nil;
    if (selectedMacro == nil && _selectedElementKey != nil) {
        selectedElem = [profile elementForKey:[self layoutKeyForVisualKey:_selectedElementKey]];
        if (selectedElem == nil || !selectedElem.visible) {
            _selectedElementKey = nil;
            selectedElem = nil;
        }
    }

    BOOL hasSelection = (selectedMacro != nil || selectedElem != nil);
    _hintLabel.hidden = hasSelection;
    _selectedRow.hidden = !hasSelection;
    [_opacityScopeControl setEnabled:hasSelection forSegmentAtIndex:1];
    if (!hasSelection && _opacityScopeControl.selectedSegmentIndex == 1) {
        _opacityScopeControl.selectedSegmentIndex = 0;
    }

    if (selectedMacro != nil) {
        _selectedNameLabel.text = selectedMacro.label;
        _scaleSlider.value = (float)selectedMacro.scale;
        _groupABXYButton.hidden = YES;
        _macroActionRow.hidden = NO;
    } else if (selectedElem != nil) {
        _selectedNameLabel.text = DisplayNameForElementKey(_selectedElementKey);
        _scaleSlider.value = (float)selectedElem.scale;
        _macroActionRow.hidden = YES;

        BOOL isABXY = [[VirtualGamepadLayout abxyElementKeys] containsObject:_selectedElementKey];
        _groupABXYButton.hidden = !isABXY;
        if (isABXY) {
            UIButtonConfiguration *cfg = _groupABXYButton.configuration;
            if (_groupABXYDrag) {
                cfg.baseBackgroundColor = EditorAccentColor();
                cfg.baseForegroundColor = UIColor.blackColor;
            } else {
                cfg.baseBackgroundColor = [UIColor colorWithWhite:1.0 alpha:0.18];
                cfg.baseForegroundColor = UIColor.whiteColor;
            }
            _groupABXYButton.configuration = cfg;
        }
    } else {
        _groupABXYButton.hidden = YES;
        _macroActionRow.hidden = YES;
    }

    BOOL editSelectedOpacity = hasSelection && (_opacityScopeControl.selectedSegmentIndex == 1);
    CGFloat activeOpacity = profile.globalOpacity;
    if (editSelectedOpacity) {
        if (selectedMacro != nil) {
            activeOpacity = [selectedMacro effectiveOpacityWithGlobalOpacity:profile.globalOpacity];
        } else if (selectedElem != nil) {
            activeOpacity = [selectedElem effectiveOpacityWithGlobalOpacity:profile.globalOpacity];
        }
    }
    _opacitySlider.value = (float)activeOpacity;

    [self updateCollapseAppearance];
    [self updateSliderReadoutsAndInheritButton];
    [self rebuildHiddenChipsIfNeeded];
}

- (void)positionInspectorInSafeBounds:(CGRect)safeBounds {
    if (CGRectIsEmpty(safeBounds)) {
        return;
    }
    CGFloat availableWidth = MAX(240.0, safeBounds.size.width - 16.0);
    CGFloat width = MIN(availableWidth, 480.0);
    if (safeBounds.size.width > 8.0) {
        width = MIN(width, safeBounds.size.width - 8.0);
    }

    [self applyHeaderLayoutNarrow:(width < kNarrowHeaderWidthThreshold)];

    CGFloat innerWidth = MAX(180.0, width - 20.0);
    CGFloat maxTotalHeight = MAX(52.0, safeBounds.size.height - 12.0);

    // Measure header + chrome height first with body height = 0
    _bodyScrollHeightConstraint.constant = 0.0;
    CGSize headerOnlySize = [_inspectorView systemLayoutSizeFittingSize:CGSizeMake(width, UILayoutFittingCompressedSize.height)
                                          withHorizontalFittingPriority:UILayoutPriorityRequired
                                                verticalFittingPriority:UILayoutPriorityFittingSizeLevel];

    CGFloat bodyHeight = 0.0;
    if (!_inspectorCollapsed) {
        CGSize bodyFit = [_bodyStack systemLayoutSizeFittingSize:CGSizeMake(innerWidth, UILayoutFittingCompressedSize.height)
                                   withHorizontalFittingPriority:UILayoutPriorityRequired
                                         verticalFittingPriority:UILayoutPriorityFittingSizeLevel];
        CGFloat maxBodyHeight = MAX(0.0, maxTotalHeight - headerOnlySize.height - 6.0);
        bodyHeight = MIN(ceil(bodyFit.height), maxBodyHeight);
        _bodyScrollHeightConstraint.constant = bodyHeight;
        _bodyScrollView.scrollEnabled = (bodyFit.height > maxBodyHeight + 1.0);
    } else {
        _bodyScrollView.scrollEnabled = NO;
    }

    CGSize finalFit = [_inspectorView systemLayoutSizeFittingSize:CGSizeMake(width, UILayoutFittingCompressedSize.height)
                                    withHorizontalFittingPriority:UILayoutPriorityRequired
                                          verticalFittingPriority:UILayoutPriorityFittingSizeLevel];
    CGFloat height = MIN(ceil(finalFit.height), maxTotalHeight);

    CGPoint targetCenter;
    if (_inspectorManuallyPositioned) {
        targetCenter = _inspectorManualCenter;
    } else {
        BOOL placeBottom = NO;
        if (_selectedMacroId != nil) {
            EditorMacroNodeView *mNode = _macroNodeViews[_selectedMacroId];
            if (!mNode.hidden && !CGRectIsEmpty(mNode.frame)) {
                placeBottom = (CGRectGetMidY(mNode.frame) < CGRectGetMidY(safeBounds));
            }
        } else if (_selectedElementKey != nil) {
            EditorControlNodeView *node = _nodeViews[_selectedElementKey];
            if (!node.hidden && !CGRectIsEmpty(node.frame)) {
                placeBottom = (CGRectGetMidY(node.frame) < CGRectGetMidY(safeBounds));
            }
        }
        CGFloat x = CGRectGetMidX(safeBounds);
        CGFloat y = placeBottom
            ? (CGRectGetMaxY(safeBounds) - height * 0.5 - 6.0)
            : (CGRectGetMinY(safeBounds) + height * 0.5 + 6.0);
        targetCenter = CGPointMake(x, y);
    }

    CGPoint clamped = [VirtualGamepadLayout clampedCenterPoint:targetCenter
                                                   elementSize:CGSizeMake(width, height)
                                                  inSafeBounds:safeBounds];
    _inspectorView.frame = CGRectMake(clamped.x - width * 0.5, clamped.y - height * 0.5, width, height);
}

#pragma mark - Public Actions & Inspector Handlers

- (void)selectElementKey:(nullable NSString *)key {
    _selectedMacroId = nil;
    _selectedElementKey = [key copy];
    _opacityScopeControl.selectedSegmentIndex = (_selectedElementKey != nil) ? 1 : 0;
    [self refreshControlNodes];
    [self refreshInspectorUI];
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
}

- (void)selectMacroId:(nullable NSString *)macroId {
    _selectedElementKey = nil;
    _selectedMacroId = [macroId copy];
    _opacityScopeControl.selectedSegmentIndex = (_selectedMacroId != nil) ? 1 : 0;
    [self refreshControlNodes];
    [self refreshInspectorUI];
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
}

- (void)presentMacroEditorForMacro:(nullable VirtualGamepadMacroButton *)macro {
    if (_activeMacroEditorModal != nil) {
        return;
    }
    VirtualGamepadOrientation targetOrientation = _activeOrientation;
    VirtualGamepadProfile *profile = [_draftLayout profileForOrientation:targetOrientation];
    if (macro == nil && profile.macros.count >= kVirtualGamepadMaxMacrosPerProfile) {
        return;
    }
    NSUInteger count = profile.macros.count;
    CGFloat offsetX = ((CGFloat)(count % 3) - 1.0) * 0.12;
    CGFloat offsetY = (CGFloat)((count / 3) % 3) * 0.11;
    CGPoint defaultCenter = CGPointMake(MIN(0.84, MAX(0.16, 0.50 + offsetX)),
                                        MIN(0.76, MAX(0.24, 0.36 + offsetY)));

    SLGamepadMacroEditorView *modal = [[SLGamepadMacroEditorView alloc] initWithMacro:macro
                                                                             swapABXY:_swapABXY
                                                                        defaultCenter:defaultCenter];
    modal.frame = self.bounds;
    modal.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;

    __weak typeof(self) weakSelf = self;
    modal.onCancel = ^{
        [weakSelf dismissMacroEditorModal];
    };
    modal.onSave = ^(VirtualGamepadMacroButton *savedMacro) {
        [weakSelf handleMacroEditorSaved:savedMacro forOrientation:targetOrientation];
    };

    _activeMacroEditorModal = modal;
    [self addSubview:modal];
    [self bringSubviewToFront:modal];
}

- (void)dismissMacroEditorModal {
    [_activeMacroEditorModal removeFromSuperview];
    _activeMacroEditorModal = nil;
}

- (void)handleMacroEditorSaved:(VirtualGamepadMacroButton *)savedMacro
                forOrientation:(VirtualGamepadOrientation)targetOrientation {
    [self dismissMacroEditorModal];
    if (savedMacro == nil) return;
    VirtualGamepadProfile *profile = [_draftLayout profileForOrientation:targetOrientation];
    if (![profile addOrUpdateMacro:savedMacro]) {
        return;
    }
    if (savedMacro.hideSourceButtons) {
        [VirtualGamepadLayout hideSourceElementsForMacro:savedMacro inProfile:profile];
    }
    profile.presetIdentifier = @"custom";
    if (targetOrientation == _activeOrientation) {
        _selectedElementKey = nil;
        _selectedMacroId = [savedMacro.macroId copy];
        _opacityScopeControl.selectedSegmentIndex = 1;
    }
    [self refreshControlNodes];
    [self refreshInspectorUI];
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
}

- (void)deleteMacroWithId:(NSString *)macroId {
    if (macroId.length == 0) return;
    VirtualGamepadProfile *profile = [self currentProfile];
    [profile removeMacroWithId:macroId];
    profile.presetIdentifier = @"custom";
    if ([_selectedMacroId isEqualToString:macroId]) {
        _selectedMacroId = nil;
    }
    [self refreshControlNodes];
    [self refreshInspectorUI];
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
}

- (nullable UIViewController *)presentingViewController {
    UIResponder *responder = self.nextResponder;
    while (responder != nil) {
        if ([responder isKindOfClass:UIViewController.class]) {
            UIViewController *vc = (UIViewController *)responder;
            while (vc.presentedViewController != nil && !vc.presentedViewController.isBeingDismissed) {
                vc = vc.presentedViewController;
            }
            return vc;
        }
        responder = responder.nextResponder;
    }
    UIViewController *root = self.window.rootViewController;
    while (root.presentedViewController != nil && !root.presentedViewController.isBeingDismissed) {
        root = root.presentedViewController;
    }
    return root;
}

- (BOOL)hasUnsavedChanges {
    return ![_draftLayout isEqual:_initialLayout];
}

- (void)persistCustomPresetsToStore {
    VirtualGamepadLayoutStore *store = [VirtualGamepadLayoutStore sharedStore];
    VirtualGamepadLayout *stored = [store loadLayout];
    NSMutableArray<VirtualGamepadCustomPreset *> *presetsCopy = [NSMutableArray arrayWithCapacity:_draftLayout.customPresets.count];
    for (VirtualGamepadCustomPreset *preset in _draftLayout.customPresets) {
        [presetsCopy addObject:[preset copy]];
    }
    stored.customPresets = presetsCopy;
    if (stored.activeCustomPresetId != nil && [stored customPresetWithId:stored.activeCustomPresetId] == nil) {
        stored.activeCustomPresetId = nil;
    }
    [store saveLayout:stored];

    NSMutableArray<VirtualGamepadCustomPreset *> *initialCopy = [NSMutableArray arrayWithCapacity:_draftLayout.customPresets.count];
    for (VirtualGamepadCustomPreset *preset in _draftLayout.customPresets) {
        [initialCopy addObject:[preset copy]];
    }
    _initialLayout.customPresets = initialCopy;
    if (_initialLayout.activeCustomPresetId != nil &&
        [_initialLayout customPresetWithId:_initialLayout.activeCustomPresetId] == nil) {
        _initialLayout.activeCustomPresetId = nil;
    }
}

- (void)promptSaveNewCustomPreset {
    UIViewController *presenter = [self presentingViewController];
    if (presenter == nil) return;

    UIAlertController *alert = [UIAlertController alertControllerWithTitle:EditorText(@"gamepad.preset.save_title")
                                                                   message:EditorText(@"gamepad.preset.save_message")
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField * _Nonnull textField) {
        textField.placeholder = EditorText(@"gamepad.preset.name_placeholder");
        textField.clearButtonMode = UITextFieldViewModeWhileEditing;
        textField.autocorrectionType = UITextAutocorrectionTypeNo;
        textField.returnKeyType = UIReturnKeyDone;
    }];

    [alert addAction:[UIAlertAction actionWithTitle:EditorText(@"gamepad.layout.cancel")
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];

    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:EditorText(@"gamepad.layout.save")
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction * _Nonnull action) {
        (void)action;
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (strongSelf == nil) return;
        NSString *rawName = alert.textFields.firstObject.text ?: @"";
        NSString *trimmed = [rawName stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        if (trimmed.length == 0) {
            return;
        }
        VirtualGamepadCustomPreset *saved = [strongSelf->_draftLayout saveCurrentAsCustomPresetNamed:trimmed];
        if (saved == nil) {
            UIViewController *limitPresenter = [strongSelf presentingViewController];
            if (limitPresenter != nil) {
                UIAlertController *limitAlert = [UIAlertController alertControllerWithTitle:EditorText(@"gamepad.preset.save_title")
                                                                                    message:EditorText(@"gamepad.preset.limit_reached")
                                                                             preferredStyle:UIAlertControllerStyleAlert];
                [limitAlert addAction:[UIAlertAction actionWithTitle:EditorText(@"gamepad.preset.ok")
                                                               style:UIAlertActionStyleDefault
                                                             handler:nil]];
                [limitPresenter presentViewController:limitAlert animated:YES completion:nil];
            }
            return;
        }
        [strongSelf persistCustomPresetsToStore];
        [strongSelf refreshInspectorUI];
        [strongSelf positionInspectorInSafeBounds:[strongSelf safeLayoutBounds]];
    }]];

    [presenter presentViewController:alert animated:YES completion:nil];
}

- (void)updateActiveCustomPresetTapped {
    if ([_draftLayout updateActiveCustomPreset]) {
        [self persistCustomPresetsToStore];
        [self refreshInspectorUI];
        [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
    }
}

- (BOOL)applyCustomPresetWithId:(NSString *)presetId {
    if (![_draftLayout applyCustomPresetWithId:presetId]) {
        return NO;
    }
    _selectedElementKey = nil;
    _selectedMacroId = nil;
    [self refreshControlNodes];
    [self refreshInspectorUI];
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
    return YES;
}

- (BOOL)deleteCustomPresetWithId:(NSString *)presetId {
    if (![_draftLayout deleteCustomPresetWithId:presetId]) {
        return NO;
    }
    [self persistCustomPresetsToStore];
    [self refreshInspectorUI];
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
    return YES;
}

- (void)presentNoticeAlertWithTitle:(NSString *)title message:(NSString *)message {
    UIViewController *presenter = [self presentingViewController];
    if (presenter == nil) {
        return;
    }
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:title
                                                                   message:message
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:EditorText(@"gamepad.preset.ok")
                                              style:UIAlertActionStyleDefault
                                            handler:nil]];
    [presenter presentViewController:alert animated:YES completion:nil];
}

- (NSString *)localizedImportErrorMessageForError:(nullable NSError *)error {
    if (error != nil && [error.domain isEqualToString:VirtualGamepadPresetErrorDomain]) {
        switch ((VirtualGamepadPresetErrorCode)error.code) {
            case VirtualGamepadPresetErrorFileTooLarge:
                return EditorText(@"gamepad.preset.import.error_too_large");
            case VirtualGamepadPresetErrorInvalidJSON:
                return EditorText(@"gamepad.preset.import.error_invalid_json");
            case VirtualGamepadPresetErrorInvalidFormat:
                return EditorText(@"gamepad.preset.import.error_invalid_format");
            case VirtualGamepadPresetErrorUnsupportedVersion:
                return EditorText(@"gamepad.preset.import.error_unsupported_version");
            case VirtualGamepadPresetErrorMissingProfiles:
                return EditorText(@"gamepad.preset.import.error_missing_profiles");
        }
    }
    return EditorText(@"gamepad.preset.import.error_invalid_json");
}

- (void)exportCurrentPresetTapped {
    UIViewController *presenter = [self presentingViewController];
    if (presenter == nil) {
        return;
    }
    VirtualGamepadCustomPreset *activeCustom = [_draftLayout activeCustomPreset];
    NSString *presetName = activeCustom != nil ? activeCustom.name : @"SideLantern";
    NSData *exportData = [VirtualGamepadCustomPreset exportDataFromPresetName:presetName
                                                                    landscape:_draftLayout.landscapeProfile
                                                                     portrait:_draftLayout.portraitProfile];
    if (exportData == nil) {
        [self presentNoticeAlertWithTitle:EditorText(@"gamepad.preset.export_title")
                                  message:EditorText(@"gamepad.preset.export.error")];
        return;
    }

    NSString *filename = [VirtualGamepadCustomPreset sanitizedFilenameForPresetName:presetName];
    NSURL *tempDir = [NSURL fileURLWithPath:NSTemporaryDirectory() isDirectory:YES];
    NSURL *fileURL = [tempDir URLByAppendingPathComponent:filename];
    NSError *writeError = nil;
    if (![exportData writeToURL:fileURL options:NSDataWritingAtomic error:&writeError]) {
        [self presentNoticeAlertWithTitle:EditorText(@"gamepad.preset.export_title")
                                  message:EditorText(@"gamepad.preset.export.error")];
        return;
    }

    UIActivityViewController *activityVC = [[UIActivityViewController alloc] initWithActivityItems:@[fileURL]
                                                                             applicationActivities:nil];
    activityVC.completionWithItemsHandler = ^(UIActivityType _Nullable activityType,
                                              BOOL completed,
                                              NSArray * _Nullable returnedItems,
                                              NSError * _Nullable activityError) {
        (void)activityType;
        (void)completed;
        (void)returnedItems;
        (void)activityError;
        [[NSFileManager defaultManager] removeItemAtURL:fileURL error:nil];
    };
    if (activityVC.popoverPresentationController != nil) {
        activityVC.popoverPresentationController.sourceView = _presetButton;
        activityVC.popoverPresentationController.sourceRect = _presetButton.bounds;
        activityVC.popoverPresentationController.permittedArrowDirections = UIPopoverArrowDirectionAny;
    }
    [presenter presentViewController:activityVC animated:YES completion:nil];
}

- (void)importPresetTapped {
    UIViewController *presenter = [self presentingViewController];
    if (presenter == nil) {
        return;
    }
    NSArray<UTType *> *types = @[UTTypeData, UTTypeJSON];
    UIDocumentPickerViewController *picker = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:types
                                                                                                         asCopy:YES];
    picker.delegate = self;
    picker.allowsMultipleSelection = NO;
    [presenter presentViewController:picker animated:YES completion:nil];
}

- (void)documentPicker:(UIDocumentPickerViewController *)controller didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
    (void)controller;
    NSURL *fileURL = urls.firstObject;
    if (fileURL == nil) {
        return;
    }

    BOOL accessed = [fileURL startAccessingSecurityScopedResource];
    NSError *readError = nil;
    NSData *data = nil;
    NSFileHandle *handle = [NSFileHandle fileHandleForReadingFromURL:fileURL error:&readError];
    if (handle != nil) {
        data = [handle readDataUpToLength:(kVirtualGamepadPresetFileMaxBytes + 1) error:&readError];
        [handle closeAndReturnError:nil];
    }
    if (accessed) {
        [fileURL stopAccessingSecurityScopedResource];
    }

    if (readError != nil || data == nil) {
        [self presentNoticeAlertWithTitle:EditorText(@"gamepad.preset.import_title")
                                  message:EditorText(@"gamepad.preset.import.error_read")];
        return;
    }

    NSError *importError = nil;
    VirtualGamepadCustomPreset *imported = [VirtualGamepadCustomPreset importFromJSONData:data error:&importError];
    if (imported == nil) {
        [self presentNoticeAlertWithTitle:EditorText(@"gamepad.preset.import_title")
                                  message:[self localizedImportErrorMessageForError:importError]];
        return;
    }

    BOOL savedToList = NO;
    VirtualGamepadCustomPreset *applied = [_draftLayout importCustomPreset:imported savedToList:&savedToList];
    if (applied == nil) {
        return;
    }

    _selectedElementKey = nil;
    _selectedMacroId = nil;
    _opacityScopeControl.selectedSegmentIndex = 0;

    if (savedToList) {
        [self persistCustomPresetsToStore];
    }
    [self refreshControlNodes];
    [self refreshInspectorUI];
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];

    NSString *msgKey = savedToList
        ? @"gamepad.preset.import.success"
        : @"gamepad.preset.import.success_cap_reached";
    NSString *message = [NSString stringWithFormat:EditorText(msgKey), applied.name];
    [self presentNoticeAlertWithTitle:EditorText(@"gamepad.preset.import_title") message:message];
}

- (void)applyPreset:(VirtualGamepadPreset)preset {
    [_draftLayout applyPreset:preset forOrientation:_activeOrientation];
    [self refreshControlNodes];
    [self refreshInspectorUI];
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
}

- (void)resetCurrentProfile {
    [_draftLayout resetProfileForOrientation:_activeOrientation];
    _selectedElementKey = nil;
    _selectedMacroId = nil;
    [self refreshControlNodes];
    [self refreshInspectorUI];
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
}

- (void)setSelectedElementHidden:(BOOL)hidden {
    VirtualGamepadProfile *profile = [self currentProfile];
    if (_selectedMacroId != nil) {
        VirtualGamepadMacroButton *macro = [profile macroWithId:_selectedMacroId];
        if (macro == nil) return;
        macro.visible = !hidden;
        profile.presetIdentifier = @"custom";
        if (hidden) {
            _selectedMacroId = nil;
        }
        [self refreshControlNodes];
        [self refreshInspectorUI];
        [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
        return;
    }
    if (_selectedElementKey == nil) return;
    NSString *layoutKey = [self layoutKeyForVisualKey:_selectedElementKey];
    VirtualGamepadElementLayout *elem = [profile elementForKey:layoutKey];
    if (elem == nil) return;
    elem.visible = !hidden;
    profile.presetIdentifier = @"custom";
    if (hidden) {
        _selectedElementKey = nil;
    }
    [self refreshControlNodes];
    [self refreshInspectorUI];
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
}

- (void)restoreElementKey:(NSString *)key {
    if (key.length == 0) return;
    VirtualGamepadProfile *profile = [self currentProfile];
    NSString *layoutKey = [self layoutKeyForVisualKey:key];
    VirtualGamepadElementLayout *elem = [profile elementForKey:layoutKey];
    if (elem == nil) return;
    elem.visible = YES;
    profile.presetIdentifier = @"custom";
    _selectedMacroId = nil;
    _selectedElementKey = [key copy];
    _opacityScopeControl.selectedSegmentIndex = 1;
    [self refreshControlNodes];
    [self refreshInspectorUI];
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
}

- (void)restoreMacroWithId:(NSString *)macroId {
    if (macroId.length == 0) return;
    VirtualGamepadProfile *profile = [self currentProfile];
    VirtualGamepadMacroButton *macro = [profile macroWithId:macroId];
    if (macro == nil) return;
    macro.visible = YES;
    profile.presetIdentifier = @"custom";
    _selectedElementKey = nil;
    _selectedMacroId = [macroId copy];
    _opacityScopeControl.selectedSegmentIndex = 1;
    [self refreshControlNodes];
    [self refreshInspectorUI];
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
}

- (void)addMacroTapped {
    [self presentMacroEditorForMacro:nil];
}

- (void)editSelectedMacroTapped {
    if (_selectedMacroId == nil) return;
    VirtualGamepadMacroButton *macro = [[self currentProfile] macroWithId:_selectedMacroId];
    if (macro != nil) {
        [self presentMacroEditorForMacro:macro];
    }
}

- (void)deleteSelectedMacroTapped {
    if (_selectedMacroId == nil) return;
    [self deleteMacroWithId:_selectedMacroId];
}

- (void)toggleCollapseTapped {
    self.inspectorCollapsed = !self.inspectorCollapsed;
}

- (void)resetTapped {
    [self resetCurrentProfile];
}

- (void)cancelTapped {
    if (![self hasUnsavedChanges]) {
        if (self.onCancel) {
            self.onCancel();
        }
        return;
    }
    UIViewController *presenter = [self presentingViewController];
    if (presenter == nil) {
        if (self.onCancel) {
            self.onCancel();
        }
        return;
    }
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:EditorText(@"gamepad.layout.unsaved.title")
                                                                   message:EditorText(@"gamepad.layout.unsaved.message")
                                                            preferredStyle:UIAlertControllerStyleAlert];
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:EditorText(@"gamepad.layout.unsaved.save_exit")
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction * _Nonnull action) {
        (void)action;
        [weakSelf saveTapped];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:EditorText(@"gamepad.layout.unsaved.discard")
                                              style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction * _Nonnull action) {
        (void)action;
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (strongSelf != nil && strongSelf.onCancel) {
            strongSelf.onCancel();
        }
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:EditorText(@"gamepad.layout.unsaved.keep_editing")
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    [presenter presentViewController:alert animated:YES completion:nil];
}

- (void)saveTapped {
    if (self.onSave) {
        self.onSave([_draftLayout copy]);
    }
}

- (void)hideSelectedTapped {
    [self setSelectedElementHidden:YES];
}

- (void)toggleGroupABXY {
    _groupABXYDrag = !_groupABXYDrag;
    [self refreshInspectorUI];
}

- (void)restoreChipTapped:(UIButton *)sender {
    NSString *macroId = [_restoreChipMacroIds objectForKey:sender];
    if (macroId.length > 0) {
        [self restoreMacroWithId:macroId];
        return;
    }
    NSString *key = [_restoreChipKeys objectForKey:sender];
    if (key.length > 0) {
        [self restoreElementKey:key];
    }
}

- (void)scaleSliderChanged:(UISlider *)slider {
    VirtualGamepadProfile *profile = [self currentProfile];
    if (_selectedMacroId != nil) {
        VirtualGamepadMacroButton *macro = [profile macroWithId:_selectedMacroId];
        if (macro == nil) return;
        macro.scale = slider.value;
        profile.presetIdentifier = @"custom";
        [self refreshControlNodes];
        [self updateSliderReadoutsAndInheritButton];
        return;
    }
    if (_selectedElementKey == nil) return;
    NSString *layoutKey = [self layoutKeyForVisualKey:_selectedElementKey];
    VirtualGamepadElementLayout *elem = [profile elementForKey:layoutKey];
    if (elem == nil) return;
    elem.scale = slider.value;
    profile.presetIdentifier = @"custom";
    [self refreshControlNodes];
    [self updateSliderReadoutsAndInheritButton];
}

- (void)opacityScopeChanged:(UISegmentedControl *)control {
    (void)control;
    [self refreshInspectorUI];
}

- (void)opacitySliderChanged:(UISlider *)slider {
    VirtualGamepadProfile *profile = [self currentProfile];
    if (_opacityScopeControl.selectedSegmentIndex == 1 && _selectedMacroId != nil) {
        VirtualGamepadMacroButton *macro = [profile macroWithId:_selectedMacroId];
        if (macro != nil) {
            macro.opacity = @(slider.value);
            profile.presetIdentifier = @"custom";
        }
    } else if (_opacityScopeControl.selectedSegmentIndex == 1 && _selectedElementKey != nil) {
        NSString *layoutKey = [self layoutKeyForVisualKey:_selectedElementKey];
        VirtualGamepadElementLayout *elem = [profile elementForKey:layoutKey];
        if (elem != nil) {
            elem.opacity = @(slider.value);
            profile.presetIdentifier = @"custom";
        }
    } else {
        profile.globalOpacity = slider.value;
        profile.presetIdentifier = @"custom";
    }
    [self refreshControlNodes];
    [self updateSliderReadoutsAndInheritButton];
}

- (void)clearPerElementOpacity {
    VirtualGamepadProfile *profile = [self currentProfile];
    if (_selectedMacroId != nil) {
        VirtualGamepadMacroButton *macro = [profile macroWithId:_selectedMacroId];
        if (macro == nil) return;
        macro.opacity = nil;
        [self refreshControlNodes];
        [self refreshInspectorUI];
        return;
    }
    if (_selectedElementKey == nil) return;
    NSString *layoutKey = [self layoutKeyForVisualKey:_selectedElementKey];
    VirtualGamepadElementLayout *elem = [profile elementForKey:layoutKey];
    if (elem == nil) return;
    elem.opacity = nil;
    [self refreshControlNodes];
    [self refreshInspectorUI];
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer *)gestureRecognizer shouldReceiveTouch:(UITouch *)touch {
    (void)gestureRecognizer;
    UIView *view = touch.view;
    while (view != nil && view != _inspectorView) {
        if ([view isKindOfClass:UIControl.class] || [view isKindOfClass:UIScrollView.class]) {
            return NO;
        }
        view = view.superview;
    }
    return YES;
}

- (void)handleInspectorPan:(UIPanGestureRecognizer *)recognizer {
    CGRect safeBounds = [self safeLayoutBounds];
    if (recognizer.state == UIGestureRecognizerStateChanged) {
        CGPoint delta = [recognizer translationInView:self];
        [recognizer setTranslation:CGPointZero inView:self];
        CGPoint nextCenter = CGPointMake(_inspectorView.center.x + delta.x, _inspectorView.center.y + delta.y);
        CGPoint clamped = [VirtualGamepadLayout clampedCenterPoint:nextCenter
                                                       elementSize:_inspectorView.bounds.size
                                                      inSafeBounds:safeBounds];
        _inspectorView.center = clamped;
        _inspectorManuallyPositioned = YES;
        _inspectorManualCenter = clamped;
    }
}

#pragma mark - Direct Touch Selection & Dragging

- (nullable NSString *)hitTestExactMacroIdAtPoint:(CGPoint)point {
    VirtualGamepadProfile *profile = [self currentProfile];
    for (NSInteger i = (NSInteger)profile.macros.count - 1; i >= 0; i--) {
        VirtualGamepadMacroButton *macro = profile.macros[i];
        EditorMacroNodeView *node = _macroNodeViews[macro.macroId];
        if (node != nil && !node.hidden && !CGRectIsEmpty(node.frame) && CGRectContainsPoint(node.frame, point)) {
            return macro.macroId;
        }
    }
    return nil;
}

- (nullable NSString *)hitTestExpandedMacroIdAtPoint:(CGPoint)point distanceOut:(CGFloat *)distanceOut {
    VirtualGamepadProfile *profile = [self currentProfile];
    NSString *closestId = nil;
    CGFloat bestDistance = CGFLOAT_MAX;
    for (VirtualGamepadMacroButton *macro in profile.macros) {
        EditorMacroNodeView *node = _macroNodeViews[macro.macroId];
        if (node == nil || node.hidden || CGRectIsEmpty(node.frame)) continue;
        CGRect expanded = CGRectInset(node.frame, -kEditorTouchExpandPadding, -kEditorTouchExpandPadding);
        if (CGRectContainsPoint(expanded, point)) {
            CGFloat dist = hypot(point.x - CGRectGetMidX(node.frame), point.y - CGRectGetMidY(node.frame));
            if (dist < bestDistance) {
                bestDistance = dist;
                closestId = macro.macroId;
            }
        }
    }
    if (distanceOut != NULL) {
        *distanceOut = bestDistance;
    }
    return closestId;
}

- (nullable NSString *)hitTestExactControlKeyAtPoint:(CGPoint)point {
    NSArray<NSString *> *keys = [VirtualGamepadLayout allElementKeys];
    for (NSInteger i = (NSInteger)keys.count - 1; i >= 0; i--) {
        NSString *key = keys[i];
        EditorControlNodeView *node = _nodeViews[key];
        if (!node.hidden && !CGRectIsEmpty(node.frame) && CGRectContainsPoint(node.frame, point)) {
            return key;
        }
    }
    return nil;
}

- (nullable NSString *)hitTestExpandedControlKeyAtPoint:(CGPoint)point distanceOut:(CGFloat *)distanceOut {
    NSArray<NSString *> *keys = [VirtualGamepadLayout allElementKeys];
    NSString *closestKey = nil;
    CGFloat bestDistance = CGFLOAT_MAX;
    for (NSString *key in keys) {
        EditorControlNodeView *node = _nodeViews[key];
        if (node.hidden || CGRectIsEmpty(node.frame)) continue;
        CGRect expanded = CGRectInset(node.frame, -kEditorTouchExpandPadding, -kEditorTouchExpandPadding);
        if (CGRectContainsPoint(expanded, point)) {
            CGFloat dist = hypot(point.x - CGRectGetMidX(node.frame), point.y - CGRectGetMidY(node.frame));
            if (dist < bestDistance) {
                bestDistance = dist;
                closestKey = key;
            }
        }
    }
    if (distanceOut != NULL) {
        *distanceOut = bestDistance;
    }
    return closestKey;
}

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_activeMacroEditorModal != nil || _activeDragTouch != nil) return;
    UITouch *touch = touches.anyObject;
    if (touch == nil) return;
    CGPoint point = [touch locationInView:self];
    if (CGRectContainsPoint(_inspectorView.frame, point)) {
        return;
    }

    // Hit-test priority: exact macro -> exact native control -> expanded 10pt fallback
    // so native controls positioned near macros remain directly selectable.
    NSString *hitMacroId = [self hitTestExactMacroIdAtPoint:point];
    NSString *hitKey = nil;
    if (hitMacroId == nil) {
        hitKey = [self hitTestExactControlKeyAtPoint:point];
    }
    if (hitMacroId == nil && hitKey == nil) {
        CGFloat macroDist = CGFLOAT_MAX;
        CGFloat keyDist = CGFLOAT_MAX;
        NSString *expandedMacroId = [self hitTestExpandedMacroIdAtPoint:point distanceOut:&macroDist];
        NSString *expandedKey = [self hitTestExpandedControlKeyAtPoint:point distanceOut:&keyDist];
        if (expandedMacroId != nil && (expandedKey == nil || macroDist <= keyDist)) {
            hitMacroId = expandedMacroId;
        } else {
            hitKey = expandedKey;
        }
    }

    if (hitMacroId != nil) {
        EditorMacroNodeView *node = _macroNodeViews[hitMacroId];
        _activeDragTouch = touch;
        _draggingMacroId = [hitMacroId copy];
        _draggingElementKey = nil;
        _dragStartTouchPoint = point;
        _dragStartMacroCenter = CGPointMake(CGRectGetMidX(node.frame), CGRectGetMidY(node.frame));
        _selectedElementKey = nil;
        _selectedMacroId = [hitMacroId copy];
        _opacityScopeControl.selectedSegmentIndex = 1;
        [self refreshControlNodes];
        [self refreshInspectorUI];
        [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
        return;
    }

    if (hitKey == nil) {
        [self selectElementKey:nil];
        return;
    }

    _activeDragTouch = touch;
    _draggingMacroId = nil;
    _draggingElementKey = [hitKey copy];
    _dragStartTouchPoint = point;

    NSMutableDictionary<NSString *, NSValue *> *centers = [NSMutableDictionary dictionary];
    BOOL groupDrag = _groupABXYDrag && [[VirtualGamepadLayout abxyElementKeys] containsObject:hitKey];
    NSArray<NSString *> *dragKeys = groupDrag ? [VirtualGamepadLayout abxyElementKeys] : @[hitKey];
    for (NSString *k in dragKeys) {
        EditorControlNodeView *node = _nodeViews[k];
        if (!node.hidden && !CGRectIsEmpty(node.frame)) {
            centers[k] = [NSValue valueWithCGPoint:CGPointMake(CGRectGetMidX(node.frame), CGRectGetMidY(node.frame))];
        }
    }
    _dragStartCenters = [centers copy];

    _selectedMacroId = nil;
    _selectedElementKey = [hitKey copy];
    _opacityScopeControl.selectedSegmentIndex = 1;
    [self refreshControlNodes];
    [self refreshInspectorUI];
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_activeDragTouch == nil || ![touches containsObject:_activeDragTouch]) {
        return;
    }
    CGRect safeBounds = [self safeLayoutBounds];
    if (CGRectIsEmpty(safeBounds)) return;

    CGPoint point = [_activeDragTouch locationInView:self];
    CGFloat dx = point.x - _dragStartTouchPoint.x;
    CGFloat dy = point.y - _dragStartTouchPoint.y;

    VirtualGamepadProfile *profile = [self currentProfile];

    if (_draggingMacroId != nil) {
        VirtualGamepadMacroButton *macro = [profile macroWithId:_draggingMacroId];
        if (macro != nil) {
            CGSize size = [VirtualGamepadLayout scaledSizeForMacro:macro inSafeBounds:safeBounds];
            CGPoint targetCenter = CGPointMake(_dragStartMacroCenter.x + dx, _dragStartMacroCenter.y + dy);
            CGPoint norm = [VirtualGamepadLayout normalizedCenterForCenterPoint:targetCenter
                                                                    elementSize:size
                                                                   inSafeBounds:safeBounds];
            macro.cx = norm.x;
            macro.cy = norm.y;
            profile.presetIdentifier = @"custom";
            [self refreshControlNodes];
        }
        return;
    }

    if (_draggingElementKey == nil) {
        return;
    }

    if (_dragStartCenters.count > 1) {
        CGFloat minDx = -CGFLOAT_MAX, maxDx = CGFLOAT_MAX;
        CGFloat minDy = -CGFLOAT_MAX, maxDy = CGFLOAT_MAX;
        for (NSString *visualKey in _dragStartCenters) {
            NSString *layoutKey = [self layoutKeyForVisualKey:visualKey];
            VirtualGamepadElementLayout *elem = [profile elementForKey:layoutKey];
            if (elem == nil || !elem.visible) continue;
            CGSize size = [VirtualGamepadLayout scaledSizeForElement:elem key:layoutKey inSafeBounds:safeBounds];
            CGPoint startCenter = [_dragStartCenters[visualKey] CGPointValue];
            CGFloat lowX = CGRectGetMinX(safeBounds) + size.width * 0.5 - startCenter.x;
            CGFloat highX = CGRectGetMaxX(safeBounds) - size.width * 0.5 - startCenter.x;
            CGFloat lowY = CGRectGetMinY(safeBounds) + size.height * 0.5 - startCenter.y;
            CGFloat highY = CGRectGetMaxY(safeBounds) - size.height * 0.5 - startCenter.y;
            minDx = MAX(minDx, lowX);
            maxDx = MIN(maxDx, highX);
            minDy = MAX(minDy, lowY);
            maxDy = MIN(maxDy, highY);
        }
        if (minDx <= maxDx) dx = MIN(MAX(dx, minDx), maxDx);
        if (minDy <= maxDy) dy = MIN(MAX(dy, minDy), maxDy);

        for (NSString *visualKey in _dragStartCenters) {
            NSString *layoutKey = [self layoutKeyForVisualKey:visualKey];
            VirtualGamepadElementLayout *elem = [profile elementForKey:layoutKey];
            if (elem == nil || !elem.visible) continue;
            CGSize size = [VirtualGamepadLayout scaledSizeForElement:elem key:layoutKey inSafeBounds:safeBounds];
            CGPoint startCenter = [_dragStartCenters[visualKey] CGPointValue];
            CGPoint targetCenter = CGPointMake(startCenter.x + dx, startCenter.y + dy);
            CGPoint norm = [VirtualGamepadLayout normalizedCenterForCenterPoint:targetCenter
                                                                    elementSize:size
                                                                   inSafeBounds:safeBounds];
            elem.cx = norm.x;
            elem.cy = norm.y;
        }
    } else {
        NSString *visualKey = _draggingElementKey;
        NSString *layoutKey = [self layoutKeyForVisualKey:visualKey];
        VirtualGamepadElementLayout *elem = [profile elementForKey:layoutKey];
        NSValue *startVal = _dragStartCenters[visualKey];
        if (elem != nil && startVal != nil) {
            CGSize size = [VirtualGamepadLayout scaledSizeForElement:elem key:layoutKey inSafeBounds:safeBounds];
            CGPoint startCenter = [startVal CGPointValue];
            CGPoint targetCenter = CGPointMake(startCenter.x + dx, startCenter.y + dy);
            CGPoint norm = [VirtualGamepadLayout normalizedCenterForCenterPoint:targetCenter
                                                                    elementSize:size
                                                                   inSafeBounds:safeBounds];
            elem.cx = norm.x;
            elem.cy = norm.y;
        }
    }

    profile.presetIdentifier = @"custom";
    [self refreshControlNodes];
}

- (void)finishDrag {
    _activeDragTouch = nil;
    _draggingElementKey = nil;
    _draggingMacroId = nil;
    _dragStartCenters = nil;
    [self positionInspectorInSafeBounds:[self safeLayoutBounds]];
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_activeDragTouch != nil && [touches containsObject:_activeDragTouch]) {
        [self finishDrag];
    }
}

- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_activeDragTouch != nil && [touches containsObject:_activeDragTouch]) {
        [self finishDrag];
    }
}

@end

#endif
