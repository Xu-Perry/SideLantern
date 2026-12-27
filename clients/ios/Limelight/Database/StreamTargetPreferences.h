#import <Foundation/Foundation.h>

typedef NS_ENUM(NSInteger, StreamTarget) {
    StreamTargetPrimaryDisplay,
    StreamTargetSecondaryDisplay,
    StreamTargetWirelessDisplay,
};

StreamTarget SLResolveHostStreamTarget(StreamTarget preferred,
                                       BOOL supportsExtend,
                                       BOOL supportsSecondary);

// These are local preferences, independent of the host's API representation.
@interface StreamTargetPreferences : NSObject

@property (nonatomic) StreamTarget selectedTarget;

- (instancetype)initWithUserDefaults:(NSUserDefaults *)userDefaults;
- (void)save;

+ (StreamTarget)hostStreamTargetForHostUUID:(NSString *)hostUUID;
+ (StreamTarget)hostStreamTargetForHostUUID:(NSString *)hostUUID userDefaults:(NSUserDefaults *)userDefaults;
+ (void)setHostStreamTarget:(StreamTarget)target forHostUUID:(NSString *)hostUUID;
+ (void)setHostStreamTarget:(StreamTarget)target forHostUUID:(NSString *)hostUUID userDefaults:(NSUserDefaults *)userDefaults;

@end
