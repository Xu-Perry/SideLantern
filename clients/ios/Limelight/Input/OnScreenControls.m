//
//  OnScreenControls.m
//  Moonlight
//
//  Created by Diego Waxemberg on 12/28/14.
//  Copyright (c) 2014 Moonlight Stream. All rights reserved.
//

#import "OnScreenControls.h"
#import "StreamView.h"
#import "ControllerSupport.h"
#import "Controller.h"
#import "SLVirtualGamepadMacroEngine.h"
#import "SLVirtualGamepadArt.h"
#include "Limelight.h"
#import <QuartzCore/QuartzCore.h>

_Static_assert(SLGamepadButtonUp == UP_FLAG, "SLGamepadButtonUp mismatch");
_Static_assert(SLGamepadButtonDown == DOWN_FLAG, "SLGamepadButtonDown mismatch");
_Static_assert(SLGamepadButtonLeft == LEFT_FLAG, "SLGamepadButtonLeft mismatch");
_Static_assert(SLGamepadButtonRight == RIGHT_FLAG, "SLGamepadButtonRight mismatch");
_Static_assert(SLGamepadButtonPlay == PLAY_FLAG, "SLGamepadButtonPlay mismatch");
_Static_assert(SLGamepadButtonBack == BACK_FLAG, "SLGamepadButtonBack mismatch");
_Static_assert(SLGamepadButtonLSClick == LS_CLK_FLAG, "SLGamepadButtonLSClick mismatch");
_Static_assert(SLGamepadButtonRSClick == RS_CLK_FLAG, "SLGamepadButtonRSClick mismatch");
_Static_assert(SLGamepadButtonLB == LB_FLAG, "SLGamepadButtonLB mismatch");
_Static_assert(SLGamepadButtonRB == RB_FLAG, "SLGamepadButtonRB mismatch");
_Static_assert(SLGamepadButtonSpecial == SPECIAL_FLAG, "SLGamepadButtonSpecial mismatch");
_Static_assert(SLGamepadButtonA == A_FLAG, "SLGamepadButtonA mismatch");
_Static_assert(SLGamepadButtonB == B_FLAG, "SLGamepadButtonB mismatch");
_Static_assert(SLGamepadButtonX == X_FLAG, "SLGamepadButtonX mismatch");
_Static_assert(SLGamepadButtonY == Y_FLAG, "SLGamepadButtonY mismatch");

static const CGFloat kDeadZonePadding = 15.0;
static const double kStickClickRateMs = 100.0;
static const float kStickDeadZone = 0.1f;
static const CGFloat kSeparateControlsTopInset = 64.0;
static NSString *const kMacroPulseAnimationKey = @"SLMacroSequencePulse";

static UIColor *MacroEmeraldAccentColor(void) {
    return [UIColor colorWithRed:52.0 / 255.0 green:211.0 / 255.0 blue:153.0 / 255.0 alpha:1.0];
}

static UIColor *MacroDarkGlassIdleFillColor(void) {
    return [UIColor colorWithRed:16.0 / 255.0 green:22.0 / 255.0 blue:20.0 / 255.0 alpha:0.65];
}

static UIColor *MacroDarkGlassPressedFillColor(void) {
    return [UIColor colorWithRed:32.0 / 255.0 green:104.0 / 255.0 blue:80.0 / 255.0 alpha:0.72];
}

static CGRect UnscaledLayerFrame(CALayer * _Nullable layer) {
    if (layer == nil || layer.superlayer == nil) {
        return CGRectZero;
    }
    CGSize size = layer.bounds.size;
    if (size.width <= 0.0 || size.height <= 0.0) {
        return CGRectZero;
    }
    CGPoint pos = layer.position;
    CGPoint anchor = layer.anchorPoint;
    return CGRectMake(pos.x - size.width * anchor.x,
                      pos.y - size.height * anchor.y,
                      size.width,
                      size.height);
}

static CGFloat DistanceFromPointToRect(CGPoint point, CGRect rect) {
    CGFloat dx = 0.0;
    if (point.x < CGRectGetMinX(rect)) {
        dx = CGRectGetMinX(rect) - point.x;
    } else if (point.x > CGRectGetMaxX(rect)) {
        dx = point.x - CGRectGetMaxX(rect);
    }
    CGFloat dy = 0.0;
    if (point.y < CGRectGetMinY(rect)) {
        dy = CGRectGetMinY(rect) - point.y;
    } else if (point.y > CGRectGetMaxY(rect)) {
        dy = point.y - CGRectGetMaxY(rect);
    }
    return hypot(dx, dy);
}

typedef NS_ENUM(NSInteger, SLControlHitTarget) {
    SLControlHitNone = 0,
    SLControlHitMacro,
    SLControlHitA,
    SLControlHitB,
    SLControlHitX,
    SLControlHitY,
    SLControlHitDpad,
    SLControlHitStart,
    SLControlHitSelect,
    SLControlHitGuide,
    SLControlHitL1,
    SLControlHitR1,
    SLControlHitL2,
    SLControlHitR2,
    SLControlHitL3,
    SLControlHitR3,
    SLControlHitLeftStick,
    SLControlHitRightStick,
};

@interface SLMacroButtonLayer : CALayer
@property (nonatomic, copy) NSString *macroId;
@property (nonatomic) BOOL pressedState;
@property (nonatomic) BOOL runningSequence;
- (void)configureWithMacro:(VirtualGamepadMacroButton *)macro
                     frame:(CGRect)frame
                   opacity:(float)opacity
                     scale:(CGFloat)contentsScale;
@end

@implementation SLMacroButtonLayer {
    CALayer *_visualLayer;
    CATextLayer *_titleLayer;
    CALayer *_pulseBorderLayer;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        self.masksToBounds = NO;

        // Keep press scale on an internal visual container so SLMacroButtonLayer.frame never shrinks during rapid taps.
        _visualLayer = [CALayer layer];
        _visualLayer.masksToBounds = NO;
        _visualLayer.backgroundColor = MacroDarkGlassIdleFillColor().CGColor;
        _visualLayer.borderWidth = 1.5;
        _visualLayer.borderColor = [MacroEmeraldAccentColor() colorWithAlphaComponent:0.80].CGColor;
        _visualLayer.shadowColor = UIColor.blackColor.CGColor;
        _visualLayer.shadowOpacity = 0.30f;
        _visualLayer.shadowRadius = 4.0;
        _visualLayer.shadowOffset = CGSizeMake(0.0, 2.0);
        [self addSublayer:_visualLayer];

        _pulseBorderLayer = [CALayer layer];
        _pulseBorderLayer.backgroundColor = UIColor.clearColor.CGColor;
        _pulseBorderLayer.borderWidth = 2.4;
        _pulseBorderLayer.borderColor = MacroEmeraldAccentColor().CGColor;
        _pulseBorderLayer.opacity = 0.0f;
        [_visualLayer addSublayer:_pulseBorderLayer];

        _titleLayer = [CATextLayer layer];
        _titleLayer.alignmentMode = kCAAlignmentCenter;
        _titleLayer.truncationMode = kCATruncationEnd;
        _titleLayer.foregroundColor = [UIColor colorWithWhite:1.0 alpha:0.96].CGColor;
        _titleLayer.wrapped = NO;
        [_visualLayer addSublayer:_titleLayer];
    }
    return self;
}

- (void)configureWithMacro:(VirtualGamepadMacroButton *)macro
                     frame:(CGRect)frame
                   opacity:(float)opacity
                     scale:(CGFloat)contentsScale {
    _macroId = [macro.macroId copy];
    self.transform = CATransform3DIdentity;
    self.frame = frame;
    self.opacity = opacity;
    self.contentsScale = contentsScale;

    CGFloat corner = MIN(frame.size.width, frame.size.height) * 0.44;
    _visualLayer.transform = CATransform3DIdentity;
    _visualLayer.frame = self.bounds;
    _visualLayer.contentsScale = contentsScale;
    _visualLayer.cornerRadius = corner;

    _pulseBorderLayer.frame = CGRectInset(_visualLayer.bounds, -1.5, -1.5);
    _pulseBorderLayer.cornerRadius = corner + 1.5;

    CGFloat fontSize = MAX(10.0, MIN(15.0, frame.size.height * 0.34));
    UIFont *font = [UIFont systemFontOfSize:fontSize weight:UIFontWeightBold];
    _titleLayer.contentsScale = contentsScale;
    _titleLayer.font = (__bridge CFTypeRef)font;
    _titleLayer.fontSize = fontSize;
    _titleLayer.string = macro.label ?: @"Macro";

    CGFloat textHeight = ceil(font.lineHeight);
    CGFloat horizInset = 6.0;
    _titleLayer.frame = CGRectMake(horizInset,
                                   (frame.size.height - textHeight) * 0.5,
                                   MAX(0.0, frame.size.width - horizInset * 2.0),
                                   textHeight);

    [self applyHighlightAppearance];
}

- (void)setPressedState:(BOOL)pressedState {
    if (_pressedState == pressedState) {
        return;
    }
    _pressedState = pressedState;
    [self applyHighlightAppearance];
}

- (void)setRunningSequence:(BOOL)runningSequence {
    if (_runningSequence == runningSequence) {
        return;
    }
    _runningSequence = runningSequence;
    [self applyHighlightAppearance];
}

- (void)applyHighlightAppearance {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    if (_pressedState) {
        _visualLayer.backgroundColor = MacroDarkGlassPressedFillColor().CGColor;
        _visualLayer.borderColor = MacroEmeraldAccentColor().CGColor;
        _visualLayer.borderWidth = 2.0;
        _visualLayer.transform = CATransform3DMakeScale(0.95, 0.95, 1.0);
    } else if (_runningSequence) {
        _visualLayer.backgroundColor = [UIColor colorWithRed:20.0 / 255.0 green:56.0 / 255.0 blue:44.0 / 255.0 alpha:0.78].CGColor;
        _visualLayer.borderColor = MacroEmeraldAccentColor().CGColor;
        _visualLayer.borderWidth = 1.9;
        _visualLayer.transform = CATransform3DIdentity;
    } else {
        _visualLayer.backgroundColor = MacroDarkGlassIdleFillColor().CGColor;
        _visualLayer.borderColor = [MacroEmeraldAccentColor() colorWithAlphaComponent:0.80].CGColor;
        _visualLayer.borderWidth = 1.5;
        _visualLayer.transform = CATransform3DIdentity;
    }
    [CATransaction commit];

    if (_runningSequence) {
        if ([_pulseBorderLayer animationForKey:kMacroPulseAnimationKey] == nil) {
            _pulseBorderLayer.opacity = 1.0f;
            CABasicAnimation *pulse = [CABasicAnimation animationWithKeyPath:@"opacity"];
            pulse.fromValue = @(0.95);
            pulse.toValue = @(0.18);
            pulse.duration = 0.55;
            pulse.autoreverses = YES;
            pulse.repeatCount = HUGE_VALF;
            pulse.removedOnCompletion = NO;
            [_pulseBorderLayer addAnimation:pulse forKey:kMacroPulseAnimationKey];
        }
    } else {
        [_pulseBorderLayer removeAnimationForKey:kMacroPulseAnimationKey];
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        _pulseBorderLayer.opacity = 0.0f;
        [CATransaction commit];
    }
}

