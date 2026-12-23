//
//  SLGamepadMacroEditorView.m
//  Moonlight
//

#import "SLGamepadMacroEditorView.h"

#if !TARGET_OS_TV

static NSString *MacroEditorText(NSString *key) {
    return NSLocalizedStringFromTable(key, @"StreamTarget", nil);
}

static UIColor *MacroEditorAccentColor(void) {
    return [UIColor colorWithRed:52.0 / 255.0 green:211.0 / 255.0 blue:153.0 / 255.0 alpha:1.0];
}

static NSString *FormatTokenSummary(NSArray<NSString *> *tokens, BOOL swapABXY) {
    if (tokens.count == 0) {
        return @"—";
    }
    NSMutableArray<NSString *> *names = [NSMutableArray arrayWithCapacity:tokens.count];
    for (NSString *token in tokens) {
        [names addObject:[VirtualGamepadLayout displayNameForToken:token swapABXY:swapABXY]];
    }
    return [names componentsJoinedByString:@" + "];
}

static NSInteger NextStepDuration(NSInteger current, NSInteger direction, NSInteger minVal, NSInteger maxVal) {
    NSInteger delta = 20;
    if ((direction > 0 && current >= 500) || (direction < 0 && current > 500)) {
        delta = 100;
    } else if ((direction > 0 && current >= 200) || (direction < 0 && current > 200)) {
        delta = 50;
    }
    NSInteger next = current + (direction * delta);
    if (next < minVal) next = minVal;
    if (next > maxVal) next = maxVal;
    return next;
}

static NSInteger NextModifierLeadMs(NSInteger current, NSInteger direction) {
    NSInteger clamped = MIN(MAX(current, kVirtualGamepadMinModifierLeadMs), kVirtualGamepadMaxModifierLeadMs);
    NSInteger step = 10;
    NSInteger next = clamped;
    if (direction > 0) {
        next = (clamped % step != 0) ? (((clamped / step) + 1) * step) : (clamped + step);
    } else if (direction < 0) {
        next = (clamped % step != 0) ? ((clamped / step) * step) : (clamped - step);
    }
    if (next < kVirtualGamepadMinModifierLeadMs) next = kVirtualGamepadMinModifierLeadMs;
    if (next > kVirtualGamepadMaxModifierLeadMs) next = kVirtualGamepadMaxModifierLeadMs;
    return next;
}

#pragma mark - Token Chip Grid View

@interface SLMacroTokenChipGridView : UIView
@property (nonatomic, copy) NSArray<NSString *> *selectedTokens;
@property (nonatomic, copy, nullable) void (^onSelectionChanged)(NSArray<NSString *> *tokens);
- (instancetype)initWithSwapABXY:(BOOL)swapABXY compact:(BOOL)compact;
@end

@implementation SLMacroTokenChipGridView {
    BOOL _swapABXY;
    BOOL _compact;
    NSMutableArray<NSString *> *_orderedSelection;
    NSMutableDictionary<NSString *, UIButton *> *_buttonsByToken;
    NSMapTable<UIButton *, NSString *> *_tokenByButton;
}

