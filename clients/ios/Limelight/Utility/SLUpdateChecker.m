#import "SLUpdateChecker.h"

NSString * const SLUpdatePrimaryMetadataURLString = @"https://sidelantern.com/releases.json";
NSString * const SLUpdateFallbackMetadataURLString = @"https://dl.sidelantern.com/releases.json";
NSString * const SLUpdateLastCheckedAtDefaultsKey = @"SideLantern.Update.LastCheckedAt";
NSString * const SLUpdateIgnoredBuildNumberDefaultsKey = @"SideLantern.Update.IgnoredBuildNumber";
NSString * const SLUpdateErrorDomain = @"com.sidelantern.update";

const NSUInteger SLUpdateMaxMetadataBytes = 256 * 1024;
const NSTimeInterval SLUpdateRequestTimeoutSeconds = 10.0;
const NSTimeInterval SLUpdateCheckIntervalSeconds = 24.0 * 60.0 * 60.0;
const NSTimeInterval SLUpdateColdStartDelaySeconds = 4.0;

static const NSInteger SLUpdateSupportedSchemaVersion = 1;
static const NSUInteger SLUpdateMaxRedirectHops = 5;

static NSError *SLUpdateError(SLUpdateErrorCode code, NSString *description) {
    return [NSError errorWithDomain:SLUpdateErrorDomain
                               code:code
                           userInfo:@{ NSLocalizedDescriptionKey: description ?: @"Update error" }];
}

static BOOL SLIsStrictIntegerNumber(id value, NSInteger *outValue) {
    if (![value isKindOfClass:[NSNumber class]]) {
        return NO;
    }
    NSNumber *num = (NSNumber *)value;
    if (CFGetTypeID((__bridge CFTypeRef)num) == CFBooleanGetTypeID()) {
        return NO;
    }
    const char *type = [num objCType];
    if (type == NULL) {
        return NO;
    }
    if (type[0] == 'f' || type[0] == 'd' || type[0] == 'D' ||
        type[0] == 'B' || type[0] == 'c' || type[0] == 'C') {
        return NO;
    }
    long long ll = [num longLongValue];
    if (ll < 0 || ll > NSIntegerMax) {
        return NO;
    }
    if (outValue != NULL) {
        *outValue = (NSInteger)ll;
    }
    return YES;
}

static NSString * _Nullable SLTrimmedNonEmptyString(id value) {
    if (![value isKindOfClass:[NSString class]]) {
        return nil;
    }
    NSString *trimmed = [(NSString *)value stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    return trimmed.length > 0 ? trimmed : nil;
}

static NSArray<NSString *> * _Nullable SLValidatedNotesArray(id value) {
    if (![value isKindOfClass:[NSArray class]]) {
        return nil;
    }
    NSArray *raw = (NSArray *)value;
    if (raw.count == 0) {
        return nil;
    }
    NSMutableArray<NSString *> *notes = [NSMutableArray arrayWithCapacity:raw.count];
    for (id item in raw) {
        NSString *line = SLTrimmedNonEmptyString(item);
        if (line == nil) {
            return nil;
        }
        [notes addObject:line];
    }
    return [notes copy];
}

static BOOL SLMatchesRegex(NSString *string, NSString *pattern) {
    if (string.length == 0) {
        return NO;
    }
    NSRegularExpression *regex = [NSRegularExpression regularExpressionWithPattern:pattern options:0 error:nil];
    if (regex == nil) {
        return NO;
    }
    NSRange fullRange = NSMakeRange(0, string.length);
    NSRange matchRange = [regex rangeOfFirstMatchInString:string options:0 range:fullRange];
    return NSEqualRanges(matchRange, fullRange);
}

static BOOL SLIsValidHTTPSBaseURL(NSURL * _Nullable url, NSURLComponents * _Nullable * _Nullable outComponents) {
    if (url == nil) {
        return NO;
    }
    NSString *raw = url.absoluteString;
    if (raw.length == 0 ||
        [raw containsString:@"\\"] ||
        [raw rangeOfCharacterFromSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]].location != NSNotFound) {
        return NO;
    }
    NSURLComponents *components = [NSURLComponents componentsWithURL:url resolvingAgainstBaseURL:NO];
    if (components == nil) {
        return NO;
    }
    if (components.scheme == nil || [components.scheme caseInsensitiveCompare:@"https"] != NSOrderedSame) {
        return NO;
    }
    if (components.user != nil || components.password != nil) {
        return NO;
    }
    if (components.port != nil && components.port.integerValue != 443) {
        return NO;
    }
    if (components.host.length == 0) {
        return NO;
    }
    if (outComponents != NULL) {
        *outComponents = components;
    }
    return YES;
}

static NSArray<NSNumber *> * _Nullable SLParseVersionComponents(NSString *version) {
    NSString *trimmed = SLTrimmedNonEmptyString(version);
    if (trimmed.length == 0) {
        return nil;
    }
    NSArray<NSString *> *parts = [trimmed componentsSeparatedByString:@"."];
    if (parts.count == 0 || parts.count > 4) {
        return nil;
    }
    NSMutableArray<NSNumber *> *numbers = [NSMutableArray arrayWithCapacity:parts.count];
    for (NSString *part in parts) {
        if (!SLMatchesRegex(part, @"\\A[0-9]+\\z")) {
            return nil;
        }
        NSScanner *scanner = [NSScanner scannerWithString:part];
        unsigned long long parsed = 0;
        if (![scanner scanUnsignedLongLong:&parsed] || !scanner.isAtEnd || parsed > NSIntegerMax) {
            return nil;
        }
        [numbers addObject:@((NSInteger)parsed)];
    }
    return numbers;
}

