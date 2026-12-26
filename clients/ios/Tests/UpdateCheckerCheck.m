#import <Foundation/Foundation.h>
#import "SLUpdateChecker.h"
#include <assert.h>

static NSData *MakeJSONData(NSDictionary *dict) {
    NSError *err = nil;
    NSData *data = [NSJSONSerialization dataWithJSONObject:dict options:0 error:&err];
    assert(err == nil && data != nil);
    return data;
}

static NSMutableDictionary *ValidMetadataDict(void) {
    return [@{
        @"schemaVersion": @1,
        @"updatedAt": @"2026-12-25T03:23:25Z",
        @"latestTag": @"v0.0.5-rc.9",
        @"releaseDate": @"2026-12-25",
        @"repoUrl": @"https://github.com/Xu-Perry/SideLantern",
        @"checksumsUrl": @"https://dl.sidelantern.com/v0.0.5-rc.9/SHA256SUMS.txt",
        @"platforms": [@{
            @"ios-testflight": [@{
                @"version": @"0.0.5",
                @"displayVersion": @"0.0.5-rc.9",
                @"channel": @"prerelease",
                @"tag": @"v0.0.5-rc.9",
                @"publishedAt": @"2026-12-25T04:00:00Z",
                @"buildNumber": @12,
                @"minOs": @"15.0",
                @"testflightUrl": @"https://testflight.apple.com/join/xTmRE2n1",
                @"notes": @{
                    @"zh": @[@"修复问题一。", @"优化体验二。"],
                    @"en": @[@"Fixed issue one.", @"Improved experience two."],
                },
            } mutableCopy],
        } mutableCopy],
    } mutableCopy];
}

static NSArray<NSString *> *ExtractFormatPlaceholders(NSString *format) {
    NSError *err = nil;
    NSRegularExpression *regex = [NSRegularExpression regularExpressionWithPattern:@"%(?:[0-9]+\\$)?(?:hh|h|ll|l|z|t|j|q)?[@diuoxXfFeEgGcCsSp%]"
                                                                           options:0
                                                                             error:&err];
    assert(err == nil && regex != nil);
    NSArray<NSTextCheckingResult *> *matches = [regex matchesInString:format options:0 range:NSMakeRange(0, format.length)];
    NSMutableArray<NSString *> *result = [NSMutableArray array];
    for (NSTextCheckingResult *match in matches) {
        NSString *token = [format substringWithRange:match.range];
        if (![token isEqualToString:@"%%"]) {
            [result addObject:token];
        }
    }
    return result;
}

#pragma mark - Stub URL Protocol

typedef NSDictionary *(^SLStubHandler)(NSURLRequest *request);
static SLStubHandler gStubHandler = nil;
static NSMutableArray<NSString *> *gRequestedURLs = nil;

@interface SLUpdateStubURLProtocol : NSURLProtocol
@end

@implementation SLUpdateStubURLProtocol

+ (BOOL)canInitWithRequest:(NSURLRequest *)request {
    (void)request;
    return gStubHandler != nil;
}

+ (NSURLRequest *)canonicalRequestForRequest:(NSURLRequest *)request {
    return request;
}

- (void)startLoading {
    NSURLRequest *req = self.request;
    @synchronized(gRequestedURLs) {
        [gRequestedURLs addObject:req.URL.absoluteString ?: @""];
    }
    NSDictionary *reply = gStubHandler ? gStubHandler(req) : nil;
    if (reply == nil) {
        NSError *err = [NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorCannotConnectToHost userInfo:nil];
        [self.client URLProtocol:self didFailWithError:err];
        return;
    }
    if (reply[@"error"] != nil) {
        [self.client URLProtocol:self didFailWithError:reply[@"error"]];
        return;
    }
    NSInteger statusCode = [reply[@"status"] integerValue];
    NSDictionary *headers = reply[@"headers"] ?: @{};
    NSHTTPURLResponse *response = [[NSHTTPURLResponse alloc] initWithURL:req.URL
                                                              statusCode:statusCode
                                                             HTTPVersion:@"HTTP/1.1"
                                                            headerFields:headers];
    if (statusCode >= 300 && statusCode < 400 && headers[@"Location"] != nil) {
        NSURL *locationURL = [NSURL URLWithString:headers[@"Location"] relativeToURL:req.URL].absoluteURL;
        NSURLRequest *redirectReq = [NSURLRequest requestWithURL:locationURL];
        [self.client URLProtocol:self wasRedirectedToRequest:redirectReq redirectResponse:response];
        return;
    }
    NSData *body = reply[@"body"] ?: [NSData data];
    [self.client URLProtocol:self didReceiveResponse:response cacheStoragePolicy:NSURLCacheStorageNotAllowed];
    const NSUInteger chunkSize = 16384;
    NSUInteger offset = 0;
    while (offset < body.length) {
        NSUInteger len = MIN(chunkSize, body.length - offset);
        [self.client URLProtocol:self didLoadData:[body subdataWithRange:NSMakeRange(offset, len)]];
        offset += len;
    }
    [self.client URLProtocolDidFinishLoading:self];
}

