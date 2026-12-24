#import "SLStreamPopoverCardView.h"

#if !TARGET_OS_TV

#import "KeyboardShortcut.h"
#import "KeyboardShortcutsViewController.h"
#import "SLClipboardSyncManager.h"
#import "SLKeyboardFrameTracker.h"
#import "SettingsViewController.h"
#import "TemporaryHost.h"
#import "VirtualGamepadLayout.h"

static const CGFloat kCardCornerRadius = 22.0;
static const CGFloat kCardMaxWidth = 370.0;
static const CGFloat kCardHeaderHeight = 52.0;

static NSString *CardLocalized(NSString *key) {
    return NSLocalizedStringFromTable(key, @"StreamTarget", nil);
}

static UIColor *CardEmerald(void) {
    return [UIColor colorWithRed:52.0 / 255.0 green:211.0 / 255.0 blue:153.0 / 255.0 alpha:1.0]; // #34D399
}

static UIColor *CardEmeraldFill(void) {
    return [UIColor colorWithRed:32.0 / 255.0 green:104.0 / 255.0 blue:80.0 / 255.0 alpha:0.95]; // #206850
}

static UIColor *CardCoral(void) {
    return [UIColor colorWithRed:248.0 / 255.0 green:113.0 / 255.0 blue:113.0 / 255.0 alpha:1.0]; // #F87171
}

static void PinViewToEdges(UIView *child, UIView *parent) {
    child.translatesAutoresizingMaskIntoConstraints = NO;
    [NSLayoutConstraint activateConstraints:@[
        [child.topAnchor constraintEqualToAnchor:parent.topAnchor],
        [child.bottomAnchor constraintEqualToAnchor:parent.bottomAnchor],
        [child.leadingAnchor constraintEqualToAnchor:parent.leadingAnchor],
        [child.trailingAnchor constraintEqualToAnchor:parent.trailingAnchor],
    ]];
}

@implementation SLStreamPopoverCardViewController {
    SLStreamPopoverCardType _cardType;
    UIStoryboard *_storyboard;
    TemporaryHost *_host;

    UIButton *_scrimButton;
    UIView *_shadowContainer;
    UIView *_cardContainer;
    UIVisualEffectView *_blurView;
    UIView *_tintOverlay;
    UIView *_headerView;
    UIView *_bodyHost;

    // Gamepad card controls
    UISwitch *_gamepadSwitch;
    UIScrollView *_presetScrollView;
    UIStackView *_presetPillsStack;
    UISelectionFeedbackGenerator *_selectionHaptic;
    BOOL _isApplyingGamepadPreset;
    NSString *_lastPresetPillsSignature;

    // Shortcuts & Clipboard card controls
    UIView *_shortcutsQuickBar;
    UIView *_shortcutsContainer;
    NSLayoutConstraint *_shortcutsContainerTopToQuickBarConstraint;
    NSLayoutConstraint *_shortcutsContainerTopToBodyConstraint;
    BOOL _shortcutsQuickBarCollapsed;
    UIButton *_showDesktopButton;
    UIButton *_sendClipboardButton;
    UISwitch *_clipboardSyncSwitch;
    UILabel *_clipboardStatusLabel;
    KeyboardShortcutsViewController *_shortcutsVC;

    // Settings card child VC
    SettingsViewController *_settingsVC;
    BOOL _hasSavedSettingsOnClose;
}

- (instancetype)initWithCardType:(SLStreamPopoverCardType)cardType
                      storyboard:(UIStoryboard *)storyboard
                            host:(TemporaryHost *)host {
    if ((self = [super initWithNibName:nil bundle:nil])) {
        _cardType = cardType;
        _storyboard = storyboard;
        _host = host;
        _onScreenControlsAvailable = YES;
        _clipboardSyncEnabled = [SLClipboardSyncManager isClipboardSyncEnabled];
        _presentationContainerFrame = CGRectZero;
        _selectionHaptic = [[UISelectionFeedbackGenerator alloc] init];
    }
    return self;
}

- (SLStreamPopoverCardType)cardType {
    return _cardType;
}

- (SettingsViewController *)settingsViewController {
    return _settingsVC;
}

- (void)loadView {
    UIView *root = [[UIView alloc] initWithFrame:CGRectZero];
    root.backgroundColor = UIColor.clearColor;
    root.opaque = NO;
    root.accessibilityIdentifier = @"stream-popover-card-overlay";
    root.accessibilityViewIsModal = YES;
    self.view = root;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;

    // 1. Tap-outside dark scrim
    _scrimButton = [UIButton buttonWithType:UIButtonTypeCustom];
    _scrimButton.backgroundColor = [UIColor colorWithWhite:0.0 alpha:0.38];
    _scrimButton.accessibilityIdentifier = @"stream-popover-scrim";
    _scrimButton.accessibilityLabel = CardLocalized(@"settings.close");
    [_scrimButton addTarget:self action:@selector(handleDismissTapped) forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:_scrimButton];

    // 2. Shadow wrapper + rounded frosted dark-glass card container
    _shadowContainer = [[UIView alloc] initWithFrame:CGRectZero];
    _shadowContainer.backgroundColor = UIColor.clearColor;
    _shadowContainer.layer.shadowColor = UIColor.blackColor.CGColor;
    _shadowContainer.layer.shadowOpacity = 0.44;
    _shadowContainer.layer.shadowRadius = 24.0;
    _shadowContainer.layer.shadowOffset = CGSizeMake(0.0, 10.0);
    [self.view addSubview:_shadowContainer];

    _cardContainer = [[UIView alloc] initWithFrame:CGRectZero];
    _cardContainer.backgroundColor = UIColor.clearColor;
    _cardContainer.layer.cornerRadius = kCardCornerRadius;
    _cardContainer.clipsToBounds = YES;
    _cardContainer.layer.borderWidth = 0.75;
    _cardContainer.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.20].CGColor;
    _cardContainer.accessibilityIdentifier = [self accessibilityIdentifierForCardType:_cardType];
    [_shadowContainer addSubview:_cardContainer];

    _blurView = [[UIVisualEffectView alloc] initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemUltraThinMaterialDark]];
    _blurView.translatesAutoresizingMaskIntoConstraints = NO;
    [_cardContainer addSubview:_blurView];
    PinViewToEdges(_blurView, _cardContainer);

    _tintOverlay = [[UIView alloc] init];
    _tintOverlay.translatesAutoresizingMaskIntoConstraints = NO;
    _tintOverlay.backgroundColor = [UIColor colorWithRed:14.0 / 255.0 green:20.0 / 255.0 blue:18.0 / 255.0 alpha:0.68];
    _tintOverlay.userInteractionEnabled = NO;
    [_cardContainer addSubview:_tintOverlay];
    PinViewToEdges(_tintOverlay, _cardContainer);

    // 3. Shared Card Header
    [self buildHeader];

    // 4. Body container
    _bodyHost = [[UIView alloc] init];
    _bodyHost.translatesAutoresizingMaskIntoConstraints = NO;
    _bodyHost.backgroundColor = UIColor.clearColor;
    _bodyHost.clipsToBounds = YES;
    [_cardContainer addSubview:_bodyHost];

    [NSLayoutConstraint activateConstraints:@[
        [_headerView.topAnchor constraintEqualToAnchor:_cardContainer.topAnchor],
        [_headerView.leadingAnchor constraintEqualToAnchor:_cardContainer.leadingAnchor],
        [_headerView.trailingAnchor constraintEqualToAnchor:_cardContainer.trailingAnchor],
        [_headerView.heightAnchor constraintEqualToConstant:kCardHeaderHeight],

        [_bodyHost.topAnchor constraintEqualToAnchor:_headerView.bottomAnchor],
        [_bodyHost.leadingAnchor constraintEqualToAnchor:_cardContainer.leadingAnchor],
        [_bodyHost.trailingAnchor constraintEqualToAnchor:_cardContainer.trailingAnchor],
        [_bodyHost.bottomAnchor constraintEqualToAnchor:_cardContainer.bottomAnchor],
    ]];

    switch (_cardType) {
        case SLStreamPopoverCardTypeGamepad:
            [self buildGamepadCardBody];
            break;
        case SLStreamPopoverCardTypeShortcuts:
            [self buildShortcutsCardBody];
            break;
        case SLStreamPopoverCardTypeSettings:
            [self buildSettingsCardBody];
            break;
    }

    [SLKeyboardFrameTracker sharedTracker];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(keyboardFrameDidChange:)
                                               name:SLKeyboardFrameDidChangeNotification
                                             object:nil];
    if (_cardType == SLStreamPopoverCardTypeGamepad) {
        [NSNotificationCenter.defaultCenter addObserver:self
                                               selector:@selector(handleGamepadLayoutDidChange:)
                                                   name:VirtualGamepadLayoutDidChangeNotification
                                                 object:nil];
    }
}