#pragma mark - SLUpdateInfo

@implementation SLUpdateInfo

- (instancetype)initWithVersion:(NSString *)version
                 displayVersion:(NSString *)displayVersion
                        channel:(NSString *)channel
                            tag:(nullable NSString *)tag
                    publishedAt:(nullable NSString *)publishedAt
                    buildNumber:(NSInteger)buildNumber
                          minOs:(NSString *)minOs
                  testflightURL:(NSURL *)testflightURL
                        notesZh:(NSArray<NSString *> *)notesZh
                        notesEn:(NSArray<NSString *> *)notesEn {
    if ((self = [super init])) {
        _version = [version copy];
        _displayVersion = [displayVersion copy];
        _channel = [channel copy];
        _tag = [tag copy];
        _publishedAt = [publishedAt copy];
        _buildNumber = buildNumber;
        _minOs = [minOs copy];
        _testflightURL = testflightURL;
        _notesZh = [notesZh copy];
        _notesEn = [notesEn copy];
    }
    return self;
}

- (NSArray<NSString *> *)localizedNotesForLanguageCode:(nullable NSString *)languageCode {
    NSString *normalized = [languageCode stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]].lowercaseString;
    BOOL preferChinese = ([normalized isEqualToString:@"zh"] ||
                          [normalized hasPrefix:@"zh-hans"] ||
                          [normalized hasPrefix:@"zh_hans"] ||
                          [normalized hasPrefix:@"zh-cn"]);
    if (preferChinese) {
        return self.notesZh.count > 0 ? self.notesZh : self.notesEn;
    }
    return self.notesEn.count > 0 ? self.notesEn : self.notesZh;
}

- (NSString *)formattedNotesForLanguageCode:(nullable NSString *)languageCode {
    NSArray<NSString *> *lines = [self localizedNotesForLanguageCode:languageCode];
    if (lines.count == 0) {
        return @"";
    }
    NSMutableArray<NSString *> *bullets = [NSMutableArray arrayWithCapacity:lines.count];
    for (NSString *line in lines) {
        [bullets addObject:[NSString stringWithFormat:@"• %@", line]];
    }
    return [bullets componentsJoinedByString:@"\n"];
}

@end

#pragma mark - SLUpdateCheckResult

@implementation SLUpdateCheckResult

+ (instancetype)resultWithStatus:(SLUpdateCheckStatus)status
                      updateInfo:(nullable SLUpdateInfo *)updateInfo
                           error:(nullable NSError *)error
                localBuildNumber:(NSInteger)localBuildNumber
                  localOSVersion:(NSString *)localOSVersion {
    SLUpdateCheckResult *result = [[SLUpdateCheckResult alloc] init];
    result->_status = status;
    result->_updateInfo = updateInfo;
    result->_error = error;
    result->_localBuildNumber = localBuildNumber;
    result->_localOSVersion = [localOSVersion copy] ?: @"0.0";
    return result;
}

@end

#pragma mark - Internal Fetch Operation

@interface SLUpdateFetchDelegate : NSObject <NSURLSessionDataDelegate>
@property (nonatomic, strong) NSMutableData *receivedData;
@property (nonatomic, strong, nullable) NSError *forcedError;
@property (nonatomic) NSUInteger redirectCount;
@property (nonatomic, copy, nullable) void (^completion)(NSData * _Nullable data, NSError * _Nullable error);
@end

@implementation SLUpdateFetchDelegate

- (instancetype)initWithCompletion:(void (^)(NSData * _Nullable data, NSError * _Nullable error))completion {
    if ((self = [super init])) {
        _receivedData = [NSMutableData data];
        _completion = [completion copy];
    }
    return self;
}

- (void)URLSession:(NSURLSession *)session
              task:(NSURLSessionTask *)task
willPerformHTTPRedirection:(NSHTTPURLResponse *)response
        newRequest:(NSURLRequest *)request
 completionHandler:(void (^)(NSURLRequest * _Nullable))completionHandler {
    (void)session;
    (void)response;
    self.redirectCount++;
    if (self.redirectCount > SLUpdateMaxRedirectHops) {
        self.forcedError = SLUpdateError(SLUpdateErrorCodeDisallowedURL, @"Too many redirects.");
        [task cancel];
        completionHandler(nil);
        return;
    }
    if (![SLUpdateChecker isAllowedMetadataURL:request.URL]) {
        self.forcedError = SLUpdateError(SLUpdateErrorCodeDisallowedURL, @"Redirect target is not allowed.");
        [task cancel];
        completionHandler(nil);
        return;
    }
    completionHandler(request);
}

- (void)URLSession:(NSURLSession *)session
          dataTask:(NSURLSessionDataTask *)dataTask