@end

@implementation OnScreenControls {
    CALayer* _aButton;
    CALayer* _bButton;
    CALayer* _xButton;
    CALayer* _yButton;
    CALayer* _dpadLayer;
    CALayer* _leftStickBackground;
    CALayer* _leftStick;
    CALayer* _rightStickBackground;
    CALayer* _rightStick;
    CALayer* _startButton;
    CALayer* _selectButton;
    CALayer* _r1Button;
    CALayer* _r2Button;
    CALayer* _r3Button;
    CALayer* _l1Button;
    CALayer* _l2Button;
    CALayer* _l3Button;
    CALayer* _guideButton;

    SLDpadDirectionMask _dpadDirectionMask;
    BOOL _lsDoubleClickActive;
    BOOL _rsDoubleClickActive;

    NSMutableArray<SLMacroButtonLayer *> *_macroLayers;
    NSMutableDictionary<NSString *, SLMacroButtonLayer *> *_macroLayersById;
    NSMutableDictionary<NSString *, VirtualGamepadMacroButton *> *_visibleMacrosById;
    NSMapTable<UITouch *, NSString *> *_macroTouches;
    SLVirtualGamepadMacroEngine *_macroEngine;
    uint32_t _lastEmittedButtonFlags;
    uint8_t _lastEmittedLeftTrigger;
    uint8_t _lastEmittedRightTrigger;

    UITouch* _aTouch;
    UITouch* _bTouch;
    UITouch* _xTouch;
    UITouch* _yTouch;
    UITouch* _dpadTouch;
    UITouch* _lsTouch;
    UITouch* _rsTouch;
    UITouch* _startTouch;
    UITouch* _selectTouch;
    UITouch* _r1Touch;
    UITouch* _r2Touch;
    UITouch* _r3Touch;
    UITouch* _l1Touch;
    UITouch* _l2Touch;
    UITouch* _l3Touch;
    UITouch* _guideTouch;

    NSDate* l3TouchStart;
    NSDate* r3TouchStart;

    BOOL l3Set;
    BOOL r3Set;

    CGRect _controlArea;
    __weak UIView* _view;
    CGRect _lastBounds;
    UIEdgeInsets _lastInsets;
    OnScreenControlsLevel _level;
    BOOL _visible;

    VirtualGamepadLayout *_layout;
    VirtualGamepadOrientation _activeOrientation;

    CGPoint _lsCenter;
    CGFloat _lsOuterSize;
    CGFloat _lsInnerSize;
    CGPoint _rsCenter;
    CGFloat _rsOuterSize;
    CGFloat _rsInnerSize;

    __weak ControllerSupport *_controllerSupport;
    Controller *_controller;
    NSMutableArray* _deadTouches;
    BOOL _swapABXY;
}

+ (UIImage *)guideButtonImage {
    return [SLVirtualGamepadArt buttonImageForElementKey:kVirtualGamepadElementGuide
                                                    size:CGSizeMake(80.0, 80.0)
                                                   scale:3.0
                                                 pressed:NO
                                                swapABXY:NO];
}

+ (NSString *)effectiveLayoutKeyForElementKey:(NSString *)key swapABXY:(BOOL)swapABXY {
    if (!swapABXY) {
        return key;
    }
    if ([key isEqualToString:kVirtualGamepadElementA]) return kVirtualGamepadElementB;
    if ([key isEqualToString:kVirtualGamepadElementB]) return kVirtualGamepadElementA;
    if ([key isEqualToString:kVirtualGamepadElementX]) return kVirtualGamepadElementY;
    if ([key isEqualToString:kVirtualGamepadElementY]) return kVirtualGamepadElementX;
    return key;
}

- (id) initWithView:(UIView*)view controllerSup:(ControllerSupport*)controllerSupport streamConfig:(StreamConfiguration*)streamConfig {
    self = [super init];
    if (self) {
        _view = view;
        _controllerSupport = controllerSupport;
        _controller = [controllerSupport getOscController];
        _deadTouches = [[NSMutableArray alloc] init];
        _swapABXY = streamConfig.swapABXYButtons;
        _lastBounds = CGRectNull;
        _lastInsets = UIEdgeInsetsZero;
        _layout = [[VirtualGamepadLayoutStore sharedStore] loadLayout];
        _activeOrientation = [VirtualGamepadLayout orientationForSize:view.bounds.size];

        _aButton = [CALayer layer];
        _bButton = [CALayer layer];
        _xButton = [CALayer layer];
        _yButton = [CALayer layer];
        _dpadLayer = [CALayer layer];
        _l1Button = [CALayer layer];
        _r1Button = [CALayer layer];
        _l2Button = [CALayer layer];
        _r2Button = [CALayer layer];
        _l3Button = [CALayer layer];
        _r3Button = [CALayer layer];
        _startButton = [CALayer layer];
        _selectButton = [CALayer layer];
        _guideButton = [CALayer layer];
        _leftStickBackground = [CALayer layer];
        _rightStickBackground = [CALayer layer];
        _leftStick = [CALayer layer];
        _rightStick = [CALayer layer];

        _macroLayers = [NSMutableArray array];
        _macroLayersById = [NSMutableDictionary dictionary];
        _visibleMacrosById = [NSMutableDictionary dictionary];
        _macroTouches = [NSMapTable strongToStrongObjectsMapTable];

        _macroEngine = [[SLVirtualGamepadMacroEngine alloc] init];
        _macroEngine.swapABXY = _swapABXY;
        __weak typeof(self) weakSelf = self;
        _macroEngine.onOutputStateChanged = ^(SLGamepadOutputState state) {
            [weakSelf applyMergedGamepadOutputState:state];
        };
        _macroEngine.onRunningMacrosChanged = ^(NSSet<NSString *> *runningMacroIds) {
            (void)runningMacroIds;
            [weakSelf updateMacroVisualStates];
        };

        [NSNotificationCenter.defaultCenter addObserver:self
                                               selector:@selector(handleStoredLayoutDidChange:)
                                                   name:VirtualGamepadLayoutDidChangeNotification
                                                 object:[VirtualGamepadLayoutStore sharedStore]];
#if !TARGET_OS_TV
        [NSNotificationCenter.defaultCenter addObserver:self
                                               selector:@selector(handleAppLifecycleCancel:)
                                                   name:UIApplicationWillResignActiveNotification
                                                 object:nil];
        [NSNotificationCenter.defaultCenter addObserver:self
                                               selector:@selector(handleAppLifecycleCancel:)
                                                   name:UIApplicationDidEnterBackgroundNotification
                                                 object:nil];
#endif
    }
    return self;
}

- (void)dealloc {
    _macroEngine.onOutputStateChanged = nil;
    _macroEngine.onRunningMacrosChanged = nil;
    [_macroEngine cancelAll];
    [self applyMergedGamepadOutputState:(SLGamepadOutputState){0, 0, 0}];
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)applyMergedGamepadOutputState:(SLGamepadOutputState)state {
    ControllerSupport *support = _controllerSupport;
    Controller *controller = _controller;
    if (support == nil || controller == nil) {
        _lastEmittedButtonFlags = state.buttonFlags;
        _lastEmittedLeftTrigger = state.leftTrigger;
        _lastEmittedRightTrigger = state.rightTrigger;
        return;
    }

    uint32_t toClear = _lastEmittedButtonFlags & ~state.buttonFlags;
    uint32_t toSet = state.buttonFlags & ~_lastEmittedButtonFlags;
    BOOL triggerChanged = (state.leftTrigger != _lastEmittedLeftTrigger) ||
        (state.rightTrigger != _lastEmittedRightTrigger);

    if (toClear != 0) {
        [support clearButtonFlag:controller flags:(int)toClear];
    }
    if (toSet != 0) {
        [support setButtonFlag:controller flags:(int)toSet];
    }
    if (state.leftTrigger != _lastEmittedLeftTrigger) {
        [support updateLeftTrigger:controller left:state.leftTrigger];
    }
    if (state.rightTrigger != _lastEmittedRightTrigger) {
        [support updateRightTrigger:controller right:state.rightTrigger];
    }

    _lastEmittedButtonFlags = state.buttonFlags;
    _lastEmittedLeftTrigger = state.leftTrigger;
    _lastEmittedRightTrigger = state.rightTrigger;

    if (toClear != 0 || toSet != 0 || triggerChanged) {
        [support updateFinished:controller];
    }
}

#if !TARGET_OS_TV
- (void)handleAppLifecycleCancel:(NSNotification *)notification {
    (void)notification;
    if (NSThread.isMainThread) {
        [self cancelTouches];
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            [self cancelTouches];
        });
    }
}
#endif

- (void)handleStoredLayoutDidChange:(NSNotification *)notification {
    (void)notification;
    if (NSThread.isMainThread) {
        [self reloadLayout];
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            [self reloadLayout];
        });
    }
}

- (VirtualGamepadLayout *)layout {
    return _layout;
}

- (void)setLayout:(VirtualGamepadLayout *)layout {
    [self applyLayout:layout];
}

- (CGRect)controlArea {
    return _controlArea;
}

- (VirtualGamepadOrientation)activeOrientation {
    return _activeOrientation;
}

- (BOOL)swapABXY {
    return _swapABXY;
}

- (void)applyLayout:(VirtualGamepadLayout *)layout {
    VirtualGamepadLayout *next = layout ? [layout copy] : [VirtualGamepadLayout defaultLayout];
    [self cancelTouches];
    _layout = next;
    if (_visible) {
        [self updateControls];
    }
}

- (void)reloadLayout {
    [self applyLayout:[[VirtualGamepadLayoutStore sharedStore] loadLayout]];
}

- (void) show {
    _visible = YES;
    _lastBounds = CGRectNull;

    [self layoutControls];
}

- (void)cancelMacros {
    [_macroTouches removeAllObjects];
    [_macroEngine cancelAll];
    [self updateMacroVisualStates];
}

- (void)cancelTouches {
    NSMutableSet *touches = [NSMutableSet setWithArray:_deadTouches];
    UITouch *active[] = {_aTouch, _bTouch, _xTouch, _yTouch, _dpadTouch, _lsTouch, _rsTouch,
        _startTouch, _selectTouch, _r1Touch, _r2Touch, _r3Touch, _l1Touch, _l2Touch, _l3Touch, _guideTouch};
    for (NSUInteger i = 0; i < sizeof(active) / sizeof(*active); i++) {
        if (active[i]) [touches addObject:active[i]];
    }
    for (UITouch *macroTouch in _macroTouches.keyEnumerator) {
        if (macroTouch != nil) [touches addObject:macroTouch];
    }
    [self handleTouchCancelledEvent:touches];
    [_macroTouches removeAllObjects];
    [_macroEngine beginBatchUpdates];
    [_macroEngine cancelAll];
    if (l3Set || r3Set) {
        [_macroEngine clearNativeButtonFlags:SLGamepadButtonLSClick | SLGamepadButtonRSClick];
        l3Set = r3Set = NO;
    }
    _lsDoubleClickActive = NO;
    _rsDoubleClickActive = NO;
    _dpadDirectionMask = SLDpadDirectionNone;
    [_macroEngine clearAllNativeInputs];
    [_macroEngine endBatchUpdates];
    [self refreshAllNativeButtonVisuals];
    [self updateMacroVisualStates];
}

