#import "HttpResponse.h"

typedef NS_OPTIONS(NSUInteger, ManualVideoFields) {
    ManualVideoResolution = 1 << 0,
    ManualVideoFrameRate = 1 << 1,
    ManualVideoBitrate = 1 << 2,
    ManualVideoAll = ManualVideoResolution | ManualVideoFrameRate | ManualVideoBitrate,
};

@interface ManualVideoSettings : NSObject <NSCopying>
@property (nonatomic, readonly) NSInteger width;
@property (nonatomic, readonly) NSInteger height;
@property (nonatomic, readonly) NSInteger frameRate;
@property (nonatomic, readonly) NSInteger bitrate;
@property (nonatomic, readonly) BOOL valid;
- (instancetype)initWithWidth:(NSInteger)width height:(NSInteger)height frameRate:(NSInteger)frameRate bitrate:(NSInteger)bitrate;
- (ManualVideoSettings *)replacingFields:(ManualVideoFields)fields withSettings:(ManualVideoSettings *)settings;
@end

// Converts Moonlight's configured bandwidth budget to the encoder-only API value.
@interface ManualVideoBitrateBudget : NSObject
- (instancetype)initWithBudget:(NSInteger)budget encoderBitrate:(NSInteger)encoderBitrate audioChannels:(NSInteger)audioChannels;
- (NSInteger)encoderBitrateForBudget:(NSInteger)budget;
@end

@interface ManualVideoResponse : HttpResponse <NSXMLParserDelegate>
@property (nonatomic, readonly) BOOL validSession;
@property (nonatomic, readonly) NSString *sessionIdentifier;
@property (nonatomic, readonly) NSString *state;
@property (nonatomic, readonly) NSString *reason;
@property (nonatomic, readonly) ManualVideoSettings *settings;
@end

FOUNDATION_EXPORT const NSInteger kManualVideoMinDimension;
FOUNDATION_EXPORT const NSInteger kManualVideoMaxDimension;
FOUNDATION_EXPORT const long long kManualVideoMaxPixels;

/**
 * @brief Result codes for custom resolution validation aligned across platforms.
 */
typedef NS_ENUM(NSInteger, ManualVideoResolutionValidationResult) {
    ManualVideoResolutionValid = 0,          ///< Both dimensions are valid even integers within bounds and max area.
    ManualVideoResolutionInvalidFormat = 1,  ///< Empty input or contains non-digit characters.
    ManualVideoResolutionOutOfRange = 2,     ///< Outside [kManualVideoMinDimension, kManualVideoMaxDimension].
    ManualVideoResolutionNotEven = 3,        ///< One or both dimensions are odd.
    ManualVideoResolutionExceedsMaxArea = 4, ///< Total pixel area exceeds kManualVideoMaxPixels (7680 * 4320).
};

NSURLRequest *ManualVideoRequest(NSURL *baseURL, NSString *sessionIdentifier, ManualVideoSettings *settings);
NSURLRequest *ManualVideoRequestWithTimeout(NSURL *baseURL, NSString *sessionIdentifier, ManualVideoSettings *settings, NSTimeInterval timeout);
NSString *ManualVideoErrorText(NSString *reason);

/**
 * @brief Validate integer video resolution dimensions against shared ManualVideoSettings limits.
 *
 * @param width Proposed width in pixels.
 * @param height Proposed height in pixels.
 * @return Validation result code describing validity or the first failed constraint.
 */
ManualVideoResolutionValidationResult ManualVideoValidateResolutionDimensions(NSInteger width, NSInteger height);

/**
 * @brief Validate integer video resolution dimensions with a caller-supplied maximum dimension cap.
 *
 * The effective upper bound is clamped into [kManualVideoMinDimension, kManualVideoMaxDimension].
 *
 * @param width Proposed width in pixels.
 * @param height Proposed height in pixels.
 * @param maxDimension Maximum allowed dimension for the active device or session.
 * @return Validation result code describing validity or the first failed constraint.
 */
ManualVideoResolutionValidationResult ManualVideoValidateResolutionDimensionsWithMax(NSInteger width,
                                                                                       NSInteger height,
                                                                                       NSInteger maxDimension);

/**
 * @brief Parse and strictly validate user-entered width and height strings without mutating invalid input.
 *
 * @param widthText Raw width input text from user UI.
 * @param heightText Raw height input text from user UI.
 * @param outWidth Receives the parsed width on success, or 0 on failure.
 * @param outHeight Receives the parsed height on success, or 0 on failure.
 * @return Validation result code describing validity or the first failed constraint.
 */
ManualVideoResolutionValidationResult ManualVideoValidateResolutionStrings(NSString *widthText,
                                                                           NSString *heightText,
                                                                           NSInteger *outWidth,
                                                                           NSInteger *outHeight);

/**
 * @brief Parse and strictly validate user-entered width and height strings with a maximum dimension cap.
 *
 * @param widthText Raw width input text from user UI.
 * @param heightText Raw height input text from user UI.
 * @param maxDimension Maximum allowed dimension for the active device or session.
 * @param outWidth Receives the parsed width on success, or 0 on failure.
 * @param outHeight Receives the parsed height on success, or 0 on failure.
 * @return Validation result code describing validity or the first failed constraint.
 */
ManualVideoResolutionValidationResult ManualVideoValidateResolutionStringsWithMax(NSString *widthText,
                                                                                    NSString *heightText,
                                                                                    NSInteger maxDimension,
                                                                                    NSInteger *outWidth,
                                                                                    NSInteger *outHeight);

/**
 * @brief Return a localized user-facing error message for a custom resolution validation failure.
 *
 * @param result Validation result code returned by ManualVideoValidateResolutionDimensions/Strings.
 * @return Localized message string, or nil if result is ManualVideoResolutionValid.
 */
NSString *ManualVideoResolutionValidationMessage(ManualVideoResolutionValidationResult result);

/**
 * @brief Return a localized user-facing error message formatted with the active maximum dimension cap.
 *
 * @param result Validation result code returned by ManualVideoValidateResolutionDimensionsWithMax/StringsWithMax.
 * @param maxDimension Maximum allowed dimension for the active device or session.
 * @return Localized message string, or nil if result is ManualVideoResolutionValid.
 */
NSString *ManualVideoResolutionValidationMessageForMaxDimension(ManualVideoResolutionValidationResult result,
                                                                NSInteger maxDimension);

/**
 * @brief Return a localized prompt message for the custom resolution dialog matching the active maximum dimension cap.
 *
 * @param maxDimension Maximum allowed dimension for the active device or session.
 * @return Localized prompt string describing allowed bounds (and max area when full 8K range applies).
 */
NSString *ManualVideoResolutionPromptMessageForMaxDimension(NSInteger maxDimension);

BOOL ManualVideoNormalizeResolution(double rawWidth,
                                    double rawHeight,
                                    NSInteger minDimension,
                                    NSInteger maxDimension,
                                    BOOL forceLandscape,
                                    NSInteger *outWidth,
                                    NSInteger *outHeight);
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
                                   NSInteger *outHeight);
