#import "SLStreamPopoverCardView.h"

#if !TARGET_OS_TV

#import <VideoToolbox/VideoToolbox.h>
#import "DataManager.h"
#import "KeyboardShortcut.h"
#import "KeyboardShortcutsViewController.h"
#import "SLClipboardSyncManager.h"
#import "SLKeyboardFrameTracker.h"
#import "SLTrackpadEngine.h"
#import "TemporaryHost.h"
#import "TemporarySettings.h"
#import "VirtualGamepadLayout.h"

static const CGFloat kCardCornerRadius = 22.0;
static const CGFloat kCardMaxWidth = 420.0;
static const CGFloat kCardMaxHeight = 560.0;
static const CGFloat kCardHeaderHeight = 52.0;

static const int kSLCardBitrateTable[] = {
    500, 1000, 1500, 2000, 2500, 3000, 4000, 5000, 6000, 7000,
    8000, 9000, 10000, 12000, 15000, 18000, 20000, 30000, 40000,
    50000, 60000, 70000, 80000, 100000, 120000, 150000,
};
static const NSInteger kSLCardBitrateTableCount = (NSInteger)(sizeof(kSLCardBitrateTable) / sizeof(*kSLCardBitrateTable));

static NSInteger SLCardBitrateForSliderValue(float value) {
    NSInteger idx = MAX(0, MIN(kSLCardBitrateTableCount - 1, lroundf(value)));
    return kSLCardBitrateTable[idx];
}

static int SLCardSliderIndexForBitrate(NSInteger bitrate) {
    for (int i = 0; i < (int)kSLCardBitrateTableCount; i++) {
        if (bitrate <= kSLCardBitrateTable[i]) {
            return i;
        }
    }
    return (int)kSLCardBitrateTableCount - 1;
}

static NSString *CardLocalized(NSString *key) {
    return NSLocalizedStringFromTable(key, @"StreamTarget", nil);
}

static UIColor *CardEmerald(void) {
    return [UIColor colorWithRed:52.0 / 255.0 green:211.0 / 255.0 blue:153.0 / 255.0 alpha:1.0]; // #34D399
}

static UIColor *CardEmeraldFill(void) {
    return [UIColor colorWithRed:32.0 / 255.0 green:104.0 / 255.0 blue:80.0 / 255.0 alpha:0.95]; // #206850
}

static UIColor *CardAmber(void) {
    return [UIColor colorWithRed:245.0 / 255.0 green:158.0 / 255.0 blue:11.0 / 255.0 alpha:1.0]; // #F59E0B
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

static UIView *MakeGlassSectionBox(void) {
    UIView *box = [[UIView alloc] init];
    box.translatesAutoresizingMaskIntoConstraints = NO;
    box.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.065];
    box.layer.cornerRadius = 14.0;
    box.layer.borderWidth = 0.5;
    box.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.12].CGColor;
    return box;
}

static UILabel *MakeSectionCaption(NSString *text) {
    UILabel *label = [[UILabel alloc] init];
    label.text = text;
    label.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightSemibold];
    label.textColor = [UIColor colorWithWhite:1.0 alpha:0.58];
    label.numberOfLines = 1;
    return label;
}

static UISegmentedControl *MakeDarkSegmentedControl(NSArray<NSString *> *items, NSString *a11yId) {
    UISegmentedControl *seg = [[UISegmentedControl alloc] initWithItems:items];
    seg.selectedSegmentTintColor = [CardEmerald() colorWithAlphaComponent:0.28];
    seg.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.07];
    [seg setTitleTextAttributes:@{
        NSForegroundColorAttributeName: [UIColor colorWithWhite:1.0 alpha:0.74],
        NSFontAttributeName: [UIFont systemFontOfSize:12.5 weight:UIFontWeightMedium],
    } forState:UIControlStateNormal];
    [seg setTitleTextAttributes:@{
        NSForegroundColorAttributeName: CardEmerald(),
        NSFontAttributeName: [UIFont systemFontOfSize:12.5 weight:UIFontWeightSemibold],
    } forState:UIControlStateSelected];
    seg.accessibilityIdentifier = a11yId;
    return seg;
}

@implementation SLStreamPopoverCardViewController {
    SLStreamPopoverCardType _cardType;
    TemporaryHost *_host;

    UIButton *_scrimButton;
    UIView *_shadowContainer;
    UIView *_cardContainer;
    UIVisualEffectView *_blurView;
    UIView *_tintOverlay;
    UIView *_headerView;
    UILabel *_headerBadgeLabel;
    UIView *_bodyHost;
    UISelectionFeedbackGenerator *_selectionHaptic;

    // 1. Display / Video micro-card
    UIView *_videoNoticeBanner;
    UILabel *_videoNoticeLabel;
    UIButton *_resolutionPickerButton;
    UISegmentedControl *_fpsSegmentedControl;
    NSArray<NSNumber *> *_fpsValues;
    UILabel *_bitrateTitleLabel;
    UILabel *_bitrateValueLabel;
    UISlider *_bitrateSlider;
    ManualVideoSettings *_manualVideoSettings;
    BOOL _manualVideoAvailable;
    BOOL _manualVideoUpdating;
    BOOL _manualVideoIsError;
    NSString *_manualVideoMessage;
    NSInteger _confirmedBitrateBudget;
    NSInteger _displayedBitrateKbps;
    BOOL _bitrateSliderDragging;

    // 2. Touch & Trackpad micro-card
    UISegmentedControl *_touchModeSegmented;
    NSArray<NSNumber *> *_touchModeValues;
    UILabel *_pointerSpeedValueLabel;
    UISlider *_pointerSpeedSlider;
    CGFloat _pointerSpeed;
    UISegmentedControl *_scrollDirectionSegmented;
    UISegmentedControl *_threeFingerSegmented;

    // 3. Gamepad Presets micro-card
    UISwitch *_gamepadSwitch;
    UIStackView *_presetListStack;
    BOOL _isApplyingGamepadPreset;
    NSString *_lastPresetListSignature;

    // 4. Microphone micro-card
    UISegmentedControl *_micModeSegmented;
    UIButton *_micQuickActionButton;
    UISwitch *_micKeepA2DPSwitch;
    UILabel *_micStatusLabel;

    // 5. Clipboard micro-card
    UISwitch *_clipboardSyncSwitch;
    UIButton *_sendClipboardButton;
    UILabel *_clipboardStatusLabel;
    NSString *_clipboardStatusMessage;
    BOOL _clipboardStatusIsError;

    // 6. Shortcuts micro-card
    KeyboardShortcutsViewController *_shortcutsVC;
}

- (instancetype)initWithCardType:(SLStreamPopoverCardType)cardType
                            host:(TemporaryHost *)host {
    if ((self = [super initWithNibName:nil bundle:nil])) {
        _cardType = cardType;
        _host = host;
        _clipboardSyncEnabled = [SLClipboardSyncManager isClipboardSyncEnabled];
        _presentationContainerFrame = CGRectZero;
        _selectionHaptic = [[UISelectionFeedbackGenerator alloc] init];
        _confirmedBitrateBudget = 20000;
        _displayedBitrateKbps = 20000;
    }
    return self;
}

- (SLStreamPopoverCardType)cardType {
    return _cardType;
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
    _scrimButton.backgroundColor = [UIColor colorWithWhite:0.0 alpha:0.42];
    _scrimButton.accessibilityIdentifier = @"stream-popover-scrim";
    _scrimButton.accessibilityLabel = CardLocalized(@"settings.close");
    [_scrimButton addTarget:self action:@selector(handleDismissTapped) forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:_scrimButton];

    // 2. Shadow wrapper + rounded frosted dark-glass card container
    _shadowContainer = [[UIView alloc] initWithFrame:CGRectZero];
    _shadowContainer.backgroundColor = UIColor.clearColor;
    _shadowContainer.layer.shadowColor = UIColor.blackColor.CGColor;
    _shadowContainer.layer.shadowOpacity = 0.48;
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
    _tintOverlay.backgroundColor = [UIColor colorWithRed:14.0 / 255.0 green:20.0 / 255.0 blue:18.0 / 255.0 alpha:0.72];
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
        case SLStreamPopoverCardTypeDisplay:
            [self buildDisplayCardBody];
            break;
        case SLStreamPopoverCardTypeTouch:
            [self buildTouchCardBody];
            break;
        case SLStreamPopoverCardTypeGamepad:
            [self buildGamepadCardBody];
            break;
        case SLStreamPopoverCardTypeMic:
            [self buildMicCardBody];
            break;
        case SLStreamPopoverCardTypeClipboard:
            [self buildClipboardCardBody];
            break;
        case SLStreamPopoverCardTypeShortcuts:
            [self buildShortcutsCardBody];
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
}