- (void)setView:(UIView *)view {
    if (_view == view) return;
    [self cancelTouches];
    [self hideAllControls];
    _view = view;
    _lastBounds = CGRectNull;
    [self layoutControls];
}

- (void)setSeparateControlsSurface:(BOOL)separateControlsSurface {
    if (_separateControlsSurface == separateControlsSurface) {
        return;
    }
    _separateControlsSurface = separateControlsSurface;
    _lastBounds = CGRectNull;
    [self layoutControls];
}

- (void)layoutControls {
    if (_view == nil) {
        return;
    }
    CGRect bounds = _view.bounds;
    UIEdgeInsets insets = _view.safeAreaInsets;
    if (CGRectEqualToRect(bounds, _lastBounds) && UIEdgeInsetsEqualToEdgeInsets(insets, _lastInsets)) return;
    [self cancelTouches];
    _lastBounds = bounds;
    _lastInsets = insets;
    _activeOrientation = [VirtualGamepadLayout orientationForSize:bounds.size];
    _controlArea = UIEdgeInsetsInsetRect(bounds, insets);
    if (_separateControlsSurface) {
        // Keep the settings entry clear of the shoulder buttons in the separate controls region.
        _controlArea.origin.y += kSeparateControlsTopInset;
        _controlArea.size.height = MAX(0.0, _controlArea.size.height - kSeparateControlsTopInset);
    }
    if (_visible) {
        [self updateControls];
    }
}

- (void) setLevel:(OnScreenControlsLevel)level {
    if (_level != level) [self cancelTouches];
    _level = level;

    // Only update controls if we're showing, otherwise show will do it for us.
    if (_visible) {
        [self updateControls];
    }
}

- (OnScreenControlsLevel) getLevel {
    return _level;
}

- (BOOL)levelAllowsElementKey:(NSString *)key forcedVisible:(BOOL *)forcedVisible {
    if (forcedVisible) *forcedVisible = NO;
    switch (_level) {
        case OnScreenControlsLevelOff:
            return NO;
        case OnScreenControlsLevelFull:
            return YES;
        case OnScreenControlsLevelSimple:
            return [key isEqualToString:kVirtualGamepadElementDpad] ||
                [key isEqualToString:kVirtualGamepadElementA] ||
                [key isEqualToString:kVirtualGamepadElementB] ||
                [key isEqualToString:kVirtualGamepadElementX] ||
                [key isEqualToString:kVirtualGamepadElementY] ||
                [key isEqualToString:kVirtualGamepadElementStart] ||
                [key isEqualToString:kVirtualGamepadElementSelect] ||
                [key isEqualToString:kVirtualGamepadElementGuide];
        case OnScreenControlsLevelAutoGCGamepad:
            return [key isEqualToString:kVirtualGamepadElementL2] ||
                [key isEqualToString:kVirtualGamepadElementR2] ||
                [key isEqualToString:kVirtualGamepadElementLS] ||
                [key isEqualToString:kVirtualGamepadElementRS] ||
                [key isEqualToString:kVirtualGamepadElementStart] ||
                [key isEqualToString:kVirtualGamepadElementSelect];
        case OnScreenControlsLevelAutoGCExtendedGamepad:
            if ([key isEqualToString:kVirtualGamepadElementL3] ||
                [key isEqualToString:kVirtualGamepadElementR3]) {
                if (forcedVisible) *forcedVisible = YES;
                return YES;
            }
            return [key isEqualToString:kVirtualGamepadElementStart] ||
                [key isEqualToString:kVirtualGamepadElementSelect];
        case OnScreenControlsLevelAutoGCExtendedGamepadWithStickButtons:
            return [key isEqualToString:kVirtualGamepadElementStart] ||
                [key isEqualToString:kVirtualGamepadElementSelect];
        default:
            return NO;
    }
}

- (BOOL)shouldRenderElementKey:(NSString *)key inProfile:(VirtualGamepadProfile *)profile {
    if (profile == nil) return NO;
    BOOL forcedVisible = NO;
    if (![self levelAllowsElementKey:key forcedVisible:&forcedVisible]) {
        return NO;
    }
    NSString *layoutKey = [OnScreenControls effectiveLayoutKeyForElementKey:key swapABXY:_swapABXY];
    VirtualGamepadElementLayout *elem = [profile elementForKey:layoutKey];
    if (elem == nil) {
        return NO;
    }
    return forcedVisible ? YES : elem.visible;
}

- (void)hideLayer:(CALayer *)layer {
    [layer removeFromSuperlayer];
    layer.frame = CGRectZero;
}

- (void)hideAllMacroLayers {
    for (SLMacroButtonLayer *layer in _macroLayers) {
        [self hideLayer:layer];
    }
    [_macroLayers removeAllObjects];
    [_macroLayersById removeAllObjects];
    [_visibleMacrosById removeAllObjects];
}

- (CGFloat)currentContentsScale {
    CGFloat screenScale = _view.window.screen.scale;
    if (screenScale <= 0.0) {
        screenScale = UIScreen.mainScreen.scale;
    }
    if (screenScale <= 0.0) {
        screenScale = 2.0;
    }
    return screenScale;
}

- (void)hideAllControls {
    CALayer *allLayers[] = {
        _aButton, _bButton, _xButton, _yButton,
        _dpadLayer,
        _startButton, _selectButton, _guideButton,
        _l1Button, _r1Button, _l2Button, _r2Button,
        _l3Button, _r3Button,
        _leftStickBackground, _leftStick,
        _rightStickBackground, _rightStick
    };
    for (NSUInteger i = 0; i < sizeof(allLayers) / sizeof(*allLayers); i++) {
        [self hideLayer:allLayers[i]];
    }
    [self hideAllMacroLayers];
    [_macroTouches removeAllObjects];
    [_macroEngine cancelAll];
    _dpadDirectionMask = SLDpadDirectionNone;
    _lsDoubleClickActive = NO;
    _rsDoubleClickActive = NO;
    _lsCenter = CGPointZero;
    _lsOuterSize = 0.0;
    _lsInnerSize = 0.0;
    _rsCenter = CGPointZero;
    _rsOuterSize = 0.0;
    _rsInnerSize = 0.0;
}

- (void)updateButtonVisual:(CALayer *)layer elementKey:(NSString *)key pressed:(BOOL)pressed {
    if (layer == nil || layer.superlayer == nil) {
        return;
    }
    CGSize size = layer.bounds.size;
    if (size.width <= 0.5 || size.height <= 0.5) {
        return;
    }
    CGFloat scale = [self currentContentsScale];
    UIImage *img = [SLVirtualGamepadArt buttonImageForElementKey:key
                                                            size:size
                                                           scale:scale
                                                         pressed:pressed
                                                        swapABXY:NO];
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    layer.contents = (id)img.CGImage;
    layer.contentsScale = scale;
    [CATransaction commit];
}

- (void)updateDpadVisual {
    if (_dpadLayer.superlayer == nil) {
        return;
    }
    CGSize size = _dpadLayer.bounds.size;
    if (size.width <= 0.5 || size.height <= 0.5) {
        return;
    }
    CGFloat scale = [self currentContentsScale];
    UIImage *img = [SLVirtualGamepadArt dpadImageForSize:size
                                                   scale:scale
                                           directionMask:_dpadDirectionMask];
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _dpadLayer.contents = (id)img.CGImage;
    _dpadLayer.contentsScale = scale;
    [CATransaction commit];
}

- (SLAnalogStickVisualState)leftStickVisualState {
    if (l3Set || _lsDoubleClickActive) {
        return SLAnalogStickVisualStateClicked;
    }
    if (_lsTouch != nil) {
        return SLAnalogStickVisualStateActive;
    }
    return SLAnalogStickVisualStateIdle;
}

- (SLAnalogStickVisualState)rightStickVisualState {
    if (r3Set || _rsDoubleClickActive) {
        return SLAnalogStickVisualStateClicked;
    }
    if (_rsTouch != nil) {
        return SLAnalogStickVisualStateActive;
    }
    return SLAnalogStickVisualStateIdle;
}

- (void)updateStickVisualForBgLayer:(CALayer *)bgLayer
                          knobLayer:(CALayer *)knobLayer
                              state:(SLAnalogStickVisualState)state {
    if (bgLayer.superlayer == nil || knobLayer.superlayer == nil) {
        return;
    }
    CGSize bgSize = bgLayer.bounds.size;
    CGSize knobSize = knobLayer.bounds.size;
    if (bgSize.width <= 0.5 || bgSize.height <= 0.5 || knobSize.width <= 0.5 || knobSize.height <= 0.5) {
        return;
    }
    CGFloat scale = [self currentContentsScale];
    UIImage *baseImg = [SLVirtualGamepadArt analogStickBaseImageForSize:bgSize scale:scale state:state];
    UIImage *capImg = [SLVirtualGamepadArt analogStickCapImageForSize:knobSize scale:scale state:state];
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    bgLayer.contents = (id)baseImg.CGImage;
    bgLayer.contentsScale = scale;
    knobLayer.contents = (id)capImg.CGImage;
    knobLayer.contentsScale = scale;
    [CATransaction commit];
}

- (void)updateLeftStickVisual {
    [self updateStickVisualForBgLayer:_leftStickBackground
                            knobLayer:_leftStick
                                state:[self leftStickVisualState]];
}

- (void)updateRightStickVisual {
    [self updateStickVisualForBgLayer:_rightStickBackground
                            knobLayer:_rightStick
                                state:[self rightStickVisualState]];
}

- (void)refreshAllNativeButtonVisuals {
    [self updateButtonVisual:_aButton elementKey:kVirtualGamepadElementA pressed:(_aTouch != nil)];
    [self updateButtonVisual:_bButton elementKey:kVirtualGamepadElementB pressed:(_bTouch != nil)];
    [self updateButtonVisual:_xButton elementKey:kVirtualGamepadElementX pressed:(_xTouch != nil)];
    [self updateButtonVisual:_yButton elementKey:kVirtualGamepadElementY pressed:(_yTouch != nil)];
    [self updateButtonVisual:_startButton elementKey:kVirtualGamepadElementStart pressed:(_startTouch != nil)];
    [self updateButtonVisual:_selectButton elementKey:kVirtualGamepadElementSelect pressed:(_selectTouch != nil)];
    [self updateButtonVisual:_guideButton elementKey:kVirtualGamepadElementGuide pressed:(_guideTouch != nil)];
    [self updateButtonVisual:_l1Button elementKey:kVirtualGamepadElementL1 pressed:(_l1Touch != nil)];
    [self updateButtonVisual:_r1Button elementKey:kVirtualGamepadElementR1 pressed:(_r1Touch != nil)];
    [self updateButtonVisual:_l2Button elementKey:kVirtualGamepadElementL2 pressed:(_l2Touch != nil)];
    [self updateButtonVisual:_r2Button elementKey:kVirtualGamepadElementR2 pressed:(_r2Touch != nil)];
    [self updateButtonVisual:_l3Button elementKey:kVirtualGamepadElementL3 pressed:(l3Set || _l3Touch != nil)];
    [self updateButtonVisual:_r3Button elementKey:kVirtualGamepadElementR3 pressed:(r3Set || _r3Touch != nil)];
    [self updateDpadVisual];
    [self updateLeftStickVisual];
    [self updateRightStickVisual];
}