didReceiveResponse:(NSURLResponse *)response
 completionHandler:(void (^)(NSURLSessionResponseDisposition))completionHandler {
    (void)session;
    if (![response isKindOfClass:[NSHTTPURLResponse class]]) {
        self.forcedError = SLUpdateError(SLUpdateErrorCodeHTTPStatus, @"Invalid server response.");
        completionHandler(NSURLSessionResponseCancel);
        return;
    }
    NSHTTPURLResponse *http = (NSHTTPURLResponse *)response;
    if (http.statusCode != 200) {
        NSString *msg = [NSString stringWithFormat:@"HTTP %ld", (long)http.statusCode];
        self.forcedError = SLUpdateError(SLUpdateErrorCodeHTTPStatus, msg);
        completionHandler(NSURLSessionResponseCancel);
        return;
    }
    if (http.expectedContentLength > (long long)SLUpdateMaxMetadataBytes) {
        self.forcedError = SLUpdateError(SLUpdateErrorCodeResponseTooLarge, @"Update metadata exceeds 256 KiB limit.");
        completionHandler(NSURLSessionResponseCancel);
        return;
    }
    (void)dataTask;
    completionHandler(NSURLSessionResponseAllow);
}

- (void)URLSession:(NSURLSession *)session
          dataTask:(NSURLSessionDataTask *)dataTask
    didReceiveData:(NSData *)data {
    (void)session;
    if (self.forcedError != nil) {
        return;
    }
    if (data.length > SLUpdateMaxMetadataBytes ||
        self.receivedData.length > SLUpdateMaxMetadataBytes - data.length) {
        self.forcedError = SLUpdateError(SLUpdateErrorCodeResponseTooLarge, @"Update metadata exceeds 256 KiB limit.");
        [dataTask cancel];
        return;
    }
    [self.receivedData appendData:data];
}

- (void)URLSession:(NSURLSession *)session
              task:(NSURLSessionTask *)task
didCompleteWithError:(nullable NSError *)error {
    (void)task;
    [session finishTasksAndInvalidate];
    void (^completion)(NSData * _Nullable, NSError * _Nullable) = self.completion;
    self.completion = nil;
    if (completion == nil) {
        return;
    }
    if (self.forcedError != nil) {
        completion(nil, self.forcedError);
        return;
    }
    if (error != nil) {
        completion(nil, SLUpdateError(SLUpdateErrorCodeNetwork, error.localizedDescription ?: @"Network error."));
        return;
    }
    completion([self.receivedData copy], nil);
}

@end

#pragma mark - SLUpdateChecker

@implementation SLUpdateChecker {
    NSUserDefaults *_userDefaults;
    NSArray<NSURL *> *_metadataURLs;
    NSURLSessionConfiguration *_baseSessionConfiguration;
    NSURLSession *_activeSession;
    NSMutableArray<SLUpdateCheckCompletion> *_pendingCompletions;
    NSUInteger _activeRequestID;
    BOOL _checkInFlight;
    BOOL _activeCheckIsManual;
}

+ (instancetype)sharedChecker {
    static SLUpdateChecker *shared = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSURL *primary = [NSURL URLWithString:SLUpdatePrimaryMetadataURLString];
        NSURL *fallback = [NSURL URLWithString:SLUpdateFallbackMetadataURLString];
        shared = [[SLUpdateChecker alloc] initWithUserDefaults:[NSUserDefaults standardUserDefaults]
                                                  metadataURLs:@[primary, fallback]
                                         sessionConfiguration:nil];
    });
    return shared;
}

+ (BOOL)isSupportedPlatform {
#if TARGET_OS_TV
    return NO;
#else
    return YES;
#endif
}

- (instancetype)initWithUserDefaults:(NSUserDefaults *)userDefaults
                        metadataURLs:(NSArray<NSURL *> *)metadataURLs
               sessionConfiguration:(nullable NSURLSessionConfiguration *)sessionConfiguration {
    if ((self = [super init])) {
        _userDefaults = userDefaults ?: [NSUserDefaults standardUserDefaults];
        _metadataURLs = [metadataURLs copy];
        _pendingCompletions = [NSMutableArray array];
        if (sessionConfiguration != nil) {
            _baseSessionConfiguration = [sessionConfiguration copy];
        } else {
            NSURLSessionConfiguration *config = [NSURLSessionConfiguration ephemeralSessionConfiguration];
            config.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
            config.URLCache = nil;
            config.HTTPCookieStorage = nil;
            config.timeoutIntervalForRequest = SLUpdateRequestTimeoutSeconds;
            config.timeoutIntervalForResource = SLUpdateRequestTimeoutSeconds;
            _baseSessionConfiguration = config;
        }
    }
    return self;
}

#pragma mark - Validation & Parsing

+ (BOOL)isAllowedMetadataURL:(nullable NSURL *)url {
    NSURLComponents *components = nil;
    if (!SLIsValidHTTPSBaseURL(url, &components)) {
        return NO;
    }
    NSString *host = components.host.lowercaseString;
    if (![host isEqualToString:@"sidelantern.com"] && ![host isEqualToString:@"dl.sidelantern.com"]) {
        return NO;
    }
    if (components.query != nil || components.fragment != nil) {
        return NO;
    }
    NSString *rawPath = components.percentEncodedPath ?: @"";
    if (![rawPath isEqualToString:@"/releases.json"]) {
        return NO;
    }
    return YES;
}