- (void)didMoveToParentViewController:(UIViewController *)parent {
    [super didMoveToParentViewController:parent];
    if (parent == nil) {
        [self detachEmbeddedChildViewControllers];
    }
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (NSString *)accessibilityIdentifierForCardType:(SLStreamPopoverCardType)type {
    switch (type) {
        case SLStreamPopoverCardTypeDisplay:   return @"stream-card-display";
        case SLStreamPopoverCardTypeTouch:     return @"stream-card-touch";
        case SLStreamPopoverCardTypeGamepad:   return @"stream-card-gamepad";
        case SLStreamPopoverCardTypeMic:       return @"stream-card-mic";
        case SLStreamPopoverCardTypeClipboard: return @"stream-card-clipboard";
        case SLStreamPopoverCardTypeShortcuts: return @"stream-card-shortcuts";
    }
}

#pragma mark - Shared Scrollable Body & Header

- (UIStackView *)makeScrollableBodyStack {
    UIScrollView *scroll = [[UIScrollView alloc] init];
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.showsVerticalScrollIndicator = YES;
    scroll.indicatorStyle = UIScrollViewIndicatorStyleWhite;
    scroll.alwaysBounceVertical = NO;
    scroll.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
    [_bodyHost addSubview:scroll];
    PinViewToEdges(scroll, _bodyHost);

    UIStackView *stack = [[UIStackView alloc] init];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 14.0;
    [scroll addSubview:stack];

    [NSLayoutConstraint activateConstraints:@[
        [stack.topAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.topAnchor constant:14.0],
        [stack.leadingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.leadingAnchor constant:16.0],
        [stack.trailingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.trailingAnchor constant:-16.0],
        [stack.bottomAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.bottomAnchor constant:-16.0],
        [stack.widthAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.widthAnchor constant:-32.0],
    ]];
    return stack;
}

- (UIButton *)makeHeaderCloseButton {
    UIButton *button = [UIButton buttonWithType:UIButtonTypeSystem];
    button.translatesAutoresizingMaskIntoConstraints = NO;
    UIImageSymbolConfiguration *cfg = [UIImageSymbolConfiguration configurationWithPointSize:13.0 weight:UIImageSymbolWeightSemibold];
    [button setImage:[UIImage systemImageNamed:@"xmark" withConfiguration:cfg] forState:UIControlStateNormal];
    button.tintColor = [UIColor colorWithWhite:1.0 alpha:0.88];
    button.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.10];
    button.layer.cornerRadius = 16.0;
    button.layer.borderWidth = 0.5;
    button.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.14].CGColor;
    button.accessibilityLabel = CardLocalized(@"settings.close");
    button.accessibilityIdentifier = @"stream-card-close";
    [button addTarget:self action:@selector(handleDismissTapped) forControlEvents:UIControlEventTouchUpInside];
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

    NSString *symbolName = @"display";
    NSString *titleText = CardLocalized(@"card.display.title");
    switch (_cardType) {
        case SLStreamPopoverCardTypeDisplay:
            symbolName = @"display";
            titleText = CardLocalized(@"card.display.title");
            break;
        case SLStreamPopoverCardTypeTouch:
            symbolName = @"hand.draw.fill";
            titleText = CardLocalized(@"card.touch.title");
            break;
        case SLStreamPopoverCardTypeGamepad:
            symbolName = @"gamecontroller.fill";
            titleText = CardLocalized(@"card.gamepad.title");
            break;
        case SLStreamPopoverCardTypeMic:
            symbolName = @"mic.fill";
            titleText = CardLocalized(@"card.mic.title");
            break;
        case SLStreamPopoverCardTypeClipboard:
            symbolName = @"doc.on.clipboard";
            titleText = CardLocalized(@"card.clipboard.title");
            break;
        case SLStreamPopoverCardTypeShortcuts:
            symbolName = @"command";
            titleText = CardLocalized(@"card.shortcuts.title");
            break;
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

    UIButton *closeButton = [self makeHeaderCloseButton];

    UIStackView *trailingStack = [[UIStackView alloc] init];
    trailingStack.translatesAutoresizingMaskIntoConstraints = NO;
    trailingStack.axis = UILayoutConstraintAxisHorizontal;
    trailingStack.spacing = 8.0;
    trailingStack.alignment = UIStackViewAlignmentCenter;

    if (_cardType == SLStreamPopoverCardTypeMic) {
        _headerBadgeLabel = [[UILabel alloc] init];
        _headerBadgeLabel.font = [UIFont systemFontOfSize:11.5 weight:UIFontWeightSemibold];
        _headerBadgeLabel.textAlignment = NSTextAlignmentCenter;
        _headerBadgeLabel.layer.cornerRadius = 9.0;
        _headerBadgeLabel.clipsToBounds = YES;
        _headerBadgeLabel.accessibilityIdentifier = @"mic-card-status-badge";
        [_headerBadgeLabel.heightAnchor constraintEqualToConstant:22.0].active = YES;
        [trailingStack addArrangedSubview:_headerBadgeLabel];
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

#pragma mark - 1. Display / Video Micro-Card

- (NSInteger)maxSupportedResolutionDimension {
    if (@available(iOS 11.0, *)) {
        if (VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC)) {
            return 7680;
        }
    }
    return 4096;
}

- (ManualVideoSettings *)effectiveDisplayedVideoSettings {
    if (_manualVideoSettings != nil && _manualVideoSettings.valid) {
        return _manualVideoSettings;
    }
    if (self.fallbackVideoSettings != nil && self.fallbackVideoSettings.valid) {
        return self.fallbackVideoSettings;
    }
    TemporarySettings *saved = [[[DataManager alloc] init] getSettings];
    NSInteger w = MAX(640, saved.width.integerValue);
    NSInteger h = MAX(360, saved.height.integerValue);
    NSInteger fps = MAX(30, saved.framerate.integerValue);
    NSInteger br = self.remoteRoute ? saved.remoteBitrate.integerValue : saved.bitrate.integerValue;
    return [[ManualVideoSettings alloc] initWithWidth:w height:h frameRate:fps bitrate:MAX(500, br)];
}

- (void)buildDisplayCardBody {
    UIStackView *stack = [self makeScrollableBodyStack];

    // Live status / info banner
    _videoNoticeBanner = MakeGlassSectionBox();
    _videoNoticeLabel = [[UILabel alloc] init];
    _videoNoticeLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _videoNoticeLabel.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightMedium];
    _videoNoticeLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.78];
    _videoNoticeLabel.numberOfLines = 0;
    _videoNoticeLabel.accessibilityIdentifier = @"display-card-video-notice";
    [_videoNoticeBanner addSubview:_videoNoticeLabel];
    [NSLayoutConstraint activateConstraints:@[
        [_videoNoticeLabel.topAnchor constraintEqualToAnchor:_videoNoticeBanner.topAnchor constant:10.0],
        [_videoNoticeLabel.bottomAnchor constraintEqualToAnchor:_videoNoticeBanner.bottomAnchor constant:-10.0],
        [_videoNoticeLabel.leadingAnchor constraintEqualToAnchor:_videoNoticeBanner.leadingAnchor constant:12.0],
        [_videoNoticeLabel.trailingAnchor constraintEqualToAnchor:_videoNoticeBanner.trailingAnchor constant:-12.0],
    ]];
    [stack addArrangedSubview:_videoNoticeBanner];

    // Resolution section
    UIStackView *resSection = [[UIStackView alloc] init];
    resSection.axis = UILayoutConstraintAxisVertical;
    resSection.spacing = 6.0;
    [resSection addArrangedSubview:MakeSectionCaption(CardLocalized(@"settings.resolution"))];

    _resolutionPickerButton = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration *resCfg = [UIButtonConfiguration plainButtonConfiguration];
    resCfg.image = [UIImage systemImageNamed:@"chevron.up.chevron.down"
                           withConfiguration:[UIImageSymbolConfiguration configurationWithPointSize:12.0 weight:UIImageSymbolWeightSemibold]];
    resCfg.imagePlacement = NSDirectionalRectEdgeTrailing;
    resCfg.imagePadding = 8.0;
    resCfg.baseForegroundColor = UIColor.whiteColor;
    resCfg.contentInsets = NSDirectionalEdgeInsetsMake(11.0, 14.0, 11.0, 14.0);
    _resolutionPickerButton.configuration = resCfg;
    _resolutionPickerButton.contentHorizontalAlignment = UIControlContentHorizontalAlignmentFill;
    _resolutionPickerButton.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.08];
    _resolutionPickerButton.layer.cornerRadius = 12.0;
    _resolutionPickerButton.layer.borderWidth = 0.5;
    _resolutionPickerButton.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.15].CGColor;
    _resolutionPickerButton.showsMenuAsPrimaryAction = YES;
    _resolutionPickerButton.accessibilityIdentifier = @"display-card-resolution-picker";
    [_resolutionPickerButton.heightAnchor constraintGreaterThanOrEqualToConstant:44.0].active = YES;
    [resSection addArrangedSubview:_resolutionPickerButton];
    [stack addArrangedSubview:resSection];

    // Frame Rate section
    UIStackView *fpsSection = [[UIStackView alloc] init];
    fpsSection.axis = UILayoutConstraintAxisVertical;
    fpsSection.spacing = 6.0;
    [fpsSection addArrangedSubview:MakeSectionCaption(CardLocalized(@"settings.framerate"))];

    _fpsValues = @[@30, @60, @90, @120];
    _fpsSegmentedControl = MakeDarkSegmentedControl(@[@"30 FPS", @"60 FPS", @"90 FPS", @"120 FPS"], @"display-card-fps-selector");
    [_fpsSegmentedControl addTarget:self action:@selector(handleFpsSegmentChanged:) forControlEvents:UIControlEventValueChanged];
    [_fpsSegmentedControl.heightAnchor constraintEqualToConstant:36.0].active = YES;
    [fpsSection addArrangedSubview:_fpsSegmentedControl];
    [stack addArrangedSubview:fpsSection];

    // Bitrate section
    UIView *bitrateBox = MakeGlassSectionBox();
    _bitrateTitleLabel = [[UILabel alloc] init];
    _bitrateTitleLabel.font = [UIFont systemFontOfSize:13.5 weight:UIFontWeightMedium];
    _bitrateTitleLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.86];

    _bitrateValueLabel = [[UILabel alloc] init];
    _bitrateValueLabel.font = [UIFont monospacedDigitSystemFontOfSize:13.5 weight:UIFontWeightSemibold];
    _bitrateValueLabel.textColor = CardEmerald();
    _bitrateValueLabel.textAlignment = NSTextAlignmentRight;
    [_bitrateValueLabel setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];

    UIStackView *brHeader = [[UIStackView alloc] initWithArrangedSubviews:@[_bitrateTitleLabel, _bitrateValueLabel]];
    brHeader.axis = UILayoutConstraintAxisHorizontal;
    brHeader.alignment = UIStackViewAlignmentCenter;
    brHeader.spacing = 8.0;

    _bitrateSlider = [[UISlider alloc] init];
    _bitrateSlider.minimumValue = 0.0f;
    _bitrateSlider.maximumValue = (float)(kSLCardBitrateTableCount - 1);
    _bitrateSlider.tintColor = CardEmerald();
    _bitrateSlider.minimumTrackTintColor = CardEmerald();
    _bitrateSlider.maximumTrackTintColor = [UIColor colorWithWhite:1.0 alpha:0.18];
    _bitrateSlider.accessibilityIdentifier = @"display-card-bitrate-slider";
    [_bitrateSlider addTarget:self action:@selector(handleBitrateTouchDown:) forControlEvents:UIControlEventTouchDown];
    [_bitrateSlider addTarget:self action:@selector(handleBitrateSliderMoved:) forControlEvents:UIControlEventValueChanged];
    [_bitrateSlider addTarget:self action:@selector(handleBitrateSliderCommitted:) forControlEvents:UIControlEventTouchUpInside | UIControlEventTouchUpOutside];
    [_bitrateSlider addTarget:self action:@selector(handleBitrateSliderCancelled:) forControlEvents:UIControlEventTouchCancel];

    UIStackView *brStack = [[UIStackView alloc] initWithArrangedSubviews:@[brHeader, _bitrateSlider]];
    brStack.translatesAutoresizingMaskIntoConstraints = NO;
    brStack.axis = UILayoutConstraintAxisVertical;
    brStack.spacing = 8.0;
    [bitrateBox addSubview:brStack];
    [NSLayoutConstraint activateConstraints:@[
        [brStack.topAnchor constraintEqualToAnchor:bitrateBox.topAnchor constant:12.0],
        [brStack.bottomAnchor constraintEqualToAnchor:bitrateBox.bottomAnchor constant:-12.0],
        [brStack.leadingAnchor constraintEqualToAnchor:bitrateBox.leadingAnchor constant:14.0],
        [brStack.trailingAnchor constraintEqualToAnchor:bitrateBox.trailingAnchor constant:-14.0],
    ]];
    [stack addArrangedSubview:bitrateBox];

    ManualVideoSettings *initial = [self effectiveDisplayedVideoSettings];
    _confirmedBitrateBudget = MAX(500, initial.bitrate);
    _displayedBitrateKbps = _confirmedBitrateBudget;
    [self refreshDisplayCardViews];
}

