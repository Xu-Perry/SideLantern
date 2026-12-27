#import <UIKit/UIKit.h>
#import <unistd.h>
#import <objc/runtime.h>

// Loaded into the simulator's Debug app to exercise the production objects.
@protocol TouchCheckStream <NSObject>
@property (nonatomic, readonly) BOOL absoluteTouchMode;
@property (nonatomic, readonly) NSInteger touchMode;
@property (nonatomic, readonly, getter=isKeyboardVisible) BOOL keyboardVisible;
- (void)applyOnScreenControlsLevel:(NSInteger)level;
- (NSInteger)getCurrentOscState;
- (void)cancelTouchInput;
- (void)updateVideoWidth:(int)width height:(int)height;
- (CGRect)getVideoAreaFrame;
@end
@protocol TouchCheckController <NSObject>
- (void)applyLiveSettings;
- (void)toggleStreamSettings;
@end
@protocol TouchCheckData <NSObject>
- (id)getSettings;
- (void)saveAbsoluteTouchMode:(BOOL)mode;
- (void)saveTouchMode:(NSInteger)mode;
- (void)saveLiveControls:(NSNumber *)controls statistics:(NSNumber *)statistics;
@end
@protocol DisplayCheckLaunch <NSObject>
- (void)prepareToStreamApp:(id)app;
- (void)openDesktopForHost:(id)host source:(UIView *)source target:(NSInteger)target;
- (void)openDesktopForHost:(id)host source:(UIView *)source target:(NSInteger)target joinPolicy:(NSString *)joinPolicy;
- (void)appClicked:(id)app view:(UIView *)view;
@end
@protocol DisplayCheckBrowser <NSObject>
- (void)updateStreamModes:(id)modes forHostUUID:(NSString *)hostUUID;
@end
@protocol DisplayCheckModes <NSObject>
- (void)populateWithData:(NSData *)data;
@end
@protocol DisplayCheckHTTP <NSObject>
- (id)initWithAddress:(NSString *)address httpsPort:(unsigned short)port serverCert:(NSData *)cert;
- (NSURLRequest *)newLaunchOrResumeRequest:(NSString *)verb config:(id)config;
@end
@protocol DisplayCheckHeader <NSObject>
- (id)initWithFrame:(CGRect)frame;
- (void)configure:(id)host cache:(NSCache *)cache allApps:(BOOL)allApps;
@end
@protocol AppMenuCheckButton <NSObject>
- (id)initWithApp:(id)app cache:(NSCache *)cache delegate:(id)delegate;
- (void)showAppMenu:(UIGestureRecognizer *)gesture;
@end
@protocol AppMenuCheckMain <NSObject>
- (void)appLongClicked:(id)app view:(UIView *)view;
@end

@interface AppMenuCallbackRecorder : NSObject
@property (nonatomic) NSUInteger menuCount;
@end
@implementation AppMenuCallbackRecorder
- (void)appLongClicked:(id)app view:(UIView *)view { self.menuCount++; }
@end
@interface AppMenuLongPress : UILongPressGestureRecognizer
@property (nonatomic) UIGestureRecognizerState reportedState;
@end
@implementation AppMenuLongPress
- (UIGestureRecognizerState)state { return self.reportedState; }
@end
@interface AppMenuSecondaryClick : UITapGestureRecognizer
@property (nonatomic) UIGestureRecognizerState reportedState;
@end
@implementation AppMenuSecondaryClick
- (UIGestureRecognizerState)state { return self.reportedState; }
@end

@interface TouchCheckContact : NSObject
@property (nonatomic) CGPoint point;
@property (nonatomic) NSTimeInterval timestamp;
@end
@implementation TouchCheckContact
- (UITouchType)type { return UITouchTypeDirect; }
- (CGPoint)locationInView:(UIView *)view { return self.point; }
- (CGFloat)force { return 0.5; }
- (CGFloat)maximumPossibleForce { return 1.0; }
- (CGFloat)majorRadius { return 10.0; }
@end
@interface TouchCheckEvent : NSObject
@property (nonatomic) NSSet *allTouches;
@end
@implementation TouchCheckEvent
@end

static void Require(BOOL condition, NSString *message) {
    if (!condition) @throw [NSException exceptionWithName:@"TouchModeCheckFailed" reason:message userInfo:nil];
}
static void Wait(NSTimeInterval delay) { [NSThread sleepForTimeInterval:delay]; }
static void OnMain(void (^action)(void)) {
    __block NSException *failure;
    dispatch_sync(dispatch_get_main_queue(), ^{
        @try { action(); } @catch (NSException *exception) { failure = exception; }
    });
    if (failure) @throw failure;
}
static id Handler(id stream) { return [stream valueForKey:@"touchHandler"]; }
static BOOL Flag(id object, NSString *key) { return [[object valueForKey:key] boolValue]; }
static void Begin(id stream, TouchCheckContact *touch, TouchCheckEvent *event) {
    event.allTouches = [NSSet setWithObject:touch];
    [(UIResponder *)stream touchesBegan:(id)event.allTouches withEvent:(id)event];
}
static void End(id stream, TouchCheckContact *touch, TouchCheckEvent *event) {
    [(UIResponder *)stream touchesEnded:(id)[NSSet setWithObject:touch] withEvent:(id)event];
}
static void ChangeTouchMode(id<TouchCheckData> data, id<TouchCheckController> controller, NSInteger mode) {
    [data saveTouchMode:mode];
    [controller applyLiveSettings];
}
static void ChangeMode(id<TouchCheckData> data, id<TouchCheckController> controller, BOOL absolute) {
    [data saveAbsoluteTouchMode:absolute];
    [controller applyLiveSettings];
}