- (void)stopLoading {
}

@end

static SLUpdateCheckResult *RunCheckSync(SLUpdateChecker *checker,
                                         BOOL manual,
                                         NSInteger localBuild,
                                         NSString *localOS,
                                         NSDate *now) {
    __block SLUpdateCheckResult *captured = nil;
    __block BOOL done = NO;
    [checker checkForUpdatesWithManual:manual
                      localBuildNumber:localBuild
                        localOSVersion:localOS
                                   now:now
                            completion:^(SLUpdateCheckResult *result) {
        captured = result;
        done = YES;
    }];
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:5.0];
    while (!done && [deadline timeIntervalSinceNow] > 0) {
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    }
    assert(done && captured != nil);
    return captured;
}

static void TestRealReleasesJSON(NSString *repoRoot) {
    NSString *path = [repoRoot stringByAppendingPathComponent:@"website/releases.json"];
    NSData *data = [NSData dataWithContentsOfFile:path];
    assert(data != nil && data.length > 0 && data.length <= SLUpdateMaxMetadataBytes);

    NSError *err = nil;
    SLUpdateInfo *info = [SLUpdateChecker parseMetadataData:data error:&err];
    assert(err == nil && info != nil);
    assert([info.version isEqualToString:@"0.0.6"]);
    assert([info.displayVersion isEqualToString:@"0.0.6-rc.1"]);
    assert([info.channel isEqualToString:@"prerelease"]);
    assert(info.buildNumber == 13);
    assert([info.minOs isEqualToString:@"15.0"]);
    assert([SLUpdateChecker isAllowedTestFlightURL:info.testflightURL]);
    assert(info.notesZh.count > 0);
    assert(info.notesEn.count > 0);

    // Local build 12 sees prerelease build 13 despite marketing version 0.0.6 (no -rc.N).
    SLUpdateCheckResult *resNew = [SLUpdateChecker evaluateMetadataData:data
                                                       localBuildNumber:12
                                                         localOSVersion:@"15.0"
                                                     ignoredBuildNumber:0
                                                                 manual:NO];
    assert(resNew.status == SLUpdateCheckStatusUpdateAvailable);
    assert(resNew.updateInfo.buildNumber == 13);

    // Local build 13 is up to date.
    SLUpdateCheckResult *resSame = [SLUpdateChecker evaluateMetadataData:data
                                                        localBuildNumber:13
                                                          localOSVersion:@"18.0"
                                                      ignoredBuildNumber:0
                                                                  manual:YES];
    assert(resSame.status == SLUpdateCheckStatusUpToDate);
}

