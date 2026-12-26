#import <Foundation/Foundation.h>

#if TARGET_OS_IPHONE && !TARGET_OS_TV
#import <UIKit/UIKit.h>
#endif

NS_ASSUME_NONNULL_BEGIN

extern NSString * const SLUpdatePrimaryMetadataURLString;
extern NSString * const SLUpdateFallbackMetadataURLString;
extern NSString * const SLUpdateLastCheckedAtDefaultsKey;
extern NSString * const SLUpdateIgnoredBuildNumberDefaultsKey;
extern NSString * const SLUpdateErrorDomain;

extern const NSUInteger SLUpdateMaxMetadataBytes;
extern const NSTimeInterval SLUpdateRequestTimeoutSeconds;
extern const NSTimeInterval SLUpdateCheckIntervalSeconds;
extern const NSTimeInterval SLUpdateColdStartDelaySeconds;

typedef NS_ENUM(NSInteger, SLUpdateErrorCode) {
    SLUpdateErrorCodeNetwork = 1,
    SLUpdateErrorCodeHTTPStatus = 2,
    SLUpdateErrorCodeResponseTooLarge = 3,
    SLUpdateErrorCodeInvalidMetadata = 4,
    SLUpdateErrorCodeDisallowedURL = 5,
};

typedef NS_ENUM(NSInteger, SLUpdateCheckStatus) {
    SLUpdateCheckStatusUpToDate = 0,
    SLUpdateCheckStatusUpdateAvailable = 1,
    SLUpdateCheckStatusThrottled = 2,
    SLUpdateCheckStatusIgnored = 3,
    SLUpdateCheckStatusUnsupportedOS = 4,
    SLUpdateCheckStatusFailed = 5,
    SLUpdateCheckStatusUnsupportedPlatform = 6,
};

@interface SLUpdateInfo : NSObject

@property (nonatomic, copy, readonly) NSString *version;
@property (nonatomic, copy, readonly) NSString *displayVersion;
@property (nonatomic, copy, readonly) NSString *channel;
@property (nonatomic, copy, readonly, nullable) NSString *tag;
@property (nonatomic, copy, readonly, nullable) NSString *publishedAt;
@property (nonatomic, readonly) NSInteger buildNumber;
@property (nonatomic, copy, readonly) NSString *minOs;
@property (nonatomic, strong, readonly) NSURL *testflightURL;
@property (nonatomic, copy, readonly) NSArray<NSString *> *notesZh;
@property (nonatomic, copy, readonly) NSArray<NSString *> *notesEn;

- (instancetype)initWithVersion:(NSString *)version
                 displayVersion:(NSString *)displayVersion
                        channel:(NSString *)channel
                            tag:(nullable NSString *)tag
                    publishedAt:(nullable NSString *)publishedAt
                    buildNumber:(NSInteger)buildNumber
                          minOs:(NSString *)minOs
                  testflightURL:(NSURL *)testflightURL
                        notesZh:(NSArray<NSString *> *)notesZh
                        notesEn:(NSArray<NSString *> *)notesEn NS_DESIGNATED_INITIALIZER;
- (instancetype)init NS_UNAVAILABLE;

- (NSArray<NSString *> *)localizedNotesForLanguageCode:(nullable NSString *)languageCode;
- (NSString *)formattedNotesForLanguageCode:(nullable NSString *)languageCode;

@end

@interface SLUpdateCheckResult : NSObject

@property (nonatomic, readonly) SLUpdateCheckStatus status;
@property (nonatomic, strong, readonly, nullable) SLUpdateInfo *updateInfo;
@property (nonatomic, strong, readonly, nullable) NSError *error;
@property (nonatomic, readonly) NSInteger localBuildNumber;
@property (nonatomic, copy, readonly) NSString *localOSVersion;

+ (instancetype)resultWithStatus:(SLUpdateCheckStatus)status
                      updateInfo:(nullable SLUpdateInfo *)updateInfo
                           error:(nullable NSError *)error
                localBuildNumber:(NSInteger)localBuildNumber
                  localOSVersion:(NSString *)localOSVersion;

@end

typedef void (^SLUpdateCheckCompletion)(SLUpdateCheckResult *result);

@interface SLUpdateChecker : NSObject

@property (nonatomic, readonly) NSTimeInterval lastCheckedAt;
@property (nonatomic, readonly) NSInteger ignoredBuildNumber;

+ (instancetype)sharedChecker;
+ (BOOL)isSupportedPlatform;

- (instancetype)initWithUserDefaults:(NSUserDefaults *)userDefaults
                        metadataURLs:(NSArray<NSURL *> *)metadataURLs
               sessionConfiguration:(nullable NSURLSessionConfiguration *)sessionConfiguration NS_DESIGNATED_INITIALIZER;
- (instancetype)init NS_UNAVAILABLE;

// Pure validation and parsing helpers.
+ (BOOL)isAllowedMetadataURL:(nullable NSURL *)url;
+ (BOOL)isAllowedTestFlightURL:(nullable NSURL *)url;
+ (NSInteger)parseBuildNumber:(nullable id)value;
+ (BOOL)isOSVersion:(NSString *)currentOS atLeastMinimumOS:(NSString *)minOS;
+ (nullable SLUpdateInfo *)parseMetadataData:(NSData *)data
                                       error:(NSError * _Nullable * _Nullable)error;
+ (SLUpdateCheckResult *)evaluateMetadataData:(NSData *)data
                             localBuildNumber:(NSInteger)localBuildNumber
                               localOSVersion:(NSString *)localOSVersion
                           ignoredBuildNumber:(NSInteger)ignoredBuildNumber
                                       manual:(BOOL)manual;

// Local bundle info helpers.
+ (NSInteger)currentLocalBuildNumber;
+ (NSString *)currentLocalShortVersion;
+ (NSString *)currentLocalOSVersion;

// Persistence and throttling.
- (BOOL)isThrottledAtDate:(NSDate *)date;
- (BOOL)shouldRunForegroundAutoCheckAtDate:(NSDate *)date;
- (void)recordCheckAtDate:(NSDate *)date;
- (void)ignoreBuildNumber:(NSInteger)buildNumber;
- (void)clearIgnoredBuildNumber;

// Network checks. Completion is always invoked on the main queue.
- (void)checkForUpdatesWithManual:(BOOL)manual completion:(SLUpdateCheckCompletion)completion;
- (void)checkForUpdatesWithManual:(BOOL)manual
                 localBuildNumber:(NSInteger)localBuildNumber
                   localOSVersion:(NSString *)localOSVersion
                              now:(NSDate *)now
                       completion:(SLUpdateCheckCompletion)completion;
- (void)cancelActiveCheck;

#if TARGET_OS_IPHONE && !TARGET_OS_TV
- (void)openTestFlightURL:(NSURL *)url completion:(void (^ _Nullable)(BOOL success))completion;
- (void)presentAlertForResult:(SLUpdateCheckResult *)result
                       manual:(BOOL)manual
             onViewController:(UIViewController *)viewController
                 languageCode:(nullable NSString *)languageCode;
#endif

@end

NS_ASSUME_NONNULL_END