+ (BOOL)isAllowedTestFlightURL:(nullable NSURL *)url {
    NSURLComponents *components = nil;
    if (!SLIsValidHTTPSBaseURL(url, &components)) {
        return NO;
    }
    NSString *host = components.host.lowercaseString;
    if (![host isEqualToString:@"testflight.apple.com"]) {
        return NO;
    }
    if (components.query != nil || components.fragment != nil) {
        return NO;
    }
    NSString *rawPath = components.percentEncodedPath ?: @"";
    if (!SLMatchesRegex(rawPath, @"\\A/join/[A-Za-z0-9]+\\z")) {
        return NO;
    }
    return YES;
}

+ (NSInteger)parseBuildNumber:(nullable id)value {
    NSInteger intValue = 0;
    if (SLIsStrictIntegerNumber(value, &intValue)) {
        return intValue > 0 ? intValue : 0;
    }
    NSString *str = SLTrimmedNonEmptyString(value);
    if (str == nil || !SLMatchesRegex(str, @"\\A[0-9]+\\z")) {
        return 0;
    }
    NSScanner *scanner = [NSScanner scannerWithString:str];
    unsigned long long parsed = 0;
    if (![scanner scanUnsignedLongLong:&parsed] || !scanner.isAtEnd || parsed == 0 || parsed > NSIntegerMax) {
        return 0;
    }
    return (NSInteger)parsed;
}

+ (BOOL)isOSVersion:(NSString *)currentOS atLeastMinimumOS:(NSString *)minOS {
    NSArray<NSNumber *> *currentParts = SLParseVersionComponents(currentOS);
    NSArray<NSNumber *> *minParts = SLParseVersionComponents(minOS);
    if (currentParts == nil || minParts == nil) {
        return NO;
    }
    NSUInteger count = MAX(currentParts.count, minParts.count);
    for (NSUInteger i = 0; i < count; i++) {
        NSInteger cur = i < currentParts.count ? currentParts[i].integerValue : 0;
        NSInteger req = i < minParts.count ? minParts[i].integerValue : 0;
        if (cur > req) {
            return YES;
        }
        if (cur < req) {
            return NO;
        }
    }
    return YES;
}

+ (nullable SLUpdateInfo *)parseMetadataData:(NSData *)data
                                       error:(NSError * _Nullable * _Nullable)error {
    if (data == nil || data.length == 0) {
        if (error != NULL) {
            *error = SLUpdateError(SLUpdateErrorCodeInvalidMetadata, @"Empty update metadata.");
        }
        return nil;
    }
    if (data.length > SLUpdateMaxMetadataBytes) {
        if (error != NULL) {
            *error = SLUpdateError(SLUpdateErrorCodeResponseTooLarge, @"Update metadata exceeds 256 KiB limit.");
        }
        return nil;
    }
    NSError *jsonError = nil;
    id rootObject = [NSJSONSerialization JSONObjectWithData:data options:0 error:&jsonError];
    if (jsonError != nil || ![rootObject isKindOfClass:[NSDictionary class]]) {
        if (error != NULL) {
            *error = SLUpdateError(SLUpdateErrorCodeInvalidMetadata, @"Malformed JSON metadata.");
        }
        return nil;
    }
    NSDictionary *root = (NSDictionary *)rootObject;
    NSInteger schemaVersion = 0;
    if (!SLIsStrictIntegerNumber(root[@"schemaVersion"], &schemaVersion) ||
        schemaVersion != SLUpdateSupportedSchemaVersion) {
        if (error != NULL) {
            *error = SLUpdateError(SLUpdateErrorCodeInvalidMetadata, @"Unsupported metadata schema version.");
        }
        return nil;
    }
    NSDictionary *platforms = [root[@"platforms"] isKindOfClass:[NSDictionary class]] ? root[@"platforms"] : nil;
    NSDictionary *ios = [platforms[@"ios-testflight"] isKindOfClass:[NSDictionary class]] ? platforms[@"ios-testflight"] : nil;
    if (ios == nil) {
        if (error != NULL) {
            *error = SLUpdateError(SLUpdateErrorCodeInvalidMetadata, @"Missing ios-testflight platform entry.");
        }
        return nil;
    }

    NSString *version = SLTrimmedNonEmptyString(ios[@"version"]);
    NSString *displayVersion = SLTrimmedNonEmptyString(ios[@"displayVersion"]);
    NSString *channel = SLTrimmedNonEmptyString(ios[@"channel"]);
    NSString *minOs = SLTrimmedNonEmptyString(ios[@"minOs"]);
    NSString *testflightUrlString = SLTrimmedNonEmptyString(ios[@"testflightUrl"]);
    NSString *tag = SLTrimmedNonEmptyString(ios[@"tag"]);
    NSString *publishedAt = SLTrimmedNonEmptyString(ios[@"publishedAt"]);

    NSInteger buildNumber = 0;
    if (!SLIsStrictIntegerNumber(ios[@"buildNumber"], &buildNumber) || buildNumber <= 0) {
        if (error != NULL) {
            *error = SLUpdateError(SLUpdateErrorCodeInvalidMetadata, @"Invalid ios-testflight buildNumber.");
        }
        return nil;
    }
    if (version == nil || displayVersion == nil || minOs == nil || SLParseVersionComponents(minOs) == nil) {
        if (error != NULL) {
            *error = SLUpdateError(SLUpdateErrorCodeInvalidMetadata, @"Missing required ios-testflight version fields.");
        }
        return nil;
    }
    if (![channel isEqualToString:@"prerelease"] && ![channel isEqualToString:@"stable"]) {
        if (error != NULL) {
            *error = SLUpdateError(SLUpdateErrorCodeInvalidMetadata, @"Invalid ios-testflight channel.");
        }
        return nil;
    }

    NSURL *testflightURL = testflightUrlString != nil ? [NSURL URLWithString:testflightUrlString] : nil;
    if (![self isAllowedTestFlightURL:testflightURL]) {
        if (error != NULL) {
            *error = SLUpdateError(SLUpdateErrorCodeDisallowedURL, @"Invalid or disallowed TestFlight URL.");
        }
        return nil;
    }

    NSDictionary *notesDict = [ios[@"notes"] isKindOfClass:[NSDictionary class]] ? ios[@"notes"] : nil;
    NSArray<NSString *> *notesZh = SLValidatedNotesArray(notesDict[@"zh"]);
    NSArray<NSString *> *notesEn = SLValidatedNotesArray(notesDict[@"en"]);
    if (notesZh == nil || notesEn == nil) {
        if (error != NULL) {
            *error = SLUpdateError(SLUpdateErrorCodeInvalidMetadata, @"Missing localized release notes.");
        }
        return nil;
    }

    return [[SLUpdateInfo alloc] initWithVersion:version
                                  displayVersion:displayVersion
                                         channel:channel
                                             tag:tag
                                     publishedAt:publishedAt
                                     buildNumber:buildNumber
                                           minOs:minOs
                                   testflightURL:testflightURL
                                         notesZh:notesZh
                                         notesEn:notesEn];
}