- (instancetype)initWithSwapABXY:(BOOL)swapABXY compact:(BOOL)compact {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        _swapABXY = swapABXY;
        _compact = compact;
        _orderedSelection = [NSMutableArray array];
        _buttonsByToken = [NSMutableDictionary dictionary];
        _tokenByButton = [NSMapTable weakToStrongObjectsMapTable];

        NSArray<NSArray<NSString *> *> *rows = @[
            @[kVirtualGamepadTokenA, kVirtualGamepadTokenB, kVirtualGamepadTokenX, kVirtualGamepadTokenY,
              kVirtualGamepadTokenL1, kVirtualGamepadTokenR1],
            @[kVirtualGamepadTokenL2, kVirtualGamepadTokenR2, kVirtualGamepadTokenL3, kVirtualGamepadTokenR3,
              kVirtualGamepadTokenDpadUp, kVirtualGamepadTokenDpadDown],
            @[kVirtualGamepadTokenDpadLeft, kVirtualGamepadTokenDpadRight, kVirtualGamepadTokenStart,
              kVirtualGamepadTokenSelect, kVirtualGamepadTokenGuide],
        ];

        UIStackView *outerStack = [[UIStackView alloc] init];
        outerStack.axis = UILayoutConstraintAxisVertical;
        outerStack.spacing = compact ? 5.0 : 6.0;
        outerStack.translatesAutoresizingMaskIntoConstraints = NO;
        [self addSubview:outerStack];

        [NSLayoutConstraint activateConstraints:@[
            [outerStack.topAnchor constraintEqualToAnchor:self.topAnchor],
            [outerStack.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
            [outerStack.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
            [outerStack.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        ]];

        for (NSArray<NSString *> *rowTokens in rows) {
            UIStackView *rowStack = [[UIStackView alloc] init];
            rowStack.axis = UILayoutConstraintAxisHorizontal;
            rowStack.distribution = UIStackViewDistributionFillEqually;
            rowStack.spacing = compact ? 4.0 : 5.0;
            for (NSString *token in rowTokens) {
                UIButton *chip = [self makeChipButtonForToken:token];
                _buttonsByToken[token] = chip;
                [_tokenByButton setObject:token forKey:chip];
                [rowStack addArrangedSubview:chip];
            }
            [outerStack addArrangedSubview:rowStack];
        }
    }
    return self;
}

- (UIButton *)makeChipButtonForToken:(NSString *)token {
    UIButton *button = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration *cfg = [UIButtonConfiguration filledButtonConfiguration];
    cfg.title = [VirtualGamepadLayout displayNameForToken:token swapABXY:_swapABXY];
    cfg.cornerStyle = UIButtonConfigurationCornerStyleMedium;
    CGFloat vPad = _compact ? 4.0 : 6.0;
    cfg.contentInsets = NSDirectionalEdgeInsetsMake(vPad, 2.0, vPad, 2.0);
    CGFloat fontSize = _compact ? 11.0 : 12.0;
    cfg.titleTextAttributesTransformer = ^NSDictionary<NSAttributedStringKey, id> *(NSDictionary<NSAttributedStringKey, id> *attrs) {
        NSMutableDictionary *copy = [attrs mutableCopy];
        copy[NSFontAttributeName] = [UIFont systemFontOfSize:fontSize weight:UIFontWeightSemibold];
        return copy;
    };
    button.configuration = cfg;
    button.accessibilityIdentifier = [NSString stringWithFormat:@"macro-token-chip-%@", token];
    [button addTarget:self action:@selector(chipTapped:) forControlEvents:UIControlEventTouchUpInside];
    [self applyAppearanceForButton:button selected:NO];
    return button;
}

- (void)applyAppearanceForButton:(UIButton *)button selected:(BOOL)selected {
    UIButtonConfiguration *cfg = button.configuration;
    if (selected) {
        cfg.baseBackgroundColor = MacroEditorAccentColor();
        cfg.baseForegroundColor = UIColor.blackColor;
    } else {
        cfg.baseBackgroundColor = [UIColor colorWithWhite:1.0 alpha:0.12];
        cfg.baseForegroundColor = [UIColor colorWithWhite:1.0 alpha:0.92];
    }
    button.configuration = cfg;
}

- (NSArray<NSString *> *)selectedTokens {
    return [_orderedSelection copy];
}

- (void)setSelectedTokens:(NSArray<NSString *> *)selectedTokens {
    [_orderedSelection removeAllObjects];
    NSMutableSet<NSString *> *selectedSet = [NSMutableSet set];
    for (NSString *token in selectedTokens) {
        if ([VirtualGamepadLayout isValidCanonicalToken:token] && ![selectedSet containsObject:token]) {
            [selectedSet addObject:token];
            [_orderedSelection addObject:token];
        }
    }
    for (NSString *token in _buttonsByToken) {
        [self applyAppearanceForButton:_buttonsByToken[token] selected:[selectedSet containsObject:token]];
    }
}

- (void)chipTapped:(UIButton *)sender {
    NSString *token = [_tokenByButton objectForKey:sender];
    if (token.length == 0) return;
    if ([_orderedSelection containsObject:token]) {
        [_orderedSelection removeObject:token];
        [self applyAppearanceForButton:sender selected:NO];
    } else {
        [_orderedSelection addObject:token];
        [self applyAppearanceForButton:sender selected:YES];
    }
    if (self.onSelectionChanged != nil) {
        self.onSelectionChanged([_orderedSelection copy]);
    }
}

@end

#pragma mark - Sequence Step Draft & Card

@interface SLMacroStepDraft : NSObject
@property (nonatomic, copy) NSArray<NSString *> *inputs;
@property (nonatomic) NSInteger holdMs;
@property (nonatomic) NSInteger delayAfterMs;
@end

@implementation SLMacroStepDraft
@end

@interface SLMacroStepCardView : UIView
@property (nonatomic, strong) SLMacroStepDraft *draft;
@property (nonatomic, copy, nullable) void (^onDelete)(SLMacroStepDraft *draft);
@property (nonatomic, copy, nullable) void (^onChanged)(void);
- (instancetype)initWithDraft:(SLMacroStepDraft *)draft
                        index:(NSUInteger)index
                     swapABXY:(BOOL)swapABXY
                    canDelete:(BOOL)canDelete;
@end

@implementation SLMacroStepCardView {
    BOOL _swapABXY;
    UILabel *_summaryLabel;
    UILabel *_holdValueLabel;
    UILabel *_delayValueLabel;
}

- (instancetype)initWithDraft:(SLMacroStepDraft *)draft
                        index:(NSUInteger)index
                     swapABXY:(BOOL)swapABXY
                    canDelete:(BOOL)canDelete {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        _draft = draft;
        _swapABXY = swapABXY;

        self.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.06];
        self.layer.cornerRadius = 10.0;
        self.layer.borderWidth = 1.0;
        self.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.12].CGColor;

        UILabel *titleLabel = [[UILabel alloc] init];
        titleLabel.text = [NSString stringWithFormat:MacroEditorText(@"gamepad.macro.step_title"), (long)(index + 1)];
        titleLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightBold];
        titleLabel.textColor = MacroEditorAccentColor();

        _summaryLabel = [[UILabel alloc] init];
        _summaryLabel.text = FormatTokenSummary(draft.inputs, swapABXY);
        _summaryLabel.font = [UIFont monospacedSystemFontOfSize:11.0 weight:UIFontWeightMedium];
        _summaryLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.82];
        _summaryLabel.lineBreakMode = NSLineBreakByTruncatingTail;

        UIView *spacer = [[UIView alloc] init];
        [spacer setContentHuggingPriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];

        UIButton *deleteButton = [UIButton buttonWithType:UIButtonTypeSystem];
        UIButtonConfiguration *delCfg = [UIButtonConfiguration plainButtonConfiguration];
        delCfg.image = [UIImage systemImageNamed:@"xmark.circle.fill"];
        delCfg.preferredSymbolConfigurationForImage = [UIImageSymbolConfiguration configurationWithPointSize:14.0 weight:UIImageSymbolWeightSemibold];
        delCfg.baseForegroundColor = UIColor.systemRedColor;
        delCfg.contentInsets = NSDirectionalEdgeInsetsMake(2, 4, 2, 4);
        deleteButton.configuration = delCfg;
        deleteButton.hidden = !canDelete;
        [deleteButton addTarget:self action:@selector(deleteTapped) forControlEvents:UIControlEventTouchUpInside];

        UIStackView *headerRow = [[UIStackView alloc] initWithArrangedSubviews:@[titleLabel, _summaryLabel, spacer, deleteButton]];
        headerRow.axis = UILayoutConstraintAxisHorizontal;
        headerRow.alignment = UIStackViewAlignmentCenter;
        headerRow.spacing = 6.0;

        SLMacroTokenChipGridView *grid = [[SLMacroTokenChipGridView alloc] initWithSwapABXY:swapABXY compact:YES];
        grid.selectedTokens = draft.inputs;
        __weak typeof(self) weakSelf = self;
        grid.onSelectionChanged = ^(NSArray<NSString *> *tokens) {
            SLMacroStepCardView *strongSelf = weakSelf;
            if (strongSelf == nil) return;
            strongSelf->_draft.inputs = tokens;
            strongSelf->_summaryLabel.text = FormatTokenSummary(tokens, strongSelf->_swapABXY);
            if (strongSelf.onChanged != nil) {
                strongSelf.onChanged();
            }
        };

        UIView *holdControl = [self makeTimingStepperWithTitle:MacroEditorText(@"gamepad.macro.hold_ms")
                                                    valueLabel:&_holdValueLabel
                                                      decAction:@selector(decreaseHold)
                                                      incAction:@selector(increaseHold)];
        UIView *delayControl = [self makeTimingStepperWithTitle:MacroEditorText(@"gamepad.macro.delay_ms")
                                                     valueLabel:&_delayValueLabel
                                                       decAction:@selector(decreaseDelay)
                                                       incAction:@selector(increaseDelay)];
        [self refreshTimingLabels];

        UIStackView *timingRow = [[UIStackView alloc] initWithArrangedSubviews:@[holdControl, delayControl]];
        timingRow.axis = UILayoutConstraintAxisHorizontal;
        timingRow.distribution = UIStackViewDistributionFillEqually;
        timingRow.spacing = 8.0;

        UIStackView *root = [[UIStackView alloc] initWithArrangedSubviews:@[headerRow, grid, timingRow]];
        root.axis = UILayoutConstraintAxisVertical;
        root.spacing = 6.0;
        root.translatesAutoresizingMaskIntoConstraints = NO;
        [self addSubview:root];

        [NSLayoutConstraint activateConstraints:@[
            [root.topAnchor constraintEqualToAnchor:self.topAnchor constant:8.0],
            [root.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-8.0],
            [root.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:8.0],
            [root.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-8.0],
        ]];
    }
    return self;
}

