#import "ManualVideoSettings.h"
#include <math.h>

const NSInteger kManualVideoMinDimension = 64;
const NSInteger kManualVideoMaxDimension = 7680;
const long long kManualVideoMaxPixels = 7680LL * 4320LL;

static NSInteger ManualVideoEffectiveMaxDimension(NSInteger maxDimension) {
    if (maxDimension <= 0) return kManualVideoMaxDimension;
    return MAX(kManualVideoMinDimension, MIN(kManualVideoMaxDimension, maxDimension));
}

static BOOL ManualVideoParseDigitStringWithMax(NSString *raw, NSInteger maxDimension, NSInteger *outValue) {
    if (outValue) *outValue = 0;
    if (raw == nil) return NO;
    NSString *trimmed = [raw stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (trimmed.length == 0) return NO;

    NSInteger effectiveMax = ManualVideoEffectiveMaxDimension(maxDimension);
    unsigned long long value = 0;
    unsigned long long overflowSentinel = (unsigned long long)effectiveMax + 1ULL;
    for (NSUInteger i = 0; i < trimmed.length; i++) {
        unichar ch = [trimmed characterAtIndex:i];
        if (ch < '0' || ch > '9') return NO;
        // Saturate past effectiveMax to prevent overflow while still reporting OutOfRange.
        if (value <= (unsigned long long)effectiveMax) {
            value = value * 10ULL + (unsigned long long)(ch - '0');
        }
    }
    if (outValue) {
        *outValue = (NSInteger)(value > overflowSentinel ? overflowSentinel : value);
    }
    return YES;
}

ManualVideoResolutionValidationResult ManualVideoValidateResolutionDimensions(NSInteger width, NSInteger height) {
    return ManualVideoValidateResolutionDimensionsWithMax(width, height, kManualVideoMaxDimension);
}

ManualVideoResolutionValidationResult ManualVideoValidateResolutionDimensionsWithMax(NSInteger width,
                                                                                       NSInteger height,
                                                                                       NSInteger maxDimension) {
    NSInteger effectiveMax = ManualVideoEffectiveMaxDimension(maxDimension);
    if (width < kManualVideoMinDimension || width > effectiveMax ||
        height < kManualVideoMinDimension || height > effectiveMax) {
        return ManualVideoResolutionOutOfRange;
    }
    if ((width % 2) != 0 || (height % 2) != 0) {
        return ManualVideoResolutionNotEven;
    }
    if ((long long)width * (long long)height > kManualVideoMaxPixels) {
        return ManualVideoResolutionExceedsMaxArea;
    }
    return ManualVideoResolutionValid;
}

ManualVideoResolutionValidationResult ManualVideoValidateResolutionStrings(NSString *widthText,
                                                                           NSString *heightText,
                                                                           NSInteger *outWidth,
                                                                           NSInteger *outHeight) {
    return ManualVideoValidateResolutionStringsWithMax(widthText, heightText, kManualVideoMaxDimension, outWidth, outHeight);
}

ManualVideoResolutionValidationResult ManualVideoValidateResolutionStringsWithMax(NSString *widthText,
                                                                                    NSString *heightText,
                                                                                    NSInteger maxDimension,
                                                                                    NSInteger *outWidth,
                                                                                    NSInteger *outHeight) {
    if (outWidth) *outWidth = 0;
    if (outHeight) *outHeight = 0;

    NSInteger effectiveMax = ManualVideoEffectiveMaxDimension(maxDimension);
    NSInteger width = 0;
    NSInteger height = 0;
    if (!ManualVideoParseDigitStringWithMax(widthText, effectiveMax, &width) ||
        !ManualVideoParseDigitStringWithMax(heightText, effectiveMax, &height)) {
        return ManualVideoResolutionInvalidFormat;
    }

    ManualVideoResolutionValidationResult result = ManualVideoValidateResolutionDimensionsWithMax(width, height, effectiveMax);
    if (result != ManualVideoResolutionValid) {
        return result;
    }

    if (outWidth) *outWidth = width;
    if (outHeight) *outHeight = height;
    return ManualVideoResolutionValid;
}

NSString *ManualVideoResolutionValidationMessage(ManualVideoResolutionValidationResult result) {
    return ManualVideoResolutionValidationMessageForMaxDimension(result, kManualVideoMaxDimension);
}

NSString *ManualVideoResolutionValidationMessageForMaxDimension(ManualVideoResolutionValidationResult result,
                                                                NSInteger maxDimension) {
    NSInteger effectiveMax = ManualVideoEffectiveMaxDimension(maxDimension);
    NSString *key = nil;
    switch (result) {
        case ManualVideoResolutionValid:
            return nil;
        case ManualVideoResolutionInvalidFormat:
            key = @"settings.custom_res.invalid_format";
            break;
        case ManualVideoResolutionOutOfRange:
            return [NSString stringWithFormat:NSLocalizedStringFromTable(@"settings.custom_res.invalid_range", @"StreamTarget", nil),
                    (long)kManualVideoMinDimension, (long)effectiveMax];
        case ManualVideoResolutionNotEven:
            key = @"settings.custom_res.invalid_even";
            break;
        case ManualVideoResolutionExceedsMaxArea:
            key = @"settings.custom_res.invalid_area";
            break;
    }
    return NSLocalizedStringFromTable(key, @"StreamTarget", nil);
}

NSString *ManualVideoResolutionPromptMessageForMaxDimension(NSInteger maxDimension) {
    NSInteger effectiveMax = ManualVideoEffectiveMaxDimension(maxDimension);
    NSString *key = effectiveMax >= kManualVideoMaxDimension
        ? @"settings.custom_res.prompt_message"
        : @"settings.custom_res.prompt_message_limited";
    return [NSString stringWithFormat:NSLocalizedStringFromTable(key, @"StreamTarget", nil),
            (long)kManualVideoMinDimension, (long)effectiveMax];
}

@implementation ManualVideoSettings
- (instancetype)initWithWidth:(NSInteger)width height:(NSInteger)height frameRate:(NSInteger)frameRate bitrate:(NSInteger)bitrate {
    if ((self = [super init])) { _width = width; _height = height; _frameRate = frameRate; _bitrate = bitrate; }
    return self;
}
- (BOOL)valid {
    return ManualVideoValidateResolutionDimensions(self.width, self.height) == ManualVideoResolutionValid &&
        self.frameRate >= 1 && self.frameRate <= 240 && self.bitrate >= 500 && self.bitrate <= 250000;
}
- (id)copyWithZone:(NSZone *)zone { return self; }
- (BOOL)isEqual:(id)object {
    if (![object isKindOfClass:ManualVideoSettings.class]) return NO;
    ManualVideoSettings *other = object;
    return self.width == other.width && self.height == other.height && self.frameRate == other.frameRate && self.bitrate == other.bitrate;
}
- (NSUInteger)hash { return (NSUInteger)self.width ^ ((NSUInteger)self.height << 1) ^ ((NSUInteger)self.frameRate << 2) ^ ((NSUInteger)self.bitrate << 3); }
- (ManualVideoSettings *)replacingFields:(ManualVideoFields)fields withSettings:(ManualVideoSettings *)settings {
    return [[ManualVideoSettings alloc] initWithWidth:fields & ManualVideoResolution ? settings.width : self.width
        height:fields & ManualVideoResolution ? settings.height : self.height
        frameRate:fields & ManualVideoFrameRate ? settings.frameRate : self.frameRate
        bitrate:fields & ManualVideoBitrate ? settings.bitrate : self.bitrate];
}
@end

static NSInteger EncoderBitrateForBudget(NSInteger budget, NSInteger fec, NSInteger audioOverhead) {
    NSInteger video = budget / (100.f / (100 - fec));
    video -= MIN(audioOverhead, video / 5);
    video -= MIN(500, video / 10);
    return video;
}

@implementation ManualVideoBitrateBudget {
    NSInteger _initialBudget;
    NSInteger _initialEncoderBitrate;
    NSInteger _fec;
    NSInteger _audioOverhead;
    double _fraction;
}
- (instancetype)initWithBudget:(NSInteger)budget encoderBitrate:(NSInteger)encoderBitrate audioChannels:(NSInteger)audioChannels {
    if (budget <= 0 || encoderBitrate <= 0) return nil;
    if ((self = [super init])) {
        _initialBudget = budget;
        _initialEncoderBitrate = encoderBitrate;
        _fec = -1;
        NSInteger channels = MAX(1, MIN(8, audioChannels));
        // Sunshine adjusts configured bitrate for its FEC percentage, negotiated
        // audio quality and packet overhead. Learn these from the startup pair
        // instead of assuming that every host uses 20% FEC or high-quality audio.
        for (NSInteger fec = 0; fec <= 80; fec++) {
            for (NSNumber *rate in @[@96, @256]) {
                NSInteger audio = channels * rate.integerValue;
                if (EncoderBitrateForBudget(budget, fec, audio) == encoderBitrate) {
                    _fec = MAX(_fec, fec);
                    _audioOverhead = MAX(_audioOverhead, audio);
                }
            }
        }
        if (_fec < 0) {
            // A host limit can hide the original FEC adjustment. Scale from the
            // negotiated encoder-to-budget ratio without deducting audio and
            // packet overhead a second time.
            _fraction = MIN(1.0, (double)encoderBitrate / budget);
        }
    }
    return self;
}
- (NSInteger)encoderBitrateForBudget:(NSInteger)budget {
    if (budget < 500 || budget > 250000) return 0;
    if (budget == _initialBudget) return _initialEncoderBitrate;
    NSInteger video = _fec >= 0
        ? EncoderBitrateForBudget(budget, _fec, _audioOverhead)
        : (NSInteger)llround((double)budget * _fraction);
    return MAX(500, MIN(250000, video));
}
@end

static NSNumber *ManualVideoInteger(NSString *text) {
    NSCharacterSet *digits = [NSCharacterSet characterSetWithCharactersInString:@"0123456789"];
    if (text.length == 0 || text.length > 10 || [text rangeOfCharacterFromSet:digits.invertedSet].location != NSNotFound) return nil;
    unsigned long long value = text.longLongValue;
    return value <= UINT32_MAX ? @(value) : nil;
}

@implementation ManualVideoResponse {
    NSMutableDictionary<NSString *, NSString *> *_values;
    NSMutableString *_text;
    NSString *_field;
    NSUInteger _depth;
    BOOL _valid;
}
- (void)parseData {
    _values = [[NSMutableDictionary alloc] init];
    _depth = 0; _valid = YES; _field = nil; _text = nil;
    _sessionIdentifier = nil; _settings = nil; _state = nil; _reason = nil;
    self.statusCode = 0;
    NSXMLParser *parser = [[NSXMLParser alloc] initWithData:self.data ?: NSData.data];
    parser.shouldResolveExternalEntities = NO;
    parser.delegate = self;
    if (![parser parse]) _valid = NO;
    _state = _values[@"status"];
    _reason = _values[@"reason"];
    NSNumber *identifier = ManualVideoInteger(_values[@"session_id"]);
    NSNumber *width = ManualVideoInteger(_values[@"width"]), *height = ManualVideoInteger(_values[@"height"]);
    NSNumber *fps = ManualVideoInteger(_values[@"fps"]), *bitrate = ManualVideoInteger(_values[@"bitrate_kbps"]);
    if (identifier && width && height && fps && bitrate) {
        _sessionIdentifier = identifier.stringValue;
        _settings = [[ManualVideoSettings alloc] initWithWidth:width.integerValue height:height.integerValue
            frameRate:fps.integerValue bitrate:bitrate.integerValue];
    }
}
- (void)parser:(NSXMLParser *)parser didStartElement:(NSString *)element namespaceURI:(NSString *)namespaceURI qualifiedName:(NSString *)qualifiedName attributes:(NSDictionary<NSString *,NSString *> *)attributes {
    _depth++;
    if (_depth == 1) {
        _valid = [element isEqualToString:@"root"] && [attributes[@"version"] isEqualToString:@"1"];
        NSNumber *status = ManualVideoInteger(attributes[@"status_code"]);
        if (status == nil) _valid = NO;
        self.statusCode = status.integerValue;
    }
    else if (_depth == 2 && [@[@"session_id", @"width", @"height", @"fps", @"bitrate_kbps", @"status", @"reason"] containsObject:element]) {
        if (_values[element] != nil) _valid = NO;
        _field = element;
        _text = [[NSMutableString alloc] init];
    }
    else if (_field != nil) _valid = NO;
}
- (void)parser:(NSXMLParser *)parser foundCharacters:(NSString *)string { if (_field) [_text appendString:string]; }
- (void)parser:(NSXMLParser *)parser didEndElement:(NSString *)element namespaceURI:(NSString *)namespaceURI qualifiedName:(NSString *)qualifiedName {
    if (_depth == 2 && _field) { _values[_field] = _text; _field = nil; _text = nil; }
    _depth--;
}
- (BOOL)validSession {
    return _valid && self.sessionIdentifier != nil && self.settings.valid &&
        [@[@200, @202, @400, @409] containsObject:@(self.statusCode)] &&
        [@[@"idle", @"pending", @"applied", @"rejected"] containsObject:self.state];
}
@end

NSURLRequest *ManualVideoRequest(NSURL *baseURL, NSString *sessionIdentifier, ManualVideoSettings *settings) {
    return ManualVideoRequestWithTimeout(baseURL, sessionIdentifier, settings, 10);
}

NSURLRequest *ManualVideoRequestWithTimeout(NSURL *baseURL, NSString *sessionIdentifier, ManualVideoSettings *settings, NSTimeInterval timeout) {
    if (![baseURL.scheme isEqualToString:@"https"] || baseURL.host.length == 0) return nil;
    NSURLComponents *url = [NSURLComponents componentsWithURL:baseURL resolvingAgainstBaseURL:NO];
    url.path = @"/sidelantern/v1/manual-video";
    url.queryItems = nil;
    url.fragment = nil;
    if (settings) {
        NSNumber *identifier = ManualVideoInteger(sessionIdentifier);
        if (identifier == nil || !settings.valid) return nil;
        url.queryItems = @[
            [NSURLQueryItem queryItemWithName:@"session_id" value:identifier.stringValue],
            [NSURLQueryItem queryItemWithName:@"width" value:@(settings.width).stringValue],
            [NSURLQueryItem queryItemWithName:@"height" value:@(settings.height).stringValue],
            [NSURLQueryItem queryItemWithName:@"fps" value:@(settings.frameRate).stringValue],
            [NSURLQueryItem queryItemWithName:@"bitrate_kbps" value:@(settings.bitrate).stringValue]];
    }
    NSTimeInterval effectiveTimeout = timeout > 0 ? timeout : 10;
    NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:url.URL cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:effectiveTimeout];
    request.HTTPMethod = settings ? @"POST" : @"GET";
    return request;
}