+ (SLUpdateCheckResult *)evaluateMetadataData:(NSData *)data
                             localBuildNumber:(NSInteger)localBuildNumber
                               localOSVersion:(NSString *)localOSVersion
                           ignoredBuildNumber:(NSInteger)ignoredBuildNumber
                                       manual:(BOOL)manual {
    NSError *parseError = nil;
    SLUpdateInfo *info = [self parseMetadataData:data error:&parseError];
    if (info == nil) {
        return [SLUpdateCheckResult resultWithStatus:SLUpdateCheckStatusFailed
                                          updateInfo:nil
                                               error:parseError ?: SLUpdateError(SLUpdateErrorCodeInvalidMetadata, @"Invalid update metadata.")
                                    localBuildNumber:localBuildNumber
                                      localOSVersion:localOSVersion];
    }

    // Per spec section 3.4: compare buildNumber directly and accept both prerelease and stable entries.
    if (info.buildNumber <= localBuildNumber) {
        return [SLUpdateCheckResult resultWithStatus:SLUpdateCheckStatusUpToDate
                                          updateInfo:info
                                               error:nil
                                    localBuildNumber:localBuildNumber
                                      localOSVersion:localOSVersion];
    }

    if (![self isOSVersion:localOSVersion atLeastMinimumOS:info.minOs]) {
        return [SLUpdateCheckResult resultWithStatus:SLUpdateCheckStatusUnsupportedOS
                                          updateInfo:info
                                               error:nil
                                    localBuildNumber:localBuildNumber
                                      localOSVersion:localOSVersion];
    }

    if (!manual && ignoredBuildNumber > 0 && info.buildNumber == ignoredBuildNumber) {
        return [SLUpdateCheckResult resultWithStatus:SLUpdateCheckStatusIgnored
                                          updateInfo:info
                                               error:nil
                                    localBuildNumber:localBuildNumber
                                      localOSVersion:localOSVersion];
    }

    return [SLUpdateCheckResult resultWithStatus:SLUpdateCheckStatusUpdateAvailable
                                      updateInfo:info
                                           error:nil
                                localBuildNumber:localBuildNumber
                                  localOSVersion:localOSVersion];
}

#pragma mark - Local Bundle Info

+ (NSInteger)currentLocalBuildNumber {
    return [self parseBuildNumber:[NSBundle mainBundle].infoDictionary[@"CFBundleVersion"]];
}

+ (NSString *)currentLocalShortVersion {
    NSString *version = SLTrimmedNonEmptyString([NSBundle mainBundle].infoDictionary[@"CFBundleShortVersionString"]);
    return version ?: @"0.0.0";
}

+ (NSString *)currentLocalOSVersion {
    NSOperatingSystemVersion v = [NSProcessInfo processInfo].operatingSystemVersion;
    if (v.patchVersion > 0) {
        return [NSString stringWithFormat:@"%ld.%ld.%ld", (long)v.majorVersion, (long)v.minorVersion, (long)v.patchVersion];
    }
    return [NSString stringWithFormat:@"%ld.%ld", (long)v.majorVersion, (long)v.minorVersion];
}

#pragma mark - Persistence & Throttling

