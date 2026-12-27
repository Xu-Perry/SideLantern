#import "StreamTargetPreferences.h"

static NSString * const StreamTargetPreferenceKey = @"SideLantern.StreamTarget";
static NSString * const VirtualDisplaySubmodeKeyPrefix = @"SideLantern.VirtualDisplaySubmode.";
static NSString * const AppDisplayTargetKeyPrefix = @"SideLantern.AppDisplayTarget.";

static NSString *VirtualDisplaySubmodeKey(NSString *hostUUID) {
    if (hostUUID.length == 0) return nil;
    return [VirtualDisplaySubmodeKeyPrefix stringByAppendingString:hostUUID];
}

static NSString *AppDisplayTargetKey(NSString *hostUUID, NSString *appID) {
    if (hostUUID.length == 0 || appID.length == 0) return nil;
    return [NSString stringWithFormat:@"%@%@.%@", AppDisplayTargetKeyPrefix, hostUUID, appID];
}

AppLaunchResolutionKind SLResolveAppLaunch(AppDisplayTarget preference,
                                           BOOL supportsSecondary,
                                           BOOL supportsExtend,
                                           BOOL primaryActive) {
    switch (preference) {
        case AppDisplayTargetPrimary:
            return primaryActive ? AppLaunchResolutionConfirmSharedPrimary : AppLaunchResolutionLaunchPrimary;
        case AppDisplayTargetExtend:
            if (supportsExtend) {
                return AppLaunchResolutionLaunchExtend;
            }
            return primaryActive ? AppLaunchResolutionConfirmSharedPrimary : AppLaunchResolutionLaunchPrimary;
        case AppDisplayTargetSecondary:
            if (supportsSecondary) {
                return AppLaunchResolutionLaunchSecondary;
            }
            return primaryActive ? AppLaunchResolutionConfirmSharedPrimary : AppLaunchResolutionLaunchPrimary;
        case AppDisplayTargetAuto:
        default:
            if (supportsSecondary && !primaryActive) {
                return AppLaunchResolutionLaunchSecondary;
            }
            if (primaryActive) {
                return AppLaunchResolutionConfirmSharedPrimary;
            }
            return AppLaunchResolutionLaunchPrimary;
    }
}

@implementation StreamTargetPreferences {
    NSUserDefaults *_userDefaults;
}

- (instancetype)init {
    return [self initWithUserDefaults:NSUserDefaults.standardUserDefaults];
}

- (instancetype)initWithUserDefaults:(NSUserDefaults *)userDefaults {
    self = [super init];
    if (self) {
        _userDefaults = userDefaults;
        id savedTarget = [userDefaults objectForKey:StreamTargetPreferenceKey];
        if ([savedTarget isEqual:@"secondary_display"]) {
            _selectedTarget = StreamTargetSecondaryDisplay;
        }
        else if ([savedTarget isEqual:@"wireless_display"]) {
            _selectedTarget = StreamTargetWirelessDisplay;
        }
        else {
            _selectedTarget = StreamTargetPrimaryDisplay;
        }
    }
    return self;
}

- (void)setSelectedTarget:(StreamTarget)selectedTarget {
    _selectedTarget = selectedTarget >= StreamTargetPrimaryDisplay && selectedTarget <= StreamTargetWirelessDisplay
        ? selectedTarget : StreamTargetPrimaryDisplay;
}

- (void)save {
    NSArray<NSString *> *values = @[@"primary_display", @"secondary_display", @"wireless_display"];
    [_userDefaults setObject:values[self.selectedTarget] forKey:StreamTargetPreferenceKey];
}

+ (SLVirtualDisplaySubmode)virtualDisplaySubmodeForHostUUID:(NSString *)hostUUID {
    return [self virtualDisplaySubmodeForHostUUID:hostUUID userDefaults:NSUserDefaults.standardUserDefaults];
}

+ (SLVirtualDisplaySubmode)virtualDisplaySubmodeForHostUUID:(NSString *)hostUUID userDefaults:(NSUserDefaults *)userDefaults {
    NSString *key = VirtualDisplaySubmodeKey(hostUUID);
    if (key == nil || userDefaults == nil) {
        return SLVirtualDisplaySubmodeExtend;
    }
    id saved = [userDefaults objectForKey:key];
    if ([saved isEqual:@"secondary"]) {
        return SLVirtualDisplaySubmodeSecondary;
    }
    return SLVirtualDisplaySubmodeExtend;
}

+ (void)setVirtualDisplaySubmode:(SLVirtualDisplaySubmode)submode forHostUUID:(NSString *)hostUUID {
    [self setVirtualDisplaySubmode:submode forHostUUID:hostUUID userDefaults:NSUserDefaults.standardUserDefaults];
}

+ (void)setVirtualDisplaySubmode:(SLVirtualDisplaySubmode)submode forHostUUID:(NSString *)hostUUID userDefaults:(NSUserDefaults *)userDefaults {
    NSString *key = VirtualDisplaySubmodeKey(hostUUID);
    if (key == nil || userDefaults == nil) {
        return;
    }
    NSString *value = (submode == SLVirtualDisplaySubmodeSecondary) ? @"secondary" : @"extend";
    [userDefaults setObject:value forKey:key];
}

+ (AppDisplayTarget)appDisplayTargetForHostUUID:(NSString *)hostUUID appID:(NSString *)appID {
    return [self appDisplayTargetForHostUUID:hostUUID appID:appID userDefaults:NSUserDefaults.standardUserDefaults];
}

+ (AppDisplayTarget)appDisplayTargetForHostUUID:(NSString *)hostUUID appID:(NSString *)appID userDefaults:(NSUserDefaults *)userDefaults {
    NSString *key = AppDisplayTargetKey(hostUUID, appID);
    if (key == nil || userDefaults == nil) {
        return AppDisplayTargetAuto;
    }
    id saved = [userDefaults objectForKey:key];
    if ([saved isEqual:@"secondary"]) {
        return AppDisplayTargetSecondary;
    }
    if ([saved isEqual:@"primary"]) {
        return AppDisplayTargetPrimary;
    }
    if ([saved isEqual:@"extend"]) {
        return AppDisplayTargetExtend;
    }
    return AppDisplayTargetAuto;
}

+ (void)setAppDisplayTarget:(AppDisplayTarget)target forHostUUID:(NSString *)hostUUID appID:(NSString *)appID {
    [self setAppDisplayTarget:target forHostUUID:hostUUID appID:appID userDefaults:NSUserDefaults.standardUserDefaults];
}

+ (void)setAppDisplayTarget:(AppDisplayTarget)target forHostUUID:(NSString *)hostUUID appID:(NSString *)appID userDefaults:(NSUserDefaults *)userDefaults {
    NSString *key = AppDisplayTargetKey(hostUUID, appID);
    if (key == nil || userDefaults == nil) {
        return;
    }
    NSString *value = @"auto";
    switch (target) {
        case AppDisplayTargetSecondary: value = @"secondary"; break;
        case AppDisplayTargetPrimary: value = @"primary"; break;
        case AppDisplayTargetExtend: value = @"extend"; break;
        case AppDisplayTargetAuto:
        default:
            value = @"auto";
            break;
    }
    [userDefaults setObject:value forKey:key];
}

@end