- (void)detachChildViewController:(UIViewController *)child {
    if (child == nil) return;
    [child willMoveToParentViewController:nil];
    if (child.isViewLoaded) {
        [child.view removeFromSuperview];
    }
    [child removeFromParentViewController];
}

- (void)detachEmbeddedChildViewControllers {
    UIViewController *shortcuts = _shortcutsVC;
    _shortcutsVC = nil;
    if (shortcuts != nil) {
        [self detachChildViewController:shortcuts];
    }

    UIViewController *settings = _settingsVC;
    _settingsVC = nil;
    if (settings != nil) {
        [self detachChildViewController:settings];
    }
}

- (void)didMoveToParentViewController:(UIViewController *)parent {
    [super didMoveToParentViewController:parent];
    if (parent == nil) {
        [self detachEmbeddedChildViewControllers];
    }
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [self detachEmbeddedChildViewControllers];
}

- (NSString *)accessibilityIdentifierForCardType:(SLStreamPopoverCardType)type {
    switch (type) {
        case SLStreamPopoverCardTypeGamepad:   return @"stream-card-gamepad";
        case SLStreamPopoverCardTypeShortcuts: return @"stream-card-shortcuts";
        case SLStreamPopoverCardTypeSettings:  return @"stream-card-settings";
    }
}

#pragma mark - Header

- (UIButton *)makeHeaderCircleButtonWithSymbol:(NSString *)symbolName
                             accessibilityLabel:(NSString *)a11yLabel
                        accessibilityIdentifier:(NSString *)a11yId
                                         action:(SEL)action {
    UIButton *button = [UIButton buttonWithType:UIButtonTypeSystem];
    button.translatesAutoresizingMaskIntoConstraints = NO;
    UIImageSymbolConfiguration *cfg = [UIImageSymbolConfiguration configurationWithPointSize:13.0 weight:UIImageSymbolWeightSemibold];
    [button setImage:[UIImage systemImageNamed:symbolName withConfiguration:cfg] forState:UIControlStateNormal];
    button.tintColor = [UIColor colorWithWhite:1.0 alpha:0.88];
    button.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.10];
    button.layer.cornerRadius = 16.0;
    button.layer.borderWidth = 0.5;
    button.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.14].CGColor;
    button.accessibilityLabel = a11yLabel;
    button.accessibilityIdentifier = a11yId;
    [button addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    [NSLayoutConstraint activateConstraints:@[
        [button.widthAnchor constraintEqualToConstant:32.0],
        [button.heightAnchor constraintEqualToConstant:32.0],
    ]];
    return button;
}

- (void)buildHeader {
    _headerView = [[UIView alloc] init];
    _headerView.translatesAutoresizingMaskIntoConstraints = NO;
    _headerView.backgroundColor = UIColor.clearColor;
    [_cardContainer addSubview:_headerView];

    NSString *symbolName = @"slider.horizontal.3";
    NSString *titleText = CardLocalized(@"settings.title");
    if (_cardType == SLStreamPopoverCardTypeGamepad) {
        symbolName = @"gamecontroller.fill";
        titleText = CardLocalized(@"radial.gamepad.title");
    } else if (_cardType == SLStreamPopoverCardTypeShortcuts) {
        symbolName = @"command";
        titleText = CardLocalized(@"radial.shortcuts.title");
    }

    UIImageSymbolConfiguration *iconCfg = [UIImageSymbolConfiguration configurationWithPointSize:16.0 weight:UIImageSymbolWeightSemibold];
    UIImageView *iconView = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:symbolName withConfiguration:iconCfg]];
    iconView.translatesAutoresizingMaskIntoConstraints = NO;
    iconView.tintColor = CardEmerald();
    iconView.contentMode = UIViewContentModeScaleAspectFit;

    UILabel *titleLabel = [[UILabel alloc] init];
    titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    titleLabel.text = titleText;
    titleLabel.font = [UIFont systemFontOfSize:16.5 weight:UIFontWeightSemibold];
    titleLabel.textColor = UIColor.whiteColor;
    titleLabel.accessibilityTraits = UIAccessibilityTraitHeader;

    UIButton *closeButton = [self makeHeaderCircleButtonWithSymbol:@"xmark"
                                                accessibilityLabel:CardLocalized(@"settings.close")
                                           accessibilityIdentifier:@"stream-card-close"
                                                            action:@selector(handleDismissTapped)];

    UIStackView *trailingStack = [[UIStackView alloc] init];
    trailingStack.translatesAutoresizingMaskIntoConstraints = NO;
    trailingStack.axis = UILayoutConstraintAxisHorizontal;
    trailingStack.spacing = 8.0;
    trailingStack.alignment = UIStackViewAlignmentCenter;

    if (_cardType == SLStreamPopoverCardTypeSettings) {
        UIButton *rotateButton = [self makeHeaderCircleButtonWithSymbol:@"rotate.right"
                                                     accessibilityLabel:CardLocalized(@"sidebar.rotate_screen")
                                                accessibilityIdentifier:@"stream-card-rotate-screen"
                                                                 action:@selector(handleRotateScreenTapped)];
        [trailingStack addArrangedSubview:rotateButton];
    }
    [trailingStack addArrangedSubview:closeButton];

    UIView *divider = [[UIView alloc] init];
    divider.translatesAutoresizingMaskIntoConstraints = NO;
    divider.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.12];

    [_headerView addSubview:iconView];
    [_headerView addSubview:titleLabel];
    [_headerView addSubview:trailingStack];
    [_headerView addSubview:divider];

    [NSLayoutConstraint activateConstraints:@[
        [iconView.leadingAnchor constraintEqualToAnchor:_headerView.leadingAnchor constant:16.0],
        [iconView.centerYAnchor constraintEqualToAnchor:_headerView.centerYAnchor],
        [iconView.widthAnchor constraintEqualToConstant:20.0],
        [iconView.heightAnchor constraintEqualToConstant:20.0],

        [titleLabel.leadingAnchor constraintEqualToAnchor:iconView.trailingAnchor constant:9.0],
        [titleLabel.centerYAnchor constraintEqualToAnchor:_headerView.centerYAnchor],
        [titleLabel.trailingAnchor constraintLessThanOrEqualToAnchor:trailingStack.leadingAnchor constant:-10.0],

        [trailingStack.trailingAnchor constraintEqualToAnchor:_headerView.trailingAnchor constant:-14.0],
        [trailingStack.centerYAnchor constraintEqualToAnchor:_headerView.centerYAnchor],

        [divider.leadingAnchor constraintEqualToAnchor:_headerView.leadingAnchor],
        [divider.trailingAnchor constraintEqualToAnchor:_headerView.trailingAnchor],
        [divider.bottomAnchor constraintEqualToAnchor:_headerView.bottomAnchor],
        [divider.heightAnchor constraintEqualToConstant:0.5],
    ]];
}