- (void)applyButtonLayer:(CALayer *)layer
              elementKey:(NSString *)key
                 profile:(VirtualGamepadProfile *)profile
                 pressed:(BOOL)pressed {
    if (![self shouldRenderElementKey:key inProfile:profile]) {
        [self hideLayer:layer];
        return;
    }
    NSString *layoutKey = [OnScreenControls effectiveLayoutKeyForElementKey:key swapABXY:_swapABXY];
    VirtualGamepadElementLayout *elem = [profile elementForKey:layoutKey];
    CGRect frame = [VirtualGamepadLayout frameForElement:elem key:layoutKey inSafeBounds:_controlArea];
    if (CGRectIsEmpty(frame)) {
        [self hideLayer:layer];
        return;
    }
    CGFloat scale = [self currentContentsScale];
    UIImage *img = [SLVirtualGamepadArt buttonImageForElementKey:key
                                                            size:frame.size
                                                           scale:scale
                                                         pressed:pressed
                                                        swapABXY:NO];
    layer.contents = (id)img.CGImage;
    layer.contentsScale = scale;
    layer.contentsGravity = kCAGravityResize;
    layer.frame = frame;
    layer.opacity = (float)[elem effectiveOpacityWithGlobalOpacity:profile.globalOpacity];
    layer.cornerRadius = 0.0;
    layer.borderWidth = 0.0;
    if (layer.superlayer != _view.layer) {
        [_view.layer addSublayer:layer];
    }
}

- (void)applyDpadWithProfile:(VirtualGamepadProfile *)profile {
    if (![self shouldRenderElementKey:kVirtualGamepadElementDpad inProfile:profile]) {
        [self hideLayer:_dpadLayer];
        return;
    }
    VirtualGamepadElementLayout *elem = [profile elementForKey:kVirtualGamepadElementDpad];
    CGRect dpadFrame = [VirtualGamepadLayout frameForElement:elem key:kVirtualGamepadElementDpad inSafeBounds:_controlArea];
    if (CGRectIsEmpty(dpadFrame)) {
        [self hideLayer:_dpadLayer];
        return;
    }

    CGFloat scale = [self currentContentsScale];
    UIImage *img = [SLVirtualGamepadArt dpadImageForSize:dpadFrame.size
                                                   scale:scale
                                           directionMask:_dpadDirectionMask];
    _dpadLayer.contents = (id)img.CGImage;
    _dpadLayer.contentsScale = scale;
    _dpadLayer.contentsGravity = kCAGravityResize;
    _dpadLayer.frame = dpadFrame;
    _dpadLayer.opacity = (float)[elem effectiveOpacityWithGlobalOpacity:profile.globalOpacity];
    if (_dpadLayer.superlayer != _view.layer) {
        [_view.layer addSublayer:_dpadLayer];
    }
}

- (void)applyStickWithKey:(NSString *)key
                  bgLayer:(CALayer *)bgLayer
                knobLayer:(CALayer *)knobLayer
                    state:(SLAnalogStickVisualState)state
                centerOut:(CGPoint *)centerOut
             outerSizeOut:(CGFloat *)outerSizeOut
             innerSizeOut:(CGFloat *)innerSizeOut
                  profile:(VirtualGamepadProfile *)profile {
    if (![self shouldRenderElementKey:key inProfile:profile]) {
        [self hideLayer:bgLayer];
        [self hideLayer:knobLayer];
        *centerOut = CGPointZero;
        *outerSizeOut = 0.0;
        *innerSizeOut = 0.0;
        return;
    }
    VirtualGamepadElementLayout *elem = [profile elementForKey:key];
    CGRect outerFrame = [VirtualGamepadLayout frameForElement:elem key:key inSafeBounds:_controlArea];
    if (CGRectIsEmpty(outerFrame)) {
        [self hideLayer:bgLayer];
        [self hideLayer:knobLayer];
        *centerOut = CGPointZero;
        *outerSizeOut = 0.0;
        *innerSizeOut = 0.0;
        return;
    }
    CGFloat outerSize = MIN(outerFrame.size.width, outerFrame.size.height);
    CGFloat innerSize = outerSize * kSLAnalogStickCapLayerRatio;
    CGPoint center = CGPointMake(CGRectGetMidX(outerFrame), CGRectGetMidY(outerFrame));
    float opacity = (float)[elem effectiveOpacityWithGlobalOpacity:profile.globalOpacity];
    CGFloat scale = [self currentContentsScale];

    *centerOut = center;
    *outerSizeOut = outerSize;
    *innerSizeOut = innerSize;

    UIImage *baseImg = [SLVirtualGamepadArt analogStickBaseImageForSize:CGSizeMake(outerSize, outerSize)
                                                                  scale:scale
                                                                  state:state];
    bgLayer.contents = (id)baseImg.CGImage;
    bgLayer.contentsScale = scale;
    bgLayer.contentsGravity = kCAGravityResize;
    bgLayer.frame = CGRectMake(center.x - outerSize * 0.5, center.y - outerSize * 0.5, outerSize, outerSize);
    bgLayer.opacity = opacity;

    UIImage *capImg = [SLVirtualGamepadArt analogStickCapImageForSize:CGSizeMake(innerSize, innerSize)
                                                                scale:scale
                                                                state:state];
    knobLayer.contents = (id)capImg.CGImage;
    knobLayer.contentsScale = scale;
    knobLayer.contentsGravity = kCAGravityResize;
    knobLayer.frame = CGRectMake(center.x - innerSize * 0.5, center.y - innerSize * 0.5, innerSize, innerSize);
    knobLayer.opacity = opacity;

    if (bgLayer.superlayer != _view.layer) {
        [_view.layer addSublayer:bgLayer];
    }
    if (knobLayer.superlayer != _view.layer) {
        [_view.layer addSublayer:knobLayer];
    }
}

- (void) updateControls {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];

    if (_level == OnScreenControlsLevelOff || _view == nil || CGRectIsEmpty(_controlArea)) {
        [self hideAllControls];
        [CATransaction commit];
        return;
    }

    if (_layout == nil) {
        _layout = [[VirtualGamepadLayoutStore sharedStore] loadLayout];
    }
    VirtualGamepadProfile *profile = [_layout profileForOrientation:_activeOrientation];

    [self applyButtonLayer:_aButton elementKey:kVirtualGamepadElementA profile:profile pressed:(_aTouch != nil)];
    [self applyButtonLayer:_bButton elementKey:kVirtualGamepadElementB profile:profile pressed:(_bTouch != nil)];
    [self applyButtonLayer:_xButton elementKey:kVirtualGamepadElementX profile:profile pressed:(_xTouch != nil)];
    [self applyButtonLayer:_yButton elementKey:kVirtualGamepadElementY profile:profile pressed:(_yTouch != nil)];

    [self applyDpadWithProfile:profile];

    [self applyButtonLayer:_startButton elementKey:kVirtualGamepadElementStart profile:profile pressed:(_startTouch != nil)];
    [self applyButtonLayer:_selectButton elementKey:kVirtualGamepadElementSelect profile:profile pressed:(_selectTouch != nil)];
    [self applyButtonLayer:_guideButton elementKey:kVirtualGamepadElementGuide profile:profile pressed:(_guideTouch != nil)];

    [self applyButtonLayer:_l1Button elementKey:kVirtualGamepadElementL1 profile:profile pressed:(_l1Touch != nil)];
    [self applyButtonLayer:_r1Button elementKey:kVirtualGamepadElementR1 profile:profile pressed:(_r1Touch != nil)];
    [self applyButtonLayer:_l2Button elementKey:kVirtualGamepadElementL2 profile:profile pressed:(_l2Touch != nil)];
    [self applyButtonLayer:_r2Button elementKey:kVirtualGamepadElementR2 profile:profile pressed:(_r2Touch != nil)];

    [self applyButtonLayer:_l3Button elementKey:kVirtualGamepadElementL3 profile:profile pressed:(l3Set || _l3Touch != nil)];
    [self applyButtonLayer:_r3Button elementKey:kVirtualGamepadElementR3 profile:profile pressed:(r3Set || _r3Touch != nil)];

    [self applyStickWithKey:kVirtualGamepadElementLS
                    bgLayer:_leftStickBackground
                  knobLayer:_leftStick
                      state:[self leftStickVisualState]
                  centerOut:&_lsCenter
               outerSizeOut:&_lsOuterSize
               innerSizeOut:&_lsInnerSize
                    profile:profile];

    [self applyStickWithKey:kVirtualGamepadElementRS
                    bgLayer:_rightStickBackground
                  knobLayer:_rightStick
                      state:[self rightStickVisualState]
                  centerOut:&_rsCenter
               outerSizeOut:&_rsOuterSize
               innerSizeOut:&_rsInnerSize
                    profile:profile];

    [self applyMacrosWithProfile:profile];

    [CATransaction commit];
}

- (void)applyMacrosWithProfile:(VirtualGamepadProfile *)profile {
    [self hideAllMacroLayers];
    if (profile == nil || profile.macros.count == 0 || _view == nil || CGRectIsEmpty(_controlArea)) {
        return;
    }
    CGFloat screenScale = _view.window.screen.scale;
    if (screenScale <= 0.0) {
        screenScale = UIScreen.mainScreen.scale;
    }
    if (screenScale <= 0.0) {
        screenScale = 2.0;
    }

    for (VirtualGamepadMacroButton *macro in profile.macros) {
        if (!macro.visible) {
            continue;
        }
        CGRect frame = [VirtualGamepadLayout frameForMacro:macro inSafeBounds:_controlArea];
        if (CGRectIsEmpty(frame)) {
            continue;
        }
        float opacity = (float)[macro effectiveOpacityWithGlobalOpacity:profile.globalOpacity];
        SLMacroButtonLayer *layer = [SLMacroButtonLayer layer];
        [layer configureWithMacro:macro frame:frame opacity:opacity scale:screenScale];
        layer.runningSequence = [_macroEngine isMacroRunning:macro.macroId];
        [_view.layer addSublayer:layer];
        [_macroLayers addObject:layer];
        _macroLayersById[macro.macroId] = layer;
        _visibleMacrosById[macro.macroId] = macro;
    }
    [self updateMacroVisualStates];
}

- (void)updateMacroVisualStates {
    NSMutableSet<NSString *> *pressedMacroIds = [NSMutableSet set];
    for (UITouch *touch in _macroTouches.keyEnumerator) {
        NSString *macroId = [_macroTouches objectForKey:touch];
        if (macroId.length > 0) {
            [pressedMacroIds addObject:macroId];
        }
    }
    for (SLMacroButtonLayer *layer in _macroLayers) {
        layer.pressedState = [pressedMacroIds containsObject:layer.macroId];
        layer.runningSequence = [_macroEngine isMacroRunning:layer.macroId];
    }
}

- (CGRect)dpadBoundingFrame {
    return UnscaledLayerFrame(_dpadLayer);
}