- (UIView *)makeTimingStepperWithTitle:(NSString *)title
                            valueLabel:(UILabel * __strong *)valueLabelOut
                              decAction:(SEL)decAction
                              incAction:(SEL)incAction {
    UILabel *titleLbl = [[UILabel alloc] init];
    titleLbl.text = title;
    titleLbl.font = [UIFont systemFontOfSize:11.0 weight:UIFontWeightMedium];
    titleLbl.textColor = [UIColor colorWithWhite:1.0 alpha:0.72];
    [titleLbl setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];

    UIButton *decBtn = [self makeMiniStepButtonWithTitle:@"−" action:decAction];
    UIButton *incBtn = [self makeMiniStepButtonWithTitle:@"+" action:incAction];

    UILabel *valLbl = [[UILabel alloc] init];
    valLbl.font = [UIFont monospacedDigitSystemFontOfSize:11.0 weight:UIFontWeightSemibold];
    valLbl.textColor = UIColor.whiteColor;
    valLbl.textAlignment = NSTextAlignmentCenter;
    [valLbl setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    *valueLabelOut = valLbl;

    UIStackView *stack = [[UIStackView alloc] initWithArrangedSubviews:@[titleLbl, decBtn, valLbl, incBtn]];
    stack.axis = UILayoutConstraintAxisHorizontal;
    stack.alignment = UIStackViewAlignmentCenter;
    stack.spacing = 4.0;
    return stack;
}

- (UIButton *)makeMiniStepButtonWithTitle:(NSString *)title action:(SEL)action {
    UIButton *btn = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration *cfg = [UIButtonConfiguration tintedButtonConfiguration];
    cfg.title = title;
    cfg.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    cfg.baseForegroundColor = UIColor.whiteColor;
    cfg.baseBackgroundColor = [UIColor colorWithWhite:1.0 alpha:0.2];
    cfg.contentInsets = NSDirectionalEdgeInsetsMake(2.0, 7.0, 2.0, 7.0);
    cfg.titleTextAttributesTransformer = ^NSDictionary<NSAttributedStringKey, id> *(NSDictionary<NSAttributedStringKey, id> *attrs) {
        NSMutableDictionary *copy = [attrs mutableCopy];
        copy[NSFontAttributeName] = [UIFont systemFontOfSize:12.0 weight:UIFontWeightBold];
        return copy;
    };
    btn.configuration = cfg;
    [btn addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    return btn;
}

- (void)refreshTimingLabels {
    _holdValueLabel.text = [NSString stringWithFormat:@"%ldms", (long)_draft.holdMs];
    _delayValueLabel.text = [NSString stringWithFormat:@"%ldms", (long)_draft.delayAfterMs];
}

- (void)decreaseHold {
    _draft.holdMs = NextStepDuration(_draft.holdMs, -1, kVirtualGamepadMinStepHoldMs, kVirtualGamepadMaxStepHoldMs);
    [self refreshTimingLabels];
}

- (void)increaseHold {
    _draft.holdMs = NextStepDuration(_draft.holdMs, 1, kVirtualGamepadMinStepHoldMs, kVirtualGamepadMaxStepHoldMs);
    [self refreshTimingLabels];
}

- (void)decreaseDelay {
    _draft.delayAfterMs = NextStepDuration(_draft.delayAfterMs, -1, kVirtualGamepadMinStepDelayMs, kVirtualGamepadMaxStepDelayMs);
    [self refreshTimingLabels];
}

- (void)increaseDelay {
    _draft.delayAfterMs = NextStepDuration(_draft.delayAfterMs, 1, kVirtualGamepadMinStepDelayMs, kVirtualGamepadMaxStepDelayMs);
    [self refreshTimingLabels];
}

- (void)deleteTapped {
    if (self.onDelete != nil) {
        self.onDelete(_draft);
    }
}

@end

#pragma mark - SLGamepadMacroEditorView

@interface SLGamepadMacroEditorView () <UITextFieldDelegate>
@end

@implementation SLGamepadMacroEditorView {
    VirtualGamepadMacroButton *_originalMacro;
    BOOL _swapABXY;
    CGPoint _defaultCenter;

    UIView *_backdropView;
    UIVisualEffectView *_cardView;
    UIScrollView *_scrollView;
    UIStackView *_bodyStack;

    UITextField *_labelField;
    UISegmentedControl *_modeControl;

    UIView *_chordSection;
    UILabel *_chordSummaryLabel;
    SLMacroTokenChipGridView *_chordGrid;

    UIView *_sequenceSection;
    UIStackView *_stepsStack;
    UIButton *_addStepButton;
    UISwitch *_repeatSwitch;
    NSMutableArray<SLMacroStepDraft *> *_stepDrafts;

    NSInteger _modifierLeadMs;
    UILabel *_modifierLeadValueLabel;
    UIButton *_modifierLeadDecButton;
    UIButton *_modifierLeadIncButton;
    UISwitch *_hideSourcesSwitch;
    UILabel *_validationLabel;

    CGFloat _keyboardOverlapHeight;
}

- (instancetype)initWithMacro:(nullable VirtualGamepadMacroButton *)macro
                     swapABXY:(BOOL)swapABXY
                defaultCenter:(CGPoint)defaultCenter {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        _originalMacro = [macro copy];
        _swapABXY = swapABXY;
        _defaultCenter = defaultCenter;
        _stepDrafts = [NSMutableArray array];

        self.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;
        self.accessibilityIdentifier = @"gamepad-macro-editor-modal";

        if (_originalMacro != nil && _originalMacro.steps.count > 0) {
            for (VirtualGamepadMacroStep *step in _originalMacro.steps) {
                SLMacroStepDraft *draft = [[SLMacroStepDraft alloc] init];
                draft.inputs = step.inputs;
                draft.holdMs = step.holdMs;
                draft.delayAfterMs = step.delayAfterMs;
                [_stepDrafts addObject:draft];
            }
        } else {
            SLMacroStepDraft *initial = [[SLMacroStepDraft alloc] init];
            initial.inputs = @[];
            initial.holdMs = kVirtualGamepadDefaultStepHoldMs;
            initial.delayAfterMs = kVirtualGamepadDefaultStepDelayMs;
            [_stepDrafts addObject:initial];
        }

        [self buildUI];
        [self rebuildStepCards];
        [self updateModeVisibility];

        [NSNotificationCenter.defaultCenter addObserver:self
                                               selector:@selector(handleKeyboardWillChangeFrame:)
                                                   name:UIKeyboardWillChangeFrameNotification
                                                 object:nil];
    }
    return self;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)buildUI {
    _backdropView = [[UIView alloc] init];
    _backdropView.backgroundColor = [UIColor colorWithWhite:0.0 alpha:0.62];
    UITapGestureRecognizer *backdropTap = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(handleBackdropTap)];
    [_backdropView addGestureRecognizer:backdropTap];
    [self addSubview:_backdropView];

    UIBlurEffect *blur = [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemChromeMaterialDark];
    _cardView = [[UIVisualEffectView alloc] initWithEffect:blur];
    _cardView.layer.cornerRadius = 18.0;
    _cardView.clipsToBounds = YES;
    _cardView.layer.borderWidth = 1.0;
    _cardView.layer.borderColor = [MacroEditorAccentColor() colorWithAlphaComponent:0.42].CGColor;
    [self addSubview:_cardView];

    // Header
    UIButton *cancelBtn = [self makeHeaderButtonWithTitle:MacroEditorText(@"gamepad.layout.cancel")
                                                     tint:UIColor.secondaryLabelColor
                                                   filled:NO
                                               identifier:@"gamepad-macro-editor-cancel"
                                                   action:@selector(cancelTapped)];
    UILabel *titleLabel = [[UILabel alloc] init];
    titleLabel.text = _originalMacro != nil
        ? MacroEditorText(@"gamepad.macro.edit_title")
        : MacroEditorText(@"gamepad.macro.new_title");
    titleLabel.font = [UIFont systemFontOfSize:15.0 weight:UIFontWeightBold];
    titleLabel.textColor = UIColor.whiteColor;
    titleLabel.textAlignment = NSTextAlignmentCenter;

    UIButton *saveBtn = [self makeHeaderButtonWithTitle:MacroEditorText(@"gamepad.layout.save")
                                                   tint:MacroEditorAccentColor()
                                                 filled:YES
                                             identifier:@"gamepad-macro-editor-save"
                                                 action:@selector(saveTapped)];

    UIStackView *headerRow = [[UIStackView alloc] initWithArrangedSubviews:@[cancelBtn, titleLabel, saveBtn]];
    headerRow.axis = UILayoutConstraintAxisHorizontal;
    headerRow.alignment = UIStackViewAlignmentCenter;
    headerRow.spacing = 8.0;
    headerRow.translatesAutoresizingMaskIntoConstraints = NO;
    [_cardView.contentView addSubview:headerRow];

    UIView *divider = [[UIView alloc] init];
    divider.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.12];
    divider.translatesAutoresizingMaskIntoConstraints = NO;
    [_cardView.contentView addSubview:divider];

    // Scrollable body
    _scrollView = [[UIScrollView alloc] init];
    _scrollView.translatesAutoresizingMaskIntoConstraints = NO;
    _scrollView.alwaysBounceVertical = YES;
    _scrollView.keyboardDismissMode = UIScrollViewKeyboardDismissModeOnDrag;
    [_cardView.contentView addSubview:_scrollView];

    _bodyStack = [[UIStackView alloc] init];
    _bodyStack.axis = UILayoutConstraintAxisVertical;
    _bodyStack.spacing = 12.0;
    _bodyStack.translatesAutoresizingMaskIntoConstraints = NO;
    [_scrollView addSubview:_bodyStack];

    [NSLayoutConstraint activateConstraints:@[
        [headerRow.topAnchor constraintEqualToAnchor:_cardView.contentView.topAnchor constant:10.0],
        [headerRow.leadingAnchor constraintEqualToAnchor:_cardView.contentView.leadingAnchor constant:12.0],
        [headerRow.trailingAnchor constraintEqualToAnchor:_cardView.contentView.trailingAnchor constant:-12.0],

        [divider.topAnchor constraintEqualToAnchor:headerRow.bottomAnchor constant:8.0],
        [divider.leadingAnchor constraintEqualToAnchor:_cardView.contentView.leadingAnchor],
        [divider.trailingAnchor constraintEqualToAnchor:_cardView.contentView.trailingAnchor],
        [divider.heightAnchor constraintEqualToConstant:1.0],

        [_scrollView.topAnchor constraintEqualToAnchor:divider.bottomAnchor],
        [_scrollView.bottomAnchor constraintEqualToAnchor:_cardView.contentView.bottomAnchor],
        [_scrollView.leadingAnchor constraintEqualToAnchor:_cardView.contentView.leadingAnchor],
        [_scrollView.trailingAnchor constraintEqualToAnchor:_cardView.contentView.trailingAnchor],

        [_bodyStack.topAnchor constraintEqualToAnchor:_scrollView.contentLayoutGuide.topAnchor constant:12.0],
        [_bodyStack.bottomAnchor constraintEqualToAnchor:_scrollView.contentLayoutGuide.bottomAnchor constant:-14.0],
        [_bodyStack.leadingAnchor constraintEqualToAnchor:_scrollView.contentLayoutGuide.leadingAnchor constant:12.0],
        [_bodyStack.trailingAnchor constraintEqualToAnchor:_scrollView.contentLayoutGuide.trailingAnchor constant:-12.0],
        [_bodyStack.widthAnchor constraintEqualToAnchor:_scrollView.frameLayoutGuide.widthAnchor constant:-24.0],
    ]];

    // 1. Label row
    UILabel *labelTitle = [self makeSectionLabel:MacroEditorText(@"gamepad.macro.label")];
    _labelField = [[UITextField alloc] init];
    _labelField.text = _originalMacro.label ?: @"";
    _labelField.placeholder = MacroEditorText(@"gamepad.macro.label_placeholder");
    _labelField.font = [UIFont systemFontOfSize:14.0 weight:UIFontWeightSemibold];
    _labelField.textColor = UIColor.whiteColor;
    _labelField.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.10];
    _labelField.layer.cornerRadius = 8.0;
    _labelField.leftView = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 10, 1)];
    _labelField.leftViewMode = UITextFieldViewModeAlways;
    _labelField.rightView = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 10, 1)];
    _labelField.rightViewMode = UITextFieldViewModeAlways;
    _labelField.returnKeyType = UIReturnKeyDone;
    _labelField.delegate = self;
    [_labelField addTarget:self action:@selector(labelFieldEditingChanged:) forControlEvents:UIControlEventEditingChanged];
    _labelField.accessibilityIdentifier = @"gamepad-macro-label-field";
    [_labelField.heightAnchor constraintEqualToConstant:34.0].active = YES;

    UIStackView *labelRow = [[UIStackView alloc] initWithArrangedSubviews:@[labelTitle, _labelField]];
    labelRow.axis = UILayoutConstraintAxisHorizontal;
    labelRow.alignment = UIStackViewAlignmentCenter;
    labelRow.spacing = 10.0;
    [_bodyStack addArrangedSubview:labelRow];

    // 2. Mode row
    UILabel *modeTitle = [self makeSectionLabel:MacroEditorText(@"gamepad.macro.mode")];
    _modeControl = [[UISegmentedControl alloc] initWithItems:@[
        MacroEditorText(@"gamepad.macro.mode.chord"),
        MacroEditorText(@"gamepad.macro.mode.sequence"),
    ]];
    _modeControl.selectedSegmentIndex = (_originalMacro != nil && _originalMacro.mode == VirtualGamepadMacroModeSequence) ? 1 : 0;
    _modeControl.accessibilityIdentifier = @"gamepad-macro-mode-control";
    [_modeControl addTarget:self action:@selector(modeChanged) forControlEvents:UIControlEventValueChanged];

    UIStackView *modeRow = [[UIStackView alloc] initWithArrangedSubviews:@[modeTitle, _modeControl]];
    modeRow.axis = UILayoutConstraintAxisHorizontal;
    modeRow.alignment = UIStackViewAlignmentCenter;
    modeRow.spacing = 10.0;
    [_bodyStack addArrangedSubview:modeRow];

    // 3. Chord editor section
    UILabel *chordTitle = [self makeSectionLabel:MacroEditorText(@"gamepad.macro.inputs")];
    _chordSummaryLabel = [[UILabel alloc] init];
    _chordSummaryLabel.font = [UIFont monospacedSystemFontOfSize:12.0 weight:UIFontWeightSemibold];
    _chordSummaryLabel.textColor = MacroEditorAccentColor();
    _chordSummaryLabel.textAlignment = NSTextAlignmentRight;
    _chordSummaryLabel.text = FormatTokenSummary(_originalMacro.chordInputs ?: @[], _swapABXY);

    UIStackView *chordHeader = [[UIStackView alloc] initWithArrangedSubviews:@[chordTitle, _chordSummaryLabel]];
    chordHeader.axis = UILayoutConstraintAxisHorizontal;
    chordHeader.alignment = UIStackViewAlignmentCenter;

    _chordGrid = [[SLMacroTokenChipGridView alloc] initWithSwapABXY:_swapABXY compact:NO];
    _chordGrid.selectedTokens = _originalMacro.chordInputs ?: @[];
    __weak typeof(self) weakSelf = self;
    _chordGrid.onSelectionChanged = ^(NSArray<NSString *> *tokens) {
        SLGamepadMacroEditorView *strongSelf = weakSelf;
        if (strongSelf == nil) return;
        strongSelf->_chordSummaryLabel.text = FormatTokenSummary(tokens, strongSelf->_swapABXY);
        strongSelf->_validationLabel.hidden = YES;
    };

    UIStackView *chordStack = [[UIStackView alloc] initWithArrangedSubviews:@[chordHeader, _chordGrid]];
    chordStack.axis = UILayoutConstraintAxisVertical;
    chordStack.spacing = 8.0;
    _chordSection = chordStack;
    [_bodyStack addArrangedSubview:_chordSection];

    // 4. Sequence editor section
    UILabel *stepsTitle = [self makeSectionLabel:MacroEditorText(@"gamepad.macro.steps")];
    _addStepButton = [self makeHeaderButtonWithTitle:MacroEditorText(@"gamepad.macro.add_step")
                                                tint:MacroEditorAccentColor()
                                              filled:NO
                                          identifier:@"gamepad-macro-add-step"
                                              action:@selector(addStepTapped)];
    UIStackView *stepsHeader = [[UIStackView alloc] initWithArrangedSubviews:@[stepsTitle, _addStepButton]];
    stepsHeader.axis = UILayoutConstraintAxisHorizontal;
    stepsHeader.alignment = UIStackViewAlignmentCenter;

    _stepsStack = [[UIStackView alloc] init];
    _stepsStack.axis = UILayoutConstraintAxisVertical;
    _stepsStack.spacing = 8.0;

    UIView *repeatRow = [self makeToggleRowWithTitle:MacroEditorText(@"gamepad.macro.repeat_while_held")
                                           switchOut:&_repeatSwitch
                                                  on:(_originalMacro != nil ? _originalMacro.repeatWhileHeld : NO)
                                          identifier:@"gamepad-macro-repeat-switch"];

    UIStackView *seqStack = [[UIStackView alloc] initWithArrangedSubviews:@[stepsHeader, _stepsStack, repeatRow]];
    seqStack.axis = UILayoutConstraintAxisVertical;
    seqStack.spacing = 8.0;
    _sequenceSection = seqStack;
    [_bodyStack addArrangedSubview:_sequenceSection];

    // 5. Shared settings (Configurable modifier lead stepper & Hide source buttons)
    _modifierLeadMs = (_originalMacro != nil)
        ? MIN(MAX(_originalMacro.modifierLeadMs, kVirtualGamepadMinModifierLeadMs), kVirtualGamepadMaxModifierLeadMs)
        : kVirtualGamepadDefaultModifierLeadMs;
    UIView *leadRow = [self makeModifierLeadStepperRow];
    [_bodyStack addArrangedSubview:leadRow];
    [self refreshModifierLeadUI];

    BOOL defaultHideSources = (_originalMacro != nil) ? _originalMacro.hideSourceButtons : NO;
    UIView *hideSourcesRow = [self makeToggleRowWithTitle:MacroEditorText(@"gamepad.macro.hide_sources")
                                                switchOut:&_hideSourcesSwitch
                                                       on:defaultHideSources
                                               identifier:@"gamepad-macro-hide-sources-switch"];
    [_bodyStack addArrangedSubview:hideSourcesRow];

    // 6. Validation label
    _validationLabel = [[UILabel alloc] init];
    _validationLabel.text = MacroEditorText(@"gamepad.macro.validation_empty");
    _validationLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightSemibold];
    _validationLabel.textColor = UIColor.systemOrangeColor;
    _validationLabel.textAlignment = NSTextAlignmentCenter;
    _validationLabel.hidden = YES;
    [_bodyStack addArrangedSubview:_validationLabel];
}