- (NSTimeInterval)lastCheckedAt {
    id value = [_userDefaults objectForKey:SLUpdateLastCheckedAtDefaultsKey];
    if (![value isKindOfClass:[NSNumber class]]) {
        return 0;
    }
    double ts = [(NSNumber *)value doubleValue];
    return isfinite(ts) && ts > 0 ? ts : 0;
}

- (NSInteger)ignoredBuildNumber {
    return [SLUpdateChecker parseBuildNumber:[_userDefaults objectForKey:SLUpdateIgnoredBuildNumberDefaultsKey]];
}

- (BOOL)isThrottledAtDate:(NSDate *)date {
    NSTimeInterval last = self.lastCheckedAt;
    if (last <= 0) {
        return NO;
    }
    NSTimeInterval now = [date timeIntervalSince1970];
    if (now < last) {
        return NO;
    }
    return (now - last) < SLUpdateCheckIntervalSeconds;
}

- (BOOL)shouldRunForegroundAutoCheckAtDate:(NSDate *)date {
    if (![SLUpdateChecker isSupportedPlatform]) {
        return NO;
    }
    if (date == nil || [self isThrottledAtDate:date]) {
        return NO;
    }
    @synchronized(self) {
        if (_checkInFlight) {
            return NO;
        }
    }
    return YES;
}

- (void)recordCheckAtDate:(NSDate *)date {
    NSTimeInterval now = [date timeIntervalSince1970];
    if (isfinite(now) && now > 0) {
        [_userDefaults setDouble:now forKey:SLUpdateLastCheckedAtDefaultsKey];
    }
}

- (void)ignoreBuildNumber:(NSInteger)buildNumber {
    if (buildNumber > 0) {
        [_userDefaults setInteger:buildNumber forKey:SLUpdateIgnoredBuildNumberDefaultsKey];
    }
}

- (void)clearIgnoredBuildNumber {
    [_userDefaults removeObjectForKey:SLUpdateIgnoredBuildNumberDefaultsKey];
}

#pragma mark - Network Checking

- (void)dispatchResult:(SLUpdateCheckResult *)result toCompletions:(NSArray<SLUpdateCheckCompletion> *)completions {
    if (completions.count == 0) {
        return;
    }
    void (^invokeAll)(void) = ^{
        for (SLUpdateCheckCompletion completion in completions) {
            completion(result);
        }
    };
    if ([NSThread isMainThread]) {
        invokeAll();
    } else {
        dispatch_async(dispatch_get_main_queue(), invokeAll);
    }
}

- (void)cancelActiveCheck {
    @synchronized(self) {
        _activeRequestID++;
        _checkInFlight = NO;
        _activeCheckIsManual = NO;
        [_pendingCompletions removeAllObjects];
        NSURLSession *session = _activeSession;
        _activeSession = nil;
        [session invalidateAndCancel];
    }
}

- (void)checkForUpdatesWithManual:(BOOL)manual completion:(SLUpdateCheckCompletion)completion {
    [self checkForUpdatesWithManual:manual
                   localBuildNumber:[SLUpdateChecker currentLocalBuildNumber]
                     localOSVersion:[SLUpdateChecker currentLocalOSVersion]
                                now:[NSDate date]
                         completion:completion];
}

- (void)checkForUpdatesWithManual:(BOOL)manual
                 localBuildNumber:(NSInteger)localBuildNumber
                   localOSVersion:(NSString *)localOSVersion
                              now:(NSDate *)now
                       completion:(SLUpdateCheckCompletion)completion {
    if (![SLUpdateChecker isSupportedPlatform]) {
        SLUpdateCheckResult *result = [SLUpdateCheckResult resultWithStatus:SLUpdateCheckStatusUnsupportedPlatform
                                                                 updateInfo:nil
                                                                      error:nil
                                                           localBuildNumber:localBuildNumber
                                                             localOSVersion:localOSVersion];
        if (completion != nil) {
            [self dispatchResult:result toCompletions:@[completion]];
        }
        return;
    }

    if (!manual && [self isThrottledAtDate:now]) {
        SLUpdateCheckResult *result = [SLUpdateCheckResult resultWithStatus:SLUpdateCheckStatusThrottled
                                                                 updateInfo:nil
                                                                      error:nil
                                                           localBuildNumber:localBuildNumber
                                                             localOSVersion:localOSVersion];
        if (completion != nil) {
            [self dispatchResult:result toCompletions:@[completion]];
        }
        return;
    }

    NSArray<NSURL *> *urls = _metadataURLs;
    NSUInteger requestID = 0;
    @synchronized(self) {
        if (_checkInFlight) {
            if (manual) {
                // Upgrade an in-flight silent check so callers get full non-ignored results.
                _activeCheckIsManual = YES;
            }
            if (completion != nil) {
                [_pendingCompletions addObject:[completion copy]];
            }
            return;
        }
        if (urls.count == 0) {
            SLUpdateCheckResult *result = [SLUpdateCheckResult resultWithStatus:SLUpdateCheckStatusFailed
                                                                     updateInfo:nil
                                                                          error:SLUpdateError(SLUpdateErrorCodeInvalidMetadata, @"No update metadata URLs configured.")
                                                               localBuildNumber:localBuildNumber
                                                                 localOSVersion:localOSVersion];
            if (completion != nil) {
                [self dispatchResult:result toCompletions:@[completion]];
            }
            return;
        }
        _activeRequestID++;
        requestID = _activeRequestID;
        _checkInFlight = YES;
        _activeCheckIsManual = manual;
        if (completion != nil) {
            [_pendingCompletions addObject:[completion copy]];
        }
    }

    [self fetchFromURLs:urls
                  index:0
              requestID:requestID
       localBuildNumber:localBuildNumber
         localOSVersion:localOSVersion
                    now:now
              lastError:nil];
}