- (SLDpadDirectionMask)dpadDirectionMaskForPoint:(CGPoint)point {
    CGRect dpadFrame = UnscaledLayerFrame(_dpadLayer);
    if (CGRectIsEmpty(dpadFrame)) {
        return SLDpadDirectionNone;
    }
    CGFloat relX = (point.x - CGRectGetMinX(dpadFrame)) / dpadFrame.size.width;
    CGFloat relY = (point.y - CGRectGetMinY(dpadFrame)) / dpadFrame.size.height;
    SLDpadDirectionMask mask = SLDpadDirectionNone;
    if (relX < 0.33) {
        mask |= SLDpadDirectionLeft;
    }
    if (relX > 0.66) {
        mask |= SLDpadDirectionRight;
    }
    if (relY < 0.33) {
        mask |= SLDpadDirectionUp;
    }
    if (relY > 0.66) {
        mask |= SLDpadDirectionDown;
    }
    return mask;
}

- (uint32_t)buttonFlagsForDpadMask:(SLDpadDirectionMask)mask {
    uint32_t flags = 0;
    if ((mask & SLDpadDirectionUp) != 0) flags |= SLGamepadButtonUp;
    if ((mask & SLDpadDirectionDown) != 0) flags |= SLGamepadButtonDown;
    if ((mask & SLDpadDirectionLeft) != 0) flags |= SLGamepadButtonLeft;
    if ((mask & SLDpadDirectionRight) != 0) flags |= SLGamepadButtonRight;
    return flags;
}

- (CGRect)frameForElementKey:(NSString *)key {
    if ([key isEqualToString:kVirtualGamepadElementDpad]) return [self dpadBoundingFrame];
    if ([key isEqualToString:kVirtualGamepadElementA]) return _aButton.superlayer ? _aButton.frame : CGRectZero;
    if ([key isEqualToString:kVirtualGamepadElementB]) return _bButton.superlayer ? _bButton.frame : CGRectZero;
    if ([key isEqualToString:kVirtualGamepadElementX]) return _xButton.superlayer ? _xButton.frame : CGRectZero;
    if ([key isEqualToString:kVirtualGamepadElementY]) return _yButton.superlayer ? _yButton.frame : CGRectZero;
    if ([key isEqualToString:kVirtualGamepadElementLS]) return _leftStickBackground.superlayer ? _leftStickBackground.frame : CGRectZero;
    if ([key isEqualToString:kVirtualGamepadElementRS]) return _rightStickBackground.superlayer ? _rightStickBackground.frame : CGRectZero;
    if ([key isEqualToString:kVirtualGamepadElementL1]) return _l1Button.superlayer ? _l1Button.frame : CGRectZero;
    if ([key isEqualToString:kVirtualGamepadElementR1]) return _r1Button.superlayer ? _r1Button.frame : CGRectZero;
    if ([key isEqualToString:kVirtualGamepadElementL2]) return _l2Button.superlayer ? _l2Button.frame : CGRectZero;
    if ([key isEqualToString:kVirtualGamepadElementR2]) return _r2Button.superlayer ? _r2Button.frame : CGRectZero;
    if ([key isEqualToString:kVirtualGamepadElementL3]) return _l3Button.superlayer ? _l3Button.frame : CGRectZero;
    if ([key isEqualToString:kVirtualGamepadElementR3]) return _r3Button.superlayer ? _r3Button.frame : CGRectZero;
    if ([key isEqualToString:kVirtualGamepadElementStart]) return _startButton.superlayer ? _startButton.frame : CGRectZero;
    if ([key isEqualToString:kVirtualGamepadElementSelect]) return _selectButton.superlayer ? _selectButton.frame : CGRectZero;
    if ([key isEqualToString:kVirtualGamepadElementGuide]) return _guideButton.superlayer ? _guideButton.frame : CGRectZero;
    return CGRectZero;
}

- (BOOL)isElementVisibleForKey:(NSString *)key {
    return !CGRectIsEmpty([self frameForElementKey:key]);
}

- (CGRect)frameForMacroId:(NSString *)macroId {
    if (macroId.length == 0) return CGRectZero;
    SLMacroButtonLayer *layer = _macroLayersById[macroId];
    return UnscaledLayerFrame(layer);
}

- (BOOL)isMacroVisibleForId:(NSString *)macroId {
    return !CGRectIsEmpty([self frameForMacroId:macroId]);
}

- (nullable SLMacroButtonLayer *)hitTestMacroLayerAtPoint:(CGPoint)point padding:(CGFloat)padding {
    for (NSInteger i = (NSInteger)_macroLayers.count - 1; i >= 0; i--) {
        SLMacroButtonLayer *layer = _macroLayers[i];
        if ([self hitTestLayer:layer atPoint:point padding:padding]) {
            return layer;
        }
    }
    return nil;
}

#pragma mark - Hit-Testing & Stick Math

- (BOOL)hitTestLayer:(CALayer *)layer atPoint:(CGPoint)point padding:(CGFloat)padding {
    CGRect frame = UnscaledLayerFrame(layer);
    if (CGRectIsEmpty(frame)) {
        return NO;
    }
    CGRect hitFrame = CGRectInset(frame, -padding, -padding);
    return CGRectContainsPoint(hitFrame, point);
}

- (CGRect)stickHitFrameForBackground:(CALayer *)bgLayer knob:(CALayer *)knobLayer {
    CGRect frame = UnscaledLayerFrame(bgLayer);
    if (CGRectIsEmpty(frame)) {
        frame = UnscaledLayerFrame(knobLayer);
    }
    return frame;
}

- (BOOL)hitTestLeftStickAtPoint:(CGPoint)point padding:(CGFloat)padding {
    CGRect leftFrame = [self stickHitFrameForBackground:_leftStickBackground knob:_leftStick];
    if (CGRectIsEmpty(leftFrame)) {
        return NO;
    }
    CGRect expanded = CGRectInset(leftFrame, -padding, -padding);
    if (!CGRectContainsPoint(expanded, point)) {
        return NO;
    }
    CGRect rightFrame = [self stickHitFrameForBackground:_rightStickBackground knob:_rightStick];
    if (!CGRectIsEmpty(rightFrame)) {
        CGRect rightExpanded = CGRectInset(rightFrame, -padding, -padding);
        if (CGRectContainsPoint(rightExpanded, point)) {
            CGFloat leftDist = hypot(point.x - _lsCenter.x, point.y - _lsCenter.y);
            CGFloat rightDist = hypot(point.x - _rsCenter.x, point.y - _rsCenter.y);
            return leftDist <= rightDist;
        }
    }
    return YES;
}

- (BOOL)hitTestRightStickAtPoint:(CGPoint)point padding:(CGFloat)padding {
    CGRect rightFrame = [self stickHitFrameForBackground:_rightStickBackground knob:_rightStick];
    if (CGRectIsEmpty(rightFrame)) {
        return NO;
    }
    CGRect expanded = CGRectInset(rightFrame, -padding, -padding);
    if (!CGRectContainsPoint(expanded, point)) {
        return NO;
    }
    CGRect leftFrame = [self stickHitFrameForBackground:_leftStickBackground knob:_leftStick];
    if (!CGRectIsEmpty(leftFrame)) {
        CGRect leftExpanded = CGRectInset(leftFrame, -padding, -padding);
        if (CGRectContainsPoint(leftExpanded, point)) {
            CGFloat leftDist = hypot(point.x - _lsCenter.x, point.y - _lsCenter.y);
            CGFloat rightDist = hypot(point.x - _rsCenter.x, point.y - _rsCenter.y);
            return rightDist < leftDist;
        }
    }
    return YES;
}

- (BOOL)hitTestLeftStickAtPoint:(CGPoint)point {
    return [self hitTestLeftStickAtPoint:point padding:kDeadZonePadding];
}

- (BOOL)hitTestRightStickAtPoint:(CGPoint)point {
    return [self hitTestRightStickAtPoint:point padding:kDeadZonePadding];
}

- (BOOL)updateLeftStickForPoint:(CGPoint)touchLocation {
    CGFloat halfOuter = _lsOuterSize * 0.5;
    if (halfOuter <= 0.0) {
        return NO;
    }
    CGFloat xLoc = MIN(MAX(touchLocation.x, _lsCenter.x - halfOuter), _lsCenter.x + halfOuter);
    CGFloat yLoc = MIN(MAX(touchLocation.y, _lsCenter.y - halfOuter), _lsCenter.y + halfOuter);

    // Keep visual cap cleanly inside the circular outer base ring at 100% deflection
    CGFloat dx = touchLocation.x - _lsCenter.x;
    CGFloat dy = touchLocation.y - _lsCenter.y;
    CGFloat dist = hypot(dx, dy);
    CGFloat maxVisualTravel = [SLVirtualGamepadArt analogStickMaxVisualTravelForOuterSize:_lsOuterSize];
    CGFloat visX = _lsCenter.x;
    CGFloat visY = _lsCenter.y;
    if (dist > 0.001 && maxVisualTravel > 0.0) {
        CGFloat visualDist = MIN(dist / halfOuter, 1.0) * maxVisualTravel;
        visX = _lsCenter.x + (dx / dist) * visualDist;
        visY = _lsCenter.y + (dy / dist) * visualDist;
    }

    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _leftStick.frame = CGRectMake(visX - _lsInnerSize * 0.5, visY - _lsInnerSize * 0.5, _lsInnerSize, _lsInnerSize);
    [CATransaction commit];

    float xStickVal = (float)((xLoc - _lsCenter.x) / halfOuter);
    float yStickVal = (float)((yLoc - _lsCenter.y) / halfOuter);

    if (fabsf(xStickVal) < kStickDeadZone) xStickVal = 0;
    if (fabsf(yStickVal) < kStickDeadZone) yStickVal = 0;

    [_controllerSupport updateLeftStick:_controller x:0x7FFE * xStickVal y:0x7FFE * -yStickVal];
    return YES;
}

- (BOOL)updateRightStickForPoint:(CGPoint)touchLocation {
    CGFloat halfOuter = _rsOuterSize * 0.5;
    if (halfOuter <= 0.0) {
        return NO;
    }
    CGFloat xLoc = MIN(MAX(touchLocation.x, _rsCenter.x - halfOuter), _rsCenter.x + halfOuter);
    CGFloat yLoc = MIN(MAX(touchLocation.y, _rsCenter.y - halfOuter), _rsCenter.y + halfOuter);

    // Keep visual cap cleanly inside the circular outer base ring at 100% deflection
    CGFloat dx = touchLocation.x - _rsCenter.x;
    CGFloat dy = touchLocation.y - _rsCenter.y;
    CGFloat dist = hypot(dx, dy);
    CGFloat maxVisualTravel = [SLVirtualGamepadArt analogStickMaxVisualTravelForOuterSize:_rsOuterSize];
    CGFloat visX = _rsCenter.x;
    CGFloat visY = _rsCenter.y;
    if (dist > 0.001 && maxVisualTravel > 0.0) {
        CGFloat visualDist = MIN(dist / halfOuter, 1.0) * maxVisualTravel;
        visX = _rsCenter.x + (dx / dist) * visualDist;
        visY = _rsCenter.y + (dy / dist) * visualDist;
    }

    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _rightStick.frame = CGRectMake(visX - _rsInnerSize * 0.5, visY - _rsInnerSize * 0.5, _rsInnerSize, _rsInnerSize);
    [CATransaction commit];

    float xStickVal = (float)((xLoc - _rsCenter.x) / halfOuter);
    float yStickVal = (float)((yLoc - _rsCenter.y) / halfOuter);

    if (fabsf(xStickVal) < kStickDeadZone) xStickVal = 0;
    if (fabsf(yStickVal) < kStickDeadZone) yStickVal = 0;

    [_controllerSupport updateRightStick:_controller x:0x7FFE * xStickVal y:0x7FFE * -yStickVal];
    return YES;
}