static void TestURLValidation(void) {
    NSArray<NSString *> *validTestFlight = @[
        @"https://testflight.apple.com/join/xTmRE2n1",
        @"https://testflight.apple.com/join/ABC123xyz",
        @"https://TESTFLIGHT.APPLE.COM/join/a1b2c3",
        @"https://testflight.apple.com:443/join/xTmRE2n1",
    ];
    for (NSString *s in validTestFlight) {
        NSURL *u = [NSURL URLWithString:s];
        assert([SLUpdateChecker isAllowedTestFlightURL:u]);
    }

    NSArray<NSString *> *invalidTestFlight = @[
        @"http://testflight.apple.com/join/xTmRE2n1",
        @"https://evil.com/join/xTmRE2n1",
        @"https://testflight.apple.com.evil.com/join/xTmRE2n1",
        @"https://testflight.apple.com/join/",
        @"https://testflight.apple.com/join/xTmRE2n1/",
        @"https://testflight.apple.com/join/xTmRE2n1/extra",
        @"https://testflight.apple.com/join/..",
        @"https://testflight.apple.com/join/xTmRE2n1%2Fextra",
        @"https://testflight.apple.com/join/abc-def",
        @"https://testflight.apple.com/join/xTmRE2n1?redirect=https://evil.com",
        @"https://testflight.apple.com/join/xTmRE2n1?",
        @"https://testflight.apple.com/join/xTmRE2n1#frag",
        @"https://user:pass@testflight.apple.com/join/xTmRE2n1",
        @"https://testflight.apple.com:8443/join/xTmRE2n1",
        @"https://testflight.apple.com/other/xTmRE2n1",
        @"ftp://testflight.apple.com/join/xTmRE2n1",
    ];
    for (NSString *s in invalidTestFlight) {
        NSURL *u = [NSURL URLWithString:s];
        assert(![SLUpdateChecker isAllowedTestFlightURL:u]);
    }
    assert(![SLUpdateChecker isAllowedTestFlightURL:nil]);

    assert([SLUpdateChecker isAllowedMetadataURL:[NSURL URLWithString:@"https://sidelantern.com/releases.json"]]);
    assert([SLUpdateChecker isAllowedMetadataURL:[NSURL URLWithString:@"https://dl.sidelantern.com/releases.json"]]);
    assert([SLUpdateChecker isAllowedMetadataURL:[NSURL URLWithString:@"https://dl.sidelantern.com:443/releases.json"]]);
    assert(![SLUpdateChecker isAllowedMetadataURL:[NSURL URLWithString:@"http://sidelantern.com/releases.json"]]);
    assert(![SLUpdateChecker isAllowedMetadataURL:[NSURL URLWithString:@"https://evil.com/releases.json"]]);
    assert(![SLUpdateChecker isAllowedMetadataURL:[NSURL URLWithString:@"https://sidelantern.com/other/releases.json"]]);
    assert(![SLUpdateChecker isAllowedMetadataURL:[NSURL URLWithString:@"https://sidelantern.com/releases.json?v=1"]]);
    assert(![SLUpdateChecker isAllowedMetadataURL:[NSURL URLWithString:@"https://user:pw@sidelantern.com/releases.json"]]);
    assert(![SLUpdateChecker isAllowedMetadataURL:[NSURL URLWithString:@"https://sidelantern.com:8443/releases.json"]]);
    assert(![SLUpdateChecker isAllowedMetadataURL:[NSURL URLWithString:@"https://sidelantern.com/releases%2ejson"]]);
    assert(![SLUpdateChecker isAllowedMetadataURL:[NSURL URLWithString:@"https://sidelantern.com/%2freleases.json"]]);
    assert(![SLUpdateChecker isAllowedMetadataURL:[NSURL URLWithString:@"https://sidelantern.com/releases.json%2F"]]);
    assert(![SLUpdateChecker isAllowedMetadataURL:[NSURL URLWithString:@"https://sidelantern.com/releases.json%0A"]]);
    assert(![SLUpdateChecker isAllowedTestFlightURL:[NSURL URLWithString:@"https://testflight.apple.com/join/xTmRE2n1%0A"]]);
}