static NSUInteger displaySegueCount;
static void RecordSegue(id object, SEL selector, NSString *identifier, id sender) {
    Require([identifier isEqualToString:@"createStreamFrame"], @"Display entry used the wrong destination");
    displaySegueCount++;
}
static BOOL ContainsTargetSelector(UIView *view) {
    if ([view isKindOfClass:NSClassFromString(@"StreamTargetSettingsView")]) return YES;
    for (UIView *child in view.subviews) if (ContainsTargetSelector(child)) return YES;
    return NO;
}
static void CheckDisplayEntry(void) {
    NSString *hostUUID = @"display-entry-check";
    id host = [NSClassFromString(@"TemporaryHost") new];
    [host setValue:hostUUID forKey:@"uuid"];
    [host setValue:@"Display entry check" forKey:@"name"];
    [host setValue:@"127.0.0.1" forKey:@"activeAddress"];
    [host setValue:@47984 forKey:@"httpsPort"];
    [host setValue:@2 forKey:@"state"]; [host setValue:@2 forKey:@"pairState"];
    id app = [NSClassFromString(@"TemporaryApp") new];
    [app setValue:@"Desktop" forKey:@"name"]; [app setValue:@"1" forKey:@"id"]; [app setValue:host forKey:@"host"];
    id game = [NSClassFromString(@"TemporaryApp") new];
    [game setValue:@"CyberGame" forKey:@"name"]; [game setValue:@"2" forKey:@"id"]; [game setValue:host forKey:@"host"];
    [host setValue:[NSSet setWithObjects:app, game, nil] forKey:@"appList"];
    Class mainClass = NSClassFromString(@"MainFrameViewController");
    Class testClass = objc_allocateClassPair(mainClass, "DisplayEntryCheckController", 0);
    SEL segue = @selector(performSegueWithIdentifier:sender:);
    class_addMethod(testClass, segue, (IMP)RecordSegue, method_getTypeEncoding(class_getInstanceMethod(mainClass, segue)));
    objc_registerClassPair(testClass);
    id<DisplayCheckLaunch> main = [(UICollectionViewController *)[testClass alloc] initWithCollectionViewLayout:[UICollectionViewFlowLayout new]];
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    id oldTarget = [defaults objectForKey:@"SideLantern.StreamTarget"];
    NSString *hostTargetKey = [@"SideLantern.HostStreamTarget." stringByAppendingString:hostUUID];
    id oldHostTarget = [defaults objectForKey:hostTargetKey];
    @try {
        [defaults setObject:@"wireless_display" forKey:@"SideLantern.StreamTarget"];
        [defaults removeObjectForKey:hostTargetKey];
        [main prepareToStreamApp:app];
        Require([[[(id)main valueForKey:@"streamConfig"] valueForKey:@"sideLanternMode"] isEqualToString:@"primary"], @"An old saved target changed the normal desktop mode");
        Require([[(id)main valueForKey:@"streamConfig"] valueForKey:@"sideLanternJoinPolicy"] == nil, @"Normal desktop launch must not include joinPolicy");

        id owner = [NSClassFromString(@"DeviceBrowserViewController") new];
        [owner setValue:^BOOL(id selectedHost) { return YES; } forKey:@"supportsFiles"];
        [owner setValue:^(id selectedHost, UIView *source, NSString *joinPolicy) {
            [main openDesktopForHost:selectedHost source:source target:0 joinPolicy:joinPolicy];
        } forKey:@"openPrimaryDisplay"];
        [owner setValue:^(id selectedHost, UIView *source, NSString *joinPolicy) {
            [main openDesktopForHost:selectedHost source:source target:1 joinPolicy:joinPolicy];
        } forKey:@"openSecondaryDisplay"];
        [owner setValue:^(id selectedHost, UIView *source) { [main openDesktopForHost:selectedHost source:source target:2]; } forKey:@"openWirelessDisplay"];

        // Feed Option A multi-virtual-display stream modes (idle primary)
        NSString *idleXml = @"<root status_code=\"200\" version=\"1\" multi_virtual_display=\"1\" active_sessions=\"0\" primary_active=\"0\" primary_viewers=\"\">"
            "<mode id=\"primary\" available=\"1\" reason=\"\" width=\"2560\" height=\"1440\"/>"
            "<mode id=\"secondary\" available=\"1\" reason=\"\" is_virtual=\"1\"/>"
            "<mode id=\"extend\" available=\"1\" reason=\"\" is_virtual=\"1\"/></root>";
        id<DisplayCheckModes> idleModes = [NSClassFromString(@"StreamModesResponse") new];
        [idleModes populateWithData:[idleXml dataUsingEncoding:NSUTF8StringEncoding]];
        Require([[(id)idleModes valueForKey:@"multiVirtualDisplay"] boolValue], @"StreamModesResponse failed to parse multi_virtual_display");
        Require([[(id)idleModes valueForKey:@"activeSessions"] integerValue] == 0, @"StreamModesResponse activeSessions mismatch");
        [(id<DisplayCheckBrowser>)owner updateStreamModes:idleModes forHostUUID:hostUUID];

        id<DisplayCheckHeader> header = [(id<DisplayCheckHeader>)[NSClassFromString(@"DBDetailHeader") alloc] initWithFrame:CGRectMake(0, 0, 393, 520)];
        [(id)header setValue:owner forKey:@"owner"];
        [header configure:host cache:[NSCache new] allApps:NO];
        [(UIView *)header layoutIfNeeded];

        UIButton *hero = [(id)header valueForKey:@"desktop"];
        UIButton *submodePill = [(id)header valueForKey:@"submodePill"];
        UIView *card = [(id)header valueForKey:@"card"];
        UIView *statusDot = [(id)header valueForKey:@"statusDot"];
        UILabel *watchingBadge = [(id)header valueForKey:@"primaryWatchingBadge"];
        UILabel *quickTitle = [(id)header valueForKey:@"quickTitle"];
        UIButton *manageBtn = [(id)header valueForKey:@"manage"];
        NSArray<UIButton *> *features = [(id)header valueForKey:@"features"];

        Require([hero.accessibilityIdentifier isEqualToString:@"device-connect-virtual-display"], @"Default hero button should target extend virtual display");
        Require(!submodePill.hidden && watchingBadge.hidden, @"Mode pill must show on VD host and watching badge must stay hidden when extend selected");
        Require(submodePill.showsMenuAsPrimaryAction && submodePill.menu != nil, @"Mode pill must attach a native UIMenu as primary action");
        Require(submodePill.menu.children.count == 3, @"Mode pill UIMenu must list extend, secondary, and primary modes");
        NSUInteger selectedCount = 0;
        for (NSUInteger i = 0; i < submodePill.menu.children.count; i++) {
            UIMenuElement *el = submodePill.menu.children[i];
            Require([el isKindOfClass:UIAction.class], @"Mode pill menu child must be a UIAction");
            UIAction *action = (UIAction *)el;
            Require(action.title.length > 0 && ![action.title containsString:@" · "], @"Mode pill UIAction title must be short and separate from subtitle");
            NSString *detail = nil;
            if (@available(iOS 16.0, *)) {
                detail = action.subtitle;
            } else {
                detail = action.discoverabilityTitle;
            }
            Require(detail.length > 0, @"Mode pill UIAction must include a subtitle/detail description");
            Require(action.image != nil, @"Mode pill UIAction must include an SF Symbol image");
            if (action.state == UIMenuElementStateOn) selectedCount++;
            if (i == 0) Require(action.state == UIMenuElementStateOn, @"Extend action must be checked by default");
        }
        Require(selectedCount == 1, @"Exactly one mode menu action must be checked");
        Require([submodePill pointInside:CGPointMake(CGRectGetMidX(submodePill.bounds), -6) withEvent:nil], @"Mode pill touch target must expand to >= 44pt");
        CGPoint pillCenterInCard = [card convertPoint:CGPointMake(CGRectGetMidX(submodePill.bounds), CGRectGetMidY(submodePill.bounds)) fromView:submodePill];
        CGPoint pillExpandedInCard = [card convertPoint:CGPointMake(CGRectGetMidX(submodePill.bounds), -6) fromView:submodePill];
        Require([card hitTest:pillCenterInCard withEvent:nil] == submodePill, @"Tapping mode pill must hit the pill instead of the hero connect button");
        Require([card hitTest:pillExpandedInCard withEvent:nil] == submodePill, @"Tapping expanded mode pill touch area must hit the pill instead of the hero connect button");
        Require(!statusDot.hidden && [statusDot.accessibilityIdentifier isEqualToString:@"device-status-dot"], @"Slim top bar must render compact status dot");
        Require(features.count == 2 &&
                [features[0].accessibilityIdentifier isEqualToString:@"device-feature-files"] &&
                [features[1].accessibilityIdentifier isEqualToString:@"device-stream-settings"],
                @"Feature strip must be clean 2-column Files | Settings");

        // Verify Manage apps stays strictly on 1 line in English on both 393pt and 375pt widths
        UIButtonConfiguration *enManageCfg = manageBtn.configuration;
        enManageCfg.title = @"Manage apps";
        enManageCfg.titleLineBreakMode = NSLineBreakByTruncatingTail;
        manageBtn.configuration = enManageCfg;
        quickTitle.text = @"Quick launch";
        for (NSNumber *w in @[@393, @375]) {
            ((UIView *)header).frame = CGRectMake(0, 0, w.doubleValue, 520);
            [(UIView *)header setNeedsLayout];
            [(UIView *)header layoutIfNeeded];
            Require(manageBtn.titleLabel.numberOfLines == 1, @"Manage apps button must stay single-line");
            Require(manageBtn.titleLabel.lineBreakMode == NSLineBreakByTruncatingTail, @"Manage apps button must truncate instead of wrapping");
            CGSize enNatural = [manageBtn sizeThatFits:CGSizeMake(CGFLOAT_MAX, 44.0)];
            Require(manageBtn.bounds.size.width + 0.5 >= ceil(enNatural.width), @"Manage apps button width must fit full English title on 1 line");
            Require(manageBtn.titleLabel.bounds.size.height <= manageBtn.titleLabel.font.lineHeight * 1.35, @"Manage apps title label wrapped onto multiple lines");
            Require(!CGRectIntersectsRect(quickTitle.frame, manageBtn.frame), @"Quick launch title and Manage apps pill must not collide");
        }
        ((UIView *)header).frame = CGRectMake(0, 0, 393, 520);
        [header configure:host cache:[NSCache new] allApps:NO];
        [(UIView *)header layoutIfNeeded];

        id<DisplayCheckHTTP> http = [(id<DisplayCheckHTTP>)[NSClassFromString(@"HttpManager") alloc] initWithAddress:@"127.0.0.1" httpsPort:47984 serverCert:nil];
        // 1) Default hero tap -> extend (no join policy)
        displaySegueCount = 0;
        [hero sendActionsForControlEvents:UIControlEventTouchUpInside];
        id config = [(id)main valueForKey:@"streamConfig"];
        Require(displaySegueCount == 1 && [[config valueForKey:@"sideLanternMode"] isEqualToString:@"extend"], @"Default hero tap must launch extend mode");
        Require([config valueForKey:@"sideLanternJoinPolicy"] == nil, @"Extend launch must omit join policy");

        // 2) Secondary mode selected -> hero tap launches secondary
        [defaults setObject:@"secondary" forKey:hostTargetKey];
        [header configure:host cache:[NSCache new] allApps:NO];
        Require(((UIAction *)submodePill.menu.children[1]).state == UIMenuElementStateOn, @"Secondary menu item must be checked when secondary is selected");
        [hero sendActionsForControlEvents:UIControlEventTouchUpInside];
        config = [(id)main valueForKey:@"streamConfig"];
        Require(displaySegueCount == 2 && [[config valueForKey:@"sideLanternMode"] isEqualToString:@"secondary"], @"Secondary hero tap must launch secondary mode");

        // 3) Primary mode selected when idle -> instant 1-tap primary launch (no join policy)
        [defaults setObject:@"primary" forKey:hostTargetKey];
        [header configure:host cache:[NSCache new] allApps:NO];
        Require(((UIAction *)submodePill.menu.children[2]).state == UIMenuElementStateOn, @"Primary menu item must be checked when primary is selected");
        [hero sendActionsForControlEvents:UIControlEventTouchUpInside];
        config = [(id)main valueForKey:@"streamConfig"];
        Require(displaySegueCount == 3 && [[config valueForKey:@"sideLanternMode"] isEqualToString:@"primary"], @"Idle primary hero tap must launch primary mode");
        Require([config valueForKey:@"sideLanternJoinPolicy"] == nil, @"Idle primary launch must omit join policy");

        // 4) joinPolicy=join and takeover query param serialization & no leakage on both primary and secondary
        NSArray<NSString *> *policies = @[@"join", @"takeover"];
        for (NSNumber *targetNum in @[@0, @1]) {
            NSString *expectedMode = targetNum.integerValue == 0 ? @"primary" : @"secondary";
            for (NSString *policy in policies) {
                [main openDesktopForHost:host source:nil target:targetNum.integerValue joinPolicy:policy];
                config = [(id)main valueForKey:@"streamConfig"];
                Require([[config valueForKey:@"sideLanternMode"] isEqualToString:expectedMode], @"Expected mode mismatch for joinPolicy test");
                Require([[config valueForKey:@"sideLanternJoinPolicy"] isEqualToString:policy], @"joinPolicy must be preserved for primary and secondary");
                [config setValue:[NSMutableData dataWithLength:16] forKey:@"riKey"];
                for (NSString *verb in @[@"launch", @"resume"]) {
                    NSURLRequest *request = [http newLaunchOrResumeRequest:verb config:config];
                    NSURLComponents *components = [NSURLComponents componentsWithURL:request.URL resolvingAgainstBaseURL:NO];
                    NSPredicate *pred = [NSPredicate predicateWithFormat:@"name == %@ AND value == %@", @"sidelantern_join_policy", policy];
                    Require([components.queryItems filteredArrayUsingPredicate:pred].count == 1, @"join/takeover query param missing on launch/resume");
                }
            }
        }
        [main openDesktopForHost:host source:nil target:0 joinPolicy:@"bogus"];
        config = [(id)main valueForKey:@"streamConfig"];
        [config setValue:[NSMutableData dataWithLength:16] forKey:@"riKey"];
        NSURLRequest *bogusReq = [http newLaunchOrResumeRequest:@"launch" config:config];
        NSURLComponents *bogusComps = [NSURLComponents componentsWithURL:bogusReq.URL resolvingAgainstBaseURL:NO];
        NSPredicate *anyJoinPolicy = [NSPredicate predicateWithFormat:@"name == %@", @"sidelantern_join_policy"];
        Require([bogusComps.queryItems filteredArrayUsingPredicate:anyJoinPolicy].count == 0, @"Invalid join policy must not be serialized");

        [main openDesktopForHost:host source:nil target:2 joinPolicy:@"takeover"];
        Require([[(id)main valueForKey:@"streamConfig"] valueForKey:@"sideLanternJoinPolicy"] == nil, @"Extend launch must drop joinPolicy");

        [main openDesktopForHost:host source:nil target:0];
        Require([[(id)main valueForKey:@"streamConfig"] valueForKey:@"sideLanternJoinPolicy"] == nil, @"joinPolicy leaked into subsequent primary launch");
        [main openDesktopForHost:host source:nil target:1];
        Require([[(id)main valueForKey:@"streamConfig"] valueForKey:@"sideLanternJoinPolicy"] == nil, @"joinPolicy leaked into subsequent secondary launch");

        // 5) Busy primary badge shows when Primary mode is selected
        NSString *busyXml = @"<root status_code=\"200\" version=\"1\" multi_virtual_display=\"1\" active_sessions=\"2\" primary_active=\"1\" primary_viewers=\"MacBook Pro\">"
            "<mode id=\"primary\" available=\"1\" reason=\"\" width=\"2560\" height=\"1440\"/>"
            "<mode id=\"secondary\" available=\"1\" reason=\"\" is_virtual=\"1\"/>"
            "<mode id=\"extend\" available=\"1\" reason=\"\" is_virtual=\"1\"/></root>";
        id<DisplayCheckModes> busyModes = [NSClassFromString(@"StreamModesResponse") new];
        [busyModes populateWithData:[busyXml dataUsingEncoding:NSUTF8StringEncoding]];
        Require([[(id)busyModes valueForKey:@"activeSessions"] integerValue] == 2 && [[(id)busyModes valueForKey:@"primaryActive"] boolValue], @"Busy StreamModesResponse parse mismatch");
        Require([[(id)busyModes valueForKey:@"primaryViewers"] isEqualToString:@"MacBook Pro"], @"primaryViewers parse mismatch");
        [(id<DisplayCheckBrowser>)owner updateStreamModes:busyModes forHostUUID:hostUUID];
        [defaults setObject:@"primary" forKey:hostTargetKey];
        [header configure:host cache:[NSCache new] allApps:NO];
        Require(!watchingBadge.hidden, @"Watching badge must be visible when primary mode selected and primary_active == 1");
        UIAction *busyPrimaryAction = (UIAction *)submodePill.menu.children[2];
        NSString *busyPrimaryDetail = nil;
        if (@available(iOS 16.0, *)) {
            busyPrimaryDetail = busyPrimaryAction.subtitle;
        } else {
            busyPrimaryDetail = busyPrimaryAction.discoverabilityTitle;
        }
        Require([busyPrimaryDetail containsString:@"MacBook Pro"], @"Primary menu item subtitle must include active viewer name");

        // 5b) Busy secondary: badge + UIMenu subtitle + symmetric cross-mode primary dimmed + 0-popup extend
        NSString *busySecondaryXml = @"<root status_code=\"200\" version=\"1\" multi_virtual_display=\"1\" active_sessions=\"1\" primary_active=\"0\" primary_viewers=\"\" secondary_active=\"1\" secondary_viewers=\"iPad Mini\">"
            "<mode id=\"primary\" available=\"1\" reason=\"\" width=\"2560\" height=\"1440\"/>"
            "<mode id=\"secondary\" available=\"1\" reason=\"\" is_virtual=\"1\"/>"
            "<mode id=\"extend\" available=\"1\" reason=\"\" is_virtual=\"1\"/></root>";
        id<DisplayCheckModes> busySecondaryModes = [NSClassFromString(@"StreamModesResponse") new];
        [busySecondaryModes populateWithData:[busySecondaryXml dataUsingEncoding:NSUTF8StringEncoding]];
        Require([[(id)busySecondaryModes valueForKey:@"secondaryActive"] boolValue], @"secondary_active parse mismatch");
        Require([[(id)busySecondaryModes valueForKey:@"secondaryViewers"] isEqualToString:@"iPad Mini"], @"secondary_viewers parse mismatch");
        [(id<DisplayCheckBrowser>)owner updateStreamModes:busySecondaryModes forHostUUID:hostUUID];

        [defaults setObject:@"secondary" forKey:hostTargetKey];
        [header configure:host cache:[NSCache new] allApps:NO];
        Require(!watchingBadge.hidden, @"Watching badge must be visible when secondary mode selected and secondary_active == 1");
        UIAction *busySecondaryAction = (UIAction *)submodePill.menu.children[1];
        NSString *busySecondaryDetail = nil;
        if (@available(iOS 16.0, *)) {
            busySecondaryDetail = busySecondaryAction.subtitle;
        } else {
            busySecondaryDetail = busySecondaryAction.discoverabilityTitle;
        }
        Require([busySecondaryDetail containsString:@"iPad Mini"], @"Secondary menu item subtitle must include active secondary viewer name");

        [defaults setObject:@"primary" forKey:hostTargetKey];
        [header configure:host cache:[NSCache new] allApps:NO];
        Require(!watchingBadge.hidden, @"Watching badge must be visible on primary when secondary_active == 1 (dimmed primary cross-mode conflict)");

        [defaults setObject:@"extend" forKey:hostTargetKey];
        [header configure:host cache:[NSCache new] allApps:NO];
        Require(watchingBadge.hidden, @"Watching badge must stay hidden on extend even when secondary_active == 1");
        displaySegueCount = 0;
        [hero sendActionsForControlEvents:UIControlEventTouchUpInside];
        Require(displaySegueCount == 1 && [[[(id)main valueForKey:@"streamConfig"] valueForKey:@"sideLanternMode"] isEqualToString:@"extend"], @"Extend must stay 1-tap 0-popup when secondary_active == 1");

        // 5c) Cross-mode primary active shows watching badge on secondary, while extend stays 1-tap 0-popup
        [(id<DisplayCheckBrowser>)owner updateStreamModes:busyModes forHostUUID:hostUUID];
        [defaults setObject:@"secondary" forKey:hostTargetKey];
        [header configure:host cache:[NSCache new] allApps:NO];
        Require(!watchingBadge.hidden, @"Watching badge must be visible on secondary when primary_active == 1 (cross-mode conflict)");
        [defaults setObject:@"extend" forKey:hostTargetKey];
        [header configure:host cache:[NSCache new] allApps:NO];
        displaySegueCount = 0;
        [hero sendActionsForControlEvents:UIControlEventTouchUpInside];
        Require(displaySegueCount == 1 && [[[(id)main valueForKey:@"streamConfig"] valueForKey:@"sideLanternMode"] isEqualToString:@"extend"], @"Extend must stay 1-tap 0-popup when primary_active == 1");

        // Restore busyModes on primary for subsequent assertions
        [defaults setObject:@"primary" forKey:hostTargetKey];
        [header configure:host cache:[NSCache new] allApps:NO];

        // 6) Legacy host fallback (404) hides mode pill & hides files when unsupported
        id legacyModes = [NSClassFromString(@"StreamModesResponse") new];
        [legacyModes setValue:@404 forKey:@"httpStatusCode"];
        [(id<DisplayCheckBrowser>)owner updateStreamModes:legacyModes forHostUUID:hostUUID];
        [owner setValue:^BOOL(id selectedHost) { return NO; } forKey:@"supportsFiles"];
        [header configure:host cache:[NSCache new] allApps:NO];
        Require([hero.accessibilityIdentifier isEqualToString:@"device-enter-desktop"], @"Legacy fallback must use desktop hero button");
        Require(submodePill.hidden && watchingBadge.hidden, @"Legacy fallback must hide mode pill");
        Require(submodePill.menu == nil && !submodePill.showsMenuAsPrimaryAction && !submodePill.userInteractionEnabled, @"Legacy fallback must clear mode pill menu and disable interaction");
        Require(features[0].hidden && !features[1].hidden, @"Legacy fallback must hide Files button when unsupported and keep Settings");

        // 7) Offline host disables hero while keeping Settings enabled
        [(id<DisplayCheckBrowser>)owner updateStreamModes:idleModes forHostUUID:hostUUID];
        [host setValue:@1 forKey:@"state"];
        [header configure:host cache:[NSCache new] allApps:NO];
        Require(!hero.enabled && features[1].enabled, @"Offline host must disable hero and keep Settings enabled");

        // 8) App launch follows host's selected stream mode
        [host setValue:@2 forKey:@"state"];
        NSMutableDictionary *modesMap = [NSMutableDictionary dictionaryWithObject:idleModes forKey:hostUUID];
        [(id)main setValue:modesMap forKey:@"_streamModesByHostUUID"];

        // Custom desktop cover artwork must remain visible in extend, secondary, and primary modes
        // with fallback pine gradient and monitor watermarks hidden and bottom scrim enabled.
        UIGraphicsBeginImageContextWithOptions(CGSizeMake(200, 120), YES, 1.0);
        [UIColor.systemRedColor setFill];
        UIRectFill(CGRectMake(0, 0, 200, 120));
        UIImage *customCover = UIGraphicsGetImageFromCurrentImageContext();
        UIGraphicsEndImageContext();
        NSCache *artworkCache = [NSCache new];
        [artworkCache setObject:customCover forKey:app];
        UIView *cover = [(id)header valueForKey:@"cover"];
        UIImageView *coverImage = [cover valueForKey:@"image"];
        UIImageView *vdEmblem = [cover valueForKey:@"vdEmblem"];
        UIImageView *computerIcon = [cover valueForKey:@"computer"];
        CALayer *vdGradient = [cover valueForKey:@"vdGradient"];
        CALayer *vdGlow = [cover valueForKey:@"vdGlow"];
        CALayer *vdScrim = [cover valueForKey:@"vdScrim"];
        for (NSString *mode in @[@"extend", @"secondary", @"primary"]) {
            [defaults setObject:mode forKey:hostTargetKey];
            [header configure:host cache:artworkCache allApps:NO];
            Require(!coverImage.hidden && coverImage.image == customCover, @"Custom cover artwork must stay visible in all modes");
            Require(vdEmblem.hidden && computerIcon.hidden && vdGradient.hidden && vdGlow.hidden, @"Fallback gradient and watermarks must hide when custom artwork is set");
            Require(!vdScrim.hidden && cover.layer.sublayers.lastObject == vdScrim, @"Bottom scrim must remain visible above custom artwork");
        }
        [header configure:host cache:[NSCache new] allApps:NO];
        Require(coverImage.hidden && !vdGradient.hidden && !computerIcon.hidden, @"Pine gradient fallback must reappear when no custom artwork is set");
        [defaults setObject:@"extend" forKey:hostTargetKey];
        displaySegueCount = 0;
        [main appClicked:game view:nil];
        config = [(id)main valueForKey:@"streamConfig"];
        Require(displaySegueCount == 1 && [[config valueForKey:@"sideLanternMode"] isEqualToString:@"extend"], @"App launch must follow extend mode");
        [defaults setObject:@"secondary" forKey:hostTargetKey];
        [main appClicked:game view:nil];
        config = [(id)main valueForKey:@"streamConfig"];
        Require(displaySegueCount == 2 && [[config valueForKey:@"sideLanternMode"] isEqualToString:@"secondary"], @"App launch must follow secondary mode");
        [defaults setObject:@"primary" forKey:hostTargetKey];
        [main appClicked:game view:nil];
        config = [(id)main valueForKey:@"streamConfig"];
        Require(displaySegueCount == 3 && [[config valueForKey:@"sideLanternMode"] isEqualToString:@"primary"], @"App launch must follow primary mode");

        // 9) Pre-probe nil modes triggers ensureStreamModes before guarded secondary/primary taps
        [(id<DisplayCheckBrowser>)owner updateStreamModes:nil forHostUUID:hostUUID];
        [defaults setObject:@"secondary" forKey:hostTargetKey];
        [header configure:host cache:[NSCache new] allApps:NO];
        __block NSUInteger probeCalls = 0;
        [owner setValue:^(id probedHost, void (^completion)(id)) {
            probeCalls++;
            completion(busyModes);
        } forKey:@"ensureStreamModes"];
        displaySegueCount = 0;
        [hero sendActionsForControlEvents:UIControlEventTouchUpInside];
        Require(probeCalls == 1 && displaySegueCount == 0, @"Pre-probe secondary hero tap must await stream modes and block when primaryActive");

        Require([[defaults objectForKey:@"SideLantern.StreamTarget"] isEqualToString:@"wireless_display"], @"An independent display entry changed the global preference");
        NSString *storyboard = UIDevice.currentDevice.userInterfaceIdiom == UIUserInterfaceIdiomPad ? @"iPad" : @"iPhone";
        UIViewController *settings = [[UIStoryboard storyboardWithName:storyboard bundle:nil] instantiateViewControllerWithIdentifier:@"settingsFrame"];
        [settings loadViewIfNeeded];
        Require(!ContainsTargetSelector(settings.view), @"Stream targets remain visible in stream settings");
        puts("Display entry runtime checks passed: unified hero + 3-mode selector, 2-col Files/Settings strip, join/takeover query params, busy watching badge, legacy fallback, offline gating, and app launch following host mode.");
    } @finally {
        if (oldTarget) [defaults setObject:oldTarget forKey:@"SideLantern.StreamTarget"];
        else [defaults removeObjectForKey:@"SideLantern.StreamTarget"];
        if (oldHostTarget) [defaults setObject:oldHostTarget forKey:hostTargetKey];
        else [defaults removeObjectForKey:hostTargetKey];
    }
}