#pragma mark - 1. Gamepad Mini Card

- (void)buildGamepadCardBody {
    UIScrollView *bodyScroll = [[UIScrollView alloc] init];
    bodyScroll.translatesAutoresizingMaskIntoConstraints = NO;
    bodyScroll.showsVerticalScrollIndicator = NO;
    bodyScroll.alwaysBounceVertical = NO;
    bodyScroll.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
    [_bodyHost addSubview:bodyScroll];
    PinViewToEdges(bodyScroll, _bodyHost);

    UIStackView *stack = [[UIStackView alloc] init];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 14.0;
    [bodyScroll addSubview:stack];

    [NSLayoutConstraint activateConstraints:@[
        [stack.topAnchor constraintEqualToAnchor:bodyScroll.contentLayoutGuide.topAnchor constant:14.0],
        [stack.leadingAnchor constraintEqualToAnchor:bodyScroll.contentLayoutGuide.leadingAnchor constant:16.0],
        [stack.trailingAnchor constraintEqualToAnchor:bodyScroll.contentLayoutGuide.trailingAnchor constant:-16.0],
        [stack.bottomAnchor constraintEqualToAnchor:bodyScroll.contentLayoutGuide.bottomAnchor constant:-16.0],
        [stack.widthAnchor constraintEqualToAnchor:bodyScroll.frameLayoutGuide.widthAnchor constant:-32.0],
    ]];

    // Row 1: Show / Hide Virtual Gamepad toggle card
    UIView *toggleRow = [[UIView alloc] init];
    toggleRow.translatesAutoresizingMaskIntoConstraints = NO;
    toggleRow.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.07];
    toggleRow.layer.cornerRadius = 14.0;
    toggleRow.layer.borderWidth = 0.5;
    toggleRow.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.12].CGColor;

    UILabel *toggleLabel = [[UILabel alloc] init];
    toggleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    toggleLabel.text = CardLocalized(@"radial.gamepad.show_toggle");
    toggleLabel.font = [UIFont systemFontOfSize:15.0 weight:UIFontWeightMedium];
    toggleLabel.textColor = UIColor.whiteColor;

    _gamepadSwitch = [[UISwitch alloc] init];
    _gamepadSwitch.translatesAutoresizingMaskIntoConstraints = NO;
    _gamepadSwitch.onTintColor = CardEmerald();
    _gamepadSwitch.on = self.gamepadEnabled;
    _gamepadSwitch.accessibilityIdentifier = @"gamepad-card-toggle-switch";
    [_gamepadSwitch addTarget:self action:@selector(handleGamepadSwitchChanged:) forControlEvents:UIControlEventValueChanged];

    [toggleRow addSubview:toggleLabel];
    [toggleRow addSubview:_gamepadSwitch];
    [NSLayoutConstraint activateConstraints:@[
        [toggleRow.heightAnchor constraintGreaterThanOrEqualToConstant:52.0],
        [toggleLabel.leadingAnchor constraintEqualToAnchor:toggleRow.leadingAnchor constant:14.0],
        [toggleLabel.centerYAnchor constraintEqualToAnchor:toggleRow.centerYAnchor],
        [toggleLabel.trailingAnchor constraintLessThanOrEqualToAnchor:_gamepadSwitch.leadingAnchor constant:-10.0],
        [_gamepadSwitch.trailingAnchor constraintEqualToAnchor:toggleRow.trailingAnchor constant:-12.0],
        [_gamepadSwitch.centerYAnchor constraintEqualToAnchor:toggleRow.centerYAnchor],
    ]];
    [stack addArrangedSubview:toggleRow];

    // Row 2: Horizontal scrollable preset pills
    UIStackView *presetSection = [[UIStackView alloc] init];
    presetSection.axis = UILayoutConstraintAxisVertical;
    presetSection.spacing = 8.0;

    UILabel *presetHeader = [[UILabel alloc] init];
    presetHeader.text = CardLocalized(@"radial.gamepad.presets_header");
    presetHeader.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightSemibold];
    presetHeader.textColor = [UIColor colorWithWhite:1.0 alpha:0.60];
    [presetSection addArrangedSubview:presetHeader];

    _presetScrollView = [[UIScrollView alloc] init];
    _presetScrollView.translatesAutoresizingMaskIntoConstraints = NO;
    _presetScrollView.showsHorizontalScrollIndicator = NO;
    _presetScrollView.alwaysBounceHorizontal = YES;
    _presetScrollView.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
    [_presetScrollView.heightAnchor constraintEqualToConstant:36.0].active = YES;

    _presetPillsStack = [[UIStackView alloc] init];
    _presetPillsStack.translatesAutoresizingMaskIntoConstraints = NO;
    _presetPillsStack.axis = UILayoutConstraintAxisHorizontal;
    _presetPillsStack.spacing = 8.0;
    _presetPillsStack.alignment = UIStackViewAlignmentCenter;
    [_presetScrollView addSubview:_presetPillsStack];

    [NSLayoutConstraint activateConstraints:@[
        [_presetPillsStack.topAnchor constraintEqualToAnchor:_presetScrollView.contentLayoutGuide.topAnchor],
        [_presetPillsStack.bottomAnchor constraintEqualToAnchor:_presetScrollView.contentLayoutGuide.bottomAnchor],
        [_presetPillsStack.leadingAnchor constraintEqualToAnchor:_presetScrollView.contentLayoutGuide.leadingAnchor],
        [_presetPillsStack.trailingAnchor constraintEqualToAnchor:_presetScrollView.contentLayoutGuide.trailingAnchor],
        [_presetPillsStack.heightAnchor constraintEqualToAnchor:_presetScrollView.frameLayoutGuide.heightAnchor],
    ]];

    [presetSection addArrangedSubview:_presetScrollView];
    [stack addArrangedSubview:presetSection];

    [self rebuildGamepadPresetPills];

    // Row 3: Primary Emerald CTA Button ("Edit Gamepad Layout & Macros")
    UIButton *editButton = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration *editConfig = [UIButtonConfiguration filledButtonConfiguration];
    editConfig.title = CardLocalized(@"radial.gamepad.edit_layout");
    editConfig.image = [UIImage systemImageNamed:@"square.and.pencil"];
    editConfig.imagePadding = 8.0;
    editConfig.baseBackgroundColor = CardEmeraldFill();
    editConfig.baseForegroundColor = UIColor.whiteColor;
    editConfig.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    editConfig.contentInsets = NSDirectionalEdgeInsetsMake(12.0, 14.0, 12.0, 14.0);
    editConfig.titleTextAttributesTransformer = ^NSDictionary<NSAttributedStringKey, id> *(NSDictionary<NSAttributedStringKey, id> *attrs) {
        NSMutableDictionary *updated = [attrs mutableCopy];
        updated[NSFontAttributeName] = [UIFont systemFontOfSize:15.0 weight:UIFontWeightSemibold];
        return updated;
    };
    editButton.configuration = editConfig;
    editButton.layer.cornerRadius = 14.0;
    editButton.layer.borderWidth = 0.75;
    editButton.layer.borderColor = [CardEmerald() colorWithAlphaComponent:0.55].CGColor;
    editButton.clipsToBounds = YES;
    editButton.accessibilityIdentifier = @"gamepad-card-edit-layout";
    [editButton.heightAnchor constraintGreaterThanOrEqualToConstant:46.0].active = YES;
    [editButton addTarget:self action:@selector(handleEditGamepadLayoutTapped) forControlEvents:UIControlEventTouchUpInside];
    [stack addArrangedSubview:editButton];
}