- (void)refreshDisplayCardViews {
    if (_cardType != SLStreamPopoverCardTypeDisplay || _resolutionPickerButton == nil) return;

    ManualVideoSettings *current = [self effectiveDisplayedVideoSettings];
    BOOL interactive = _manualVideoAvailable && !_manualVideoUpdating;

    // 1. Notice banner
    if (_manualVideoMessage.length > 0) {
        _videoNoticeLabel.text = _manualVideoMessage;
        _videoNoticeLabel.textColor = _manualVideoIsError ? CardCoral() : (_manualVideoUpdating ? CardAmber() : [UIColor colorWithWhite:1.0 alpha:0.84]);
        _videoNoticeBanner.layer.borderColor = (_manualVideoIsError ? CardCoral() : (_manualVideoUpdating ? CardAmber() : [UIColor colorWithWhite:1.0 alpha:0.12])).CGColor;
    } else if (_manualVideoAvailable) {
        _videoNoticeLabel.text = CardLocalized(@"manual.ready");
        _videoNoticeLabel.textColor = CardEmerald();
        _videoNoticeBanner.layer.borderColor = [CardEmerald() colorWithAlphaComponent:0.32].CGColor;
    } else {
        NSString *summary = [NSString stringWithFormat:@"%ld × %ld · %ld FPS · %.1f Mbps\n%@",
                             (long)current.width,
                             (long)current.height,
                             (long)current.frameRate,
                             (double)_displayedBitrateKbps / 1000.0,
                             CardLocalized(@"manual.error.unavailable")];
        _videoNoticeLabel.text = summary;
        _videoNoticeLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.68];
        _videoNoticeBanner.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.12].CGColor;
    }

    // 2. Resolution options & menu
    UIWindow *window = self.view.window ?: self.parentViewController.viewIfLoaded.window;
    UIScreen *screen = window.windowScene.screen ?: window.screen ?: UIScreen.mainScreen;
    CGFloat screenScale = screen.scale > 0.0 ? screen.scale : 1.0;
    CGSize windowSize = (window != nil && window.bounds.size.width > 0.0 && window.bounds.size.height > 0.0)
        ? window.bounds.size : screen.bounds.size;
    UIEdgeInsets insets = window ? window.safeAreaInsets : UIEdgeInsetsZero;
    NSInteger maxDim = [self maxSupportedResolutionDimension];
    BOOL forceLandscape = !(current.height > current.width);

    NSInteger fullW = 1280, fullH = 720;
    ManualVideoNormalizeResolution(windowSize.width * screenScale, windowSize.height * screenScale,
                                   256, maxDim, forceLandscape, &fullW, &fullH);
    NSInteger safeW = fullW, safeH = fullH;
    ManualVideoSafeAreaResolution(windowSize.width, windowSize.height,
                                  insets.left, insets.right, insets.top, insets.bottom,
                                  screenScale, maxDim, forceLandscape, &safeW, &safeH);

    BOOL hevcSupported = VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC);
    NSArray<NSDictionary *> *presets = @[
        @{@"w": @640,   @"h": @360,   @"label": @"360p (640 × 360)", @"enabled": @YES},
        @{@"w": @854,   @"h": @480,   @"label": @"480p (854 × 480)", @"enabled": @YES},
        @{@"w": @1280,  @"h": @720,   @"label": @"720p (1280 × 720)", @"enabled": @YES},
        @{@"w": @1920,  @"h": @1080,  @"label": @"1080p (1920 × 1080)", @"enabled": @YES},
        @{@"w": @2560,  @"h": @1440,  @"label": @"1440p (2560 × 1440)", @"enabled": @YES},
        @{@"w": @3840,  @"h": @2160,  @"label": @"4K (3840 × 2160)", @"enabled": @(hevcSupported)},
        @{@"w": @(safeW), @"h": @(safeH), @"label": [NSString stringWithFormat:@"%@ (%ld × %ld)", CardLocalized(@"settings.safe_area"), (long)safeW, (long)safeH], @"enabled": @YES},
        @{@"w": @(fullW), @"h": @(fullH), @"label": [NSString stringWithFormat:@"%@ (%ld × %ld)", CardLocalized(@"settings.fullscreen"), (long)fullW, (long)fullH], @"enabled": @YES},
    ];

    NSString *selectedTitle = [NSString stringWithFormat:@"%ld × %ld", (long)current.width, (long)current.height];
    BOOL matchedPreset = NO;
    NSMutableArray<UIAction *> *menuActions = [NSMutableArray arrayWithCapacity:presets.count + 1];
    __weak typeof(self) weakSelf = self;

    for (NSDictionary *entry in presets) {
        NSInteger w = [entry[@"w"] integerValue];
        NSInteger h = [entry[@"h"] integerValue];
        NSString *label = entry[@"label"];
        BOOL optEnabled = [entry[@"enabled"] boolValue];
        BOOL isCurrent = (w == current.width && h == current.height);
        if (isCurrent) {
            selectedTitle = label;
            matchedPreset = YES;
        }
        UIAction *action = [UIAction actionWithTitle:label
                                               image:nil
                                          identifier:nil
                                             handler:^(__kindof UIAction * _Nonnull act) {
            (void)act;
            [weakSelf commitResolutionWidth:w height:h];
        }];
        action.state = isCurrent ? UIMenuElementStateOn : UIMenuElementStateOff;
        if (!optEnabled) {
            action.attributes = UIMenuElementAttributesDisabled;
        }
        [menuActions addObject:action];
    }

    BOOL isCustomActive = (!matchedPreset && current.width > 0 && current.height > 0);
    NSString *customLabel = isCustomActive
        ? [NSString stringWithFormat:@"%@ (%ld × %ld)", CardLocalized(@"settings.custom"), (long)current.width, (long)current.height]
        : CardLocalized(@"settings.custom");
    if (isCustomActive) {
        selectedTitle = customLabel;
    }
    UIAction *customAction = [UIAction actionWithTitle:[customLabel stringByAppendingString:@"…"]
                                                 image:[UIImage systemImageNamed:@"slider.horizontal.3"]
                                            identifier:@"display-card-resolution-custom"
                                               handler:^(__kindof UIAction * _Nonnull act) {
        (void)act;
        [weakSelf handleCustomResolutionActionTapped];
    }];
    customAction.state = isCustomActive ? UIMenuElementStateOn : UIMenuElementStateOff;
    [menuActions addObject:customAction];

    UIButtonConfiguration *resCfg = _resolutionPickerButton.configuration;
    resCfg.title = selectedTitle;
    resCfg.baseForegroundColor = isCustomActive ? CardEmerald() : UIColor.whiteColor;
    resCfg.titleTextAttributesTransformer = ^NSDictionary<NSAttributedStringKey, id> *(NSDictionary<NSAttributedStringKey, id> *attrs) {
        NSMutableDictionary *updated = [attrs mutableCopy];
        updated[NSFontAttributeName] = [UIFont systemFontOfSize:14.5 weight:isCustomActive ? UIFontWeightSemibold : UIFontWeightMedium];
        return updated;
    };
    _resolutionPickerButton.configuration = resCfg;
    _resolutionPickerButton.layer.borderWidth = isCustomActive ? 1.0 : 0.5;
    _resolutionPickerButton.layer.borderColor = (isCustomActive
        ? [CardEmerald() colorWithAlphaComponent:0.65]
        : [UIColor colorWithWhite:1.0 alpha:0.15]).CGColor;
    _resolutionPickerButton.backgroundColor = isCustomActive
        ? [CardEmerald() colorWithAlphaComponent:0.12]
        : [UIColor colorWithWhite:1.0 alpha:0.08];
    _resolutionPickerButton.menu = [UIMenu menuWithTitle:CardLocalized(@"settings.resolution") children:menuActions];
    _resolutionPickerButton.enabled = interactive;
    _resolutionPickerButton.alpha = interactive ? 1.0 : 0.50;

    // 3. Frame Rate segmented control
    NSInteger fpsIdx = [_fpsValues indexOfObject:@(current.frameRate)];
    if (fpsIdx == NSNotFound && current.frameRate >= 1 && current.frameRate <= 240) {
        NSMutableArray<NSNumber *> *expanded = [_fpsValues mutableCopy];
        [expanded addObject:@(current.frameRate)];
        _fpsValues = expanded;
        [_fpsSegmentedControl insertSegmentWithTitle:[NSString stringWithFormat:@"%ld", (long)current.frameRate]
                                             atIndex:_fpsSegmentedControl.numberOfSegments
                                            animated:NO];
        fpsIdx = (NSInteger)_fpsValues.count - 1;
    }
    if (fpsIdx != NSNotFound && fpsIdx < _fpsSegmentedControl.numberOfSegments) {
        _fpsSegmentedControl.selectedSegmentIndex = fpsIdx;
    }
    _fpsSegmentedControl.enabled = interactive;
    _fpsSegmentedControl.alpha = interactive ? 1.0 : 0.50;

    // 4. Bitrate slider & labels
    _bitrateTitleLabel.text = self.remoteRoute
        ? CardLocalized(@"card.display.remote_bitrate")
        : CardLocalized(@"card.display.bitrate");
    if (!_bitrateSliderDragging) {
        _displayedBitrateKbps = MAX(500, _confirmedBitrateBudget);
        [_bitrateSlider setValue:(float)SLCardSliderIndexForBitrate(_displayedBitrateKbps) animated:NO];
    }
    _bitrateValueLabel.text = [NSString stringWithFormat:@"%.1f Mbps", (double)_displayedBitrateKbps / 1000.0];
    _bitrateSlider.enabled = interactive;
    _bitrateSlider.alpha = interactive ? 1.0 : 0.50;
}