static void TestBuildNumberAndMinOS(void) {
    assert([SLUpdateChecker parseBuildNumber:@11] == 11);
    assert([SLUpdateChecker parseBuildNumber:@"11"] == 11);
    assert([SLUpdateChecker parseBuildNumber:@" 42 "] == 42);
    assert([SLUpdateChecker parseBuildNumber:@0] == 0);
    assert([SLUpdateChecker parseBuildNumber:@-1] == 0);
    assert([SLUpdateChecker parseBuildNumber:@YES] == 0);
    assert([SLUpdateChecker parseBuildNumber:@11.5] == 0);
    assert([SLUpdateChecker parseBuildNumber:@"11.5"] == 0);
    assert([SLUpdateChecker parseBuildNumber:@"11a"] == 0);
    assert([SLUpdateChecker parseBuildNumber:@""] == 0);
    assert([SLUpdateChecker parseBuildNumber:nil] == 0);

    assert([SLUpdateChecker isOSVersion:@"15.0" atLeastMinimumOS:@"15.0"]);
    assert([SLUpdateChecker isOSVersion:@"15.0.0" atLeastMinimumOS:@"15.0"]);
    assert([SLUpdateChecker isOSVersion:@"15.1" atLeastMinimumOS:@"15.0"]);
    assert([SLUpdateChecker isOSVersion:@"15.0.1" atLeastMinimumOS:@"15.0"]);
    assert([SLUpdateChecker isOSVersion:@"26.0" atLeastMinimumOS:@"15.0"]);
    assert(![SLUpdateChecker isOSVersion:@"14.9.9" atLeastMinimumOS:@"15.0"]);
    assert(![SLUpdateChecker isOSVersion:@"15.0" atLeastMinimumOS:@"15.1"]);
    assert(![SLUpdateChecker isOSVersion:@"invalid" atLeastMinimumOS:@"15.0"]);
    assert(![SLUpdateChecker isOSVersion:@"15.0" atLeastMinimumOS:@""]);

    NSMutableDictionary *dict = ValidMetadataDict();
    NSData *data = MakeJSONData(dict);

    // Build comparison + prerelease acceptance.
    SLUpdateCheckResult *r1 = [SLUpdateChecker evaluateMetadataData:data localBuildNumber:11 localOSVersion:@"15.0" ignoredBuildNumber:0 manual:NO];
    assert(r1.status == SLUpdateCheckStatusUpdateAvailable);
    assert([r1.updateInfo.channel isEqualToString:@"prerelease"]);
    assert([r1.updateInfo.version isEqualToString:@"0.0.5"]);

    // Stable channel also accepted.
    dict[@"platforms"][@"ios-testflight"][@"channel"] = @"stable";
    SLUpdateCheckResult *rStable = [SLUpdateChecker evaluateMetadataData:MakeJSONData(dict) localBuildNumber:11 localOSVersion:@"15.0" ignoredBuildNumber:0 manual:NO];
    assert(rStable.status == SLUpdateCheckStatusUpdateAvailable);

    // Equal and higher local builds are up to date.
    assert([SLUpdateChecker evaluateMetadataData:data localBuildNumber:12 localOSVersion:@"15.0" ignoredBuildNumber:0 manual:NO].status == SLUpdateCheckStatusUpToDate);
    assert([SLUpdateChecker evaluateMetadataData:data localBuildNumber:13 localOSVersion:@"15.0" ignoredBuildNumber:0 manual:YES].status == SLUpdateCheckStatusUpToDate);

    // minOs gating.
    assert([SLUpdateChecker evaluateMetadataData:data localBuildNumber:11 localOSVersion:@"14.8" ignoredBuildNumber:0 manual:NO].status == SLUpdateCheckStatusUnsupportedOS);
    assert([SLUpdateChecker evaluateMetadataData:data localBuildNumber:11 localOSVersion:@"14.8" ignoredBuildNumber:0 manual:YES].status == SLUpdateCheckStatusUnsupportedOS);

    // Ignored build respected on silent, bypassed on manual.
    assert([SLUpdateChecker evaluateMetadataData:data localBuildNumber:11 localOSVersion:@"15.0" ignoredBuildNumber:12 manual:NO].status == SLUpdateCheckStatusIgnored);
    assert([SLUpdateChecker evaluateMetadataData:data localBuildNumber:11 localOSVersion:@"15.0" ignoredBuildNumber:12 manual:YES].status == SLUpdateCheckStatusUpdateAvailable);
    // Newer build overrides prior ignore.
    assert([SLUpdateChecker evaluateMetadataData:data localBuildNumber:10 localOSVersion:@"15.0" ignoredBuildNumber:11 manual:NO].status == SLUpdateCheckStatusUpdateAvailable);
}

static void TestParserRejectsInvalidMetadata(void) {
    // Unknown schemaVersion.
    {
        NSMutableDictionary *d = ValidMetadataDict();
        d[@"schemaVersion"] = @2;
        assert([SLUpdateChecker parseMetadataData:MakeJSONData(d) error:nil] == nil);
    }
    // Boolean schemaVersion.
    {
        NSMutableDictionary *d = ValidMetadataDict();
        d[@"schemaVersion"] = @YES;
        assert([SLUpdateChecker parseMetadataData:MakeJSONData(d) error:nil] == nil);
    }
    // Oversized metadata (> 256 KiB).
    {
        NSMutableData *big = [NSMutableData dataWithLength:SLUpdateMaxMetadataBytes + 1];
        NSError *err = nil;
        assert([SLUpdateChecker parseMetadataData:big error:&err] == nil);
        assert(err.code == SLUpdateErrorCodeResponseTooLarge);
    }
    // Invalid buildNumber types.
    for (id bad in @[@0, @-5, @YES, @12.5, @"12"]) {
        NSMutableDictionary *d = ValidMetadataDict();
        d[@"platforms"][@"ios-testflight"][@"buildNumber"] = bad;
        assert([SLUpdateChecker parseMetadataData:MakeJSONData(d) error:nil] == nil);
    }
    // Missing displayVersion.
    {
        NSMutableDictionary *d = ValidMetadataDict();
        [d[@"platforms"][@"ios-testflight"] removeObjectForKey:@"displayVersion"];
        assert([SLUpdateChecker parseMetadataData:MakeJSONData(d) error:nil] == nil);
    }
    // Invalid channel.
    {
        NSMutableDictionary *d = ValidMetadataDict();
        d[@"platforms"][@"ios-testflight"][@"channel"] = @"beta";
        assert([SLUpdateChecker parseMetadataData:MakeJSONData(d) error:nil] == nil);
    }
    // Bad TestFlight URL.
    {
        NSMutableDictionary *d = ValidMetadataDict();
        d[@"platforms"][@"ios-testflight"][@"testflightUrl"] = @"https://evil.com/join/abc";
        NSError *err = nil;
        assert([SLUpdateChecker parseMetadataData:MakeJSONData(d) error:&err] == nil);
        assert(err.code == SLUpdateErrorCodeDisallowedURL);
    }
    // Empty notes.
    {
        NSMutableDictionary *d = ValidMetadataDict();
        d[@"platforms"][@"ios-testflight"][@"notes"] = @{ @"zh": @[], @"en": @[@"ok"] };
        assert([SLUpdateChecker parseMetadataData:MakeJSONData(d) error:nil] == nil);
    }

    // Notes localization formatting.
    SLUpdateInfo *info = [SLUpdateChecker parseMetadataData:MakeJSONData(ValidMetadataDict()) error:nil];
    assert(info != nil);
    NSString *zhNotes = [info formattedNotesForLanguageCode:@"zh-Hans-CN"];
    NSString *enNotes = [info formattedNotesForLanguageCode:@"en-US"];
    assert([zhNotes isEqualToString:@"• 修复问题一。\n• 优化体验二。"]);
    assert([enNotes isEqualToString:@"• Fixed issue one.\n• Improved experience two."]);
}