- (UIButton *)makePresetPillWithTitle:(NSString *)title
                             selected:(BOOL)selected
              accessibilityIdentifier:(NSString *)a11yId
                              handler:(void (^)(void))handler {
    UIButton *pill = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration *cfg = [UIButtonConfiguration plainButtonConfiguration];
    cfg.title = title;
    cfg.contentInsets = NSDirectionalEdgeInsetsMake(6.0, 13.0, 6.0, 13.0);
    cfg.baseForegroundColor = selected ? CardEmerald() : [UIColor colorWithWhite:1.0 alpha:0.84];
    cfg.titleTextAttributesTransformer = ^NSDictionary<NSAttributedStringKey, id> *(NSDictionary<NSAttributedStringKey, id> *attrs) {
        NSMutableDictionary *updated = [attrs mutableCopy];
        updated[NSFontAttributeName] = [UIFont systemFontOfSize:13.0 weight:selected ? UIFontWeightSemibold : UIFontWeightMedium];
        return updated;
    };
    pill.configuration = cfg;
    pill.backgroundColor = selected ? [CardEmerald() colorWithAlphaComponent:0.20] : [UIColor colorWithWhite:1.0 alpha:0.08];
    pill.layer.cornerRadius = 17.0;
    pill.layer.borderWidth = selected ? 1.0 : 0.5;
    pill.layer.borderColor = selected ? CardEmerald().CGColor : [UIColor colorWithWhite:1.0 alpha:0.14].CGColor;
    pill.accessibilityIdentifier = a11yId;
    pill.accessibilityTraits = UIAccessibilityTraitButton | (selected ? UIAccessibilityTraitSelected : 0);
    [pill.heightAnchor constraintEqualToConstant:34.0].active = YES;
    [pill setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [pill addAction:[UIAction actionWithHandler:^(__kindof UIAction * _Nonnull action) {
        (void)action;
        if (handler) handler();
    }] forControlEvents:UIControlEventTouchUpInside];
    return pill;
}

- (void)rebuildGamepadPresetPills {
    if (_presetPillsStack == nil) return;

    VirtualGamepadLayout *layout = [[VirtualGamepadLayoutStore sharedStore] loadLayout];
    CGSize refSize = self.view.bounds.size;
    if (refSize.width <= 0.0 || refSize.height <= 0.0) {
        refSize = self.presentationContainerFrame.size;
    }
    VirtualGamepadOrientation orientation = [VirtualGamepadLayout orientationForSize:refSize];
    VirtualGamepadProfile *activeProfile = [layout profileForOrientation:orientation];
    NSString *activeCustomId = layout.activeCustomPresetId;
    NSString *activeBuiltInId = (activeCustomId.length == 0) ? activeProfile.presetIdentifier : nil;

    NSMutableString *signature = [NSMutableString stringWithFormat:@"c:%@|b:%@", activeCustomId ?: @"", activeBuiltInId ?: @""];
    for (VirtualGamepadCustomPreset *preset in layout.customPresets) {
        [signature appendFormat:@"|%@=%@", preset.presetId ?: @"", preset.name ?: @""];
    }
    if (_presetPillsStack.arrangedSubviews.count > 0 && [_lastPresetPillsSignature isEqualToString:signature]) {
        return;
    }
    _lastPresetPillsSignature = [signature copy];

    for (UIView *sub in [_presetPillsStack.arrangedSubviews copy]) {
        [_presetPillsStack removeArrangedSubview:sub];
        [sub removeFromSuperview];
    }

    __weak typeof(self) weakSelf = self;

    // 1. User's custom named presets first for quick access (if any)
    for (VirtualGamepadCustomPreset *preset in layout.customPresets) {
        NSString *presetId = [preset.presetId copy];
        BOOL selected = (activeCustomId.length > 0 && [activeCustomId isEqualToString:presetId]);
        UIButton *pill = [self makePresetPillWithTitle:preset.name
                                              selected:selected
                               accessibilityIdentifier:[@"gamepad-preset-custom-" stringByAppendingString:presetId]
                                               handler:^{
            SLStreamPopoverCardViewController *strongSelf = weakSelf;
            if (!strongSelf) return;
            VirtualGamepadLayoutStore *store = [VirtualGamepadLayoutStore sharedStore];
            VirtualGamepadLayout *latest = [store loadLayout];
            if ([latest applyCustomPresetWithId:presetId]) {
                strongSelf->_isApplyingGamepadPreset = YES;
                [store saveLayout:latest];
                strongSelf->_isApplyingGamepadPreset = NO;
                [strongSelf->_selectionHaptic selectionChanged];
                if (strongSelf.onGamepadPresetApplied) strongSelf.onGamepadPresetApplied();
                [strongSelf rebuildGamepadPresetPills];
            }
        }];
        [_presetPillsStack addArrangedSubview:pill];
    }

    // 2. Built-in presets
    NSArray<NSDictionary *> *builtIns = @[
        @{@"preset": @(VirtualGamepadPresetDefault),   @"id": @"default",    @"key": @"gamepad.layout.preset.default"},
        @{@"preset": @(VirtualGamepadPresetCompact),   @"id": @"compact",    @"key": @"gamepad.layout.preset.compact"},
        @{@"preset": @(VirtualGamepadPresetFPSAction), @"id": @"fps_action", @"key": @"gamepad.layout.preset.fps_action"},
        @{@"preset": @(VirtualGamepadPresetMinimal),   @"id": @"minimal",    @"key": @"gamepad.layout.preset.minimal"},
    ];
    for (NSDictionary *entry in builtIns) {
        VirtualGamepadPreset presetEnum = (VirtualGamepadPreset)[entry[@"preset"] integerValue];
        NSString *presetIdentifier = entry[@"id"];
        NSString *title = CardLocalized(entry[@"key"]);
        BOOL selected = (activeBuiltInId != nil && [activeBuiltInId isEqualToString:presetIdentifier]);
        UIButton *pill = [self makePresetPillWithTitle:title
                                              selected:selected
                               accessibilityIdentifier:[@"gamepad-preset-builtin-" stringByAppendingString:presetIdentifier]
                                               handler:^{
            SLStreamPopoverCardViewController *strongSelf = weakSelf;
            if (!strongSelf) return;
            VirtualGamepadLayoutStore *store = [VirtualGamepadLayoutStore sharedStore];
            VirtualGamepadLayout *latest = [store loadLayout];
            [latest applyPreset:presetEnum forOrientation:VirtualGamepadOrientationLandscape];
            [latest applyPreset:presetEnum forOrientation:VirtualGamepadOrientationPortrait];
            latest.activeCustomPresetId = nil;
            strongSelf->_isApplyingGamepadPreset = YES;
            [store saveLayout:latest];
            strongSelf->_isApplyingGamepadPreset = NO;
            [strongSelf->_selectionHaptic selectionChanged];
            if (strongSelf.onGamepadPresetApplied) strongSelf.onGamepadPresetApplied();
            [strongSelf rebuildGamepadPresetPills];
        }];
        [_presetPillsStack addArrangedSubview:pill];
    }
}

- (void)handleGamepadLayoutDidChange:(NSNotification *)notification {
    (void)notification;
    if (_cardType == SLStreamPopoverCardTypeGamepad && !_isApplyingGamepadPreset) {
        [self rebuildGamepadPresetPills];
    }
}

- (void)setGamepadEnabled:(BOOL)gamepadEnabled {
    _gamepadEnabled = gamepadEnabled;
    if (_gamepadSwitch != nil && _gamepadSwitch.isOn != gamepadEnabled) {
        [_gamepadSwitch setOn:gamepadEnabled animated:YES];
    }
}

- (void)handleGamepadSwitchChanged:(UISwitch *)sender {
    _gamepadEnabled = sender.isOn;
    if (self.onGamepadEnabledChanged) {
        self.onGamepadEnabledChanged(sender.isOn);
    }
}

- (void)handleEditGamepadLayoutTapped {
    if (self.onEditGamepadLayout) {
        self.onEditGamepadLayout();
    }
}

#pragma mark - 2. Shortcuts & Clipboard Card

- (UIButton *)makeQuickActionButtonWithTitle:(NSString *)title
                                      symbol:(NSString *)symbolName
                     accessibilityIdentifier:(NSString *)a11yId
                                      action:(SEL)action {
    UIButton *btn = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration *cfg = [UIButtonConfiguration plainButtonConfiguration];
    cfg.title = title;
    UIImageSymbolConfiguration *symCfg = [UIImageSymbolConfiguration configurationWithPointSize:14.0 weight:UIImageSymbolWeightMedium];
    cfg.image = [UIImage systemImageNamed:symbolName withConfiguration:symCfg];
    cfg.imagePadding = 6.0;
    cfg.baseForegroundColor = UIColor.whiteColor;
    cfg.contentInsets = NSDirectionalEdgeInsetsMake(8.0, 10.0, 8.0, 10.0);
    cfg.titleTextAttributesTransformer = ^NSDictionary<NSAttributedStringKey, id> *(NSDictionary<NSAttributedStringKey, id> *attrs) {
        NSMutableDictionary *updated = [attrs mutableCopy];
        updated[NSFontAttributeName] = [UIFont systemFontOfSize:13.5 weight:UIFontWeightMedium];
        return updated;
    };
    btn.configuration = cfg;
    btn.titleLabel.numberOfLines = 1;
    btn.titleLabel.adjustsFontSizeToFitWidth = YES;
    btn.titleLabel.minimumScaleFactor = 0.78;
    btn.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.09];
    btn.layer.cornerRadius = 12.0;
    btn.layer.borderWidth = 0.5;
    btn.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.15].CGColor;
    btn.accessibilityIdentifier = a11yId;
    [btn.heightAnchor constraintEqualToConstant:40.0].active = YES;
    [btn addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    return btn;
}