- (void)handleCustomResolutionActionTapped {
    if (!_manualVideoAvailable || _manualVideoUpdating) return;
    ManualVideoSettings *current = [self effectiveDisplayedVideoSettings];
    [_selectionHaptic selectionChanged];
    if (self.onCustomResolutionRequested != nil) {
        self.onCustomResolutionRequested(current.width, current.height);
    }
}

- (void)commitResolutionWidth:(NSInteger)width height:(NSInteger)height {
    if (!_manualVideoAvailable || _manualVideoUpdating || self.onVideoSettingsChanged == nil) return;
    ManualVideoSettings *current = [self effectiveDisplayedVideoSettings];
    if (current.width == width && current.height == height) return;
    [_selectionHaptic selectionChanged];
    ManualVideoSettings *requested = [[ManualVideoSettings alloc] initWithWidth:width
                                                                         height:height
                                                                      frameRate:current.frameRate
                                                                        bitrate:_confirmedBitrateBudget];
    self.onVideoSettingsChanged(requested, ManualVideoResolution);
}

- (void)handleFpsSegmentChanged:(UISegmentedControl *)sender {
    if (!_manualVideoAvailable || _manualVideoUpdating || self.onVideoSettingsChanged == nil) return;
    NSInteger idx = sender.selectedSegmentIndex;
    if (idx < 0 || idx >= (NSInteger)_fpsValues.count) return;
    NSInteger newFps = _fpsValues[(NSUInteger)idx].integerValue;
    ManualVideoSettings *current = [self effectiveDisplayedVideoSettings];
    if (current.frameRate == newFps) return;
    [_selectionHaptic selectionChanged];
    ManualVideoSettings *requested = [[ManualVideoSettings alloc] initWithWidth:current.width
                                                                         height:current.height
                                                                      frameRate:newFps
                                                                        bitrate:_confirmedBitrateBudget];
    self.onVideoSettingsChanged(requested, ManualVideoFrameRate);
}

- (void)handleBitrateTouchDown:(UISlider *)sender {
    (void)sender;
    _bitrateSliderDragging = YES;
    if (self.onBitrateInteractionStarted) {
        self.onBitrateInteractionStarted();
    }
}

- (void)handleBitrateSliderMoved:(UISlider *)sender {
    _bitrateSliderDragging = YES;
    _displayedBitrateKbps = SLCardBitrateForSliderValue(sender.value);
    _bitrateValueLabel.text = [NSString stringWithFormat:@"%.1f Mbps", (double)_displayedBitrateKbps / 1000.0];
}

- (void)handleBitrateSliderCommitted:(UISlider *)sender {
    _bitrateSliderDragging = NO;
    NSInteger chosen = SLCardBitrateForSliderValue(sender.value);
    [sender setValue:(float)SLCardSliderIndexForBitrate(chosen) animated:NO];
    _displayedBitrateKbps = chosen;
    _bitrateValueLabel.text = [NSString stringWithFormat:@"%.1f Mbps", (double)_displayedBitrateKbps / 1000.0];
    if (!_manualVideoAvailable || _manualVideoUpdating || self.onVideoSettingsChanged == nil) return;
    if (chosen == _confirmedBitrateBudget) return;
    ManualVideoSettings *current = [self effectiveDisplayedVideoSettings];
    ManualVideoSettings *requested = [[ManualVideoSettings alloc] initWithWidth:current.width
                                                                         height:current.height
                                                                      frameRate:current.frameRate
                                                                        bitrate:chosen];
    self.onVideoSettingsChanged(requested, ManualVideoBitrate);
}

- (void)handleBitrateSliderCancelled:(UISlider *)sender {
    _bitrateSliderDragging = NO;
    _displayedBitrateKbps = _confirmedBitrateBudget;
    [sender setValue:(float)SLCardSliderIndexForBitrate(_confirmedBitrateBudget) animated:NO];
    _bitrateValueLabel.text = [NSString stringWithFormat:@"%.1f Mbps", (double)_displayedBitrateKbps / 1000.0];
}

#pragma mark - 2. Touch & Trackpad Micro-Card