NSString *ManualVideoErrorText(NSString *reason) {
    NSSet *known = [NSSet setWithArray:@[@"invalid_video_settings", @"host_video_limit", @"stale_session", @"video_change_pending", @"encoder_rejected", @"unconfirmed", @"unavailable"]];
    NSString *key = [known containsObject:reason] ? [@"manual.error." stringByAppendingString:reason] : @"manual.error.connection";
    return NSLocalizedStringFromTable(key, @"StreamTarget", nil);
}

BOOL ManualVideoNormalizeResolution(double rawWidth,
                                    double rawHeight,
                                    NSInteger minDimension,
                                    NSInteger maxDimension,
                                    BOOL forceLandscape,
                                    NSInteger *outWidth,
                                    NSInteger *outHeight) {
    if (outWidth) *outWidth = 0;
    if (outHeight) *outHeight = 0;
    if (!isfinite(rawWidth) || !isfinite(rawHeight) || rawWidth <= 0.0 || rawHeight <= 0.0) {
        return NO;
    }

    NSInteger minDim = MAX(kManualVideoMinDimension, (minDimension + 1) & ~1L);
    NSInteger maxDim = MIN(kManualVideoMaxDimension, maxDimension) & ~1L;
    if (maxDim < minDim) {
        return NO;
    }

    long long width = llround(rawWidth);
    long long height = llround(rawHeight);
    if (forceLandscape && height > width) {
        long long temp = width;
        width = height;
        height = temp;
    }

    width &= ~1LL;
    height &= ~1LL;
    width = MAX((long long)minDim, MIN((long long)maxDim, width)) & ~1LL;
    height = MAX((long long)minDim, MIN((long long)maxDim, height)) & ~1LL;

    if (width * height > kManualVideoMaxPixels) {
        double scale = sqrt((double)kManualVideoMaxPixels / (double)(width * height));
        width = ((long long)floor((double)width * scale)) & ~1LL;
        height = ((long long)floor((double)height * scale)) & ~1LL;
        width = MAX((long long)minDim, width) & ~1LL;
        height = MAX((long long)minDim, height) & ~1LL;
    }

    if (outWidth) *outWidth = (NSInteger)width;
    if (outHeight) *outHeight = (NSInteger)height;
    return YES;
}