- (void)buildShortcutsCardBody {
    [self detachEmbeddedChildViewControllers];

    UIView *quickBar = [[UIView alloc] init];
    quickBar.translatesAutoresizingMaskIntoConstraints = NO;
    quickBar.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.03];
    quickBar.clipsToBounds = YES;
    [_bodyHost addSubview:quickBar];
    _shortcutsQuickBar = quickBar;

    _showDesktopButton = [self makeQuickActionButtonWithTitle:CardLocalized(@"sidebar.desktop")
                                                       symbol:@"macwindow"
                                      accessibilityIdentifier:@"shortcuts-card-show-desktop"
                                                       action:@selector(handleShowDesktopTapped)];
    _sendClipboardButton = [self makeQuickActionButtonWithTitle:CardLocalized(@"radial.shortcuts.send_clipboard")
                                                         symbol:@"doc.on.clipboard"
                                        accessibilityIdentifier:@"shortcuts-card-send-clipboard"
                                                         action:@selector(handleSendClipboardTapped)];

    UIStackView *buttonsRow = [[UIStackView alloc] initWithArrangedSubviews:@[_showDesktopButton, _sendClipboardButton]];
    buttonsRow.axis = UILayoutConstraintAxisHorizontal;
    buttonsRow.distribution = UIStackViewDistributionFillEqually;
    buttonsRow.spacing = 10.0;

    // Clipboard Auto-Sync toggle row
    UILabel *syncLabel = [[UILabel alloc] init];
    syncLabel.text = CardLocalized(@"radial.shortcuts.clipboard_auto_sync");
    syncLabel.font = [UIFont systemFontOfSize:13.5 weight:UIFontWeightMedium];
    syncLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.86];

    _clipboardSyncSwitch = [[UISwitch alloc] init];
    _clipboardSyncSwitch.onTintColor = CardEmerald();
    _clipboardSyncSwitch.on = self.clipboardSyncEnabled;
    _clipboardSyncSwitch.transform = CGAffineTransformMakeScale(0.84, 0.84);
    _clipboardSyncSwitch.accessibilityIdentifier = @"shortcuts-card-clipboard-sync-switch";
    [_clipboardSyncSwitch addTarget:self action:@selector(handleClipboardSyncSwitchChanged:) forControlEvents:UIControlEventValueChanged];

    UIStackView *syncRow = [[UIStackView alloc] initWithArrangedSubviews:@[syncLabel, _clipboardSyncSwitch]];
    syncRow.axis = UILayoutConstraintAxisHorizontal;
    syncRow.alignment = UIStackViewAlignmentCenter;
    syncRow.spacing = 8.0;

    _clipboardStatusLabel = [[UILabel alloc] init];
    _clipboardStatusLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightRegular];
    _clipboardStatusLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.65];
    _clipboardStatusLabel.numberOfLines = 2;
    _clipboardStatusLabel.hidden = YES;
    _clipboardStatusLabel.accessibilityIdentifier = @"shortcuts-card-clipboard-status";

    UIStackView *quickStack = [[UIStackView alloc] initWithArrangedSubviews:@[buttonsRow, syncRow, _clipboardStatusLabel]];
    quickStack.translatesAutoresizingMaskIntoConstraints = NO;
    quickStack.axis = UILayoutConstraintAxisVertical;
    quickStack.spacing = 8.0;
    [quickBar addSubview:quickStack];

    UIView *divider = [[UIView alloc] init];
    divider.translatesAutoresizingMaskIntoConstraints = NO;
    divider.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.12];
    [quickBar addSubview:divider];

    UIView *shortcutsContainer = [[UIView alloc] init];
    shortcutsContainer.translatesAutoresizingMaskIntoConstraints = NO;
    shortcutsContainer.backgroundColor = UIColor.clearColor;
    shortcutsContainer.clipsToBounds = YES;
    [_bodyHost addSubview:shortcutsContainer];
    _shortcutsContainer = shortcutsContainer;

    _shortcutsQuickBarCollapsed = NO;
    _shortcutsContainerTopToQuickBarConstraint = [shortcutsContainer.topAnchor constraintEqualToAnchor:quickBar.bottomAnchor];
    _shortcutsContainerTopToBodyConstraint = [shortcutsContainer.topAnchor constraintEqualToAnchor:_bodyHost.topAnchor];

    [NSLayoutConstraint activateConstraints:@[
        [quickBar.topAnchor constraintEqualToAnchor:_bodyHost.topAnchor],
        [quickBar.leadingAnchor constraintEqualToAnchor:_bodyHost.leadingAnchor],
        [quickBar.trailingAnchor constraintEqualToAnchor:_bodyHost.trailingAnchor],

        [quickStack.topAnchor constraintEqualToAnchor:quickBar.topAnchor constant:12.0],
        [quickStack.leadingAnchor constraintEqualToAnchor:quickBar.leadingAnchor constant:16.0],
        [quickStack.trailingAnchor constraintEqualToAnchor:quickBar.trailingAnchor constant:-16.0],
        [quickStack.bottomAnchor constraintEqualToAnchor:quickBar.bottomAnchor constant:-10.0],

        [divider.leadingAnchor constraintEqualToAnchor:quickBar.leadingAnchor],
        [divider.trailingAnchor constraintEqualToAnchor:quickBar.trailingAnchor],
        [divider.bottomAnchor constraintEqualToAnchor:quickBar.bottomAnchor],
        [divider.heightAnchor constraintEqualToConstant:0.5],

        _shortcutsContainerTopToQuickBarConstraint,
        [shortcutsContainer.leadingAnchor constraintEqualToAnchor:_bodyHost.leadingAnchor],
        [shortcutsContainer.trailingAnchor constraintEqualToAnchor:_bodyHost.trailingAnchor],
        [shortcutsContainer.bottomAnchor constraintEqualToAnchor:_bodyHost.bottomAnchor],
    ]];

    // Embed existing KeyboardShortcutsViewController with zero regressions
    _shortcutsVC = [[KeyboardShortcutsViewController alloc] initWithHostPlatform:_host.hostPlatform];
    __weak typeof(self) weakSelf = self;
    _shortcutsVC.shortcutHandler = ^(KeyboardShortcut *shortcut) {
        if (weakSelf.onKeyboardShortcut) weakSelf.onKeyboardShortcut(shortcut);
    };
    _shortcutsVC.editingHandler = ^{
        if (weakSelf.onShortcutEditing) weakSelf.onShortcutEditing();
    };
    [self addChildViewController:_shortcutsVC];
    [shortcutsContainer addSubview:_shortcutsVC.view];
    _shortcutsVC.view.backgroundColor = UIColor.clearColor;
    PinViewToEdges(_shortcutsVC.view, shortcutsContainer);
    [_shortcutsVC didMoveToParentViewController:self];
}