static void TestThrottleAndNetworking(void) {
    NSString *suite = [NSString stringWithFormat:@"com.sidelantern.updatechecker.test.%@", NSUUID.UUID.UUIDString];
    NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:suite];
    [defaults removePersistentDomainForName:suite];

    NSURLSessionConfiguration *cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
    cfg.protocolClasses = @[[SLUpdateStubURLProtocol class]];
    NSURL *primary = [NSURL URLWithString:SLUpdatePrimaryMetadataURLString];
    NSURL *fallback = [NSURL URLWithString:SLUpdateFallbackMetadataURLString];
    SLUpdateChecker *checker = [[SLUpdateChecker alloc] initWithUserDefaults:defaults
                                                                metadataURLs:@[primary, fallback]
                                                        sessionConfiguration:cfg];

    NSDate *t0 = [NSDate dateWithTimeIntervalSince1970:1766640000];
    assert(![checker isThrottledAtDate:t0]);

    NSData *validJSON = MakeJSONData(ValidMetadataDict());
    gRequestedURLs = [NSMutableArray array];

    // 1. Primary 500 -> fallback 200 succeeds and records lastCheckedAt.
    gStubHandler = ^NSDictionary *(NSURLRequest *req) {
        if ([req.URL.absoluteString isEqualToString:SLUpdatePrimaryMetadataURLString]) {
            return @{ @"status": @500, @"body": [NSData data] };
        }
        return @{ @"status": @200, @"body": validJSON };
    };
    SLUpdateCheckResult *res1 = RunCheckSync(checker, NO, 11, @"15.0", t0);
    assert(res1.status == SLUpdateCheckStatusUpdateAvailable);
    assert(gRequestedURLs.count == 2);
    assert([gRequestedURLs[0] isEqualToString:SLUpdatePrimaryMetadataURLString]);
    assert([gRequestedURLs[1] isEqualToString:SLUpdateFallbackMetadataURLString]);

    // 2. 23h59m later: silent check is throttled without hitting network.
    NSDate *tAlmost = [t0 dateByAddingTimeInterval:SLUpdateCheckIntervalSeconds - 60.0];
    assert([checker isThrottledAtDate:tAlmost]);
    [gRequestedURLs removeAllObjects];
    SLUpdateCheckResult *resThrottled = RunCheckSync(checker, NO, 11, @"15.0", tAlmost);
    assert(resThrottled.status == SLUpdateCheckStatusThrottled);
    assert(gRequestedURLs.count == 0);

    // 3. Manual check bypasses throttle AND ignoredBuildNumber.
    [checker ignoreBuildNumber:12];
    assert(checker.ignoredBuildNumber == 12);
    gStubHandler = ^NSDictionary *(NSURLRequest *req) {
        (void)req;
        return @{ @"status": @200, @"body": validJSON };
    };
    [gRequestedURLs removeAllObjects];
    SLUpdateCheckResult *resManual = RunCheckSync(checker, YES, 11, @"15.0", tAlmost);
    assert(resManual.status == SLUpdateCheckStatusUpdateAvailable);
    assert(gRequestedURLs.count == 1);

    // 4. 24h01m after the manual check at tAlmost: silent check runs and honors ignoredBuildNumber.
    NSDate *tLater = [tAlmost dateByAddingTimeInterval:SLUpdateCheckIntervalSeconds + 60.0];
    assert(![checker isThrottledAtDate:tLater]);
    SLUpdateCheckResult *resIgnored = RunCheckSync(checker, NO, 11, @"15.0", tLater);
    assert(resIgnored.status == SLUpdateCheckStatusIgnored);

    // Clock jump backward does not permanently throttle.
    NSDate *tPast = [t0 dateByAddingTimeInterval:-3600.0];
    assert(![checker isThrottledAtDate:tPast]);

    // 5. Disallowed redirect target is rejected and never fetched.
    [checker clearIgnoredBuildNumber];
    [gRequestedURLs removeAllObjects];
    gStubHandler = ^NSDictionary *(NSURLRequest *req) {
        if ([req.URL.absoluteString isEqualToString:SLUpdatePrimaryMetadataURLString]) {
            return @{ @"status": @302, @"headers": @{ @"Location": @"https://evil.com/releases.json" } };
        }
        if ([req.URL.absoluteString isEqualToString:SLUpdateFallbackMetadataURLString]) {
            return @{ @"status": @302, @"headers": @{ @"Location": @"http://sidelantern.com/releases.json" } };
        }
        // Should never be reached.
        assert(false);
        return nil;
    };
    SLUpdateCheckResult *resRedirectFail = RunCheckSync(checker, YES, 11, @"15.0", tLater);
    assert(resRedirectFail.status == SLUpdateCheckStatusFailed);
    assert(resRedirectFail.error.code == SLUpdateErrorCodeDisallowedURL);
    assert(gRequestedURLs.count == 2);

    // 6. Allowed redirect (sidelantern.com -> dl.sidelantern.com/releases.json) succeeds.
    [gRequestedURLs removeAllObjects];
    gStubHandler = ^NSDictionary *(NSURLRequest *req) {
        if ([req.URL.absoluteString isEqualToString:SLUpdatePrimaryMetadataURLString]) {
            return @{ @"status": @302, @"headers": @{ @"Location": SLUpdateFallbackMetadataURLString } };
        }
        return @{ @"status": @200, @"body": validJSON };
    };
    SLUpdateCheckResult *resRedirectOK = RunCheckSync(checker, YES, 11, @"15.0", tLater);
    assert(resRedirectOK.status == SLUpdateCheckStatusUpdateAvailable);
    assert(gRequestedURLs.count == 2);

    // 7. Oversized streamed body (> 256 KiB) fails cleanly.
    NSMutableData *oversized = [NSMutableData dataWithLength:SLUpdateMaxMetadataBytes + 1024];
    gStubHandler = ^NSDictionary *(NSURLRequest *req) {
        (void)req;
        return @{ @"status": @200, @"body": oversized };
    };
    SLUpdateCheckResult *resBig = RunCheckSync(checker, YES, 11, @"15.0", tLater);
    assert(resBig.status == SLUpdateCheckStatusFailed);
    assert(resBig.error.code == SLUpdateErrorCodeResponseTooLarge);

    gStubHandler = nil;
    [defaults removePersistentDomainForName:suite];
}