- (void)fetchFromURLs:(NSArray<NSURL *> *)urls
                index:(NSUInteger)index
            requestID:(NSUInteger)requestID
     localBuildNumber:(NSInteger)localBuildNumber
       localOSVersion:(NSString *)localOSVersion
                  now:(NSDate *)now
            lastError:(nullable NSError *)lastError {
    @synchronized(self) {
        if (_activeRequestID != requestID) {
            return;
        }
    }

    if (index >= urls.count) {
        NSArray<SLUpdateCheckCompletion> *completions = nil;
        @synchronized(self) {
            if (_activeRequestID != requestID) {
                return;
            }
            _checkInFlight = NO;
            _activeCheckIsManual = NO;
            _activeSession = nil;
            completions = [_pendingCompletions copy];
            [_pendingCompletions removeAllObjects];
        }
        NSError *err = lastError ?: SLUpdateError(SLUpdateErrorCodeNetwork, @"Unable to reach update server.");
        SLUpdateCheckResult *result = [SLUpdateCheckResult resultWithStatus:SLUpdateCheckStatusFailed
                                                                 updateInfo:nil
                                                                      error:err
                                                           localBuildNumber:localBuildNumber
                                                             localOSVersion:localOSVersion];
        [self dispatchResult:result toCompletions:completions];
        return;
    }

    NSURL *url = urls[index];
    if (![SLUpdateChecker isAllowedMetadataURL:url]) {
        NSError *err = SLUpdateError(SLUpdateErrorCodeDisallowedURL, @"Metadata URL is not allowed.");
        [self fetchFromURLs:urls
                      index:index + 1
                  requestID:requestID
           localBuildNumber:localBuildNumber
             localOSVersion:localOSVersion
                        now:now
                  lastError:err];
        return;
    }

    __weak typeof(self) weakSelf = self;
    SLUpdateFetchDelegate *delegate = [[SLUpdateFetchDelegate alloc] initWithCompletion:^(NSData * _Nullable data, NSError * _Nullable error) {
        SLUpdateChecker *strongSelf = weakSelf;
        if (strongSelf == nil) {
            return;
        }
        BOOL effectiveManual = NO;
        @synchronized(strongSelf) {
            if (strongSelf->_activeRequestID != requestID) {
                return;
            }
            strongSelf->_activeSession = nil;
            effectiveManual = strongSelf->_activeCheckIsManual;
        }

        if (error != nil || data == nil) {
            [strongSelf fetchFromURLs:urls
                                index:index + 1
                            requestID:requestID
                     localBuildNumber:localBuildNumber
                       localOSVersion:localOSVersion
                                  now:now
                            lastError:error ?: SLUpdateError(SLUpdateErrorCodeNetwork, @"Empty response.")];
            return;
        }

        SLUpdateCheckResult *evaluated = [SLUpdateChecker evaluateMetadataData:data
                                                              localBuildNumber:localBuildNumber
                                                                localOSVersion:localOSVersion
                                                            ignoredBuildNumber:strongSelf.ignoredBuildNumber
                                                                        manual:effectiveManual];
        if (evaluated.status == SLUpdateCheckStatusFailed) {
            [strongSelf fetchFromURLs:urls
                                index:index + 1
                            requestID:requestID
                     localBuildNumber:localBuildNumber
                       localOSVersion:localOSVersion
                                  now:now
                            lastError:evaluated.error];
            return;
        }

        NSArray<SLUpdateCheckCompletion> *completions = nil;
        @synchronized(strongSelf) {
            if (strongSelf->_activeRequestID != requestID) {
                return;
            }
            strongSelf->_checkInFlight = NO;
            strongSelf->_activeCheckIsManual = NO;
            completions = [strongSelf->_pendingCompletions copy];
            [strongSelf->_pendingCompletions removeAllObjects];
        }
        [strongSelf recordCheckAtDate:now];
        [strongSelf dispatchResult:evaluated toCompletions:completions];
    }];

    NSURLSession *session = [NSURLSession sessionWithConfiguration:_baseSessionConfiguration
                                                          delegate:delegate
                                                     delegateQueue:nil];
    @synchronized(self) {
        if (_activeRequestID != requestID) {
            [session invalidateAndCancel];
            return;
        }
        _activeSession = session;
    }

    NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:url
                                                           cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                                       timeoutInterval:SLUpdateRequestTimeoutSeconds];
    [request setValue:@"application/json" forHTTPHeaderField:@"Accept"];
    NSURLSessionDataTask *task = [session dataTaskWithRequest:request];
    [task resume];
}

#pragma mark - iOS UI Helpers

#if TARGET_OS_IPHONE && !TARGET_OS_TV