- (void)handleShowDesktopTapped {
    [_selectionHaptic selectionChanged];
    KeyboardShortcut *shortcut = [KeyboardShortcut showDesktopShortcutForHostPlatform:_host.hostPlatform];
    if (shortcut != nil && self.onKeyboardShortcut) {
        self.onKeyboardShortcut(shortcut);
    }
}

- (void)handleSendClipboardTapped {
    if (self.onSendClipboard == nil) return;
    [_selectionHaptic selectionChanged];
    _sendClipboardButton.enabled = NO;
    _clipboardStatusLabel.text = CardLocalized(@"clipboard.sending");
    _clipboardStatusLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.65];
    _clipboardStatusLabel.hidden = NO;
    __weak typeof(self) weakSelf = self;
    self.onSendClipboard(^(NSString *statusMessage, BOOL isError) {
        dispatch_async(dispatch_get_main_queue(), ^{
            SLStreamPopoverCardViewController *strongSelf = weakSelf;
            if (!strongSelf) return;
            strongSelf->_sendClipboardButton.enabled = YES;
            strongSelf->_clipboardStatusLabel.text = statusMessage;
            strongSelf->_clipboardStatusLabel.textColor = isError ? CardCoral() : CardEmerald();
            strongSelf->_clipboardStatusLabel.hidden = (statusMessage.length == 0);
        });
    });
}

