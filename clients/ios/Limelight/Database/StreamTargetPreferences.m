#import "StreamTargetPreferences.h"

static NSString * const StreamTargetPreferenceKey = @"SideLantern.StreamTarget";
static NSString * const HostStreamTargetKeyPrefix = @"SideLantern.HostStreamTarget.";

static NSString *HostStreamTargetKey(NSString *hostUUID) {
    if (hostUUID.length == 0) return nil;
    return [HostStreamTargetKeyPrefix stringByAppendingString:hostUUID];
}

StreamTarget SLResolveHostStreamTarget(StreamTarget preferred,
                                       BOOL supportsExtend,
                                       BOOL supportsSecondary) {
    if (!supportsExtend && !supportsSecondary) {
        return StreamTargetPrimaryDisplay;
    }
    switch (preferred) {
        case StreamTargetWirelessDisplay:
            return supportsExtend ? StreamTargetWirelessDisplay : StreamTargetSecondaryDisplay;
        case StreamTargetSecondaryDisplay:
            return supportsSecondary ? StreamTargetSecondaryDisplay : StreamTargetWirelessDisplay;
        case StreamTargetPrimaryDisplay:
            return StreamTargetPrimaryDisplay;
    }
    return supportsExtend ? StreamTargetWirelessDisplay : StreamTargetSecondaryDisplay;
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

+ (StreamTarget)hostStreamTargetForHostUUID:(NSString *)hostUUID {
    return [self hostStreamTargetForHostUUID:hostUUID userDefaults:NSUserDefaults.standardUserDefaults];
}

+ (StreamTarget)hostStreamTargetForHostUUID:(NSString *)hostUUID userDefaults:(NSUserDefaults *)userDefaults {
    NSString *key = HostStreamTargetKey(hostUUID);
    if (key == nil || userDefaults == nil) {
        return StreamTargetWirelessDisplay;
    }
    id saved = [userDefaults objectForKey:key];
    if ([saved isEqual:@"primary"]) {
        return StreamTargetPrimaryDisplay;
    }
    if ([saved isEqual:@"secondary"]) {
        return StreamTargetSecondaryDisplay;
    }
    return StreamTargetWirelessDisplay;
}

+ (void)setHostStreamTarget:(StreamTarget)target forHostUUID:(NSString *)hostUUID {
    [self setHostStreamTarget:target forHostUUID:hostUUID userDefaults:NSUserDefaults.standardUserDefaults];
}

+ (void)setHostStreamTarget:(StreamTarget)target forHostUUID:(NSString *)hostUUID userDefaults:(NSUserDefaults *)userDefaults {
    NSString *key = HostStreamTargetKey(hostUUID);
    if (key == nil || userDefaults == nil) {
        return;
    }
    NSString *value = @"extend";
    switch (target) {
        case StreamTargetPrimaryDisplay: value = @"primary"; break;
        case StreamTargetSecondaryDisplay: value = @"secondary"; break;
        case StreamTargetWirelessDisplay:
        default:
            value = @"extend";
            break;
    }
    [userDefaults setObject:value forKey:key];
}

@end