- (void)buildTouchCardBody {
    UIStackView *stack = [self makeScrollableBodyStack];
    TemporarySettings *saved = [[[DataManager alloc] init] getSettings];

    // 1. Touch Mode (hiding Native Multi-Touch on macOS hosts per existing rule!)
    UIStackView *touchSection = [[UIStackView alloc] init];
    touchSection.axis = UILayoutConstraintAxisVertical;
    touchSection.spacing = 6.0;
    [touchSection addArrangedSubview:MakeSectionCaption(CardLocalized(@"settings.touch"))];

    BOOL nativeSupported = SLTouchModeIsNativeSupportedForHostPlatform(_host.hostPlatform);
    NSArray<NSString *> *touchTitles;
    if (nativeSupported) {
        touchTitles = @[
            CardLocalized(@"settings.touchpad"),
            CardLocalized(@"settings.touchscreen"),
            CardLocalized(@"settings.native_touch"),
        ];
        _touchModeValues = @[@(TouchModeRelative), @(TouchModeAbsolute), @(TouchModeNative)];
    } else {
        touchTitles = @[
            CardLocalized(@"settings.touchpad"),
            CardLocalized(@"settings.touchscreen"),
        ];
        _touchModeValues = @[@(TouchModeRelative), @(TouchModeAbsolute)];
    }
    _touchModeSegmented = MakeDarkSegmentedControl(touchTitles, @"touch-card-mode-selector");
    TouchMode effectiveMode = (TouchMode)SLEffectiveTouchModeValueForHostPlatform(saved.touchMode, _host.hostPlatform, NULL);
    NSUInteger touchIdx = [_touchModeValues indexOfObject:@(effectiveMode)];
    _touchModeSegmented.selectedSegmentIndex = (touchIdx == NSNotFound) ? 0 : (NSInteger)touchIdx;
    [_touchModeSegmented addTarget:self action:@selector(handleTouchModeChanged:) forControlEvents:UIControlEventValueChanged];
    [_touchModeSegmented.heightAnchor constraintEqualToConstant:36.0].active = YES;
    [touchSection addArrangedSubview:_touchModeSegmented];
    [stack addArrangedSubview:touchSection];

    // 2. Pointer Speed Slider (0.5x - 2.5x)
    _pointerSpeed = SLTrackpadQuantizePointerSpeed(SLTrackpadLoadPointerSpeedPreference(nil));
    UIView *speedBox = MakeGlassSectionBox();

    UILabel *speedTitle = [[UILabel alloc] init];
    speedTitle.text = CardLocalized(@"card.touch.pointer_speed");
    speedTitle.font = [UIFont systemFontOfSize:13.5 weight:UIFontWeightMedium];
    speedTitle.textColor = [UIColor colorWithWhite:1.0 alpha:0.88];

    _pointerSpeedValueLabel = [[UILabel alloc] init];
    _pointerSpeedValueLabel.font = [UIFont monospacedDigitSystemFontOfSize:13.5 weight:UIFontWeightSemibold];
    _pointerSpeedValueLabel.textColor = CardEmerald();
    _pointerSpeedValueLabel.text = [NSString stringWithFormat:@"%.1fx", (double)_pointerSpeed];
    _pointerSpeedValueLabel.accessibilityIdentifier = @"touch-card-pointer-speed-value";
    [_pointerSpeedValueLabel setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];

    UIStackView *speedHeader = [[UIStackView alloc] initWithArrangedSubviews:@[speedTitle, _pointerSpeedValueLabel]];
    speedHeader.axis = UILayoutConstraintAxisHorizontal;
    speedHeader.alignment = UIStackViewAlignmentCenter;

    _pointerSpeedSlider = [[UISlider alloc] init];
    _pointerSpeedSlider.minimumValue = (float)kSLTrackpadPointerSpeedMin;
    _pointerSpeedSlider.maximumValue = (float)kSLTrackpadPointerSpeedMax;
    _pointerSpeedSlider.value = (float)_pointerSpeed;
    _pointerSpeedSlider.continuous = YES;
    _pointerSpeedSlider.tintColor = CardEmerald();
    _pointerSpeedSlider.minimumTrackTintColor = CardEmerald();
    _pointerSpeedSlider.maximumTrackTintColor = [UIColor colorWithWhite:1.0 alpha:0.18];
    _pointerSpeedSlider.accessibilityIdentifier = @"touch-card-pointer-speed-slider";
    [_pointerSpeedSlider addTarget:self action:@selector(handlePointerSpeedChanged:) forControlEvents:UIControlEventValueChanged];

    UIStackView *speedStack = [[UIStackView alloc] initWithArrangedSubviews:@[speedHeader, _pointerSpeedSlider]];
    speedStack.translatesAutoresizingMaskIntoConstraints = NO;
    speedStack.axis = UILayoutConstraintAxisVertical;
    speedStack.spacing = 8.0;
    [speedBox addSubview:speedStack];
    [NSLayoutConstraint activateConstraints:@[
        [speedStack.topAnchor constraintEqualToAnchor:speedBox.topAnchor constant:12.0],
        [speedStack.bottomAnchor constraintEqualToAnchor:speedBox.bottomAnchor constant:-12.0],
        [speedStack.leadingAnchor constraintEqualToAnchor:speedBox.leadingAnchor constant:14.0],
        [speedStack.trailingAnchor constraintEqualToAnchor:speedBox.trailingAnchor constant:-14.0],
    ]];
    [stack addArrangedSubview:speedBox];

    // 3. Scroll Direction (Follow Host / Natural / Traditional)
    UIStackView *scrollSection = [[UIStackView alloc] init];
    scrollSection.axis = UILayoutConstraintAxisVertical;
    scrollSection.spacing = 6.0;
    [scrollSection addArrangedSubview:MakeSectionCaption(CardLocalized(@"trackpad.scroll_direction.title"))];

    _scrollDirectionSegmented = MakeDarkSegmentedControl(@[
        CardLocalized(@"trackpad.follow_host"),
        CardLocalized(@"trackpad.scroll_direction.natural"),
        CardLocalized(@"trackpad.scroll_direction.traditional"),
    ], @"touch-card-scroll-direction");
    _scrollDirectionSegmented.selectedSegmentIndex = (NSInteger)SLTrackpadLoadScrollDirectionPreference(nil);
    [_scrollDirectionSegmented addTarget:self action:@selector(handleScrollDirectionChanged:) forControlEvents:UIControlEventValueChanged];
    [_scrollDirectionSegmented.heightAnchor constraintEqualToConstant:36.0].active = YES;
    [scrollSection addArrangedSubview:_scrollDirectionSegmented];
    [stack addArrangedSubview:scrollSection];

    // 4. Three-Finger Gesture (Follow Host / Three-Finger Drag / System Gestures)
    UIStackView *threeFingerSection = [[UIStackView alloc] init];
    threeFingerSection.axis = UILayoutConstraintAxisVertical;
    threeFingerSection.spacing = 6.0;
    [threeFingerSection addArrangedSubview:MakeSectionCaption(CardLocalized(@"trackpad.three_finger.title"))];

    _threeFingerSegmented = MakeDarkSegmentedControl(@[
        CardLocalized(@"trackpad.follow_host"),
        CardLocalized(@"trackpad.three_finger.drag"),
        CardLocalized(@"trackpad.three_finger.system_gestures"),
    ], @"touch-card-three-finger");
    _threeFingerSegmented.selectedSegmentIndex = (NSInteger)SLTrackpadLoadThreeFingerGesturePreference(nil);
    [_threeFingerSegmented addTarget:self action:@selector(handleThreeFingerChanged:) forControlEvents:UIControlEventValueChanged];
    [_threeFingerSegmented.heightAnchor constraintEqualToConstant:36.0].active = YES;
    [threeFingerSection addArrangedSubview:_threeFingerSegmented];
    [stack addArrangedSubview:threeFingerSection];
}

- (void)handleTouchModeChanged:(UISegmentedControl *)sender {
    NSInteger idx = sender.selectedSegmentIndex;
    if (idx < 0 || idx >= (NSInteger)_touchModeValues.count) return;
    TouchMode mode = (TouchMode)_touchModeValues[(NSUInteger)idx].integerValue;
    [_selectionHaptic selectionChanged];
    [[[DataManager alloc] init] saveTouchMode:mode];
    if (self.onSettingsChanged) self.onSettingsChanged();
}

- (void)handlePointerSpeedChanged:(UISlider *)sender {
    CGFloat quantized = SLTrackpadQuantizePointerSpeed((CGFloat)sender.value);
    if (fabs((double)(sender.value - (float)quantized)) > 0.001) {
        [sender setValue:(float)quantized animated:NO];
    }
    BOOL changed = fabs((double)(quantized - _pointerSpeed)) > 0.001;
    _pointerSpeed = quantized;
    _pointerSpeedValueLabel.text = [NSString stringWithFormat:@"%.1fx", (double)_pointerSpeed];
    if (changed) {
        SLTrackpadSavePointerSpeedPreference(_pointerSpeed, nil);
        if (self.onSettingsChanged) self.onSettingsChanged();
    }
}

- (void)handleScrollDirectionChanged:(UISegmentedControl *)sender {
    SLTrackpadScrollDirectionMode mode = (SLTrackpadScrollDirectionMode)MAX(0, MIN(2, sender.selectedSegmentIndex));
    [_selectionHaptic selectionChanged];
    SLTrackpadSaveScrollDirectionPreference(mode, nil);
    if (self.onSettingsChanged) self.onSettingsChanged();
}

- (void)handleThreeFingerChanged:(UISegmentedControl *)sender {
    SLTrackpadThreeFingerGestureMode mode = (SLTrackpadThreeFingerGestureMode)MAX(0, MIN(2, sender.selectedSegmentIndex));
    [_selectionHaptic selectionChanged];
    SLTrackpadSaveThreeFingerGesturePreference(mode, nil);
    if (self.onSettingsChanged) self.onSettingsChanged();
}

#pragma mark - 3. Gamepad Presets Micro-Card