- (void)handleClipboardSyncSwitchChanged:(UISwitch *)sender {
    _clipboardSyncEnabled = sender.isOn;
    if (self.onClipboardSyncChanged) {
        self.onClipboardSyncChanged(sender.isOn);
    }
}

#pragma mark - 3. Stream Settings Card

- (void)buildSettingsCardBody {
    [self detachEmbeddedChildViewControllers];
    if (_storyboard == nil) {
        return;
    }
    _settingsVC = [_storyboard instantiateViewControllerWithIdentifier:@"settingsFrame"];
    _settingsVC.streaming = YES;
    _settingsVC.usesFullBounds = YES;
    _settingsVC.hostPlatform = _host.hostPlatform;
    _settingsVC.remoteRoute = self.remoteRoute;
    _settingsVC.onScreenControlsAvailable = self.onScreenControlsAvailable;
    _settingsVC.clipboardSyncEnabled = self.clipboardSyncEnabled;
    _settingsVC.micStatusSnapshot = self.micStatusSnapshot;

    __weak typeof(self) weakSelf = self;
    _settingsVC.changeHandler = ^{
        if (weakSelf.onSettingsChanged) weakSelf.onSettingsChanged();
    };
    _settingsVC.customizeGamepadLayoutHandler = ^{
        if (weakSelf.onEditGamepadLayout) weakSelf.onEditGamepadLayout();
    };
    _settingsVC.bitrateInteractionStartedHandler = ^{
        if (weakSelf.onBitrateInteractionStarted) weakSelf.onBitrateInteractionStarted();
    };
    _settingsVC.videoSettingsChanged = ^(ManualVideoSettings *settings, ManualVideoFields fields) {
        if (weakSelf.onVideoSettingsChanged) weakSelf.onVideoSettingsChanged(settings, fields);
    };
    _settingsVC.clipboardSyncChangedHandler = ^(BOOL enabled) {
        if (weakSelf.onClipboardSyncChanged) weakSelf.onClipboardSyncChanged(enabled);
    };
    _settingsVC.sendClipboardHandler = ^(void (^completion)(NSString *statusMessage, BOOL isError)) {
        if (weakSelf.onSendClipboard) weakSelf.onSendClipboard(completion);
    };
    _settingsVC.sendClipboardTextHandler = ^(NSString *text, void (^completion)(NSString *statusMessage, BOOL isError)) {
        if (weakSelf.onSendClipboardText) weakSelf.onSendClipboardText(text, completion);
    };
    _settingsVC.micModeChangedHandler = ^(SLMicMode mode) {
        if (weakSelf.onMicModeChanged) weakSelf.onMicModeChanged(mode);
    };
    _settingsVC.micToggleMuteOrManualHandler = ^{
        if (weakSelf.onMicToggleMuteOrManual) weakSelf.onMicToggleMuteOrManual();
    };
    _settingsVC.micKeepBluetoothA2DPChangedHandler = ^(BOOL keepA2DP) {
        if (weakSelf.onMicKeepBluetoothA2DPChanged) weakSelf.onMicKeepBluetoothA2DPChanged(keepA2DP);
    };

    [self addChildViewController:_settingsVC];
    [_bodyHost addSubview:_settingsVC.view];
    _settingsVC.view.backgroundColor = UIColor.clearColor;
    _settingsVC.scrollView.backgroundColor = UIColor.clearColor;
    PinViewToEdges(_settingsVC.view, _bodyHost);
    [_settingsVC didMoveToParentViewController:self];
}

- (void)handleRotateScreenTapped {
    if (self.onRotateScreen) {
        self.onRotateScreen();
    }
}

#pragma mark - Live State Forwarding

- (void)saveSettingsIfNeeded {
    if (_hasSavedSettingsOnClose) return;
    if (_settingsVC != nil && _settingsVC.isViewLoaded) {
        _hasSavedSettingsOnClose = YES;
        [_settingsVC saveSettings];
        if (self.onSettingsChanged) {
            self.onSettingsChanged();
        }
    }
}

- (void)setOnScreenControlsAvailable:(BOOL)onScreenControlsAvailable {
    _onScreenControlsAvailable = onScreenControlsAvailable;
    _settingsVC.onScreenControlsAvailable = onScreenControlsAvailable;
}

- (void)setRemoteRoute:(BOOL)remoteRoute {
    _remoteRoute = remoteRoute;
    _settingsVC.remoteRoute = remoteRoute;
}

- (void)setClipboardSyncEnabled:(BOOL)clipboardSyncEnabled {
    _clipboardSyncEnabled = clipboardSyncEnabled;
    _settingsVC.clipboardSyncEnabled = clipboardSyncEnabled;
    if (_clipboardSyncSwitch != nil && _clipboardSyncSwitch.isOn != clipboardSyncEnabled) {
        [_clipboardSyncSwitch setOn:clipboardSyncEnabled animated:YES];
    }
}

- (void)updateClipboardSyncEnabled:(BOOL)enabled statusMessage:(NSString *)message isError:(BOOL)isError {
    self.clipboardSyncEnabled = enabled;
    [_settingsVC updateClipboardSyncEnabled:enabled statusMessage:message isError:isError];
    if (_clipboardStatusLabel != nil && message.length > 0) {
        _clipboardStatusLabel.text = message;
        _clipboardStatusLabel.textColor = isError ? CardCoral() : CardEmerald();
        _clipboardStatusLabel.hidden = NO;
    }
}

- (void)setMicStatusSnapshot:(SLMicStatusSnapshot *)micStatusSnapshot {
    _micStatusSnapshot = [micStatusSnapshot copy];
    _settingsVC.micStatusSnapshot = _micStatusSnapshot;
}

- (void)updateMicStatusSnapshot:(SLMicStatusSnapshot *)snapshot {
    _micStatusSnapshot = [snapshot copy];
    [_settingsVC updateMicStatusSnapshot:snapshot];
}

- (void)updateManualVideoSettings:(ManualVideoSettings *)settings
                        available:(BOOL)available
                         updating:(BOOL)updating
                          message:(NSString *)message
                          isError:(BOOL)isError
           confirmedBitrateBudget:(NSInteger)confirmedBitrateBudget {
    [_settingsVC updateManualVideoSettings:settings
                                 available:available
                                  updating:updating
                                   message:message
                                   isError:isError
                    confirmedBitrateBudget:confirmedBitrateBudget];
}

#pragma mark - Responsive Centering & Keyboard Avoidance