BOOL ManualVideoSafeAreaResolution(double width,
                                   double height,
                                   double insetLeft,
                                   double insetRight,
                                   double insetTop,
                                   double insetBottom,
                                   double scale,
                                   NSInteger maxDimension,
                                   BOOL forceLandscape,
                                   NSInteger *outWidth,
                                   NSInteger *outHeight) {
    if (!isfinite(width) || !isfinite(height) || !isfinite(scale) ||
        width <= 0.0 || height <= 0.0 || scale <= 0.0) {
        if (outWidth) *outWidth = 0;
        if (outHeight) *outHeight = 0;
        return NO;
    }
    double left = isfinite(insetLeft) && insetLeft > 0.0 ? insetLeft : 0.0;
    double right = isfinite(insetRight) && insetRight > 0.0 ? insetRight : 0.0;
    double top = isfinite(insetTop) && insetTop > 0.0 ? insetTop : 0.0;
    double bottom = isfinite(insetBottom) && insetBottom > 0.0 ? insetBottom : 0.0;
    double safeWidth = width;
    double safeHeight = height;
    if (width >= height) {
        safeWidth = MAX(0.0, width - left - right);
    } else {
        safeHeight = MAX(0.0, height - top - bottom);
    }
    return ManualVideoNormalizeResolution(safeWidth * scale,
                                          safeHeight * scale,
                                          256,
                                          maxDimension,
                                          forceLandscape,
                                          outWidth,
                                          outHeight);
}