- (BOOL)ownsTouch:(UITouch *)touch {
    if (touch == nil) {
        return NO;
    }
    return touch == _aTouch ||
        touch == _bTouch ||
        touch == _xTouch ||
        touch == _yTouch ||
        touch == _dpadTouch ||
        touch == _lsTouch ||
        touch == _rsTouch ||
        touch == _startTouch ||
        touch == _selectTouch ||
        touch == _guideTouch ||
        touch == _r1Touch ||
        touch == _r2Touch ||
        touch == _r3Touch ||
        touch == _l1Touch ||
        touch == _l2Touch ||
        touch == _l3Touch ||
        [_macroTouches objectForKey:touch] != nil ||
        [_deadTouches containsObject:touch];
}

- (BOOL)hasActiveInteractiveTouches {
    return _aTouch != nil ||
        _bTouch != nil ||
        _xTouch != nil ||
        _yTouch != nil ||
        _dpadTouch != nil ||
        _lsTouch != nil ||
        _rsTouch != nil ||
        _startTouch != nil ||
        _selectTouch != nil ||
        _guideTouch != nil ||
        _r1Touch != nil ||
        _r2Touch != nil ||
        _r3Touch != nil ||
        _l1Touch != nil ||
        _l2Touch != nil ||
        _l3Touch != nil ||
        _macroTouches.count > 0;
}

- (BOOL)hasActiveTouches {
    return [self hasActiveInteractiveTouches] || _deadTouches.count > 0;
}

- (BOOL)isControlsSurfaceInteractive {
    if (!_visible || _level == OnScreenControlsLevelOff || _view == nil) {
        return NO;
    }
    if (_view.hidden || !_view.userInteractionEnabled || _view.alpha < 0.01) {
        return NO;
    }
    return YES;
}

- (BOOL)isPointOnInteractiveControl:(CGPoint)point {
    if (![self isControlsSurfaceInteractive]) {
        return NO;
    }
    if ([self hitTestMacroLayerAtPoint:point padding:kDeadZonePadding] != nil) {
        return YES;
    }
    CALayer *buttonLayers[] = {
        _aButton, _bButton, _xButton, _yButton,
        _dpadLayer,
        _startButton, _selectButton, _guideButton,
        _l1Button, _r1Button, _l2Button, _r2Button,
        _l3Button, _r3Button
    };
    for (NSUInteger i = 0; i < sizeof(buttonLayers) / sizeof(*buttonLayers); i++) {
        if ([self hitTestLayer:buttonLayers[i] atPoint:point padding:kDeadZonePadding]) {
            return YES;
        }
    }
    return [self hitTestLeftStickAtPoint:point] || [self hitTestRightStickAtPoint:point];
}

- (BOOL)isTouchOnInteractiveControl:(UITouch *)touch {
    if (touch == nil || _view == nil) {
        return NO;
    }
    if ([self ownsTouch:touch] && ![_deadTouches containsObject:touch]) {
        return YES;
    }
    if (![self isControlsSurfaceInteractive]) {
        return NO;
    }
    CGPoint location = [touch locationInView:_view];
    return [self isPointOnInteractiveControl:location];
}

- (BOOL)isPointInDeadZone:(CGPoint)point {
    if (![self isControlsSurfaceInteractive]) {
        return NO;
    }
    // Evaluate localized deadzones strictly from currently mounted (visible) controls.
    // Hidden controls have superlayer == nil and frame == CGRectZero, so they never contribute.
    if ([self hitTestMacroLayerAtPoint:point padding:kDeadZonePadding] != nil) {
        return YES;
    }
    CALayer *buttonLayers[] = {
        _aButton, _bButton, _xButton, _yButton,
        _dpadLayer,
        _startButton, _selectButton, _guideButton,
        _l1Button, _r1Button, _l2Button, _r2Button,
        _l3Button, _r3Button
    };
    for (NSUInteger i = 0; i < sizeof(buttonLayers) / sizeof(*buttonLayers); i++) {
        if ([self hitTestLayer:buttonLayers[i] atPoint:point padding:kDeadZonePadding]) {
            return YES;
        }
    }
    if (_leftStickBackground.superlayer != nil && !CGRectIsEmpty(_leftStickBackground.frame) &&
        CGRectContainsPoint(CGRectInset(_leftStickBackground.frame, -kDeadZonePadding, -kDeadZonePadding), point)) {
        return YES;
    }
    if (_rightStickBackground.superlayer != nil && !CGRectIsEmpty(_rightStickBackground.frame) &&
        CGRectContainsPoint(CGRectInset(_rightStickBackground.frame, -kDeadZonePadding, -kDeadZonePadding), point)) {
        return YES;
    }
    return NO;
}

- (BOOL)shouldClaimPoint:(CGPoint)point {
    if (![self isControlsSurfaceInteractive]) {
        return NO;
    }
    if ([self isPointOnInteractiveControl:point]) {
        return YES;
    }
    return [self isPointInDeadZone:point];
}

- (BOOL)shouldClaimTouch:(UITouch *)touch {
    if (touch == nil || _view == nil) {
        return NO;
    }
    if ([self ownsTouch:touch]) {
        return YES;
    }
    if (![self isControlsSurfaceInteractive]) {
        return NO;
    }
    CGPoint location = [touch locationInView:_view];
    return [self shouldClaimPoint:location];
}

#pragma mark - Touch Handling

- (BOOL) handleTouchMovedEvent:(NSSet *)touches {
    BOOL stickUpdated = NO;
    BOOL dpadUpdated = NO;
    BOOL buttonTouch = NO;

    [_macroEngine beginBatchUpdates];
    for (UITouch* touch in touches) {
        CGPoint touchLocation = [touch locationInView:_view];
        if (touch == _lsTouch) {
            if ([self updateLeftStickForPoint:touchLocation]) {
                stickUpdated = YES;
            } else {
                buttonTouch = YES;
            }
        } else if (touch == _rsTouch) {
            if ([self updateRightStickForPoint:touchLocation]) {
                stickUpdated = YES;
            } else {
                buttonTouch = YES;
            }
        } else if (touch == _dpadTouch) {
            SLDpadDirectionMask newMask = [self dpadDirectionMaskForPoint:touchLocation];
            if (newMask != _dpadDirectionMask) {
                [_macroEngine clearNativeButtonFlags:SLGamepadButtonUp | SLGamepadButtonDown | SLGamepadButtonLeft | SLGamepadButtonRight];
                uint32_t flags = [self buttonFlagsForDpadMask:newMask];
                if (flags != 0) {
                    [_macroEngine setNativeButtonFlags:flags];
                }
                _dpadDirectionMask = newMask;
                [self updateDpadVisual];
            }
            dpadUpdated = YES;
            buttonTouch = YES;
        } else if (touch == _aTouch || touch == _bTouch || touch == _xTouch || touch == _yTouch ||
                   touch == _startTouch || touch == _selectTouch || touch == _guideTouch ||
                   touch == _l1Touch || touch == _r1Touch || touch == _l2Touch || touch == _r2Touch ||
                   touch == _l3Touch || touch == _r3Touch ||
                   [_macroTouches objectForKey:touch] != nil) {
            buttonTouch = YES;
        }
        if ([_deadTouches containsObject:touch]) {
            buttonTouch = YES;
        }
    }
    [_macroEngine endBatchUpdates];
    if (stickUpdated) {
        [_controllerSupport updateFinished:_controller];
    }
    return stickUpdated || dpadUpdated || buttonTouch;
}

- (BOOL)isMacroIdCurrentlyPressedByAnyTouch:(NSString *)macroId {
    for (UITouch *t in _macroTouches.keyEnumerator) {
        if ([[_macroTouches objectForKey:t] isEqualToString:macroId]) {
            return YES;
        }
    }
    return NO;
}

- (BOOL)isControlTargetOccupied:(SLControlHitTarget)target macroLayer:(nullable SLMacroButtonLayer *)macroLayer {
    switch (target) {
        case SLControlHitMacro:
            return macroLayer == nil || [self isMacroIdCurrentlyPressedByAnyTouch:macroLayer.macroId];
        case SLControlHitA: return _aTouch != nil;
        case SLControlHitB: return _bTouch != nil;
        case SLControlHitX: return _xTouch != nil;
        case SLControlHitY: return _yTouch != nil;
        case SLControlHitDpad: return _dpadTouch != nil;
        case SLControlHitStart: return _startTouch != nil;
        case SLControlHitSelect: return _selectTouch != nil;
        case SLControlHitGuide: return _guideTouch != nil;
        case SLControlHitL1: return _l1Touch != nil;
        case SLControlHitR1: return _r1Touch != nil;
        case SLControlHitL2: return _l2Touch != nil;
        case SLControlHitR2: return _r2Touch != nil;
        case SLControlHitL3: return _l3Touch != nil;
        case SLControlHitR3: return _r3Touch != nil;
        case SLControlHitLeftStick: return _lsTouch != nil;
        case SLControlHitRightStick: return _rsTouch != nil;
        case SLControlHitNone: return YES;
    }
    return YES;
}

- (SLControlHitTarget)exactControlTargetAtPoint:(CGPoint)point
                                  macroLayerOut:(SLMacroButtonLayer * _Nullable * _Nullable)macroLayerOut {
    if (macroLayerOut != NULL) {
        *macroLayerOut = nil;
    }
    SLMacroButtonLayer *hitMacroLayer = [self hitTestMacroLayerAtPoint:point padding:0];
    if (hitMacroLayer != nil) {
        if (macroLayerOut != NULL) {
            *macroLayerOut = hitMacroLayer;
        }
        return SLControlHitMacro;
    }
    if ([self hitTestLayer:_aButton atPoint:point padding:0]) return SLControlHitA;
    if ([self hitTestLayer:_bButton atPoint:point padding:0]) return SLControlHitB;
    if ([self hitTestLayer:_xButton atPoint:point padding:0]) return SLControlHitX;
    if ([self hitTestLayer:_yButton atPoint:point padding:0]) return SLControlHitY;
    if ([self hitTestLayer:_dpadLayer atPoint:point padding:0]) return SLControlHitDpad;
    if ([self hitTestLayer:_startButton atPoint:point padding:0]) return SLControlHitStart;
    if ([self hitTestLayer:_selectButton atPoint:point padding:0]) return SLControlHitSelect;
    if ([self hitTestLayer:_guideButton atPoint:point padding:0]) return SLControlHitGuide;
    if ([self hitTestLayer:_l1Button atPoint:point padding:0]) return SLControlHitL1;
    if ([self hitTestLayer:_r1Button atPoint:point padding:0]) return SLControlHitR1;
    if ([self hitTestLayer:_l2Button atPoint:point padding:0]) return SLControlHitL2;
    if ([self hitTestLayer:_r2Button atPoint:point padding:0]) return SLControlHitR2;
    if ([self hitTestLayer:_l3Button atPoint:point padding:0]) return SLControlHitL3;
    if ([self hitTestLayer:_r3Button atPoint:point padding:0]) return SLControlHitR3;
    if ([self hitTestLeftStickAtPoint:point padding:0]) return SLControlHitLeftStick;
    if ([self hitTestRightStickAtPoint:point padding:0]) return SLControlHitRightStick;
    return SLControlHitNone;
}