- (void)setPresentationContainerFrame:(CGRect)presentationContainerFrame {
    if (CGRectEqualToRect(_presentationContainerFrame, presentationContainerFrame)) return;
    _presentationContainerFrame = presentationContainerFrame;
    [self.viewIfLoaded setNeedsLayout];
}

- (void)keyboardFrameDidChange:(NSNotification *)notification {
    if (!self.isViewLoaded) return;
    [self.view setNeedsLayout];
    NSTimeInterval duration = [notification.userInfo[UIKeyboardAnimationDurationUserInfoKey] doubleValue];
    if (duration > 0.0 && self.view.window != nil) {
        NSInteger curve = [notification.userInfo[UIKeyboardAnimationCurveUserInfoKey] integerValue];
        UIViewAnimationOptions options = ((UIViewAnimationOptions)curve << 16) | UIViewAnimationOptionBeginFromCurrentState;
        [UIView animateWithDuration:duration delay:0.0 options:options animations:^{
            [self.view layoutIfNeeded];
        } completion:nil];
    }
}

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    _scrimButton.frame = self.view.bounds;

    CGRect container = CGRectIsEmpty(self.presentationContainerFrame)
        ? self.view.safeAreaLayoutGuide.layoutFrame
        : self.presentationContainerFrame;
    if (CGRectIsEmpty(container)) {
        container = self.view.bounds;
    }

    // Avoid active keyboard cleanly without UIKit keyboardLayoutGuide
    CGRect keyboard = [SLKeyboardFrameTracker.sharedTracker effectiveKeyboardLayoutFrameInView:self.view];
    BOOL keyboardVisible = (keyboard.size.height > self.view.safeAreaInsets.bottom + 1.0 && CGRectIntersectsRect(container, keyboard));
    if (keyboardVisible) {
        CGFloat maxBottom = CGRectGetMinY(keyboard) - 8.0;
        if (maxBottom > CGRectGetMinY(container) + 120.0) {
            container.size.height = MIN(container.size.height, maxBottom - CGRectGetMinY(container));
        }
    }

    CGFloat horizontalMargin = 16.0;
    CGFloat maxAllowedWidth = MAX(220.0, container.size.width - horizontalMargin * 2.0);
    CGFloat cardWidth = MIN(kCardMaxWidth, maxAllowedWidth);

    // Gracefully adapt height for fullscreen vs compact split panes (e.g. iPhone Duo hinged operations area)
    CGFloat maxHeightRatio = (container.size.height < 420.0) ? 0.92 : 0.76;
    CGFloat maxAllowedHeight = MAX(180.0, floor(container.size.height * maxHeightRatio));
    if (maxAllowedHeight > container.size.height - 16.0) {
        maxAllowedHeight = MAX(160.0, container.size.height - 16.0);
    }

    CGFloat desiredHeight;
    switch (_cardType) {
        case SLStreamPopoverCardTypeGamepad:
            desiredHeight = MIN(maxAllowedHeight, 266.0);
            break;
        case SLStreamPopoverCardTypeShortcuts:
            desiredHeight = MIN(maxAllowedHeight, 520.0);
            break;
        case SLStreamPopoverCardTypeSettings:
            desiredHeight = MIN(maxAllowedHeight, 620.0);
            break;
    }

    CGRect targetFrame = CGRectMake(round(CGRectGetMidX(container) - cardWidth * 0.5),
                                    round(CGRectGetMidY(container) - desiredHeight * 0.5),
                                    round(cardWidth),
                                    round(desiredHeight));
    _shadowContainer.bounds = CGRectMake(0.0, 0.0, targetFrame.size.width, targetFrame.size.height);
    _shadowContainer.center = CGPointMake(CGRectGetMidX(targetFrame), CGRectGetMidY(targetFrame));
    _cardContainer.frame = _shadowContainer.bounds;
    _shadowContainer.layer.shadowPath = [UIBezierPath bezierPathWithRoundedRect:_shadowContainer.bounds cornerRadius:kCardCornerRadius].CGPath;

    if (_cardType == SLStreamPopoverCardTypeShortcuts && _shortcutsQuickBar != nil) {
        BOOL shouldCollapseQuickBar = (desiredHeight < 260.0) || (keyboardVisible && desiredHeight < 300.0);
        if (_shortcutsQuickBarCollapsed != shouldCollapseQuickBar) {
            _shortcutsQuickBarCollapsed = shouldCollapseQuickBar;
            _shortcutsQuickBar.hidden = shouldCollapseQuickBar;
            _shortcutsQuickBar.alpha = shouldCollapseQuickBar ? 0.0 : 1.0;
            if (shouldCollapseQuickBar) {
                _shortcutsContainerTopToQuickBarConstraint.active = NO;
                _shortcutsContainerTopToBodyConstraint.active = YES;
            } else {
                _shortcutsContainerTopToBodyConstraint.active = NO;
                _shortcutsContainerTopToQuickBarConstraint.active = YES;
            }
            [_cardContainer layoutIfNeeded];
        }
    }

    if (_cardType == SLStreamPopoverCardTypeSettings && _settingsVC != nil) {
        _settingsVC.usesFullBounds = YES;
    }
}

#pragma mark - Presentation & Dismissal Animations

- (void)animatePresentation {
    if (!self.isViewLoaded) return;
    [self.view layoutIfNeeded];
    _scrimButton.alpha = 0.0;
    _shadowContainer.alpha = 0.0;
    _shadowContainer.transform = CGAffineTransformMakeScale(0.92, 0.92);

    [UIView animateWithDuration:0.24
                          delay:0.0
         usingSpringWithDamping:0.86
          initialSpringVelocity:0.5
                        options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionAllowUserInteraction
                     animations:^{
        self->_scrimButton.alpha = 1.0;
        self->_shadowContainer.alpha = 1.0;
        self->_shadowContainer.transform = CGAffineTransformIdentity;
    } completion:nil];

    UIAccessibilityPostNotification(UIAccessibilityScreenChangedNotification, _cardContainer);
}

- (void)animateDismissalWithCompletion:(void (^)(void))completion {
    if (!self.isViewLoaded) {
        if (completion) completion();
        return;
    }
    self.view.userInteractionEnabled = NO;
    [UIView animateWithDuration:0.16
                          delay:0.0
                        options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionCurveEaseIn
                     animations:^{
        self->_scrimButton.alpha = 0.0;
        self->_shadowContainer.alpha = 0.0;
        self->_shadowContainer.transform = CGAffineTransformMakeScale(0.94, 0.94);
    } completion:^(BOOL finished) {
        (void)finished;
        if (completion) completion();
    }];
}

- (void)handleDismissTapped {
    if (self.onDismiss) {
        self.onDismiss();
    }
}

- (BOOL)accessibilityPerformEscape {
    [self handleDismissTapped];
    return YES;
}

@end

#endif