static void TestOverlappingChecksCoalesce(void) {
    NSString *suite = [NSString stringWithFormat:@"com.sidelantern.updatechecker.coalesce.%@", NSUUID.UUID.UUIDString];
    NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:suite];
    [defaults removePersistentDomainForName:suite];

    NSURLSessionConfiguration *cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
    cfg.protocolClasses = @[[SLUpdateStubURLProtocol class]];
    NSURL *primary = [NSURL URLWithString:SLUpdatePrimaryMetadataURLString];
    NSURL *fallback = [NSURL URLWithString:SLUpdateFallbackMetadataURLString];
    SLUpdateChecker *checker = [[SLUpdateChecker alloc] initWithUserDefaults:defaults
                                                                metadataURLs:@[primary, fallback]
                                                        sessionConfiguration:cfg];

    NSData *validJSON = MakeJSONData(ValidMetadataDict());
    NSDate *t0 = [NSDate dateWithTimeIntervalSince1970:1766650000];
    gRequestedURLs = [NSMutableArray array];

    // Delay stub slightly so overlapping requests truly run while first is in flight.
    gStubHandler = ^NSDictionary *(NSURLRequest *req) {
        (void)req;
        [NSThread sleepForTimeInterval:0.08];
        return @{ @"status": @200, @"body": validJSON };
    };

    // 1. Overlapping manual + manual invokes BOTH completion handlers with a single network fetch.
    __block SLUpdateCheckResult *m1 = nil;
    __block SLUpdateCheckResult *m2 = nil;
    __block BOOL m1Main = NO;
    __block BOOL m2Main = NO;
    [checker checkForUpdatesWithManual:YES localBuildNumber:11 localOSVersion:@"15.0" now:t0 completion:^(SLUpdateCheckResult *result) {
        m1 = result;
        m1Main = [NSThread isMainThread];
    }];
    [checker checkForUpdatesWithManual:YES localBuildNumber:11 localOSVersion:@"15.0" now:t0 completion:^(SLUpdateCheckResult *result) {
        m2 = result;
        m2Main = [NSThread isMainThread];
    }];
    NSDate *deadline1 = [NSDate dateWithTimeIntervalSinceNow:5.0];
    while ((m1 == nil || m2 == nil) && [deadline1 timeIntervalSinceNow] > 0) {
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    }
    assert(m1 != nil && m2 != nil);
    assert(m1Main && m2Main);
    assert(m1.status == SLUpdateCheckStatusUpdateAvailable);
    assert(m2.status == SLUpdateCheckStatusUpdateAvailable);
    assert(gRequestedURLs.count == 1);

    // 2. Overlapping silent + manual upgrades ignored build to manual semantics and invokes BOTH callbacks.
    NSDate *t1 = [t0 dateByAddingTimeInterval:SLUpdateCheckIntervalSeconds + 60.0];
    [checker ignoreBuildNumber:12];
    [gRequestedURLs removeAllObjects];

    __block SLUpdateCheckResult *s1 = nil;
    __block SLUpdateCheckResult *m3 = nil;
    __block BOOL s1Main = NO;
    __block BOOL m3Main = NO;
    [checker checkForUpdatesWithManual:NO localBuildNumber:11 localOSVersion:@"15.0" now:t1 completion:^(SLUpdateCheckResult *result) {
        s1 = result;
        s1Main = [NSThread isMainThread];
    }];
    [checker checkForUpdatesWithManual:YES localBuildNumber:11 localOSVersion:@"15.0" now:t1 completion:^(SLUpdateCheckResult *result) {
        m3 = result;
        m3Main = [NSThread isMainThread];
    }];
    NSDate *deadline2 = [NSDate dateWithTimeIntervalSinceNow:5.0];
    while ((s1 == nil || m3 == nil) && [deadline2 timeIntervalSinceNow] > 0) {
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    }
    assert(s1 != nil && m3 != nil);
    assert(s1Main && m3Main);
    assert(s1.status == SLUpdateCheckStatusUpdateAvailable);
    assert(m3.status == SLUpdateCheckStatusUpdateAvailable);
    assert(gRequestedURLs.count == 1);

    // 3. Ensure UnsupportedPlatform enum is distinct from Throttled.
    assert(SLUpdateCheckStatusUnsupportedPlatform != SLUpdateCheckStatusThrottled);

    gStubHandler = nil;
    [defaults removePersistentDomainForName:suite];
}