static NSString *SLUpdateLocalized(NSString *key) {
    return NSLocalizedStringFromTable(key, @"Devices", nil);
}

- (void)openTestFlightURL:(NSURL *)url completion:(void (^ _Nullable)(BOOL success))completion {
    if (![SLUpdateChecker isAllowedTestFlightURL:url]) {
        if (completion != nil) {
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(NO);
            });
        }
        return;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        [[UIApplication sharedApplication] openURL:url
                                         options:@{}
                               completionHandler:^(BOOL success) {
            if (completion != nil) {
                completion(success);
            }
        }];
    });
}

- (void)presentAlertForResult:(SLUpdateCheckResult *)result
                       manual:(BOOL)manual
             onViewController:(UIViewController *)viewController
                 languageCode:(nullable NSString *)languageCode {
    if (viewController == nil ||
        viewController.viewIfLoaded.window == nil ||
        viewController.isBeingDismissed ||
        viewController.presentedViewController != nil) {
        return;
    }

    if (result.status == SLUpdateCheckStatusUpdateAvailable && result.updateInfo != nil) {
        SLUpdateInfo *info = result.updateInfo;
        NSString *notes = [info formattedNotesForLanguageCode:languageCode];
        NSString *title = [NSString stringWithFormat:SLUpdateLocalized(@"update.available.title"), info.displayVersion];
        NSString *message = [NSString stringWithFormat:SLUpdateLocalized(@"update.available.message"),
                             info.displayVersion, (long)info.buildNumber, notes];
        UIAlertController *alert = [UIAlertController alertControllerWithTitle:title
                                                                       message:message
                                                                preferredStyle:UIAlertControllerStyleAlert];

        __weak typeof(self) weakSelf = self;
        __weak UIViewController *weakPresenter = viewController;
        [alert addAction:[UIAlertAction actionWithTitle:SLUpdateLocalized(@"update.action.testflight")
                                                  style:UIAlertActionStyleDefault
                                                handler:^(UIAlertAction * _Nonnull action) {
            (void)action;
            SLUpdateChecker *strongSelf = weakSelf;
            if (strongSelf == nil) {
                return;
            }
            [strongSelf openTestFlightURL:info.testflightURL completion:^(BOOL success) {
                if (success) {
                    return;
                }
                UIViewController *presenter = weakPresenter;
                if (presenter == nil || presenter.viewIfLoaded.window == nil || presenter.presentedViewController != nil) {
                    return;
                }
                UIAlertController *failed = [UIAlertController alertControllerWithTitle:SLUpdateLocalized(@"update.open_failed.title")
                                                                                message:SLUpdateLocalized(@"update.open_failed.message")
                                                                         preferredStyle:UIAlertControllerStyleAlert];
                [failed addAction:[UIAlertAction actionWithTitle:SLUpdateLocalized(@"ok")
                                                           style:UIAlertActionStyleDefault
                                                         handler:nil]];
                [presenter presentViewController:failed animated:YES completion:nil];
            }];
        }]];

        [alert addAction:[UIAlertAction actionWithTitle:SLUpdateLocalized(@"update.action.later")
                                                  style:UIAlertActionStyleCancel
                                                handler:nil]];

        [alert addAction:[UIAlertAction actionWithTitle:SLUpdateLocalized(@"update.action.ignore")
                                                  style:UIAlertActionStyleDestructive
                                                handler:^(UIAlertAction * _Nonnull action) {
            (void)action;
            SLUpdateChecker *strongSelf = weakSelf;
            if (strongSelf == nil) {
                return;
            }
            [strongSelf ignoreBuildNumber:info.buildNumber];
        }]];

        [viewController presentViewController:alert animated:YES completion:nil];
        return;
    }

    if (!manual) {
        return;
    }

    NSString *title = nil;
    NSString *message = nil;
    if (result.status == SLUpdateCheckStatusUpToDate) {
        title = SLUpdateLocalized(@"update.up_to_date.title");
        NSString *localShort = [SLUpdateChecker currentLocalShortVersion];
        message = [NSString stringWithFormat:SLUpdateLocalized(@"update.up_to_date.message"),
                   localShort, (long)result.localBuildNumber];
    } else if (result.status == SLUpdateCheckStatusUnsupportedOS && result.updateInfo != nil) {
        title = SLUpdateLocalized(@"update.unsupported_os.title");
        message = [NSString stringWithFormat:SLUpdateLocalized(@"update.unsupported_os.message"),
                   result.updateInfo.displayVersion, (long)result.updateInfo.buildNumber, result.updateInfo.minOs];
    } else if (result.status == SLUpdateCheckStatusFailed) {
        title = SLUpdateLocalized(@"update.error.title");
        NSString *detail = result.error.localizedDescription.length > 0 ? result.error.localizedDescription : @"";
        message = [NSString stringWithFormat:SLUpdateLocalized(@"update.error.message"), detail];
    } else {
        return;
    }

    UIAlertController *alert = [UIAlertController alertControllerWithTitle:title
                                                                   message:message
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:SLUpdateLocalized(@"ok")
                                              style:UIAlertActionStyleDefault
                                            handler:nil]];
    [viewController presentViewController:alert animated:YES completion:nil];
}

#endif

@end
