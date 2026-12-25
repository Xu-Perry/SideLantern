#import <UIKit/UIKit.h>
#import "ManualVideoSettings.h"
#import "SLMicProtocol.h"

#if !TARGET_OS_TV

@class TemporaryHost;
@class KeyboardShortcut;

NS_ASSUME_NONNULL_BEGIN

/**
 * @brief Six dedicated domain micro-cards opened from the Dual-Ring Stream Radial Control Hub.
 *        Each card is focused on a single concern (no catch-all Settings page).
 */
typedef NS_ENUM(NSInteger, SLStreamPopoverCardType) {
    SLStreamPopoverCardTypeDisplay   = 0, ///< Display / Video: Resolution, Frame Rate, Bitrate live hot-switch
    SLStreamPopoverCardTypeTouch     = 1, ///< Touch & Trackpad: Touch mode, pointer speed, scroll direction, 3-finger gesture
    SLStreamPopoverCardTypeGamepad   = 2, ///< Gamepad Presets: Toggle, built-in & custom preset list, layout editor launcher
    SLStreamPopoverCardTypeMic       = 3, ///< Microphone: Mode (Off / Auto / Manual), Mute/Unmute, Keep A2DP, live status
    SLStreamPopoverCardTypeClipboard = 4, ///< Clipboard: Bidirectional auto-sync toggle, Send Clipboard to Host, live status
    SLStreamPopoverCardTypeShortcuts = 5, ///< Shortcuts: Embedded KeyboardShortcutsViewController
};

/**
 * @brief Centered translucent dark-glass modal domain micro-card presented in full root bounds.
 */
@interface SLStreamPopoverCardViewController : UIViewController

@property (nonatomic, readonly) SLStreamPopoverCardType cardType;

// Shared state
@property (nonatomic) CGRect presentationContainerFrame;
@property (nonatomic) BOOL fillContainerMode;
@property (nonatomic) BOOL gamepadEnabled;
@property (nonatomic) BOOL remoteRoute;
@property (nonatomic) BOOL clipboardSyncEnabled;
@property (nonatomic, strong, nullable) ManualVideoSettings *fallbackVideoSettings;
@property (nonatomic, strong, nullable) SLMicStatusSnapshot *micStatusSnapshot;

// Callbacks
@property (nonatomic, copy, nullable) void (^onDismiss)(void);
@property (nonatomic, copy, nullable) void (^onGamepadEnabledChanged)(BOOL enabled);
@property (nonatomic, copy, nullable) void (^onGamepadPresetApplied)(void);
@property (nonatomic, copy, nullable) void (^onEditGamepadLayout)(void);
@property (nonatomic, copy, nullable) void (^onSettingsChanged)(void);
@property (nonatomic, copy, nullable) void (^onKeyboardShortcut)(KeyboardShortcut *shortcut);
@property (nonatomic, copy, nullable) void (^onShortcutEditing)(void);
@property (nonatomic, copy, nullable) void (^onBitrateInteractionStarted)(void);
@property (nonatomic, copy, nullable) void (^onVideoSettingsChanged)(ManualVideoSettings *settings, ManualVideoFields fields);
@property (nonatomic, copy, nullable) void (^onCustomResolutionRequested)(NSInteger currentWidth, NSInteger currentHeight);
@property (nonatomic, copy, nullable) void (^onClipboardSyncChanged)(BOOL enabled);
@property (nonatomic, copy, nullable) void (^onSendClipboard)(void (^completion)(NSString *statusMessage, BOOL isError));
@property (nonatomic, copy, nullable) void (^onMicModeChanged)(SLMicMode mode);
@property (nonatomic, copy, nullable) void (^onMicToggleMuteOrManual)(void);
@property (nonatomic, copy, nullable) void (^onMicKeepBluetoothA2DPChanged)(BOOL keepA2DP);

/**
 * @brief Initialize a focused dark-glass domain micro-card of the given type.
 *
 * @param cardType Which domain micro-card to present.
 * @param host Active paired host, or nil in simulator layout preview mode.
 * @return Configured popover micro-card view controller.
 */
- (instancetype)initWithCardType:(SLStreamPopoverCardType)cardType
                            host:(nullable TemporaryHost *)host;

- (void)animatePresentation;
- (void)animateDismissalWithCompletion:(nullable void (^)(void))completion;

/**
 * @brief Detach any embedded child view controllers in strict UIKit containment order.
 */
- (void)detachEmbeddedChildViewControllers;

- (void)updateManualVideoSettings:(nullable ManualVideoSettings *)settings
                        available:(BOOL)available
                         updating:(BOOL)updating
                          message:(nullable NSString *)message
                          isError:(BOOL)isError
           confirmedBitrateBudget:(NSInteger)confirmedBitrateBudget;
- (void)updateClipboardSyncEnabled:(BOOL)enabled statusMessage:(nullable NSString *)message isError:(BOOL)isError;
- (void)updateMicStatusSnapshot:(nullable SLMicStatusSnapshot *)snapshot;

@end

NS_ASSUME_NONNULL_END

#endif
