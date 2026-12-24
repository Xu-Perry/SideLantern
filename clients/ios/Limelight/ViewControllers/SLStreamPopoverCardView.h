#import <UIKit/UIKit.h>
#import "ManualVideoSettings.h"
#import "SLMicProtocol.h"

#if !TARGET_OS_TV

@class TemporaryHost;
@class SettingsViewController;
@class KeyboardShortcut;

NS_ASSUME_NONNULL_BEGIN

/**
 * @brief Focused centered dark-glass floating cards opened from the iOS Stream Radial Control Hub.
 */
typedef NS_ENUM(NSInteger, SLStreamPopoverCardType) {
    SLStreamPopoverCardTypeGamepad   = 0, ///< Compact Virtual Gamepad toggle, presets, and editor launcher
    SLStreamPopoverCardTypeShortcuts = 1, ///< Show Desktop, Clipboard quick actions + KeyboardShortcutsViewController
    SLStreamPopoverCardTypeSettings  = 2, ///< Full in-stream SettingsViewController + Rotate Screen action
};

/**
 * @brief Centered translucent dark-glass modal card view controller replacing the heavy in-stream sidebar.
 */
@interface SLStreamPopoverCardViewController : UIViewController

@property (nonatomic, readonly) SLStreamPopoverCardType cardType;
@property (nonatomic, readonly, nullable) SettingsViewController *settingsViewController;

// Shared state
@property (nonatomic) CGRect presentationContainerFrame;
@property (nonatomic) BOOL gamepadEnabled;
@property (nonatomic) BOOL onScreenControlsAvailable;
@property (nonatomic) BOOL remoteRoute;
@property (nonatomic) BOOL clipboardSyncEnabled;
@property (nonatomic, strong, nullable) SLMicStatusSnapshot *micStatusSnapshot;

// Callbacks
@property (nonatomic, copy, nullable) void (^onDismiss)(void);
@property (nonatomic, copy, nullable) void (^onGamepadEnabledChanged)(BOOL enabled);
@property (nonatomic, copy, nullable) void (^onGamepadPresetApplied)(void);
@property (nonatomic, copy, nullable) void (^onEditGamepadLayout)(void);
@property (nonatomic, copy, nullable) void (^onRotateScreen)(void);
@property (nonatomic, copy, nullable) void (^onSettingsChanged)(void);
@property (nonatomic, copy, nullable) void (^onKeyboardShortcut)(KeyboardShortcut *shortcut);
@property (nonatomic, copy, nullable) void (^onShortcutEditing)(void);
@property (nonatomic, copy, nullable) void (^onBitrateInteractionStarted)(void);
@property (nonatomic, copy, nullable) void (^onVideoSettingsChanged)(ManualVideoSettings *settings, ManualVideoFields fields);
@property (nonatomic, copy, nullable) void (^onClipboardSyncChanged)(BOOL enabled);
@property (nonatomic, copy, nullable) void (^onSendClipboard)(void (^completion)(NSString *statusMessage, BOOL isError));
@property (nonatomic, copy, nullable) void (^onSendClipboardText)(NSString *text, void (^completion)(NSString *statusMessage, BOOL isError));
@property (nonatomic, copy, nullable) void (^onMicModeChanged)(SLMicMode mode);
@property (nonatomic, copy, nullable) void (^onMicToggleMuteOrManual)(void);
@property (nonatomic, copy, nullable) void (^onMicKeepBluetoothA2DPChanged)(BOOL keepA2DP);

/**
 * @brief Initialize a focused dark-glass floating card of the given type.
 *
 * @param cardType Which card to present (Gamepad, Shortcuts & Clipboard, or Stream Settings).
 * @param storyboard Storyboard used to instantiate `SettingsViewController` when `cardType == Settings`.
 * @param host Active paired host, or nil in simulator layout preview mode.
 * @return Configured popover card view controller.
 */
- (instancetype)initWithCardType:(SLStreamPopoverCardType)cardType
                      storyboard:(nullable UIStoryboard *)storyboard
                            host:(nullable TemporaryHost *)host;

- (void)animatePresentation;
- (void)animateDismissalWithCompletion:(nullable void (^)(void))completion;
- (void)saveSettingsIfNeeded;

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