static void TestForegroundResumeGuard(void) {
    NSString *suite = [NSString stringWithFormat:@"com.sidelantern.update.fg.%@", NSUUID.UUID.UUIDString];
    NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:suite];
    [defaults removePersistentDomainForName:suite];

    NSURLSessionConfiguration *config = [NSURLSessionConfiguration ephemeralSessionConfiguration];
    config.protocolClasses = @[[SLUpdateStubURLProtocol class]];
    SLUpdateChecker *checker = [[SLUpdateChecker alloc] initWithUserDefaults:defaults
                                                                metadataURLs:@[[NSURL URLWithString:SLUpdatePrimaryMetadataURLString]]
                                                        sessionConfiguration:config];

    NSDate *t0 = [NSDate dateWithTimeIntervalSince1970:1766700000];
    // First foreground resume with no prior check is allowed.
    assert([checker shouldRunForegroundAutoCheckAtDate:t0]);
    assert(![checker shouldRunForegroundAutoCheckAtDate:(NSDate * _Nonnull)nil]);

    // Within 24h throttle window: blocked.
    [checker recordCheckAtDate:t0];
    assert(![checker shouldRunForegroundAutoCheckAtDate:[t0 dateByAddingTimeInterval:SLUpdateCheckIntervalSeconds - 1]]);

    // At/after 24h throttle window: allowed.
    NSDate *tLater = [t0 dateByAddingTimeInterval:SLUpdateCheckIntervalSeconds];
    assert([checker shouldRunForegroundAutoCheckAtDate:tLater]);

    // Clock rollback: allowed consistently with isThrottledAtDate:.
    assert([checker shouldRunForegroundAutoCheckAtDate:[t0 dateByAddingTimeInterval:-60]]);

    // While an async check is already in flight: blocked.
    dispatch_semaphore_t started = dispatch_semaphore_create(0);
    dispatch_semaphore_t release = dispatch_semaphore_create(0);
    NSData *payload = MakeJSONData(ValidMetadataDict());
    gRequestedURLs = [NSMutableArray array];
    gStubHandler = ^NSDictionary *(NSURLRequest *req) {
        (void)req;
        dispatch_semaphore_signal(started);
        dispatch_semaphore_wait(release, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(5 * NSEC_PER_SEC)));
        return @{ @"status": @200, @"body": payload };
    };

    __block SLUpdateCheckResult *res = nil;
    [checker checkForUpdatesWithManual:NO
                      localBuildNumber:11
                        localOSVersion:@"15.0"
                                   now:tLater
                            completion:^(SLUpdateCheckResult *r) {
        res = r;
    }];
    assert(dispatch_semaphore_wait(started, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(3 * NSEC_PER_SEC))) == 0);
    assert(![checker shouldRunForegroundAutoCheckAtDate:[tLater dateByAddingTimeInterval:SLUpdateCheckIntervalSeconds]]);
    dispatch_semaphore_signal(release);

    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:5.0];
    while (res == nil && [deadline timeIntervalSinceNow] > 0) {
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    }
    assert(res != nil && res.status == SLUpdateCheckStatusUpdateAvailable);
    // After finishing and recording tLater, immediate resume is throttled again.
    assert(![checker shouldRunForegroundAutoCheckAtDate:[tLater dateByAddingTimeInterval:10]]);
    assert([checker shouldRunForegroundAutoCheckAtDate:[tLater dateByAddingTimeInterval:SLUpdateCheckIntervalSeconds]]);

    gStubHandler = nil;
    [defaults removePersistentDomainForName:suite];
}