- (SLControlHitTarget)nearestFallbackControlTargetAtPoint:(CGPoint)point
                                            macroLayerOut:(SLMacroButtonLayer * _Nullable * _Nullable)macroLayerOut {
    if (macroLayerOut != NULL) {
        *macroLayerOut = nil;
    }

    __block SLControlHitTarget bestTarget = SLControlHitNone;
    __block SLMacroButtonLayer *bestMacro = nil;
    __block CGFloat bestEdgeDist = CGFLOAT_MAX;
    __block CGFloat bestCenterDist = CGFLOAT_MAX;
    __block BOOL bestOccupied = YES;

    void (^considerCandidate)(SLControlHitTarget, SLMacroButtonLayer * _Nullable, CGRect) =
        ^(SLControlHitTarget target, SLMacroButtonLayer * _Nullable macroLayer, CGRect rect) {
            if (CGRectIsEmpty(rect)) {
                return;
            }
            if (!CGRectContainsPoint(CGRectInset(rect, -kDeadZonePadding, -kDeadZonePadding), point)) {
                return;
            }
            CGFloat edgeDist = DistanceFromPointToRect(point, rect);
            CGFloat centerDist = hypot(point.x - CGRectGetMidX(rect), point.y - CGRectGetMidY(rect));
            BOOL occupied = [self isControlTargetOccupied:target macroLayer:macroLayer];

            BOOL better = NO;
            if (edgeDist + 1e-3 < bestEdgeDist) {
                better = YES;
            } else if (fabs(edgeDist - bestEdgeDist) <= 1e-3) {
                if (centerDist + 1e-3 < bestCenterDist) {
                    better = YES;
                } else if (fabs(centerDist - bestCenterDist) <= 1e-3 && !occupied && bestOccupied) {
                    better = YES;
                }
            }
            if (better) {
                bestTarget = target;
                bestMacro = macroLayer;
                bestEdgeDist = edgeDist;
                bestCenterDist = centerDist;
                bestOccupied = occupied;
            }
        };

    // Visible macro buttons (top-most first so exact ties respect z-order)
    for (NSInteger i = (NSInteger)_macroLayers.count - 1; i >= 0; i--) {
        SLMacroButtonLayer *layer = _macroLayers[i];
        considerCandidate(SLControlHitMacro, layer, UnscaledLayerFrame(layer));
    }

    // Visible native discrete buttons & unified D-pad
    considerCandidate(SLControlHitA, nil, UnscaledLayerFrame(_aButton));
    considerCandidate(SLControlHitB, nil, UnscaledLayerFrame(_bButton));
    considerCandidate(SLControlHitX, nil, UnscaledLayerFrame(_xButton));
    considerCandidate(SLControlHitY, nil, UnscaledLayerFrame(_yButton));
    considerCandidate(SLControlHitDpad, nil, UnscaledLayerFrame(_dpadLayer));
    considerCandidate(SLControlHitStart, nil, UnscaledLayerFrame(_startButton));
    considerCandidate(SLControlHitSelect, nil, UnscaledLayerFrame(_selectButton));
    considerCandidate(SLControlHitGuide, nil, UnscaledLayerFrame(_guideButton));
    considerCandidate(SLControlHitL1, nil, UnscaledLayerFrame(_l1Button));
    considerCandidate(SLControlHitR1, nil, UnscaledLayerFrame(_r1Button));
    considerCandidate(SLControlHitL2, nil, UnscaledLayerFrame(_l2Button));
    considerCandidate(SLControlHitR2, nil, UnscaledLayerFrame(_r2Button));
    considerCandidate(SLControlHitL3, nil, UnscaledLayerFrame(_l3Button));
    considerCandidate(SLControlHitR3, nil, UnscaledLayerFrame(_r3Button));

    // Visible analog sticks (preserve stick dead-zone forgiveness while letting closer buttons win)
    considerCandidate(SLControlHitLeftStick, nil, [self stickHitFrameForBackground:_leftStickBackground knob:_leftStick]);
    considerCandidate(SLControlHitRightStick, nil, [self stickHitFrameForBackground:_rightStickBackground knob:_rightStick]);

    if (macroLayerOut != NULL) {
        *macroLayerOut = bestMacro;
    }
    return bestTarget;
}