- (void)buildGamepadCardBody {
    UIStackView *stack = [self makeScrollableBodyStack];

    // Row 1: Show / Hide Virtual Gamepad switch
    UIView *toggleRow = MakeGlassSectionBox();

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

    // Row 2: Selectable preset rows (My Presets + Built-in Templates)
    _presetListStack = [[UIStackView alloc] init];
    _presetListStack.axis = UILayoutConstraintAxisVertical;
    _presetListStack.spacing = 8.0;
    [stack addArrangedSubview:_presetListStack];

    [self rebuildGamepadPresetRows];

    // Row 3: Primary Emerald CTA Button ("Edit Layout & Macros")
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

- (UIButton *)makePresetRowButtonWithTitle:(NSString *)title
                                  subtitle:(nullable NSString *)subtitle
                                  selected:(BOOL)selected
                   accessibilityIdentifier:(NSString *)a11yId
                                   handler:(void (^)(void))handler {
    UIButton *row = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration *cfg = [UIButtonConfiguration plainButtonConfiguration];
    cfg.title = title;
    cfg.subtitle = subtitle;
    cfg.image = selected
        ? [UIImage systemImageNamed:@"checkmark.circle.fill"
                  withConfiguration:[UIImageSymbolConfiguration configurationWithPointSize:16.0 weight:UIImageSymbolWeightSemibold]]
        : [UIImage systemImageNamed:@"circle"
                  withConfiguration:[UIImageSymbolConfiguration configurationWithPointSize:16.0 weight:UIImageSymbolWeightRegular]];
    cfg.imagePlacement = NSDirectionalRectEdgeTrailing;
    cfg.imagePadding = 8.0;
    cfg.contentInsets = NSDirectionalEdgeInsetsMake(10.0, 14.0, 10.0, 14.0);
    cfg.baseForegroundColor = selected ? CardEmerald() : [UIColor colorWithWhite:1.0 alpha:0.88];
    cfg.titleTextAttributesTransformer = ^NSDictionary<NSAttributedStringKey, id> *(NSDictionary<NSAttributedStringKey, id> *attrs) {
        NSMutableDictionary *updated = [attrs mutableCopy];
        updated[NSFontAttributeName] = [UIFont systemFontOfSize:14.5 weight:selected ? UIFontWeightSemibold : UIFontWeightMedium];
        return updated;
    };
    if (subtitle.length > 0) {
        cfg.subtitleTextAttributesTransformer = ^NSDictionary<NSAttributedStringKey, id> *(NSDictionary<NSAttributedStringKey, id> *attrs) {
            NSMutableDictionary *updated = [attrs mutableCopy];
            updated[NSFontAttributeName] = [UIFont systemFontOfSize:11.5 weight:UIFontWeightRegular];
            updated[NSForegroundColorAttributeName] = [UIColor colorWithWhite:1.0 alpha:0.55];
            return updated;
        };
    }
    row.configuration = cfg;
    row.contentHorizontalAlignment = UIControlContentHorizontalAlignmentFill;
    row.backgroundColor = selected ? [CardEmerald() colorWithAlphaComponent:0.16] : [UIColor colorWithWhite:1.0 alpha:0.06];
    row.layer.cornerRadius = 12.0;
    row.layer.borderWidth = selected ? 1.0 : 0.5;
    row.layer.borderColor = selected ? CardEmerald().CGColor : [UIColor colorWithWhite:1.0 alpha:0.12].CGColor;
    row.accessibilityIdentifier = a11yId;
    row.accessibilityTraits = UIAccessibilityTraitButton | (selected ? UIAccessibilityTraitSelected : 0);
    [row.heightAnchor constraintGreaterThanOrEqualToConstant:44.0].active = YES;
    [row addAction:[UIAction actionWithHandler:^(__kindof UIAction * _Nonnull action) {
        (void)action;
        if (handler) handler();
    }] forControlEvents:UIControlEventTouchUpInside];
    return row;
}

- (void)rebuildGamepadPresetRows {
    if (_presetListStack == nil) return;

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
        [signature appendFormat:@"|%@=%@:%lu", preset.presetId ?: @"", preset.name ?: @"",
         (unsigned long)(preset.landscapeProfile.macros.count + preset.portraitProfile.macros.count)];
    }
    if (_presetListStack.arrangedSubviews.count > 0 && [_lastPresetListSignature isEqualToString:signature]) {
        return;
    }
    _lastPresetListSignature = [signature copy];

    for (UIView *sub in [_presetListStack.arrangedSubviews copy]) {
        [_presetListStack removeArrangedSubview:sub];
        [sub removeFromSuperview];
    }

    __weak typeof(self) weakSelf = self;

    // 1. Custom Presets section (if user has any)
    if (layout.customPresets.count > 0) {
        [_presetListStack addArrangedSubview:MakeSectionCaption(CardLocalized(@"gamepad.preset.my_presets"))];
        for (VirtualGamepadCustomPreset *preset in layout.customPresets) {
            NSString *presetId = [preset.presetId copy];
            BOOL selected = (activeCustomId.length > 0 && [activeCustomId isEqualToString:presetId]);
            NSUInteger macroCount = MAX(preset.landscapeProfile.macros.count, preset.portraitProfile.macros.count);
            NSString *sub = (macroCount > 0)
                ? [NSString stringWithFormat:CardLocalized(@"card.gamepad.macro_count_format"), (unsigned long)macroCount]
                : nil;
            UIButton *row = [self makePresetRowButtonWithTitle:preset.name
                                                      subtitle:sub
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
                    [strongSelf rebuildGamepadPresetRows];
                }
            }];
            [_presetListStack addArrangedSubview:row];
        }
    }

    // 2. Built-in Templates section
    [_presetListStack addArrangedSubview:MakeSectionCaption(CardLocalized(@"gamepad.preset.builtin_templates"))];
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
        UIButton *row = [self makePresetRowButtonWithTitle:title
                                                  subtitle:nil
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
            [strongSelf rebuildGamepadPresetRows];
        }];
        [_presetListStack addArrangedSubview:row];
    }
}

- (void)handleGamepadLayoutDidChange:(NSNotification *)notification {
    (void)notification;
    if (_cardType == SLStreamPopoverCardTypeGamepad && !_isApplyingGamepadPreset) {
        [self rebuildGamepadPresetRows];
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

#pragma mark - 4. Microphone Micro-Card

- (NSInteger)segmentIndexForMicMode:(SLMicMode)mode {
    // Segmented order: 0 = Off, 1 = Auto on Demand, 2 = Manual On
    switch (mode) {
        case SLMicModeOff:    return 0;
        case SLMicModeAuto:   return 1;
        case SLMicModeManual: return 2;
    }
}

- (SLMicMode)micModeForSegmentIndex:(NSInteger)index {
    switch (index) {
        case 0:  return SLMicModeOff;
        case 2:  return SLMicModeManual;
        default: return SLMicModeAuto;
    }
}

- (void)buildMicCardBody {
    UIStackView *stack = [self makeScrollableBodyStack];

    // 1. Mode selector (Off / Auto on Demand / Manual On)
    UIStackView *modeSection = [[UIStackView alloc] init];
    modeSection.axis = UILayoutConstraintAxisVertical;
    modeSection.spacing = 6.0;
    [modeSection addArrangedSubview:MakeSectionCaption(CardLocalized(@"mic.mode.title"))];

    _micModeSegmented = MakeDarkSegmentedControl(@[
        CardLocalized(@"mic.mode.off"),
        CardLocalized(@"mic.mode.auto"),
        CardLocalized(@"mic.mode.manual"),
    ], @"mic-card-mode-selector");
    _micModeSegmented.selectedSegmentIndex = [self segmentIndexForMicMode:SLMicLoadModePreference(nil)];
    [_micModeSegmented addTarget:self action:@selector(handleMicModeChanged:) forControlEvents:UIControlEventValueChanged];
    [_micModeSegmented.heightAnchor constraintEqualToConstant:36.0].active = YES;
    [modeSection addArrangedSubview:_micModeSegmented];
    [stack addArrangedSubview:modeSection];

    // 2. Quick Mute / Unmute / Start button
    _micQuickActionButton = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration *btnCfg = [UIButtonConfiguration tintedButtonConfiguration];
    btnCfg.title = CardLocalized(@"mic.action.mute");
    btnCfg.image = [UIImage systemImageNamed:@"mic.fill"];
    btnCfg.imagePadding = 8.0;
    btnCfg.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    btnCfg.contentInsets = NSDirectionalEdgeInsetsMake(12.0, 14.0, 12.0, 14.0);
    btnCfg.baseForegroundColor = CardEmerald();
    btnCfg.baseBackgroundColor = CardEmerald();
    _micQuickActionButton.configuration = btnCfg;
    _micQuickActionButton.accessibilityIdentifier = @"mic-card-quick-toggle";
    [_micQuickActionButton.heightAnchor constraintGreaterThanOrEqualToConstant:46.0].active = YES;
    [_micQuickActionButton addTarget:self action:@selector(handleMicQuickToggleTapped) forControlEvents:UIControlEventTouchUpInside];
    [stack addArrangedSubview:_micQuickActionButton];

    // 3. Keep Bluetooth A2DP switch row
    UIView *a2dpBox = MakeGlassSectionBox();

    UILabel *a2dpTitle = [[UILabel alloc] init];
    a2dpTitle.text = CardLocalized(@"mic.keep_a2dp.title");
    a2dpTitle.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightMedium];
    a2dpTitle.textColor = UIColor.whiteColor;
    a2dpTitle.numberOfLines = 0;

    _micKeepA2DPSwitch = [[UISwitch alloc] init];
    _micKeepA2DPSwitch.onTintColor = CardEmerald();
    _micKeepA2DPSwitch.on = SLMicLoadKeepBluetoothA2DPPreference(nil);
    _micKeepA2DPSwitch.accessibilityIdentifier = @"mic-card-keep-a2dp-switch";
    [_micKeepA2DPSwitch setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [_micKeepA2DPSwitch addTarget:self action:@selector(handleMicKeepA2DPChanged:) forControlEvents:UIControlEventValueChanged];

    UIStackView *a2dpHeader = [[UIStackView alloc] initWithArrangedSubviews:@[a2dpTitle, _micKeepA2DPSwitch]];
    a2dpHeader.axis = UILayoutConstraintAxisHorizontal;
    a2dpHeader.alignment = UIStackViewAlignmentCenter;
    a2dpHeader.spacing = 10.0;

    UILabel *a2dpDetail = [[UILabel alloc] init];
    a2dpDetail.text = CardLocalized(@"mic.keep_a2dp.detail");
    a2dpDetail.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightRegular];
    a2dpDetail.textColor = [UIColor colorWithWhite:1.0 alpha:0.58];
    a2dpDetail.numberOfLines = 0;

    UIStackView *a2dpStack = [[UIStackView alloc] initWithArrangedSubviews:@[a2dpHeader, a2dpDetail]];
    a2dpStack.translatesAutoresizingMaskIntoConstraints = NO;
    a2dpStack.axis = UILayoutConstraintAxisVertical;
    a2dpStack.spacing = 6.0;
    [a2dpBox addSubview:a2dpStack];
    [NSLayoutConstraint activateConstraints:@[
        [a2dpStack.topAnchor constraintEqualToAnchor:a2dpBox.topAnchor constant:12.0],
        [a2dpStack.bottomAnchor constraintEqualToAnchor:a2dpBox.bottomAnchor constant:-12.0],
        [a2dpStack.leadingAnchor constraintEqualToAnchor:a2dpBox.leadingAnchor constant:14.0],
        [a2dpStack.trailingAnchor constraintEqualToAnchor:a2dpBox.trailingAnchor constant:-14.0],
    ]];
    [stack addArrangedSubview:a2dpBox];

    // 4. Live status caption
    _micStatusLabel = [[UILabel alloc] init];
    _micStatusLabel.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightRegular];
    _micStatusLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.70];
    _micStatusLabel.numberOfLines = 0;
    _micStatusLabel.accessibilityIdentifier = @"mic-card-status-label";
    [stack addArrangedSubview:_micStatusLabel];

    [self refreshMicCardViews];
}