static void CheckAppMenus(void) {
    __block UIViewController *presenter;
    __block UIButton<AppMenuCheckButton> *button;
    __block id<AppMenuCheckMain> main;
    __block id app;
    __block UIAlertController *firstMenu;
    dispatch_semaphore_t dismissalFinished = dispatch_semaphore_create(0);
    OnMain(^{
        id host = [NSClassFromString(@"TemporaryHost") new];
        [host setValue:@"app-menu-check" forKey:@"uuid"]; [host setValue:@"App menu check" forKey:@"name"];
        [host setValue:@2 forKey:@"state"]; [host setValue:@2 forKey:@"pairState"];
        app = [NSClassFromString(@"TemporaryApp") new];
        [app setValue:@"Menu test app" forKey:@"name"]; [app setValue:@"101" forKey:@"id"]; [app setValue:host forKey:@"host"];
        [host setValue:[NSSet setWithObject:app] forKey:@"appList"];
        AppMenuCallbackRecorder *recorder = [AppMenuCallbackRecorder new];
        button = [(id<AppMenuCheckButton>)[NSClassFromString(@"DBAppButton") alloc] initWithApp:app cache:[NSCache new] delegate:recorder];
        AppMenuLongPress *longPress = [AppMenuLongPress new];
        for (NSNumber *state in @[@(UIGestureRecognizerStatePossible), @(UIGestureRecognizerStateBegan), @(UIGestureRecognizerStateChanged), @(UIGestureRecognizerStateChanged), @(UIGestureRecognizerStateEnded)]) {
            longPress.reportedState = state.integerValue;
            [button showAppMenu:longPress];
        }
        Require(recorder.menuCount == 1, @"One held long press requested multiple app menus");
        AppMenuSecondaryClick *secondaryClick = [AppMenuSecondaryClick new];
        secondaryClick.reportedState = UIGestureRecognizerStateRecognized;
        [button showAppMenu:secondaryClick];
        Require(recorder.menuCount == 2, @"Mouse right click no longer requests the app menu");
        button.enabled = NO; longPress.reportedState = UIGestureRecognizerStateBegan;
        [button showAppMenu:longPress];
        Require(recorder.menuCount == 2, @"A disabled app requested its menu");
        main = [(UICollectionViewController *)[NSClassFromString(@"MainFrameViewController") alloc] initWithCollectionViewLayout:[UICollectionViewFlowLayout new]];
        UIWindow *window = ((UIWindowScene *)UIApplication.sharedApplication.connectedScenes.anyObject).windows.firstObject;
        presenter = window.rootViewController;
        button.enabled = YES;
        button.frame = CGRectMake(20, 20, 130, 170);
        [presenter.view addSubview:button];
        for (NSUInteger index = 0; index < 5; index++) [main appLongClicked:app view:button];
        firstMenu = (id)presenter.presentedViewController;
        Require([firstMenu isKindOfClass:UIAlertController.class] && [[(id)main valueForKey:@"appActionMenu"] isEqual:firstMenu], @"The app menu was not registered before presentation");
        Require(firstMenu.presentedViewController == nil, @"Rapid long presses stacked app menus during presentation");
    });
    @try {
        Wait(1);
        OnMain(^{
            for (NSUInteger index = 0; index < 5; index++) [main appLongClicked:app view:button];
            Require(presenter.presentedViewController == firstMenu && firstMenu.presentedViewController == nil, @"Repeated long presses stacked menus over the visible menu");
            [presenter dismissViewControllerAnimated:YES completion:^{ dispatch_semaphore_signal(dismissalFinished); }];
            [main appLongClicked:app view:button];
            Require([[(id)main valueForKey:@"appActionMenu"] isEqual:firstMenu], @"A second menu opened during dismissal");
        });
        Require(dispatch_semaphore_wait(dismissalFinished, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)) == 0, @"The app menu dismissal did not finish");
        OnMain(^{
            Require(presenter.presentedViewController == nil, @"The app menu did not dismiss");
            [main appLongClicked:app view:button];
            Require(presenter.presentedViewController != nil && presenter.presentedViewController != firstMenu && presenter.presentedViewController.presentedViewController == nil, @"The app menu could not reopen after dismissal");
        });
        Wait(0.5);
        puts("App menu runtime checks passed: one request per held long press, right click, disabled apps, rapid repeats during presentation and display, dismissal guard, and reopening.");
    } @finally {
        OnMain(^{ [presenter dismissViewControllerAnimated:NO completion:nil]; [button removeFromSuperview]; });
    }
}