static void TestLocalizationParity(NSString *iosRoot) {
    NSString *enPath = [iosRoot stringByAppendingPathComponent:@"Limelight/en.lproj/Devices.strings"];
    NSString *zhPath = [iosRoot stringByAppendingPathComponent:@"Limelight/zh-Hans.lproj/Devices.strings"];
    NSDictionary<NSString *, NSString *> *en = [NSDictionary dictionaryWithContentsOfFile:enPath];
    NSDictionary<NSString *, NSString *> *zh = [NSDictionary dictionaryWithContentsOfFile:zhPath];
    assert(en != nil && zh != nil);

    NSSet<NSString *> *enKeys = [NSSet setWithArray:en.allKeys];
    NSSet<NSString *> *zhKeys = [NSSet setWithArray:zh.allKeys];
    assert([enKeys isEqualToSet:zhKeys]);

    NSArray<NSString *> *requiredUpdateKeys = @[
        @"update.check",
        @"update.checking",
        @"update.available.title",
        @"update.available.message",
        @"update.action.testflight",
        @"update.action.later",
        @"update.action.ignore",
        @"update.up_to_date.title",
        @"update.up_to_date.message",
        @"update.unsupported_os.title",
        @"update.unsupported_os.message",
        @"update.error.title",
        @"update.error.message",
        @"update.open_failed.title",
        @"update.open_failed.message",
    ];
    for (NSString *key in requiredUpdateKeys) {
        assert(en[key].length > 0 && zh[key].length > 0);
    }

    for (NSString *key in enKeys) {
        NSArray<NSString *> *enFmt = ExtractFormatPlaceholders(en[key]);
        NSArray<NSString *> *zhFmt = ExtractFormatPlaceholders(zh[key]);
        if (![enFmt isEqualToArray:zhFmt]) {
            fprintf(stderr, "Format placeholder mismatch for key '%s': en=%s zh=%s\n",
                    key.UTF8String, enFmt.description.UTF8String, zhFmt.description.UTF8String);
            assert(false);
        }
    }
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        assert(argc >= 2);
        NSString *iosRoot = [NSString stringWithUTF8String:argv[1]];
        NSString *repoRoot = [[iosRoot stringByDeletingLastPathComponent] stringByDeletingLastPathComponent];

        TestRealReleasesJSON(repoRoot);
        TestURLValidation();
        TestBuildNumberAndMinOS();
        TestParserRejectsInvalidMetadata();
        TestThrottleAndNetworking();
        TestOverlappingChecksCoalesce();
        TestForegroundResumeGuard();
        TestLocalizationParity(iosRoot);

        printf("UpdateCheckerCheck: ALL PASSED\n");
    }
    return 0;
}