- (void)refreshMicCardViews {
    if (_cardType != SLStreamPopoverCardTypeMic || _micModeSegmented == nil) return;

    SLMicStatusSnapshot *snap = _micStatusSnapshot;
    SLMicMode activeMode = snap ? snap.mode : SLMicLoadModePreference(nil);
    NSInteger segIdx = [self segmentIndexForMicMode:activeMode];
    if (_micModeSegmented.selectedSegmentIndex != segIdx) {
        _micModeSegmented.selectedSegmentIndex = segIdx;
    }

    BOOL keepA2DP = SLMicLoadKeepBluetoothA2DPPreference(nil);
    if (_micKeepA2DPSwitch.isOn != keepA2DP) {
        [_micKeepA2DPSwitch setOn:keepA2DP animated:NO];
    }

    NSString *badgeText = CardLocalized(@"mic.hud.standby");
    UIColor *badgeColor = [UIColor colorWithWhite:1.0 alpha:0.65];
    NSString *statusText = CardLocalized(activeMode == SLMicModeManual ? @"mic.status.standby_manual" : @"mic.status.standby_auto");
    UIColor *statusColor = [UIColor colorWithWhite:1.0 alpha:0.68];

    NSString *buttonTitle = CardLocalized(@"mic.action.mute");
    NSString *buttonSymbol = @"mic.slash";
    UIColor *buttonTint = CardEmerald();
    BOOL buttonEnabled = YES;

    if (snap == nil || !snap.supported) {
        badgeText = CardLocalized(@"mic.mode.off");
        statusText = CardLocalized(@"mic.status.unavailable");
        buttonEnabled = NO;
    } else if (!snap.hostEnabled) {
        badgeText = CardLocalized(@"mic.mode.off");
        statusText = CardLocalized(@"mic.status.host_disabled");
        buttonEnabled = NO;
    } else if (snap.mode == SLMicModeOff) {
        badgeText = CardLocalized(@"mic.mode.off");
        statusText = CardLocalized(@"mic.status.off");
        buttonTitle = CardLocalized(@"mic.action.enable_manual");
        buttonSymbol = @"mic.fill";
    } else if (snap.uiState == SLMicUiStateDriverMissing) {
        badgeText = CardLocalized(@"mic.hud.driver_missing");
        badgeColor = CardAmber();
        statusText = CardLocalized(@"mic.status.driver_missing");
        statusColor = CardAmber();
        buttonEnabled = NO;
    } else if (snap.uiState == SLMicUiStateError) {
        badgeText = CardLocalized(@"mic.hud.error");
        badgeColor = CardCoral();
        statusText = CardLocalized(snap.errorReason == SLMicErrorReasonPermissionDenied
                                   ? @"mic.status.permission_denied"
                                   : @"mic.status.capture_failed");
        statusColor = CardCoral();
        buttonTitle = CardLocalized(snap.mode == SLMicModeManual ? @"mic.action.start" : @"mic.action.unmute");
        buttonSymbol = @"mic.fill";
        buttonTint = CardCoral();
    } else if (snap.uiState == SLMicUiStateMuted || snap.muted) {
        badgeText = CardLocalized(@"mic.hud.muted");
        badgeColor = CardAmber();
        statusText = CardLocalized(@"mic.status.muted");
        statusColor = CardAmber();
        buttonTitle = CardLocalized(@"mic.action.unmute");
        buttonSymbol = @"mic.fill";
        buttonTint = CardAmber();
    } else if (snap.capturing) {
        badgeText = CardLocalized(@"mic.hud.live");
        badgeColor = CardEmerald();
        statusText = CardLocalized(snap.uiState == SLMicUiStateManualActive
                                   ? @"mic.status.live_manual"
                                   : @"mic.status.live_auto");
        statusColor = CardEmerald();
        buttonTitle = CardLocalized(snap.mode == SLMicModeManual ? @"mic.action.stop" : @"mic.action.mute");
        buttonSymbol = snap.mode == SLMicModeManual ? @"stop.circle.fill" : @"mic.slash.fill";
        buttonTint = CardCoral();
    } else if (snap.mode == SLMicModeManual) {
        buttonTitle = CardLocalized(@"mic.action.start");
        buttonSymbol = @"mic.fill";
    }

    _headerBadgeLabel.text = [NSString stringWithFormat:@"  %@  ", badgeText];
    _headerBadgeLabel.textColor = badgeColor;
    _headerBadgeLabel.backgroundColor = [badgeColor colorWithAlphaComponent:0.18];

    _micStatusLabel.text = statusText;
    _micStatusLabel.textColor = statusColor;

    UIButtonConfiguration *updatedCfg = _micQuickActionButton.configuration;
    updatedCfg.title = buttonTitle;
    updatedCfg.image = [UIImage systemImageNamed:buttonSymbol];
    updatedCfg.baseForegroundColor = buttonTint;
    updatedCfg.baseBackgroundColor = buttonTint;
    updatedCfg.titleTextAttributesTransformer = ^NSDictionary<NSAttributedStringKey, id> *(NSDictionary<NSAttributedStringKey, id> *attrs) {
        NSMutableDictionary *updated = [attrs mutableCopy];
        updated[NSFontAttributeName] = [UIFont systemFontOfSize:15.0 weight:UIFontWeightSemibold];
        return updated;
    };
    _micQuickActionButton.configuration = updatedCfg;
    _micQuickActionButton.enabled = buttonEnabled;
}

- (void)handleMicModeChanged:(UISegmentedControl *)sender {
    SLMicMode mode = [self micModeForSegmentIndex:sender.selectedSegmentIndex];
    [_selectionHaptic selectionChanged];
    SLMicSaveModePreference(mode, nil);
    if (self.onMicModeChanged) {
        self.onMicModeChanged(mode);
    }
}

- (void)handleMicQuickToggleTapped {
    [_selectionHaptic selectionChanged];
    if (self.onMicToggleMuteOrManual) {
        self.onMicToggleMuteOrManual();
    }
}

- (void)handleMicKeepA2DPChanged:(UISwitch *)sender {
    SLMicSaveKeepBluetoothA2DPPreference(sender.isOn, nil);
    if (self.onMicKeepBluetoothA2DPChanged) {
        self.onMicKeepBluetoothA2DPChanged(sender.isOn);
    }
}

#pragma mark - 5. Clipboard Micro-Card

- (void)buildClipboardCardBody {
    UIStackView *stack = [self makeScrollableBodyStack];

    // 1. Bidirectional Auto-Sync toggle box
    UIView *syncBox = MakeGlassSectionBox();

    UILabel *syncTitle = [[UILabel alloc] init];
    syncTitle.text = CardLocalized(@"radial.shortcuts.clipboard_auto_sync");
    syncTitle.font = [UIFont systemFontOfSize:15.0 weight:UIFontWeightMedium];
    syncTitle.textColor = UIColor.whiteColor;
    syncTitle.numberOfLines = 0;

    _clipboardSyncSwitch = [[UISwitch alloc] init];
    _clipboardSyncSwitch.onTintColor = CardEmerald();
    _clipboardSyncSwitch.on = self.clipboardSyncEnabled;
    _clipboardSyncSwitch.accessibilityIdentifier = @"clipboard-card-sync-switch";
    [_clipboardSyncSwitch setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [_clipboardSyncSwitch addTarget:self action:@selector(handleClipboardSyncSwitchChanged:) forControlEvents:UIControlEventValueChanged];

    UIStackView *syncHeader = [[UIStackView alloc] initWithArrangedSubviews:@[syncTitle, _clipboardSyncSwitch]];
    syncHeader.axis = UILayoutConstraintAxisHorizontal;
    syncHeader.alignment = UIStackViewAlignmentCenter;
    syncHeader.spacing = 10.0;

    UILabel *descLabel = [[UILabel alloc] init];
    descLabel.text = CardLocalized(@"clipboard.description");
    descLabel.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightRegular];
    descLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.62];
    descLabel.numberOfLines = 0;

    UIStackView *syncStack = [[UIStackView alloc] initWithArrangedSubviews:@[syncHeader, descLabel]];
    syncStack.translatesAutoresizingMaskIntoConstraints = NO;
    syncStack.axis = UILayoutConstraintAxisVertical;
    syncStack.spacing = 8.0;
    [syncBox addSubview:syncStack];
    [NSLayoutConstraint activateConstraints:@[
        [syncStack.topAnchor constraintEqualToAnchor:syncBox.topAnchor constant:12.0],
        [syncStack.bottomAnchor constraintEqualToAnchor:syncBox.bottomAnchor constant:-12.0],
        [syncStack.leadingAnchor constraintEqualToAnchor:syncBox.leadingAnchor constant:14.0],
        [syncStack.trailingAnchor constraintEqualToAnchor:syncBox.trailingAnchor constant:-14.0],
    ]];
    [stack addArrangedSubview:syncBox];

    // 2. Prominent Send Clipboard to Host CTA button
    _sendClipboardButton = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration *sendCfg = [UIButtonConfiguration filledButtonConfiguration];
    sendCfg.title = CardLocalized(@"clipboard.send_to_host");
    sendCfg.image = [UIImage systemImageNamed:@"doc.on.clipboard"];
    sendCfg.imagePadding = 8.0;
    sendCfg.baseBackgroundColor = CardEmeraldFill();
    sendCfg.baseForegroundColor = UIColor.whiteColor;
    sendCfg.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    sendCfg.contentInsets = NSDirectionalEdgeInsetsMake(12.0, 14.0, 12.0, 14.0);
    sendCfg.titleTextAttributesTransformer = ^NSDictionary<NSAttributedStringKey, id> *(NSDictionary<NSAttributedStringKey, id> *attrs) {
        NSMutableDictionary *updated = [attrs mutableCopy];
        updated[NSFontAttributeName] = [UIFont systemFontOfSize:15.0 weight:UIFontWeightSemibold];
        return updated;
    };
    _sendClipboardButton.configuration = sendCfg;
    _sendClipboardButton.layer.cornerRadius = 14.0;
    _sendClipboardButton.layer.borderWidth = 0.75;
    _sendClipboardButton.layer.borderColor = [CardEmerald() colorWithAlphaComponent:0.55].CGColor;
    _sendClipboardButton.clipsToBounds = YES;
    _sendClipboardButton.accessibilityIdentifier = @"clipboard-card-send-button";
    [_sendClipboardButton.heightAnchor constraintGreaterThanOrEqualToConstant:48.0].active = YES;
    [_sendClipboardButton addTarget:self action:@selector(handleSendClipboardTapped) forControlEvents:UIControlEventTouchUpInside];
    [stack addArrangedSubview:_sendClipboardButton];

    // 3. Inline live status feedback
    _clipboardStatusLabel = [[UILabel alloc] init];
    _clipboardStatusLabel.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightMedium];
    _clipboardStatusLabel.textColor = _clipboardStatusIsError ? CardCoral() : CardEmerald();
    _clipboardStatusLabel.text = _clipboardStatusMessage;
    _clipboardStatusLabel.numberOfLines = 0;
    _clipboardStatusLabel.hidden = (_clipboardStatusMessage.length == 0);
    _clipboardStatusLabel.accessibilityIdentifier = @"clipboard-card-status";
    [stack addArrangedSubview:_clipboardStatusLabel];
}