static void Check(void) {
    __block id<TouchCheckController> controller;
    __block id<TouchCheckStream> stream;
    __block UIScrollView *viewport;
    __block id streamManager;
    __block id<TouchCheckData> data;
    __block NSInteger savedTouchMode;
    __block NSNumber *savedControls;
    __block id sidebar, settings, absolute, relative, nativeHandler;
    __block UISegmentedControl *selector, *controls;
    __block TouchCheckContact *touch;
    __block TouchCheckEvent *event;
    __block NSUInteger generation;
    OnMain(^{
        UIWindow *window = ((UIWindowScene *)UIApplication.sharedApplication.connectedScenes.anyObject).windows.firstObject;
        UINavigationController *navigation = (id)window.rootViewController;
        controller = (id)navigation.topViewController;
        stream = [(id)controller valueForKey:@"streamView"];
        viewport = [(id)controller valueForKey:@"scrollView"];
        streamManager = [(id)controller valueForKey:@"streamMan"];
        data = [NSClassFromString(@"DataManager") new];
        id saved = [data getSettings];
        savedTouchMode = [[saved valueForKey:@"touchMode"] integerValue];
        savedControls = [saved valueForKey:@"onscreenControls"];
        Require(stream != nil && viewport != nil, @"Preview must contain the production stream and viewport");
    });
    @try {
        OnMain(^{
            [data saveLiveControls:@0 statistics:nil];
            ChangeMode(data, controller, YES);
            Require(stream.absoluteTouchMode && Flag([data getSettings], @"absoluteTouchMode"), @"Touchscreen mode did not save/apply");
            Require(viewport.scrollEnabled && viewport.panGestureRecognizer.enabled && viewport.pinchGestureRecognizer.enabled, @"Touchscreen zoom gestures were not enabled");
            Require(!viewport.delaysContentTouches && ((UIView *)stream).multipleTouchEnabled, @"Touch delivery is delayed or limited to one finger");
            [controller toggleStreamSettings];
            sidebar = [(id)controller valueForKey:@"settingsSidebar"];
            settings = [sidebar valueForKey:@"settings"];
            selector = [settings valueForKey:@"touchModeSelector"];
            controls = [settings valueForKey:@"onscreenControlSelector"];
            Require(selector.window != nil && selector.numberOfSegments == 3 && selector.selectedSegmentIndex == 1, @"The three touch modes are missing from live settings");
            Require(controls.window == nil, @"On-screen controls should be hidden in touchscreen mode");
            selector.selectedSegmentIndex = 2;
            [selector sendActionsForControlEvents:UIControlEventValueChanged];
        });
        Wait(0.1);
        OnMain(^{
            Require(stream.touchMode == 2 && !stream.absoluteTouchMode && [[[data getSettings] valueForKey:@"touchMode"] integerValue] == 2, @"Live settings did not switch/save native multi-touch mode");
            Require([Handler(stream) isKindOfClass:NSClassFromString(@"NativeTouchHandler")], @"NativeTouchHandler was not activated");
            Require(!viewport.scrollEnabled && !viewport.panGestureRecognizer.enabled && !viewport.pinchGestureRecognizer.enabled, @"Native multi-touch mode enabled local zoom/pan gestures");
            Require(controls.window == nil && !Flag(sidebar, @"onScreenControlsAvailable") && [stream getCurrentOscState] == 0, @"On-screen controls were not disabled in native multi-touch mode");
            selector.selectedSegmentIndex = 0;
            [selector sendActionsForControlEvents:UIControlEventValueChanged];
        });
        Wait(0.1);
        OnMain(^{
            Require(!stream.absoluteTouchMode && stream.touchMode == 0 && !Flag([data getSettings], @"absoluteTouchMode"), @"The live setting did not switch/save touchpad mode");
            Require(controls.window != nil && controls.enabled && Flag(sidebar, @"onScreenControlsAvailable"), @"Controls did not return after switching to touchpad mode");
            selector.selectedSegmentIndex = 1;
            [selector sendActionsForControlEvents:UIControlEventValueChanged];
        });
        Wait(0.1);
        OnMain(^{
            Require(stream.absoluteTouchMode && controls.window == nil, @"Switching back did not hide controls immediately");
            [controller toggleStreamSettings];
            touch = [TouchCheckContact new];
            CGRect touchFrame = [stream getVideoAreaFrame];
            if (CGRectIsEmpty(touchFrame)) touchFrame = ((UIView *)stream).bounds;
            touch.point = CGPointMake(CGRectGetMidX(touchFrame), CGRectGetMidY(touchFrame));
            touch.timestamp = NSProcessInfo.processInfo.systemUptime;
            event = [TouchCheckEvent new];
            Begin(stream, touch, event);
            absolute = Handler(stream);
            Require(Flag(absolute, @"leftButtonDown") && [absolute valueForKey:@"longPressTimer"] != nil, @"Touchscreen press/long-press did not start");
            ChangeMode(data, controller, NO);
            Require(!Flag(absolute, @"leftButtonDown") && !Flag(absolute, @"rightButtonDown") && [absolute valueForKey:@"longPressTimer"] == nil, @"Switching left an absolute mouse button or timer active");
        });
        Wait(0.7);
        OnMain(^{
            Require(!Flag(absolute, @"rightButtonDown"), @"A cancelled long press fired after mode switch");
            [(UIResponder *)stream touchesMoved:(id)event.allTouches withEvent:(id)event];
            End(stream, touch, event);
            Require([Handler(stream) valueForKey:@"dragTimer"] == nil && [[(id)stream valueForKey:@"cancelledTouchInput"] count] == 0, @"The old finger was accepted by the new mode or never cleared");
            [stream applyOnScreenControlsLevel:0];
            Begin(stream, touch, event);
            relative = Handler(stream);
            [(NSTimer *)[relative valueForKey:@"dragTimer"] fire];
            Require(Flag(relative, @"isDragging"), @"Touchpad drag did not start");
            ChangeMode(data, controller, YES);
            Require(!Flag(relative, @"isDragging") && [relative valueForKey:@"dragTimer"] == nil, @"Switching did not release the touchpad drag");
            End(stream, touch, event);
            ChangeMode(data, controller, NO);
            [stream applyOnScreenControlsLevel:0];
            Begin(stream, touch, event); End(stream, touch, event);
            relative = Handler(stream);
            Require([[relative valueForKey:@"pendingClickButton"] integerValue] != 0, @"Touchpad tap did not schedule its release");
            ChangeMode(data, controller, YES);
            generation = [[relative valueForKey:@"clickGeneration"] unsignedIntegerValue];
            Require([[relative valueForKey:@"pendingClickButton"] integerValue] == 0, @"Switching did not release the pending tap");
            Begin(stream, touch, event);
            absolute = Handler(stream);
        });
        Wait(0.15);
        OnMain(^{
            Require([[relative valueForKey:@"clickGeneration"] unsignedIntegerValue] == generation && Flag(absolute, @"leftButtonDown"), @"The old click callback affected the new gesture");
            [(NSTimer *)[absolute valueForKey:@"longPressTimer"] fire];
            Require(Flag(absolute, @"rightButtonDown") && !Flag(absolute, @"leftButtonDown"), @"Touchscreen long press did not start a right click");
            [stream cancelTouchInput];
            Require(!Flag(absolute, @"rightButtonDown"), @"Cancelling did not release the long-press right click");
            End(stream, touch, event);
            Begin(stream, touch, event);
            [stream updateVideoWidth:1080 height:1920];
            Require(!Flag(Handler(stream), @"leftButtonDown") && [Handler(stream) valueForKey:@"longPressTimer"] == nil, @"Resolution change left a touch active");
            End(stream, touch, event);
            [stream updateVideoWidth:1920 height:1080];
            Begin(stream, touch, event);
            CGRect originalBounds = ((UIView *)stream).bounds;
            ((UIView *)stream).bounds = CGRectInset(originalBounds, 0, 12);
            [(UIView *)stream layoutIfNeeded];
            Require(!Flag(Handler(stream), @"leftButtonDown"), @"Viewport change left a touch active");
            End(stream, touch, event);
            ((UIView *)stream).bounds = originalBounds;
            [data saveLiveControls:@3 statistics:nil];
            for (NSUInteger index = 0; index < 6; index++) {
                ChangeMode(data, controller, YES);
                Require([stream getCurrentOscState] == 0, @"Touchscreen mode enabled virtual controls");
                [viewport setZoomScale:2 animated:NO];
                ChangeMode(data, controller, NO);
                Require(viewport.zoomScale == 1 && CGPointEqualToPoint(viewport.contentOffset, CGPointZero), @"Switching did not reset zoom and pan");
                Require(!viewport.scrollEnabled && !viewport.panGestureRecognizer.enabled && !viewport.pinchGestureRecognizer.enabled, @"Touchpad mode retained local zoom/pan gestures");
                Require([stream getCurrentOscState] == 3, @"Touchpad mode did not restore the saved controls level");
                Require([(id)controller valueForKey:@"streamView"] == (id)stream && [(id)controller valueForKey:@"scrollView"] == viewport && [(id)controller valueForKey:@"streamMan"] == streamManager, @"Switching recreated the stream or renderer owner");
            }
            ChangeMode(data, controller, YES);
            [viewport setZoomScale:2 animated:NO];
            ChangeTouchMode(data, controller, 2);
            nativeHandler = Handler(stream);
            Require([nativeHandler isKindOfClass:NSClassFromString(@"NativeTouchHandler")], @"ChangeTouchMode did not activate NativeTouchHandler");
            Require(viewport.zoomScale == 1 && CGPointEqualToPoint(viewport.contentOffset, CGPointZero), @"Switching into native multi-touch did not reset zoom and pan");
            Require(!viewport.scrollEnabled && !viewport.panGestureRecognizer.enabled && !viewport.pinchGestureRecognizer.enabled, @"Native multi-touch retained local zoom/pan gestures");
            Require([stream getCurrentOscState] == 0, @"Native multi-touch enabled virtual controls");
            TouchCheckContact *t1 = [TouchCheckContact new];
            TouchCheckContact *t2 = [TouchCheckContact new];
            TouchCheckContact *t3 = [TouchCheckContact new];
            t1.point = CGPointMake(100, 100);
            t2.point = CGPointMake(180, 140);
            t3.point = CGPointMake(260, 200);
            TouchCheckEvent *multiEvent = [TouchCheckEvent new];
            multiEvent.allTouches = [NSSet setWithObjects:t1, t2, t3, nil];
            [(UIResponder *)stream touchesBegan:multiEvent.allTouches withEvent:(id)multiEvent];
            Require(!stream.keyboardVisible, @"3-finger touch in native multi-touch mode toggled the keyboard");
            Require([(NSMapTable *)[nativeHandler valueForKey:@"_activeTouches"] count] == 3, @"Native multi-touch did not track all 3 touches");
            Require([(NSIndexSet *)[nativeHandler valueForKey:@"_usedPointerIds"] count] == 3, @"Native multi-touch did not allocate 3 pointer IDs");
            t2.point = CGPointMake(200, 160);
            [(UIResponder *)stream touchesMoved:[NSSet setWithObject:t2] withEvent:(id)multiEvent];
            Require([(NSMapTable *)[nativeHandler valueForKey:@"_activeTouches"] count] == 3, @"Native multi-touch move changed active touch count");
            multiEvent.allTouches = [NSSet setWithObjects:t1, t3, nil];
            [(UIResponder *)stream touchesEnded:[NSSet setWithObject:t2] withEvent:(id)multiEvent];
            Require([(NSMapTable *)[nativeHandler valueForKey:@"_activeTouches"] count] == 2, @"Native multi-touch end did not remove lifted touch");
            [stream cancelTouchInput];
            Require([(NSMapTable *)[nativeHandler valueForKey:@"_activeTouches"] count] == 0, @"cancelTouchInput did not clear active native touches");
            Require([(NSIndexSet *)[nativeHandler valueForKey:@"_usedPointerIds"] count] == 0, @"cancelTouchInput did not release native pointer IDs");
            [(UIResponder *)stream touchesEnded:[NSSet setWithObjects:t1, t3, nil] withEvent:(id)multiEvent];
            Require([[(id)stream valueForKey:@"cancelledTouchInput"] count] == 0, @"Cancelled native touches were not cleared on lift");
            CheckDisplayEntry();
        });
        CheckAppMenus();
        puts("Touch mode runtime checks passed: live settings, save/reload, controls visibility, native multi-touch, long-press/drag/tap cancellation, stale fingers, resolution/layout changes, zoom reset, and six switches without recreating the stream.");
    } @finally {
        OnMain(^{
            [stream cancelTouchInput];
            [data saveLiveControls:savedControls statistics:nil];
            [data saveTouchMode:savedTouchMode];
            [controller applyLiveSettings];
        });
    }
}

__attribute__((constructor)) static void StartTouchCheck(void) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        @try { Check(); fflush(stdout); _exit(0); }
        @catch (NSException *exception) { fprintf(stderr, "Touch mode check failed: %s\n", exception.description.UTF8String); fflush(stderr); _exit(1); }
    });
}
