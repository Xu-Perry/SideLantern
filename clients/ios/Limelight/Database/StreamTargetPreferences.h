#import <Foundation/Foundation.h>

typedef NS_ENUM(NSInteger, StreamTarget) {
    StreamTargetPrimaryDisplay,
    StreamTargetSecondaryDisplay,
    StreamTargetWirelessDisplay,
};

typedef NS_ENUM(NSInteger, SLVirtualDisplaySubmode) {
    SLVirtualDisplaySubmodeExtend = 0,
    SLVirtualDisplaySubmodeSecondary = 1,
};

typedef NS_ENUM(NSInteger, AppDisplayTarget) {
    AppDisplayTargetAuto = 0,
    AppDisplayTargetSecondary = 1,
    AppDisplayTargetPrimary = 2,
    AppDisplayTargetExtend = 3,
};

typedef NS_ENUM(NSInteger, AppLaunchResolutionKind) {
    AppLaunchResolutionLaunchPrimary = 0,
    AppLaunchResolutionLaunchSecondary = 1,
    AppLaunchResolutionLaunchExtend = 2,
    AppLaunchResolutionConfirmSharedPrimary = 3,
};

AppLaunchResolutionKind SLResolveAppLaunch(AppDisplayTarget preference,
                                           BOOL supportsSecondary,
                                           BOOL supportsExtend,
                                           BOOL primaryActive);

// These are local preferences, independent of the host's API representation.
@interface StreamTargetPreferences : NSObject

@property (nonatomic) StreamTarget selectedTarget;

- (instancetype)initWithUserDefaults:(NSUserDefaults *)userDefaults;
- (void)save;

+ (SLVirtualDisplaySubmode)virtualDisplaySubmodeForHostUUID:(NSString *)hostUUID;
+ (SLVirtualDisplaySubmode)virtualDisplaySubmodeForHostUUID:(NSString *)hostUUID userDefaults:(NSUserDefaults *)userDefaults;
+ (void)setVirtualDisplaySubmode:(SLVirtualDisplaySubmode)submode forHostUUID:(NSString *)hostUUID;
+ (void)setVirtualDisplaySubmode:(SLVirtualDisplaySubmode)submode forHostUUID:(NSString *)hostUUID userDefaults:(NSUserDefaults *)userDefaults;

+ (AppDisplayTarget)appDisplayTargetForHostUUID:(NSString *)hostUUID appID:(NSString *)appID;
+ (AppDisplayTarget)appDisplayTargetForHostUUID:(NSString *)hostUUID appID:(NSString *)appID userDefaults:(NSUserDefaults *)userDefaults;
+ (void)setAppDisplayTarget:(AppDisplayTarget)target forHostUUID:(NSString *)hostUUID appID:(NSString *)appID;
+ (void)setAppDisplayTarget:(AppDisplayTarget)target forHostUUID:(NSString *)hostUUID appID:(NSString *)appID userDefaults:(NSUserDefaults *)userDefaults;

@end