- (void)handleSendClipboardTapped {
    if (self.onSendClipboard == nil) return;
    [_selectionHaptic selectionChanged];
    _sendClipboardButton.enabled = NO;
    _clipboardStatusLabel.text = CardLocalized(@"clipboard.sending");
    _clipboardStatusLabel.textColor = [UIColor colorWithWhite:1.0 alpha:0.68];
    _clipboardStatusLabel.hidden = NO;
    __weak typeof(self) weakSelf = self;
    self.onSendClipboard(^(NSString *statusMessage, BOOL isError) {
        dispatch_async(dispatch_get_main_queue(), ^{
            SLStreamPopoverCardViewController *strongSelf = weakSelf;
            if (!strongSelf) return;
            strongSelf->_sendClipboardButton.enabled = YES;
            strongSelf->_clipboardStatusMessage = [statusMessage copy];
            strongSelf->_clipboardStatusIsError = isError;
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

#pragma mark - 6. Shortcuts Micro-Card

- (void)buildShortcutsCardBody {
    [self detachEmbeddedChildViewControllers];

    _shortcutsVC = [[KeyboardShortcutsViewController alloc] initWithHostPlatform:_host.hostPlatform];
    __weak typeof(self) weakSelf = self;
    _shortcutsVC.shortcutHandler = ^(KeyboardShortcut *shortcut) {
        if (weakSelf.onKeyboardShortcut) weakSelf.onKeyboardShortcut(shortcut);
    };
    _shortcutsVC.editingHandler = ^{
        if (weakSelf.onShortcutEditing) weakSelf.onShortcutEditing();
    };
    [self addChildViewController:_shortcutsVC];
    [_bodyHost addSubview:_shortcutsVC.view];
    _shortcutsVC.view.backgroundColor = UIColor.clearColor;
    PinViewToEdges(_shortcutsVC.view, _bodyHost);
    [_shortcutsVC didMoveToParentViewController:self];
}

#pragma mark - Live State Updates

- (void)setRemoteRoute:(BOOL)remoteRoute {
    _remoteRoute = remoteRoute;
    [self refreshDisplayCardViews];
}

- (void)setClipboardSyncEnabled:(BOOL)clipboardSyncEnabled {
    _clipboardSyncEnabled = clipboardSyncEnabled;
    if (_clipboardSyncSwitch != nil && _clipboardSyncSwitch.isOn != clipboardSyncEnabled) {
        [_clipboardSyncSwitch setOn:clipboardSyncEnabled animated:YES];
    }
}

- (void)updateClipboardSyncEnabled:(BOOL)enabled statusMessage:(NSString *)message isError:(BOOL)isError {
    self.clipboardSyncEnabled = enabled;
    if (message.length > 0) {
        _clipboardStatusMessage = [message copy];
        _clipboardStatusIsError = isError;
        if (_clipboardStatusLabel != nil) {
            _clipboardStatusLabel.text = message;
            _clipboardStatusLabel.textColor = isError ? CardCoral() : CardEmerald();
            _clipboardStatusLabel.hidden = NO;
        }
    }
}

- (void)setMicStatusSnapshot:(SLMicStatusSnapshot *)micStatusSnapshot {
    _micStatusSnapshot = [micStatusSnapshot copy];
    [self refreshMicCardViews];
}

- (void)updateMicStatusSnapshot:(SLMicStatusSnapshot *)snapshot {
    self.micStatusSnapshot = snapshot;
}

- (void)updateManualVideoSettings:(ManualVideoSettings *)settings
                        available:(BOOL)available
                         updating:(BOOL)updating
                          message:(NSString *)message
                          isError:(BOOL)isError
           confirmedBitrateBudget:(NSInteger)confirmedBitrateBudget {
    _manualVideoSettings = [settings copy];
    _manualVideoAvailable = available;
    _manualVideoUpdating = updating;
    _manualVideoMessage = [message copy];
    _manualVideoIsError = isError;
    if (confirmedBitrateBudget > 0) {
        _confirmedBitrateBudget = confirmedBitrateBudget;
    }
    [self refreshDisplayCardViews];
}

#pragma mark - Full-Root Responsive Centering & Keyboard Avoidance

- (void)setPresentationContainerFrame:(CGRect)presentationContainerFrame {
    if (CGRectEqualToRect(_presentationContainerFrame, presentationContainerFrame)) return;
    _presentationContainerFrame = presentationContainerFrame;
    [self.viewIfLoaded setNeedsLayout];
}

- (void)setFillContainerMode:(BOOL)fillContainerMode {
    if (_fillContainerMode == fillContainerMode) return;
    _fillContainerMode = fillContainerMode;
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

    CGRect container = CGRectIsEmpty(self.presentationContainerFrame)
        ? self.view.safeAreaLayoutGuide.layoutFrame
        : self.presentationContainerFrame;
    if (CGRectIsEmpty(container)) {
        container = self.view.bounds;
    }

    // In half-folded separate-controls mode (iPhone Duo portrait), keep the scrim strictly
    // inside the lower operations half so the upper video display remains 100% unobstructed.
    _scrimButton.frame = self.fillContainerMode ? container : self.view.bounds;

    // Respect active keyboard cleanly without squishing content
    CGRect keyboard = [SLKeyboardFrameTracker.sharedTracker effectiveKeyboardLayoutFrameInView:self.view];
    BOOL keyboardVisible = (keyboard.size.height > self.view.safeAreaInsets.bottom + 1.0 && CGRectIntersectsRect(container, keyboard));
    if (keyboardVisible) {
        CGFloat maxBottom = CGRectGetMinY(keyboard) - 10.0;
        if (maxBottom > CGRectGetMinY(container) + 150.0) {
            container.size.height = MIN(container.size.height, maxBottom - CGRectGetMinY(container));
        }
    }

    CGFloat cardWidth;
    CGFloat desiredHeight;
    if (self.fillContainerMode) {
        // Fill nearly the entire bottom operations surface with clean 8pt margins (never crossing hinge).
        cardWidth = MIN(container.size.width, MAX(240.0, container.size.width - 16.0));
        desiredHeight = MIN(container.size.height, MAX(120.0, container.size.height - 16.0));
    } else {
        // Fullscreen / unfolded / standard iPhone & iPad: comfortable centered modal card.
        CGFloat maxAllowedWidth = MAX(240.0, container.size.width - 24.0);
        cardWidth = MIN(kCardMaxWidth, maxAllowedWidth);

        CGFloat maxAllowedHeight = MIN(kCardMaxHeight, MAX(180.0, container.size.height - 32.0));
        switch (_cardType) {
            case SLStreamPopoverCardTypeDisplay:
                desiredHeight = MIN(maxAllowedHeight, 376.0);
                break;
            case SLStreamPopoverCardTypeTouch:
                desiredHeight = MIN(maxAllowedHeight, 446.0);
                break;
            case SLStreamPopoverCardTypeGamepad: {
                NSUInteger customCount = [[VirtualGamepadLayoutStore sharedStore] loadLayout].customPresets.count;
                CGFloat preferred = 396.0 + MIN((CGFloat)customCount, 3.0) * 52.0;
                desiredHeight = MIN(maxAllowedHeight, preferred);
                break;
            }
            case SLStreamPopoverCardTypeMic:
                desiredHeight = MIN(maxAllowedHeight, 360.0);
                break;
            case SLStreamPopoverCardTypeClipboard:
                desiredHeight = MIN(maxAllowedHeight, 276.0);
                break;
            case SLStreamPopoverCardTypeShortcuts:
                desiredHeight = MIN(maxAllowedHeight, 540.0);
                break;
        }
    }

    CGRect targetFrame = CGRectMake(round(CGRectGetMidX(container) - cardWidth * 0.5),
                                    round(CGRectGetMidY(container) - desiredHeight * 0.5),
                                    round(cardWidth),
                                    round(desiredHeight));
    _shadowContainer.bounds = CGRectMake(0.0, 0.0, targetFrame.size.width, targetFrame.size.height);
    _shadowContainer.center = CGPointMake(CGRectGetMidX(targetFrame), CGRectGetMidY(targetFrame));
    _cardContainer.frame = _shadowContainer.bounds;
    _shadowContainer.layer.shadowPath = [UIBezierPath bezierPathWithRoundedRect:_shadowContainer.bounds cornerRadius:kCardCornerRadius].CGPath;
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