- (UILabel *)makeSectionLabel:(NSString *)text {
    UILabel *label = [[UILabel alloc] init];
    label.text = text;
    label.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightSemibold];
    label.textColor = [UIColor colorWithWhite:1.0 alpha:0.78];
    [label setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    return label;
}

- (UIButton *)makeHeaderButtonWithTitle:(NSString *)title
                                   tint:(UIColor *)tint
                                 filled:(BOOL)filled
                             identifier:(NSString *)identifier
                                 action:(SEL)action {
    UIButton *btn = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration *cfg = filled
        ? [UIButtonConfiguration filledButtonConfiguration]
        : [UIButtonConfiguration tintedButtonConfiguration];
    cfg.title = title;
    cfg.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    cfg.contentInsets = NSDirectionalEdgeInsetsMake(5.0, 11.0, 5.0, 11.0);
    if (filled) {
        cfg.baseBackgroundColor = tint;
        cfg.baseForegroundColor = UIColor.blackColor;
    } else {
        cfg.baseBackgroundColor = tint;
        cfg.baseForegroundColor = tint;
    }
    cfg.titleTextAttributesTransformer = ^NSDictionary<NSAttributedStringKey, id> *(NSDictionary<NSAttributedStringKey, id> *attrs) {
        NSMutableDictionary *copy = [attrs mutableCopy];
        copy[NSFontAttributeName] = [UIFont systemFontOfSize:12.0 weight:UIFontWeightSemibold];
        return copy;
    };
    btn.configuration = cfg;
    btn.accessibilityIdentifier = identifier;
    [btn setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [btn setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [btn addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    return btn;
}

- (UIView *)makeModifierLeadStepperRow {
    UILabel *lbl = [[UILabel alloc] init];
    lbl.text = MacroEditorText(@"gamepad.macro.modifier_lead");
    lbl.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightMedium];
    lbl.textColor = [UIColor colorWithWhite:1.0 alpha:0.90];
    lbl.numberOfLines = 2;

    _modifierLeadDecButton = [self makeLeadStepButtonWithTitle:@"−"
                                                    identifier:@"gamepad-macro-modifier-lead-dec"
                                                        action:@selector(decreaseModifierLead)];
    _modifierLeadIncButton = [self makeLeadStepButtonWithTitle:@"+"
                                                    identifier:@"gamepad-macro-modifier-lead-inc"
                                                        action:@selector(increaseModifierLead)];

    _modifierLeadValueLabel = [[UILabel alloc] init];
    _modifierLeadValueLabel.font = [UIFont monospacedDigitSystemFontOfSize:12.5 weight:UIFontWeightSemibold];
    _modifierLeadValueLabel.textAlignment = NSTextAlignmentCenter;
    _modifierLeadValueLabel.accessibilityIdentifier = @"gamepad-macro-modifier-lead-value";
    [_modifierLeadValueLabel setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [_modifierLeadValueLabel.widthAnchor constraintGreaterThanOrEqualToConstant:46.0].active = YES;

    UIStackView *stepper = [[UIStackView alloc] initWithArrangedSubviews:@[
        _modifierLeadDecButton,
        _modifierLeadValueLabel,
        _modifierLeadIncButton,
    ]];
    stepper.axis = UILayoutConstraintAxisHorizontal;
    stepper.alignment = UIStackViewAlignmentCenter;
    stepper.spacing = 6.0;
    [stepper setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [stepper setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];

    UIStackView *row = [[UIStackView alloc] initWithArrangedSubviews:@[lbl, stepper]];
    row.axis = UILayoutConstraintAxisHorizontal;
    row.alignment = UIStackViewAlignmentCenter;
    row.spacing = 8.0;
    return row;
}

- (UIButton *)makeLeadStepButtonWithTitle:(NSString *)title
                               identifier:(NSString *)identifier
                                   action:(SEL)action {
    UIButton *btn = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration *cfg = [UIButtonConfiguration tintedButtonConfiguration];
    cfg.title = title;
    cfg.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    cfg.baseForegroundColor = UIColor.whiteColor;
    cfg.baseBackgroundColor = [UIColor colorWithWhite:1.0 alpha:0.2];
    cfg.contentInsets = NSDirectionalEdgeInsetsMake(4.0, 10.0, 4.0, 10.0);
    cfg.titleTextAttributesTransformer = ^NSDictionary<NSAttributedStringKey, id> *(NSDictionary<NSAttributedStringKey, id> *attrs) {
        NSMutableDictionary *copy = [attrs mutableCopy];
        copy[NSFontAttributeName] = [UIFont systemFontOfSize:13.0 weight:UIFontWeightBold];
        return copy;
    };
    btn.configuration = cfg;
    btn.accessibilityIdentifier = identifier;
    [btn addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    return btn;
}

- (void)refreshModifierLeadUI {
    _modifierLeadValueLabel.text = [NSString stringWithFormat:@"%ldms", (long)_modifierLeadMs];
    _modifierLeadValueLabel.textColor = (_modifierLeadMs > 0)
        ? MacroEditorAccentColor()
        : [UIColor colorWithWhite:1.0 alpha:0.72];
    _modifierLeadDecButton.enabled = (_modifierLeadMs > kVirtualGamepadMinModifierLeadMs);
    _modifierLeadDecButton.alpha = _modifierLeadDecButton.enabled ? 1.0 : 0.38;
    _modifierLeadIncButton.enabled = (_modifierLeadMs < kVirtualGamepadMaxModifierLeadMs);
    _modifierLeadIncButton.alpha = _modifierLeadIncButton.enabled ? 1.0 : 0.38;
}

- (void)decreaseModifierLead {
    [_labelField resignFirstResponder];
    _modifierLeadMs = NextModifierLeadMs(_modifierLeadMs, -1);
    [self refreshModifierLeadUI];
}

- (void)increaseModifierLead {
    [_labelField resignFirstResponder];
    _modifierLeadMs = NextModifierLeadMs(_modifierLeadMs, 1);
    [self refreshModifierLeadUI];
}

- (UIView *)makeToggleRowWithTitle:(NSString *)title
                         switchOut:(UISwitch * __strong *)switchOut
                                on:(BOOL)isOn
                        identifier:(NSString *)identifier {
    UILabel *lbl = [[UILabel alloc] init];
    lbl.text = title;
    lbl.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightMedium];
    lbl.textColor = [UIColor colorWithWhite:1.0 alpha:0.90];
    lbl.numberOfLines = 2;

    UISwitch *toggle = [[UISwitch alloc] init];
    toggle.on = isOn;
    toggle.onTintColor = MacroEditorAccentColor();
    toggle.accessibilityIdentifier = identifier;
    *switchOut = toggle;

    UIStackView *row = [[UIStackView alloc] initWithArrangedSubviews:@[lbl, toggle]];
    row.axis = UILayoutConstraintAxisHorizontal;
    row.alignment = UIStackViewAlignmentCenter;
    row.spacing = 8.0;
    return row;
}

- (void)rebuildStepCards {
    for (UIView *sub in _stepsStack.arrangedSubviews.copy) {
        [_stepsStack removeArrangedSubview:sub];
        [sub removeFromSuperview];
    }
    BOOL canDelete = (_stepDrafts.count > 1);
    __weak typeof(self) weakSelf = self;
    for (NSUInteger i = 0; i < _stepDrafts.count; i++) {
        SLMacroStepDraft *draft = _stepDrafts[i];
        SLMacroStepCardView *card = [[SLMacroStepCardView alloc] initWithDraft:draft
                                                                         index:i
                                                                      swapABXY:_swapABXY
                                                                     canDelete:canDelete];
        card.onDelete = ^(SLMacroStepDraft *toRemove) {
            SLGamepadMacroEditorView *strongSelf = weakSelf;
            if (strongSelf == nil || strongSelf->_stepDrafts.count <= 1) return;
            [strongSelf->_stepDrafts removeObject:toRemove];
            [strongSelf rebuildStepCards];
        };
        card.onChanged = ^{
            SLGamepadMacroEditorView *strongSelf = weakSelf;
            if (strongSelf != nil) {
                strongSelf->_validationLabel.hidden = YES;
            }
        };
        [_stepsStack addArrangedSubview:card];
    }
    _addStepButton.enabled = (_stepDrafts.count < kVirtualGamepadMaxMacroSteps);
    _addStepButton.alpha = _addStepButton.enabled ? 1.0 : 0.4;
}

- (void)updateModeVisibility {
    BOOL isSequence = (_modeControl.selectedSegmentIndex == 1);
    _chordSection.hidden = isSequence;
    _sequenceSection.hidden = !isSequence;
    _validationLabel.hidden = YES;
}

#pragma mark - Layout & Keyboard

- (void)layoutSubviews {
    [super layoutSubviews];
    _backdropView.frame = self.bounds;

    CGRect safe = UIEdgeInsetsInsetRect(self.bounds, self.safeAreaInsets);
    if (CGRectIsEmpty(safe)) {
        return;
    }
    CGFloat usableHeight = MAX(180.0, safe.size.height - _keyboardOverlapHeight);
    CGFloat cardWidth = MIN(safe.size.width - 20.0, 460.0);
    CGFloat cardHeight = MIN(usableHeight - 16.0, 520.0);
    cardWidth = MAX(260.0, cardWidth);
    cardHeight = MAX(180.0, cardHeight);

    CGFloat x = CGRectGetMinX(safe) + (safe.size.width - cardWidth) * 0.5;
    CGFloat y = CGRectGetMinY(safe) + (usableHeight - cardHeight) * 0.5;
    _cardView.frame = CGRectMake(x, y, cardWidth, cardHeight);
}

- (void)handleKeyboardWillChangeFrame:(NSNotification *)notification {
    NSValue *endValue = notification.userInfo[UIKeyboardFrameEndUserInfoKey];
    if (endValue == nil || self.window == nil) return;
    CGRect kbFrameInWindow = [endValue CGRectValue];
    CGRect kbFrameInSelf = [self convertRect:kbFrameInWindow fromView:nil];
    CGRect intersection = CGRectIntersection(self.bounds, kbFrameInSelf);
    CGFloat overlap = CGRectIsNull(intersection) ? 0.0 : intersection.size.height;
    overlap = MAX(0.0, overlap - self.safeAreaInsets.bottom);
    if (fabs(overlap - _keyboardOverlapHeight) > 0.5) {
        _keyboardOverlapHeight = overlap;
        [self setNeedsLayout];
        [UIView animateWithDuration:0.22 animations:^{
            [self layoutIfNeeded];
        }];
    }
}

#pragma mark - UITextFieldDelegate

- (BOOL)textFieldShouldReturn:(UITextField *)textField {
    [textField resignFirstResponder];
    return YES;
}

- (BOOL)textField:(UITextField *)textField shouldChangeCharactersInRange:(NSRange)range replacementString:(NSString *)string {
    (void)textField;
    (void)range;
    (void)string;
    // Allow CJK/IME composition freely here; clamping happens in labelFieldEditingChanged:
    // once markedTextRange == nil, with SanitizeMacroLabel as the save backstop.
    return YES;
}

- (void)labelFieldEditingChanged:(UITextField *)textField {
    if (textField.markedTextRange != nil) {
        return;
    }
    NSString *text = textField.text;
    if (text.length == 0) {
        return;
    }
    NSMutableString *clamped = [NSMutableString string];
    __block NSUInteger count = 0;
    __block BOOL truncated = NO;
    [text enumerateSubstringsInRange:NSMakeRange(0, text.length)
                             options:NSStringEnumerationByComposedCharacterSequences
                          usingBlock:^(NSString * _Nullable substring, NSRange substringRange, NSRange enclosingRange, BOOL * _Nonnull stop) {
        (void)substringRange;
        (void)enclosingRange;
        if (count >= kVirtualGamepadMaxMacroLabelLength) {
            truncated = YES;
            *stop = YES;
            return;
        }
        if (substring != nil) {
            [clamped appendString:substring];
            count++;
        }
    }];
    if (truncated) {
        UITextRange *selectedRange = textField.selectedTextRange;
        NSInteger cursorOffset = selectedRange != nil
            ? [textField offsetFromPosition:textField.beginningOfDocument toPosition:selectedRange.start]
            : (NSInteger)clamped.length;
        textField.text = [clamped copy];
        NSInteger clampedOffset = MIN(cursorOffset, (NSInteger)textField.text.length);
        UITextPosition *newPos = [textField positionFromPosition:textField.beginningOfDocument offset:clampedOffset];
        if (newPos != nil) {
            textField.selectedTextRange = [textField textRangeFromPosition:newPos toPosition:newPos];
        }
    }
}

#pragma mark - Actions

- (void)handleBackdropTap {
    if (_labelField.isFirstResponder) {
        [_labelField resignFirstResponder];
        return;
    }
    [self cancelTapped];
}

- (void)modeChanged {
    [_labelField resignFirstResponder];
    [self updateModeVisibility];
}

- (void)addStepTapped {
    [_labelField resignFirstResponder];
    if (_stepDrafts.count >= kVirtualGamepadMaxMacroSteps) {
        return;
    }
    SLMacroStepDraft *step = [[SLMacroStepDraft alloc] init];
    step.inputs = @[];
    step.holdMs = kVirtualGamepadDefaultStepHoldMs;
    step.delayAfterMs = kVirtualGamepadDefaultStepDelayMs;
    [_stepDrafts addObject:step];
    [self rebuildStepCards];
}

- (void)cancelTapped {
    [_labelField resignFirstResponder];
    if (self.onCancel != nil) {
        self.onCancel();
    }
}

- (void)saveTapped {
    [_labelField resignFirstResponder];
    VirtualGamepadMacroMode mode = (_modeControl.selectedSegmentIndex == 1)
        ? VirtualGamepadMacroModeSequence
        : VirtualGamepadMacroModeChord;

    NSArray<NSString *> *chordInputs = _chordGrid.selectedTokens;
    NSMutableArray<VirtualGamepadMacroStep *> *builtSteps = [NSMutableArray array];
    for (SLMacroStepDraft *draft in _stepDrafts) {
        if (draft.inputs.count > 0) {
            [builtSteps addObject:[[VirtualGamepadMacroStep alloc] initWithInputs:draft.inputs
                                                                           holdMs:draft.holdMs
                                                                     delayAfterMs:draft.delayAfterMs]];
        }
    }

    if ((mode == VirtualGamepadMacroModeChord && chordInputs.count == 0) ||
        (mode == VirtualGamepadMacroModeSequence && builtSteps.count == 0)) {
        _validationLabel.hidden = NO;
        return;
    }

    NSString *rawLabel = [_labelField.text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (rawLabel.length == 0) {
        if (mode == VirtualGamepadMacroModeChord) {
            rawLabel = FormatTokenSummary(chordInputs, _swapABXY);
        } else {
            rawLabel = FormatTokenSummary(builtSteps.firstObject.inputs, _swapABXY);
        }
    }

    NSInteger leadMs = MIN(MAX(_modifierLeadMs, kVirtualGamepadMinModifierLeadMs), kVirtualGamepadMaxModifierLeadMs);

    CGFloat cx = _originalMacro != nil ? _originalMacro.cx : _defaultCenter.x;
    CGFloat cy = _originalMacro != nil ? _originalMacro.cy : _defaultCenter.y;
    CGFloat scale = _originalMacro != nil ? _originalMacro.scale : kVirtualGamepadDefaultScale;
    NSNumber *opacity = _originalMacro != nil ? _originalMacro.opacity : nil;
    BOOL visible = _originalMacro != nil ? _originalMacro.visible : YES;

    VirtualGamepadMacroButton *result = [[VirtualGamepadMacroButton alloc] initWithId:_originalMacro.macroId
                                                                                label:rawLabel
                                                                                 mode:mode
                                                                          chordInputs:(mode == VirtualGamepadMacroModeChord ? chordInputs : @[])
                                                                       modifierLeadMs:leadMs
                                                                                steps:(mode == VirtualGamepadMacroModeSequence ? builtSteps : @[])
                                                                      repeatWhileHeld:(mode == VirtualGamepadMacroModeSequence && _repeatSwitch.isOn)
                                                                    hideSourceButtons:_hideSourcesSwitch.isOn
                                                                                   cx:cx
                                                                                   cy:cy
                                                                                scale:scale
                                                                              opacity:opacity
                                                                              visible:visible];
    if (self.onSave != nil) {
        self.onSave(result);
    }
}

@end

#endif