- (void)activateControlTarget:(SLControlHitTarget)target
                   macroLayer:(nullable SLMacroButtonLayer *)macroLayer
                     forTouch:(UITouch *)touch
                      atPoint:(CGPoint)touchLocation
                 stickUpdated:(BOOL *)stickUpdated
            macroStateChanged:(BOOL *)macroStateChanged {
    switch (target) {
        case SLControlHitMacro: {
            VirtualGamepadMacroButton *macro = macroLayer != nil ? _visibleMacrosById[macroLayer.macroId] : nil;
            if (macro != nil && ![self isMacroIdCurrentlyPressedByAnyTouch:macro.macroId]) {
                [_macroTouches setObject:macro.macroId forKey:touch];
                [_macroEngine pressMacro:macro];
                *macroStateChanged = YES;
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        }
        case SLControlHitA:
            if (_aTouch == nil) {
                [_macroEngine setNativeButtonFlags:SLGamepadButtonA];
                _aTouch = touch;
                [self updateButtonVisual:_aButton elementKey:kVirtualGamepadElementA pressed:YES];
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitB:
            if (_bTouch == nil) {
                [_macroEngine setNativeButtonFlags:SLGamepadButtonB];
                _bTouch = touch;
                [self updateButtonVisual:_bButton elementKey:kVirtualGamepadElementB pressed:YES];
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitX:
            if (_xTouch == nil) {
                [_macroEngine setNativeButtonFlags:SLGamepadButtonX];
                _xTouch = touch;
                [self updateButtonVisual:_xButton elementKey:kVirtualGamepadElementX pressed:YES];
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitY:
            if (_yTouch == nil) {
                [_macroEngine setNativeButtonFlags:SLGamepadButtonY];
                _yTouch = touch;
                [self updateButtonVisual:_yButton elementKey:kVirtualGamepadElementY pressed:YES];
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitDpad:
            if (_dpadTouch == nil) {
                SLDpadDirectionMask mask = [self dpadDirectionMaskForPoint:touchLocation];
                uint32_t flags = [self buttonFlagsForDpadMask:mask];
                if (flags != 0) {
                    [_macroEngine setNativeButtonFlags:flags];
                }
                _dpadTouch = touch;
                _dpadDirectionMask = mask;
                [self updateDpadVisual];
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitStart:
            if (_startTouch == nil) {
                [_macroEngine setNativeButtonFlags:SLGamepadButtonPlay];
                _startTouch = touch;
                [self updateButtonVisual:_startButton elementKey:kVirtualGamepadElementStart pressed:YES];
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitSelect:
            if (_selectTouch == nil) {
                [_macroEngine setNativeButtonFlags:SLGamepadButtonBack];
                _selectTouch = touch;
                [self updateButtonVisual:_selectButton elementKey:kVirtualGamepadElementSelect pressed:YES];
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitGuide:
            if (_guideTouch == nil) {
                [_macroEngine setNativeButtonFlags:SLGamepadButtonSpecial];
                _guideTouch = touch;
                [self updateButtonVisual:_guideButton elementKey:kVirtualGamepadElementGuide pressed:YES];
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitL1:
            if (_l1Touch == nil) {
                [_macroEngine setNativeButtonFlags:SLGamepadButtonLB];
                _l1Touch = touch;
                [self updateButtonVisual:_l1Button elementKey:kVirtualGamepadElementL1 pressed:YES];
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitR1:
            if (_r1Touch == nil) {
                [_macroEngine setNativeButtonFlags:SLGamepadButtonRB];
                _r1Touch = touch;
                [self updateButtonVisual:_r1Button elementKey:kVirtualGamepadElementR1 pressed:YES];
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitL2:
            if (_l2Touch == nil) {
                [_macroEngine setNativeLeftTrigger:0xFF];
                _l2Touch = touch;
                [self updateButtonVisual:_l2Button elementKey:kVirtualGamepadElementL2 pressed:YES];
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitR2:
            if (_r2Touch == nil) {
                [_macroEngine setNativeRightTrigger:0xFF];
                _r2Touch = touch;
                [self updateButtonVisual:_r2Button elementKey:kVirtualGamepadElementR2 pressed:YES];
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitL3:
            if (_l3Touch == nil) {
                if (l3Set) {
                    [_macroEngine clearNativeButtonFlags:SLGamepadButtonLSClick];
                } else {
                    [_macroEngine setNativeButtonFlags:SLGamepadButtonLSClick];
                }
                l3Set = !l3Set;
                _l3Touch = touch;
                [self updateButtonVisual:_l3Button elementKey:kVirtualGamepadElementL3 pressed:YES];
                [self updateLeftStickVisual];
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitR3:
            if (_r3Touch == nil) {
                if (r3Set) {
                    [_macroEngine clearNativeButtonFlags:SLGamepadButtonRSClick];
                } else {
                    [_macroEngine setNativeButtonFlags:SLGamepadButtonRSClick];
                }
                r3Set = !r3Set;
                _r3Touch = touch;
                [self updateButtonVisual:_r3Button elementKey:kVirtualGamepadElementR3 pressed:YES];
                [self updateRightStickVisual];
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitLeftStick:
            if (_lsTouch == nil) {
                _lsDoubleClickActive = NO;
                if (l3TouchStart != nil) {
                    double l3TouchTime = [l3TouchStart timeIntervalSinceNow] * -1000.0;
                    if (l3TouchTime < kStickClickRateMs) {
                        [_macroEngine setNativeButtonFlags:SLGamepadButtonLSClick];
                        _lsDoubleClickActive = YES;
                    }
                }
                _lsTouch = touch;
                [self updateLeftStickVisual];
                if ([self updateLeftStickForPoint:touchLocation]) {
                    *stickUpdated = YES;
                }
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitRightStick:
            if (_rsTouch == nil) {
                _rsDoubleClickActive = NO;
                if (r3TouchStart != nil) {
                    double r3TouchTime = [r3TouchStart timeIntervalSinceNow] * -1000.0;
                    if (r3TouchTime < kStickClickRateMs) {
                        [_macroEngine setNativeButtonFlags:SLGamepadButtonRSClick];
                        _rsDoubleClickActive = YES;
                    }
                }
                _rsTouch = touch;
                [self updateRightStickVisual];
                if ([self updateRightStickForPoint:touchLocation]) {
                    *stickUpdated = YES;
                }
            } else {
                [_deadTouches addObject:touch];
            }
            break;
        case SLControlHitNone:
            break;
    }
}

- (BOOL)handleTouchDownEvent:(NSSet *)touches {
    BOOL stickUpdated = NO;
    BOOL anyHandled = NO;
    BOOL macroStateChanged = NO;

    [_macroEngine beginBatchUpdates];
    for (UITouch* touch in touches) {
        BOOL touchHandled = NO;
        CGPoint touchLocation = [touch locationInView:_view];

        // 1) Exact padding=0 hit-test first so overlapping buttons & sticks keep exact priority.
        SLMacroButtonLayer *hitMacroLayer = nil;
        SLControlHitTarget target = [self exactControlTargetAtPoint:touchLocation macroLayerOut:&hitMacroLayer];

        // 2) Nearest-control fallback within kDeadZonePadding so edge taps claimed by shouldClaimPoint:
        //    activate the closest intended button instead of silently dying in _deadTouches.
        if (target == SLControlHitNone) {
            target = [self nearestFallbackControlTargetAtPoint:touchLocation macroLayerOut:&hitMacroLayer];
        }

        if (target != SLControlHitNone) {
            [self activateControlTarget:target
                             macroLayer:hitMacroLayer
                               forTouch:touch
                                atPoint:touchLocation
                           stickUpdated:&stickUpdated
                      macroStateChanged:&macroStateChanged];
            touchHandled = YES;
        }
        if (!touchHandled && ([self isPointInDeadZone:touchLocation] || [self shouldClaimPoint:touchLocation])) {
            [_deadTouches addObject:touch];
            touchHandled = YES;
        }
        if (touchHandled) {
            anyHandled = YES;
        }
    }
    [_macroEngine endBatchUpdates];
    if (stickUpdated) {
        [_controllerSupport updateFinished:_controller];
    }
    if (macroStateChanged) {
        [self updateMacroVisualStates];
    }
    return stickUpdated || anyHandled;
}

- (BOOL)handleTouchCancelledEvent:(NSSet *)touches {
    BOOL hadLeftStick = (_lsTouch != nil && [touches containsObject:_lsTouch]);
    BOOL hadRightStick = (_rsTouch != nil && [touches containsObject:_rsTouch]);
    BOOL macroCancelled = NO;

    [_macroEngine beginBatchUpdates];
    for (UITouch *touch in touches) {
        NSString *macroId = [_macroTouches objectForKey:touch];
        if (macroId != nil) {
            [_macroTouches removeObjectForKey:touch];
            [_macroEngine cancelMacroWithId:macroId];
            macroCancelled = YES;
        }
    }
    [_macroEngine endBatchUpdates];
    if (macroCancelled) {
        [self updateMacroVisualStates];
    }

    BOOL handled = [self handleTouchUpEvent:touches];
    if (hadLeftStick) {
        l3TouchStart = nil;
    }
    if (hadRightStick) {
        r3TouchStart = nil;
    }
    return handled || macroCancelled;
}

- (BOOL)handleTouchUpEvent:(NSSet *)touches {
    BOOL stickUpdated = NO;
    BOOL touched = NO;
    BOOL macroStateChanged = NO;

    [_macroEngine beginBatchUpdates];
    for (UITouch* touch in touches) {
        NSString *macroId = [_macroTouches objectForKey:touch];
        if (macroId != nil) {
            [_macroTouches removeObjectForKey:touch];
            [_macroEngine releaseMacroWithId:macroId];
            macroStateChanged = YES;
            touched = YES;
        } else if (touch == _aTouch) {
            [_macroEngine clearNativeButtonFlags:SLGamepadButtonA];
            _aTouch = nil;
            [self updateButtonVisual:_aButton elementKey:kVirtualGamepadElementA pressed:NO];
            touched = YES;
        } else if (touch == _bTouch) {
            [_macroEngine clearNativeButtonFlags:SLGamepadButtonB];
            _bTouch = nil;
            [self updateButtonVisual:_bButton elementKey:kVirtualGamepadElementB pressed:NO];
            touched = YES;
        } else if (touch == _xTouch) {
            [_macroEngine clearNativeButtonFlags:SLGamepadButtonX];
            _xTouch = nil;
            [self updateButtonVisual:_xButton elementKey:kVirtualGamepadElementX pressed:NO];
            touched = YES;
        } else if (touch == _yTouch) {
            [_macroEngine clearNativeButtonFlags:SLGamepadButtonY];
            _yTouch = nil;
            [self updateButtonVisual:_yButton elementKey:kVirtualGamepadElementY pressed:NO];
            touched = YES;
        } else if (touch == _dpadTouch) {
            [_macroEngine clearNativeButtonFlags:SLGamepadButtonUp | SLGamepadButtonDown | SLGamepadButtonLeft | SLGamepadButtonRight];
            _dpadTouch = nil;
            _dpadDirectionMask = SLDpadDirectionNone;
            [self updateDpadVisual];
            touched = YES;
        } else if (touch == _startTouch) {
            [_macroEngine clearNativeButtonFlags:SLGamepadButtonPlay];
            _startTouch = nil;
            [self updateButtonVisual:_startButton elementKey:kVirtualGamepadElementStart pressed:NO];
            touched = YES;
        } else if (touch == _selectTouch) {
            [_macroEngine clearNativeButtonFlags:SLGamepadButtonBack];
            _selectTouch = nil;
            [self updateButtonVisual:_selectButton elementKey:kVirtualGamepadElementSelect pressed:NO];
            touched = YES;
        } else if (touch == _guideTouch) {
            [_macroEngine clearNativeButtonFlags:SLGamepadButtonSpecial];
            _guideTouch = nil;
            [self updateButtonVisual:_guideButton elementKey:kVirtualGamepadElementGuide pressed:NO];
            touched = YES;
        } else if (touch == _l1Touch) {
            [_macroEngine clearNativeButtonFlags:SLGamepadButtonLB];
            _l1Touch = nil;
            [self updateButtonVisual:_l1Button elementKey:kVirtualGamepadElementL1 pressed:NO];
            touched = YES;
        } else if (touch == _r1Touch) {
            [_macroEngine clearNativeButtonFlags:SLGamepadButtonRB];
            _r1Touch = nil;
            [self updateButtonVisual:_r1Button elementKey:kVirtualGamepadElementR1 pressed:NO];
            touched = YES;
        } else if (touch == _l2Touch) {
            [_macroEngine setNativeLeftTrigger:0];
            _l2Touch = nil;
            [self updateButtonVisual:_l2Button elementKey:kVirtualGamepadElementL2 pressed:NO];
            touched = YES;
        } else if (touch == _r2Touch) {
            [_macroEngine setNativeRightTrigger:0];
            _r2Touch = nil;
            [self updateButtonVisual:_r2Button elementKey:kVirtualGamepadElementR2 pressed:NO];
            touched = YES;
        } else if (touch == _lsTouch) {
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            _leftStick.frame = CGRectMake(_lsCenter.x - _lsInnerSize * 0.5, _lsCenter.y - _lsInnerSize * 0.5, _lsInnerSize, _lsInnerSize);
            [CATransaction commit];
            [_controllerSupport updateLeftStick:_controller x:0 y:0];
            if (!l3Set) {
                [_macroEngine clearNativeButtonFlags:SLGamepadButtonLSClick];
            }
            l3TouchStart = [NSDate date];
            _lsTouch = nil;
            _lsDoubleClickActive = NO;
            [self updateLeftStickVisual];
            stickUpdated = YES;
        } else if (touch == _rsTouch) {
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            _rightStick.frame = CGRectMake(_rsCenter.x - _rsInnerSize * 0.5, _rsCenter.y - _rsInnerSize * 0.5, _rsInnerSize, _rsInnerSize);
            [CATransaction commit];
            [_controllerSupport updateRightStick:_controller x:0 y:0];
            if (!r3Set) {
                [_macroEngine clearNativeButtonFlags:SLGamepadButtonRSClick];
            }
            r3TouchStart = [NSDate date];
            _rsTouch = nil;
            _rsDoubleClickActive = NO;
            [self updateRightStickVisual];
            stickUpdated = YES;
        } else if (touch == _l3Touch) {
            _l3Touch = nil;
            [self updateButtonVisual:_l3Button elementKey:kVirtualGamepadElementL3 pressed:l3Set];
            touched = YES;
        } else if (touch == _r3Touch) {
            _r3Touch = nil;
            [self updateButtonVisual:_r3Button elementKey:kVirtualGamepadElementR3 pressed:r3Set];
            touched = YES;
        }
        if ([_deadTouches containsObject:touch]) {
            [_deadTouches removeObject:touch];
            touched = YES;
        }
    }
    [_macroEngine endBatchUpdates];
    if (stickUpdated) {
        [_controllerSupport updateFinished:_controller];
    }
    if (macroStateChanged) {
        [self updateMacroVisualStates];
    }

    return stickUpdated || touched;
}

@end

#if !TARGET_OS_TV
@implementation OnScreenControlsOverlayView {
    UILabel *_titleLabel;
}

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        self.multipleTouchEnabled = YES;
        self.backgroundColor = UIColor.clearColor;
        self.opaque = NO;
        self.accessibilityIdentifier = @"stream-controls-area";

        _titleLabel = [[UILabel alloc] initWithFrame:CGRectMake(16, 12, 240, 52)];
        _titleLabel.textColor = UIColor.secondaryLabelColor;
        _titleLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
        _titleLabel.adjustsFontForContentSizeCategory = YES;
        _titleLabel.autoresizingMask = UIViewAutoresizingFlexibleWidth;
        _titleLabel.hidden = YES;
        [self addSubview:_titleLabel];
    }
    return self;
}

- (void)setSeparateTitle:(NSString *)title {
    self.accessibilityLabel = title;
    _titleLabel.text = title;
}

- (void)setSeparateMode:(BOOL)separateMode {
    if (_separateMode == separateMode) {
        return;
    }
    _separateMode = separateMode;
    self.backgroundColor = separateMode ? [UIColor colorWithWhite:0.06 alpha:1] : UIColor.clearColor;
    self.opaque = separateMode;
    self.overrideUserInterfaceStyle = separateMode ? UIUserInterfaceStyleDark : UIUserInterfaceStyleUnspecified;
    _titleLabel.hidden = !separateMode;
    self.controls.separateControlsSurface = separateMode;
    [self setNeedsLayout];
}

- (void)layoutSubviews {
    [super layoutSubviews];
    [self.controls layoutControls];
}

- (void)safeAreaInsetsDidChange {
    [super safeAreaInsetsDidChange];
    [self.controls layoutControls];
}

- (BOOL)pointInside:(CGPoint)point withEvent:(UIEvent *)event {
    if (self.hidden || !self.userInteractionEnabled || self.alpha < 0.01) {
        return NO;
    }
    if (!CGRectContainsPoint(self.bounds, point)) {
        return NO;
    }
    if (self.separateMode) {
        return YES;
    }
    return [self.controls shouldClaimPoint:point];
}

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    if (self.interactionBegan) {
        self.interactionBegan();
    }
    [self.controls handleTouchDownEvent:touches];
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    if (self.interactionBegan) {
        self.interactionBegan();
    }
    [self.controls handleTouchMovedEvent:touches];
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    [self.controls handleTouchUpEvent:touches];
}

- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    [self.controls handleTouchCancelledEvent:touches];
}

@end
#endif
